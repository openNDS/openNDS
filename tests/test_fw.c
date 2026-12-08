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
	check(before(buf.data, "ndsAUT ip daddr 192.168.0.0/16 counter drop", "ndsAUT counter accept\n"),
		"authenticated rules in the order given");
	check(strstr(buf.data, "ndsAUT counter accept\nadd rule inet opennds ndsAUT counter accept") == NULL,
		"no accept after allow all, which it could never reach");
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

	// The IPv6 redirect, when the gateway has an IPv6 address
	setup = sample_setup();
	setup.gw_ip6 = "2001:db8:50::1";
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(strstr(buf.data, "add rule inet opennds ndsRDR meta nfproto ipv6 tcp dport 80 counter dnat ip6 to [2001:db8:50::1]:2050\n") != NULL,
		"IPv6 clients are redirected to the gateway's IPv6 address");
	check(strstr(buf.data, "add rule inet opennds ndsRDR ip6 daddr 2001:db8:50::1 tcp dport 80 counter redirect to :2050\n") != NULL,
		"http to the gateway's IPv6 address goes to the portal port");
	check(before(buf.data, "ndsRDR meta mark & 0x30000 == 0x10000 counter return", "dnat ip6 to"), "authenticated clients are not redirected");
	fw_buf_free(&buf);

	// The redirect chain alone, for a new gateway IPv6 address
	setup = sample_setup();
	setup.gw_ip6 = "fd00:50::1";
	fw_buf_init(&buf);
	check(fw_redirect_batch(&buf, &setup) == 0 && buf.failed == 0, "redirect batch written");
	check(strncmp(buf.data, "flush chain inet opennds ndsRDR\n", 32) == 0, "the redirect chain is emptied first");
	check(strstr(buf.data, "ndsRDR meta nfproto ipv6 tcp dport 80 counter dnat ip6 to [fd00:50::1]:2050\n") != NULL
		&& strstr(buf.data, "ndsRDR ip6 daddr fd00:50::1 tcp dport 80 counter redirect to :2050\n") != NULL,
		"the new IPv6 address is used");
	check(strstr(buf.data, "ndsRDR tcp dport 80 counter dnat ip to 192.168.50.1:2050\n") != NULL
		&& strstr(buf.data, "ndsRDR ip6 daddr 2001:db8:50::20 tcp dport 443 counter accept\n") != NULL,
		"the IPv4 redirect and the FAS rules are built again too");
	check(before(buf.data, "dnat ip to", "ndsRDR counter accept\n") && strstr(buf.data, "add table") == NULL && strstr(buf.data, "ndsRTR") == NULL,
		"only the redirect chain");
	fw_buf_free(&buf);

	setup.gw_ip6 = NULL;
	fw_buf_init(&buf);
	check(fw_redirect_batch(&buf, &setup) == 0 && strstr(buf.data, "ip6 to") == NULL && strstr(buf.data, "ip6 daddr fd00") == NULL,
		"no IPv6 redirect when the address has gone");
	fw_buf_free(&buf);

	setup.gw_ip = "not an address";
	fw_buf_init(&buf);
	check(fw_redirect_batch(&buf, &setup) == -1 && buf.failed == 1, "no redirect batch for a bad gateway address");
	fw_buf_free(&buf);

	// Does the authenticated ruleset end with allow all?
	check(fw_ruleset_ends_with_accept("block%20to%20192.168.0.0/16 allow%20all") == 1, "ends with allow all");
	check(fw_ruleset_ends_with_accept("allow%20all ") == 1, "trailing space");
	check(fw_ruleset_ends_with_accept("allow%20all block%20tcp%20port%2025") == 0, "allow all not last");
	check(fw_ruleset_ends_with_accept("allow%20tcp%20port%2080") == 0, "a rule with a port is not everything");
	check(fw_ruleset_ends_with_accept("allow%20all%20to%2010.0.0.0/8") == 0, "allow all to a network is not everything");
	check(fw_ruleset_ends_with_accept("") == 0 && fw_ruleset_ends_with_accept(NULL) == 0, "an empty ruleset");

	setup = sample_setup();
	setup.authenticated_users = "block%20tcp%20port%2025";
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(strstr(buf.data, "ndsAUT tcp dport 25 counter drop\nadd rule inet opennds ndsAUT counter accept\n") != NULL,
		"without allow all, what the rules do not match is accepted");
	fw_buf_free(&buf);

	setup = sample_setup();
	setup.gw_ip6 = "2001:db8:50::1/64";
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(strstr(buf.data, "dnat ip6") == NULL, "a prefix is not used as the IPv6 portal address");
	fw_buf_free(&buf);

	setup = sample_setup();
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(strstr(buf.data, "dnat ip6") == NULL, "no IPv6 redirect without a gateway IPv6 address");
	fw_buf_free(&buf);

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
	check(strstr(buf.data, "add flowtable inet opennds ndsft { hook ingress priority -100; devices = { \"eth0\", \"br-test\" }; counter; }") != NULL, "flowtable, with the conntrack counter flag");
	check(strstr(buf.data, "ndsftSKIP") == NULL, "no offload skip sets: every client is offloaded");
	check(strstr(buf.data, "ndsAUTH6") == NULL, "no ndsAUTH6 set any more");
	check(before(buf.data, "nds_ft_INC meta l4proto { tcp, udp } flow add @ndsft counter", "nds_ft_INC counter return"), "offload then return");
	fw_buf_free(&buf);

	fw_buf_init(&buf);
	fw_flowtable_batch(&buf, "eth1;", 1);
	check(strstr(buf.data, "delete flowtable inet opennds ndsft") != NULL && strstr(buf.data, "add flowtable") == NULL, "flowtable removed for a bad device name");
	check(strstr(buf.data, "nds_ft_INC counter return") != NULL && strstr(buf.data, "nds_ft_OUT counter return") != NULL,
		"with no flowtable the offload chains only return");
	fw_buf_free(&buf);

	// Startup with no devices yet: the chains only return
	setup = sample_setup();
	setup.flow_devices = NULL;
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(strstr(buf.data, "flow add") == NULL && strstr(buf.data, "add flowtable") == NULL, "no devices at startup: no flowtable");
	check(before(buf.data, "flush chain inet opennds nds_ft_INC", "add rule inet opennds nds_ft_INC counter return"),
		"no devices at startup: the offload chain is emptied, then returns");
	fw_buf_free(&buf);

	/* The devices found later (replace 0, as firewall_flowtable_update does the first
	 * time): the chains are flushed first, so flow add comes before the return that
	 * the startup batch left there
	 */
	fw_buf_init(&buf);
	fw_flowtable_batch(&buf, "lan1 lan2 m-11s-r0p0", 0);
	check(strstr(buf.data, "delete flowtable") == NULL, "first flowtable: nothing to delete");
	check(strstr(buf.data, "devices = { \"lan1\", \"lan2\", \"m-11s-r0p0\" }") != NULL, "first flowtable: the member ports");
	check(before(buf.data, "flush chain inet opennds nds_ft_INC", "nds_ft_INC meta l4proto { tcp, udp } flow add @ndsft counter"),
		"download offload chain flushed before flow add");
	check(before(buf.data, "flush chain inet opennds nds_ft_OUT", "nds_ft_OUT meta l4proto { tcp, udp } flow add @ndsft counter"),
		"upload offload chain flushed before flow add");
	check(before(buf.data, "nds_ft_OUT meta l4proto { tcp, udp } flow add @ndsft counter", "nds_ft_OUT counter return"),
		"upload flow add before its return");
	fw_buf_free(&buf);

	// A change of devices: flushed, old flowtable deleted, then the new one
	fw_buf_init(&buf);
	fw_flowtable_batch(&buf, "lan2 phy0-ap0", 1);
	check(before(buf.data, "flush chain inet opennds nds_ft_INC", "delete flowtable inet opennds ndsft")
		&& before(buf.data, "delete flowtable inet opennds ndsft", "add flowtable inet opennds ndsft"),
		"replace: flush, delete, then add");
	check(before(buf.data, "nds_ft_INC meta l4proto { tcp, udp } flow add @ndsft counter", "nds_ft_INC counter return"),
		"replace: flow add before the return");
	fw_buf_free(&buf);
}

