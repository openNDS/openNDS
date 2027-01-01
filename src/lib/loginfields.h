/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file loginfields.h
    @brief The fields asked for by login option 2 (the UCI list login_fields)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Each list entry is one field: name|type|required|label|max length

      list login_fields 'username|text|required|login.username|64'
      list login_fields 'email|email|required|login.email|128'
      list login_fields 'room|text|optional|Room number|16'

    name: a lower case letter, then lower case letters, digits and _ (32 characters at most).
          The name is the form input name, and the key in the custom string and the log.
    type: text, email, tel, number or checkbox.
    required: required or optional.
    label: a language string key (for example login.email) if the language files have that key,
           otherwise plain text. The default is the name.
    max length: bytes, 1 to 128. The default is 64. Not used by a checkbox.

    At most 8 fields. If the list is not set, or has no good entry, the fields are username and
    email, both required, as before (loginfields_default).
*/

#ifndef _NDS_LOGINFIELDS_H_
#define _NDS_LOGINFIELDS_H_

#include <stddef.h>

#define LOGINFIELDS_MAX 8
#define LOGINFIELDS_NAME_MAX 32
#define LOGINFIELDS_LABEL_MAX 128
#define LOGINFIELDS_LEN_DEFAULT 64
#define LOGINFIELDS_LEN_MAX 128

/** @brief The most bytes of values, all fields together */
#define LOGINFIELDS_TOTAL_MAX 512

/** @brief The longest custom string before base64 (the session keeps 1024 bytes of base64) */
#define LOGINFIELDS_CUSTOM_MAX 760

#define LOGINFIELD_TEXT 0
#define LOGINFIELD_EMAIL 1
#define LOGINFIELD_TEL 2
#define LOGINFIELD_NUMBER 3
#define LOGINFIELD_CHECKBOX 4

struct loginfield {
	char name[LOGINFIELDS_NAME_MAX + 1];
	int type;
	int required;
	char label[LOGINFIELDS_LABEL_MAX + 1];
	unsigned int max_len;
};

struct loginfields {
	int count;
	struct loginfield field[LOGINFIELDS_MAX];
};

/** @brief The fields when login_fields is not set: username (text, 64) and email (128), both required */
void loginfields_default(struct loginfields *fields);

/** @brief Parse one entry. Returns 0, or -1 with the reason in err. */
int loginfields_parse_line(const char *line, struct loginfield *field, char *err, size_t err_size);

/**
 * @brief Parse the entries of a list, one per line
 *
 * Entries that are not good are left out, and warn (if not NULL) is called with the reason. An empty
 * line, or one that starts with #, is ignored. Returns the number of fields.
 */
int loginfields_parse_list(const char *list, struct loginfields *fields, void (*warn)(const char *text));

/**
 * @brief Is value fine for this field?
 *
 * value is NULL for a field that was not sent (a checkbox that is not ticked). Required: not empty
 * (a checkbox: ticked). Not longer than the maximum, no control characters. email: has an @.
 * number: digits. tel: digits, spaces, + - ( and ). A checkbox is "yes" or not sent.
 * Returns 1 or 0.
 */
int loginfields_value_ok(const struct loginfield *field, const char *value);

/**
 * @brief Is value worth showing again in the form? Not empty, not longer than the maximum, no control
 * characters (a checkbox: "yes"). Unlike loginfields_value_ok, a wrong email or number is kept, so the
 * visitor can correct it. Returns 1 or 0.
 */
int loginfields_value_keep(const struct loginfield *field, const char *value);

/**
 * @brief Are all the values fine, and not more than LOGINFIELDS_TOTAL_MAX bytes together?
 *
 * values[i] is the value of fields->field[i] or NULL. Returns 1 or 0.
 */
int loginfields_values_ok(const struct loginfields *fields, const char *const *values);

/**
 * @brief The custom string for BinAuth and the session, before base64
 *
 * name=value pairs separated by spaces, in the order of the fields. The field called username is
 * written as username=, and the one called email as emailaddress=, as the v11 login themespec does.
 * A checkbox is yes or no. With legacy 1 the values are written as typed (login option 2 without
 * login_fields). With legacy 0, a space, = & or % in a value is written as %20, %3D, %26 or %25.
 * Returns 0, or -1 if it does not fit in out (use LOGINFIELDS_CUSTOM_MAX + 1 or more).
 */
int loginfields_custom(const struct loginfields *fields, const char *const *values, int legacy, char *out, size_t out_size);

/**
 * @brief The values for the log line: name=value pairs separated by ", "
 *
 * The field called username is written as user=, as the log line of login option 2 always did.
 * A checkbox is yes or no. Returns 0, or -1 if it does not fit in out.
 */
int loginfields_log(const struct loginfields *fields, const char *const *values, char *out, size_t out_size);

/**
 * @brief One value of a custom string written as loginfields_custom() does with legacy 0
 *
 * custom is name=value pairs separated by spaces, eg the string a remote FAS sends:
 * "username=Rob%20White emailaddress=rob@example.com lang=en". The value of the pair called name is
 * copied to out, with each %XX written back as the byte it stands for (so %20, %3D, %26 and %25
 * become a space, =, & and %). Returns 0, or -1 if the name is not there, the value has a % that is
 * not followed by two hex digits or decodes to a control character, or it does not fit in out.
 */
int loginfields_custom_value(const char *custom, const char *name, char *out, size_t out_size);

/**
 * @brief The log text of a custom string written as loginfields_custom() does with legacy 0
 *
 * name=value pairs separated by ", ", as loginfields_log() writes them: username is written as
 * user=, emailaddress as email=, and lang= is left out. A part without = is left out. Returns 0,
 * or -1 if a value cannot be decoded (as loginfields_custom_value()) or it does not fit in out.
 */
int loginfields_custom_log(const char *custom, char *out, size_t out_size);

#endif /* _NDS_LOGINFIELDS_H_ */
