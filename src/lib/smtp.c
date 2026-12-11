/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file smtp.c
    @brief Sending a message by SMTP, and building the message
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
#include "emailcheck.h"
#include "smtp.h"

/* The longest line of a message, without CR LF (RFC 5322) */
#define SMTP_LINE_LIMIT 998

/* Raw bytes in one RFC 2047 encoded word: 45 bytes are 60 base64 characters, 72 with =?UTF-8?B??= */
#define SMTP_WORD_BYTES 45

struct out {
	char *buf;
	size_t size;
	size_t used;
	int failed;
};

static void out_add_len(struct out *o, const char *text, size_t len)
{
	if (o->failed) {
		return;
	}

	if (o->used + len + 1 > o->size) {
		o->failed = 1;
		return;
	}

	memcpy(o->buf + o->used, text, len);
	o->used += len;
	o->buf[o->used] = '\0';
}

static void out_add(struct out *o, const char *text)
{
	out_add_len(o, text, strlen(text));
}

int smtp_reply_code(const char *line, int *more)
{
	int code;

	if (more != NULL) {
		*more = 0;
	}

	if (line == NULL || !isdigit((unsigned char)line[0]) || !isdigit((unsigned char)line[1]) || !isdigit((unsigned char)line[2])) {
		return -1;
	}

	if (line[3] != '\0' && line[3] != ' ' && line[3] != '-') {
		return -1;
	}

	code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');

	if (code < 100 || code > 599) {
		return -1;
	}

	if (line[3] == '-' && more != NULL) {
		*more = 1;
	}

	return code;
}

/* Is word one of the space separated words of text (not case sensitive)? */
static int has_word(const char *text, const char *word)
{
	size_t len = strlen(word);
	const char *p = text;

	while (*p != '\0') {
		while (*p == ' ' || *p == '=') {
			p++;
		}

		if (strncasecmp(p, word, len) == 0 && (p[len] == '\0' || p[len] == ' ' || p[len] == '=')) {
			return 1;
		}

		while (*p != '\0' && *p != ' ' && *p != '=') {
			p++;
		}
	}

	return 0;
}

int smtp_ehlo_caps(const char *line)
{
	int caps = 0;

	if (line == NULL) {
		return 0;
	}

	if (strncasecmp(line, "STARTTLS", 8) == 0 && (line[8] == '\0' || line[8] == ' ')) {
		caps |= SMTP_CAP_STARTTLS;
	}

	if (strncasecmp(line, "8BITMIME", 8) == 0 && (line[8] == '\0' || line[8] == ' ')) {
		caps |= SMTP_CAP_8BITMIME;
	}

	// "AUTH PLAIN LOGIN", or the old form "AUTH=PLAIN LOGIN"
	if (strncasecmp(line, "AUTH", 4) == 0 && (line[4] == ' ' || line[4] == '=')) {
		if (has_word(line + 5, "PLAIN")) {
			caps |= SMTP_CAP_AUTH_PLAIN;
		}

		if (has_word(line + 5, "LOGIN")) {
			caps |= SMTP_CAP_AUTH_LOGIN;
		}
	}

	return caps;
}

int smtp_auth_plain(const char *user, const char *password, char *out, size_t out_size)
{
	unsigned char raw[600];
	size_t ulen = strlen(user);
	size_t plen = strlen(password);
	int rc;

	if (ulen + plen + 2 > sizeof(raw)) {
		return -1;
	}

	raw[0] = '\0';
	memcpy(raw + 1, user, ulen);
	raw[ulen + 1] = '\0';
	memcpy(raw + ulen + 2, password, plen);
	rc = codec_b64encode(raw, ulen + plen + 2, out, out_size);
	crypto_wipe(raw, sizeof(raw));
	return rc == 0 ? 0 : -1;
}

void smtp_date(time_t when, char *out, size_t out_size)
{
	static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	struct tm tm;

	gmtime_r(&when, &tm);
	snprintf(out, out_size, "%s, %02d %s %04d %02d:%02d:%02d +0000",
		days[tm.tm_wday], tm.tm_mday, months[tm.tm_mon], tm.tm_year + 1900,
		tm.tm_hour, tm.tm_min, tm.tm_sec);
}

