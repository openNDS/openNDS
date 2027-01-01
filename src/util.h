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

/** @file util.h
    @brief Misc utility functions
    @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _UTIL_H_
#define _UTIL_H_

#include <sys/types.h>

#define MIN(X, Y) (((X) < (Y)) ? (X) : (Y))
#define MAX(X, Y) (((X) > (Y)) ? (X) : (Y))

/* @brief Execute a shell command */
int execute(const char fmt[], ...);
int execute_ret(char* msg, int msg_len, const char fmt[], ...);
int execute_ret_url_encoded(char* msg, int msg_len, const char *cmd);

/* @brief Check heartbeat */
int check_heartbeat();

/* @brief Get Option from Config */
int get_option_from_config(char* msg, int msg_len, const char *option);

/* @brief Get List from Config */
int get_list_from_config(char* msg, int msg_len, const char *list);

/* @brief Get IP address of an interface */
char *get_iface_ip(const char ifname[], int ip6);

/* @brief Check a network interface (return 1 if true) */
int iface_exists(const char ifname[]);
int iface_is_bridge(const char ifname[]);
int iface_is_vlan(const char ifname[]);

/* @brief Get the first IPv4 address of an interface (return 1 if found) */
int get_iface_ipv4(const char ifname[], char *addr, size_t addr_len);

/* @brief List the bridges that have an IPv4 address */
void get_gateway_candidates(char *buf, size_t buf_len);

/* @brief Get MAC address of an interface */
char *get_iface_mac(const char ifname[]);

/* @brief Online/offline checking */
int check_routing(int watchdog);

/* @brief Format a time_t value to 'Fri Jul 27 18:52:22 2018' */
char *format_time(time_t time, char buf[64]);

/* @brief Check if the address is a valid IPv4 or IPv6 address */
int is_addr(const char* addr);

/* @brief Returns System Uptime in seconds */
time_t get_system_uptime();

/* @brief Returns the hash of a string */
int hash_str(char *buf, int hash_len, const char *src);

// @brief Start "opennds download" in the background for the remote images and files of a themespec or status page script
int download_remotes(int refresh);

// @brief With prefetch_resources 1, start "opennds download_brand" in the background for the brand pictures given as http(s) addresses.
// refresh 1 downloads them again; 0 downloads only what is missing, trying again after 1, 2, 5, then every 15 minutes
int download_brand_pictures(int refresh);

/* Collect background children recorded by download_remotes. Safe to call from the SIGCHLD handler. */
void reap_registered_children(void);

// @brief takes the control lock (the ndsctl.lock file), shared with the opennds CLI and ndsctl
int control_lock();

// @brief releases the control lock
void control_unlock();


// @brief count substrings
int count_substrings(char* string, char* substring);


// @brief Write the ndsinfo file for themespecs and scripts. Exits if it cannot.
void write_ndsinfo(void);

/* Client data (cid) files, read by themespecs and BinAuth. Each value is
 * written in single quotes, so it is data when the file is sourced.
 */
int cid_remove(const char *cid);
int cid_set(const char *cid, const char *name, const char *value);
int cid_parse(const char *cid, const char *list);

// @brief Append a line to ndslog.log (or another log in the log directory), as write_log did
int write_ndslog(const char *logname, const char *text, int date_inhibit);

// @brief Start a program in the background. The SIGCHLD handler collects it.
int spawn_background(char *const argv[]);

/** @brief As spawn_background, and started (if not NULL) gets the pid, or 0 if it was not started */
int spawn_background_pid(char *const argv[], pid_t *started);

/** @brief Is this pid, started by spawn_background_pid, still running (not yet collected)? Returns 1 or 0. */
int reap_pending(pid_t pid);

/* @brief Returns the client local interface,
 * meshnode mac address (null if mesh not present) and
 * local mesh interface (null if mesh not present)
 */
int get_client_interface(char* clientif, int clientif_len, const char *climac);
int get_client_address(const char *key, char *out, size_t out_size);
int get_interface_by_ip(const char *ip, char *ifname, size_t ifname_size);

/** @brief Is mac currently active on the gateway interface?
 *
 * 1 if the neighbour table has an IPv4 or IPv6 entry for mac in a usable
 * state (not FAILED, INCOMPLETE or PROBE; the same as get_client_address)
 * and that address is reached via the gateway interface. ip and found_mac
 * (if not NULL) receive the address and MAC. A DHCP lease is not required.
 */
int client_active_on_gateway(const char *mac, char *ip, size_t ip_size, char *found_mac, size_t mac_size);

int dhcp_lease_check(const char *key);
int dhcp_lease_client(const char *ip, const char *mac);
void mac_without_colons(const char *mac, char *out, size_t out_size);

/*
 * @brief Mallocs and returns opennds uptime string
 */
char *get_uptime_string(char buf[64]);

/*
 * @brief Hashes the running and installed daemon binary once, at daemon start, for the status
 */
void status_identity_init(void);

/*
 * @brief Writes the status of the opennds process as JSON
 */
void control_status(FILE *fp);

/*
 * @brief Writes the status of the opennds process as a human-readable table
 */
void control_status_table(FILE *fp);

/*
 * @brief Writes a short summary of the status of the opennds process
 */
void control_status_table_short(FILE *fp);

/*
 * @brief Writes the client list, or one client, as JSON
 */
void control_clients(FILE *fp, const char *arg);

/*
 * @brief Writes the client list, or one client, as JSON, with a deprecation warning
 */
void control_json(FILE *fp, const char *arg);

/** @brief cheap random */
unsigned short rand16(void);

/*
 * @brief Maximum <host>:<port> length (IPv6)
 * - INET6_ADDRSTRLEN: 46 (45 chars + term. Null byte)
 * - square brackets around IPv6 address: 2 ('[' and ']')
 * - port separator character: 1 (':')
 * - max port number: 5 (2^16 = 65536)
 * Total: 54 chars
 **/
#define MAX_HOSTPORTLEN ( INET6_ADDRSTRLEN + sizeof("[]:65536")-1 )

/*
 * @brief Is the given semantic version outdated?
 **/
int semver_is_outdated(const char *version, const char *min_version);

#endif /* _UTIL_H_ */
