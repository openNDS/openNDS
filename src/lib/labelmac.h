/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file labelmac.h
    @brief The factory (device label) MAC address of the router
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This is the MAC address printed on the device label, not the current
    MAC address of the gateway interface (which can be changed, and is that
    of the bridge for most routers). It is found in this order:

     1. the device tree: the node named by aliases/label-mac-device, its
        mac-address, else its local-mac-address
        (/sys/firmware/devicetree/base, then /proc/device-tree)
     2. system.label_macaddr in /etc/board.json
     3. option label_macaddr in the first "config system" section of
        /etc/config/system
     4. the permanent MAC address of the WAN device
     5. the permanent MAC address of the first of eth1, eth0, lan0, lan1
     6. the permanent MAC address of the first ethernet interface

    The MAC address of an interface that is used is its permanent address
    (the ethtool permanent address, or the sysfs address when the kernel
    says it was not assigned at run time). Steps 5 and 6 only accept a
    universally administered address. An all-zero address is never used.

    No shell, no ip command and no library other than libc are needed.
*/

#ifndef _NDS_LABELMAC_H_
#define _NDS_LABELMAC_H_

#include <stddef.h>

/** @brief Length of a MAC address in bytes */
#define LABEL_MAC_LEN 6

/** @brief Buffer size for a MAC address as text, "xx:xx:xx:xx:xx:xx" and the NUL */
#define LABEL_MAC_TEXT_SIZE 18

/** @brief The ethtool permanent address of a device. Returns 0 or -1.
 *
 * Tests set label_mac_permaddr_fn to NULL, so only sysfs is used.
 */
int label_mac_ethtool_permaddr(const char *dev, unsigned char out[LABEL_MAC_LEN]);

/** @brief How the permanent MAC address of a device is asked for first. NULL skips it. */
extern int (*label_mac_permaddr_fn)(const char *dev, unsigned char out[LABEL_MAC_LEN]);

/** @brief Find the label MAC address
 *
 * root is put in front of every path (NULL or "" for the running system,
 * a fake tree for tests). wan_device is the device of the WAN interface,
 * or NULL or "" if there is none. The address is written to out as
 * lowercase xx:xx:xx:xx:xx:xx. source, if not NULL, says where it came
 * from, or "none".
 *
 * Returns 0 if found. Returns -1, with out set to "", if not.
 */
int label_mac_lookup(const char *root, const char *wan_device, char *out, size_t out_size, char *source, size_t source_size);

#endif /* _NDS_LABELMAC_H_ */
