/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file portal.h
    @brief The built-in portal pages: values from the config and the client
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _PORTAL_H_
#define _PORTAL_H_

#include "client_list.h"
#include "lib/loginfields.h"

/** @brief Is the status page (and the 511 page) the built-in one? Returns 1 or 0.
 *
 * It is unless statuspath names a custom script. The v11 default script
 * (client_params.sh) also means the built-in page.
 */
int portal_builtin_status(void);

/** @brief Remember a visitor's language choice (?lang=), if that language is offered */
void portal_remember_language(t_client *client, const char *requested);

/** @brief A gateway URL: http://<gatewayaddress>/<dir>/, or http://<gatewayaddress>/ if dir is NULL */
void portal_url(char *out, size_t out_size, const char *dir);

/** @brief Note the address the request this thread is answering came from, its Host header (or NULL),
 * and its Accept-Language header (or NULL), for the functions below. The links use the gateway FQDN
 * (status.client by default) unless the client used an address of the gateway, or dnsmasq does not
 * answer the FQDN for the client's address family. Accept-Language is used when the visitor has not
 * already chosen a language.
 */
void portal_request_from(const char *ip, const char *host, const char *accept_language);

/** @brief The web server for this request: the gateway FQDN (with the port from the Host header when the client used one), else [gw_ip6]:port for an IPv6 client, else gw_address */
const char *portal_gw_address(void);

/** @brief The web server's address:port for this request: [gw_ip6]:port for an IPv6 client, else gw_address.
 * The gatewayaddress sent to a FAS and kept in the client data is always this address.
 */
const char *portal_gw_ip_address(void);

/** @brief The gateway host for this request: [gw_ip6] for an IPv6 client, else gw_ip */
const char *portal_gw_host(void);

/** @brief The gateway host for URLs: the gateway FQDN, else portal_gw_host() */
const char *portal_gw_url_host(void);

/** @brief The FAS url for this request: for a FAS on this router, by the FQDN or the client's address family; else fas_url */
const char *portal_fas_url(void);

/* The pages. Each returns the HTML in the client's language, or NULL.
 * The caller frees the result. The caller must not hold the client list lock.
 */

/** @brief The fields of the login page: for login option 2 config->login_fields, or username and email;
 * for login option 5 the theme's fields (none for click to continue). In login option 5 the result is
 * this thread's copy, good until the next call from the same thread.
 */
const struct loginfields *login_fields_in_use(void);

/** @brief Values typed on the login page, carried to the terms page and back.
 * value[i] is what was typed in field i of config->login_fields: NULL, or already checked
 * (loginfields_value_keep). A ticked checkbox is "yes". agreed is 1 if the terms box was ticked.
 * invalid is why the details were not accepted (PAGES_LOGIN_INVALID, PAGES_LOGIN_EMAIL_BLOCKED or
 * PAGES_LOGIN_BLACKLISTED), or 0: the login page then says so. attempts_left, if above 0, is
 * how many more blocked attempts this device has before it is blacklisted.
 * A NULL form pointer is the same as empty fields.
 */
struct portal_login_form {
	const char *value[LOGINFIELDS_MAX];
	int agreed;
	int invalid;
	int attempts_left;
};

/** @brief Login option 5: is the theme folder in use? It is checked, and its fields file read again if it changed. Returns 1 or 0. */
int portal_theme_active(void);

/** @brief Is the first login page the form (login.html)? Login option 2, or a login option 5 theme with login = form. Returns 1 or 0. */
int portal_login_is_form(void);

/** @brief Login option 5: does the theme show its page before login (before_login = yes and templates/before.html)? Returns 1 or 0. */
int portal_before_login(void);

/** @brief Login option 5: the file to send for /theme/<name>, from the theme's assets folder. Returns 0, or -1 (not found or not allowed). */
int portal_theme_asset(const char *name, char *path, size_t path_size);

/** @brief Login option 5: "<theme_path> (ok, login form, before_login yes)" or "<theme_path> (built-in pages used: <reason>)" */
void portal_theme_status(char *out, size_t out_size);

/** @brief Login option 5: log the theme in use and its templates, at startup */
void portal_theme_startup(void);

/** @brief Login option 5: the page before login, whose Continue goes to the first login page with before=done */
char *portal_before_page(t_client *client, const char *fas);

/** @brief The click to continue page (builtin_login 1) or the login page (2, or 5 with login = form) */
char *portal_login_page(t_client *client, const char *fas, const struct portal_login_form *form);

/** @brief The terms of service page. Back returns to the login page, or to the status page when fas is NULL (already logged in). */
char *portal_terms_page(t_client *client, const char *fas, const struct portal_login_form *form);

/** @brief The blocked device page (a blacklisted MAC). It has no login control and no form. */
char *portal_blacklisted_page(t_client *client);

/** @brief The access denied page (login_option_enabled 4, trusted only). It has no login control. */
char *portal_denied_page(t_client *client);

/** @brief The status page: time left, data used and Log out */
char *portal_status_page(t_client *client);

/** @brief The language a MAC address chose before, copied to out, or "" */
void portal_remembered_language(const char *mac, char *out, size_t out_size);

/**
 * @brief The language for the email of a FAS login: requested (the lang= of the custom string) if
 * it is offered, else client_lang (the client's choice on the pages), else the language this MAC
 * chose before, else "" (the language option). Do not hold the client list lock.
 */
void portal_fas_language(const char *mac, const char *requested, const char *client_lang, char *out, size_t out_size);

/** @brief The welcome page, shown once after a built-in login */
char *portal_welcome_page(t_client *client);

/** @brief The please wait page, shown while the login completes */
char *portal_wait_page(t_client *client);

/** @brief The error page. Try again starts the login again. */
char *portal_error_page(t_client *client);

/** @brief The 511 (log in first) page: the welcome page with Continue going to the login
 *
 * lang is the client's language choice, or "" or NULL for the default.
 */
char *portal_511_page(const char *lang);

/** @brief The FAS enrolment waiting page (HTTP 503), with the pairing code if there is one */
char *portal_pending_page(t_client *client, const char *pairing_code);

#endif /* _PORTAL_H_ */
