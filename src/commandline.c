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
#include <net/if.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <syslog.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <time.h>

#include "common.h"
#include "debug.h"
#include "safe.h"
#include "conf.h"
#include "util.h"
#include "cli.h"
#include "emailjob.h"
#include "lib/crypto.h"
#include "lib/codec.h"
#include "lib/log.h"
#include "lib/cfg.h"
#include "lib/clientif.h"
#include "lib/faskey.h"
#include "lib/session.h"
#include "lib/fw.h"
#include "lib/fetch.h"
#include "lib/remotes.h"
#include "lib/imgcheck.h"
#include "lib/brand.h"
#include "lib/pages.h"
#include "lib/theme.h"
#include "lib/autorun.h"
#include "lib/spawn.h"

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

/* The largest config value the get_*_from_config commands print */
#define CONFIG_VALUE_MAX 65536

/* opennds get_option_from_config <option>
 * Prints the option urlencoded with no newline, as libopennds.sh get_option_from_config.
 * An unset option prints nothing. A missing option name is an error.
 */
static int command_get_option(int argc, char **argv)
{
	char *value;

	if (argc < 3 || argv[2][0] == '\0') {
		return 1;
	}

	value = safe_calloc(CONFIG_VALUE_MAX);

	if (cfg_legacy_option(argv[2], value, CONFIG_VALUE_MAX) != 0) {
		value[0] = '\0';
	}

	printf("%s", value);
	free(value);
	return 0;
}

/* opennds get_list_from_config <list> [newline]
 * Prints the list as libopennds.sh get_list_from_config: urlencoded values
 * separated by spaces, or with any third argument the values as they are,
 * one per line. No newline at the end.
 */
static int command_get_list(int argc, char **argv)
{
	char *value;
	int newlines = 0;

	if (argc < 3) {
		return 1;
	}

	if (argc > 3 && argv[3][0] != '\0') {
		newlines = 1;
	}

	value = safe_calloc(CONFIG_VALUE_MAX);

	if (cfg_legacy_list(argv[2], newlines, value, CONFIG_VALUE_MAX) != 0) {
		value[0] = '\0';
	}

	printf("%s", value);
	free(value);
	return 0;
}

/* opennds clientif <mac>
 * Prints the client's zone as the daemon sends it to FAS (clientif), with no
 * newline: "<gatewayinterface> [<node mac> <node interface>]". Replaces
 * get_client_interface.sh for scripts.
 */
static int command_clientif(int argc, char **argv)
{
	char gw_interface[IF_NAMESIZE];
	char clientif[STATUS_BUF];

	if (argc < 3 || argv[2][0] == '\0') {
		fprintf(stderr, "Usage: opennds clientif <mac>\n");
		return 1;
	}

	if (cfg_get_option("opennds", "opennds", "gatewayinterface", gw_interface, sizeof(gw_interface)) != 0
			|| gw_interface[0] == '\0') {
		snprintf(gw_interface, sizeof(gw_interface), "%s", DEFAULT_GATEWAYINTERFACE);
	}

	if (clientif_get(gw_interface, argv[2], clientif, sizeof(clientif)) != 0) {
		return 1;
	}

	printf("%s", clientif);
	return 0;
}

/* The log mountpoint and max_log_entries, as the daemon works them out */
static void log_settings(char *tmpfs, size_t tmpfs_size, char *mountpoint, size_t mountpoint_size, long long *max_entries)
{
	char configured[256];
	char value[32];

	log_tmpfs_mountpoint("/proc/mounts", tmpfs, tmpfs_size);

	if (cfg_get_option("opennds", "opennds", "log_mountpoint", configured, sizeof(configured)) != 0) {
		configured[0] = '\0';
	}

	if (log_mountpoint_resolve("/proc/mounts", tmpfs, configured, mountpoint, mountpoint_size) < 0) {
		snprintf(mountpoint, mountpoint_size, "%s", tmpfs);
	}

	*max_entries = LOG_DEFAULT_MAX_ENTRIES;

	if (cfg_get_option("opennds", "opennds", "max_log_entries", value, sizeof(value)) == 0 && value[0] != '\0') {
		*max_entries = atoll(value);
	}
}

/* One line to openNDS's own log, and for emerg, crit, err, warn and notice to syslog as well */
static void write_log_line(const char *tmpfs, const char *mountpoint, long long max_entries, const char *type, const char *text)
{
	char tag[32];
	char line[4096];
	int pid;
	int flags = 0;

	pid = log_daemon_pid_find("/proc", tmpfs);
	log_entrynum_prefix(tmpfs, text, line, sizeof(line));

	if (log_type_to_syslog(type)) {
		log_syslog_tag(pid, tag, sizeof(tag), &flags);
		openlog(tag, flags, LOG_DAEMON);
		syslog(log_type_priority(type), "%s", line);
		closelog();
	}

	if (pid <= 0) {
		pid = (int)getpid();
	}

	log_main_write(mountpoint, tmpfs, max_entries, 1, type, pid, line, time(NULL));
}

/* opennds write_to_syslog <message> [emerg|err|warn|notice|info|debug] (and the old name, syslog)
 * If the debuglevel allows it, err and notice go to the system log and openNDS's own log,
 * info and debug to openNDS's own log only. Prints "done".
 */
static int command_write_to_syslog(int argc, char **argv)
{
	char tmpfs[128];
	char mountpoint[256];
	long long max_entries;
	const char *type = "notice";
	int level;

	if (argc < 3 || argv[2][0] == '\0') {
		return 1;
	}

	if (argc > 3 && log_type_level(argv[3]) >= 0) {
		type = argv[3];
	}

	log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);
	level = log_type_level(type);

	if (log_get_debuglevel(tmpfs) < level) {
		printf("%s", "done");
		return 0;
	}

	write_log_line(tmpfs, mountpoint, max_entries, type, argv[2]);
	printf("%s", "done");
	return 0;
}