static void test_client_text(void)
{
	struct fw_buf buf;
	struct fw_client client;

	memset(&client, 0, sizeof(client));
	client.id = 7;
	client.ip = "192.168.50.10";
	client.mac = "02:00:00:00:00:10";
	client.ip6[0] = "2001:db8:50::10";
	client.ip6[1] = "fd00:50::10";
	client.ip6_count = 2;
	client.mark = 0x10000;
	client.out_packets = 3;
	client.out_bytes = 300;
	client.down_limit = 250000;
	client.down_burst = 62500;

	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == 0, "dual stack client batch");
	check(strstr(buf.data, "add counter inet opennds ndsUP_7 { packets 3 bytes 300 }\n") != NULL, "upload counter object with its start values");
	check(strstr(buf.data, "add counter inet opennds ndsDN_7 { packets 0 bytes 0 }\n") != NULL, "download counter object");
	check(strstr(buf.data, "add set inet opennds ndsC6_7 { type ipv6_addr; flags dynamic,timeout; timeout 1d; }\n") != NULL, "IPv6 address set");
	check(strstr(buf.data, "add element inet opennds ndsC6_7 { 2001:db8:50::10, fd00:50::10 }\n") != NULL, "known IPv6 addresses");
	check(strstr(buf.data, "insert rule inet opennds ndsOUT ether saddr 02:00:00:00:00:10 ip saddr 192.168.50.10 counter name \"ndsUP_7\" meta mark set meta mark or 0x10000 comment \"ndsc7\"") != NULL,
		"IPv4 upload rule uses the shared counter");
	check(strstr(buf.data, "insert rule inet opennds ndsOUT ether saddr 02:00:00:00:00:10 ip6 saddr != fe80::/10 update @ndsC6_7 { ip6 saddr } counter name \"ndsUP_7\"") != NULL,
		"IPv6 upload rule learns the source address");
	check(strstr(buf.data, "ndsINC ip daddr 192.168.50.10 counter name \"ndsDN_7\"") != NULL
		&& strstr(buf.data, "ndsINC ip6 daddr @ndsC6_7 counter name \"ndsDN_7\"") != NULL, "download rules for both families");
	check(strstr(buf.data, "add limit netdev opennds ndsDL_7 { rate 250000 bytes/second burst 62500 bytes }\n") != NULL, "download limit object in the rate limit table");
	check(strstr(buf.data, "add rule netdev opennds ndsDLR ether daddr 02:00:00:00:00:10 limit name \"ndsDL_7\" return comment \"ndsc7\"\n") != NULL,
		"one download limit by MAC, for both families");
	check(before(buf.data, "limit name \"ndsDL_7\" return", "add rule netdev opennds ndsDLR ether daddr 02:00:00:00:00:10 counter drop comment \"ndsc7\"\n"),
		"over the limit: dropped");
	check(strstr(buf.data, "ndsULR") == NULL && strstr(buf.data, "ndsUL_7") == NULL, "no upload limit: no upload rules");
	check(strstr(buf.data, "ip daddr 192.168.50.10 limit") == NULL, "no rate rules in the inet table");
	check(strstr(buf.data, "limit rate") == NULL, "no per rule limits");
	fw_buf_free(&buf);

	// A burst of 0 is worked out from the rate
	client.down_burst = 0;
	client.up_limit = 12500;
	client.up_burst = 0;
	fw_buf_init(&buf);
	fw_client_batch(&buf, &client);
	check(strstr(buf.data, "ndsDL_7 { rate 250000 bytes/second burst 62500 bytes }") != NULL, "download burst: a quarter of a second of the rate");
	check(strstr(buf.data, "ndsUL_7 { rate 12500 bytes/second burst 10000 bytes }") != NULL, "upload burst of a low rate: the minimum");
	check(strstr(buf.data, "add rule netdev opennds ndsULR ether saddr 02:00:00:00:00:10 limit name \"ndsUL_7\" return comment \"ndsc7\"\n") != NULL, "upload limit by source MAC");
	fw_buf_free(&buf);
	check(fw_rate_bytes(2000) == 250000 && fw_rate_bytes(0) == 0, "kbit/s to bytes/s: 2000 kbit/s is 250000 bytes/s");
	check(fw_rate_burst(250000) == 62500 && fw_rate_burst(1000000) == 250000, "burst is a quarter second");
	check(fw_rate_burst(0) == FW_RATE_BURST_MIN && fw_rate_burst(39999) == FW_RATE_BURST_MIN && fw_rate_burst(40004) == 10001, "burst minimum");

	// A client known only by an IPv6 address
	memset(&client, 0, sizeof(client));
	client.id = 8;
	client.ip = "2001:db8:50::11";
	client.mac = "02:00:00:00:00:11";
	client.mark = 0x10000;
	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == 0, "IPv6 only client batch");
	check(strstr(buf.data, "add element inet opennds ndsC6_8 { 2001:db8:50::11 }\n") != NULL, "its address goes in the set");
	check(strstr(buf.data, " ip saddr ") == NULL && strstr(buf.data, " ip daddr ") == NULL, "no IPv4 rules");
	fw_buf_free(&buf);

	client.ip = "10.0.0.1/8";
	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == -1, "a prefix is not a client address");
	fw_buf_free(&buf);

	client.ip = "10.0.0.1";
	client.id = 0;
	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == -1, "id 0 is refused");
	fw_buf_free(&buf);

	client.id = 9;
	client.mac = "02:00:00:00:00:1\n";
	fw_buf_init(&buf);
	check(fw_client_batch(&buf, &client) == -1, "a bad MAC is refused");
	fw_buf_free(&buf);
}

