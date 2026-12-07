/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ct.c
    @brief Kernel connection tracking through raw ctnetlink: dump the conntrack
    table and delete entries, and the kernel version check for software flow offload.
    A dump gives each entry's addresses, counters and status, so a later reader
    (for example per client accounting) can use ct_dump as it is.
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <endian.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <linux/netlink.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nfnetlink_conntrack.h>
#include <linux/netfilter/nf_conntrack_common.h>

#include "lib/ct.h"

/* Large enough for one batch of a conntrack dump */
#define CT_BUF_SIZE 65536

#ifndef SOL_NETLINK
#define SOL_NETLINK 270
#endif

/* The receive buffer asked for the destroy events socket */
#define CT_EVENTS_RCVBUF (1024 * 1024)

/* How long to wait for the kernel's reply */
#define CT_TIMEOUT_S 2

/* The highest attribute type looked at in any one nest */
#define CT_ATTR_MAX 32

/* The first attribute after the netlink header and the nfgenmsg */
#define CT_ATTRS(msg) ((struct nlattr *)(((char *)NLMSG_DATA(msg)) + NLMSG_ALIGN(sizeof(struct nfgenmsg))))

/* Fill table[type] with the attributes in data (len bytes), types above CT_ATTR_MAX left out */
static void attr_table(const void *data, size_t len, const struct nlattr *table[CT_ATTR_MAX + 1])
{
	const struct nlattr *attr = data;
	int type;

	memset(table, 0, sizeof(table[0]) * (CT_ATTR_MAX + 1));

	while (len >= NLA_HDRLEN && attr->nla_len >= NLA_HDRLEN && attr->nla_len <= len) {
		type = attr->nla_type & NLA_TYPE_MASK;

		if (type <= CT_ATTR_MAX) {
			table[type] = attr;
		}

		if ((size_t)NLA_ALIGN(attr->nla_len) >= len) {
			break;
		}

		len -= NLA_ALIGN(attr->nla_len);
		attr = (const struct nlattr *)(((const char *)attr) + NLA_ALIGN(attr->nla_len));
	}
}

static const void *attr_data(const struct nlattr *attr)
{
	return ((const char *)attr) + NLA_HDRLEN;
}

static size_t attr_len(const struct nlattr *attr)
{
	return attr->nla_len - NLA_HDRLEN;
}

/* Copy an address attribute of size bytes into out, if it is there and that size */
static void attr_addr(const struct nlattr *attr, size_t size, unsigned char *out)
{
	if (attr != NULL && attr_len(attr) == size) {
		memcpy(out, attr_data(attr), size);
	}
}

static unsigned long long attr_be64(const struct nlattr *attr)
{
	uint64_t value;

	if (attr == NULL || attr_len(attr) != sizeof(value)) {
		return 0;
	}

	memcpy(&value, attr_data(attr), sizeof(value));
	return be64toh(value);
}

static unsigned int attr_be32(const struct nlattr *attr)
{
	uint32_t value;

	if (attr == NULL || attr_len(attr) != sizeof(value)) {
		return 0;
	}

	memcpy(&value, attr_data(attr), sizeof(value));
	return ntohl(value);
}

/* One tuple (CTA_TUPLE_ORIG or CTA_TUPLE_REPLY): its source and destination, and the protocol */
static void parse_tuple(const struct nlattr *tuple, int family, unsigned char *src, unsigned char *dst, int *l4proto)
{
	const struct nlattr *t[CT_ATTR_MAX + 1];
	const struct nlattr *ip[CT_ATTR_MAX + 1];
	const struct nlattr *proto[CT_ATTR_MAX + 1];

	attr_table(attr_data(tuple), attr_len(tuple), t);

	if (t[CTA_TUPLE_IP] != NULL) {
		attr_table(attr_data(t[CTA_TUPLE_IP]), attr_len(t[CTA_TUPLE_IP]), ip);

		if (family == AF_INET) {
			attr_addr(ip[CTA_IP_V4_SRC], 4, src);
			attr_addr(ip[CTA_IP_V4_DST], 4, dst);
		} else {
			attr_addr(ip[CTA_IP_V6_SRC], 16, src);
			attr_addr(ip[CTA_IP_V6_DST], 16, dst);
		}
	}

	if (l4proto != NULL && t[CTA_TUPLE_PROTO] != NULL) {
		attr_table(attr_data(t[CTA_TUPLE_PROTO]), attr_len(t[CTA_TUPLE_PROTO]), proto);

		if (proto[CTA_PROTO_NUM] != NULL && attr_len(proto[CTA_PROTO_NUM]) >= 1) {
			*l4proto = *(const unsigned char *)attr_data(proto[CTA_PROTO_NUM]);
		}
	}
}

