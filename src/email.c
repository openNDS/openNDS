/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file email.c
    @brief Email in the daemon: the block list check at login, and (with email_enable 1) welcome
    emails, bounce learning, blocked-attempt counting and the MAC blacklist, and the operator digest
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Everything here is local and quick. Mail server work is done by "opennds email_job <file>",
    started from the email thread, one job at a time. The job file and its result are in RAM.
*/

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common.h"
#include "conf.h"
#include "debug.h"
#include "email.h"
#include "emailjob.h"
#include "json_fmt.h"
#include "util.h"
#include "lib/cfg.h"
#include "lib/codec.h"
#include "lib/emailcheck.h"
#include "lib/log.h"
#include "lib/loginfields.h"
#include "lib/mailcfg.h"
#include "lib/mailjob.h"
#include "lib/mailnet.h"
#include "lib/mailstate.h"
#include "lib/pages.h"

#define EMAIL_NOTIFY_TO_MAX 5
#define MAC_BLACKLIST_FILE "/etc/opennds/mac_blacklist"
#define MAC_BLACKLIST_MAX 1000
#define HOUSEKEEPING_SECONDS (24 * 3600)
#define HELPER_GRACE_SECONDS 10
#define UA_MAX 200

struct email_settings {
	int enable;
	int welcome;
	int bounce_learn;
	int blacklist_after;
	int notify;
	int notify_count;
	char notify_to[EMAIL_NOTIFY_TO_MAX][EMAILCHECK_ADDR_MAX + 1];
};

struct mac_list {
	char (*mac)[MAILSTATE_MAC_MAX + 1];
	int count;
	time_t mtime;
};

struct running_job {
	pid_t pid;
	int type;
	time_t started;
	char path[256];
	char address[EMAILCHECK_ADDR_MAX + 1];
	char mac[MAILSTATE_MAC_MAX + 1];
};

static pthread_mutex_t email_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t email_cond = PTHREAD_COND_INITIALIZER;
static struct email_settings settings;
static struct emailcheck_lists lists;
static struct mac_list operator_macs;
static struct mailstate *state = NULL;
static struct pages_dict admin_strings;
static int admin_loaded = 0;
static struct running_job job;
static unsigned long job_number = 0;
static char job_dir[192];
static time_t cfg_mtime = -1;
static int lists_loaded = 0;
static int lists_shipped_exists = 0;
static int lists_operator_exists = 0;
static int smtp_present = 0;
static int imap_present = 0;
static int cfg_mode_warned = 0;
static time_t last_housekeeping = 0;
static unsigned long messages_sent = 0;
static unsigned long jobs_failed = 0;
static unsigned long bounces_learned = 0;
static char last_error[256];
static time_t last_error_time = 0;

static void list_warn(const char *text)
{
	debug(LOG_WARNING, "Email block list: %s", text);
}

static void cfg_warn(const char *text)
{
	debug(LOG_WARNING, "Email: %s", text);
}

/* One line of the email log, <log_mountpoint>/opennds/email_log.log. Never a password. */
static void elog(const char *format, ...)
{
	s_config *config = config_get_config();
	char text[700];
	va_list ap;
	const char *mountpoint = config->log_mountpoint;

	va_start(ap, format);
	vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);

	if (mountpoint == NULL || mountpoint[0] == '\0') {
		mountpoint = config->tmpfsmountpoint;
	}

	log_email_write(mountpoint, config->tmpfsmountpoint, (long long)config->max_log_entries, text, time(NULL));
}

static int option_int(const char *name, int fallback)
{
	char value[32];

	if (cfg_get_option("opennds", "opennds", name, value, sizeof(value)) != 0 || value[0] == '\0') {
		return fallback;
	}

	return atoi(value);
}

static void read_settings(void)
{
	char list[1024];
	char *line;
	char *save = NULL;

	memset(&settings, 0, sizeof(settings));
	settings.enable = option_int("email_enable", 0) == 1;
	settings.welcome = option_int("email_welcome", 0) == 1;
	settings.bounce_learn = option_int("email_bounce_learn", 0) == 1;
	settings.blacklist_after = option_int("email_blacklist_after", 0);
	settings.notify = option_int("email_notify", 0) == 1;

	if (settings.blacklist_after < 0) {
		settings.blacklist_after = 0;
	}

	if (cfg_get_list("opennds", "opennds", "email_notify_to", "\n", list, sizeof(list)) != 0) {
		return;
	}

	for (line = strtok_r(list, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save)) {
		if (!emailcheck_syntax_ok(line)) {
			debug(LOG_WARNING, "Email: email_notify_to [%s] is not a good address, ignored", line);
			continue;
		}

		if (settings.notify_count >= EMAIL_NOTIFY_TO_MAX) {
			debug(LOG_WARNING, "Email: email_notify_to has more than %d addresses, the rest are ignored", EMAIL_NOTIFY_TO_MAX);
			break;
		}

		snprintf(settings.notify_to[settings.notify_count], sizeof(settings.notify_to[0]), "%s", line);
		settings.notify_count++;
	}
}

/* The gateway name for use in text. The serial number suffix added at startup ends with a space
 * ("Name Node:001122334455 "), which would show as "Name Node:001122334455 ." in a sentence. */
static void gateway_name(char *out, size_t out_size)
{
	s_config *config = config_get_config();
	size_t len;

	snprintf(out, out_size, "%s", config->gw_name != NULL ? config->gw_name : "");
	len = strlen(out);

	while (len > 0 && isspace((unsigned char)out[len - 1])) {
		len--;
		out[len] = '\0';
	}
}

/* Read the block lists if they have not been read yet, or if a file has appeared, gone or changed.
 * Whether a file exists is kept apart from its mtime: a package manager can install a file with
 * mtime 0 (1 January 1970), and that file must be read. Called with email_mutex held. */
static void lists_refresh(void)
{
	struct stat st;
	time_t shipped = 0;
	time_t operator = 0;
	int shipped_exists = 0;
	int operator_exists = 0;

	if (stat(EMAILCHECK_DEFAULT_LIST, &st) == 0) {
		shipped = st.st_mtime;
		shipped_exists = 1;
	}

	if (stat(EMAILCHECK_OPERATOR_LIST, &st) == 0) {
		operator = st.st_mtime;
		operator_exists = 1;
	}

	if (lists_loaded
			&& shipped_exists == lists_shipped_exists
			&& operator_exists == lists_operator_exists
			&& shipped == lists.shipped_mtime
			&& operator == lists.operator_mtime) {
		return;
	}

	emailcheck_lists_load(&lists, EMAILCHECK_DEFAULT_LIST, EMAILCHECK_OPERATOR_LIST, list_warn);
	lists_loaded = 1;
	lists_shipped_exists = shipped_exists;
	lists_operator_exists = operator_exists;
	debug(LOG_INFO, "Email block list read: %d entries", lists.total);
}

