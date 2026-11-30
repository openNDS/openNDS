/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file enrol.c
    @brief FAS enrolment in the daemon: the state, and the steps run by the FAS thread
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    With fas_enrol 1 and a remote FAS, the router gets its FAS key from the
    FAS (notes/v12-fas-enrolment-design.md, docs/source/enrol.rst):

    1. request: a new X25519 key pair and request id; the FAS answers
       "received <fas_nonce>" and both sides work out the pairing code.
    2. poll, every fas_enrol_poll_interval, until "approved": the key is
       unwrapped and saved as option faskey.
    3. confirm, signed with the new key, until "ack" (up to a day).
    4. status, signed, once at each start, then every
       fas_enrol_check_interval at levels 1 and 2, or when a level 3/4
       poll gets a signed "disabled". A signed "disabled" or "unknown"
       drops the key and starts a new request.

    The steps run in the FAS thread (src/fas.c), the only thread that may
    make HTTP requests. Other threads only read the state, under the mutex.

    Nothing secret is logged: not the router key, not the request's
    private key.
*/

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#include "common.h"
#include "auth.h"
#include "conf.h"
#include "debug.h"
#include "enrol.h"
#include "fas.h"
#include "lib/cfg.h"
#include "lib/crypto.h"
#include "lib/enrol.h"
#include "lib/faskey.h"
#include "lib/fetch.h"

/* Every request may take this long (design note 8) */
#define ENROL_TIMEOUT_MS 10000

/* Wait this long after a rejection, and after an hour of refusals ask to join again (E7) */
#define REJECTED_WAIT 3600
#define REFUSED_LIMIT 3600

/* Repeat confirm for up to a day */
#define CONFIRM_FOR 86400

/* Log a lasting failure again once an hour */
#define ERROR_LOG_EVERY 3600

#define REPLY_SIZE 1024
#define BODY_SIZE 8192

static pthread_mutex_t enrol_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Set at start, then only read */
static int enabled = 0;
static int level = 0;
static char url[1024];
static char ca_file[256];
static char gatewayhash[ENROL_HASH_SIZE];
static char user_agent[64];
static long poll_interval = DEFAULT_FAS_ENROL_POLL_INTERVAL;
static long check_interval = DEFAULT_FAS_ENROL_CHECK_INTERVAL;

/* Changed by the FAS thread under the mutex, read by other threads under it */
static struct enrol_record rec;
static int key_ok = 0;
static int restart_requested = 0;
static time_t last_answer = 0;
static char last_error[192];

/* Only the FAS thread uses these */
static int ca_added = 0;
static unsigned char secret[CRYPTO_X25519_LEN];
static int have_secret = 0;
static time_t next_at = 0;
static time_t next_confirm = 0;
static time_t next_status = 0;
static time_t status_retry_at = 0;
static int status_due = 0;
static int failures = 0;
static time_t refused_since = 0;
static time_t error_logged_at = 0;
static int failing = 0;

static unsigned int random_number(void)
{
	unsigned int r = 0;

	crypto_random(&r, sizeof(r));

	return r;
}

static void random_hex(char *out, size_t bytes)
{
	unsigned char buf[32];

	crypto_random(buf, bytes);
	crypto_hex(buf, bytes, out);
}

static void save_record(void)
{
	if (enrol_record_write(ENROL_RECORD_PATH, &rec) != 0) {
		debug(LOG_ERR, "FAS enrolment: unable to write %s", ENROL_RECORD_PATH);
	}
}

static void forget_secret(void)
{
	crypto_wipe(secret, sizeof(secret));
	have_secret = 0;
	unlink(ENROL_KEY_PATH);
}

/* After a failed request: try again after the backoff */
static time_t retry_time(void)
{
	failures++;

	return time(NULL) + enrol_backoff(failures, random_number() % 65536);
}

static void set_error(const char *text)
{
	pthread_mutex_lock(&enrol_mutex);
	snprintf(last_error, sizeof(last_error), "%s", text);
	pthread_mutex_unlock(&enrol_mutex);
}

/* Log a failure the first time, then once an hour while it lasts */
static void log_failure(const char *action, const char *why)
{
	char text[160];
	time_t now = time(NULL);

	snprintf(text, sizeof(text), "%s: %s", action, why);
	set_error(text);

	if (!failing || now - error_logged_at >= ERROR_LOG_EVERY) {
		debug(LOG_ERR, "FAS enrolment: %s request to %s failed: %s", action, url, why);
		error_logged_at = now;
	} else {
		debug(LOG_DEBUG, "FAS enrolment: %s request failed: %s", action, why);
	}

	failing = 1;
}

