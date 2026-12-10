/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_theme.c
    @brief Host tests for login option 5 themes (src/lib/theme.c, and the theme parts of src/lib/pages.c)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Run from the top of the repository: make tests/test_theme && ./tests/test_theme
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "test_common.h"
#include "../src/lib/theme.h"
#include "../src/lib/pages.h"

#define PAGES "resources/pages"

static char theme_dir[256];
static int warnings;
static char last_warning[512];

static void count_warning(const char *text)
{
	warnings++;
	snprintf(last_warning, sizeof(last_warning), "%s", text);
}

static void write_file(const char *sub, const char *name, const char *text)
{
	char path[512];
	FILE *fp;

	if (sub != NULL) {
		snprintf(path, sizeof(path), "%s/%s", theme_dir, sub);
		mkdir(path, 0755);
		snprintf(path, sizeof(path), "%s/%s/%s", theme_dir, sub, name);
	} else {
		snprintf(path, sizeof(path), "%s/%s", theme_dir, name);
	}

	fp = fopen(path, "w");

	if (fp != NULL) {
		fputs(text, fp);
		fclose(fp);
	}
}

static void test_names(void)
{
	check(theme_path_ok("/etc/opennds/themes/cafe"), "an absolute theme_path is fine");
	check(!theme_path_ok("etc/opennds/themes/cafe"), "a relative theme_path is refused");
	check(!theme_path_ok("/etc/opennds/../shadow"), "a theme_path with .. is refused");
	check(!theme_path_ok("/etc/opennds/./themes"), "a theme_path with . is refused");
	check(!theme_path_ok(""), "an empty theme_path is refused");
	check(theme_path_ok("/etc/opennds/themes/..cafe"), "..cafe is a name, not ..");

	check(theme_name_ok("cafe"), "theme name cafe");
	check(theme_name_ok("cafe-2_b"), "theme name cafe-2_b");
	check(!theme_name_ok("Cafe"), "theme name with a capital is refused");
	check(!theme_name_ok("../x"), "theme name ../x is refused");
	check(!theme_name_ok("-x"), "theme name starting with - is refused");

	check(theme_asset_name_ok("logo.png"), "asset logo.png");
	check(theme_asset_name_ok("theme.css"), "asset theme.css");
	check(theme_asset_name_ok("font.woff2"), "asset font.woff2");
	check(theme_asset_name_ok("Photo.JPG"), "asset Photo.JPG");
	check(!theme_asset_name_ok("page.html"), "asset page.html is refused");
	check(!theme_asset_name_ok("script.js"), "asset script.js is refused");
	check(!theme_asset_name_ok(".hidden.png"), "a hidden asset is refused");
	check(!theme_asset_name_ok("a/b.png"), "an asset in a subfolder is refused");
	check(!theme_asset_name_ok("..png"), "asset ..png is refused");
	check(!theme_asset_name_ok("noextension"), "an asset without an extension is refused");
}

static void test_fields(void)
{
	struct theme_settings s;
	int bad;

	bad = theme_parse_fields("# comment\n\nlogin = form   # or continue\nbefore_login = yes\n"
		"room | text | required | Room number | 16\n"
		"email|email|required|login.email|128\n", &s, NULL);
	check(bad == 0, "a good fields file has no errors");
	check(s.login == THEME_LOGIN_FORM, "login = form, with a comment after it");
	check(s.before_login == 1, "before_login = yes");
	check(s.fields.count == 2, "two fields");
	check(strcmp(s.fields.field[0].name, "room") == 0 && s.fields.field[0].max_len == 16, "the first field is room, 16 bytes");
	check(strcmp(s.fields.field[0].label, "Room number") == 0, "a plain text label with a space");
	check(s.fields.field[1].type == LOGINFIELD_EMAIL, "the second field is an email field");
	check(theme_login_form(&s), "login = form is the form");

	bad = theme_parse_fields("login = continue\nroom|text|optional\n", &s, NULL);
	check(bad == 0 && !theme_login_form(&s), "login = continue wins over fields");

	bad = theme_parse_fields("room|text|optional\n", &s, NULL);
	check(bad == 0 && s.login == THEME_LOGIN_UNSET && theme_login_form(&s), "no login line, with fields: the form");

	bad = theme_parse_fields("# nothing\n", &s, NULL);
	check(bad == 0 && !theme_login_form(&s) && s.before_login == 0, "no login line, no fields: continue, no page before login");

	warnings = 0;
	bad = theme_parse_fields("login = maybe\ncolour = red\nfas|text|required\nRoom|text|required\nx|date|required\n"
		"just text\nroom|text|required\nroom|text|optional\n", &s, count_warning);
	check(bad == 7, "seven bad lines are counted");
	check(warnings == 7, "each bad line is warned about");
	check(s.fields.count == 1, "the good field is kept");
	check(strstr(last_warning, "already used") != NULL, "a repeated name is refused");

	bad = theme_parse_fields("a|text|required\nb|text|required\nc|text|required\nd|text|required\n"
		"e|text|required\nf|text|required\ng|text|required\nh|text|required\ni|text|required\n", &s, NULL);
	check(bad == 1 && s.fields.count == LOGINFIELDS_MAX, "at most 8 fields");

	bad = theme_parse_fields("before|text|required\n", &s, NULL);
	check(bad == 1, "the name before is reserved");
}

