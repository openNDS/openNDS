/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fas.h
    @brief The FAS thread: what authmon.sh did, inside the daemon
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    With fas_secure_enabled 3, a thread asks the FAS every
    nat_traversal_poll_interval seconds for the clients it has let in,
    authenticates them and acknowledges them. It also sends the FAS the
    deauthentication notices and the custom strings, so all FAS requests
    come from this one thread (libuclient allows one thread per process).
*/

#ifndef _NDS_FAS_H_
#define _NDS_FAS_H_

/** @brief Start the FAS thread if fas_secure_enabled is 3 (or for FAS enrolment). Returns 0 or -1. */
int fas_start(void);

/** @brief Send the notices still waiting, then stop the FAS thread
 *
 * Used when openNDS stops, after the clients are deauthenticated, so their
 * notices reach the FAS. It gives up after a few seconds.
 */
void fas_stop(void);

/** @brief Wake the FAS thread now, eg for opennds enrol request */
void fas_wake(void);

/** @brief Queue a deauthentication notice for the FAS (action "deauthed")
 *
 * Returns 0 if it was queued, -1 if the FAS thread is not running.
 */
int fas_send_deauthed(const char *info);

/** @brief Queue a custom string for the FAS (action "custom")
 *
 * Returns 0 if it was queued, -1 if the FAS thread is not running.
 */
int fas_send_custom(const char *text);

#endif /* _NDS_FAS_H_ */