static void log_answered(void)
{
	if (failing) {
		debug(LOG_NOTICE, "FAS enrolment: the FAS answered again");
	}

	failing = 0;
	pthread_mutex_lock(&enrol_mutex);
	last_answer = time(NULL);
	last_error[0] = '\0';
	pthread_mutex_unlock(&enrol_mutex);
}

/*
 * Send one enrolment request. Signed with the router key when sign is set.
 * Returns 0 with the reply parsed, or -1 (status gets the HTTP status, 0 if none).
 */
static int send_request(const char *action, const char *payload, int sign, struct enrol_reply *reply, int *status)
{
	char *body;
	char text[REPLY_SIZE];
	char err[128];
	char key[FASKEY_MAX_LEN + 1];
	int rc;

	memset(reply, 0, sizeof(*reply));
	reply->kind = ENROL_REPLY_BAD;
	*status = 0;
	body = malloc(BODY_SIZE);

	if (body == NULL) {
		return -1;
	}

	if (sign) {
		if (config_fas_key(key, sizeof(key)) != 0) {
			free(body);
			return -1;
		}

		rc = enrol_body(action, gatewayhash, payload, key, body, BODY_SIZE);
		crypto_wipe(key, sizeof(key));
	} else {
		rc = enrol_body(action, gatewayhash, payload, NULL, body, BODY_SIZE);
	}

	if (rc != 0) {
		debug(LOG_ERR, "FAS enrolment: unable to build the %s request", action);
		free(body);
		return -1;
	}

	rc = fetch_post_status(url, user_agent, "application/x-www-form-urlencoded", body,
		text, sizeof(text), ENROL_TIMEOUT_MS, err, sizeof(err), status);
	free(body);

	if (rc != 0) {
		log_failure(action, err);
		return -1;
	}

	enrol_parse_reply(text, reply);

	if (reply->kind == ENROL_REPLY_BAD) {
		log_failure(action, "the reply is not one of the expected forms");
		debug(LOG_DEBUG, "FAS enrolment: %s reply [%.80s]", action, text);
		return -1;
	}

	log_answered();
	debug(LOG_DEBUG, "FAS enrolment: %s reply [%.40s]", action, text);

	return 0;
}

/* Drop the router key. With logout, logged-in clients are logged out too (E5). */
static void drop_key(const char *state, int logout)
{
	char newkey[FASKEY_HEX_SIZE];

	pthread_mutex_lock(&enrol_mutex);
	key_ok = 0;
	snprintf(rec.state, sizeof(rec.state), "%s", state);
	rec.request_id[0] = '\0';
	rec.pubkey[0] = '\0';
	rec.fas_nonce[0] = '\0';
	rec.code[0] = '\0';
	rec.confirmed = 0;
	rec.changed = (long)time(NULL);
	pthread_mutex_unlock(&enrol_mutex);

	config_set_fas_key(NULL);
	save_record();

	// option faskey cannot be emptied, so the old key is overwritten with a random one nobody knows
	if (faskey_generate(newkey) == 0) {
		cfg_commit_option("opennds", "opennds", "faskey", newkey);
		crypto_wipe(newkey, sizeof(newkey));
	}

	refused_since = 0;
	status_due = 0;

	if (logout) {
		auth_client_deauth_authenticated("fas_disabled_deauth");
	}

	next_at = time(NULL);
}

/* Signed requests: a refusal is HTTP 400 or 403, or the reply "invalid". An hour of them and no good answer: ask again (E7). */
static void note_signed(int refused, int good)
{
	time_t now = time(NULL);

	if (good) {
		refused_since = 0;
		return;
	}

	if (!refused) {
		return;
	}

	if (refused_since == 0) {
		refused_since = now;
		debug(LOG_ERR, "FAS enrolment: the FAS refuses this router's signed requests (was the master key changed?)");
		return;
	}

	if (now - refused_since >= REFUSED_LIMIT) {
		debug(LOG_ERR, "FAS enrolment: signed requests refused for an hour, so this router asks to join again");
		drop_key(ENROL_STATE_NONE, 0);
	}
}

