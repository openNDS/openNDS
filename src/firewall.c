/* SPDX-License-Identifier: GPL-2.0-or-later */
/********************************************************************\
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 *                                                                  *
 * This program is distributed in the hope that it will be useful,  *
 * but WITHOUT ANY WARRANTY; without even the implied warranty of   *
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the    *
 * GNU General Public License for more details.                     *
 *                                                                  *
 * You should have received a copy of the GNU General Public License*
 * along with this program; if not, contact:                        *
 *                                                                  *
 * Free Software Foundation           Voice:  +1-617-542-5942       *
 * 59 Temple Place - Suite 330        Fax:    +1-617-542-2652       *
 * Boston, MA  02111-1307,  USA       gnu@gnu.org                   *
 *                                                                  *
 \********************************************************************/

/** @internal
  @file firewall.c
  @brief Firewall nftables functions
  @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
  @author Copyright (C) 2007 Paul Kube <nodogsplash@kokoro.ucsd.edu>
  @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
 */

/* The nft batches themselves are written by lib/fw.c. This file gives
 * them the daemon's settings and its clients.
 */

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <syslog.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <glob.h>
#include <unistd.h>

#include "common.h"

#include "safe.h"
#include "conf.h"
#include "auth.h"
#include "client_list.h"
#include "firewall.h"
#include "debug.h"
#include "util.h"
#include "lib/net.h"
#include "lib/dns.h"
#include "lib/fw.h"
#include "lib/ct.h"
#include "lib/ctacct.h"
#include "lib/cfg.h"

#define FW_DEVICES_MAX 1024

/* How often the check thread looks for the openNDS table and the
 * users_to_router rule. Under 10 seconds, so that after another program
 * has flushed the ruleset the portal is not left open for long.
 */
#define FW_CHECK_SECONDS 5

static void client_conntrack_delete(t_client *client);
static void add_flow_device(char *list, size_t list_size, const char *device);
static void rate_hooks_update(void);

// Used to mark packets, and characterize client state.  Unmarked packets are considered 'preauthenticated'
unsigned int FW_MARK_PREAUTHENTICATED;	// @brief 0: Actually not used as a packet mark
unsigned int FW_MARK_AUTHENTICATED;	// @brief The client is authenticated
unsigned int FW_MARK_AUTH_BLOCKED;	// @brief The client is authenticated but blocked
unsigned int FW_MARK_TRUSTED;		// @brief The client is trusted
unsigned int FW_MARK_MASK;		// @brief nftables mask: bitwise or of the others

extern pthread_mutex_t client_list_mutex;
extern pthread_mutex_t config_mutex;

/* The flowtable devices now in the ruleset, or "" for no flowtable.
 * Guarded by fw_mutex, as the ruleset can be rebuilt from another thread.
 */
static pthread_mutex_t fw_mutex = PTHREAD_MUTEX_INITIALIZER;
static char flow_devices[FW_DEVICES_MAX];

/* The devices the rate limit chains hook now (the gateway interface's ports that
 * are up), or "" for none. Guarded by fw_mutex.
 */
static char rate_devices[FW_DEVICES_MAX];

/* The conntrack accounting of the clients, when flow offloading is on.
 * Used with the client list locked.
 */
static struct ctacct client_acct;
static int acct_ready = 0;

/* 1 once the rules have been removed for good (openNDS is stopping or dormant),
 * so the check thread does not put them back. Guarded by fw_mutex.
 */
static int fw_stopped = 1;

// Return a string representing a connection state
const char *
fw_connection_state_as_string(int mark)
{
	if ((unsigned int)mark == FW_MARK_PREAUTHENTICATED) {
		return "Preauthenticated";
	}

	if ((unsigned int)mark == FW_MARK_AUTHENTICATED) {
		return "Authenticated";
	}

	if ((unsigned int)mark == FW_MARK_AUTH_BLOCKED) {
		return "AuthBlocked";
	}

	if ((unsigned int)mark == FW_MARK_TRUSTED) {
		return "Trusted";
	}

	return "ERROR: unrecognized mark";
}

static int
init_marks(void)
{
	s_config *config = config_get_config();

	FW_MARK_TRUSTED = config->fw_mark_trusted;
	FW_MARK_AUTHENTICATED = config->fw_mark_authenticated;
	FW_MARK_AUTH_BLOCKED = config->fw_mark_auth_blocked;
	FW_MARK_PREAUTHENTICATED = 0;

	// Check FW_MARK values are distinct.
	if (FW_MARK_TRUSTED == FW_MARK_AUTHENTICATED) {
		debug(LOG_ERR, "FW_MARK_TRUSTED, FW_MARK_AUTHENTICATED not distinct values.");
		return -1;
	}

	// Check FW_MARK values nonzero.
	if (FW_MARK_TRUSTED == 0 || FW_MARK_AUTHENTICATED == 0) {
		debug(LOG_ERR, "FW_MARK_TRUSTED, FW_MARK_AUTHENTICATED not all nonzero.");
		return -1;
	}

	// FW_MARK_MASK is bitwise OR of other marks
	FW_MARK_MASK = FW_MARK_TRUSTED | FW_MARK_AUTHENTICATED;

	debug(LOG_DEBUG, "nftables mark %s: 0x%x", fw_connection_state_as_string(FW_MARK_AUTHENTICATED), FW_MARK_AUTHENTICATED);
	debug(LOG_DEBUG, "nftables mark %s: 0x%x", fw_connection_state_as_string(FW_MARK_TRUSTED), FW_MARK_TRUSTED);
	return 0;
}

/* Log a failed batch, with the batch itself at debug level */
static void
batch_failed(const char *what, int rc, const struct fw_buf *buf)
{
	debug(LOG_ERR, "nft could not %s: exit status %d", what, rc);

	if (buf->data != NULL) {
		debug(LOG_DEBUG, "The nft batch was:\n%s", buf->data);
	}
}

int
firewall_trust_mac(const char mac[])
{
	struct fw_buf buf;
	int rc;

	if (!fw_mac_valid(mac)) {
		debug(LOG_ERR, "Refusing to trust invalid MAC");
		return -1;
	}

	fw_buf_init(&buf);
	fw_trust_batch(&buf, mac, FW_MARK_TRUSTED);
	rc = fw_buf_run(&buf);

	if (rc != 0) {
		batch_failed("trust a MAC", rc, &buf);
	}

	fw_buf_free(&buf);
	return rc;
}