static void mac_lower(const char *in, char *out, size_t out_size)
{
	size_t i;

	for (i = 0; i + 1 < out_size && in[i] != '\0'; i++) {
		out[i] = (char)tolower((unsigned char)in[i]);
	}

	out[i] = '\0';
}

/* Is text a MAC address, aa:bb:cc:dd:ee:ff? */
static int mac_ok(const char *text)
{
	int i;

	if (strlen(text) != 17) {
		return 0;
	}

	for (i = 0; i < 17; i++) {
		if (i % 3 == 2) {
			if (text[i] != ':') {
				return 0;
			}
		} else if (!isxdigit((unsigned char)text[i])) {
			return 0;
		}
	}

	return 1;
}

/* Read /etc/opennds/mac_blacklist again if it has changed. Called with email_mutex held. */
static void macs_refresh(void)
{
	struct stat st;
	FILE *fp;
	char line[128];

	if (stat(MAC_BLACKLIST_FILE, &st) != 0) {
		free(operator_macs.mac);
		memset(&operator_macs, 0, sizeof(operator_macs));
		return;
	}

	if (st.st_mtime == operator_macs.mtime && operator_macs.mac != NULL) {
		return;
	}

	free(operator_macs.mac);
	memset(&operator_macs, 0, sizeof(operator_macs));
	operator_macs.mtime = st.st_mtime;
	operator_macs.mac = calloc(MAC_BLACKLIST_MAX, sizeof(*operator_macs.mac));
	fp = fopen(MAC_BLACKLIST_FILE, "r");

	if (operator_macs.mac == NULL || fp == NULL) {
		if (fp != NULL) {
			fclose(fp);
		}

		return;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = line;
		size_t len;

		while (*p == ' ' || *p == '\t') {
			p++;
		}

		len = strcspn(p, " \t\r\n#");
		p[len] = '\0';

		if (p[0] == '\0') {
			continue;
		}

		if (!mac_ok(p)) {
			debug(LOG_WARNING, "Email: %s: [%s] is not a MAC address, ignored", MAC_BLACKLIST_FILE, p);
			continue;
		}

		if (operator_macs.count >= MAC_BLACKLIST_MAX) {
			debug(LOG_WARNING, "Email: %s has more than %d entries, the rest are ignored", MAC_BLACKLIST_FILE, MAC_BLACKLIST_MAX);
			break;
		}

		mac_lower(p, operator_macs.mac[operator_macs.count], sizeof(operator_macs.mac[0]));
		operator_macs.count++;
	}

	fclose(fp);
}

static int operator_mac_listed(const char *mac)
{
	char lower[MAILSTATE_MAC_MAX + 1];
	int i;

	mac_lower(mac, lower, sizeof(lower));

	for (i = 0; i < operator_macs.count; i++) {
		if (strcmp(operator_macs.mac[i], lower) == 0) {
			return 1;
		}
	}

	return 0;
}

/* Check /etc/config/opennds_email again if it has changed: its mode, and which sections it has.
 * The passwords are wiped at once; only the helper keeps them, for one job. */
static void mailcfg_refresh(void)
{
	struct stat st;
	struct mailcfg cfg;
	unsigned int mode = 0;
	time_t mtime = 0;

	if (stat(MAILCFG_PATH, &st) == 0) {
		mtime = st.st_mtime;
	}

	if (mtime == cfg_mtime) {
		return;
	}

	cfg_mtime = mtime;
	smtp_present = 0;
	imap_present = 0;

	if (mtime == 0) {
		debug(LOG_WARNING, "Email: %s is missing, so no email can be sent", MAILCFG_PATH);
		elog("warning, %s is missing, so no email can be sent", MAILCFG_PATH);
		return;
	}

	if (mailcfg_mode_open(MAILCFG_PATH, &mode) == 1) {
		debug(LOG_WARNING, "Email: %s can be read by other users (mode %03o). It holds passwords: chmod 600 %s", MAILCFG_PATH, mode, MAILCFG_PATH);
		elog("warning, %s can be read by other users (mode %03o); it holds passwords, use chmod 600", MAILCFG_PATH, mode);
		cfg_mode_warned = 1;
	} else {
		cfg_mode_warned = 0;
	}

	if (mailcfg_load(&cfg, cfg_warn) == 0) {
		smtp_present = cfg.smtp.present;
		imap_present = cfg.imap.present;
	}

	mailcfg_wipe(&cfg);
	debug(LOG_INFO, "Email: %s read: smtp %s, imap %s", MAILCFG_PATH, smtp_present ? "set up" : "not set up", imap_present ? "set up" : "not set up");
}

/* Load the English strings for the operator digest (with the operator's own en.txt) */
static void admin_strings_load(void)
{
	s_config *config = config_get_config();

	if (admin_loaded) {
		return;
	}

	pages_dict_init(&admin_strings);
	pages_load_language_from(config->pages_dir, PAGES_OPERATOR_LANG_DIR, "en", &admin_strings);
	admin_loaded = 1;
}

static void utc_now(time_t now, char *out, size_t out_size)
{
	struct tm tm;

	gmtime_r(&now, &tm);
	strftime(out, out_size, "%Y-%m-%d %H:%M:%S UTC", &tm);
}

/* Add an operator digest event: heading and first line from mail.admin.<kind>.*, then the details */
static void event_add(const char *kind, const char *details, time_t now)
{
	char key[64];
	char when[64];
	char text[MAILSTATE_EVENT_TEXT_MAX];
	char *args[1];
	char gw[128];
	char *heading = NULL;
	char *intro = NULL;
	const char *template;

	if (!settings.notify || settings.notify_count == 0) {
		return;
	}

	admin_strings_load();
	gateway_name(gw, sizeof(gw));
	args[0] = gw;
	snprintf(key, sizeof(key), "mail.admin.%s.subject", kind);
	template = pages_dict_get(&admin_strings, key);

	if (template != NULL) {
		heading = pages_format(template, args, 1);
	}

	snprintf(key, sizeof(key), "mail.admin.%s.body", kind);
	template = pages_dict_get(&admin_strings, key);

	if (template != NULL) {
		intro = pages_format(template, args, 1);
	}

	utc_now(now, when, sizeof(when));
	snprintf(text, sizeof(text), "%s\n%s\nEvent: %s\nDate and Time: %s\nGateway: %s\n%s",
		heading != NULL ? heading : kind,
		intro != NULL ? intro : "",
		kind,
		when,
		gw,
		details != NULL ? details : "");
	free(heading);
	free(intro);
	mailstate_event_add(state, now, text);
}

