/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file pages.h
    @brief Builds the portal pages from the templates and language files
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This is the C version of the design kit's tools/render.py.

    The pages folder (option pagesdir) holds:
      templates/<page>.html  the pages, with {{t:...}} and {{v:...}} placeholders
      lang/<code>.txt        one strings file per language (key=value)
      terms/<code>.txt       the terms of service, in a small text markup

    {{t:key}} is a translated string from the language file. English is
    loaded first, so a missing key falls back to English.
    {{v:name}} is a value filled in at run time (gateway name, paths,
    numbers). Every value and string is HTML-escaped. Values in body text
    are also wrapped in Unicode isolate marks (U+2068 ... U+2069), so a
    Latin name or "247 MB" stays in one piece on a right-to-left page.

    The hidden form fields are not placeholders. They replace the
    "<!-- openNDS: ... -->" comments in the templates.
*/

#ifndef _NDS_PAGES_H_
#define _NDS_PAGES_H_

#include <stddef.h>

#include "loginfields.h"
#include "theme.h"

/** @brief The installed pages folder */
#define PAGES_DIR_DEFAULT "/usr/lib/opennds/pages"

/** @brief Terms of service files written by the operator. These win over the shipped ones. */
#define PAGES_OPERATOR_TERMS_DIR "/etc/opennds/terms"

/** @brief Language files written by the operator: new languages, or changes to shipped ones.
 * Each is read after the shipped file of the same code, so its lines win.
 */
#define PAGES_OPERATOR_LANG_DIR "/etc/opennds/lang"

/** @brief The longest language code, eg "zh-Hans" */
#define PAGES_CODE_MAX 32

/** @brief The most language files that are offered */
#define PAGES_LANG_MAX 64

/** @brief A list of key=value pairs */
struct pages_dict {
	size_t count;
	size_t size;
	char **keys;
	char **values;
};

/** @brief One installed language, as shown in the language selector */
struct pages_lang {
	char code[PAGES_CODE_MAX];
	char lang[PAGES_CODE_MAX];
	char dir[4];
	char name[128];
};

/** @brief The installed languages, in the order they are offered */
struct pages_langs {
	int count;
	struct pages_lang lang[PAGES_LANG_MAX];
};

/** @brief A client's session figures for the status page
 *
 * seconds_left is -1 when the session has no time limit.
 * A quota of 0 means there is no quota for that direction.
 */
struct pages_status {
	long long seconds_left;
	unsigned long long down_bytes;
	unsigned long long up_bytes;

	/* The "More details" summary. It is shown when mac, ip or ip6 is set. */
	char ip[64];				/**< the client's IPv4 address, or empty */
	char ip6[64];				/**< the client's IPv6 address, or empty */
	char mac[32];				/**< the client's MAC address */
	long long session_start;		/**< when the client logged in (seconds since 1970), or 0 */
	long long session_end;			/**< when the session ends, or 0 for no time limit */
	unsigned long long down_rate_limit;	/**< download speed limit in kbit/s, or 0 for none */
	unsigned long long up_rate_limit;	/**< upload speed limit in kbit/s, or 0 for none */
	unsigned long long down_rate_now;	/**< the current download speed in kbit/s */
	unsigned long long up_rate_now;		/**< the current upload speed in kbit/s */
	unsigned long long down_quota_bytes;	/**< the download quota, or 0 for none */
	unsigned long long up_quota_bytes;	/**< the upload quota, or 0 for none */
};

/* Why the login page is shown again (pages_page.login_invalid) */
/** @brief Details missing or not valid (login.invalid) */
#define PAGES_LOGIN_INVALID 1
/** @brief The email address cannot be used (login.email_blocked) */
#define PAGES_LOGIN_EMAIL_BLOCKED 2
/** @brief This device cannot log in (login.blacklisted) */
#define PAGES_LOGIN_BLACKLISTED 3

