/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_mail.c
    @brief Tests for src/lib/smtp.c and src/lib/imap.c with no network: quoting, searches, reply
    parsing, the message and its headers, dot-stuffing, and whole conversations with a scripted server
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lib/codec.h"
#include "lib/crypto.h"
#include "lib/imap.h"
#include "lib/smtp.h"
#include "test_common.h"

/* A scripted server: replies[] are given one at a time; what the client sends is kept */
struct script {
	const char *const *replies;
	int next;
	char sent[65536];
	char shown[65536];
	int starttls_done;
	int starttls_fail;
};

static int fake_read(void *ctx, char *buf, size_t size, char *err, size_t err_size)
{
	struct script *s = ctx;
	const char *line = s->replies[s->next];

	if (line == NULL) {
		snprintf(err, err_size, "the server closed the connection");
		return -1;
	}

	s->next++;

	if (strlen(line) + 1 > size) {
		snprintf(err, err_size, "a reply line from the server is too long");
		return -1;
	}

	snprintf(buf, size, "%s", line);
	return 0;
}

static int fake_write_line(void *ctx, const char *line, const char *shown)
{
	struct script *s = ctx;

	strncat(s->sent, line, sizeof(s->sent) - strlen(s->sent) - 1);
	strncat(s->sent, "\r\n", sizeof(s->sent) - strlen(s->sent) - 1);
	strncat(s->shown, shown ? shown : line, sizeof(s->shown) - strlen(s->shown) - 1);
	strncat(s->shown, "\n", sizeof(s->shown) - strlen(s->shown) - 1);
	return 0;
}

static int fake_write_raw(void *ctx, const char *data, size_t len)
{
	struct script *s = ctx;

	strncat(s->sent, data, len < sizeof(s->sent) - strlen(s->sent) - 1 ? len : sizeof(s->sent) - strlen(s->sent) - 1);
	strncat(s->shown, "[message]\n", sizeof(s->shown) - strlen(s->shown) - 1);
	return 0;
}

static int fake_starttls(void *ctx, char *err, size_t err_size)
{
	struct script *s = ctx;

	if (s->starttls_fail) {
		snprintf(err, err_size, "the server certificate failed the check: self signed");
		return -1;
	}

	s->starttls_done = 1;
	strncat(s->shown, "[tls]\n", sizeof(s->shown) - strlen(s->shown) - 1);
	return 0;
}

static void fake_io(struct script *s, const char *const *replies, struct mailio *io)
{
	memset(s, 0, sizeof(*s));
	s->replies = replies;
	io->read_line = fake_read;
	io->write_line = fake_write_line;
	io->write_raw = fake_write_raw;
	io->starttls = fake_starttls;
	io->ctx = s;
}

static void test_imap_quote(void)
{
	char out[64];
	char big[400];
	char quoted[2000];

	check(imap_quote("rob@blue-wave.net", out, sizeof(out)) == 0 && strcmp(out, "\"rob@blue-wave.net\"") == 0, "quote: a plain address");
	check(imap_quote("a\"b\\c", out, sizeof(out)) == 0 && strcmp(out, "\"a\\\"b\\\\c\"") == 0, "quote: \" and \\ are escaped");
	check(imap_quote("", out, sizeof(out)) == 0 && strcmp(out, "\"\"") == 0, "quote: empty is \"\"");
	check(imap_quote("a\rb", out, sizeof(out)) == -1, "quote: CR refused");
	check(imap_quote("a\nb", out, sizeof(out)) == -1, "quote: LF refused");
	check(imap_quote("a\tb", out, sizeof(out)) == -1, "quote: tab refused");
	check(imap_quote("caf\xc3\xa9", out, sizeof(out)) == -1, "quote: non-ASCII refused");
	check(imap_quote("x\x7f", out, sizeof(out)) == -1, "quote: DEL refused");
	check(imap_quote("x\" OR ALL \"", out, sizeof(out)) == 0 && strcmp(out, "\"x\\\" OR ALL \\\"\"") == 0, "quote: an injection attempt stays inside the string");
	check(imap_quote(NULL, out, sizeof(out)) == -1, "quote: NULL refused");
	check(imap_quote("abcdef", out, 7) == -1, "quote: does not fit");
	check(imap_quote("abcdef", out, 9) == 0, "quote: just fits");
	memset(big, 'a', sizeof(big) - 1);
	big[sizeof(big) - 1] = '\0';
	check(imap_quote(big, quoted, sizeof(quoted)) == 0 && strlen(quoted) == sizeof(big) + 1, "quote: very long");
}

