/* SPDX-License-Identifier: GPL-2.0-or-later */
/********************************************************************\
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free Software Foundation; either version 2 of   *
 * the License, or (at your option) any later version.              *
 *                                                                  *
 * This program is distributed in the hope that it will be useful,  *
 * but WITHOUT ANY WARRANTY; without even the implied warranty of   *
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the    *
 * GNU General Public License for more details.                     *
 *                                                                  *
 * You should have received a copy of the GNU General Public License*
 * along with this program; if not, contact:                        *
 *                                                                  *
 * Free Software Foundation           Voice:  +1-617-542-5942       *
 * 59 Temple Place - Suite 330        Fax:    +1-617-542-2652       *
 * Boston, MA  02111-1307,  USA       gnu@gnu.org                   *
 *                                                                  *
 \********************************************************************/

/** @file client_list.c
  @brief Client List Functions
  @author Copyright (C) 2004 Alexandre Carmel-Veillex <acv@acv.ca>
  @author Copyright (C) 2007 Paul Kube <nodogsplash@kokoro.ucsd.edu>
  @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
 */

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <syslog.h>
#include <errno.h>
#include <pthread.h>
#include <sys/wait.h>
#include <sys/types.h>

#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/random.h>
#include <arpa/inet.h>

#include "safe.h"
#include "debug.h"
#include "conf.h"
#include "common.h"
#include "client_list.h"
#include "http_microhttpd.h"
#include "fw_iptables.h"
#include "util.h"
#include "lib/crypto.h"
#include "lib/faskey.h"


// Client counter
static int client_count = 0;
static int client_id = 1;

// Global mutex to protect access to the client list
pthread_mutex_t client_list_mutex = PTHREAD_MUTEX_INITIALIZER;

/** @internal
 * Holds a pointer to the first element of the list
 */
static t_client *firstclient = NULL;

// Return current length of the client list
int
get_client_list_length()
{
	return client_count;
}

// Get the first element of the client list
t_client *
client_get_first_client(void)
{
	return firstclient;
}

// Initialize the list of connected clients
void
client_list_init(void)
{
	firstclient = NULL;
	client_count = 0;
}

/* Authentication token. getrandom is safe across the MHD threads; rand() is not. */
static int
fill_client_token(char *token, size_t token_len)
{
	unsigned char bytes[4];
	ssize_t got;
	int fd;

	got = getrandom(bytes, sizeof(bytes), 0);

	if (got != (ssize_t)sizeof(bytes)) {
		fd = open("/dev/urandom", O_RDONLY);

		if (fd < 0) {
			debug(LOG_ERR, "Cannot read a client token");
			return -1;
		}

		got = read(fd, bytes, sizeof(bytes));
		close(fd);

		if (got != (ssize_t)sizeof(bytes)) {
			debug(LOG_ERR, "Cannot read a client token");
			return -1;
		}
	}

	if (safe_snprintf(token, token_len, "%02x%02x%02x%02x",
		bytes[0], bytes[1], bytes[2], bytes[3]) < 1) {
		return -1;
	}

	return 0;
}

/** @internal
 * Given IP, MAC, and client token, appends a new entry
 * to the end of the client list and returns a pointer to the new entry.
 * All the memory allocation for a list entry is done here.
 * Checks for number of current clients.
 * Does not check for duplicate entries; so check before calling.
 * @param ip IP address
 * @param mac MAC address
 * @param token Token
 * @return Pointer to the client we just created
 */