static void wake(void)
{
	pthread_cond_signal(&email_cond);
}

static void queue(int type, const char *address, const char *mac, const char *lang, time_t now)
{
	struct mailstate_job j;

	memset(&j, 0, sizeof(j));
	j.type = type;
	j.queued = now;

	if (address != NULL) {
		snprintf(j.address, sizeof(j.address), "%s", address);
	}

	if (mac != NULL) {
		mac_lower(mac, j.mac, sizeof(j.mac));
	}

	if (lang != NULL) {
		snprintf(j.lang, sizeof(j.lang), "%s", lang);
	}

	if (mailstate_queue_add(state, &j) != 0) {
		debug(LOG_INFO, "Email: the job queue is full, a job was dropped");
		elog("warning, the job queue is full: a job was dropped");
	}

	wake();
}

/* A MAC has just been blacklisted */
static void blacklisted_now(const char *mac, time_t now)
{
	char line[256];
	char details[256];

	snprintf(line, sizeof(line), "email-blacklisted, mac=%s, attempts=%d", mac, settings.blacklist_after);
	write_ndslog(NULL, line, 0);
	elog("device blacklisted, mac=%s, blocked attempts=%d", mac, settings.blacklist_after);
	snprintf(details, sizeof(details), "MAC Address: %s\nBlocked attempts: %d\n", mac, settings.blacklist_after);
	event_add("blacklisted", details, now);
}

/* A blocked attempt: log it, count it and record it. Called with email_mutex held.
 * Returns 1 if this attempt has just blacklisted the MAC, else 0. */
static int blocked_attempt(const char *mac, const char *address, const char *reason, int *attempts_left, time_t now)
{
	char line[512];
	char details[512];
	int newly = 0;

	snprintf(line, sizeof(line), "email-blocked, reason=%s, mac=%s", reason, mac);
	write_ndslog(NULL, line, 0);
	elog("login blocked, reason=%s, email=%s, mac=%s", reason, address, mac);

	if (!settings.enable) {
		return 0;
	}

	snprintf(details, sizeof(details), "Reason: %s\nEmail: %s\nMAC Address: %s\n", reason, address, mac);
	event_add("blocked", details, now);

	if (settings.blacklist_after <= 0) {
		return 0;
	}

	if (mailstate_blocked(state, mac, address, settings.blacklist_after, now, attempts_left)) {
		blacklisted_now(mac, now);
		newly = 1;
	}

	if (smtp_present && imap_present) {
		struct mailstate_job j;

		memset(&j, 0, sizeof(j));
		j.type = MAILJOB_RECORD;
		j.queued = now;
		snprintf(j.address, sizeof(j.address), "%s", address);
		mac_lower(mac, j.mac, sizeof(j.mac));
		// the reason goes in the lang field of a record job
		snprintf(j.lang, sizeof(j.lang), "%s", strncmp(reason, "list", 4) == 0 ? "list" : reason);

		if (mailstate_queue_add(state, &j) != 0) {
			debug(LOG_INFO, "Email: the job queue is full, a job was dropped");
		}
	}

	if (imap_present && mailstate_mailbox_count_due(state, mac, now)) {
		queue(MAILJOB_MAC_COUNT, NULL, mac, NULL, now);
	}

	wake();
	return newly;
}

int email_login_check(const char *mac, const char *address, int *attempts_left)
{
	char reason[EMAILCHECK_ENTRY_MAX + 16];
	char lower[MAILSTATE_MAC_MAX + 1];
	time_t now = time(NULL);
	int rc;

	*attempts_left = 0;

	if (address == NULL || address[0] == '\0') {
		return 0;
	}

	mac_lower(mac, lower, sizeof(lower));
	pthread_mutex_lock(&email_mutex);

	// A device that is already blacklisted is refused first: no further attempt is counted or recorded
	if (settings.enable && state != NULL) {
		macs_refresh();

		if (operator_mac_listed(lower) || mailstate_check_login(state, lower, "", now) == MAILSTATE_LOGIN_BLACKLISTED) {
			char line[256];
			char details[512];

			snprintf(line, sizeof(line), "email-blocked, reason=blacklisted, mac=%s", lower);
			write_ndslog(NULL, line, 0);
			elog("login blocked, reason=blacklisted device, email=%s, mac=%s", address, lower);
			snprintf(details, sizeof(details), "Reason: blacklisted device\nEmail: %s\nMAC Address: %s\n", address, lower);
			event_add("blocked", details, now);
			wake();
			pthread_mutex_unlock(&email_mutex);
			return PAGES_LOGIN_BLACKLISTED;
		}
	}

	lists_refresh();
	rc = emailcheck_address(&lists, address, reason, sizeof(reason));

	if (rc == EMAILCHECK_SYNTAX) {
		char line[256];

		snprintf(line, sizeof(line), "email-blocked, reason=syntax, mac=%s", lower);
		write_ndslog(NULL, line, 0);
		elog("login refused, reason=not a good address, mac=%s", lower);
		pthread_mutex_unlock(&email_mutex);
		return PAGES_LOGIN_INVALID;
	}

	if (rc != EMAILCHECK_OK) {
		// The attempt that blacklists the device gets the blacklisted message at once
		if (blocked_attempt(lower, address, reason, attempts_left, now)) {
			pthread_mutex_unlock(&email_mutex);
			return PAGES_LOGIN_BLACKLISTED;
		}

		pthread_mutex_unlock(&email_mutex);
		return PAGES_LOGIN_EMAIL_BLOCKED;
	}

	if (!settings.enable || state == NULL) {
		pthread_mutex_unlock(&email_mutex);
		return 0;
	}

	rc = mailstate_check_login(state, lower, address, now);

	if (rc == MAILSTATE_LOGIN_BOUNCED) {
		if (blocked_attempt(lower, address, "bounced", attempts_left, now)) {
			pthread_mutex_unlock(&email_mutex);
			return PAGES_LOGIN_BLACKLISTED;
		}

		pthread_mutex_unlock(&email_mutex);
		return PAGES_LOGIN_EMAIL_BLOCKED;
	}

	pthread_mutex_unlock(&email_mutex);
	return 0;
}