static int is_refusal(int rc, int status, const struct enrol_reply *reply)
{
	if (rc != 0) {
		return status == 400 || status == 403;
	}

	return reply->kind == ENROL_REPLY_INVALID;
}

static void do_request(void)
{
	s_config *config = config_get_config();
	struct enrol_request_info info;
	struct enrol_reply reply;
	unsigned char pub[CRYPTO_X25519_LEN];
	char pub_hex[ENROL_HASH_SIZE];
	char request_id[ENROL_ID_SIZE];
	char code[ENROL_CODE_SIZE];
	char payload[ENROL_PAYLOAD_MAX + 1];
	char hostname[128];
	char model[128];
	size_t len;
	FILE *fp;
	int status;

	if (crypto_x25519_keypair(secret, pub) != 0) {
		debug(LOG_ERR, "FAS enrolment: unable to make a key pair");
		next_at = retry_time();
		return;
	}

	crypto_hex(pub, sizeof(pub), pub_hex);
	random_hex(request_id, 16);

	if (gethostname(hostname, sizeof(hostname)) != 0) {
		hostname[0] = '\0';
	}

	hostname[sizeof(hostname) - 1] = '\0';
	model[0] = '\0';
	fp = fopen("/tmp/sysinfo/model", "r");

	if (fp != NULL) {
		if (fgets(model, sizeof(model), fp) == NULL) {
			model[0] = '\0';
		}

		fclose(fp);
	}

	len = strlen(model);

	while (len > 0 && (model[len - 1] == '\n' || model[len - 1] == '\r')) {
		model[len - 1] = '\0';
		len--;
	}

	memset(&info, 0, sizeof(info));
	info.request_id = request_id;
	info.pubkey = pub_hex;
	info.gatewayname = config->url_encoded_gw_name;
	info.gatewaymac = config->gw_mac;
	info.gatewayaddress = config->gw_address;
	info.hostname = hostname;
	info.model = model;
	info.version = VERSION;
	info.time = (long)time(NULL);

	if (enrol_request_payload(&info, payload, sizeof(payload)) != 0) {
		debug(LOG_ERR, "FAS enrolment: unable to build the join request");
		crypto_wipe(secret, sizeof(secret));
		next_at = retry_time();
		return;
	}

	if (send_request("request", payload, 0, &reply, &status) != 0) {
		crypto_wipe(secret, sizeof(secret));
		next_at = retry_time();
		return;
	}

	if (reply.kind == ENROL_REPLY_BUSY) {
		crypto_wipe(secret, sizeof(secret));
		next_at = time(NULL) + reply.busy_seconds;
		return;
	}

	if (reply.kind != ENROL_REPLY_RECEIVED
		|| enrol_pairing_code(gatewayhash, request_id, pub_hex, reply.fas_nonce, code) != 0) {
		log_failure("request", "unexpected reply");
		crypto_wipe(secret, sizeof(secret));
		next_at = retry_time();
		return;
	}

	// The private key is kept until the key is picked up: approval may take days
	if (enrol_key_write(ENROL_KEY_PATH, secret) != 0) {
		debug(LOG_ERR, "FAS enrolment: unable to write %s", ENROL_KEY_PATH);
		crypto_wipe(secret, sizeof(secret));
		next_at = retry_time();
		return;
	}

	have_secret = 1;
	failures = 0;

	pthread_mutex_lock(&enrol_mutex);
	snprintf(rec.state, sizeof(rec.state), "%s", ENROL_STATE_WAITING);
	snprintf(rec.gatewayhash, sizeof(rec.gatewayhash), "%s", gatewayhash);
	snprintf(rec.request_id, sizeof(rec.request_id), "%s", request_id);
	snprintf(rec.pubkey, sizeof(rec.pubkey), "%s", pub_hex);
	snprintf(rec.fas_nonce, sizeof(rec.fas_nonce), "%s", reply.fas_nonce);
	snprintf(rec.code, sizeof(rec.code), "%s", code);
	rec.confirmed = 0;
	rec.changed = (long)time(NULL);
	pthread_mutex_unlock(&enrol_mutex);

	save_record();
	debug(LOG_NOTICE, "FAS enrolment: waiting for approval, pairing code %s", code);
	next_at = time(NULL) + poll_interval;
}

