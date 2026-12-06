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

/** @file client_list.h
    @brief Client List functions
    @author Copyright (C) 2004 Alexandre Carmel-Veilleux <acv@acv.ca>
    @author Copyright (C) 2007 Paul Kube <nodogsplash@kokoro.ucsd.edu>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _CLIENT_LIST_H_
#define _CLIENT_LIST_H_

/** Counters struct for a client's bandwidth usage (in bytes)
 */
typedef struct _t_counters {
	unsigned long long int incoming;		/**< @brief Incoming bytes total */
	unsigned long long int incoming_previous;	/**< @brief Incoming bytes previous */
	unsigned long long int outgoing;		/**< @brief Outgoing bytes total */
	unsigned long long int outgoing_previous;	/**< @brief Outgoing bytes previous */
	unsigned long long int inpackets;		/**< @brief Incoming packets total */
	unsigned long long int inpackets_previous;	/**< @brief Incoming packets previous */
	unsigned long long int outpackets;		/**< @brief Outgoing packets total */
	unsigned long long int outpackets_previous;	/**< @brief Outgoing packets previous */
	unsigned long long int in_window_start;	/**< @brief Incoming bytes total at rate check window start */
	unsigned long long int out_window_start;	/**< @brief Outgoing bytes total at rate check window start */
	time_t last_updated;				/**< @brief Last update of the counters */
} t_counters;

/** @brief The most IPv6 addresses kept for one client; when full, the oldest is dropped */
#define CLIENT_IP6_MAX 8

/** @brief Room for one IPv6 address as text */
#define CLIENT_IP6_SIZE 46

/** @brief client_note_address: the client's IPv4 address has changed (or it now has one) */
#define CLIENT_ADDR_IP4_CHANGED 1

/** @brief client_note_address: a new IPv6 address was added */
#define CLIENT_ADDR_IP6_NEW 2

/** Client node for the connected client linked list.
 */
typedef struct _t_client {
	struct _t_client *next;				/**< @brief Pointer to the next client */
	char *ip;					/**< @brief Client IPv4 address, or its first IPv6 address until it has an IPv4 one */
	char ip6[CLIENT_IP6_MAX][CLIENT_IP6_SIZE];	/**< @brief The client's global and ULA IPv6 addresses, oldest first */
	int ip6_count;					/**< @brief How many of ip6 are in use */
	char *mac;					/**< @brief Client MAC address */
	char *token;					/**< @brief Client token */
	char *hid;					/**< @brief Client hid */
	char *cid;					/**< @brief Client cid */
	char *custom;					/**< @brief Client custom string sent from FAS and sent to BinAuth */
	char *client_type;				/**< @brief Client type, cpd (cpd_can), rfc8910-cpi (cpi_url) or rfc8908-cpi (cpi_api)  */
	char *cpi_query;				/**< @brief RFC8910-cpi query string  */
	char lang[32];					/**< @brief Language chosen on the pages, or "" */
	char origin_url[512];				/**< @brief Where the client was going before the portal (welcome page link), or "" */
	unsigned int fw_connection_state;		/**< @brief Client Connection state in the firewall */
	time_t session_start;				/**< @brief Actual Time the client was authenticated */
	time_t window_start;				/**< @brief Actual Time the client rate check window begins */
	time_t session_end;				/**< @brief Scheduled Time the client will be deauthenticated */
	int session_end_explicit;			/**< @brief 1 if ndsctl auth gave a duration, binauth must not replace it */
	int idle_timeout;				/**< @brief Minutes this authenticated client may be idle, 0 for the authidletimeout option */
	int restored;					/**< @brief 1 while a saved session is restored: its own limits are kept */
	t_counters counters;				/**< @brief Counters for input/output of the client. */
	int window_counter;				/**< @brief Rate Check Window counter */
	int rate_exceeded;				/**< @brief Rate Exceeded Check flag */
	int initial_loop;				/**< @brief Check client initial loop flag */
	int upload_limiting;				/**< @brief Limiting status flag */
	int download_limiting;				/**< @brief Limiting status flag */
	unsigned long long int upload_rate;		/**< @brief Client Upload rate limit, kb/s */
	unsigned long long int download_rate;		/**< @brief Client Download rate limit, kb/s */
	unsigned long long int uprate;			/**< @brief Current Client Upload rate, kb/s */
	unsigned long long int downrate;		/**< @brief Client Download rate, kb/s */
	unsigned long long int upload_quota;		/**< @brief Client Upload quota, kB */
	unsigned long long int download_quota;		/**< @brief Client Download quota, kB */
	unsigned long long int download_bucket_size;	/**< @brief Client Download Bucket size, packets */
	unsigned long long int upload_bucket_size;	/**< @brief Client Upload Bucket size, packets */
	unsigned long long int inc_packet_limit;	/**< @brief Incoming packet limit */
	unsigned long long int out_packet_limit;	/**< @brief Outgoing packet limit */
	int offload_skip;				/**< @brief 1 if the client is in the ndsftSKIP sets, so its flows are not offloaded */
	unsigned id;
	unsigned int refcount;				/**< @brief Requests currently using this node */
	int dead;					/**< @brief Unlinked; free when refcount reaches 0 */
} t_client;

