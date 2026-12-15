/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fas.c
    @brief The FAS thread: what authmon.sh did, inside the daemon
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Each poll, as authmon.sh did:
    1. "view" with payload "none": the FAS replies "*" and its list of
       clients to let in.
    2. Up to FASAPI_AUTH_PER_POLL of them are authenticated, as
       "ndsctl auth" would.
    3. "view" with the payload "* <rhid> <rhid> ...": the clients that
       were authenticated, so the FAS removes them from its list.
       A login that the email checks refused is acknowledged too, after a
       custom notice "refused rhid=<rhid> reason=<reason> attempts_left=<n>"
       that tells the FAS why (see docs/source/fas_api.rst).
    At start, "clear" removes old entries from the FAS list.

    Level 3 sends each request as a POST form, as v11 did with php-cli
    (post-request.php). Level 4 sends the same fields in the query string
    of a GET, as v11 did with wget (libopennds.sh wget_request). The PHP
    examples read them that way: fas-aes-https.php $_POST and
    fas-hid-https.php $_GET.
*/

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "common.h"
#include "conf.h"
#include "debug.h"
#include "enrol.h"
#include "fas.h"
#include "main.h"
#include "ndsctl_thread.h"
#include "safe.h"
#include "lib/cfg.h"
#include "lib/crypto.h"
#include "lib/fasapi.h"
#include "lib/faskey.h"
#include "lib/fetch.h"

/* Default and limits of nat_traversal_poll_interval, as authmon.sh had them */
#define POLL_DEFAULT_SECONDS 5
#define POLL_MAX_SECONDS 59

/* How long one request may take, and how long sending is tried when stopping */
#define REQUEST_TIMEOUT_MS 10000
#define STOP_REQUEST_TIMEOUT_MS 3000
#define STOP_GIVE_UP_SECONDS 5

/* Notices waiting to be sent. More than this and the oldest is dropped. */
#define QUEUE_MAX 200

/* Room for the FAS reply. authmon.sh read up to 1024 characters of the list. */
#define REPLY_SIZE 4096

struct notice {
	char *action;
	char *payload;
	struct notice *next;
};

static pthread_t fas_tid;
static int running = 0;
static int stopping = 0;
static pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_cond = PTHREAD_COND_INITIALIZER;
static struct notice *queue_head = NULL;
static struct notice *queue_tail = NULL;
static int queue_length = 0;

/* Set when the thread starts, then only read */
static char fas_url[1024];
static char gatewayhash[65];
static char user_agent[64];
static int poll_seconds = POLL_DEFAULT_SECONDS;
static int use_get = 0;
static int use_polls = 0;
static int wake = 0;

/* Only the FAS thread uses these */
static int last_failed = 0;
static struct fasapi_refusals refusals;

/* Send one request. reply may be NULL. Returns 0 or -1. */
static int fas_request(const char *action, const char *payload, char *reply, size_t reply_size, int timeout_ms)
{
	char *body;
	char *url;
	char *scratch = NULL;
	char err[128];
	char fas_key[FASKEY_MAX_LEN + 1];
	size_t body_size;
	size_t url_size;
	int status = 0;
	int rc;

	// With FAS enrolment there is no key until the FAS has given one
	if (config_fas_key(fas_key, sizeof(fas_key)) != 0) {
		debug(LOG_DEBUG, "FAS: no key yet, so the %s request is not sent", action);
		return -1;
	}

	/* base64 makes 4 characters of 3 bytes, and percent-encoding at most 3 of 1 */
	body_size = strlen(payload) * 4 + 1024;
	body = safe_calloc(body_size);
	rc = fasapi_request_body(fas_key, action, gatewayhash, payload, body, body_size);
	crypto_wipe(fas_key, sizeof(fas_key));

	if (rc != 0) {
		debug(LOG_ERR, "FAS: unable to build the %s request", action);
		free(body);
		return -1;
	}

	if (reply == NULL) {
		scratch = safe_calloc(REPLY_SIZE);
		reply = scratch;
		reply_size = REPLY_SIZE;
	}

	if (use_get) {
		url_size = strlen(fas_url) + strlen(body) + 2;
		url = safe_calloc(url_size);
		snprintf(url, url_size, "%s?%s", fas_url, body);
		rc = fetch_get_status(url, user_agent, reply, reply_size, timeout_ms, err, sizeof(err), &status);
		free(url);
	} else {
		rc = fetch_post_status(fas_url, user_agent, "application/x-www-form-urlencoded", body,
			reply, reply_size, timeout_ms, err, sizeof(err), &status);
	}

	free(body);

	// FAS enrolment watches the replies for "disabled <sig>" and for refusals
	enrol_poll_result(rc, status, reply);

	if (rc != 0) {
		/* Say it once, not every poll, until it works again */
		if (!last_failed) {
			debug(LOG_ERR, "FAS: %s request to %s failed: %s", action, fas_url, err);
			debug(LOG_ERR, "FAS: check the Internet connection, the FAS url and the ca-bundle package");
		} else {
			debug(LOG_DEBUG, "FAS: %s request failed: %s", action, err);
		}

		last_failed = 1;
	} else {
		if (last_failed) {
			debug(LOG_NOTICE, "FAS: %s is answering again", fas_url);
		}

		last_failed = 0;
		debug(LOG_DEBUG, "FAS: action %s, reply [%s]", action, reply);
	}

	free(scratch);

	return rc;
}

