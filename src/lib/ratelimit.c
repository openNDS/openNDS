/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ratelimit.c
    @brief The rate threshold decision: see ratelimit.h
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include "lib/ratelimit.h"

int ratelimit_decide(unsigned long long threshold, unsigned long long average, int applied, int window_end)
{
	if (threshold == 0) {
		return RATELIMIT_KEEP;
	}

	if (!applied && average >= threshold) {
		return RATELIMIT_APPLY;
	}

	if (applied && window_end && average * 100 < threshold * RATELIMIT_LIFT_PERCENT) {
		return RATELIMIT_LIFT;
	}

	return RATELIMIT_KEEP;
}
