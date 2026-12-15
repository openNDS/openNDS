/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_binauth.c
    @brief Host tests for src/lib/binauth.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/binauth.h"
#include "lib/session.h"
#include "lib/spawn.h"
#include "test_common.h"

static char dir[] = "/tmp/test_binauth.XXXXXX";
static char mounts[512];
static char logdir[512];
static char binauthlog[600];
static char authlog[600];

static void write_text(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fputs(text, fp);
	fclose(fp);
}

static void read_text(const char *path, char *out, size_t out_size)
{
	FILE *fp = fopen(path, "r");
	size_t n = 0;

	out[0] = '\0';

	if (fp == NULL) {
		return;
	}

	n = fread(out, 1, out_size - 1, fp);
	out[n] = '\0';
	fclose(fp);
}

static int exists(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0;
}

static int count_lines(const char *text)
{
	int lines = 0;

	while (*text != '\0') {
		if (*text == '\n') {
			lines++;
		}

		text++;
	}

	return lines;
}

/* The last line of a file, without its newline */
static void last_line(const char *path, char *out, size_t out_size)
{
	char text[16384];
	char *end;
	char *start;

	read_text(path, text, sizeof(text));
	end = text + strlen(text);

	if (end > text && end[-1] == '\n') {
		end--;
		*end = '\0';
	}

	start = strrchr(text, '\n');

	if (start == NULL) {
		start = text;
	} else {
		start++;
	}

	snprintf(out, out_size, "%s", start);
}

static void setup_context(struct binauth_context *ctx, struct log_place *place)
{
	place->mounts = mounts;
	place->tmpfs = dir;
	place->log_mountpoint = "";
	place->max_entries = 100;

	memset(ctx, 0, sizeof(*ctx));
	ctx->now = 1764460800;
	ctx->tmpfs = dir;
	ctx->place = place;
	ctx->clientif = "br-lan";
	ctx->reauth_interval = 0;
	ctx->hook = NULL;
	ctx->hook_shell = "/bin/sh";
	ctx->hook_timeout_ms = 5000;
	ctx->ndspid = 1234;
}

static void test_zone(void)
{
	char out[256];

	check(binauth_client_zone("br-lan", out, sizeof(out)) == 0 && strcmp(out, "LocalZone:br-lan") == 0, "zone of a local client");
	check(binauth_client_zone("br-lan 94:83:c4:a1:b2:c3 phy0-ap0", out, sizeof(out)) == 0
		&& strcmp(out, "MeshZone:9483c4a1b2c3 LocalInterface:phy0-ap0") == 0, "zone of a client on another node");
	check(binauth_client_zone("", out, sizeof(out)) == 0 && strcmp(out, "") == 0, "no zone without clientif");
	check(binauth_client_zone("br-lan", out, 5) == -1, "zone too long for out");
}

static void test_last_deauth(void)
{
	char path[600];

	snprintf(path, sizeof(path), "%s/deauthlog", dir);
	write_text(path,
		"Sun, method=\"client_auth\", clientmac=\"aa:bb:cc:dd:ee:01\", timestamp=100, bytes_incoming=0\n"
		"Sun, method=\"idle_deauth\", clientmac=\"aa:bb:cc:dd:ee:01\", timestamp=200, bytes_incoming=0\n"
		"Sun, method=\"timeout_deauth\", clientmac=\"aa:bb:cc:dd:ee:02\", timestamp=300, bytes_incoming=0\n"
		"Sun, method=\"client_auth\", clientmac=\"aa:bb:cc:dd:ee:01\", timestamp=400, bytes_incoming=0\n"
		"Sun, method=\"auth_client\", clientmac=\"aa:bb:cc:dd:ee:01\", custom=\"method=\\\"x_deauth\\\" timestamp=999\"\n");

	check(binauth_last_deauth(path, "aa:bb:cc:dd:ee:01") == 200, "last deauth of a client");
	check(binauth_last_deauth(path, "aa:bb:cc:dd:ee:02") == 300, "last deauth of another client");
	check(binauth_last_deauth(path, "aa:bb:cc:dd:ee:03") == 0, "never deauthed");
	check(binauth_last_deauth("/nonexistent/log", "aa:bb:cc:dd:ee:01") == 0, "no log");
}