/* Take the first notice off the queue, or NULL. Call with queue_mutex held. */
static struct notice *queue_pop(void)
{
	struct notice *n = queue_head;

	if (n == NULL) {
		return NULL;
	}

	queue_head = n->next;

	if (queue_head == NULL) {
		queue_tail = NULL;
	}

	queue_length--;

	return n;
}

static void notice_free(struct notice *n)
{
	free(n->action);
	free(n->payload);
	free(n);
}

static void send_queued(int timeout_ms, time_t give_up)
{
	struct notice *n;

	while (1) {
		if (give_up != 0 && time(NULL) >= give_up) {
			return;
		}

		pthread_mutex_lock(&queue_mutex);
		n = queue_pop();
		pthread_mutex_unlock(&queue_mutex);

		if (n == NULL) {
			return;
		}

		if (fas_request(n->action, n->payload, NULL, 0, timeout_ms) == 0) {
			debug(LOG_INFO, "FAS: sent %s [%s]", n->action, n->payload);
		}

		notice_free(n);
	}
}

/* Add an rhid to an acknowledgement list ("*" or "* rhid ...") */
static void ack_add(char *ack, size_t ack_size, const char *rhid)
{
	if (strlen(ack) + 1 + strlen(rhid) + 1 <= ack_size) {
		strcat(ack, " ");
		strcat(ack, rhid);
	}
}

/*
 * Tell the FAS why a login was refused (a custom notice, sent now so it arrives before the
 * acknowledgement), then acknowledge the entry so the FAS removes it and does not offer it again.
 * If the notice cannot be sent, the entry is not acknowledged: it stays in the FAS list, and when
 * it is offered again the remembered refusal is used, so the attempt is not counted twice.
 */
static void refuse_entry(const char *rhid, int reason, int attempts_left, char *ack, size_t ack_size, char *refused_ack, size_t refused_ack_size)
{
	char notice[FASAPI_REFUSAL_NOTICE_SIZE];

	if (fasapi_refusal_notice(rhid, reason, attempts_left, notice, sizeof(notice)) != 0) {
		return;
	}

	if (fas_request("custom", notice, NULL, 0, REQUEST_TIMEOUT_MS) != 0) {
		return;
	}

	debug(LOG_INFO, "FAS: sent custom [%s]", notice);
	ack_add(ack, ack_size, rhid);
	ack_add(refused_ack, refused_ack_size, rhid);
}

/*
 * Authenticate the clients in an auth list. ack gets "*" and the rhids of the clients that were
 * let in or refused. refused_ack gets the rhids of the refused ones.
 */
static void auth_from_list(const char *reply, char *ack, size_t ack_size, char *refused_ack, size_t refused_ack_size)
{
	const struct fasapi_refusal *known;
	const char *cursor = reply;
	char entry[FASAPI_AUTH_ARG_SIZE];
	char arg[FASAPI_AUTH_ARG_SIZE];
	char rhid[65];
	int tried = 0;
	int refused;
	int attempts_left;

	while (tried < FASAPI_AUTH_PER_POLL && fasapi_next_entry(&cursor, entry, sizeof(entry))) {
		tried++;

		if (fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0) {
			debug(LOG_WARNING, "FAS: ignoring an auth list entry that is not valid");
			continue;
		}

		if (opennds_shutdown_requested()) {
			return;
		}

		debug(LOG_INFO, "FAS: authentication parameters [%s]", arg);

		// Refused before and offered again unchanged: the same answer, not checked or counted again
		known = fasapi_refusal_find(&refusals, arg, time(NULL));

		if (known != NULL) {
			debug(LOG_INFO, "FAS: client with rhid [%s] was refused before", rhid);
			refuse_entry(rhid, known->reason, known->attempts_left, ack, ack_size, refused_ack, refused_ack_size);
			continue;
		}

		if (ndsctl_fas_auth_request(arg, &refused, &attempts_left) == 0) {
			ack_add(ack, ack_size, rhid);
		} else if (refused != 0) {
			debug(LOG_INFO, "FAS: client with rhid [%s] was refused by the email checks", rhid);
			fasapi_refusal_add(&refusals, arg, rhid, refused, attempts_left, time(NULL));
			refuse_entry(rhid, refused, attempts_left, ack, ack_size, refused_ack, refused_ack_size);
		} else {
			debug(LOG_INFO, "FAS: client with rhid [%s] was not authenticated", rhid);
		}
	}
}