/** @brief Everything needed to build one page */
struct pages_page {
	const char *pages_dir;		/**< the pages folder */
	const char *terms_dir;		/**< the operator's terms folder, or NULL */
	const char *lang_dir;		/**< the operator's language folder, or NULL */
	const char *name;		/**< the template, eg "splash" */
	const char *code;		/**< the language code */
	const struct pages_langs *offered;	/**< the languages for the selector */
	struct pages_dict values;	/**< the run time values, filled in by the caller */
	const struct pages_status *status;	/**< session figures for the status page, or NULL */
	const char *hidden_main;	/**< hidden fields for the main form, or NULL to keep the comment */
	const char *hidden_lang;	/**< hidden fields for the language form, or NULL to keep the comment */
	const char *brand_logo;		/**< the logo: a file under the web root or an http(s) address, or NULL for images/logo.png */
	const char *brand_banner;	/**< the banner picture, as brand_logo, or NULL for images/splash.jpg */
	const char *brand_text;		/**< a line of text under the header, or NULL */
	const char *brand_link;		/**< an http(s) link for the footer, or NULL */
	const char *brand_link_text;	/**< the text of that link, or NULL for the address itself */
	const char *brand_colour;	/**< main colour of the buttons and links, "#rgb" or "#rrggbb", or NULL */
	const char *brand_background_colour;	/**< page background colour, "#rgb" or "#rrggbb", or NULL */
	const char *brand_background_image;	/**< page background picture: a file under the web root or an http(s) address, or NULL */
	const char *brand_footer_text;	/**< a line of text in the footer, or NULL */
	const struct loginfields *login_fields;	/**< the fields of the login page, or NULL for username and email */
	const char *const *login_values;	/**< what was typed in each field, or NULL for nothing (a ticked checkbox is "yes") */
	int login_invalid;		/**< PAGES_LOGIN_INVALID, PAGES_LOGIN_EMAIL_BLOCKED or PAGES_LOGIN_BLACKLISTED: the login page says why the details were not accepted; 0: nothing */
	int login_attempts_left;	/**< above 0: the login page also says how many attempts are left before the device is blocked */
	const char *theme_dir;		/**< login option 5: the theme folder, whose files win over the pages folder, or NULL */
	void (*warn)(const char *text);	/**< called with each problem found in a theme, or NULL */
};

void pages_dict_init(struct pages_dict *dict);
void pages_dict_free(struct pages_dict *dict);

/** @brief Add a pair, or replace the value of an existing key. Returns 0 or -1. */
int pages_dict_set(struct pages_dict *dict, const char *key, const char *value);

/** @brief The value for key, or NULL */
const char *pages_dict_get(const struct pages_dict *dict, const char *key);

/** @brief Is this a valid language code ([A-Za-z0-9][A-Za-z0-9_-]*)? Returns 1 or 0. */
int pages_code_valid(const char *code);

/** @brief Read a strings file into dict, replacing keys already there. Returns 0, or -1 if it cannot be read. */
int pages_load_strings(const char *path, struct pages_dict *dict);

/** @brief Load lang/en.txt, then lang/<code>.txt on top. Returns 0, or -1 if neither could be read. */
int pages_load_language(const char *pages_dir, const char *code, struct pages_dict *strings);

/** @brief As pages_load_language, with the operator's files from lang_dir (or NULL):
 * <pages_dir>/lang/en.txt, <lang_dir>/en.txt, <pages_dir>/lang/<code>.txt, then
 * <lang_dir>/<code>.txt, each on top of the ones before. Returns 0, or -1 if none could be read.
 */
int pages_load_language_from(const char *pages_dir, const char *lang_dir, const char *code, struct pages_dict *strings);

/** @brief HTML-escape & < > " and ' (as Python's html.escape). The caller frees the result. */
char *pages_escape(const char *text);

/** @brief Fill %1, %2 ... with args and turn %% into %. The caller frees the result. */
char *pages_format(const char *text, char *const *args, int nargs);

/** @brief Substitute the {{...}} placeholders in source. The caller frees the result. */
char *pages_render(const char *source, const struct pages_dict *strings, const struct pages_dict *values);

/** @brief Turn HTML-escaped terms text into HTML. The caller frees the result. */
char *pages_terms_markup(const char *escaped);

/** @brief The terms file for a language
 *
 * First match wins: <terms_dir>/<code>.txt, <pages_dir>/terms/<code>.txt,
 * then <pages_dir>/terms/en.txt with *fallback set to 1.
 * Returns 0, or -1 if there is no terms file at all.
 */
int pages_find_terms(const char *pages_dir, const char *terms_dir, const char *code, char *path, size_t path_size, int *fallback);

/** @brief The installed languages
 *
 * allowlist is a space separated list of codes (UCI list languages).
 * NULL or "" offers every installed language. Returns the number found.
 */
