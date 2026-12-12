/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_pages.c
    @brief Host tests for the page builder (src/lib/pages.c)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The pages are built with the design kit's sample values and compared,
    byte for byte, with the kit's previews in tests/pages/previews (made by
    the kit's tools/render.py). Set PAGES_PREVIEWS to the kit's previews
    folder to check every language it has.

    Run from the top of the source tree.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>

#include "test_common.h"
#include "lib/pages.h"

#define PAGES "resources/pages"

static char *read_all(const char *path)
{
	FILE *fp;
	char *data;
	long size;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return NULL;
	}

	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	data = calloc(1, (size_t)size + 1);

	if (data != NULL && fread(data, 1, (size_t)size, fp) != (size_t)size) {
		free(data);
		data = NULL;
	}

	fclose(fp);
	return data;
}

static void write_all(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp != NULL) {
		fputs(text, fp);
		fclose(fp);
	}
}

/* Cut the first copy of cut out of text, in place */
static void cut_text(char *text, const char *cut)
{
	char *at = strstr(text, cut);

	if (at != NULL) {
		memmove(at, at + strlen(cut), strlen(at + strlen(cut)) + 1);
	}
}

/* The kit's sample values, as render.py page_values() sets them */
static void sample_values(struct pages_page *page, const char *name)
{
	char action[64];

	pages_dict_set(&page->values, "gateway_name", "Example Network");
	pages_dict_set(&page->values, "terms_url", "terms.html");
	pages_dict_set(&page->values, "operator_name", "Example Network");
	pages_dict_set(&page->values, "contact_email", "operator@example.com");
	pages_dict_set(&page->values, "hours", "2");
	pages_dict_set(&page->values, "minutes", "14");
	pages_dict_set(&page->values, "data_down_n", "247");
	pages_dict_set(&page->values, "data_down_unit", "unit.mb");
	pages_dict_set(&page->values, "data_down_quota_n", "1");
	pages_dict_set(&page->values, "data_down_quota_unit", "unit.gb");
	pages_dict_set(&page->values, "data_down_pct", "24");
	pages_dict_set(&page->values, "data_up_n", "31");
	pages_dict_set(&page->values, "data_up_unit", "unit.mb");
	pages_dict_set(&page->values, "data_up_quota_n", "100");
	pages_dict_set(&page->values, "data_up_quota_unit", "unit.mb");
	pages_dict_set(&page->values, "data_up_pct", "31");
	pages_dict_set(&page->values, "asset_prefix", "../../");

	if (strcmp(name, "splash") == 0 || strcmp(name, "login") == 0) {
		pages_dict_set(&page->values, "form_action", "status.html");
	} else if (strcmp(name, "terms") == 0) {
		pages_dict_set(&page->values, "form_action", "login.html");
	} else {
		pages_dict_set(&page->values, "form_action", "splash.html");
	}

	snprintf(action, sizeof(action), "%s.html", name);
	pages_dict_set(&page->values, "lang_form_action", action);
}

/* The login template drops the password field, which the gateway does not use */
static const char PASSWORD_FIELD[] =
	"        <div class=\"field\">\n"
	"          <label for=\"password\">Password</label>\n"
	"          <input class=\"input\" type=\"password\" id=\"password\" name=\"password\" autocomplete=\"current-password\" required>\n"
	"        </div>\n";

static int compare_page(const char *pages_dir, const char *code, const char *name, const char *preview_path)
{
	struct pages_page page;
	struct pages_langs langs;
	struct pages_dict strings;
	char *html;
	char *expected;
	char *field;
	const char *label;
	int same;
	size_t i;

	expected = read_all(preview_path);

	if (expected == NULL) {
		return -1;
	}

	if (strcmp(name, "login") == 0) {
		// The label is translated, so cut the field with this language's label
		pages_dict_init(&strings);
		pages_load_language(pages_dir, code, &strings);
		label = pages_dict_get(&strings, "login.password");
		field = malloc(strlen(PASSWORD_FIELD) + 256);
		snprintf(field, strlen(PASSWORD_FIELD) + 256,
			"        <div class=\"field\">\n"
			"          <label for=\"password\">%s</label>\n"
			"          <input class=\"input\" type=\"password\" id=\"password\" name=\"password\" autocomplete=\"current-password\" required>\n"
			"        </div>\n", label ? label : "");
		cut_text(expected, field);
		free(field);
		pages_dict_free(&strings);
	}

	pages_languages(pages_dir, NULL, &langs);
	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = pages_dir;
	page.terms_dir = NULL;
	page.name = name;
	page.code = code;
	page.offered = &langs;
	sample_values(&page, name);

	html = pages_render_page(&page);
	same = html != NULL && strcmp(html, expected) == 0;

	if (!same && html != NULL) {
		for (i = 0; html[i] != '\0' && html[i] == expected[i]; i++) {
		}

		printf("     %s/%s differs at byte %zu: [%.60s] expected [%.60s]\n", code, name, i, html + i, expected + i);
	}

	free(html);
	free(expected);
	pages_dict_free(&page.values);
	return same;
}

/* The click to continue page has a Read Terms of Service button, in every language shipped */
static void test_splash_terms_link(const char *pages_dir)
{
	const char *codes[] = {"en", "ar", "de", "es", "fr", "it", "nl", "pl", "pt", "zh-Hans"};
	struct pages_dict strings;
	struct pages_dict english;
	struct pages_langs langs;
	struct pages_page page;
	const char *link;
	char want[512];
	char what[128];
	char *html;
	size_t i;

	pages_dict_init(&english);
	pages_load_language(pages_dir, "en", &english);
	pages_languages(pages_dir, NULL, &langs);

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		pages_dict_init(&strings);
		pages_load_language(pages_dir, codes[i], &strings);
		link = pages_dict_get(&strings, "splash.terms_link");
		snprintf(what, sizeof(what), "%s has splash.terms_link", codes[i]);
		check(link != NULL && link[0] != '\0'
			&& (strcmp(codes[i], "en") == 0 || strcmp(link, pages_dict_get(&english, "splash.terms_link")) != 0), what);

		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = pages_dir;
		page.name = "splash";
		page.code = codes[i];
		page.offered = &langs;
		sample_values(&page, "splash");
		html = pages_render_page(&page);
		snprintf(want, sizeof(want), "<a class=\"btn\" href=\"terms.html\">%s</a>", link ? link : "");
		snprintf(what, sizeof(what), "%s splash page has a Read Terms of Service button", codes[i]);
		check(html != NULL && strstr(html, want) != NULL, what);
		free(html);
		pages_dict_free(&page.values);
		pages_dict_free(&strings);
	}

	pages_dict_free(&english);
}

/* The status page has a Read Terms of Service button, in every language shipped */
static void test_status_terms_link(const char *pages_dir)
{
	const char *codes[] = {"en", "ar", "de", "es", "fr", "it", "nl", "pl", "pt", "zh-Hans"};
	struct pages_dict strings;
	struct pages_dict english;
	struct pages_langs langs;
	struct pages_page page;
	const char *link;
	char want[512];
	char what[128];
	char *html;
	size_t i;

	pages_dict_init(&english);
	pages_load_language(pages_dir, "en", &english);
	pages_languages(pages_dir, NULL, &langs);

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		pages_dict_init(&strings);
		pages_load_language(pages_dir, codes[i], &strings);
		link = pages_dict_get(&strings, "splash.terms_link");
		snprintf(what, sizeof(what), "%s status page uses splash.terms_link", codes[i]);
		check(link != NULL && link[0] != '\0'
			&& (strcmp(codes[i], "en") == 0 || strcmp(link, pages_dict_get(&english, "splash.terms_link")) != 0), what);

		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = pages_dir;
		page.name = "status";
		page.code = codes[i];
		page.offered = &langs;
		sample_values(&page, "status");
		html = pages_render_page(&page);
		snprintf(want, sizeof(want), "<a class=\"btn\" href=\"terms.html\">%s</a>", link ? link : "");
		snprintf(what, sizeof(what), "%s status page has a Read Terms of Service button", codes[i]);
		check(html != NULL && strstr(html, want) != NULL, what);
		free(html);
		pages_dict_free(&page.values);
		pages_dict_free(&strings);
	}

	pages_dict_free(&english);
}

