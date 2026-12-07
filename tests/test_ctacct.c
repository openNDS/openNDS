/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_ctacct.c
    @brief Tests for src/lib/ctacct.c: per-client accounting from conntrack
    entries and destroy events made up here, round by round
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "lib/ctacct.h"
#include "test_common.h"

/* A made-up entry: src to dst, with the counters of each direction */
static struct ct_entry flow(unsigned int id, const char *src, const char *dst,
	unsigned long long orig_bytes, unsigned long long reply_bytes)
{
	struct ct_entry entry;

	memset(&entry, 0, sizeof(entry));
	entry.family = AF_INET;

	if (strchr(src, ':') != NULL) {
		entry.family = AF_INET6;
	}

	inet_pton(entry.family, src, entry.orig_src);
	inet_pton(entry.family, dst, entry.orig_dst);
	entry.id = id;
	entry.orig_bytes = orig_bytes;
	entry.orig_packets = orig_bytes / 1000;
	entry.reply_bytes = reply_bytes;
	entry.reply_packets = reply_bytes / 1000;
	return entry;
}

/* Start a round with the two clients: 7 (an IPv4 and an IPv6 address) and 9 */
static void round_start(struct ctacct *acct)
{
	const char *a[] = { "192.168.118.149", "fd75:5746:d613::e49", "", NULL, "fe80::1%br-lan" };
	const char *b[] = { "192.168.118.150" };

	ctacct_begin(acct);
	ctacct_add_client(acct, 7, a, 5);
	ctacct_add_client(acct, 9, b, 1);
}

static void test_rounds(void)
{
	struct ctacct acct;
	struct ct_entry e1;
	struct ct_entry e2;
	struct ct_entry e3;
	struct ct_entry e4;
	struct ct_entry e5;
	struct ct_entry other;

	ctacct_init(&acct);

	// Round 1 takes note of the flows there are, and counts nothing
	round_start(&acct);
	check(acct.client_count == 2 && acct.addr_count == 3, "clients and their valid addresses");
	e1 = flow(1, "192.168.118.149", "141.95.207.211", 100000, 5000000);
	other = flow(2, "192.168.118.200", "141.95.207.211", 1000, 1000);
	ctacct_entry(&acct, &e1);
	ctacct_entry(&acct, &other);
	ctacct_end(&acct);
	check(acct.clients[0].up_bytes == 0 && acct.clients[0].down_bytes == 0, "the first round counts nothing");
	check(acct.flow_count == 2, "the first round keeps every flow");

	// Round 2: what each flow carried since round 1, both directions
	round_start(&acct);
	e1.orig_bytes = 150000;
	e1.orig_packets = 150;
	e1.reply_bytes = 9000000;
	e1.reply_packets = 9000;
	e2 = flow(3, "fd75:5746:d613::e49", "2a01:4f8:0:a232::2", 2000, 30000);
	e3 = flow(4, "10.0.0.5", "192.168.118.150", 7000, 400);
	ctacct_entry(&acct, &e1);
	ctacct_entry(&acct, &e2);
	ctacct_entry(&acct, &e3);
	ctacct_end(&acct);
	check(acct.clients[0].up_bytes == 50000 + 2000, "upload: the delta of the old flow and all of the new one");
	check(acct.clients[0].down_bytes == 4000000 + 30000, "download: the reply direction");
	check(acct.clients[0].up_packets == 50 + 2 && acct.clients[0].down_packets == 4000 + 30, "packets the same way");
	check(acct.clients[1].up_bytes == 400 && acct.clients[1].down_bytes == 7000, "a flow to the client: reply is upload, original is download");
	check(acct.flow_count == 3, "three flows kept (the other flow has gone)");

	// Round 3: e1 ends with a tail, e4 begins and ends between the rounds, e2 goes on, e3 vanishes (event lost)
	round_start(&acct);
	e1.orig_bytes = 160000;
	e1.reply_bytes = 9500000;
	e1.destroyed = 1;
	e4 = flow(5, "192.168.118.149", "9.9.9.9", 300, 600);
	e4.destroyed = 1;
	ctacct_event(&acct, &e1);
	ctacct_event(&acct, &e1);
	ctacct_event(&acct, &e4);
	e2.orig_bytes = 2500;
	e2.reply_bytes = 30000;
	ctacct_entry(&acct, &e2);
	ctacct_end(&acct);
	check(acct.clients[0].up_bytes == 10000 + 300 + 500, "upload: the tail of the ended flow, the short flow and the delta");
	check(acct.clients[0].down_bytes == 500000 + 600, "download: the tail and the short flow, a twice-read event once");
	check(acct.clients[1].up_bytes == 0 && acct.clients[1].down_bytes == 0, "a flow that vanished adds nothing");
	check(acct.flow_count == 1, "only the flow still there is kept");

	// Round 4: a counter that went back is a new entry with the same id
	round_start(&acct);
	e2.orig_bytes = 100;
	e2.reply_bytes = 200;
	ctacct_entry(&acct, &e2);
	ctacct_end(&acct);
	check(acct.clients[0].up_bytes == 100 && acct.clients[0].down_bytes == 200, "a counter that went back counts from 0");

	// A restart: the client's saved session is restored after the first round
	ctacct_free(&acct);
	ctacct_init(&acct);
	ctacct_begin(&acct);
	other = flow(2, "192.168.118.200", "141.95.207.211", 90000000, 800000000);
	ctacct_entry(&acct, &other);
	ctacct_end(&acct);
	check(acct.flow_count == 1, "first round with no clients yet: the flow is kept");
	ctacct_begin(&acct);
	ctacct_add_client(&acct, 11, (const char *[]){ "192.168.118.200" }, 1);
	other.orig_bytes += 1000;
	other.reply_bytes += 20000;
	ctacct_entry(&acct, &other);
	ctacct_end(&acct);
	check(acct.clients[0].up_bytes == 1000 && acct.clients[0].down_bytes == 20000, "a restored client's long flow: only what it carried since the first round");

	// Then the client logs out (not in the list): its flows are not counted, but kept
	ctacct_begin(&acct);
	e5 = flow(6, "192.168.118.149", "1.1.1.1", 5000, 5000);
	ctacct_entry(&acct, &e5);
	ctacct_event(&acct, &e2);
	ctacct_end(&acct);
	check(acct.client_count == 0, "no clients");
	check(acct.flow_count == 1, "the flows are kept all the same");

	// It logs in again: the flow seen while it was not a client counts only from then
	round_start(&acct);
	e5.orig_bytes += 70;
	e5.reply_bytes += 30;
	ctacct_entry(&acct, &e5);
	ctacct_end(&acct);
	check(acct.clients[0].up_bytes == 70 && acct.clients[0].down_bytes == 30, "a flow from before the login: only the delta");

	ctacct_free(&acct);
	check(acct.flows == NULL && acct.events_fd == -1, "freed");
}

