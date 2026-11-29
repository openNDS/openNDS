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

/** @file cli.c
    @brief openNDS command line interface, shared by opennds and ndsctl
    @author Copyright (C) 2004 Alexandre Carmel-Veilleux <acv@acv.ca>
    @author Copyright (C) 2021 cli_lock() and cli_unlock() based on code by Linus Lüssing <ll@simonwunderlich.de>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>

    This is the client side of the ndsctl socket protocol, moved here from
    ndsctl.c so that "opennds <command>" and "ndsctl <command>" run the same
    code (v12 item 12). The protocol and the replies are unchanged.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>
#include <syslog.h>
#include <errno.h>

#include "cli.h"
#include "ndsctl.h"
#include "common.h"
#include "lib/spawn.h"

/* The legacy library, until phase 2 reads these through libuci.
 * Can be overridden at build time for host tests.
 */
#ifndef CLI_LIBRARY
#define CLI_LIBRARY "/usr/lib/opennds/libopennds.sh"
#endif

/* How long the library may take to answer */
#define CLI_LIBRARY_TIMEOUT_MS 10000

struct argument {
	const char *cmd;
	const char *ifyes;
	const char *ifno;
};

static const struct argument arguments[] = {
	{"json", NULL, NULL},
	{"status", NULL, NULL},
	{"stop", NULL, NULL},
	{"debuglevel", "Debug level set to %s.\n", "Failed to set debug level to %s.\n"},
	{"deauth", "Client %s deauthenticated.\n", "Client %s not found.\n"},
	{"auth", "Client %s authenticated.\n", "Failed to authenticate client %s.\n"},
	{"trust", "MAC %s trusted.\n", "Failed to trust MAC %s.\n"},
	{"untrust", "MAC %s untrusted.\n", "Failed to untrust MAC %s.\n"},
	{"b64decode", NULL, NULL},
	{"b64encode", NULL, NULL},
	{NULL, NULL, NULL}
};

static int b64decode(char *buf, int blen, const void *src, int slen)
{
	const unsigned char *str = src;
	unsigned int cout = 0;
	unsigned int cin = 0;
	int len = 0;
	int i = 0;

	for (i = 0; (i <= slen) && (str[i] != 0); i++) {
		cin = str[i];

		if ((cin >= '0') && (cin <= '9')) {
			cin = cin - '0' + 52;
		} else if ((cin >= 'A') && (cin <= 'Z')) {
			cin = cin - 'A';
		} else if ((cin >= 'a') && (cin <= 'z')) {
			cin = cin - 'a' + 26;
		} else if (cin == '+') {
			cin = 62;
		} else if (cin == '/') {
			cin = 63;
		} else if (cin == '=') {
			cin = 0;
		} else {
			continue;
		}

		cout = (cout << 6) | cin;

		if ((i % 4) != 3) {
			continue;
		}

		if ((len + 3) >= blen) {
			break;
		}

		buf[len] = (char)(cout >> 16);
		len++;
		buf[len] = (char)(cout >> 8);
		len++;
		buf[len] = (char)(cout);
		len++;
	}

	buf[len] = 0;
	len++;
	return len;
}

static int b64encode(char *buf, int blen, const char *src, int slen)
{
	int i;
	int v;
	int len = 0;
	const char b64chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

	for (i = 0, len = 0; i < slen; i += 3, len += 4) {
		if ((len + 4) > blen) {
			break;
		}

		v = src[i];

		if (i + 1 < slen) {
			v = v << 8 | src[i + 1];
		} else {
			v = v << 8;
		}

		if (i + 2 < slen) {
			v = v << 8 | src[i + 2];
		} else {
			v = v << 8;
		}

		buf[len] = b64chars[(v >> 18) & 0x3F];
		buf[len + 1] = b64chars[(v >> 12) & 0x3F];

		if (i + 1 < slen) {
			buf[len + 2] = b64chars[(v >> 6) & 0x3F];
		} else {
			buf[len + 2] = '=';
		}

		if (i + 2 < slen) {
			buf[len + 3] = b64chars[v & 0x3F];
		} else {
			buf[len + 3] = '=';
		}
	}

	if (i == slen) {
		return len + 4;
	}

	return -1;
}