void smtp_message_id(const char *to, const char *server, time_t when, const unsigned char *unique, size_t unique_len, char *out, size_t out_size)
{
	unsigned char data[96];
	unsigned char hash[CRYPTO_SHA256_LEN];
	char time_hex[CRYPTO_SHA256_LEN * 2 + 1];
	char to_hex[CRYPTO_SHA256_LEN * 2 + 1];
	int len;

	len = snprintf((char *)data, sizeof(data), "%lld", (long long)when);

	if (unique != NULL && unique_len > 0 && (size_t)len + unique_len <= sizeof(data)) {
		memcpy(data + len, unique, unique_len);
		len += (int)unique_len;
	}

	crypto_sha256(data, (size_t)len, hash);
	crypto_hex(hash, sizeof(hash), time_hex);
	crypto_sha256(to, strlen(to), hash);
	crypto_hex(hash, sizeof(hash), to_hex);
	time_hex[16] = '\0';
	to_hex[32] = '\0';
	snprintf(out, out_size, "<%s.%s@%s>", time_hex, to_hex, server);
}

static int is_ascii_text(const char *text)
{
	size_t i;

	for (i = 0; text[i] != '\0'; i++) {
		if ((unsigned char)text[i] >= 0x80) {
			return 0;
		}
	}

	return 1;
}

int smtp_encode_subject(const char *subject, char *out, size_t out_size)
{
	char clean[1024];
	size_t i;
	size_t j = 0;
	size_t start = 0;
	size_t len;
	struct out o;

	// Control characters (CR and LF most of all) never get into a header
	for (i = 0; subject != NULL && subject[i] != '\0' && j + 1 < sizeof(clean); i++) {
		unsigned char c = (unsigned char)subject[i];

		if (c < 0x20 || c == 0x7f) {
			continue;
		}

		clean[j] = (char)c;
		j++;
	}

	clean[j] = '\0';
	len = j;

	o.buf = out;
	o.size = out_size;
	o.used = 0;
	o.failed = 0;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	if (is_ascii_text(clean)) {
		out_add(&o, clean);
		return o.failed ? -1 : 0;
	}

	while (start < len) {
		size_t end = start + SMTP_WORD_BYTES;
		char word[80];

		if (end >= len) {
			end = len;
		} else {
			// Do not cut a UTF-8 character in two
			while (end > start && ((unsigned char)clean[end] & 0xc0) == 0x80) {
				end--;
			}
		}

		if (codec_b64encode((const unsigned char *)clean + start, end - start, word, sizeof(word)) != 0) {
			return -1;
		}

		if (start > 0) {
			out_add(&o, "\r\n ");
		}

		out_add(&o, "=?UTF-8?B?");
		out_add(&o, word);
		out_add(&o, "?=");
		start = end;
	}

	return o.failed ? -1 : 0;
}

int smtp_address_ok(const char *addr)
{
	return emailcheck_syntax_ok(addr);
}

static void add_header(struct out *o, const char *name, const char *value)
{
	out_add(o, name);
	out_add(o, ": ");
	out_add(o, value);
	out_add(o, "\r\n");
}

/* Quoted-printable, RFC 2045, with soft breaks so no line is longer than 76 */
static void add_qp_line(struct out *o, const char *line, size_t len)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t i;
	size_t col = 0;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)line[i];
		char enc[4];
		size_t n;

		if ((c >= 33 && c <= 126 && c != '=') || ((c == ' ' || c == '\t') && i + 1 < len)) {
			enc[0] = (char)c;
			n = 1;
		} else {
			enc[0] = '=';
			enc[1] = hex[c >> 4];
			enc[2] = hex[c & 0x0f];
			n = 3;
		}

		if (col + n > 75) {
			out_add(o, "=\r\n");
			col = 0;
		}

		out_add_len(o, enc, n);
		col += n;
	}

	out_add(o, "\r\n");
}

