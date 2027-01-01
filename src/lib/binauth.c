/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file binauth.c
    @brief The built-in BinAuth: the binauthlog and authlog logs, the reauth interval and the custom hook
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/binauth.h"
#include "lib/codec.h"
#include "lib/session.h"
#include "lib/spawn.h"

extern char **environ;

/* The hook's answer: exitlevel and the six numbers, one per line, then the log line */
#define HOOK_OUT_SIZE (BINAUTH_INFO_SIZE + 256)

/* The most variables given to the hook, besides the inherited environment */
#define HOOK_VARS 32

/* The shell program that runs the custom hook.
 * Its data comes only from the environment and the positional arguments,
 * never from this text, so nothing in it can be run as shell code.
 * It gives the hook the two functions binauth_log.sh gave it, reads the
 * client data file as binauth_log.sh did, then prints the answer. What
 * the hook itself prints is thrown away, so it cannot spoil the answer.
 */
static const char hook_program[] =
	"write_to_syslog() {\n"
	"	/usr/bin/opennds write_to_syslog \"$syslogmessage\" \"$debuglevel\" > /dev/null\n"
	"}\n"
	"write_log() {\n"
	"	/usr/bin/opennds write_log \"$loginfo\" \"$logname\" \"$date_inhibit\" > /dev/null\n"
	"}\n"
	"if [ -n \"$cidfile\" ] && [ -f \"$mountpoint/ndscids/$cidfile\" ]; then\n"
	"	. \"$mountpoint/ndscids/$cidfile\"\n"
	"fi\n"
	". \"$custombinauthpath\" > /dev/null\n"
	"printf '%s\\n' \"$exitlevel\" \"$sessiontimeout\" \"$upload_rate\" \"$download_rate\" \"$upload_quota\" \"$download_quota\" \"$idletimeout\"\n"
	"printf '%s\\n' \"$loginfo\"\n";

/* The quota names, in the order the hook prints them after exitlevel */
static const char *const quota_names[] = {
	"sessiontimeout",
	"upload_rate",
	"download_rate",
	"upload_quota",
	"download_quota",
	"idletimeout",
	NULL
};

/* Append formatted text to out. Text that does not fit is cut off. */
static void append(char *out, size_t out_size, const char *fmt, ...)
{
	size_t used = strlen(out);
	va_list ap;

	if (used + 1 >= out_size) {
		return;
	}

	va_start(ap, fmt);
	vsnprintf(out + used, out_size - used, fmt, ap);
	va_end(ap);
}

/* Is text a whole number, with an optional minus sign? Sets value if so. */
static int read_number(const char *text, long long *value)
{
	char *end;
	long long n;

	if (text == NULL || text[0] == '\0') {
		return 0;
	}

	errno = 0;
	n = strtoll(text, &end, 10);

	if (errno != 0 || *end != '\0') {
		return 0;
	}

	*value = n;
	return 1;
}

static long long *quota_field(struct binauth_result *result, int index)
{
	if (index == 0) {
		return &result->sessiontimeout;
	}

	if (index == 1) {
		return &result->upload_rate;
	}

	if (index == 2) {
		return &result->download_rate;
	}

	if (index == 3) {
		return &result->upload_quota;
	}

	if (index == 4) {
		return &result->download_quota;
	}

	return &result->idle_timeout;
}

/* A copy of text without newlines, as binauth_log.sh made with tr -d '\n' */
static void copy_without_newlines(const char *text, char *out, size_t out_size)
{
	size_t used = 0;

	while (*text != '\0' && used + 1 < out_size) {
		if (*text != '\n') {
			out[used] = *text;
			used++;
		}

		text++;
	}

	out[used] = '\0';
}

/* A malloc'd copy of text without newlines, or NULL if out of memory */
static char *without_newlines(const char *text)
{
	char *copy;
	size_t len = strlen(text);

	copy = malloc(len + 1);

	if (copy != NULL) {
		copy_without_newlines(text, copy, len + 1);
	}

	return copy;
}

/* The three words of a clientif string, as binauth_log.sh split them with awk.
 * node is the second word without its colons.
 */