static void test_imap_parsers(void)
{
	char out[512];
	unsigned long uids[8];
	int count = 0;

	check(imap_caps("IMAP4rev1 STARTTLS AUTH=PLAIN LOGINDISABLED") == (IMAP_CAP_IMAP4REV1 | IMAP_CAP_STARTTLS | IMAP_CAP_AUTH_PLAIN | IMAP_CAP_LOGINDISABLED), "capabilities");
	check(imap_caps("IMAP4rev1 UIDPLUS] Ready") == (IMAP_CAP_IMAP4REV1 | IMAP_CAP_UIDPLUS), "capabilities in a greeting code");
	check(imap_caps("IMAP4rev1 AUTH=PLAINX") == IMAP_CAP_IMAP4REV1, "only whole words count");

	check(imap_tagged_status("n3 OK done", "n3") == IMAP_OK, "tagged OK");
	check(imap_tagged_status("n3 NO [AUTHENTICATIONFAILED] no", "n3") == IMAP_NO, "tagged NO");
	check(imap_tagged_status("n3 BAD what", "n3") == IMAP_BAD, "tagged BAD");
	check(imap_tagged_status("n31 OK done", "n3") == -1, "another tag");
	check(imap_tagged_status("* OK still", "n3") == -1, "untagged");

	check(imap_parse_search("* SEARCH 4 9 12", uids, 8, &count) == 1 && count == 3 && uids[0] == 4 && uids[2] == 12, "SEARCH numbers");
	count = 0;
	check(imap_parse_search("* SEARCH", uids, 8, &count) == 1 && count == 0, "SEARCH with none");
	check(imap_parse_search("* SEARCH 1 2 (MODSEQ 99)", uids, 8, &count) == 1 && count == 2, "SEARCH with a modifier");
	count = 0;
	check(imap_parse_search("* SEARCH 1 x", uids, 8, &count) == -1, "SEARCH not well formed");
	count = 0;
	check(imap_parse_search("* SEARCH 1 0", uids, 8, &count) == -1, "SEARCH with 0");
	count = 0;
	check(imap_parse_search("* SEARCH 1 2 3 4 5 6 7 8 9 10", uids, 8, &count) == 1 && count == 8, "SEARCH keeps at most max");
	check(imap_parse_search("* 3 EXISTS", uids, 8, &count) == 0, "not a SEARCH line");

	check(imap_bounce_criteria("rob@blue-wave.net", 0, out, sizeof(out)) == 0
		&& strcmp(out, "OR FROM \"postmaster\" OR FROM \"mailer-daemon\" FROM \"mail delivery\" BODY \"rob@blue-wave.net\"") == 0, "bounce search");
	check(imap_bounce_criteria("rob@blue-wave.net", 1, out, sizeof(out)) == 0
		&& strstr(out, "BODY \"rob@blue-wave.net\" HEADER Content-Type \"delivery-status\"") != NULL, "bounce search, delivery-status");
	check(imap_bounce_criteria("rob\r\n@x.org", 0, out, sizeof(out)) == -1, "bounce search: CR LF refused");
	check(imap_record_email_criteria("rob@blue-wave.net", out, sizeof(out)) == 0
		&& strcmp(out, "SUBJECT \"New Blocked Login\" BODY \"Email: rob@blue-wave.net\"") == 0, "record search by address");
	check(imap_record_mac_criteria("00:2b:8f:fb:db:0b", out, sizeof(out)) == 0
		&& strcmp(out, "SUBJECT \"New Blocked Login\" BODY \"MAC Address: 00:2b:8f:fb:db:0b\"") == 0, "record search by MAC");
	check(imap_housekeeping_criteria(1797000000, 90, 30, out, sizeof(out)) == 0
		&& strncmp(out, "BEFORE ", 7) == 0 && strstr(out, " SINCE ") != NULL && strstr(out, "OR SUBJECT \"New Blocked Login\" OR FROM \"postmaster\"") != NULL, "housekeeping search");

	uids[0] = 4;
	uids[1] = 9;
	uids[2] = 12;
	check(imap_uid_set(uids, 0, 3, out, sizeof(out)) == 3 && strcmp(out, "4,9,12") == 0, "message number set");
	check(imap_uid_set(uids, 1, 3, out, sizeof(out)) == 2 && strcmp(out, "9,12") == 0, "message number set from 1");
	check(imap_uid_set(uids, 0, 3, out, 5) == 2 && strcmp(out, "4,9") == 0, "message number set that does not all fit");
}