static void test_many(void)
{
	struct ctacct acct;
	struct ct_entry e;
	char ip[32];
	const char *ips[1];
	unsigned long long total = 0;
	int i;
	int round;

	// 200 clients with 10 flows each, over three rounds
	ctacct_init(&acct);

	for (round = 0; round < 3; round++) {
		ctacct_begin(&acct);

		for (i = 0; i < 200; i++) {
			snprintf(ip, sizeof(ip), "10.1.%d.%d", i / 100, i % 100 + 1);
			ips[0] = ip;
			ctacct_add_client(&acct, (unsigned int)i + 1, ips, 1);
		}

		for (i = 0; i < 2000; i++) {
			snprintf(ip, sizeof(ip), "10.1.%d.%d", (i / 10) / 100, (i / 10) % 100 + 1);
			e = flow((unsigned int)(1000 + i), ip, "8.8.8.8", (unsigned long long)(round + 1) * 1000, (unsigned long long)(round + 1) * 2000);
			ctacct_entry(&acct, &e);
		}

		ctacct_end(&acct);
	}

	for (i = 0; i < 200; i++) {
		total += acct.clients[i].up_bytes + acct.clients[i].down_bytes;
	}

	check(acct.flow_count == 2000, "2000 flows kept");
	check(total == 2000ULL * 3000, "each flow's delta counted once in the last round");
	check(acct.clients[123].up_bytes == 10 * 1000 && acct.clients[123].down_bytes == 10 * 2000, "one client's ten flows");
	ctacct_free(&acct);
}

int main(void)
{
	test_rounds();
	test_many();

	return finish("ctacct");
}