/* Print the log from offset on. Returns the new offset. */
static long print_from(FILE *fp, long offset)
{
	char buf[4096];
	size_t n;

	if (fseek(fp, offset, SEEK_SET) != 0) {
		return offset;
	}

	while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
		fwrite(buf, 1, n, stdout);
		offset += (long)n;
	}

	clearerr(fp);
	fflush(stdout);
	return offset;
}

/* The last line printed so far, so a follow can find its place after the log is cut */
static void last_line_of(const char *path, char *out, size_t out_size)
{
	FILE *fp;
	char line[2048];

	out[0] = '\0';
	fp = fopen(path, "r");

	if (fp == NULL) {
		return;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		snprintf(out, out_size, "%s", line);
	}

	fclose(fp);
}

/* After the log was cut in place: the offset just after the line last printed, or 0 if it has gone */
static long offset_after(FILE *fp, const char *last)
{
	char line[2048];
	long offset = 0;
	long found = 0;

	if (fseek(fp, 0, SEEK_SET) != 0) {
		return 0;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		offset = ftell(fp);

		if (strcmp(line, last) == 0) {
			found = offset;
		}
	}

	clearerr(fp);
	return found;
}

/* Print a log, <log mountpoint>/opennds/<name>; with -f, keep printing new lines until stopped */
static int read_log_file(int argc, char **argv, int email)
{
	char tmpfs[128];
	char mountpoint[256];
	char path[512];
	char last[2048];
	long long max_entries;
	long offset;
	struct stat st;
	FILE *fp;
	int follow = 0;

	if (argc > 2 && (strcmp(argv[2], "-f") == 0 || strcmp(argv[2], "-F") == 0)) {
		follow = 1;
	}

	log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);

	if ((email ? log_email_path(mountpoint, path, sizeof(path)) : log_main_path(mountpoint, path, sizeof(path))) != 0) {
		return 1;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		if (!follow) {
			fprintf(stderr, "There is no log file at %s yet\n", path);
			return 1;
		}

		// Wait for the daemon to make it
		while (fp == NULL) {
			sleep(1);
			fp = fopen(path, "r");
		}
	}

	offset = print_from(fp, 0);

	if (!follow) {
		fclose(fp);
		return 0;
	}

	last_line_of(path, last, sizeof(last));

	while (1) {
		sleep(1);

		if (stat(path, &st) != 0) {
			continue;
		}

		if ((long)st.st_size < offset) {
			// The log was cut in place: carry on after the last line printed
			offset = offset_after(fp, last);
		}

		if ((long)st.st_size > offset) {
			offset = print_from(fp, offset);
			last_line_of(path, last, sizeof(last));
		}
	}

	return 0;
}

/* opennds read_log [-f]: print openNDS's own log; with -f, keep printing new lines until stopped */
static int command_read_log(int argc, char **argv)
{
	return read_log_file(argc, argv, 0);
}

/* opennds read_email_log [-f]: the same for the email log, <log mountpoint>/opennds/email_log.log */
static int command_read_email_log(int argc, char **argv)
{
	return read_log_file(argc, argv, 1);
}

/* opennds write_log <text> [logname] [date_inhibit], as libopennds.sh write_log.
 * Prints "done". A log that cannot be written is reported to the system log.
 */
static int command_write_log(int argc, char **argv)
{
	struct log_place place;
	char tmpfs[128];
	char log_mountpoint[256];
	long long max_entries;
	const char *logname = NULL;
	const char *problem = NULL;
	int date_inhibit = 0;
	int pid;
	int rc;

	if (argc < 3 || argv[2][0] == '\0') {
		return 1;
	}

	if (argc > 3) {
		logname = argv[3];
	}

	if (argc > 4 && argv[4][0] != '\0') {
		date_inhibit = 1;
	}

	log_settings(tmpfs, sizeof(tmpfs), log_mountpoint, sizeof(log_mountpoint), &max_entries);

	place.mounts = "/proc/mounts";
	place.tmpfs = tmpfs;
	place.log_mountpoint = log_mountpoint;
	place.max_entries = max_entries;

	rc = log_write(&place, logname, argv[2], date_inhibit, time(NULL));

	if (rc == LOG_WRITE_NOT_MOUNTED) {
		problem = "Log location is NOT a mountpoint - logs would fill storage space - logging disabled";
	} else if (rc == LOG_WRITE_TOO_BIG) {
		problem = "Log file too big, please archive contents and reduce max_log_entries";
	} else if (rc != LOG_WRITE_DONE) {
		problem = "Unable to write to the log";
	}

	if (problem != NULL) {
		char tag[32];
		int flags = LOG_PERROR;

		pid = log_daemon_pid_find("/proc", tmpfs);
		log_syslog_tag(pid, tag, sizeof(tag), &flags);
		openlog(tag, flags, LOG_DAEMON);
		syslog(LOG_ERR, "%s", problem);
		closelog();
	}

	if (rc < 0) {
		return 1;
	}

	printf("%s", "done");
	return 0;
}

/* opennds check_heartbeat, as libopennds.sh check_heartbeat */
static int command_check_heartbeat(void)
{
	char tmpfs[128];
	long long age;
	int rc;

	rc = check_heartbeat();
	log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs));
	age = session_heartbeat_age(tmpfs, time(NULL));

	if (age < 0) {
		printf("No heartbeat found\n");
	} else {
		printf("Time since last heartbeat is %lld second(s)\n", age);
	}

	return rc;
}

/* opennds fw_cleanup: remove the openNDS firewall rules after the daemon has
 * stopped (init.d and package removal). Removes the users_to_router rule from
 * fw4, the openNDS table, and any tables left by openNDS v11. fw4 itself is not
 * touched otherwise.
 */
static int command_fw_cleanup(void)
{
	int rc = 0;

	if (fw_u2r_remove() < 0) {
		// fw4 is not running, so there is no users_to_router rule
		printf("fw4 is not running\n");
	}

	if (fw_table_destroy() != 0) {
		fprintf(stderr, "Unable to delete the openNDS nftables table\n");
		rc = 1;
	}

	if (fw_v11_tables_destroy() != 0) {
		fprintf(stderr, "Unable to delete the openNDS v11 nftables tables\n");
		rc = 1;
	}

	return rc;
}

