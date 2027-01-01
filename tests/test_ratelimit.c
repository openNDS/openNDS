/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_ratelimit.c
    @brief Tests for src/lib/ratelimit.c: the rate threshold decision, and a made-up
    run of check intervals through it
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>

#include "lib/ratelimit.h"
#include "test_common.h"

static void test_decisions(void)
{
	check(ratelimit_decide(0, 99999, 0, 1) == RATELIMIT_KEEP, "no threshold: nothing to do");
	check(ratelimit_decide(0, 99999, 1, 1) == RATELIMIT_KEEP, "no threshold: a limit that is on is not touched");
	check(ratelimit_decide(2000, 1999, 0, 0) == RATELIMIT_KEEP, "under the threshold: no limit");
	check(ratelimit_decide(2000, 2000, 0, 0) == RATELIMIT_APPLY, "at the threshold: applied");
	check(ratelimit_decide(2000, 30000, 0, 0) == RATELIMIT_APPLY, "over the threshold: applied in the middle of a window");
	check(ratelimit_decide(2000, 30000, 0, 1) == RATELIMIT_APPLY, "over the threshold: applied at the end of a window");
	check(ratelimit_decide(2000, 30000, 1, 1) == RATELIMIT_KEEP, "still over: the limit stays");
	check(ratelimit_decide(2000, 500, 1, 0) == RATELIMIT_KEEP, "under, but the window has not ended: the limit stays");
	check(ratelimit_decide(2000, 500, 1, 1) == RATELIMIT_LIFT, "well under at the end of a window: lifted");
	check(ratelimit_decide(2000, 1599, 1, 1) == RATELIMIT_LIFT, "just under 80% of the threshold at the end of a window: lifted");
	check(ratelimit_decide(2000, 1600, 1, 1) == RATELIMIT_KEEP, "at 80% of the threshold: not lifted");
	check(ratelimit_decide(2000, 1999, 1, 1) == RATELIMIT_KEEP, "a client held at the threshold is not freed by noise");
	check(ratelimit_decide(2000, 2000, 1, 1) == RATELIMIT_KEEP, "at the threshold: not lifted");
}

/* Run intervals of a client with a window of 2 intervals, the averages given for each */
static void test_run(void)
{
	// average rate in kbit/s at each interval, and what is expected after it (1 applied)
	const unsigned long long average[] = { 100, 8000, 7000, 1500, 1800, 2500, 2400, 900, 900 };
	const int expect[] = { 0, 1, 1, 0, 0, 1, 1, 0, 0 };
	const int window_end[] = { 0, 1, 0, 1, 0, 1, 0, 1, 0 };
	int applied = 0;
	int ok = 1;
	size_t i;

	for (i = 0; i < sizeof(average) / sizeof(average[0]); i++) {
		int what = ratelimit_decide(2000, average[i], applied, window_end[i]);

		if (what == RATELIMIT_APPLY) {
			applied = 1;
		} else if (what == RATELIMIT_LIFT) {
			applied = 0;
		}

		if (applied != expect[i]) {
			ok = 0;
			printf("     interval %zu: applied %d, expected %d\n", i, applied, expect[i]);
		}
	}

	check(ok, "a client that bursts is limited, then freed when well under, then limited again");
}

int main(void)
{
	test_decisions();
	test_run();

	return finish("ratelimit");
}