static void test_counters_parse(void);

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

/* Is needle in the chain of the rate limit table? Prints nothing */
static int rate_chain_has(const char *chain, const char *needle)
{
	char *text = fw_list_chain(FW_RATE_TABLE, chain);
	int found;

	if (text == NULL) {
		return 0;
	}

	found = (strstr(text, needle) != NULL);
	free(text);
	return found;
}

/* Is needle in the chain? Prints nothing */
static int chain_text_has(const char *chain, const char *needle)
{
	char *text = chain_text(chain);
	int found = (strstr(text, needle) != NULL);

	free(text);
	return found;
}

struct seen {
	unsigned int id[8];
	int upload[8];
	unsigned long long packets[8];
	unsigned long long bytes[8];
	int count;
};

static void counter_cb(unsigned int id, int upload, unsigned long long packets, unsigned long long bytes, void *ctx)
{
	struct seen *seen = ctx;

	if (seen->count < 8) {
		seen->id[seen->count] = id;
		seen->upload[seen->count] = upload;
		seen->packets[seen->count] = packets;
		seen->bytes[seen->count] = bytes;
	}

	seen->count++;
}

/* The counter of client id in one direction, or -1 */
static long long seen_bytes(const struct seen *seen, unsigned int id, int upload)
{
	int i;

	for (i = 0; i < seen->count && i < 8; i++) {
		if (seen->id[i] == id && seen->upload[i] == upload) {
			return (long long)seen->bytes[i];
		}
	}

	return -1;
}

