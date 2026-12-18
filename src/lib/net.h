/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file net.h
    @brief Read-only network queries for IPv4 and IPv6: interfaces, neighbours,
    routes, DHCP leases and name lookups. No shell and no ip, iw or nslookup.
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _NDS_NET_H_
#define _NDS_NET_H_

#include <stddef.h>
#include <net/if.h>
#include <netinet/in.h>

/** @brief Room for a MAC address as text, aa:bb:cc:dd:ee:ff */
#define NET_MAC_SIZE 18

/** @brief Room for an IPv4 or IPv6 address as text */
#define NET_ADDR_SIZE INET6_ADDRSTRLEN

/** @brief The DHCP lease files libopennds.sh dhcp_check looks in, when dhcp_leases_file is not set */
#define NET_LEASE_FILES "/tmp/dhcp.leases /var/lib/misc/dnsmasq.leases /var/db/dnsmasq.leases"

/* Neighbour states, as ip neigh shows them, reduced to what openNDS needs */

/** @brief No neighbour entry */
#define NET_NEIGH_NONE 0

/** @brief REACHABLE, STALE, DELAY, NOARP or PERMANENT: the neighbour answers */
#define NET_NEIGH_UP 1

/** @brief INCOMPLETE, PROBE or FAILED: the neighbour does not answer */
#define NET_NEIGH_DOWN 2

/** @brief Any other state, such as NONE: not known yet */
#define NET_NEIGH_UNKNOWN 3

/** @brief One default route */
struct net_route {
	int family;				// AF_INET or AF_INET6
	char gateway[NET_ADDR_SIZE];		// the next hop, or "" for a route with no gateway
	char ifname[IF_NAMESIZE];		// the device the route goes out of
};

/** @brief The MAC address of an interface, from sysfs, as aa:bb:cc:dd:ee:ff.
 * Returns 0, or -1 if the interface does not exist.
 */
int net_iface_mac(const char *ifname, char *mac, size_t mac_size);

/** @brief Is the interface administratively up (the UP flag)?
 * A bridge with no member up is still up here, as wait_for_interface tested it.
 * Returns 1 if up, 0 if down, -1 if it does not exist.
 */
int net_iface_is_up(const char *ifname);

/** @brief Does the interface have the NOARP flag, as point-to-point links such as PPPoE do?
 * Returns 1 or 0.
 */
int net_iface_is_noarp(const char *ifname);

/** @brief Is the interface a wireless interface (sysfs, no iw)? Returns 1 or 0. */
int net_iface_is_wireless(const char *ifname);

/** @brief The member ports of a bridge, from <class_dir>/<ifname>/brif/
 * (class_dir is normally /sys/class/net). out receives the port names in
 * alphabetical order, separated by spaces ("" if the bridge has none).
 * Returns the number of ports, or -1 if ifname is not a bridge (or is not
 * a valid name), or if out is too small.
 */
int net_bridge_ports_at(const char *class_dir, const char *ifname, char *out, size_t out_size);

/** @brief net_bridge_ports_at for /sys/class/net */
int net_bridge_ports(const char *ifname, char *out, size_t out_size);

/** @brief The addresses of an interface for one family.
 * IPv4 counts the addresses whose label is the interface name, as
 * "ip -f inet addr" lines ending in the name. IPv6 counts global addresses
 * only (no link-local). The first one is copied into first.
 * Returns the number of addresses, or -1 on error.
 */
int net_iface_addrs(const char *ifname, int family, char *first, size_t first_size);

/** @brief Is addr (IPv4 or IPv6 text) inside prefix ("fd12:3456:789a::/48" or "10.0.0.0/8")?
 * Returns 1 if it is, 0 if not or if either cannot be parsed.
 */
int net_addr_in_prefix(const char *addr, const char *prefix);

/* The kinds of gateway IPv6 address, as opennds status shows them */

/** @brief No usable IPv6 address */
#define NET_IP6_NONE 0

/** @brief A global unicast address (2000::/3) */
#define NET_IP6_GLOBAL 1

/** @brief The router's own ULA: one with no prefix route, as netifd adds it */
#define NET_IP6_ROUTER_ULA 2

/** @brief Any other ULA, such as one another program added */
#define NET_IP6_OTHER_ULA 3

/* Ranks from net_ip6_rank: lower is better */
#define NET_IP6_RANK_GLOBAL 0
#define NET_IP6_RANK_ROUTER_ULA 10
#define NET_IP6_RANK_OTHER_ULA 20
#define NET_IP6_RANK_WORSE 5

/** @brief How good an IPv6 address is for the portal, lower is better.
 * flags are the address flags (IFA_F_*, as netlink IFA_FLAGS has them).
 * The order: a global address (one with IFA_F_NOPREFIXROUTE first), then
 * the router's own ULA (IFA_F_NOPREFIXROUTE and inside ula_prefix, then
 * IFA_F_NOPREFIXROUTE only), then a ULA inside ula_prefix, then any other
 * ULA. A temporary or deprecated address comes after the others of its
 * kind. ula_prefix is the router's ULA prefix (network.globals.ula_prefix
 * on OpenWrt), or NULL or "" if not known. kind (if not NULL) receives a
 * NET_IP6_ kind. Returns -1 for an address that is not used: link-local,
 * multicast, tentative or a failed duplicate address check.
 */
int net_ip6_rank(const char *addr, unsigned int flags, const char *ula_prefix, int *kind);

/** @brief The name of a NET_IP6_ kind: "global", "router ULA", "other ULA" or "none" */
const char *net_ip6_kind_name(int kind);

