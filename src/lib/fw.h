/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fw.h
    @brief The openNDS firewall: nftables rules in openNDS's own table
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    All openNDS rules live in one table, "inet opennds", with its own base
    chains at fixed priorities. Nothing is added to the system firewall
    (fw4) except the one users_to_router rule, and fw4 is never stopped,
    restarted or flushed.

    Changes are written as nft batches ("nft -f -") and run through
    spawn.c, never through a shell. Rules are read back with
    "nft -a list chain", one chain at a time.

    Addresses can be IPv4 or IPv6. A rule for one address uses "ip" or
    "ip6" to match its family.
*/

#ifndef _NDS_FW_H_
#define _NDS_FW_H_

#include <stddef.h>

/** @brief The nftables family and name of the openNDS table */
#define FW_TABLE "inet opennds"

/** @brief An empty chain that is only there to be looked for: if it has gone, the table has gone */
#define FW_CHAIN_MARKER "ndsMARK"

/* Base chains: their hook and priority are fixed in fw.c */
#define FW_CHAIN_MANGLE_PRE "ndsPRE"	/**< prerouting -150: marks client packets */
#define FW_CHAIN_MANGLE_FWD "ndsPOST"	/**< forward -150: counts and marks download packets */
#define FW_CHAIN_NAT "ndsNAT"		/**< nat prerouting -100: the portal redirect */
#define FW_CHAIN_INPUT "ndsINP"		/**< input -100: users to the router */
#define FW_CHAIN_FORWARD "ndsFWD"	/**< forward -100: users to the Internet */
#define FW_CHAIN_INPUT_ALLOW "nds_allow_INP"	/**< input 100: accepts what the openNDS rules let through */
#define FW_CHAIN_FORWARD_ALLOW "nds_allow_FWD"	/**< forward 100: accepts what the openNDS rules let through */

/* Regular chains */
#define FW_CHAIN_TRUSTED "ndsTRU"	/**< marks packets from trusted MACs */
#define FW_CHAIN_OUTGOING "ndsOUT"	/**< one rule per client: marks and counts its upload packets */
#define FW_CHAIN_INCOMING "ndsINC"	/**< one rule per client: marks and counts its download packets */
#define FW_CHAIN_REDIRECT "ndsRDR"	/**< the portal redirect for packets from the gateway interface */
#define FW_CHAIN_TO_INTERNET "ndsNET"	/**< packets from the gateway interface to the Internet */
#define FW_CHAIN_TO_ROUTER "ndsRTR"	/**< packets from the gateway interface to the router */
#define FW_CHAIN_AUTO_TO_ROUTER "ndsRTA"	/**< the automatic users_to_router rules (fw_auto_port), rewritten when they change */
#define FW_CHAIN_AUTHENTICATED "ndsAUT"	/**< packets of authenticated clients to the Internet */
#define FW_CHAIN_FT_INC "nds_ft_INC"	/**< flow offload of download packets */
#define FW_CHAIN_FT_OUT "nds_ft_OUT"	/**< flow offload of upload packets */

/* The flowtable */
#define FW_FLOWTABLE "ndsft"

/** @brief The nftables family and name of the rate limit table
 *
 * Its base chains hook the gateway interface's ports (the member ports of a bridge)
 * at priority -500, ahead of the flowtable, so a limit holds for offloaded flows too.
 */
#define FW_RATE_TABLE "netdev opennds"
#define FW_CHAIN_DOWNLOAD_HOOK "ndsDLH"	/**< egress of the ports -500: jumps to ndsDLR */
#define FW_CHAIN_UPLOAD_HOOK "ndsULH"	/**< ingress of the ports -500: jumps to ndsULR */
#define FW_CHAIN_DOWNLOAD_RATE "ndsDLR"	/**< two rules per client over its download threshold: ether daddr, limit or drop */
#define FW_CHAIN_UPLOAD_RATE "ndsULR"	/**< two rules per client over its upload threshold: ether saddr, limit or drop */

/** @brief The comment on the users_to_router rule in the fw4 input chain of the gateway interface */
#define FW_U2R_COMMENT "!opennds: users_to_router"

/** @brief A growing text buffer for an nft batch */
struct fw_buf {
	char *data;
	size_t len;
	size_t size;
	int failed;	/**< 1 if memory ran out: the batch must not be run */
};

void fw_buf_init(struct fw_buf *buf);
void fw_buf_free(struct fw_buf *buf);