/* The login page has a Read Terms of Service submit button, in every language shipped */
static void test_login_terms_button(const char *pages_dir)
{
	const char *codes[] = {"en", "ar", "de", "es", "fr", "it", "nl", "pl", "pt", "zh-Hans"};
	struct pages_dict strings;
	struct pages_dict english;
	struct pages_langs langs;
	struct pages_page page;
	const char *link;
	char want[512];
	char what[128];
	char *html;
	size_t i;

	pages_dict_init(&english);
	pages_load_language(pages_dir, "en", &english);
	pages_languages(pages_dir, NULL, &langs);

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		pages_dict_init(&strings);
		pages_load_language(pages_dir, codes[i], &strings);
		link = pages_dict_get(&strings, "splash.terms_link");
		snprintf(what, sizeof(what), "%s has splash.terms_link", codes[i]);
		check(link != NULL && link[0] != '\0'
			&& (strcmp(codes[i], "en") == 0 || strcmp(link, pages_dict_get(&english, "splash.terms_link")) != 0), what);

		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = pages_dir;
		page.name = "login";
		page.code = codes[i];
		page.offered = &langs;
		sample_values(&page, "login");
		html = pages_render_page(&page);
		snprintf(want, sizeof(want),
			"<button class=\"btn\" type=\"submit\" name=\"show_terms\" value=\"yes\" formnovalidate>%s</button>",
			link ? link : "");
		snprintf(what, sizeof(what), "%s login page has a Read Terms of Service submit button", codes[i]);
		check(html != NULL && strstr(html, want) != NULL, what);
		snprintf(what, sizeof(what), "%s login page does not use a terms link", codes[i]);
		check(html != NULL && strstr(html, "<a class=\"btn\" href=\"terms.html\">") == NULL, what);
		free(html);
		pages_dict_free(&page.values);
		pages_dict_free(&strings);
	}

	pages_dict_free(&english);
}

/* Prefill values on the login page are HTML-escaped and not isolated */
static void test_login_prefill(const char *pages_dir)
{
	struct pages_langs langs;
	struct pages_page page;
	const char *typed[2] = { "Ann <b>\"&'", "ann@example.com" };
	char *html;

	pages_languages(pages_dir, NULL, &langs);
	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = pages_dir;
	page.name = "login";
	page.code = "en";
	page.offered = &langs;
	sample_values(&page, "login");
	page.login_values = typed;
	pages_dict_set(&page.values, "terms_checked", " checked");
	html = pages_render_page(&page);
	check(html && strstr(html, "value=\"Ann &lt;b&gt;&quot;&amp;&#x27;\" required") != NULL, "login prefill: username escaped");
	check(html && strstr(html, "<b>") == NULL && strstr(html, "Ann <b>") == NULL, "login prefill: no raw markup");
	check(html && strstr(html, "\xe2\x81\xa8" "Ann") == NULL, "login prefill: username is not isolated");
	check(html && strstr(html, "value=\"ann@example.com\" required") != NULL, "login prefill: email");
	check(html && strstr(html, "name=\"terms\" value=\"yes\" required checked>") != NULL, "login prefill: checkbox ticked");
	free(html);
	pages_dict_free(&page.values);
}

/* login_fields: the form is built from the list, in order, with the values typed so far */
static void test_login_fields(const char *pages_dir)
{
	struct pages_langs langs;
	struct pages_page page;
	struct loginfields fields;
	const char *typed[LOGINFIELDS_MAX] = { "Ann", NULL, "12 <b>", "yes", NULL };
	char *html;
	char *first;
	char *second;

	loginfields_parse_list("username|text|required|login.username|20\n"
		"email|email|optional|login.email\n"
		"room|text|optional|Room <number>|16\n"
		"news|checkbox|optional|Send me news\n"
		"phone|tel|required|Phone|20\n"
		"age|number|optional|Age|3", &fields, NULL);
	pages_languages(pages_dir, NULL, &langs);
	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = pages_dir;
	page.name = "login";
	page.code = "en";
	page.offered = &langs;
	page.login_fields = &fields;
	page.login_values = typed;
	sample_values(&page, "login");
	html = pages_render_page(&page);

	check(fields.count == 6, "login fields: six fields parsed");
	check(html && strstr(html, "<label for=\"username\">Username</label>") != NULL, "login fields: a language key gives the translated label");
	check(html && strstr(html, "<label for=\"room\">Room &lt;number&gt;</label>") != NULL, "login fields: plain text label, escaped");
	check(html && strstr(html, "id=\"username\" name=\"username\" autocomplete=\"username\"") != NULL, "login fields: the username field keeps its autocomplete");
	check(html && strstr(html, "value=\"Ann\" maxlength=\"20\" required>") != NULL, "login fields: value, maxlength, required");
	check(html && strstr(html, "type=\"email\" id=\"email\" name=\"email\" autocomplete=\"email\" autocapitalize=\"none\" spellcheck=\"false\" value=\"\" maxlength=\"64\">") != NULL, "login fields: optional email, default length 64, not required");
	check(html && strstr(html, "value=\"12 &lt;b&gt;\" maxlength=\"16\">") != NULL, "login fields: value is escaped");
	check(html && strstr(html, "<input type=\"checkbox\" id=\"news\" name=\"news\" value=\"yes\" checked>") != NULL, "login fields: ticked checkbox");
	check(html && strstr(html, "<span>Send me news</span>") != NULL, "login fields: checkbox label");
	check(html && strstr(html, "type=\"tel\" id=\"phone\" name=\"phone\" autocomplete=\"tel\" inputmode=\"tel\" pattern=\"[0-9 +()-]*\" value=\"\" maxlength=\"20\" required>") != NULL, "login fields: tel");
	check(html && strstr(html, "type=\"text\" id=\"age\" name=\"age\" inputmode=\"numeric\" pattern=\"[0-9]*\" value=\"\" maxlength=\"3\">") != NULL, "login fields: number");
	first = html ? strstr(html, "id=\"username\"") : NULL;
	second = html ? strstr(html, "id=\"age\"") : NULL;
	check(first != NULL && second != NULL && first < second, "login fields: in the order of the list");
	check(html && strstr(html, "msg--error") == NULL, "login fields: no error message unless the details were refused");
	free(html);

	page.login_invalid = 1;
	html = pages_render_page(&page);
	check(html && strstr(html, "<div class=\"msg msg--error\">") != NULL && strstr(html, "role=\"alert\"") != NULL, "login fields: the error message when the details were refused");
	check(html && strstr(html, "Some details are missing or not valid.") != NULL, "login fields: the error message is the language string, not the key");
	free(html);

	page.login_invalid = PAGES_LOGIN_EMAIL_BLOCKED;
	html = pages_render_page(&page);
	check(html && strstr(html, "This email address cannot be used. Please enter a different email address.") != NULL, "login: the email blocked message");
	check(html && strstr(html, "left before this device is blocked") == NULL, "login: no attempts line unless counting is on");
	free(html);

	page.login_attempts_left = 3;
	html = pages_render_page(&page);
	check(html && strstr(html, "<p class=\"lede\">3 attempt(s) left before this device is blocked</p>") != NULL, "login: the attempts left line");
	free(html);

	page.login_invalid = PAGES_LOGIN_BLACKLISTED;
	page.login_attempts_left = 0;
	html = pages_render_page(&page);
	check(html && strstr(html, "This device has been blocked after repeated invalid login attempts.") != NULL, "login: the blacklisted message");
	free(html);

	page.login_values = NULL;
	page.login_invalid = 0;
	html = pages_render_page(&page);
	check(html && strstr(html, "id=\"news\" name=\"news\" value=\"yes\">") != NULL, "login fields: no values, unticked checkbox");
	free(html);

	page.login_fields = NULL;
	html = pages_render_page(&page);
	check(html && strstr(html, "id=\"username\"") != NULL && strstr(html, "id=\"email\"") != NULL && strstr(html, "id=\"room\"") == NULL, "login fields: NULL list is username and email");
	free(html);

	pages_dict_free(&page.values);
}

/* The blocked device page (a blacklisted MAC): the login.blacklisted message in every language, no way to log in */
static void test_blacklisted_page(void)
{
	/* en, and de and ar in their own language (login.blacklisted is translated in every language) */
	const char *codes[] = {"en", "de", "ar"};
	const char *texts[] = {
		"This device has been blocked after repeated invalid login attempts.",
		"Dieses Gerät wurde nach wiederholten ungültigen Anmeldeversuchen gesperrt.",
		"تم حظر هذا الجهاز بعد محاولات تسجيل دخول غير صالحة متكررة."
	};
	struct pages_langs langs;
	struct pages_page page;
	char what[128];
	char *html;
	size_t i;

	pages_languages(PAGES, NULL, &langs);

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = PAGES;
		page.name = "blacklisted";
		page.code = codes[i];
		page.offered = &langs;
		sample_values(&page, "blacklisted");
		html = pages_render_page(&page);

		snprintf(what, sizeof(what), "%s blacklisted page has the error box", codes[i]);
		check(html != NULL && strstr(html, "class=\"msg msg--error\"") != NULL, what);
		snprintf(what, sizeof(what), "%s blacklisted page has the blacklisted message", codes[i]);
		check(html != NULL && strstr(html, texts[i]) != NULL, what);
		snprintf(what, sizeof(what), "%s blacklisted page has no login control", codes[i]);
		check(html != NULL && strstr(html, "<form") == NULL && strstr(html, "class=\"btn\"") == NULL && strstr(html, "continue") == NULL
			&& strstr(html, "type=\"password\"") == NULL && strstr(html, "name=\"username\"") == NULL && strstr(html, "name=\"email\"") == NULL, what);
		snprintf(what, sizeof(what), "%s blacklisted page has no placeholders left", codes[i]);
		check(html != NULL && strstr(html, "{{") == NULL, what);

		free(html);
		pages_dict_free(&page.values);
	}
}

