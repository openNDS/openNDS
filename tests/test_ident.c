/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_ident.c
    @brief Tests for src/lib/ident.c: file hashes, restart needed, portal type and the status identity JSON
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <utime.h>
#include <sys/stat.h>

#include "lib/ident.h"
#include "test_common.h"

/* SHA-256 of the three bytes "abc" and of "abcd" */
#define SHA_ABC "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
#define SHA_ABCD "88d4266fd4e6338d13b845fcf289579d209c897823b9217da3e161936f031589"

static void write_file(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fputs(text, fp);
	fclose(fp);
}

/* Count the lines of text that start with indent and a quote, the way a gateway property does */
static int count_properties(const char *text)
{
	int count = 0;
	const char *p = text;

	while (p != NULL && *p != '\0') {
		if (strncmp(p, "    \"", 5) == 0) {
			count++;
		}

		p = strchr(p, '\n');

		if (p != NULL) {
			p++;
		}
	}

	return count;
}

/* The position of a property in the text, or -1 */
static long where(const char *text, const char *key)
{
	char needle[64];
	const char *p;

	snprintf(needle, sizeof(needle), "\"%s\":", key);
	p = strstr(text, needle);

	if (p == NULL) {
		return -1;
	}

	return (long)(p - text);
}

int main(void)
{
	char template[] = "/tmp/opennds-test-ident-XXXXXX";
	char self[300];
	char installed[300];
	char hash[CRYPTO_SHA256_HEX_SIZE];
	char hash2[CRYPTO_SHA256_HEX_SIZE];
	char text[4096];
	char command[400];
	struct ident_binary id;
	struct ident_report report;
	struct utimbuf times;
	struct stat st;
	FILE *fp;
	size_t got;
	const char *keys[] = {
		"version", "package_version", "build_commit", "pid", "crypto", "running_sha256", "installed_sha256",
		"restart_needed", "enabled", "auto_run", "portal_type", "login_option", "label_mac"
	};
	long last;
	size_t i;

	if (mkdtemp(template) == NULL) {
		perror("mkdtemp");
		return 2;
	}

	if (crypto_init() != 0) {
		printf("crypto_init failed\n");
		return 2;
	}

	snprintf(self, sizeof(self), "%s/self", template);
	snprintf(installed, sizeof(installed), "%s/installed", template);

	// File hashes
	write_file(self, "abc");
	check(ident_sha256_file(self, hash) == 0 && strcmp(hash, SHA_ABC) == 0, "SHA-256 of a file");
	check(ident_sha256_file("/nonexistent/opennds", hash) == -1 && hash[0] == '\0', "a missing file has no hash");
	write_file(installed, "");
	check(ident_sha256_file(installed, hash) == -1 && hash[0] == '\0', "an empty file has no hash");
	check(ident_sha256_file(template, hash) == -1, "a directory has no hash");

	// Running and installed binary
	write_file(installed, "abc");
	ident_binary_init(&id, self, installed);
	check(strcmp(id.running, SHA_ABC) == 0 && strcmp(id.installed, SHA_ABC) == 0, "both hashes at start");
	check(ident_restart_needed(id.running, id.installed) == 0, "same binary: no restart needed");

	// An upgrade: the installed file changes size
	write_file(installed, "abcd");
	ident_binary_refresh(&id, installed);
	check(strcmp(id.running, SHA_ABC) == 0 && strcmp(id.installed, SHA_ABCD) == 0, "the installed hash follows the file, the running one stays");
	check(ident_restart_needed(id.running, id.installed) == 1, "different binaries: restart needed");

	// Same size and a different time: hashed again. Same size and time: not hashed again.
	write_file(installed, "abcd");
	stat(installed, &st);
	strcpy(id.installed, "stale");
	id.installed_mtime = st.st_mtime;
	id.installed_size = st.st_size;
	ident_binary_refresh(&id, installed);
	check(strcmp(id.installed, "stale") == 0, "no new hash when the size and time are the same");

	times.actime = st.st_atime;
	times.modtime = st.st_mtime + 100;
	utime(installed, &times);
	ident_binary_refresh(&id, installed);
	check(strcmp(id.installed, SHA_ABCD) == 0, "a new hash when the time changed");

	// Installed file gone: unknown, and no restart
	unlink(installed);
	ident_binary_refresh(&id, installed);
	check(id.installed[0] == '\0' && ident_restart_needed(id.running, id.installed) == 0, "no installed file: unknown and no restart");

	// Running binary unknown
	ident_binary_init(&id, "/nonexistent/self", self);
	check(id.running[0] == '\0' && ident_restart_needed(id.running, id.installed) == 0, "unknown running hash: no restart");
	check(ident_restart_needed(NULL, SHA_ABC) == 0 && ident_restart_needed(SHA_ABC, NULL) == 0, "NULL hashes: no restart");

	check(ident_sha256_file("/proc/self/exe", hash2) == 0 && strlen(hash2) == 64, "the running test binary can be hashed");

	// Portal type
	check(strcmp(ident_portal_type(1, 1, 0, NULL, "192.168.1.1"), "local") == 0, "login_option_enabled 1 is local");
	check(strcmp(ident_portal_type(2, 2, 0, NULL, "192.168.1.1"), "local") == 0, "login_option_enabled 2 is local");
	check(strcmp(ident_portal_type(3, 3, 2080, "192.168.1.1", "192.168.1.1"), "local") == 0, "a ThemeSpec is local");
	check(strcmp(ident_portal_type(4, 4, 2050, "192.168.1.1", "192.168.1.1"), "local") == 0, "trusted only (4) is local");
	check(strcmp(ident_portal_type(4, 4, 80, "203.0.113.5", "192.168.1.1"), "local") == 0, "trusted only (4) with an outside fasport is still local");
	check(strcmp(ident_portal_type(0, 1, 0, NULL, "192.168.1.1"), "local") == 0, "click to continue is local");
	check(strcmp(ident_portal_type(1, 1, 443, "192.168.1.1", "192.168.1.1"), "local") == 0, "login_option overriding a FAS is local");
	check(strcmp(ident_portal_type(0, 0, 0, NULL, "192.168.1.1"), "local") == 0, "no FAS port and no login is local");
	check(strcmp(ident_portal_type(0, 0, 2080, "192.168.1.1", "192.168.1.1"), "local_fas") == 0, "a FAS on this gateway is local_fas");
	check(strcmp(ident_portal_type(0, 0, 80, "203.0.113.5", "192.168.1.1"), "external") == 0, "a FAS on another host is external");
	check(strcmp(ident_portal_type(0, 0, 80, NULL, "192.168.1.1"), "external") == 0, "a FAS with no address known is external");
	check(strcmp(ident_portal_type(0, 0, 80, "fd00::1", "fd00::1"), "local_fas") == 0, "an IPv6 FAS on this gateway is local_fas");

	// The status identity JSON: the values are an example, not a real device
	memset(&report, 0, sizeof(report));
	report.version = "12.0.0beta";
	report.package_version = "12.0.0~7283-r1";
	report.build_commit = "7283439";
	report.pid = 1234;
	report.crypto = "mbedtls";
	report.running_sha256 = SHA_ABC;
	report.installed_sha256 = SHA_ABCD;
	report.restart_needed = 1;
	report.enabled = 1;
	report.auto_run = 0;
	report.portal_type = "local";
	report.login_option = 1;
	report.label_mac = "00:11:22:33:44:55";

	snprintf(command, sizeof(command), "%s/json", template);
	fp = fopen(command, "w+");

	if (fp == NULL) {
		return 2;
	}

	ident_write_json(fp, "    ", &report);
	rewind(fp);
	got = fread(text, 1, sizeof(text) - 1, fp);
	text[got] = '\0';
	fclose(fp);

	printf("--- example gateway identity (example values, not a real device) ---\n  \"gateway\":{\n%s    ...\n  }\n---\n", text);

	check(count_properties(text) == 13, "thirteen properties are written");

	last = -1;

	for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		long at = where(text, keys[i]);

		check(at > last, keys[i]);
		last = at;
	}

	check(strstr(text, "\"pid\":\"1234\",") != NULL, "pid is a quoted string");
	check(strstr(text, "\"restart_needed\":\"1\",") != NULL, "restart_needed is a quoted \"1\"");
	check(strstr(text, "\"enabled\":\"1\",") != NULL && strstr(text, "\"auto_run\":\"0\",") != NULL, "enabled and auto_run are quoted strings");
	check(strstr(text, "\"login_option\":\"1\",") != NULL, "login_option is a quoted decimal string");
	check(strstr(text, "ip_range") == NULL, "ip_range is not written");
	check(strstr(text, "true") == NULL && strstr(text, "null") == NULL, "no bool and no null");

	// Unknown values are empty strings, not null
	memset(&report, 0, sizeof(report));
	fp = fopen(command, "w+");
	ident_write_json(fp, "    ", &report);
	rewind(fp);
	got = fread(text, 1, sizeof(text) - 1, fp);
	text[got] = '\0';
	fclose(fp);
	check(strstr(text, "\"running_sha256\":\"\",") != NULL && strstr(text, "\"label_mac\":\"\",") != NULL, "unknown values are empty strings");
	check(strstr(text, "\"login_option\":\"0\",") != NULL, "an unset login_option is a quoted 0");
	check(strstr(text, "null") == NULL && strstr(text, "\"restart_needed\":\"0\",") != NULL, "no null, and restart_needed 0");

	snprintf(command, sizeof(command), "rm -rf '%s'", template);

	if (system(command) != 0) {
		return 2;
	}

	return finish("ident");
}
