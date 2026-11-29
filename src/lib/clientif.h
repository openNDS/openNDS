/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file clientif.h
    @brief A client's zone (the clientif string): from apmond when it runs, otherwise the gatewayinterface
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _NDS_CLIENTIF_H_
#define _NDS_CLIENTIF_H_

#include <stddef.h>
/* From libubox/blob.h, which is not included here: its b64_encode clashes with the daemon's own */
struct blob_attr;

/** @brief How long to wait for apmond on ubus */
#define CLIENTIF_UBUS_TIMEOUT_MS 1000

/** @brief The clientif string for a client, in the v11 layout
 * "<local interface> [<node mac> <node interface>]":
 * - with apmond running (ubus object "apmond") and knowing the client:
 *   "<gw_interface> <node mac> <ap interface or bridge port>", where node mac is
 *   the access point the client is on.
 * - otherwise: "<gw_interface>".
 * Returns 0, or -1 if out is too small.
 */
int clientif_get(const char *gw_interface, const char *mac, char *out, size_t out_size);

/** @brief Build the clientif string from an apmond "clients" reply.
 * Returns 0 if the client is in the reply, 1 if it is not, -1 if out is too small.
 * Separate from clientif_get so it can be tested without ubus.
 */
int clientif_from_apmond(struct blob_attr *reply, const char *gw_interface, const char *mac, char *out, size_t out_size);

#endif /* _NDS_CLIENTIF_H_ */