int
firewall_untrust_mac(const char mac[])
{
	if (!fw_mac_valid(mac)) {
		debug(LOG_ERR, "Refusing to untrust invalid MAC");
		return -1;
	}

	if (fw_delete_matching(FW_CHAIN_TRUSTED, mac) < 0) {
		return -1;
	}

	return 0;
}

/* The FAS addresses that preauthenticated users may reach on the FAS port.
 * fasremotefqdn is looked up for both IPv4 and IPv6. If it gives neither,
 * or there is no remote FAS, the gateway address is used, as in v11.
 */
static void
fas_addresses(s_config *config, char *ip4, size_t ip4_size, char *ip6, size_t ip6_size)
{
	const char *addr = config->gw_ip;
	int family;

	ip4[0] = '\0';
	ip6[0] = '\0';

	if (config->fas_remotefqdn != NULL && config->gw_fqdn != NULL && strcmp(config->fas_remotefqdn, config->gw_fqdn) == 0) {
		// The gateway FQDN (the built-in login): this router, not looked up
		addr = config->gw_ip;
	} else if (config->fas_remotefqdn != NULL && strcmp(config->fas_remotefqdn, "disabled") != 0) {
		net_resolve(config->fas_remotefqdn, AF_INET, ip4, ip4_size);
		net_resolve(config->fas_remotefqdn, AF_INET6, ip6, ip6_size);

		if (ip4[0] != '\0' || ip6[0] != '\0') {
			debug(LOG_INFO, "fasremotefqdn [%s] is [%s] [%s]", config->fas_remotefqdn, ip4, ip6);
			return;
		}

		debug(LOG_WARNING, "Unable to resolve fasremotefqdn [%s], using the gateway address", config->fas_remotefqdn);
	} else if (config->fas_remoteip != NULL && strcmp(config->fas_remoteip, "disabled") != 0) {
		addr = config->fas_remoteip;
	}

	family = fw_addr_family(addr);

	if (family == 4) {
		snprintf(ip4, ip4_size, "%s", addr);

		// The FAS on this router: IPv6 clients reach it at the gateway's IPv6 address
		if (strcmp(addr, config->gw_ip) == 0 && config->gw_ip6 != NULL) {
			snprintf(ip6, ip6_size, "%s", config->gw_ip6);
		}
	} else if (family == 6) {
		snprintf(ip6, ip6_size, "%s", addr);
	}
}

/* The gateway, mark and FAS fields of a ruleset setup. fas_ip4 and fas_ip6 hold ip_size bytes each. */
static void
setup_gateway(s_config *config, struct fw_setup *setup, char *fas_ip4, char *fas_ip6, size_t ip_size)
{
	memset(setup, 0, sizeof(*setup));
	setup->gw_interface = config->gw_interface;
	setup->gw_ip = config->gw_ip;
	setup->gw_ip6 = config->gw_ip6;
	setup->gw_port = config->gw_port;
	setup->mark_trusted = FW_MARK_TRUSTED;
	setup->mark_authenticated = FW_MARK_AUTHENTICATED;
	setup->mark_mask = FW_MARK_MASK;

	if (config->gw_fqdn != NULL && strcmp(config->gw_fqdn, "disable") != 0 && strcmp(config->gw_fqdn, "disabled") != 0) {
		setup->redirect_gw_fqdn = 1;
	}

	if (config->fas_port != 0) {
		fas_addresses(config, fas_ip4, ip_size, fas_ip6, ip_size);
		setup->fas_ip4 = fas_ip4;
		setup->fas_ip6 = fas_ip6;
		setup->fas_port = config->fas_port;
	}
}

/* Build the portal redirect chain again, for a new gateway IPv6 address */
int
fw_redirect_update(void)
{
	s_config *config = config_get_config();
	struct fw_setup setup;
	struct fw_buf buf;
	char fas_ip4[INET6_ADDRSTRLEN];
	char fas_ip6[INET6_ADDRSTRLEN];
	int rc;

	setup_gateway(config, &setup, fas_ip4, fas_ip6, sizeof(fas_ip4));

	pthread_mutex_lock(&fw_mutex);
	fw_buf_init(&buf);

	if (fw_redirect_batch(&buf, &setup) != 0) {
		rc = -1;
	} else {
		rc = fw_buf_run(&buf);
	}

	if (rc != 0) {
		batch_failed("update the portal redirect", rc, &buf);
	}

	fw_buf_free(&buf);
	pthread_mutex_unlock(&fw_mutex);
	return rc;
}

/* The automatic users_to_router rules now in the firewall */
static struct fw_auto_port auto_ports[FW_AUTO_PORTS_MAX];
static int auto_count = 0;

/* Is /etc/init.d/apmond enabled? This is the test "/etc/init.d/apmond enabled" makes. */
static int apmond_init_enabled(void)
{
	glob_t found;
	int enabled = 0;

	if (access("/etc/init.d/apmond", X_OK) != 0) {
		return 0;
	}

	if (glob("/etc/rc.d/S[0-9][0-9]apmond", 0, NULL, &found) == 0) {
		enabled = (found.gl_pathc > 0);
		globfree(&found);
	}

	return enabled;
}

/* The apmond port to accept, or 0 if apmond is not installed and enabled */
static int apmond_port(void)
{
	char enabled[16];
	char port[16];
	const char *enabled_value = NULL;
	const char *port_value = NULL;

	if (!apmond_init_enabled()) {
		return 0;
	}

	if (cfg_get_option("apmond", "apmond", "enabled", enabled, sizeof(enabled)) == 0) {
		enabled_value = enabled;
	}

	if (cfg_get_option("apmond", "apmond", "port", port, sizeof(port)) == 0) {
		port_value = port;
	}

	return fw_apmond_port(enabled_value, port_value, 1);
}

/* Work out the automatic users_to_router rules. To add another, add it here. */
static int collect_auto_ports(struct fw_auto_port *ports)
{
	s_config *config = config_get_config();
	int count = 0;

	// A FAS on this router, on a port of its own
	if (config->fas_port != 0
		&& (int)config->fas_port != (int)config->gw_port
		&& config->fas_remoteip != NULL
		&& config->fas_remotefqdn != NULL
		&& config->gw_fqdn != NULL
		&& strcmp(config->fas_remoteip, config->gw_ip) == 0
		&& strcmp(config->fas_remotefqdn, config->gw_fqdn) == 0) {
		count = fw_auto_port_add(ports, count, (int)config->fas_port, "local FAS");
	}

	// apmond on this router: access points on the client network send it their reports
	count = fw_auto_port_add(ports, count, apmond_port(), "apmond");

	return count;
}

