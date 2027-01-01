/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ctacct.c
    @brief Per-client accounting from the conntrack table: see ctacct.h
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "lib/ctacct.h"

/* The address size of a family */
static size_t addr_size(int family)
{
	if (family == AF_INET6) {
		return 16;
	}

	return 4;
}

static int addr_compare(const void *a, const void *b)
{
	const struct ctacct_addr *x = a;
	const struct ctacct_addr *y = b;

	if (x->family != y->family) {
		return x->family < y->family ? -1 : 1;
	}

	return memcmp(x->addr, y->addr, sizeof(x->addr));
}

static int flow_compare(const void *a, const void *b)
{
	const struct ctacct_flow *x = a;
	const struct ctacct_flow *y = b;

	if (x->family != y->family) {
		return x->family < y->family ? -1 : 1;
	}

	if (x->ct_id != y->ct_id) {
		return x->ct_id < y->ct_id ? -1 : 1;
	}

	return memcmp(x->orig_src, y->orig_src, sizeof(x->orig_src));
}

void ctacct_init(struct ctacct *acct)
{
	memset(acct, 0, sizeof(*acct));
	acct->events_fd = -1;
}

void ctacct_free(struct ctacct *acct)
{
	free(acct->flows);
	free(acct->next);
	free(acct->addrs);
	free(acct->clients);

	if (acct->events_fd >= 0) {
		close(acct->events_fd);
	}

	ctacct_init(acct);
}

void ctacct_begin(struct ctacct *acct)
{
	acct->addr_count = 0;
	acct->client_count = 0;
	acct->next_count = 0;
	acct->addrs_sorted = 0;
	acct->events_lost = 0;
}

/* Make room for one more of size bytes in *array. Returns 0, or -1 if out of memory. */
static int grow(void **array, size_t *room, size_t count, size_t size)
{
	size_t want;
	void *bigger;

	if (count < *room) {
		return 0;
	}

	want = *room * 2;

	if (want < 16) {
		want = 16;
	}

	bigger = realloc(*array, want * size);

	if (bigger == NULL) {
		return -1;
	}

	*array = bigger;
	*room = want;
	return 0;
}

int ctacct_add_client(struct ctacct *acct, unsigned int id, const char *const *ips, int count)
{
	struct ctacct_client *client;
	struct ctacct_addr *addr;
	int i;

	if (grow((void **)&acct->clients, &acct->client_room, acct->client_count, sizeof(*acct->clients)) != 0) {
		return -1;
	}

	client = &acct->clients[acct->client_count];
	memset(client, 0, sizeof(*client));
	client->id = id;

	for (i = 0; i < count; i++) {
		if (ips[i] == NULL || ips[i][0] == '\0') {
			continue;
		}

		if (grow((void **)&acct->addrs, &acct->addr_room, acct->addr_count, sizeof(*acct->addrs)) != 0) {
			return -1;
		}

		addr = &acct->addrs[acct->addr_count];
		memset(addr, 0, sizeof(*addr));
		addr->client = acct->client_count;

		if (inet_pton(AF_INET, ips[i], addr->addr) == 1) {
			addr->family = AF_INET;
		} else if (inet_pton(AF_INET6, ips[i], addr->addr) == 1) {
			addr->family = AF_INET6;
		} else {
			continue;
		}

		acct->addr_count++;
	}

	acct->client_count++;
	acct->addrs_sorted = 0;
	return 0;
}

/* The client with this address, or NULL */
static struct ctacct_client *find_client(struct ctacct *acct, int family, const unsigned char *addr)
{
	struct ctacct_addr want;
	struct ctacct_addr *found;

	if (acct->addr_count == 0) {
		return NULL;
	}

	if (!acct->addrs_sorted) {
		qsort(acct->addrs, acct->addr_count, sizeof(*acct->addrs), addr_compare);
		acct->addrs_sorted = 1;
	}

	memset(&want, 0, sizeof(want));
	want.family = family;
	memcpy(want.addr, addr, addr_size(family));
	found = bsearch(&want, acct->addrs, acct->addr_count, sizeof(*acct->addrs), addr_compare);

	if (found == NULL) {
		return NULL;
	}

	return &acct->clients[found->client];
}

/* The client of an entry, and whether it is the original destination (*reversed 1), or NULL */
static struct ctacct_client *entry_client(struct ctacct *acct, const struct ct_entry *entry, int *reversed)
{
	struct ctacct_client *client;

	*reversed = 0;
	client = find_client(acct, entry->family, entry->orig_src);

	if (client != NULL) {
		return client;
	}

	*reversed = 1;
	return find_client(acct, entry->family, entry->orig_dst);
}

/* The flow of the last round with this entry's key, or NULL */
static struct ctacct_flow *find_flow(struct ctacct *acct, const struct ct_entry *entry)
{
	struct ctacct_flow want;

	if (acct->flow_count == 0) {
		return NULL;
	}

	memset(&want, 0, sizeof(want));
	want.family = entry->family;
	want.ct_id = entry->id;
	memcpy(want.orig_src, entry->orig_src, addr_size(entry->family));
	return bsearch(&want, acct->flows, acct->flow_count, sizeof(*acct->flows), flow_compare);
}

