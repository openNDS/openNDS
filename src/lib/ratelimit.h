/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ratelimit.h
    @brief The rate threshold decision: when a client's limit is applied and when it is lifted
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _NDS_RATELIMIT_H_
#define _NDS_RATELIMIT_H_

/** @brief ratelimit_decide: leave the limit as it is */
#define RATELIMIT_KEEP 0

/** @brief ratelimit_decide: apply the limit */
#define RATELIMIT_APPLY 1

/** @brief ratelimit_decide: lift the limit */
#define RATELIMIT_LIFT 2

/** @brief A limit is lifted only when the average rate is under this percentage of the threshold.
 *
 * A client that is limited is held at the threshold, so its measured average is a little
 * under or over it from one window to the next. Lifting at exactly the threshold would
 * free a client that is still pushing as hard as it can, for a whole window, before the limit
 * is applied again.
 */
#define RATELIMIT_LIFT_PERCENT 80

/** @brief What to do about the limit of one direction of one client
 *
 * threshold is the rate threshold in kbit/s (0: none), average the client's average rate over
 * the rate check window so far in kbit/s, applied whether the limit is applied now, and
 * window_end whether the rate check window ends at this check.
 *
 * A limit is applied as soon as the average reaches the threshold, and lifted only at the end
 * of a window, if the average is under RATELIMIT_LIFT_PERCENT of the threshold.
 */
int ratelimit_decide(unsigned long long threshold, unsigned long long average, int applied, int window_end);

#endif /* _NDS_RATELIMIT_H_ */