int email_mac_blacklisted(const char *mac)
{
	char lower[MAILSTATE_MAC_MAX + 1];
	time_t now = time(NULL);
	int blacklisted = 0;

	if (!settings.enable || state == NULL || mac == NULL) {
		return 0;
	}

	mac_lower(mac, lower, sizeof(lower));
	pthread_mutex_lock(&email_mutex);
	macs_refresh();

	if (operator_mac_listed(lower) || mailstate_check_login(state, lower, "", now) == MAILSTATE_LOGIN_BLACKLISTED) {
		blacklisted = 1;
	}

	pthread_mutex_unlock(&email_mutex);
	return blacklisted;
}

void email_login_done(const char *mac, const char *ip, const char *address, const char *lang, const char *details, const char *client_type, const char *user_agent, const char *url)
{
	char lower[MAILSTATE_MAC_MAX + 1];
	char text[MAILSTATE_EVENT_TEXT_MAX];
	time_t now = time(NULL);
	int type;

	if (!settings.enable || state == NULL || address == NULL || address[0] == '\0') {
		return;
	}

	mac_lower(mac, lower, sizeof(lower));
	pthread_mutex_lock(&email_mutex);

	if (settings.notify) {
		snprintf(text, sizeof(text), "Login: %s\nMAC Address: %s\nIP Address: %s\nClient Type: %s\nUser Agent: %.*s\nRequested URL: %s\n",
			details != NULL ? details : "",
			lower,
			ip != NULL ? ip : "",
			client_type != NULL ? client_type : "",
			UA_MAX,
			user_agent != NULL ? user_agent : "",
			url != NULL ? url : "");
		event_add("login", text, now);
	}

	if (settings.welcome && smtp_present) {
		type = mailstate_take_welcome(state, lower, address, now);

		if (type != 0) {
			queue(type, address, lower, lang, now);
		}
	}

	wake();
	pthread_mutex_unlock(&email_mutex);
}

/* Is there a pair called name in a custom string (name= at the start or after a space)? */
static int custom_has(const char *custom, const char *name)
{
	const char *p = custom;
	size_t len = strlen(name);

	while ((p = strstr(p, name)) != NULL) {
		if ((p == custom || p[-1] == ' ') && p[len] == '=') {
			return 1;
		}

		p += len;
	}

	return 0;
}

int email_fas_check(const char *mac, const char *custom, struct email_fas_login *login, int *attempts_left)
{
	unsigned char decoded[LOGINFIELDS_CUSTOM_MAX + 64];
	size_t len = 0;
	char *text;
	int rc;

	memset(login, 0, sizeof(*login));
	*attempts_left = 0;

	if (mac == NULL || custom == NULL || custom[0] == '\0') {
		return 0;
	}

	if (codec_b64decode(custom, decoded, sizeof(decoded) - 1, &len) != 0) {
		return 0;
	}

	decoded[len] = '\0';
	text = (char *)decoded;

	// A custom string with a NUL in it is not one that a login wrote
	if (strlen(text) != len || !custom_has(text, "emailaddress")) {
		return 0;
	}

	if (loginfields_custom_value(text, "emailaddress", login->address, sizeof(login->address)) != 0) {
		char lower[MAILSTATE_MAC_MAX + 1];
		char line[256];

		mac_lower(mac, lower, sizeof(lower));
		snprintf(line, sizeof(line), "email-blocked, reason=syntax, mac=%s", lower);
		write_ndslog(NULL, line, 0);
		debug(LOG_INFO, "FAS login from [%s]: the emailaddress value cannot be read", lower);
		login->address[0] = '\0';
		return PAGES_LOGIN_INVALID;
	}

	if (login->address[0] == '\0') {
		return 0;
	}

	if (loginfields_custom_value(text, "lang", login->lang, sizeof(login->lang)) != 0) {
		login->lang[0] = '\0';
	}

	if (loginfields_custom_log(text, login->details, sizeof(login->details)) != 0) {
		snprintf(login->details, sizeof(login->details), "email=%s", login->address);
	}

	rc = email_login_check(mac, login->address, attempts_left);
	return rc;
}

/* Write the job file for j and start the helper. Called with email_mutex held. */
static int job_start(const struct mailstate_job *j, time_t now)
{
	s_config *config = config_get_config();
	struct mailjob_file *f;
	char *argv[4];
	pid_t pid = 0;
	int i;

	f = calloc(1, sizeof(*f));

	if (f == NULL) {
		return -1;
	}

	f->type = j->type;
	snprintf(f->pages, sizeof(f->pages), "%s", config->pages_dir);
	gateway_name(f->venue, sizeof(f->venue));
	snprintf(f->mac, sizeof(f->mac), "%s", j->mac);

	if (j->type == MAILJOB_WELCOME || j->type == MAILJOB_WELCOME_BACK) {
		snprintf(f->lang, sizeof(f->lang), "%s", j->lang[0] != '\0' ? j->lang : config->language);
		snprintf(f->to[0], sizeof(f->to[0]), "%s", j->address);
		f->to_count = 1;
	} else if (j->type == MAILJOB_RECORD) {
		snprintf(f->reason, sizeof(f->reason), "%s", j->lang);
		snprintf(f->to[0], sizeof(f->to[0]), "%s", j->address);
		f->to_count = 1;
	} else if (j->type == MAILJOB_DIGEST) {
		/* Room at the start for "Event count since last digest <n>" and a blank line */
		size_t reserved = 64;
		size_t events_len;
		int prefix_len;
		int n = mailstate_digest_take(state, f->body + reserved, sizeof(f->body) - reserved);

		if (n <= 0) {
			free(f);
			return -1;
		}

		prefix_len = snprintf(f->body, reserved, "Event count since last digest %d\n\n", n);

		if (prefix_len < 0 || (size_t)prefix_len >= reserved) {
			free(f);
			return -1;
		}

		events_len = strlen(f->body + reserved);
		memmove(f->body + prefix_len, f->body + reserved, events_len + 1);
		snprintf(f->subject, sizeof(f->subject), "openNDS: Event Digest for %s", f->venue);

		for (i = 0; i < settings.notify_count && i < MAILJOB_TO_MAX; i++) {
			snprintf(f->to[i], sizeof(f->to[0]), "%s", settings.notify_to[i]);
		}

		f->to_count = i;
	} else if (j->type == MAILJOB_BOUNCE_POLL || j->type == MAILJOB_MAC_COUNT) {
		if (j->type == MAILJOB_BOUNCE_POLL) {
			f->to_count = mailstate_pending_for_poll(state, now, f->to, MAILSTATE_POLL_ADDRESSES);
			mailstate_poll_started(state, now);
		}

		if (now - last_housekeeping >= HOUSEKEEPING_SECONDS) {
			f->housekeeping = 1;
			last_housekeeping = now;
		}

		if (j->type == MAILJOB_BOUNCE_POLL && f->to_count == 0 && !f->housekeeping) {
			free(f);
			return -1;
		}
	} else if (j->type == MAILJOB_FORGET) {
		if (j->address[0] != '\0') {
			snprintf(f->to[0], sizeof(f->to[0]), "%s", j->address);
			f->to_count = 1;
		}
	}

	job_number++;
	snprintf(job.path, sizeof(job.path), "%s/job-%lu", job_dir, job_number);
	unlink(job.path);

	if (mailjob_write(job.path, f) != 0) {
		debug(LOG_WARNING, "Email: cannot write the job file %s", job.path);
		elog("failed, cannot write the job file %s", job.path);
		free(f);
		return -1;
	}

	free(f);
	argv[0] = "/usr/bin/opennds";
	argv[1] = "email_job";
	argv[2] = job.path;
	argv[3] = NULL;

	if (spawn_background_pid(argv, &pid) != 0 || pid <= 0) {
		debug(LOG_WARNING, "Email: cannot start the email helper");
		elog("failed, cannot start the email helper (opennds email_job)");
		unlink(job.path);
		return -1;
	}

	job.pid = pid;
	job.type = j->type;
	job.started = now;
	snprintf(job.address, sizeof(job.address), "%s", j->address);
	snprintf(job.mac, sizeof(job.mac), "%s", j->mac);
	debug(LOG_DEBUG, "Email: started job %lu (%s), pid %d", job_number, mailjob_type_name(j->type), (int)pid);
	return 0;
}