/* now less then, or all of now if the counter went back (a new entry with the same key) */
static unsigned long long delta(unsigned long long now, unsigned long long then)
{
	if (now < then) {
		return now;
	}

	return now - then;
}

/* Add what an entry carried since flow (NULL: all of it) to its client */
static void count_entry(struct ctacct_client *client, int reversed, const struct ct_entry *entry, const struct ctacct_flow *flow)
{
	unsigned long long orig_bytes = entry->orig_bytes;
	unsigned long long orig_packets = entry->orig_packets;
	unsigned long long reply_bytes = entry->reply_bytes;
	unsigned long long reply_packets = entry->reply_packets;

	if (flow != NULL) {
		orig_bytes = delta(entry->orig_bytes, flow->orig_bytes);
		orig_packets = delta(entry->orig_packets, flow->orig_packets);
		reply_bytes = delta(entry->reply_bytes, flow->reply_bytes);
		reply_packets = delta(entry->reply_packets, flow->reply_packets);
	}

	if (reversed) {
		client->up_bytes += reply_bytes;
		client->up_packets += reply_packets;
		client->down_bytes += orig_bytes;
		client->down_packets += orig_packets;
		return;
	}

	client->up_bytes += orig_bytes;
	client->up_packets += orig_packets;
	client->down_bytes += reply_bytes;
	client->down_packets += reply_packets;
}

void ctacct_event(struct ctacct *acct, const struct ct_entry *entry)
{
	struct ctacct_client *client;
	struct ctacct_flow *flow;
	int reversed;

	if (!acct->seeded) {
		return;
	}

	client = entry_client(acct, entry, &reversed);
	flow = find_flow(acct, entry);

	if (flow != NULL && flow->ended) {
		return;
	}

	if (flow != NULL) {
		flow->ended = 1;
	}

	if (client == NULL) {
		return;
	}

	// A flow not seen in the last round began after it: all it carried is new
	count_entry(client, reversed, entry, flow);
}

void ctacct_entry(struct ctacct *acct, const struct ct_entry *entry)
{
	struct ctacct_client *client;
	struct ctacct_flow *flow;
	struct ctacct_flow *keep;
	int reversed;

	client = entry_client(acct, entry, &reversed);

	/* Every flow is kept, a client's or not. A flow that is not in the last round's
	 * table began since then, so all it carried is new. A client's flows from before
	 * it was a client (a saved session restored after a restart, a client that has
	 * just logged in) are in the table, so only what they carry from now on counts.
	 */

	if (grow((void **)&acct->next, &acct->next_room, acct->next_count, sizeof(*acct->next)) != 0) {
		return;
	}

	flow = find_flow(acct, entry);

	if (flow != NULL && flow->ended) {
		// Counted to its end already (the id came back for a new entry: start from here)
		flow = NULL;
	} else if (acct->seeded && client != NULL) {
		count_entry(client, reversed, entry, flow);
	}

	keep = &acct->next[acct->next_count];
	memset(keep, 0, sizeof(*keep));
	keep->family = entry->family;
	keep->ct_id = entry->id;
	memcpy(keep->orig_src, entry->orig_src, addr_size(entry->family));
	keep->orig_bytes = entry->orig_bytes;
	keep->orig_packets = entry->orig_packets;
	keep->reply_bytes = entry->reply_bytes;
	keep->reply_packets = entry->reply_packets;
	acct->next_count++;
}

void ctacct_end(struct ctacct *acct)
{
	struct ctacct_flow *old = acct->flows;
	size_t old_room = acct->flow_room;

	if (acct->next_count > 0) {
		qsort(acct->next, acct->next_count, sizeof(*acct->next), flow_compare);
	}

	acct->flows = acct->next;
	acct->flow_count = acct->next_count;
	acct->flow_room = acct->next_room;

	// The old array is used for the next round
	acct->next = old;
	acct->next_count = 0;
	acct->next_room = old_room;
	acct->seeded = 1;
}

static int event_cb(const struct ct_entry *entry, void *ctx)
{
	ctacct_event(ctx, entry);
	return 0;
}

static int entry_cb(const struct ct_entry *entry, void *ctx)
{
	ctacct_entry(ctx, entry);
	return 0;
}

int ctacct_run(struct ctacct *acct)
{
	int lost = 0;
	int n;
	int saved;

	if (acct->events_fd < 0) {
		// Without the events, the tail of a flow that ends between rounds is not counted
		acct->events_fd = ct_events_open();
	} else {
		n = ct_events_read(acct->events_fd, event_cb, acct, &lost);

		if (n > 0) {
			acct->events += (unsigned long long)n;
		}

		acct->events_lost = lost;
	}

	acct->next_count = 0;

	if (ct_dump(AF_INET, entry_cb, acct) != 0 || ct_dump(AF_INET6, entry_cb, acct) != 0) {
		saved = errno;
		acct->next_count = 0;
		errno = saved;
		return -1;
	}

	ctacct_end(acct);
	return 0;
}