static void test_cid_get(void)
{
	char value[256];
	char path[600];

	check(session_cid_set(dir, "getcid", "gatewayname", "it's \"here\" $(no)\nnext") == 0, "write a value with quotes");
	check(session_cid_get(dir, "getcid", "gatewayname", value, sizeof(value)) == 0
		&& strcmp(value, "it's \"here\" $(no)\nnext") == 0, "read it back as the shell would");
	check(session_cid_set(dir, "getcid", "gatewayname", "second") == 0, "write it again");
	check(session_cid_get(dir, "getcid", "gatewayname", value, sizeof(value)) == 0 && strcmp(value, "second") == 0, "the last one wins");
	check(session_cid_get(dir, "getcid", "missing", value, sizeof(value)) == 1 && value[0] == '\0', "a missing name");
	check(session_cid_get(dir, "nofile", "gatewayname", value, sizeof(value)) == 1, "a missing file");
	check(session_cid_get(dir, "getcid", "bad-name", value, sizeof(value)) == -1, "a bad name");

	snprintf(path, sizeof(path), "%s/ndscids/oldcid", dir);
	write_text(path, "clientip=\"192.168.1.5\"\nbinauth_quotas=1\nsessiontimeout=30\n");

	check(session_cid_get(dir, "oldcid", "clientip", value, sizeof(value)) == 0 && strcmp(value, "192.168.1.5") == 0, "a double-quoted value");
	check(session_cid_get(dir, "oldcid", "sessiontimeout", value, sizeof(value)) == 0 && strcmp(value, "30") == 0, "a bare value");
}

static void test_auth_client(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char line[4096];
	char *argv[] = {"auth_client", "aa:bb:cc:00:00:01", "http%3a%2f%2fexample.com", "Mozilla%2f5.0", "192.168.1.10", "tok1", "Y3VzdG9t", NULL};

	setup_context(&ctx, &place);
	check(binauth_run(&ctx, 7, argv, &result) == 0, "auth_client runs");
	check(result.exitlevel == 0, "auth_client is allowed");
	check(result.sessiontimeout == 0 && result.upload_rate == 0 && result.download_quota == 0, "auth_client gives no limits");
	check(strcmp(result.loginfo,
		"method=auth_client, clientmac=aa:bb:cc:00:00:01, clientip=192.168.1.10, useragent=Mozilla%2f5.0, token=tok1, custom=Y3VzdG9t"
		", client_zone=\"LocalZone:br-lan\""
		", sessiontimeout=0, upload_rate=0, download_rate=0, upload_quota=0, download_quota=0, idletimeout=0") == 0, "auth_client log line as binauth_log.sh wrote it, with the idle timeout last");
	last_line(binauthlog, line, sizeof(line));
	check(strstr(line, result.loginfo) != NULL && strncmp(line, "Sun Nov 30 ", 11) == 0, "auth_client written to binauthlog with the date");
	check(!exists(authlog), "auth_client does not write authlog");
	check(result.deauth == 0, "auth_client is not a deauth");
}