/** @brief Get the first element of the list of connected clients
 */
t_client *client_get_first_client(void);

/** @brief Initializes the client list */
void client_list_init(void);

/** @brief Returns number of clients currently on client list */
int get_client_list_length();

/** @brief Adds a new client to the client list */
t_client *client_list_add_client(const char mac[], const char ip[]);

/** @brief Finds a client by its MAC, IP or token */
t_client *client_list_find_by_any(const char mac[], const char ip[], const char token[]);

/** @brief Finds a client by its MAC (one record per MAC; ip is not used to match) */
t_client * client_list_find(const char mac[], const char ip[]);

/** @brief Add an IPv6 address to a client (link-local and known ones are left out). Returns 1 if added, 0 if not. */
int client_add_ip6(t_client *client, const char *ip6);

/** @brief Note an address a request from this client came from
 *
 * A new IPv4 address replaces ip (as does the first IPv4 address of a client
 * known by IPv6 until now); a new IPv6 address is added to ip6.
 * Returns 0, CLIENT_ADDR_IP4_CHANGED or CLIENT_ADDR_IP6_NEW.
 */
int client_note_address(t_client *client, const char *ip);

/** @brief 1 if ip is the client's IPv4 address or one of its IPv6 addresses, however it is written */
int client_has_address(const t_client *client, const char *ip);

/** @brief Finds a client by its client id */
t_client * client_list_find_by_id(const unsigned id);

/** @brief Finds a client only by its IP */
t_client *client_list_find_by_ip(const char ip[]); /* needed by firewall.c, auth.c * and ndsctl_thread.c */

/** @brief Finds a client only by its MAC */
t_client *client_list_find_by_mac(const char mac[]); /* needed by ndsctl_thread.c */

/** @brief Finds a client by its token */
t_client *client_list_find_by_token(const char token[]);

/** @brief Deletes a client from the client list */
void client_list_delete(t_client *client);

/** @brief Drop one request reference. Frees the node if it was deleted while in use. */
void client_list_unpin(t_client *client);

/** @brief Add a client, taking the list lock only around the insert. The returned node is pinned. */
t_client *client_list_add_client_pinned(const char mac[], const char ip[]);

#define LOCK_CLIENT_LIST() do { \
	debug(LOG_DEBUG, "Locking client list"); \
	pthread_mutex_lock(&client_list_mutex); \
	debug(LOG_DEBUG, "Client list locked"); \
} while (0)

#define UNLOCK_CLIENT_LIST() do { \
	debug(LOG_DEBUG, "Unlocking client list"); \
	pthread_mutex_unlock(&client_list_mutex); \
	debug(LOG_DEBUG, "Client list unlocked"); \
} while (0)

extern pthread_mutex_t client_list_mutex;

#endif /* _CLIENT_LIST_H_ */
