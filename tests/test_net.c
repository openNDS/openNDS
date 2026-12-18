/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_net.c
    @brief Tests for lib/net.c and lib/clientif.c. Run inside tests/net-setup.sh,
    which builds the test network in a new network namespace.
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <libubox/blobmsg.h>
#include <libubox/blobmsg_json.h>

#include "test_common.h"
#include <linux/if_addr.h>
#include "lib/net.h"
#include "lib/clientif.h"

static void write_text(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(1);
	}

	fputs(text, fp);
	fclose(fp);
}

/* Does the ping stub's log hold this line? */
static int ping_logged(const char *line)
{
	const char *log = getenv("NDS_PING_LOG");
	char buf[256];
	FILE *fp;
	int found = 0;

	if (log == NULL) {
		return 0;
	}

	fp = fopen(log, "r");

	if (fp == NULL) {
		return 0;
	}

	while (fgets(buf, sizeof(buf), fp) != NULL) {
		buf[strcspn(buf, "\n")] = '\0';

		if (strcmp(buf, line) == 0) {
			found = 1;
		}
	}

	fclose(fp);
	return found;
}

static void test_interfaces(void)
{
	char text[NET_ADDR_SIZE];
	int rc;

	check(net_iface_mac("br-test", text, sizeof(text)) == 0 && strcmp(text, "02:00:00:00:50:01") == 0, "mac of the gateway interface");
	check(net_iface_mac("nosuch0", text, sizeof(text)) == -1 && text[0] == '\0', "mac of a missing interface");
	check(net_iface_mac("../../etc", text, sizeof(text)) == -1, "an interface name with a slash is refused");
	check(net_iface_mac("br-test", text, 5) == -1, "mac into a short buffer");

	check(net_iface_is_up("br-test") == 1, "br-test is up");
	check(net_iface_is_up("br-down") == 0, "br-down is down");
	check(net_iface_is_up("nosuch0") == -1, "a missing interface is neither");

	check(net_iface_is_noarp("ppp0") == 1, "a device with ARP off is NOARP, as PPPoE");
	check(net_iface_is_noarp("wan0") == 0, "a veth is not NOARP");
	check(net_iface_is_wireless("br-test") == 0, "a bridge is not wireless");

	check(net_iface_addrs("br-test", AF_INET, text, sizeof(text)) == 1 && strcmp(text, "192.168.50.1") == 0,
		"one IPv4 address: a labelled second address is not aliasing");
	check(net_iface_addrs("br-alias", AF_INET, text, sizeof(text)) == 2, "two IPv4 addresses on one name is aliasing");
	check(net_iface_addrs("br-test", AF_INET6, text, sizeof(text)) == 1 && strcmp(text, "2001:db8:50::1") == 0,
		"IPv6: the global address, not the link-local one");
	check(net_iface_addrs("br-down", AF_INET, text, sizeof(text)) == 0 && text[0] == '\0', "no address");

	check(net_addr_in_prefix("fd12:3456:789a:1::1", "fd12:3456:789a::/48") == 1, "a ULA inside its /48");
	check(net_addr_in_prefix("fd12:3456:789b::1", "fd12:3456:789a::/48") == 0, "a ULA outside the /48");
	check(net_addr_in_prefix("fd12:3456:789a::1", "fd12:3456:7880::/41") == 1 && net_addr_in_prefix("fd12:3456:787f::1", "fd12:3456:7880::/41") == 0, "a prefix not on a byte boundary");
	check(net_addr_in_prefix("10.1.2.3", "10.0.0.0/8") == 1 && net_addr_in_prefix("11.1.2.3", "10.0.0.0/8") == 0, "IPv4 prefixes");
	check(net_addr_in_prefix("fd12::1", "fd12::") == 0 && net_addr_in_prefix("fd12::1", "fd12::/129") == 0, "a bad prefix is no match");

	// How good an address is for the portal (flags as netlink IFA_FLAGS has them)
	{
		int kind;
		int global;
		int router_ula;
		int other_ula;

		global = net_ip6_rank("2001:db8:1::1", IFA_F_NOPREFIXROUTE, NULL, &kind);
		check(global == NET_IP6_RANK_GLOBAL && kind == NET_IP6_GLOBAL, "a global address is the best kind");
		check(net_ip6_rank("2001:db8:1::2", 0, NULL, NULL) > global, "a global address netifd added comes before another");
		router_ula = net_ip6_rank("fd12:3456:789a:1::1", IFA_F_NOPREFIXROUTE, "fd12:3456:789a::/48", &kind);
		check(router_ula > net_ip6_rank("2001:db8:1::2", IFA_F_TEMPORARY, NULL, NULL) && kind == NET_IP6_ROUTER_ULA,
			"the router's own ULA comes after any global address");
		other_ula = net_ip6_rank("fd12:3456:789a:1:9483:c4ff:fea4:11b7", 0, "fd12:3456:789a::/48", &kind);
		check(other_ula > router_ula && kind == NET_IP6_OTHER_ULA, "a ULA another program added in the prefix comes after the router's own");
		check(net_ip6_rank("fd99::1", IFA_F_NOPREFIXROUTE, "fd12:3456:789a::/48", NULL) > router_ula
			&& net_ip6_rank("fd99::1", IFA_F_NOPREFIXROUTE, "fd12:3456:789a::/48", NULL) < other_ula,
			"a ULA with no prefix route outside the prefix is between them");
		check(net_ip6_rank("fd99::1", 0, "fd12:3456:789a::/48", NULL) > other_ula, "any other ULA is last");
		check(net_ip6_rank("fd12:3456:789a:1::1", IFA_F_NOPREFIXROUTE | IFA_F_DEPRECATED, "fd12:3456:789a::/48", NULL) > router_ula,
			"a deprecated address after the others of its kind");
		check(net_ip6_rank("fe80::1", 0, NULL, &kind) == -1 && kind == NET_IP6_NONE, "link-local is not used");
		check(net_ip6_rank("ff02::1", 0, NULL, NULL) == -1 && net_ip6_rank("::1", 0, NULL, NULL) == -1, "multicast and loopback are not used");
		check(net_ip6_rank("2001:db8:1::1", IFA_F_TENTATIVE, NULL, NULL) == -1 && net_ip6_rank("2001:db8:1::1", IFA_F_DADFAILED, NULL, NULL) == -1,
			"tentative and duplicate addresses are not used");
		check(net_ip6_rank("192.168.1.1", 0, NULL, NULL) == -1 && net_ip6_rank("nonsense", 0, NULL, NULL) == -1, "not an IPv6 address");
		check(strcmp(net_ip6_kind_name(NET_IP6_GLOBAL), "global") == 0 && strcmp(net_ip6_kind_name(NET_IP6_ROUTER_ULA), "router ULA") == 0
			&& strcmp(net_ip6_kind_name(NET_IP6_OTHER_ULA), "other ULA") == 0 && strcmp(net_ip6_kind_name(NET_IP6_NONE), "none") == 0,
			"kind names");
	}

	// The portal address on an interface: another program's ULA first in the list, netifd's own (no prefix route) second
	{
		int kind;

		rc = system("ip -6 addr add fd12:3456:789a:1::1/64 dev br-down nodad noprefixroute && ip -6 addr add fd12:3456:789a:1:9483:c4ff:fea4:11b7/64 dev br-down nodad && ip -6 addr add fd99:1:2:3::1/64 dev br-down nodad");
		check(rc == 0, "ULAs added to br-down");
		check(net_iface_pick_ip6("br-down", "fd12:3456:789a::/48", NULL, text, sizeof(text), &kind) == 3 && strcmp(text, "fd12:3456:789a:1::1") == 0
			&& kind == NET_IP6_ROUTER_ULA, "the router's own ULA is picked, not one another program added");
		check(net_iface_pick_ip6("br-down", NULL, NULL, text, sizeof(text), &kind) == 3 && strcmp(text, "fd12:3456:789a:1::1") == 0,
			"without a ULA prefix the address with no prefix route is still picked");
		rc = system("ip -6 addr del fd12:3456:789a:1::1/64 dev br-down");
		check(net_iface_pick_ip6("br-down", "fd12:3456:789a::/48", "fd12:3456:789a:1::1", text, sizeof(text), &kind) == 2
			&& strcmp(text, "fd12:3456:789a:1:9483:c4ff:fea4:11b7") == 0 && kind == NET_IP6_OTHER_ULA,
			"when it goes, the next best is picked");
		rc = system("ip -6 addr add 2001:db8:77::1/64 dev br-down nodad");
		check(net_iface_pick_ip6("br-down", "fd12:3456:789a::/48", "fd12:3456:789a:1:9483:c4ff:fea4:11b7", text, sizeof(text), &kind) == 3
			&& strcmp(text, "2001:db8:77::1") == 0 && kind == NET_IP6_GLOBAL, "a global address that arrives is picked first");
		rc = system("ip -6 addr add 2001:db8:78::1/64 dev br-down nodad");
		check(net_iface_pick_ip6("br-down", "fd12:3456:789a::/48", "2001:db8:78::1", text, sizeof(text), NULL) == 4
			&& strcmp(text, "2001:db8:78::1") == 0, "the address in use is kept while it is as good as the best");
		check(net_iface_has_addr("br-down", "2001:db8:77:0::1") == 1, "the address is on the interface, in any spelling");
		rc = system("ip -6 addr del 2001:db8:77::1/64 dev br-down");
		check(net_iface_has_addr("br-down", "2001:db8:77::1") == 0, "a removed address is gone");
		check(net_iface_pick_ip6("nosuch0", NULL, NULL, text, sizeof(text), &kind) == 0 && text[0] == '\0' && kind == NET_IP6_NONE,
			"no interface, no address");
		rc = system("ip -6 addr flush dev br-down scope global");
		check(rc == 0, "br-down addresses removed again");
		check(net_iface_pick_ip6("br-down", NULL, NULL, text, sizeof(text), &kind) == 0 && text[0] == '\0', "no address left");
	}
}

