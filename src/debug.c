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

/** @file debug.c
    @brief Debug output routines
    @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <syslog.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>

#include "util.h"
#include "conf.h"
#include "debug.h"
#include "lib/log.h"

/* From daemon start the log is in /tmp, which is the tmpfs on OpenWrt (generic Linux is not supported in v12) */
#define DEBUG_EARLY_TMPFS "/tmp"

/* The longest message kept; longer ones are cut */
#define DEBUG_MSG_SIZE 2048

static pthread_mutex_t debug_mutex = PTHREAD_MUTEX_INITIALIZER;

/* The last message, so the same message twice in a row is logged once */
static char last_message[DEBUG_MSG_SIZE];

/* openNDS's own log, once debug_log_to_file has been called */
static char file_mountpoint[256];
static char file_tmpfs[128];
static long long file_max_entries = 0;
static int file_ready = 0;
static long long lines_since_trim = 0;
static int skip_reported = 0;

static int do_log(int level, int debuglevel) {
	switch (level) {
		case LOG_EMERG:
		case LOG_ALERT:
		case LOG_ERR:
		case LOG_CRIT:
			// quiet
			return (debuglevel >= 0);
		case LOG_WARNING:
		case LOG_NOTICE:
			// default
			return (debuglevel >= 1);
		case LOG_INFO:
			// verbose
			return (debuglevel >= 2);
		case LOG_DEBUG:
			// debug
			return (debuglevel >= 3);
		default:
			return 1;
	}
}

void debug_log_to_file(const char *mountpoint, const char *tmpfs, long long max_entries)
{
	pthread_mutex_lock(&debug_mutex);
	snprintf(file_mountpoint, sizeof(file_mountpoint), "%s", mountpoint);
	snprintf(file_tmpfs, sizeof(file_tmpfs), "%s", tmpfs);
	file_max_entries = max_entries;
	lines_since_trim = 0;
	file_ready = 1;
	pthread_mutex_unlock(&debug_mutex);
}

void debug_daemon_start(void)
{
	s_config *config;

	config = config_get_config();

	// config starts zeroed, which would drop notice, info and debug lines until config_init
	config->debuglevel = (unsigned int)atoi(DEFAULT_DEBUGLEVEL);

	// The counter is reset only here, once, so the first written line is [1]
	log_entrynum_reset(DEBUG_EARLY_TMPFS);

	// Later, config_init may move the log to another mount with debug_log_to_file
	debug_log_to_file(DEBUG_EARLY_TMPFS, DEBUG_EARLY_TMPFS, atoll(DEFAULT_MAX_LOG_ENTRIES));
}

void debug_allow_repeat(void)
{
	pthread_mutex_lock(&debug_mutex);
	last_message[0] = '\0';
	pthread_mutex_unlock(&debug_mutex);
}

/* The tmpfs that holds the shared line counter */
static void debug_tmpfs(s_config *config, char *out, size_t out_size)
{
	if (file_tmpfs[0] != '\0') {
		snprintf(out, out_size, "%s", file_tmpfs);
		return;
	}

	if (config != NULL && config->tmpfsmountpoint != NULL && config->tmpfsmountpoint[0] != '\0') {
		snprintf(out, out_size, "%s", config->tmpfsmountpoint);
		return;
	}

	if (log_tmpfs_mountpoint("/proc/mounts", out, out_size) != 0) {
		snprintf(out, out_size, "/tmp");
	}
}

/* Cut the log back to max_entries lines on the first write and then every tenth of max_entries lines */
static int time_to_trim(void)
{
	long long every;

	every = file_max_entries / 10;

	if (every < 1) {
		every = 1;
	}

	if (lines_since_trim == 0 || lines_since_trim >= every) {
		lines_since_trim = 1;
		return 1;
	}

	lines_since_trim++;
	return 0;
}

/* One line: no trailing newline, and any newline inside becomes a space */
static void one_line(char *msg)
{
	size_t len;
	char *p;

	len = strlen(msg);

	while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r')) {
		msg[len - 1] = '\0';
		len--;
	}

	for (p = msg; *p != '\0'; p++) {
		if (*p == '\n' || *p == '\r') {
			*p = ' ';
		}
	}
}

/** @internal
Do not use directly, use the debug macro */
void
_debug(const char filename[], int line, int level, const char *format, ...)
{
	va_list vlist;
	s_config *config;
	sigset_t block_chld;
	sigset_t oldset;
	char msg[DEBUG_MSG_SIZE];
	char prefixed[DEBUG_MSG_SIZE + 32];
	char tmpfs[128];
	const char *type;
	int rc;

	(void)filename;
	(void)line;

	config = config_get_config();

	if (!do_log(level, config->debuglevel)) {
		return;
	}

	va_start(vlist, format);
	vsnprintf(msg, sizeof(msg), format, vlist);
	va_end(vlist);
	one_line(msg);

	if (msg[0] == '\0') {
		return;
	}

	type = log_priority_type(level);

	sigemptyset(&block_chld);
	sigaddset(&block_chld, SIGCHLD);
	sigprocmask(SIG_BLOCK, &block_chld, &oldset);
	pthread_mutex_lock(&debug_mutex);

	// The same message again is not logged again
	if (strcmp(msg, last_message) != 0) {
		snprintf(last_message, sizeof(last_message), "%s", msg);
		debug_tmpfs(config, tmpfs, sizeof(tmpfs));
		log_entrynum_prefix(tmpfs, msg, prefixed, sizeof(prefixed));

		if (!file_ready || log_type_to_syslog(type)) {
			openlog("opennds", LOG_PID, LOG_DAEMON);
			syslog(level, "%s", prefixed);
			closelog();
		}

		if (file_ready) {
			rc = log_main_write(file_mountpoint, file_tmpfs, file_max_entries, time_to_trim(),
				type, (int)getpid(), prefixed, time(NULL));

			// Said once, until a line can be written again
			if (rc == LOG_WRITE_TOO_BIG && !skip_reported) {
				log_entrynum_prefix(tmpfs,
					"Not enough free space for the log file, so lines are being skipped. Please archive its contents or reduce max_log_entries",
					prefixed, sizeof(prefixed));
				openlog("opennds", LOG_PID, LOG_DAEMON);
				syslog(LOG_ERR, "%s", prefixed);
				closelog();
				skip_reported = 1;
			} else if (rc == LOG_WRITE_DONE) {
				skip_reported = 0;
			}
		}
	}

	pthread_mutex_unlock(&debug_mutex);
	sigprocmask(SIG_SETMASK, &oldset, NULL);
}