static void test_previews(const char *previews, int all)
{
	static const char *const pages[] = {"splash", "login", "terms", "status", "wait", "error", NULL};
	static const char *const codes[] = {"en", "de", "fr", "es", "it", "nl", "pt", "pl", "ar", "zh-Hans", NULL};
	char path[512];
	char what[128];
	int rc;
	int i;
	int j;
	int compared = 0;

	for (i = 0; codes[i] != NULL; i++) {
		for (j = 0; pages[j] != NULL; j++) {
			snprintf(path, sizeof(path), "%s/%s/%s.html", previews, codes[i], pages[j]);

			if (access(path, R_OK) != 0) {
				if (all) {
					snprintf(what, sizeof(what), "preview %s/%s.html exists", codes[i], pages[j]);
					check(0, what);
				}

				continue;
			}

			rc = compare_page(PAGES, codes[i], pages[j], path);
			snprintf(what, sizeof(what), "%s/%s.html is the same as the kit preview", codes[i], pages[j]);
			check(rc == 1, what);
			compared++;
		}
	}

	snprintf(what, sizeof(what), "compared %d pages with %s", compared, previews);
	check(compared >= 24, what);
}

/* Arabic page with English terms, as if terms/ar.txt were not installed */
static void test_fallback_preview(const char *previews)
{
	char dir[] = "/tmp/test_pages_XXXXXX";
	char path[600];
	char target[600];
	char cwd[400];
	int rc;

	if (mkdtemp(dir) == NULL || getcwd(cwd, sizeof(cwd)) == NULL) {
		check(0, "temporary pages folder");
		return;
	}

	snprintf(path, sizeof(path), "%s/templates", dir);
	snprintf(target, sizeof(target), "%s/%s/templates", cwd, PAGES);
	symlink(target, path);
	snprintf(path, sizeof(path), "%s/lang", dir);
	snprintf(target, sizeof(target), "%s/%s/lang", cwd, PAGES);
	symlink(target, path);
	snprintf(path, sizeof(path), "%s/terms", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/terms/en.txt", dir);
	snprintf(target, sizeof(target), "%s/%s/terms/en.txt", cwd, PAGES);
	symlink(target, path);

	snprintf(path, sizeof(path), "%s/fallback/terms.html", previews);
	rc = compare_page(dir, "ar", "terms", path);
	check(rc == 1, "Arabic terms page with the English fallback is the same as the kit preview");

	snprintf(path, sizeof(path), "rm -rf %s", dir);
	rc = system(path);
	(void)rc;
}

static void write_text(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		return;
	}

	fputs(text, fp);
	fclose(fp);
}

/* Languages in the operator's folder (/etc/opennds/lang on a router): a new one, a change to a shipped one */
static void test_operator_languages(void)
{
	char dir[] = "/tmp/test_lang_XXXXXX";
	char path[600];
	struct pages_langs langs;
	struct pages_dict strings;
	struct pages_page page;
	char *html;
	int i;
	int eo = -1;
	int he = -1;
	int de = -1;
	int rc;
	int op_ordered;

	if (mkdtemp(dir) == NULL) {
		check(0, "temporary language folder");
		return;
	}

	snprintf(path, sizeof(path), "%s/eo.txt", dir);
	write_text(path, "lang=eo\ndir=ltr\nname=Esperanto\nsplash.title=Bonvenon\nsplash.terms_link=Uzkondiĉoj\n");
	snprintf(path, sizeof(path), "%s/he.txt", dir);
	write_text(path, "lang=he\ndir=rtl\nname=עברית\nsplash.title=ברוכים הבאים\n");
	snprintf(path, sizeof(path), "%s/de.txt", dir);
	write_text(path, "splash.continue=Los geht's\n");
	snprintf(path, sizeof(path), "%s/x.y.txt", dir);
	write_text(path, "name=bad\n");

	pages_languages_from(PAGES, dir, NULL, &langs);

	for (i = 0; i < langs.count; i++) {
		if (strcmp(langs.lang[i].code, "eo") == 0) {
			eo = i;
		}

		if (strcmp(langs.lang[i].code, "he") == 0) {
			he = i;
		}

		if (strcmp(langs.lang[i].code, "de") == 0) {
			de = i;
		}
	}

	check(langs.count == 32, "the thirty shipped languages and the operator's two new ones (not a bad file name)");
	check(eo >= 0 && strcmp(langs.lang[eo].name, "Esperanto") == 0 && strcmp(langs.lang[eo].dir, "ltr") == 0,
		"a new language is offered, with the name from its file");
	check(he >= 0 && strcmp(langs.lang[he].dir, "rtl") == 0 && strcmp(langs.lang[he].lang, "he") == 0, "dir=rtl makes it right to left");
	check(de >= 0 && strcmp(langs.lang[de].name, "Deutsch") == 0, "a change to a shipped language keeps its name");
	check(eo > de && he > eo, "operator languages sit in order: left to right by code, right to left last");

	op_ordered = 1;

	for (i = 1; i < langs.count; i++) {
		int prev_rtl = (strcmp(langs.lang[i - 1].dir, "rtl") == 0);
		int this_rtl = (strcmp(langs.lang[i].dir, "rtl") == 0);

		if (prev_rtl && !this_rtl) {
			op_ordered = 0;
		}

		if (prev_rtl == this_rtl && strcmp(langs.lang[i - 1].code, langs.lang[i].code) >= 0) {
			op_ordered = 0;
		}
	}

	check(op_ordered && langs.count == 32, "all offered languages, including custom ones: left to right by code, then right to left by code");
	check(strcmp(langs.lang[30].code, "ar") == 0 && strcmp(langs.lang[31].code, "he") == 0,
		"custom right to left (he) follows shipped right to left (ar) at the end");
	check(strcmp(langs.lang[29].code, "zh-Hant") == 0 && strcmp(langs.lang[29].dir, "ltr") == 0,
		"the last left to right language comes just before the right to left ones");

	pages_languages_from(PAGES, dir, "en eo", &langs);
	check(langs.count == 2 && strcmp(langs.lang[1].code, "eo") == 0, "list languages can offer a new language");

	pages_dict_init(&strings);
	check(pages_load_language_from(PAGES, dir, "eo", &strings) == 0, "a new language loads");
	check(strcmp(pages_dict_get(&strings, "splash.title"), "Bonvenon") == 0, "its lines are used");
	check(strcmp(pages_dict_get(&strings, "splash.continue"), "Accept Terms of Service") == 0, "a missing line is English");
	pages_dict_free(&strings);

	pages_dict_init(&strings);
	pages_load_language_from(PAGES, dir, "de", &strings);
	check(strcmp(pages_dict_get(&strings, "splash.continue"), "Los geht's") == 0, "the operator's line wins over the shipped one");
	check(strcmp(pages_dict_get(&strings, "splash.title"), "Willkommen") == 0, "the other shipped lines stay");
	pages_dict_free(&strings);

	pages_dict_init(&strings);
	pages_load_language_from(PAGES, NULL, "de", &strings);
	check(strcmp(pages_dict_get(&strings, "splash.continue"), "Nutzungsbedingungen zustimmen") == 0, "without the folder, the shipped line");
	pages_dict_free(&strings);

	pages_languages_from(PAGES, dir, NULL, &langs);
	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = PAGES;
	page.lang_dir = dir;
	page.name = "splash";
	page.code = "he";
	page.offered = &langs;
	sample_values(&page, "splash");
	html = pages_render_page(&page);
	check(html != NULL && strstr(html, "<html lang=\"he\" dir=\"rtl\">") != NULL, "the page of a new right to left language");
	check(html != NULL && strstr(html, "ברוכים הבאים") != NULL && strstr(html, ">Read Terms of Service</a>") != NULL,
		"with its lines and English for the rest");
	check(html != NULL && strstr(html, "<option value=\"eo\" lang=\"eo\" dir=\"ltr\">Esperanto</option>") != NULL, "the picker shows the new language's name");
	free(html);
	pages_dict_free(&page.values);

	snprintf(path, sizeof(path), "rm -rf %s", dir);
	rc = system(path);
	(void)rc;
}