static t_client *
_client_list_append(const char mac[], const char ip[])
{
	char *hash;
	t_client *client, *prevclient;
	s_config *config;

	config = config_get_config();
	if (client_count >= config->maxclients) {
		debug(LOG_NOTICE, "Already list %d clients, cannot add %s %s", client_count, ip, mac);
		return NULL;
	}

	prevclient = NULL;
	client = firstclient;

	while (client != NULL) {
		prevclient = client;
		client = client->next;
	}

	client = safe_calloc(sizeof(t_client));

	client->mac = safe_strdup(mac);
	client->ip = safe_strdup(ip);
	client_add_ip6(client, ip);
	client->counters.last_updated = time(NULL);

	// Create new token and hid
	hash = safe_calloc(STATUS_BUF);
	client->token = safe_calloc(STATUS_BUF);

	if (fill_client_token(client->token, STATUS_BUF) != 0) {
		free(hash);
		free(client->token);
		free(client->mac);
		free(client->ip);
		free(client);
		return NULL;
	}

	hash_str(hash, STATUS_BUF, client->token);
	client->hid = safe_strdup(hash);
	free(hash);

	// Trusted client does not trigger the splash page.
	if (is_trusted_mac(mac)) {
		client->fw_connection_state = FW_MARK_TRUSTED;
	} else {
		client->fw_connection_state = FW_MARK_PREAUTHENTICATED;
	}

	client->id = client_id;
	client->out_packet_limit = 0;
	client->inc_packet_limit = 0;

	debug(LOG_NOTICE, "Adding %s %s token %s to client list",
		client->ip, client->mac, client->token ? client->token : "none");

	if (prevclient == NULL) {
		firstclient = client;
	} else {
		prevclient->next = client;
	}

	client_id++;
	client_count++;

	return client;
}

/**
 *  Given an IP address, add a client corresponding to that IP to client list.
 *  Return a pointer to the new client list entry, or to an existing entry
 *  if one with the given IP already exists.
 *  Return NULL if no new client entry can be created.
 */
static int
client_dhcp_allocated(const char *ip)
{
	int rc;

	rc = dhcp_lease_check(ip);

	if (rc > 0) {
		debug(LOG_NOTICE, "IP not allocated by dhcp [%s]", ip);
		return 0;
	}

	return 1;
}

static t_client *
client_list_find_or_append(const char mac[], const char ip[])
{
	t_client *client;

	client = client_list_find(mac, ip);

	if (!client) {
		client = _client_list_append(mac, ip);
	} else {
		debug(LOG_INFO, "Client %s %s token %s already on client list", ip, mac, client->token);
		client_note_address(client, ip);
	}

	return client;
}

t_client *
client_list_add_client(const char mac[], const char ip[])
{
	if (!check_mac_format(mac)) {
		// Inappropriate format in MAC address
		debug(LOG_NOTICE, "Illegal MAC format [%s]", mac);
		return NULL;
	}

	if (!check_ip_format(ip)) {
		// Inappropriate format in IP address
		debug(LOG_NOTICE, "Illegal IP format [%s]", ip);
		return NULL;
	}

	// Caller holds the list lock. IPv6 addresses (SLAAC or DHCPv6) have no lease to check:
	// the MAC was found for the address in the neighbour table on the gateway interface.
	if (strchr(ip, ':') == NULL && !client_dhcp_allocated(ip)) {
		return NULL;
	}

	return client_list_find_or_append(mac, ip);
}

t_client *
client_list_add_client_pinned(const char mac[], const char ip[])
{
	t_client *client;

	if (!check_mac_format(mac)) {
		debug(LOG_NOTICE, "Illegal MAC format [%s]", mac);
		return NULL;
	}

	if (!check_ip_format(ip)) {
		debug(LOG_NOTICE, "Illegal IP format [%s]", ip);
		return NULL;
	}

	/* The dhcp check must run before the list lock is taken. IPv6 has no lease to check. */
	if (strchr(ip, ':') == NULL && !client_dhcp_allocated(ip)) {
		return NULL;
	}

	LOCK_CLIENT_LIST();
	client = client_list_find_or_append(mac, ip);

	if (client) {
		client->refcount++;
	}

	UNLOCK_CLIENT_LIST();
	return client;
}

/** Finds a client by its token, IP or MAC.
 * A found client is guaranteed to be unique.
 * @param ip IP we are looking for in the linked list
 * @param mac MAC we are looking for in the linked list
 * @return Pointer to the client, or NULL if not found
 */