/* Ask before rotating the faskey: --yes, or y on a terminal.
 * Returns 0 to go ahead.
 */
static int confirm_rotate(int argc, char **argv)
{
	char answer[16];
	size_t len;

	if (argc > 3 && strcmp(argv[3], "--yes") == 0) {
		return 0;
	}

	if (argc > 3) {
		fprintf(stderr, "Usage: opennds faskey rotate [--yes]\n");
		return 1;
	}

	if (!isatty(STDIN_FILENO)) {
		fprintf(stderr, "Not rotated: confirmation is needed. Run this on a terminal, or add --yes.\n");
		return 1;
	}

	printf("This replaces the FAS key with a new one.\n");
	printf("Any FAS using the old key stops working until it is given the new key.\n");
	printf("Rotate the faskey? [y/N] ");
	fflush(stdout);

	if (fgets(answer, sizeof(answer), stdin) == NULL) {
		printf("\nNot rotated.\n");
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

	printf("Not rotated.\n");
	return 1;
}

/* opennds faskey show|export <file>|rotate
 * The key is only ever written to stdout (show, once) or to a new mode 0600 file (export).
 */
static int command_faskey(int argc, char **argv)
{
	char key[FASKEY_MAX_LEN + 1];
	char newkey[FASKEY_HEX_SIZE];
	const char *sub = "";
	int rc;

	if (argc > 2) {
		sub = argv[2];
	}

	if (strcmp(sub, "rotate") == 0) {
		if (confirm_rotate(argc, argv) != 0) {
			return 1;
		}

		if (faskey_generate(newkey) != 0) {
			fprintf(stderr, "Unable to generate a faskey\n");
			return 1;
		}

		rc = cfg_commit_option("opennds", "opennds", "faskey", newkey);
		crypto_wipe(newkey, sizeof(newkey));

		if (rc != 0) {
			fprintf(stderr, "Unable to store the faskey in the opennds config\n");
			return 1;
		}

		if (faskey_clear_shown(FASKEY_SHOWN_MARKER) != 0) {
			fprintf(stderr, "Warning: unable to remove %s: %s\n", FASKEY_SHOWN_MARKER, strerror(errno));
		}

		printf("A new faskey is stored in the opennds config.\n");
		printf("Restart opennds to use it, then give the new key to your FAS (opennds faskey show or export).\n");
		return 0;
	}

	if (strcmp(sub, "show") != 0 && strcmp(sub, "export") != 0) {
		fprintf(stderr, "Usage: opennds faskey show|export <file>|rotate [--yes]\n");
		return 1;
	}

	rc = cfg_get_option("opennds", "opennds", "faskey", key, sizeof(key));

	if (rc != 0) {
		fprintf(stderr, "No faskey is set. Start opennds to generate one, or run: opennds faskey rotate\n");
		return 1;
	}

	if (strcmp(sub, "show") == 0) {
		rc = faskey_mark_shown(FASKEY_SHOWN_MARKER);

		if (rc == 1) {
			fprintf(stderr, "The faskey has already been shown once.\n");
			fprintf(stderr, "Use: opennds faskey export <file>, or opennds faskey rotate for a new key.\n");
		} else if (rc < 0) {
			fprintf(stderr, "Unable to create %s: %s\n", FASKEY_SHOWN_MARKER, strerror(errno));
		} else {
			printf("%s\n", key);
		}

		crypto_wipe(key, sizeof(key));

		if (rc != 0) {
			return 1;
		}

		return 0;
	}

	if (strcmp(sub, "export") == 0) {
		if (argc < 4) {
			fprintf(stderr, "Usage: opennds faskey export <file>\n");
			crypto_wipe(key, sizeof(key));
			return 1;
		}

		rc = faskey_export(argv[3], key);
		crypto_wipe(key, sizeof(key));

		if (rc != 0) {
			fprintf(stderr, "Unable to export the faskey to %s: %s\n", argv[3], strerror(errno));
			return 1;
		}

		printf("faskey exported to %s (mode 0600)\n", argv[3]);
		return 0;
	}

	crypto_wipe(key, sizeof(key));
	return 1;
}

/* Copy a local file for opennds download (file:///path), through <path>.part */
static int copy_local(const char *source, const char *path, char *err, size_t err_size)
{
	char part[530];
	char buf[4096];
	FILE *in;
	FILE *out;
	size_t n;
	size_t total = 0;
	int rc = 0;

	snprintf(part, sizeof(part), "%s.part", path);
	in = fopen(source, "r");

	if (in == NULL) {
		snprintf(err, err_size, "cannot read %.500s", source);
		return -1;
	}

	out = fopen(part, "w");

	if (out == NULL) {
		fclose(in);
		snprintf(err, err_size, "cannot write %s", part);
		return -1;
	}

	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		total += n;

		if (total > REMOTES_MAX_BYTES) {
			snprintf(err, err_size, "the file is too big");
			rc = -1;
			break;
		}

		if (fwrite(buf, 1, n, out) != n) {
			snprintf(err, err_size, "cannot write %s", part);
			rc = -1;
			break;
		}
	}

	fclose(in);

	if (fclose(out) != 0 && rc == 0) {
		snprintf(err, err_size, "cannot write %s", part);
		rc = -1;
	}

	if (rc == 0 && rename(part, path) != 0) {
		snprintf(err, err_size, "cannot rename %s", part);
		rc = -1;
	}

	if (rc != 0) {
		unlink(part);
	}

	return rc;
}

