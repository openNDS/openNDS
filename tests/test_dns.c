/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_dns.c
    @brief Tests for src/lib/dns.c, which needs libuci (tests/run-sdk-tests.sh, or make test TEST_UCI=1)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    nft, dnsmasq and mesh11sd are small shell scripts in a test bin directory
    put first in PATH. The stub nft saves what it is given.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/dns.h"
#include "lib/cfg.h"
#include "lib/spawn.h"
#include "test_common.h"

static char base[256];
static char confdir[300];
static char savedir[300];
static char bindir[300];

static void write_text(const char *path, const char *text, int executable)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fputs(text, fp);
	fclose(fp);

	if (executable) {
		chmod(path, 0755);
	}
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

static void file_path(char *out, size_t size, const char *dir, const char *name)
{
	snprintf(out, size, "%s/%s", dir, name);
}

static const char *dhcp_config =
	"config dnsmasq\n"
	"\tlist interface 'guest'\n"
	"\tlist address '/status.client/192.168.50.1'\n"
	"\n"
	"config dnsmasq 'lan_dns'\n"
	"\tlist interface 'lan'\n"
	"\n"
	"config dhcp 'lan'\n"
	"\toption interface 'lan'\n"
	"\tlist dhcp_option_force '3,192.168.114.1'\n"
	"\tlist dhcp_option_force '114,http://old.example'\n";

static const char *network_config =
	"config device\n"
	"\toption name 'br-lan'\n"
	"\toption type 'bridge'\n"
	"\n"
	"config interface 'lan'\n"
	"\toption device 'br-lan'\n"
	"\toption proto 'static'\n"
	"\n"
	"config interface 'wan'\n"
	"\toption device 'eth1'\n";

static void reset_configs(void)
{
	char path[512];

	file_path(path, sizeof(path), confdir, "dhcp");
	write_text(path, dhcp_config, 0);
	file_path(path, sizeof(path), confdir, "network");
	write_text(path, network_config, 0);
	cfg_pending_revert("dhcp");
}