static void split_clientif(const char *clientif, char words[3][128], char node[128])
{
	const char *p = clientif;
	size_t used;
	int count = 0;
	int i;

	memset(words, 0, 3 * 128);

	while (p != NULL && *p != '\0' && count < 3) {
		while (*p == ' ') {
			p++;
		}

		used = 0;

		while (*p != '\0' && *p != ' ') {
			if (used + 1 < 128) {
				words[count][used] = *p;
				used++;
			}

			p++;
		}

		if (used > 0) {
			count++;
		}
	}

	used = 0;

	for (i = 0; words[1][i] != '\0'; i++) {
		if (words[1][i] != ':' && used + 1 < 128) {
			node[used] = words[1][i];
			used++;
		}
	}

	node[used] = '\0';
}

int binauth_client_zone(const char *clientif, char *out, size_t out_size)
{
	char words[3][128];
	char node[128];
	int n;

	if (out_size == 0) {
		return -1;
	}

	split_clientif(clientif, words, node);

	if (words[0][0] == '\0') {
		out[0] = '\0';
		return 0;
	}

	if (node[0] != '\0') {
		n = snprintf(out, out_size, "MeshZone:%s LocalInterface:%s", node, words[2]);
	} else {
		n = snprintf(out, out_size, "LocalZone:%s", words[0]);
	}

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

/* Does line have method="<something>_deauth"? */
static int is_deauth_line(const char *line)
{
	const char *at = strstr(line, "method=\"");
	const char *start;
	const char *end;

	while (at != NULL) {
		start = at + 8;
		end = strchr(start, '"');

		if (end == NULL) {
			return 0;
		}

		if (end - start >= 7 && strncmp(end - 7, "_deauth", 7) == 0) {
			return 1;
		}

		at = strstr(end, "method=\"");
	}

	return 0;
}

/* The digits after the first "timestamp=" in line, or 0 */
static long long line_timestamp(const char *line)
{
	const char *at = strstr(line, "timestamp=");
	long long value = 0;

	if (at == NULL) {
		return 0;
	}

	at += 10;

	while (*at >= '0' && *at <= '9') {
		value = (value * 10) + (*at - '0');
		at++;
	}

	return value;
}

long long binauth_last_deauth(const char *binauthlog, const char *mac)
{
	FILE *fp;
	char *line = NULL;
	size_t size = 0;
	long long last = 0;

	if (mac == NULL || mac[0] == '\0') {
		return 0;
	}

	fp = fopen(binauthlog, "r");

	if (fp == NULL) {
		return 0;
	}

	while (getline(&line, &size, fp) >= 0) {
		if (strstr(line, mac) != NULL && is_deauth_line(line)) {
			last = line_timestamp(line);
		}
	}

	free(line);
	fclose(fp);
	return last;
}

/* The method's last word: "auth" for client_auth, "deauth" for idle_deauth.
 * auth_client keeps its whole name, as in binauth_log.sh.
 */
static const char *method_action(const char *method)
{
	const char *last;

	if (strcmp(method, "auth_client") == 0) {
		return method;
	}

	last = strrchr(method, '_');

	if (last == NULL) {
		return method;
	}

	return last + 1;
}

/* Is name one of the hook's own variables? */
static int is_hook_var(char *const vars[], int count, const char *entry)
{
	const char *eq = strchr(entry, '=');
	size_t len;
	int i;

	if (eq == NULL) {
		return 0;
	}

	len = (size_t)(eq - entry) + 1;

	for (i = 0; i < count; i++) {
		if (strncmp(vars[i], entry, len) == 0) {
			return 1;
		}
	}

	return 0;
}

static int add_var(char **vars, int *count, const char *name, const char *value)
{
	if (*count >= HOOK_VARS) {
		return -1;
	}

	if (asprintf(&vars[*count], "%s=%s", name, value ? value : "") < 0) {
		vars[*count] = NULL;
		return -1;
	}

	*count = *count + 1;
	return 0;
}

static int add_number(char **vars, int *count, const char *name, long long value)
{
	char text[32];

	snprintf(text, sizeof(text), "%lld", value);
	return add_var(vars, count, name, text);
}

/* Read the hook's answer into result. An answer that is not complete changes nothing. */
static void read_hook_answer(char *answer, struct binauth_result *result)
{
	char *lines[8];
	char *p = answer;
	char *end;
	long long value;
	int count = 0;
	int i;

	while (count < 7) {
		end = strchr(p, '\n');

		if (end == NULL) {
			return;
		}

		*end = '\0';
		lines[count] = p;
		count++;
		p = end + 1;
	}

	// The rest is the log line, which may itself have newlines
	end = strrchr(p, '\n');

	if (end == NULL) {
		return;
	}

	*end = '\0';
	lines[7] = p;

	// A refusal that is not a number still refuses, as "exit <text>" did
	if (read_number(lines[0], &value) && value == 0) {
		result->exitlevel = 0;
	} else {
		result->exitlevel = 1;
	}

	for (i = 0; quota_names[i] != NULL; i++) {
		if (!read_number(lines[i + 1], &value)) {
			value = 0;
		}

		*quota_field(result, i) = value;
	}

	copy_without_newlines(lines[7], result->loginfo, sizeof(result->loginfo));
}

/* Run the custom hook in its own shell, with binauth_log.sh's variables */
static void run_hook(const struct binauth_context *ctx, int argc, char *const argv[], const char *action,
	const char *cid, const char *clientif, struct binauth_result *result)
{
	char *vars[HOOK_VARS];
	char **envp;
	char **hook_argv;
	char *answer;
	char words[3][128];
	char logdir[512];
	char meshnode[128];
	char zone[512];
	const char *log_mountpoint;
	char *customdata = NULL;
	size_t len = 0;
	int count = 0;
	int env_count = 0;
	int i;
	int j;
	int rc;

	if (ctx->hook == NULL || ctx->hook[0] == '\0') {
		result->hook = BINAUTH_HOOK_NOT_RUN;
		return;
	}

	if (access(ctx->hook, F_OK) != 0) {
		result->hook = BINAUTH_HOOK_MISSING;
		return;
	}

	split_clientif(clientif, words, meshnode);

	if (binauth_client_zone(clientif, zone, sizeof(zone)) != 0) {
		zone[0] = '\0';
	}

	log_mountpoint = ctx->place->log_mountpoint;

	if (log_mountpoint == NULL || log_mountpoint[0] == '\0') {
		log_mountpoint = ctx->tmpfs;
	}

	if (log_logdir(ctx->tmpfs, log_mountpoint, logdir, sizeof(logdir)) != 0) {
		logdir[0] = '\0';
	}

	add_var(vars, &count, "action", action);
	add_var(vars, &count, "authlog", BINAUTH_AUTHLOG);
	add_var(vars, &count, "fulllog", BINAUTH_LOG);
	add_var(vars, &count, "cidfile", cid);
	add_var(vars, &count, "client_if_string", clientif);
	add_var(vars, &count, "client_if", words[0]);
	add_var(vars, &count, "client_meshnode", meshnode);
	add_var(vars, &count, "local_mesh_if", words[2]);
	add_var(vars, &count, "client_zone", zone);
	add_var(vars, &count, "clientmac", argv[1]);
	add_var(vars, &count, "client_mac", argv[1]);
	add_var(vars, &count, "custombinauthpath", ctx->hook);
	add_number(vars, &count, "exitlevel", result->exitlevel);

	for (i = 0; quota_names[i] != NULL; i++) {
		add_number(vars, &count, quota_names[i], *quota_field(result, i));
	}

	add_var(vars, &count, "log_mountpoint", log_mountpoint);
	add_var(vars, &count, "logdir", logdir);
	add_var(vars, &count, "mountpoint", ctx->tmpfs);
	add_var(vars, &count, "loginfo", result->loginfo);
	add_number(vars, &count, "ndspid", ctx->ndspid);

	if (strcmp(action, "auth_client") == 0) {
		add_var(vars, &count, "custom", argv[6]);
	} else {
		customdata = without_newlines(argv[7]);
		add_var(vars, &count, "custom", argv[7]);
		add_var(vars, &count, "customdata", customdata);
	}

	// The environment: the hook's variables, then the daemon's own, less any of the same name
	for (i = 0; environ != NULL && environ[i] != NULL; i++) {
		env_count++;
	}

	envp = calloc((size_t)(count + env_count + 1), sizeof(char *));
	hook_argv = calloc((size_t)(argc + 5), sizeof(char *));
	answer = malloc(HOOK_OUT_SIZE);

	if (envp == NULL || hook_argv == NULL || answer == NULL) {
		result->hook = BINAUTH_HOOK_FAILED;
		result->hook_status = SPAWN_ERR_START;
	} else {
		j = 0;

		for (i = 0; i < count; i++) {
			if (vars[i] != NULL) {
				envp[j] = vars[i];
				j++;
			}
		}

		for (i = 0; i < env_count; i++) {
			if (!is_hook_var(vars, count, environ[i])) {
				envp[j] = environ[i];
				j++;
			}
		}

		envp[j] = NULL;

		// "$1" and on are the BinAuth arguments, as they were for a sourced hook
		hook_argv[0] = (char *)ctx->hook_shell;
		hook_argv[1] = "-c";
		hook_argv[2] = (char *)hook_program;
		hook_argv[3] = "custombinauth";

		for (i = 0; i < argc; i++) {
			hook_argv[4 + i] = argv[i];
		}

		hook_argv[4 + argc] = NULL;

		rc = spawn_capture_env(hook_argv, envp, answer, HOOK_OUT_SIZE, &len, ctx->hook_timeout_ms);
		result->hook_status = rc;

		if (rc == 0) {
			// A hook that ends with "exit 0" gives no answer and changes nothing
			read_hook_answer(answer, result);
			result->hook = BINAUTH_HOOK_RAN;
		} else if (rc > 0) {
			// A sourced hook that ended with "exit 1" refused the client, so it still does
			result->exitlevel = 1;
			result->hook = BINAUTH_HOOK_RAN;
		} else if (rc == SPAWN_ERR_TIMEOUT) {
			// A hook that does not answer in time refuses the client
			result->exitlevel = 1;
			result->hook = BINAUTH_HOOK_FAILED;
		} else {
			result->hook = BINAUTH_HOOK_FAILED;
		}
	}

	free(customdata);
	free(answer);
	free(hook_argv);
	free(envp);

	for (i = 0; i < count; i++) {
		free(vars[i]);
	}
}

/* Replace the authlog line for mac with "<base64 mac without =>=<session end>" */
static void write_authlog(const struct binauth_context *ctx, const char *mac, const char *session_end)
{
	char b64[64];
	char line[128];
	size_t used = 0;
	size_t i;

	if (codec_b64encode((const unsigned char *)mac, strlen(mac), b64, sizeof(b64)) != 0) {
		return;
	}

	for (i = 0; b64[i] != '\0'; i++) {
		if (b64[i] != '=') {
			b64[used] = b64[i];
			used++;
		}
	}

	b64[used] = '\0';

	if (b64[0] == '\0') {
		return;
	}

	log_remove_key(ctx->place, BINAUTH_AUTHLOG, b64);
	snprintf(line, sizeof(line), "%s=%s", b64, session_end);
	log_write(ctx->place, BINAUTH_AUTHLOG, line, 1, ctx->now);
}

int binauth_run(const struct binauth_context *ctx, int argc, char *const argv[], struct binauth_result *result)
{
	char cid[256];
	char value[1024];
	char zone[512];
	char binauthlog[768];
	char logdir[512];
	char *customdata;
	const char *action;
	const char *clientif;
	long long number;
	long long last_deauth;
	int have_cid = 0;
	int have_quotas = 0;
	int auth_client;
	int i;

	memset(result, 0, sizeof(*result));
	result->exitlevel = 1;

	if (argc < 2 || argv[0] == NULL || argv[0][0] == '\0') {
		return -1;
	}

	auth_client = (strcmp(argv[0], "auth_client") == 0);

	if ((auth_client && argc != 7) || (!auth_client && argc != 8)) {
		return -1;
	}

	result->exitlevel = 0;
	action = method_action(argv[0]);
	clientif = ctx->clientif ? ctx->clientif : "";

	// The log line, as binauth_log.sh built it
	if (auth_client) {
		snprintf(result->loginfo, sizeof(result->loginfo), "method=%s, clientmac=%s, clientip=%s, useragent=%s, token=%s, custom=%s",
			argv[0], argv[1], argv[4], argv[3], argv[5], argv[6]);
	} else {
		customdata = without_newlines(argv[7]);
		snprintf(result->loginfo, sizeof(result->loginfo),
			"method=\"%s\", clientmac=\"%s\", timestamp=%lld, bytes_incoming=%s, bytes_outgoing=%s, session_start=%s, session_end=%s, token=%s, custom=\"%s\"",
			argv[0], argv[1], (long long)ctx->now, argv[2], argv[3], argv[4], argv[5], argv[6], customdata ? customdata : "");
		free(customdata);

		if (strcmp(action, "deauth") == 0) {
			result->deauth = 1;
			snprintf(result->deauth_info, sizeof(result->deauth_info), "%s", result->loginfo);
		}
	}

	// The client's data file, if it has one
	cid[0] = '\0';

	if (argv[1][0] != '\0' && session_cid_find(ctx->tmpfs, argv[1], cid, sizeof(cid)) == 0) {
		have_cid = 1;
	}

	if (have_cid) {
		session_cid_get(ctx->tmpfs, cid, "client_type", value, sizeof(value));
		append(result->loginfo, sizeof(result->loginfo), ", client_type=\"%s\"", value);
		session_cid_get(ctx->tmpfs, cid, "gatewayname", value, sizeof(value));
		append(result->loginfo, sizeof(result->loginfo), ", gatewayname=\"%s\"", value);
		session_cid_get(ctx->tmpfs, cid, "version", value, sizeof(value));
		append(result->loginfo, sizeof(result->loginfo), ", ndsversion=\"%s\"", value);
		session_cid_get(ctx->tmpfs, cid, "originurl", value, sizeof(value));
		append(result->loginfo, sizeof(result->loginfo), ", originurl=\"%s\"", value);

		if (session_cid_get(ctx->tmpfs, cid, "binauth_quotas", value, sizeof(value)) == 0 && value[0] != '\0') {
			have_quotas = 1;
		}

		// Numbers an earlier BinAuth call left in the file are the starting values, as sourcing it gave
		for (i = 0; quota_names[i] != NULL; i++) {
			if (session_cid_get(ctx->tmpfs, cid, quota_names[i], value, sizeof(value)) == 0 && read_number(value, &number)) {
				*quota_field(result, i) = number;
			}
		}
	}

	if (binauth_client_zone(clientif, zone, sizeof(zone)) != 0) {
		zone[0] = '\0';
	}

	append(result->loginfo, sizeof(result->loginfo), ", client_zone=\"%s\"", zone);

	if (log_logdir(ctx->place->tmpfs, ctx->place->log_mountpoint, logdir, sizeof(logdir)) != 0) {
		logdir[0] = '\0';
	}

	snprintf(binauthlog, sizeof(binauthlog), "%s%s", logdir, BINAUTH_LOG);

	// reauth_interval: a client deauthed less than reauth_interval seconds ago may not log in again yet
	if (ctx->reauth_interval > 0 && strcmp(action, "auth") == 0) {
		last_deauth = binauth_last_deauth(binauthlog, argv[1]);

		if (last_deauth > 0 && last_deauth + ctx->reauth_interval >= (long long)ctx->now) {
			result->exitlevel = 1;
			result->reauth_refused = 1;
		}
	}

	if (result->exitlevel == 0) {
		run_hook(ctx, argc, argv, action, cid, clientif, result);
	}

	append(result->loginfo, sizeof(result->loginfo),
		", sessiontimeout=%lld, upload_rate=%lld, download_rate=%lld, upload_quota=%lld, download_quota=%lld, idletimeout=%lld",
		result->sessiontimeout, result->upload_rate, result->download_rate, result->upload_quota, result->download_quota,
		result->idle_timeout);

	log_write(ctx->place, BINAUTH_LOG, result->loginfo, 0, ctx->now);

	// Only an allowed login goes into authlog. auth_client is followed by client_auth, which writes it.
	if (result->exitlevel == 0 && strcmp(action, "auth") == 0) {
		write_authlog(ctx, argv[1], argv[5]);
	}

	// The numbers go into the client data file once, for the daemon and for scripts
	if (have_cid && !have_quotas) {
		session_cid_set(ctx->tmpfs, cid, "binauth_quotas", "1");

		for (i = 0; quota_names[i] != NULL; i++) {
			snprintf(value, sizeof(value), "%lld", *quota_field(result, i));
			session_cid_set(ctx->tmpfs, cid, quota_names[i], value);
		}
	}

	return 0;
}