static void log_auto_ports(const struct fw_auto_port *ports, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		debug(LOG_NOTICE, "users_to_router: tcp port %d on this router is allowed automatically (%s)", ports[i].port, ports[i].why);
	}
}

void fw_auto_rules_refresh(void)
{
	struct fw_auto_port ports[FW_AUTO_PORTS_MAX];
	struct fw_buf buf;
	int count;
	int rc;

	count = collect_auto_ports(ports);

	pthread_mutex_lock(&fw_mutex);

	if (fw_stopped || fw_auto_ports_same(ports, count, auto_ports, auto_count)) {
		pthread_mutex_unlock(&fw_mutex);
		return;
	}

	fw_buf_init(&buf);
	fw_auto_ports_batch(&buf, ports, count);
	rc = fw_buf_run(&buf);

	if (rc != 0) {
		batch_failed("update the automatic users_to_router rules", rc, &buf);
	} else {
		memcpy(auto_ports, ports, sizeof(ports));
		auto_count = count;
	}

	pthread_mutex_unlock(&fw_mutex);
	fw_buf_free(&buf);

	if (rc == 0) {
		debug(LOG_NOTICE, "The automatic users_to_router rules have changed");
		log_auto_ports(ports, count);

		if (count == 0) {
			debug(LOG_NOTICE, "There are no automatic users_to_router rules now");
		}
	}
}

/* Build the whole ruleset in the openNDS table, replacing any that is there.
 * Trusted MACs are added too. Client rules are not.
 */
static int
fw_build(void)
{
	s_config *config = config_get_config();
	struct fw_setup setup;
	struct fw_buf buf;
	char fas_ip4[INET6_ADDRSTRLEN];
	char fas_ip6[INET6_ADDRSTRLEN];
	char *users_to_router;
	char *preauthenticated;
	char *authenticated;
	struct fw_auto_port ports[FW_AUTO_PORTS_MAX];
	t_MAC *pt;
	int count;
	int new_ports = 0;
	int bad;
	int rc;

	setup_gateway(config, &setup, fas_ip4, fas_ip6, sizeof(fas_ip4));

	count = collect_auto_ports(ports);
	setup.auto_ports = ports;
	setup.auto_count = count;

	users_to_router = set_list_str("users_to_router", DEFAULT_USERS_TO_ROUTER, "2");
	preauthenticated = set_list_str("preauthenticated_users", DEFAULT_PREAUTHENTICATED_USERS, "2");
	authenticated = set_list_str("authenticated_users", DEFAULT_AUTHENTICATED_USERS, "2");
	setup.users_to_router = users_to_router;
	setup.preauthenticated_users = preauthenticated;
	setup.authenticated_users = authenticated;

	pthread_mutex_lock(&fw_mutex);

	if (config->flow_offloading_enable == 1 && flow_devices[0] != '\0') {
		setup.flow_devices = flow_devices;
	} else {
		flow_devices[0] = '\0';
	}

	// The rate limit hooks come in a batch of their own, after this one
	rate_devices[0] = '\0';
	setup.rate_devices = NULL;

	fw_buf_init(&buf);
	bad = fw_setup_batch(&buf, &setup);

	if (bad > 0) {
		debug(LOG_ERR, "%d rule(s) in the users_to_router, preauthenticated_users or authenticated_users lists are not valid and are left out", bad);
	}

	for (pt = config->trustedmaclist; pt != NULL; pt = pt->next) {
		if (fw_trust_batch(&buf, pt->mac, FW_MARK_TRUSTED) != 0) {
			debug(LOG_ERR, "Trusted MAC [%s] is not valid and is left out", pt->mac);
		}
	}

	rc = fw_buf_run(&buf);

	if (rc != 0) {
		batch_failed("set up the openNDS ruleset", rc, &buf);
		flow_devices[0] = '\0';
		rate_devices[0] = '\0';
	} else {
		fw_stopped = 0;
		/* Hook the rate limit chains to the gateway interface's ports that are up now.
		 * On its own, so a kernel with no netdev egress hook loses only the rate limits.
		 */
		rate_hooks_update();
		new_ports = !fw_auto_ports_same(ports, count, auto_ports, auto_count);
		memcpy(auto_ports, ports, sizeof(ports));
		auto_count = count;
	}

	pthread_mutex_unlock(&fw_mutex);

	if (new_ports) {
		log_auto_ports(ports, count);
	}

	fw_buf_free(&buf);
	free(users_to_router);
	free(preauthenticated);
	free(authenticated);
	return rc;
}

/* Remove what openNDS v11 may have left: its three nftables tables, and the
 * firewall include that ran restart.sh when fw4 restarted. Only that section
 * of the firewall config is committed; fw4 is not reloaded, as the include
 * only ran when fw4 started.
 */
static void
fw_v11_cleanup(void)
{
	int rc;

	if (fw_v11_tables_destroy() != 0) {
		debug(LOG_WARNING, "Unable to delete the nftables tables of openNDS v11");
	}

	rc = cfg_commit_delete_section("firewall", "opennds", "path", "/usr/lib/opennds/restart.sh");

	if (rc == 1) {
		debug(LOG_NOTICE, "The openNDS v11 include has been removed from the firewall config");
	} else if (rc < 0) {
		debug(LOG_WARNING, "Unable to check the firewall config for the openNDS v11 include");
	}
}

// Initialize the firewall rules.
int
firewall_init(void)
{
	int rc;

	debug(LOG_NOTICE, "Initializing firewall rules");

	if (init_marks() != 0) {
		return -1;
	}

	fw_v11_cleanup();

	// fw4 flow offloading would let client packets bypass the openNDS counters, rate limits and quotas
	rc = fw_fw4_offload_off();

	if (rc == 1) {
		debug(LOG_ERR, "WARNING: fw4 flow offloading was enabled. It bypasses openNDS client accounting, rate limits and quotas and is a security risk. It has been disabled.");
	} else if (rc < 0) {
		debug(LOG_ERR, "WARNING: fw4 flow offloading is enabled and could not be disabled. It bypasses openNDS client accounting, rate limits and quotas. Disable it in the system firewall settings.");
	}

	LOCK_CONFIG();
	rc = fw_build();
	UNLOCK_CONFIG();

	if (rc != 0) {
		return -1;
	}

	// Reload dnsmasq
	if (dns_dnsmasq("reload") == 0) {
		debug(LOG_INFO, "Dnsmasq reloaded");
	} else {
		debug(LOG_ERR, "Dnsmasq reload failed!");
	}

	return 0;
}

