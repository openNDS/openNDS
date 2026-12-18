/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file net.c
    @brief Read-only network queries for IPv4 and IPv6, through rtnetlink,
    sysfs, getifaddrs and getaddrinfo instead of ip, iw and nslookup
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <dirent.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/if_addr.h>
#include <linux/neighbour.h>

#include "lib/net.h"
#include "lib/spawn.h"

/* Large enough for one batch of a netlink dump */
#define NL_BUF_SIZE 32768

/* How long to wait for the kernel's netlink reply */
#define NL_TIMEOUT_S 2

/* ping, as libopennds.sh gatewayroute ran it */
#define PING_TIMEOUT_MS 3000
#define PING_FALLBACK_NAME "one.one.one.one"

/* The attributes after a struct ndmsg (iproute2 calls this NDA_RTA) */
#define NEIGH_RTA(ndm) ((struct rtattr *)(((char *)(ndm)) + NLMSG_ALIGN(sizeof(struct ndmsg))))

/* Called for each message of a netlink reply. Returns 0 to go on. */
typedef int (*nl_callback)(struct nlmsghdr *msg, void *ctx);

static int nl_request(struct nlmsghdr *req, nl_callback cb, void *ctx);

static int copy_string(const char *src, char *out, size_t out_size)
{
	size_t len = strlen(src);

	if (len + 1 > out_size) {
		if (out_size > 0) {
			out[0] = '\0';
		}

		return -1;
	}

	memcpy(out, src, len + 1);
	return 0;
}

/* An interface name that is safe to put into a sysfs path */
static int ifname_ok(const char *ifname)
{
	if (ifname == NULL || ifname[0] == '\0') {
		return 0;
	}

	if (strlen(ifname) >= IF_NAMESIZE) {
		return 0;
	}

	if (strchr(ifname, '/') != NULL || strcmp(ifname, ".") == 0 || strcmp(ifname, "..") == 0) {
		return 0;
	}

	return 1;
}

static int sysfs_exists(const char *ifname, const char *suffix)
{
	char path[128];
	struct stat sb;
	int len;

	if (!ifname_ok(ifname)) {
		return 0;
	}

	len = snprintf(path, sizeof(path), "/sys/class/net/%s%s", ifname, suffix);

	if (len < 0 || (size_t)len >= sizeof(path)) {
		return 0;
	}

	if (stat(path, &sb) != 0) {
		return 0;
	}

	return 1;
}

/* The interface flags (IFF_UP and so on), or -1 if it does not exist */
static int iface_flags(const char *ifname)
{
	struct ifreq ifr;
	int fd;
	int rc;

	if (!ifname_ok(ifname)) {
		return -1;
	}

	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);

	if (fd < 0) {
		return -1;
	}

	memset(&ifr, 0, sizeof(ifr));
	memcpy(ifr.ifr_name, ifname, strlen(ifname));
	rc = ioctl(fd, SIOCGIFFLAGS, &ifr);
	close(fd);

	if (rc != 0) {
		return -1;
	}

	return ifr.ifr_flags;
}

int net_iface_mac(const char *ifname, char *mac, size_t mac_size)
{
	char path[128];
	char line[64];
	FILE *fp;
	size_t len;

	if (mac_size > 0) {
		mac[0] = '\0';
	}

	if (!ifname_ok(ifname)) {
		return -1;
	}

	snprintf(path, sizeof(path), "/sys/class/net/%s/address", ifname);
	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	if (fgets(line, sizeof(line), fp) == NULL) {
		fclose(fp);
		return -1;
	}

	fclose(fp);
	len = strcspn(line, "\r\n");
	line[len] = '\0';

	return copy_string(line, mac, mac_size);
}

int net_iface_is_up(const char *ifname)
{
	int flags = iface_flags(ifname);

	if (flags < 0) {
		return -1;
	}

	if (flags & IFF_UP) {
		return 1;
	}

	return 0;
}

int net_iface_is_noarp(const char *ifname)
{
	int flags = iface_flags(ifname);

	if (flags < 0) {
		return 0;
	}

	if (flags & IFF_NOARP) {
		return 1;
	}

	return 0;
}

/* qsort order for port names */
static int name_cmp(const void *a, const void *b)
{
	const char *const *x = a;
	const char *const *y = b;

	return strcmp(*x, *y);
}

#define NET_BRIDGE_PORTS_MAX 64

int net_bridge_ports_at(const char *class_dir, const char *ifname, char *out, size_t out_size)
{
	char path[256];
	char names[NET_BRIDGE_PORTS_MAX][IF_NAMESIZE];
	char *sorted[NET_BRIDGE_PORTS_MAX];
	struct dirent *ent;
	DIR *dir;
	size_t used = 0;
	int count = 0;
	int len;
	int i;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	if (class_dir == NULL || !ifname_ok(ifname)) {
		return -1;
	}

	len = snprintf(path, sizeof(path), "%s/%s/brif", class_dir, ifname);

	if (len < 0 || (size_t)len >= sizeof(path)) {
		return -1;
	}

	dir = opendir(path);

	if (dir == NULL) {
		return -1;
	}

	while ((ent = readdir(dir)) != NULL && count < NET_BRIDGE_PORTS_MAX) {
		if (ent->d_name[0] == '.') {
			continue;
		}

		if (!ifname_ok(ent->d_name)) {
			continue;
		}

		copy_string(ent->d_name, names[count], sizeof(names[count]));
		sorted[count] = names[count];
		count++;
	}

	closedir(dir);
	qsort(sorted, count, sizeof(sorted[0]), name_cmp);

	for (i = 0; i < count; i++) {
		len = snprintf(out + used, out_size - used, "%s%s", used > 0 ? " " : "", sorted[i]);

		if (len < 0 || (size_t)len >= out_size - used) {
			out[0] = '\0';
			return -1;
		}

		used += (size_t)len;
	}

	return count;
}

int net_bridge_ports(const char *ifname, char *out, size_t out_size)
{
	return net_bridge_ports_at("/sys/class/net", ifname, out, out_size);
}

int net_iface_is_wireless(const char *ifname)
{
	if (sysfs_exists(ifname, "/wireless")) {
		return 1;
	}

	if (sysfs_exists(ifname, "/phy80211")) {
		return 1;
	}

	return 0;
}