void cli_usage(const char *progname)
{
	int is_ndsctl = (strcmp(progname, "ndsctl") == 0);

	printf("Usage: %s [options] command [arguments]\n\n", progname);

	if (is_ndsctl) {
		printf(
			"options:\n"
			"  -s <path>           Deprecated and ignored - Path to the socket, config setting is used instead\n"
			"  -h                  Print usage\n"
			"\n"
		);
	} else {
		printf(
			"options (to run the daemon, normally from /etc/init.d/opennds):\n"
			"  -f                  Run in foreground\n"
			"  -b                  Run in background\n"
			"  -s                  Log to syslog (always on)\n"
			"  -h                  Print this help\n"
			"  -v                  Print version\n"
			"\n"
		);
	}

	printf(
		"commands:\n"
		"  help\n"
		"	Print this help\n\n"
	);

	if (!is_ndsctl) {
		printf(
			"  version\n"
			"	Print the version and the crypto library in use\n\n"
		);
	}

	printf(
		"  status\n"
		"	View the status of opennds\n\n"
		"  json	mac|ip|token(optional)\n"
		"	Display client list in json format\n"
		"	mac|ip|token is optional, if not specified, all clients are listed\n\n"
		"  stop\n"
		"	Stop the running opennds\n\n"
		"  auth mac|ip|token sessiontimeout(minutes) uploadrate(kb/s) downloadrate(kb/s) uploadquota(kB) downloadquota(kB) customstring\n"
		"	Authenticate client with specified mac, ip or token\n"
		"\n"
		"	sessiontimeout sets the session duration. Unlimited if 0, defaults to global setting if null (double quotes).\n"
		"	The client will be deauthenticated once the sessiontimout period has passed.\n"
		"\n"
		"	uploadrate and downloadrate are the maximum allowed data rates. Unlimited if 0, global setting if null (\"\").\n"
		"\n"
		"	uploadquota and downloadquota are the maximum volumes of data allowed. Unlimited if 0, global setting if null (\"\").\n"
		"\n"
		"	customstring is a custom string that will be passed to BinAuth.\n"
		"\n"
	);

	printf("	Example: %s auth 10.13.1.138 1400 300 1500 500000 1000000 \"This is a Custom String\"\n\n", progname);

	printf(
		"  deauth mac|ip|token\n"
		"	Deauthenticate user with specified mac, ip or token\n\n"
		"  trust mac\n"
		"	Trust the given MAC address\n\n"
		"  untrust mac\n"
		"	Untrust the given MAC address\n\n"
		"  debuglevel n\n"
		"	Set debug level to n (0=silent, 1=Normal, 2=Info, 3=debug)\n\n"
		"  b64decode \"string_to_decode\"\n"
		"	Base 64 decode the given string\n\n"
		"  b64encode \"string_to_encode\"\n"
		"	Base 64 encode the given string\n"
		"\n"
	);
}

static const struct argument *find_argument(const char *cmd)
{
	int i;

	for (i = 0; arguments[i].cmd; i++) {
		if (strcmp(arguments[i].cmd, cmd) == 0) {
			return &arguments[i];
		}
	}

	return NULL;
}

static int connect_to_server(const char *progname, const char sock_name[])
{
	int sock;
	char lockfile[] = "/tmp/ndsctl.lock";
	struct sockaddr_un sa_un;

	memset(&sa_un, 0, sizeof(sa_un));
	sa_un.sun_family = AF_UNIX;

	if (strlen(sock_name) >= sizeof(sa_un.sun_path)) {
		fprintf(stderr, "%s: socket path is too long: %s\n", progname, sock_name);
		return -1;
	}

	memcpy(sa_un.sun_path, sock_name, strlen(sock_name));

	// Connect to socket
	sock = socket(AF_UNIX, SOCK_STREAM, 0);

	if (sock < 0) {
		fprintf(stderr, "%s: unable to create socket: %s\n", progname, strerror(errno));
		return -1;
	}

	if (connect(sock, (struct sockaddr *)&sa_un, strlen(sa_un.sun_path) + sizeof(sa_un.sun_family))) {
		fprintf(stderr, "%s: opennds probably not yet started, or is dormant - see the system log (Error: %s)\n", progname, strerror(errno));
		remove(lockfile);
		close(sock);
		return -1;
	}

	return sock;
}

