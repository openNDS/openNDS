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

/* The shared log line counter, under the tmpfs mountpoint, next to ndsdebuglevel */
#define LOG_ENTRYNUM_FILE "ndsentrynum"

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

/** @brief Reset the log line counter so the next written line is numbered [1].
 *
 * The daemon calls this when it starts. The file is <tmpfs>/ndsentrynum.
 * Returns 0, or -1 on error.
 */
int log_entrynum_reset(const char *tmpfs);

/** @brief Increment the shared log line counter and return the new number in *num.
 *
 * The daemon and the opennds command share the file, protected by flock.
 * A missing or unreadable file is treated as 0, so the first number is 1.
 * If the unsigned value would appear negative as a signed long, it wraps to 1,
 * as mesh11sd does. Returns 0, or -1 on error.
 */
int log_entrynum_next(const char *tmpfs, unsigned long *num);

/** @brief Write "[N] " and text into out, incrementing the shared counter.
 *
 * Returns 0, or -1 on error. On a counter error, out is still filled with
 * a best-effort "[1] " prefix so the line can be written.
 */
int log_entrynum_prefix(const char *tmpfs, const char *text, char *out, size_t out_size);

/** @brief The syslog level number for a libopennds.sh debug type, or -1 if unknown
 *
 * emerg and err are 0, notice and warn 1, info 2 and debug 3.
 */
int log_type_level(const char *type);

/** @brief The syslog priority for a debug type: LOG_EMERG, LOG_ERR, LOG_WARNING, LOG_INFO, LOG_DEBUG, otherwise LOG_NOTICE */
int log_type_priority(const char *type);

/** @brief The pid of the running opennds daemon, or 0 if there is none
 *
 * proc is normally "/proc". The daemon is a process started as
 * /usr/bin/opennds with no arguments or with an option, so
 * "opennds <command>" processes, including this one, are not counted.
 */
int log_daemon_pid(const char *proc);

/* The daemon writes its pid here, under the tmpfs mountpoint, while it runs */
#define LOG_PID_FILE "opennds.pid"

/** @brief Write pid to <tmpfs>/opennds.pid. Returns 0, or -1 on error. */
int log_pid_file_write(const char *tmpfs, int pid);

/** @brief Remove <tmpfs>/opennds.pid. Returns 0 (also if it was not there), or -1 on error. */
int log_pid_file_remove(const char *tmpfs);

/** @brief The pid of the running daemon: from <tmpfs>/opennds.pid if that process
 * exists in proc and is not this one, otherwise found as log_daemon_pid() does. 0 if none.
 */
int log_daemon_pid_find(const char *proc, const char *tmpfs);

/** @brief The syslog tag for scripts and commands: "opennds[<daemon pid>]" if pid > 0.
 *
 * With no daemon, the tag is "opennds" and *flags gets LOG_PID, so syslog
 * shows the pid of the process that logs. tag needs 32 bytes.
 */
void log_syslog_tag(int pid, char *tag, size_t tag_size, int *flags);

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

/* log_mountpoint_check results */
#define LOG_MP_OK 0
#define LOG_MP_NOT_MOUNTED 1	/* not a mountpoint, so a log could fill the file system it is on */
#define LOG_MP_ON_FLASH 2	/* on the same device as / or /overlay: the router's own flash */
#define LOG_MP_NOT_WRITABLE 3

/** @brief May logs go on dir?
 *
 * dir must be a mountpoint in the mount table and must not be on the same
 * device (st_dev) as root, nor as overlay if overlay exists. root and
 * overlay are normally "/" and "/overlay" (tests pass their own). A tmpfs
 * or a USB stick passes; a folder on the router's own flash does not.
 * Returns one of the LOG_MP values.
 */
int log_mountpoint_check(const char *mounts, const char *dir, const char *root, const char *overlay);

/** @brief The text for a log_mountpoint_check result */
const char *log_mountpoint_problem(int result);

/** @brief Where logs go: the log_mountpoint option if it passes log_mountpoint_check, otherwise the tmpfs
 *
 * configured is the option, NULL or "" for the tmpfs. out gets the place.
 * Returns the log_mountpoint_check result for configured (LOG_MP_OK if it
 * is empty), or -1 if out is too small.
 */
int log_mountpoint_resolve(const char *mounts, const char *tmpfs, const char *configured, char *out, size_t out_size);

/* openNDS's own log file, under the log mountpoint */
#define LOG_MAIN_DIR "opennds"
#define LOG_MAIN_NAME "opennds_log.log"

/* The default for max_log_entries */
#define LOG_DEFAULT_MAX_ENTRIES 500

/** @brief The path of openNDS's own log: "<mountpoint>/opennds/opennds_log.log" */
int log_main_path(const char *mountpoint, char *out, size_t out_size);

/** @brief Does a message of this type go to the system log as well as to openNDS's own log?
 *
 * emerg, crit, err, warn and notice do; info and debug go to openNDS's log only.
 */
int log_type_to_syslog(const char *type);

/** @brief The type word (emerg, crit, err, warn, notice, info, debug) for a syslog priority */
const char *log_priority_type(int priority);

/** @brief Append one line to openNDS's own log
 *
 * mountpoint is the resolved log mountpoint (log_mountpoint_resolve) and
 * tmpfs the tmpfs mountpoint. The line is
 * "<date> daemon.<type> opennds[<pid>]: [N] <text>". A new file starts with a
 * "New log file created" line. If trim is set, the file is first cut, in
 * place, so that with the new line it has at most max_entries lines (0 for
 * no limit). When free space is low the line is skipped.
 * Returns LOG_WRITE_DONE, LOG_WRITE_TOO_BIG (skipped), or -1 on error.
 */
int log_main_write(const char *mountpoint, const char *tmpfs, long long max_entries, int trim,
	const char *type, int pid, const char *text, time_t now);

/* The email log, in the same folder as openNDS's own log and kept the same way */
#define LOG_EMAIL_NAME "email_log.log"

/** @brief The path of the email log: "<mountpoint>/opennds/email_log.log" */
int log_email_path(const char *mountpoint, char *out, size_t out_size);

/** @brief Append one line to the email log
 *
 * The line is "<date> email: <text>". The file is made in the folder of openNDS's own log, and
 * cut to its last max_entries lines (0 for no limit) on every write, exactly as log_main_write
 * cuts opennds_log.log, with the same free space check. A new file starts with a
 * "New log file created" line. The daemon and the email helper both write, so the file is locked.
 * Returns LOG_WRITE_DONE, LOG_WRITE_TOO_BIG (skipped), or -1 on error.
 */
int log_email_write(const char *mountpoint, const char *tmpfs, long long max_entries, const char *text, time_t now);

#endif /* _NDS_LOG_H_ */