/* Add or remove the users_to_router rule in the fw4 input chain of the gateway interface.
 * Without it, fw4's own input rules (by default) block the portal.
 * With users_to_router_passthrough 1 it is not added.
 */
int
fw_users_to_router(int allow)
{
	s_config *config = config_get_config();
	char chain[64];
	int rc;

	fw_u2r_remove();

	if (allow == 0 || config->users_to_router_passthrough == 1) {
		return 0;
	}

	rc = fw_u2r_chain(config->gw_interface, chain, sizeof(chain));

	if (rc < 0) {
		debug(LOG_INFO, "fw4 is not running, so there is no users_to_router rule to add");
		return 0;
	}

	if (rc > 0) {
		debug(LOG_WARNING, "fw4 has no input chain for [%s], so the users_to_router rule is not added", config->gw_interface);
		return 0;
	}

	rc = fw_u2r_add(chain);

	if (rc != 0) {
		debug(LOG_ERR, "Unable to add the users_to_router rule to fw4 chain [%s]: exit status %d", chain, rc);
		return -1;
	}

	debug(LOG_INFO, "users_to_router rule added to fw4 chain [%s]", chain);
	return 0;
}

/** Remove the firewall rules
 * This is used when we do a clean shutdown of opennds,
 * and when it starts, to make sure there are no rules left over from a crash
 */
int
firewall_destroy(void)
{
	debug(LOG_DEBUG, "Destroying our nftables entries");

	// From now on the check thread must not put the rules back
	pthread_mutex_lock(&fw_mutex);
	fw_stopped = 1;
	pthread_mutex_unlock(&fw_mutex);

	fw_u2r_remove();

	if (fw_table_destroy() != 0) {
		debug(LOG_ERR, "Unable to delete the openNDS nftables table");
		return -1;
	}

	pthread_mutex_lock(&fw_mutex);
	flow_devices[0] = '\0';
	rate_devices[0] = '\0';
	pthread_mutex_unlock(&fw_mutex);

	return 0;
}

/* Add a device to a sorted list of unique devices separated by spaces */
static void
add_device(char *list, size_t list_size, const char *device)
{
	char copy[FW_DEVICES_MAX];
	char *word;
	char *save = NULL;
	size_t used = 0;
	int added = 0;
	int n;

	if (device[0] == '\0') {
		return;
	}

	snprintf(copy, sizeof(copy), "%s", list);
	list[0] = '\0';
	word = strtok_r(copy, " ", &save);

	while (word != NULL || added == 0) {
		const char *next;

		if (added == 0 && (word == NULL || strcmp(device, word) <= 0)) {
			next = device;
			added = 1;

			if (word != NULL && strcmp(device, word) == 0) {
				word = strtok_r(NULL, " ", &save);
			}
		} else {
			next = word;
			word = strtok_r(NULL, " ", &save);
		}

		n = snprintf(list + used, list_size - used, "%s%s", used > 0 ? " " : "", next);

		if (n < 0 || (size_t)n >= list_size - used) {
			return;
		}

		used += (size_t)n;
	}
}

/* Add a device to the flowtable list. A bridge is replaced by its member ports
 * (/sys/class/net/<bridge>/brif/), because the flowtable hooks the ingress of the
 * device a packet arrives on and the kernel resolves a bridge to its port: with the
 * bridge itself listed, no flow is ever offloaded. A device that is down or does not
 * exist is left out.
 */
static void
add_flow_device(char *list, size_t list_size, const char *device)
{
	char ports[FW_DEVICES_MAX];
	char *port;
	char *save = NULL;
	int count;

	count = net_bridge_ports(device, ports, sizeof(ports));

	if (count < 0) {
		if (net_iface_is_up(device) == 1) {
			add_device(list, list_size, device);
		}

		return;
	}

	port = strtok_r(ports, " ", &save);

	while (port != NULL) {
		if (net_iface_is_up(port) == 1) {
			add_device(list, list_size, port);
		}

		port = strtok_r(NULL, " ", &save);
	}
}

/* Hook the rate limit chains to the gateway interface's ports that are up now,
 * if they have changed. Called with fw_mutex held.
 */
static void
rate_hooks_update(void)
{
	s_config *config = config_get_config();
	char devices[FW_DEVICES_MAX] = "";
	struct fw_buf buf;
	int rc;

	add_flow_device(devices, sizeof(devices), config->gw_interface);

	if (strcmp(devices, rate_devices) == 0) {
		return;
	}

	fw_buf_init(&buf);

	if (devices[0] == '\0') {
		fw_rate_hooks_batch(&buf, NULL, rate_devices[0] != '\0');
	} else {
		fw_rate_hooks_batch(&buf, devices, rate_devices[0] != '\0');
	}

	rc = fw_buf_run(&buf);

	if (rc == 0) {
		debug(LOG_INFO, "Rate limit devices are now [%s]", devices);
		snprintf(rate_devices, sizeof(rate_devices), "%s", devices);
	} else {
		batch_failed("update the rate limit devices", rc, &buf);
	}

	fw_buf_free(&buf);
}

/* Update the flowtable from the upstream status (as net_gateway_status gives it:
 * entries such as "online,eth0,192.168.1.1" separated by spaces).
 * Its devices are the upstream devices and the gateway interface, with a bridge
 * replaced by its member ports that are up. This runs at each routing check, so
 * ports that come and go (wireless access points, mesh interfaces) are followed;
 * the flowtable is replaced only when the set of devices changes.
 * The rate limit chains follow the gateway interface's ports the same way, with
 * or without flow offloading, so a client that roams to another port with the
 * same MAC keeps its limit.
 */
