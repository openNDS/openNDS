/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file cli.h
    @brief openNDS command line interface, shared by opennds and ndsctl
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _CLI_H_
#define _CLI_H_

/** @brief Run one command against the running daemon, over its ndsctl socket.
 *
 * progname is the name shown in help and error messages ("opennds" or "ndsctl").
 * argv[1] onwards are the command and its arguments.
 * Returns the exit code for the program.
 */
int cli_main(const char *progname, int argc, char **argv);

/** @brief Print the list of commands, with progname as the command name */
void cli_usage(const char *progname);

#endif /* _CLI_H_ */