/* The packets and bytes of one direction (CTA_COUNTERS_ORIG or CTA_COUNTERS_REPLY) */
static void parse_counters(const struct nlattr *counters, unsigned long long *packets, unsigned long long *bytes)
{
	const struct nlattr *c[CT_ATTR_MAX + 1];

	attr_table(attr_data(counters), attr_len(counters), c);
	*packets = attr_be64(c[CTA_COUNTERS_PACKETS]);
	*bytes = attr_be64(c[CTA_COUNTERS_BYTES]);
}

/* Start a ctnetlink request in buf: the netlink header and the nfgenmsg */
static struct nlmsghdr *start_request(void *buf, size_t size, int type, int flags, int family, unsigned int seq)
{
	struct nlmsghdr *msg = buf;
	struct nfgenmsg *gen;
	size_t len = NLMSG_LENGTH(sizeof(struct nfgenmsg));

	if (size < len) {
		return NULL;
	}

	memset(buf, 0, len);
	msg->nlmsg_len = len;
	msg->nlmsg_type = (NFNL_SUBSYS_CTNETLINK << 8) | type;
	msg->nlmsg_flags = flags;
	msg->nlmsg_seq = seq;

	gen = NLMSG_DATA(msg);
	gen->nfgen_family = family;
	gen->version = NFNETLINK_V0;
	gen->res_id = 0;

	return msg;
}

/* Add an attribute with data_len bytes of data to a request built in size bytes */
static int add_attr(struct nlmsghdr *msg, size_t size, int type, const void *data, size_t data_len)
{
	struct nlattr *attr;
	size_t len = NLA_HDRLEN + data_len;

	if (NLMSG_ALIGN(msg->nlmsg_len) + NLA_ALIGN(len) > size) {
		return -1;
	}

	attr = (struct nlattr *)(((char *)msg) + NLMSG_ALIGN(msg->nlmsg_len));
	attr->nla_type = type;
	attr->nla_len = len;
	memcpy(((char *)attr) + NLA_HDRLEN, data, data_len);
	msg->nlmsg_len = NLMSG_ALIGN(msg->nlmsg_len) + NLA_ALIGN(len);
	return 0;
}

int ct_build_dump(void *buf, size_t size, int family, unsigned int seq)
{
	struct nlmsghdr *msg;

	if (family != AF_INET && family != AF_INET6) {
		return -1;
	}

	msg = start_request(buf, size, IPCTNL_MSG_CT_GET, NLM_F_REQUEST | NLM_F_DUMP, family, seq);

	if (msg == NULL) {
		return -1;
	}

	return msg->nlmsg_len;
}

int ct_build_delete(void *buf, size_t size, const struct ct_entry *entry, unsigned int seq)
{
	struct nlmsghdr *msg;
	const struct nlattr *tuple;
	uint16_t zone;

	if (entry->tuple_len < NLA_HDRLEN || entry->tuple_len > CT_TUPLE_MAX) {
		return -1;
	}

	msg = start_request(buf, size, IPCTNL_MSG_CT_DELETE, NLM_F_REQUEST | NLM_F_ACK, entry->family, seq);

	if (msg == NULL) {
		return -1;
	}

	// The original tuple goes back as the kernel sent it, with its nested IP and protocol parts
	tuple = (const struct nlattr *)entry->tuple;

	if (add_attr(msg, size, tuple->nla_type, attr_data(tuple), attr_len(tuple)) != 0) {
		return -1;
	}

	if (entry->has_zone) {
		zone = htons(entry->zone);

		if (add_attr(msg, size, CTA_ZONE, &zone, sizeof(zone)) != 0) {
			return -1;
		}
	}

	return msg->nlmsg_len;
}

