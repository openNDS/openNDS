/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file ct.h
    @brief Kernel connection tracking through raw ctnetlink (NETLINK_NETFILTER,
    NFNL_SUBSYS_CTNETLINK): dump the conntrack table, delete entries, and the
    kernel version check for software flow offload. No conntrack-tools and no
    libnetfilter_conntrack.
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _NDS_CT_H_
#define _NDS_CT_H_

#include <stddef.h>
#include <linux/netlink.h>

/** @brief The oldest kernel whose software flowtable sends packets with dev_queue_xmit(),
 * so offloaded packets still pass the netdev egress hook (kernel commit b5964aac51e0)
 */
#define CT_OFFLOAD_KERNEL_MAJOR 6
#define CT_OFFLOAD_KERNEL_MINOR 18
#define CT_OFFLOAD_KERNEL_PATCH 45

/** @brief The most addresses of each family ct_delete_addrs looks for */
#define CT_DELETE_ADDRS_MAX 16

/** @brief The longest CTA_TUPLE_ORIG attribute kept to delete an entry */
#define CT_TUPLE_MAX 128

/** @brief One conntrack entry, as a dump gives it */
struct ct_entry {
	int family;			/**< AF_INET or AF_INET6 */
	int l4proto;			/**< IPPROTO_TCP, IPPROTO_UDP and so on, or 0 if not given */
	unsigned char orig_src[16];	/**< original direction source address (4 or 16 bytes used) */
	unsigned char orig_dst[16];	/**< original direction destination address */
	unsigned char reply_src[16];	/**< reply direction source address */
	unsigned char reply_dst[16];	/**< reply direction destination address (after NAT, the router) */
	unsigned long long orig_packets;	/**< packets in the original direction, if accounting is on */
	unsigned long long orig_bytes;		/**< bytes in the original direction (layer 3) */
	unsigned long long reply_packets;	/**< packets in the reply direction */
	unsigned long long reply_bytes;		/**< bytes in the reply direction */
	unsigned int status;		/**< IPS_* status bits */
	int offload;			/**< 1 if the entry is offloaded to a flowtable (IPS_OFFLOAD) */
	int has_zone;			/**< 1 if the entry has a conntrack zone */
	unsigned short zone;		/**< the zone, if has_zone */
	unsigned int id;		/**< the kernel's id of the entry (CTA_ID), 0 if not given */
	int destroyed;			/**< 1 for a destroy event (IPCTNL_MSG_CT_DELETE), with the last counters */
	unsigned char tuple[CT_TUPLE_MAX];	/**< the CTA_TUPLE_ORIG attribute as the kernel sent it */
	size_t tuple_len;		/**< its length, 0 if it was missing or too long */
};

/** @brief Called for each entry of a dump. Return 0 to go on, anything else to stop. */
typedef int (*ct_entry_cb)(const struct ct_entry *entry, void *ctx);

/** @brief Build a dump request of the conntrack table of one family (AF_INET or AF_INET6)
 * in buf. Returns the message length, or -1 if buf is too small or the family is not valid.
 */
int ct_build_dump(void *buf, size_t size, int family, unsigned int seq);

/** @brief Build a request to delete this entry (by its original tuple and zone) in buf.
 * Returns the message length, or -1 if buf is too small or the entry has no tuple.
 */
int ct_build_delete(void *buf, size_t size, const struct ct_entry *entry, unsigned int seq);

/** @brief Parse one IPCTNL_MSG_CT_NEW message of a dump, or an IPCTNL_MSG_CT_DELETE
 * destroy event (entry->destroyed is then 1). Returns 0, or -1 if it is not a conntrack entry.
 */
int ct_parse(const struct nlmsghdr *msg, struct ct_entry *entry);

/** @brief Return 1 if the entry's original source or destination is the address
 * (4 or 16 bytes, by the entry's family), 0 if not
 */
int ct_entry_has_addr(const struct ct_entry *entry, const unsigned char *addr);

/** @brief Dump the conntrack table of one family, calling cb for each entry.
 * Returns 0, or -1 with errno set if ctnetlink can not be used.
 */
int ct_dump(int family, ct_entry_cb cb, void *ctx);

/** @brief Delete every conntrack entry whose original source or destination is one of
 * the addresses (IPv4 or IPv6 text; empty strings and NULL are left out). Each family is
 * dumped once. Deleting the entry of an offloaded flow takes it out of the flowtable too.
 * Returns the number of entries deleted, or -1 with errno set if ctnetlink can not be
 * used (EINVAL if no address is valid).
 */
int ct_delete_addrs(const char *const *ips, int count);

/** @brief Delete every conntrack entry whose original source or destination is ip
 * (IPv4 or IPv6 text). Deleting the entry of an offloaded flow takes it out of the
 * flowtable too. Returns the number of entries deleted, or -1 with errno set if
 * ctnetlink can not be used (EINVAL for an address that is not valid).
 */
int ct_delete_addr(const char *ip);

/** @brief Open a socket for the kernel's conntrack destroy events, which carry the last
 * counters of each entry that ends. It does not block. Returns the descriptor, or -1 with errno set.
 */
int ct_events_open(void);

/** @brief Read the destroy events waiting on fd, calling cb for each.
 * *lost is set to 1 if the kernel dropped events because the socket buffer was full.
 * Returns the number of events, or -1 with errno set if the socket failed.
 */
int ct_events_read(int fd, ct_entry_cb cb, void *ctx, int *lost);

/** @brief Parse the start of a kernel release (uname -r), for example "6.18.66" or
 * "6.12.80-1-generic". A missing patch level is 0.
 * Returns 0, or -1 if it does not start with major.minor.
 */
int ct_kernel_version(const char *release, unsigned int *major, unsigned int *minor, unsigned int *patch);

/** @brief Return 1 if this kernel release is new enough for software flow offload
 * (CT_OFFLOAD_KERNEL_MAJOR.MINOR.PATCH or later), 0 if it is older or can not be parsed
 */
int ct_kernel_offload_ok(const char *release);

#endif /* _NDS_CT_H_ */
