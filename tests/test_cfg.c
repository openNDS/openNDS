/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_cfg.c
    @brief Tests for src/lib/cfg.c, which needs libuci (tests/run-sdk-tests.sh, or make test TEST_UCI=1)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <glob.h>
#include <sys/stat.h>
#include <uci.h>

#include "lib/cfg.h"
#include "lib/spawn.h"
#include "test_common.h"
#include "vectors/cfg_vectors.h"

static char confdir[256];
static char savedir[256];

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

static char *read_all(const char *path)
{
	static char buf[65536];
	FILE *fp;
	size_t got;

	buf[0] = '\0';
	fp = fopen(path, "r");

	if (fp == NULL) {
		return buf;
	}

	got = fread(buf, 1, sizeof(buf) - 1, fp);
	buf[got] = '\0';
	fclose(fp);
	return buf;
}

/* Make a pending (saved, not committed) change, as "uci set" without commit does */
static void set_pending(const char *tuple)
{
	struct uci_context *ctx = uci_alloc_context();
	struct uci_ptr ptr;
	char str[256];

	snprintf(str, sizeof(str), "%s", tuple);
	uci_set_confdir(ctx, confdir);
	uci_set_savedir(ctx, savedir);

	if (uci_lookup_ptr(ctx, &ptr, str, true) != UCI_OK || uci_set(ctx, &ptr) != UCI_OK || uci_save(ctx, ptr.p) != UCI_OK) {
		printf("could not make a pending change %s\n", tuple);
		exit(2);
	}

	uci_free_context(ctx);
}

static int private_dirs_left(void)
{
	glob_t g;
	int n;

	if (glob("/tmp/.opennds-uci-*", 0, NULL, &g) != 0) {
		return 0;
	}

	n = (int)g.gl_pathc;
	globfree(&g);
	return n;
}