/* Download the entries of one list into dir. Returns the number that failed. */
static int download_list(const char *list, const char *dir, int refresh,
	const char *tmpfs, const char *mountpoint, long long max_entries)
{
	char entries[8192];
	char *entry;
	char *next;
	char file[128];
	char url[1024];
	char path[512];
	char err[600];
	char msg[2400];
	struct stat st;
	int failed = 0;
	int rc;

	if (cfg_get_list("opennds", "opennds", list, "\n", entries, sizeof(entries)) != 0) {
		return 0;
	}

	for (entry = entries; entry != NULL && *entry != '\0'; entry = next) {
		next = strchr(entry, '\n');

		if (next != NULL) {
			*next = '\0';
			next++;
		}

		if (remotes_parse(entry, file, sizeof(file), url, sizeof(url)) != 0) {
			snprintf(msg, sizeof(msg), "%s entry [%.300s] is not name_ext=address, so it is skipped", list, entry);
			write_log_line(tmpfs, mountpoint, max_entries, "err", msg);
			failed++;
			continue;
		}

		snprintf(path, sizeof(path), "%s/%s", dir, file);

		// Only what is missing, unless this is a refresh
		if (refresh == 0 && stat(path, &st) == 0) {
			continue;
		}

		if (remotes_scheme(url) == REMOTES_HTTP) {
			rc = fetch_to_file(url, "openNDS(download;NDS:" VERSION ";)", path, REMOTES_MAX_BYTES, REMOTES_TIMEOUT_MS, err, sizeof(err));
		} else if (remotes_scheme(url) == REMOTES_LOCAL) {
			rc = copy_local(url + 7, path, err, sizeof(err));
		} else {
			snprintf(err, sizeof(err), "unsupported address (use http, https or file)");
			rc = -1;
		}

		if (rc == 0) {
			snprintf(msg, sizeof(msg), "Downloaded [%s] to [%s]", url, path);
			write_log_line(tmpfs, mountpoint, max_entries, "info", msg);
		} else {
			snprintf(msg, sizeof(msg), "Cannot download [%s] for [%s]: %s", url, file, err);
			write_log_line(tmpfs, mountpoint, max_entries, "err", msg);
			failed++;
		}
	}

	return failed;
}

/* The pages reach the downloaded images at http://<gateway>/ndsremote/<file> */
static void link_remote_dir(const char *webroot, const char *remote_dir)
{
	char link_path[512];

	snprintf(link_path, sizeof(link_path), "%s/ndsremote", webroot);

	if (access(link_path, F_OK) != 0) {
		if (symlink(remote_dir, link_path) != 0) {
			fprintf(stderr, "Cannot link %s to %s\n", link_path, remote_dir);
		}
	}
}

/*
 * Download one brand picture into the cache as <name>.<ext>, if it is an http(s)
 * address. It goes to <name>.download first and is used only if it passes the
 * picture checks and fits in the cache. Otherwise the last good copy is kept.
 * Returns 1 if it failed, 0 if not.
 */
static int download_brand_picture(const char *option, const char *name, const char *cache_dir, int refresh,
	const char *tmpfs, const char *mountpoint, long long max_entries)
{
	struct imgcheck_result result;
	struct stat st;
	char url[1024];
	char file[64];
	char download[512];
	char path[512];
	char url_path[512];
	char url_part[520];
	char err[600];
	char msg[2400];
	FILE *f;

	if (cfg_get_option("opennds", "opennds", option, url, sizeof(url)) != 0 || !pages_link_ok(url)) {
		return 0;
	}

	if (refresh == 0 && brand_cached(cache_dir, name, url, file, sizeof(file))) {
		return 0;
	}

	snprintf(download, sizeof(download), "%s/%s.download", cache_dir, name);

	// A certificate that fails the check, or any other failure, fails the download, and err says which
	if (fetch_to_file(url, "openNDS(download;NDS:" VERSION ";)", download, IMGCHECK_MAX_BYTES, REMOTES_TIMEOUT_MS, err, sizeof(err)) != 0) {
		snprintf(msg, sizeof(msg), "%s: cannot download [%s]: %s", option, url, err);
		write_log_line(tmpfs, mountpoint, max_entries, "err", msg);
		return 1;
	}

	if (imgcheck_file(download, &result) != 0) {
		unlink(download);
		snprintf(msg, sizeof(msg), "%s: [%s] is not used: %s", option, url, result.reason);
		write_log_line(tmpfs, mountpoint, max_entries, "err", msg);
		return 1;
	}

	if (stat(download, &st) != 0 || brand_cache_bytes(cache_dir, name) + (long long)st.st_size > IMGCHECK_CACHE_MAX_BYTES) {
		unlink(download);
		snprintf(msg, sizeof(msg), "%s: [%s] is not used: the brand pictures would use more than %d bytes", option, url, IMGCHECK_CACHE_MAX_BYTES);
		write_log_line(tmpfs, mountpoint, max_entries, "err", msg);
		return 1;
	}

	brand_cache_remove(cache_dir, name);
	snprintf(path, sizeof(path), "%s/%s.%s", cache_dir, name, imgcheck_extension(result.format));

	if (rename(download, path) != 0) {
		unlink(download);
		snprintf(msg, sizeof(msg), "%s: cannot rename %s", option, download);
		write_log_line(tmpfs, mountpoint, max_entries, "err", msg);
		return 1;
	}

	// The address it came from, so a changed option is downloaded again
	snprintf(url_path, sizeof(url_path), "%s/%s.url", cache_dir, name);
	snprintf(url_part, sizeof(url_part), "%s.part", url_path);
	f = fopen(url_part, "w");

	if (f == NULL) {
		unlink(path);
		return 1;
	}

	fprintf(f, "%s\n", url);

	if (fclose(f) != 0 || rename(url_part, url_path) != 0) {
		unlink(url_part);
		unlink(path);
		return 1;
	}

	snprintf(msg, sizeof(msg), "%s: downloaded [%s] to [%s] (%lux%lu)", option, url, path, result.width, result.height);
	write_log_line(tmpfs, mountpoint, max_entries, "notice", msg);
	return 0;
}

/* opennds download_brand [refresh]
 * With prefetch_resources 1, download the brand pictures given as http(s) addresses
 * (brand_logo, brand_banner, brand_background_image) into <tmpfs>/ndsremote/brand.
 * refresh 0 (the default) gets only what is missing or has a new address, 1 gets them all again.
 */