void
firewall_flowtable_update(const char *status)
{
	s_config *config = config_get_config();
	char devices[FW_DEVICES_MAX] = "";
	char copy[FW_DEVICES_MAX];
	char *entry;
	char *save = NULL;
	struct fw_buf buf;
	int rc;

	if (strcmp(status, "-") == 0) {
		return;
	}

	if (config->flow_offloading_enable == 1) {
		snprintf(copy, sizeof(copy), "%s", status);
		entry = strtok_r(copy, " ", &save);

		while (entry != NULL) {
			char *device = strchr(entry, ',');

			if (device != NULL) {
				device++;
				device[strcspn(device, ",")] = '\0';
				add_flow_device(devices, sizeof(devices), device);
			}

			entry = strtok_r(NULL, " ", &save);
		}

		add_flow_device(devices, sizeof(devices), config->gw_interface);
	}

	pthread_mutex_lock(&fw_mutex);

	if (fw_stopped == 1) {
		pthread_mutex_unlock(&fw_mutex);
		return;
	}

	rate_hooks_update();

	if (strcmp(devices, flow_devices) == 0) {
		pthread_mutex_unlock(&fw_mutex);
		return;
	}

	fw_buf_init(&buf);

	if (devices[0] == '\0') {
		fw_flowtable_batch(&buf, NULL, flow_devices[0] != '\0');
	} else {
		fw_flowtable_batch(&buf, devices, flow_devices[0] != '\0');
	}

	rc = fw_buf_run(&buf);

	if (rc == 0) {
		debug(LOG_INFO, "Flowtable devices are now [%s]", devices);
		snprintf(flow_devices, sizeof(flow_devices), "%s", devices);
	} else {
		batch_failed("update the flowtable", rc, &buf);
	}

	pthread_mutex_unlock(&fw_mutex);
	fw_buf_free(&buf);
}

/* What the firewall library needs to know about a client, with its counters and limits as they are now */
static void
client_fw_values(t_client *client, struct fw_client *rules)
{
	int i;

	memset(rules, 0, sizeof(*rules));
	rules->id = client->id;
	rules->ip = client->ip;
	rules->mac = client->mac;
	rules->mark = FW_MARK_AUTHENTICATED;
	rules->out_packets = client->counters.outpackets;
	rules->out_bytes = client->counters.outgoing;
	rules->in_packets = client->counters.inpackets;
	rules->in_bytes = client->counters.incoming;
	rules->up_limit = client->out_packet_limit;
	rules->up_burst = client->upload_bucket_size;
	rules->down_limit = client->inc_packet_limit;
	rules->down_burst = client->download_bucket_size;

	for (i = 0; i < client->ip6_count && i < FW_CLIENT_IP6_MAX; i++) {
		rules->ip6[i] = client->ip6[i];
	}

	rules->ip6_count = i;
}

/* Replace a client's upload (1) or download (0) rate rules with its limit as it is now */
static int
client_rate_replace(t_client *client, int upload)
{
	struct fw_client rules;

	client_fw_values(client, &rules);
	return fw_client_rate_replace(&rules, upload);
}

/* The packet limit and bucket size for a rate limit, as v11 worked them out */
static void
rate_limit(unsigned long long rate, unsigned long long current, unsigned long long bytes, unsigned long long bytes_previous,
	unsigned long long packets, unsigned long long packets_previous, unsigned long long bucket_ratio, unsigned long long max_bucket,
	unsigned long long *packet_limit, unsigned long long *bucket)
{
	unsigned long long average_packet_size;
	unsigned long long current_packets;

	if (bytes == 0 || packets == 0 || (bytes - bytes_previous) == 0 || (packets - packets_previous) == 0) {
		average_packet_size = 1500;
		*packet_limit = rate * 1024 * 60 / average_packet_size / 8; // packets per minute
		*bucket = 5;
	} else {
		average_packet_size = (bytes - bytes_previous) / (packets - packets_previous) + 1;
		*packet_limit = rate * 1024 * 60 / average_packet_size / 8; // packets per minute
		current_packets = current * 1024 * 60 / average_packet_size / 8; // packets per minute

		/* v11 worked this out with unsigned numbers, so a client below its limit
		 * got a very large bucket, which was then cut to the largest size.
		 */
		if (*packet_limit > 0 && current_packets > *packet_limit) {
			*bucket = (current_packets - *packet_limit) / *packet_limit;
		} else {
			*bucket = max_bucket;
		}
	}

	if (bucket_ratio > 0 && *bucket > max_bucket / bucket_ratio) {
		*bucket = max_bucket;
	} else {
		*bucket = *bucket * bucket_ratio;
	}

	if (*bucket < 5) {
		*bucket = 5;
	}

	// max allowed packet limit =300,000 per minute
	if (*packet_limit > 300000) {
		*packet_limit = 300000;
	}

	if (*bucket > max_bucket) {
		*bucket = max_bucket;
	}

	if (*packet_limit == 0) {
		*packet_limit = 1;
	}
}

/* Enable/Disable Download Rate Limiting for client
	"enable" can be 0, 1
	0 = disable
	1 = enable
*/
int
firewall_download_ratelimit_enable(t_client *client, int enable)
{
	s_config *config = config_get_config();
	unsigned long long packet_limit;
	unsigned long long bucket;
	int rc;

	if (client->download_rate == 0) {
		return 0;
	}

	if (enable == 0) {
		debug(LOG_DEBUG, "client->inc_packet_limit %llu client->download_bucket_size %llu", client->inc_packet_limit, client->download_bucket_size);
		client->inc_packet_limit = 0;
		client->download_bucket_size = 0;
		return client_rate_replace(client, 0);
	}

	rate_limit(client->download_rate, client->downrate,
		client->counters.incoming, client->counters.incoming_previous,
		client->counters.inpackets, client->counters.inpackets_previous,
		config->download_bucket_ratio, config->max_download_bucket_size,
		&packet_limit, &bucket);

	debug(LOG_INFO, "Download Rate Limiting of [%s %s] to [%llu] packets/min, bucket size [%llu]", client->ip, client->mac, packet_limit, bucket);
	client->inc_packet_limit = packet_limit;
	client->download_bucket_size = bucket;
	rc = client_rate_replace(client, 0);

	if (rc != 0) {
		client->inc_packet_limit = 0;
		client->download_bucket_size = 0;
	}

	return rc;
}