static void test_escape_and_format(void)
{
	char *out;
	char *args[3] = {"A", "B", "C"};

	out = pages_escape("<a href=\"x\">&'");
	check(out && strcmp(out, "&lt;a href=&quot;x&quot;&gt;&amp;&#x27;") == 0, "escape");
	free(out);

	out = pages_format("%1 of %2 used (%3%%)", args, 3);
	check(out && strcmp(out, "A of B used (C%)") == 0, "format slots and %%");
	free(out);

	out = pages_format("%2 then %1, %4 stays, 100% and %", args, 2);
	check(out && strcmp(out, "B then A, %4 stays, 100% and %") == 0, "format leaves a missing slot");
	free(out);
}

static void test_render(void)
{
	struct pages_dict strings;
	struct pages_dict values;
	char *out;

	pages_dict_init(&strings);
	pages_dict_init(&values);
	pages_dict_set(&strings, "hello", "Hello %1");
	pages_dict_set(&strings, "plain", "a<b");
	pages_dict_set(&values, "name", "Bob & Co");
	pages_dict_set(&values, "asset_prefix", "/x?a=1&b=2");
	pages_dict_set(&values, "lang_options", "<option>");

	out = pages_render("{{t:plain}}|{{t:missing.key}}|{{v:nothing}}|{{v:asset_prefix}}|{{v:lang_options}}", &strings, &values);
	check(out && strcmp(out, "a&lt;b|missing.key||/x?a=1&amp;b=2|<option>") == 0, "render: escape, missing key, bare and trusted values");
	free(out);

	pages_dict_set(&values, "username", "a<b&\"'");
	pages_dict_set(&values, "email", "x@y.com");
	pages_dict_set(&values, "terms_checked", " checked");
	out = pages_render("value=\"{{v:username}}\" value=\"{{v:email}}\" required{{v:terms_checked}}", &strings, &values);
	check(out && strcmp(out, "value=\"a&lt;b&amp;&quot;&#x27;\" value=\"x@y.com\" required checked") == 0,
		"render: login field values are escaped and not isolated");
	free(out);

	out = pages_render("{{t:hello:v:name}}", &strings, &values);
	check(out && strcmp(out, "\xe2\x81\xa8Hello \xe2\x81\xa8" "Bob &amp; Co\xe2\x81\xa9\xe2\x81\xa9") == 0, "render: formatted string is isolated twice");
	free(out);

	out = pages_render("{{v:name}} {x} {{oops} {{{v:name}}}", &strings, &values);
	check(out && strcmp(out, "\xe2\x81\xa8" "Bob &amp; Co\xe2\x81\xa9 {x} {{oops} }") == 0, "render: braces that are not placeholders");
	free(out);

	pages_dict_free(&strings);
	pages_dict_free(&values);
}

static void test_load_strings(void)
{
	struct pages_dict strings;
	char path[] = "/tmp/test_pages_strings_XXXXXX";
	int fd;

	fd = mkstemp(path);

	if (fd < 0) {
		check(0, "temporary strings file");
		return;
	}

	close(fd);
	write_all(path,
		"\xef\xbb\xbf# comment\r\n"
		"   # indented comment\n"
		"\n"
		" spaced.key =  value with spaces  \r\n"
		"Bad.Key=no\n"
		"no equals sign\n"
		"multi=one\\ntwo \\\\n three\n"
		"eq=a=b\n");

	pages_dict_init(&strings);
	check(pages_load_strings(path, &strings) == 0, "load strings");
	check(pages_dict_get(&strings, "spaced.key") && strcmp(pages_dict_get(&strings, "spaced.key"), "  value with spaces  ") == 0, "key trimmed, value kept as it is");
	check(pages_dict_get(&strings, "Bad.Key") == NULL, "upper case key skipped");
	check(pages_dict_get(&strings, "multi") && strcmp(pages_dict_get(&strings, "multi"), "one\ntwo \\n three") == 0, "\\n and \\\\ unescaped left to right");
	check(pages_dict_get(&strings, "eq") && strcmp(pages_dict_get(&strings, "eq"), "a=b") == 0, "split at the first =");
	check(strings.count == 3, "three keys loaded");
	pages_dict_free(&strings);
	unlink(path);

	pages_dict_init(&strings);
	check(pages_load_language(PAGES, "xx", &strings) == 0, "a missing language loads English");
	check(strcmp(pages_dict_get(&strings, "status.logout"), "Log out") == 0, "missing language: English strings");
	pages_dict_free(&strings);

	pages_dict_init(&strings);
	pages_load_language(PAGES, "de", &strings);
	check(strcmp(pages_dict_get(&strings, "status.logout"), "Abmelden") == 0, "German overlays English");
	pages_dict_free(&strings);
}

static void test_terms_markup(void)
{
	char *out;

	out = pages_terms_markup(
		"# comment\n"
		"First line\n"
		"joined.\n"
		"\n"
		"## Heading\n"
		"- one\n"
		"  more\n"
		"- two\n"
		"1. first\n"
		"12. second\n"
		"3.no\n");
	check(out && strcmp(out,
		"<p>First line joined.</p>\n"
		"<h2>Heading</h2>\n"
		"<ul>\n<li>one   more</li>\n<li>two</li>\n</ul>\n"
		"<ol>\n<li>first</li>\n<li>second 3.no</li>\n</ol>\n") == 0, "terms markup");
	free(out);
}

static void test_languages(void)
{
	struct pages_langs langs;
	char *options;
	int i;
	int ordered;
	int has_en;

	check(pages_languages(PAGES, NULL, &langs) == 30, "thirty languages installed");
	check(strcmp(langs.lang[0].code, "cs") == 0 && strcmp(langs.lang[28].code, "zh-Hant") == 0 && strcmp(langs.lang[29].code, "ar") == 0,
		"language order: left to right by code, then right to left (ar) last");

	ordered = 1;
	has_en = 0;

	for (i = 0; i < langs.count; i++) {
		if (strcmp(langs.lang[i].code, "en") == 0) {
			has_en = 1;
		}

		if (i > 0 && i < 29 && strcmp(langs.lang[i - 1].code, langs.lang[i].code) >= 0) {
			ordered = 0;
		}

		if (i < 29 && strcmp(langs.lang[i].dir, "ltr") != 0) {
			ordered = 0;
		}
	}

	check(ordered, "language order: the 29 left to right languages are alphabetical by code");
	check(has_en && strcmp(langs.lang[0].code, "en") != 0, "English is offered and is not first");
	check(strcmp(langs.lang[29].code, "ar") == 0 && strcmp(langs.lang[29].dir, "rtl") == 0, "Arabic is right to left and is last");

	check(pages_languages(PAGES, "fr  en de", &langs) == 3, "allow list keeps three");
	check(strcmp(langs.lang[0].code, "de") == 0 && strcmp(langs.lang[1].code, "en") == 0 && strcmp(langs.lang[2].code, "fr") == 0,
		"allow list keeps alphabetical order by code");

	options = pages_lang_options(&langs, "fr");
	check(options && strstr(options, "<option value=\"de\" lang=\"de\" dir=\"ltr\">Deutsch</option>") != NULL
		&& strstr(options, "value=\"de\" lang=\"de\" dir=\"ltr\" selected") == NULL,
		"the first option is not selected when it is not the current language");
	check(options && strstr(options, "value=\"fr\" lang=\"fr\" dir=\"ltr\" selected") != NULL,
		"the current language is selected, not the first");
	free(options);

	check(strcmp(pages_choose_language(&langs, "fr", "de", "en"), "fr") == 0, "the visitor's choice wins");
	check(strcmp(pages_choose_language(&langs, "ar", "de", "en"), "de") == 0, "a choice not offered falls back to the remembered one");
	check(strcmp(pages_choose_language(&langs, "../x", NULL, "fr"), "fr") == 0, "a bad choice falls back to the default");
	check(strcmp(pages_choose_language(&langs, NULL, NULL, "pl"), "en") == 0, "a default not offered falls back to en");
	check(strcmp(pages_choose_language(&langs, NULL, NULL, NULL), "en") == 0,
		"English is the default when it is offered, even if it is not first in the list");

	pages_languages(PAGES, "pl", &langs);
	check(strcmp(pages_choose_language(&langs, NULL, NULL, "fr"), "pl") == 0, "en not offered: the first offered");

	check(pages_code_valid("zh-Hans") && pages_code_valid("zh-Hant") && !pages_code_valid("-x") && !pages_code_valid("a/b") && !pages_code_valid(""), "language code check");
}

