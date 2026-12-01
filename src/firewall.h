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

/** @file firewall.h
    @brief Firewall nftables functions
    @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
    @author Copyright (C) 2007 Paul Kube <nodogsplash@kokoro.ucsd.edu>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _FIREWALL_H_
#define _FIREWALL_H_

#include "auth.h"
#include "client_list.h"



/** Used to mark packets, and characterize client state.  Unmarked packets are considered 'preauthenticated' */
extern unsigned int  FW_MARK_PREAUTHENTICATED;	/**< @brief 0: Actually not used as a packet mark */
extern unsigned int  FW_MARK_AUTHENTICATED;	/**< @brief The client is authenticated */
extern unsigned int  FW_MARK_AUTH_BLOCKED;	/**< @brief The client is authenticated but blocked */
extern unsigned int  FW_MARK_TRUSTED;		/**< @brief The client is trusted */
extern unsigned int  FW_MARK_MASK;		/**< @brief nftables mask: bitwise or of the others */


/** @brief Initialize the firewall */
int firewall_init(void);

/** @brief Destroy the firewall */
int firewall_destroy(void);

/** @brief Build the portal redirect chain again, for a new gateway IPv6 address */
int fw_redirect_update(void);

/** @brief Add (allow 1) or remove (allow 0) the users_to_router rule in fw4 */
int fw_users_to_router(int allow);

/** @brief Set up the walled garden and block list sets, filled by dnsmasq-full */
void fw_fqdn_sets_setup(void);

/** @brief The thread that puts back the openNDS table and the users_to_router rule if they go */
void *thread_fw_check(void *arg);

/** @brief Add or remove automatic users_to_router rules (a FAS on this router, apmond) if they have changed. Run every checkinterval. */
void fw_auto_rules_refresh(void);

/** @brief Update the flowtable devices from the upstream status */
void firewall_flowtable_update(const char *status);

/** @brief Define the access of a specific client */
int firewall_authenticate(t_client *client);
int firewall_deauthenticate(t_client *client);

/** @brief Enable/Disable Upload Rate Limiting of a specific client */
int firewall_upload_ratelimit_enable(t_client *client, int enable);

/** @brief Enable/Disable Download Rate Limiting of a specific client */
int firewall_download_ratelimit_enable(t_client *client, int enable);

/** @brief A logged in client's request came from a new address: update its rules (list locked) */
int firewall_client_address(t_client *client, int change, const char *ip);

/** @brief Learn the clients' IPv6 addresses from the neighbour table (list locked). Returns the number added. */
int firewall_learn_ip6(void);

/** @brief Stop or allow flowtable offload of a specific client, depending on its rate limits and quotas */
int firewall_offload_update(t_client *client);


/** @brief Return the total download usage in bytes */
unsigned long long int firewall_total_download();

/** @brief Return the total upload usage in bytes */
unsigned long long int firewall_total_upload();

/** @brief All counters in the client list */
int firewall_counters_update(void);

/** @brief Return a string representing a connection state */
const char *fw_connection_state_as_string(int mark);

int firewall_trust_mac(const char mac[]);
int firewall_untrust_mac(const char mac[]);

#endif /* _FIREWALL_H_ */