// Enable/Disable Upload Rate Limiting for client
int
firewall_upload_ratelimit_enable(t_client *client, int enable)
{
	s_config *config = config_get_config();
	unsigned long long packet_limit;
	unsigned long long bucket;
	int rc;

	if (client->upload_rate == 0) {
		return 0;
	}

	if (enable == 0) {
		client->out_packet_limit = 0;
		client->upload_bucket_size = 0;
		return client_rate_replace(client, 1);
	}

	rate_limit(client->upload_rate, client->uprate,
		client->counters.outgoing, client->counters.outgoing_previous,
		client->counters.outpackets, client->counters.outpackets_previous,
		config->upload_bucket_ratio, config->max_upload_bucket_size,
		&packet_limit, &bucket);

	debug(LOG_INFO, "Upload Rate Limiting of [%s %s] to [%llu] packets/min, bucket size [%llu]", client->ip, client->mac, packet_limit, bucket);
	client->out_packet_limit = packet_limit;
	client->upload_bucket_size = bucket;
	rc = client_rate_replace(client, 1);

	if (rc != 0) {
		client->out_packet_limit = 0;
		client->upload_bucket_size = 0;
	}

	return rc;
}

/* The rules of one client, with its counters and limits as they are now */
static int
client_rules(t_client *client)
{
	struct fw_client rules;
	struct fw_buf buf;
	int rc;

	client_fw_values(client, &rules);
	fw_buf_init(&buf);

	if (fw_client_batch(&buf, &rules) != 0) {
		debug(LOG_ERR, "Client [%s %s] has an address or MAC that is not valid", client->ip, client->mac);
		fw_buf_free(&buf);
		return -1;
	}

	rc = fw_buf_run(&buf);

	if (rc != 0) {
		batch_failed("add the client rules", rc, &buf);
	}

	fw_buf_free(&buf);
	return rc;
}

// Add the rules that mark, count and limit a client's packets.
int
firewall_authenticate(t_client *client)
{
	debug(LOG_NOTICE, "Authenticating %s %s", client->ip, client->mac);

	client->counters.incoming = 0;
	client->counters.incoming_previous = 0;
	client->counters.outgoing = 0;
	client->counters.outgoing_previous = 0;
	client->counters.inpackets = 0;
	client->counters.inpackets_previous = 0;
	client->counters.outpackets = 0;
	client->counters.outpackets_previous = 0;
	client->out_packet_limit = 0;
	client->upload_bucket_size = 0;
	client->inc_packet_limit = 0;
	client->download_bucket_size = 0;

	return client_rules(client);
}

/* Delete a client's conntrack entries (its IPv4 address and all its IPv6 addresses),
 * when flow offloading is on. The entry of an offloaded flow goes from the flowtable
 * with it, so the next packet of the flow makes a new entry that passes our chains
 * again. Call this only once the client's rules are removed (deauth), so nothing
 * is offloaded again.
 * If the kernel has no conntrack netlink, warn once and go on.
 */
static void
client_conntrack_delete(t_client *client)
{
	s_config *config = config_get_config();
	static int warned = 0;
	const char *ips[CLIENT_IP6_MAX + 1];
	int count = 0;
	int deleted;
	int i;

	if (config->flow_offloading_enable != 1) {
		return;
	}

	if (client->ip != NULL && client->ip[0] != '\0') {
		ips[count] = client->ip;
		count++;
	}

	for (i = 0; i < client->ip6_count && i < CLIENT_IP6_MAX; i++) {
		ips[count] = client->ip6[i];
		count++;
	}

	if (count == 0) {
		return;
	}

	deleted = ct_delete_addrs(ips, count);

	if (deleted < 0) {
		if (warned == 0) {
			debug(LOG_WARNING, "Can not delete conntrack entries through netlink (%s): flows offloaded before a client is logged out go on until they end",
				strerror(errno));
			warned = 1;
		}

		return;
	}

	debug(LOG_DEBUG, "Deleted %d conntrack entries of client [%s %s]", deleted, client->ip, client->mac);
}

int
firewall_deauthenticate(t_client *client)
{
	int rc = 0;

	// Remove the authentication rules.
	debug(LOG_NOTICE, "Deauthenticating %s %s", client->ip, client->mac);

	if (fw_client_delete(client->id) < 0) {
		rc = -1;
	}

	// Its rules are gone, so the flows its conntrack entries had offloaded are now blocked
	client_conntrack_delete(client);

	return rc;
}

/* A logged in client's request came from a new address (client_note_address gave change).
 * A new IPv6 address joins its set. A new IPv4 address means new rules: the counters are
 * read first, so the new rules start from the totals. Called with the client list locked.
 */
int
firewall_client_address(t_client *client, int change, const char *ip)
{
	if (change == CLIENT_ADDR_IP6_NEW) {
		return fw_client_add_ip6(client->id, ip);
	}

	if (change != CLIENT_ADDR_IP4_CHANGED) {
		return 0;
	}

	firewall_counters_update();

	if (fw_client_delete(client->id) < 0) {
		debug(LOG_ERR, "Could not remove the old rules of client %s", client->mac);
	}

	return client_rules(client);
}

/* One neighbour entry on the gateway interface: an IPv6 address of a known client joins it */
static void
learn_ip6(const char *ip, const char *mac, int state, void *ctx)
{
	t_client *client;
	int *added = ctx;

	if (state != NET_NEIGH_UP && state != NET_NEIGH_UNKNOWN) {
		return;
	}

	client = client_list_find_by_mac(mac);

	if (client == NULL || client->dead) {
		return;
	}

	if (client_add_ip6(client, ip) == 0) {
		return;
	}

	(*added)++;
	debug(LOG_DEBUG, "Client %s: IPv6 address %s seen in the neighbour table", mac, ip);

	if (client->fw_connection_state == FW_MARK_AUTHENTICATED || client->fw_connection_state == FW_MARK_AUTH_BLOCKED) {
		fw_client_add_ip6(client->id, ip);
	}
}

/* Learn the clients' IPv6 addresses from one netlink neighbour dump of the gateway
 * interface, so the status shows addresses that have made no portal request.
 * Called with the client list locked. Returns the number of addresses added.
 */
int
firewall_learn_ip6(void)
{
	s_config *config = config_get_config();
	int added = 0;

	if (net_neigh_list(AF_INET6, config->gw_interface, learn_ip6, &added) < 0) {
		debug(LOG_DEBUG, "Could not read the IPv6 neighbour table of %s", config->gw_interface);
	}

	return added;
}