/* The FAS has the acknowledgement: forget the refusals in it, so a new entry is a new login */
static void forget_refused(char *refused_ack)
{
	char *cursor = refused_ack;
	char *rhid;

	while ((rhid = strsep(&cursor, " ")) != NULL) {
		if (rhid[0] != '\0') {
			fasapi_refusal_forget(&refusals, rhid);
		}
	}
}

static void poll_once(void)
{
	char *reply;
	char ack[FASAPI_AUTH_PER_POLL * 66 + 2];
	char refused_ack[FASAPI_AUTH_PER_POLL * 66 + 2];

	reply = safe_calloc(REPLY_SIZE);
	strcpy(ack, "*");
	refused_ack[0] = '\0';

	if (fas_request("view", "none", reply, REPLY_SIZE, REQUEST_TIMEOUT_MS) == 0 && fasapi_is_authlist(reply)) {
		auth_from_list(reply, ack, sizeof(ack), refused_ack, sizeof(refused_ack));
	}

	free(reply);

	/* authmon.sh always sent the acknowledgement, "*" alone if nobody was let in */
	if (fas_request("view", ack, NULL, 0, REQUEST_TIMEOUT_MS) == 0) {
		forget_refused(refused_ack);
	}
}

/* Drop the notices waiting, while there is no key to sign them with */
static void drop_queued(void)
{
	struct notice *n;

	while (1) {
		pthread_mutex_lock(&queue_mutex);
		n = queue_pop();
		pthread_mutex_unlock(&queue_mutex);

		if (n == NULL) {
			return;
		}

		debug(LOG_INFO, "FAS: no key yet, so the %s notice is dropped", n->action);
		notice_free(n);
	}
}

/* Level 3 and 4 polls run only while there is a key (with FAS enrolment, once it has arrived) */
static int polling_now(void)
{
	char key[FASKEY_MAX_LEN + 1];
	int have_key;

	if (!use_polls) {
		return 0;
	}

	have_key = (config_fas_key(key, sizeof(key)) == 0);
	crypto_wipe(key, sizeof(key));

	return have_key;
}

static void *fas_thread(void *arg)
{
	struct timespec until;
	time_t give_up;
	long wait;
	long enrol_wait;
	int cleared = 0;
	int polling;
	int stop = 0;

	(void)arg;

	if (use_polls) {
		debug(LOG_NOTICE, "FAS: nat_traversal_poll_interval is %d second(s)", poll_seconds);
	}

	while (!stop) {
		enrol_wait = 3600;

		if (enrol_enabled() && !opennds_shutdown_requested()) {
			enrol_wait = enrol_step();
		}

		polling = polling_now();

		if (polling) {
			// At start, and when a key arrives, clear old entries from the FAS list
			if (!cleared) {
				fas_request("clear", "none", NULL, 0, REQUEST_TIMEOUT_MS);
				cleared = 1;
			}

			send_queued(REQUEST_TIMEOUT_MS, 0);

			if (!opennds_shutdown_requested()) {
				poll_once();
			}

			wait = poll_seconds;
		} else {
			cleared = 0;
			drop_queued();
			wait = 3600;
		}

		if (enrol_wait < wait) {
			wait = enrol_wait;
		}

		if (wait < 1) {
			wait = 1;
		}

		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_sec += wait;

		pthread_mutex_lock(&queue_mutex);

		while (!stopping && !wake && (queue_head == NULL || !polling)) {
			if (pthread_cond_timedwait(&queue_cond, &queue_mutex, &until) == ETIMEDOUT) {
				break;
			}
		}

		wake = 0;
		stop = stopping;
		pthread_mutex_unlock(&queue_mutex);
	}

	// Send what is still waiting, eg the shutdown_deauth notices, but do not hold up the stop
	if (polling_now()) {
		give_up = time(NULL) + STOP_GIVE_UP_SECONDS;
		send_queued(STOP_REQUEST_TIMEOUT_MS, give_up);
	}

	return NULL;
}