static void job_failed(const char *reason, time_t now)
{
	jobs_failed++;
	snprintf(last_error, sizeof(last_error), "%s: %s", mailjob_type_name(job.type) != NULL ? mailjob_type_name(job.type) : "job", reason);
	last_error_time = now;
	debug(LOG_NOTICE, "Email: %s", last_error);

	if (mailstate_job_done(state, 0, now)) {
		debug(LOG_WARNING, "Email: paused for %d minutes after %d failed jobs in a row", MAILSTATE_PAUSE_SECONDS / 60, MAILSTATE_FAILS_BEFORE_PAUSE);
		elog("paused for %d minutes after %d failed jobs in a row", MAILSTATE_PAUSE_SECONDS / 60, MAILSTATE_FAILS_BEFORE_PAUSE);
	}
}

/* Apply one result line */
static void result_line(char *line, time_t now)
{
	char address[EMAILCHECK_ADDR_MAX + 1];
	char word[16];
	char log[512];
	int n;

	if (sscanf(line, "bounced %128s %15s", address, word) == 2) {
		int confirmed = strcmp(word, "confirmed") == 0;

		if (mailstate_bounce_result(state, address, 1, confirmed, now)) {
			char details[512];

			bounces_learned++;
			snprintf(log, sizeof(log), "email-bounce, email=%s, delivery_status=%s", address, confirmed ? "confirmed" : "unconfirmed");
			write_ndslog(NULL, log, 0);
			elog("bounce learned, email=%s, delivery_status=%s, the address can no longer be used to log in", address, confirmed ? "confirmed" : "unconfirmed");
			snprintf(details, sizeof(details), "Email: %s\nDelivery status report: %s\n", address, confirmed ? "yes (confirmed)" : "no (unconfirmed)");
			event_add("bounce", details, now);
		}
	} else if (sscanf(line, "count %d", &n) == 1) {
		if (mailstate_mailbox_count(state, job.mac, n, settings.blacklist_after, now)) {
			blacklisted_now(job.mac, now);
		}
	} else if (strncmp(line, "housekeeping ", 13) == 0 || strncmp(line, "deleted ", 8) == 0) {
		debug(LOG_INFO, "Email: mailbox %s", line);
	}
}

/* Has the running job ended? Called with email_mutex held. */
static void job_check(time_t now)
{
	char result_path[300];
	char line[600];
	FILE *fp;
	int ok;

	if (job.pid == 0) {
		return;
	}

	snprintf(result_path, sizeof(result_path), "%s.result", job.path);
	fp = fopen(result_path, "r");

	if (fp == NULL) {
		if (now - job.started > EMAILJOB_SECONDS + HELPER_GRACE_SECONDS) {
			if (reap_pending(job.pid)) {
				kill(job.pid, SIGTERM);
			}

			job_failed("timed out", now);
			elog("%s failed, reason=timed out, the helper was stopped", mailjob_type_name(job.type));
		} else if (!reap_pending(job.pid) && access(result_path, F_OK) != 0) {
			job_failed("the email helper ended without a result (the 40 second limit, or it could not run)", now);
			elog("%s failed, reason=the email helper ended without a result", mailjob_type_name(job.type));
		} else {
			return;
		}

		unlink(job.path);
		memset(&job, 0, sizeof(job));
		return;
	}

	ok = 0;

	if (fgets(line, sizeof(line), fp) != NULL) {
		line[strcspn(line, "\r\n")] = '\0';

		if (strcmp(line, "ok") == 0) {
			ok = 1;
		} else {
			job_failed(strncmp(line, "fail ", 5) == 0 ? line + 5 : line, now);
		}
	}

	if (ok) {
		while (fgets(line, sizeof(line), fp) != NULL) {
			line[strcspn(line, "\r\n")] = '\0';
			result_line(line, now);
		}

		if (mailstate_job_is_message(job.type)) {
			messages_sent++;
			// An email has gone: look for bounces, as soon as the cooldown allows (not for each of a burst)
			mailstate_poll_wanted(state, now);
		}

		if ((job.type == MAILJOB_WELCOME || job.type == MAILJOB_WELCOME_BACK) && settings.bounce_learn && imap_present) {
			mailstate_set_pending(state, job.address, now);
		}

		mailstate_job_done(state, 1, now);
		debug(LOG_DEBUG, "Email: job %s done", mailjob_type_name(job.type));
	}

	fclose(fp);
	unlink(result_path);
	unlink(job.path);
	memset(&job, 0, sizeof(job));
}

