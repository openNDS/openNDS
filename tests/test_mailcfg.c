/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_mailcfg.c
    @brief Tests for src/lib/mailcfg.c, which needs libuci (tests/run-sdk-tests.sh, or make test TEST_UCI=1)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/cfg.h"
#include "lib/mailcfg.h"
#include "test_common.h"

static char confdir[256];
static char savedir[256];
static char path[300];
static int warnings;
static char last_warning[512];

static void warn(const char *text)
{
	warnings++;
	snprintf(last_warning, sizeof(last_warning), "%s", text);
}

static void write_conf(const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fputs(text, fp);
	fclose(fp);
	warnings = 0;
	last_warning[0] = '\0';
}

int main(void)
{
	struct mailcfg cfg;
	unsigned int mode = 0;
	char tmpl[] = "/tmp/test_mailcfg_XXXXXX";
	char *base = mkdtemp(tmpl);

	if (base == NULL) {
		perror("mkdtemp");
		return 2;
	}

	snprintf(confdir, sizeof(confdir), "%s/config", base);
	snprintf(savedir, sizeof(savedir), "%s/save", base);
	mkdir(confdir, 0700);
	mkdir(savedir, 0700);
	snprintf(path, sizeof(path), "%s/%s", confdir, MAILCFG_PACKAGE);
	cfg_set_dirs(confdir, savedir);

	// No file
	check(mailcfg_load(&cfg, warn) == -1, "no file: -1");

	// An empty file: loaded, nothing set up
	write_conf("");
	check(mailcfg_load(&cfg, warn) == 0, "empty file: loaded");
	check(cfg.smtp.present == 0 && cfg.imap.present == 0, "empty file: no sections");

	// All defaults: implicit TLS, the usual ports, from = user, imap user and password from smtp
	write_conf(
		"config smtp\n"
		"\toption host 'mail.example.com'\n"
		"\toption user 'portal@example.com'\n"
		"\toption password 'secret one'\n"
		"\n"
		"config imap\n"
		"\toption host 'imap.example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0, "defaults: loaded");
	check(cfg.smtp.present == 1, "defaults: smtp set up");
	check(cfg.smtp.port == 465 && cfg.smtp.starttls == 0, "defaults: smtp 465 implicit TLS");
	check(strcmp(cfg.smtp.from, "portal@example.com") == 0, "defaults: from is the user");
	check(strcmp(cfg.smtp.password, "secret one") == 0, "defaults: smtp password read");
	check(cfg.imap.present == 1 && cfg.imap.port == 993 && cfg.imap.starttls == 0, "defaults: imap 993 implicit TLS");
	check(strcmp(cfg.imap.user, "portal@example.com") == 0, "defaults: imap user from smtp");
	check(strcmp(cfg.imap.password, "secret one") == 0, "defaults: imap password from smtp");
	check(strcmp(cfg.imap.folder, "INBOX") == 0, "defaults: folder INBOX");
	check(warnings == 0, "defaults: no warning");
	mailcfg_wipe(&cfg);
	check(cfg.smtp.password[0] == '\0' && cfg.imap.password[0] == '\0', "wipe clears both passwords");

	// STARTTLS, own ports, own imap login and folder, explicit from
	write_conf(
		"config smtp\n"
		"\toption host 'mail.example.com'\n"
		"\toption tls 'starttls'\n"
		"\toption user 'login-name'\n"
		"\toption password 'pw1'\n"
		"\toption from 'hotspot@example.com'\n"
		"\n"
		"config imap\n"
		"\toption host 'imap.example.com'\n"
		"\toption tls 'STARTTLS'\n"
		"\toption port '1143'\n"
		"\toption user 'other'\n"
		"\toption password 'pw2'\n"
		"\toption folder 'Hotspot/Bounces'\n");
	check(mailcfg_load(&cfg, warn) == 0, "starttls: loaded");
	check(cfg.smtp.present && cfg.smtp.starttls == 1 && cfg.smtp.port == 587, "starttls: smtp 587");
	check(strcmp(cfg.smtp.from, "hotspot@example.com") == 0, "starttls: from as set");
	check(cfg.imap.present && cfg.imap.starttls == 1 && cfg.imap.port == 1143, "starttls: imap own port");
	check(strcmp(cfg.imap.user, "other") == 0 && strcmp(cfg.imap.password, "pw2") == 0, "starttls: own imap login");
	check(strcmp(cfg.imap.folder, "Hotspot/Bounces") == 0, "starttls: own folder");
	mailcfg_wipe(&cfg);

	// There is no plain text
	write_conf(
		"config smtp\n"
		"\toption host 'mail.example.com'\n"
		"\toption tls 'none'\n"
		"\toption user 'portal@example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 0, "tls none: not used");
	check(warnings == 1 && strstr(last_warning, "no plain text") != NULL, "tls none: warned");

	// A bad port
	write_conf(
		"config smtp\n"
		"\toption host 'mail.example.com'\n"
		"\toption port '70000'\n"
		"\toption user 'portal@example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 0, "port 70000: not used");
	write_conf(
		"config smtp\n"
		"\toption host 'mail.example.com'\n"
		"\toption port '25x'\n"
		"\toption user 'portal@example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 0, "port 25x: not used");

	// A host that is not a host name
	write_conf(
		"config smtp\n"
		"\toption host 'user@mail.example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 0, "host with @: not used");

	// No from, and the user is not an address
	write_conf(
		"config smtp\n"
		"\toption host 'mail.example.com'\n"
		"\toption user 'login-name'\n"
		"\toption password 'pw'\n"
		"\n"
		"config imap\n"
		"\toption host 'imap.example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 0, "no from: smtp not used");
	check(strstr(last_warning, "from is not a valid email address") != NULL, "no from: warned");
	check(strstr(last_warning, "pw") == NULL, "no from: the warning has no password");
	check(cfg.imap.present == 1 && strcmp(cfg.imap.password, "pw") == 0, "no from: imap still gets the password");
	mailcfg_wipe(&cfg);

	// Only imap
	write_conf(
		"config imap\n"
		"\toption host 'imap.example.com'\n"
		"\toption user 'u'\n"
		"\toption password 'p'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 0 && cfg.imap.present == 1, "imap only");
	mailcfg_wipe(&cfg);

	// An imap section without a host uses the smtp host
	write_conf(
		"config smtp 'smtp'\n"
		"\toption host 'mail.example.com'\n"
		"\toption user 'portal@example.com'\n"
		"\toption password 'secret'\n"
		"\n"
		"config imap 'imap'\n"
		"\toption folder 'Bounces'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.imap.present == 1 && cfg.imap.section == 1, "imap without host: set up");
	check(strcmp(cfg.imap.host, "mail.example.com") == 0, "imap without host: the smtp host is used");
	check(cfg.imap.port == 993 && strcmp(cfg.imap.folder, "Bounces") == 0, "imap without host: own port default and folder kept");
	check(strcmp(cfg.imap.user, "portal@example.com") == 0 && strcmp(cfg.imap.password, "secret") == 0, "imap without host: the smtp login is used");
	mailcfg_wipe(&cfg);

	// An empty host option falls back too, and an own host is not replaced
	write_conf(
		"config smtp 'smtp'\n"
		"\toption host 'mail.example.com'\n"
		"\toption user 'portal@example.com'\n"
		"\n"
		"config imap 'imap'\n"
		"\toption host ''\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.imap.present == 1 && strcmp(cfg.imap.host, "mail.example.com") == 0, "imap with an empty host: the smtp host is used");
	mailcfg_wipe(&cfg);
	write_conf(
		"config smtp 'smtp'\n"
		"\toption host 'mail.example.com'\n"
		"\toption user 'portal@example.com'\n"
		"\n"
		"config imap 'imap'\n"
		"\toption host 'imap.example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && strcmp(cfg.imap.host, "imap.example.com") == 0, "imap with its own host: kept");
	mailcfg_wipe(&cfg);

	// No imap section at all: not set up, and it says so (no fallback)
	write_conf(
		"config smtp 'smtp'\n"
		"\toption host 'mail.example.com'\n"
		"\toption user 'portal@example.com'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.smtp.present == 1 && cfg.smtp.section == 1, "no imap section: smtp set up");
	check(cfg.imap.present == 0 && cfg.imap.section == 0 && cfg.imap.host[0] == '\0', "no imap section: imap not set up, no section");
	mailcfg_wipe(&cfg);

	// An imap section, but no host anywhere: the section is there but not usable
	write_conf(
		"config imap 'imap'\n"
		"\toption folder 'INBOX'\n");
	check(mailcfg_load(&cfg, warn) == 0 && cfg.imap.present == 0 && cfg.imap.section == 1, "imap without host and no smtp host: section but not usable");
	mailcfg_wipe(&cfg);

	// Mode check
	chmod(path, 0600);
	check(mailcfg_mode_open(path, &mode) == 0 && mode == 0600, "mode 600: not open");
	chmod(path, 0644);
	check(mailcfg_mode_open(path, &mode) == 1 && mode == 0644, "mode 644: open");
	chmod(path, 0640);
	check(mailcfg_mode_open(path, &mode) == 1, "mode 640: open");
	check(mailcfg_mode_open("/nonexistent/opennds_email", &mode) == -1, "no file: -1");

	unlink(path);
	rmdir(confdir);
	rmdir(savedir);
	rmdir(base);

	return finish("mailcfg");
}
