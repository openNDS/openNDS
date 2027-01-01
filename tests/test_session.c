/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_session.c
    @brief Host tests for src/lib/session.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include "lib/session.h"
#include "lib/spawn.h"
#include "test_common.h"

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

static int exists(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

/* Source a file with sh and print one variable */
static int sourced_value(const char *path, const char *name, char *out, size_t out_size)
{
	char script[512];
	char *argv[] = {"sh", "-c", script, NULL};
	size_t len = 0;
	int rc;

	snprintf(script, sizeof(script), ". '%s' && printf '%%s' \"$%s\"", path, name);
	rc = spawn_capture(argv, out, out_size, &len, 5000);
	return rc;
}

/* A one-shot web server for session_mhd_alive */
struct server {
	int fd;
	const char *reply;
};

static void *serve(void *arg)
{
	struct server *server = arg;
	char request[512];
	int client;

	client = accept(server->fd, NULL, NULL);

	if (client < 0) {
		return NULL;
	}

	if (recv(client, request, sizeof(request), 0) > 0 && server->reply != NULL) {
		send(client, server->reply, strlen(server->reply), MSG_NOSIGNAL);
	}

	close(client);
	return NULL;
}

static int listen_local(int *port)
{
	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	int fd;

	fd = socket(AF_INET, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 1) != 0) {
		return -1;
	}

	getsockname(fd, (struct sockaddr *)&addr, &len);
	*port = ntohs(addr.sin_port);
	return fd;
}

static int mhd_test(const char *reply)
{
	struct server server;
	pthread_t thread;
	char address[64];
	int port = 0;
	int alive;

	server.fd = listen_local(&port);
	server.reply = reply;

	if (server.fd < 0) {
		return -1;
	}

	pthread_create(&thread, NULL, serve, &server);
	snprintf(address, sizeof(address), "127.0.0.1:%d", port);
	alive = session_mhd_alive(address, 2000);
	pthread_join(thread, NULL);
	close(server.fd);
	return alive;
}