static void test_imap_session(void)
{
	static const char *const replies[] = {
		"* OK [CAPABILITY IMAP4rev1 STARTTLS LOGINDISABLED] ready",
		"n1 OK begin TLS",
		"* CAPABILITY IMAP4rev1 AUTH=PLAIN LOGINDISABLED",
		"n2 OK done",
		"+ ",
		"n3 OK logged in",
		"* CAPABILITY IMAP4rev1 UIDPLUS",
		"n4 OK done",
		"* 12 EXISTS",
		"n5 OK [READ-WRITE] selected",
		"* SEARCH 7 8",
		"n6 OK done",
		"n7 OK stored",
		"n8 OK expunged",
		"* BYE",
		"n9 OK bye",
		NULL
	};
	static const char *const login_replies[] = {
		"* OK ready",
		"* CAPABILITY IMAP4rev1",
		"n1 OK done",
		"n2 OK logged in",
		"* CAPABILITY IMAP4rev1",
		"n3 OK done",
		"n4 OK selected",
		"n5 NO no",
		NULL
	};
	struct script s;
	struct mailio io;
	struct imap_session session;
	char err[256];
	char criteria[512];
	unsigned long uids[8];
	int count = 0;
	int expunged = 0;

	fake_io(&s, replies, &io);
	check(imap_open(&session, &io, 1, "portal@example.org", "pa\"ss", "INBOX", err, sizeof(err)) == 0, "IMAP: STARTTLS, then AUTHENTICATE PLAIN as LOGIN is disabled");
	check(s.starttls_done, "IMAP: TLS was started");
	check(strstr(s.sent, "n2 CAPABILITY\r\n") != NULL, "IMAP: capabilities asked again after TLS");
	check(strstr(s.sent, "n3 AUTHENTICATE PLAIN\r\n") != NULL, "IMAP: AUTHENTICATE PLAIN");
	check(strstr(s.shown, "pa\"ss") == NULL && strstr(s.shown, "***") != NULL, "IMAP: the password is never shown");
	check(strstr(s.sent, "n5 SELECT \"INBOX\"\r\n") != NULL, "IMAP: SELECT");
	check(session.caps & IMAP_CAP_UIDPLUS, "IMAP: UIDPLUS seen after the login");
	imap_bounce_criteria("rob@blue-wave.net", 0, criteria, sizeof(criteria));
	check(imap_search(&session, criteria, uids, 8, &count, err, sizeof(err)) == 0 && count == 2 && uids[1] == 8, "IMAP: search finds 2");
	check(imap_delete(&session, uids, count, &expunged, err, sizeof(err)) == 0 && expunged == 1, "IMAP: delete and expunge");
	check(strstr(s.sent, "n7 UID STORE 7,8 +FLAGS.SILENT (\\Deleted)\r\n") != NULL, "IMAP: UID STORE of just those");
	check(strstr(s.sent, "n8 UID EXPUNGE 7,8\r\n") != NULL, "IMAP: UID EXPUNGE of just those");
	imap_logout(&session);

	fake_io(&s, login_replies, &io);
	check(imap_open(&session, &io, 0, "portal@example.org", "pa\"ss\\", "INBOX", err, sizeof(err)) == 0, "IMAP: LOGIN with quoted strings");
	check(strstr(s.sent, "n2 LOGIN \"portal@example.org\" \"pa\\\"ss\\\\\"\r\n") != NULL, "IMAP: LOGIN escapes the password");
	check(strstr(s.shown, "n2 LOGIN ***") != NULL && strstr(s.shown, "pa\\\"ss") == NULL, "IMAP: the LOGIN line is shown as ***");
	check(imap_search(&session, "ALL", uids, 8, &count, err, sizeof(err)) == -1 && strstr(err, "refused") != NULL, "IMAP: a NO is an error");

	{
		static const char *const no_tls[] = {"* OK [CAPABILITY IMAP4rev1] ready", NULL};

		fake_io(&s, no_tls, &io);
		check(imap_open(&session, &io, 1, "u", "p", "INBOX", err, sizeof(err)) == -1 && strstr(err, "STARTTLS") != NULL, "IMAP: no STARTTLS offered: stop");
		check(strstr(s.sent, "LOGIN") == NULL, "IMAP: nothing sent in clear");
	}

	{
		static const char *const disabled[] = {"* OK [CAPABILITY IMAP4rev1 LOGINDISABLED] ready", NULL};

		fake_io(&s, disabled, &io);
		check(imap_open(&session, &io, 0, "u", "p", "INBOX", err, sizeof(err)) == -1 && strstr(err, "LOGIN disabled") != NULL, "IMAP: LOGINDISABLED and no AUTH=PLAIN: stop");
	}

	{
		static const char *const no_uidplus[] = {"* SEARCH 3", "n1 OK", "n2 OK", NULL};

		fake_io(&s, no_uidplus, &io);
		memset(&session, 0, sizeof(session));
		session.io = &io;
		count = 0;
		check(imap_search(&session, "ALL", uids, 8, &count, err, sizeof(err)) == 0 && count == 1, "IMAP: search");
		check(imap_delete(&session, uids, count, &expunged, err, sizeof(err)) == 0 && expunged == 0, "IMAP: no UIDPLUS: only flagged");
		check(strstr(s.sent, "EXPUNGE") == NULL, "IMAP: no EXPUNGE without UIDPLUS");
	}
}