/* Every shipped language file has every key that English has, with a value */
static void test_language_keys(const char *pages_dir)
{
	struct pages_dict english;
	char path[640];
	DIR *dir;
	struct dirent *ent;
	int files = 0;

	pages_dict_init(&english);
	check(pages_load_language(pages_dir, "en", &english) == 0 && english.count > 0, "English language file loads");

	snprintf(path, sizeof(path), "%s/lang", pages_dir);
	dir = opendir(path);
	check(dir != NULL, "language folder opens");

	if (dir == NULL) {
		pages_dict_free(&english);
		return;
	}

	while ((ent = readdir(dir)) != NULL) {
		char file[640];
		FILE *fp;
		char line[1024];
		struct pages_dict found;
		size_t i;
		const char *dot;
		char what[192];

		dot = strrchr(ent->d_name, '.');

		if (dot == NULL || strcmp(dot, ".txt") != 0 || ent->d_name[0] == '.') {
			continue;
		}

		files++;
		snprintf(file, sizeof(file), "%s/%s", path, ent->d_name);
		fp = fopen(file, "r");
		snprintf(what, sizeof(what), "%s opens", ent->d_name);
		check(fp != NULL, what);

		if (fp == NULL) {
			continue;
		}

		pages_dict_init(&found);

		while (fgets(line, sizeof(line), fp) != NULL) {
			char *eq;
			char *nl;
			char *key;

			if (line[0] == '#' || line[0] == '\n' || line[0] == '\0') {
				continue;
			}

			eq = strchr(line, '=');

			if (eq == NULL) {
				continue;
			}

			*eq = '\0';
			key = line;
			nl = strchr(eq + 1, '\n');

			if (nl != NULL) {
				*nl = '\0';
			}

			if (key[0] != '\0') {
				pages_dict_set(&found, key, eq + 1);
			}
		}

		fclose(fp);

		for (i = 0; i < english.count; i++) {
			const char *value;

			// The access denied page (login_option_enabled 4) is not translated yet: other languages show the English words
			if (strncmp(english.keys[i], "denied.", 7) == 0 && strcmp(ent->d_name, "en.txt") != 0) {
				continue;
			}

			// The email keys are English first (themespec question 41): other languages fall back to English
			if (strcmp(ent->d_name, "en.txt") != 0
					&& (strncmp(english.keys[i], "mail.", 5) == 0
						|| strcmp(english.keys[i], "login.email_blocked") == 0
						|| strcmp(english.keys[i], "login.blacklisted") == 0
						|| strcmp(english.keys[i], "login.attempts_left") == 0)) {
				continue;
			}

			value = pages_dict_get(&found, english.keys[i]);
			snprintf(what, sizeof(what), "%s has %s", ent->d_name, english.keys[i]);
			if (strcmp(english.keys[i], "login.terms_prefix") == 0
					|| strcmp(english.keys[i], "login.terms_suffix") == 0) {
				check(value != NULL, what);
			} else {
				check(value != NULL && value[0] != '\0', what);
			}
		}

		pages_dict_free(&found);
	}

	closedir(dir);
	snprintf(path, sizeof(path), "every language file was checked (%d files)", files);
	check(files == 30, path);
	pages_dict_free(&english);
}

static void test_accept_language(void)
{
	struct pages_langs langs;

	pages_languages(PAGES, NULL, &langs);
	check(pages_match_accept_language(&langs, NULL) == NULL, "accept: no header");
	check(pages_match_accept_language(&langs, "") == NULL, "accept: empty header");
	check(pages_match_accept_language(&langs, "xx,yy;q=0.2") == NULL, "accept: nothing offered");
	check(strcmp(pages_match_accept_language(&langs, "ja"), "ja") == 0, "accept: exact tag");
	check(strcmp(pages_match_accept_language(&langs, "ja-JP,en;q=0.8"), "ja") == 0, "accept: ja-JP matches ja");
	check(strcmp(pages_match_accept_language(&langs, "zh-TW,zh;q=0.9,en;q=0.8"), "zh-Hant") == 0, "accept: zh-TW is Traditional Chinese");
	check(strcmp(pages_match_accept_language(&langs, "zh-HK"), "zh-Hant") == 0, "accept: zh-HK is Traditional Chinese");
	check(strcmp(pages_match_accept_language(&langs, "zh-CN,en;q=0.5"), "zh-Hans") == 0, "accept: zh-CN is Simplified Chinese");
	check(strcmp(pages_match_accept_language(&langs, "zh"), "zh-Hans") == 0, "accept: zh is Simplified Chinese");
	check(strcmp(pages_match_accept_language(&langs, "no,en;q=0.8"), "nb") == 0, "accept: no is Norwegian Bokmal");
	check(strcmp(pages_match_accept_language(&langs, "nb-NO"), "nb") == 0, "accept: nb-NO matches nb");
	check(strcmp(pages_match_accept_language(&langs, "en-GB,en;q=0.9"), "en") == 0, "accept: en-GB matches en");
	check(strcmp(pages_match_accept_language(&langs, "sv-SE,nb;q=0.5"), "sv") == 0, "accept: sv-SE matches sv");
	check(strcmp(pages_match_accept_language(&langs, "fr;q=0.4, ja;q=0.8"), "ja") == 0, "accept: the higher q-value wins");
	check(strcmp(pages_match_accept_language(&langs, "ZH-tw"), "zh-Hant") == 0, "accept: tags are matched without regard to case");
}

static char *build(const char *name, const char *code, const struct pages_status *status, const char *hidden_main, const char *hidden_lang, const char *allow)
{
	struct pages_page page;
	struct pages_langs langs;
	char *html;

	pages_languages(PAGES, allow, &langs);
	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = PAGES;
	page.name = name;
	page.code = code;
	page.offered = &langs;
	page.status = status;
	page.hidden_main = hidden_main;
	page.hidden_lang = hidden_lang;
	pages_dict_set(&page.values, "gateway_name", "Cafe <Wi-Fi>");
	html = pages_render_page(&page);
	pages_dict_free(&page.values);
	return html;
}

static void test_status_page(void)
{
	struct pages_status status;
	char *html;

	memset(&status, 0, sizeof(status));
	status.seconds_left = -1;
	status.down_bytes = 5ULL * 1024 * 1024;
	status.up_bytes = 200ULL * 1024;
	html = build("status", "en", &status, NULL, NULL, NULL);
	check(html && strstr(html, "<dd>\xe2\x81\xa8No limit\xe2\x81\xa9</dd>") != NULL, "no time limit");
	check(html && strstr(html, "stat__meter") == NULL, "no quota: no bar");
	check(html && strstr(html, "<dt>Downloaded</dt>\n          <dd><span class=\"stat__value\">\xe2\x81\xa8\xe2\x81\xa8" "5\xe2\x81\xa9 \xe2\x81\xa8MB\xe2\x81\xa9\xe2\x81\xa9</span></dd>") != NULL, "no quota: downloaded as a number");
	check(html && strstr(html, "<dt>Uploaded</dt>\n          <dd><span class=\"stat__value\">\xe2\x81\xa8\xe2\x81\xa8" "200\xe2\x81\xa9 \xe2\x81\xa8KB\xe2\x81\xa9\xe2\x81\xa9</span></dd>") != NULL, "under 1 MB is shown as KB");
	check(html && strstr(html, "Cafe &lt;Wi-Fi&gt;") != NULL, "gateway name escaped");
	free(html);

	status.seconds_left = 59;
	status.down_bytes = 278ULL * 1024 * 1024;
	status.down_quota_bytes = 1024ULL * 1024 * 1024;
	html = build("status", "en", &status, NULL, NULL, NULL);
	check(html && strstr(html, "\xe2\x81\xa8" "1\xe2\x81\xa9 minutes") != NULL, "last minute rounds up");
	check(html && strstr(html, "stat__meter") != NULL && strstr(html, "width: 27%") != NULL, "download quota is a bar");
	check(html && strstr(html, "of \xe2\x81\xa8\xe2\x81\xa8" "1\xe2\x81\xa9 \xe2\x81\xa8GB") != NULL, "download quota in GB");
	check(html && strstr(html, "<dt>Uploaded</dt>\n          <dd><span class=\"stat__value\">\xe2\x81\xa8\xe2\x81\xa8" "200\xe2\x81\xa9 \xe2\x81\xa8KB\xe2\x81\xa9\xe2\x81\xa9</span></dd>") != NULL, "upload without a quota stays a number");
	free(html);

	status.seconds_left = 3 * 3600;
	status.down_quota_bytes = 500ULL * 1024 * 1024;
	status.up_bytes = 400ULL * 1024 * 1024;
	status.up_quota_bytes = 200ULL * 1024 * 1024;
	html = build("status", "de", &status, NULL, NULL, NULL);
	check(html && strstr(html, "\xe2\x81\xa8" "3\xe2\x81\xa9 Stunden") != NULL, "whole hours, in German");
	check(html && strstr(html, "500") != NULL && strstr(html, "width: 55%") != NULL, "download quota in MB");
	check(html && strstr(html, "width: 100%") != NULL, "upload over the quota is capped at 100%");
	check(html && strstr(html, "von") != NULL, "German caption uses von");
	free(html);
}