int net_iface_addrs(const char *ifname, int family, char *first, size_t first_size)
{
	struct ifaddrs *ifaddr;
	struct ifaddrs *ifa;
	struct sockaddr_in6 *sin6;
	const void *addr;
	char text[NET_ADDR_SIZE];
	int count = 0;

	if (first_size > 0) {
		first[0] = '\0';
	}

	if (getifaddrs(&ifaddr) != 0) {
		return -1;
	}

	for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
		if (ifa->ifa_addr == NULL || ifa->ifa_name == NULL) {
			continue;
		}

		if (ifa->ifa_addr->sa_family != family) {
			continue;
		}

		if (strcmp(ifa->ifa_name, ifname) != 0) {
			continue;
		}

		if (family == AF_INET6) {
			sin6 = (struct sockaddr_in6 *)ifa->ifa_addr;

			if (IN6_IS_ADDR_LINKLOCAL(&sin6->sin6_addr)) {
				continue;
			}

			addr = &sin6->sin6_addr;
		} else {
			addr = &((struct sockaddr_in *)ifa->ifa_addr)->sin_addr;
		}

		count++;

		if (count == 1 && inet_ntop(family, addr, text, sizeof(text)) != NULL) {
			copy_string(text, first, first_size);
		}
	}

	freeifaddrs(ifaddr);
	return count;
}

int net_addr_in_prefix(const char *addr, const char *prefix)
{
	unsigned char a[16];
	unsigned char p[16];
	char net[NET_ADDR_SIZE];
	const char *slash;
	char *end;
	long bits;
	long max_bits;
	int family;
	int i;
	size_t len;

	if (addr == NULL || prefix == NULL) {
		return 0;
	}

	slash = strchr(prefix, '/');

	if (slash == NULL) {
		return 0;
	}

	len = (size_t)(slash - prefix);

	if (len == 0 || len >= sizeof(net)) {
		return 0;
	}

	memcpy(net, prefix, len);
	net[len] = '\0';

	if (strchr(net, ':') != NULL) {
		family = AF_INET6;
		max_bits = 128;
	} else {
		family = AF_INET;
		max_bits = 32;
	}

	if (inet_pton(family, net, p) != 1) {
		return 0;
	}

	if (inet_pton(family, addr, a) != 1) {
		return 0;
	}

	errno = 0;
	bits = strtol(slash + 1, &end, 10);

	if (errno != 0 || *end != '\0' || slash[1] == '\0' || bits < 0 || bits > max_bits) {
		return 0;
	}

	for (i = 0; bits >= 8; i++) {

		if (a[i] != p[i]) {
			return 0;
		}

		bits -= 8;
	}

	if (bits > 0) {
		unsigned char mask = (unsigned char)(0xff << (8 - bits));

		if ((a[i] & mask) != (p[i] & mask)) {
			return 0;
		}
	}

	return 1;
}

int net_ip6_rank(const char *addr, unsigned int flags, const char *ula_prefix, int *kind)
{
	struct in6_addr a;
	int rank;
	int in_prefix = 0;

	if (kind != NULL) {
		*kind = NET_IP6_NONE;
	}

	if (addr == NULL || inet_pton(AF_INET6, addr, &a) != 1) {
		return -1;
	}

	// An address still being checked, or a duplicate, cannot be used
	if (flags & (IFA_F_TENTATIVE | IFA_F_DADFAILED)) {
		return -1;
	}

	if (ula_prefix != NULL && ula_prefix[0] != '\0' && net_addr_in_prefix(addr, ula_prefix)) {
		in_prefix = 1;
	}

	// 2000::/3 is global unicast: the router's own (no prefix route, as netifd adds them) first
	if ((a.s6_addr[0] & 0xe0) == 0x20) {

		if (flags & IFA_F_NOPREFIXROUTE) {
			rank = NET_IP6_RANK_GLOBAL;
		} else {
			rank = NET_IP6_RANK_GLOBAL + 1;
		}

		if (kind != NULL) {
			*kind = NET_IP6_GLOBAL;
		}
	} else if ((a.s6_addr[0] & 0xfe) == 0xfc) {

		// fc00::/7 is ULA. netifd adds the router's own with no prefix route, in its ULA prefix.
		if ((flags & IFA_F_NOPREFIXROUTE) && in_prefix) {
			rank = NET_IP6_RANK_ROUTER_ULA;
		} else if (flags & IFA_F_NOPREFIXROUTE) {
			rank = NET_IP6_RANK_ROUTER_ULA + 1;
		} else if (in_prefix) {
			rank = NET_IP6_RANK_OTHER_ULA;
		} else {
			rank = NET_IP6_RANK_OTHER_ULA + 1;
		}

		if (kind != NULL) {

			if (flags & IFA_F_NOPREFIXROUTE) {
				*kind = NET_IP6_ROUTER_ULA;
			} else {
				*kind = NET_IP6_OTHER_ULA;
			}
		}
	} else {
		// Link-local, loopback, multicast and the old site-local are not used
		return -1;
	}

	// A temporary (privacy) or deprecated address only when there is nothing better of its kind
	if (flags & (IFA_F_TEMPORARY | IFA_F_DEPRECATED)) {
		rank = rank + NET_IP6_RANK_WORSE;
	}

	return rank;
}

const char *net_ip6_kind_name(int kind)
{
	if (kind == NET_IP6_GLOBAL) {
		return "global";
	}

	if (kind == NET_IP6_ROUTER_ULA) {
		return "router ULA";
	}

	if (kind == NET_IP6_OTHER_ULA) {
		return "other ULA";
	}

	return "none";
}

/* What addr_pick_cb looks for and what it has found so far */
struct ip6_pick {
	int ifindex;
	const char *ula_prefix;
	const char *current;
	unsigned char current_bin[16];
	int have_current;
	int count;
	int best_rank;
	int best_kind;
	char best[NET_ADDR_SIZE];
	int current_rank;
	int current_kind;
};