static void test_smtp_parsers(void)
{
	int more = 0;
	char out[256];
	unsigned char raw[64];
	size_t raw_len = 0;

	check(smtp_reply_code("250-smtp.example.org", &more) == 250 && more == 1, "reply code, more to come");
	check(smtp_reply_code("250 OK", &more) == 250 && more == 0, "reply code, last line");
	check(smtp_reply_code("354", &more) == 354 && more == 0, "reply code alone");
	check(smtp_reply_code("25O OK", &more) == -1, "not a code");
	check(smtp_reply_code("2500 OK", &more) == -1, "four digits");
	check(smtp_reply_code("", &more) == -1, "empty");

	check(smtp_ehlo_caps("STARTTLS") == SMTP_CAP_STARTTLS, "EHLO STARTTLS");
	check(smtp_ehlo_caps("AUTH LOGIN PLAIN XOAUTH2") == (SMTP_CAP_AUTH_PLAIN | SMTP_CAP_AUTH_LOGIN), "EHLO AUTH");
	check(smtp_ehlo_caps("AUTH=PLAIN") == SMTP_CAP_AUTH_PLAIN, "EHLO old AUTH=");
	check(smtp_ehlo_caps("AUTH XOAUTH2") == 0, "EHLO OAuth only");
	check(smtp_ehlo_caps("8BITMIME") == SMTP_CAP_8BITMIME, "EHLO 8BITMIME");
	check(smtp_ehlo_caps("SIZE 35882577") == 0, "EHLO SIZE");

	check(smtp_auth_plain("user", "pass", out, sizeof(out)) == 0 && strcmp(out, "AHVzZXIAcGFzcw==") == 0, "AUTH PLAIN string");
	check(codec_b64decode(out, raw, sizeof(raw), &raw_len) == 0 && raw_len == 10 && raw[0] == 0 && raw[5] == 0, "AUTH PLAIN is NUL user NUL password");

	smtp_date(1797000000, out, sizeof(out));
	check(strcmp(out, "Fri, 11 Dec 2026 14:40:00 +0000") == 0, "RFC 5322 date");

	smtp_message_id("rob@blue-wave.net", "smtp.example.org", 1797000000, (const unsigned char *)"12345678", 8, out, sizeof(out));
	check(strlen(out) == 1 + 16 + 1 + 32 + 1 + strlen("smtp.example.org") + 1 && out[0] == '<' && out[17] == '.' && out[50] == '@', "Message-ID form <16 hex.32 hex@server>");
	{
		char hex[CRYPTO_SHA256_HEX_SIZE];

		crypto_sha256_hex("rob@blue-wave.net", hex);
		check(strncmp(out + 18, hex, 32) == 0 && strcmp(out + 50, "@smtp.example.org>") == 0, "Message-ID: the SHA-256 of the address, then @ the SMTP server, as the original");
	}
	{
		char other[256];

		smtp_message_id("rob@blue-wave.net", "smtp.example.org", 1797000000, (const unsigned char *)"87654321", 8, other, sizeof(other));
		check(strcmp(out, other) != 0 && strcmp(out + 17, other + 17) == 0, "Message-ID: unique first part, same address part");
	}

	check(smtp_encode_subject("Welcome to Café Wi-Fi", out, sizeof(out)) == 0 && strncmp(out, "=?UTF-8?B?", 10) == 0, "non-ASCII subject is RFC 2047 encoded");
	check(smtp_encode_subject("Welcome\r\nBcc: x@y.z", out, sizeof(out)) == 0 && strcmp(out, "WelcomeBcc: x@y.z") == 0 && strchr(out, '\n') == NULL, "CR LF never reach a header");
	check(smtp_encode_subject("Welcome", out, sizeof(out)) == 0 && strcmp(out, "Welcome") == 0, "ASCII subject as it is");
	{
		char subject[400];
		char encoded[1200];
		int i;
		int ok = 1;
		char *word;

		subject[0] = '\0';

		for (i = 0; i < 40; i++) {
			strcat(subject, "\xc3\xa9");
		}

		strcat(subject, " long");
		check(smtp_encode_subject(subject, encoded, sizeof(encoded)) == 0 && strstr(encoded, "?=\r\n =?UTF-8?B?") != NULL, "a long subject is folded into words");

		for (word = strstr(encoded, "=?UTF-8?B?"); word != NULL; word = strstr(word + 1, "=?UTF-8?B?")) {
			char *end = strstr(word, "?=");
			unsigned char decoded[100];
			size_t dlen = 0;
			char b64[100];

			if (end == NULL || end - word > 75) {
				ok = 0;
				break;
			}

			memcpy(b64, word + 10, (size_t)(end - word - 10));
			b64[end - word - 10] = '\0';

			if (codec_b64decode(b64, decoded, sizeof(decoded), &dlen) != 0 || (decoded[0] & 0xc0) == 0x80) {
				ok = 0;
			}
		}

		check(ok, "each word is at most 75 long and starts on a whole UTF-8 character");
	}
}