static void test_status_details(void)
{
	struct pages_status status;
	char *html;

	setenv("TZ", "UTC", 1);
	tzset();
	memset(&status, 0, sizeof(status));
	status.seconds_left = 600;
	html = build("status", "en", &status, NULL, NULL, NULL);
	check(html && strstr(html, "<details") == NULL, "details: none without an address");
	check(html && strstr(html, "</dl>\n      <form class=\"form\"") != NULL, "details: page unchanged without an address");
	free(html);

	snprintf(status.ip, sizeof(status.ip), "192.168.1.20");
	snprintf(status.mac, sizeof(status.mac), "02:00:00:00:00:20");
	status.session_start = 1764504000;
	status.session_end = 0;
	status.down_rate_limit = 2048;
	status.up_rate_now = 12;
	status.up_quota_bytes = 300ULL * 1024 * 1024;
	html = build("status", "en", &status, NULL, NULL, NULL);
	check(html && strstr(html, "<details class=\"more\">\n        <summary>More details</summary>") != NULL, "details: summary");
	check(html && strstr(html, "<dt>This device</dt><dd>\xe2\x81\xa8" "02:00:00:00:00:20\xe2\x81\xa9</dd>") != NULL, "details: MAC");
	check(html && strstr(html, "<dt>IPv4</dt><dd>\xe2\x81\xa8" "192.168.1.20\xe2\x81\xa9</dd>") != NULL, "details: IPv4");
	check(html && strstr(html, "<dt>IPv6</dt>") == NULL, "details: no IPv6 row when the address is missing");
	check(html && strstr(html, "<dt>Online since</dt><dd>\xe2\x81\xa8" "2025-11-30 12:00\xe2\x81\xa9</dd>") != NULL, "details: login time");
	check(html && strstr(html, "<dt>Session ends</dt><dd>No limit</dd>") != NULL, "details: no end");
	check(html && strstr(html, "<dt>Speed limit</dt><dd>Down \xe2\x81\xa8" "2048 kbit/s\xe2\x81\xa9, up No limit</dd>") != NULL, "details: speed limits");
	check(html && strstr(html, "<dt>Current speed</dt><dd>Down \xe2\x81\xa8" "0 kbit/s\xe2\x81\xa9, up \xe2\x81\xa8" "12 kbit/s\xe2\x81\xa9</dd>") != NULL, "details: current speed");
	check(html && strstr(html, "<dt>Data allowance</dt><dd>Down No limit, up \xe2\x81\xa8" "300 MB\xe2\x81\xa9</dd>") != NULL, "details: quotas");
	free(html);

	snprintf(status.mac, sizeof(status.mac), "<b>");
	html = build("status", "de", &status, NULL, NULL, NULL);
	check(html && strstr(html, "&lt;b&gt;") != NULL && strstr(html, "<b>") == NULL, "details: values escaped");
	check(html && strstr(html, "Weitere Details") != NULL, "details: German");
	check(html && strstr(html, "<dt>Dieses Gerät</dt>") != NULL, "details: German device label");
	free(html);

	snprintf(status.mac, sizeof(status.mac), "02:00:00:00:00:20");
	status.ip[0] = '\0';
	snprintf(status.ip6, sizeof(status.ip6), "2001:db8:50::20");
	html = build("status", "en", &status, NULL, NULL, NULL);
	check(html && strstr(html, "<dt>This device</dt><dd>\xe2\x81\xa8" "02:00:00:00:00:20\xe2\x81\xa9</dd>") != NULL, "details: MAC only with IPv6");
	check(html && strstr(html, "<dt>IPv4</dt>") == NULL, "details: no IPv4 row when the address is missing");
	check(html && strstr(html, "<dt>IPv6</dt><dd>\xe2\x81\xa8" "2001:db8:50::20\xe2\x81\xa9</dd>") != NULL, "details: IPv6");
	free(html);
}

static void test_hidden_fields(void)
{
	char *html;

	html = build("splash", "en", NULL, "<input type=\"hidden\" name=\"fas\" value=\"abc\">", "<input type=\"hidden\" name=\"fas\" value=\"lang\">", "en");
	check(html && strstr(html, "<!-- openNDS") == NULL, "comments replaced");
	check(html && strstr(html, "value=\"abc\"><button class=\"btn\"") == NULL && strstr(html, "value=\"abc\">\n        <button class=\"btn\"") != NULL, "main form fields");
	check(html && strstr(html, "value=\"lang\">\n        <label class=\"langform__label\"") != NULL, "language form fields");
	check(html && strstr(html, "class=\"langform langform--off\"") != NULL, "one language: selector hidden");
	free(html);
}

static void test_welcome_page(void)
{
	struct pages_page page;
	char *html;

	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = PAGES;
	page.name = "welcome";
	page.code = "en";
	page.hidden_main = "";
	page.hidden_lang = "<input type=\"hidden\" name=\"welcome\" value=\"yes\">";
	pages_dict_set(&page.values, "gateway_name", "Cafe");
	pages_dict_set(&page.values, "form_action", "http://192.168.1.1:2050/");
	pages_dict_set(&page.values, "lang_form_action", "http://192.168.1.1:2050/");
	pages_dict_set(&page.values, "continue_url", "http://192.168.1.1:2050/");
	html = pages_render_page(&page);
	check(html && strstr(html, "<p class=\"btn-row\"><a class=\"btn\" href=\"http://192.168.1.1:2050/\">Continue</a></p>") != NULL, "welcome: continue goes to the status page");
	check(html && strstr(html, "on your way to") == NULL, "welcome: no origin line");
	check(html && strstr(html, "name=\"welcome\" value=\"yes\">\n        <label") != NULL, "welcome: language form keeps the welcome page");
	check(html && strstr(html, "Session details") == NULL && strstr(html, "<form class=\"form\"") == NULL, "welcome: no Session details button");
	free(html);

	page.code = "de";
	html = pages_render_page(&page);
	check(html && strstr(html, "href=\"http://192.168.1.1:2050/\">Weiter</a>") != NULL, "welcome: German Continue goes to the status page");
	free(html);
	pages_dict_free(&page.values);
}

static void test_link_ok(void)
{
	char longurl[PAGES_LINK_MAX + 8];

	check(pages_link_ok("http://example.com/") == 1, "link: http");
	check(pages_link_ok("https://example.com/a?b=1&c=%20") == 1, "link: https with a query");
	check(pages_link_ok("javascript:alert(1)") == 0, "link: javascript refused");
	check(pages_link_ok("http://") == 0, "link: no host refused");
	check(pages_link_ok("http:///x") == 0, "link: empty host refused");
	check(pages_link_ok("http://a.com/\"onclick=") == 0, "link: quote refused");
	check(pages_link_ok("http://a.com/<x>") == 0, "link: angle bracket refused");
	check(pages_link_ok("http://a.com/ x") == 0, "link: space refused");
	check(pages_link_ok("http://a.com/\nx") == 0, "link: control character refused");
	check(pages_link_ok(NULL) == 0, "link: NULL refused");
	memset(longurl, 'a', sizeof(longurl) - 1);
	longurl[sizeof(longurl) - 1] = '\0';
	memcpy(longurl, "http://", 7);
	check(pages_link_ok(longurl) == 0, "link: too long refused");
}

