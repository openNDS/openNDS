/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ident.h
    @brief Which openNDS is running, which is installed, and how clients are served
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The identity values shown at the top of the gateway object of
    "opennds status" (and in "opennds status table").

    The SHA-256 of the running binary is taken once, at daemon start. The
    SHA-256 of the installed binary is taken again only when its size or
    modification time changed. If both are known and differ, openNDS was
    upgraded without a restart. This looks at the daemon binary only.
*/

#ifndef _NDS_IDENT_H_
#define _NDS_IDENT_H_

#include <stdio.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

#include "lib/crypto.h"

/** @brief Where the openNDS daemon is installed */
#define IDENT_INSTALLED_PATH "/usr/bin/opennds"

/** @brief portal_type: clients are given the built-in or ThemeSpec pages on this gateway */
#define IDENT_PORTAL_LOCAL "local"

/** @brief portal_type: a forwarding authentication service (FAS) on this gateway */
#define IDENT_PORTAL_LOCAL_FAS "local_fas"

/** @brief portal_type: a forwarding authentication service (FAS) on another host */
#define IDENT_PORTAL_EXTERNAL "external"

/** @brief SHA-256 of a file as lowercase hex. Returns 0, or -1 if it cannot be read. */
int ident_sha256_file(const char *path, char out[CRYPTO_SHA256_HEX_SIZE]);

/** @brief The hashes of the running and the installed daemon binary */
struct ident_binary {
	char running[CRYPTO_SHA256_HEX_SIZE];
	char installed[CRYPTO_SHA256_HEX_SIZE];
	time_t installed_mtime;
	off_t installed_size;
};

/** @brief Hash the running binary (self_path, normally /proc/self/exe) and the installed one */
void ident_binary_init(struct ident_binary *id, const char *self_path, const char *installed_path);

/** @brief Look at the installed binary again: one stat, and a hash only if it changed.
 *
 * The installed hash is "" if the file is not there or cannot be hashed.
 */
void ident_binary_refresh(struct ident_binary *id, const char *installed_path);

/** @brief 1 only if both hashes are known and differ, otherwise 0 */
int ident_restart_needed(const char *running, const char *installed);

/** @brief Which way clients are given their portal pages
 *
 * Pages on this gateway, the built-in ones or a ThemeSpec, are "local": when
 * login_option_enabled is 1 or more, or builtin_login is more than 0. That is
 * also the case for the default click to continue page, and when
 * login_option_enabled overrides a configured FAS with the local preauth.
 * Otherwise the FAS decides: "local_fas" if its address is this gateway's
 * address (gw_ip), "external" if not.
 *
 * With login_option_enabled 0 and no FAS port, the daemon gives the click to
 * continue page (builtin_login 1), so that is "local" as well. There is no
 * other value.
 */
const char *ident_portal_type(int login_option_enabled, int builtin_login, unsigned int fas_port, const char *fas_remoteip, const char *gw_ip);

/** @brief The values written by ident_write_json. NULL text is written as "". */
struct ident_report {
	const char *version;
	const char *package_version;
	const char *build_commit;
	long pid;
	const char *crypto;
	const char *running_sha256;
	const char *installed_sha256;
	int restart_needed;
	int enabled;
	int auto_run;
	const char *portal_type;
	int login_option;
	const char *label_mac;
};

/** @brief Write the identity properties of the gateway object, each as a JSON string
 *
 * One property per line after indent, each ending in a comma:
 * version, package_version, build_commit, pid, crypto, running_sha256,
 * installed_sha256, restart_needed, enabled, auto_run, portal_type, login_option, label_mac.
 * Every value is a quoted string. An unknown value is an empty string.
 */
void ident_write_json(FILE *fp, const char *indent, const struct ident_report *report);

#endif /* _NDS_IDENT_H_ */
