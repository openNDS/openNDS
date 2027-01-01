/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file smtp.h
    @brief Sending a message by SMTP, and building the message
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The message has the headers of the original BlueWave portal's SendMail(), which keep receiving
    servers such as Gmail happy, in the same order:

      From, Date, To, Content-Type: text/plain; charset=utf-8,
      Comments: UserDeclaredAddress; <address>   (messages to a visitor),
      Message-ID: <16 hex.32 hex@smtp server>, Reply-To (the from address), Subject

    and also MIME-Version: 1.0, Content-Transfer-Encoding (7bit, or quoted-printable for text that
    is not ASCII), Auto-Submitted: auto-generated and Precedence: bulk, so mailbox rules and out of
    office replies treat it as automatic. No text typed by a visitor is put in a header: only an
    address that passed emailcheck_syntax_ok(), which cannot hold a space, quote, angle bracket or
    line break.

    The conversation: greeting, EHLO, STARTTLS and EHLO again (port 587), AUTH PLAIN or AUTH LOGIN
    (only after TLS is up), MAIL FROM, RCPT TO, DATA, the dot-stuffed message, QUIT.
*/

#ifndef _NDS_SMTP_H_
#define _NDS_SMTP_H_

#include <stddef.h>
#include <time.h>

#include "mailio.h"

/** @brief The largest message sent, headers included */
#define SMTP_MESSAGE_MAX (16 * 1024)

/** @brief The most recipients of one message */
#define SMTP_TO_MAX 6

/** @brief The name given with EHLO, as the original portal did */
#define SMTP_EHLO_NAME "localhost"

/* What the server said it can do, in its EHLO reply */
#define SMTP_CAP_STARTTLS 1
#define SMTP_CAP_AUTH_PLAIN 2
#define SMTP_CAP_AUTH_LOGIN 4
#define SMTP_CAP_8BITMIME 8

struct smtp_message {
	const char *from;		/**< the sender, from /etc/config/opennds_email */
	const char *to[SMTP_TO_MAX];	/**< the recipients */
	int to_count;
	const char *subject;		/**< UTF-8; control characters are left out, and it is RFC 2047 encoded if not ASCII */
	const char *body;		/**< UTF-8 text, lines ended by \n */
	const char *declared;		/**< the visitor's address for the Comments: UserDeclaredAddress header, or NULL */
	const char *message_id;		/**< from smtp_message_id() */
	time_t date;
};

struct smtp_params {
	int starttls;			/**< 1: the connection is plain, and STARTTLS must be done first */
	const char *user;		/**< "" or NULL: no AUTH */
	const char *password;
	const char *from;
	const char *to[SMTP_TO_MAX];
	int to_count;
};

/**
 * @brief Read the code of a reply line: "250-text" or "250 text"
 *
 * more is set to 1 if more lines of the reply follow. Returns the code (100 to 599), or -1.
 */
int smtp_reply_code(const char *line, int *more);

/** @brief The capabilities in one EHLO reply line (after the code), as SMTP_CAP_ bits */
int smtp_ehlo_caps(const char *line);

/** @brief The AUTH PLAIN string: base64 of NUL user NUL password. Returns 0 or -1. */
int smtp_auth_plain(const char *user, const char *password, char *out, size_t out_size);

/** @brief An RFC 5322 date, in UTC: "Fri, 11 Dec 2026 10:04:00 +0000" */
void smtp_date(time_t when, char *out, size_t out_size);

/**
 * @brief A Message-ID in the form of the original portal: <16 hex.32 hex@server>
 *
 * The first part is from a hash of the time and unique (random) bytes, the second the first 32 hex
 * of the SHA-256 of the recipients as the original did. out needs 64 + strlen(server) bytes.
 */
void smtp_message_id(const char *to, const char *server, time_t when, const unsigned char *unique, size_t unique_len, char *out, size_t out_size);

/** @brief The Subject header value: control characters left out, RFC 2047 (UTF-8, base64) if not ASCII. Returns 0 or -1. */
int smtp_encode_subject(const char *subject, char *out, size_t out_size);

/** @brief Is this address safe to put in an SMTP command and a header? (emailcheck_syntax_ok) Returns 1 or 0. */
int smtp_address_ok(const char *addr);

/**
 * @brief Build the message: headers, a blank line, then the body, with CR LF line ends
 *
 * Lines of the body longer than 998 bytes are broken. Returns the length, or -1 (an address is not
 * good, or it does not fit in out or SMTP_MESSAGE_MAX).
 */
int smtp_build_message(const struct smtp_message *msg, char *out, size_t out_size);

/** @brief Dot-stuff a message for DATA and add the ending ".\r\n". Returns the length, or -1. */
int smtp_dot_stuff(const char *msg, char *out, size_t out_size);

/**
 * @brief The SMTP conversation, on a connection that is up (and has TLS unless params->starttls)
 *
 * Returns 0 if the server took the message, or -1 with the reason in err (the server's reply,
 * never a password).
 */
int smtp_send(const struct mailio *io, const struct smtp_params *params, const char *message, char *err, size_t err_size);

#endif /* _NDS_SMTP_H_ */