int main(void)
{
	char dir_template[] = "/tmp/opennds-test-session-XXXXXX";
	char *dir;
	char path[512];
	char log[512];
	char out[512];
	char *rm_argv[] = {"rm", "-r", NULL, NULL};
	struct session_quotas quotas;
	struct session_auth defaults;
	struct session_auth auth;
	struct session_auth popped;
	struct session_record records[3];
	struct session_record *read_back;
	unsigned long long left;
	long long end;
	int count;
	int i;

	dir = mkdtemp(dir_template);

	if (dir == NULL) {
		perror("mkdtemp");
		return 2;
	}

	// cid names
	check(session_cid_valid("abc_DEF+123") && !session_cid_valid("") && !session_cid_valid(NULL), "a cid is a non-empty name");
	check(!session_cid_valid("a/b") && !session_cid_valid(".") && !session_cid_valid(".."), "a cid is never a path");
	check(session_cid_set(dir, "../x", "a", "b") == -1 && session_cid_remove(dir, "..") == -1, "write and rmcid refuse a bad cid");

	// write: every value is data when the file is sourced
	check(session_cid_set(dir, "cid1", "clientmac", "aa:bb:cc:dd:ee:01") == 0, "write a value");
	check(session_cid_set(dir, "cid1", "originurl", "http://x/?a=1&b='2'") == 0, "write a value with quotes");
	check(session_cid_set(dir, "cid1", "evil", "$(touch /tmp/opennds-pwned)`id`\"'\\") == 0, "write a hostile value");
	check(session_cid_set(dir, "cid1", "two", "line1\nline2") == 0, "write a value with a newline");
	check(session_cid_set(dir, "cid1", "bad-name", "x") == -1 && session_cid_set(dir, "cid1", "1x", "x") == -1, "write refuses a name that is not a shell variable");
	snprintf(path, sizeof(path), "%s/ndscids/cid1", dir);
	check(sourced_value(path, "clientmac", out, sizeof(out)) == 0 && strcmp(out, "aa:bb:cc:dd:ee:01") == 0, "sourced: a plain value");
	check(sourced_value(path, "originurl", out, sizeof(out)) == 0 && strcmp(out, "http://x/?a=1&b='2'") == 0, "sourced: single quotes kept");
	check(sourced_value(path, "evil", out, sizeof(out)) == 0 && strcmp(out, "$(touch /tmp/opennds-pwned)`id`\"'\\") == 0, "sourced: $() and backticks are data");
	check(!exists("/tmp/opennds-pwned"), "sourced: nothing was run");
	check(sourced_value(path, "two", out, sizeof(out)) == 0 && strcmp(out, "line1\nline2") == 0, "sourced: a newline is kept");

	// parse
	check(session_cid_parse(dir, "cid1", "logo_message=openNDS:%20Perfect%20on%20OpenWrt!, banner_jpg=https://x/a.jpg?s=1&t=%27q%27, bad name=1, =2, nothing, ") == 0, "parse a custom list");
	check(sourced_value(path, "logo_message", out, sizeof(out)) == 0 && strcmp(out, "openNDS: Perfect on OpenWrt!") == 0, "parse: the value is decoded once");
	check(sourced_value(path, "banner_jpg", out, sizeof(out)) == 0 && strcmp(out, "https://x/a.jpg?s=1&t='q'") == 0, "parse: only the first = splits, quotes are data");
	check(session_cid_parse(dir, "cid1", "pct=100%25%2x%4, nul=a%00b") == 0, "parse odd percent sequences");
	check(sourced_value(path, "pct", out, sizeof(out)) == 0 && strcmp(out, "100%%2x%4") == 0, "parse: a bad % sequence is kept");
	check(sourced_value(path, "nul", out, sizeof(out)) == 0 && strcmp(out, "ab") == 0, "parse: a NUL byte is dropped");

	// rmcid
	check(session_cid_remove(dir, "cid1") == 0 && !exists(path), "rmcid removes the file");
	check(session_cid_remove(dir, "cid1") == 0, "rmcid of a missing file is fine");

	// heartbeat
	check(session_heartbeat_age(dir, 1000) == -1, "no heartbeat file");
	check(session_heartbeat_write(dir, 1000) == 0, "write the heartbeat");
	check(session_heartbeat_age(dir, 1015) == 15, "heartbeat age");
	snprintf(path, sizeof(path), "%s/ndscids/heartbeat", dir);
	write_text(path, "rubbish\n");
	check(session_heartbeat_age(dir, 1015) == 1015, "an unreadable heartbeat is old");
	check(session_heartbeat_remove(dir) == 0 && session_heartbeat_age(dir, 1015) == -1, "remove the heartbeat");
	check(session_heartbeat_remove(dir) == 0, "remove a missing heartbeat");

	// get_quotas_by_mac
	snprintf(log, sizeof(log), "%s/binauthlog.log", dir);
	write_text(log,
		"Sun, method=\"client_auth\", clientmac=\"aa:bb:cc:dd:ee:02\", sessiontimeout=0, upload_rate=0, download_rate=0, upload_quota=0, download_quota=0\n"
		"Sun, method=\"shutdown_deauth\", clientmac=\"aa:bb:cc:dd:ee:02\", sessiontimeout=10, upload_rate=20, download_rate=30, upload_quota=40, download_quota=50\n"
		"Sun, method=\"shutdown_deauth\", clientmac=\"aa:bb:cc:dd:ee:03\", sessiontimeout= 7 , upload_rate=x, download_rate=, upload_quota=4, download_quota=5\n"
		"Sun, method=\"timeout_deauth\", clientmac=\"aa:bb:cc:dd:ee:02\", sessiontimeout=99, upload_rate=99, download_rate=99, upload_quota=99, download_quota=99\n"
		"Sun, method=\"shutdown_deauth\", clientmac=\"aa:bb:cc:dd:ee:06\", sessiontimeout=1, upload_rate=2, download_rate=3, upload_quota=4, download_quota=5, idletimeout=12\n");
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:02", &quotas);
	check(quotas.sessiontimeout == 10 && quotas.upload_rate == 20 && quotas.download_rate == 30 && quotas.upload_quota == 40 && quotas.download_quota == 50, "quotas from the last shutdown_deauth line");
	check(quotas.idle_timeout == 0, "an older binauthlog line has no idle timeout, so it is 0");
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:03", &quotas);
	check(quotas.sessiontimeout == 7 && quotas.upload_rate == 0 && quotas.download_rate == 0 && quotas.upload_quota == 4, "a value that is not a number is 0");
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:09", &quotas);
	check(quotas.sessiontimeout == 0 && quotas.download_quota == 0 && quotas.idle_timeout == 0, "no line, no quotas");
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:06", &quotas);
	check(quotas.sessiontimeout == 1 && quotas.download_quota == 5 && quotas.idle_timeout == 12, "the idle timeout from a shutdown_deauth line");

	session_cid_set(dir, "cidq", "clientmac", "aa:bb:cc:dd:ee:02");
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:02", &quotas);
	check(quotas.sessiontimeout == 0 && quotas.upload_rate == 0, "a cid file without binauth_quotas gives zeros");
	snprintf(path, sizeof(path), "%s/ndscids/cidq", dir);
	{
		FILE *fp = fopen(path, "a");

		fputs("binauth_quotas=1\nsessiontimeout=60\nupload_rate=1\ndownload_rate=2\nupload_quota=3\ndownload_quota=4\n", fp);
		fclose(fp);
	}
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:02", &quotas);
	check(quotas.sessiontimeout == 60 && quotas.upload_rate == 1 && quotas.download_rate == 2 && quotas.upload_quota == 3 && quotas.download_quota == 4, "quotas from the cid file BinAuth wrote to");
	check(quotas.idle_timeout == 0, "a cid file written before the idle timeout existed has none");
	{
		FILE *fp = fopen(path, "a");

		fputs("idletimeout=45\n", fp);
		fclose(fp);
	}
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:02", &quotas);
	check(quotas.sessiontimeout == 60 && quotas.idle_timeout == 45, "the idle timeout from the cid file");
	snprintf(path, sizeof(path), "%s/ndscids/ndsinfo", dir);
	write_text(path, "clientmac='aa:bb:cc:dd:ee:05'\nbinauth_quotas=1\nsessiontimeout=1\nupload_rate=1\ndownload_rate=1\nupload_quota=1\ndownload_quota=1\n");
	session_quotas_by_mac(dir, log, "aa:bb:cc:dd:ee:05", &quotas);
	check(quotas.sessiontimeout == 0, "ndsinfo is not a cid file");

	// last binauthlog method
	check(session_last_method(log, "aa:bb:cc:dd:ee:02", out, sizeof(out)) == 0 && strcmp(out, "timeout_deauth") == 0, "the method of the last line for a mac");
	check(session_last_method(log, "aa:bb:cc:dd:ee:09", out, sizeof(out)) == 1 && out[0] == '\0', "no line for a mac");

	// preemptivemac entries
	memset(&defaults, 0, sizeof(defaults));
	defaults.upload_rate = 5;
	defaults.download_rate = 6;
	defaults.upload_quota = 7;
	defaults.download_quota = 8;
	check(session_preemptive_parse("mac=00:00:C0:01:D0:01;sessiontimeout=1200;uploadrate=200;downloadrate=0;uploadquota=0;downloadquota=0;custom=custom string", &defaults, &auth) == 0, "parse a preemptivemac entry");
	check(strcmp(auth.mac, "00:00:c0:01:d0:01") == 0 && auth.seconds == 72000, "mac in lower case, sessiontimeout in seconds");
	check(auth.upload_rate == 200 && auth.download_rate == 0 && auth.upload_quota == 0 && auth.download_quota == 0, "rates and quotas from the entry");
	check(strcmp(auth.custom, "Y3VzdG9tIHN0cmluZw==") == 0 && auth.restore == 0, "custom is base64 encoded");
	check(session_preemptive_parse("mac=\"00:00:c0:01:d0:02\";uploadrate=abc", &defaults, &auth) == 0, "parse a short entry");
	check(auth.seconds == 0 && auth.upload_rate == 5 && auth.download_rate == 6 && auth.upload_quota == 7 && auth.custom[0] == '\0', "missing or bad numbers come from the defaults");
	check(auth.idle_timeout == 0, "an entry without idletimeout uses the global idle timeout");
	check(session_preemptive_parse("mac=00:00:c0:01:d0:03;sessiontimeout=0;idletimeout=30", &defaults, &auth) == 0 && auth.idle_timeout == 30 && auth.seconds == 0, "idletimeout in a preemptivemac entry");
	check(session_preemptive_parse("mac=00:00:c0:01:d0:03;idletimeout=0", &defaults, &auth) == 0 && auth.idle_timeout == 0, "idletimeout 0 is the global one");
	check(session_preemptive_parse("mac=00:00:c0:01:d0:03;idletimeout=abc", &defaults, &auth) == 0 && auth.idle_timeout == 0, "an idletimeout that is not a number is the global one");
	check(session_preemptive_parse("mac=00:00:c0:01:d0:03;idletimeout=99999999999999", &defaults, &auth) == 0 && auth.idle_timeout == SESSION_IDLE_MAX_MINUTES, "a huge idletimeout is limited");
	defaults.idle_timeout = 7;
	check(session_preemptive_parse("mac=00:00:c0:01:d0:03", &defaults, &auth) == 0 && auth.idle_timeout == 7, "the idle timeout default is kept");
	defaults.idle_timeout = 0;
	check(session_preemptive_parse("sessiontimeout=5", &defaults, &auth) == -1 && session_preemptive_parse("mac=00:00:c0:01:d0", &defaults, &auth) == -1, "an entry needs a valid mac");

	// preemptive MAC addresses for the status list
	check(session_preemptive_macs(NULL, NULL, 0) == 0, "a missing preemptivemac list is empty");
	check(session_preemptive_macs("", NULL, 0) == 0, "an empty preemptivemac list is empty");
	check(session_preemptive_macs("sessiontimeout=5\nmac=00:00:C0:01:D0:0A\nmac=bad\nmac=00:00:C0:01:D0:0B;uploadrate=10\n", NULL, 0) == 2, "only entries with a valid mac are counted");

	{
		char macs[3][18];

		memset(macs, 0, sizeof(macs));
		check(session_preemptive_macs("mac=00:00:C0:01:D0:0A\nmac=00:00:C0:01:D0:0B\nmac=00:00:C0:01:D0:0C\n", macs, 2) == 3, "the count includes entries beyond max");
		check(strcmp(macs[0], "00:00:c0:01:d0:0a") == 0 && strcmp(macs[1], "00:00:c0:01:d0:0b") == 0 && macs[2][0] == '\0', "only max addresses are copied, in lower case");
	}

	// the queue
	session_queue_clear();
	check(session_queue_pop(&popped) == 0 && session_queue_length() == 0, "the queue starts empty");
	memset(&auth, 0, sizeof(auth));
	snprintf(auth.mac, sizeof(auth.mac), "aa:bb:cc:dd:ee:01");
	auth.seconds = 1;
	session_queue_push(&auth);
	snprintf(auth.mac, sizeof(auth.mac), "aa:bb:cc:dd:ee:02");
	session_queue_push(&auth);
	snprintf(auth.mac, sizeof(auth.mac), "AA:BB:CC:DD:EE:01");
	auth.seconds = 2;
	session_queue_push(&auth);
	check(session_queue_length() == 2, "one entry per mac");
	check(session_queue_pop(&popped) == 1 && popped.seconds == 2 && strcmp(popped.mac, "AA:BB:CC:DD:EE:01") == 0, "a newer entry replaces the old one in its place");
	check(session_queue_pop(&popped) == 1 && strcmp(popped.mac, "aa:bb:cc:dd:ee:02") == 0, "oldest first");
	snprintf(auth.mac, sizeof(auth.mac), "nonsense");
	check(session_queue_push(&auth) == -1, "the queue refuses a bad mac");

	for (i = 0; i < SESSION_QUEUE_MAX + 1; i++) {
		snprintf(auth.mac, sizeof(auth.mac), "02:00:00:00:%02x:%02x", (i >> 8) & 0xff, i & 0xff);

		if (session_queue_push(&auth) != 0) {
			break;
		}
	}

	check(i == SESSION_QUEUE_MAX && session_queue_length() == SESSION_QUEUE_MAX, "the queue has a limit");
	session_queue_clear();
	check(session_queue_length() == 0, "clear the queue");

	// quotas left
	check(session_quota_left(0, 999999, &left) == 0 && left == 0, "no quota stays no quota");
	check(session_quota_left(100, 40 * 1024 + 1023, &left) == 0 && left == 60, "quota left in kB");
	check(session_quota_left(100, 100 * 1024, &left) == 1, "a used up quota");

	// saved sessions
	memset(records, 0, sizeof(records));
	snprintf(records[0].mac, sizeof(records[0].mac), "aa:bb:cc:dd:ee:01");
	records[0].session_end = 5000;
	records[0].upload_rate = 100;
	records[0].download_rate = 200;
	records[0].upload_quota = 300;
	records[0].download_quota = 400;
	snprintf(records[0].custom, sizeof(records[0].custom), "Y3VzdG9t");
	records[0].idle_timeout = 25;
	snprintf(records[1].mac, sizeof(records[1].mac), "aa:bb:cc:dd:ee:02");
	snprintf(path, sizeof(path), "%s/sessions", dir);
	check(session_store_read(path, &read_back, &count) == 1, "no saved sessions yet");
	check(session_store_write(path, records, 2) == 0, "save sessions");
	{
		FILE *fp = fopen(path, "a");

		fputs("aa:bb:cc:dd:ee:03 1 2 3 4 5 bad'custom\nnot a line\naa:bb:cc:dd:ee:04 x 2 3 4 5 -\naa:bb:cc:dd:ee:05 1 2 3 4 5 - extra\n", fp);
		fclose(fp);
	}
	check(session_store_read(path, &read_back, &count) == 0 && count == 2, "read back, bad lines skipped");
	check(memcmp(&read_back[0], &records[0], sizeof(records[0])) == 0 && memcmp(&read_back[1], &records[1], sizeof(records[1])) == 0, "saved sessions read back the same");
	check(read_back[0].idle_timeout == 25 && read_back[1].idle_timeout == 0, "the idle timeout is saved and read back");
	free(read_back);

	// A store written before the idle timeout was added has seven fields, which are still read
	write_text(path, "# openNDS saved sessions 1: mac end uprate downrate upquota_left downquota_left custom\n"
		"aa:bb:cc:dd:ee:07 5000 1 2 3 4 Y3VzdG9t\naa:bb:cc:dd:ee:08 0 0 0 0 0 -\naa:bb:cc:dd:ee:09 1 2 3 4 5 - 6 7\naa:bb:cc:dd:ee:0a 1 2 3 4 5 - x\n");
	check(session_store_read(path, &read_back, &count) == 0 && count == 2, "a store from before the idle timeout is read; bad idle fields are skipped");
	check(read_back[0].idle_timeout == 0 && read_back[0].upload_rate == 1 && strcmp(read_back[0].custom, "Y3VzdG9t") == 0, "an older saved session has no idle timeout");
	free(read_back);

	check(session_record_to_auth(&records[0], 5000 - 59, &auth) == 1, "less than a minute left is not restored");
	check(session_record_to_auth(&records[0], 5000 - 600, &auth) == 0 && auth.seconds == 600 && auth.restore == 1, "the time left is restored to the second");
	check(auth.upload_rate == 100 && auth.download_rate == 200 && auth.upload_quota == 300 && auth.download_quota == 400 && strcmp(auth.custom, "Y3VzdG9t") == 0, "the client's own rates, quotas left and custom string");
	check(auth.idle_timeout == 25, "the client's own idle timeout is restored");
	check(session_record_to_auth(&records[1], 99999, &auth) == 0 && auth.seconds == 0, "a session without an end has no end");
	check(auth.idle_timeout == 0, "a session without an idle timeout uses the global one");

	// the idle timeout that applies
	check(session_idle_seconds(0, 0) == 0, "no idle timeout at all");
	check(session_idle_seconds(0, 120) == 7200, "the global idle timeout when the client has none");
	check(session_idle_seconds(30, 120) == 1800, "the client's idle timeout replaces the global one");
	check(session_idle_seconds(30, 0) == 1800, "a client idle timeout works when the global one is off");
	check(session_idle_seconds(-5, 10) == 600, "a negative client idle timeout is the global one");
	check(session_idle_clamp(-1) == 0 && session_idle_clamp(0) == 0 && session_idle_clamp(5) == 5, "idle clamp: small values");
	check(session_idle_clamp(1LL << 40) == SESSION_IDLE_MAX_MINUTES, "idle clamp: a huge value is limited so seconds cannot overflow");
	check(session_idle_seconds(SESSION_IDLE_MAX_MINUTES, 0) == SESSION_IDLE_MAX_MINUTES * 60, "the longest idle timeout fits in seconds");

	// pending saved sessions, retried until the client is active
	session_pending_clear();
	check(session_pending_count() == 0, "the pending list starts empty");
	check(session_pending_add(NULL) == -1, "a missing record is refused");
	check(session_pending_keep(&records[0], 5000 - 600, 0) == 1, "a valid unused session stays pending");
	check(session_pending_keep(&records[0], 5000 - 600, 1) == 0, "an already authenticated MAC is not restored again");
	check(session_pending_keep(&records[0], 5000 - 59, 0) == 0, "a session that expires while pending is discarded");
	check(session_pending_keep(&records[1], 99999, 0) == 1, "a session with no end time stays pending");
	check(session_pending_keep(&records[1], 99999, 1) == 0, "a session with no end time is dropped once authenticated");
	check(session_pending_keep(&records[0], 5000 - 300, 0) == 1, "an inactive session is still pending later");
	check(session_record_to_auth(&records[0], 5000 - 300, &auth) == 0 && auth.seconds == 300 && auth.restore == 1, "the remaining time is used when the client becomes active");

	{
		struct session_record live;
		struct session_record open_ended;
		struct session_record held[2];

		memset(&live, 0, sizeof(live));
		snprintf(live.mac, sizeof(live.mac), "aa:bb:cc:dd:ee:01");
		live.session_end = (long long)time(NULL) + 3600;
		live.upload_rate = 100;
		memset(&open_ended, 0, sizeof(open_ended));
		snprintf(open_ended.mac, sizeof(open_ended.mac), "aa:bb:cc:dd:ee:02");
		check(session_pending_add(&live) == 0 && session_pending_count() == 1, "a saved session is held pending");
		check(session_pending_add(&live) == 0 && session_pending_count() == 1, "a second add of the same mac replaces the first");
		memset(held, 0, sizeof(held));
		check(session_pending_add(&open_ended) == 0 && session_pending_count() == 2, "a second mac is also held");
		check(session_pending_copy(held, 1) == 2, "copy reports the full count");
		check(strcmp(held[0].mac, "aa:bb:cc:dd:ee:01") == 0 && held[1].mac[0] == '\0', "only max records are copied");
		session_pending_remove(live.mac);
		memset(held, 0, sizeof(held));
		check(session_pending_count() == 1 && session_pending_copy(held, 2) == 1 && strcmp(held[0].mac, "aa:bb:cc:dd:ee:02") == 0, "removing a restored session leaves the others");
		session_pending_remove(open_ended.mac);
		live.session_end = (long long)time(NULL) - 10;
		check(session_pending_add(&live) == -1, "an already ended session is not held");
		live.session_end = (long long)time(NULL) + 3600;
		check(session_pending_add(&live) == 0, "a valid session can be held again");
		session_pending_clear();
		check(session_pending_count() == 0, "clear the pending list");
	}

	// trusted only: only a UCI preemptivemac is honoured from the queue
	check(session_queue_allowed(0, 1, 0) == 1, "other modes: a restored session is allowed");
	check(session_queue_allowed(0, 0, 1) == 1, "other modes: a UCI preemptivemac is allowed");
	check(session_queue_allowed(1, 1, 0) == 0, "trusted only: a saved session is not restored");
	check(session_queue_allowed(1, 1, 1) == 0, "trusted only: a saved session is not restored even if the MAC is also in the UCI list");
	check(session_queue_allowed(1, 0, 1) == 1, "trusted only: a UCI preemptivemac is honoured");
	check(session_queue_allowed(1, 0, 0) == 0, "trusted only: a queue entry that is not a UCI preemptivemac is ignored");

	// v11 authlog
	check(session_authlog_parse("YWE6YmI6Y2M6ZGQ6ZWU6MDE=1764460800", out, sizeof(out), &end) == 0 && strcmp(out, "aa:bb:cc:dd:ee:01") == 0 && end == 1764460800, "a v11 authlog line");
	check(session_authlog_parse("YWE6YmI6Y2M6ZGQ6ZWU6MDE=0\n", out, sizeof(out), &end) == 0 && end == 0, "a v11 authlog line without an end");
	check(session_authlog_parse("bm90IGEgbWFj=1", out, sizeof(out), &end) == -1 && session_authlog_parse("YWE6YmI6Y2M6ZGQ6ZWU6MDE=x", out, sizeof(out), &end) == -1, "bad authlog lines");

	// mhdcheck
	check(mhd_test("HTTP/1.0 200 OK\r\n\r\n<br>OK<br>") == 1, "the web server answers OK");
	check(mhd_test("HTTP/1.0 511 Network Authentication Required\r\n\r\n") == 0, "another answer is not OK");
	check(mhd_test(NULL) == 0, "no answer is not OK");
	check(session_mhd_alive("127.0.0.1:1", 1000) == 0, "nothing listening");
	check(session_mhd_alive("nonsense", 1000) == 0 && session_mhd_alive("[::1", 1000) == 0, "a bad address");

	rm_argv[2] = dir;

	if (spawn_run(rm_argv, 10000) != 0) {
		printf("could not remove %s\n", dir);
	}

	return finish("session");
}