static void add_plain_line(struct out *o, const char *line, size_t len)
{
	while (len > SMTP_LINE_LIMIT) {
		out_add_len(o, line, SMTP_LINE_LIMIT);
		out_add(o, "\r\n");
		line += SMTP_LINE_LIMIT;
		len -= SMTP_LINE_LIMIT;
	}

	out_add_len(o, line, len);
	out_add(o, "\r\n");
}

/* The body with control characters (but tab) left out, one line at a time */
static void add_body(struct out *o, const char *body, int qp)
{
	const char *p = body;
	char *line;

	line = malloc(SMTP_MESSAGE_MAX + 1);

	if (line == NULL) {
		o->failed = 1;
		return;
	}

	while (p != NULL && *p != '\0') {
		const char *end = strchr(p, '\n');
		size_t len;
		size_t i;
		size_t j = 0;

		if (end == NULL) {
			len = strlen(p);
		} else {
			len = (size_t)(end - p);
		}

		for (i = 0; i < len && j < SMTP_MESSAGE_MAX; i++) {
			unsigned char c = (unsigned char)p[i];

			if ((c < 0x20 && c != '\t') || c == 0x7f) {
				continue;
			}

			line[j] = (char)c;
			j++;
		}

		if (qp) {
			add_qp_line(o, line, j);
		} else {
			add_plain_line(o, line, j);
		}

		if (end == NULL) {
			p = NULL;
		} else {
			p = end + 1;
		}
	}

	free(line);
}

int smtp_build_message(const struct smtp_message *msg, char *out, size_t out_size)
{
	struct out o;
	char date[64];
	char subject[2048];
	char value[1024];
	int qp;
	int i;

	if (msg->from == NULL || !smtp_address_ok(msg->from) || msg->to_count < 1 || msg->to_count > SMTP_TO_MAX) {
		return -1;
	}

	for (i = 0; i < msg->to_count; i++) {
		if (!smtp_address_ok(msg->to[i])) {
			return -1;
		}
	}

	if (msg->declared != NULL && !smtp_address_ok(msg->declared)) {
		return -1;
	}

	if (msg->message_id == NULL || strpbrk(msg->message_id, "\r\n") != NULL) {
		return -1;
	}

	if (smtp_encode_subject(msg->subject, subject, sizeof(subject)) != 0) {
		return -1;
	}

	o.buf = out;
	o.size = out_size;
	o.used = 0;
	o.failed = 0;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	qp = !is_ascii_text(msg->body ? msg->body : "");
	smtp_date(msg->date, date, sizeof(date));

	// The headers of the original portal's SendMail(), in its order
	add_header(&o, "From", msg->from);
	add_header(&o, "Date", date);

	value[0] = '\0';

	for (i = 0; i < msg->to_count; i++) {
		if (i > 0) {
			strncat(value, ", ", sizeof(value) - strlen(value) - 1);
		}

		strncat(value, msg->to[i], sizeof(value) - strlen(value) - 1);
	}

	add_header(&o, "To", value);
	add_header(&o, "MIME-Version", "1.0");
	add_header(&o, "Content-Type", "text/plain; charset=utf-8");
	add_header(&o, "Content-Transfer-Encoding", qp ? "quoted-printable" : "7bit");

	if (msg->declared != NULL) {
		snprintf(value, sizeof(value), "UserDeclaredAddress; <%s>", msg->declared);
		add_header(&o, "Comments", value);
	}

	add_header(&o, "Message-ID", msg->message_id);
	add_header(&o, "Reply-To", msg->from);
	add_header(&o, "Subject", subject);
	add_header(&o, "Auto-Submitted", "auto-generated");
	add_header(&o, "Precedence", "bulk");
	out_add(&o, "\r\n");
	add_body(&o, msg->body ? msg->body : "", qp);

	if (o.failed || o.used > SMTP_MESSAGE_MAX) {
		return -1;
	}

	return (int)o.used;
}