/* One turn of the email thread. Called with email_mutex held. */
static void email_turn(time_t now)
{
	s_config *config = config_get_config();
	struct mailstate_job j;
	int warn = 0;

	mailcfg_refresh();
	job_check(now);
	mailstate_tick(state, now);

	// Bounces are searched for after an email is sent (not more than once in 5 minutes), and slowly
	// every sessiontimeout while an address is pending. Never one search after another.
	if (settings.bounce_learn && imap_present && !mailstate_queue_has(state, MAILJOB_BOUNCE_POLL)
			&& mailstate_poll_due(state, now, mailstate_poll_period(config->sessiontimeout))) {
		queue(MAILJOB_BOUNCE_POLL, NULL, NULL, NULL, now);
	}

	if (settings.notify && settings.notify_count > 0 && smtp_present
			&& mailstate_digest_due(state, now) && !mailstate_queue_has(state, MAILJOB_DIGEST)) {
		queue(MAILJOB_DIGEST, NULL, NULL, NULL, now);
	}

	while (job.pid == 0 && mailstate_queue_next(state, now, &j)) {
		if (mailstate_job_is_message(j.type) && !mailstate_outgoing_allowed(state, now, 2 * config->maxclients, &warn)) {
			if (warn) {
				debug(LOG_WARNING, "Email: more than %d messages this hour (2 x maxclients); messages are dropped until the hour ends", 2 * config->maxclients);
				elog("warning, more than %d messages this hour (2 x maxclients): messages are dropped until the hour ends", 2 * config->maxclients);
			}

			continue;
		}

		if ((mailstate_job_is_message(j.type) && !smtp_present) || (!mailstate_job_is_message(j.type) && !imap_present)) {
			continue;
		}

		job_start(&j, now);
	}
}

static void *email_thread(void *arg)
{
	s_config *config = config_get_config();
	struct timespec timeout;
	int busy;

	(void)arg;

	while (1) {
		time_t now = time(NULL);

		pthread_mutex_lock(&email_mutex);
		email_turn(now);
		busy = job.pid != 0 || state->queue_len > 0;

		if (busy) {
			timeout.tv_sec = time(NULL) + 1;
		} else {
			timeout.tv_sec = time(NULL) + config->checkinterval;
		}

		timeout.tv_nsec = 0;
		pthread_cond_timedwait(&email_cond, &email_mutex, &timeout);
		pthread_mutex_unlock(&email_mutex);
	}

	return NULL;
}

/* Make the job folder in RAM, and remove what a last run left there */
static int job_dir_make(void)
{
	s_config *config = config_get_config();
	char parent[160];
	char path[460];
	DIR *dir;
	struct dirent *entry;

	snprintf(parent, sizeof(parent), "%s/opennds", config->tmpfsmountpoint);
	mkdir(parent, 0755);
	snprintf(job_dir, sizeof(job_dir), "%s/%s", config->tmpfsmountpoint, MAILJOB_DIR_NAME);

	if (mkdir(job_dir, 0700) != 0 && errno != EEXIST) {
		debug(LOG_ERR, "Email: cannot make %s", job_dir);
		return -1;
	}

	chmod(job_dir, 0700);

	// Job numbers start again at 1, so the files a last run left are removed
	dir = opendir(job_dir);

	if (dir != NULL) {
		while ((entry = readdir(dir)) != NULL) {
			if (strncmp(entry->d_name, "job-", 4) == 0) {
				snprintf(path, sizeof(path), "%s/%s", job_dir, entry->d_name);
				unlink(path);
			}
		}

		closedir(dir);
	}

	return 0;
}