static void test_client_auth(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char text[16384];
	char value[64];
	char *argv[] = {"client_auth", "aa:bb:cc:00:00:02", "0", "0", "1764460000", "1764463600", "tok2", "Y3VzdG9t\n", NULL};

	setup_context(&ctx, &place);
	session_cid_set(dir, "cid2", "clientmac", "aa:bb:cc:00:00:02");
	session_cid_set(dir, "cid2", "client_type", "cpd_can");
	session_cid_set(dir, "cid2", "gatewayname", "My 'Gate'");
	session_cid_set(dir, "cid2", "version", "12.0.0");
	session_cid_set(dir, "cid2", "originurl", "http://example.com/");
	ctx.clientif = "br-lan 94:83:c4:a1:b2:c3 phy0-ap0";

	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "client_auth is allowed");
	check(strcmp(result.loginfo,
		"method=\"client_auth\", clientmac=\"aa:bb:cc:00:00:02\", timestamp=1764460800, bytes_incoming=0, bytes_outgoing=0"
		", session_start=1764460000, session_end=1764463600, token=tok2, custom=\"Y3VzdG9t\""
		", client_type=\"cpd_can\", gatewayname=\"My 'Gate'\", ndsversion=\"12.0.0\", originurl=\"http://example.com/\""
		", client_zone=\"MeshZone:9483c4a1b2c3 LocalInterface:phy0-ap0\""
		", sessiontimeout=0, upload_rate=0, download_rate=0, upload_quota=0, download_quota=0, idletimeout=0") == 0, "client_auth log line with client data and zone");

	read_text(authlog, text, sizeof(text));
	check(strcmp(text, "YWE6YmI6Y2M6MDA6MDA6MDI=1764463600\n") == 0, "authlog has the base64 mac and session end");

	check(session_cid_get(dir, "cid2", "binauth_quotas", value, sizeof(value)) == 0 && strcmp(value, "1") == 0, "the numbers go into the client data file");
	check(session_cid_get(dir, "cid2", "sessiontimeout", value, sizeof(value)) == 0 && strcmp(value, "0") == 0, "sessiontimeout in the client data file");

	argv[5] = "1764470000";
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "client_auth again");
	read_text(authlog, text, sizeof(text));
	check(strcmp(text, "YWE6YmI6Y2M6MDA6MDA6MDI=1764470000\n") == 0, "authlog keeps one line per client");
}

static void test_deauth(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char text[16384];
	char *argv[] = {"idle_deauth", "aa:bb:cc:00:00:02", "1000", "2000", "1764460000", "1764460800", "tok2", "Y3VzdG9t", NULL};

	setup_context(&ctx, &place);
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "idle_deauth runs");
	check(result.deauth == 1, "idle_deauth is a deauth");
	check(strcmp(result.deauth_info,
		"method=\"idle_deauth\", clientmac=\"aa:bb:cc:00:00:02\", timestamp=1764460800, bytes_incoming=1000, bytes_outgoing=2000"
		", session_start=1764460000, session_end=1764460800, token=tok2, custom=\"Y3VzdG9t\"") == 0, "the deauth line for the FAS");
	read_text(authlog, text, sizeof(text));
	check(strcmp(text, "YWE6YmI6Y2M6MDA6MDA6MDI=1764470000\n") == 0, "a deauth leaves authlog alone");
	check(binauth_last_deauth(binauthlog, "aa:bb:cc:00:00:02") == 1764460800, "the deauth is found in binauthlog");
}

static void test_reauth_interval(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char text[16384];
	char *argv[] = {"client_auth", "aa:bb:cc:00:00:02", "0", "0", "1764460810", "1764464400", "tok3", "Y3VzdG9t", NULL};

	setup_context(&ctx, &place);
	ctx.now = 1764460810;
	ctx.reauth_interval = 60;
	check(binauth_run(&ctx, 8, argv, &result) == 0, "client_auth within reauth_interval runs");
	check(result.exitlevel == 1 && result.reauth_refused == 1, "it is refused");
	read_text(authlog, text, sizeof(text));
	check(strcmp(text, "YWE6YmI6Y2M6MDA6MDA6MDI=1764470000\n") == 0, "a refused login is not written to authlog");

	{
		char *auth_argv[] = {"auth_client", "aa:bb:cc:00:00:02", "url", "ua", "192.168.1.11", "tok3", "Y3VzdG9t", NULL};

		check(binauth_run(&ctx, 7, auth_argv, &result) == 0 && result.exitlevel == 0, "auth_client is not checked against reauth_interval, as before");
	}

	ctx.now = 1764460861;
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "allowed once reauth_interval has passed");

	ctx.reauth_interval = 0;
	ctx.now = 1764460811;
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "reauth_interval 0 does not check");
}