/** @brief Add printf formatted text to the batch */
void fw_buf_add(struct fw_buf *buf, const char *format, ...) __attribute__((format(printf, 2, 3)));

/** @brief Run a batch with "nft -f -". Returns the nft exit status, or a SPAWN_ERR value. */
int fw_nft_batch(const char *batch);

/** @brief Run fw_nft_batch on a buffer. Returns -1 if the buffer failed. */
int fw_buf_run(struct fw_buf *buf);

/** @brief "nft -a list chain <table> <chain>"
 *
 * table is FW_TABLE or another table such as "inet fw4".
 * Returns the listing, which the caller frees, or NULL if the chain does
 * not exist or nft could not be run.
 */
char *fw_list_chain(const char *table, const char *chain);

/** @brief "nft -a -t list table <table>", sets without their elements. Freed by the caller, or NULL. */
char *fw_list_table(const char *table);

/** @brief 4 for an IPv4 address or prefix (a.b.c.d or a.b.c.d/n), 6 for IPv6, 0 for anything else */
int fw_addr_family(const char *addr);

/** @brief "ip" for 4, "ip6" for 6 */
const char *fw_family_word(int family);

/** @brief 1 if two addresses of the same family are the same address, however they are written */
int fw_addr_same(const char *a, const char *b);

/** @brief 1 if mac is six two-digit hex numbers separated by colons */
int fw_mac_valid(const char *mac);

/* Rulesets */

/** @brief Turn one ruleset rule into nft rule text
 *
 * rule is a value of the users_to_router, preauthenticated_users or
 * authenticated_users list, for example "allow tcp port 22 to 192.168.8.1":
 * allow, passthrough or block (anything else is block, as in v11), then
 * optionally all, tcp or udp; port N (or N-M) with tcp or udp; to or from
 * an IPv4 or IPv6 address or prefix. The port is always the destination port.
 * out gets for example "ip daddr 192.168.8.1 tcp dport 22 counter accept".
 * Returns 0, or -1 if the rule is not valid (it is then left out).
 */
int fw_rule_to_nft(const char *rule, char *out, size_t out_size);

/** @brief Add a ruleset's rules to a chain, in the order given
 *
 * list is the ruleset as the daemon reads it: urlencoded rules separated
 * by spaces. Rules that are not valid are left out and counted.
 * Returns the number of rules left out.
 */
int fw_ruleset_add(struct fw_buf *buf, const char *chain, const char *list);

/** @brief An automatic users_to_router rule: tcp to this port on the router is accepted
 *
 * openNDS adds these by itself, for services on the router that clients
 * must reach before they log in, such as a FAS on this router. They go in
 * their own chain, so they can be changed while openNDS runs.
 */
struct fw_auto_port {
	int port;		/**< 1 to 65535 */
	char why[32];		/**< what it is for, eg "local FAS"; used as the rule comment */
};

/** @brief The most automatic users_to_router rules */
#define FW_AUTO_PORTS_MAX 8

/** @brief Add an automatic rule to a list, unless the port is not valid or is already there
 *
 * count is the number in the list now. Returns the new number.
 */
int fw_auto_port_add(struct fw_auto_port *ports, int count, int port, const char *why);

/** @brief 1 if two lists of automatic rules are the same */
int fw_auto_ports_same(const struct fw_auto_port *a, int a_count, const struct fw_auto_port *b, int b_count);

/** @brief Write the batch that replaces the automatic users_to_router rules */
void fw_auto_ports_batch(struct fw_buf *buf, const struct fw_auto_port *ports, int count);

/** @brief The apmond port to accept, from the apmond config: 0 if apmond is not in use
 *
 * enabled is apmond.setup.enabled (NULL if not set: enabled), port is
 * apmond.setup.port (NULL if not set: 2468), and init_enabled is 1 if
 * /etc/init.d/apmond is enabled. A port that is not 1 to 65535 gives 2468.
 */
int fw_apmond_port(const char *enabled, const char *port, int init_enabled);

/** @brief The default apmond port */
#define FW_APMOND_DEFAULT_PORT 2468

