/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_fw.c
    @brief Tests for src/lib/fw.c (needs libuci: tests/run-sdk-tests.sh, or make test TEST_UCI=1)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The first part checks the nft text that fw.c writes. With TEST_NFT=1
    (make test TEST_NFT=1, run in a new network namespace with the real nft
    of the build host) the batches are also loaded into the kernel and
    read back: the whole ruleset, client rules, counters, rate limits,
    sets, trusted MACs, and the users_to_router rule in a stand-in fw4 table.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/fw.h"
#include "lib/cfg.h"
#include "lib/spawn.h"
#include "test_common.h"

static void rule_case(const char *rule, const char *expect)
{
	char out[512];
	char what[600];
	int rc;

	rc = fw_rule_to_nft(rule, out, sizeof(out));

	if (expect == NULL) {
		snprintf(what, sizeof(what), "rule [%s] is refused", rule);
		check(rc == -1, what);
		return;
	}

	snprintf(what, sizeof(what), "rule [%s] -> [%s]", rule, expect);
	check(rc == 0 && strcmp(out, expect) == 0, what);

	if (rc != 0 || strcmp(out, expect) != 0) {
		printf("     got [%s]\n", out);
	}
}

static void test_rules(void)
{
	rule_case("allow tcp port 22", "tcp dport 22 counter accept");
	rule_case("passthrough udp port 53", "udp dport 53 counter accept");
	rule_case("block tcp port 25", "tcp dport 25 counter drop");
	rule_case("allow all", "counter accept");
	rule_case("allow", "counter accept");
	rule_case("block", "counter drop");
	rule_case("nonsense", "counter drop");
	rule_case("allow all from 192.168.1.10", "ip saddr 192.168.1.10 counter accept");
	rule_case("allow tcp port 30000 from 192.168.1.11", "ip saddr 192.168.1.11 tcp dport 30000 counter accept");
	rule_case("block to 10.0.0.0/8", "ip daddr 10.0.0.0/8 counter drop");
	rule_case("allow tcp port 443 to 2001:db8::1", "ip6 daddr 2001:db8::1 tcp dport 443 counter accept");
	rule_case("allow all to 2001:db8::/32", "ip6 daddr 2001:db8::/32 counter accept");
	rule_case("allow udp port 1000-2000", "udp dport 1000-2000 counter accept");
	rule_case("allow udp", "meta l4proto udp counter accept");
	rule_case("allow port 80", "counter accept");
	rule_case("allow tcp port 0", NULL);
	rule_case("allow tcp port 70000", NULL);
	rule_case("allow tcp port 2000-1000", NULL);
	rule_case("allow tcp port 80;", NULL);
	rule_case("allow to 10.0.0.1; flush ruleset", NULL);
	rule_case("allow to 10.0.0.300", NULL);
	rule_case("allow to 10.0.0.0/33", NULL);
	rule_case("allow tcp port", NULL);
	rule_case("allow icmp", NULL);
}

static void test_helpers(void)
{
	check(fw_addr_family("192.168.1.1") == 4, "IPv4 address");
	check(fw_addr_family("192.168.1.0/24") == 4, "IPv4 prefix");
	check(fw_addr_family("2001:db8::1") == 6, "IPv6 address");
	check(fw_addr_family("fe80::1/64") == 6, "IPv6 prefix");
	check(fw_addr_family("example.com") == 0, "a name is not an address");
	check(fw_addr_family("1.2.3.4/") == 0, "an empty prefix is refused");
	check(fw_addr_same("2001:db8:0::1", "2001:DB8::1"), "IPv6 addresses written two ways");
	check(!fw_addr_same("10.0.0.1", "10.0.0.10"), "different IPv4 addresses");
	check(fw_mac_valid("02:00:00:00:00:ab"), "MAC");
	check(!fw_mac_valid("02:00:00:00:00:ab\n"), "MAC with a newline");
	check(!fw_mac_valid("02:00:00:00:00"), "short MAC");
}

static struct fw_setup sample_setup(void)
{
	struct fw_setup setup;

