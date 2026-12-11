/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailjob.c
    @brief The job file the daemon writes for the email helper, and the result file it writes back
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mailjob.h"

static const struct {
	int type;
	const char *name;
} TYPES[] = {
	{MAILJOB_WELCOME, "welcome"},
	{MAILJOB_WELCOME_BACK, "welcome_back"},
	{MAILJOB_DIGEST, "digest"},
	{MAILJOB_RECORD, "record"},
	{MAILJOB_BOUNCE_POLL, "bounce_poll"},
	{MAILJOB_MAC_COUNT, "mac_count"},
	{MAILJOB_FORGET, "forget"},
	{0, NULL}
};

const char *mailjob_type_name(int type)
{
	int i;

	for (i = 0; TYPES[i].name != NULL; i++) {
		if (TYPES[i].type == type) {
			return TYPES[i].name;
		}
	}

	return NULL;
}

int mailjob_type_from_name(const char *name)
{
	int i;

	for (i = 0; TYPES[i].name != NULL; i++) {
		if (strcmp(TYPES[i].name, name) == 0) {
			return TYPES[i].type;
		}
	}

	return 0;
}

/* Write name=value with control characters as spaces */
static void put(FILE *fp, const char *name, const char *value, size_t len)
{
	size_t i;

	fprintf(fp, "%s=", name);

	for (i = 0; i < len && value[i] != '\0'; i++) {
		unsigned char c = (unsigned char)value[i];

		if (c < 0x20 || c == 0x7f) {
			c = ' ';
		}

		fputc(c, fp);
	}

	fputc('\n', fp);
}

static void put_text(FILE *fp, const char *name, const char *value)
{
	if (value != NULL && value[0] != '\0') {
		put(fp, name, value, strlen(value));
	}
}

/* Open path.tmp for writing with mode 600. Returns the stream, or NULL. */
static FILE *open_tmp(const char *path, char *tmp, size_t tmp_size)
{
	int fd;
	FILE *fp;

	if (snprintf(tmp, tmp_size, "%s.tmp", path) >= (int)tmp_size) {
		return NULL;
	}

	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

	if (fd < 0) {
		return NULL;
	}

	fp = fdopen(fd, "w");

	if (fp == NULL) {
		close(fd);
		unlink(tmp);
	}

	return fp;
}

static int close_and_rename(FILE *fp, const char *tmp, const char *path)
{
	int failed = ferror(fp);

	if (fclose(fp) != 0) {
		failed = 1;
	}

	if (failed || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}

	return 0;
}

int mailjob_write(const char *path, const struct mailjob_file *job)
{
	char tmp[512];
	const char *name = mailjob_type_name(job->type);
	const char *p;
	FILE *fp;
	int i;

	if (name == NULL) {
		return -1;
	}

	fp = open_tmp(path, tmp, sizeof(tmp));

	if (fp == NULL) {
		return -1;
	}

	put_text(fp, "type", name);
	put_text(fp, "lang", job->lang);
	put_text(fp, "pages", job->pages);
	put_text(fp, "venue", job->venue);
	put_text(fp, "mac", job->mac);
	put_text(fp, "reason", job->reason);

	if (job->housekeeping) {
		put_text(fp, "housekeeping", "1");
	}

	for (i = 0; i < job->to_count && i < MAILJOB_TO_MAX; i++) {
		put_text(fp, "to", job->to[i]);
	}

	put_text(fp, "subject", job->subject);
	p = job->body;

	while (p != NULL && *p != '\0') {
		const char *end = strchr(p, '\n');
		size_t len;

		if (end == NULL) {
			len = strlen(p);
		} else {
			len = (size_t)(end - p);
		}

		put(fp, "body", p, len);

		if (end == NULL) {
			p = NULL;
		} else {
			p = end + 1;
		}
	}

	return close_and_rename(fp, tmp, path);
}

static void copy_value(char *out, size_t out_size, const char *value)
{
	snprintf(out, out_size, "%s", value);
}

int mailjob_read(const char *path, struct mailjob_file *job)
{
	FILE *fp;
	char line[2048];
	size_t body_used = 0;

	memset(job, 0, sizeof(*job));
	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *eq;
		char *value;
		size_t len = strlen(line);

		if (len > 0 && line[len - 1] == '\n') {
			line[len - 1] = '\0';
		}

		eq = strchr(line, '=');

		if (eq == NULL) {
			continue;
		}

		*eq = '\0';
		value = eq + 1;

		if (strcmp(line, "type") == 0) {
			job->type = mailjob_type_from_name(value);
		} else if (strcmp(line, "lang") == 0) {
			copy_value(job->lang, sizeof(job->lang), value);
		} else if (strcmp(line, "pages") == 0) {
			copy_value(job->pages, sizeof(job->pages), value);
		} else if (strcmp(line, "venue") == 0) {
			copy_value(job->venue, sizeof(job->venue), value);
		} else if (strcmp(line, "mac") == 0) {
			copy_value(job->mac, sizeof(job->mac), value);
		} else if (strcmp(line, "reason") == 0) {
			copy_value(job->reason, sizeof(job->reason), value);
		} else if (strcmp(line, "housekeeping") == 0) {
			job->housekeeping = strcmp(value, "1") == 0;
		} else if (strcmp(line, "to") == 0) {
			if (job->to_count < MAILJOB_TO_MAX) {
				copy_value(job->to[job->to_count], sizeof(job->to[0]), value);
				job->to_count++;
			}
		} else if (strcmp(line, "subject") == 0) {
			copy_value(job->subject, sizeof(job->subject), value);
		} else if (strcmp(line, "body") == 0) {
			len = strlen(value);

			if (body_used + len + 2 <= sizeof(job->body)) {
				memcpy(job->body + body_used, value, len);
				body_used += len;
				job->body[body_used] = '\n';
				body_used++;
				job->body[body_used] = '\0';
			}
		}
	}

	fclose(fp);

	if (job->type == 0) {
		return -1;
	}

	return 0;
}

int mailjob_write_result(const char *path, const char *text)
{
	char tmp[512];
	FILE *fp;

	fp = open_tmp(path, tmp, sizeof(tmp));

	if (fp == NULL) {
		return -1;
	}

	fputs(text, fp);
	return close_and_rename(fp, tmp, path);
}