static void test_smtp_message(void)
{
	struct smtp_message msg;
	char out[SMTP_MESSAGE_MAX + 1];
	char stuffed[SMTP_MESSAGE_MAX * 2];
	char body[SMTP_MESSAGE_MAX + 100];
	int len;
	const char *from;
	const char *date;
	const char *to;
	const char *ctype;
	const char *comments;
	const char *mid;
	const char *reply;
	const char *subject;

	memset(&msg, 0, sizeof(msg));
	msg.from = "portal@example.org";
	msg.to[0] = "rob@blue-wave.net";
	msg.to_count = 1;
	msg.subject = "Welcome to Rob's Cafe";
	msg.body = "Line one\n.starts with a dot\n\nEmail: <rob@blue-wave.net>\n";
	msg.declared = "rob@blue-wave.net";
	msg.message_id = "<0123456789abcdef.0123456789abcdef0123456789abcdef@smtp.example.org>";
	msg.date = 1797000000;

	len = smtp_build_message(&msg, out, sizeof(out));
	check(len > 0, "message built");

	// Every header of the original portal's SendMail(), in its order
	from = strstr(out, "From: portal@example.org\r\n");
	date = strstr(out, "Date: Fri, 11 Dec 2026 14:40:00 +0000\r\n");
	to = strstr(out, "To: rob@blue-wave.net\r\n");
	ctype = strstr(out, "Content-Type: text/plain; charset=utf-8\r\n");
	comments = strstr(out, "Comments: UserDeclaredAddress; <rob@blue-wave.net>\r\n");
	mid = strstr(out, "Message-ID: <0123456789abcdef.0123456789abcdef0123456789abcdef@smtp.example.org>\r\n");
	reply = strstr(out, "Reply-To: portal@example.org\r\n");
	subject = strstr(out, "Subject: Welcome to Rob's Cafe\r\n");
	check(from == out, "From first");
	check(date != NULL && date > from, "Date");
	check(to != NULL && to > date, "To");
	check(ctype != NULL && ctype > to, "Content-Type: text/plain; charset=utf-8");
	check(comments != NULL && comments > ctype, "Comments: UserDeclaredAddress; <address>");
	check(mid != NULL && mid > comments, "Message-ID");
	check(reply != NULL && reply > mid, "Reply-To is the from address");
	check(subject != NULL && subject > reply, "Subject");
	check(strstr(out, "MIME-Version: 1.0\r\n") != NULL, "MIME-Version");
	check(strstr(out, "Content-Transfer-Encoding: 7bit\r\n") != NULL, "ASCII body: 7bit");
	check(strstr(out, "Auto-Submitted: auto-generated\r\n") != NULL, "Auto-Submitted");
	check(strstr(out, "Precedence: bulk\r\n") != NULL, "Precedence: bulk");
	check(strstr(out, "\r\n\r\nLine one\r\n.starts with a dot\r\n\r\nEmail: <rob@blue-wave.net>\r\n") != NULL, "body after a blank line, CR LF line ends");

	len = smtp_dot_stuff(out, stuffed, sizeof(stuffed));
	check(len > 0 && strstr(stuffed, "\r\n..starts with a dot\r\n") != NULL, "a line starting with a dot is dot-stuffed");
	check(len > 5 && strcmp(stuffed + len - 5, "\r\n.\r\n") == 0, "the message ends with CR LF . CR LF");

	msg.declared = NULL;
	msg.to[1] = "ops@example.org";
	msg.to_count = 2;
	msg.body = "Caf\xc3\xa9 =\nMAC Address: 00:2b:8f:fb:db:0b\x01\x1b[31m\n";
	len = smtp_build_message(&msg, out, sizeof(out));
	check(len > 0 && strstr(out, "To: rob@blue-wave.net, ops@example.org\r\n") != NULL, "two recipients in To");
	check(strstr(out, "Comments:") == NULL, "no Comments header for the operator");
	check(strstr(out, "Content-Transfer-Encoding: quoted-printable\r\n") != NULL, "non-ASCII body: quoted-printable");
	check(strstr(out, "Caf=C3=A9 =3D\r\n") != NULL, "quoted-printable body");
	check(strstr(out, "\x01") == NULL && strstr(out, "\x1b") == NULL, "control characters left out of the body");

	msg.to[0] = "rob@blue-wave.net\r\nBcc: x@y.z";
	check(smtp_build_message(&msg, out, sizeof(out)) == -1, "a bad To address is refused");
	msg.to[0] = "rob@blue-wave.net";
	msg.declared = "a b@c.d";
	check(smtp_build_message(&msg, out, sizeof(out)) == -1, "a bad declared address is refused");
	msg.declared = NULL;
	msg.from = "<portal@example.org>";
	check(smtp_build_message(&msg, out, sizeof(out)) == -1, "a bad from address is refused");
	msg.from = "portal@example.org";

	memset(body, 'x', SMTP_MESSAGE_MAX);
	body[SMTP_MESSAGE_MAX] = '\0';
	msg.body = body;
	check(smtp_build_message(&msg, out, sizeof(out)) == -1, "more than 16 KB: refused");

	memset(body, 'y', 2000);
	body[2000] = '\0';
	msg.body = body;
	len = smtp_build_message(&msg, out, sizeof(out));
	{
		const char *p = strstr(out, "\r\n\r\n") + 4;
		int ok = 1;

		while (*p != '\0') {
			const char *end = strstr(p, "\r\n");

			if (end == NULL || end - p > 998) {
				ok = 0;
				break;
			}

			p = end + 2;
		}

		check(len > 0 && ok, "long body lines are broken at 998");
	}
}