static int command_download_brand(int argc, char **argv)
{
	char tmpfs[128];
	char mountpoint[256];
	char webroot[256];
	char remote_dir[256];
	char cache_dir[300];
	char value[16];
	long long max_entries;
	int refresh = 0;
	int failed;

	if (argc > 2) {
		refresh = atoi(argv[2]);
	}

	if (cfg_get_option("opennds", "opennds", "prefetch_resources", value, sizeof(value)) != 0 || strcmp(value, "1") != 0) {
		printf("%s", "done");
		return 0;
	}

	log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);

	if (cfg_get_option("opennds", "opennds", "webroot", webroot, sizeof(webroot)) != 0 || webroot[0] == '\0') {
		snprintf(webroot, sizeof(webroot), "%s", DEFAULT_WEBROOT);
	}

	snprintf(remote_dir, sizeof(remote_dir), "%s/ndsremote", tmpfs);
	snprintf(cache_dir, sizeof(cache_dir), "%s/%s", tmpfs, BRAND_CACHE_DIR);
	mkdir(remote_dir, 0755);
	mkdir(cache_dir, 0755);
	link_remote_dir(webroot, remote_dir);

	if (fetch_init() != 0) {
		fprintf(stderr, "Cannot set up the downloads\n");
		return 1;
	}

	failed = download_brand_picture("brand_logo", "logo", cache_dir, refresh, tmpfs, mountpoint, max_entries);
	failed += download_brand_picture("brand_banner", "banner", cache_dir, refresh, tmpfs, mountpoint, max_entries);
	failed += download_brand_picture("brand_background_image", "background", cache_dir, refresh, tmpfs, mountpoint, max_entries);

	printf("%s", "done");

	if (failed > 0) {
		return 1;
	}

	return 0;
}

/* opennds download [refresh]
 * Download fas_custom_images_list into <tmpfs>/ndsremote (linked from <webroot>/ndsremote)
 * and fas_custom_files_list into <tmpfs>/ndsdata. refresh 0 (the default) gets only what is
 * missing, 1 gets everything again, 3 does nothing (as libopennds.sh did).
 */
static int command_download(int argc, char **argv)
{
	char tmpfs[128];
	char mountpoint[256];
	char webroot[256];
	char remote_dir[256];
	char data_dir[256];
	long long max_entries;
	int refresh = 0;
	int failed;

	if (argc > 2) {
		refresh = atoi(argv[2]);
	}

	if (refresh == 3) {
		printf("%s", "done");
		return 0;
	}

	log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);

	if (cfg_get_option("opennds", "opennds", "webroot", webroot, sizeof(webroot)) != 0 || webroot[0] == '\0') {
		snprintf(webroot, sizeof(webroot), "%s", DEFAULT_WEBROOT);
	}

	snprintf(remote_dir, sizeof(remote_dir), "%s/ndsremote", tmpfs);
	snprintf(data_dir, sizeof(data_dir), "%s/ndsdata", tmpfs);
	mkdir(remote_dir, 0755);
	mkdir(data_dir, 0755);
	link_remote_dir(webroot, remote_dir);

	if (fetch_init() != 0) {
		fprintf(stderr, "Cannot set up the downloads\n");
		return 1;
	}

	failed = download_list("fas_custom_images_list", remote_dir, refresh, tmpfs, mountpoint, max_entries);
	failed += download_list("fas_custom_files_list", data_dir, refresh, tmpfs, mountpoint, max_entries);

	printf("%s", "done");

	if (failed > 0) {
		return 1;
	}

	return 0;
}


/* The email helper writes to openNDS's log as write_to_syslog does, if the debuglevel allows it */
static void email_log(const char *type, const char *text)
{
	static char tmpfs[128];
	static char mountpoint[256];
	static long long max_entries;
	static int level = -1;

	if (level < 0) {
		log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);
		level = log_get_debuglevel(tmpfs);
	}

	if (level < log_type_level(type)) {
		return;
	}

	write_log_line(tmpfs, mountpoint, max_entries, type, text);
}

/* A line for the email log, <log mountpoint>/opennds/email_log.log. It is written at every debuglevel. */
static void email_event(const char *text)
{
	char tmpfs[128];
	char mountpoint[256];
	long long max_entries;

	log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);
	log_email_write(mountpoint, tmpfs, max_entries, text, time(NULL));
}

/* Is the mail conversation to be logged (debuglevel 3)? */
static int email_trace_on(void)
{
	char tmpfs[128];
	char mountpoint[256];
	long long max_entries;

	log_settings(tmpfs, sizeof(tmpfs), mountpoint, sizeof(mountpoint), &max_entries);
	return log_get_debuglevel(tmpfs) >= log_type_level("debug");
}

/* opennds email_job <job file>: started by the daemon, one job at a time */
static int command_email_job(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "Usage: opennds email_job <job file> (started by openNDS)\n");
		return 1;
	}

	emailjob_set_event_log(email_event);
	return emailjob_run(argv[2], email_log, email_trace_on());
}

/* opennds email_test <address>: send a test message now and print each step */
static int command_email_test(int argc, char **argv)
{
	char venue[128];

	if (argc != 3) {
		fprintf(stderr, "Usage: opennds email_test <address>\n");
		return 1;
	}

	if (cfg_get_option("opennds", "opennds", "gatewayname", venue, sizeof(venue)) != 0 || venue[0] == '\0') {
		snprintf(venue, sizeof(venue), "%s", "openNDS");
	}

	emailjob_set_event_log(email_event);
	return emailjob_test(argv[2], venue, email_log, email_trace_on());
}

