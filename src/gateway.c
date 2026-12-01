/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file gateway.c
    @brief The gateway addresses: the IPv6 address for IPv6 clients, chosen at
    startup and chosen again at every checkinterval
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>

#include "common.h"
#include "conf.h"
#include "debug.h"
#include "safe.h"
#include "gateway.h"
#include "fw_iptables.h"
#include "http_microhttpd.h"
#include "lib/net.h"
#include "lib/cfg.h"
#include "lib/dns.h"

/* The strings of the address before the one in use. Web server threads may still
 * be reading the strings they replaced, so they are freed one change later.
 */
static char *retired_ip6 = NULL;
static char *retired_host6 = NULL;
static char *retired_address6 = NULL;
static char *retired_fas_url6 = NULL;

static void retire(char **retired, char *old)
{
	free(*retired);
	*retired = old;
}

void gateway_fas_url6_update(s_config *config)
{
	const char *protocol;
	char *url = NULL;

	if (config->fas_local_ip6 == 1 && config->gw_host6 != NULL) {

		// https for FAS secure level 3 and over, as the IPv4 fas_url
		if (config->fas_secure_enabled >= 3) {
			protocol = "https";
		} else {
			protocol = "http";
		}

		safe_asprintf(&url, "%s://%s:%u%s", protocol, config->gw_host6, config->fas_port, config->fas_path);
		debug(LOG_DEBUG, "fasurl for IPv6 clients is %s", url);
	}

	retire(&retired_fas_url6, config->fas_url6);
	config->fas_url6 = url;
}

/* Use addr (NULL for none) as the gateway IPv6 address */
static void ip6_set(s_config *config, const char *addr, int kind)
{
	char *ip6 = NULL;
	char *host6 = NULL;
	char *address6 = NULL;

	if (addr != NULL && addr[0] != '\0') {
		ip6 = safe_strdup(addr);
		safe_asprintf(&host6, "[%s]", addr);
		safe_asprintf(&address6, "[%s]:%d", addr, config->gw_port);
	} else {
		kind = NET_IP6_NONE;
	}

	retire(&retired_ip6, config->gw_ip6);
	retire(&retired_host6, config->gw_host6);
	retire(&retired_address6, config->gw_address6);
	config->gw_ip6 = ip6;
	config->gw_host6 = host6;
	config->gw_address6 = address6;
	config->gw_ip6_kind = kind;
	gateway_fas_url6_update(config);
}

void gateway_ip6_init(s_config *config)
{
	char prefix[NET_ADDR_SIZE + 8] = {0};
	char addr[NET_ADDR_SIZE];
	int kind;

	if (cfg_get_option("network", "globals", "ula_prefix", prefix, sizeof(prefix)) != 0) {
		prefix[0] = '\0';
	}

	config->ula_prefix = safe_strdup(prefix);

	if (net_iface_pick_ip6(config->gw_interface, config->ula_prefix, NULL, addr, sizeof(addr), &kind) > 0) {
		ip6_set(config, addr, kind);
		debug(LOG_NOTICE, "Interface %s has IPv6 address %s (%s) for IPv6 clients",
			config->gw_interface, addr, net_ip6_kind_name(kind));
	} else {
		debug(LOG_NOTICE, "Interface %s has no global or ULA IPv6 address: IPv6 clients are not redirected to the portal until it has one",
			config->gw_interface);
	}
}

/* The dnsmasq answer for the gateway FQDN: from the old IPv6 address to the new one */
static void dns_update(s_config *config, const char *old, const char *new)
{
	if (config->gw_fqdn_dns == NULL) {
		return;
	}

	if (old[0] != '\0') {
		dns_gateway_fqdn_remove(config->gw_interface, old, config->gw_fqdn_dns);
	}

	if (new != NULL && dns_gateway_fqdn(config->gw_interface, new, config->gw_fqdn_dns) != 0) {
		debug(LOG_ERR, "Client Status Page: could not set the gateway FQDN IPv6 address in the dhcp config");
	}

	if (dns_dnsmasq("reload") != 0) {
		debug(LOG_ERR, "Dnsmasq reload failed!");
	}
}

/* Is the gateway IPv4 address still on the interface? It is not changed while
 * openNDS runs (the web server, firewall, FAS and dnsmasq all use it), so a
 * change is logged once, and again when it is back.
 */
static void ip4_check(s_config *config)
{
	static int missing = 0;
	char now[NET_ADDR_SIZE];
	int rc;

	rc = net_iface_has_addr(config->gw_interface, config->gw_ip);

	if (rc == 1) {

		if (missing) {
			debug(LOG_NOTICE, "The gateway IPv4 address %s is back on %s", config->gw_ip, config->gw_interface);
			missing = 0;
		}

		return;
	}

	if (rc != 0 || missing) {
		return;
	}

	missing = 1;

	if (net_iface_addrs(config->gw_interface, AF_INET, now, sizeof(now)) > 0) {
		debug(LOG_WARNING, "The gateway IPv4 address %s has gone from %s, which now has %s: restart openNDS to use it",
			config->gw_ip, config->gw_interface, now);
	} else {
		debug(LOG_WARNING, "The gateway IPv4 address %s has gone from %s: clients cannot reach the portal",
			config->gw_ip, config->gw_interface);
	}
}

void gateway_addresses_check(void)
{
	s_config *config = config_get_config();
	char addr[NET_ADDR_SIZE];
	char old[NET_ADDR_SIZE];
	const char *new = NULL;
	int kind;
	int count;

	// An IPv6 only gateway has no separate address for IPv6 clients
	if (config->ip6) {
		return;
	}

	ip4_check(config);

	count = net_iface_pick_ip6(config->gw_interface, config->ula_prefix, config->gw_ip6, addr, sizeof(addr), &kind);

	// Try again next time
	if (count < 0) {
		return;
	}

	if (count > 0) {
		new = addr;
	}

	if (config->gw_ip6 != NULL) {
		snprintf(old, sizeof(old), "%s", config->gw_ip6);
	} else {
		old[0] = '\0';
	}

	if (new == NULL && old[0] == '\0') {
		return;
	}

	if (new != NULL && strcmp(new, old) == 0) {
		config->gw_ip6_kind = kind;
		return;
	}

	ip6_set(config, new, kind);

	if (new == NULL) {
		debug(LOG_NOTICE, "The gateway IPv6 address %s has gone from %s and there is no other: IPv6 clients are not redirected to the portal",
			old, config->gw_interface);
	} else if (old[0] == '\0') {
		debug(LOG_NOTICE, "Interface %s now has IPv6 address %s (%s) for IPv6 clients",
			config->gw_interface, new, net_ip6_kind_name(kind));
	} else {
		debug(LOG_NOTICE, "The gateway IPv6 address for IPv6 clients is now %s (%s), was %s",
			new, net_ip6_kind_name(kind), old);
	}

	if (fw_redirect_update() != 0) {
		debug(LOG_ERR, "Could not update the portal redirect for the new gateway IPv6 address");
	}

	dns_update(config, old, new);
	http_ip6_server_update();
}
