/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file dns.h
    @brief dnsmasq settings: gateway FQDN, DHCP option 114, and the walled garden and block list sets
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    All dhcp config changes are pending changes (saved to /tmp/.uci, never
    committed), so they do not survive a reboot and dns_revert drops them.

    The walled garden and the block list each have two nft sets in the
    nds_filter table: <name> for IPv4 addresses and <name>6 for IPv6
    addresses. dnsmasq-full fills both from the A and AAAA answers for the
    FQDNs in <name>_fqdn_list. Plain dnsmasq cannot do this.
*/

#ifndef _NDS_DNS_H_
#define _NDS_DNS_H_

#include <stddef.h>

/** @brief The dnsmasq start script */
#define DNS_DNSMASQ_INIT "/etc/init.d/dnsmasq"

/** @brief How long to wait for a dnsmasq reload or restart */
#define DNS_DNSMASQ_TIMEOUT_MS 30000

/** @brief Maximum addresses in each set (v11 had 128) */
#define DNS_SET_SIZE 1024

/** @brief Without dnsmasq-full, warn once every this many checkintervals */
#define DNS_WARN_EVERY_CHECKS 3

/** @brief Is dnsmasq-full installed, ie can dnsmasq fill nft sets? Returns 1 or 0. */
int dns_dnsmasq_has_nftset(void);

/** @brief Are walledgarden_fqdn_list or blocklist_fqdn_list set? Returns 1 or 0. */
int dns_fqdn_lists_configured(void);

/** @brief Reload ("reload") or restart ("restart") dnsmasq and wait. Returns 0 or -1. */
int dns_dnsmasq(const char *action);

/** @brief Drop all pending dhcp changes, unless mesh11sd is installed (it keeps its own there)
 *
 * Returns 0 if reverted, 1 if skipped for mesh11sd, -1 on error.
 */
int dns_revert(void);

/** @brief The dnsmasq section serving the gateway interface
 *
 * The network section whose device is gw_if gives the network zone; the
 * first dnsmasq section listing that zone in its interface list is used,
 * otherwise the first dnsmasq section. zone (may be NULL) gets the network
 * zone, or "" if there is none. Returns 0, or -1 if there is no dnsmasq section.
 */
int dns_dnsmasq_section(const char *gw_if, char *section, size_t section_size, char *zone, size_t zone_size);

/** @brief Make dnsmasq answer gw_fqdn with gw_ip (dhcp address list)
 *
 * Also removes the same entry from the first dnsmasq section if another
 * section is used (earlier versions always wrote it there). Returns 0 or -1.
 */
int dns_gateway_fqdn(const char *gw_if, const char *gw_ip, const char *gw_fqdn);

/** @brief Remove the dnsmasq answer for gw_fqdn with gw_ip that dns_gateway_fqdn added
 * (a pending change, as dns_gateway_fqdn makes). Returns 0, or -1 on error.
 */
int dns_gateway_fqdn_remove(const char *gw_if, const char *gw_ip, const char *gw_fqdn);

/** @brief Send DHCP option 114 (RFC8910 captive portal URL) http://<name>
 *
 * Earlier option 114 entries for the gateway's network zone are replaced.
 * An empty or NULL name changes nothing. Returns 0, 1 if the gateway
 * interface has no network zone, or -1.
 */
int dns_captive_portal_url(const char *gw_if, const char *name);

/** @brief Is this a usable FQDN for a set? Letters, digits, '.', '-', '_' and '*'. Returns 1 or 0. */
int dns_fqdn_valid(const char *fqdn);

/** @brief Is this a port or a port range (eg 443 or 8000-8080)? Returns 1 or 0. */
int dns_port_valid(const char *port);

/** @brief The nft commands that create the two sets and their rules
 *
 * ports is a comma separated port list, or "" for all ports. verdict is
 * accept, drop or reject. Returns 0, or -1 if out is too small or an
 * argument is bad.
 */
int dns_set_nft_batch(const char *name, const char *ports, const char *verdict, char *out, size_t out_size);

/** @brief What dns_set_setup did */
struct dns_set_result {
	int fqdns;		/**< FQDNs given to dnsmasq */
	char invalid[512];	/**< Rejected FQDNs and ports, space separated (may be cut short) */
};

/** @brief Set up the walled garden ("walledgarden") or the block list ("blocklist")
 *
 * Reads <name>_fqdn_list and <name>_port_list from the opennds config.
 * With no valid FQDN nothing is done. Otherwise the two sets and their
 * rules are added to nds_filter (nft -f -), and the dhcp ipset section
 * nds_<name> tells dnsmasq to fill both sets. dnsmasq must be reloaded
 * afterwards. Returns 0, or -1 if nft or the dhcp config failed.
 */
int dns_set_setup(const char *name, const char *verdict, struct dns_set_result *result);

/** @brief Remove the dhcp ipset section nds_<name>. Returns 0, 1 if there was none, or -1. */
int dns_set_remove(const char *name);

#endif /* _NDS_DNS_H_ */
