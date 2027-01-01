/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailjob.h
    @brief The job file the daemon writes for the email helper, and the result file it writes back
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Both are in RAM (<tmpfs>/opennds/mail, normally /tmp/opennds/mail), mode 600, and hold only what
    the job needs: never a password (the helper reads /etc/config/opennds_email itself).

    Job file, one "name=value" per line (a value never has a line break):

      type=welcome|welcome_back|digest|record|bounce_poll|mac_count|forget
      lang=en
      pages=/usr/lib/opennds/pages
      venue=<gateway name>
      to=<address>             (one or more)
      mac=<mac>
      reason=<text>
      housekeeping=1
      subject=<text>
      body=<line>              (one per line of the body)

    Result file: "ok" or "fail <reason>" on the first line, then lines such as
    "bounced <address> confirmed|unconfirmed", "count <n>" or "deleted <n>".
*/

#ifndef _NDS_MAILJOB_H_
#define _NDS_MAILJOB_H_

#include <stddef.h>

#include "emailcheck.h"
#include "mailstate.h"

#define MAILJOB_DIR_NAME "opennds/mail"
#define MAILJOB_TO_MAX 6
#define MAILJOB_BODY_MAX (14 * 1024)

struct mailjob_file {
	int type;					/**< MAILJOB_ */
	char lang[MAILSTATE_LANG_MAX];
	char pages[256];
	char venue[128];
	char mac[MAILSTATE_MAC_MAX + 1];
	char reason[128];
	int housekeeping;
	int to_count;
	char to[MAILJOB_TO_MAX][EMAILCHECK_ADDR_MAX + 1];
	char subject[256];
	char body[MAILJOB_BODY_MAX];
};

/** @brief The name of a job type ("welcome" ...), or NULL */
const char *mailjob_type_name(int type);

/** @brief The job type for a name, or 0 */
int mailjob_type_from_name(const char *name);

/**
 * @brief Write a job file (mode 600, written to a temporary name, then renamed)
 *
 * Control characters in a value are written as spaces; the body is written a line at a time.
 * Returns 0 or -1.
 */
int mailjob_write(const char *path, const struct mailjob_file *job);

/** @brief Read a job file. Returns 0, or -1 if it cannot be read or is not good. */
int mailjob_read(const char *path, struct mailjob_file *job);

/** @brief Write a result file (mode 600, written to a temporary name, then renamed). Returns 0 or -1. */
int mailjob_write_result(const char *path, const char *text);

#endif /* _NDS_MAILJOB_H_ */