int ct_parse(const struct nlmsghdr *msg, struct ct_entry *entry)
{
	const struct nlattr *a[CT_ATTR_MAX + 1];
	const struct nfgenmsg *gen;
	size_t header = NLMSG_LENGTH(sizeof(struct nfgenmsg));
	uint16_t zone;

	memset(entry, 0, sizeof(*entry));

	if (msg->nlmsg_len < header) {
		return -1;
	}

	if (msg->nlmsg_type == ((NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_DELETE)) {
		entry->destroyed = 1;
	} else if (msg->nlmsg_type != ((NFNL_SUBSYS_CTNETLINK << 8) | IPCTNL_MSG_CT_NEW)) {
		return -1;
	}

	gen = NLMSG_DATA(msg);

	if (gen->nfgen_family != AF_INET && gen->nfgen_family != AF_INET6) {
		return -1;
	}

	entry->family = gen->nfgen_family;
	attr_table(CT_ATTRS(msg), msg->nlmsg_len - NLMSG_ALIGN(header), a);

	if (a[CTA_TUPLE_ORIG] == NULL) {
		return -1;
	}

	parse_tuple(a[CTA_TUPLE_ORIG], entry->family, entry->orig_src, entry->orig_dst, &entry->l4proto);

	if (a[CTA_TUPLE_ORIG]->nla_len <= CT_TUPLE_MAX) {
		memcpy(entry->tuple, a[CTA_TUPLE_ORIG], a[CTA_TUPLE_ORIG]->nla_len);
		entry->tuple_len = a[CTA_TUPLE_ORIG]->nla_len;
	}

	if (a[CTA_TUPLE_REPLY] != NULL) {
		parse_tuple(a[CTA_TUPLE_REPLY], entry->family, entry->reply_src, entry->reply_dst, NULL);
	}

	if (a[CTA_COUNTERS_ORIG] != NULL) {
		parse_counters(a[CTA_COUNTERS_ORIG], &entry->orig_packets, &entry->orig_bytes);
	}

	if (a[CTA_COUNTERS_REPLY] != NULL) {
		parse_counters(a[CTA_COUNTERS_REPLY], &entry->reply_packets, &entry->reply_bytes);
	}

	entry->status = attr_be32(a[CTA_STATUS]);
	entry->id = attr_be32(a[CTA_ID]);

	if (entry->status & IPS_OFFLOAD) {
		entry->offload = 1;
	}

	if (a[CTA_ZONE] != NULL && attr_len(a[CTA_ZONE]) == sizeof(zone)) {
		memcpy(&zone, attr_data(a[CTA_ZONE]), sizeof(zone));
		entry->zone = ntohs(zone);
		entry->has_zone = 1;
	}

	return 0;
}

int ct_entry_has_addr(const struct ct_entry *entry, const unsigned char *addr)
{
	size_t size = 4;

	if (entry->family == AF_INET6) {
		size = 16;
	}

	if (memcmp(entry->orig_src, addr, size) == 0) {
		return 1;
	}

	if (memcmp(entry->orig_dst, addr, size) == 0) {
		return 1;
	}

	return 0;
}

/* Open a ctnetlink socket with a receive timeout. Returns the descriptor, or -1. */
static int ct_socket(void)
{
	struct timeval tv;
	int fd;

	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_NETFILTER);

	if (fd < 0) {
		return -1;
	}

	tv.tv_sec = CT_TIMEOUT_S;
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	return fd;
}

static int ct_send(int fd, const void *req, size_t len)
{
	struct sockaddr_nl kernel;

	memset(&kernel, 0, sizeof(kernel));
	kernel.nl_family = AF_NETLINK;

	if (sendto(fd, req, len, 0, (struct sockaddr *)&kernel, sizeof(kernel)) < 0) {
		return -1;
	}

	return 0;
}

int ct_dump(int family, ct_entry_cb cb, void *ctx)
{
	char req[64];
	struct ct_entry entry;
	struct nlmsghdr *msg;
	struct nlmsgerr *err;
	char *buf;
	ssize_t len;
	int fd;
	int done = 0;
	int rc = -1;
	int saved;
	int req_len;
	unsigned int seq = 1;

	req_len = ct_build_dump(req, sizeof(req), family, seq);

	if (req_len < 0) {
		errno = EINVAL;
		return -1;
	}

	fd = ct_socket();

	if (fd < 0) {
		return -1;
	}

	if (ct_send(fd, req, req_len) != 0) {
		saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}

	buf = malloc(CT_BUF_SIZE);

	if (buf == NULL) {
		close(fd);
		errno = ENOMEM;
		return -1;
	}

	errno = EIO;

	while (!done) {
		len = recv(fd, buf, CT_BUF_SIZE, 0);

		if (len < 0 && errno == EINTR) {
			continue;
		}

		if (len <= 0) {
			break;
		}

		for (msg = (struct nlmsghdr *)buf; NLMSG_OK(msg, (unsigned int)len); msg = NLMSG_NEXT(msg, len)) {
			if (msg->nlmsg_seq != seq) {
				continue;
			}

			if (msg->nlmsg_type == NLMSG_DONE) {
				done = 1;
				rc = 0;
				break;
			}

			if (msg->nlmsg_type == NLMSG_ERROR) {
				err = (struct nlmsgerr *)NLMSG_DATA(msg);
				done = 1;

				if (err->error == 0) {
					rc = 0;
				} else {
					errno = -err->error;
				}

				break;
			}

			if (ct_parse(msg, &entry) != 0) {
				continue;
			}

			if (cb(&entry, ctx) != 0) {
				done = 1;
				rc = 0;
				break;
			}
		}
	}

	saved = errno;
	free(buf);
	close(fd);

	if (rc != 0) {
		errno = saved;
	}

	return rc;
}