static int addr_pick_cb(struct nlmsghdr *msg, void *ctx)
{
	struct ip6_pick *pick = ctx;
	struct ifaddrmsg *ifa;
	struct rtattr *rta;
	unsigned char *bin = NULL;
	unsigned int flags;
	char text[NET_ADDR_SIZE];
	int len;
	int rank;
	int kind;

	if (msg->nlmsg_type != RTM_NEWADDR) {
		return 0;
	}

	ifa = (struct ifaddrmsg *)NLMSG_DATA(msg);

	if (ifa->ifa_family != AF_INET6 || (int)ifa->ifa_index != pick->ifindex) {
		return 0;
	}

	// The 8 bit ifa_flags lack the newer flags such as IFA_F_NOPREFIXROUTE: IFA_FLAGS has them all
	flags = ifa->ifa_flags;
	len = IFA_PAYLOAD(msg);

	for (rta = IFA_RTA(ifa); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {

		if (rta->rta_type == IFA_ADDRESS && RTA_PAYLOAD(rta) == 16) {
			bin = RTA_DATA(rta);
		}

		if (rta->rta_type == IFA_FLAGS && RTA_PAYLOAD(rta) >= sizeof(unsigned int)) {
			memcpy(&flags, RTA_DATA(rta), sizeof(flags));
		}
	}

	if (bin == NULL || inet_ntop(AF_INET6, bin, text, sizeof(text)) == NULL) {
		return 0;
	}

	rank = net_ip6_rank(text, flags, pick->ula_prefix, &kind);

	if (rank < 0) {
		return 0;
	}

	pick->count++;

	if (pick->have_current && memcmp(bin, pick->current_bin, 16) == 0) {
		pick->current_rank = rank;
		pick->current_kind = kind;
	}

	if (rank < pick->best_rank) {
		pick->best_rank = rank;
		pick->best_kind = kind;
		copy_string(text, pick->best, sizeof(pick->best));
	}

	return 0;
}

int net_iface_pick_ip6(const char *ifname, const char *ula_prefix, const char *current, char *out, size_t out_size, int *kind)
{
	struct {
		struct nlmsghdr hdr;
		struct ifaddrmsg ifa;
	} req;
	struct ip6_pick pick;

	if (out_size > 0) {
		out[0] = '\0';
	}

	if (kind != NULL) {
		*kind = NET_IP6_NONE;
	}

	if (!ifname_ok(ifname)) {
		return 0;
	}

	memset(&pick, 0, sizeof(pick));
	pick.ifindex = (int)if_nametoindex(ifname);
	pick.ula_prefix = ula_prefix;
	pick.best_rank = 1000;
	pick.current_rank = -1;

	if (pick.ifindex == 0) {
		return 0;
	}

	if (current != NULL && inet_pton(AF_INET6, current, pick.current_bin) == 1) {
		pick.have_current = 1;
	}

	memset(&req, 0, sizeof(req));
	req.hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct ifaddrmsg));
	req.hdr.nlmsg_type = RTM_GETADDR;
	req.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	req.ifa.ifa_family = AF_INET6;

	if (nl_request(&req.hdr, addr_pick_cb, &pick) != 0) {
		return -1;
	}

	if (pick.count == 0) {
		return 0;
	}

	// Keep the address in use while it is as good as the best, so the choice does not flap
	if (pick.current_rank >= 0 && pick.current_rank == pick.best_rank) {
		copy_string(current, out, out_size);

		if (kind != NULL) {
			*kind = pick.current_kind;
		}

		return pick.count;
	}

	copy_string(pick.best, out, out_size);

	if (kind != NULL) {
		*kind = pick.best_kind;
	}

	return pick.count;
}

int net_iface_has_addr(const char *ifname, const char *addr)
{
	struct ifaddrs *ifaddr;
	struct ifaddrs *ifa;
	unsigned char want[16];
	int family;
	int found = 0;

	if (addr == NULL) {
		return 0;
	}

	if (strchr(addr, ':') != NULL) {
		family = AF_INET6;
	} else {
		family = AF_INET;
	}

	if (inet_pton(family, addr, want) != 1) {
		return 0;
	}

	if (getifaddrs(&ifaddr) != 0) {
		return -1;
	}

	for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {

		if (ifa->ifa_addr == NULL || ifa->ifa_name == NULL) {
			continue;
		}

		if (ifa->ifa_addr->sa_family != family) {
			continue;
		}

		if (strcmp(ifa->ifa_name, ifname) != 0) {
			continue;
		}

		if (family == AF_INET6) {

			if (memcmp(&((struct sockaddr_in6 *)ifa->ifa_addr)->sin6_addr, want, 16) == 0) {
				found = 1;
				break;
			}
		} else {

			if (memcmp(&((struct sockaddr_in *)ifa->ifa_addr)->sin_addr, want, 4) == 0) {
				found = 1;
				break;
			}
		}
	}

	freeifaddrs(ifaddr);
	return found;
}

/* Send one rtnetlink request and pass each reply message to cb.
 * Returns 0 when the reply is complete, or -1 on error.
 */
static int nl_request(struct nlmsghdr *req, nl_callback cb, void *ctx)
{
	struct sockaddr_nl kernel;
	struct timeval tv;
	struct nlmsghdr *msg;
	struct nlmsgerr *err;
	char *buf;
	ssize_t len;
	int fd;
	int done = 0;
	int rc = -1;

	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);

	if (fd < 0) {
		return -1;
	}

	tv.tv_sec = NL_TIMEOUT_S;
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

	memset(&kernel, 0, sizeof(kernel));
	kernel.nl_family = AF_NETLINK;
	req->nlmsg_seq = 1;

	if (sendto(fd, req, req->nlmsg_len, 0, (struct sockaddr *)&kernel, sizeof(kernel)) < 0) {
		close(fd);
		return -1;
	}

	buf = malloc(NL_BUF_SIZE);

	if (buf == NULL) {
		close(fd);
		return -1;
	}

	while (!done) {
		len = recv(fd, buf, NL_BUF_SIZE, 0);

		if (len < 0 && errno == EINTR) {
			continue;
		}

		if (len <= 0) {
			break;
		}

		for (msg = (struct nlmsghdr *)buf; NLMSG_OK(msg, (unsigned int)len); msg = NLMSG_NEXT(msg, len)) {
			if (msg->nlmsg_seq != req->nlmsg_seq) {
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
				}

				break;
			}

			if (cb(msg, ctx) != 0) {
				done = 1;
				rc = 0;
				break;
			}

			// A reply that is not a dump is one message
			if (!(msg->nlmsg_flags & NLM_F_MULTI)) {
				done = 1;
				rc = 0;
				break;
			}
		}
	}

	free(buf);
	close(fd);
	return rc;
}