// Return the total upload usage in bytes
unsigned long long int
firewall_total_upload()
{
	unsigned long long packets = 0;
	unsigned long long bytes = 0;

	if (fw_jump_counter(FW_CHAIN_MANGLE_PRE, FW_CHAIN_OUTGOING, &packets, &bytes) != 0) {
		debug(LOG_INFO, "Can't find the jump to %s in %s", FW_CHAIN_OUTGOING, FW_CHAIN_MANGLE_PRE);
		return 0;
	}

	debug(LOG_DEBUG, "Total outgoing traffic [%llu] packets, [%llu] bytes", packets, bytes);
	return bytes;
}

// Return the total download usage in bytes
unsigned long long int
firewall_total_download()
{
	unsigned long long packets = 0;
	unsigned long long bytes = 0;

	if (fw_jump_counter(FW_CHAIN_MANGLE_FWD, FW_CHAIN_INCOMING, &packets, &bytes) != 0) {
		debug(LOG_INFO, "Can't find the jump to %s in %s", FW_CHAIN_INCOMING, FW_CHAIN_MANGLE_FWD);
		return 0;
	}

	debug(LOG_DEBUG, "Total incoming traffic [%llu] packets, [%llu] bytes", packets, bytes);
	return bytes;
}

/* One client counter read back: update the client's totals if they have grown */
static void
client_counter(unsigned int id, int upload, unsigned long long packets, unsigned long long bytes, void *ctx)
{
	t_client *client;

	(void)ctx;
	client = client_list_find_by_id(id);

	if (client == NULL) {
		debug(LOG_DEBUG, "Counter of client id %u, which is not in the client list", id);
		return;
	}

	if (upload) {
		if (client->counters.outgoing < bytes) {
			client->counters.outgoing_previous = client->counters.outgoing;
			client->counters.outgoing = bytes;
			client->counters.outpackets_previous = client->counters.outpackets;
			client->counters.outpackets = packets;
			client->counters.last_updated = time(NULL);
			debug(LOG_DEBUG, "%s - Updated counter.outgoing to %llu bytes, packets=%llu", client->mac, bytes, packets);
		}

		return;
	}

	if (client->counters.incoming < bytes) {
		client->counters.incoming_previous = client->counters.incoming;
		client->counters.incoming = bytes;
		client->counters.inpackets_previous = client->counters.inpackets;
		client->counters.inpackets = packets;
		debug(LOG_DEBUG, "%s - Updated counter.incoming to %llu bytes, packets=%llu", client->mac, bytes, packets);
	}
}

/* Warn once if conntrack accounting is off: conntrack entries then count nothing */
static void
acct_sysctl_check(void)
{
	FILE *fp;
	int value = -1;

	fp = fopen("/proc/sys/net/netfilter/nf_conntrack_acct", "r");

	if (fp == NULL) {
		return;
	}

	if (fscanf(fp, "%d", &value) != 1) {
		value = -1;
	}

	fclose(fp);

	if (value == 0) {
		debug(LOG_WARNING, "net.netfilter.nf_conntrack_acct is 0: with flow offloading, client usage and rates can not be counted. Set it to 1.");
	}
}

/* Add what a client carried since the last round to its totals */
static void
client_add_usage(const struct ctacct_client *usage)
{
	t_client *client;

	if (usage->up_bytes == 0 && usage->down_bytes == 0) {
		return;
	}

	client = client_list_find_by_id(usage->id);

	if (client == NULL) {
		return;
	}

	if (usage->up_bytes > 0) {
		client->counters.outgoing_previous = client->counters.outgoing;
		client->counters.outgoing += usage->up_bytes;
		client->counters.outpackets_previous = client->counters.outpackets;
		client->counters.outpackets += usage->up_packets;
		client->counters.last_updated = time(NULL);
		debug(LOG_DEBUG, "%s - Updated counter.outgoing to %llu bytes, packets=%llu", client->mac, client->counters.outgoing, client->counters.outpackets);
	}

	if (usage->down_bytes > 0) {
		client->counters.incoming_previous = client->counters.incoming;
		client->counters.incoming += usage->down_bytes;
		client->counters.inpackets_previous = client->counters.inpackets;
		client->counters.inpackets += usage->down_packets;
		debug(LOG_DEBUG, "%s - Updated counter.incoming to %llu bytes, packets=%llu", client->mac, client->counters.incoming, client->counters.inpackets);
	}
}

/* The client totals from the conntrack table, for when flow offloading is on.
 * Offloaded packets pass none of our counters, but the flowtable's counter flag
 * adds them to their conntrack entries, which count every packet of a flow.
 * So the nftables counters are not used then, or packets would be counted twice.
 */
static int
counters_from_conntrack(void)
{
	t_client *client;
	const char *ips[CLIENT_IP6_MAX + 1];
	size_t i;
	int count;
	int j;

	if (acct_ready == 0) {
		ctacct_init(&client_acct);
		acct_ready = 1;
		acct_sysctl_check();
	}

	ctacct_begin(&client_acct);

	for (client = client_get_first_client(); client != NULL; client = client->next) {
		if (client->fw_connection_state != FW_MARK_AUTHENTICATED && client->fw_connection_state != FW_MARK_AUTH_BLOCKED) {
			continue;
		}

		count = 0;
		ips[count] = client->ip;
		count++;

		for (j = 0; j < client->ip6_count && j < CLIENT_IP6_MAX; j++) {
			ips[count] = client->ip6[j];
			count++;
		}

		if (ctacct_add_client(&client_acct, client->id, ips, count) != 0) {
			debug(LOG_ERR, "Out of memory for the conntrack accounting");
			return -1;
		}
	}

	if (ctacct_run(&client_acct) != 0) {
		debug(LOG_DEBUG, "Unable to read the conntrack table for the client counters: %s", strerror(errno));
		return -1;
	}

	if (client_acct.events_fd < 0) {
		debug(LOG_DEBUG, "No conntrack destroy events: the end of a flow between two checks is not counted");
	}

	if (client_acct.events_lost) {
		debug(LOG_INFO, "Some conntrack destroy events were lost: the end of some flows was not counted");
	}

	for (i = 0; i < client_acct.client_count; i++) {
		client_add_usage(&client_acct.clients[i]);
	}

	debug(LOG_DEBUG, "Conntrack accounting: %zu flows kept, %zu clients", client_acct.flow_count, client_acct.client_count);
	return 0;
}

