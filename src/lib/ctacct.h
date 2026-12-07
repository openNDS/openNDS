/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ctacct.h
    @brief Per-client byte and packet accounting from the conntrack table, for when
    flow offloading is on. Offloaded packets pass no nftables counter, but the
    flowtable (with its counter flag) adds them to their conntrack entries.

    Each round the conntrack table is dumped, and the counters of every flow are
    kept for the next round. A flow is a client's if its original
    source is one of the client's addresses (upload is the original direction,
    download the reply), or its original destination is (the other way round).
    A client gets what each of its flows carried since the last round; a flow
    that was not there in the last round began since, so all of it counts. A flow that ended in between
    comes as a destroy event with its last counters, so its tail is counted too,
    and so is a flow that began and ended between two rounds.

    The first round only takes note of the flows there are: what they carried
    before is not counted. As flows that are not a client's are kept too, a
    saved session restored after a restart, or a client that has just logged
    in, gets only what its older flows carry from then on.
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _NDS_CTACCT_H_
#define _NDS_CTACCT_H_

#include <stddef.h>

#include "lib/ct.h"

/** @brief What one client sent and received since the last round */
struct ctacct_client {
	unsigned int id;			/**< the client id */
	unsigned long long up_bytes;		/**< upload, layer 3 bytes */
	unsigned long long up_packets;
	unsigned long long down_bytes;		/**< download */
	unsigned long long down_packets;
};

/** @brief One address of a client */
struct ctacct_addr {
	int family;				/**< AF_INET or AF_INET6 */
	unsigned char addr[16];
	size_t client;				/**< index into the clients */
};

/** @brief One flow of a client and its counters as last seen */
struct ctacct_flow {
	int family;
	unsigned int ct_id;			/**< the kernel's id of the conntrack entry */
	unsigned char orig_src[16];		/**< with the id, the key of the flow */
	unsigned long long orig_bytes;
	unsigned long long orig_packets;
	unsigned long long reply_bytes;
	unsigned long long reply_packets;
	int ended;				/**< 1 once its destroy event has been counted */
};

/** @brief The accounting state, kept from one round to the next */
struct ctacct {
	struct ctacct_flow *flows;		/**< the flows of the last round, sorted */
	size_t flow_count;
	size_t flow_room;
	struct ctacct_flow *next;		/**< the flows of this round */
	size_t next_count;
	size_t next_room;
	struct ctacct_addr *addrs;		/**< the addresses of this round's clients, sorted by ctacct_run */
	size_t addr_count;
	size_t addr_room;
	struct ctacct_client *clients;		/**< this round's clients and what they carried */
	size_t client_count;
	size_t client_room;
	int addrs_sorted;
	int seeded;				/**< 1 once a round has taken note of the flows */
	int events_fd;				/**< the destroy events socket, or -1 */
	unsigned long long events;		/**< destroy events read */
	int events_lost;			/**< 1 if the kernel dropped events in the last round */
};

/** @brief Start with no flows and no clients */
void ctacct_init(struct ctacct *acct);

/** @brief Free what acct holds and close its socket */
void ctacct_free(struct ctacct *acct);

/** @brief Start a round: no clients yet */
void ctacct_begin(struct ctacct *acct);

/** @brief Add a client of this round with its addresses (IPv4 or IPv6 text; NULL,
 * empty and not valid ones are left out). Returns 0, or -1 if out of memory.
 */
int ctacct_add_client(struct ctacct *acct, unsigned int id, const char *const *ips, int count);

/** @brief Count one destroy event. ctacct_begin and the clients must come first. */
void ctacct_event(struct ctacct *acct, const struct ct_entry *entry);

/** @brief Count one entry of this round's dump. Destroy events must come first. */
void ctacct_entry(struct ctacct *acct, const struct ct_entry *entry);

/** @brief End the round: this round's flows are kept for the next */
void ctacct_end(struct ctacct *acct);

/** @brief One whole round with the kernel, after ctacct_begin and the clients: read
 * the destroy events (opening the socket the first time), dump both families and end
 * the round. The clients then hold what each carried. Returns 0, or -1 with errno set
 * if the dump failed (the flows of the last round are then kept).
 */
int ctacct_run(struct ctacct *acct);

#endif /* _NDS_CTACCT_H_ */