int main(void)
{
	char base_template[] = "/tmp/opennds-test-cfg-XXXXXX";
	char *base;
	char path[512];
	char fwpath[512];
	char out[256];
	char tiny[4];
	char *text;
	char *rm_argv[] = {"rm", "-r", NULL, NULL};
	char what[160];
	char delta[512];
	int left_before = private_dirs_left();
	int i;
	int rc;

	base = mkdtemp(base_template);

	if (base == NULL) {
		perror("mkdtemp");
		return 2;
	}

	snprintf(confdir, sizeof(confdir), "%s/config", base);
	snprintf(savedir, sizeof(savedir), "%s/delta", base);
	mkdir(confdir, 0755);
	mkdir(savedir, 0700);
	cfg_set_dirs(confdir, savedir);

	snprintf(path, sizeof(path), "%s/opennds", confdir);
	write_text(path,
		"# a comment\n"
		"config opennds 'setup'\n"
		"\toption gatewayname 'My Node'\n"
		"\toption enabled '1'\n"
		"\tlist trustedmac '00:11:22:33:44:55'\n"
		"\tlist trustedmac '66:77:88:99:aa:bb'\n"
		"\toption fas_custom_files_list 'one.txt'\n"
		"\tlist walledgarden_fqdn_list 'a.example.com b.example.com'\n"
		"\n"
		"config opennds 'second'\n"
		"\toption gatewayname 'Second'\n");

	// Options
	check(cfg_get_option("opennds", "opennds", "gatewayname", out, sizeof(out)) == 0 && strcmp(out, "My Node") == 0,
		"read an option from the first opennds section");
	check(cfg_get_option("opennds", "opennds", "faskey", out, sizeof(out)) == 1 && out[0] == '\0', "an unset option is 1");
	check(cfg_get_option("opennds", "opennds", "trustedmac", out, sizeof(out)) == 1, "a list is not an option");
	check(cfg_get_option("opennds", "other", "gatewayname", out, sizeof(out)) == 1, "no section of the type is 1");
	check(cfg_get_option("missing", "opennds", "gatewayname", out, sizeof(out)) == -1, "a missing package is an error");
	check(cfg_get_option("opennds", "opennds", "gatewayname", tiny, sizeof(tiny)) == -1, "a short buffer is an error");

	// Lists
	check(cfg_get_list("opennds", "opennds", "trustedmac", " ", out, sizeof(out)) == 0
		&& strcmp(out, "00:11:22:33:44:55 66:77:88:99:aa:bb") == 0, "read a list joined with spaces");
	check(cfg_get_list("opennds", "opennds", "trustedmac", "\n", out, sizeof(out)) == 0
		&& strcmp(out, "00:11:22:33:44:55\n66:77:88:99:aa:bb") == 0, "read a list joined with newlines");
	check(cfg_get_list("opennds", "opennds", "fas_custom_files_list", " ", out, sizeof(out)) == 1 && out[0] == '\0',
		"a plain option is not a list, as in v11");
	check(cfg_get_list("opennds", "opennds", "walledgarden_fqdn_list", "\n", out, sizeof(out)) == 0
		&& strcmp(out, "a.example.com b.example.com") == 0, "a list value with spaces is one value");
	check(cfg_get_list("opennds", "opennds", "blocklist_fqdn_list", " ", out, sizeof(out)) == 1 && out[0] == '\0', "an unset list is 1");
	check(cfg_get_list("opennds", "opennds", "trustedmac", " ", tiny, sizeof(tiny)) == -1, "a short list buffer is an error");

	// An option of a section by name, as network.wan.device is read
	check(cfg_get_section_option("opennds", "second", "gatewayname", out, sizeof(out)) == 0 && strcmp(out, "Second") == 0,
		"an option of a named section");
	check(cfg_get_section_option("opennds", "setup", "enabled", out, sizeof(out)) == 0 && strcmp(out, "1") == 0,
		"an option of another named section");
	check(cfg_get_section_option("opennds", "nosuch", "gatewayname", out, sizeof(out)) == 1 && out[0] == '\0',
		"a section that is not there is 1");
	check(cfg_get_section_option("opennds", "second", "enabled", out, sizeof(out)) == 1, "an option that is not set is 1");
	check(cfg_get_section_option("opennds", "setup", "trustedmac", out, sizeof(out)) == 1, "a list is not an option");
	check(cfg_get_section_option("opennds", "setup", "gatewayname", tiny, sizeof(tiny)) == -1, "a short buffer is an error");

	// Pending changes are read, as uci get and uci export show them
	set_pending("opennds.setup.gatewayname=Pending Name");
	check(cfg_get_option("opennds", "opennds", "gatewayname", out, sizeof(out)) == 0 && strcmp(out, "Pending Name") == 0,
		"a pending change is read");

	// Commit one option
	check(cfg_commit_option("opennds", "opennds", "faskey", "abc123") == 0, "commit the faskey");
	text = read_all(path);
	check(strstr(text, "option faskey 'abc123'") != NULL, "the faskey is in the config file");
	check(strstr(text, "Pending Name") == NULL && strstr(text, "option gatewayname 'My Node'") != NULL,
		"another program's pending change is not committed");
	check(strstr(text, "option gatewayname 'Second'") != NULL, "the other section is kept");
	check(cfg_get_option("opennds", "opennds", "gatewayname", out, sizeof(out)) == 0 && strcmp(out, "Pending Name") == 0,
		"the pending change is still pending");
	check(cfg_get_option("opennds", "opennds", "faskey", out, sizeof(out)) == 0 && strcmp(out, "abc123") == 0,
		"the committed faskey is read back");

	// A pending change to the same option is dropped, so the committed value is read
	set_pending("opennds.setup.faskey=pendingkey");
	check(cfg_get_option("opennds", "opennds", "faskey", out, sizeof(out)) == 0 && strcmp(out, "pendingkey") == 0,
		"a pending faskey hides the committed one");
	check(cfg_commit_option("opennds", "opennds", "faskey", "def456") == 0, "commit a new faskey (rotate)");
	check(cfg_get_option("opennds", "opennds", "faskey", out, sizeof(out)) == 0 && strcmp(out, "def456") == 0,
		"the new faskey is read back, not the pending one");
	check(cfg_get_option("opennds", "opennds", "gatewayname", out, sizeof(out)) == 0 && strcmp(out, "Pending Name") == 0,
		"other pending changes survive the rotate");
	text = read_all(path);
	check(strstr(text, "def456") != NULL && strstr(text, "abc123") == NULL && strstr(text, "pendingkey") == NULL,
		"the file holds only the new key");

	// An anonymous section, as a config written by hand may have
	write_text(path, "config opennds\n\toption enabled '1'\n");
	check(cfg_commit_option("opennds", "opennds", "faskey", "k1") == 0, "commit into an anonymous section");
	check(cfg_get_option("opennds", "opennds", "faskey", out, sizeof(out)) == 0 && strcmp(out, "k1") == 0,
		"read back from the anonymous section");

	write_text(path, "config other 'x'\n\toption enabled '1'\n");
	check(cfg_commit_option("opennds", "opennds", "faskey", "k2") == -1, "commit fails without an opennds section");
	check(strstr(read_all(path), "k2") == NULL, "nothing is written then");
	check(cfg_commit_option("opennds", "opennds", "faskey", "") == -1, "an empty value is refused");
	check(cfg_commit_option("missing", "opennds", "faskey", "k3") == -1, "commit fails for a missing package");

	// The v11 firewall include is deleted, and nothing else is committed with it
	snprintf(fwpath, sizeof(fwpath), "%s/firewall", confdir);
	write_text(fwpath,
		"config defaults\n\toption input 'REJECT'\n\n"
		"config include 'opennds'\n\toption type 'script'\n\toption path '/usr/lib/opennds/restart.sh'\n\n"
		"config include 'other'\n\toption path '/etc/other.sh'\n");
	set_pending("firewall.@defaults[0].input=ACCEPT");
	check(cfg_commit_delete_section("firewall", "opennds", "path", "/usr/lib/opennds/restart.sh") == 1, "the v11 include is deleted");
	text = read_all(fwpath);
	check(strstr(text, "restart.sh") == NULL && strstr(text, "/etc/other.sh") != NULL, "only that section goes");
	check(strstr(text, "option input 'REJECT'") != NULL, "a pending firewall change is not committed");
	check(cfg_get_option("firewall", "defaults", "input", out, sizeof(out)) == 0 && strcmp(out, "ACCEPT") == 0,
		"the pending firewall change is still pending");
	check(cfg_commit_delete_section("firewall", "opennds", "path", "/usr/lib/opennds/restart.sh") == 0, "a second delete finds nothing");
	write_text(fwpath, "config include 'opennds'\n\toption path '/etc/mine.sh'\n");
	check(cfg_commit_delete_section("firewall", "opennds", "path", "/usr/lib/opennds/restart.sh") == 0, "a section of the same name for something else is kept");
	check(strstr(read_all(fwpath), "/etc/mine.sh") != NULL, "it is still in the file");
	check(cfg_commit_delete_section("nothere", "opennds", "path", "x") == -1, "a missing package is an error");
	check(private_dirs_left() == left_before, "no private delta directory is left behind");

	// v11 get_option_from_config and get_list_from_config output, from the v11 shell functions
	write_text(path, cfg_vector_config);
	// Drop the pending changes made above
	snprintf(delta, sizeof(delta), "%s/opennds", savedir);
	unlink(delta);

	for (i = 0; option_vectors[i].name != NULL; i++) {
		rc = cfg_legacy_option(option_vectors[i].name, out, sizeof(out));
		snprintf(what, sizeof(what), "get_option_from_config %s matches v11", option_vectors[i].name);
		check(rc == 0 && strcmp(out, option_vectors[i].out) == 0, what);

		if (rc != 0 || strcmp(out, option_vectors[i].out) != 0) {
			printf("     got [%s] expected [%s]\n", out, option_vectors[i].out);
		}
	}

	for (i = 0; list_vectors[i].name != NULL; i++) {
		rc = cfg_legacy_list(list_vectors[i].name, list_vectors[i].newlines, out, sizeof(out));
		snprintf(what, sizeof(what), "get_list_from_config %s%s matches v11", list_vectors[i].name,
			list_vectors[i].newlines ? " newlines" : "");
		check(rc == 0 && strcmp(out, list_vectors[i].out) == 0, what);

		if (rc != 0 || strcmp(out, list_vectors[i].out) != 0) {
			printf("     got [%s] expected [%s]\n", out, list_vectors[i].out);
		}
	}

	check(cfg_legacy_option("gatewayname", tiny, sizeof(tiny)) == -1, "legacy option reports a short buffer");
	check(cfg_legacy_list("trustedmac", 0, tiny, sizeof(tiny)) == -1, "legacy list reports a short buffer");
	unlink(path);
	check(cfg_legacy_option("gatewayname", out, sizeof(out)) == -1, "legacy option reports a missing config");

	cfg_set_dirs(NULL, NULL);
	rm_argv[2] = base;
	spawn_run(rm_argv, 10000);
	return finish("cfg");
}