static void key_arrived(const char *key)
{
	time_t now = time(NULL);

	if (cfg_commit_option("opennds", "opennds", "faskey", key) != 0) {
		debug(LOG_ERR, "FAS enrolment: the key arrived but could not be saved to the opennds config");
	}

	config_set_fas_key(key);
	forget_secret();

	pthread_mutex_lock(&enrol_mutex);
	snprintf(rec.state, sizeof(rec.state), "%s", ENROL_STATE_WORKING);
	rec.confirmed = 0;
	rec.changed = (long)now;
	key_ok = 1;
	pthread_mutex_unlock(&enrol_mutex);

	save_record();
	debug(LOG_NOTICE, "FAS enrolment: approved, the FAS key has been saved and the portal is working");

	failures = 0;
	refused_since = 0;
	next_confirm = now;
	next_status = now + check_interval;
	status_due = 0;
}

static void do_poll(void)
{
	struct enrol_reply reply;
	char payload[64];
	char key[ENROL_HASH_SIZE];
	int status;

	if (!have_secret) {
		if (enrol_key_read(ENROL_KEY_PATH, secret) != 0) {
			debug(LOG_ERR, "FAS enrolment: the request's private key is missing, so a new request is made");
			drop_key(ENROL_STATE_NONE, 0);
			return;
		}

		have_secret = 1;
	}

	snprintf(payload, sizeof(payload), "request_id=%s, ", rec.request_id);

	if (send_request("poll", payload, 0, &reply, &status) != 0) {
		next_at = retry_time();
		return;
	}

	failures = 0;

	if (reply.kind == ENROL_REPLY_PENDING) {
		next_at = time(NULL) + poll_interval;
	} else if (reply.kind == ENROL_REPLY_BUSY) {
		next_at = time(NULL) + reply.busy_seconds;
	} else if (reply.kind == ENROL_REPLY_APPROVED) {
		if (enrol_unwrap(secret, rec.pubkey, &reply, gatewayhash, rec.request_id, key) != 0) {
			log_failure("poll", "the approved key could not be unwrapped");
			next_at = retry_time();
			return;
		}

		key_arrived(key);
		crypto_wipe(key, sizeof(key));
	} else if (reply.kind == ENROL_REPLY_REJECTED) {
		debug(LOG_NOTICE, "FAS enrolment: the request was rejected; a new request in an hour, or now with opennds enrol request");
		forget_secret();
		drop_key(ENROL_STATE_REJECTED, 0);
		next_at = time(NULL) + REJECTED_WAIT;
	} else if (reply.kind == ENROL_REPLY_UNKNOWN && reply.sig[0] == '\0') {
		debug(LOG_NOTICE, "FAS enrolment: the FAS does not know the request (expired?), so a new request is made");
		forget_secret();
		drop_key(ENROL_STATE_NONE, 0);
	} else {
		log_failure("poll", "unexpected reply");
		next_at = retry_time();
	}
}

static void do_confirm(void)
{
	struct enrol_reply reply;
	char payload[96];
	int status;
	int rc;

	snprintf(payload, sizeof(payload), "request_id=%s, time=%ld, ", rec.request_id, (long)time(NULL));
	rc = send_request("confirm", payload, 1, &reply, &status);
	note_signed(is_refusal(rc, status, &reply), rc == 0 && reply.kind == ENROL_REPLY_ACK);
	next_confirm = time(NULL) + poll_interval;

	if (rc == 0 && reply.kind == ENROL_REPLY_ACK) {
		pthread_mutex_lock(&enrol_mutex);
		rec.confirmed = 1;
		pthread_mutex_unlock(&enrol_mutex);
		save_record();
		debug(LOG_INFO, "FAS enrolment: the FAS confirmed that this router has its key");
	} else if (rc == 0 && reply.kind == ENROL_REPLY_BUSY) {
		next_confirm = time(NULL) + reply.busy_seconds;
	}
}