/* Is pid a running openNDS daemon (opennds -f or opennds -b), not this CLI? */
static int is_opennds_daemon_pid(pid_t pid)
{
	char path[64];
	char comm[32];
	char cmdline[256];
	FILE *fp;
	size_t n;
	size_t i;
	int has_opennds = 0;
	int has_flag = 0;
	int rc;

	if (pid <= 1 || pid == getpid()) {
		return 0;
	}

	rc = snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);

	if (rc < 0 || (size_t)rc >= sizeof(path)) {
		return 0;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		return 0;
	}

	if (fgets(comm, sizeof(comm), fp) == NULL) {
		fclose(fp);
		return 0;
	}

	fclose(fp);

	n = strlen(comm);

	while (n > 0 && (comm[n - 1] == '\n' || comm[n - 1] == '\r')) {
		comm[n - 1] = '\0';
		n--;
	}

	if (strcmp(comm, "opennds") != 0) {
		return 0;
	}

	rc = snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);

	if (rc < 0 || (size_t)rc >= sizeof(path)) {
		return 0;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		return 0;
	}

	n = fread(cmdline, 1, sizeof(cmdline) - 1, fp);
	fclose(fp);

	if (n == 0) {
		return 0;
	}

	cmdline[n] = '\0';
	i = 0;

	while (i < n) {
		const char *arg = cmdline + i;
		const char *base;

		base = strrchr(arg, '/');

		if (base == NULL) {
			base = arg;
		} else {
			base++;
		}

		if (strcmp(base, "opennds") == 0) {
			has_opennds = 1;
		}

		if (strcmp(arg, "-f") == 0 || strcmp(arg, "-b") == 0) {
			has_flag = 1;
		}

		i += strlen(arg) + 1;
	}

	if (has_opennds && has_flag) {
		return 1;
	}

	return 0;
}

static int opennds_daemon_is_running(void)
{
	DIR *dir;
	struct dirent *ent;
	char *end;
	long pid;

	dir = opendir("/proc");

	if (dir == NULL) {
		return 0;
	}

	ent = readdir(dir);

	while (ent != NULL) {
		pid = strtol(ent->d_name, &end, 10);

		if (end != ent->d_name && *end == '\0') {

			if (is_opennds_daemon_pid((pid_t)pid)) {
				closedir(dir);
				return 1;
			}
		}

		ent = readdir(dir);
	}

	closedir(dir);
	return 0;
}

static int auto_run_value_is(unsigned int want)
{
	char value[16];
	unsigned int auto_run = 0;

	if (cfg_get_option("opennds", "opennds", "auto_run", value, sizeof(value)) == 0) {
		sscanf(value, "%u", &auto_run);
	}

	return auto_run == want;
}

static int auto_run_service_enabled(void)
{
	char value[16];
	unsigned int enabled = 1;

	if (cfg_get_option("opennds", "opennds", "enabled", value, sizeof(value)) == 0) {
		enabled = 0;
		sscanf(value, "%u", &enabled);
	}

	return enabled == 1;
}

static int auto_run_confirm(const char *warning)
{
	char reply[64];

	printf("\n%s\n", warning);
	printf("    Do you want to continue? [yes/no] \n\n");
	fflush(stdout);

	if (fgets(reply, sizeof(reply), stdin) == NULL) {
		printf("Not done.\n");
		return 1;
	}

	if (!auto_run_answer_is_yes(reply)) {
		printf("Not done.\n");
		return 1;
	}

	return 0;
}

static void auto_run_usage(void)
{
	puts("");
	puts("Usage:");
	puts("opennds auto_run test - run openNDS for this boot only, without changing the config");
	puts("opennds auto_run enable - set auto_run to 1 and start openNDS if it is not already running");
	puts("opennds auto_run disable - set auto_run to 0; if the portal is running it becomes dormant now");
	puts("");
}

static int auto_run_run_init(const char *action)
{
	char *argv[3];
	int rc;

	if (access("/etc/init.d/opennds", X_OK) != 0) {
		fprintf(stderr, "Unable to %s openNDS: /etc/init.d/opennds is not available\n", action);
		return -1;
	}

	argv[0] = "/etc/init.d/opennds";
	argv[1] = (char *)action;
	argv[2] = NULL;
	rc = spawn_run(argv, SPAWN_NO_TIMEOUT);

	if (rc != 0) {
		if (rc < 0) {
			fprintf(stderr, "Unable to %s openNDS: %s\n", action, spawn_strerror(rc));
		} else {
			fprintf(stderr, "Unable to %s openNDS: the init script exited with %d\n", action, rc);
		}

		return -1;
	}

	return 0;
}

static void auto_run_log(const char *message)
{
	openlog("opennds", LOG_PID, LOG_DAEMON);
	syslog(LOG_NOTICE, "%s", message);
	closelog();
}