static void test_branding(void)
{
	struct pages_page page;
	char *html;

	check(pages_asset_ok("images/cafe-logo.png") == 1, "asset: a file under the web root");
	check(pages_asset_ok("/etc/passwd") == 0, "asset: absolute path refused");
	check(pages_asset_ok("images/../../x") == 0, "asset: .. refused");
	check(pages_asset_ok("images/a b.png") == 0, "asset: space refused");
	check(pages_asset_ok("images/a\"b.png") == 0, "asset: quote refused");
	check(pages_asset_ok("") == 0, "asset: empty refused");

	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = PAGES;
	page.name = "splash";
	page.code = "en";
	pages_dict_set(&page.values, "gateway_name", "Cafe");
	pages_dict_set(&page.values, "asset_prefix", "http://192.168.1.1:2050/");
	html = pages_render_page(&page);
	check(html && strstr(html, "src=\"http://192.168.1.1:2050/images/logo.png\"") != NULL, "brand: default logo");
	check(html && strstr(html, "src=\"http://192.168.1.1:2050/images/splash.jpg\"") != NULL, "brand: default banner");
	check(html && strstr(html, "brand__text") == NULL && strstr(html, "brand__link") == NULL, "brand: no text or link by default");
	free(html);

	page.brand_logo = "images/cafe.png";
	page.brand_banner = "https://cdn.example.com/banner.jpg";
	page.brand_text = "Free Wi-Fi & coffee <today>";
	page.brand_link = "https://cafe.example.com/menu?a=1&b=2";
	page.brand_link_text = "Our menu";
	html = pages_render_page(&page);
	check(html && strstr(html, "src=\"http://192.168.1.1:2050/images/cafe.png\"") != NULL, "brand: logo file");
	check(html && strstr(html, "src=\"https://cdn.example.com/banner.jpg\"") != NULL, "brand: banner address");
	check(html && strstr(html, "</header>\n    <p class=\"brand__text\">Free Wi-Fi &amp; coffee &lt;today&gt;</p>") != NULL, "brand: text escaped");
	check(html && strstr(html, "<p class=\"brand__link\"><a href=\"https://cafe.example.com/menu?a=1&amp;b=2\">Our menu</a></p>") != NULL, "brand: link");
	free(html);

	page.brand_logo = "../../etc/passwd";
	page.brand_banner = "javascript:alert(1)";
	page.brand_link = "javascript:alert(1)";
	html = pages_render_page(&page);
	check(html && strstr(html, "src=\"http://192.168.1.1:2050/images/logo.png\"") != NULL, "brand: bad logo gives the default");
	check(html && strstr(html, "src=\"http://192.168.1.1:2050/images/splash.jpg\"") != NULL, "brand: bad banner gives the default");
	check(html && strstr(html, "javascript") == NULL, "brand: bad link not shown");
	free(html);

	page.brand_link = "https://cafe.example.com/";
	page.brand_link_text = NULL;
	html = pages_render_page(&page);
	check(html && strstr(html, ">https://cafe.example.com/</a>") != NULL, "brand: link text defaults to the address");
	check(html && strstr(html, "<style>") == NULL && strstr(html, "brand__footer") == NULL, "brand: no style block or footer text by default");
	free(html);

	page.brand_colour = "#ffcc00";
	html = pages_render_page(&page);
	check(html && strstr(html, "splash.css\">\n  <style>\n    .btn, .btn:hover { background: #ffcc00; border-color: #ffcc00; color: #000000; }") != NULL, "brand: colour with black text, after splash.css");
	check(html && strstr(html, "@media (prefers-color-scheme: light) { a { color: #ffcc00; } }") != NULL, "brand: colour for links in light mode");
	check(html && strstr(html, "background-color") == NULL, "brand: no background colour unless set");
	free(html);

	page.brand_colour = "#1b4f86";
	page.brand_background_colour = "#102030";
	page.brand_background_image = "ndsremote/brand/background.jpg";
	page.brand_footer_text = "Caf\xc3\xa9 <b>& bar</b>";
	html = pages_render_page(&page);
	check(html && strstr(html, "color: #ffffff; }") != NULL, "brand: white text on a dark colour");
	check(html && strstr(html, "a { color: #1b4f86; }") == NULL, "brand: links keep their colour on a dark background");
	check(html && strstr(html, "body { background-color: #102030; }") != NULL, "brand: background colour");
	check(html && strstr(html, "@media (max-width: 599px) { :root { --paper: #1c2430;") != NULL, "brand: dark colours on narrow screens for a dark background");
	check(html && strstr(html, "background-image: url(\"http://192.168.1.1:2050/ndsremote/brand/background.jpg\")") != NULL, "brand: background picture from the cache");
	check(html && strstr(html, "<p class=\"brand__footer\">Caf\xc3\xa9 &lt;b&gt;&amp; bar&lt;/b&gt;</p>") != NULL, "brand: footer text escaped");
	free(html);

	page.brand_colour = "red;}body{display:none";
	page.brand_background_colour = "#fff";
	page.brand_background_image = "javascript:alert(1)";
	html = pages_render_page(&page);
	check(html && strstr(html, "display:none") == NULL && strstr(html, ".btn") == NULL, "brand: a bad colour is not used");
	check(html && strstr(html, "body { background-color: #ffffff; }") != NULL, "brand: #rgb background expanded");
	check(html && strstr(html, "--paper: #f2eee3;") != NULL, "brand: light colours on narrow screens for a light background");
	check(html && strstr(html, "background-image") == NULL && strstr(html, "javascript") == NULL, "brand: a bad background picture is not used");
	free(html);

	page.brand_colour = NULL;
	page.brand_background_colour = NULL;
	page.brand_background_image = "https://cdn.example.com/bg.webp";
	page.brand_footer_text = NULL;
	html = pages_render_page(&page);
	check(html && strstr(html, "background-image: url(\"https://cdn.example.com/bg.webp\")") != NULL, "brand: background picture address");
	free(html);
	pages_dict_free(&page.values);
}

static void test_lang_memory(void)
{
	static struct pages_lang_memory memory;
	char mac[32];
	char code[PAGES_CODE_MAX];
	int i;

	memset(&memory, 0, sizeof(memory));
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:01", code, sizeof(code)) == 0 && code[0] == '\0', "lang memory: empty");
	pages_lang_memory_set(&memory, "02:00:00:00:00:01", "de");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:01", code, sizeof(code)) == 1 && strcmp(code, "de") == 0, "lang memory: remembered");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:01", code, sizeof(code)) == 1, "lang memory: found again");
	pages_lang_memory_set(&memory, "02:00:00:00:00:01", "fr");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:01", code, sizeof(code)) == 1 && strcmp(code, "fr") == 0 && memory.count == 1, "lang memory: replaced, not added");
	pages_lang_memory_set(&memory, "02:00:00:00:00:02", "../x");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:02", code, sizeof(code)) == 0, "lang memory: a bad code is not kept");
	pages_lang_memory_set(&memory, "02:00:00:00:00:01", "");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:01", code, sizeof(code)) == 0 && memory.count == 0, "lang memory: forgotten");

	for (i = 0; i < PAGES_LANG_MEMORY; i++) {
		snprintf(mac, sizeof(mac), "02:00:00:00:%02x:%02x", i / 256, i % 256);
		pages_lang_memory_set(&memory, mac, "nl");
	}

	// Use the first one, so the second is the oldest
	pages_lang_memory_get(&memory, "02:00:00:00:00:00", code, sizeof(code));
	pages_lang_memory_set(&memory, "02:00:00:00:99:99", "pl");
	check(memory.count == PAGES_LANG_MEMORY, "lang memory: full");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:01", code, sizeof(code)) == 0, "lang memory: the oldest is replaced");
	check(pages_lang_memory_get(&memory, "02:00:00:00:00:00", code, sizeof(code)) == 1, "lang memory: a recently used one is kept");
	check(pages_lang_memory_get(&memory, "02:00:00:00:99:99", code, sizeof(code)) == 1 && strcmp(code, "pl") == 0, "lang memory: the new one is kept");
}

static void test_retention_format(void)
{
	const char *codes[] = {
		"ar", "cs", "cy", "da", "de", "el", "en", "es", "fi", "fr",
		"ga", "gd", "hi", "hu", "id", "it", "ja", "ko", "nb", "nl",
		"pl", "pt", "ro", "ru", "sv", "tr", "uk", "vi", "zh-Hans", "zh-Hant"
	};
	struct pages_dict strings;
	char *empty;
	char *ninety;
	char *thirty;
	char *one;
	char *hours;
	char *custom;
	const char *unset;
	char what[128];
	size_t i;

	pages_dict_init(&strings);
	check(pages_load_language(PAGES, "en", &strings) == 0, "load English for retention");
	empty = pages_format_retention(&strings, "");
	check(empty && strcmp(empty, "90 days") == 0, "an empty retention is 90 days in English");
	thirty = pages_format_retention(&strings, "30 days");
	check(thirty && strcmp(thirty, "30 days") == 0, "30 days in English");
	one = pages_format_retention(&strings, "1 day");
	check(one && strcmp(one, "1 day") == 0, "1 day in English");
	hours = pages_format_retention(&strings, "24 Hours");
	check(hours && strcmp(hours, "24 hours") == 0, "24 hours in English, any case");
	custom = pages_format_retention(&strings, " until Monday ");
	check(custom && strcmp(custom, "until Monday") == 0, "a phrase that is not a duration is kept");
	free(empty);
	free(thirty);
	free(one);
	free(hours);
	free(custom);
	pages_dict_free(&strings);

	pages_dict_init(&strings);
	check(pages_load_language(PAGES, "ja", &strings) == 0, "load Japanese for retention");
	thirty = pages_format_retention(&strings, "30 days");
	check(thirty && strcmp(thirty, "30日") == 0, "30 days in Japanese");
	one = pages_format_retention(&strings, "1 day");
	check(one && strcmp(one, "1日") == 0, "1 day in Japanese");
	hours = pages_format_retention(&strings, "24 hours");
	check(hours && strcmp(hours, "24時間") == 0, "24 hours in Japanese");
	free(thirty);
	free(one);
	free(hours);
	pages_dict_free(&strings);

	pages_dict_init(&strings);
	check(pages_load_language(PAGES, "de", &strings) == 0, "load German for retention");
	one = pages_format_retention(&strings, "1 day");
	check(one && strcmp(one, "1 Tag") == 0, "1 day in German");
	thirty = pages_format_retention(&strings, "30 days");
	check(thirty && strcmp(thirty, "30 Tage") == 0, "30 days in German");
	free(one);
	free(thirty);
	pages_dict_free(&strings);

	pages_dict_init(&strings);
	check(pages_load_language(PAGES, "ar", &strings) == 0, "load Arabic for retention");
	one = pages_format_retention(&strings, "1 day");
	check(one && strcmp(one, "يوم واحد") == 0, "1 day in Arabic");
	thirty = pages_format_retention(&strings, "30 days");
	check(thirty && strcmp(thirty, "30 يومًا") == 0, "30 days in Arabic uses the many form");
	free(one);
	free(thirty);
	pages_dict_free(&strings);

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		pages_dict_init(&strings);
		snprintf(what, sizeof(what), "load %s for retention", codes[i]);
		check(pages_load_language(PAGES, codes[i], &strings) == 0, what);
		empty = pages_format_retention(&strings, "");
		ninety = pages_format_retention(&strings, "90 days");
		thirty = pages_format_retention(&strings, "30 days");
		unset = pages_dict_get(&strings, "terms.retention_unset");
		snprintf(what, sizeof(what), "%s: empty retention is 90 days", codes[i]);
		check(empty && ninety && strcmp(empty, ninety) == 0, what);
		snprintf(what, sizeof(what), "%s: 90 days matches terms.retention_unset", codes[i]);
		check(empty && unset && strcmp(empty, unset) == 0, what);
		if (strcmp(codes[i], "en") != 0) {
			snprintf(what, sizeof(what), "%s: 30 days is not left in English", codes[i]);
			check(thirty && strstr(thirty, "days") == NULL, what);
		}
		free(empty);
		free(ninety);
		free(thirty);
		pages_dict_free(&strings);
	}
}

