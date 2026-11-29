/* SPDX-License-Identifier: GPL-2.0-or-later */
/********************************************************************\
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 *                                                                  *
 * This program is distributed in the hope that it will be useful,  *
 * but WITHOUT ANY WARRANTY; without even the implied warranty of   *
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the    *
 * GNU General Public License for more details.                     *
 *                                                                  *
 * You should have received a copy of the GNU General Public License*
 * along with this program; if not, contact:                        *
 *                                                                  *
 * Free Software Foundation           Voice:  +1-617-542-5942       *
 * 59 Temple Place - Suite 330        Fax:    +1-617-542-2652       *
 * Boston, MA  02111-1307,  USA       gnu@gnu.org                   *
 *                                                                  *
\********************************************************************/

/** @file commandline.c
    @brief Command line argument handling
    @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <syslog.h>
#include <sys/stat.h>

#include "debug.h"
#include "safe.h"
#include "conf.h"
#include "util.h"
#include "cli.h"
#include "lib/crypto.h"
#include "lib/codec.h"
#include "lib/log.h"

static void usage(void);

/** @internal
 * @brief Print usage
 *
 * Prints usage, called when opennds is run with -h or with an unknown option
 */
static void
usage(void)
{
	cli_usage("opennds");
}

/* The legacy encoders, as the libopennds.sh functions of the same name */
struct encoder {
	const char *name;
	int (*encode)(const char *src, char *out, size_t out_size);
};

static const struct encoder encoders[] = {
	{"urlencode", codec_legacy_urlencode},
	{"urldecode", codec_legacy_urldecode},
	{"htmlentityencode", codec_legacy_htmlentityencode},
	{"htmlentitydecode", codec_legacy_htmlentitydecode},
	{NULL, NULL}
};

static const struct encoder *find_encoder(const char *name)
{
	int i;

	for (i = 0; encoders[i].name != NULL; i++) {
		if (strcmp(encoders[i].name, name) == 0) {
			return &encoders[i];
		}
	}

	return NULL;
}

/* opennds urlencode|urldecode|htmlentityencode|htmlentitydecode <string>
 * Prints the result with no newline, as the library subcommands do.
 */
static int command_encode(int argc, char **argv)
{
	const struct encoder *enc = find_encoder(argv[1]);
	size_t out_size;
	char *out;
	int rc;

	if (argc < 3) {
		fprintf(stderr, "Usage: opennds %s <string>\n", argv[1]);
		return 1;
	}

	/* The replacements are applied one after another, so one character can
	 * grow more than once ("\"" becomes "&quot&#59;"). Grow the buffer until
	 * the result fits.
	 */
	out_size = strlen(argv[2]) * 4 + 64;
	rc = -1;

	while (rc != 0 && out_size <= strlen(argv[2]) * 64 + 64) {
		out = safe_calloc(out_size);
		rc = enc->encode(argv[2], out, out_size);

		if (rc == 0) {
			printf("%s", out);
		}

		free(out);
		out_size = out_size * 2;
	}

	if (rc != 0) {
		return 1;
	}

	return 0;
}

/* opennds tmpfs: print the tmpfs mountpoint, as libopennds.sh tmpfs */
static int command_tmpfs(void)
{
	char tmpfs[128];

	if (log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs)) != 0) {
		return 1;
	}

	printf("%s", tmpfs);
	return 0;
}

/* opennds syslog <message> [type]: as libopennds.sh syslog, for scripts */
static int command_syslog(int argc, char **argv)
{
	char tmpfs[128];
	const char *type = "";

	if (argc < 3 || argv[2][0] == '\0') {
		return 1;
	}

	if (argc > 3) {
		type = argv[3];
	}

	log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs));
	log_syslog(tmpfs, argv[2], type);
	printf("%s", "done");
	return 0;
}

/** Run a command such as "opennds status" (v12 item 12).
 *  Called when the first argument is not an option. The daemon is not started.
 */
int run_command(int argc, char **argv)
{
	if (strcmp(argv[1], "version") == 0) {
		printf("This is openNDS version " VERSION "\n");
		printf("Crypto library: %s\n", crypto_backend());
		return 0;
	}

	if (strcmp(argv[1], "tmpfs") == 0) {
		return command_tmpfs();
	}

	if (strcmp(argv[1], "syslog") == 0) {
		return command_syslog(argc, argv);
	}

	if (find_encoder(argv[1]) != NULL) {
		return command_encode(argc, argv);
	}

	return cli_main("opennds", argc, argv);
}

/** Parse the command line and set configuration values
 */
void parse_commandline(int argc, char **argv)
{
	int ret;
	int i = 1;

	s_config *config = config_get_config();

	if (argc <= i) {
		usage();
		exit(1);

	} else if (strcmp(argv[i], "-f") == 0) {

		ret = check_heartbeat();

		if (ret == 0) {
			printf("openNDS is already running, status [ %d ]. Retry later... \n", 1);
			exit(1);
		}

		config->daemon = 0;

	} else if (strcmp(argv[i], "-b") == 0) {

		ret = check_heartbeat();

		if (ret == 0) {
			printf("openNDS is already running, status [ %d ]. Retry later... \n", 1);
			exit(1);
		}

		config->daemon = -1;

	} else if (strcmp(argv[i], "-s") == 0) {

		/* Logging already goes to syslog. Accept the flag so existing scripts still start. */
		ret = check_heartbeat();

		if (ret == 0) {
			printf("openNDS is already running, status [ %d ]. Retry later... \n", 1);
			exit(1);
		}

		config->daemon = 0;

	} else	if (strcmp(argv[i], "-h") == 0) {
		usage();
		exit(1);

	} else if (strcmp(argv[i], "-v") == 0) {
		printf("This is openNDS version " VERSION "\n");
		exit(1);

	} else {
		usage();
		exit(1);
	}
}