static int send_request(int sock, const char request[])
{
	size_t len = 0;
	size_t total = strlen(request);
	ssize_t written;

	while (len != total) {
		written = write(sock, (request + len), total - len);

		if (written == -1) {
			fprintf(stderr, "Write to opennds failed: %s\n", strerror(errno));
			exit(1);
		}

		len += (size_t)written;
	}

	return (int)len;
}

/* Perform an action, with server response Yes or No.
 * Action given by arg->cmd, followed by param.
 * Responses printed to stdout, as formatted by ifyes or ifno.
 * param interpolated in format with %s directive if desired.
 */
static int cli_do(const char *progname, const char *socket_path, const struct argument *arg, const char *param)
{
	int sock;
	char buffer[MAX_BUF] = {0};
	char request[MAX_BUF * 4 / 3] = {0};
	size_t len;
	ssize_t rlen = 0;
	int ret;

	sock = connect_to_server(progname, socket_path);

	if (sock < 0) {
		return 3;
	}

	if (strlen(param) > 0) {
		snprintf(request, sizeof(request), "%s %s\r\n\r\n", arg->cmd, param);
	} else {
		snprintf(request, sizeof(request), "%s\r\n\r\n", arg->cmd);
	}

	send_request(sock, request);

	if (arg->ifyes && arg->ifno) {
		len = 0;
		memset(buffer, 0, sizeof(buffer));

		while (len < sizeof(buffer)) {
			rlen = read(sock, (buffer + len), (sizeof(buffer) - len));

			if (rlen <= 0) {
				break;
			}

			len += (size_t)rlen;
		}

		if (rlen < 0) {
			fprintf(stderr, "%s: Error reading socket: %s\n", progname, strerror(errno));
			ret = 3;
		} else if (strcmp(buffer, "Yes") == 0) {
			printf(arg->ifyes, param);
			ret = 0;
		} else if (strcmp(buffer, "No") == 0) {
			printf(arg->ifno, param);
			ret = 1;
		} else {
			fprintf(stderr, "%s: Error: opennds sent an abnormal reply.\n", progname);
			ret = 2;
		}
	} else {
		while (1) {
			rlen = read(sock, buffer, sizeof(buffer) - 1);

			if (rlen <= 0) {
				break;
			}

			buffer[rlen] = '\0';
			printf("%s", buffer);
		}

		ret = 0;
	}

	shutdown(sock, 2);
	close(sock);
	return ret;
}

static int cli_lock(const char *progname, const char *mountpoint, int *lockfd)
{
	char lockfile[256];

	// Open or create the lock file
	snprintf(lockfile, sizeof(lockfile), "%s/ndsctl.lock", mountpoint);
	*lockfd = open(lockfile, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);

	if (*lockfd < 0) {
		// Critical error - must report to syslog
		openlog(progname, LOG_CONS | LOG_PID | LOG_NDELAY, LOG_LOCAL1);
		syslog(LOG_ERR, "CRITICAL ERROR - Unable to open [%s]", lockfile);
		closelog();
		return 5;
	}

	if (lockf(*lockfd, F_TLOCK, 0) == 0) {
		return 0;
	}

	if (errno != EACCES && errno != EAGAIN) {
		// persistent error
		// This is a Critical error - must report to syslog
		openlog(progname, LOG_CONS | LOG_PID | LOG_NDELAY, LOG_LOCAL1);
		syslog(LOG_ERR, "CRITICAL ERROR - Unable to create lock on [%s]", lockfile);
		closelog();
		close(*lockfd);
		return 6;
	}

	// This is a normal operating state, no need to report to syslog
	// It is the responsibility of the caller to check return code and retry if required
	close(*lockfd);

	printf("ndsctl thread is busy, please try later.\n");

	return 4;
}

static void cli_unlock(int *lockfd)
{
	if (lockf(*lockfd, F_ULOCK, 0) < 0) {
		printf(" Error - Unable to Unlock ndsctl\n");
	}

	close(*lockfd);
}