int pages_languages(const char *pages_dir, const char *allowlist, struct pages_langs *langs);

/** @brief As pages_languages, with the languages in the operator's folder lang_dir (or NULL) too */
int pages_languages_from(const char *pages_dir, const char *lang_dir, const char *allowlist, struct pages_langs *langs);

/** @brief The <option> list for the language selector. The caller frees the result. */
char *pages_lang_options(const struct pages_langs *langs, const char *current);

/** @brief Pick the language for a page
 *
 * The first offered one of: the visitor's choice (requested), the
 * remembered choice, the configured default, then en. If none is
 * offered, the first offered language, or "en" if there are none.
 */
const char *pages_choose_language(const struct pages_langs *langs, const char *requested, const char *remembered, const char *configured);

/** @brief The best offered language for an HTTP Accept-Language header, or NULL
 *
 * Tags are tried in q-value order (then the order in the header). A tag
 * matches an offered code case-insensitively, or a prefix of it (ja-JP
 * matches ja). Aliases: zh-TW, zh-HK and zh-MO are Traditional Chinese
 * (zh-Hant); zh, zh-CN and zh-SG are Simplified Chinese (zh-Hans);
 * no (Norwegian) is Bokmål (nb).
 */
const char *pages_match_accept_language(const struct pages_langs *langs, const char *header);

/** @brief As pages_load_language_from, with a theme folder (or NULL): <theme_dir>/lang/en.txt is read
 * after the operator's English, and <theme_dir>/lang/<code>.txt last, so a theme changes its own
 * keys and the built-in ones for itself only. Returns 0, or -1 if none could be read.
 */
int pages_load_language_theme(const char *pages_dir, const char *lang_dir, const char *theme_dir, const char *code, struct pages_dict *strings);

/**
 * @brief Build a page. The caller frees the result. Returns NULL if the template cannot be read.
 *
 * The template is the first of: <theme_dir>/templates/<name>.html (if theme_dir is set and the
 * file passes the theme checks), <pages_dir>/templates/<name>.html, then the shipped one in
 * PAGES_DIR_DEFAULT. The page before login ("before") is only ever taken from the theme.
 */
char *pages_render_page(struct pages_page *page);

/** @brief The longest web address pages_link_ok accepts, including the terminating NUL */
#define PAGES_LINK_MAX 512

/**
 * @brief Is url safe to use as a link on a page?
 *
 * It must start with http:// or https://, have a host, be shorter than
 * PAGES_LINK_MAX and hold no spaces, control characters, quotes, angle
 * brackets or backslashes. Returns 1 if it is, 0 if not.
 */
int pages_link_ok(const char *url);

/**
 * @brief Is path safe as a file under the web root (for example images/logo.png)?
 *
 * Letters, digits, '.', '_', '-' and '/', not starting with '/', no "..",
 * shorter than PAGES_LINK_MAX. Returns 1 if it is, 0 if not.
 */
int pages_asset_ok(const char *path);

/** @brief How many visitors' language choices are remembered */
#define PAGES_LANG_MEMORY 256

/**
 * @brief The language each recently seen visitor chose, by MAC address
 *
 * So a visitor who logs out (or whose session ends) and comes back gets
 * their language again. When it is full, the entry used longest ago is
 * replaced. The caller does the locking.
 */
struct pages_lang_memory {
	int count;
	unsigned long long clock;
	struct {
		char mac[32];
		char code[PAGES_CODE_MAX];
		unsigned long long used;
	} entry[PAGES_LANG_MEMORY];
};

/** @brief Format option terms_retention in the visitor's language
 *
 * Parses a duration such as "30 days", "1 day", "24 hours", "2 weeks",
 * "3 months" or "1 year" (a bare number is days). An empty value is
 * the default of 90 days. A string that is not a duration is copied
 * as it is. The result is not isolated; substitution adds the
 * isolates. The caller frees the result.
 */
char *pages_format_retention(const struct pages_dict *strings, const char *text);

/** @brief Remember code for mac. An empty code forgets it. */
void pages_lang_memory_set(struct pages_lang_memory *memory, const char *mac, const char *code);

/** @brief The code remembered for mac, copied to out. Returns 1 if there is one, 0 if not (out is ""). */
int pages_lang_memory_get(struct pages_lang_memory *memory, const char *mac, char *out, size_t out_size);

#endif /* _NDS_PAGES_H_ */