t_client *
client_list_find_by_any(const char mac[], const char ip[], const char token[])
{
	t_client *client = NULL;

	if (!client && token) {
		client = client_list_find_by_token(token);
	}

	if (!client && ip) {
		client = client_list_find_by_ip(ip);
	}

	if (!client && mac) {
		client = client_list_find_by_mac(mac);
	}

	return client;
}

t_client *
client_list_find(const char mac[], const char ip[])
{
	t_client *ptr;

	(void)ip;
	ptr = firstclient;

	while (ptr) {
		if (!strcasecmp(ptr->mac, mac)) {
			return ptr;
		}

		ptr = ptr->next;
	}

	return NULL;
}

int
client_add_ip6(t_client *client, const char *ip6)
{
	struct in6_addr addr;
	char text[CLIENT_IP6_SIZE];
	int i;

	if (ip6 == NULL || inet_pton(AF_INET6, ip6, &addr) != 1) {
		return 0;
	}

	// fe80::/10 is link-local: never forwarded, so not kept
	if (addr.s6_addr[0] == 0xfe && (addr.s6_addr[1] & 0xc0) == 0x80) {
		return 0;
	}

	if (inet_ntop(AF_INET6, &addr, text, sizeof(text)) == NULL) {
		return 0;
	}

	for (i = 0; i < client->ip6_count; i++) {
		if (strcmp(client->ip6[i], text) == 0) {
			return 0;
		}
	}

	if (client->ip6_count == CLIENT_IP6_MAX) {
		// Drop the oldest: privacy addresses come and go
		memmove(client->ip6[0], client->ip6[1], sizeof(client->ip6[0]) * (CLIENT_IP6_MAX - 1));
		client->ip6_count--;
	}

	snprintf(client->ip6[client->ip6_count], sizeof(client->ip6[0]), "%s", text);
	client->ip6_count++;
	return 1;
}

int
client_note_address(t_client *client, const char *ip)
{
	struct in_addr addr4;

	if (ip == NULL) {
		return 0;
	}

	if (inet_pton(AF_INET, ip, &addr4) == 1) {
		if (strcmp(client->ip, ip) == 0) {
			return 0;
		}

		debug(LOG_INFO, "Client %s: IPv4 address is now %s (was %s)", client->mac, ip, client->ip);
		free(client->ip);
		client->ip = safe_strdup(ip);
		return CLIENT_ADDR_IP4_CHANGED;
	}

	if (client_add_ip6(client, ip)) {
		debug(LOG_INFO, "Client %s: IPv6 address %s added", client->mac, ip);
		return CLIENT_ADDR_IP6_NEW;
	}

	return 0;
}

int
client_has_address(const t_client *client, const char *ip)
{
	struct in6_addr want;
	struct in6_addr have;
	int i;

	if (ip == NULL || client->ip == NULL) {
		return 0;
	}

	if (strcmp(client->ip, ip) == 0) {
		return 1;
	}

	if (inet_pton(AF_INET6, ip, &want) != 1) {
		return 0;
	}

	for (i = 0; i < client->ip6_count; i++) {
		if (inet_pton(AF_INET6, client->ip6[i], &have) == 1 && memcmp(&want, &have, sizeof(want)) == 0) {
			return 1;
		}
	}

	return 0;
}

/**
 * Finds a client by its IP address. Returns NULL if
 * the client could not be found.
 * @return Pointer to the client, or NULL if not found
 */
t_client *
client_list_find_by_id(const unsigned id)
{
	t_client *ptr;

	ptr = firstclient;
	while (ptr) {
		if (ptr->id == id) {
			return ptr;
		}
		ptr = ptr->next;
	}

	return NULL;
}

/**
 * Finds a client by its IP address. Returns NULL if
 * the client could not be found.
 * @return Pointer to the client, or NULL if not found
 */
t_client *
client_list_find_by_ip(const char ip[])
{
	t_client *ptr;

	ptr = firstclient;

	while (ptr) {
		if (client_has_address(ptr, ip)) {
			return ptr;
		}

		ptr = ptr->next;
	}

	return NULL;
}