static void do_status(void)
{
	struct enrol_reply reply;
	char nonce[ENROL_ID_SIZE];
	char payload[160];
	char key[FASKEY_MAX_LEN + 1];
	const char *word = NULL;
	int signed_ok = 0;
	int status;
	int rc;

	random_hex(nonce, 16);
	snprintf(payload, sizeof(payload), "nonce=%s, time=%ld, version=%s, ", nonce, (long)time(NULL), VERSION);
	rc = send_request("status", payload, 1, &reply, &status);

	if (rc == 0 && reply.kind == ENROL_REPLY_BUSY) {
		status_due = 1;
		status_retry_at = time(NULL) + reply.busy_seconds;
		return;
	}

	if (rc == 0 && reply.sig[0] != '\0') {
		if (reply.kind == ENROL_REPLY_OK) {
			word = "ok";
		} else if (reply.kind == ENROL_REPLY_DISABLED) {
			word = "disabled";
		} else if (reply.kind == ENROL_REPLY_UNKNOWN) {
			word = "unknown";
		}
	}

	if (word != NULL && config_fas_key(key, sizeof(key)) == 0) {
		signed_ok = enrol_status_sig_ok(key, word, gatewayhash, nonce, reply.sig);
		crypto_wipe(key, sizeof(key));
	}

	note_signed(is_refusal(rc, status, &reply), signed_ok);

	if (!key_ok) {
		// An hour of refusals has just dropped the key
		return;
	}

	if (!signed_ok) {
		if (word != NULL) {
			debug(LOG_WARNING, "FAS enrolment: a status reply with a wrong signature was ignored");
		}

		status_due = 1;
		status_retry_at = retry_time();
		return;
	}

	failures = 0;
	status_due = 0;
	next_status = time(NULL) + check_interval;

	if (reply.kind == ENROL_REPLY_OK) {
		return;
	}

	if (reply.kind == ENROL_REPLY_DISABLED) {
		debug(LOG_NOTICE, "FAS enrolment: the FAS has disabled this router; clients are logged out and a new join request is made");
	} else {
		debug(LOG_NOTICE, "FAS enrolment: the FAS no longer knows this router; clients are logged out and a new join request is made");
	}

	drop_key(ENROL_STATE_DISABLED, 1);
}

void enrol_poll_result(int rc, int http_status, const char *reply)
{
	struct enrol_reply parsed;
	char key[FASKEY_MAX_LEN + 1];
	int disabled = 0;

	if (!enabled || !key_ok) {
		return;
	}

	if (rc == 0 && reply != NULL && strncmp(reply, "disabled ", 9) == 0) {
		if (config_fas_key(key, sizeof(key)) == 0) {
			disabled = enrol_poll_disabled(reply, key, gatewayhash);
			crypto_wipe(key, sizeof(key));
		}

		if (disabled) {
			// Not acted on until a status request with a fresh nonce confirms it
			debug(LOG_NOTICE, "FAS enrolment: a poll reply says this router is disabled; checking with the FAS");
			status_due = 1;
			status_retry_at = 0;
			note_signed(0, 1);
		} else {
			debug(LOG_WARNING, "FAS enrolment: a \"disabled\" poll reply with a wrong signature was ignored");
		}

		return;
	}

	memset(&parsed, 0, sizeof(parsed));

	if (rc == 0) {
		enrol_parse_reply(reply, &parsed);
	}

	note_signed(is_refusal(rc, http_status, &parsed), rc == 0 && parsed.kind != ENROL_REPLY_INVALID);
}

long enrol_step(void)
{
	time_t now;
	time_t due;
	int restart;

	if (!enabled) {
		return 3600;
	}

	if (!ca_added && ca_file[0] != '\0') {
		if (fetch_add_ca(ca_file) == 0) {
			debug(LOG_INFO, "FAS enrolment: also trusting the CA in %s", ca_file);
		} else {
			debug(LOG_ERR, "FAS enrolment: unable to read the CA file %s (fas_enrol_ca)", ca_file);
		}

		ca_added = 1;
	}

	pthread_mutex_lock(&enrol_mutex);
	restart = restart_requested;
	restart_requested = 0;
	pthread_mutex_unlock(&enrol_mutex);

	if (restart) {
		debug(LOG_NOTICE, "FAS enrolment: a new join request was asked for");
		forget_secret();
		drop_key(ENROL_STATE_NONE, 0);
		failures = 0;
	}

	now = time(NULL);

	if (key_ok) {
		if (!rec.confirmed && now - rec.changed < CONFIRM_FOR && now >= next_confirm) {
			do_confirm();
		}

		if (key_ok && ((status_due && time(NULL) >= status_retry_at) || (level < 3 && time(NULL) >= next_status))) {
			do_status();
		}

		if (key_ok) {
			now = time(NULL);
			due = now + 3600;

			if (!rec.confirmed && now - rec.changed < CONFIRM_FOR && next_confirm < due) {
				due = next_confirm;
			}

			if (status_due && status_retry_at < due) {
				due = status_retry_at;
			}

			if (level < 3 && next_status < due) {
				due = next_status;
			}

			if (due <= now) {
				return 1;
			}

			return (long)(due - now);
		}
	}

	now = time(NULL);

	if (now < next_at) {
		return (long)(next_at - now);
	}

	if (strcmp(rec.state, ENROL_STATE_WAITING) == 0) {
		do_poll();
	} else {
		do_request();
	}

	now = time(NULL);

	if (key_ok) {
		return 1;
	}

	if (next_at <= now) {
		return 1;
	}

	return (long)(next_at - now);
}