	memset(&setup, 0, sizeof(setup));
	setup.gw_interface = "br-test";
	setup.gw_ip = "192.168.50.1";
	setup.gw_port = 2050;
	setup.redirect_gw_fqdn = 1;
	setup.fas_ip4 = "192.168.50.20";
	setup.fas_ip6 = "2001:db8:50::20";
	setup.fas_port = 443;
	setup.mark_trusted = 0x20000;
	setup.mark_authenticated = 0x10000;
	setup.mark_mask = 0x30000;
	setup.users_to_router = "allow%20tcp%20port%2022 allow%20tcp%20port%204443 allow%20tcp%20port";
	setup.preauthenticated_users = "allow%20tcp%20port%2080%20to%20192.168.8.8 block%20to%202001:db8:99::/48";
	setup.authenticated_users = "block%20to%20192.168.0.0/16 allow%20all";
	return setup;
}

/* Is needle in the text, before other? */
static int before(const char *text, const char *needle, const char *other)
{
	const char *a = strstr(text, needle);
	const char *b = strstr(text, other);

	return a != NULL && b != NULL && a < b;
}

static void test_setup_text(void)
{
	struct fw_buf buf;
	struct fw_setup setup = sample_setup();
	int bad;

	fw_buf_init(&buf);
	bad = fw_setup_batch(&buf, &setup);
	check(buf.failed == 0, "setup batch written");
	check(bad == 1, "one rule left out (tcp port with no number)");
	check(strncmp(buf.data, "add table inet opennds\ndelete table inet opennds\nadd table inet opennds\n", 72) == 0,
		"an old table is removed first");
	check(strstr(buf.data, "add chain inet opennds ndsMARK\n") != NULL, "marker chain");
	check(strstr(buf.data, "add chain inet opennds ndsNAT { type nat hook prerouting priority -100; }") != NULL, "nat base chain");
	check(strstr(buf.data, "ndsRDR ip daddr 192.168.50.1 tcp dport 80 counter redirect to :2050") != NULL, "gateway fqdn redirect");
	check(strstr(buf.data, "ndsRDR tcp dport 80 counter dnat ip to 192.168.50.1:2050") != NULL, "portal redirect");
	check(strstr(buf.data, "ndsNET ip daddr 192.168.50.20 tcp dport 443 counter accept") != NULL, "FAS IPv4");
	check(strstr(buf.data, "ndsNET ip6 daddr 2001:db8:50::20 tcp dport 443 counter accept") != NULL, "FAS IPv6");
	check(before(buf.data, "ndsRTR udp dport 53 counter accept", "ndsRTR tcp dport 4443 counter accept"), "essentials before the configured rules");
	check(strstr(buf.data, "ndsRTR tcp dport 22 counter accept\nadd rule inet opennds ndsRTR tcp dport 443") != NULL
		&& strstr(strstr(buf.data, "ndsRTR tcp dport 22 counter accept") + 10, "ndsRTR tcp dport 22 counter accept") == NULL,
		"a configured essential is not added twice");
	check(before(buf.data, "ndsRTR tcp dport 4443", "ndsRTR counter reject"), "users_to_router ends with reject");
	check(before(buf.data, "goto ndsAUT", "ndsNET ip daddr 192.168.8.8 tcp dport 80 counter accept"), "authenticated before the preauthenticated rules");
	check(strstr(buf.data, "ndsNET ip6 daddr 2001:db8:99::/48 counter drop") != NULL, "IPv6 preauthenticated rule");
	check(before(buf.data, "ndsAUT ip daddr 192.168.0.0/16 counter drop", "ndsAUT counter accept\nadd rule inet opennds ndsAUT counter accept"),
		"authenticated rules in the order given");
	check(strstr(buf.data, "nds_ft_INC counter return") != NULL && strstr(buf.data, "flowtable") == NULL, "no flowtable without devices");
	check(strstr(buf.data, "nd-neighbor-solicit, nd-neighbor-advert, nd-router-solicit, nd-router-advert") != NULL, "IPv6 neighbour discovery reaches the router");
	check(before(buf.data, "nd-router-advert", "ndsRTR counter reject"), "neighbour discovery is before the reject");
	check(before(buf.data, "ndsRTR counter jump ndsRTA", "ndsRTR counter reject") && strstr(buf.data, "add chain inet opennds ndsRTA\n") != NULL,
		"the automatic rules chain is used before the reject");
	fw_buf_free(&buf);

	// Automatic users_to_router rules
	{
		struct fw_auto_port ports[FW_AUTO_PORTS_MAX];
		struct fw_auto_port other[FW_AUTO_PORTS_MAX];
		int count = 0;
		int other_count = 0;

		count = fw_auto_port_add(ports, count, 8443, "local FAS");
		count = fw_auto_port_add(ports, count, 0, "apmond");
		check(count == 1, "port 0 (not in use) is not added");
		count = fw_auto_port_add(ports, count, 2468, "apmond");
		count = fw_auto_port_add(ports, count, 2468, "apmond");
		count = fw_auto_port_add(ports, count, 70000, "bad");
		check(count == 2, "a port already there or out of range is not added");
		other_count = fw_auto_port_add(other, other_count, 8443, "local FAS");
		check(!fw_auto_ports_same(ports, count, other, other_count), "lists that differ are not the same");
		other_count = fw_auto_port_add(other, other_count, 2468, "apmond");
		check(fw_auto_ports_same(ports, count, other, other_count), "the same lists are the same");

		setup = sample_setup();
		setup.auto_ports = ports;
		setup.auto_count = count;
		fw_buf_init(&buf);
		fw_setup_batch(&buf, &setup);
		check(strstr(buf.data, "add rule inet opennds ndsRTA tcp dport 8443 counter accept comment \"local FAS\"\n") != NULL
			&& strstr(buf.data, "add rule inet opennds ndsRTA tcp dport 2468 counter accept comment \"apmond\"\n") != NULL,
			"the automatic rules are in the setup");
		fw_buf_free(&buf);

		fw_buf_init(&buf);
		fw_auto_ports_batch(&buf, ports, 1);
		check(strcmp(buf.data, "flush chain inet opennds ndsRTA\nadd rule inet opennds ndsRTA tcp dport 8443 counter accept comment \"local FAS\"\n") == 0,
			"a change replaces the automatic rules");
		fw_buf_free(&buf);

		check(fw_apmond_port(NULL, NULL, 1) == 2468, "apmond enabled with no options uses port 2468");
		check(fw_apmond_port("1", "3000", 1) == 3000, "the apmond port option is used");
		check(fw_apmond_port("1", "0", 1) == 2468 && fw_apmond_port("1", "65536", 1) == 2468 && fw_apmond_port("1", "12a", 1) == 2468,
			"a port that is not valid gives 2468");
		check(fw_apmond_port("0", "3000", 1) == 0, "apmond disabled in its config gives no rule");
		check(fw_apmond_port("1", "3000", 0) == 0, "apmond not enabled at boot gives no rule");
	}

	// A newline in the interface name must not get into a batch
	setup.gw_interface = "br-lan\nflush ruleset";
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(buf.failed == 1, "an interface name that is not valid stops the batch");
	fw_buf_free(&buf);

	setup = sample_setup();
	setup.flow_devices = "eth0 br-test";
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(strstr(buf.data, "add flowtable inet opennds ndsft { hook ingress priority -100; devices = { \"eth0\", \"br-test\" }; }") != NULL, "flowtable");
	check(strstr(buf.data, "nds_ft_OUT ip6 saddr @ndsftSKIP6 counter return") != NULL, "IPv6 offload skip");
	check(before(buf.data, "nds_ft_INC meta l4proto { tcp, udp } flow add @ndsft counter", "nds_ft_INC counter return"), "offload then return");
	fw_buf_free(&buf);

	fw_buf_init(&buf);
	fw_flowtable_batch(&buf, "eth1;", 1);
	check(strstr(buf.data, "delete flowtable inet opennds ndsft") != NULL && strstr(buf.data, "add flowtable") == NULL, "flowtable removed for a bad device name");
	fw_buf_free(&buf);
}