/** @brief Pick the best IPv6 address of an interface for the portal, by
 * net_ip6_rank, with the address flags read through rtnetlink. If current
 * (the address in use, or NULL) is still there and as good as the best,
 * it is kept. out receives the address ("" if none) and kind (if not NULL)
 * its NET_IP6_ kind. Returns the number of usable addresses, or -1 on error.
 */
int net_iface_pick_ip6(const char *ifname, const char *ula_prefix, const char *current, char *out, size_t out_size, int *kind);

/** @brief Does the interface have the address addr (any spelling)? Returns 1, 0, or -1 on error. */
int net_iface_has_addr(const char *ifname, const char *addr);

/** @brief Find a neighbour by IP address (IPv4 or IPv6) or by MAC address.
 * A MAC is looked up in the IPv4 neighbour table first, using the first
 * entry that matches, as ip neigh lists them. If that entry is missing or
 * does not answer, a global (not link-local) IPv6 entry that answers is
 * used instead, so a client with IPv6 only is found too.
 * ip and mac receive the entry's address and MAC.
 * Returns NET_NEIGH_NONE, NET_NEIGH_UP, NET_NEIGH_DOWN or NET_NEIGH_UNKNOWN, or -1 on error.
 */
int net_neigh_find(const char *key, char *ip, size_t ip_size, char *mac, size_t mac_size);

/** @brief Called by net_neigh_list for each neighbour entry with a MAC: its address, MAC and NET_NEIGH state */
typedef void (*net_neigh_cb)(const char *ip, const char *mac, int state, void *ctx);

/** @brief List the neighbour entries of one family (AF_INET or AF_INET6) on ifname
 * (or on every interface if ifname is NULL or ""). Entries with no MAC are left out,
 * and so are IPv6 link-local addresses (fe80::/10).
 * Returns the number of entries passed to cb, or -1 on error.
 */
int net_neigh_list(int family, const char *ifname, net_neigh_cb cb, void *ctx);

/** @brief The best IPv6 address of mac on ifname, from the neighbour table.
 * FAILED, INCOMPLETE and PROBE entries are left out. The preference is a
 * global unicast address (2000::/3), then a ULA (fc00::/7), then a
 * link-local address (fe80::/10). Of the same kind, an entry that answers
 * is preferred to one whose state is not yet known.
 * out receives the address, or "" if none is found.
 * Returns 1 if found, 0 if not, or -1 if ifname is missing or is not an interface.
 */
int net_neigh_ip6_for_mac(const char *mac, const char *ifname, char *out, size_t out_size);

/** @brief The state of the neighbour entry for gateway on ifname.
 * Returns NET_NEIGH_NONE, NET_NEIGH_UP, NET_NEIGH_DOWN or NET_NEIGH_UNKNOWN, or -1 on error.
 */
int net_neigh_state(int family, const char *gateway, const char *ifname);

/** @brief The interface the kernel would send a packet for ip out of, as "ip route get".
 * Returns 0, or -1 if there is no route or ip is not an address.
 */
int net_route_dev(const char *ip, char *ifname, size_t ifname_size);

/** @brief The default routes of the main table for one family, as "ip route" lists them.
 * Multipath routes give one entry for each next hop. IPv6 source-specific
 * default routes count too, with duplicates left out.
 * Returns the number of routes stored (at most max), or -1 on error.
 */
int net_default_routes(int family, struct net_route *routes, int max);

/** @brief Look up an IP or MAC address in the DHCP lease files.
 * files is a space separated list; the first one that exists is read, as
 * dhcp_check did. The second field of the last lease line with a field equal
 * to key is copied into out: the MAC for an IPv4 lease.
 * Returns 0 if found, 1 if not found, 2 if none of the files exists.
 */
int net_lease_lookup(const char *files, const char *key, char *out, size_t out_size);

/** @brief Is this client in the DHCP lease files (login_option_enabled 6)?
 * files is as for net_lease_lookup. A lease line matches when its second field
 * is mac (any case) and, when ip is not NULL, its third field is ip.
 * Pass ip NULL for an IPv6 address, which has no IPv4 lease.
 * Returns 0 if a lease matches, 1 if none does, 2 if none of the files exists.
 */
int net_lease_client(const char *files, const char *ip, const char *mac);

/** @brief Does an HTTP Host header name this gateway?
 * host matches if it is fqdn (when fqdn is not NULL or ""), ip4, or [ip6],
 * each alone or followed by ":port". ip4 and ip6 may be NULL or "".
 * Addresses are compared as addresses, so any spelling of ip6 matches.
 * Returns 1 if it does, 0 if not.
 */
int net_host_is_gateway(const char *host, const char *ip4, const char *ip6, int port, const char *fqdn);

/** @brief Resolve a name to its first address of one family (AF_INET or AF_INET6).
 * Returns 0, or -1 if it does not resolve.
 */
int net_resolve(const char *name, int family, char *addr, size_t addr_size);

/** @brief The upstream gateway status, as libopennds.sh gatewayroute printed it.
 * out receives "online:<gateway>,<device> " or "offline:<gateway>,<device> " for
 * each default route, IPv4 first and then IPv6, or "offline" if there is no
 * default route, or "-" if an IPv4 default route goes out of gw_interface
 * itself (a router configuration openNDS cannot work with).
 * A route is online if its gateway is in the neighbour table, or answers a
 * ping, or ping_name (or one.one.one.one if empty) answers a ping out of
 * its device. A route on a NOARP device such as PPPoE is online.
 * Returns 0, or -1 if out is too small.
 */
int net_gateway_status(const char *gw_interface, const char *ping_name, char *out, size_t out_size);

#endif /* _NDS_NET_H_ */