void fas_wake(void)
{
	pthread_mutex_lock(&queue_mutex);
	wake = 1;
	pthread_cond_signal(&queue_cond);
	pthread_mutex_unlock(&queue_mutex);
}

static void read_poll_interval(void)
{
	char value[16];
	long seconds;
	char *end;

	poll_seconds = POLL_DEFAULT_SECONDS;

	if (cfg_get_option("opennds", "opennds", "nat_traversal_poll_interval", value, sizeof(value)) != 0) {
		return;
	}

	seconds = strtol(value, &end, 10);

	if (end == value || *end != '\0' || seconds <= 0 || seconds > POLL_MAX_SECONDS) {
		return;
	}

	poll_seconds = (int)seconds;
}

int fas_start(void)
{
	s_config *config = config_get_config();

	if (config->fas_port != 0 && config->fas_secure_enabled >= 3) {
		use_polls = 1;
	} else {
		use_polls = 0;
	}

	// The thread also runs FAS enrolment, at any level
	if (!use_polls && !enrol_enabled()) {
		return 0;
	}

	if (config->fas_url == NULL || config->fas_gatewayhash == NULL) {
		debug(LOG_ERR, "FAS: no url or gateway hash, so the FAS thread is not started");
		return -1;
	}

	snprintf(fas_url, sizeof(fas_url), "%s", config->fas_url);
	snprintf(gatewayhash, sizeof(gatewayhash), "%s", config->fas_gatewayhash);
	snprintf(user_agent, sizeof(user_agent), "openNDS(authmon;NDS:%s;)", VERSION);
	read_poll_interval();

	if (config->fas_secure_enabled == 4) {
		use_get = 1;
	} else {
		use_get = 0;
	}

	if (pthread_create(&fas_tid, NULL, fas_thread, NULL) != 0) {
		debug(LOG_ERR, "FAS: unable to start the FAS thread");
		return -1;
	}

	pthread_mutex_lock(&queue_mutex);
	running = 1;
	pthread_mutex_unlock(&queue_mutex);
	if (!use_polls) {
		debug(LOG_INFO, "FAS: thread started for FAS enrolment");
	} else if (use_get) {
		debug(LOG_INFO, "FAS: thread started for %s (GET requests, level 4)", fas_url);
	} else {
		debug(LOG_INFO, "FAS: thread started for %s (POST requests, level 3)", fas_url);
	}

	return 0;
}

void fas_stop(void)
{
	pthread_mutex_lock(&queue_mutex);

	if (!running) {
		pthread_mutex_unlock(&queue_mutex);
		return;
	}

	stopping = 1;
	pthread_cond_signal(&queue_cond);
	pthread_mutex_unlock(&queue_mutex);

	pthread_join(fas_tid, NULL);

	pthread_mutex_lock(&queue_mutex);
	running = 0;
	pthread_mutex_unlock(&queue_mutex);
	debug(LOG_INFO, "FAS: thread stopped");
}

static int queue_add(const char *action, const char *payload)
{
	struct notice *n;
	struct notice *old;

	n = safe_calloc(sizeof(*n));
	n->action = safe_strdup(action);
	n->payload = safe_strdup(payload);

	pthread_mutex_lock(&queue_mutex);

	if (!running || stopping) {
		pthread_mutex_unlock(&queue_mutex);
		notice_free(n);
		return -1;
	}

	if (queue_length >= QUEUE_MAX) {
		old = queue_pop();

		if (old != NULL) {
			debug(LOG_WARNING, "FAS: too many notices waiting, dropping the oldest (%s)", old->action);
			notice_free(old);
		}
	}

	if (queue_tail == NULL) {
		queue_head = n;
	} else {
		queue_tail->next = n;
	}

	queue_tail = n;
	queue_length++;
	pthread_cond_signal(&queue_cond);
	pthread_mutex_unlock(&queue_mutex);

	return 0;
}

int fas_send_deauthed(const char *info)
{
	return queue_add("deauthed", info);
}

int fas_send_custom(const char *text)
{
	return queue_add("custom", text);
}
