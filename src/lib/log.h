/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file log.h
    @brief tmpfs and log locations, the debug level for externals, and syslog for scripts
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    These replace the libopennds.sh configure_log_location, tmpfs, clean,
    debuglevel, get_debuglevel and syslog subcommands, with the same
    results. They need no other library, so ndsctl can link them too.
*/

#ifndef _NDS_LOG_H_
#define _NDS_LOG_H_

#include <stddef.h>
#include <time.h>

/* Where the debug level for externals is kept, under the tmpfs mountpoint */
#define LOG_DEBUGLEVEL_FILE "ndsdebuglevel"

/** @brief The tmpfs mountpoint: the first of /tmp, /run and /var mounted from tmpfs, otherwise /tmp
 *
 * mounts is the mount table to read, normally "/proc/mounts" (tests pass their own).
 */
int log_tmpfs_mountpoint(const char *mounts, char *out, size_t out_size);

/** @brief The log directory: "<log_mountpoint>/ndslog/", or "<tmpfs>/ndslog/" if log_mountpoint is empty or NULL */
int log_logdir(const char *tmpfs, const char *log_mountpoint, char *out, size_t out_size);

/** @brief Remove the ndsremote, ndsdata and ndscids directories under the tmpfs mountpoint
 *
 * Returns 0, or -1 if something could not be removed.
 */
int log_clean(const char *tmpfs);

/** @brief Write the debug level for externals and read it back
 *
 * Returns the level read back, or -1 on failure.
 */
int log_set_debuglevel(const char *tmpfs, int level);

/** @brief Read the debug level for externals. 0 if it was never set. */
int log_get_debuglevel(const char *tmpfs);

/** @brief The syslog level number for a libopennds.sh debug type, or -1 if unknown
 *
 * emerg and err are 0, notice and warn 1, info 2 and debug 3.
 */
int log_type_level(const char *type);

/** @brief The pid of the running opennds daemon, or 0 if there is none
 *
 * proc is normally "/proc". The daemon is a process started as
 * /usr/bin/opennds with no arguments or with an option, so
 * "opennds <command>" processes, including this one, are not counted.
 */
int log_daemon_pid(const char *proc);

/** @brief libopennds.sh syslog: log "libopennds - [msg]" if the debug level allows it
 *
 * type is emerg, err, notice, warn, info or debug; anything else is
 * notice. It is logged as daemon.type with the tag "opennds[<daemon pid>]".
 * Returns 1 if the message was logged, 0 if the debug level is too low,
 * -1 if msg is empty.
 */
int log_syslog(const char *tmpfs, const char *msg, const char *type);

/* log_write results */
#define LOG_WRITE_DONE 0
#define LOG_WRITE_NOT_MOUNTED 1
#define LOG_WRITE_TOO_BIG 2

/* The log written when no log name is given */
#define LOG_DEFAULT_NAME "ndslog.log"

/* Where log_write writes, and how much it keeps */
struct log_place {
	const char *mounts;		/* the mount table, normally "/proc/mounts" */
	const char *tmpfs;		/* the tmpfs mountpoint */
	const char *log_mountpoint;	/* the log_mountpoint option, or NULL or "" for the tmpfs */
	long long max_entries;		/* the max_log_entries option: the lines kept, 0 for no limit */
};

/** @brief libopennds.sh write_log: append a line to a log in "<log mountpoint>/ndslog/"
 *
 * logname is a file name (no '/'); NULL or "" is ndslog.log. Unless
 * date_inhibit is set, the line starts with the date and ", ", and a new
 * file starts with a "New log file created" line. The log mountpoint must
 * be a mountpoint, so a log never fills the root file system. The file
 * is cut to its last max_entries lines, the new line included. On the
 * tmpfs the free space must be at least 10 times the log size; elsewhere
 * more than 10 kB must be free.
 *
 * now is the time for the date, normally time(NULL).
 * Returns LOG_WRITE_DONE, LOG_WRITE_NOT_MOUNTED, LOG_WRITE_TOO_BIG, or -1
 * on error (an empty text, a bad name, or a file that cannot be written).
 */
int log_write(const struct log_place *place, const char *logname, const char *text, int date_inhibit, time_t now);

/** @brief Remove every line of a log in "<log mountpoint>/ndslog/" that starts with key and "="
 *
 * Used for authlog.log, where each line is "<key>=<value>". The file is
 * locked and rewritten in place. A missing log is not an error.
 * Returns 0, or -1 on error (a bad name or key, or a file that cannot be written).
 */
int log_remove_key(const struct log_place *place, const char *logname, const char *key);

#endif /* _NDS_LOG_H_ */