static void test_client_text(void)
{
	struct fw_buf buf;
	struct fw_client client;

	memset(&client, 0, sizeof(client));
	client.ip = "2001:db8:50::10";
	client.mac = "02:00:00:00:00:10";
	client.mark = 0x10000;
	client.out_packets = 3;
	client.out_bytes = 300;
	client.down_limit = 1000;
	client.down_burst = 20;

	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == 0, "IPv6 client batch");
	check(strstr(buf.data, "insert rule inet opennds ndsOUT ip6 saddr 2001:db8:50::10 ether saddr 02:00:00:00:00:10 counter packets 3 bytes 300 meta mark set meta mark or 0x10000") != NULL,
		"IPv6 upload mark rule with its counters");
	check(strstr(buf.data, "ndsDLR ip6 daddr 2001:db8:50::10 limit rate 1000/minute burst 20 packets counter return") != NULL, "download limit");
	check(strstr(buf.data, "ndsULR ip6 saddr 2001:db8:50::10 counter return") != NULL, "no upload limit");
	fw_buf_free(&buf);

	client.ip = "10.0.0.1/8";
	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == -1, "a prefix is not a client address");
	fw_buf_free(&buf);
}

/* With the real nft, in a new network namespace */

static char *chain_text(const char *chain)
{
	char *text = fw_list_chain(FW_TABLE, chain);

	if (text == NULL) {
		return strdup("");
	}

	return text;
}

