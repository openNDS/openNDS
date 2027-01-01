/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailcfg.c
    @brief The mail server settings and passwords: the UCI file /etc/config/opennds_email
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "cfg.h"
#include "crypto.h"
#include "emailcheck.h"
#include "mailcfg.h"

static void say(void (*warn)(const char *text), const char *section, const char *what)
{
	char text[256];

	if (warn == NULL) {
		return;
	}

	snprintf(text, sizeof(text), "email: %s section of " MAILCFG_PATH ": %s", section, what);
	warn(text);
}

static int get(const char *type, const char *option, char *out, size_t out_size)
{
	out[0] = '\0';

	if (cfg_get_option(MAILCFG_PACKAGE, type, option, out, out_size) != 0) {
		out[0] = '\0';
		return -1;
	}

	return 0;
}

/* Does the file have a section of this type? */
static int section_exists(const char *type)
{
	char name[64];

	return cfg_find_section(MAILCFG_PACKAGE, type, NULL, NULL, name, sizeof(name)) == 0;
}

/* Read host, port, tls, user and password of one section. If the section has no host, fallback_host (if not NULL or empty) is used. Returns 0 if the section is usable. */
static int read_server(const char *type, struct mailcfg_server *s, int implicit_port, int starttls_port, const char *fallback_host, void (*warn)(const char *text))
{
	char value[64];
	char *end;
	long port;

	memset(s, 0, sizeof(*s));

	get(type, "host", s->host, sizeof(s->host));

	if (s->host[0] == '\0' && fallback_host != NULL) {
		snprintf(s->host, sizeof(s->host), "%s", fallback_host);
	}

	if (s->host[0] == '\0') {
		return -1;
	}

	if (strpbrk(s->host, " \t\r\n/@:") != NULL) {
		say(warn, type, "the host is not a host name, so it is not used");
		return -1;
	}

	get(type, "tls", value, sizeof(value));

	if (value[0] == '\0' || strcasecmp(value, "implicit") == 0) {
		s->starttls = 0;
	} else if (strcasecmp(value, "starttls") == 0) {
		s->starttls = 1;
	} else {
		say(warn, type, "tls must be implicit or starttls (there is no plain text), so it is not used");
		return -1;
	}

	get(type, "port", value, sizeof(value));

	if (value[0] == '\0') {
		if (s->starttls) {
			s->port = starttls_port;
		} else {
			s->port = implicit_port;
		}
	} else {
		port = strtol(value, &end, 10);

		if (*end != '\0' || port < 1 || port > 65535) {
			say(warn, type, "the port is not a number from 1 to 65535, so it is not used");
			return -1;
		}

		s->port = (int)port;
	}

	get(type, "user", s->user, sizeof(s->user));
	get(type, "password", s->password, sizeof(s->password));
	s->present = 1;
	return 0;
}

int mailcfg_load(struct mailcfg *cfg, void (*warn)(const char *text))
{
	char probe[256];
	int imap_section;

	memset(cfg, 0, sizeof(*cfg));

	// -1: the package (file) cannot be loaded
	if (cfg_get_option(MAILCFG_PACKAGE, "smtp", "host", probe, sizeof(probe)) < 0
			&& cfg_get_option(MAILCFG_PACKAGE, "imap", "host", probe, sizeof(probe)) < 0) {
		return -1;
	}

	if (read_server("smtp", &cfg->smtp, 465, 587, NULL, warn) == 0) {
		get("smtp", "from", cfg->smtp.from, sizeof(cfg->smtp.from));

		// The user name is usually the address
		if (cfg->smtp.from[0] == '\0' && emailcheck_syntax_ok(cfg->smtp.user)) {
			snprintf(cfg->smtp.from, sizeof(cfg->smtp.from), "%.128s", cfg->smtp.user);
		}

		if (!emailcheck_syntax_ok(cfg->smtp.from)) {
			say(warn, "smtp", "from is not a valid email address, so nothing can be sent");
			cfg->smtp.present = 0;
		}
	}

	// An imap section without a host uses the smtp host (as the user and password already fall back)
	imap_section = section_exists("imap");

	if (read_server("imap", &cfg->imap, 993, 143, imap_section ? cfg->smtp.host : NULL, warn) == 0) {
		if (cfg->imap.user[0] == '\0') {
			snprintf(cfg->imap.user, sizeof(cfg->imap.user), "%s", cfg->smtp.user);
		}

		if (cfg->imap.password[0] == '\0') {
			snprintf(cfg->imap.password, sizeof(cfg->imap.password), "%s", cfg->smtp.password);
		}

		get("imap", "folder", cfg->imap.folder, sizeof(cfg->imap.folder));

		if (cfg->imap.folder[0] == '\0') {
			snprintf(cfg->imap.folder, sizeof(cfg->imap.folder), "INBOX");
		}
	}

	cfg->smtp.section = section_exists("smtp");
	cfg->imap.section = imap_section;
	return 0;
}

void mailcfg_wipe(struct mailcfg *cfg)
{
	crypto_wipe(cfg->smtp.password, sizeof(cfg->smtp.password));
	crypto_wipe(cfg->imap.password, sizeof(cfg->imap.password));
}

int mailcfg_mode_open(const char *path, unsigned int *mode)
{
	struct stat st;

	if (stat(path, &st) != 0) {
		return -1;
	}

	if (mode != NULL) {
		*mode = (unsigned int)(st.st_mode & 07777);
	}

	if (st.st_mode & (S_IRWXG | S_IRWXO)) {
		return 1;
	}

	return 0;
}