/* Add an attribute to a request built in a buffer of buf_size bytes */
static int nl_add_attr(struct nlmsghdr *req, size_t buf_size, int type, const void *data, size_t data_len)
{
	struct rtattr *rta;
	size_t len = RTA_LENGTH(data_len);

	if (NLMSG_ALIGN(req->nlmsg_len) + RTA_ALIGN(len) > buf_size) {
		return -1;
	}

	rta = (struct rtattr *)(((char *)req) + NLMSG_ALIGN(req->nlmsg_len));
	rta->rta_type = type;
	rta->rta_len = len;
	memcpy(RTA_DATA(rta), data, data_len);
	req->nlmsg_len = NLMSG_ALIGN(req->nlmsg_len) + RTA_ALIGN(len);
	return 0;
}

/* Parse text as an IPv4 or IPv6 address. Returns the family, or 0 if it is neither. */
static int parse_addr(const char *text, unsigned char *addr)
{
	if (text == NULL) {
		return 0;
	}

	if (inet_pton(AF_INET, text, addr) == 1) {
		return AF_INET;
	}

	if (inet_pton(AF_INET6, text, addr) == 1) {
		return AF_INET6;
	}

	return 0;
}

static int addr_len(int family)
{
	if (family == AF_INET6) {
		return 16;
	}

	return 4;
}

/* Reduce a kernel NUD state to the NET_NEIGH values */
static int neigh_class(int state)
{
	if (state & (NUD_REACHABLE | NUD_STALE | NUD_DELAY | NUD_NOARP | NUD_PERMANENT)) {
		return NET_NEIGH_UP;
	}

	if (state & (NUD_INCOMPLETE | NUD_PROBE | NUD_FAILED)) {
		return NET_NEIGH_DOWN;
	}

	return NET_NEIGH_UNKNOWN;
}

/* What a neighbour dump looks for, and what it found */
struct neigh_search {
	int family;
	unsigned char addr[16];		// match this address, if have_addr
	int have_addr;
	char mac[NET_MAC_SIZE];		// or match this MAC, if not have_addr
	int ifindex;			// and this interface, if not 0
	int global_only;		// IPv6 by MAC: skip link-local addresses, and prefer an entry that answers
	int result;
	char found_ip[NET_ADDR_SIZE];
	char found_mac[NET_MAC_SIZE];
};

static int neigh_cb(struct nlmsghdr *msg, void *ctx)
{
	struct neigh_search *search = ctx;
	struct ndmsg *ndm;
	struct rtattr *rta;
	int len;
	unsigned char *dst = NULL;
	int dst_len = 0;
	unsigned char *lladdr = NULL;
	int lladdr_len = 0;
	char mac[NET_MAC_SIZE] = "";
	int state;

	if (msg->nlmsg_type != RTM_NEWNEIGH) {
		return 0;
	}

	ndm = NLMSG_DATA(msg);

	if (ndm->ndm_family != search->family) {
		return 0;
	}

	if (search->ifindex != 0 && ndm->ndm_ifindex != search->ifindex) {
		return 0;
	}

	len = msg->nlmsg_len - NLMSG_LENGTH(sizeof(*ndm));

	for (rta = NEIGH_RTA(ndm); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {
		if (rta->rta_type == NDA_DST) {
			dst = RTA_DATA(rta);
			dst_len = RTA_PAYLOAD(rta);
		}

		if (rta->rta_type == NDA_LLADDR) {
			lladdr = RTA_DATA(rta);
			lladdr_len = RTA_PAYLOAD(rta);
		}
	}

	if (dst == NULL || dst_len != addr_len(search->family)) {
		return 0;
	}

	if (lladdr != NULL && lladdr_len == 6) {
		snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
			lladdr[0], lladdr[1], lladdr[2], lladdr[3], lladdr[4], lladdr[5]);
	}

	if (search->have_addr) {
		if (memcmp(dst, search->addr, dst_len) != 0) {
			return 0;
		}
	} else {
		if (mac[0] == '\0' || strcasecmp(mac, search->mac) != 0) {
			return 0;
		}
	}

	if (search->global_only) {
		// fe80::/10 is link-local
		if (dst[0] == 0xfe && (dst[1] & 0xc0) == 0x80) {
			return 0;
		}

		state = neigh_class(ndm->ndm_state);

		if (state != NET_NEIGH_UP && state != NET_NEIGH_UNKNOWN) {
			// Keep the first one, but look on for an entry that answers
			if (search->result == NET_NEIGH_NONE) {
				search->result = state;
				inet_ntop(search->family, dst, search->found_ip, sizeof(search->found_ip));
				copy_string(mac, search->found_mac, sizeof(search->found_mac));
			}

			return 0;
		}
	}

	search->result = neigh_class(ndm->ndm_state);
	inet_ntop(search->family, dst, search->found_ip, sizeof(search->found_ip));
	copy_string(mac, search->found_mac, sizeof(search->found_mac));

	// The first match is the answer
	return 1;
}

static int neigh_dump(struct neigh_search *search)
{
	struct {
		struct nlmsghdr hdr;
		struct ndmsg ndm;
	} req;

	memset(&req, 0, sizeof(req));
	req.hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct ndmsg));
	req.hdr.nlmsg_type = RTM_GETNEIGH;
	req.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	req.ndm.ndm_family = search->family;

	search->result = NET_NEIGH_NONE;

	if (nl_request(&req.hdr, neigh_cb, search) != 0) {
		return -1;
	}

	return search->result;
}

/* A client by MAC: its IPv4 entry first, as v11 did. If that does not
 * answer, a global IPv6 entry that does is used instead, so a client
 * with IPv6 only is found too. Otherwise the IPv4 result, if any.
 */
static int neigh_find_mac(struct neigh_search *search)
{
	struct neigh_search search6;
	int rc4;
	int rc6;

	search6 = *search;

	search->family = AF_INET;
	rc4 = neigh_dump(search);

	if (rc4 == NET_NEIGH_UP || rc4 == NET_NEIGH_UNKNOWN) {
		return rc4;
	}

	search6.family = AF_INET6;
	search6.global_only = 1;
	rc6 = neigh_dump(&search6);

	if (rc6 == NET_NEIGH_UP || rc6 == NET_NEIGH_UNKNOWN) {
		*search = search6;
		return rc6;
	}

	if (rc4 == NET_NEIGH_NONE && rc6 > NET_NEIGH_NONE) {
		*search = search6;
		return rc6;
	}

	return rc4;
}