static void test_counters_parse(void)
{
	char listing[] = "table inet opennds {\n"
		"\tcounter ndsUP_3 {\n\t\tpackets 7 bytes 700\n\t}\n"
		"\tcounter ndsDN_3 {\n\t\tpackets 5 bytes 500\n\t}\n"
		"\tcounter other {\n\t\tpackets 1 bytes 1\n\t}\n"
		"\tcounter ndsXX_4 {\n\t\tpackets 1 bytes 1\n\t}\n"
		"\tcounter ndsUP_12 {\n\t\tpackets 0 bytes 0\n\t}\n"
		"}\n";
	struct seen seen;

	memset(&seen, 0, sizeof(seen));
	check(fw_counters_parse(listing, counter_cb, &seen) == 3, "three client counters parsed");
	check(seen_bytes(&seen, 3, 1) == 700 && seen_bytes(&seen, 3, 0) == 500 && seen_bytes(&seen, 12, 1) == 0,
		"counters by client id and direction");
	check(seen_bytes(&seen, 4, 1) == -1, "other counters are left out");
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

	setup.gw_ip6 = "2001:db8:50::1";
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
	check(chain_has(FW_CHAIN_REDIRECT, "dnat ip6 to [2001:db8:50::1]:2050"), "IPv6 redirect loaded");
	check(chain_has(FW_CHAIN_TO_ROUTER, "tcp dport 4443 counter packets 0 bytes 0 accept"), "users_to_router loaded");

	// Loading it again replaces it rather than adding to it
	fw_buf_init(&buf);
	fw_setup_batch(&buf, &setup);
	check(fw_buf_run(&buf) == 0, "the ruleset loads again over itself");
	fw_buf_free(&buf);

	// Two clients: dual stack, and IPv6 only
	memset(&client, 0, sizeof(client));
	client.id = 1;
	client.ip = "192.168.50.10";
	client.mac = "02:00:00:00:00:10";
	client.ip6[0] = "2001:db8:50::10";
	client.ip6_count = 1;
	client.mark = 0x10000;
	client.out_packets = 7;
	client.out_bytes = 700;
	fw_buf_init(&buf);
	fw_client_batch(&buf, &client);
	memset(&client, 0, sizeof(client));
	client.id = 2;
	client.ip = "2001:db8:50::11";
	client.mac = "02:00:00:00:00:11";
	client.mark = 0x10000;
	client.in_packets = 5;
	client.in_bytes = 500;
	fw_client_batch(&buf, &client);
	rc = fw_buf_run(&buf);
	check(rc == 0, "client rules load");

	if (rc != 0) {
		printf("%s", buf.data);
	}

	fw_buf_free(&buf);

	memset(&seen, 0, sizeof(seen));
	check(fw_counters_read(counter_cb, &seen) == 4, "four client counters read");
	check(seen_bytes(&seen, 1, 1) == 700 && seen_bytes(&seen, 2, 0) == 500, "counters start from the values given");
	check(chain_has(FW_CHAIN_OUTGOING, "ether saddr 02:00:00:00:00:10 ip saddr 192.168.50.10 counter name \"ndsUP_1\""), "IPv4 upload rule loaded");
	check(chain_has(FW_CHAIN_OUTGOING, "update @ndsC6_1 { ip6 saddr }"), "IPv6 upload rule loaded");
	check(chain_has(FW_CHAIN_INCOMING, "ip6 daddr @ndsC6_2 counter name \"ndsDN_2\""), "IPv6 download rule loaded");
	check(fw_client_add_ip6(1, "2001:db8:50::99") == 0, "an address added to a client set");
	check(fw_client_add_ip6(1, "192.168.50.99") == -1, "an IPv4 address is not added to the set");

	memset(&client, 0, sizeof(client));
	client.id = 2;
	client.ip = "2001:db8:50::11";
	client.mac = "02:00:00:00:00:11";
	client.up_limit = 75000;
	client.up_burst = 18750;
	check(fw_client_rate_replace(&client, 1) == 0, "upload limit set");
	check(rate_chain_has(FW_CHAIN_UPLOAD_RATE, "ether saddr 02:00:00:00:00:11 limit name \"ndsUL_2\" return comment \"ndsc2\""), "upload limit rule");
	listing = fw_list_chain(FW_RATE_TABLE, FW_CHAIN_UPLOAD_RATE);
	check(before(listing, "limit name \"ndsUL_2\" return", "ether saddr 02:00:00:00:00:11 counter packets 0 bytes 0 drop"),
		"the return comes before the drop");
	free(listing);
	client.up_limit = 0;
	check(fw_client_rate_replace(&client, 1) == 0, "upload limit removed");
	check(!rate_chain_has(FW_CHAIN_UPLOAD_RATE, "ndsc2\""), "no limit: no rules");
	client.id = 99;
	check(fw_client_rate_replace(&client, 0) == 0, "no limit for a client with no rules: nothing to do");

	check(fw_jump_counter(FW_CHAIN_MANGLE_PRE, FW_CHAIN_OUTGOING, &packets, &bytes) == 0 && packets == 0 && bytes == 0, "total upload counter");

	// Deleting one client leaves the other
	check(fw_client_delete(1) == 4, "client 1: its four rules deleted (no limits)");
	check(!chain_text_has(FW_CHAIN_OUTGOING, "ndsc1\""), "client 1 rules gone");
	memset(&seen, 0, sizeof(seen));
	check(fw_counters_read(counter_cb, &seen) == 2 && seen_bytes(&seen, 1, 1) == -1, "client 1 counters gone");
	check(chain_has(FW_CHAIN_OUTGOING, "ndsc2"), "the other client stays");
	check(fw_client_delete(1) == 0, "deleting it again is fine");

	// A client with limits: deleting it takes its rate rules and limits too
	client.id = 2;
	client.up_limit = 75000;
	client.down_limit = 900;
	check(fw_client_rate_replace(&client, 1) == 0 && fw_client_rate_replace(&client, 0) == 0, "both limits set");
	check(rate_chain_has(FW_CHAIN_DOWNLOAD_RATE, "ether daddr 02:00:00:00:00:11 limit name \"ndsDL_2\" return comment \"ndsc2\""), "download limit rule");
	check(fw_client_delete(2) == 2 + 4, "client 2: its two rules and its four rate rules deleted");
	check(!rate_chain_has(FW_CHAIN_DOWNLOAD_RATE, "ndsc2\"") && !rate_chain_has(FW_CHAIN_UPLOAD_RATE, "ndsc2\""), "its rate rules gone");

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
	check(fw_client_delete(2) == -1, "no chain to read");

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
	test_counters_parse();

	if (getenv("TEST_NFT") != NULL && strcmp(getenv("TEST_NFT"), "1") == 0) {
		test_offload_off();
		test_real_nft();
	} else {
		printf("skip the tests with the real nft (TEST_NFT=1)\n");
	}

	return finish("fw");
}