int ct_events_open(void)
{
	struct sockaddr_nl local;
	int group = NFNLGRP_CONNTRACK_DESTROY;
	int size = CT_EVENTS_RCVBUF;
	int fd;
	int saved;

	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_NETFILTER);

	if (fd < 0) {
		return -1;
	}

	memset(&local, 0, sizeof(local));
	local.nl_family = AF_NETLINK;

	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
		saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}

	if (setsockopt(fd, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &group, sizeof(group)) != 0) {
		saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}

	// A larger buffer, as events wait for a whole check interval (root may go over rmem_max)
	if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &size, sizeof(size)) != 0) {
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
	}

	return fd;
}

int ct_events_read(int fd, ct_entry_cb cb, void *ctx, int *lost)
{
	struct ct_entry entry;
	struct nlmsghdr *msg;
	char *buf;
	ssize_t len;
	int count = 0;
	int saved;

	*lost = 0;
	buf = malloc(CT_BUF_SIZE);

	if (buf == NULL) {
		errno = ENOMEM;
		return -1;
	}

	while (1) {
		len = recv(fd, buf, CT_BUF_SIZE, 0);

		if (len < 0 && errno == EINTR) {
			continue;
		}

		if (len < 0 && errno == ENOBUFS) {
			// Some were dropped; the socket goes on with the ones after
			*lost = 1;
			continue;
		}

		if (len < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			break;
		}

		if (len <= 0) {
			saved = errno;
			free(buf);
			errno = saved;
			return -1;
		}

		for (msg = (struct nlmsghdr *)buf; NLMSG_OK(msg, (unsigned int)len); msg = NLMSG_NEXT(msg, len)) {
			if (ct_parse(msg, &entry) != 0 || !entry.destroyed) {
				continue;
			}

			count++;
			cb(&entry, ctx);
		}
	}

	free(buf);
	return count;
}

/* The entries found by a dump whose original source or destination is one of
 * the addresses, to delete once the dump is over
 */
struct ct_matches {
	unsigned char addrs[CT_DELETE_ADDRS_MAX][16];
	int addr_count;
	struct ct_entry *entries;
	size_t count;
	size_t room;
};

static int collect_match(const struct ct_entry *entry, void *ctx)
{
	struct ct_matches *matches = ctx;
	struct ct_entry *grown;
	size_t room;
	int found = 0;
	int i;

	if (entry->tuple_len == 0) {
		return 0;
	}

	for (i = 0; i < matches->addr_count; i++) {
		if (ct_entry_has_addr(entry, matches->addrs[i])) {
			found = 1;
			break;
		}
	}

	if (!found) {
		return 0;
	}

	if (matches->count == matches->room) {
		room = matches->room * 2;

		if (room == 0) {
			room = 16;
		}

		grown = realloc(matches->entries, room * sizeof(*grown));

		if (grown == NULL) {
			// Delete what has been found so far
			return 1;
		}

		matches->entries = grown;
		matches->room = room;
	}

	matches->entries[matches->count] = *entry;
	matches->count++;
	return 0;
}

/* Send one delete request and wait for its acknowledgement. Returns 0, or the error (positive). */
static int delete_one(int fd, const struct ct_entry *entry, unsigned int seq)
{
	char req[CT_TUPLE_MAX + 64];
	char reply[1024];
	struct nlmsghdr *msg;
	struct nlmsgerr *err;
	ssize_t len;
	int req_len;

	req_len = ct_build_delete(req, sizeof(req), entry, seq);

	if (req_len < 0) {
		return EINVAL;
	}

	if (ct_send(fd, req, req_len) != 0) {
		return errno;
	}

	for (;;) {
		len = recv(fd, reply, sizeof(reply), 0);

		if (len < 0 && errno == EINTR) {
			continue;
		}

		if (len <= 0) {
			return EIO;
		}

		for (msg = (struct nlmsghdr *)reply; NLMSG_OK(msg, (unsigned int)len); msg = NLMSG_NEXT(msg, len)) {
			if (msg->nlmsg_seq != seq || msg->nlmsg_type != NLMSG_ERROR) {
				continue;
			}

			err = (struct nlmsgerr *)NLMSG_DATA(msg);
			return -err->error;
		}
	}
}

