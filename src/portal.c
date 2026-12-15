/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file portal.c
    @brief The built-in portal pages: values from the config and the client
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The pages are built by src/lib/pages.c from the templates and language
    files in the pages folder (option pagesdir). This file fills in the run
    time values: the gateway name, the links, the hidden form fields, the
    terms of service fill-ins and the client's session figures.

    All links are full gateway URLs (http://<gatewayaddress>/...), so the
    pages also work when served for another host name (the 511 page).
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <sys/stat.h>

#include "common.h"
#include "conf.h"
#include "debug.h"
#include "safe.h"
#include "client_list.h"
#include "firewall.h"
#include "http_microhttpd_utils.h"
#include "portal.h"
#include "lib/pages.h"
#include "lib/brand.h"
#include "lib/net.h"
#include "lib/theme.h"
#include "lib/codec.h"
#include "lib/session.h"

/* What differs from page to page */
struct portal_page {
	const char *name;
	const char *form_action;
	const char *lang_form_action;
	const char *terms_url;
	const char *hidden_main;
	const char *hidden_lang;
	const char *continue_url;
	const char *pairing_code;
	const struct loginfields *login_fields;
	const char *const *login_values;
	int login_invalid;
	int login_attempts_left;
	int agreed;
	const struct pages_status *status;
	const char *before_continue_url;
	int no_theme;
};

int portal_builtin_status(void)
{
	s_config *config = config_get_config();

	// A theme has its own status page; a custom statuspath script is not used with login option 5
	if (config->login_option_enabled == LOGIN_OPTION_THEME) {
		return 1;
	}

	if (config->status_path == NULL || config->status_path[0] == '\0') {
		return 1;
	}

	if (strcmp(config->status_path, LEGACY_STATUSPATH) == 0) {
		return 1;
	}

	return 0;
}

/* 1 while this thread answers a request that came over IPv6 (each web server has its own thread) */
static __thread int request_ip6;

/* 1 while this thread answers a request whose links use the gateway FQDN, not an address */
static __thread int request_by_name;

/* The FQDN, with the port from the Host header when the client used one (for example status.client:2050) */
static __thread char request_gw[256];

/* Accept-Language of this request, or NULL */
static __thread const char *request_accept;

/* If Host is the gateway FQDN, optionally with a port, write "fqdn" or "fqdn:port"
 * to out (canonical spelling). Returns 1 if it matches, 0 if not. */
static int host_header_fqdn(const char *host, const char *fqdn, char *out, size_t out_size)
{
	size_t name_len;
	const char *rest;
	const char *p;

	if (host == NULL || fqdn == NULL || fqdn[0] == '\0' || out == NULL || out_size == 0) {
		return 0;
	}

	name_len = strlen(fqdn);

	if (strncasecmp(host, fqdn, name_len) != 0) {
		return 0;
	}

	rest = host + name_len;

	if (rest[0] == '\0') {
		return safe_snprintf(out, out_size, "%s", fqdn) >= 0;
	}

	if (rest[0] != ':') {
		return 0;
	}

	rest++;

	if (rest[0] == '\0') {
		return 0;
	}

	for (p = rest; *p != '\0'; p++) {
		if (*p < '0' || *p > '9') {
			return 0;
		}
	}

	return safe_snprintf(out, out_size, "%s:%s", fqdn, rest) >= 0;
}

void portal_request_from(const char *ip, const char *host, const char *accept_language)
{
	s_config *config = config_get_config();

	request_ip6 = 0;
	request_by_name = 0;
	request_gw[0] = '\0';
	request_accept = accept_language;

	if (ip != NULL && strchr(ip, ':') != NULL && config->gw_address6 != NULL) {
		request_ip6 = 1;
	}

	// The links use the gateway FQDN if dnsmasq answers it (for this family),
	// unless the client used an address of the gateway
	if (config->gw_fqdn_dns == NULL) {
		return;
	}

	if (request_ip6 && config->gw_ip6 == NULL) {
		return;
	}

	// A client that asked for the gateway by one of its addresses keeps using it
	if (net_host_is_gateway(host, config->gw_ip, config->gw_ip6, config->gw_port, NULL)) {
		return;
	}

	request_by_name = 1;

	// Keep the port the client used, so links stay on the same origin.
	// The splash redirect is http://status.client:2050/...; a page opened
	// at http://status.client/ (port 80) has no port in the Host header.
	host_header_fqdn(host, config->gw_fqdn, request_gw, sizeof(request_gw));
}

const char *portal_gw_address(void)
{
	s_config *config = config_get_config();

	// http://<gateway FQDN>/ reaches the web server: port 80 to the gateway is redirected to gatewayport
	if (request_by_name) {
		if (request_gw[0] != '\0') {
			return request_gw;
		}

		return config->gw_fqdn;
	}

	if (request_ip6) {
		return config->gw_address6;
	}

	return config->gw_address;
}

const char *portal_gw_ip_address(void)
{
	s_config *config = config_get_config();

	if (request_ip6) {
		return config->gw_address6;
	}

	return config->gw_address;
}

const char *portal_gw_host(void)
{
	s_config *config = config_get_config();

	if (request_ip6) {
		return config->gw_host6;
	}

	return config->gw_ip;
}

/* The host for the gateway URL: the gateway FQDN, or the address of the family of this request */
const char *portal_gw_url_host(void)
{
	s_config *config = config_get_config();

	if (request_by_name) {
		return config->gw_fqdn;
	}

	return portal_gw_host();
}

const char *portal_fas_url(void)
{
	s_config *config = config_get_config();

	// The FAS on this router by the gateway FQDN (the built-in login): its name for a client that used the name
	if (config->fas_url4 != NULL && request_by_name) {
		return config->fas_url;
	}

	if (request_ip6 && config->fas_url6 != NULL) {
		return config->fas_url6;
	}

	if (config->fas_url4 != NULL) {
		return config->fas_url4;
	}

	return config->fas_url;
}

void portal_url(char *out, size_t out_size, const char *dir)
{
	if (dir == NULL) {
		snprintf(out, out_size, "http://%s/", portal_gw_address());
	} else {
		snprintf(out, out_size, "http://%s/%s/", portal_gw_address(), dir);
	}
}

/* The language visitors chose, kept after their client record ends */
static struct pages_lang_memory lang_memory;
static pthread_mutex_t lang_memory_mutex = PTHREAD_MUTEX_INITIALIZER;

void portal_remembered_language(const char *mac, char *out, size_t out_size)
{
	pthread_mutex_lock(&lang_memory_mutex);
	pages_lang_memory_get(&lang_memory, mac, out, out_size);
	pthread_mutex_unlock(&lang_memory_mutex);
}

void portal_fas_language(const char *mac, const char *requested, const char *client_lang, char *out, size_t out_size)
{
	s_config *config = config_get_config();
	struct pages_langs *langs;
	int i;

	if (out_size == 0) {
		return;
	}

	out[0] = '\0';

	if (requested != NULL && requested[0] != '\0' && pages_code_valid(requested)) {
		langs = safe_calloc(sizeof(*langs));
		pages_languages_from(config->pages_dir, PAGES_OPERATOR_LANG_DIR, config->languages, langs);

		for (i = 0; i < langs->count; i++) {
			if (strcmp(langs->lang[i].code, requested) == 0) {
				snprintf(out, out_size, "%s", requested);
				break;
			}
		}

		free(langs);

		if (out[0] != '\0') {
			return;
		}

		debug(LOG_DEBUG, "FAS login from [%s]: language [%s] is not offered", mac, requested);
	}

	if (client_lang != NULL && client_lang[0] != '\0') {
		snprintf(out, out_size, "%s", client_lang);
		return;
	}

	portal_remembered_language(mac, out, out_size);
}

void portal_remember_language(t_client *client, const char *requested)
{
	s_config *config = config_get_config();
	struct pages_langs *langs;
	int i;

	if (client == NULL || requested == NULL || !pages_code_valid(requested)) {
		return;
	}

	langs = safe_calloc(sizeof(*langs));
	pages_languages_from(config->pages_dir, PAGES_OPERATOR_LANG_DIR, config->languages, langs);

	for (i = 0; i < langs->count; i++) {
		if (strcmp(langs->lang[i].code, requested) == 0) {
			LOCK_CLIENT_LIST();
			snprintf(client->lang, sizeof(client->lang), "%s", requested);
			pthread_mutex_lock(&lang_memory_mutex);
			pages_lang_memory_set(&lang_memory, client->mac, requested);
			pthread_mutex_unlock(&lang_memory_mutex);
			UNLOCK_CLIENT_LIST();
			debug(LOG_DEBUG, "Client [%s] chose language [%s]", client->mac, requested);
			break;
		}
	}

	free(langs);
}

/*
 * The client's language choice, or "". A new client record gets the
 * language this MAC chose before, so it lasts across a log out and a
 * new login. The page builders must not hold the client list lock.
 */
static void client_lang(t_client *client, char *out, size_t out_size)
{
	out[0] = '\0';

	if (client == NULL) {
		return;
	}

	LOCK_CLIENT_LIST();

	if (client->lang[0] == '\0' && client->mac != NULL) {
		pthread_mutex_lock(&lang_memory_mutex);
		pages_lang_memory_get(&lang_memory, client->mac, client->lang, sizeof(client->lang));
		pthread_mutex_unlock(&lang_memory_mutex);
	}

	snprintf(out, out_size, "%s", client->lang);
	UNLOCK_CLIENT_LIST();
}

/* Append one hidden field to fields (a string from safe_calloc, or NULL). Returns the new string. */
static char *add_hidden(char *fields, const char *name, const char *value)
{
	char *escaped;
	char *joined = NULL;

	escaped = pages_escape(value);

	if (escaped == NULL) {
		return fields;
	}

	if (fields == NULL) {
		safe_asprintf(&joined, "<input type=\"hidden\" name=\"%s\" value=\"%s\">", name, escaped);
	} else {
		// The fields go where the template comment was, so each one starts a new, indented line
		safe_asprintf(&joined, "%s\n        <input type=\"hidden\" name=\"%s\" value=\"%s\">", fields, name, escaped);
		free(fields);
	}

	free(escaped);
	return joined;
}

/*
 * Login option 5: the theme in use. The folder is checked, and the fields file read again when it
 * changes, at each page. A fields file with errors does not replace the last good one.
 */
#define THEME_WARNINGS_KEPT 32

static pthread_mutex_t theme_mutex = PTHREAD_MUTEX_INITIALIZER;
static int theme_active;
static char theme_reason[160];
static struct theme_settings theme_settings;
static int theme_have_good;
static int theme_fields_found;
static time_t theme_fields_mtime;
static off_t theme_fields_size;

/* The warnings already logged, so each is logged once (until the fields file changes) */
static pthread_mutex_t theme_warn_mutex = PTHREAD_MUTEX_INITIALIZER;
static char theme_warned[THEME_WARNINGS_KEPT][200];
static int theme_warned_count;
static int theme_warned_next;

/* This request's copy of the theme settings: each web request is answered by one thread */
static __thread struct theme_settings theme_request;

/* Log a theme problem, once */
static void theme_warn(const char *text)
{
	char shown[200];
	int i;

	snprintf(shown, sizeof(shown), "%s", text);
	pthread_mutex_lock(&theme_warn_mutex);

	for (i = 0; i < theme_warned_count; i++) {
		if (strcmp(theme_warned[i], shown) == 0) {
			pthread_mutex_unlock(&theme_warn_mutex);
			return;
		}
	}

	snprintf(theme_warned[theme_warned_next], sizeof(theme_warned[theme_warned_next]), "%s", shown);
	theme_warned_next = (theme_warned_next + 1) % THEME_WARNINGS_KEPT;

	if (theme_warned_count < THEME_WARNINGS_KEPT) {
		theme_warned_count++;
	}

	pthread_mutex_unlock(&theme_warn_mutex);
	debug(LOG_WARNING, "theme: %s", text);
}

/* Forget the warnings already logged, so the problems of a changed theme are logged again */
static void theme_warn_reset(void)
{
	pthread_mutex_lock(&theme_warn_mutex);
	theme_warned_count = 0;
	theme_warned_next = 0;
	pthread_mutex_unlock(&theme_warn_mutex);
}

/* Read the fields file again if it changed. Call with theme_mutex held. */
static void theme_read_fields(const char *dir)
{
	struct theme_settings fresh;
	struct stat st;
	char path[512];
	char reason[256];
	char *text;
	int rc;
	int bad;

	rc = theme_file(dir, NULL, "fields", THEME_FIELDS_MAX, path, sizeof(path), reason, sizeof(reason));

	if (rc == THEME_FILE_MISSING) {
		if (theme_fields_found || !theme_have_good) {
			// No fields file: click to continue, no page before login
			memset(&theme_settings, 0, sizeof(theme_settings));
			theme_have_good = 1;
			theme_fields_found = 0;
		}

		return;
	}

	if (rc == THEME_FILE_REFUSED) {
		theme_warn(reason);
		return;
	}

	if (stat(path, &st) != 0) {
		return;
	}

	if (theme_fields_found && st.st_mtime == theme_fields_mtime && st.st_size == theme_fields_size) {
		return;
	}

	theme_warn_reset();
	theme_fields_found = 1;
	theme_fields_mtime = st.st_mtime;
	theme_fields_size = st.st_size;
	text = theme_read_file(path, THEME_FIELDS_MAX);

	if (text == NULL) {
		theme_warn("the fields file cannot be read");
		return;
	}

	bad = theme_parse_fields(text, &fresh, theme_warn);
	free(text);

	if (bad > 0 && theme_have_good) {
		theme_warn("the fields file has errors, so the last good one is still used");
		return;
	}

	theme_settings = fresh;
	theme_have_good = 1;

	if (fresh.login == THEME_LOGIN_CONTINUE && fresh.fields.count > 0) {
		theme_warn("the fields file has fields but login = continue, so the fields are not shown");
	}

	debug(LOG_INFO, "theme: fields file read: %d fields, login %s, before_login %s",
		fresh.fields.count,
		theme_login_form(&fresh) ? "form" : "continue",
		fresh.before_login ? "yes" : "no");
}

/* Check the theme. Returns 1 if login option 5 uses it, with this request's copy of the settings in theme_request. */
static int theme_check(void)
{
	s_config *config = config_get_config();
	struct stat st;
	const char *dir = config->theme_path;
	char reason[160];
	int active = 0;

	if (config->builtin_login != LOGIN_OPTION_THEME) {
		return 0;
	}

	reason[0] = '\0';

	if (dir == NULL || dir[0] == '\0') {
		snprintf(reason, sizeof(reason), "theme_path is not set");
	} else if (!theme_path_ok(dir)) {
		snprintf(reason, sizeof(reason), "theme_path must be an absolute path without . or .. parts");
	} else if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
		snprintf(reason, sizeof(reason), "theme_path %s is not a folder", dir);
	} else {
		active = 1;
	}

	pthread_mutex_lock(&theme_mutex);

	if (!active) {
		if (theme_active || strcmp(theme_reason, reason) != 0) {
			debug(LOG_WARNING, "theme: the built-in pages are used: %s", reason);
		}

		theme_active = 0;
		snprintf(theme_reason, sizeof(theme_reason), "%s", reason);
		pthread_mutex_unlock(&theme_mutex);
		return 0;
	}

	if (!theme_active) {
		theme_reason[0] = '\0';
		theme_have_good = 0;
		theme_fields_found = 0;
		theme_warn_reset();
	}

	theme_active = 1;
	theme_read_fields(dir);
	theme_request = theme_settings;
	pthread_mutex_unlock(&theme_mutex);
	return 1;
}