static void test_files(void)
{
	char path[512];
	char reason[256];
	char big[THEME_TEMPLATE_MAX + 2];
	char outside[300];
	char link[300];
	FILE *fp;

	write_file("templates", "login.html", "<p>theme login</p>");
	check(theme_file(theme_dir, "templates", "login.html", THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_OK, "a theme template is found");
	check(theme_file(theme_dir, "templates", "status.html", THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_MISSING, "a missing template is missing");
	check(theme_file(theme_dir, "templates", "../fields", THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_REFUSED, "a name with / is refused");

	memset(big, 'x', sizeof(big) - 1);
	big[sizeof(big) - 1] = '\0';
	write_file("templates", "error.html", big);
	check(theme_file(theme_dir, "templates", "error.html", THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_REFUSED, "a template over 64 KB is refused");
	check(strstr(reason, "bigger") != NULL, "the reason says it is too big");

	snprintf(outside, sizeof(outside), "%s.outside", theme_dir);
	unlink(outside);
	fp = fopen(outside, "w");

	if (fp != NULL) {
		fputs("secret", fp);
		fclose(fp);
	}

	snprintf(link, sizeof(link), "%s/templates/wait.html", theme_dir);
	unlink(link);
	check(symlink(outside, link) == 0, "a symbolic link to a file outside is made");
	check(theme_file(theme_dir, "templates", "wait.html", THEME_TEMPLATE_MAX, path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_REFUSED, "a link out of the theme folder is refused");
	unlink(link);
	unlink(outside);

	write_file("assets", "logo.png", "png");
	write_file("assets", "page.html", "<script></script>");
	check(theme_asset(theme_dir, "logo.png", path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_OK, "an asset is served");
	check(theme_asset(theme_dir, "page.html", path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_REFUSED, "an html asset is refused");
	check(theme_asset(theme_dir, "none.png", path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_MISSING, "a missing asset is missing");
}

static void test_custom(void)
{
	struct theme_settings s;
	const char *typed[LOGINFIELDS_MAX] = {"12 b", "ann@example.com", NULL};
	char custom[LOGINFIELDS_CUSTOM_MAX + 1];
	char values[LOGINFIELDS_MAX][LOGINFIELDS_LEN_MAX + 1];

	theme_parse_fields("room|text|required\nemail|email|required\nnews|checkbox|optional\n", &s, NULL);
	check(loginfields_custom(&s.fields, typed, 0, custom, sizeof(custom)) == 0, "the custom string is built");
	check(strcmp(custom, "room=12%20b emailaddress=ann@example.com news=no") == 0, "the custom string has URL-encoded values");
	theme_custom_values(custom, &s.fields, values);
	check(strcmp(values[0], "12 b") == 0, "room is read back and decoded");
	check(strcmp(values[1], "ann@example.com") == 0, "email is read back from emailaddress=");
	check(strcmp(values[2], "no") == 0, "the checkbox is read back");
	theme_custom_values(NULL, &s.fields, values);
	check(values[0][0] == '\0', "no custom string: empty values");
}

static char *render(const char *name, struct theme_settings *s, const char *const *values)
{
	struct pages_page page;
	char *html;

	memset(&page, 0, sizeof(page));
	pages_dict_init(&page.values);
	page.pages_dir = PAGES;
	page.name = name;
	page.code = "en";
	page.theme_dir = theme_dir;
	page.warn = count_warning;
	page.hidden_main = "<input type=\"hidden\" name=\"fas\" value=\"abc\">";
	page.hidden_lang = "<input type=\"hidden\" name=\"fas\" value=\"lang\">";

	if (s != NULL) {
		page.login_fields = &s->fields;
		page.login_values = values;
	}

	pages_dict_set(&page.values, "asset_prefix", "http://status.client:2050/");
	pages_dict_set(&page.values, "form_action", "http://status.client:2050/opennds_deny/");
	pages_dict_set(&page.values, "gateway_name", "Cafe");
	html = pages_render_page(&page);
	pages_dict_free(&page.values);
	return html;
}

static void test_render(void)
{
	struct theme_settings s;
	const char *values[LOGINFIELDS_MAX] = {"<12>", NULL};
	char *html;

	theme_parse_fields("login = form\nroom|text|required|theme.room|16\n", &s, NULL);

	// A template the theme does not have comes from the pages folder, with the theme's style sheet
	write_file("assets", "theme.css", "body{}");
	html = render("terms", NULL, NULL);
	check(html != NULL && strstr(html, "theme/theme.css") != NULL, "a built-in page gets the theme's style sheet");
	free(html);

	// Theme strings: the theme's English, on top of the built-in English
	write_file("lang", "en.txt", "theme.room=Room\nlogin.title=Theme title\n");
	write_file("lang", "de.txt", "theme.room=Zimmer\n");

	// A login page without the fields placeholder or the comment gets both
	write_file("templates", "login.html", "<html><body><main><h1>{{t:login.title}}</h1><form class=\"form\" action=\"{{v:form_action}}\">"
		"<label class=\"check\"><input type=\"checkbox\" name=\"terms\" value=\"yes\"></label></form>"
		"<p>{{v:field:room}}</p></main></body></html>");
	warnings = 0;
	html = render("login", &s, values);
	check(html != NULL, "the theme login page is built");
	check(html != NULL && strstr(html, "Theme title") != NULL, "a theme string changes a built-in text");
	check(html != NULL && strstr(html, "name=\"room\"") != NULL, "the fields are put in");
	check(html != NULL && strstr(html, ">Room<") != NULL, "the field label is the theme string");
	check(html != NULL && strstr(html, "name=\"fas\" value=\"abc\"") != NULL, "the hidden fields are put after <form>");
	check(html != NULL && strstr(html, "&lt;12&gt;") != NULL && strstr(html, "<12>") == NULL, "a typed value is escaped");
	check(warnings == 2, "both changes are warned about");
	free(html);

	// A status page without a logout form gets the built-in one
	write_file("templates", "status.html", "<html><body><main><p>{{t:status.title}}</p></main></body></html>");
	warnings = 0;
	html = render("status", NULL, NULL);
	check(html != NULL && strstr(html, "action=\"http://status.client:2050/opennds_deny/\"") != NULL, "the logout form is added to a theme status page");
	check(html != NULL && strstr(html, "name=\"fas\" value=\"abc\"") != NULL, "the logout form gets its hidden fields");
	check(warnings == 1, "the missing logout form is warned about");
	free(html);

	// The page before login comes only from the theme
	html = render("before", NULL, NULL);
	check(html == NULL, "no before.html in the theme: no page before login");
	write_file("templates", "before.html", "<main>{{t:welcome.kicker}} {{v:before_continue_html}}</main>");
	html = render("before", NULL, NULL);
	check(html != NULL && strstr(html, "Welcome") != NULL, "the theme's page before login is built");
	free(html);

	// A theme form with no fields shows no fields (not username and email)
	theme_parse_fields("login = form\n", &s, NULL);
	write_file("templates", "login.html", "<form>{{v:theme_fields_html}}<!-- openNDS: x --></form>");
	html = render("login", &s, NULL);
	check(html != NULL && strstr(html, "name=\"username\"") == NULL, "a theme form without fields has no username field");
	free(html);
}

int main(void)
{
	char template[] = "/tmp/test_theme_XXXXXX";
	char command[300];

	if (mkdtemp(template) == NULL) {
		printf("FAIL cannot make a temporary folder\n");
		return 1;
	}

	snprintf(theme_dir, sizeof(theme_dir), "%s", template);

	test_names();
	test_fields();
	test_files();
	test_custom();
	test_render();

	snprintf(command, sizeof(command), "rm -rf '%s'", theme_dir);

	if (system(command) != 0) {
		printf("note: %s was not removed\n", theme_dir);
	}

	return finish("theme");
}