// Update the counters of all the clients in the client list. Called with the client list locked.
int
firewall_counters_update(void)
{
	s_config *config = config_get_config();

	static int warned = 0;

	if (config->flow_offloading_enable == 1) {
		if (counters_from_conntrack() == 0) {
			return 0;
		}

		// For example no kmod-nf-conntrack-netlink: offloaded packets are then not counted
		if (warned == 0) {
			debug(LOG_WARNING, "Client usage comes from the nftables counters, which do not see offloaded packets");
			warned = 1;
		}
	}

	// The upload and download counters of the authenticated clients, both families
	if (fw_counters_read(client_counter, NULL) < 0) {
		debug(LOG_ERR, "Unable to read the client counters");
		return -1;
	}

	return 0;
}

/* Set up one FQDN set, logging what happened */
static int
setup_fqdn_set(const char *name, const char *verdict, const char *title)
{
	struct dns_set_result result;
	int rc;

	rc = dns_set_setup(name, verdict, &result);

	if (result.invalid[0] != '\0') {
		debug(LOG_WARNING, "%s: these entries are invalid, please remove them: %s", title, result.invalid);
	}

	if (rc != 0) {
		debug(LOG_ERR, "%s: could not set up the nft sets or the dhcp config", title);
		return 0;
	}

	if (result.fqdns > 0) {
		debug(LOG_INFO, "%s: %d FQDN(s), IPv4 set %s and IPv6 set %s6", title, result.fqdns, name, name);
	}

	return result.fqdns;
}

/* The walled garden and block list sets. dnsmasq-full fills them; without it nothing is set up
 * and the client check thread logs a warning every DNS_WARN_EVERY_CHECKS checkintervals.
 */
void
fw_fqdn_sets_setup(void)
{
	char *argv[] = {DNS_DNSMASQ_INIT, "reload", NULL};
	int fqdns = 0;

	// Clean up sections left by an earlier run
	dns_set_remove("walledgarden");
	dns_set_remove("blocklist");

	if (!dns_dnsmasq_has_nftset()) {
		return;
	}

	fqdns += setup_fqdn_set("walledgarden", "accept", "Walled Garden");
	fqdns += setup_fqdn_set("blocklist", "reject", "Block List");

	if (fqdns == 0) {
		return;
	}

	// Reload dnsmasq again for the sets, but this time in the background
	if (spawn_background(argv) == 0) {
		debug(LOG_INFO, "Dnsmasq reloading");
	} else {
		debug(LOG_ERR, "Dnsmasq reload failed!");
	}
}

/* Put back the rules of every authenticated client, with the counters and
 * rate limits it has now. Called with the client list locked.
 */
static void
restore_clients(void)
{
	t_client *client;
	int count = 0;

	for (client = client_get_first_client(); client != NULL; client = client->next) {
		if (client->fw_connection_state != FW_MARK_AUTHENTICATED && client->fw_connection_state != FW_MARK_AUTH_BLOCKED) {
			continue;
		}

		if (client_rules(client) != 0) {
			continue;
		}

		count++;
	}

	debug(LOG_NOTICE, "Firewall rules of %d authenticated client(s) put back", count);
}

/* The openNDS table has gone: another program flushed the ruleset (for
 * example a fw4 restart). Build it all again: the ruleset, the walled
 * garden and block list sets, the users_to_router rule, then the client
 * rules from the client list. The client list stays locked throughout,
 * so no client changes state halfway.
 */
static void
fw_rebuild(void)
{
	int rc;

	debug(LOG_WARNING, "The openNDS nftables table has gone, removed by another program. Putting it back.");

	LOCK_CLIENT_LIST();

	pthread_mutex_lock(&fw_mutex);

	if (fw_stopped == 1) {
		pthread_mutex_unlock(&fw_mutex);
		UNLOCK_CLIENT_LIST();
		return;
	}

	pthread_mutex_unlock(&fw_mutex);

	LOCK_CONFIG();
	rc = fw_build();
	UNLOCK_CONFIG();

	if (rc == 0) {
		fw_fqdn_sets_setup();
		restore_clients();
	}

	UNLOCK_CLIENT_LIST();

	if (rc != 0) {
		debug(LOG_ERR, "The openNDS nftables table could not be put back, trying again in %d seconds", FW_CHECK_SECONDS);
		return;
	}

	fw_users_to_router(1);
	debug(LOG_NOTICE, "The openNDS nftables table has been rebuilt");
}

/* Is the users_to_router rule still in fw4? A fw4 reload replaces fw4's
 * own table and so removes it. chain caches the fw4 input chain name.
 */
static void
check_users_to_router(char *chain, size_t chain_size)
{
	s_config *config = config_get_config();
	int present;

	if (config->users_to_router_passthrough == 1) {
		return;
	}

	present = -1;

	if (chain[0] != '\0') {
		present = fw_u2r_present(chain);
	}

	if (present < 0) {
		// The chain name is not known yet, or fw4 has changed: look it up again
		if (fw_u2r_chain(config->gw_interface, chain, chain_size) != 0) {
			chain[0] = '\0';
			return;
		}

		present = fw_u2r_present(chain);
	}

	if (present != 0) {
		return;
	}

	pthread_mutex_lock(&fw_mutex);

	if (fw_stopped == 1) {
		pthread_mutex_unlock(&fw_mutex);
		return;
	}

	pthread_mutex_unlock(&fw_mutex);

	debug(LOG_WARNING, "The users_to_router rule has gone from fw4 chain [%s] (fw4 was reloaded). Putting it back.", chain);

	if (fw_u2r_add(chain) != 0) {
		debug(LOG_ERR, "Unable to put back the users_to_router rule in fw4 chain [%s]", chain);
	}
}

/** Launched in its own thread.
 *  Every FW_CHECK_SECONDS it checks that the openNDS table is there (its
 *  marker chain) and that the users_to_router rule is in fw4, and puts
 *  back whatever has gone. fw4 is never stopped, restarted or flushed.
 */
void *
thread_fw_check(void *arg)
{
	char chain[64] = "";
	int stopped;

	(void)arg;

	while (1) {
		sleep(FW_CHECK_SECONDS);

		pthread_mutex_lock(&fw_mutex);
		stopped = fw_stopped;
		pthread_mutex_unlock(&fw_mutex);

		if (stopped == 1) {
			continue;
		}

		if (fw_table_present() == 0) {
			fw_rebuild();
			continue;
		}

		check_users_to_router(chain, sizeof(chain));
	}

	return NULL;
}