int smtp_dot_stuff(const char *msg, char *out, size_t out_size)
{
	struct out o;
	const char *p = msg;

	o.buf = out;
	o.size = out_size;
	o.used = 0;
	o.failed = 0;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	while (*p != '\0') {
		const char *end = strstr(p, "\r\n");
		size_t line_len;

		if (end == NULL) {
			line_len = strlen(p);
		} else {
			line_len = (size_t)(end - p);
		}

		if (p[0] == '.') {
			out_add(&o, ".");
		}

		out_add_len(&o, p, line_len);
		out_add(&o, "\r\n");

		if (end == NULL) {
			break;
		}

		p = end + 2;
	}

	out_add(&o, ".\r\n");
	return o.failed ? -1 : (int)o.used;
}

/* Read a whole reply. text gets its last line. caps (if not NULL) gets the EHLO capabilities. Returns the code or -1. */
static int read_reply(const struct mailio *io, char *text, size_t text_size, int *caps, char *err, size_t err_size)
{
	char line[MAILIO_LINE_MAX + 2];
	int code = -1;
	int more = 1;
	int lines = 0;

	if (caps != NULL) {
		*caps = 0;
	}

	while (more) {
		int this_code;

		if (io->read_line(io->ctx, line, sizeof(line), err, err_size) != 0) {
			return -1;
		}

		this_code = smtp_reply_code(line, &more);

		if (this_code < 0 || (code >= 0 && this_code != code)) {
			snprintf(err, err_size, "the server sent a reply that is not SMTP");
			return -1;
		}

		code = this_code;
		lines++;

		// One reply of more than 100 lines is not a mail server
		if (lines > 100) {
			snprintf(err, err_size, "the server sent too long a reply");
			return -1;
		}

		if (caps != NULL && lines > 1) {
			*caps |= smtp_ehlo_caps(line + 4);
		}

		snprintf(text, text_size, "%s", line);
	}

	return code;
}

/* Send a command and check the reply code is one of want1, want2. Returns 0 or -1. */
static int command(const struct mailio *io, const char *line, const char *shown, int want1, int want2, const char *step, int *caps, char *err, size_t err_size)
{
	char text[MAILIO_LINE_MAX + 2];
	char reason[160];
	int code;

	if (line != NULL && io->write_line(io->ctx, line, shown) != 0) {
		snprintf(err, err_size, "the connection failed at %s", step);
		return -1;
	}

	code = read_reply(io, text, sizeof(text), caps, reason, sizeof(reason));

	if (code < 0) {
		snprintf(err, err_size, "%s at %s", reason, step);
		return -1;
	}

	if (code != want1 && code != want2) {
		snprintf(err, err_size, "the server refused %s: %.120s", step, text);
		return -1;
	}

	return 0;
}

static int authenticate(const struct mailio *io, const struct smtp_params *params, int caps, char *err, size_t err_size)
{
	char line[1024];
	char encoded[800];
	int rc;

	if (params->user == NULL || params->user[0] == '\0') {
		return 0;
	}

	if (caps & SMTP_CAP_AUTH_PLAIN) {
		if (smtp_auth_plain(params->user, params->password ? params->password : "", encoded, sizeof(encoded)) != 0) {
			snprintf(err, err_size, "the user name or password is too long");
			return -1;
		}

		snprintf(line, sizeof(line), "AUTH PLAIN %s", encoded);
		rc = command(io, line, "AUTH PLAIN ***", 235, 235, "the login (AUTH PLAIN)", NULL, err, err_size);
		crypto_wipe(line, sizeof(line));
		crypto_wipe(encoded, sizeof(encoded));
		return rc;
	}

	if (caps & SMTP_CAP_AUTH_LOGIN) {
		if (command(io, "AUTH LOGIN", NULL, 334, 334, "the login (AUTH LOGIN)", NULL, err, err_size) != 0) {
			return -1;
		}

		if (codec_b64encode((const unsigned char *)params->user, strlen(params->user), encoded, sizeof(encoded)) != 0) {
			snprintf(err, err_size, "the user name is too long");
			return -1;
		}

		if (command(io, encoded, "***", 334, 334, "the login (AUTH LOGIN user)", NULL, err, err_size) != 0) {
			return -1;
		}

		if (codec_b64encode((const unsigned char *)(params->password ? params->password : ""), strlen(params->password ? params->password : ""), encoded, sizeof(encoded)) != 0) {
			snprintf(err, err_size, "the password is too long");
			return -1;
		}

		rc = command(io, encoded, "***", 235, 235, "the login (AUTH LOGIN password)", NULL, err, err_size);
		crypto_wipe(encoded, sizeof(encoded));
		return rc;
	}

	snprintf(err, err_size, "the server offers neither AUTH PLAIN nor AUTH LOGIN");
	return -1;
}