static int chain_has(const char *chain, const char *needle)
{
	char *text = chain_text(chain);
	int found = (strstr(text, needle) != NULL);

	if (!found) {
		printf("     [%s] not in:\n%s", needle, text);
	}

	free(text);
	return found;
}

struct seen {
	char ip[64];
	unsigned long long packets;
	unsigned long long bytes;
	int count;
};

static void counter_cb(const char *ip, unsigned long long packets, unsigned long long bytes, void *ctx)
{
	struct seen *seen = ctx;

	snprintf(seen->ip, sizeof(seen->ip), "%s", ip);
	seen->packets = packets;
	seen->bytes = bytes;
	seen->count++;
}

static void test_offload_off(void)
{
	char base[] = "/tmp/test_fw.XXXXXX";
	char confdir[300];
	char savedir[300];
	char path[400];
	char value[16];
	FILE *fp;

	if (mkdtemp(base) == NULL) {
		check(0, "temp directory");
		return;
	}

	snprintf(confdir, sizeof(confdir), "%s/config", base);
	snprintf(savedir, sizeof(savedir), "%s/save", base);
	mkdir(confdir, 0700);
	mkdir(savedir, 0700);
	snprintf(path, sizeof(path), "%s/firewall", confdir);
	fp = fopen(path, "w");

	if (fp == NULL) {
		check(0, "firewall config written");
		return;
	}

	fputs("config defaults\n\toption input 'REJECT'\n\toption flow_offloading '1'\n\toption flow_offloading_hw '1'\n\n"
		"config zone\n\toption name 'lan'\n", fp);
	fclose(fp);
	cfg_set_dirs(confdir, savedir);

	check(fw_fw4_offload_off() == 1, "fw4 offload was on and is turned off");
	check(cfg_get_option("firewall", "defaults", "flow_offloading", value, sizeof(value)) == 0 && strcmp(value, "0") == 0, "flow_offloading is 0");
	check(cfg_get_option("firewall", "defaults", "flow_offloading_hw", value, sizeof(value)) == 0 && strcmp(value, "0") == 0, "flow_offloading_hw is 0");
	check(cfg_get_option("firewall", "defaults", "input", value, sizeof(value)) == 0 && strcmp(value, "REJECT") == 0, "other options kept");
	check(fw_fw4_offload_off() == 0, "fw4 offload already off");

	cfg_set_dirs(NULL, NULL);
}