struct neigh_seen {
	int count;
	int has_60;
	int has_link_local;
	int has_wan;
};

static void neigh_seen_cb(const char *ip, const char *mac, int state, void *ctx)
{
	struct neigh_seen *seen = ctx;

	seen->count++;

	if (strcmp(ip, "2001:db8:50::60") == 0 && strcmp(mac, "02:00:00:00:00:60") == 0 && state == NET_NEIGH_UP) {
		seen->has_60 = 1;
	}

	if (strncmp(ip, "fe80:", 5) == 0) {
		seen->has_link_local = 1;
	}

	if (strcmp(ip, "2001:db8:1::1") == 0) {
		seen->has_wan = 1;
	}
}

static void test_neigh_list(void)
{
	struct neigh_seen seen;

	memset(&seen, 0, sizeof(seen));
	check(net_neigh_list(AF_INET6, "br-test", neigh_seen_cb, &seen) >= 2 && seen.has_60, "IPv6 neighbours listed on br-test");
	check(seen.has_link_local == 0, "link-local addresses left out");
	check(seen.has_wan == 0, "entries on other interfaces left out");
	memset(&seen, 0, sizeof(seen));
	check(net_neigh_list(AF_INET6, NULL, neigh_seen_cb, &seen) >= 3 && seen.has_wan, "every interface with no ifname");
	memset(&seen, 0, sizeof(seen));
	check(net_neigh_list(AF_INET, "br-test", neigh_seen_cb, &seen) >= 2, "IPv4: the entries with a MAC");
	check(net_neigh_list(AF_INET, "br-nope", neigh_seen_cb, &seen) == -1, "an interface that is not there");
	check(net_neigh_list(12345, NULL, neigh_seen_cb, &seen) == -1, "a family that is not valid");
}