/* Ask the library for one value. argv only: no shell is involved.
 * Returns 0 if the library answered with a non-empty value.
 */
static int library_query(const char *subcommand, const char *option, char *out, size_t out_size)
{
	char *argv[4];
	int rc;

	argv[0] = CLI_LIBRARY;
	argv[1] = (char *)subcommand;
	argv[2] = (char *)option;
	argv[3] = NULL;

	rc = spawn_capture(argv, out, out_size, NULL, CLI_LIBRARY_TIMEOUT_MS);

	if (rc < 0) {
		out[0] = '\0';
		return -1;
	}

	if (out[0] == '\0') {
		return -1;
	}

	return 0;
}

int cli_main(const char *progname, int argc, char **argv)
{
	const struct argument *arg;
	char socket_path[256];
	int i = 1;
	int counter;
	int n;
	size_t used = 0;
	char args[256] = {0};
	char str_b64[QUERYMAXLEN] = {0};
	char mountpoint[128] = {0};
	char socket_file[128] = {0};
	int ret;
	int lockfd;

	// check arguments and take action:

	if (argc <= i) {
		cli_usage(progname);
		return 1;
	}

	if (strcmp(argv[1], "-s") == 0) {
		if (argc >= 4) {
			// -s option is deprecated - using config setting instead
			i = 3;
		} else {
			cli_usage(progname);
			return 1;
		}
	}

	if (strcmp(argv[i], "b64decode") == 0) {
		if (argv[i + 1] == NULL) {
			return 1;
		}

		b64decode(str_b64, sizeof(str_b64), argv[i + 1], strlen(argv[i + 1]));
		printf("%s", str_b64);
		return 0;
	}

	if (strcmp(argv[i], "b64encode") == 0) {
		if (argv[i + 1] == NULL) {
			return 1;
		}

		b64encode(str_b64, sizeof(str_b64), argv[i + 1], strlen(argv[i + 1]));
		printf("%s", str_b64);
		return 0;
	}

	if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "help") == 0) {
		cli_usage(progname);
		return 0;
	}

	// Check the command before asking the library anything
	arg = find_argument(argv[i]);

	if (arg == NULL) {
		fprintf(stderr, "Unknown command: %s\n", argv[i]);
		return 1;
	}

	// Get the tempfs mountpoint
	if (library_query("tmpfs", NULL, mountpoint, sizeof(mountpoint)) != 0) {
		printf("Unable to get mountpoint - Terminating");
		return 1;
	}

	//Create lock
	ret = cli_lock(progname, mountpoint, &lockfd);

	if (ret > 0) {
		return ret;
	}

	// Get the configured socket filename if there is one
	if (library_query("get_option_from_config", "ndsctlsocket", socket_file, sizeof(socket_file)) != 0) {
		// Not set in config, so using default socket
		snprintf(socket_file, sizeof(socket_file), "%s", DEFAULT_SOCKET_FILENAME);
	}

	// Construct the full socket path/filename
	n = snprintf(socket_path, sizeof(socket_path), "%s/%s", mountpoint, socket_file);

	if (n < 0 || (size_t)n >= sizeof(socket_path)) {
		fprintf(stderr, "Socket path is too long\n");
		cli_unlock(&lockfd);
		return 1;
	}

	// Collect command line arguments then send the command
	if (argc > i + 1) {
		n = snprintf(args, sizeof(args), "%s", argv[i + 1]);

		if (n < 0 || (size_t)n >= sizeof(args)) {
			fprintf(stderr, "Argument list does not fit\n");
			cli_unlock(&lockfd);
			return 1;
		}

		used = (size_t)n;

		for (counter = i + 2; counter < argc; counter++) {
			n = snprintf(args + used, sizeof(args) - used, ",%s", argv[counter]);

			if (n < 0 || (size_t)n >= sizeof(args) - used) {
				fprintf(stderr, "Argument list does not fit\n");
				cli_unlock(&lockfd);
				return 1;
			}

			used += (size_t)n;
		}
	}

	ret = cli_do(progname, socket_path, arg, args);
	cli_unlock(&lockfd);
	return ret;
}