int portal_theme_active(void)
{
	return theme_check();
}

int portal_login_is_form(void)
{
	s_config *config = config_get_config();

	if (config->builtin_login == 2) {
		return 1;
	}

	if (config->builtin_login != LOGIN_OPTION_THEME) {
		return 0;
	}

	if (theme_check()) {
		return theme_login_form(&theme_request);
	}

	// No usable theme: the built-in pages, with the login_fields form if that list is set
	return config->login_fields_custom;
}

int portal_before_login(void)
{
	s_config *config = config_get_config();
	char path[512];
	char reason[256];
	int rc;

	if (!theme_check() || !theme_request.before_login) {
		return 0;
	}

	rc = theme_file(config->theme_path, "templates", "before.html", THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason));

	if (rc == THEME_FILE_MISSING) {
		theme_warn("before_login is yes but templates/before.html is missing, so the page is skipped");
		return 0;
	}

	if (rc != THEME_FILE_OK) {
		theme_warn(reason);
		return 0;
	}

	return 1;
}

int portal_theme_asset(const char *name, char *path, size_t path_size)
{
	s_config *config = config_get_config();
	char reason[256];
	int rc;

	if (!theme_check()) {
		return -1;
	}

	rc = theme_asset(config->theme_path, name, path, path_size, reason, sizeof(reason));

	if (rc == THEME_FILE_REFUSED) {
		theme_warn(reason);
	}

	if (rc != THEME_FILE_OK) {
		return -1;
	}

	return 0;
}

