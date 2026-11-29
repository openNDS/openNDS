/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file cfg.h
    @brief Reading UCI config through libuci
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Phase 1 only reads single options. Lists and the dhcp and firewall
    edits come in phase 2, when get_option_from_config and
    get_list_from_config move here.
*/

#ifndef _NDS_CFG_H_
#define _NDS_CFG_H_

#include <stddef.h>

/** @brief Read an option from the first section of a type in a UCI package
 *
 * confdir is the config directory, or NULL for /etc/config. For example
 * cfg_get_option(NULL, "opennds", "opennds", "faskey", ...).
 * Returns 0 if the option is set, 1 if it is not, -1 on error (including
 * a value too long for out).
 */
int cfg_get_option(const char *confdir, const char *package, const char *type, const char *option,
	char *out, size_t out_size);

#endif /* _NDS_CFG_H_ */
