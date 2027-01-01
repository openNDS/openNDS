/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file autorun.h
    @brief auto_run test-mode flag on the tmpfs
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The flag is <tmpfs>/opennds/auto_run_test. It is not written to
    /etc/config. A reboot or power cycle loses the tmpfs, so openNDS
    boots with the committed auto_run value only.
*/

#ifndef _NDS_AUTORUN_H_
#define _NDS_AUTORUN_H_

#include <stddef.h>

/** @brief Path of the test flag under tmpfs: "<tmpfs>/opennds/auto_run_test" */
int auto_run_test_flag_path_at(const char *tmpfs, char *out, size_t out_size);

/** @brief Path of the test flag on the live tmpfs. Returns 0 or -1. */
int auto_run_test_flag_path(char *out, size_t out_size);

/** @brief 1 if the test flag is present, 0 if not */
int auto_run_test_flag_present(void);

/** @brief Create the test flag (and <tmpfs>/opennds if needed). Returns 0 or -1. */
int auto_run_test_flag_create(void);

/** @brief Remove the test flag if it is there */
void auto_run_test_flag_remove(void);

/** @brief 1 if answer is exactly "yes" (a trailing CR or LF is ignored) */
int auto_run_answer_is_yes(const char *answer);

#endif /* _NDS_AUTORUN_H_ */