/* What a neighbour list passes on */
struct neigh_list {
	int family;
	int ifindex;
	int include_linklocal;	// IPv6: pass fe80::/10 as well
	net_neigh_cb cb;
	void *ctx;
	int count;
};

static int neigh_list_cb(struct nlmsghdr *msg, void *ctx)
{
	struct neigh_list *list = ctx;
	struct ndmsg *ndm;
	struct rtattr *rta;
	int len;
	unsigned char *dst = NULL;
	int dst_len = 0;
	unsigned char *lladdr = NULL;
	int lladdr_len = 0;
	char mac[NET_MAC_SIZE];
	char ip[NET_ADDR_SIZE];

	if (msg->nlmsg_type != RTM_NEWNEIGH) {
		return 0;
	}

	ndm = NLMSG_DATA(msg);

	if (ndm->ndm_family != list->family) {
		return 0;
	}

	if (list->ifindex != 0 && ndm->ndm_ifindex != list->ifindex) {
		return 0;
	}

	len = msg->nlmsg_len - NLMSG_LENGTH(sizeof(*ndm));

	for (rta = NEIGH_RTA(ndm); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {
		if (rta->rta_type == NDA_DST) {
			dst = RTA_DATA(rta);
			dst_len = RTA_PAYLOAD(rta);
		}

		if (rta->rta_type == NDA_LLADDR) {
			lladdr = RTA_DATA(rta);
			lladdr_len = RTA_PAYLOAD(rta);
		}
	}

	if (dst == NULL || dst_len != addr_len(list->family) || lladdr == NULL || lladdr_len != 6) {
		return 0;
	}

	// fe80::/10 is link-local: left out unless the caller asked for it
	if (!list->include_linklocal && list->family == AF_INET6 && dst[0] == 0xfe && (dst[1] & 0xc0) == 0x80) {
		return 0;
	}

	snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
		lladdr[0], lladdr[1], lladdr[2], lladdr[3], lladdr[4], lladdr[5]);

	if (inet_ntop(list->family, dst, ip, sizeof(ip)) == NULL) {
		return 0;
	}

	list->cb(ip, mac, neigh_class(ndm->ndm_state), list->ctx);
	list->count++;
	return 0;
}

static int neigh_list(int family, const char *ifname, int include_linklocal, net_neigh_cb cb, void *ctx)
{
	struct neigh_list list;
	struct {
		struct nlmsghdr hdr;
		struct ndmsg ndm;
	} req;

	if ((family != AF_INET && family != AF_INET6) || cb == NULL) {
		return -1;
	}

	memset(&list, 0, sizeof(list));
	list.family = family;
	list.include_linklocal = include_linklocal;
	list.cb = cb;
	list.ctx = ctx;

	if (ifname != NULL && ifname[0] != '\0') {
		list.ifindex = if_nametoindex(ifname);

		if (list.ifindex == 0) {
			return -1;
		}
	}

	memset(&req, 0, sizeof(req));
	req.hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct ndmsg));
	req.hdr.nlmsg_type = RTM_GETNEIGH;
	req.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	req.ndm.ndm_family = family;

	if (nl_request(&req.hdr, neigh_list_cb, &list) != 0) {
		return -1;
	}

	return list.count;
}

int net_neigh_list(int family, const char *ifname, net_neigh_cb cb, void *ctx)
{
	return neigh_list(family, ifname, 0, cb, ctx);
}

/* How good a client's IPv6 address is for the status page, lower is better.
 * Global unicast (2000::/3), then ULA (fc00::/7), then link-local (fe80::/10).
 * Returns -1 for an address that is not shown.
 */
static int client_ip6_rank(const struct in6_addr *addr)
{
	if (IN6_IS_ADDR_MULTICAST(addr) || IN6_IS_ADDR_UNSPECIFIED(addr) || IN6_IS_ADDR_LOOPBACK(addr)) {
		return -1;
	}

	// 2000::/3
	if ((addr->s6_addr[0] & 0xe0) == 0x20) {
		return 0;
	}

	// fc00::/7
	if ((addr->s6_addr[0] & 0xfe) == 0xfc) {
		return 1;
	}

	// fe80::/10
	if (addr->s6_addr[0] == 0xfe && (addr->s6_addr[1] & 0xc0) == 0x80) {
		return 2;
	}

	return -1;
}

/* The best usable IPv6 neighbour of one MAC, as net_neigh_ip6_for_mac picks it */
struct best_ip6 {
	const char *mac;
	char ip[NET_ADDR_SIZE];
	int rank;
	int state;
};

static void best_ip6_cb(const char *ip, const char *mac, int state, void *ctx)
{
	struct best_ip6 *best = ctx;
	struct in6_addr addr;
	int rank;

	if (state != NET_NEIGH_UP && state != NET_NEIGH_UNKNOWN) {
		return;
	}

	if (mac == NULL || strcasecmp(mac, best->mac) != 0) {
		return;
	}

	if (inet_pton(AF_INET6, ip, &addr) != 1) {
		return;
	}

	rank = client_ip6_rank(&addr);

	if (rank < 0) {
		return;
	}

	if (best->rank < 0
		|| rank < best->rank
		|| (rank == best->rank && best->state != NET_NEIGH_UP && state == NET_NEIGH_UP)
	) {
		copy_string(ip, best->ip, sizeof(best->ip));
		best->rank = rank;
		best->state = state;
	}
}

int net_neigh_ip6_for_mac(const char *mac, const char *ifname, char *out, size_t out_size)
{
	struct best_ip6 best;

	if (out_size > 0) {
		out[0] = '\0';
	}

	if (mac == NULL || mac[0] == '\0' || ifname == NULL || ifname[0] == '\0') {
		return -1;
	}

	memset(&best, 0, sizeof(best));
	best.mac = mac;
	best.rank = -1;

	if (neigh_list(AF_INET6, ifname, 1, best_ip6_cb, &best) < 0) {
		return -1;
	}

	if (best.rank < 0) {
		return 0;
	}

	if (out != NULL && out_size > 0) {
		copy_string(best.ip, out, out_size);
	}

	return 1;
}

