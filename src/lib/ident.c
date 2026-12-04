/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ident.c
    @brief Which openNDS is running, which is installed, and how clients are served
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

#include "lib/ident.h"
#include "json_fmt.h"

/* The largest file hashed. The daemon is well under this. */
#define IDENT_FILE_MAX (64 * 1024 * 1024)

int ident_sha256_file(const char *path, char out[CRYPTO_SHA256_HEX_SIZE])
{
	unsigned char digest[CRYPTO_SHA256_LEN];
	struct stat st;
	unsigned char *buf;
	size_t size;
	size_t used = 0;
	ssize_t got;
	int fd;
	int rc;

	out[0] = '\0';
	fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		return -1;
	}

	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > IDENT_FILE_MAX) {
		close(fd);
		return -1;
	}

	size = (size_t)st.st_size;
	buf = malloc(size);

	if (buf == NULL) {
		close(fd);
		return -1;
	}

	while (used < size) {
		got = read(fd, buf + used, size - used);

		if (got <= 0) {
			break;
		}

		used += (size_t)got;
	}

	close(fd);

	if (used != size) {
		free(buf);
		return -1;
	}

	rc = crypto_sha256(buf, size, digest);
	free(buf);

	if (rc != 0) {
		return -1;
	}

	crypto_hex(digest, sizeof(digest), out);
	return 0;
}

void ident_binary_init(struct ident_binary *id, const char *self_path, const char *installed_path)
{
	memset(id, 0, sizeof(*id));
	id->installed_size = -1;

	if (ident_sha256_file(self_path, id->running) != 0) {
		id->running[0] = '\0';
	}

	ident_binary_refresh(id, installed_path);
}

void ident_binary_refresh(struct ident_binary *id, const char *installed_path)
{
	struct stat st;

	if (stat(installed_path, &st) != 0) {
		id->installed[0] = '\0';
		id->installed_size = -1;
		id->installed_mtime = 0;
		return;
	}

	if (st.st_mtime == id->installed_mtime && st.st_size == id->installed_size && id->installed[0] != '\0') {
		return;
	}

	id->installed_mtime = st.st_mtime;
	id->installed_size = st.st_size;

	if (ident_sha256_file(installed_path, id->installed) != 0) {
		id->installed[0] = '\0';
	}
}

int ident_restart_needed(const char *running, const char *installed)
{
	if (running == NULL || installed == NULL) {
		return 0;
	}

	if (running[0] == '\0' || installed[0] == '\0') {
		return 0;
	}

	if (strcmp(running, installed) != 0) {
		return 1;
	}

	return 0;
}

const char *ident_portal_type(int login_option_enabled, int builtin_login, unsigned int fas_port, const char *fas_remoteip, const char *gw_ip)
{
	if (login_option_enabled >= 1 || builtin_login > 0) {
		return IDENT_PORTAL_LOCAL;
	}

	if (fas_port == 0) {
		return IDENT_PORTAL_LOCAL;
	}

	if (fas_remoteip != NULL && gw_ip != NULL && strcmp(fas_remoteip, gw_ip) == 0) {
		return IDENT_PORTAL_LOCAL_FAS;
	}

	return IDENT_PORTAL_EXTERNAL;
}

static void write_property(FILE *fp, const char *indent, const char *key, const char *value)
{
	fprintf(fp, "%s\"%s\":", indent, key);
	json_write_string(fp, value);
	fputs(",\n", fp);
}

static void write_number_property(FILE *fp, const char *indent, const char *key, long value)
{
	char text[32];

	snprintf(text, sizeof(text), "%ld", value);
	write_property(fp, indent, key, text);
}

void ident_write_json(FILE *fp, const char *indent, const struct ident_report *report)
{
	write_property(fp, indent, "version", report->version);
	write_property(fp, indent, "package_version", report->package_version);
	write_property(fp, indent, "build_commit", report->build_commit);
	write_number_property(fp, indent, "pid", report->pid);
	write_property(fp, indent, "crypto", report->crypto);
	write_property(fp, indent, "running_sha256", report->running_sha256);
	write_property(fp, indent, "installed_sha256", report->installed_sha256);
	write_property(fp, indent, "restart_needed", report->restart_needed == 1 ? "1" : "0");
	write_property(fp, indent, "enabled", report->enabled == 1 ? "1" : "0");
	write_property(fp, indent, "auto_run", report->auto_run == 1 ? "1" : "0");
	write_property(fp, indent, "portal_type", report->portal_type);
	write_number_property(fp, indent, "login_option", report->login_option);
	write_property(fp, indent, "label_mac", report->label_mac);
}
