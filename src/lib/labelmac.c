/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file labelmac.c
    @brief The factory (device label) MAC address of the router
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>

#include "lib/labelmac.h"

/* The largest board.json read */
#define BOARD_JSON_MAX 65536

int (*label_mac_permaddr_fn)(const char *dev, unsigned char out[LABEL_MAC_LEN]) = label_mac_ethtool_permaddr;

static int mac_is_zero(const unsigned char mac[LABEL_MAC_LEN])
{
	int i;

	for (i = 0; i < LABEL_MAC_LEN; i++) {
		if (mac[i] != 0) {
			return 0;
		}
	}

	return 1;
}

/* Bit 1 of the first byte is set for a locally administered address */
static int mac_is_local(const unsigned char mac[LABEL_MAC_LEN])
{
	if (mac[0] & 0x02) {
		return 1;
	}

	return 0;
}

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}

	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}

	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}

	return -1;
}

/* Read the first 17 characters of text as xx:xx:xx:xx:xx:xx. An all-zero address is refused. */
static int mac_parse(const char *text, unsigned char out[LABEL_MAC_LEN])
{
	unsigned char mac[LABEL_MAC_LEN];
	int i;

	if (strlen(text) < 17) {
		return -1;
	}

	for (i = 0; i < LABEL_MAC_LEN; i++) {
		int high = hex_digit(text[i * 3]);
		int low = hex_digit(text[i * 3 + 1]);

		if (high < 0 || low < 0) {
			return -1;
		}

		if (i < LABEL_MAC_LEN - 1 && text[i * 3 + 2] != ':') {
			return -1;
		}

		mac[i] = (unsigned char)((high << 4) | low);
	}

	if (mac_is_zero(mac)) {
		return -1;
	}

	memcpy(out, mac, LABEL_MAC_LEN);
	return 0;
}

/* Read a small text file. Trailing newlines are removed. A device tree string ends in a
 * NUL byte, which is kept in the buffer and so ends the string when it is used as text. */
static int read_text(const char *path, char *out, size_t out_size)
{
	FILE *fp;
	size_t len;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	len = fread(out, 1, out_size - 1, fp);
	fclose(fp);
	out[len] = '\0';

	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
		len--;
		out[len] = '\0';
	}

	return 0;
}

int label_mac_ethtool_permaddr(const char *dev, unsigned char out[LABEL_MAC_LEN])
{
	struct {
		struct ethtool_perm_addr hdr;
		unsigned char data[32];
	} req;
	struct ifreq ifr;
	int fd;
	int rc;

	fd = socket(AF_INET, SOCK_DGRAM, 0);

	if (fd < 0) {
		return -1;
	}

	memset(&req, 0, sizeof(req));
	req.hdr.cmd = ETHTOOL_GPERMADDR;
	req.hdr.size = sizeof(req.data);

	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", dev);
	ifr.ifr_data = (void *)&req;

	rc = ioctl(fd, SIOCETHTOOL, &ifr);
	close(fd);

	if (rc != 0) {
		return -1;
	}

	if (req.hdr.size != LABEL_MAC_LEN) {
		return -1;
	}

	memcpy(out, req.data, LABEL_MAC_LEN);
	return 0;
}

/* The permanent MAC of a device: the ethtool address, else the sysfs address if the kernel
 * says addr_assign_type is 0 (NET_ADDR_PERM) */
static int iface_perm_mac(const char *root, const char *dev, unsigned char out[LABEL_MAC_LEN])
{
	char path[512];
	char text[64];

	if (dev == NULL || dev[0] == '\0' || strchr(dev, '/') != NULL) {
		return -1;
	}

	if (strlen(dev) >= IFNAMSIZ) {
		return -1;
	}

	snprintf(path, sizeof(path), "%s/sys/class/net/%s", root, dev);

	if (access(path, F_OK) != 0) {
		return -1;
	}

	if (label_mac_permaddr_fn != NULL) {
		if (label_mac_permaddr_fn(dev, out) == 0 && !mac_is_zero(out)) {
			return 0;
		}
	}

	snprintf(path, sizeof(path), "%s/sys/class/net/%s/addr_assign_type", root, dev);

	if (read_text(path, text, sizeof(text)) != 0) {
		return -1;
	}

	if (strcmp(text, "0") != 0) {
		return -1;
	}

	snprintf(path, sizeof(path), "%s/sys/class/net/%s/address", root, dev);

	if (read_text(path, text, sizeof(text)) != 0) {
		return -1;
	}

	return mac_parse(text, out);
}

