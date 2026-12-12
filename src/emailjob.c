/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file emailjob.c
    @brief The email helper: "opennds email_job <job file>" and "opennds email_test <address>"
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    One helper runs one job: it reads /etc/config/opennds_email itself (the job file never holds a
    password), talks to the mail server over TLS, writes "<job file>.result" and ends. alarm()
    ends it after EMAILJOB_SECONDS whatever the server does.
*/

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "emailjob.h"
#include "lib/crypto.h"
#include "lib/emailcheck.h"
#include "lib/imap.h"
#include "lib/mailcfg.h"
#include "lib/mailio.h"
#include "lib/mailjob.h"
#include "lib/mailnet.h"
#include "lib/pages.h"
#include "lib/smtp.h"

#define WELCOME_TEXT_MAX 2048
#define WELCOME_FILE "/etc/opennds/email_welcome.txt"
#define WELCOME_BACK_FILE "/etc/opennds/email_welcome_back.txt"
#define HOUSEKEEPING_DAYS 90
#define HOUSEKEEPING_WINDOW_DAYS 30

static emailjob_log_fn job_log = NULL;
static emailjob_event_fn event_log = NULL;
static int print_steps = 0;

void emailjob_set_event_log(emailjob_event_fn event)
{
	event_log = event;
}

/* One line of the email log. A password is never in what is passed here. */
static void event(const char *format, ...)
{
	char text[700];
	va_list ap;

	if (event_log == NULL) {
		return;
	}

	va_start(ap, format);
	vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);
	event_log(text);
}

static void say(const char *type, const char *text)
{
	if (job_log != NULL) {
		job_log(type, text);
	}

	if (print_steps) {
		printf("%s\n", text);
	}
}

static void trace_line(const char *direction, const char *line)
{
	char text[1100];

	snprintf(text, sizeof(text), "email: %s %s", direction, line);

	if (job_log != NULL) {
		job_log("debug", text);
	}

	if (print_steps) {
		printf("%s\n", text);
	}
}

static void warn_config(const char *text)
{
	char line[512];

	snprintf(line, sizeof(line), "email: %s", text);
	say("warn", line);
}

/* Read a small text file (the operator's welcome text). Returns 0, or -1 if there is none. */
static int read_small_file(const char *path, char *out, size_t out_size)
{
	FILE *fp;
	size_t n;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	n = fread(out, 1, out_size - 1, fp);
	fclose(fp);
	out[n] = '\0';

	if (n == 0) {
		return -1;
	}

	return 0;
}

/* Send one message with the smtp section. Returns 0, or -1 with the reason in err. */
static int send_message(const struct mailcfg *cfg, const char *const *to, int to_count, const char *subject, const char *body, const char *declared, char *err, size_t err_size)
{
	struct smtp_message msg;
	struct smtp_params params;
	struct mailnet *net;
	struct mailio io;
	unsigned char unique[16];
	char message_id[256];
	char *message;
	int len;
	int rc;
	int i;

	if (to_count < 1 || to_count > SMTP_TO_MAX) {
		snprintf(err, err_size, "no recipient");
		return -1;
	}

	message = malloc(SMTP_MESSAGE_MAX + 1);

	if (message == NULL) {
		snprintf(err, err_size, "out of memory");
		return -1;
	}

	if (crypto_random(unique, sizeof(unique)) != 0) {
		memset(unique, 0, sizeof(unique));
	}

	memset(&msg, 0, sizeof(msg));
	memset(&params, 0, sizeof(params));
	msg.from = cfg->smtp.from;
	msg.subject = subject;
	msg.body = body;
	msg.declared = declared;
	msg.date = time(NULL);
	smtp_message_id(to[0], cfg->smtp.host, msg.date, unique, sizeof(unique), message_id, sizeof(message_id));
	msg.message_id = message_id;

	for (i = 0; i < to_count; i++) {
		msg.to[i] = to[i];
		params.to[i] = to[i];
	}

	msg.to_count = to_count;
	params.to_count = to_count;
	params.starttls = cfg->smtp.starttls;
	params.user = cfg->smtp.user;
	params.password = cfg->smtp.password;
	params.from = cfg->smtp.from;
	len = smtp_build_message(&msg, message, SMTP_MESSAGE_MAX + 1);

	if (len < 0) {
		snprintf(err, err_size, "the message cannot be built (an address is not good, or it is too long)");
		free(message);
		return -1;
	}

	net = mailnet_connect(cfg->smtp.host, cfg->smtp.port, !cfg->smtp.starttls, err, err_size);

	if (net == NULL) {
		free(message);
		return -1;
	}

	mailnet_io(net, &io);
	rc = smtp_send(&io, &params, message, err, err_size);
	mailnet_close(net);
	crypto_wipe(message, SMTP_MESSAGE_MAX + 1);
	free(message);
	return rc;
}