int net_neigh_find(const char *key, char *ip, size_t ip_size, char *mac, size_t mac_size)
{
	struct neigh_search search;
	int rc;

	if (ip_size > 0) {
		ip[0] = '\0';
	}

	if (mac_size > 0) {
		mac[0] = '\0';
	}

	if (key == NULL || key[0] == '\0') {
		return NET_NEIGH_NONE;
	}

	memset(&search, 0, sizeof(search));
	search.family = parse_addr(key, search.addr);

	if (search.family != 0) {
		search.have_addr = 1;
		rc = neigh_dump(&search);
	} else {
		if (copy_string(key, search.mac, sizeof(search.mac)) != 0) {
			return NET_NEIGH_NONE;
		}

		rc = neigh_find_mac(&search);
	}

	if (rc > NET_NEIGH_NONE) {
		copy_string(search.found_ip, ip, ip_size);
		copy_string(search.found_mac, mac, mac_size);
	}

	return rc;
}

int net_neigh_state(int family, const char *gateway, const char *ifname)
{
	struct neigh_search search;

	memset(&search, 0, sizeof(search));

	if (parse_addr(gateway, search.addr) != family) {
		return NET_NEIGH_NONE;
	}

	search.family = family;
	search.have_addr = 1;
	search.ifindex = if_nametoindex(ifname);

	if (search.ifindex == 0) {
		return NET_NEIGH_NONE;
	}

	return neigh_dump(&search);
}

/* The output device of a route reply */
struct route_dev {
	int ifindex;
};

static int route_dev_cb(struct nlmsghdr *msg, void *ctx)
{
	struct route_dev *dev = ctx;
	struct rtmsg *rtm;
	struct rtattr *rta;
	int len;

	if (msg->nlmsg_type != RTM_NEWROUTE) {
		return 0;
	}

	rtm = NLMSG_DATA(msg);
	len = RTM_PAYLOAD(msg);

	for (rta = RTM_RTA(rtm); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {
		if (rta->rta_type == RTA_OIF) {
			dev->ifindex = *(int *)RTA_DATA(rta);
		}
	}

	return 1;
}

int net_route_dev(const char *ip, char *ifname, size_t ifname_size)
{
	struct {
		struct nlmsghdr hdr;
		struct rtmsg rtm;
		char attrs[64];
	} req;
	unsigned char addr[16];
	char name[IF_NAMESIZE];
	struct route_dev dev;
	int family;

	if (ifname_size > 0) {
		ifname[0] = '\0';
	}

	family = parse_addr(ip, addr);

	if (family == 0) {
		return -1;
	}

	memset(&req, 0, sizeof(req));
	req.hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct rtmsg));
	req.hdr.nlmsg_type = RTM_GETROUTE;
	req.hdr.nlmsg_flags = NLM_F_REQUEST;
	req.rtm.rtm_family = family;
	req.rtm.rtm_dst_len = addr_len(family) * 8;

	if (nl_add_attr(&req.hdr, sizeof(req), RTA_DST, addr, addr_len(family)) != 0) {
		return -1;
	}

	dev.ifindex = 0;

	if (nl_request(&req.hdr, route_dev_cb, &dev) != 0 || dev.ifindex == 0) {
		return -1;
	}

	if (if_indextoname(dev.ifindex, name) == NULL) {
		return -1;
	}

	return copy_string(name, ifname, ifname_size);
}

/* The default routes found so far */
struct route_list {
	int family;
	struct net_route *routes;
	int max;
	int count;
};

static void route_list_add(struct route_list *list, const unsigned char *gateway, int ifindex)
{
	struct net_route route;
	char name[IF_NAMESIZE];
	int i;

	if (list->count >= list->max) {
		return;
	}

	if (ifindex == 0 || if_indextoname(ifindex, name) == NULL) {
		return;
	}

	memset(&route, 0, sizeof(route));
	route.family = list->family;
	copy_string(name, route.ifname, sizeof(route.ifname));

	if (gateway != NULL) {
		inet_ntop(list->family, gateway, route.gateway, sizeof(route.gateway));
	}

	// IPv6 can have the same default route once for each source prefix
	for (i = 0; i < list->count; i++) {
		if (strcmp(list->routes[i].ifname, route.ifname) == 0
				&& strcmp(list->routes[i].gateway, route.gateway) == 0) {
			return;
		}
	}

	list->routes[list->count] = route;
	list->count++;
}

/* The next hops of a multipath route */
static void route_multipath(struct route_list *list, struct rtattr *multipath)
{
	struct rtnexthop *nh;
	struct rtattr *rta;
	unsigned char *gateway;
	int len = RTA_PAYLOAD(multipath);
	int attr_len;

	nh = RTA_DATA(multipath);

	while (len >= (int)sizeof(*nh) && nh->rtnh_len >= sizeof(*nh) && nh->rtnh_len <= len) {
		gateway = NULL;
		attr_len = nh->rtnh_len - sizeof(*nh);

		for (rta = RTNH_DATA(nh); RTA_OK(rta, attr_len); rta = RTA_NEXT(rta, attr_len)) {
			if (rta->rta_type == RTA_GATEWAY) {
				gateway = RTA_DATA(rta);
			}
		}

		route_list_add(list, gateway, nh->rtnh_ifindex);
		len -= RTNH_ALIGN(nh->rtnh_len);
		nh = RTNH_NEXT(nh);
	}
}

static int default_route_cb(struct nlmsghdr *msg, void *ctx)
{
	struct route_list *list = ctx;
	struct rtmsg *rtm;
	struct rtattr *rta;
	struct rtattr *multipath = NULL;
	unsigned char *gateway = NULL;
	unsigned int table;
	int ifindex = 0;
	int len;

	if (msg->nlmsg_type != RTM_NEWROUTE) {
		return 0;
	}

	rtm = NLMSG_DATA(msg);

	if (rtm->rtm_family != list->family || rtm->rtm_dst_len != 0 || rtm->rtm_type != RTN_UNICAST) {
		return 0;
	}

	table = rtm->rtm_table;
	len = RTM_PAYLOAD(msg);

	for (rta = RTM_RTA(rtm); RTA_OK(rta, len); rta = RTA_NEXT(rta, len)) {
		if (rta->rta_type == RTA_TABLE) {
			table = *(unsigned int *)RTA_DATA(rta);
		}

		if (rta->rta_type == RTA_GATEWAY) {
			gateway = RTA_DATA(rta);
		}

		if (rta->rta_type == RTA_OIF) {
			ifindex = *(int *)RTA_DATA(rta);
		}

		if (rta->rta_type == RTA_MULTIPATH) {
			multipath = rta;
		}
	}

	// "ip route" lists the main table
	if (table != RT_TABLE_MAIN) {
		return 0;
	}

	if (multipath != NULL) {
		route_multipath(list, multipath);
	} else {
		route_list_add(list, gateway, ifindex);
	}

	return 0;
}

