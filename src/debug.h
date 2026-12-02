/* SPDX-License-Identifier: GPL-2.0-or-later */
/********************************************************************\
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 *                                                                  *
 * This program is distributed in the hope that it will be useful,  *
 * but WITHOUT ANY WARRANTY; without even the implied warranty of   *
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the    *
 * GNU General Public License for more details.                     *
 *                                                                  *
 * You should have received a copy of the GNU General Public License*
 * along with this program; if not, contact:                        *
 *                                                                  *
 * Free Software Foundation           Voice:  +1-617-542-5942       *
 * 59 Temple Place - Suite 330        Fax:    +1-617-542-2652       *
 * Boston, MA  02111-1307,  USA       gnu@gnu.org                   *
 *                                                                  *
\********************************************************************/

/** @file debug.h
    @brief Debug output routines
    @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _DEBUG_H_
#define _DEBUG_H_

#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <syslog.h>
#define DEBUGLEVEL_MIN 0
#define DEBUGLEVEL_MAX 3

/** @brief Parse a debug level from a command argument.
 *
 * Writes 0 to 3 to *level and returns 0 if opt is a single digit 0-3.
 * Returns 1 if opt is missing, empty, not a number, or outside 0-3.
 */
static inline int debuglevel_parse(const char *opt, int *level)
{
	if (opt == NULL || opt[0] == '\0' || opt[1] != '\0') {
		return 1;
	}

	if (opt[0] < '0' || opt[0] > '3') {
		return 1;
	}

	if (level != NULL) {
		*level = opt[0] - '0';
	}

	return 0;
}

/** @brief Format the daemon's debuglevel reply for the command line.
 *
 * reply is "Yes" after a successful set, "No" if the value was refused,
 * or a single digit 0-3 when the current level was asked for.
 * param is the level the user asked to set, used in the "set to" message.
 * Writes the message (with a trailing newline) to out.
 * Returns 0 on success, 1 if the value was refused, -1 if the reply is not recognised.
 */
static inline int debuglevel_format_reply(const char *reply, const char *param, char *out, size_t out_size)
{
	if (reply == NULL || out == NULL || out_size == 0) {
		return -1;
	}

	if (param == NULL) {
		param = "";
	}

	if (strcmp(reply, "Yes") == 0) {
		snprintf(out, out_size, "Debug level set to %s.\n", param);
		return 0;
	}

	if (strcmp(reply, "No") == 0) {
		snprintf(out, out_size, "Debug level must be 0 to 3.\n");
		return 1;
	}

	if (reply[0] >= '0' && reply[0] <= '3' && reply[1] == '\0') {
		snprintf(out, out_size, "Debug level is %s.\n", reply);
		return 0;
	}

	return -1;
}

/** @brief Used to output messages.
 *The messages will include the finlname and line number, and will be sent to syslog if so configured in the config file
 */
#define debug(...) _debug(__BASE_FILE__, __LINE__, __VA_ARGS__)

/** @internal */
void _debug(const char filename[], int line, int level, const char *format, ...);

/** @brief From now on, also write messages to openNDS's own log
 *
 * mountpoint is the resolved log mountpoint and tmpfs the tmpfs
 * mountpoint. The daemon first calls debug_daemon_start, which uses /tmp.
 * Calling this again switches the log to another mountpoint (earlier
 * lines are not copied). Until one of them is called, every message goes
 * to syslog. After it, err and notice (and emerg, crit and warn) go to
 * syslog and the log file, and info and debug go to the log file only.
 */
void debug_log_to_file(const char *mountpoint, const char *tmpfs, long long max_entries);

/** @brief Start the daemon's own log at /tmp, before the configuration is read
 *
 * Call once, in the daemon only (never for command line commands, so a
 * command does not reset the daemon's message counter). It sets the
 * in-memory debuglevel to the default, enables the own log at
 * /tmp/opennds/opennds_log.log and resets the shared message counter, so
 * the first line written is [1]. debug_log_to_file moves the log later
 * only if log_mountpoint names another valid mount.
 */
void debug_daemon_start(void);

/** @brief Let the next message through even if it is the same as the last one
 *
 * The same message twice in a row is normally logged once. Call this
 * before a warning that is repeated on purpose.
 */
void debug_allow_repeat(void);

#endif /* _DEBUG_H_ */