/* opennds auto_run test|enable|disable */
static int command_auto_run(int argc, char **argv)
{
	const char *arg;
	int running;
	int portal_up;

	if (argc < 3 || argv[2][0] == '\0') {
		auto_run_usage();
		return 1;
	}

	arg = argv[2];

	if (argc > 3) {
		fprintf(stderr, "Invalid option.\n");
		auto_run_usage();
		return 1;
	}

	if (strcmp(arg, "test") == 0) {
		if (auto_run_value_is(1)) {
			auto_run_test_flag_remove();
			puts("auto_run is already enabled, no need to test");
			return 0;
		}

		if (auto_run_test_flag_present()) {
			puts("auto_run test mode is already running");
			return 1;
		}

		if (auto_run_confirm(
			"This will run openNDS for this boot only, as if auto_run were 1.\n"
			"\n"
			"It does not change /etc/config/opennds. A reboot or power cycle\n"
			"removes the test and openNDS is dormant again.\n"
		) != 0) {
			return 1;
		}

		if (!auto_run_service_enabled()) {
			fprintf(stderr, "Not done: option enabled is not 1, so openNDS will not run.\n");
			return 1;
		}

		if (auto_run_test_flag_create() != 0) {
			fprintf(stderr, "Unable to create the auto_run test flag.\n");
			return 1;
		}

		running = opennds_daemon_is_running();

		if (!running) {
			if (auto_run_run_init("start") != 0) {
				auto_run_test_flag_remove();
				return 1;
			}
		}

		auto_run_log("auto_run test mode is on; openNDS will start for this boot only");
		puts("auto_run test mode is on. openNDS will start for this boot if the gateway interface is ready.");
		puts("A reboot or power cycle returns to the dormant state.");
		return 0;
	}

	if (strcmp(arg, "enable") == 0) {
		if (auto_run_value_is(1)) {
			auto_run_test_flag_remove();
			puts("auto_run is already enabled");
			return 0;
		}

		if (auto_run_confirm(
			"This will set auto_run to 1 in /etc/config/opennds and start openNDS\n"
			"if it is not already running. openNDS will also start on every boot.\n"
		) != 0) {
			return 1;
		}

		if (!auto_run_service_enabled()) {
			fprintf(stderr, "Not done: option enabled is not 1, so openNDS will not run.\n");
			return 1;
		}

		if (cfg_commit_option("opennds", "opennds", "auto_run", "1") != 0) {
			fprintf(stderr, "Unable to set auto_run to 1.\n");
			return 1;
		}

		auto_run_test_flag_remove();
		running = opennds_daemon_is_running();
		portal_up = (check_heartbeat() == 0);

		if (!running) {
			if (auto_run_run_init("start") != 0) {
				return 1;
			}

			puts("auto_run is set to 1. openNDS has been started.");
		} else if (portal_up) {
			puts("auto_run is set to 1. openNDS is already running.");
		} else {
			puts("auto_run is set to 1. openNDS will start within about 15 seconds if the gateway interface is ready.");
		}

		return 0;
	}

	if (strcmp(arg, "disable") == 0) {
		if (auto_run_value_is(0) && !auto_run_test_flag_present()) {
			puts("auto_run is already disabled");
			return 0;
		}

		if (auto_run_confirm(
			"This will set auto_run to 0 in /etc/config/opennds.\n"
			"If the portal is running, it will become dormant now. A reboot also\n"
			"leaves openNDS dormant.\n"
		) != 0) {
			return 1;
		}

		if (cfg_commit_option("opennds", "opennds", "auto_run", "0") != 0) {
			fprintf(stderr, "Unable to set auto_run to 0.\n");
			return 1;
		}

		auto_run_test_flag_remove();
		running = opennds_daemon_is_running();
		portal_up = (check_heartbeat() == 0);

		if (running && portal_up) {
			if (auto_run_run_init("restart") != 0) {
				puts("auto_run is set to 0, but openNDS could not be restarted. It will become dormant on the next start or reboot.");
				return 1;
			}

			puts("auto_run is set to 0. openNDS is now dormant.");
		} else {
			puts("auto_run is set to 0. This takes effect on the next start or reboot.");
		}

		return 0;
	}

	puts("Invalid option.");
	auto_run_usage();
	return 1;
}

/* The fields file written by opennds theme_copy */
static const char THEME_FIELDS_STARTER[] =
	"# openNDS theme fields file (login_option_enabled 5)\n"
	"#\n"
	"# Settings: a line with = and no |\n"
	"#   login = continue      the first login page is splash.html, with the Accept button\n"
	"#   login = form          the first login page is login.html, with the fields below and the terms tick\n"
	"#   before_login = yes    show templates/before.html before the first login page (default no)\n"
	"# Without a login line, the first login page is the form if there are fields, otherwise continue.\n"
	"login = continue\n"
	"before_login = no\n"
	"\n"
	"# Fields, one per line, as the UCI list login_fields: name | type | required | label | max length\n"
	"#   type: text, email, tel, number or checkbox. required: required or optional.\n"
	"#   label: a language string key (for example login.email) or plain text. max length: 1 to 128 bytes.\n"
	"# At most 8 fields. They are shown where login.html has {{v:theme_fields_html}}.\n"
	"#username | text  | required | login.username | 64\n"
	"#email    | email | required | login.email    | 128\n"
	"#room     | text  | optional | Room number    | 16\n";

/* The language file written by opennds theme_copy */
static const char THEME_LANG_STARTER[] =
	"# Theme strings, key=value. This file is read after the built-in and operator English files,\n"
	"# so a key here changes that text for this theme only, and new keys (theme.*) can be added.\n"
	"# Add <code>.txt files (for example de.txt) for other languages.\n"
	"theme.before.lede=Information about %1, or an advert, can go here. Edit templates/before.html and lang/en.txt in the theme folder.\n";

/* The style sheet written by opennds theme_copy */
static const char THEME_CSS_STARTER[] =
	"/* Theme style sheet: loaded after the built-in splash.css, so a rule here wins.\n"
	"   Pictures, fonts and style sheets in this assets folder are served at\n"
	"   {{v:asset_prefix}}theme/<file>. Allowed: png jpg jpeg gif webp svg ico css woff2,\n"
	"   at most 512 KB each and 2 MB in total.\n"
	"\n"
	"   The colours of splash.css are CSS variables, for example:\n"
	"\n"
	":root {\n"
	"  --sea: #1b4f86;\n"
	"  --accent: #a3226f;\n"
	"}\n"
	"*/\n";

/* Write text to a new file. Returns 0 or -1. */
static int theme_write_file(const char *path, const char *text)
{
	FILE *fp;
	size_t len = strlen(text);

	fp = fopen(path, "wx");

	if (fp == NULL) {
		fprintf(stderr, "Cannot write %s: %s\n", path, strerror(errno));
		return -1;
	}

	if (fwrite(text, 1, len, fp) != len) {
		fprintf(stderr, "Cannot write %s\n", path);
		fclose(fp);
		return -1;
	}

	if (fclose(fp) != 0) {
		fprintf(stderr, "Cannot write %s\n", path);
		return -1;
	}

	return 0;
}

/* Copy a file to a new file. Returns 0 or -1. */
static int theme_copy_file(const char *from, const char *to)
{
	char *text;
	int rc;

	text = theme_read_file(from, THEME_TEMPLATE_MAX);

	if (text == NULL) {
		fprintf(stderr, "Cannot read %s\n", from);
		return -1;
	}

	rc = theme_write_file(to, text);
	free(text);
	return rc;
}