static int iface_universal_mac(const char *root, const char *dev, unsigned char out[LABEL_MAC_LEN])
{
	if (iface_perm_mac(root, dev, out) != 0) {
		return -1;
	}

	if (mac_is_local(out)) {
		return -1;
	}

	return 0;
}

/* 1. The device tree in one place: the node aliases/label-mac-device names, then its address */
static int devicetree_label_mac_in(const char *root, const char *base, unsigned char out[LABEL_MAC_LEN])
{
	static const char *const properties[] = {
		"mac-address",
		"local-mac-address"
	};
	char node[256];
	char path[768];
	size_t i;

	snprintf(path, sizeof(path), "%s%s/aliases/label-mac-device", root, base);

	if (read_text(path, node, sizeof(node)) != 0) {
		return -1;
	}

	// The alias is a NUL terminated string, such as /ethernet@1000
	if (node[0] == '\0') {
		return -1;
	}

	for (i = 0; i < sizeof(properties) / sizeof(properties[0]); i++) {
		FILE *fp;
		size_t len;

		snprintf(path, sizeof(path), "%s%s%s/%s", root, base, node, properties[i]);
		fp = fopen(path, "rb");

		if (fp == NULL) {
			continue;
		}

		len = fread(out, 1, LABEL_MAC_LEN, fp);
		fclose(fp);

		if (len == LABEL_MAC_LEN && !mac_is_zero(out)) {
			return 0;
		}
	}

	return -1;
}

static int devicetree_label_mac(const char *root, unsigned char out[LABEL_MAC_LEN])
{
	if (devicetree_label_mac_in(root, "/sys/firmware/devicetree/base", out) == 0) {
		return 0;
	}

	return devicetree_label_mac_in(root, "/proc/device-tree", out);
}

/* 2. "label_macaddr": "xx:xx:xx:xx:xx:xx" in board.json, which has it only in the system section */
static int board_label_mac(const char *root, unsigned char out[LABEL_MAC_LEN])
{
	const char key[] = "\"label_macaddr\"";
	char path[512];
	char *buf;
	char *p;
	FILE *fp;
	size_t len;
	int rc = -1;

	snprintf(path, sizeof(path), "%s/etc/board.json", root);
	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	buf = malloc(BOARD_JSON_MAX);

	if (buf == NULL) {
		fclose(fp);
		return -1;
	}

	len = fread(buf, 1, BOARD_JSON_MAX - 1, fp);
	fclose(fp);
	buf[len] = '\0';

	p = strstr(buf, key);

	if (p != NULL) {
		p += strlen(key);

		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ':') {
			p++;
		}

		if (*p == '"') {
			p++;

			if (strlen(p) >= 18 && p[17] == '"') {
				rc = mac_parse(p, out);
			}
		}
	}

	free(buf);
	return rc;
}

static char *skip_blanks(char *p)
{
	while (*p == ' ' || *p == '\t') {
		p++;
	}

	return p;
}

