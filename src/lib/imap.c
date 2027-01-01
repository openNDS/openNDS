/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file imap.c
    @brief A small IMAP client: log in, search the mailbox, delete messages
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "codec.h"
#include "crypto.h"
#include "imap.h"

/* The bounce senders: the old portal's postmaster and "mail delivery", and mailer-daemon */
#define IMAP_BOUNCE_FROM "OR FROM \"postmaster\" OR FROM \"mailer-daemon\" FROM \"mail delivery\""

int imap_quote(const char *text, char *out, size_t out_size)
{
	size_t i;
	size_t j = 0;

	if (text == NULL || out_size < 3) {
		return -1;
	}

	out[j] = '"';
	j++;

	for (i = 0; text[i] != '\0'; i++) {
		unsigned char c = (unsigned char)text[i];

		if (c < 0x20 || c > 0x7e) {
			return -1;
		}

		if (c == '"' || c == '\\') {
			if (j + 1 >= out_size) {
				return -1;
			}

			out[j] = '\\';
			j++;
		}

		if (j + 1 >= out_size) {
			return -1;
		}

		out[j] = (char)c;
		j++;
	}

	if (j + 2 > out_size) {
		return -1;
	}

	out[j] = '"';
	j++;
	out[j] = '\0';
	return 0;
}

/* Is word one of the space separated words of list (not case sensitive)? */
static int has_word(const char *list, const char *word)
{
	size_t len = strlen(word);
	const char *p = list;

	while (*p != '\0') {
		while (*p == ' ') {
			p++;
		}

		if (strncasecmp(p, word, len) == 0 && (p[len] == '\0' || p[len] == ' ' || p[len] == ']')) {
			return 1;
		}

		while (*p != '\0' && *p != ' ') {
			p++;
		}
	}

	return 0;
}

int imap_caps(const char *list)
{
	int caps = 0;

	if (list == NULL) {
		return 0;
	}

	if (has_word(list, "STARTTLS")) {
		caps |= IMAP_CAP_STARTTLS;
	}

	if (has_word(list, "LOGINDISABLED")) {
		caps |= IMAP_CAP_LOGINDISABLED;
	}

	if (has_word(list, "AUTH=PLAIN")) {
		caps |= IMAP_CAP_AUTH_PLAIN;
	}

	if (has_word(list, "UIDPLUS")) {
		caps |= IMAP_CAP_UIDPLUS;
	}

	if (has_word(list, "IMAP4rev1") || has_word(list, "IMAP4rev2")) {
		caps |= IMAP_CAP_IMAP4REV1;
	}

	return caps;
}

int imap_tagged_status(const char *line, const char *tag)
{
	size_t len = strlen(tag);
	const char *p;

	if (strncmp(line, tag, len) != 0 || line[len] != ' ') {
		return -1;
	}

	p = line + len + 1;

	if (strncasecmp(p, "OK", 2) == 0 && (p[2] == ' ' || p[2] == '\0')) {
		return IMAP_OK;
	}

	if (strncasecmp(p, "NO", 2) == 0 && (p[2] == ' ' || p[2] == '\0')) {
		return IMAP_NO;
	}

	return IMAP_BAD;
}

int imap_parse_search(const char *line, unsigned long *uids, int max, int *count)
{
	const char *p;

	if (strncasecmp(line, "* SEARCH", 8) != 0 || (line[8] != '\0' && line[8] != ' ')) {
		return 0;
	}

	p = line + 8;

	while (*p != '\0') {
		unsigned long value = 0;
		int digits = 0;

		while (*p == ' ') {
			p++;
		}

		if (*p == '\0') {
			break;
		}

		// A modifier such as (MODSEQ 123) ends the list
		if (*p == '(') {
			break;
		}

		while (isdigit((unsigned char)*p)) {
			if (digits >= 10) {
				return -1;
			}

			value = value * 10 + (unsigned long)(*p - '0');
			digits++;
			p++;
		}

		if (digits == 0 || (*p != ' ' && *p != '\0') || value == 0) {
			return -1;
		}

		if (*count < max) {
			uids[*count] = value;
			(*count)++;
		}
	}

	return 1;
}