/** @brief What the whole openNDS ruleset needs to know */
struct fw_setup {
	const char *gw_interface;
	const char *gw_ip;		/**< the gateway address */
	const char *gw_ip6;		/**< with an IPv4 gw_ip: the gateway's IPv6 address for IPv6 clients, or NULL */
	const char *gw_address;		/**< address:port of the web server, the redirect target */
	int gw_port;
	int redirect_gw_fqdn;		/**< 1: http to gw_ip goes to gw_port (gatewayfqdn is not disabled) */
	const char *fas_ip4;		/**< the FAS addresses, or NULL */
	const char *fas_ip6;
	int fas_port;			/**< 0 if there is no FAS to let preauthenticated users reach */
	const struct fw_auto_port *auto_ports;	/**< the automatic users_to_router rules */
	int auto_count;
	unsigned int mark_trusted;
	unsigned int mark_authenticated;
	unsigned int mark_mask;
	const char *users_to_router;	/**< the rulesets, as for fw_ruleset_add */
	const char *preauthenticated_users;
	const char *authenticated_users;
	const char *flow_devices;	/**< devices for the flowtable, separated by spaces, or NULL for no offload */
	const char *rate_devices;	/**< devices for the rate limit chains (the gateway interface's ports), or NULL */
};

/** @brief Does the ruleset list (urlencoded rules separated by spaces) end with a rule
 * that accepts everything, such as "allow all"? Returns 1 or 0.
 */
int fw_ruleset_ends_with_accept(const char *list);

/** @brief The users_to_router rules that are always there, in front of the configured ones */
#define FW_U2R_ESSENTIALS "allow%20udp%20port%2053 allow%20tcp%20port%2053 allow%20udp%20port%2067 allow%20tcp%20port%2022 allow%20tcp%20port%20443"

/** @brief Write the batch that removes any old openNDS table and builds the whole ruleset
 *
 * Returns the number of ruleset rules left out as not valid.
 */
int fw_setup_batch(struct fw_buf *buf, const struct fw_setup *setup);

/** @brief Write the batch that builds the portal redirect chain again, for a new
 * gateway IPv6 address (setup->gw_ip6, or NULL for none). Only the gateway, FAS
 * and mark fields of setup are used. Returns 0, or -1 if setup is not valid.
 */
int fw_redirect_batch(struct fw_buf *buf, const struct fw_setup *setup);

/** @brief Rebuild the offload chains, with the flowtable for these devices (separated by spaces).
 * The offload chains are always flushed first, so the flow add rules sit in front of the
 * final return. replace deletes the old flowtable. With no devices (NULL, or a name that is
 * not valid) there is no flowtable, and the chains only return.
 */
void fw_flowtable_batch(struct fw_buf *buf, const char *devices, int replace);

/** @brief Hook the rate limit chains to these devices (separated by spaces)
 *
 * One multi-device base chain for each direction: ndsDLH on egress, ndsULH on ingress,
 * priority -500, each jumping to the per-client rules in ndsDLR or ndsULR, which stay
 * as they are. replace deletes the hook chains there are now first. With no devices
 * (NULL, or a name that is not valid) there are no hook chains, and no limit applies.
 */
void fw_rate_hooks_batch(struct fw_buf *buf, const char *devices, int replace);

/** @brief Delete the openNDS tables (inet and netdev) if they are there. Returns 0, or the nft error. */
int fw_table_destroy(void);

/** @brief Delete the three tables of openNDS v11 (nds_filter, nds_mangle and nds_nat), if a
 * v11 left them behind. Nothing else is touched. Returns 0, or the nft error.
 */
int fw_v11_tables_destroy(void);

/** @brief 1 if the openNDS table is there (its marker chain is listed), 0 if not */
int fw_table_present(void);

/* Clients */

/** @brief The most IPv6 addresses a client's rules are given at once (more are learned by the rules) */
#define FW_CLIENT_IP6_MAX 8

/** @brief What one authenticated client's rules need
 *
 * Each client has, named by its id N:
 * - counters ndsUP_N and ndsDN_N, shared by its IPv4 and IPv6 rules;
 * - limits ndsUL_N and ndsDL_N when it has a rate limit, shared the same way;
 * - set ndsC6_N, its IPv6 addresses. The upload rule adds the source of each
 *   IPv6 packet from its MAC (link-local left out), with a timeout of a day.
 * Every rule of the client has the comment "ndscN".
 */
struct fw_client {
	unsigned int id;			/**< the client id, 1 or more */
	const char *ip;				/**< the IPv4 address, or NULL or "" (an IPv6 address here is added to the set) */
	const char *mac;
	const char *ip6[FW_CLIENT_IP6_MAX];	/**< IPv6 addresses already known */
	int ip6_count;
	unsigned int mark;			/**< the authenticated mark */
	unsigned long long out_packets;		/**< counters to start from (a rebuilt ruleset) */
	unsigned long long out_bytes;
	unsigned long long in_packets;
	unsigned long long in_bytes;
	unsigned long long up_limit;		/**< bytes a second, 0 for no limit */
	unsigned long long up_burst;		/**< burst in bytes, 0 for fw_rate_burst of the limit */
	unsigned long long down_limit;
	unsigned long long down_burst;
};