int main(void)
{
	char base_template[] = "/tmp/opennds-test-dns-XXXXXX";
	char path[512];
	char nftin[512];
	char nftfail[512];
	char features[512];
	char newpath[1024];
	char section[128];
	char zone[128];
	char out[4096];
	char batch[2048];
	char *dhcp_before;
	struct dns_set_result result;
	char *rm_argv[] = {"rm", "-r", base, NULL};

	if (mkdtemp(base_template) == NULL) {
		perror("mkdtemp");
		return 2;
	}

	snprintf(base, sizeof(base), "%s", base_template);
	snprintf(confdir, sizeof(confdir), "%s/config", base);
	snprintf(savedir, sizeof(savedir), "%s/delta", base);
	snprintf(bindir, sizeof(bindir), "%s/bin", base);
	mkdir(confdir, 0755);
	mkdir(savedir, 0700);
	mkdir(bindir, 0755);
	cfg_set_dirs(confdir, savedir);

	file_path(nftin, sizeof(nftin), base, "nft-input");
	file_path(nftfail, sizeof(nftfail), base, "nft-fail");
	file_path(features, sizeof(features), base, "features");

	// Stub programs
	snprintf(out, sizeof(out), "#!/bin/sh\ncat >> %s\n[ -e %s ] && exit 1\nexit 0\n", nftin, nftfail);
	file_path(path, sizeof(path), bindir, "nft");
	write_text(path, out, 1);
	snprintf(out, sizeof(out), "#!/bin/sh\necho 'Dnsmasq version 2.91'\necho \"Compile time options: IPv6 $(cat %s) auth\"\n", features);
	file_path(path, sizeof(path), bindir, "dnsmasq");
	write_text(path, out, 1);
	snprintf(newpath, sizeof(newpath), "%s:%s", bindir, getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
	setenv("PATH", newpath, 1);

	// dnsmasq-full detection
	write_text(features, "conntrack ipset nftset", 0);
	check(dns_dnsmasq_has_nftset() == 1, "dnsmasq with nftset is dnsmasq-full");
	write_text(features, "conntrack no-ipset no-nftset", 0);
	check(dns_dnsmasq_has_nftset() == 0, "no-nftset is plain dnsmasq");
	write_text(features, "nftset", 0);
	check(dns_dnsmasq_has_nftset() == 1, "nftset before the last word is found");
	check(dns_dnsmasq("stop") == -1, "only reload and restart are allowed");

	// Names and ports
	check(dns_fqdn_valid("www.example.com") && dns_fqdn_valid("*.cdn-1.example_x.org"), "valid FQDNs");
	check(!dns_fqdn_valid("") && !dns_fqdn_valid("a/b") && !dns_fqdn_valid("a b") && !dns_fqdn_valid("a'b")
		&& !dns_fqdn_valid("<x>"), "invalid FQDNs");
	check(dns_port_valid("443") && dns_port_valid("1") && dns_port_valid("65535") && dns_port_valid("8000-8080"), "valid ports");
	check(!dns_port_valid("0") && !dns_port_valid("65536") && !dns_port_valid("x") && !dns_port_valid("80-")
		&& !dns_port_valid("-80") && !dns_port_valid(""), "invalid ports");

	// nft commands
	check(dns_set_nft_batch("walledgarden", "", "accept", batch, sizeof(batch)) == 0
		&& strcmp(batch,
			"add set inet nds_filter walledgarden { type ipv4_addr; size 128; }\n"
			"add set inet nds_filter walledgarden6 { type ipv6_addr; size 128; }\n"
			"insert rule inet nds_filter ndsNET counter ip daddr @walledgarden accept\n"
			"insert rule inet nds_filter ndsNET counter ip6 daddr @walledgarden6 accept\n") == 0,
		"walled garden sets and rules, all ports");
	check(dns_set_nft_batch("blocklist", "80, 443", "reject", batch, sizeof(batch)) == 0
		&& strstr(batch, "ip daddr @blocklist tcp dport { 80, 443 } reject\n") != NULL
		&& strstr(batch, "ip6 daddr @blocklist6 tcp dport { 80, 443 } reject\n") != NULL,
		"block list rules with ports, both families");
	check(dns_set_nft_batch("walledgarden", "", "jump x", batch, sizeof(batch)) == -1, "a bad verdict is refused");
	check(dns_set_nft_batch("Bad;name", "", "accept", batch, sizeof(batch)) == -1, "a bad set name is refused");

	// Network zone and dnsmasq section
	reset_configs();
	file_path(path, sizeof(path), confdir, "dhcp");
	dhcp_before = strdup(read_all(path));
	check(dns_dnsmasq_section("br-lan", section, sizeof(section), zone, sizeof(zone)) == 0
		&& strcmp(section, "lan_dns") == 0 && strcmp(zone, "lan") == 0,
		"the dnsmasq section listing the gateway's network zone");
	check(dns_dnsmasq_section("br-other", section, sizeof(section), zone, sizeof(zone)) == 0
		&& strncmp(section, "cfg", 3) == 0 && zone[0] == '\0',
		"no network zone: the first dnsmasq section");

	// Gateway FQDN
	check(dns_gateway_fqdn("br-lan", "192.168.50.1", "status.client") == 0, "gateway FQDN set");
	check(dns_gateway_fqdn("br-lan", "192.168.50.1", "status.client") == 0, "gateway FQDN set again");
	check(cfg_get_section_list("dhcp", "lan_dns", "address", "|", out, sizeof(out)) == 0
		&& strcmp(out, "/status.client/192.168.50.1") == 0, "one address entry in the gateway's dnsmasq section");
	dns_dnsmasq_section("br-other", section, sizeof(section), NULL, 0);
	check(cfg_get_section_list("dhcp", section, "address", "|", out, sizeof(out)) == 1,
		"the leftover entry in the first dnsmasq section is removed");
	check(dns_gateway_fqdn("br-lan", "192.168.50.1", "a/b") == -1, "a gateway FQDN with / is refused");
	check(strcmp(read_all(path), dhcp_before) == 0, "the dhcp config file is not changed (not committed)");

	// Option 114
	check(dns_captive_portal_url("br-lan", "status.client") == 0, "option 114 set");
	check(cfg_get_section_list("dhcp", "lan", "dhcp_option_force", "|", out, sizeof(out)) == 0
		&& strcmp(out, "3,192.168.114.1|114,http://status.client") == 0,
		"the old option 114 is replaced, other options kept");
	check(dns_captive_portal_url("br-lan", "") == 0
		&& cfg_get_section_list("dhcp", "lan", "dhcp_option_force", "|", out, sizeof(out)) == 0
		&& strcmp(out, "3,192.168.114.1|114,http://status.client") == 0,
		"an empty name changes nothing");
	check(dns_captive_portal_url("br-other", "status.client") == 1, "no network zone: nothing is done");
	check(strcmp(read_all(path), dhcp_before) == 0, "the dhcp config file is still not changed");

	// Revert
	check(dns_revert() == 0, "revert");
	check(cfg_get_section_list("dhcp", "lan", "dhcp_option_force", "|", out, sizeof(out)) == 0
		&& strcmp(out, "3,192.168.114.1|114,http://old.example") == 0, "the pending changes are gone");
	dns_gateway_fqdn("br-lan", "192.168.50.1", "status.client");
	file_path(path, sizeof(path), bindir, "mesh11sd");
	write_text(path, "#!/bin/sh\nexit 0\n", 1);
	check(dns_revert() == 1, "no revert when mesh11sd is installed");
	check(cfg_get_section_list("dhcp", "lan_dns", "address", "|", out, sizeof(out)) == 0, "the pending change stays");
	unlink(path);
	dns_revert();

	// Walled garden and block list
	file_path(path, sizeof(path), confdir, "opennds");
	write_text(path,
		"config opennds 'setup'\n"
		"\tlist walledgarden_fqdn_list 'a.example.com bad/x'\n"
		"\tlist walledgarden_fqdn_list 'b.example.com'\n"
		"\tlist walledgarden_port_list '80'\n"
		"\tlist walledgarden_port_list \"'443'\"\n"
		"\tlist walledgarden_port_list 'x'\n", 0);
	check(dns_fqdn_lists_configured() == 1, "the FQDN lists are configured");
	unlink(nftin);
	check(dns_set_setup("walledgarden", "accept", &result) == 0 && result.fqdns == 2, "walled garden set up with 2 FQDNs");
	check(strcmp(result.invalid, "bad/x x") == 0, "the bad FQDN and port are reported");
	dns_set_nft_batch("walledgarden", "80, 443", "accept", batch, sizeof(batch));
	check(strcmp(read_all(nftin), batch) == 0, "nft got the sets and rules in one batch");
	check(cfg_find_section("dhcp", "ipset", NULL, NULL, section, sizeof(section)) == 0
		&& strcmp(section, "nds_walledgarden") == 0, "dhcp ipset section nds_walledgarden");
	check(cfg_get_section_list("dhcp", "nds_walledgarden", "name", "|", out, sizeof(out)) == 0
		&& strcmp(out, "walledgarden|walledgarden6") == 0, "both sets are named for dnsmasq");
	check(cfg_get_section_list("dhcp", "nds_walledgarden", "domain", "|", out, sizeof(out)) == 0
		&& strcmp(out, "a.example.com|b.example.com") == 0, "the valid FQDNs are the domains");
	check(dns_set_setup("walledgarden", "accept", &result) == 0
		&& cfg_get_section_list("dhcp", "nds_walledgarden", "domain", "|", out, sizeof(out)) == 0
		&& strcmp(out, "a.example.com|b.example.com") == 0, "setting up again does not repeat domains");
	file_path(path, sizeof(path), confdir, "dhcp");
	check(strcmp(read_all(path), dhcp_before) == 0, "the dhcp config file is not changed by the sets");

	unlink(nftin);
	check(dns_set_setup("blocklist", "reject", &result) == 0 && result.fqdns == 0 && read_all(nftin)[0] == '\0',
		"an empty block list does nothing");
	check(dns_set_remove("walledgarden") == 0 && dns_set_remove("walledgarden") == 1, "remove the walled garden section");

	write_text(nftfail, "", 0);
	check(dns_set_setup("walledgarden", "accept", &result) == -1, "an nft failure is an error");
	check(cfg_find_section("dhcp", "ipset", NULL, NULL, section, sizeof(section)) == 1, "and dnsmasq is not told then");
	unlink(nftfail);

	file_path(path, sizeof(path), confdir, "opennds");
	write_text(path, "config opennds 'setup'\n\toption enabled '1'\n", 0);
	check(dns_fqdn_lists_configured() == 0, "no FQDN lists configured");

	dns_revert();
	free(dhcp_before);

	cfg_set_dirs(NULL, NULL);
	spawn_run(rm_argv, 10000);
	return finish("dns");
}
