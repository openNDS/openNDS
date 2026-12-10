/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file theme.h
    @brief Login option 5: a theme folder of the operator's own templates, strings and pictures
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    A theme is a folder, usually /etc/opennds/themes/<name> (option theme_path):

      templates/<page>.html  the operator's pages (before, splash, login, terms, wait, welcome,
                             status, error). A missing page is taken from the pages folder.
      lang/<code>.txt        theme strings, and changes to built-in strings, for this theme only
      terms/<code>.txt       the theme's own terms of service
      fields                 settings and the form fields (see theme_parse_fields)
      assets/<file>          pictures, theme.css and fonts, served at /theme/<file>

    Nothing in a theme is run. openNDS only reads the files, with the size limits below.
*/

#ifndef _NDS_THEME_H_
#define _NDS_THEME_H_

#include <stddef.h>

#include "loginfields.h"

/** @brief Where opennds theme_copy makes a new theme */
#define THEME_PARENT_DIR "/etc/opennds/themes"

/** @brief The longest theme_path */
#define THEME_PATH_MAX 200

/** @brief The longest theme name for opennds theme_copy */
#define THEME_NAME_MAX 32

/** @brief Size limits: a template, the fields file, a language or terms file, one asset, all assets */
#define THEME_TEMPLATE_MAX (64 * 1024)
#define THEME_FIELDS_MAX (8 * 1024)
#define THEME_TEXT_MAX (64 * 1024)
#define THEME_ASSET_MAX (512 * 1024)
#define THEME_ASSETS_TOTAL_MAX (2 * 1024 * 1024)

/** @brief The setting login in the fields file */
#define THEME_LOGIN_UNSET 0
#define THEME_LOGIN_CONTINUE 1
#define THEME_LOGIN_FORM 2

/** @brief What theme_file found */
#define THEME_FILE_OK 0
#define THEME_FILE_MISSING -1
#define THEME_FILE_REFUSED -2

/** @brief The settings and fields of a theme's fields file */
struct theme_settings {
	int login;			/**< THEME_LOGIN_UNSET, _CONTINUE or _FORM */
	int before_login;		/**< 1: show templates/before.html before the first login page */
	struct loginfields fields;	/**< the form fields, in order */
};

/**
 * @brief Is path fine as theme_path?
 *
 * An absolute path, shorter than THEME_PATH_MAX, with no "." or ".." part and no control
 * characters. Returns 1 or 0.
 */
int theme_path_ok(const char *path);

/** @brief Is name fine for opennds theme_copy? A lower case letter or digit, then lower case letters, digits, _ and -. Returns 1 or 0. */
int theme_name_ok(const char *name);

/**
 * @brief Is name fine as a file name in a theme folder?
 *
 * Letters, digits, '.', '_' and '-', not starting with '.', shorter than 64. Returns 1 or 0.
 */
int theme_file_name_ok(const char *name);

/**
 * @brief Is name a file that may be served from the assets folder?
 *
 * theme_file_name_ok, and an extension from png, jpg, jpeg, gif, webp, svg, ico, css and woff2.
 * Returns 1 or 0.
 */
int theme_asset_name_ok(const char *name);

/**
 * @brief Parse the text of a fields file
 *
 * A line with = and no | is a setting: login = continue|form, before_login = yes|no.
 * A line with | is a field, in the format of the UCI list login_fields (loginfields_parse_line).
 * Empty lines and lines starting with # are ignored. In a setting line, a # after a space starts
 * a comment. A line that is not good is left out, and warn (if not NULL) is called with the reason.
 * Returns the number of lines that were not good (0 for a clean file).
 */
int theme_parse_fields(const char *text, struct theme_settings *settings, void (*warn)(const char *text));

/**
 * @brief Does the first login page have the form? login = form, or no login setting and at least one field.
 * Returns 1 for the login page (login.html), 0 for click to continue (splash.html).
 */
int theme_login_form(const struct theme_settings *settings);

/**
 * @brief Find a file in the theme folder: <theme_dir>/<sub>/<name>
 *
 * The file must be a regular file of at most max bytes, and, after following any symbolic
 * links, still inside the theme folder. The full path is written to path.
 * Returns THEME_FILE_OK, THEME_FILE_MISSING (not there), or THEME_FILE_REFUSED with the reason
 * in reason (a bad name, too big, outside the theme folder).
 */
int theme_file(const char *theme_dir, const char *sub, const char *name, size_t max, char *path, size_t path_size, char *reason, size_t reason_size);

/**
 * @brief Find an asset to serve for /theme/<name>
 *
 * theme_asset_name_ok, theme_file in assets/ with THEME_ASSET_MAX, and the assets folder
 * at most THEME_ASSETS_TOTAL_MAX bytes in total. Returns as theme_file.
 */
int theme_asset(const char *theme_dir, const char *name, char *path, size_t path_size, char *reason, size_t reason_size);

/** @brief Read a whole file of at most max bytes. Returns a NUL terminated copy, or NULL. The caller frees it. */
char *theme_read_file(const char *path, size_t max);

/**
 * @brief The field values from a custom string (before base64), as loginfields_custom wrote it
 *
 * values[i] gets the value of fields->field[i], or "" if the string does not have it.
 * The field called username is read from username=, and email from emailaddress=.
 * %XX in a value is decoded. A checkbox is yes or no.
 */
void theme_custom_values(const char *custom, const struct loginfields *fields, char values[][LOGINFIELDS_LEN_MAX + 1]);

#endif /* _NDS_THEME_H_ */