/* Why enrolment does not apply, or NULL if it does */
static const char *not_applicable(s_config *config)
{
	if (config->fas_port == 0) {
		return "there is no FAS (fasport is not set)";
	}

	if (config->builtin_login > 0 || config->login_option_enabled > 0) {
		return "the portal is on the router (built-in pages or a themespec)";
	}

	if (config->fas_remoteip != NULL && config->gw_ip != NULL && strcmp(config->fas_remoteip, config->gw_ip) == 0) {
		return "the FAS is on the router itself";
	}

	if (config->fas_secure_enabled < 1) {
		return "fas_secure_enabled 0 uses no key";
	}

	if (config->enable_serial_number_suffix != 1) {
		return "enable_serial_number_suffix is off, so routers with the same name would share a key";
	}

	if (config->fas_gatewayhash == NULL) {
		return "there is no gateway hash";
	}

	return NULL;
}

void enrol_setup(void)
{
	s_config *config = config_get_config();
	const char *why;
	time_t now = time(NULL);

	enabled = 0;

	if (config->fas_enrol != 1) {
		return;
	}

	why = not_applicable(config);

	if (why == NULL) {
		if (config->fas_enrol_url[0] != '\0') {
			snprintf(url, sizeof(url), "%s", config->fas_enrol_url);
		} else if (config->fas_secure_enabled >= 3 && config->fas_url != NULL) {
			snprintf(url, sizeof(url), "%s", config->fas_url);
		} else {
			why = "fas_enrol_url must be set (an https url) at fas_secure_enabled 1 and 2";
		}
	}

	if (why == NULL && strncmp(url, "https://", 8) != 0) {
		why = "the enrolment url must be https";
	}

	if (why != NULL) {
		if (config->fas_port != 0 && config->fas_secure_enabled >= 1 && config->builtin_login == 0
			&& config->login_option_enabled == 0) {
			debug(LOG_ERR, "FAS enrolment does not apply: %s", why);
		} else {
			debug(LOG_NOTICE, "fas_enrol is ignored: %s", why);
		}

		// The router keeps its own random faskey (E10)
		config_generate_faskey();
		config_set_fas_key(config->fas_key);
		return;
	}

	enabled = 1;
	level = config->fas_secure_enabled;

	// The record and the request key go in /etc/opennds, which may not exist yet
	if (mkdir(ENROL_DIR, 0755) != 0 && errno != EEXIST) {
		debug(LOG_ERR, "FAS enrolment: unable to make %s", ENROL_DIR);
	}
	snprintf(gatewayhash, sizeof(gatewayhash), "%s", config->fas_gatewayhash);
	snprintf(ca_file, sizeof(ca_file), "%s", config->fas_enrol_ca);
	snprintf(user_agent, sizeof(user_agent), "openNDS(enrol;NDS:%s;)", VERSION);
	poll_interval = (long)config->fas_enrol_poll_interval;
	check_interval = (long)config->fas_enrol_check_interval;

	if (enrol_record_read(ENROL_RECORD_PATH, &rec) != 0) {
		debug(LOG_WARNING, "FAS enrolment: %s could not be read, so a new join request is made", ENROL_RECORD_PATH);
	}

	next_at = now;

	if (strcmp(rec.state, ENROL_STATE_WORKING) == 0 && strcmp(rec.gatewayhash, gatewayhash) == 0
		&& config->fas_key != NULL && enrol_is_hex(config->fas_key, 64)) {
		key_ok = 1;
		config_set_fas_key(config->fas_key);
		status_due = 1;
		status_retry_at = now;
		next_confirm = now;
		next_status = now + check_interval;
		debug(LOG_NOTICE, "FAS enrolment: working, with the key the FAS gave this router");
		return;
	}

	// Without an enrolled key for this gateway hash, faskey is not used, even if set by hand (E3)
	key_ok = 0;
	config_set_fas_key(NULL);

	if (strcmp(rec.state, ENROL_STATE_NONE) != 0 && strcmp(rec.gatewayhash, gatewayhash) != 0) {
		debug(LOG_NOTICE, "FAS enrolment: the gateway name or MAC has changed, so a new join request is made");
		forget_secret();
		memset(&rec, 0, sizeof(rec));
		snprintf(rec.state, sizeof(rec.state), "%s", ENROL_STATE_NONE);
	} else if (strcmp(rec.state, ENROL_STATE_WAITING) == 0) {
		debug(LOG_NOTICE, "FAS enrolment: waiting for approval, pairing code %s", rec.code);
	} else if (strcmp(rec.state, ENROL_STATE_REJECTED) == 0 && rec.changed + REJECTED_WAIT > (long)now) {
		next_at = (time_t)(rec.changed + REJECTED_WAIT);
		debug(LOG_NOTICE, "FAS enrolment: the last request was rejected; a new request is made in %ld second(s)",
			(long)(next_at - now));
	} else if (strcmp(rec.state, ENROL_STATE_WORKING) == 0) {
		debug(LOG_NOTICE, "FAS enrolment: faskey is not the enrolled key, so a new join request is made");
		snprintf(rec.state, sizeof(rec.state), "%s", ENROL_STATE_NONE);
	} else {
		debug(LOG_NOTICE, "FAS enrolment: asking the FAS to join");
	}
}