int imap_bounce_criteria(const char *address, int confirmed, char *out, size_t out_size)
{
	char quoted[300];
	int n;

	if (imap_quote(address, quoted, sizeof(quoted)) != 0) {
		return -1;
	}

	if (confirmed) {
		n = snprintf(out, out_size, IMAP_BOUNCE_FROM " BODY %s HEADER Content-Type \"delivery-status\"", quoted);
	} else {
		n = snprintf(out, out_size, IMAP_BOUNCE_FROM " BODY %s", quoted);
	}

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

static int record_criteria(const char *label, const char *value, char *out, size_t out_size)
{
	char text[300];
	char quoted[700];
	int n;

	n = snprintf(text, sizeof(text), "%s: %s", label, value);

	if (n < 0 || (size_t)n >= sizeof(text)) {
		return -1;
	}

	if (imap_quote(text, quoted, sizeof(quoted)) != 0) {
		return -1;
	}

	n = snprintf(out, out_size, "SUBJECT \"" IMAP_RECORD_SUBJECT "\" BODY %s", quoted);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int imap_record_email_criteria(const char *address, char *out, size_t out_size)
{
	return record_criteria("Email", address, out, out_size);
}

int imap_record_mac_criteria(const char *mac, char *out, size_t out_size)
{
	return record_criteria("MAC Address", mac, out, out_size);
}

static void imap_date(time_t when, char *out, size_t out_size)
{
	static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	struct tm tm;

	gmtime_r(&when, &tm);
	snprintf(out, out_size, "%d-%s-%04d", tm.tm_mday, months[tm.tm_mon], tm.tm_year + 1900);
}

int imap_housekeeping_criteria(time_t now, int days_old, int window_days, char *out, size_t out_size)
{
	char before[32];
	char since[32];
	int n;

	imap_date(now - (time_t)days_old * 86400, before, sizeof(before));
	imap_date(now - (time_t)(days_old + window_days) * 86400, since, sizeof(since));
	n = snprintf(out, out_size, "BEFORE %s SINCE %s OR SUBJECT \"" IMAP_RECORD_SUBJECT "\" " IMAP_BOUNCE_FROM, before, since);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int imap_uid_set(const unsigned long *uids, int start, int count, char *out, size_t out_size)
{
	int put = 0;
	size_t used = 0;
	int i;

	if (out_size == 0) {
		return 0;
	}

	out[0] = '\0';

	for (i = start; i < count; i++) {
		char number[24];
		int n;

		n = snprintf(number, sizeof(number), "%s%lu", put > 0 ? "," : "", uids[i]);

		if (used + (size_t)n + 1 > out_size) {
			break;
		}

		memcpy(out + used, number, (size_t)n + 1);
		used += (size_t)n;
		put++;
	}

	return put;
}

/*
 * Send "<tag> command" and read to the tagged reply. Untagged CAPABILITY lines update s->caps and
 * SEARCH lines go to uids (if not NULL). Returns the status of the tagged reply, or -1 with err set.
 */
static int run(struct imap_session *s, const char *command, const char *shown, unsigned long *uids, int max, int *count, char *last, size_t last_size, char *err, size_t err_size)
{
	char tag[16];
	char line[MAILIO_SEARCH_LINE_MAX + 2];
	char full[1200];
	char full_shown[256];
	int lines = 0;

	s->tag++;
	snprintf(tag, sizeof(tag), "n%u", s->tag);
	snprintf(full, sizeof(full), "%s %s", tag, command);

	if (shown != NULL) {
		snprintf(full_shown, sizeof(full_shown), "%s %s", tag, shown);
	}

	if (s->io->write_line(s->io->ctx, full, shown != NULL ? full_shown : NULL) != 0) {
		crypto_wipe(full, sizeof(full));
		snprintf(err, err_size, "the connection failed");
		return -1;
	}

	crypto_wipe(full, sizeof(full));

	for (;;) {
		int status;

		if (s->io->read_line(s->io->ctx, line, sizeof(line), err, err_size) != 0) {
			return -1;
		}

		lines++;

		if (lines > 10000) {
			snprintf(err, err_size, "the server sent too long a reply");
			return -1;
		}

		status = imap_tagged_status(line, tag);

		if (status >= 0) {
			if (last != NULL) {
				snprintf(last, last_size, "%.1000s", line);
			}

			return status;
		}

		if (strncasecmp(line, "* CAPABILITY ", 13) == 0) {
			s->caps = imap_caps(line + 13);
		}

		if (strncasecmp(line, "* BYE", 5) == 0) {
			snprintf(err, err_size, "the server closed the session: %.120s", line);
			return -1;
		}

		if (uids != NULL && imap_parse_search(line, uids, max, count) < 0) {
			snprintf(err, err_size, "the server sent a SEARCH reply that is not well formed");
			return -1;
		}
	}
}

static int run_ok(struct imap_session *s, const char *command, const char *shown, const char *step, char *err, size_t err_size)
{
	char last[MAILIO_LINE_MAX + 2];
	char reason[160];
	int status;

	status = run(s, command, shown, NULL, 0, NULL, last, sizeof(last), reason, sizeof(reason));

	if (status < 0) {
		snprintf(err, err_size, "%s at %s", reason, step);
		return -1;
	}

	if (status != IMAP_OK) {
		snprintf(err, err_size, "the server refused %s: %.120s", step, last);
		return -1;
	}

	return 0;
}

static int login(struct imap_session *s, const char *user, const char *password, char *err, size_t err_size)
{
	char quser[300];
	char qpass[300];
	char command[700];
	int quoted;
	int rc;

	quoted = imap_quote(user, quser, sizeof(quser)) == 0 && imap_quote(password, qpass, sizeof(qpass)) == 0;

	if (quoted && !(s->caps & IMAP_CAP_LOGINDISABLED)) {
		snprintf(command, sizeof(command), "LOGIN %s %s", quser, qpass);
		rc = run_ok(s, command, "LOGIN ***", "the login (LOGIN)", err, err_size);
		crypto_wipe(command, sizeof(command));
		crypto_wipe(qpass, sizeof(qpass));
		return rc;
	}

	crypto_wipe(qpass, sizeof(qpass));

	if (s->caps & IMAP_CAP_AUTH_PLAIN) {
		unsigned char raw[600];
		char encoded[820];
		char tag[16];
		char line[MAILIO_LINE_MAX + 2];
		size_t ulen = strlen(user);
		size_t plen = strlen(password);
		int status;

		if (ulen + plen + 2 > sizeof(raw)) {
			snprintf(err, err_size, "the user name or password is too long");
			return -1;
		}

		raw[0] = '\0';
		memcpy(raw + 1, user, ulen);
		raw[ulen + 1] = '\0';
		memcpy(raw + ulen + 2, password, plen);

		if (codec_b64encode(raw, ulen + plen + 2, encoded, sizeof(encoded)) != 0) {
			crypto_wipe(raw, sizeof(raw));
			snprintf(err, err_size, "the user name or password is too long");
			return -1;
		}

		crypto_wipe(raw, sizeof(raw));
		s->tag++;
		snprintf(tag, sizeof(tag), "n%u", s->tag);
		snprintf(command, sizeof(command), "%s AUTHENTICATE PLAIN", tag);

		if (s->io->write_line(s->io->ctx, command, NULL) != 0
				|| s->io->read_line(s->io->ctx, line, sizeof(line), err, err_size) != 0) {
			crypto_wipe(encoded, sizeof(encoded));
			snprintf(err, err_size, "the connection failed at the login (AUTHENTICATE PLAIN)");
			return -1;
		}

		if (line[0] != '+') {
			crypto_wipe(encoded, sizeof(encoded));
			snprintf(err, err_size, "the server refused the login (AUTHENTICATE PLAIN): %.120s", line);
			return -1;
		}

		rc = s->io->write_line(s->io->ctx, encoded, "***");
		crypto_wipe(encoded, sizeof(encoded));

		if (rc != 0) {
			snprintf(err, err_size, "the connection failed at the login (AUTHENTICATE PLAIN)");
			return -1;
		}

		for (;;) {
			if (s->io->read_line(s->io->ctx, line, sizeof(line), err, err_size) != 0) {
				return -1;
			}

			status = imap_tagged_status(line, tag);

			if (status == IMAP_OK) {
				return 0;
			}

			if (status >= 0) {
				snprintf(err, err_size, "the server refused the login (AUTHENTICATE PLAIN): %.120s", line);
				return -1;
			}
		}
	}

	if (!quoted) {
		snprintf(err, err_size, "the user name or password has characters LOGIN cannot send, and the server does not offer AUTH=PLAIN");
	} else {
		snprintf(err, err_size, "the server has LOGIN disabled and does not offer AUTH=PLAIN");
	}

	return -1;
}

int imap_open(struct imap_session *s, const struct mailio *io, int starttls, const char *user, const char *password, const char *folder, char *err, size_t err_size)
{
	char line[MAILIO_LINE_MAX + 2];
	char command[400];
	char quoted[300];
	const char *cap;

	memset(s, 0, sizeof(*s));
	s->io = io;
	err[0] = '\0';

	if (io->read_line(io->ctx, line, sizeof(line), err, err_size) != 0) {
		return -1;
	}

	if (strncasecmp(line, "* OK", 4) != 0) {
		snprintf(err, err_size, "the server greeting is not IMAP: %.120s", line);
		return -1;
	}

	cap = strstr(line, "[CAPABILITY ");

	if (cap != NULL) {
		s->caps = imap_caps(cap + 12);
	} else if (run_ok(s, "CAPABILITY", NULL, "CAPABILITY", err, err_size) != 0) {
		return -1;
	}

	if (starttls) {
		if (!(s->caps & IMAP_CAP_STARTTLS)) {
			snprintf(err, err_size, "the server does not offer STARTTLS");
			return -1;
		}

		if (run_ok(s, "STARTTLS", NULL, "STARTTLS", err, err_size) != 0) {
			return -1;
		}

		if (io->starttls(io->ctx, err, err_size) != 0) {
			return -1;
		}

		// What the server offered before TLS is not to be trusted
		s->caps = 0;

		if (run_ok(s, "CAPABILITY", NULL, "CAPABILITY after STARTTLS", err, err_size) != 0) {
			return -1;
		}
	}

	if (login(s, user ? user : "", password ? password : "", err, err_size) != 0) {
		return -1;
	}

	// The capabilities can change after the login (UIDPLUS)
	if (run_ok(s, "CAPABILITY", NULL, "CAPABILITY after the login", err, err_size) != 0) {
		return -1;
	}

	if (imap_quote(folder && folder[0] ? folder : "INBOX", quoted, sizeof(quoted)) != 0) {
		snprintf(err, err_size, "the folder name is not printable ASCII");
		return -1;
	}

	snprintf(command, sizeof(command), "SELECT %s", quoted);
	return run_ok(s, command, NULL, "SELECT", err, err_size);
}

int imap_search(struct imap_session *s, const char *criteria, unsigned long *uids, int max, int *count, char *err, size_t err_size)
{
	char command[1100];
	char last[MAILIO_LINE_MAX + 2];
	char reason[160];
	int status;

	*count = 0;

	if (snprintf(command, sizeof(command), "UID SEARCH %s", criteria) >= (int)sizeof(command)) {
		snprintf(err, err_size, "the search is too long");
		return -1;
	}

	status = run(s, command, NULL, uids, max, count, last, sizeof(last), reason, sizeof(reason));

	if (status < 0) {
		snprintf(err, err_size, "%s at UID SEARCH", reason);
		return -1;
	}

	if (status != IMAP_OK) {
		snprintf(err, err_size, "the server refused UID SEARCH: %.120s", last);
		return -1;
	}

	return 0;
}

int imap_delete(struct imap_session *s, const unsigned long *uids, int count, int *expunged, char *err, size_t err_size)
{
	char set[900];
	char command[1000];
	int start = 0;

	*expunged = 0;

	while (start < count) {
		int put = imap_uid_set(uids, start, count, set, sizeof(set));

		if (put == 0) {
			snprintf(err, err_size, "a message number is too long");
			return -1;
		}

		snprintf(command, sizeof(command), "UID STORE %s +FLAGS.SILENT (\\Deleted)", set);

		if (run_ok(s, command, NULL, "UID STORE", err, err_size) != 0) {
			return -1;
		}

		// Only the messages just flagged: never a plain EXPUNGE, which would remove others too
		if (s->caps & IMAP_CAP_UIDPLUS) {
			snprintf(command, sizeof(command), "UID EXPUNGE %s", set);

			if (run_ok(s, command, NULL, "UID EXPUNGE", err, err_size) != 0) {
				return -1;
			}

			*expunged = 1;
		}

		start += put;
	}

	return 0;
}

void imap_logout(struct imap_session *s)
{
	char err[64];

	run_ok(s, "LOGOUT", NULL, "LOGOUT", err, sizeof(err));
}
