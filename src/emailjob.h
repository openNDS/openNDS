/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file emailjob.h
    @brief The email helper: "opennds email_job <job file>" and "opennds email_test <address>"
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The daemon never talks to a mail server itself: it writes a job file and starts this helper,
    one job at a time, so a slow or unreachable server can never hold up a login.
*/

#ifndef _EMAILJOB_H_
#define _EMAILJOB_H_

/** @brief Hard limit on one job, in seconds (the helper ends itself with alarm()) */
#define EMAILJOB_SECONDS 40

/** @brief How a helper writes to openNDS's log: type is "err", "warn", "notice", "info" or "debug" */
typedef void (*emailjob_log_fn)(const char *type, const char *text);

/** @brief Where the helper writes the lines of the email log (log_email_write on the log mountpoint) */
typedef void (*emailjob_event_fn)(const char *text);

/** @brief Set the email log writer for emailjob_run and emailjob_test (NULL: none) */
void emailjob_set_event_log(emailjob_event_fn event);

/**
 * @brief Run a job file and write <job file>.result. With trace 1 the mail conversation is logged
 * (type "debug"), with every password replaced by ***.
 *
 * Returns 0 if the job worked, else 1.
 */
int emailjob_run(const char *job_path, emailjob_log_fn log, int trace);

/**
 * @brief Send a test message to address now, using /etc/config/opennds_email, and print what
 * happened (with trace 1, the whole conversation, passwords as ***). If there is an imap section,
 * log in to the mailbox as well.
 *
 * Returns 0 if it worked, else 1.
 */
int emailjob_test(const char *address, const char *venue, emailjob_log_fn log, int trace);

#endif /* _EMAILJOB_H_ */
