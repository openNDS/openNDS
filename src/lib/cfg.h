/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file cfg.h
    @brief UCI config through libuci
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Options and lists are read from the first section of a type in a
    package, with any pending (uncommitted) changes applied, as
    "uci get" and "uci export" show them.

    cfg_commit_option writes one option to the config file the way
    mesh11sd v8 commits a single option: changes another program or the
    user has pending for the package stay pending and are not written.
*/

#ifndef _NDS_CFG_H_
#define _NDS_CFG_H_

#include <stddef.h>

/** @brief Use other config and delta directories (for tests). NULL restores the libuci default. */
void cfg_set_dirs(const char *confdir, const char *savedir);

/** @brief Read an option from the first section of a type in a UCI package
 *
 * For example cfg_get_option("opennds", "opennds", "faskey", ...).
 * Returns 0 if the option is set, 1 if it is not (or is a list),
 * -1 on error (including a value too long for out).
 */
int cfg_get_option(const char *package, const char *type, const char *option, char *out, size_t out_size);

/** @brief Read an option from a section by name, such as network.wan.device
 *
 * Returns 0 if the option is set, 1 if it is not (or is a list, or there is
 * no such section), -1 on error (including a value too long for out).
 */
int cfg_get_section_option(const char *package, const char *section, const char *option, char *out, size_t out_size);

/** @brief Read a list from the first section of a type, its values joined with sep
 *
 * Only a list counts: a plain option of that name gives nothing, as in v11.
 * Returns 0 if the list has values, 1 if it has none, -1 on error.
 */
int cfg_get_list(const char *package, const char *type, const char *list, const char *sep, char *out, size_t out_size);

/** @brief Set an option in the first section of a type and commit it to the config file
 *
 * Only this option is written. Other pending changes to the package stay
 * pending, and a pending change to this option is dropped so the
 * committed value is the one read back. Returns 0 or -1.
 */
int cfg_commit_option(const char *package, const char *type, const char *option, const char *value);

/** @brief Delete one named section, committing only that change
 *
 * The section is deleted only if its option has the given value, so a
 * section of the same name made by someone else is left alone. Other
 * pending changes to the package stay pending; pending changes to this
 * section are dropped. Returns 1 if deleted, 0 if there was nothing to
 * delete, -1 on error.
 */
int cfg_commit_delete_section(const char *package, const char *section, const char *option, const char *value);

/** @brief Find a section by type and an option value
 *
 * The name of the first section of type (any type if NULL) whose option is
 * value, or whose list option holds value. option NULL takes the first
 * section of the type. Anonymous sections give their internal name
 * (eg cfg01411c), which the other functions here accept.
 * Returns 0 if found, 1 if not, -1 on error.
 */
int cfg_find_section(const char *package, const char *type, const char *option, const char *value, char *out, size_t out_size);

/** @brief Read a list from a section by name, its values joined with sep
 *
 * Returns 0 if the list has values, 1 if it has none (or there is no such section), -1 on error.
 */
int cfg_get_section_list(const char *package, const char *section, const char *list, const char *sep, char *out, size_t out_size);

/* Pending changes.
 *
 * These change a package the way the uci command does without "uci commit":
 * the change is saved to the delta directory (/tmp/.uci), the config file is
 * not touched, and a reboot or cfg_pending_revert drops it. Programs such as
 * the dnsmasq start script read pending changes.
 */

/** @brief Create (or keep) a named section of a type. Returns 0 or -1. */
int cfg_pending_section(const char *package, const char *section, const char *type);

/** @brief Set an option in a named section. Returns 0 or -1. */
int cfg_pending_option(const char *package, const char *section, const char *option, const char *value);

/** @brief Add a value to a list. Returns 0, 1 if the section does not exist, or -1. */
int cfg_pending_add_list(const char *package, const char *section, const char *list, const char *value);

/** @brief Remove a value from a list. Returns 0, 1 if the section does not exist, or -1. */
int cfg_pending_del_list(const char *package, const char *section, const char *list, const char *value);

/** @brief Delete an option, or the whole section if option is NULL. Returns 0, 1 if it does not exist, or -1. */
int cfg_pending_delete(const char *package, const char *section, const char *option);

/** @brief Drop every pending change to a package, as "uci revert <package>". Returns 0 or -1. */
int cfg_pending_revert(const char *package);

/** @brief v11 get_option_from_config: an option of the opennds config, urlencoded
 *
 * The value of option in the first opennds section, trailing white space
 * removed, then legacy urlencoded (codec_legacy_urlencode), which is what
 * the daemon has always been given. An unset option gives "".
 * Returns 0, or -1 if the config cannot be read or out is too small.
 */
int cfg_legacy_option(const char *option, char *out, size_t out_size);

/** @brief v11 get_list_from_config: a list of the opennds config
 *
 * newlines 0: each value urlencoded, separated by spaces.
 * newlines 1: the values as they are, separated by newlines (they go
 * through urlencode and urldecode, as in v11).
 * An unset list gives "". Returns 0, or -1 if the config cannot be read
 * or out is too small.
 */
int cfg_legacy_list(const char *list, int newlines, char *out, size_t out_size);

#endif /* _NDS_CFG_H_ */