void portal_theme_status(char *out, size_t out_size)
{
	s_config *config = config_get_config();

	if (theme_check()) {
		snprintf(out, out_size, "%s (ok, login %s, before_login %s)",
			config->theme_path,
			theme_login_form(&theme_request) ? "form" : "continue",
			theme_request.before_login ? "yes" : "no");
		return;
	}

	pthread_mutex_lock(&theme_mutex);
	snprintf(out, out_size, "%s (built-in pages used: %s)",
		(config->theme_path && config->theme_path[0]) ? config->theme_path : "-",
		theme_reason);
	pthread_mutex_unlock(&theme_mutex);
}

void portal_theme_startup(void)
{
	s_config *config = config_get_config();
	static const char *const pages[] = {"before", "splash", "login", "terms", "wait", "welcome", "status", "error", NULL};
	char found[256];
	char name[32];
	char path[512];
	char reason[256];
	char status[400];
	int i;

	if (config->builtin_login != LOGIN_OPTION_THEME) {
		return;
	}

	if (config->status_path != NULL && config->status_path[0] != '\0' && strcmp(config->status_path, LEGACY_STATUSPATH) != 0) {
		debug(LOG_NOTICE, "statuspath is not used with login option 5: the status page is the theme's (or the built-in one)");
	}

	portal_theme_status(status, sizeof(status));
	debug(LOG_NOTICE, "Theme: %s", status);

	if (!theme_check()) {
		return;
	}

	found[0] = '\0';

	for (i = 0; pages[i] != NULL; i++) {
		snprintf(name, sizeof(name), "%s.html", pages[i]);

		if (theme_file(config->theme_path, "templates", name, THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_OK) {
			strncat(found, " ", sizeof(found) - strlen(found) - 1);
			strncat(found, pages[i], sizeof(found) - strlen(found) - 1);
		}
	}

	debug(LOG_NOTICE, "Theme templates:%s (the others are the built-in ones)", found[0] ? found : " none");
}

/* The fields of the login page: login_fields, or username and email; in login option 5 the theme's */
const struct loginfields *login_fields_in_use(void)
{
	static struct loginfields standard;
	s_config *config = config_get_config();

	if (config->builtin_login == LOGIN_OPTION_THEME && theme_check()) {
		// Click to continue shows no fields
		if (!theme_login_form(&theme_request)) {
			theme_request.fields.count = 0;
		}

		return &theme_request.fields;
	}

	if (config->login_fields.count > 0) {
		return &config->login_fields;
	}

	loginfields_default(&standard);
	return &standard;
}

/* {{v:username}} and {{v:email}}, for a login template of the operator's that still uses them */
static void login_named_values(struct pages_page *page, const struct portal_page *spec)
{
	const struct loginfields *fields = login_fields_in_use();
	const char *username = "";
	const char *email = "";
	int i;

	if (spec->login_values != NULL) {
		for (i = 0; i < fields->count; i++) {
			if (spec->login_values[i] == NULL) {
				continue;
			}

			if (strcmp(fields->field[i].name, "username") == 0) {
				username = spec->login_values[i];
			} else if (strcmp(fields->field[i].name, "email") == 0) {
				email = spec->login_values[i];
			}
		}
	}

	pages_dict_set(&page->values, "username", username);
	pages_dict_set(&page->values, "email", email);
}

/* Carry the typed login fields as hidden inputs (Back, or a language change) */
static char *add_login_hidden(char *fields, const struct portal_login_form *form)
{
	const struct loginfields *fields_in_use;
	int i;

	if (form == NULL) {
		return fields;
	}

	fields_in_use = login_fields_in_use();

	for (i = 0; i < fields_in_use->count; i++) {
		if (form->value[i] != NULL && form->value[i][0] != '\0') {
			fields = add_hidden(fields, fields_in_use->field[i].name, form->value[i]);
		}
	}

	if (form->agreed) {
		fields = add_hidden(fields, "agreed", "yes");
	}

	return fields;
}

/*
 * A brand picture option as the pages use it:
 * - a file under the web root: the file if it passes the picture checks,
 *   otherwise NULL (the shipped default, or no background picture)
 * - an http(s) address with prefetch_resources 0: the address, which the
 *   browser fetches (the host must be in the walled garden)
 * - an http(s) address with prefetch_resources 1: the downloaded copy,
 *   ndsremote/brand/<name>.<ext>, if there is one, otherwise NULL
 */
static const char *brand_picture(const char *option, const char *value, const char *name, char *out, size_t out_size)
{
	s_config *config = config_get_config();
	char cache_dir[256];
	char file[64];
	char path[512];
	char reason[96];
	int fresh;

	if (value == NULL || value[0] == '\0') {
		return NULL;
	}

	if (pages_link_ok(value)) {
		if (!config->prefetch_resources) {
			return value;
		}

		snprintf(cache_dir, sizeof(cache_dir), "%s/%s", config->tmpfsmountpoint, BRAND_CACHE_DIR);

		if (!brand_cached(cache_dir, name, value, file, sizeof(file))) {
			return NULL;
		}

		snprintf(path, sizeof(path), "%s/%s", cache_dir, file);

		if (brand_picture_check(path, reason, sizeof(reason), &fresh) != 0) {
			if (fresh) {
				debug(LOG_WARNING, "%s: the downloaded copy of [%s] is not used: %s", option, value, reason);
			}

			return NULL;
		}

		snprintf(out, out_size, "%s/%s", BRAND_CACHE_DIR, file);
		return out;
	}

	if (!pages_asset_ok(value)) {
		return NULL;
	}

	snprintf(path, sizeof(path), "%s/%s", config->webroot, value);

	if (brand_picture_check(path, reason, sizeof(reason), &fresh) != 0) {
		if (fresh) {
			debug(LOG_WARNING, "%s [%s] is not used: %s", option, value, reason);
		}

		return NULL;
	}

	return value;
}

/* Build a page in the remembered language (or the default) */
static char *build(const char *remembered, const struct portal_page *spec)
{
	s_config *config = config_get_config();
	struct pages_langs *langs;
	struct pages_page page;
	char asset_prefix[256];
	char logo[128];
	char banner[128];
	char background[128];
	char terms_fallback[280];
	char *html;

	langs = safe_calloc(sizeof(*langs));
	pages_languages_from(config->pages_dir, PAGES_OPERATOR_LANG_DIR, config->languages, langs);

	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = config->pages_dir;
	page.terms_dir = PAGES_OPERATOR_TERMS_DIR;
	page.lang_dir = PAGES_OPERATOR_LANG_DIR;
	page.name = spec->name;
	if (remembered == NULL || remembered[0] == '\0') {
		remembered = pages_match_accept_language(langs, request_accept);
	}

	page.code = pages_choose_language(langs, NULL, remembered, config->language);
	page.offered = langs;
	page.status = spec->status;
	page.hidden_main = spec->hidden_main ? spec->hidden_main : "";
	page.hidden_lang = spec->hidden_lang ? spec->hidden_lang : "";
	page.brand_logo = brand_picture("brand_logo", config->brand_logo, "logo", logo, sizeof(logo));
	page.brand_banner = brand_picture("brand_banner", config->brand_banner, "banner", banner, sizeof(banner));
	page.brand_background_image = brand_picture("brand_background_image", config->brand_background_image, "background", background, sizeof(background));
	page.brand_text = config->brand_text;
	page.brand_link = config->brand_link;
	page.brand_link_text = config->brand_link_text;
	page.brand_colour = config->brand_colour;
	page.brand_background_colour = config->brand_background_colour;
	page.brand_footer_text = config->brand_footer_text;
	page.warn = theme_warn;

	// Login option 5: the theme's files win over the pages folder (not for the 511 page)
	if (!spec->no_theme && config->builtin_login == LOGIN_OPTION_THEME && theme_check()) {
		page.theme_dir = config->theme_path;
	}

	portal_url(asset_prefix, sizeof(asset_prefix), NULL);
	pages_dict_set(&page.values, "gateway_name", config->gw_name ? config->gw_name : "");
	pages_dict_set(&page.values, "asset_prefix", asset_prefix);
	pages_dict_set(&page.values, "form_action", spec->form_action ? spec->form_action : asset_prefix);
	pages_dict_set(&page.values, "lang_form_action", spec->lang_form_action ? spec->lang_form_action : asset_prefix);
	// No page may show a terms link with an empty href: without a terms URL of its own, the link starts the login with the terms
	if (spec->terms_url != NULL && spec->terms_url[0] != '\0') {
		pages_dict_set(&page.values, "terms_url", spec->terms_url);
	} else {
		portal_url(terms_fallback, sizeof(terms_fallback), NULL);
		strncat(terms_fallback, "login?terms=yes", sizeof(terms_fallback) - strlen(terms_fallback) - 1);
		pages_dict_set(&page.values, "terms_url", terms_fallback);
	}

	page.login_fields = spec->login_fields;
	page.login_values = spec->login_values;
	page.login_invalid = spec->login_invalid;
	page.login_attempts_left = spec->login_attempts_left;
	login_named_values(&page, spec);
	pages_dict_set(&page.values, "terms_checked", spec->agreed ? " checked" : "");
	pages_dict_set(&page.values, "operator_name", config->terms_operator ? config->terms_operator : "");
	pages_dict_set(&page.values, "contact_email", config->terms_email ? config->terms_email : "");
	pages_dict_set(&page.values, "data_retention", config->terms_retention ? config->terms_retention : "");

	if (spec->continue_url != NULL && spec->continue_url[0] != '\0') {
		pages_dict_set(&page.values, "continue_url", spec->continue_url);
	} else {
		pages_dict_set(&page.values, "continue_url", asset_prefix);
	}

	if (spec->before_continue_url != NULL) {
		pages_dict_set(&page.values, "before_continue_url", spec->before_continue_url);
	}

	if (spec->pairing_code != NULL && spec->pairing_code[0] != '\0') {
		pages_dict_set(&page.values, "pairing_code", spec->pairing_code);
		pages_dict_set(&page.values, "code_hidden", "");
	} else {
		pages_dict_set(&page.values, "pairing_code", "");
		pages_dict_set(&page.values, "code_hidden", " hidden");
	}

	html = pages_render_page(&page);

	if (html == NULL) {
		debug(LOG_ERR, "Cannot build the %s page from %s", spec->name, config->pages_dir);
	}

	pages_dict_free(&page.values);
	free(langs);
	return html;
}

char *portal_login_page(t_client *client, const char *fas, const struct portal_login_form *form)
{
	s_config *config = config_get_config();
	struct portal_page spec;
	char lang[PAGES_CODE_MAX];
	char preauth_url[256];
	char *fas_enc;
	char *terms_url = NULL;
	char *hidden_main;
	char *hidden_lang;
	char *html;
	size_t fas_enc_size;

	portal_url(preauth_url, sizeof(preauth_url), config->preauthdir);

	fas_enc_size = strlen(fas) * 3 + 1;
	fas_enc = safe_calloc(fas_enc_size);
	uh_urlencode(fas_enc, (int)fas_enc_size, fas, (int)strlen(fas));
	safe_asprintf(&terms_url, "%s?fas=%s&terms=yes", preauth_url, fas_enc);
	free(fas_enc);

	hidden_main = add_hidden(NULL, "fas", fas);
	hidden_main = add_hidden(hidden_main, "continue", "clicked");
	hidden_lang = add_hidden(NULL, "fas", fas);
	hidden_lang = add_login_hidden(hidden_lang, form);

	// The page before login has been shown: a language change or a refused form does not show it again
	if (portal_before_login()) {
		hidden_main = add_hidden(hidden_main, "before", "done");
		hidden_lang = add_hidden(hidden_lang, "before", "done");
	}

	memset(&spec, 0, sizeof(spec));

	if (portal_login_is_form()) {
		spec.name = "login";
	} else {
		spec.name = "splash";
	}

	spec.login_fields = login_fields_in_use();
	spec.form_action = preauth_url;
	spec.lang_form_action = preauth_url;
	spec.terms_url = terms_url;
	spec.hidden_main = hidden_main;
	spec.hidden_lang = hidden_lang;

	if (form != NULL) {
		spec.login_values = form->value;
		spec.login_invalid = form->invalid;
		spec.login_attempts_left = form->attempts_left;
		spec.agreed = form->agreed;
	}

	client_lang(client, lang, sizeof(lang));
	html = build(lang, &spec);
	free(terms_url);
	free(hidden_main);
	free(hidden_lang);
	return html;
}

char *portal_terms_page(t_client *client, const char *fas, const struct portal_login_form *form)
{
	s_config *config = config_get_config();
	struct portal_page spec;
	char lang[PAGES_CODE_MAX];
	char preauth_url[256];
	char status_url[256];
	char *hidden_main = NULL;
	char *hidden_lang = NULL;
	char *html;

	portal_url(preauth_url, sizeof(preauth_url), config->preauthdir);
	portal_url(status_url, sizeof(status_url), NULL);

	memset(&spec, 0, sizeof(spec));
	spec.name = "terms";

	if (fas != NULL && fas[0] != '\0') {
		// Back returns to the login page; a language change shows the terms again
		hidden_main = add_hidden(NULL, "fas", fas);
		hidden_main = add_login_hidden(hidden_main, form);
		hidden_lang = add_hidden(NULL, "fas", fas);
		hidden_lang = add_hidden(hidden_lang, "terms", "yes");
		hidden_lang = add_login_hidden(hidden_lang, form);

		if (portal_before_login()) {
			hidden_main = add_hidden(hidden_main, "before", "done");
			hidden_lang = add_hidden(hidden_lang, "before", "done");
		}

		spec.form_action = preauth_url;
		spec.lang_form_action = preauth_url;
	} else {
		// Logged in: Back returns to the status page
		hidden_lang = add_hidden(NULL, "terms", "yes");
		spec.form_action = status_url;
		spec.lang_form_action = status_url;
	}

	spec.hidden_main = hidden_main;
	spec.hidden_lang = hidden_lang;

	client_lang(client, lang, sizeof(lang));
	html = build(lang, &spec);
	free(hidden_main);
	free(hidden_lang);
	return html;
}

/* The client's session figures. The quota shown is the one most used. */
static void session_figures(t_client *client, struct pages_status *status)
{
	time_t now = time(NULL);
	unsigned long long down_quota;
	unsigned long long up_quota;
	struct in_addr addr4;
	char ip[64];
	char mac[32];

	memset(status, 0, sizeof(*status));
	ip[0] = '\0';
	mac[0] = '\0';

	LOCK_CLIENT_LIST();

	if (client->session_end == 0) {
		status->seconds_left = -1;
	} else if (client->session_end > now) {
		status->seconds_left = (long long)(client->session_end - now);
	} else {
		status->seconds_left = 0;
	}

	status->down_bytes = client->counters.incoming;
	status->up_bytes = client->counters.outgoing;
	down_quota = client->download_quota * 1024ULL;
	up_quota = client->upload_quota * 1024ULL;

	// The "More details" summary
	snprintf(ip, sizeof(ip), "%s", client->ip ? client->ip : "");
	snprintf(mac, sizeof(mac), "%s", client->mac ? client->mac : "");
	status->session_start = (long long)client->session_start;
	status->session_end = (long long)client->session_end;
	status->down_rate_limit = client->download_rate;
	status->up_rate_limit = client->upload_rate;
	status->down_rate_now = client->downrate;
	status->up_rate_now = client->uprate;
	status->down_quota_bytes = down_quota;
	status->up_quota_bytes = up_quota;

	UNLOCK_CLIENT_LIST();

	snprintf(status->mac, sizeof(status->mac), "%s", mac);

	if (inet_pton(AF_INET, ip, &addr4) == 1) {
		snprintf(status->ip, sizeof(status->ip), "%s", ip);
	}

	if (mac[0] != '\0') {
		net_neigh_ip6_for_mac(mac, config_get_config()->gw_interface, status->ip6, sizeof(status->ip6));
	}
}

/*
 * Login option 5: the values the client typed at login, from its custom string, for
 * {{v:field:<name>}} on the welcome and status pages
 */
struct session_fields {
	char text[LOGINFIELDS_MAX][LOGINFIELDS_LEN_MAX + 1];
	const char *value[LOGINFIELDS_MAX];
};

static void session_field_values(t_client *client, struct portal_page *spec, struct session_fields *fields)
{
	const struct loginfields *in_use;
	char custom_b64[SESSION_CUSTOM_SIZE];
	unsigned char custom[SESSION_CUSTOM_SIZE];
	size_t len = 0;
	int i;

	if (config_get_config()->builtin_login != LOGIN_OPTION_THEME || !theme_check()) {
		return;
	}

	in_use = login_fields_in_use();
	custom_b64[0] = '\0';

	LOCK_CLIENT_LIST();

	if (client->custom != NULL) {
		snprintf(custom_b64, sizeof(custom_b64), "%s", client->custom);
	}

	UNLOCK_CLIENT_LIST();

	if (codec_b64decode(custom_b64, custom, sizeof(custom) - 1, &len) != 0) {
		len = 0;
	}

	custom[len] = '\0';
	theme_custom_values((const char *)custom, in_use, fields->text);

	for (i = 0; i < in_use->count; i++) {
		fields->value[i] = fields->text[i];
	}

	spec->login_fields = in_use;
	spec->login_values = fields->value;
}

char *portal_status_page(t_client *client)
{
	s_config *config = config_get_config();
	struct portal_page spec;
	struct session_fields fields;
	char lang[PAGES_CODE_MAX];
	struct pages_status status;
	char status_url[256];
	char deny_url[256];
	char terms_url[280];

	session_figures(client, &status);
	portal_url(status_url, sizeof(status_url), NULL);
	portal_url(deny_url, sizeof(deny_url), config->denydir);
	snprintf(terms_url, sizeof(terms_url), "%s?terms=yes", status_url);

	memset(&spec, 0, sizeof(spec));
	spec.name = "status";
	spec.form_action = deny_url;
	spec.lang_form_action = status_url;
	spec.terms_url = terms_url;
	spec.status = &status;
	session_field_values(client, &spec, &fields);
	client_lang(client, lang, sizeof(lang));
	return build(lang, &spec);
}

char *portal_welcome_page(t_client *client)
{
	struct portal_page spec;
	struct session_fields fields;
	char lang[PAGES_CODE_MAX];
	char status_url[256];
	char *hidden_lang;
	char *html;

	portal_url(status_url, sizeof(status_url), NULL);
	client_lang(client, lang, sizeof(lang));

	// A language change shows the welcome page again
	hidden_lang = add_hidden(NULL, "welcome", "yes");

	memset(&spec, 0, sizeof(spec));
	spec.name = "welcome";
	spec.form_action = status_url;
	spec.lang_form_action = status_url;
	spec.hidden_main = "";
	spec.hidden_lang = hidden_lang;

	// Continue always goes to the status page: the origin is usually the client's captive portal detection test URL
	spec.continue_url = status_url;
	session_field_values(client, &spec, &fields);

	html = build(lang, &spec);
	free(hidden_lang);
	return html;
}

char *portal_wait_page(t_client *client)
{
	struct portal_page spec;
	char lang[PAGES_CODE_MAX];
	char status_url[256];

	portal_url(status_url, sizeof(status_url), NULL);
	memset(&spec, 0, sizeof(spec));
	spec.name = "wait";
	spec.form_action = status_url;
	spec.lang_form_action = status_url;
	client_lang(client, lang, sizeof(lang));
	return build(lang, &spec);
}

/*
 * error and 511: the button and the language form go to /login, which starts the login again.
 * The 511 page is the splash page, so its Read Terms of Service button goes to /login?terms=yes:
 * /login sends the client on to the preauth page with a fas value and terms=yes, which shows the terms.
 */
static char *login_again_page(const char *lang, const char *name, int no_theme)
{
	struct portal_page spec;
	char login_url[256];
	char terms_url[280];

	portal_url(login_url, sizeof(login_url), NULL);
	strncat(login_url, "login", sizeof(login_url) - strlen(login_url) - 1);
	snprintf(terms_url, sizeof(terms_url), "%s?terms=yes", login_url);

	memset(&spec, 0, sizeof(spec));
	spec.name = name;
	spec.form_action = login_url;
	spec.lang_form_action = login_url;
	spec.no_theme = no_theme;

	if (strcmp(name, "splash") == 0) {
		spec.terms_url = terms_url;
	}

	return build(lang, &spec);
}

char *portal_error_page(t_client *client)
{
	char lang[PAGES_CODE_MAX];

	client_lang(client, lang, sizeof(lang));
	return login_again_page(lang, "error", 0);
}

/* The access denied page: always English, no language picker and no login control */
static char *denied_page(void)
{
	struct portal_page spec;
	char root_url[256];

	portal_url(root_url, sizeof(root_url), NULL);

	memset(&spec, 0, sizeof(spec));
	spec.name = "denied";
	spec.form_action = root_url;
	spec.lang_form_action = root_url;
	spec.no_theme = 1;
	return build("en", &spec);
}

char *portal_blacklisted_page(t_client *client)
{
	struct portal_page spec;
	char lang[PAGES_CODE_MAX];
	char root_url[256];

	portal_url(root_url, sizeof(root_url), NULL);

	memset(&spec, 0, sizeof(spec));
	spec.name = "blacklisted";
	spec.form_action = root_url;
	spec.lang_form_action = root_url;
	spec.no_theme = 1;
	client_lang(client, lang, sizeof(lang));
	return build(lang, &spec);
}

char *portal_denied_page(t_client *client)
{
	(void)client;
	return denied_page();
}

char *portal_511_page(const char *lang)
{
	s_config *config = config_get_config();

	// Trusted only: there is nothing to log in to, so the 511 page is the access denied page, in English
	if (config->builtin_login == LOGIN_OPTION_TRUSTED_ONLY) {
		return denied_page();
	}

	// The 511 page is always the built-in one
	return login_again_page(lang ? lang : "", "splash", 1);
}

char *portal_before_page(t_client *client, const char *fas)
{
	s_config *config = config_get_config();
	struct portal_page spec;
	char lang[PAGES_CODE_MAX];
	char preauth_url[256];
	char *fas_enc;
	char *continue_url = NULL;
	char *hidden_lang;
	char *html;
	size_t fas_enc_size;

	portal_url(preauth_url, sizeof(preauth_url), config->preauthdir);

	fas_enc_size = strlen(fas) * 3 + 1;
	fas_enc = safe_calloc(fas_enc_size);
	uh_urlencode(fas_enc, (int)fas_enc_size, fas, (int)strlen(fas));
	safe_asprintf(&continue_url, "%s?fas=%s&before=done", preauth_url, fas_enc);
	free(fas_enc);

	// A language change shows this page again
	hidden_lang = add_hidden(NULL, "fas", fas);

	memset(&spec, 0, sizeof(spec));
	spec.name = "before";
	spec.form_action = preauth_url;
	spec.lang_form_action = preauth_url;
	spec.hidden_main = "";
	spec.hidden_lang = hidden_lang;
	spec.before_continue_url = continue_url;

	client_lang(client, lang, sizeof(lang));
	html = build(lang, &spec);
	free(continue_url);
	free(hidden_lang);
	return html;
}

char *portal_pending_page(t_client *client, const char *pairing_code)
{
	struct portal_page spec;
	char lang[PAGES_CODE_MAX];
	char root_url[256];

	portal_url(root_url, sizeof(root_url), NULL);
	client_lang(client, lang, sizeof(lang));

	memset(&spec, 0, sizeof(spec));
	spec.name = "pending";
	spec.form_action = root_url;
	spec.lang_form_action = root_url;
	spec.no_theme = 1;
	spec.pairing_code = pairing_code;
	return build(lang, &spec);
}