static void test_neighbours(void)
{
	char ip[NET_ADDR_SIZE];
	char mac[NET_MAC_SIZE];

	check(net_neigh_find("192.168.50.10", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_UP
		&& strcmp(ip, "192.168.50.10") == 0 && strcmp(mac, "02:00:00:00:00:10") == 0, "neighbour by IPv4 address");
	check(net_neigh_find("02:00:00:00:00:AB", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_UP
		&& strcmp(ip, "192.168.50.11") == 0 && strcmp(mac, "02:00:00:00:00:ab") == 0,
		"neighbour by mac in upper case (stale counts as up)");
	check(net_neigh_find("02:00:00:00:00:10", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_UP
		&& strcmp(ip, "192.168.50.10") == 0, "a mac is looked up in the IPv4 table only");
	check(net_neigh_find("02:00:00:00:00:1A", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_NONE
		&& net_neigh_find("02:00:00:00:00:1a", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_NONE, "an unknown mac, either case");
	check(net_neigh_find("192.168.50.12", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_DOWN && mac[0] == '\0',
		"a failed neighbour is down");
	check(net_neigh_find("192.168.50.99", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_NONE && ip[0] == '\0',
		"an unknown address");
	check(net_neigh_find("2001:db8:50::10", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_UP
		&& strcmp(mac, "02:00:00:00:00:10") == 0, "neighbour by IPv6 address");
	check(net_neigh_find("02:00:00:00:00:10", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_UP
		&& strcmp(ip, "192.168.50.10") == 0, "by mac, the IPv4 address comes first");
	check(net_neigh_find("02:00:00:00:00:60", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_UP
		&& strcmp(ip, "2001:db8:50::60") == 0 && strcmp(mac, "02:00:00:00:00:60") == 0,
		"by mac, a client with IPv6 only gets its global address");
	check(net_neigh_find("02:00:00:00:00:61", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_NONE && ip[0] == '\0',
		"by mac, a link-local address alone is not used");
	check(net_neigh_find("", ip, sizeof(ip), mac, sizeof(mac)) == NET_NEIGH_NONE, "an empty key");

	check(net_neigh_state(AF_INET, "10.0.0.1", "wan0") == NET_NEIGH_UP, "gateway state on its device");
	check(net_neigh_state(AF_INET, "10.0.0.1", "wan1") == NET_NEIGH_NONE, "gateway state on another device");
	check(net_neigh_state(AF_INET, "10.1.0.1", "wan1") == NET_NEIGH_DOWN, "failed gateway");
	check(net_neigh_state(AF_INET6, "2001:db8:1::1", "wan0") == NET_NEIGH_UP, "IPv6 gateway");
}

static void test_bridge_ports(void)
{
	char dir[] = "/tmp/nds-brif.XXXXXX";
	char path[256];
	char out[128];
	int rc;

	check(mkdtemp(dir) != NULL, "temporary class folder");
	snprintf(path, sizeof(path), "%s/br-x", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/br-x/brif", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/br-x/brif/phy0-ap0", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/br-x/brif/lan2", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/br-x/brif/lan1", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/br-empty", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/br-empty/brif", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/eth0", dir);
	mkdir(path, 0755);

	rc = net_bridge_ports_at(dir, "br-x", out, sizeof(out));
	check(rc == 3 && strcmp(out, "lan1 lan2 phy0-ap0") == 0, "bridge ports, in alphabetical order");
	rc = net_bridge_ports_at(dir, "br-empty", out, sizeof(out));
	check(rc == 0 && out[0] == '\0', "a bridge with no ports");
	rc = net_bridge_ports_at(dir, "eth0", out, sizeof(out));
	check(rc == -1 && out[0] == '\0', "a device that is not a bridge");
	rc = net_bridge_ports_at(dir, "nosuch0", out, sizeof(out));
	check(rc == -1, "a device that does not exist");
	rc = net_bridge_ports_at(dir, "../br-x", out, sizeof(out));
	check(rc == -1, "a name with a slash is refused");
	rc = net_bridge_ports_at(dir, "br-x", out, 8);
	check(rc == -1 && out[0] == '\0', "ports into a short buffer");

	snprintf(path, sizeof(path), "rm -rf %s", dir);
	rc = system(path);

	rc = net_bridge_ports("br-test", out, sizeof(out));
	check(rc == 0 && out[0] == '\0', "the test bridge has no ports");
	rc = net_bridge_ports("wan0", out, sizeof(out));
	check(rc == -1, "a veth is not a bridge");
}

static void test_neigh_ip6_for_mac(void)
{
	char ip[NET_ADDR_SIZE];
	int rc;

	rc = net_neigh_ip6_for_mac("02:00:00:00:00:60", "br-test", ip, sizeof(ip));
	check(rc == 1 && strcmp(ip, "2001:db8:50::60") == 0,
		"IPv6 for MAC: global unicast is preferred to link-local");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:61", "br-test", ip, sizeof(ip));
	check(rc == 1 && strcmp(ip, "fe80::61") == 0,
		"IPv6 for MAC: link-local when it is the only address");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:10", "br-test", ip, sizeof(ip));
	check(rc == 1 && strcmp(ip, "2001:db8:50::10") == 0,
		"IPv6 for MAC: the global address of a dual-stack client");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:1a", "br-test", ip, sizeof(ip));
	check(rc == 0 && ip[0] == '\0', "IPv6 for MAC: an unknown MAC");
	check(net_neigh_ip6_for_mac("02:00:00:00:00:60", "br-nope", ip, sizeof(ip)) == -1,
		"IPv6 for MAC: an interface that is not there");
	check(net_neigh_ip6_for_mac("", "br-test", ip, sizeof(ip)) == -1, "IPv6 for MAC: an empty MAC");
	check(net_neigh_ip6_for_mac("02:00:00:00:00:60", "", ip, sizeof(ip)) == -1, "IPv6 for MAC: an empty interface");

	rc = system("ip -6 neigh add fd00:50::70 lladdr 02:00:00:00:00:70 dev br-test nud reachable");
	rc = system("ip -6 neigh add fe80::70 lladdr 02:00:00:00:00:70 dev br-test nud reachable");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:70", "br-test", ip, sizeof(ip));
	check(rc == 1 && strcmp(ip, "fd00:50::70") == 0,
		"IPv6 for MAC: ULA is preferred to link-local");

	rc = system("ip -6 neigh add 2001:db8:50::70 lladdr 02:00:00:00:00:70 dev br-test nud stale");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:70", "br-test", ip, sizeof(ip));
	check(rc == 1 && strcmp(ip, "2001:db8:50::70") == 0,
		"IPv6 for MAC: global unicast is preferred to ULA");

	rc = system("ip -6 neigh add 2001:db8:50::71 lladdr 02:00:00:00:00:71 dev br-test nud failed");
	rc = system("ip -6 neigh add fe80::71 lladdr 02:00:00:00:00:71 dev br-test nud incomplete");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:71", "br-test", ip, sizeof(ip));
	check(rc == 0 && ip[0] == '\0',
		"IPv6 for MAC: FAILED and INCOMPLETE entries are left out");

	rc = system("ip -6 neigh add fd00:50::71 lladdr 02:00:00:00:00:71 dev br-test nud reachable");
	rc = net_neigh_ip6_for_mac("02:00:00:00:00:71", "br-test", ip, sizeof(ip));
	check(rc == 1 && strcmp(ip, "fd00:50::71") == 0,
		"IPv6 for MAC: a good ULA is used when the global entry has failed");
}

static void test_routes(void)
{
	struct net_route routes[16];
	char ifname[IF_NAMESIZE];
	int count;

	check(net_route_dev("192.168.50.10", ifname, sizeof(ifname)) == 0 && strcmp(ifname, "br-test") == 0, "route get to a client");
	check(net_route_dev("8.8.8.8", ifname, sizeof(ifname)) == 0 && strcmp(ifname, "wan0") == 0, "route get to the Internet");
	check(net_route_dev("2001:db8:50::5", ifname, sizeof(ifname)) == 0 && strcmp(ifname, "br-test") == 0, "IPv6 route get");
	check(net_route_dev("not an address", ifname, sizeof(ifname)) == -1 && ifname[0] == '\0', "route get to rubbish");

	count = net_default_routes(AF_INET, routes, 16);
	check(count == 6, "six IPv4 default routes, the multipath one counted per next hop");

	if (count == 6) {
		check(strcmp(routes[0].gateway, "10.0.0.1") == 0 && strcmp(routes[0].ifname, "wan0") == 0, "first default route");
		check(routes[1].gateway[0] == '\0' && strcmp(routes[1].ifname, "ppp0") == 0, "a default route with no gateway");
		check(strcmp(routes[4].gateway, "10.3.0.1") == 0 && strcmp(routes[5].gateway, "10.4.0.1") == 0, "multipath next hops");
	}

	count = net_default_routes(AF_INET6, routes, 16);
	check(count == 2, "two IPv6 default routes");
	check(net_default_routes(AF_INET, routes, 2) == 2, "at most max routes");
}

static void test_gateway_status(void)
{
	char status[512];
	const char *expected =
		"online:10.0.0.1,wan0 "
		"online:none,ppp0 "
		"offline:10.1.0.1,wan1 "
		"online:10.2.0.1,wan2 "
		"offline:10.3.0.1,wan3 "
		"offline:10.4.0.1,wan3 "
		"online:2001:db8:1::1,wan0 ";
	int rc;

	rc = net_gateway_status("br-test", "fas.example.test", status, sizeof(status));
	check(rc == 0 && strcmp(status, expected) == 0, "upstream status for every default route, IPv4 then IPv6");

	if (strcmp(status, expected) != 0) {
		printf("     got [%s]\n", status);
	}

	check(ping_logged("-4 -c 1 -W 1 -I wan2 10.2.0.1"), "the gateway is pinged out of its device");
	check(ping_logged("-4 -c 1 -w 1 -I wan3 fas.example.test"), "then fasremotefqdn, as the last resort");
	check(!ping_logged("-4 -c 1 -W 1 -I wan1 10.1.0.1"), "a failed neighbour is not pinged");
	check(!ping_logged("-4 -c 1 -W 1 -I wan0 10.0.0.1"), "a reachable neighbour is not pinged");

	check(net_gateway_status("br-test", "", status, 8) == -1, "status into a short buffer");

	rc = system("ip route add default via 192.168.50.254 dev br-test metric 99");
	check(rc == 0, "add an IPv4 default route on the gateway interface");
	rc = net_gateway_status("br-test", "", status, sizeof(status));
	check(rc == 0 && strcmp(status, "-") == 0, "an IPv4 upstream on the gateway interface is refused (-)");
	rc = system("ip route flush default");
	rc |= system("ip -6 route flush default");
	rc = net_gateway_status("br-test", "", status, sizeof(status));
	check(rc == 0 && strcmp(status, "offline") == 0, "no default route is offline");
}

static void test_leases(void)
{
	char dir[] = "/tmp/nds-lease-test.XXXXXX";
	char file[128];
	char files[256];
	char out[NET_ADDR_SIZE];

	if (mkdtemp(dir) == NULL) {
		check(0, "make a lease directory");
		return;
	}

	snprintf(file, sizeof(file), "%s/dhcp.leases", dir);
	write_text(file,
		"1700000000 02:00:00:00:00:10 192.168.50.10 phone 01:02:00:00:00:00:10\n"
		"1700000100 02:00:00:00:00:11 192.168.50.11 * *\n"
		"1700000200 02:00:00:00:00:12 192.168.50.10 tablet *\n"
		"1700000300 02:00:00:00:00:13 192.168.50.100 192.168.50.1 *\n"
		"1700000400 02:00:00:00:AA:BB 192.168.50.30 laptop *\n");

	snprintf(files, sizeof(files), "%s/missing %s", dir, file);

	check(net_lease_lookup(files, "192.168.50.11", out, sizeof(out)) == 0 && strcmp(out, "02:00:00:00:00:11") == 0,
		"a lease by ip, in the first file that exists");
	check(net_lease_lookup(files, "192.168.50.10", out, sizeof(out)) == 0 && strcmp(out, "02:00:00:00:00:12") == 0,
		"the last matching lease wins");
	check(net_lease_lookup(files, "02:00:00:00:00:13", out, sizeof(out)) == 0 && strcmp(out, "02:00:00:00:00:13") == 0,
		"a lease by mac");
	check(net_lease_lookup(files, "192.168.50.1", out, sizeof(out)) == 0 && strcmp(out, "02:00:00:00:00:13") == 0,
		"a whole field matches, as grep -w (here the hostname)");
	check(net_lease_lookup(files, "192.168.50", out, sizeof(out)) == 1 && out[0] == '\0', "part of a field does not match");
	check(net_lease_lookup(files, "", out, sizeof(out)) == 1, "an empty key");

	snprintf(files, sizeof(files), "%s/missing", dir);
	check(net_lease_lookup(files, "192.168.50.11", out, sizeof(out)) == 2, "no lease file");

	snprintf(files, sizeof(files), "%s/missing %s", dir, file);
	check(net_lease_client(files, "192.168.50.11", "02:00:00:00:00:11") == 0, "a lease with this ip and mac");
	check(net_lease_client(files, "192.168.50.11", "02:00:00:00:00:AB") == 1, "the ip of another mac does not match");
	check(net_lease_client(files, "192.168.50.12", "02:00:00:00:00:11") == 1, "a static ip does not match the mac's lease");
	check(net_lease_client(files, "192.168.50.10", "02:00:00:00:00:10") == 1, "an old lease replaced by a later one does not match");
	check(net_lease_client(files, "192.168.50.10", "02:00:00:00:00:12") == 0, "the later lease of the ip matches");
	check(net_lease_client(files, "192.168.50.100", "02:00:00:00:00:13") == 0, "another lease by ip and mac");
	check(net_lease_client(files, "192.168.50.30", "02:00:00:00:aa:bb") == 0, "the mac is compared without regard to case");
	check(net_lease_client(files, NULL, "02:00:00:00:Aa:Bb") == 0, "a mac alone, for ipv6, without regard to case");
	check(net_lease_client(files, NULL, "02:00:00:00:00:99") == 1, "a mac with no lease");
	check(net_lease_client(files, NULL, "") == 1, "an empty mac");

	snprintf(files, sizeof(files), "%s/missing", dir);
	check(net_lease_client(files, "192.168.50.11", "02:00:00:00:00:11") == 2, "no lease file for a client");

	unlink(file);
	rmdir(dir);
}

static void test_resolve(void)
{
	char addr[NET_ADDR_SIZE];

	check(net_resolve("127.0.0.1", AF_INET, addr, sizeof(addr)) == 0 && strcmp(addr, "127.0.0.1") == 0, "resolve an address");
	check(net_resolve("::1", AF_INET6, addr, sizeof(addr)) == 0 && strcmp(addr, "::1") == 0, "resolve an IPv6 address");
	check(net_resolve("::1", AF_INET, addr, sizeof(addr)) == -1, "an IPv6 address has no IPv4 address");
	check(net_resolve("", AF_INET, addr, sizeof(addr)) == -1, "an empty name");
}

static void test_clientif(void)
{
	struct blob_buf b;
	char out[128];
	const char *reply =
		"{\"clients\":["
		"{\"client_mac\":\"aa:bb:cc:00:00:01\",\"node_mac\":\"94:83:c4:a1:b2:c3\",\"kind\":\"wifi\","
		"\"ap_ssid\":\"Guest net\",\"ap_ifname\":\"phy0-ap0\"},"
		"{\"client_mac\":\"aa:bb:cc:00:00:02\",\"node_mac\":\"94:83:c4:a1:b2:c4\",\"kind\":\"wired\","
		"\"bridge\":\"br-lan\",\"port\":\"lan2\"},"
		"{\"client_mac\":\"aa:bb:cc:00:00:03\",\"node_mac\":\"94:83:c4:a1:b2:c5\"},"
		"{\"client_mac\":\"aa:bb:cc:00:00:04\",\"node_mac\":\"bad value\"}"
		"]}";

	memset(&b, 0, sizeof(b));
	blob_buf_init(&b, 0);
	check(blobmsg_add_json_from_string(&b, reply), "parse the apmond test reply");

	check(clientif_from_apmond(b.head, "br-lan", "aa:bb:cc:00:00:01", out, sizeof(out)) == 0
		&& strcmp(out, "br-lan 94:83:c4:a1:b2:c3 phy0-ap0") == 0, "a wireless client: node and access point interface");
	check(clientif_from_apmond(b.head, "br-lan", "AA:BB:CC:00:00:02", out, sizeof(out)) == 0
		&& strcmp(out, "br-lan 94:83:c4:a1:b2:c4 lan2") == 0, "a wired client: node and bridge port, any case");
	check(clientif_from_apmond(b.head, "br-lan", "aa:bb:cc:00:00:03", out, sizeof(out)) == 0
		&& strcmp(out, "br-lan 94:83:c4:a1:b2:c5") == 0, "a client with only its node");
	check(clientif_from_apmond(b.head, "br-lan", "aa:bb:cc:00:00:04", out, sizeof(out)) == 1,
		"a value with a space is not used");
	check(clientif_from_apmond(b.head, "br-lan", "aa:bb:cc:00:00:09", out, sizeof(out)) == 1, "a client apmond does not know");
	check(clientif_from_apmond(b.head, "br-lan", "aa:bb:cc:00:00:01", out, 10) == -1, "a short buffer");
	check(clientif_from_apmond(NULL, "br-lan", "aa:bb:cc:00:00:01", out, sizeof(out)) == 1, "no reply");

	blob_buf_free(&b);

	// No ubusd here, so no apmond: the gatewayinterface
	check(clientif_get("br-test", "aa:bb:cc:00:00:01", out, sizeof(out)) == 0 && strcmp(out, "br-test") == 0,
		"without apmond the zone is the gatewayinterface");
	check(clientif_get("br-test", "", out, sizeof(out)) == 0 && strcmp(out, "br-test") == 0, "no mac");
}

static void test_host_check(void)
{
	const char *v4 = "192.168.50.1";
	const char *v6 = "fd00:50::1";

	check(net_host_is_gateway("192.168.50.1:2050", v4, v6, 2050, "status.client") == 1, "host: ip4:port");
	check(net_host_is_gateway("192.168.50.1", v4, v6, 2050, "status.client") == 1, "host: ip4 alone");
	check(net_host_is_gateway("192.168.50.1:2051", v4, v6, 2050, "status.client") == 0, "host: ip4 with another port");
	check(net_host_is_gateway("192.168.50.10:2050", v4, v6, 2050, "status.client") == 0, "host: another ip4");
	check(net_host_is_gateway("[fd00:50::1]:2050", v4, v6, 2050, NULL) == 1, "host: [ip6]:port");
	check(net_host_is_gateway("[fd00:50:0:0::1]", v4, v6, 2050, NULL) == 1, "host: [ip6] written another way");
	check(net_host_is_gateway("[FD00:50::1]:2050", v4, v6, 2050, NULL) == 1, "host: [ip6] in upper case");
	check(net_host_is_gateway("[fd00:50::2]:2050", v4, v6, 2050, NULL) == 0, "host: another ip6");
	check(net_host_is_gateway("fd00:50::1", v4, v6, 2050, NULL) == 0, "host: ip6 without brackets");
	check(net_host_is_gateway("[fd00:50::1]x", v4, v6, 2050, NULL) == 0, "host: junk after ]");
	check(net_host_is_gateway("[fd00:50::1", v4, v6, 2050, NULL) == 0, "host: no ]");
	check(net_host_is_gateway("[fd00:50::1]:", v4, v6, 2050, NULL) == 0, "host: empty port");
	check(net_host_is_gateway("[fd00:50::1]:2050", v4, NULL, 2050, NULL) == 0, "host: no gateway ip6");
	check(net_host_is_gateway("[192.168.50.1]:2050", v4, v6, 2050, NULL) == 0, "host: ip4 in brackets");
	check(net_host_is_gateway("status.client", v4, v6, 2050, "status.client") == 1, "host: fqdn");
	check(net_host_is_gateway("Status.Client:2050", v4, v6, 2050, "status.client") == 1, "host: fqdn:port, any case");
	check(net_host_is_gateway("status.client", v4, v6, 2050, "") == 0, "host: no fqdn set");
	check(net_host_is_gateway("example.com", v4, v6, 2050, "status.client") == 0, "host: another name");
	check(net_host_is_gateway("192.168.50.1:20x", v4, v6, 2050, NULL) == 0, "host: bad port");
	check(net_host_is_gateway("", v4, v6, 2050, NULL) == 0, "host: empty");
}

int main(void)
{
	test_host_check();
	test_interfaces();
	test_neighbours();
	test_neigh_ip6_for_mac();
	test_bridge_ports();
	test_neigh_list();
	test_routes();
	test_leases();
	test_resolve();
	test_clientif();

	// Last: it removes the default routes
	test_gateway_status();

	return finish("net");
}