void email_start(void)
{
	pthread_t tid;

	pthread_mutex_lock(&email_mutex);
	emailcheck_lists_init(&lists);
	lists_refresh();
	read_settings();

	if (!settings.enable) {
		pthread_mutex_unlock(&email_mutex);
		debug(LOG_INFO, "Email is off (email_enable 0): only the email block list is used");
		return;
	}

	state = calloc(1, sizeof(*state));

	if (state == NULL || job_dir_make() != 0) {
		free(state);
		state = NULL;
		settings.enable = 0;
		pthread_mutex_unlock(&email_mutex);
		debug(LOG_ERR, "Email: cannot start, email is off");
		return;
	}

	mailstate_init(state);
	macs_refresh();
	mailcfg_refresh();

	if (!mailnet_tls_available()) {
		debug(LOG_WARNING, "Email: email needs libustream-mbedtls (or -openssl or -wolfssl) and ca-bundle; nothing can be sent until one is installed");
	}

	debug(LOG_NOTICE, "Email is on: welcome %d, bounce learning %d, blacklist after %d, notify %d (%d recipients)",
		settings.welcome, settings.bounce_learn, settings.blacklist_after, settings.notify, settings.notify_count);
	elog("started, welcome=%d, bounce_learn=%d, blacklist_after=%d, notify=%d (%d recipients), smtp=%s, imap=%s",
		settings.welcome, settings.bounce_learn, settings.blacklist_after, settings.notify, settings.notify_count,
		smtp_present ? "set up" : "not set up", imap_present ? "set up" : "not set up");
	event_add("start", "openNDS started.\n", time(NULL));

	if (pthread_create(&tid, NULL, email_thread, NULL) != 0) {
		debug(LOG_ERR, "Email: cannot start the email thread, email is off");
		settings.enable = 0;
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	pthread_detach(tid);
	pthread_mutex_unlock(&email_mutex);
}

/* An operator's MAC: lower case, '-' becomes ':'. Returns 1 if it is a MAC address. */
static int mac_normalise(const char *in, char *out, size_t out_size)
{
	size_t i;

	if (strlen(in) + 1 > out_size) {
		return 0;
	}

	for (i = 0; in[i] != '\0'; i++) {
		char c = (char)tolower((unsigned char)in[i]);

		if (c == '-') {
			c = ':';
		}

		out[i] = c;
	}

	out[i] = '\0';
	return mac_ok(out);
}

/* "what" or "what,remove" (the cli joins its arguments with commas). Returns 0, or -1 if it is anything else. */
static int split_remove(const char *args, char *what, size_t what_size, int *remove)
{
	const char *comma = strchr(args, ',');
	size_t len;

	*remove = 0;

	if (comma == NULL) {
		len = strlen(args);
	} else {
		if (strcmp(comma + 1, "remove") != 0) {
			return -1;
		}

		*remove = 1;
		len = (size_t)(comma - args);
	}

	if (len == 0 || len >= what_size) {
		return -1;
	}

	memcpy(what, args, len);
	what[len] = '\0';
	return 0;
}

/* opennds blacklist: every blacklisted MAC, learned and from /etc/opennds/mac_blacklist. Called with email_mutex held. */
static void blacklist_list(FILE *fp)
{
	const struct mailstate_entry *e;
	int found = 0;
	int i;

	i = mailstate_listed_next(state, 1, 0);

	while (i >= 0) {
		e = &state->cache[i];
		fprintf(fp, "%s  learned, %d blocked attempts%s\n", e->shown, e->blocked,
			operator_mac_listed(e->shown) ? ", also in " MAC_BLACKLIST_FILE : "");
		found++;
		i = mailstate_listed_next(state, 1, i + 1);
	}

	for (i = 0; i < operator_macs.count; i++) {
		e = mailstate_lookup(state, 1, operator_macs.mac[i]);

		// Already listed as learned
		if (e != NULL && e->blacklisted && e->shown != NULL) {
			continue;
		}

		fprintf(fp, "%s  %s\n", operator_macs.mac[i], MAC_BLACKLIST_FILE);
		found++;
	}

	if (found == 0) {
		fprintf(fp, "No blacklisted MAC addresses.\n");
	} else {
		fprintf(fp, "%d blacklisted MAC address(es).\n", found);
	}
}

void email_blacklist(FILE *fp, const char *args)
{
	char what[EMAILCHECK_ADDR_MAX + 1];
	char mac[MAILSTATE_MAC_MAX + 1];
	char line[256];
	const struct mailstate_entry *e;
	int remove = 0;
	int learned;
	int in_file;
	int blocked = 0;
	int had;

	pthread_mutex_lock(&email_mutex);

	if (!settings.enable || state == NULL) {
		fprintf(fp, "Email: off (email_enable 0), so no device is blacklisted.\n");
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	macs_refresh();

	if (args == NULL || args[0] == '\0') {
		blacklist_list(fp);
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	if (split_remove(args, what, sizeof(what), &remove) != 0 || !mac_normalise(what, mac, sizeof(mac))) {
		fprintf(fp, "Not a MAC address. Usage: opennds blacklist [<mac> [remove]], with a MAC such as aa:bb:cc:dd:ee:ff\n");
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	e = mailstate_lookup(state, 1, mac);
	learned = (e != NULL && e->blacklisted);
	in_file = operator_mac_listed(mac);

	if (e != NULL) {
		blocked = e->blocked;
	}

	if (!remove) {
		if (learned) {
			fprintf(fp, "%s: blacklisted (learned, %d blocked attempts)\n", mac, blocked);
		}

		if (in_file) {
			fprintf(fp, "%s: blacklisted (listed in %s)\n", mac, MAC_BLACKLIST_FILE);
		}

		if (!learned && !in_file) {
			if (settings.blacklist_after > 0) {
				fprintf(fp, "%s: not blacklisted (%d blocked attempts, blacklisted after %d)\n", mac, blocked, settings.blacklist_after);
			} else {
				fprintf(fp, "%s: not blacklisted (%d blocked attempts, blacklisting is off: email_blacklist_after 0)\n", mac, blocked);
			}
		}

		pthread_mutex_unlock(&email_mutex);
		return;
	}

	had = mailstate_forget(state, 1, mac);
	snprintf(line, sizeof(line), "email-blacklist-remove, mac=%s", mac);
	write_ndslog(NULL, line, 0);
	elog("blacklist remove, mac=%s%s", mac, imap_present ? ", its mailbox records are being deleted" : "");

	if (learned) {
		fprintf(fp, "%s: removed from the learned blacklist (%d blocked attempts cleared)\n", mac, blocked);
	} else if (had) {
		fprintf(fp, "%s: was not blacklisted; its %d blocked attempts are cleared\n", mac, blocked);
	} else {
		fprintf(fp, "%s: not in the learned blacklist\n", mac);
	}

	if (imap_present) {
		queue(MAILJOB_FORGET, NULL, mac, NULL, time(NULL));
		fprintf(fp, "Its blocked-attempt records are being deleted from the mailbox.\n");
	}

	if (in_file) {
		fprintf(fp, "Note: %s is %s listed in %s; remove it from that file to unblock the device.\n",
			mac, (learned || had) ? "also" : "still", MAC_BLACKLIST_FILE);
	}

	pthread_mutex_unlock(&email_mutex);
}

/* opennds blocklist: the learned (bounced) addresses, and the block list counts. Called with email_mutex held. */
static void blocklist_list(FILE *fp)
{
	const struct mailstate_entry *e;
	int found = 0;
	int i;

	if (!settings.enable || state == NULL) {
		fprintf(fp, "Email: off (email_enable 0), so no addresses are learned.\n");
	} else {
		i = mailstate_listed_next(state, 0, 0);

		while (i >= 0) {
			e = &state->cache[i];
			fprintf(fp, "%s  bounced (delivery status %s), %d blocked attempts\n", e->shown,
				e->confirmed ? "confirmed" : "unconfirmed", e->blocked);
			found++;
			i = mailstate_listed_next(state, 0, i + 1);
		}

		if (found == 0) {
			fprintf(fp, "No learned blocked email addresses.\n");
		} else {
			fprintf(fp, "%d learned blocked email address(es).\n", found);
		}
	}

	fprintf(fp, "Email block list: %d entries (shipped %d, operator blocks %d, operator allows %d)\n",
		lists.total, lists.shipped.count, lists.blocked.count, lists.allowed.count);
}

void email_blocklist(FILE *fp, const char *args)
{
	char what[EMAILCHECK_ADDR_MAX + 1];
	char reason[EMAILCHECK_ENTRY_MAX + 16];
	char line[256];
	const struct mailstate_entry *e = NULL;
	int remove = 0;
	int learned;
	int rc;
	int had;
	size_t i;

	pthread_mutex_lock(&email_mutex);
	lists_refresh();

	if (args == NULL || args[0] == '\0') {
		blocklist_list(fp);
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	if (split_remove(args, what, sizeof(what), &remove) != 0) {
		fprintf(fp, "Usage: opennds blocklist [<address> [remove]]\n");
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	for (i = 0; what[i] != '\0'; i++) {
		what[i] = (char)tolower((unsigned char)what[i]);
	}

	if (!emailcheck_syntax_ok(what)) {
		fprintf(fp, "Not an email address: %s\n", what);
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	reason[0] = '\0';
	rc = emailcheck_address(&lists, what, reason, sizeof(reason));

	if (settings.enable && state != NULL) {
		e = mailstate_lookup(state, 0, what);
	}

	learned = (e != NULL && e->state == MAILSTATE_BOUNCED);

	if (!remove) {
		if (learned) {
			fprintf(fp, "%s: blocked (learned: it bounced, delivery status %s)\n", what, e->confirmed ? "confirmed" : "unconfirmed");
		}

		if (rc != EMAILCHECK_OK) {
			fprintf(fp, "%s: blocked by the block list check (%s)\n", what, reason);
		}

		if (!learned && rc == EMAILCHECK_OK) {
			fprintf(fp, "%s: not blocked\n", what);
		}

		pthread_mutex_unlock(&email_mutex);
		return;
	}

	if (!settings.enable || state == NULL) {
		fprintf(fp, "Email: off (email_enable 0), so no addresses are learned and there is nothing to remove.\n");
	} else {
		had = mailstate_forget(state, 0, what);
		snprintf(line, sizeof(line), "email-blocklist-remove, email=%s", what);
		write_ndslog(NULL, line, 0);
		elog("blocklist remove, email=%s%s", what, imap_present ? ", its mailbox records are being deleted" : "");

		if (learned) {
			fprintf(fp, "%s: removed from the learned blocked addresses\n", what);
		} else if (had) {
			fprintf(fp, "%s: was not learned as blocked; its blocked attempts are cleared\n", what);
		} else {
			fprintf(fp, "%s: not in the learned blocked addresses\n", what);
		}

		if (imap_present) {
			queue(MAILJOB_FORGET, what, NULL, NULL, time(NULL));
			fprintf(fp, "Its bounces and records are being deleted from the mailbox.\n");
		}
	}

	if (rc != EMAILCHECK_OK) {
		if (strncmp(reason, "list ", 5) == 0) {
			fprintf(fp, "Note: %s is %s blocked by the block list (%s). To allow it, add allow:%s to %s (or, if that entry is in %s, remove it there).\n",
				what, learned ? "also" : "still", reason, reason + 5, EMAILCHECK_OPERATOR_LIST, EMAILCHECK_OPERATOR_LIST);
		} else {
			fprintf(fp, "Note: %s is %s refused by the block list check (%s).\n", what, learned ? "also" : "still", reason);
		}
	}

	pthread_mutex_unlock(&email_mutex);
}

static const char *on_off(int value)
{
	return value ? "on" : "off";
}

void email_status(FILE *fp)
{
	int addresses = 0;
	int pending = 0;
	int bounced = 0;
	int macs = 0;
	int blacklisted = 0;
	time_t now = time(NULL);
	s_config *config = config_get_config();

	pthread_mutex_lock(&email_mutex);
	lists_refresh();
	fprintf(fp, "Email block list: %d entries (shipped %d, operator blocks %d, operator allows %d)\n",
		lists.total, lists.shipped.count, lists.blocked.count, lists.allowed.count);

	if (!settings.enable || state == NULL) {
		fprintf(fp, "Email: off (email_enable 0)\n");
		pthread_mutex_unlock(&email_mutex);
		return;
	}

	mailcfg_refresh();
	macs_refresh();
	mailstate_counts(state, &addresses, &pending, &bounced, &macs, &blacklisted);
	fprintf(fp, "Email: on\n");
	fprintf(fp, "  welcome %s, bounce learning %s, blacklist after %d%s, notify %s (%d recipients)\n",
		on_off(settings.welcome), on_off(settings.bounce_learn), settings.blacklist_after,
		settings.blacklist_after > 0 ? "" : " (off)", on_off(settings.notify), settings.notify_count);
	fprintf(fp, "  %s: smtp %s, imap %s%s\n", MAILCFG_PATH, smtp_present ? "set up" : "not set up",
		imap_present ? "set up" : "not set up", cfg_mode_warned ? " (WARNING: readable by other users, use chmod 600)" : "");
	fprintf(fp, "  TLS library: %s\n", mailnet_tls_available() ? "found" : "missing (install libustream-mbedtls and ca-bundle)");
	fprintf(fp, "  Cache: %d addresses (%d pending, %d bounced), %d MACs (%d blacklisted); %s: %d MACs\n",
		addresses, pending, bounced, macs, blacklisted, MAC_BLACKLIST_FILE, operator_macs.count);
	fprintf(fp, "  Queue: %d jobs (%d dropped)", state->queue_len, state->queue_dropped);

	if (job.pid != 0) {
		fprintf(fp, ", running: %s for %ld s\n", mailjob_type_name(job.type), (long)(now - job.started));
	} else {
		fprintf(fp, ", nothing running\n");
	}

	if (mailstate_paused(state, now) > 0) {
		fprintf(fp, "  Paused for %d s after failed jobs\n", mailstate_paused(state, now));
	}

	fprintf(fp, "  Messages this hour: %d (limit %d, dropped %d)\n", state->hour_sent, 2 * config->maxclients, state->hour_dropped);
	fprintf(fp, "  Messages sent: %lu, failed jobs: %lu, bounces learned: %lu\n", messages_sent, jobs_failed, bounces_learned);
	fprintf(fp, "  Digest: %d events waiting\n", state->event_count);

	if (last_error_time > 0) {
		char when[64];

		utc_now(last_error_time, when, sizeof(when));
		fprintf(fp, "  Last error: %s (%s)\n", last_error, when);
	}

	pthread_mutex_unlock(&email_mutex);
}

static void json_text(FILE *fp, const char *key, const char *value, int comma)
{
	fprintf(fp, "    \"%s\":", key);
	json_write_string(fp, value);
	fputs(comma ? ",\n" : "\n", fp);
}

static void json_number(FILE *fp, const char *key, unsigned long value, int comma)
{
	char text[32];

	snprintf(text, sizeof(text), "%lu", value);
	json_text(fp, key, text, comma);
}

void email_status_json(FILE *fp, int comma)
{
	int addresses = 0;
	int pending = 0;
	int bounced = 0;
	int macs = 0;
	int blacklisted = 0;

	pthread_mutex_lock(&email_mutex);
	fprintf(fp, "  \"email\":{\n");
	json_number(fp, "blocklist_entries", (unsigned long)lists.total, 1);

	if (!settings.enable || state == NULL) {
		json_text(fp, "enabled", "no", 0);
	} else {
		mailstate_counts(state, &addresses, &pending, &bounced, &macs, &blacklisted);
		json_text(fp, "enabled", "yes", 1);
		json_text(fp, "smtp", smtp_present ? "set up" : "not set up", 1);
		json_text(fp, "imap", imap_present ? "set up" : "not set up", 1);
		json_number(fp, "queue", (unsigned long)state->queue_len, 1);
		json_number(fp, "pending", (unsigned long)pending, 1);
		json_number(fp, "bounced", (unsigned long)bounced, 1);
		json_number(fp, "blacklisted", (unsigned long)blacklisted, 1);
		json_number(fp, "sent", (unsigned long)messages_sent, 1);
		json_number(fp, "failed", (unsigned long)jobs_failed, 1);
		json_text(fp, "last_error", last_error, 0);
	}

	fprintf(fp, "  }%s\n", comma ? "," : "");
	pthread_mutex_unlock(&email_mutex);
}
