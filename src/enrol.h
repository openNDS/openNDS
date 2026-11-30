/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file enrol.h
    @brief FAS enrolment in the daemon: the state, and the steps run by the FAS thread
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _NDS_ENROL_DAEMON_H_
#define _NDS_ENROL_DAEMON_H_

#include <stddef.h>

/** @brief At start, after the FAS settings: decide whether enrolment applies, and which key to use */
void enrol_setup(void);

/** @brief Does enrolment apply (fas_enrol 1 with a remote FAS)? */
int enrol_enabled(void);

/** @brief Is the router waiting for its key? Then clients get the waiting page. */
int enrol_waiting(void);

/** @brief The pairing code to show, "1234 5678", or an empty string */
void enrol_code(char *out, size_t out_size);

/** @brief FAS thread: do the enrolment step that is due. Returns the seconds until the next one. */
long enrol_step(void);

/**
 * @brief FAS thread: what a level 3 or 4 poll got
 *
 * rc and http_status as fetch gives them. A signed "disabled" makes the
 * next step a status check; refusals count towards the hour after which
 * the router asks to join again (E7).
 */
void enrol_poll_result(int rc, int http_status, const char *reply);

/** @brief The enrolment state as text, for opennds enrol status and opennds status */
void enrol_status_text(char *out, size_t out_size);

/** @brief Drop any request or key and start a new join request. Returns 0, or -1 if enrolment does not apply. */
int enrol_request_new(void);

#endif /* _NDS_ENROL_DAEMON_H_ */