int enrol_enabled(void)
{
	return enabled;
}

int enrol_waiting(void)
{
	int waiting;

	pthread_mutex_lock(&enrol_mutex);
	waiting = enabled && !key_ok;
	pthread_mutex_unlock(&enrol_mutex);

	return waiting;
}

void enrol_code(char *out, size_t out_size)
{
	if (out_size < 1) {
		return;
	}

	out[0] = '\0';
	pthread_mutex_lock(&enrol_mutex);

	if (enabled && !key_ok && strcmp(rec.state, ENROL_STATE_WAITING) == 0 && strlen(rec.code) < out_size) {
		strcpy(out, rec.code);
	}

	pthread_mutex_unlock(&enrol_mutex);
}

void enrol_status_text(char *out, size_t out_size)
{
	char when[32];
	struct tm tm;
	const char *state;
	size_t used;

	if (!enabled) {
		snprintf(out, out_size, "FAS enrolment: off\n");
		return;
	}

	pthread_mutex_lock(&enrol_mutex);

	if (key_ok && rec.confirmed) {
		state = "working";
	} else if (key_ok) {
		state = "working (waiting for the FAS to confirm)";
	} else if (strcmp(rec.state, ENROL_STATE_WAITING) == 0) {
		state = "waiting for approval";
	} else if (strcmp(rec.state, ENROL_STATE_REJECTED) == 0) {
		state = "rejected (a new request is made an hour later, or now with opennds enrol request)";
	} else if (strcmp(rec.state, ENROL_STATE_DISABLED) == 0) {
		state = "disabled by the FAS, asking to join again";
	} else {
		state = "asking the FAS to join";
	}

	snprintf(out, out_size, "FAS enrolment: %s\n", state);
	used = strlen(out);

	if (!key_ok && strcmp(rec.state, ENROL_STATE_WAITING) == 0) {
		snprintf(out + used, out_size - used, "  Pairing code: %s\n", rec.code);
		used = strlen(out);
	}

	snprintf(out + used, out_size - used, "  Gateway hash: %s\n  Enrolment url: %s\n", gatewayhash, url);
	used = strlen(out);

	if (last_answer != 0) {
		localtime_r(&last_answer, &tm);
		strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
	} else {
		snprintf(when, sizeof(when), "none yet");
	}

	snprintf(out + used, out_size - used, "  Last answer from the FAS: %s\n", when);
	used = strlen(out);

	if (last_error[0] != '\0') {
		snprintf(out + used, out_size - used, "  Last error: %s\n", last_error);
	}

	pthread_mutex_unlock(&enrol_mutex);
}

int enrol_request_new(void)
{
	if (!enabled) {
		return -1;
	}

	pthread_mutex_lock(&enrol_mutex);
	restart_requested = 1;
	pthread_mutex_unlock(&enrol_mutex);
	fas_wake();

	return 0;
}