/**
 * Finds a client by its MAC address. Returns NULL if
 * the client could not be found.
 * @return Pointer to the client, or NULL if not found
 */
t_client *
client_list_find_by_mac(const char mac[])
{
	t_client *ptr;

	ptr = firstclient;
	while (ptr) {
		if (!strcasecmp(ptr->mac, mac)) {
			return ptr;
		}
		ptr = ptr->next;
	}

	return NULL;
}

/**
 * Finds a client by token. Returns NULL if
 * the client could not be found.
 * @return Pointer to the client, or NULL if not found
 */
t_client *
client_list_find_by_token(const char token[])
{
	t_client *ptr;
	char *rhid;
	char *rhidraw = NULL;
	char faskey[FASKEY_MAX_LEN + 1];

	ptr = firstclient;

	while (ptr) {
		//Check if token (tok) or hash_id (hid) mode
		if (strlen(token) > 8) {
			// hid mode
			rhidraw = safe_calloc(SMALL_BUF);
			config_fas_key(faskey, sizeof(faskey));
			safe_snprintf(rhidraw, SMALL_BUF, "%s%s", ptr->hid, faskey);
			crypto_wipe(faskey, sizeof(faskey));

			rhid = safe_calloc(SMALL_BUF);
			hash_str(rhid, SMALL_BUF, rhidraw);

			free(rhidraw);

			if (token && !strcmp(rhid, token)) {
				// rhid is valid
				free (rhid);
				return ptr;
			}

			free(rhid);

		} else {
			// tok mode
			if (token && !strcmp(ptr->token, token)) {
				// Token is valid
				return ptr;
			}
		}

		ptr = ptr->next;
	}

	return NULL;
}

/** @internal
 * @brief Frees the memory used by a t_client structure
 * This function frees the memory used by the t_client structure in the
 * proper order.
 * @param client Points to the client to be freed
 */
static void
_client_list_free_node(t_client *client)
{

	debug(LOG_DEBUG, "Freeing client node [ %lu ] [ %s ]", client, client->mac);

	// Remove any existing cidfile
	if (client->cid && client->cid[0] != '\0') {
		cid_remove(client->cid);
	}

	free(client->ip);
	free(client->mac);
	free(client->token);
	free(client->hid);
	free(client->cid);
	free(client->custom);
	free(client->client_type);

	if (client->cpi_query) {
		free(client->cpi_query);
	}

	debug(LOG_DEBUG, "Client node [ %lu ] freed", client);
	free(client);
}

/**
 * @brief Deletes a client from the client list
 *
 * Removes the specified client from the client list and then calls
 * the function _client_list_free_node to free the memory taken by the client.
 * @param client Points to the client to be deleted
 */
void
client_list_delete(t_client *client)
{
	t_client *ptr;

	ptr = firstclient;

	if (ptr == NULL) {
		debug(LOG_ERR, "Node list empty!");
		return;
	}

	if (ptr == client) {
		firstclient = ptr->next;
	} else {
		// Loop forward until we reach our point in the list.
		while (ptr->next != NULL && ptr->next != client) {
			ptr = ptr->next;
		}

		if (ptr->next == NULL) {
			debug(LOG_ERR, "Node to delete could not be found.");
			return;
		}

		ptr->next = client->next;
	}

	client->next = NULL;
	client_count--;
	debug(LOG_NOTICE, "Deleting %s %s token %s from client list",
		client->ip, client->mac, client->token ? client->token : "none");

	/* An HTTP request may still be reading this node. Free it on unpin. */
	if (client->refcount > 0) {
		client->dead = 1;
		debug(LOG_DEBUG, "Client %s is in use; freeing it when the request finishes", client->ip);
		return;
	}

	_client_list_free_node(client);
}

void
client_list_unpin(t_client *client)
{
	if (client == NULL) {
		return;
	}

	LOCK_CLIENT_LIST();

	if (client->refcount > 0) {
		client->refcount--;
	}

	if (client->dead && client->refcount == 0) {
		_client_list_free_node(client);
	}

	UNLOCK_CLIENT_LIST();
}
