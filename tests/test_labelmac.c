/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_labelmac.c
    @brief Tests for src/lib/labelmac.c, with fake device tree, board.json, config and sysfs trees
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/labelmac.h"
#include "test_common.h"

static char root[256];

static void make_dirs(const char *path)
{
	char tmp[768];
	char *p;

	snprintf(tmp, sizeof(tmp), "%s", path);

	for (p = tmp + 1; *p != '\0'; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
}

/* Write len bytes to a file under the fake root, with its directories */
static void put(const char *relpath, const void *data, size_t len)
{
	char path[768];
	FILE *fp;

	snprintf(path, sizeof(path), "%s%s", root, relpath);
	make_dirs(path);
	fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fwrite(data, 1, len, fp);
	fclose(fp);
}

static void put_text(const char *relpath, const char *text)
{
	put(relpath, text, strlen(text));
}

/* A network device with a type, an ifindex, an address and how the address was assigned */
static void put_device(const char *name, const char *type, const char *ifindex, const char *address, const char *assign)
{
	char path[256];

	snprintf(path, sizeof(path), "/sys/class/net/%s/type", name);
	put_text(path, type);
	snprintf(path, sizeof(path), "/sys/class/net/%s/ifindex", name);
	put_text(path, ifindex);
	snprintf(path, sizeof(path), "/sys/class/net/%s/address", name);
	put_text(path, address);
	snprintf(path, sizeof(path), "/sys/class/net/%s/addr_assign_type", name);
	put_text(path, assign);
}

static void reset_root(void)
{
	char command[512];

	snprintf(command, sizeof(command), "rm -rf '%s'/*", root);

	if (system(command) != 0) {
		exit(2);
	}
}

static int lookup(const char *wan, char *mac, char *source)
{
	return label_mac_lookup(root, wan, mac, LABEL_MAC_TEXT_SIZE, source, 128);
}

int main(void)
{
	char template[] = "/tmp/opennds-test-labelmac-XXXXXX";
	unsigned char bytes[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
	unsigned char zero[6] = {0, 0, 0, 0, 0, 0};
	unsigned char other[6] = {0xa8, 0x5b, 0x01, 0x02, 0x03, 0x04};
	char mac[LABEL_MAC_TEXT_SIZE];
	char source[128];
	char tiny[8];
	char command[512];
	int rc;

	if (mkdtemp(template) == NULL) {
		perror("mkdtemp");
		return 2;
	}

	snprintf(root, sizeof(root), "%s", template);

	// Only sysfs is used, so the test does not depend on the devices of the build host
	label_mac_permaddr_fn = NULL;

	// Nothing at all
	rc = lookup("", mac, source);
	check(rc == -1 && mac[0] == '\0' && strcmp(source, "none") == 0, "an empty tree has no label MAC");

	// 1. The device tree: the node the alias names, mac-address first
	reset_root();
	put("/sys/firmware/devicetree/base/aliases/label-mac-device", "/ethernet@1000\0", 15);
	put("/sys/firmware/devicetree/base/ethernet@1000/mac-address", bytes, 6);
	put("/sys/firmware/devicetree/base/ethernet@1000/local-mac-address", other, 6);
	put_text("/etc/board.json", "{\"system\":{\"label_macaddr\":\"aa:bb:cc:dd:ee:ff\"}}");
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "00:11:22:33:44:55") == 0, "device tree mac-address is used first");
	check(strstr(source, "device tree") != NULL, "the source is the device tree");

	// local-mac-address when mac-address is all zero
	put("/sys/firmware/devicetree/base/ethernet@1000/mac-address", zero, 6);
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "a8:5b:01:02:03:04") == 0, "local-mac-address is used if mac-address is zero");

	// The alias in /proc/device-tree
	reset_root();
	put("/proc/device-tree/aliases/label-mac-device", "/ethernet@2000\0", 15);
	put("/proc/device-tree/ethernet@2000/local-mac-address", bytes, 6);
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "00:11:22:33:44:55") == 0, "/proc/device-tree is used if /sys/firmware/devicetree has no alias");

	// An alias with no address goes on to board.json
	reset_root();
	put("/sys/firmware/devicetree/base/aliases/label-mac-device", "/ethernet@1000\0", 15);
	put_text("/etc/board.json", "{\n\t\"model\": {\"id\": \"x\"},\n\t\"system\": {\n\t\t\"label_macaddr\": \"AA:BB:CC:DD:EE:FF\"\n\t}\n}\n");
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "aa:bb:cc:dd:ee:ff") == 0, "board.json label_macaddr is used, in lowercase");
	check(strstr(source, "board.json") != NULL, "the source is board.json");

	// A zero or short board.json address goes on
	put_text("/etc/board.json", "{\"system\":{\"label_macaddr\":\"00:00:00:00:00:00\"}}");
	check(lookup("", mac, source) == -1, "an all-zero board.json address is refused");
	put_text("/etc/board.json", "{\"system\":{\"label_macaddr\":\"aa:bb:cc\"}}");
	check(lookup("", mac, source) == -1, "a short board.json address is refused");

	// 3. /etc/config/system, the first system section only
	reset_root();
	put_text("/etc/config/system",
		"config timeserver 'ntp'\n"
		"\toption label_macaddr '10:10:10:10:10:10'\n"
		"\n"
		"config system\n"
		"\toption hostname 'OpenWrt'\n"
		"\toption label_macaddr '12:34:56:78:9a:bc'\n"
		"\n"
		"config system\n"
		"\toption label_macaddr 'de:ad:be:ef:00:01'\n");
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "12:34:56:78:9a:bc") == 0, "option label_macaddr of the first system section");
	check(strstr(source, "system") != NULL, "the source is the system config");

	reset_root();
	put_text("/etc/config/system", "config system\n\toption hostname 'x'\n\nconfig system\n\toption label_macaddr 'de:ad:be:ef:00:01'\n");
	check(lookup("", mac, source) == -1, "label_macaddr in a second system section is not used");

	// 4. The permanent MAC of the WAN device, from sysfs
	reset_root();
	put_device("wan", "1", "5", "02:00:00:00:00:09\n", "0\n");
	put_device("eth0", "1", "2", "00:aa:bb:cc:dd:01\n", "0\n");
	rc = lookup("wan", mac, source);
	check(rc == 0 && strcmp(mac, "02:00:00:00:00:09") == 0, "the permanent MAC of the WAN device is used");
	check(strstr(source, "wan") != NULL, "the source names the WAN device");

	// Its address was set at run time: not permanent, go on to eth0
	put_device("wan", "1", "5", "02:00:00:00:00:09\n", "3\n");
	rc = lookup("wan", mac, source);
	check(rc == 0 && strcmp(mac, "00:aa:bb:cc:dd:01") == 0, "a WAN address set at run time is not used");

	// A device name that is a path is refused
	check(lookup("../wan", mac, source) == 0 && strcmp(mac, "00:aa:bb:cc:dd:01") == 0, "a WAN device name with a slash is ignored");

	// 5. eth1 before eth0, and a locally administered address is skipped
	reset_root();
	put_device("eth0", "1", "2", "00:aa:bb:cc:dd:01\n", "0\n");
	put_device("eth1", "1", "3", "00:aa:bb:cc:dd:02\n", "0\n");
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "00:aa:bb:cc:dd:02") == 0, "eth1 comes before eth0");

	put_device("eth1", "1", "3", "02:aa:bb:cc:dd:02\n", "0\n");
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "00:aa:bb:cc:dd:01") == 0, "a locally administered eth1 is skipped");

	// 6. The first ethernet device by ifindex, not a bridge or a wireless device
	reset_root();
	put_device("br-lan", "1", "9", "00:00:00:00:00:01\n", "0\n");
	put_device("phy0-ap0", "801", "4", "00:11:11:11:11:11\n", "0\n");
	put_device("lan3", "1", "7", "00:22:22:22:22:03\n", "0\n");
	put_device("lan2", "1", "6", "00:22:22:22:22:02\n", "0\n");
	put_device("lo", "772", "1", "00:00:00:00:00:00\n", "0\n");
	rc = lookup("", mac, source);
	check(rc == 0 && strcmp(mac, "00:22:22:22:22:02") == 0, "the ethernet device with the lowest ifindex");
	check(strstr(source, "lan2") != NULL, "the source names that device");

	// Nothing usable
	reset_root();
	put_device("eth0", "1", "2", "00:00:00:00:00:00\n", "0\n");
	put_device("lo", "772", "1", "00:00:00:00:00:00\n", "0\n");
	check(lookup("", mac, source) == -1 && mac[0] == '\0', "all-zero addresses give an empty label MAC");

	// A buffer too small is refused
	check(label_mac_lookup(root, "", tiny, sizeof(tiny), NULL, 0) == -1, "a short buffer is refused");

	// NULL root and source are accepted: the running system is read and must not crash
	label_mac_lookup(NULL, NULL, mac, sizeof(mac), NULL, 0);
	check(mac[0] == '\0' || strlen(mac) == 17, "the running system gives an address or nothing");

	snprintf(command, sizeof(command), "rm -rf '%s'", root);

	if (system(command) != 0) {
		return 2;
	}

	return finish("labelmac");
}
