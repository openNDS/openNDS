/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_ct.c
    @brief Tests for src/lib/ct.c: the kernel version check, and the ctnetlink
    messages built and parsed, with conntrack entries made up here
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <endian.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nfnetlink_conntrack.h>
#include <linux/netfilter/nf_conntrack_common.h>

#include "lib/ct.h"
#include "test_common.h"

/* A message made up in a buffer, with a stack of open nests */
struct msg_maker {
	char buf[1024];
	size_t len;
	size_t nest[8];
	int depth;
};

static void maker_start(struct msg_maker *m, int family)
{
	struct nlmsghdr *msg = (struct nlmsghdr *)m->buf;
	struct nfgenmsg *gen;

	memset(m, 0, sizeof(*m));
	msg->nlmsg_type = (NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_NEW;
	msg->nlmsg_flags = NLM_F_MULTI;
	msg->nlmsg_seq = 1;
	gen = NLMSG_DATA(msg);
	gen->nfgen_family = family;
	gen->version = NFNETLINK_V0;
	m->len = NLMSG_LENGTH(sizeof(struct nfgenmsg));
}

static void maker_attr(struct msg_maker *m, int type, const void *data, size_t len)
{
	struct nlattr *attr = (struct nlattr *)(m->buf + NLA_ALIGN(m->len));

	attr->nla_type = type;
	attr->nla_len = NLA_HDRLEN + len;
	memcpy(((char *)attr) + NLA_HDRLEN, data, len);
	m->len = NLA_ALIGN(m->len) + NLA_ALIGN(attr->nla_len);
}

static void maker_open(struct msg_maker *m, int type)
{
	struct nlattr *attr = (struct nlattr *)(m->buf + NLA_ALIGN(m->len));

	attr->nla_type = type | NLA_F_NESTED;
	m->nest[m->depth] = NLA_ALIGN(m->len);
	m->depth++;
	m->len = NLA_ALIGN(m->len) + NLA_HDRLEN;
}

static void maker_close(struct msg_maker *m)
{
	struct nlattr *attr;

	m->depth--;
	attr = (struct nlattr *)(m->buf + m->nest[m->depth]);
	attr->nla_len = m->len - m->nest[m->depth];
}

static struct nlmsghdr *maker_end(struct msg_maker *m)
{
	struct nlmsghdr *msg = (struct nlmsghdr *)m->buf;

	msg->nlmsg_len = m->len;
	return msg;
}

static void maker_tuple(struct msg_maker *m, int type, int family, const char *src, const char *dst, int sport, int dport)
{
	unsigned char a[16];
	unsigned char b[16];
	uint8_t proto = IPPROTO_TCP;
	uint16_t port;
	size_t size = 4;

	inet_pton(family, src, a);
	inet_pton(family, dst, b);

	if (family == AF_INET6) {
		size = 16;
	}

	maker_open(m, type);
	maker_open(m, CTA_TUPLE_IP);

	if (family == AF_INET) {
		maker_attr(m, CTA_IP_V4_SRC, a, size);
		maker_attr(m, CTA_IP_V4_DST, b, size);
	} else {
		maker_attr(m, CTA_IP_V6_SRC, a, size);
		maker_attr(m, CTA_IP_V6_DST, b, size);
	}

	maker_close(m);
	maker_open(m, CTA_TUPLE_PROTO);
	maker_attr(m, CTA_PROTO_NUM, &proto, 1);
	port = htons(sport);
	maker_attr(m, CTA_PROTO_SRC_PORT, &port, 2);
	port = htons(dport);
	maker_attr(m, CTA_PROTO_DST_PORT, &port, 2);
	maker_close(m);
	maker_close(m);
}

static void maker_counters(struct msg_maker *m, int type, uint64_t packets, uint64_t bytes)
{
	uint64_t value;

	maker_open(m, type);
	value = htobe64(packets);
	maker_attr(m, CTA_COUNTERS_PACKETS, &value, 8);
	value = htobe64(bytes);
	maker_attr(m, CTA_COUNTERS_BYTES, &value, 8);
	maker_close(m);
}

static void test_kernel_version(void)
{
	unsigned int major;
	unsigned int minor;
	unsigned int patch;

	check(ct_kernel_version("6.18.66", &major, &minor, &patch) == 0 && major == 6 && minor == 18 && patch == 66, "6.18.66 parsed");
	check(ct_kernel_version("6.12.80-1-generic", &major, &minor, &patch) == 0 && major == 6 && minor == 12 && patch == 80,
		"a suffix after the patch level is left out");
	check(ct_kernel_version("6.18", &major, &minor, &patch) == 0 && patch == 0, "no patch level is 0");
	check(ct_kernel_version("6.18-rc3", &major, &minor, &patch) == 0 && minor == 18 && patch == 0, "a release candidate has patch 0");
	check(ct_kernel_version("7.0.1+", &major, &minor, &patch) == 0 && major == 7 && minor == 0 && patch == 1, "7.0.1+ parsed");
	check(ct_kernel_version("", &major, &minor, &patch) == -1, "empty release not parsed");
	check(ct_kernel_version("6", &major, &minor, &patch) == -1, "major only not parsed");
	check(ct_kernel_version("v6.18.66", &major, &minor, &patch) == -1, "leading text not parsed");
	check(ct_kernel_version(NULL, &major, &minor, &patch) == -1, "NULL not parsed");

	check(ct_kernel_offload_ok("6.18.66") == 1, "6.18.66 allows flow offload");
	check(ct_kernel_offload_ok("6.18.45") == 1, "6.18.45 allows flow offload");
	check(ct_kernel_offload_ok("6.18.44") == 0, "6.18.44 refuses flow offload");
	check(ct_kernel_offload_ok("6.12.80-1-generic") == 0, "6.12.80 (OpenWrt 25.12) refuses flow offload");
	check(ct_kernel_offload_ok("6.6.110") == 0, "6.6 refuses flow offload");
	check(ct_kernel_offload_ok("6.19.1") == 1, "6.19.1 allows flow offload");
	check(ct_kernel_offload_ok("7.0") == 1, "7.0 allows flow offload");
	check(ct_kernel_offload_ok("5.15.200") == 0, "5.15 refuses flow offload");
	check(ct_kernel_offload_ok("garbage") == 0, "a release that can not be parsed refuses flow offload");
}

static void test_dump_request(void)
{
	char buf[64];
	struct nlmsghdr *msg = (struct nlmsghdr *)buf;
	struct nfgenmsg *gen = NLMSG_DATA(msg);
	int len;

	len = ct_build_dump(buf, sizeof(buf), AF_INET6, 7);
	check(len == (int)NLMSG_LENGTH(sizeof(struct nfgenmsg)) && msg->nlmsg_len == (unsigned int)len, "dump request length");
	check(msg->nlmsg_type == ((NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_GET), "dump request type");
	check(msg->nlmsg_flags == (NLM_F_REQUEST | NLM_F_DUMP) && msg->nlmsg_seq == 7, "dump request flags and sequence");
	check(gen->nfgen_family == AF_INET6 && gen->version == NFNETLINK_V0 && gen->res_id == 0, "dump request nfgenmsg");
	check(ct_build_dump(buf, sizeof(buf), AF_UNSPEC, 1) == -1, "dump request needs IPv4 or IPv6");
	check(ct_build_dump(buf, 8, AF_INET, 1) == -1, "dump request too big for the buffer");
}

static void test_parse_and_delete(void)
{
	struct msg_maker m;
	struct ct_entry entry;
	struct nlmsghdr *msg;
	unsigned char addr[16];
	unsigned char other[16];
	char req[256];
	struct nlmsghdr *del = (struct nlmsghdr *)req;
	struct nlattr *attr;
	uint32_t status = htonl(IPS_CONFIRMED | IPS_ASSURED | IPS_OFFLOAD);
	uint16_t zone = htons(3);
	uint32_t ct_id = htonl(0x12345678);
	int len;

	// An IPv4 flow of a client behind NAT, offloaded, in zone 3
	maker_start(&m, AF_INET);
	maker_tuple(&m, CTA_TUPLE_ORIG, AF_INET, "192.168.118.171", "141.95.207.211", 41000, 443);
	maker_tuple(&m, CTA_TUPLE_REPLY, AF_INET, "141.95.207.211", "192.168.111.245", 443, 41000);
	maker_attr(&m, CTA_STATUS, &status, 4);
	maker_counters(&m, CTA_COUNTERS_ORIG, 1394, 85172);
	maker_counters(&m, CTA_COUNTERS_REPLY, 3434, 5379830);
	maker_attr(&m, CTA_ZONE, &zone, 2);
	maker_attr(&m, CTA_ID, &ct_id, 4);
	msg = maker_end(&m);

	check(ct_parse(msg, &entry) == 0, "IPv4 entry parsed");
	check(entry.id == 0x12345678 && entry.destroyed == 0, "entry id, and not a destroy event");
	check(entry.family == AF_INET && entry.l4proto == IPPROTO_TCP, "IPv4 entry family and protocol");
	inet_pton(AF_INET, "192.168.118.171", addr);
	check(memcmp(entry.orig_src, addr, 4) == 0, "IPv4 original source");
	inet_pton(AF_INET, "192.168.111.245", other);
	check(memcmp(entry.reply_dst, other, 4) == 0, "IPv4 reply destination (the router, after NAT)");
	check(entry.orig_packets == 1394 && entry.orig_bytes == 85172, "original direction counters (upload)");
	check(entry.reply_packets == 3434 && entry.reply_bytes == 5379830, "reply direction counters (download)");
	check(entry.offload == 1 && (entry.status & IPS_ASSURED), "status and offload flag");
	check(entry.has_zone == 1 && entry.zone == 3, "zone");
	check(ct_entry_has_addr(&entry, addr) == 1, "entry matches the client address");
	inet_pton(AF_INET, "141.95.207.211", other);
	check(ct_entry_has_addr(&entry, other) == 1, "entry matches its original destination");
	inet_pton(AF_INET, "192.168.118.172", other);
	check(ct_entry_has_addr(&entry, other) == 0, "entry does not match another client");

	len = ct_build_delete(req, sizeof(req), &entry, 9);
	check(len > 0 && del->nlmsg_len == (unsigned int)len, "delete request built");
	check(del->nlmsg_type == ((NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_DELETE), "delete request type");
	check(del->nlmsg_flags == (NLM_F_REQUEST | NLM_F_ACK) && del->nlmsg_seq == 9, "delete request flags and sequence");
	check(((struct nfgenmsg *)NLMSG_DATA(del))->nfgen_family == AF_INET, "delete request family");
	attr = (struct nlattr *)(((char *)NLMSG_DATA(del)) + NLMSG_ALIGN(sizeof(struct nfgenmsg)));
	check((attr->nla_type & NLA_TYPE_MASK) == CTA_TUPLE_ORIG && attr->nla_len == entry.tuple_len
		&& memcmp(attr, entry.tuple, entry.tuple_len) == 0, "delete request carries the original tuple as dumped");
	attr = (struct nlattr *)(((char *)attr) + NLA_ALIGN(attr->nla_len));
	check(attr->nla_type == CTA_ZONE && attr->nla_len == NLA_HDRLEN + 2 && memcmp(((char *)attr) + NLA_HDRLEN, &zone, 2) == 0,
		"delete request carries the zone");
	check((char *)attr + NLA_ALIGN(attr->nla_len) == req + len, "delete request has nothing else");
	check(ct_build_delete(req, 24, &entry, 9) == -1, "delete request too big for the buffer");

	// An IPv6 flow with no counters (accounting off) and no zone
	maker_start(&m, AF_INET6);
	maker_tuple(&m, CTA_TUPLE_ORIG, AF_INET6, "fd75:5746:d613::e49", "2a01:4f8:0:a232::2", 42000, 443);
	maker_tuple(&m, CTA_TUPLE_REPLY, AF_INET6, "2a01:4f8:0:a232::2", "2a0d:3344:1d9:3c0c:9483:c4ff:fe14:58bc", 443, 42000);
	msg = maker_end(&m);

	check(ct_parse(msg, &entry) == 0, "IPv6 entry parsed");
	inet_pton(AF_INET6, "fd75:5746:d613::e49", addr);
	check(entry.family == AF_INET6 && memcmp(entry.orig_src, addr, 16) == 0, "IPv6 original source");
	check(entry.orig_bytes == 0 && entry.reply_bytes == 0 && entry.offload == 0 && entry.has_zone == 0, "IPv6 entry with no counters, zone or offload");
	check(ct_entry_has_addr(&entry, addr) == 1, "IPv6 entry matches the client address");
	len = ct_build_delete(req, sizeof(req), &entry, 10);
	attr = (struct nlattr *)(((char *)NLMSG_DATA(del)) + NLMSG_ALIGN(sizeof(struct nfgenmsg)));
	check(len > 0 && (char *)attr + NLA_ALIGN(attr->nla_len) == req + len, "IPv6 delete request has the tuple only");
	check(((struct nfgenmsg *)NLMSG_DATA(del))->nfgen_family == AF_INET6, "IPv6 delete request family");

	check(entry.id == 0, "no id given");

	// A destroy event carries the last counters
	msg->nlmsg_type = (NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_DELETE;
	check(ct_parse(msg, &entry) == 0 && entry.destroyed == 1, "destroy event parsed");

	// Not a conntrack entry
	msg->nlmsg_type = (NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_GET;
	check(ct_parse(msg, &entry) == -1, "other message types are not entries");
	entry.tuple_len = 0;
	check(ct_build_delete(req, sizeof(req), &entry, 1) == -1, "no delete request without a tuple");
}

static void test_bad_addresses(void)
{
	const char *none[] = { "", NULL, "fe80::1%br-lan" };

	check(ct_delete_addr("not an address") == -1, "delete refuses text that is not an address");
	check(ct_delete_addr(NULL) == -1, "delete refuses NULL");
	check(ct_delete_addrs(none, 3) == -1, "delete with no valid address is refused");
}

int main(void)
{
	test_kernel_version();
	test_dump_request();
	test_parse_and_delete();
	test_bad_addresses();

	return finish("ct");
}
