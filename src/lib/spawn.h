/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file spawn.h
    @brief Run external programs from an argv array, never through a shell
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

/* Include as "lib/spawn.h" with -Isrc. Do not add -Isrc/lib: this file would then hide the system <spawn.h>. */

#ifndef _NDS_SPAWN_H_
#define _NDS_SPAWN_H_

#include <stddef.h>

/* Return values below zero. Zero and above is the exit status of the program. */

/** @brief The program could not be started */
#define SPAWN_ERR_START -1

/** @brief The program ran for longer than the timeout and was killed */
#define SPAWN_ERR_TIMEOUT -2

/** @brief The program was ended by a signal */
#define SPAWN_ERR_SIGNAL -3

/** @brief A pipe, poll or wait call failed */
#define SPAWN_ERR_IO -4

/** @brief No timeout: wait for as long as the program runs */
#define SPAWN_NO_TIMEOUT 0

/** @brief Run a program and wait for it to finish.
 *
 * argv[0] is the program, found on PATH if it has no slash. argv ends with NULL.
 * stdin, stdout and stderr are /dev/null.
 * timeout_ms is the longest the program may run, or SPAWN_NO_TIMEOUT.
 * Returns the exit status, or one of the SPAWN_ERR values.
 */
int spawn_run(char *const argv[], int timeout_ms);

/** @brief Run a program and capture what it writes to stdout.
 *
 * out receives stdout and is always NUL terminated. Output that does not fit
 * is read and thrown away, so the program never blocks on a full pipe.
 * out_len, if not NULL, receives the number of bytes stored in out.
 * stderr is /dev/null.
 * Returns the exit status, or one of the SPAWN_ERR values.
 */
int spawn_capture(char *const argv[], char *out, size_t out_size, size_t *out_len, int timeout_ms);

/** @brief Run a program, write input to its stdin and capture its stdout.
 *
 * Used for batches such as "nft -f -". input may be NULL for an empty stdin.
 * out may be NULL if the output is not wanted.
 * Returns the exit status, or one of the SPAWN_ERR values.
 */
int spawn_pipe(char *const argv[], const char *input, char *out, size_t out_size, size_t *out_len, int timeout_ms);

/** @brief As spawn_capture, with envp as the program's whole environment
 *
 * envp is "name=value" strings ending with NULL.
 */
int spawn_capture_env(char *const argv[], char *const envp[], char *out, size_t out_size, size_t *out_len, int timeout_ms);

/** @brief A short text for a spawn return value, for log messages */
const char *spawn_strerror(int rc);

#endif /* _NDS_SPAWN_H_ */