/* 3. option label_macaddr in the first "config system" section of /etc/config/system */
static int uci_label_mac(const char *root, unsigned char out[LABEL_MAC_LEN])
{
	char path[512];
	char line[256];
	FILE *fp;
	int in_system = 0;
	int rc = -1;

	snprintf(path, sizeof(path), "%s/etc/config/system", root);
	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = skip_blanks(line);

		if (strncmp(p, "config", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {

			// Only the first system section counts
			if (in_system) {
				break;
			}

			p = skip_blanks(p + 6);

			if (strncmp(p, "system", 6) == 0) {
				in_system = 1;
			}

			continue;
		}

		if (!in_system || strncmp(p, "option", 6) != 0) {
			continue;
		}

		p = skip_blanks(p + 6);

		if (strncmp(p, "label_macaddr", 13) != 0 || (p[13] != ' ' && p[13] != '\t')) {
			continue;
		}

		p = skip_blanks(p + 13);

		if (*p == '\'' || *p == '"') {
			p++;
		}

		rc = mac_parse(p, out);
		break;
	}

	fclose(fp);
	return rc;
}

/* 6. The ethernet device (type 1) with the lowest ifindex that has a universally administered permanent MAC */
static int first_ethernet_mac(const char *root, unsigned char out[LABEL_MAC_LEN], char *name, size_t name_size)
{
	char path[768];
	char text[64];
	DIR *dir;
	struct dirent *entry;
	long best = -1;

	snprintf(path, sizeof(path), "%s/sys/class/net", root);
	dir = opendir(path);

	if (dir == NULL) {
		return -1;
	}

	while ((entry = readdir(dir)) != NULL) {
		unsigned char mac[LABEL_MAC_LEN];
		long ifindex;

		if (entry->d_name[0] == '.') {
			continue;
		}

		snprintf(path, sizeof(path), "%s/sys/class/net/%s/type", root, entry->d_name);

		if (read_text(path, text, sizeof(text)) != 0 || strcmp(text, "1") != 0) {
			continue;
		}

		snprintf(path, sizeof(path), "%s/sys/class/net/%s/ifindex", root, entry->d_name);

		if (read_text(path, text, sizeof(text)) != 0) {
			continue;
		}

		ifindex = strtol(text, NULL, 10);

		if (best >= 0 && ifindex >= best) {
			continue;
		}

		if (iface_universal_mac(root, entry->d_name, mac) != 0) {
			continue;
		}

		best = ifindex;
		memcpy(out, mac, LABEL_MAC_LEN);
		snprintf(name, name_size, "%s", entry->d_name);
	}

	closedir(dir);

	if (best < 0) {
		return -1;
	}

	return 0;
}

static void set_source(char *source, size_t source_size, const char *format, const char *arg)
{
	if (source == NULL || source_size == 0) {
		return;
	}

	snprintf(source, source_size, format, arg);
}

int label_mac_lookup(const char *root, const char *wan_device, char *out, size_t out_size, char *source, size_t source_size)
{
	static const char *const common[] = {
		"eth1",
		"eth0",
		"lan0",
		"lan1"
	};
	unsigned char mac[LABEL_MAC_LEN];
	char name[256];
	size_t i;
	int found = 0;

	if (out == NULL || out_size < LABEL_MAC_TEXT_SIZE) {
		return -1;
	}

	out[0] = '\0';

	if (root == NULL) {
		root = "";
	}

	if (devicetree_label_mac(root, mac) == 0) {
		set_source(source, source_size, "%s", "device tree label-mac-device");
		found = 1;
	} else if (board_label_mac(root, mac) == 0) {
		set_source(source, source_size, "%s", "board.json label_macaddr");
		found = 1;
	} else if (uci_label_mac(root, mac) == 0) {
		set_source(source, source_size, "%s", "system label_macaddr");
		found = 1;
	} else if (iface_perm_mac(root, wan_device, mac) == 0) {
		set_source(source, source_size, "wan device %s", wan_device);
		found = 1;
	}

	for (i = 0; !found && i < sizeof(common) / sizeof(common[0]); i++) {
		if (iface_universal_mac(root, common[i], mac) == 0) {
			set_source(source, source_size, "interface %s", common[i]);
			found = 1;
		}
	}

	if (!found && first_ethernet_mac(root, mac, name, sizeof(name)) == 0) {
		set_source(source, source_size, "first ethernet interface %s", name);
		found = 1;
	}

	if (!found) {
		set_source(source, source_size, "%s", "none");
		return -1;
	}

	snprintf(out, out_size, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	return 0;
}