static void test_real_nft(void)
{
	struct fw_buf buf;
	struct fw_setup setup = sample_setup();
	struct fw_client client;
	struct seen seen;
	unsigned long long packets = 99;
	unsigned long long bytes = 99;
	char chain[64];
	char *listing;
	int rc;

	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	rc = fw_buf_run(&buf);
	check(rc == 0, "nft loads the whole ruleset");

	if (rc != 0) {
		printf("%s", buf.data);
	}

	fw_buf_free(&buf);
	check(fw_table_present() == 1, "the marker chain is there");
	check(chain_has(FW_CHAIN_REDIRECT, "dnat ip to 192.168.50.1:2050"), "redirect loaded");
	check(chain_has(FW_CHAIN_TO_ROUTER, "tcp dport 4443 counter packets 0 bytes 0 accept"), "users_to_router loaded");

	// Loading it again replaces it rather than adding to it
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(fw_buf_run(&buf) == 0, "the ruleset loads again over itself");
	fw_buf_free(&buf);

	// Two clients, IPv4 and IPv6
	memset(&client, 0, sizeof(client));
	client.ip = "192.168.50.10";
	client.mac = "02:00:00:00:00:10";
	client.mark = 0x10000;
	client.out_packets = 7;
	client.out_bytes = 700;
	fw_buf_init(&buf);
	fw_client_batch(&buf, &client);
	client.ip = "2001:db8:50::11";
	client.mac = "02:00:00:00:00:11";
	client.out_packets = 0;
	client.out_bytes = 0;
	client.in_packets = 5;
	client.in_bytes = 500;
	fw_client_batch(&buf, &client);
	check(fw_buf_run(&buf) == 0, "client rules load");
	fw_buf_free(&buf);

	memset(&seen, 0, sizeof(seen));
	check(fw_counters_read(FW_CHAIN_OUTGOING, counter_cb, &seen) == 2, "two upload counters read");
	memset(&seen, 0, sizeof(seen));
	fw_counters_read(FW_CHAIN_INCOMING, counter_cb, &seen);
	check(seen.count == 2, "two download counters read");

	// The IPv6 client is first: rules are inserted at the top
	check(fw_addr_same(seen.ip, "192.168.50.10") || fw_addr_same(seen.ip, "2001:db8:50::11"), "a client address read back");
	check(chain_has(FW_CHAIN_OUTGOING, "ip saddr 192.168.50.10 ether saddr 02:00:00:00:00:10 counter packets 7 bytes 700"), "counters start from the values given");
	check(chain_has(FW_CHAIN_INCOMING, "ip6 daddr 2001:db8:50::11 counter packets 5 bytes 500"), "IPv6 download counters");

	check(fw_rate_replace(FW_CHAIN_UPLOAD_RATE, "2001:db8:50::11", 600, 10, 4, 40) == 0, "upload limit set");
	check(chain_has(FW_CHAIN_UPLOAD_RATE, "ip6 saddr 2001:db8:50::11 limit rate 600/minute burst 10 packets counter packets 4 bytes 40 return"), "upload limit rule");
	check(fw_rate_replace(FW_CHAIN_UPLOAD_RATE, "2001:db8:50::11", 0, 0, 4, 40) == 0, "upload limit removed");
	check(chain_has(FW_CHAIN_UPLOAD_RATE, "ip6 saddr 2001:db8:50::11 counter packets 4 bytes 40 return"), "rule with no limit");
	check(fw_rate_replace(FW_CHAIN_DOWNLOAD_RATE, "192.168.50.99", 600, 10, 0, 0) == -1, "no rule for an unknown client");

	check(fw_jump_counter(FW_CHAIN_MANGLE_PRE, FW_CHAIN_OUTGOING, &packets, &bytes) == 0 && packets == 0 && bytes == 0, "total upload counter");

	// Deleting one client leaves the other
	check(fw_delete_matching(FW_CHAIN_OUTGOING, "192.168.50.10") == 1, "upload rule deleted");
	check(fw_delete_matching(FW_CHAIN_UPLOAD_RATE, "192.168.50.10") == 2, "upload rate rules deleted");
	check(fw_delete_matching(FW_CHAIN_INCOMING, "2001:db8:50:0::11") == 1, "IPv6 rule deleted, written another way");
	check(fw_delete_matching(FW_CHAIN_INCOMING, "192.168.50.1") == 0, "192.168.50.1 does not match 192.168.50.10");
	check(chain_has(FW_CHAIN_OUTGOING, "2001:db8:50::11"), "the other client stays");

	// Sets
	check(fw_set_element(1, FW_SET_FT_SKIP6, "2001:db8:50::11") == 0, "IPv6 skip element added");
	check(fw_set_element(1, FW_SET_AUTH6, "02:00:00:00:00:11") == 0, "MAC element added");
	check(fw_set_element(0, FW_SET_AUTH6, "02:00:00:00:00:11") == 0, "MAC element deleted");
	check(fw_set_element(1, FW_SET_FT_SKIP, "not-an-address") == -1, "a bad element is refused");

	// Trusted MACs
	fw_buf_init(&buf);
	fw_trust_batch(&buf, "02:00:00:00:00:AA", 0x20000);
	check(fw_buf_run(&buf) == 0, "trusted MAC added");
	fw_buf_free(&buf);
	check(fw_delete_matching(FW_CHAIN_TRUSTED, "02:00:00:00:00:aa") == 1, "trusted MAC removed");

	// users_to_router, with a stand-in for the fw4 input chains
	check(fw_u2r_chain("br-test", chain, sizeof(chain)) == -1, "no fw4");
	rc = fw_nft_batch("add table inet fw4\n"
		"add chain inet fw4 input { type filter hook input priority 0; policy accept; }\n"
		"add chain inet fw4 input_lan\n"
		"add chain inet fw4 input_wan\n"
		"add rule inet fw4 input iifname \"lo\" accept\n"
		"add rule inet fw4 input iifname { \"br-test\", \"br-alias\" } jump input_lan comment \"!fw4: Handle lan IPv4/IPv6 input traffic\"\n"
		"add rule inet fw4 input iifname \"wan0\" jump input_wan\n"
		"add rule inet fw4 input_lan counter reject\n");
	check(rc == 0, "stand-in fw4 loaded");
	check(fw_u2r_chain("br-test", chain, sizeof(chain)) == 0 && strcmp(chain, "input_lan") == 0, "fw4 chain for the gateway interface");
	check(fw_u2r_chain("br-none", chain, sizeof(chain)) == 1, "no fw4 chain for another interface");
	check(fw_u2r_present("input_lan") == 0, "users_to_router not there yet");
	check(fw_u2r_add("input_lan") == 0, "users_to_router added");
	check(fw_u2r_present("input_lan") == 1, "users_to_router there");
	check(fw_u2r_add("input_wan") == 0, "a second one, elsewhere");
	check(fw_u2r_remove() == 2, "both removed");
	check(fw_u2r_present("input_lan") == 0, "users_to_router gone");
	check(fw_u2r_present("input_nope") == -1, "a chain that is not there");

	// The table goes, as when another program flushes the ruleset
	check(fw_table_destroy() == 0, "table deleted");
	check(fw_table_present() == 0, "the marker chain has gone");
	check(fw_table_destroy() == 0, "deleting it again is fine");
	check(fw_delete_matching(FW_CHAIN_OUTGOING, "192.168.50.10") == -1, "no chain to read");

	// Tables left by openNDS v11 go; another table stays
	rc = fw_nft_batch(
		"add table inet nds_filter\n"
		"add chain inet nds_filter ndsNET\n"
		"add table inet nds_nat\n"
		"add table inet keepme\n");
	check(rc == 0, "v11 tables made");
	check(fw_v11_tables_destroy() == 0, "v11 tables deleted");
	listing = fw_list_table("inet nds_filter");
	check(listing == NULL, "nds_filter has gone");
	free(listing);
	listing = fw_list_table("inet nds_nat");
	check(listing == NULL, "nds_nat has gone");
	free(listing);
	listing = fw_list_table("inet keepme");
	check(listing != NULL, "another table is left alone");
	free(listing);
	check(fw_v11_tables_destroy() == 0, "deleting them again is fine");
	fw_nft_batch("delete table inet keepme\n");
	fw_nft_batch("delete table inet fw4\n");
}

int main(void)
{
	test_rules();
	test_helpers();
	test_setup_text();
	test_client_text();

	if (getenv("TEST_NFT") != NULL && strcmp(getenv("TEST_NFT"), "1") == 0) {
		test_offload_off();
		test_real_nft();
	} else {
		printf("skip the tests with the real nft (TEST_NFT=1)\n");
	}

	return finish("fw");
}
