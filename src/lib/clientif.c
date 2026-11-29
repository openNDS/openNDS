/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file clientif.c
    @brief A client's zone (the clientif string): from apmond when it runs, otherwise the gatewayinterface.
    This replaces get_client_interface.sh, with no ip neigh, iw or mesh11sd calls and no retry sleep.
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <libubox/blobmsg.h>
#include <libubus.h>

#include "lib/clientif.h"

/* What the apmond reply callback looks for, and what it built */
struct clientif_request {
	const char *gw_interface;
	const char *mac;
	char *out;
	size_t out_size;
	int rc;
};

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

/* A string field of a blobmsg table, or NULL */
static const char *table_string(struct blob_attr *table, const char *name)
{
	struct blob_attr *cur;
	size_t rem;

	blobmsg_for_each_attr(cur, table, rem) {
		if (blobmsg_type(cur) != BLOBMSG_TYPE_STRING) {
			continue;
		}

		if (strcmp(blobmsg_name(cur), name) == 0) {
			return blobmsg_get_string(cur);
		}
	}

	return NULL;
}

/* A value that can go into the space separated clientif string */
static int field_ok(const char *value)
{
	if (value == NULL || value[0] == '\0') {
		return 0;
	}

	if (strpbrk(value, " \t\r\n\"'") != NULL) {
		return 0;
	}

	return 1;
}

int clientif_from_apmond(struct blob_attr *reply, const char *gw_interface, const char *mac, char *out, size_t out_size)
{
	struct blob_attr *clients = NULL;
	struct blob_attr *cur;
	struct blob_attr *client;
	const char *client_mac;
	const char *node_mac;
	const char *where;
	size_t rem;
	int len;

	if (reply == NULL) {
		return 1;
	}

	blobmsg_for_each_attr(cur, reply, rem) {
		if (blobmsg_type(cur) == BLOBMSG_TYPE_ARRAY && strcmp(blobmsg_name(cur), "clients") == 0) {
			clients = cur;
		}
	}

	if (clients == NULL) {
		return 1;
	}

	blobmsg_for_each_attr(client, clients, rem) {
		if (blobmsg_type(client) != BLOBMSG_TYPE_TABLE) {
			continue;
		}

		client_mac = table_string(client, "client_mac");

		if (client_mac == NULL || strcasecmp(client_mac, mac) != 0) {
			continue;
		}

		node_mac = table_string(client, "node_mac");

		if (!field_ok(node_mac)) {
			return 1;
		}

		// A wireless client is on an access point interface, a wired one on a bridge port
		where = table_string(client, "ap_ifname");

		if (!field_ok(where)) {
			where = table_string(client, "port");
		}

		if (field_ok(where)) {
			len = snprintf(out, out_size, "%s %s %s", gw_interface, node_mac, where);
		} else {
			len = snprintf(out, out_size, "%s %s", gw_interface, node_mac);
		}

		if (len < 0 || (size_t)len >= out_size) {
			return -1;
		}

		return 0;
	}

	return 1;
}

static void apmond_reply(struct ubus_request *req, int type, struct blob_attr *msg)
{
	struct clientif_request *request = req->priv;

	(void)type;

	request->rc = clientif_from_apmond(msg, request->gw_interface, request->mac, request->out, request->out_size);
}

/* Ask apmond, if it runs here, where the client is. Returns 0 if it knows. */
static int ask_apmond(const char *gw_interface, const char *mac, char *out, size_t out_size)
{
	struct ubus_context *ctx;
	struct blob_buf args;
	struct clientif_request request;
	uint32_t id;
	int rc;

	ctx = ubus_connect(NULL);

	if (ctx == NULL) {
		return 1;
	}

	if (ubus_lookup_id(ctx, "apmond", &id) != 0) {
		ubus_free(ctx);
		return 1;
	}

	memset(&args, 0, sizeof(args));
	blob_buf_init(&args, 0);
	blobmsg_add_u8(&args, "include_stale", 0);

	request.gw_interface = gw_interface;
	request.mac = mac;
	request.out = out;
	request.out_size = out_size;
	request.rc = 1;

	rc = ubus_invoke(ctx, id, "clients", args.head, apmond_reply, &request, CLIENTIF_UBUS_TIMEOUT_MS);

	blob_buf_free(&args);
	ubus_free(ctx);

	if (rc != 0) {
		return 1;
	}

	return request.rc;
}

int clientif_get(const char *gw_interface, const char *mac, char *out, size_t out_size)
{
	if (gw_interface == NULL) {
		gw_interface = "";
	}

	if (mac != NULL && mac[0] != '\0') {
		if (ask_apmond(gw_interface, mac, out, out_size) == 0) {
			return 0;
		}
	}

	return copy_string(gw_interface, out, out_size);
}