/* The welcome or welcome-back message, in the visitor's language */
static int job_welcome(const struct mailcfg *cfg, const struct mailjob_file *job, char *err, size_t err_size)
{
	struct pages_dict strings;
	const char *subject_key = "mail.welcome.subject";
	const char *body_key = "mail.welcome.body";
	const char *file = WELCOME_FILE;
	const char *template;
	const char *to[1];
	char *args[2];
	char operator_text[WELCOME_TEXT_MAX + 1];
	char *subject;
	char *body;
	int rc;

	if (job->to_count != 1) {
		snprintf(err, err_size, "no address");
		return -1;
	}

	if (job->type == MAILJOB_WELCOME_BACK) {
		subject_key = "mail.welcome_back.subject";
		body_key = "mail.welcome_back.body";
		file = WELCOME_BACK_FILE;
	}

	pages_dict_init(&strings);

	if (pages_load_language_from(job->pages[0] != '\0' ? job->pages : PAGES_DIR_DEFAULT, PAGES_OPERATOR_LANG_DIR, job->lang[0] != '\0' ? job->lang : "en", &strings) != 0) {
		pages_dict_free(&strings);
		snprintf(err, err_size, "the language files cannot be read");
		return -1;
	}

	args[0] = (char *)job->venue;
	args[1] = (char *)job->to[0];
	template = pages_dict_get(&strings, subject_key);

	if (template == NULL) {
		template = "Welcome to %1";
	}

	subject = pages_format(template, args, 2);

	if (read_small_file(file, operator_text, sizeof(operator_text)) == 0) {
		template = operator_text;
	} else {
		template = pages_dict_get(&strings, body_key);
	}

	if (template == NULL) {
		template = "Welcome to %1.\n\nEmail: %2\n";
	}

	body = pages_format(template, args, 2);
	pages_dict_free(&strings);

	if (subject == NULL || body == NULL) {
		free(subject);
		free(body);
		snprintf(err, err_size, "out of memory");
		return -1;
	}

	to[0] = job->to[0];
	rc = send_message(cfg, to, 1, subject, body, job->to[0], err, err_size);
	free(subject);
	free(body);
	return rc;
}

/* The operator digest, built by the daemon */
static int job_digest(const struct mailcfg *cfg, const struct mailjob_file *job, char *err, size_t err_size)
{
	const char *to[MAILJOB_TO_MAX];
	int i;

	for (i = 0; i < job->to_count; i++) {
		to[i] = job->to[i];
	}

	return send_message(cfg, to, job->to_count, job->subject, job->body, NULL, err, err_size);
}