static int theme_mkdir(const char *path)
{
	if (mkdir(path, 0755) != 0 && errno != EEXIST) {
		fprintf(stderr, "Cannot make the folder %s: %s\n", path, strerror(errno));
		return -1;
	}

	return 0;
}

/**
 * opennds theme_copy <name>: start a login option 5 theme in /etc/opennds/themes/<name>
 *
 * A copy of the built-in templates, with a starter fields file, lang/en.txt and assets/theme.css.
 * An existing theme folder is never changed.
 */
static int command_theme_copy(int argc, char **argv)
{
	static const char *const pages[] = {"before", "splash", "login", "terms", "wait", "welcome", "status", "error", NULL};
	char pages_dir[256];
	char dir[THEME_PATH_MAX];
	char path[THEME_PATH_MAX + 64];
	char from[512];
	struct stat st;
	int i;

	if (argc != 3 || !theme_name_ok(argv[2])) {
		fprintf(stderr, "Usage: opennds theme_copy <name>\n");
		fprintf(stderr, "The name is lower case letters, digits, _ and - (at most %d), starting with a letter or digit\n", THEME_NAME_MAX);
		return 1;
	}

	snprintf(dir, sizeof(dir), "%s/%s", THEME_PARENT_DIR, argv[2]);

	if (lstat(dir, &st) == 0) {
		fprintf(stderr, "%s already exists, so nothing was changed\n", dir);
		return 1;
	}

	// The built-in pages: option pagesdir, or the shipped folder
	if (cfg_get_option("opennds", "opennds", "pagesdir", pages_dir, sizeof(pages_dir)) != 0 || pages_dir[0] == '\0') {
		snprintf(pages_dir, sizeof(pages_dir), "%s", PAGES_DIR_DEFAULT);
	}

	if (theme_mkdir("/etc/opennds") != 0 || theme_mkdir(THEME_PARENT_DIR) != 0) {
		return 1;
	}

	if (mkdir(dir, 0755) != 0) {
		fprintf(stderr, "Cannot make the folder %s: %s\n", dir, strerror(errno));
		return 1;
	}

	snprintf(path, sizeof(path), "%s/templates", dir);

	if (theme_mkdir(path) != 0) {
		return 1;
	}

	for (i = 0; pages[i] != NULL; i++) {
		snprintf(from, sizeof(from), "%s/templates/%s.html", pages_dir, pages[i]);

		if (access(from, R_OK) != 0) {
			snprintf(from, sizeof(from), "%s/templates/%s.html", PAGES_DIR_DEFAULT, pages[i]);
		}

		snprintf(path, sizeof(path), "%s/templates/%s.html", dir, pages[i]);

		if (theme_copy_file(from, path) != 0) {
			return 1;
		}
	}

	snprintf(path, sizeof(path), "%s/lang", dir);

	if (theme_mkdir(path) != 0) {
		return 1;
	}

	snprintf(path, sizeof(path), "%s/lang/en.txt", dir);

	if (theme_write_file(path, THEME_LANG_STARTER) != 0) {
		return 1;
	}

	snprintf(path, sizeof(path), "%s/assets", dir);

	if (theme_mkdir(path) != 0) {
		return 1;
	}

	snprintf(path, sizeof(path), "%s/assets/theme.css", dir);

	if (theme_write_file(path, THEME_CSS_STARTER) != 0) {
		return 1;
	}

	snprintf(path, sizeof(path), "%s/fields", dir);

	if (theme_write_file(path, THEME_FIELDS_STARTER) != 0) {
		return 1;
	}

	printf("Made the theme %s\n", dir);
	printf("To use it:\n");
	printf("  uci set opennds.@opennds[0].login_option_enabled='5'\n");
	printf("  uci set opennds.@opennds[0].theme_path='%s'\n", dir);
	printf("  uci commit opennds\n");
	printf("  service opennds restart\n");
	printf("Add %s to /etc/sysupgrade.conf to keep it over a firmware upgrade.\n", THEME_PARENT_DIR);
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

	if (strcmp(argv[1], "auto_run") == 0) {
		return command_auto_run(argc, argv);
	}

	if (strcmp(argv[1], "faskey") == 0) {
		return command_faskey(argc, argv);
	}

	if (strcmp(argv[1], "tmpfs") == 0) {
		return command_tmpfs();
	}

	if (strcmp(argv[1], "write_to_syslog") == 0 || strcmp(argv[1], "syslog") == 0) {
		return command_write_to_syslog(argc, argv);
	}

	if (strcmp(argv[1], "read_log") == 0) {
		return command_read_log(argc, argv);
	}

	if (strcmp(argv[1], "read_email_log") == 0) {
		return command_read_email_log(argc, argv);
	}

	if (strcmp(argv[1], "download") == 0) {
		return command_download(argc, argv);
	}

	if (strcmp(argv[1], "theme_copy") == 0) {
		return command_theme_copy(argc, argv);
	}

	if (strcmp(argv[1], "download_brand") == 0) {
		return command_download_brand(argc, argv);
	}

	if (strcmp(argv[1], "clientif") == 0) {
		return command_clientif(argc, argv);
	}

	if (strcmp(argv[1], "write_log") == 0) {
		return command_write_log(argc, argv);
	}

	if (strcmp(argv[1], "email_job") == 0) {
		return command_email_job(argc, argv);
	}

	if (strcmp(argv[1], "email_test") == 0) {
		return command_email_test(argc, argv);
	}

	if (strcmp(argv[1], "check_heartbeat") == 0) {
		return command_check_heartbeat();
	}

	if (strcmp(argv[1], "fw_cleanup") == 0) {
		return command_fw_cleanup();
	}

	if (strcmp(argv[1], "get_option_from_config") == 0) {
		return command_get_option(argc, argv);
	}

	if (strcmp(argv[1], "get_list_from_config") == 0) {
		return command_get_list(argc, argv);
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