int net_default_routes(int family, struct net_route *routes, int max)
{
	struct {
		struct nlmsghdr hdr;
		struct rtmsg rtm;
	} req;
	struct route_list list;

	memset(&req, 0, sizeof(req));
	req.hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct rtmsg));
	req.hdr.nlmsg_type = RTM_GETROUTE;
	req.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	req.rtm.rtm_family = family;

	list.family = family;
	list.routes = routes;
	list.max = max;
	list.count = 0;

	if (nl_request(&req.hdr, default_route_cb, &list) != 0) {
		return -1;
	}

	return list.count;
}

/* Is key one of the white space separated fields of line?
 * If so, copy the second field into second.
 */
static int lease_line_matches(char *line, const char *key, char *second, size_t second_size)
{
	char *field;
	char *save = NULL;
	char copy[512];
	int index = 0;
	int match = 0;

	if (copy_string(line, copy, sizeof(copy)) != 0) {
		return 0;
	}

	second[0] = '\0';

	for (field = strtok_r(copy, " \t\r\n", &save); field != NULL; field = strtok_r(NULL, " \t\r\n", &save)) {
		index++;

		if (index == 2) {
			copy_string(field, second, second_size);
		}

		if (strcasecmp(field, key) == 0) {
			match = 1;
		}
	}

	return match;
}

int net_lease_lookup(const char *files, const char *key, char *out, size_t out_size)
{
	char list[512];
	char line[512];
	char second[NET_ADDR_SIZE];
	char *file;
	char *save = NULL;
	FILE *fp = NULL;
	int found = 0;

	if (out_size > 0) {
		out[0] = '\0';
	}

	if (key == NULL || key[0] == '\0' || copy_string(files, list, sizeof(list)) != 0) {
		return 1;
	}

	// The first file that exists is the lease database
	for (file = strtok_r(list, " ", &save); file != NULL; file = strtok_r(NULL, " ", &save)) {
		fp = fopen(file, "r");

		if (fp != NULL) {
			break;
		}
	}

	if (fp == NULL) {
		return 2;
	}

	// The last matching line wins, as grep | tail -1
	while (fgets(line, sizeof(line), fp) != NULL) {
		if (lease_line_matches(line, key, second, sizeof(second))) {
			copy_string(second, out, out_size);
			found = 1;
		}
	}

	fclose(fp);

	if (found) {
		return 0;
	}

	return 1;
}

/* Read the MAC (second field) and IP (third field) of a dnsmasq lease line:
 * expiry mac ip hostname client-id. Returns 1 if the line has both.
 */
static int lease_line_fields(const char *line, char *mac, size_t mac_size, char *ip, size_t ip_size)
{
	char copy[512];
	char *save = NULL;
	char *expiry;
	char *lease_mac;
	char *lease_ip;

	if (copy_string(line, copy, sizeof(copy)) != 0) {
		return 0;
	}

	expiry = strtok_r(copy, " \t\r\n", &save);

	if (expiry == NULL) {
		return 0;
	}

	lease_mac = strtok_r(NULL, " \t\r\n", &save);
	lease_ip = strtok_r(NULL, " \t\r\n", &save);

	if (lease_mac == NULL || lease_ip == NULL) {
		return 0;
	}

	if (copy_string(lease_mac, mac, mac_size) != 0 || copy_string(lease_ip, ip, ip_size) != 0) {
		return 0;
	}

	return 1;
}

int net_lease_client(const char *files, const char *ip, const char *mac)
{
	char list[512];
	char line[512];
	char lease_mac[NET_ADDR_SIZE];
	char lease_ip[NET_ADDR_SIZE];
	char last_mac[NET_ADDR_SIZE];
	char *file;
	char *save = NULL;
	FILE *fp = NULL;
	int found = 0;

	if (mac == NULL || mac[0] == '\0' || copy_string(files, list, sizeof(list)) != 0) {
		return 1;
	}

	// The first file that exists is the lease database
	for (file = strtok_r(list, " ", &save); file != NULL; file = strtok_r(NULL, " ", &save)) {
		fp = fopen(file, "r");

		if (fp != NULL) {
			break;
		}
	}

	if (fp == NULL) {
		return 2;
	}

	last_mac[0] = '\0';

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (!lease_line_fields(line, lease_mac, sizeof(lease_mac), lease_ip, sizeof(lease_ip))) {
			continue;
		}

		if (ip == NULL) {
			// IPv6: the MAC is in the leases
			if (strcasecmp(lease_mac, mac) == 0) {
				found = 1;
			}
		} else if (strcmp(lease_ip, ip) == 0) {
			// IPv4: the last lease of this IP is the current one
			copy_string(lease_mac, last_mac, sizeof(last_mac));
			found = 1;
		}
	}

	fclose(fp);

	if (!found) {
		return 1;
	}

	if (ip != NULL && strcasecmp(last_mac, mac) != 0) {
		return 1;
	}

	return 0;
}

/* 1 if text is the same address as want (of family), however it is written */
static int addr_text_same(int family, const char *text, const char *want)
{
	unsigned char a[16];
	unsigned char b[16];

	if (want == NULL || want[0] == '\0') {
		return 0;
	}

	if (inet_pton(family, text, a) != 1) {
		return 0;
	}

	if (inet_pton(family, want, b) != 1) {
		return 0;
	}

	if (family == AF_INET) {
		return memcmp(a, b, 4) == 0;
	}

	return memcmp(a, b, 16) == 0;
}

