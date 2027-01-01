/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file email.h
    @brief Email in the daemon: the block list check at login, and (with email_enable 1) welcome
    emails, bounce learning, blocked-attempt counting and the MAC blacklist, and the operator digest
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The daemon never talks to a mail server: jobs go to "opennds email_job", one at a time, from the
    email thread, so a login never waits for a mail server.
*/

#ifndef _EMAIL_H_
#define _EMAIL_H_

#include <stdio.h>

/** @brief Read the options and lists, and with email_enable 1 start the email thread */
void email_start(void);

/**
 * @brief Check an address typed on the login page (section 14.10 and 16.7 A)
 *
 * address may be NULL or "" (nothing to check). attempts_left gets the blocked attempts the MAC has
 * left before it is blacklisted, or 0. Returns 0 if the login may go on, else PAGES_LOGIN_INVALID,
 * PAGES_LOGIN_EMAIL_BLOCKED or PAGES_LOGIN_BLACKLISTED (the refusal is logged).
 */
int email_login_check(const char *mac, const char *address, int *attempts_left);

/**
 * @brief Is this MAC blacklisted (learned, or in /etc/opennds/mac_blacklist)? Always 0 without email_enable 1.
 * Nothing is logged or counted: the login page and the login form use it to show the blocked page at once.
 */
int email_mac_blacklisted(const char *mac);

/**
 * @brief A client has logged in with an address: queue the welcome email, mark the address pending
 * and add the login event. details is the log text of the login fields (name=value, ...).
 */
void email_login_done(const char *mac, const char *ip, const char *address, const char *lang, const char *details, const char *client_type, const char *user_agent, const char *url);

/** @brief The email address, language and log text of a FAS login (email_fas_check()) */
struct email_fas_login {
	char address[256];	/**< the emailaddress= value, or "" if there is none */
	char lang[32];		/**< the lang= value as the FAS sent it (not checked), or "" */
	char details[1024];	/**< the log text of the custom string (user=..., email=...) */
};

/**
 * @brief Check a login from a FAS, local or remote, at any fas_secure_enabled level
 *
 * custom is the custom string as the FAS sent it (base64). When it holds an email address
 * (emailaddress=, as the built-in login and the name/email FAS write it), the address gets the
 * same checks as one typed on the built-in login page (email_login_check()), including the MAC
 * blacklist. A login without an email address is not checked. login gets the address, the lang=
 * value and the log text (an empty address if there is none). Returns 0 if the login may go on,
 * else PAGES_LOGIN_INVALID, PAGES_LOGIN_EMAIL_BLOCKED or PAGES_LOGIN_BLACKLISTED. Call it once for
 * each login, before BinAuth: each blocked attempt is counted.
 */
int email_fas_check(const char *mac, const char *custom, struct email_fas_login *login, int *attempts_left);

/** @brief "opennds email_status": the state of email, as text */
void email_status(FILE *fp);

/** @brief The "email" object of "opennds status" (with a comma after it if comma is 1) */
void email_status_json(FILE *fp, int comma);

/**
 * @brief "opennds blacklist [<mac> [remove]]": list the blacklisted MACs (learned and from
 * /etc/opennds/mac_blacklist), check one, or remove a learned one (from RAM, and its records from
 * the mailbox). args is "", "<mac>" or "<mac>,remove". The answer is written to fp as text.
 */
void email_blacklist(FILE *fp, const char *args);

/**
 * @brief "opennds blocklist [<address> [remove]]": list the learned (bounced) addresses, check one
 * against them and the block lists, or remove a learned one (from RAM, and its bounces and records
 * from the mailbox). args is "", "<address>" or "<address>,remove".
 */
void email_blocklist(FILE *fp, const char *args);

#endif /* _EMAIL_H_ */