static void test_hook(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char hook[600];
	char marker[600];
	char script[2048];
	char value[64];
	char *argv[] = {"client_auth", "aa:bb:cc:00:00:03", "0", "0", "1764460000", "1764463600", "tok4", NULL, NULL};
	char custom[1400];

	setup_context(&ctx, &place);
	snprintf(hook, sizeof(hook), "%s/custombinauth.sh", dir);
	snprintf(marker, sizeof(marker), "%s/marker", dir);
	ctx.hook = hook;

	session_cid_set(dir, "cid3", "clientmac", "aa:bb:cc:00:00:03");
	session_cid_set(dir, "cid3", "client_type", "cpd_can");
	session_cid_set(dir, "cid3", "input", "room 12");

	// A custom string that would run a command if it were ever treated as shell
	snprintf(custom, sizeof(custom), "$(touch %s)`touch %s`'\"", marker, marker);
	argv[7] = custom;

	snprintf(script, sizeof(script),
		"echo this output is thrown away\n"
		"if [ \"$action\" = auth ] && [ \"$2\" = aa:bb:cc:00:00:03 ] && [ \"$input\" = 'room 12' ] && [ \"$client_type\" = cpd_can ]; then\n"
		"	sessiontimeout=30\n"
		"	upload_rate=100\n"
		"	download_rate=200\n"
		"	upload_quota=3000\n"
		"	download_quota=4000\n"
		"	idletimeout=20\n"
		"fi\n"
		"loginfo=\"$loginfo, hook_saw=[$customdata]\"\n");
	write_text(hook, script);

	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "the hook allows");
	check(result.hook == BINAUTH_HOOK_RAN, "the hook ran");
	check(result.sessiontimeout == 30 && result.upload_rate == 100 && result.download_rate == 200
		&& result.upload_quota == 3000 && result.download_quota == 4000, "the hook sets the five numbers, using the client data and the arguments");
	check(strstr(result.loginfo, ", hook_saw=[$(touch ") != NULL, "the hook can add to the log line");
	check(result.idle_timeout == 20, "the hook sets the idle timeout");
	check(strstr(result.loginfo, "sessiontimeout=30, upload_rate=100, download_rate=200, upload_quota=3000, download_quota=4000, idletimeout=20") != NULL, "the log line has the hook's numbers");
	check(session_cid_get(dir, "cid3", "idletimeout", value, sizeof(value)) == 0 && strcmp(value, "20") == 0, "the idle timeout goes into the client data file");
	check(!exists(marker), "the custom string was never run as a command");
	check(session_cid_get(dir, "cid3", "download_quota", value, sizeof(value)) == 0 && strcmp(value, "4000") == 0, "the hook's numbers go into the client data file");

	// The next call starts from the numbers in the client data file
	write_text(hook, "upload_rate=$((upload_rate + 1))\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.upload_rate == 101 && result.sessiontimeout == 30, "the hook starts from the numbers in the client data file");

	write_text(hook, "idletimeout=$((idletimeout + 5))\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.idle_timeout == 25, "the hook starts from the idle timeout in the client data file");

	write_text(hook, "idletimeout=abc\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.idle_timeout == 0, "an idle timeout that is not a number is 0 (the global one)");

	write_text(hook, "loginfo=\"first\nsecond\"\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && strncmp(result.loginfo, "firstsecond, sessiontimeout=", 28) == 0, "a log line with a newline from the hook stays one line");

	write_text(hook, "exitlevel=1\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 1, "the hook can refuse");

	write_text(hook, "exitlevel=nonsense\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 1, "an exitlevel that is not a number refuses");

	write_text(hook, "sessiontimeout=abc\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0 && result.sessiontimeout == 0, "a number that is not a number is 0");

	write_text(hook, "exit 1\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.hook == BINAUTH_HOOK_RAN && result.exitlevel == 1, "a hook that ends with exit 1 refuses, as a sourced hook did");

	write_text(hook, "upload_rate=7\nexit 0\n");
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.hook == BINAUTH_HOOK_RAN && result.exitlevel == 0 && result.upload_rate == 100, "a hook that ends with exit 0 allows and changes nothing");

	write_text(hook, "sleep 3\n");
	ctx.hook_timeout_ms = 500;
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.hook == BINAUTH_HOOK_FAILED && result.hook_status == SPAWN_ERR_TIMEOUT && result.exitlevel == 1, "a hook that runs too long is stopped and refuses the client");
	ctx.hook_timeout_ms = 5000;

	unlink(hook);
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.hook == BINAUTH_HOOK_MISSING && result.exitlevel == 0, "a missing hook is reported");

	write_text(hook, "exitlevel=0\n");
	ctx.reauth_interval = 100000000;
	{
		char *deauth_argv[] = {"client_deauth", "aa:bb:cc:00:00:03", "0", "0", "1764460000", "1764460800", "tok4", "Y3VzdG9t", NULL};

		check(binauth_run(&ctx, 8, deauth_argv, &result) == 0, "deauth for the reauth test");
	}

	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 1 && result.hook == BINAUTH_HOOK_NOT_RUN, "the hook is not run once reauth_interval refuses");

	// With custombinauth_enable 0 the daemon gives BinAuth no hook, so the shell is never started
	ctx.reauth_interval = 0;
	ctx.hook = NULL;
	snprintf(script, sizeof(script), "touch %s\n", marker);
	write_text(hook, script);
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0 && result.hook == BINAUTH_HOOK_NOT_RUN, "with no hook (custombinauth_enable 0) the script is not run");
	check(!exists(marker), "the disabled script left no trace");
	check(strstr(result.loginfo, "sessiontimeout=") != NULL, "BinAuth still writes its log line with no hook");
}

static void test_bad_arguments(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char *short_argv[] = {"client_auth", "aa:bb:cc:00:00:04", NULL};
	char *auth_argv[] = {"auth_client", "aa:bb:cc:00:00:04", "a", "b", "c", "d", "e", "f", NULL};

	setup_context(&ctx, &place);
	check(binauth_run(&ctx, 2, short_argv, &result) == -1 && result.exitlevel == 1, "too few arguments are refused");
	check(binauth_run(&ctx, 8, auth_argv, &result) == -1 && result.exitlevel == 1, "auth_client with 8 arguments is refused");
}

static void test_not_mounted(void)
{
	struct binauth_context ctx;
	struct log_place place;
	struct binauth_result result;
	char *argv[] = {"client_auth", "aa:bb:cc:00:00:05", "0", "0", "1", "2", "tok", "Y3VzdG9t", NULL};
	char text[16384];
	char before[16384];

	setup_context(&ctx, &place);
	place.log_mountpoint = "/nonexistent";
	read_text(binauthlog, before, sizeof(before));
	check(binauth_run(&ctx, 8, argv, &result) == 0 && result.exitlevel == 0, "a log location that is not mounted still allows");
	read_text(binauthlog, text, sizeof(text));
	check(strcmp(text, before) == 0, "and writes nothing");
}

int main(void)
{
	char text[16384];

	if (mkdtemp(dir) == NULL) {
		perror("mkdtemp");
		return 2;
	}

	snprintf(mounts, sizeof(mounts), "%s/mounts", dir);
	snprintf(text, sizeof(text), "/dev/root / squashfs ro 0 0\ntmpfs %s tmpfs rw 0 0\n", dir);
	write_text(mounts, text);
	snprintf(logdir, sizeof(logdir), "%s/ndslog/", dir);
	snprintf(binauthlog, sizeof(binauthlog), "%s%s", logdir, BINAUTH_LOG);
	snprintf(authlog, sizeof(authlog), "%s%s", logdir, BINAUTH_AUTHLOG);

	test_zone();
	test_last_deauth();
	test_cid_get();
	test_auth_client();
	test_client_auth();
	test_deauth();
	test_reauth_interval();
	test_hook();
	test_bad_arguments();
	test_not_mounted();

	read_text(binauthlog, text, sizeof(text));
	check(count_lines(text) > 10, "binauthlog has a line for each call");

	if (failures == 0) {
		char *rm_argv[] = {"rm", "-rf", dir, NULL};

		if (spawn_run(rm_argv, 10000) != 0) {
			printf("could not remove %s\n", dir);
		}
	}

	return finish("binauth");
}