static void test_html_lang(void)
{
	struct {
		const char *code;
		const char *lang;
		const char *dir;
	} cases[] = {
		{ "ja", "ja", "ltr" },
		{ "zh-Hans", "zh-Hans", "ltr" },
		{ "zh-Hant", "zh-Hant", "ltr" },
		{ "ko", "ko", "ltr" },
		{ "ar", "ar", "rtl" },
		{ "de", "de", "ltr" }
	};
	struct pages_langs langs;
	struct pages_page page;
	char want[128];
	char option[256];
	char what[128];
	char *html;
	size_t i;

	pages_languages(PAGES, NULL, &langs);

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = PAGES;
		page.name = "splash";
		page.code = cases[i].code;
		page.offered = &langs;
		sample_values(&page, "splash");
		html = pages_render_page(&page);
		snprintf(want, sizeof(want), "<html lang=\"%s\" dir=\"%s\">", cases[i].lang, cases[i].dir);
		snprintf(what, sizeof(what), "%s page has html lang=%s dir=%s", cases[i].code, cases[i].lang, cases[i].dir);
		check(html != NULL && strstr(html, want) != NULL, what);
		snprintf(option, sizeof(option), "<option value=\"%s\" lang=\"%s\" dir=\"%s\"",
			cases[i].code, cases[i].lang, cases[i].dir);
		snprintf(what, sizeof(what), "%s option in the language picker has lang and dir", cases[i].code);
		check(html != NULL && strstr(html, option) != NULL, what);
		free(html);
		pages_dict_free(&page.values);

		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = PAGES;
		page.name = "terms";
		page.code = cases[i].code;
		page.offered = &langs;
		sample_values(&page, "terms");
		html = pages_render_page(&page);
		snprintf(want, sizeof(want), "<html lang=\"%s\" dir=\"%s\">", cases[i].lang, cases[i].dir);
		snprintf(what, sizeof(what), "%s terms page has html lang=%s dir=%s", cases[i].code, cases[i].lang, cases[i].dir);
		check(html != NULL && strstr(html, want) != NULL, what);
		snprintf(want, sizeof(want), "<div class=\"prose\" lang=\"%s\" dir=\"%s\">", cases[i].lang, cases[i].dir);
		snprintf(what, sizeof(what), "%s terms prose has lang=%s dir=%s", cases[i].code, cases[i].lang, cases[i].dir);
		check(html != NULL && strstr(html, want) != NULL, what);
		snprintf(option, sizeof(option), "<option value=\"%s\" lang=\"%s\" dir=\"%s\"",
			cases[i].code, cases[i].lang, cases[i].dir);
		snprintf(what, sizeof(what), "%s terms language picker option has lang and dir", cases[i].code);
		check(html != NULL && strstr(html, option) != NULL, what);
		if (strcmp(cases[i].code, "ja") == 0) {
			check(html != NULL && strstr(html, "終了") != NULL,
				"Japanese terms use U+7D42 終, not a simplified form");
			check(html != NULL && strstr(html, "终") == NULL,
				"Japanese terms do not contain simplified U+7EC8 终");
		}
		free(html);
		pages_dict_free(&page.values);
	}
}

static void test_terms_page(void)
{
	struct pages_page page;
	char *html;

	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = PAGES;
	page.name = "terms";
	page.code = "fr";
	pages_dict_set(&page.values, "gateway_name", "Gateway");
	pages_dict_set(&page.values, "data_retention", "30 jours");
	html = pages_render_page(&page);
	check(html && strstr(html, "\xe2\x81\xa8" "Gateway\xe2\x81\xa9") != NULL, "operator defaults to the gateway name");
	check(html && strstr(html, "30 jours") != NULL, "retention filled in");
	check(html && strstr(html, "class=\"notice notice--info\"") != NULL, "informational notice shown for fr");
	check(html && strstr(html, "class=\"notice notice--fallback notice--off\"") != NULL, "no fallback notice for fr");
	free(html);
	pages_dict_free(&page.values);
}

/* The access denied page (login_option_enabled 4): English words in every language, no way to log in */
static void test_denied_page(void)
{
	const char *codes[] = {"en", "de", "ar"};
	struct pages_langs langs;
	struct pages_page page;
	char what[128];
	char *html;
	size_t i;

	pages_languages(PAGES, NULL, &langs);

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		memset(&page, 0, sizeof(page));
		pages_dict_init(&page.values);
		page.pages_dir = PAGES;
		page.name = "denied";
		page.code = codes[i];
		page.offered = &langs;
		sample_values(&page, "denied");
		html = pages_render_page(&page);

		snprintf(what, sizeof(what), "%s denied page has the title", codes[i]);
		check(html != NULL && strstr(html, "<h1 class=\"title\">Access Denied</h1>") != NULL, what);
		snprintf(what, sizeof(what), "%s denied page has the body", codes[i]);
		check(html != NULL && strstr(html, "You are not authorised to access the Internet on this network") != NULL, what);
		snprintf(what, sizeof(what), "%s denied page has no language picker", codes[i]);
		check(html != NULL && strstr(html, "class=\"langform") == NULL && strstr(html, "name=\"lang\"") == NULL, what);
		if (strcmp(codes[i], "en") == 0) {
			check(html != NULL && strstr(html, "<html lang=\"en\" dir=\"ltr\">") != NULL, "English denied page is lang=en dir=ltr");
			check(html != NULL && strstr(html, "Wi-Fi access provided by") != NULL, "English denied page has the English footer");
		}
		snprintf(what, sizeof(what), "%s denied page has no login control", codes[i]);
		check(html != NULL && strstr(html, "class=\"btn\"") == NULL && strstr(html, "continue") == NULL
			&& strstr(html, "type=\"password\"") == NULL && strstr(html, "name=\"username\"") == NULL, what);
		snprintf(what, sizeof(what), "%s denied page has no placeholders left", codes[i]);
		check(html != NULL && strstr(html, "{{") == NULL, what);

		free(html);
		pages_dict_free(&page.values);
	}
}

int main(void)
{
	const char *previews = getenv("PAGES_PREVIEWS");

	test_escape_and_format();
	test_render();
	test_load_strings();
	test_terms_markup();
	test_languages();
	test_language_keys(PAGES);
	test_accept_language();
	test_status_page();
	test_status_details();
	test_hidden_fields();
	test_retention_format();
	test_html_lang();
	test_terms_page();
	test_denied_page();
	test_blacklisted_page();
	test_welcome_page();
	test_link_ok();
	test_branding();
	test_lang_memory();
	test_previews("tests/pages/previews", 0);
	test_splash_terms_link(PAGES);
	test_status_terms_link(PAGES);
	test_login_terms_button(PAGES);
	test_login_prefill(PAGES);
	test_login_fields(PAGES);
	test_operator_languages();
	test_fallback_preview("tests/pages/previews");

	if (previews != NULL && previews[0] != '\0') {
		test_previews(previews, 1);
		test_fallback_preview(previews);
	}

	return finish("pages");
}