static void test_smtp_session(void)
{
	static const char *const replies[] = {
		"220 smtp.example.org ESMTP",
		"250-smtp.example.org",
		"250-SIZE 1000000",
		"250 STARTTLS",
		"220 go ahead",
		"250-smtp.example.org",
		"250-AUTH LOGIN PLAIN",
		"250 8BITMIME",
		"235 ok",
		"250 sender ok",
		"250 rcpt ok",
		"354 go",
		"250 queued",
		"221 bye",
		NULL
	};
	static const char *const login_replies[] = {
		"220 hi",
		"250-x",
		"250 AUTH LOGIN",
		"334 VXNlcm5hbWU6",
		"334 UGFzc3dvcmQ6",
		"235 ok",
		"250 ok",
		"550 no such user",
		NULL
	};
	static const char *const no_starttls[] = {"220 hi", "250-x", "250 AUTH PLAIN", NULL};
	static const char *const multi_bad[] = {"220 hi", "250-x", "251 mixed", NULL};
	struct script s;
	struct mailio io;
	struct smtp_params params;
	char err[256];
	const char *message = "Subject: x\r\n\r\n.dot\r\n";

	memset(&params, 0, sizeof(params));
	params.starttls = 1;
	params.user = "portal@example.org";
	params.password = "s3cret!";
	params.from = "portal@example.org";
	params.to[0] = "rob@blue-wave.net";
	params.to_count = 1;

	fake_io(&s, replies, &io);
	check(smtp_send(&io, &params, message, err, sizeof(err)) == 0, "SMTP: STARTTLS, AUTH PLAIN and the message");
	check(s.starttls_done, "SMTP: TLS started");
	check(strncmp(s.sent, "EHLO localhost\r\nSTARTTLS\r\nEHLO localhost\r\nAUTH PLAIN ", 51) == 0, "SMTP: EHLO localhost as the original, EHLO again after STARTTLS");
	check(strstr(s.sent, "MAIL FROM:<portal@example.org>\r\nRCPT TO:<rob@blue-wave.net>\r\nDATA\r\n") != NULL, "SMTP: MAIL FROM, RCPT TO, DATA");
	check(strstr(s.sent, "\r\n..dot\r\n.\r\n") != NULL, "SMTP: the message is dot-stuffed and ended");
	check(strstr(s.sent, "QUIT\r\n") != NULL, "SMTP: QUIT");
	check(strstr(s.shown, "s3cret") == NULL && strstr(s.shown, "AHBvcnRhbE") == NULL && strstr(s.shown, "AUTH PLAIN ***") != NULL, "SMTP: the AUTH PLAIN payload is never shown");

	params.starttls = 0;
	fake_io(&s, login_replies, &io);
	check(smtp_send(&io, &params, message, err, sizeof(err)) == -1 && strstr(err, "RCPT TO") != NULL && strstr(err, "550") != NULL, "SMTP: AUTH LOGIN, then a refused recipient is the error");
	check(strstr(s.shown, "AUTH LOGIN\n***\n***\n") != NULL, "SMTP: AUTH LOGIN user and password are shown as ***");

	params.starttls = 1;
	fake_io(&s, no_starttls, &io);
	check(smtp_send(&io, &params, message, err, sizeof(err)) == -1 && strstr(err, "STARTTLS") != NULL, "SMTP: no STARTTLS offered: stop");
	check(strstr(s.sent, "AUTH") == NULL, "SMTP: no password sent without TLS");

	fake_io(&s, replies, &io);
	s.starttls_fail = 1;
	check(smtp_send(&io, &params, message, err, sizeof(err)) == -1 && strstr(err, "certificate") != NULL, "SMTP: a failed certificate check ends the job");
	check(strstr(s.sent, "AUTH") == NULL, "SMTP: no password sent after a failed certificate check");

	params.starttls = 0;
	fake_io(&s, multi_bad, &io);
	check(smtp_send(&io, &params, message, err, sizeof(err)) == -1 && strstr(err, "not SMTP") != NULL, "SMTP: mixed codes in one reply");

	{
		static const char *const closed[] = {"220 hi", "250-x", NULL};

		fake_io(&s, closed, &io);
		check(smtp_send(&io, &params, message, err, sizeof(err)) == -1 && strstr(err, "closed") != NULL, "SMTP: a truncated reply");
	}

	params.to[0] = "rob@blue-wave.net>\r\nRCPT TO:<x@y.z";
	fake_io(&s, replies, &io);
	check(smtp_send(&io, &params, message, err, sizeof(err)) == -1 && s.sent[0] == '\0', "SMTP: a crafted address is refused before any command");
}

int main(void)
{
	test_imap_quote();
	test_imap_parsers();
	test_imap_session();
	test_smtp_parsers();
	test_smtp_message();
	test_smtp_session();
	return finish("mail");
}