/** @brief The smallest burst of a rate limit, in bytes: a few full size packets */
#define FW_RATE_BURST_MIN 10000

/** @brief The burst of a limit of bytes_per_second: a quarter of a second of the rate,
 * but never less than FW_RATE_BURST_MIN
 */
unsigned long long fw_rate_burst(unsigned long long bytes_per_second);

/** @brief The byte rate of a limit given in kbit/s (as uploadrate and downloadrate are) */
unsigned long long fw_rate_bytes(unsigned long long kbit);

/** @brief Add the rules, counters, limits and set of one client. Returns -1 if its id, address or MAC is not valid. */
int fw_client_batch(struct fw_buf *buf, const struct fw_client *client);

/** @brief Delete every rule of client id, then its counters, limits and set
 *
 * Returns the number of rules deleted, or -1 if a chain could not be read or nft failed.
 */
int fw_client_delete(unsigned int id);

/** @brief Replace a client's upload (upload 1) or download (upload 0) rate rules and limit
 *
 * The limit is client->up_limit and up_burst, or down_limit and down_burst. With a
 * limit of 0 the client has no rules in the rate limit table. Returns 0, or -1.
 */
int fw_client_rate_replace(const struct fw_client *client, int upload);

/** @brief Delete every rule in a chain that matches this address (or MAC, for ether rules) as a whole word
 *
 * Used for the trusted MAC rules. Returns the number of rules deleted, or -1 if the chain could not be read.
 */
int fw_delete_matching(const char *chain, const char *addr);

/** @brief Add an IPv6 address to a client's set. Returns the nft exit status, or -1. */
int fw_client_add_ip6(unsigned int id, const char *ip6);

/** @brief Called for each client counter read back: the client id, 1 for upload or 0 for download, and the counts */
typedef void (*fw_counter_cb)(unsigned int id, int upload, unsigned long long packets, unsigned long long bytes, void *ctx);

/** @brief Read the client counters (ndsUP_N and ndsDN_N) from "nft list counters"
 *
 * Returns the number of counters read, or -1 if they could not be read.
 */
int fw_counters_read(fw_counter_cb cb, void *ctx);

/** @brief Parse "nft list counters" output, as fw_counters_read does. Returns the number of counters. */
int fw_counters_parse(char *listing, fw_counter_cb cb, void *ctx);

/** @brief The counters of the rule in chain that jumps to target. Returns 0, or -1 if not found. */
int fw_jump_counter(const char *chain, const char *target, unsigned long long *packets, unsigned long long *bytes);

/** @brief Add or delete one element of a set. Returns the nft exit status. */
int fw_set_element(int add, const char *set, const char *element);

/** @brief The rule that marks packets from a trusted MAC */
int fw_trust_batch(struct fw_buf *buf, const char *mac, unsigned int mark);

/* users_to_router: the one rule openNDS adds to fw4 */

/** @brief Find the fw4 input chain for the gateway interface, eg input_lan
 *
 * Returns 0 if found, 1 if fw4 is running but has no input chain for
 * this interface, -1 if fw4 is not running.
 */
int fw_u2r_chain(const char *gw_interface, char *chain, size_t chain_size);

/** @brief 1 if the users_to_router rule is in this fw4 chain, 0 if not, -1 if the chain has gone */
int fw_u2r_present(const char *chain);

/** @brief Insert the users_to_router rule at the top of this fw4 chain. Returns the nft exit status. */
int fw_u2r_add(const char *chain);

/** @brief Delete every users_to_router rule from fw4. Returns the number deleted, or -1 if fw4 is not running. */
int fw_u2r_remove(void);

/** @brief Turn fw4 flow offloading off
 *
 * fw4's own flow offloading would move client flows past the openNDS
 * chains, so they are not counted or limited. If firewall.@defaults[0]
 * has flow_offloading or flow_offloading_hw set to 1, they are set to 0
 * and committed on their own (changes other programs have pending for
 * the firewall config stay pending), then fw4 is reloaded if it is running.
 * Returns 1 if it was on and has been turned off, 0 if it was off, -1 on error.
 */
int fw_fw4_offload_off(void);

#endif /* _NDS_FW_H_ */
