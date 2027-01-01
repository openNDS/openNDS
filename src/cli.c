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
#include <strings.h>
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
#include "lib/codec.h"
#include "lib/log.h"
#include "lib/cfg.h"
#include "debug.h"

struct argument {
	const char *cmd;
	const char *ifyes;
	const char *ifno;
};

/* The longest string send_to_fas_custom and send_to_fas_deauthed take */
#define FAS_TEXT_MAX 2048

static const struct argument arguments[] = {
	{"json", NULL, NULL},
	{"status", NULL, NULL},
	{"clients", NULL, NULL},
	{"stop", NULL, NULL},
	{"debuglevel", "Debug level set to %s.\n", "Debug level must be 0 to 3.\n"},
	{"deauth", "Client %s deauthenticated.\n", "Client %s not found.\n"},
	{"auth", "Client %s authenticated.\n", "Failed to authenticate client %s.\n"},
	{"trust", "MAC %s trusted.\n", "Failed to trust MAC %s.\n"},
	{"untrust", "MAC %s untrusted.\n", "Failed to untrust MAC %s.\n"},
	{"fas_custom", "Queued for the FAS.\n", "Not sent: the FAS is not in use (fas_secure_enabled 3).\n"},
	{"fas_deauthed", "Queued for the FAS.\n", "Not sent: the FAS is not in use (fas_secure_enabled 3).\n"},
	{"enrol_status", NULL, NULL},
	{"enrol_request", "A new join request is being sent to the FAS. See: opennds enrol status\n", "Not done: FAS enrolment is not in use (fas_enrol).\n"},
	{"email_status", NULL, NULL},
	{"blacklist", NULL, NULL},
	{"blocklist", NULL, NULL},
	{"b64decode", NULL, NULL},
	{"b64encode", NULL, NULL},
	{NULL, NULL, NULL}
};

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
			"  faskey show\n"
			"	Print the FAS key. This works once for each key\n\n"
			"  faskey export <file>\n"
			"	Write the FAS key to a new file, readable only by its owner\n\n"
			"  faskey rotate [--yes]\n"
			"	Generate and store a new FAS key, after asking for confirmation (--yes for scripts).\n"
			"	Any FAS using the old key stops working until it is given the new key\n\n"
			"  auto_run test|enable|disable\n"
			"	test: run openNDS for this boot only, as if auto_run were 1, without changing\n"
			"	the config. A reboot or power cycle returns to the committed auto_run value.\n"
			"	enable: set auto_run to 1 and start openNDS if it is not already running.\n"
			"	disable: set auto_run to 0; if the portal is running it becomes dormant now.\n"
			"	Each action asks for confirmation; only the exact answer yes proceeds.\n\n"
			"  enrol status\n"
			"	Show the FAS enrolment state: the pairing code while waiting for approval,\n"
			"	the gateway hash, the enrolment url and the last answer from the FAS\n\n"
			"  enrol request [--yes]\n"
			"	Drop the FAS key (if any) and send a new join request to the FAS, after asking\n"
			"	for confirmation (--yes for scripts). Clients wait until it is approved\n\n"
			"  tmpfs\n"
			"	Print the tmpfs mountpoint\n\n"
			"  write_to_syslog <message> [emerg|err|warn|notice|info|debug]\n"
			"	If the debuglevel allows it, write a message to the openNDS log, and for emerg,\n"
			"	err, warn and notice to the system log as well (for scripts; the default type is notice)\n\n"
			"  read_log [-f]\n"
			"	Print the openNDS log, <log mountpoint>/opennds/opennds_log.log. With -f, keep\n"
			"	printing new lines as they are written, until stopped with Ctrl-C\n\n"
			"  read_email_log [-f]\n"
			"	Print the email log, <log mountpoint>/opennds/email_log.log: welcome emails, bounces,\n"
			"	blocked attempts, the digest and email_test. It is cut to max_log_entries lines like\n"
			"	the openNDS log. With -f, keep printing new lines until stopped with Ctrl-C\n\n"
			"  download [1]\n"
			"	Download the images and files in fas_custom_images_list and fas_custom_files_list\n"
			"	that are missing, or all of them with 1 (used for themespecs and status page scripts)\n\n"
			"  theme_copy <name>\n"
			"	Start a theme for login_option_enabled 5: copy the built-in templates to\n"
			"	/etc/opennds/themes/<name>, with a fields file, lang/en.txt and assets/theme.css.\n"
			"	An existing folder is never changed\n\n"
			"  urlencode|urldecode|htmlentityencode|htmlentitydecode <string>\n"
			"	Encode or decode a string as the libopennds.sh functions of the same name do\n\n"
			"  clientif <mac>\n"
			"	Print the zone of a client, as sent to FAS: the gateway interface, and with apmond\n"
			"	the access point the client is on and its interface\n\n"
			"  get_option_from_config <option>\n"
			"	Print an opennds config option, urlencoded, as libopennds.sh does\n\n"
			"  get_list_from_config <list> [newline]\n"
			"	Print an opennds config list as libopennds.sh does: urlencoded values separated by\n"
			"	spaces, or with newline the values as they are, one per line\n\n"
			"  write_log <text> [logname] [date_inhibit]\n"
			"	Append a line to ndslog.log, or another log in the log directory, as libopennds.sh\n"
			"	write_log does. Any third argument leaves out the date\n\n"
			"  fw_cleanup\n"
			"	Remove the openNDS firewall rules, after openNDS has stopped (used by\n"
			"	/etc/init.d/opennds and on package removal)\n\n"
			"  email_test <address>\n"
			"	Send a test message to address with the smtp section of /etc/config/opennds_email,\n"
			"	and log in to the mailbox if there is an imap section. Prints each step; with\n"
			"	debuglevel 3 the whole conversation is logged, with every password shown as ***\n\n"
			"  check_heartbeat\n"
			"	Print the time since the last heartbeat of the running daemon. The exit code\n"
			"	is 0 if it is alive, 1 if not\n\n"
		);
	}

	printf(
		"  status [table [full]]\n"
		"	View the status of opennds as JSON. Use 'status table' for a short human-readable summary,\n"
		"	or 'status table full' for the full table\n\n"
		"  clients [mac|ip|token]\n"
		"	Display the client list in json format\n"
		"	mac|ip|token is optional; if not specified, all clients are listed\n\n"
		"  json	mac|ip|token(optional)\n"
		"	Deprecated: same as 'clients'. Use 'clients' instead.\n"
		"	Prints a deprecation warning on stderr and a Warning key in the JSON\n\n"
		"  stop\n"
		"	Stop the running opennds\n\n"
		"  auth mac|ip|token sessiontimeout(minutes) uploadrate(kb/s) downloadrate(kb/s) uploadquota(kB) downloadquota(kB) customstring idletimeout(minutes)\n"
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
		"	idletimeout (optional, after customstring) is how many minutes this client may be idle before it is deauthenticated.\n"
		"	0 or null (\"\") is the global authidletimeout option. Use \"\" for customstring if there is none.\n"
		"\n"
	);

	printf("	Example: %s auth 10.13.1.138 1400 300 1500 500000 1000000 \"This is a Custom String\"\n", progname);
	printf("	Example with an idle timeout of 30 minutes: %s auth 10.13.1.138 1400 300 1500 500000 1000000 \"This is a Custom String\" 30\n\n", progname);

	printf(
		"  deauth mac|ip|token\n"
		"	Deauthenticate user with specified mac, ip or token\n\n"
		"  trust mac\n"
		"	Trust the given MAC address\n\n"
		"  untrust mac\n"
		"	Untrust the given MAC address\n\n"
		"  debuglevel [n]\n"
		"	Show the current debug level, or set it to n (0=silent, 1=Normal, 2=Info, 3=debug)\n\n"
		"  send_to_fas_custom \"string\"\n"
		"	Send a string to the FAS (action custom). Needs fas_secure_enabled 3\n\n"
		"  send_to_fas_deauthed \"string\"\n"
		"	Send a deauthentication notice to the FAS (action deauthed). Needs fas_secure_enabled 3\n\n"
		"  email_status\n"
		"	Show the state of email: block list, options, queue, cache and the last error\n\n"
		"  blacklist [mac [remove]]\n"
		"	List the blacklisted MAC addresses (learned, and from /etc/opennds/mac_blacklist),\n"
		"	check one, or remove a learned one (and its records in the mailbox)\n\n"
		"  blocklist [address [remove]]\n"
		"	List the learned blocked (bounced) email addresses, check an address against them\n"
		"	and the block lists, or remove a learned one (and its records in the mailbox)\n\n"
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

	if (strcmp(arg->cmd, "json") == 0) {
		fprintf(stderr, "Warning: 'json' is deprecated - use '%s clients' instead.\n", progname);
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
		} else if (strcmp(arg->cmd, "debuglevel") == 0) {
			char message[128];
			int rc;

			rc = debuglevel_format_reply(buffer, param, message, sizeof(message));

			if (rc < 0) {
				fprintf(stderr, "%s: Error: opennds sent an abnormal reply.\n", progname);
				ret = 2;
			} else {
				printf("%s", message);
				ret = rc;
			}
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

/* opennds enrol request: the router stops letting clients in until it is approved again, so ask first */
static int confirm_enrol_request(int argc, char **argv, int i)
{
	char answer[16];
	size_t len;

	if (argc > i + 2 && strcmp(argv[i + 2], "--yes") == 0) {
		return 0;
	}

	if (argc > i + 2) {
		fprintf(stderr, "Usage: opennds enrol request [--yes]\n");
		return 1;
	}

	if (!isatty(STDIN_FILENO)) {
		fprintf(stderr, "Not done: confirmation is needed. Run this on a terminal, or add --yes.\n");
		return 1;
	}

	printf("This drops the FAS key (if any) and sends a new join request to the FAS.\n");
	printf("Clients are not let in until the new request is approved on the FAS admin page.\n");
	printf("Send a new join request? [y/N] ");
	fflush(stdout);

	if (fgets(answer, sizeof(answer), stdin) == NULL) {
		printf("\nNot done.\n");
		return 1;
	}

	len = strlen(answer);

	while (len > 0 && (answer[len - 1] == '\n' || answer[len - 1] == '\r')) {
		answer[len - 1] = '\0';
		len--;
	}

	if (strcasecmp(answer, "y") == 0 || strcasecmp(answer, "yes") == 0) {
		return 0;
	}

	printf("Not done.\n");
	return 1;
}

int cli_main(const char *progname, int argc, char **argv)
{
	const struct argument *arg;
	const struct argument *fas_arg = NULL;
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

		if (codec_b64decode(argv[i + 1], (unsigned char *)str_b64, sizeof(str_b64), NULL) != 0) {
			fprintf(stderr, "%s: string is too long to decode\n", progname);
			return 1;
		}

		printf("%s", str_b64);
		return 0;
	}

	if (strcmp(argv[i], "b64encode") == 0) {
		if (argv[i + 1] == NULL) {
			return 1;
		}

		if (codec_b64encode((const unsigned char *)argv[i + 1], strlen(argv[i + 1]), str_b64, sizeof(str_b64)) != 0) {
			fprintf(stderr, "%s: string is too long to encode\n", progname);
			return 1;
		}

		printf("%s", str_b64);
		return 0;
	}

	if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "help") == 0) {
		cli_usage(progname);
		return 0;
	}

	// The FAS commands send their string base64 encoded, so any text gets through the socket
	if (strcmp(argv[i], "send_to_fas_custom") == 0 || strcmp(argv[i], "send_to_fas_deauthed") == 0) {
		if (argv[i + 1] == NULL || argv[i + 1][0] == '\0') {
			return 1;
		}

		if (strlen(argv[i + 1]) > FAS_TEXT_MAX) {
			fprintf(stderr, "%s: the string is longer than %d characters\n", progname, FAS_TEXT_MAX);
			return 1;
		}

		if (codec_b64encode((const unsigned char *)argv[i + 1], strlen(argv[i + 1]), str_b64, sizeof(str_b64)) != 0) {
			return 1;
		}

		if (strcmp(argv[i], "send_to_fas_custom") == 0) {
			fas_arg = find_argument("fas_custom");
		} else {
			fas_arg = find_argument("fas_deauthed");
		}
	}

	// opennds enrol status|request [--yes]
	if (strcmp(argv[i], "enrol") == 0) {
		if (argc > i + 1 && strcmp(argv[i + 1], "status") == 0 && argc == i + 2) {
			fas_arg = find_argument("enrol_status");
		} else if (argc > i + 1 && strcmp(argv[i + 1], "request") == 0) {
			if (confirm_enrol_request(argc, argv, i) != 0) {
				return 1;
			}

			fas_arg = find_argument("enrol_request");
		} else {
			fprintf(stderr, "Usage: %s enrol status|request [--yes]\n", progname);
			return 1;
		}

		str_b64[0] = '\0';
	}

	// opennds blacklist|blocklist [<mac|address> [remove]]
	if (strcmp(argv[i], "blacklist") == 0 || strcmp(argv[i], "blocklist") == 0) {
		int usage_bad = 0;

		if (argc > i + 3) {
			usage_bad = 1;
		} else if (argc == i + 3 && strcmp(argv[i + 2], "remove") != 0) {
			usage_bad = 1;
		} else if (argc >= i + 2 && strchr(argv[i + 1], ',') != NULL) {
			usage_bad = 1;
		}

		if (usage_bad) {
			if (strcmp(argv[i], "blacklist") == 0) {
				fprintf(stderr, "Usage: %s blacklist [<mac> [remove]]\n", progname);
			} else {
				fprintf(stderr, "Usage: %s blocklist [<address> [remove]]\n", progname);
			}

			return 1;
		}
	}

	// Check the command before reading the config
	if (fas_arg != NULL) {
		arg = fas_arg;
	} else {
		arg = find_argument(argv[i]);
	}

	if (arg == NULL) {
		fprintf(stderr, "Unknown command: %s\n", argv[i]);
		return 1;
	}

	// Get the tempfs mountpoint
	if (log_tmpfs_mountpoint("/proc/mounts", mountpoint, sizeof(mountpoint)) != 0) {
		printf("Unable to get mountpoint - Terminating");
		return 1;
	}

	//Create lock
	ret = cli_lock(progname, mountpoint, &lockfd);

	if (ret > 0) {
		return ret;
	}

	// Get the configured socket filename if there is one
	// Read as v11 read it (urlencoded), now through libuci instead of libopennds.sh
	if (cfg_legacy_option("ndsctlsocket", socket_file, sizeof(socket_file)) != 0 || socket_file[0] == '\0') {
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

	if (fas_arg != NULL) {
		ret = cli_do(progname, socket_path, arg, str_b64);
		cli_unlock(&lockfd);
		return ret;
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

	// "status table" asks for the short summary, sent as the new command "status table,short".
	// "status table full" asks for the full table, which the control socket still returns for "status table".
	if (strcmp(arg->cmd, "status") == 0) {
		if (strcmp(args, "table") == 0) {
			snprintf(args, sizeof(args), "%s", "table,short");
		} else if (strcmp(args, "table,full") == 0) {
			snprintf(args, sizeof(args), "%s", "table");
		}
	}

	ret = cli_do(progname, socket_path, arg, args);
	cli_unlock(&lockfd);
	return ret;
}