/* The record of a blocked attempt: a message from the portal address to itself (section 16.7 C) */
static int job_record(const struct mailcfg *cfg, const struct mailjob_file *job, char *err, size_t err_size)
{
	char subject[256];
	char body[1024];
	char when[64];
	const char *to[1];
	time_t now = time(NULL);
	struct tm tm;

	if (job->to_count != 1 || job->mac[0] == '\0') {
		snprintf(err, err_size, "no address or MAC");
		return -1;
	}

	gmtime_r(&now, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S UTC", &tm);
	snprintf(subject, sizeof(subject), "%s at %s", IMAP_RECORD_SUBJECT, job->venue);
	snprintf(body, sizeof(body),
		"The following log was generated by a blocked login attempt to the WiFi Hotspot:\n"
		"\n"
		"Date and Time: %s\n"
		"Reason: %s\n"
		"Email: %s\n"
		"MAC Address: %s\n"
		"Gateway: %s\n",
		when,
		job->reason,
		job->to[0],
		job->mac,
		job->venue);
	to[0] = cfg->smtp.from;
	return send_message(cfg, to, 1, subject, body, NULL, err, err_size);
}

/* Open the mailbox. Returns the connection, or NULL with the reason in err. */
static struct mailnet *mailbox_open(const struct mailcfg *cfg, struct imap_session *session, struct mailio *io, char *err, size_t err_size)
{
	struct mailnet *net;

	net = mailnet_connect(cfg->imap.host, cfg->imap.port, !cfg->imap.starttls, err, err_size);

	if (net == NULL) {
		return NULL;
	}

	mailnet_io(net, io);

	if (imap_open(session, io, cfg->imap.starttls, cfg->imap.user, cfg->imap.password, cfg->imap.folder, err, err_size) != 0) {
		mailnet_close(net);
		return NULL;
	}

	return net;
}

static void mailbox_close(struct imap_session *session, struct mailnet *net)
{
	imap_logout(session);
	mailnet_close(net);
}

/* Search and delete. deleted gets how many were flagged. Returns 0 or -1. */
static int search_and_delete(struct imap_session *session, const char *criteria, int *deleted, int *expunged, char *err, size_t err_size)
{
	unsigned long *uids;
	int count = 0;
	int rc;

	uids = calloc(IMAP_UIDS_MAX, sizeof(*uids));

	if (uids == NULL) {
		snprintf(err, err_size, "out of memory");
		return -1;
	}

	rc = imap_search(session, criteria, uids, IMAP_UIDS_MAX, &count, err, err_size);

	if (rc == 0 && count > 0) {
		rc = imap_delete(session, uids, count, expunged, err, err_size);

		if (rc == 0) {
			*deleted += count;
		}
	}

	free(uids);
	return rc;
}

/* Bounce search for the pending addresses, and the daily housekeeping */
static int job_bounce_poll(const struct mailcfg *cfg, const struct mailjob_file *job, char *result, size_t result_size, char *err, size_t err_size)
{
	struct imap_session session;
	struct mailio io;
	struct mailnet *net;
	unsigned long uids[IMAP_UIDS_MAX];
	char criteria[1024];
	char line[256];
	size_t used;
	int count;
	int i;

	net = mailbox_open(cfg, &session, &io, err, err_size);

	if (net == NULL) {
		return -1;
	}

	used = strlen(result);

	for (i = 0; i < job->to_count; i++) {
		count = 0;

		if (imap_bounce_criteria(job->to[i], 0, criteria, sizeof(criteria)) != 0
				|| imap_search(&session, criteria, uids, IMAP_UIDS_MAX, &count, err, err_size) != 0) {
			mailbox_close(&session, net);
			return -1;
		}

		if (count == 0) {
			snprintf(line, sizeof(line), "clear %s\n", job->to[i]);
		} else {
			int confirmed = 0;

			if (imap_bounce_criteria(job->to[i], 1, criteria, sizeof(criteria)) == 0
					&& imap_search(&session, criteria, uids, IMAP_UIDS_MAX, &confirmed, err, err_size) != 0) {
				mailbox_close(&session, net);
				return -1;
			}

			snprintf(line, sizeof(line), "bounced %s %s\n", job->to[i], confirmed > 0 ? "confirmed" : "unconfirmed");
		}

		if (used + strlen(line) < result_size) {
			strcat(result + used, line);
			used += strlen(line);
		}
	}

	if (job->housekeeping) {
		int deleted = 0;
		int expunged = 0;

		if (imap_housekeeping_criteria(time(NULL), HOUSEKEEPING_DAYS, HOUSEKEEPING_WINDOW_DAYS, criteria, sizeof(criteria)) == 0
				&& search_and_delete(&session, criteria, &deleted, &expunged, err, err_size) == 0) {
			snprintf(line, sizeof(line), "housekeeping %d %s\n", deleted, expunged ? "expunged" : "flagged");
		} else {
			snprintf(line, sizeof(line), "housekeeping failed\n");
		}

		if (used + strlen(line) < result_size) {
			strcat(result + used, line);
			used += strlen(line);
		}
	}

	mailbox_close(&session, net);
	return 0;
}

/* Count the blocked-attempt records of a MAC in the mailbox */
static int job_mac_count(const struct mailcfg *cfg, const struct mailjob_file *job, char *result, size_t result_size, char *err, size_t err_size)
{
	struct imap_session session;
	struct mailio io;
	struct mailnet *net;
	unsigned long uids[IMAP_UIDS_MAX];
	char criteria[256];
	int count = 0;
	int rc;

	if (imap_record_mac_criteria(job->mac, criteria, sizeof(criteria)) != 0) {
		snprintf(err, err_size, "the MAC is not good");
		return -1;
	}

	net = mailbox_open(cfg, &session, &io, err, err_size);

	if (net == NULL) {
		return -1;
	}

	rc = imap_search(&session, criteria, uids, IMAP_UIDS_MAX, &count, err, err_size);
	mailbox_close(&session, net);

	if (rc == 0) {
		snprintf(result + strlen(result), result_size - strlen(result), "count %d\n", count);
	}

	return rc;
}

/* Delete the records (and, for an address, its bounces) from the mailbox */
static int job_forget(const struct mailcfg *cfg, const struct mailjob_file *job, char *result, size_t result_size, char *err, size_t err_size)
{
	struct imap_session session;
	struct mailio io;
	struct mailnet *net;
	char criteria[1024];
	int deleted = 0;
	int expunged = 0;
	int rc = 0;

	net = mailbox_open(cfg, &session, &io, err, err_size);

	if (net == NULL) {
		return -1;
	}

	if (job->to_count == 1) {
		if (imap_record_email_criteria(job->to[0], criteria, sizeof(criteria)) == 0) {
			rc = search_and_delete(&session, criteria, &deleted, &expunged, err, err_size);
		}

		if (rc == 0 && imap_bounce_criteria(job->to[0], 0, criteria, sizeof(criteria)) == 0) {
			rc = search_and_delete(&session, criteria, &deleted, &expunged, err, err_size);
		}
	} else if (job->mac[0] != '\0') {
		if (imap_record_mac_criteria(job->mac, criteria, sizeof(criteria)) == 0) {
			rc = search_and_delete(&session, criteria, &deleted, &expunged, err, err_size);
		}
	}

	mailbox_close(&session, net);

	if (rc == 0) {
		snprintf(result + strlen(result), result_size - strlen(result), "deleted %d %s\n", deleted, expunged ? "expunged" : "flagged");
	}

	return rc;
}

/* The email log line for a job that has ended */
static void log_job_result(const struct mailjob_file *job, const char *name, int ok, const char *result, const char *err)
{
	char who[EMAILCHECK_ADDR_MAX + 40];
	const char *line;

	who[0] = '\0';

	if (job->type == MAILJOB_DIGEST) {
		snprintf(who, sizeof(who), ", to=%d recipients, subject=%.100s", job->to_count, job->subject);
	} else if (job->type == MAILJOB_BOUNCE_POLL) {
		snprintf(who, sizeof(who), ", addresses=%d", job->to_count);
	} else if (job->to_count > 0) {
		snprintf(who, sizeof(who), ", email=%s", job->to[0]);
	}

	if (job->mac[0] != '\0') {
		size_t used = strlen(who);

		snprintf(who + used, sizeof(who) - used, ", mac=%s", job->mac);
	}

	if (!ok) {
		event("%s failed%s, reason=%s", name, who, err);
		return;
	}

	event("%s done%s", name, who);
	line = result;

	// What the mailbox said: "bounced a@b confirmed", "clear a@b", "count 3", "deleted 2 expunged", "housekeeping 4 expunged"
	while (line != NULL && line[0] != '\0') {
		const char *end = strchr(line, '\n');
		int len = end != NULL ? (int)(end - line) : (int)strlen(line);

		event("%s result: %.*s", name, len, line);

		if (end == NULL) {
			break;
		}

		line = end + 1;
	}
}

int emailjob_run(const char *job_path, emailjob_log_fn log, int trace)
{
	struct mailjob_file *job;
	struct mailcfg cfg;
	char result_path[512];
	char result[2048];
	char err[512];
	char text[1024];
	const char *name;
	int rc = -1;

	alarm(EMAILJOB_SECONDS);
	job_log = log;
	print_steps = 0;

	if (trace) {
		mailnet_set_trace(trace_line);
	}

	if (snprintf(result_path, sizeof(result_path), "%s.result", job_path) >= (int)sizeof(result_path)) {
		return 1;
	}

	job = calloc(1, sizeof(*job));

	if (job == NULL) {
		return 1;
	}

	result[0] = '\0';
	err[0] = '\0';

	if (mailjob_read(job_path, job) != 0) {
		snprintf(err, sizeof(err), "the job file cannot be read");
	} else if (mailcfg_load(&cfg, warn_config) != 0) {
		snprintf(err, sizeof(err), "%s cannot be read", MAILCFG_PATH);
	} else if (mailstate_job_is_message(job->type) && !cfg.smtp.present) {
		snprintf(err, sizeof(err), "there is no smtp section in %s", MAILCFG_PATH);
	} else if (!mailstate_job_is_message(job->type) && !cfg.imap.present) {
		snprintf(err, sizeof(err), "there is no imap section in %s", MAILCFG_PATH);
	} else if (job->type == MAILJOB_WELCOME || job->type == MAILJOB_WELCOME_BACK) {
		rc = job_welcome(&cfg, job, err, sizeof(err));
	} else if (job->type == MAILJOB_DIGEST) {
		rc = job_digest(&cfg, job, err, sizeof(err));
	} else if (job->type == MAILJOB_RECORD) {
		rc = job_record(&cfg, job, err, sizeof(err));
	} else if (job->type == MAILJOB_BOUNCE_POLL) {
		rc = job_bounce_poll(&cfg, job, result, sizeof(result), err, sizeof(err));
	} else if (job->type == MAILJOB_MAC_COUNT) {
		rc = job_mac_count(&cfg, job, result, sizeof(result), err, sizeof(err));
	} else if (job->type == MAILJOB_FORGET) {
		rc = job_forget(&cfg, job, result, sizeof(result), err, sizeof(err));
	} else {
		snprintf(err, sizeof(err), "unknown job");
	}

	mailcfg_wipe(&cfg);
	name = mailjob_type_name(job->type);

	if (name == NULL) {
		name = "job";
	}

	log_job_result(job, name, rc == 0, result, err);

	if (rc == 0) {
		char out[2100];

		snprintf(out, sizeof(out), "ok\n%s", result);
		mailjob_write_result(result_path, out);
	} else {
		char out[600];

		snprintf(out, sizeof(out), "fail %s\n", err);
		mailjob_write_result(result_path, out);
		snprintf(text, sizeof(text), "email: %s failed: %s", name, err);
		say("warn", text);
	}

	unlink(job_path);
	free(job);

	if (rc == 0) {
		return 0;
	}

	return 1;
}

int emailjob_test(const char *address, const char *venue, emailjob_log_fn log, int trace)
{
	struct mailcfg cfg;
	struct imap_session session;
	struct mailio io;
	struct mailnet *net;
	unsigned int mode = 0;
	const char *to[1];
	char subject[256];
	char body[512];
	char err[512];
	int failed = 0;

	alarm(2 * EMAILJOB_SECONDS);
	job_log = log;
	print_steps = 1;

	if (trace) {
		mailnet_set_trace(trace_line);
	}

	if (!emailcheck_syntax_ok(address)) {
		printf("Not a good address: %s\n", address);
		return 1;
	}

	if (!mailnet_tls_available()) {
		printf("Email needs libustream-mbedtls (or -openssl or -wolfssl) and ca-bundle\n");
		event("email_test: failed, reason=%s", "no TLS library (libustream-mbedtls, -openssl or -wolfssl, and ca-bundle)");
		return 1;
	}

	if (mailcfg_mode_open(MAILCFG_PATH, &mode) == 1) {
		printf("Warning: %s can be read by other users (mode %03o); it should be 600\n", MAILCFG_PATH, mode);
	}

	if (mailcfg_load(&cfg, warn_config) != 0) {
		printf("%s cannot be read\n", MAILCFG_PATH);
		event("email_test: failed, reason=%s cannot be read", MAILCFG_PATH);
		return 1;
	}

	if (!cfg.smtp.present) {
		printf("There is no smtp section in %s\n", MAILCFG_PATH);
		mailcfg_wipe(&cfg);
		event("email_test: failed, reason=%s", "there is no smtp section");
		return 1;
	}

	snprintf(subject, sizeof(subject), "openNDS test message from %s", venue);
	snprintf(body, sizeof(body),
		"This is a test message from openNDS at %s.\n"
		"\n"
		"If it arrived, the smtp section of %s works.\n",
		venue,
		MAILCFG_PATH);
	to[0] = address;
	printf("Sending a test message to %s with %s port %d (%s)\n", address, cfg.smtp.host, cfg.smtp.port, cfg.smtp.starttls ? "STARTTLS" : "TLS");

	if (send_message(&cfg, to, 1, subject, body, NULL, err, sizeof(err)) == 0) {
		printf("SMTP: the server took the message\n");
		event("email_test: smtp done, email=%s, server=%s:%d", address, cfg.smtp.host, cfg.smtp.port);
	} else {
		printf("SMTP failed: %s\n", err);
		event("email_test: smtp failed, email=%s, server=%s:%d, reason=%s", address, cfg.smtp.host, cfg.smtp.port, err);
		failed = 1;
	}

	if (cfg.imap.present) {
		printf("Logging in to the mailbox with %s port %d (%s), folder %s\n", cfg.imap.host, cfg.imap.port, cfg.imap.starttls ? "STARTTLS" : "TLS", cfg.imap.folder);
		net = mailbox_open(&cfg, &session, &io, err, sizeof(err));

		if (net != NULL) {
			printf("IMAP: logged in and the folder was selected%s\n", (session.caps & IMAP_CAP_UIDPLUS) ? " (UIDPLUS: yes)" : " (UIDPLUS: no, records are flagged but not expunged)");
			mailbox_close(&session, net);
			event("email_test: imap done, server=%s:%d", cfg.imap.host, cfg.imap.port);
		} else {
			printf("IMAP failed: %s\n", err);
			event("email_test: imap failed, server=%s:%d, reason=%s", cfg.imap.host, cfg.imap.port, err);
			failed = 1;
		}
	} else {
		if (cfg.imap.section) {
			printf("The imap section in %s cannot be used (see the warnings above, or it has no host and the smtp section has none to use): bounce learning and mailbox records cannot be used\n", MAILCFG_PATH);
		} else {
			printf("There is no imap section in %s: bounce learning and mailbox records cannot be used\n", MAILCFG_PATH);
		}
	}

	mailcfg_wipe(&cfg);
	return failed;
}