int smtp_send(const struct mailio *io, const struct smtp_params *params, const char *message, char *err, size_t err_size)
{
	char line[400];
	char *stuffed;
	int caps = 0;
	int len;
	int i;

	err[0] = '\0';

	if (!smtp_address_ok(params->from) || params->to_count < 1 || params->to_count > SMTP_TO_MAX) {
		snprintf(err, err_size, "the from or to address is not valid");
		return -1;
	}

	for (i = 0; i < params->to_count; i++) {
		if (!smtp_address_ok(params->to[i])) {
			snprintf(err, err_size, "a to address is not valid");
			return -1;
		}
	}

	if (command(io, NULL, NULL, 220, 220, "the greeting", NULL, err, err_size) != 0) {
		return -1;
	}

	if (command(io, "EHLO " SMTP_EHLO_NAME, NULL, 250, 250, "EHLO", &caps, err, err_size) != 0) {
		return -1;
	}

	if (params->starttls) {
		// No STARTTLS: stop. Credentials are never sent in clear text.
		if (!(caps & SMTP_CAP_STARTTLS)) {
			snprintf(err, err_size, "the server does not offer STARTTLS");
			return -1;
		}

		if (command(io, "STARTTLS", NULL, 220, 220, "STARTTLS", NULL, err, err_size) != 0) {
			return -1;
		}

		if (io->starttls(io->ctx, err, err_size) != 0) {
			return -1;
		}

		if (command(io, "EHLO " SMTP_EHLO_NAME, NULL, 250, 250, "EHLO after STARTTLS", &caps, err, err_size) != 0) {
			return -1;
		}
	}

	if (authenticate(io, params, caps, err, err_size) != 0) {
		return -1;
	}

	snprintf(line, sizeof(line), "MAIL FROM:<%s>", params->from);

	if (command(io, line, NULL, 250, 250, "MAIL FROM", NULL, err, err_size) != 0) {
		return -1;
	}

	for (i = 0; i < params->to_count; i++) {
		snprintf(line, sizeof(line), "RCPT TO:<%s>", params->to[i]);

		if (command(io, line, NULL, 250, 251, "RCPT TO", NULL, err, err_size) != 0) {
			return -1;
		}
	}

	if (command(io, "DATA", NULL, 354, 354, "DATA", NULL, err, err_size) != 0) {
		return -1;
	}

	stuffed = malloc(SMTP_MESSAGE_MAX * 2 + 8);

	if (stuffed == NULL) {
		snprintf(err, err_size, "out of memory");
		return -1;
	}

	len = smtp_dot_stuff(message, stuffed, SMTP_MESSAGE_MAX * 2 + 8);

	if (len < 0 || io->write_raw(io->ctx, stuffed, (size_t)len) != 0) {
		free(stuffed);
		snprintf(err, err_size, "the message could not be sent");
		return -1;
	}

	free(stuffed);

	if (command(io, NULL, NULL, 250, 250, "the end of the message", NULL, err, err_size) != 0) {
		return -1;
	}

	// The message is taken: a failed QUIT does not matter
	if (io->write_line(io->ctx, "QUIT", NULL) == 0) {
		char reason[64];

		read_reply(io, line, sizeof(line), NULL, reason, sizeof(reason));
	}

	return 0;
}
