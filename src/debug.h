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

#include <syslog.h>
#define DEBUGLEVEL_MIN 0
#define DEBUGLEVEL_MAX 3
/** @brief Used to output messages.
 *The messages will include the finlname and line number, and will be sent to syslog if so configured in the config file
 */
#define debug(...) _debug(__BASE_FILE__, __LINE__, __VA_ARGS__)

/** @internal */
void _debug(const char filename[], int line, int level, const char *format, ...);

/** @brief From now on, also write messages to openNDS's own log
 *
 * mountpoint is the resolved log mountpoint and tmpfs the tmpfs
 * mountpoint. Until this is called, every message goes to syslog.
 * After it, err and notice (and emerg, crit and warn) go to syslog and
 * the log file, and info and debug go to the log file only.
 */
void debug_log_to_file(const char *mountpoint, const char *tmpfs, long long max_entries);

/** @brief Let the next message through even if it is the same as the last one
 *
 * The same message twice in a row is normally logged once. Call this
 * before a warning that is repeated on purpose.
 */
void debug_allow_repeat(void);

#endif /* _DEBUG_H_ */