int net_host_is_gateway(const char *host, const char *ip4, const char *ip6, int port, const char *fqdn)
{
	char name[NET_ADDR_SIZE + 8];
	const char *colon;
	const char *close;
	size_t len;
	char *end;
	long value;

	if (host == NULL || host[0] == '\0') {
		return 0;
	}

	if (host[0] == '[') {
		// [ip6] or [ip6]:port
		close = strchr(host, ']');

		if (close == NULL) {
			return 0;
		}

		len = close - host - 1;
		colon = close + 1;

		if (colon[0] != '\0' && colon[0] != ':') {
			return 0;
		}

		if (colon[0] == '\0') {
			colon = NULL;
		}

		if (len == 0 || len >= sizeof(name)) {
			return 0;
		}

		memcpy(name, host + 1, len);
		name[len] = '\0';
	} else {
		// fqdn, ip4, or either with :port
		colon = strchr(host, ':');

		if (colon != NULL && strchr(colon + 1, ':') != NULL) {
			// An IPv6 address without brackets is not a valid Host
			return 0;
		}

		if (colon != NULL) {
			len = colon - host;
		} else {
			len = strlen(host);
		}

		if (len == 0 || len >= sizeof(name)) {
			return 0;
		}

		memcpy(name, host, len);
		name[len] = '\0';
	}

	if (colon != NULL) {
		errno = 0;
		value = strtol(colon + 1, &end, 10);

		if (colon[1] == '\0' || *end != '\0' || errno != 0) {
			return 0;
		}

		if (value != port) {
			return 0;
		}
	}

	if (host[0] == '[') {
		return addr_text_same(AF_INET6, name, ip6);
	}

	if (addr_text_same(AF_INET, name, ip4)) {
		return 1;
	}

	if (fqdn != NULL && fqdn[0] != '\0' && strcasecmp(name, fqdn) == 0) {
		return 1;
	}

	return 0;
}

int net_resolve(const char *name, int family, char *addr, size_t addr_size)
{
	struct addrinfo hints;
	struct addrinfo *res;
	const void *bin;
	int rc;

	if (addr_size > 0) {
		addr[0] = '\0';
	}

	if (name == NULL || name[0] == '\0') {
		return -1;
	}

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = family;
	hints.ai_socktype = SOCK_STREAM;

	if (getaddrinfo(name, NULL, &hints, &res) != 0) {
		return -1;
	}

	if (res->ai_family == AF_INET6) {
		bin = &((struct sockaddr_in6 *)res->ai_addr)->sin6_addr;
	} else {
		bin = &((struct sockaddr_in *)res->ai_addr)->sin_addr;
	}

	rc = -1;

	if (inet_ntop(res->ai_family, bin, addr, addr_size) != NULL) {
		rc = 0;
	}

	freeaddrinfo(res);
	return rc;
}

/* ping -4|-6 -c 1 -W 1 -I <device> <host>, as gatewayroute ran it */
static int ping_ok(int family, const char *ifname, const char *host, const char *wait_option)
{
	char *argv[10];

	argv[0] = "ping";

	if (family == AF_INET6) {
		argv[1] = "-6";
	} else {
		argv[1] = "-4";
	}

	argv[2] = "-c";
	argv[3] = "1";
	argv[4] = (char *)wait_option;
	argv[5] = "1";
	argv[6] = "-I";
	argv[7] = (char *)ifname;
	argv[8] = (char *)host;
	argv[9] = NULL;

	if (spawn_run(argv, PING_TIMEOUT_MS) == 0) {
		return 1;
	}

	return 0;
}

/* The checks gatewayroute made for one default route, in the same order */
static int route_online(const struct net_route *route, const char *ping_name)
{
	int state;

	// Point-to-point links such as PPPoE have no neighbour: the route is the upstream
	if (net_iface_is_noarp(route->ifname)) {
		return 1;
	}

	if (route->gateway[0] != '\0') {
		state = net_neigh_state(route->family, route->gateway, route->ifname);

		if (state == NET_NEIGH_UP) {
			return 1;
		}

		if (state == NET_NEIGH_DOWN) {
			return 0;
		}

		if (ping_ok(route->family, route->ifname, route->gateway, "-W")) {
			return 1;
		}
	}

	// The last resort, as pinging the Internet every checkinterval could get us blocked
	if (ping_name == NULL || ping_name[0] == '\0') {
		ping_name = PING_FALLBACK_NAME;
	}

	return ping_ok(route->family, route->ifname, ping_name, "-w");
}

static int append(char *out, size_t out_size, const char *text)
{
	size_t used = strlen(out);
	size_t len = strlen(text);

	if (used + len + 1 > out_size) {
		return -1;
	}

	memcpy(out + used, text, len + 1);
	return 0;
}

#define MAX_DEFAULT_ROUTES 16

int net_gateway_status(const char *gw_interface, const char *ping_name, char *out, size_t out_size)
{
	struct net_route routes[2 * MAX_DEFAULT_ROUTES];
	char entry[NET_ADDR_SIZE + IF_NAMESIZE + 16];
	const char *gateway;
	int count4;
	int count6;
	int count;
	int i;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	// IPv4 first, then IPv6, as one list
	count4 = net_default_routes(AF_INET, routes, MAX_DEFAULT_ROUTES);

	if (count4 < 0) {
		count4 = 0;
	}

	count6 = net_default_routes(AF_INET6, routes + count4, MAX_DEFAULT_ROUTES);

	if (count6 < 0) {
		count6 = 0;
	}

	count = count4 + count6;

	// An IPv4 upstream on our own gateway interface is a router configuration openNDS cannot work with
	for (i = 0; i < count4; i++) {
		if (strcmp(routes[i].ifname, gw_interface) == 0) {
			return copy_string("-", out, out_size);
		}
	}

	for (i = 0; i < count; i++) {
		// An IPv6 default route on the gateway interface is not an upstream
		if (strcmp(routes[i].ifname, gw_interface) == 0) {
			continue;
		}

		gateway = routes[i].gateway;

		if (gateway[0] == '\0') {
			gateway = "none";
		}

		if (route_online(&routes[i], ping_name)) {
			snprintf(entry, sizeof(entry), "online:%s,%s ", gateway, routes[i].ifname);
		} else {
			snprintf(entry, sizeof(entry), "offline:%s,%s ", gateway, routes[i].ifname);
		}

		if (append(out, out_size, entry) != 0) {
			return -1;
		}
	}

	if (out[0] == '\0') {
		return copy_string("offline", out, out_size);
	}

	return 0;
}