/* Dump one family once and delete the entries of its addresses in matches.
 * Returns the number deleted, or -1 with errno set.
 */
static int delete_family(int family, struct ct_matches *matches)
{
	int fd;
	int deleted = 0;
	int err;
	size_t i;

	matches->entries = NULL;
	matches->count = 0;
	matches->room = 0;

	if (ct_dump(family, collect_match, matches) != 0) {
		err = errno;
		free(matches->entries);
		errno = err;
		return -1;
	}

	if (matches->count == 0) {
		free(matches->entries);
		return 0;
	}

	fd = ct_socket();

	if (fd < 0) {
		err = errno;
		free(matches->entries);
		errno = err;
		return -1;
	}

	for (i = 0; i < matches->count; i++) {
		// An entry that ended since the dump is not there any more (ENOENT): nothing to do
		if (delete_one(fd, &matches->entries[i], (unsigned int)i + 2) == 0) {
			deleted++;
		}
	}

	close(fd);
	free(matches->entries);
	return deleted;
}

int ct_delete_addrs(const char *const *ips, int count)
{
	struct ct_matches v4;
	struct ct_matches v6;
	int deleted = 0;
	int rc;
	int failed = 0;
	int err = 0;
	int i;

	memset(&v4, 0, sizeof(v4));
	memset(&v6, 0, sizeof(v6));

	for (i = 0; i < count; i++) {
		if (ips[i] == NULL || ips[i][0] == '\0') {
			continue;
		}

		if (v4.addr_count < CT_DELETE_ADDRS_MAX && inet_pton(AF_INET, ips[i], v4.addrs[v4.addr_count]) == 1) {
			v4.addr_count++;
		} else if (v6.addr_count < CT_DELETE_ADDRS_MAX && inet_pton(AF_INET6, ips[i], v6.addrs[v6.addr_count]) == 1) {
			v6.addr_count++;
		}
	}

	if (v4.addr_count == 0 && v6.addr_count == 0) {
		errno = EINVAL;
		return -1;
	}

	if (v4.addr_count > 0) {
		rc = delete_family(AF_INET, &v4);

		if (rc < 0) {
			failed = 1;
			err = errno;
		} else {
			deleted += rc;
		}
	}

	if (v6.addr_count > 0) {
		rc = delete_family(AF_INET6, &v6);

		if (rc < 0) {
			failed = 1;
			err = errno;
		} else {
			deleted += rc;
		}
	}

	if (failed && deleted == 0) {
		errno = err;
		return -1;
	}

	return deleted;
}

int ct_delete_addr(const char *ip)
{
	return ct_delete_addrs(&ip, 1);
}

/* Read a decimal number at *p, moving *p past it. Returns 0, or -1 if there are no digits. */
static int read_number(const char **p, unsigned int *value)
{
	unsigned long n = 0;
	int digits = 0;

	while (**p >= '0' && **p <= '9') {
		n = n * 10 + (unsigned long)(**p - '0');

		if (n > 100000) {
			return -1;
		}

		(*p)++;
		digits++;
	}

	if (digits == 0) {
		return -1;
	}

	*value = (unsigned int)n;
	return 0;
}

int ct_kernel_version(const char *release, unsigned int *major, unsigned int *minor, unsigned int *patch)
{
	const char *p = release;

	if (release == NULL) {
		return -1;
	}

	*major = 0;
	*minor = 0;
	*patch = 0;

	if (read_number(&p, major) != 0 || *p != '.') {
		return -1;
	}

	p++;

	if (read_number(&p, minor) != 0) {
		return -1;
	}

	// "6.18" has no patch level; "6.12.80-1-generic" and "6.18.66+" stop at the first non digit
	if (*p == '.') {
		p++;

		if (read_number(&p, patch) != 0) {
			*patch = 0;
		}
	}

	return 0;
}

int ct_kernel_offload_ok(const char *release)
{
	unsigned int major;
	unsigned int minor;
	unsigned int patch;

	if (ct_kernel_version(release, &major, &minor, &patch) != 0) {
		return 0;
	}

	if (major != CT_OFFLOAD_KERNEL_MAJOR) {
		return major > CT_OFFLOAD_KERNEL_MAJOR;
	}

	if (minor != CT_OFFLOAD_KERNEL_MINOR) {
		return minor > CT_OFFLOAD_KERNEL_MINOR;
	}

	return patch >= CT_OFFLOAD_KERNEL_PATCH;
}
