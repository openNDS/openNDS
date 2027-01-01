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

/**
  @file util.c
  @brief Misc utility functions
  @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
  @author Copyright (C) 2006 Benoit Grégoire <bock@step.polymtl.ca>
  @author Copyright (C) 2008 Paul Kube <nodogsplash@kokoro.ucsd.edu>
  @author Copyright (C) 2021 control_lock() and control_unlock() based on code by Linus Lüssing <ll@simonwunderlich.de>
  @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>

 */

#define _GNU_SOURCE

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <syslog.h>
#include <errno.h>
#include <pthread.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <ifaddrs.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>

#if defined(__NetBSD__)
#include <sys/socket.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <util.h>
#endif

#ifdef __linux__
#include <netinet/in.h>
#include <net/if.h>
#endif

#include <string.h>
#include <pthread.h>
#include <netdb.h>
#include <microhttpd.h>

#include "common.h"
#include "enrol.h"
#include "client_list.h"
#include "safe.h"
#include "util.h"
#include "portal.h"
#include "conf.h"
#include "debug.h"
#include "firewall.h"
#include "http_microhttpd_utils.h"
#include "http_microhttpd.h"
#include "json_fmt.h"
#include "email.h"
#include "lib/crypto.h"
#include "lib/cfg.h"
#include "lib/ident.h"
#include "lib/labelmac.h"
#include "lib/net.h"
#include "lib/clientif.h"
#include "lib/spawn.h"
#include "lib/log.h"
#include "lib/session.h"
#include "lib/ct.h"
#include "lib/brand.h"
#include "lib/pages.h"

/* wait_for_interface: 30 tries, 2 seconds apart */
#define IFACE_WAIT_TRIES 30
#define IFACE_WAIT_SECONDS 2

/* The longest the flowtable update in libopennds.sh may take */

// Defined in main.c
extern time_t started_time;

// Defined in clientlist.c
extern pthread_mutex_t client_list_mutex;
extern pthread_mutex_t config_mutex;

// Defined in auth.c
extern unsigned int authenticated_since_start;

// Defined in main.c
extern int created_httpd_threads;
extern int current_httpd_threads;

int count_substrings(char* string, char* substring) {
	int idx;
	int len1;
	int len2;
	int numsubs = 0;

	len1 = strlen(string);
	len2 = strlen(substring);

	for(idx = 0; idx < len1 - len2 + 1; idx++) {
		if(strstr(string + idx, substring) == string + idx) {
			numsubs++;
			idx = idx + len2 -1;
		}
	}

	return numsubs;
}


void write_ndsinfo(void)
{
	s_config *config = config_get_config();
	int rc = 0;

	if (session_cid_remove(config->tmpfsmountpoint, SESSION_NDSINFO) != 0) {
		rc = -1;
	}

	if (rc == 0) {
		rc = session_cid_set(config->tmpfsmountpoint, SESSION_NDSINFO, "tmpfsmountpoint", config->tmpfsmountpoint);
	}

	if (rc == 0) {
		rc = session_cid_set(config->tmpfsmountpoint, SESSION_NDSINFO, "gatewaynamehtml", config->http_encoded_gw_name);
	}

	if (rc == 0) {
		rc = session_cid_set(config->tmpfsmountpoint, SESSION_NDSINFO, "gatewayaddress", config->gw_ip);
	}

	if (rc == 0) {
		rc = session_cid_set(config->tmpfsmountpoint, SESSION_NDSINFO, "gatewayfqdn", config->gw_fqdn);
	}

	if (rc == 0) {
		rc = session_cid_set(config->tmpfsmountpoint, SESSION_NDSINFO, "version", VERSION);
	}

	if (rc != 0) {
		debug(LOG_ERR, "Unable to write ndsinfo, exiting ...");
		exit(1);
	}
}

int cid_remove(const char *cid)
{
	s_config *config = config_get_config();

	if (session_cid_remove(config->tmpfsmountpoint, cid) != 0) {
		debug(LOG_INFO, "Failed to remove client info [%s]", cid);
		return -1;
	}

	return 0;
}

int cid_set(const char *cid, const char *name, const char *value)
{
	s_config *config = config_get_config();

	if (value == NULL) {
		value = "";
	}

	if (session_cid_set(config->tmpfsmountpoint, cid, name, value) != 0) {
		debug(LOG_INFO, "Failed to write client info [%s] to [%s]", name, cid);
		return -1;
	}

	return 0;
}

int cid_parse(const char *cid, const char *list)
{
	s_config *config = config_get_config();

	if (session_cid_parse(config->tmpfsmountpoint, cid, list) != 0) {
		debug(LOG_INFO, "Failed to write client info list to [%s]", cid);
		return -1;
	}

	return 0;
}

int write_ndslog(const char *logname, const char *text, int date_inhibit)
{
	s_config *config = config_get_config();
	struct log_place place;
	int rc;

	place.mounts = "/proc/mounts";
	place.tmpfs = config->tmpfsmountpoint;
	place.log_mountpoint = config->log_mountpoint;
	place.max_entries = (long long)config->max_log_entries;

	rc = log_write(&place, logname, text, date_inhibit, time(NULL));

	if (rc == LOG_WRITE_NOT_MOUNTED) {
		debug(LOG_ERR, "Log location is NOT a mountpoint - logs would fill storage space - logging disabled");
	} else if (rc == LOG_WRITE_TOO_BIG) {
		debug(LOG_ERR, "Log file too big, please archive contents and reduce max_log_entries");
	} else if (rc != LOG_WRITE_DONE) {
		debug(LOG_ERR, "Unable to write to the log");
	}

	return rc;
}

/* The name gatewayroute pinged as a last resort: fasremotefqdn if set, otherwise one.one.one.one */
static const char *upstream_ping_name(void)
{
	s_config *config = config_get_config();

	if (config->fas_remotefqdn == NULL || strcmp(config->fas_remotefqdn, "disabled") == 0) {
		return "";
	}

	return config->fas_remotefqdn;
}

int check_routing(int watchdog)
{
	// Check routing configuration
	char *rtest;
	char rtr_fail[] = "-";
	char rtr_offline[] = "offline";
	char rtr_online[] = "online";
	int online_count;
	int offline_count;
	s_config *config = config_get_config();

	rtest = safe_calloc(SMALL_BUF);

	if (net_gateway_status(config->gw_interface, upstream_ping_name(), rtest, SMALL_BUF) == 0) {
		firewall_flowtable_update(rtest);
		online_count = count_substrings(rtest, rtr_online);
		offline_count = count_substrings(rtest, rtr_offline);


		if (strcmp(rtest, rtr_fail) == 0) {
			debug(LOG_ERR, "Routing configuration is not valid for openNDS, exiting ...");
			exit(1);
		} else {

			if (watchdog == 0) {
				debug(LOG_NOTICE, "Number of Upstream gateway(s) [ %d ]", (online_count + offline_count));
			}

			if (offline_count > 0) {
				// An upstream gateway is offline
				if (online_count == config->online_status) {
					// no change since last time so issue warning
					debug(LOG_WARNING, "Upstream gateway(s) [ %s ]", rtest);

				} else if (online_count > config->online_status) {
					// an interface came online
					debug(LOG_NOTICE, "Upstream gateway(s) [ %s ]", rtest);
					config->online_status = online_count;

				} else if (online_count < config->online_status) {
					// an interface went offline
					debug(LOG_WARNING, "Upstream gateway(s) [ %s ]", rtest);
					config->online_status = online_count;
				}
			} else {

				if (online_count > config->online_status) {
					// an interface came online
					debug(LOG_NOTICE, "Upstream gateway(s) [ %s ]", rtest);
				}

				config->online_status = online_count;
			}
		}

		if (config->ext_gateway) {
			free (config->ext_gateway);
		}

		config->ext_gateway = safe_strdup(rtest);
		free (rtest);
		debug(LOG_DEBUG, "Online Status [ %d ]", config->online_status);
		return config->online_status;
	} else {
		debug(LOG_ERR, "Unable to get routing configuration, retrying later ...");
		config->online_status = 0;
		free (rtest);

		return config->online_status;
	}
}


/* lockf() does not keep threads of the same process apart, and BinAuth can run in
 * the web server and client check threads at the same time. They share one lock:
 * the first one in takes it, the last one out releases it.
 */
static pthread_mutex_t control_lock_mutex = PTHREAD_MUTEX_INITIALIZER;
static int control_lock_count = 0;

static int control_lockfile_lock(void)
{
	char *lockfile;
	s_config *config = config_get_config();

	// Open or create the lock file
	safe_asprintf(&lockfile, "%s/ndsctl.lock", config->tmpfsmountpoint);
	config->lockfd = open(lockfile, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);

	if (config->lockfd < 0) {
		debug(LOG_ERR, "CRITICAL ERROR - Unable to open [%s]", lockfile);
		free(lockfile);
		return 5;
	}

	if (lockf(config->lockfd, F_TLOCK, 0) == 0) {
		free(lockfile);
		return 0;
	} else {

		if (errno != EACCES && errno != EAGAIN) {
			// persistent error
			debug(LOG_ERR, "CRITICAL ERROR - Unable to create lock on [%s]", lockfile);
			free(lockfile);
			close(config->lockfd);
			return 6;
		}

		debug(LOG_ERR, "The control lock is held by another process");
		free(lockfile);
		close(config->lockfd);
		return 4;
	}
}

int control_lock()
{
	int ret = 0;

	pthread_mutex_lock(&control_lock_mutex);

	if (control_lock_count == 0) {
		ret = control_lockfile_lock();
	}

	if (ret == 0) {
		control_lock_count++;
	}

	pthread_mutex_unlock(&control_lock_mutex);
	return ret;
}

void control_unlock()
{
	s_config *config = config_get_config();

	pthread_mutex_lock(&control_lock_mutex);
	control_lock_count--;

	if (control_lock_count > 0) {
		pthread_mutex_unlock(&control_lock_mutex);
		return;
	}

	if (lockf(config->lockfd, F_ULOCK, 0) < 0) {
		debug(LOG_ERR, "Unable to release the control lock");
	}

	close(config->lockfd);
	pthread_mutex_unlock(&control_lock_mutex);
}


/* Pids the SIGCHLD handler may collect. It must not waitpid(-1): another thread
 * may be blocked in waitpid for a command of its own.
 */
#define REAP_SLOTS 16
static volatile sig_atomic_t reap_pids[REAP_SLOTS];
static pthread_mutex_t reap_mutex = PTHREAD_MUTEX_INITIALIZER;

void reap_registered_children(void)
{
	int i;
	int saved_errno = errno;

	for (i = 0; i < REAP_SLOTS; i++) {
		pid_t pid = (pid_t)reap_pids[i];

		if (pid > 0) {
			pid_t got = waitpid(pid, NULL, WNOHANG);

			if (got == pid || (got < 0 && errno == ECHILD)) {
				/* Drop the slot only when it still holds this pid. */
				if (reap_pids[i] == (sig_atomic_t)pid) {
					reap_pids[i] = 0;
				}
			}
		}
	}

	errno = saved_errno;
}

static int reap_register(pid_t pid)
{
	int i;

	if (pid <= 0) {
		return -1;
	}

	pthread_mutex_lock(&reap_mutex);

	for (i = 0; i < REAP_SLOTS; i++) {
		if (reap_pids[i] == 0) {
			reap_pids[i] = (sig_atomic_t)pid;
			pthread_mutex_unlock(&reap_mutex);
			return 0;
		}
	}

	pthread_mutex_unlock(&reap_mutex);
	return -1;
}

int spawn_background(char *const argv[])
{
	return spawn_background_pid(argv, NULL);
}

int spawn_background_pid(char *const argv[], pid_t *started)
{
	pid_t pid = 0;
	posix_spawn_file_actions_t actions;
	sigset_t block_chld;
	sigset_t oldset;
	int blocked = 0;
	int rc;

	rc = posix_spawn_file_actions_init(&actions);

	if (rc != 0) {
		return -1;
	}

	// The child must be registered before the SIGCHLD handler can see it exit
	sigemptyset(&block_chld);
	sigaddset(&block_chld, SIGCHLD);

	if (pthread_sigmask(SIG_BLOCK, &block_chld, &oldset) == 0) {
		blocked = 1;
	}

	if (posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) != 0) {
		rc = -1;
	}

	if (rc == 0 && posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) != 0) {
		rc = -1;
	}

	if (rc == 0 && posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) != 0) {
		rc = -1;
	}

	if (rc == 0 && posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ) != 0) {
		rc = -1;
	}

	posix_spawn_file_actions_destroy(&actions);

	if (rc == 0) {
		if (reap_register(pid) != 0) {
			pid_t waited;

			do {
				waited = waitpid(pid, NULL, 0);
			} while (waited < 0 && errno == EINTR);
		} else {
			// The child may already have exited before its pid was recorded
			reap_registered_children();
		}
	}

	if (blocked) {
		pthread_sigmask(SIG_SETMASK, &oldset, NULL);
	}

	if (started != NULL) {
		*started = rc == 0 ? pid : 0;
	}

	return rc;
}

/* Is pid still waiting to be collected by the SIGCHLD handler? */
int reap_pending(pid_t pid)
{
	int i;

	if (pid <= 0) {
		return 0;
	}

	for (i = 0; i < REAP_SLOTS; i++) {
		if ((pid_t)reap_pids[i] == pid) {
			return 1;
		}
	}

	return 0;
}

int download_remotes(int refresh)
{
	s_config *config = config_get_config();
	char refresh_arg[16];
	char *argv[4];

	// Only a themespec or a custom status page script uses the remote images and files
	if ((config->themespec_path == NULL || config->themespec_path[0] == '\0') && portal_builtin_status()) {
		return 0;
	}

	if ((config->custom_images == NULL || config->custom_images[0] == '\0')
			&& (config->custom_files == NULL || config->custom_files[0] == '\0')) {
		return 0;
	}

	if (refresh == 0) {
		debug(LOG_DEBUG, "Background check of the remote images and files");
	} else {
		debug(LOG_DEBUG, "Background refresh of the remote images and files");
	}

	if (config->online_status > 0) {
		snprintf(refresh_arg, sizeof(refresh_arg), "%d", refresh);
		argv[0] = "/usr/bin/opennds";
		argv[1] = "download";
		argv[2] = refresh_arg;
		argv[3] = NULL;

		if (spawn_background(argv) != 0) {
			debug(LOG_DEBUG, "Cannot download remotes - failed to start");
		}
	} else {
		debug(LOG_DEBUG, "Cannot download remotes - upstream gateway(s) are offline");
	}

	return 0;
}

/* Minutes to wait before trying again to download a missing brand picture: 1, 2, 5, then every 15 */
static const int BRAND_RETRY_MINUTES[] = { 1, 2, 5, 15 };
#define BRAND_RETRY_STEPS ((int)(sizeof(BRAND_RETRY_MINUTES) / sizeof(BRAND_RETRY_MINUTES[0])))

static time_t brand_next_try = 0;
static int brand_tries = 0;

/* 1 if a brand picture option is an http(s) address with no good downloaded copy, 0 if not */
static int brand_missing(const char *cache_dir, const char *value, const char *name)
{
	char file[64];

	if (value == NULL || !pages_link_ok(value)) {
		return 0;
	}

	if (brand_cached(cache_dir, name, value, file, sizeof(file))) {
		return 0;
	}

	return 1;
}

int download_brand_pictures(int refresh)
{
	s_config *config = config_get_config();
	char cache_dir[256];
	char refresh_arg[16];
	char *argv[4];
	time_t now = time(NULL);
	int step;
	int missing;

	if (!config->prefetch_resources) {
		return 0;
	}

	snprintf(cache_dir, sizeof(cache_dir), "%s/%s", config->tmpfsmountpoint, BRAND_CACHE_DIR);
	missing = brand_missing(cache_dir, config->brand_logo, "logo");
	missing += brand_missing(cache_dir, config->brand_banner, "banner");
	missing += brand_missing(cache_dir, config->brand_background_image, "background");

	if (refresh == 0) {
		if (missing == 0) {
			brand_tries = 0;
			return 0;
		}

		if (now < brand_next_try) {
			return 0;
		}
	} else if (!pages_link_ok(config->brand_logo) && !pages_link_ok(config->brand_banner)
			&& !pages_link_ok(config->brand_background_image)) {
		return 0;
	}

	if (config->online_status <= 0) {
		debug(LOG_DEBUG, "Cannot download the brand pictures - upstream gateway(s) are offline");
		return 0;
	}

	debug(LOG_DEBUG, "Background download of the brand pictures (refresh %d, missing %d)", refresh, missing);
	snprintf(refresh_arg, sizeof(refresh_arg), "%d", refresh);
	argv[0] = "/usr/bin/opennds";
	argv[1] = "download_brand";
	argv[2] = refresh_arg;
	argv[3] = NULL;

	if (spawn_background(argv) != 0) {
		debug(LOG_DEBUG, "Cannot download the brand pictures - failed to start");
	}

	// The next try for a picture still missing: 1, 2, 5, then every 15 minutes
	step = brand_tries;

	if (step >= BRAND_RETRY_STEPS) {
		step = BRAND_RETRY_STEPS - 1;
	}

	brand_next_try = now + 60 * BRAND_RETRY_MINUTES[step];

	if (missing > 0) {
		brand_tries++;
	}

	return 0;
}

/* Is another openNDS running? Its heartbeat is newer than checkinterval.
 * A heartbeat that is too old gets five more seconds, as the watchdog may
 * be busy. Returns 0 if it is alive, 1 if not.
 */
int check_heartbeat()
{
	char tmpfs[64];
	char value[16];
	long long checkinterval = 15;
	long long age;
	int tic;

	if (log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs)) != 0) {
		return 1;
	}

	if (cfg_get_option("opennds", "opennds", "checkinterval", value, sizeof(value)) == 0 && atoll(value) > 0) {
		checkinterval = atoll(value);
	}

	for (tic = 0; tic < 5; tic++) {
		age = session_heartbeat_age(tmpfs, time(NULL));

		if (age < 0) {
			return 1;
		}

		if (age <= checkinterval) {
			return 0;
		}

		sleep(1);
	}

	return 1;
}

/* Read an option of the opennds config through libuci (cfg_legacy_option),
 * urlencoded as libopennds.sh get_option_from_config gave it. An unset
 * option, or a config that cannot be read, gives "" so the default is
 * used, as in v11.
 */
int get_option_from_config(char* msg, int msg_len, const char *option)
{
	if (msg_len <= 0) {
		return -1;
	}

	if (cfg_legacy_option(option, msg, (size_t)msg_len) != 0) {
		openlog ("opennds", LOG_CONS | LOG_PID | LOG_NDELAY, LOG_DAEMON);
		syslog (LOG_ERR, "Failed to get option [%s] - unreadable config or value too long, using the default\n", option);
		closelog ();
		msg[0] = '\0';
	}

	return 0;
}


/* Read a list of the opennds config through libuci (cfg_legacy_list):
 * urlencoded values separated by spaces, as libopennds.sh get_list_from_config gave it.
 */
int get_list_from_config(char* msg, int msg_len, const char *list)
{
	if (msg_len <= 0) {
		return -1;
	}

	if (cfg_legacy_list(list, 0, msg, (size_t)msg_len) != 0) {
		debug(LOG_INFO, "Failed to get list [%s] - unreadable config or list too long", list);
		msg[0] = '\0';
	}

	return 0;
}

/* The client's zone as the clientif string: from apmond if it runs here, otherwise
 * the gatewayinterface (lib/clientif.c). get_client_interface.sh is no longer used.
 */
int get_client_interface(char* clientif, int clientif_len, const char *climac)
{
	s_config *config = config_get_config();

	if (clientif_len <= 0) {
		return -1;
	}

	clientif_get(config->gw_interface, climac, clientif, (size_t)clientif_len);
	debug(LOG_DEBUG, "Client Mac Address: %s", climac);
	debug(LOG_DEBUG, "Client Connection(s) [localif] [nodemac] [nodeif]: %s", clientif);
	return 0;
}

/* As libopennds.sh clientaddress: "<ip> <mac>" of a client in the
 * neighbour table, found by its ip or mac, or "-" if it is not there or
 * does not answer (INCOMPLETE, PROBE or FAILED). By mac, the IPv4 address
 * comes first; a client with IPv6 only gets its global IPv6 address. Returns 0, or -1 if out is too small.
 */
int get_client_address(const char *key, char *out, size_t out_size)
{
	char ip[NET_ADDR_SIZE];
	char mac[NET_MAC_SIZE];
	int state;
	int len;

	state = net_neigh_find(key, ip, sizeof(ip), mac, sizeof(mac));

	if (state != NET_NEIGH_UP && state != NET_NEIGH_UNKNOWN) {
		len = snprintf(out, out_size, "-");
	} else if (mac[0] == '\0') {
		len = snprintf(out, out_size, "-");
	} else {
		len = snprintf(out, out_size, "%s %s", ip, mac);
	}

	if (len < 0 || (size_t)len >= out_size) {
		return -1;
	}

	return 0;
}

/* As libopennds.sh get_interface_by_ip: the interface a packet to ip goes out of.
 * ifname is empty if there is no route. Returns 0.
 */
int get_interface_by_ip(const char *ip, char *ifname, size_t ifname_size)
{
	if (net_route_dev(ip, ifname, ifname_size) != 0) {
		debug(LOG_DEBUG, "No route to [%s]", ip);
	}

	return 0;
}

int client_active_on_gateway(const char *mac, char *ip, size_t ip_size, char *found_mac, size_t mac_size)
{
	s_config *config = config_get_config();
	char found_ip[NET_ADDR_SIZE];
	char found[NET_MAC_SIZE];
	char ifname[IF_NAMESIZE];
	int state;

	if (ip != NULL && ip_size > 0) {
		ip[0] = '\0';
	}

	if (found_mac != NULL && mac_size > 0) {
		found_mac[0] = '\0';
	}

	if (mac == NULL || mac[0] == '\0' || config->gw_interface == NULL || config->gw_interface[0] == '\0') {
		return 0;
	}

	state = net_neigh_find(mac, found_ip, sizeof(found_ip), found, sizeof(found));

	if ((state != NET_NEIGH_UP && state != NET_NEIGH_UNKNOWN) || found[0] == '\0') {
		return 0;
	}

	ifname[0] = '\0';
	get_interface_by_ip(found_ip, ifname, sizeof(ifname));

	if (ifname[0] == '\0' || strcmp(config->gw_interface, ifname) != 0) {
		return 0;
	}

	if (ip != NULL && ip_size > 0) {
		snprintf(ip, ip_size, "%s", found_ip);
	}

	if (found_mac != NULL && mac_size > 0) {
		snprintf(found_mac, mac_size, "%s", found);
	}

	return 1;
}

/* As libopennds.sh dhcpcheck: was ip (or a mac) given a DHCP lease?
 * Uses option dhcp_leases_file if set, otherwise the usual dnsmasq lease files.
 * Returns 0 if it was, 1 if not.
 */
int dhcp_lease_check(const char *key)
{
	char files[256];
	char mac[NET_ADDR_SIZE];
	int rc;

	if (cfg_get_option("opennds", "opennds", "dhcp_leases_file", files, sizeof(files)) != 0 || files[0] == '\0') {
		snprintf(files, sizeof(files), "%s", NET_LEASE_FILES);
	}

	rc = net_lease_lookup(files, key, mac, sizeof(mac));

	if (rc == 2) {
		debug(LOG_WARNING, "Cannot find dhcp database.");
		return 1;
	}

	if (rc != 0) {
		return 1;
	}

	debug(LOG_DEBUG, "DHCP lease for [%s] is [%s]", key, mac);
	return 0;
}

/* login_option_enabled 6: does this client have a DHCP lease? For an IPv4
 * address, the lease must have this MAC and this IP on the same line, so a
 * client that set a static IP is not a DHCP client. An IPv6 address has no
 * IPv4 lease, so its MAC must be in the leases.
 * Uses option dhcp_leases_file if set, otherwise the usual dnsmasq lease files.
 * Returns 1 if it does, 0 if not.
 */
int dhcp_lease_client(const char *ip, const char *mac)
{
	char files[256];
	const char *lease_ip = ip;
	int rc;

	if (cfg_get_option("opennds", "opennds", "dhcp_leases_file", files, sizeof(files)) != 0 || files[0] == '\0') {
		snprintf(files, sizeof(files), "%s", NET_LEASE_FILES);
	}

	if (ip != NULL && strchr(ip, ':') != NULL) {
		lease_ip = NULL;
	}

	rc = net_lease_client(files, lease_ip, mac);

	if (rc == 2) {
		debug(LOG_WARNING, "Cannot find dhcp database.");
		return 0;
	}

	if (rc != 0) {
		return 0;
	}

	return 1;
}


/* SHA-256 of src as lowercase hex, in C (v11 built a shell command line
 * from src, which could be injected). src is not logged: it can hold the faskey.
 */
int hash_str(char* hash, int hash_len, const char *src)
{
	char hex[CRYPTO_SHA256_HEX_SIZE];

	if (hash_len < (int)sizeof(hex)) {
		debug(LOG_ERR, "Failed to hash string - buffer too small");
		return -1;
	}

	if (crypto_sha256_hex(src, hex) != 0) {
		debug(LOG_ERR, "Failed to hash string");
		return -1;
	}

	memcpy(hash, hex, sizeof(hex));
	debug(LOG_DEBUG, "Hashed string: %s", hash);
	return 0;
}


static int _execute_ret(char* msg, int msg_len, const char *cmd)
{
	FILE *fp;
	int rc;
	size_t byte_count;

	debug(LOG_DEBUG, "Executing command: %s", cmd);

	fp = popen(cmd, "r");
	if (fp == NULL) {
		debug(LOG_INFO, "popen(): [%s] Retrying..", strerror(errno));
		sleep(1);
		fp = popen(cmd, "r");

		if (fp == NULL) {
			debug(LOG_INFO, "popen(): [%s] Giving up..", strerror(errno));
			return -1;
		}
	}

	if (msg && msg_len > 0) {
		debug(LOG_DEBUG, "Reading command output");
		byte_count = fread(msg, 1, msg_len - 1, fp);

		if (byte_count == msg_len - 1) {
			debug(LOG_ERR, "Buffer overflow, output may be truncated.");
		}

		debug(LOG_DEBUG, "command output: [%s]", msg);
	}

	rc = pclose(fp);

	if (WIFSIGNALED(rc) != 0) {
		debug(LOG_DEBUG, "Command process exited due to signal [%d]", WTERMSIG(rc));
		debug(LOG_DEBUG, "Requested command: [%s]", cmd);
		rc = WTERMSIG(rc);
	} else {
		rc = WEXITSTATUS(rc);
	}

	return rc;
}

int execute(const char fmt[], ...)
{
	char cmd[QUERYMAXLEN];
	va_list vlist;
	int rc;

	va_start(vlist, fmt);
	rc = vsnprintf(cmd, sizeof(cmd), fmt, vlist);
	va_end(vlist);

	if (rc < 0 || rc >= sizeof(cmd)) {
		debug(LOG_ERR, "Format string too small or encoding error.");
		return -1;
	}

	return _execute_ret(NULL, 0, cmd);
}

int execute_ret(char* msg, int msg_len, const char fmt[], ...)
{
	char cmd[QUERYMAXLEN];
	va_list vlist;
	int rc;

	va_start(vlist, fmt);
	rc = vsnprintf(cmd, sizeof(cmd), fmt, vlist);
	va_end(vlist);

	if (rc < 0 || rc >= sizeof(cmd)) {
		debug(LOG_ERR, "Format string too small or encoding error.");
		return -1;
	}

	return _execute_ret(msg, msg_len, cmd);
}

/* Warning: Any client originated portion of the cmd string must be url encoded before calling this function.
 It may not be desired to url encode the entire cmd string,
 so it is our responsibility to encode the relevant parts (eg the clients original request url) before calling.
 */
int execute_ret_url_encoded(char* msg, int msg_len, const char *cmd)
{
	return _execute_ret(msg, msg_len, cmd);
}


/* As libopennds.sh gatewayip: wait for the interface to come up, then return
 * its address, or "error". A wireless interface, and IPv4 address aliasing,
 * are refused. With ip6, the first global IPv6 address is returned.
 */
char *
get_iface_ip(const char ifname[], int ip6)
{
	char addr[NET_ADDR_SIZE];
	int up = 0;
	int count;
	int i;

	debug(LOG_NOTICE, "Attempting to Bind to interface: %s", ifname);

	for (i = 1; i <= IFACE_WAIT_TRIES; i++) {
		if (net_iface_is_up(ifname) == 1) {
			up = 1;
			break;
		}

		debug(LOG_WARNING, "Iteration [ %d ], Interface [ %s ] is not up yet - waiting.....", i, ifname);
		sleep(IFACE_WAIT_SECONDS);
	}

	if (!up) {
		debug(LOG_WARNING, "Iteration [ %d ], Interface [ %s ] is not up - giving up for now.", IFACE_WAIT_TRIES, ifname);
		return "error";
	}

	if (net_iface_is_wireless(ifname)) {
		debug(LOG_ERR, "Interface [ %s ] - Use of a wireless interface as gatewayinterface is forbidden. Configure a BRIDGE instead.", ifname);
		return "error";
	}

	if (ip6) {
		count = net_iface_addrs(ifname, AF_INET6, addr, sizeof(addr));
	} else {
		count = net_iface_addrs(ifname, AF_INET, addr, sizeof(addr));
	}

	if (count > 1 && !ip6) {
		debug(LOG_ERR, "Interface [ %s ] - IP address aliasing is forbidden. Configure a VLAN instead.", ifname);
		return "error";
	}

	if (count < 1) {
		return "error";
	}

	return safe_strdup(addr);
}

/* Returns 1 if /sys/class/net/<ifname><suffix> exists, otherwise 0 */
static int iface_sysfs_exists(const char ifname[], const char suffix[])
{
	char path[128];
	struct stat sb;
	int len;

	if (ifname == NULL || ifname[0] == '\0') {
		return 0;
	}

	if (strchr(ifname, '/') != NULL) {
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

/* Returns 1 if the network interface exists */
int iface_exists(const char ifname[])
{
	return iface_sysfs_exists(ifname, "");
}

/* Returns 1 if the network interface is a bridge */
int iface_is_bridge(const char ifname[])
{
	return iface_sysfs_exists(ifname, "/bridge");
}

/* Returns 1 if the network interface is an 802.1Q VLAN device,
 * from DEVTYPE=vlan in /sys/class/net/<ifname>/uevent
 */
int iface_is_vlan(const char ifname[])
{
	char path[128];
	char line[128];
	FILE *fp;
	int len;
	int is_vlan = 0;

	if (ifname == NULL || ifname[0] == '\0') {
		return 0;
	}

	if (strchr(ifname, '/') != NULL) {
		return 0;
	}

	len = snprintf(path, sizeof(path), "/sys/class/net/%s/uevent", ifname);

	if (len < 0 || (size_t)len >= sizeof(path)) {
		return 0;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		return 0;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		line[strcspn(line, "\r\n")] = '\0';

		if (strcmp(line, "DEVTYPE=vlan") == 0) {
			is_vlan = 1;
			break;
		}
	}

	fclose(fp);

	return is_vlan;
}

/* Copies the first IPv4 address of the interface into addr.
 * Returns 1 if the interface has an IPv4 address, otherwise 0
 */
int get_iface_ipv4(const char ifname[], char *addr, size_t addr_len)
{
	struct ifaddrs *ifaddr;
	struct ifaddrs *ifa;
	struct sockaddr_in *sin;
	int found = 0;

	if (getifaddrs(&ifaddr) != 0) {
		return 0;
	}

	for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {

		if (ifa->ifa_addr == NULL || ifa->ifa_name == NULL) {
			continue;
		}

		if (ifa->ifa_addr->sa_family != AF_INET) {
			continue;
		}

		if (strcmp(ifa->ifa_name, ifname) != 0) {
			continue;
		}

		sin = (struct sockaddr_in *)ifa->ifa_addr;

		if (inet_ntop(AF_INET, &sin->sin_addr, addr, addr_len) != NULL) {
			found = 1;
		}

		break;
	}

	freeifaddrs(ifaddr);
	return found;
}

/* Writes a list of bridges that have an IPv4 address into buf,
 * in the form "br-lan 192.168.1.1, br-guest 192.168.2.1".
 * buf is an empty string if there are none.
 */
void get_gateway_candidates(char *buf, size_t buf_len)
{
	struct ifaddrs *ifaddr;
	struct ifaddrs *ifa;
	struct sockaddr_in *sin;
	char addr[INET_ADDRSTRLEN];
	char entry[IFNAMSIZ + INET_ADDRSTRLEN + 4];
	int len;

	if (buf_len == 0) {
		return;
	}

	buf[0] = '\0';

	if (getifaddrs(&ifaddr) != 0) {
		return;
	}

	for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {

		if (ifa->ifa_addr == NULL || ifa->ifa_name == NULL) {
			continue;
		}

		if (ifa->ifa_addr->sa_family != AF_INET) {
			continue;
		}

		if (iface_is_bridge(ifa->ifa_name) != 1) {
			continue;
		}

		sin = (struct sockaddr_in *)ifa->ifa_addr;

		if (inet_ntop(AF_INET, &sin->sin_addr, addr, sizeof(addr)) == NULL) {
			continue;
		}

		if (buf[0] == '\0') {
			len = snprintf(entry, sizeof(entry), "%s %s", ifa->ifa_name, addr);
		} else {
			len = snprintf(entry, sizeof(entry), ", %s %s", ifa->ifa_name, addr);
		}

		if (len < 0 || (size_t)len >= sizeof(entry)) {
			continue;
		}

		if (strlen(buf) + strlen(entry) >= buf_len) {
			break;
		}

		strcat(buf, entry);
	}

	freeifaddrs(ifaddr);
}

/* The MAC of the interface without colons, as libopennds.sh gatewaymac gave
 * it (check_gw_mac removed them). Logs a warning if it changed. Returns "" if
 * the interface has no MAC.
 */
char *
get_iface_mac(const char ifname[])
{
	char mac[NET_MAC_SIZE];
	char plain[NET_MAC_SIZE];
	s_config *config;

	config = config_get_config();

	debug(LOG_DEBUG, "Attempting to get mac of interface: %s", ifname);

	if (net_iface_mac(ifname, mac, sizeof(mac)) != 0) {
		debug(LOG_WARNING, "Unable to get the mac address of [%s]", ifname);
		return safe_strdup("");
	}

	mac_without_colons(mac, plain, sizeof(plain));

	if (config->gw_mac != NULL
			&& config->gw_mac[0] != '\0'
			&& strcmp(config->gw_mac, "00:00:00:00:00:00") != 0
			&& strcmp(config->gw_mac, plain) != 0) {
		debug(LOG_WARNING, "Warning, gateway mac changed from [%s] to [%s]", config->gw_mac, plain);
	}

	return safe_strdup(plain);
}

/* aa:bb:cc:dd:ee:ff becomes aabbccddeeff */
void mac_without_colons(const char *mac, char *out, size_t out_size)
{
	size_t used = 0;

	if (out_size == 0) {
		return;
	}

	while (*mac != '\0' && used + 1 < out_size) {
		if (*mac != ':') {
			out[used] = *mac;
			used++;
		}

		mac++;
	}

	out[used] = '\0';
}

char *
format_duration(time_t from, time_t to, char buf[64])
{
	int days, hours, minutes, seconds;
	long long int secs;
	const char *neg = "";

	if (from <= to) {
		secs = to - from;
	} else {
		secs = from - to;
		// Prepend minus sign
		neg = "-";
	}

	days = secs / (24 * 60 * 60);
	secs -= days * (24 * 60 * 60);
	hours = secs / (60 * 60);
	secs -= hours * (60 * 60);
	minutes = secs / 60;
	secs -= minutes * 60;
	seconds = secs;

	if (days > 0) {
		snprintf(buf, 64, "%s%dd %dh %dm %ds", neg, days, hours, minutes, seconds);
	} else if (hours > 0) {
		snprintf(buf, 64, "%s%dh %dm %ds", neg, hours, minutes, seconds);
	} else if (minutes > 0) {
		snprintf(buf, 64, "%s%dm %ds", neg, minutes, seconds);
	} else {
		snprintf(buf, 64, "%s%ds", neg, seconds);
	}

	return buf;
}

char *
format_time(time_t time, char buf[64])
{
	strftime(buf, 64, "%a %b %d %H:%M:%S %Y", localtime(&time));
	return buf;
}

char * get_uptime_string(char buf[64]) {
	time_t sysuptime;
	unsigned long int now, uptimesecs;

	sysuptime = get_system_uptime ();
	now = time(NULL);

	debug(LOG_DEBUG, "Uncorrected NDS Uptime: %li seconds ", (now - started_time));

	if ((now - started_time) > sysuptime) {
		uptimesecs = sysuptime;
	} else {
		uptimesecs = now - started_time;
	}

	return format_duration((now - uptimesecs), now, buf);
}

time_t get_system_uptime() {
	time_t sysuptime;
	char buf[64];
	FILE *pfp;

	pfp = fopen ("/proc/uptime", "r");

	if (pfp != NULL) {

		if(fgets (buf, sizeof(buf), pfp) != NULL) {
			sysuptime = atol(strtok(buf, "."));
			debug(LOG_DEBUG, "Operating System Uptime: %li seconds ", sysuptime);
			fclose (pfp);
			return sysuptime;
		}

		fclose (pfp);
	}

	debug(LOG_WARNING, "Unable to determine System Uptime.");
	return -1;
}


int is_addr(const char* addr) {
	struct sockaddr_in sa;
	struct sockaddr_in6 sa6;

	return (inet_pton(AF_INET, addr, &sa.sin_addr) == 1) ||
		(inet_pton(AF_INET6, addr, &sa6.sin6_addr) == 1);
}

#define STATUS_LABEL_WIDTH 36

static void
json_write_deprecation_warning(FILE *fp)
{
	fprintf(fp, "  \"Warning\":\"deprecated - use opennds clients command\"");
}

static void
json_prop_string(FILE *fp, const char *indent, const char *key, const char *value, int comma)
{
	fprintf(fp, "%s\"%s\":", indent, key);
	json_write_string(fp, value);

	if (comma) {
		fputs(",\n", fp);
	} else {
		fputs("\n", fp);
	}
}

static void
json_prop_fmt(FILE *fp, const char *indent, const char *key, int comma, const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	if (n < 0) {
		buf[0] = '\0';
	}

	json_prop_string(fp, indent, key, buf, comma);
}

static unsigned long int
status_uptime_seconds(void)
{
	time_t sysuptime;
	unsigned long int now;
	unsigned long int uptimesecs;

	sysuptime = get_system_uptime();
	now = time(NULL);

	debug(LOG_DEBUG, "Uncorrected Uptime: %li seconds ", (now - started_time));

	if ((now - started_time) > sysuptime) {
		uptimesecs = sysuptime;
	} else {
		uptimesecs = (now - started_time) + 1;
	}

	return uptimesecs;
}

static void
status_line(FILE *fp, const char *label, const char *value)
{
	if (value == NULL) {
		value = "";
	}

	fprintf(fp, "%-*s %s\n", STATUS_LABEL_WIDTH, label, value);
}

static void
status_linef(FILE *fp, const char *label, const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	if (n < 0) {
		buf[0] = '\0';
	}

	status_line(fp, label, buf);
}

static char *
status_legacy_list(const char *option, const char *empty)
{
	char *msg;
	char *out;
	size_t len;

	msg = safe_calloc(SMALL_BUF);

	if (cfg_legacy_list(option, 1, msg, SMALL_BUF) == 0) {
		len = strlen(msg);

		while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r')) {
			msg[len - 1] = '\0';
			len--;
		}

		if (msg[0] == '\0') {
			out = safe_strdup(empty);
		} else {
			out = safe_strdup(msg);
		}
	} else {
		out = safe_strdup("");
	}

	free(msg);
	return out;
}

/* The idle timeout in minutes that applies to a client, 0 for none.
 * from_client is set to 1 if it is the client's own idle timeout.
 * A preauthenticated client is held for preauthidletimeout. An authenticated
 * client has its own idle timeout, or authidletimeout.
 */
static int
client_idle_minutes(const t_client *client, int *from_client)
{
	s_config *config = config_get_config();

	*from_client = 0;

	if (client->fw_connection_state == FW_MARK_PREAUTHENTICATED) {
		return config->preauth_idle_timeout;
	}

	if (client->idle_timeout > 0) {
		*from_client = 1;
	}

	return session_idle_seconds(client->idle_timeout, config->auth_idle_timeout) / 60;
}

static void
status_client_table_row(FILE *fp, const t_client *client, time_t now)
{
	char timebuf[64];
	char durationbuf[64];
	char lastbuf[160];
	char typ[64];
	const char *state;
	unsigned long int durationsecs;
	unsigned long long int down_bytes;
	unsigned long long int up_bytes;
	int i6;
	int show_limits;
	int idle_minutes;
	int idle_from_client;

	state = fw_connection_state_as_string(client->fw_connection_state);
	format_time(client->counters.last_updated, timebuf);
	format_duration(client->counters.last_updated, now, durationbuf);
	snprintf(lastbuf, sizeof(lastbuf), "%s (%s ago)", timebuf, durationbuf);

	down_bytes = client->counters.incoming;
	up_bytes = client->counters.outgoing;

	fprintf(fp, "  %-17s %-15s %-16s %-10llu %-10llu %s\n",
		client->mac,
		client->ip,
		state,
		down_bytes / 1024,
		up_bytes / 1024,
		lastbuf);

	if (!client->client_type || strlen(client->client_type) == 0) {
		snprintf(typ, sizeof(typ), "%s", "cpd_can");
	} else {
		snprintf(typ, sizeof(typ), "%s", client->client_type);
	}

	fprintf(fp, "    Type: %s  Token: %s\n", typ, client->token ? client->token : "none");

	if (client->ip6_count > 0) {
		// The IPv6 addresses, one per line; later ones lined up under the first
		for (i6 = 0; i6 < client->ip6_count; i6++) {
			if (i6 == 0) {
				fprintf(fp, "    IPv6: %s\n", client->ip6[i6]);
			} else {
				fprintf(fp, "          %s\n", client->ip6[i6]);
			}
		}
	}

	if (client->session_start) {
		format_time(client->session_start, timebuf);
		format_duration(client->session_start, now, durationbuf);
		fprintf(fp, "    Session start: %s (%s ago)\n", timebuf, durationbuf);
	} else {
		fprintf(fp, "    Session start: -\n");
	}

	if (client->session_end) {
		format_time(client->session_end, timebuf);
		format_duration(now, client->session_end, durationbuf);
		fprintf(fp, "    Session end:   %s (%s left)\n", timebuf, durationbuf);
	} else {
		fprintf(fp, "    Session end:   -\n");
	}

	idle_minutes = client_idle_minutes(client, &idle_from_client);

	if (idle_minutes <= 0) {
		fprintf(fp, "    Idle timeout:  none\n");
	} else if (idle_from_client) {
		fprintf(fp, "    Idle timeout:  %d min (this client)\n", idle_minutes);
	} else {
		fprintf(fp, "    Idle timeout:  %d min (default)\n", idle_minutes);
	}

	show_limits = 0;

	if (client->download_rate != 0 || client->upload_rate != 0
		|| client->download_quota != 0 || client->upload_quota != 0) {
		show_limits = 1;
	}

	if (show_limits) {
		if (client->download_rate == 0) {
			fprintf(fp, "    Download rate limit: not set\n");
		} else {
			fprintf(fp, "    Download rate limit: %llu kb/s\n", client->download_rate);

			if (client->inc_byte_limit == 0) {
				fprintf(fp, "    Download limiting: not active (under the threshold)\n");
			} else {
				fprintf(fp, "    Download limiting: active, %llu bytes/s, burst %llu bytes\n",
					client->inc_byte_limit, client->download_burst);
			}
		}

		if (client->upload_rate == 0) {
			fprintf(fp, "    Upload rate limit: not set\n");
		} else {
			fprintf(fp, "    Upload rate limit: %llu kb/s\n", client->upload_rate);

			if (client->out_byte_limit == 0) {
				fprintf(fp, "    Upload limiting: not active (under the threshold)\n");
			} else {
				fprintf(fp, "    Upload limiting: active, %llu bytes/s, burst %llu bytes\n",
					client->out_byte_limit, client->upload_burst);
			}
		}

		if (client->download_quota == 0) {
			fprintf(fp, "    Download quota: not set\n");
		} else {
			fprintf(fp, "    Download quota: %llu kB\n", client->download_quota);
		}

		if (client->upload_quota == 0) {
			fprintf(fp, "    Upload quota: not set\n");
		} else {
			fprintf(fp, "    Upload quota: %llu kB\n", client->upload_quota);
		}
	}

	durationsecs = now - client->session_start;

	if (durationsecs < 1) {
		durationsecs = 1;
	}

	fprintf(fp, "    This session: download %llu kB (avg %.2f kb/s), upload %llu kB (avg %.2f kb/s)\n",
		down_bytes / 1024,
		((double)down_bytes) / 125 / durationsecs,
		up_bytes / 1024,
		((double)up_bytes) / 125 / durationsecs);

}

static void
status_json_client(FILE *fp, const t_client *client, time_t now, char *indent);

static void
status_write_clients_object(FILE *fp, const char *indent)
{
	t_client *client;
	time_t now;

	now = time(NULL);
	client = client_get_first_client();

	fprintf(fp, "  \"clients\":{\n");

	while (client != NULL) {
		fprintf(fp, "%s", indent);
		json_write_string(fp, client->mac);
		fputs(":{\n", fp);
		status_json_client(fp, client, now, (char *)indent);

		client = client->next;

		if (client) {
			fprintf(fp, "%s},\n", indent);
		} else {
			fprintf(fp, "%s}\n", indent);
		}
	}

	fprintf(fp, "  }");
}

static void
status_write_trusted_array(FILE *fp)
{
	t_MAC *trust_mac;
	s_config *config;
	int count = 0;
	int remain;

	config = config_get_config();

	LOCK_CONFIG();

	for (trust_mac = config->trustedmaclist; trust_mac != NULL; trust_mac = trust_mac->next) {
		count++;
	}

	fprintf(fp, "  \"trusted_list_length\":\"%d\",\n", count);
	fprintf(fp, "  \"trusted\":[\n");

	remain = count;

	for (trust_mac = config->trustedmaclist; trust_mac != NULL; trust_mac = trust_mac->next) {
		fprintf(fp, "    ");
		json_write_string(fp, trust_mac->mac);

		if (remain > 1) {
			fputs(",\n", fp);
		} else {
			fputs("\n", fp);
		}

		remain--;
	}

	fprintf(fp, "  ]");
	UNLOCK_CONFIG();
}

static char *
status_preemptive_list(void)
{
	char *list;
	int rc;

	list = safe_calloc(STATUS_BUF * 64);
	rc = cfg_get_list("opennds", "opennds", "preemptivemac", "\n", list, STATUS_BUF * 64);

	if (rc != 0) {
		if (rc < 0) {
			debug(LOG_ERR, "Unable to read the preemptivemac list");
		}

		list[0] = '\0';
	}

	return list;
}

static void
status_write_preemptive_array(FILE *fp)
{
	char *list;
	char (*macs)[18];
	int count;
	int i;

	list = status_preemptive_list();
	count = session_preemptive_macs(list, NULL, 0);
	macs = NULL;

	if (count > 0) {
		macs = safe_calloc((size_t)count * sizeof(*macs));
		session_preemptive_macs(list, macs, count);
	}

	fprintf(fp, "  \"preemptive_list_length\":\"%d\",\n", count);
	fprintf(fp, "  \"preemptive\":[\n");

	for (i = 0; i < count; i++) {
		fprintf(fp, "    ");
		json_write_string(fp, macs[i]);

		if (i + 1 < count) {
			fputs(",\n", fp);
		} else {
			fputs("\n", fp);
		}
	}

	fprintf(fp, "  ]");
	free(macs);
	free(list);
}

static void
status_write_preemptive_table(FILE *fp)
{
	char *list;
	char (*macs)[18];
	int count;
	int i;

	fprintf(fp, "\nPreemptive MAC addresses\n------------------------\n");

	list = status_preemptive_list();
	count = session_preemptive_macs(list, NULL, 0);

	if (count == 0) {
		fprintf(fp, "  none\n");
	} else {
		macs = safe_calloc((size_t)count * sizeof(*macs));
		session_preemptive_macs(list, macs, count);

		for (i = 0; i < count; i++) {
			fprintf(fp, "  %s\n", macs[i]);
		}

		free(macs);
	}

	free(list);
}

/* The package version, such as 12.0.0~7283-r1, and the short git commit, are set by the build
 * with -DOPENNDS_PACKAGE_VERSION and -DOPENNDS_BUILD_COMMIT. Without them, the version, and nothing. */
#ifndef OPENNDS_PACKAGE_VERSION
#define OPENNDS_PACKAGE_VERSION VERSION
#endif

#ifndef OPENNDS_BUILD_COMMIT
#define OPENNDS_BUILD_COMMIT ""
#endif

/* The hashes of the running and the installed daemon binary, and the label MAC. See lib/ident.h */
static struct ident_binary status_binary;
static pthread_mutex_t status_ident_mutex = PTHREAD_MUTEX_INITIALIZER;
static char status_label_mac[LABEL_MAC_TEXT_SIZE];

void
status_identity_init(void)
{
	pthread_mutex_lock(&status_ident_mutex);
	ident_binary_init(&status_binary, "/proc/self/exe", IDENT_INSTALLED_PATH);
	pthread_mutex_unlock(&status_ident_mutex);
}

/* An option as it is set now, 1 only if it is 1. Not set is the default, anything but a number is 0, as at start. */
static int
status_option_is_one(const char *option, unsigned int default_value)
{
	char value[64];
	unsigned int number = 0;

	if (get_option_from_config(value, sizeof(value), option) != 0 || value[0] == '\0') {
		return default_value == 1;
	}

	sscanf(value, "%u", &number);
	return number == 1;
}

/* The identity of the daemon and the way clients are served, as shown at the top of the status */
static void
status_identity(struct ident_report *report, char *running, char *installed, char *label_mac, size_t hash_size)
{
	s_config *config = config_get_config();
	char wan_device[64];

	pthread_mutex_lock(&status_ident_mutex);
	ident_binary_refresh(&status_binary, IDENT_INSTALLED_PATH);
	snprintf(running, hash_size, "%s", status_binary.running);
	snprintf(installed, hash_size, "%s", status_binary.installed);

	if (status_label_mac[0] == '\0') {
		wan_device[0] = '\0';
		cfg_get_section_option("network", "wan", "device", wan_device, sizeof(wan_device));
		label_mac_lookup("", wan_device, status_label_mac, sizeof(status_label_mac), NULL, 0);
	}

	snprintf(label_mac, LABEL_MAC_TEXT_SIZE, "%s", status_label_mac);
	pthread_mutex_unlock(&status_ident_mutex);

	report->version = VERSION;
	report->package_version = OPENNDS_PACKAGE_VERSION;
	report->build_commit = OPENNDS_BUILD_COMMIT;
	report->pid = (long)getpid();
	report->crypto = crypto_backend();
	report->running_sha256 = running;
	report->installed_sha256 = installed;
	report->restart_needed = ident_restart_needed(running, installed);
	report->enabled = status_option_is_one("enabled", 1);
	report->auto_run = status_option_is_one("auto_run", 0);
	report->portal_type = ident_portal_type(config->login_option_enabled, config->builtin_login, config->fas_port, config->fas_remoteip, config->gw_ip);
	report->login_option = config->login_option_enabled;
	report->label_mac = label_mac;
}

/* FAS is in use only when login_option_enabled is 0 and a FAS port is set.
 * When login_option is more than 0, main.c may still have set fas_port (for
 * example overriding 443 to the gateway port), but clients are given the local pages. */
static int
status_fas_in_use(const s_config *config)
{
	if (config->login_option_enabled == 0 && config->fas_port != 0) {
		return 1;
	}

	return 0;
}

static void
status_json_gateway(FILE *fp, unsigned long int uptimesecs)
{
	s_config *config;
	char durationbuf[64];
	char enrol_text[1024];
	char running_hash[CRYPTO_SHA256_HEX_SIZE];
	char installed_hash[CRYPTO_SHA256_HEX_SIZE];
	char label_mac[LABEL_MAC_TEXT_SIZE];
	struct ident_report report;
	const char *mhdversion;
	int watchdog = 0;
	int routercheck;
	size_t len;

	config = config_get_config();
	mhdversion = MHD_get_version();
	format_duration(0, uptimesecs, durationbuf);
	status_identity(&report, running_hash, installed_hash, label_mac, sizeof(running_hash));

	fprintf(fp, "  \"gateway\":{\n");
	ident_write_json(fp, "    ", &report);
	json_prop_string(fp, "    ", "uptime", durationbuf, 1);
	json_prop_fmt(fp, "    ", "uptime_seconds", 1, "%lu", uptimesecs);
	json_prop_string(fp, "    ", "gatewayname", config->gw_name, 1);
	json_prop_fmt(fp, "    ", "debuglevel", 1, "%d", config->debuglevel);
	json_prop_string(fp, "    ", "gatewayfqdn", config->gw_fqdn, 1);
	json_prop_string(fp, "    ", "gatewayinterface", config->gw_interface, 1);

	routercheck = check_routing(watchdog);
	json_prop_string(fp, "    ", "upstream_gateways", config->ext_gateway, 1);
	json_prop_string(fp, "    ", "upstream_online", routercheck > 0 ? "yes" : "no", 1);
	json_prop_string(fp, "    ", "mhd_version", mhdversion, 1);
	json_prop_fmt(fp, "    ", "gatewayaddress", 1, "http://%s", config->gw_address);

	if (config->gw_address6 != NULL && http_ip6_server_running()) {
		json_prop_fmt(fp, "    ", "gatewayaddress6", 1, "http://%s", config->gw_address6);
		json_prop_string(fp, "    ", "gatewayaddress6_kind", net_ip6_kind_name(config->gw_ip6_kind), 1);
		json_prop_string(fp, "    ", "gatewayaddress6_state", "running", 1);
	} else if (config->gw_address6 != NULL) {
		json_prop_string(fp, "    ", "gatewayaddress6", config->gw_address6, 1);
		json_prop_string(fp, "    ", "gatewayaddress6_kind", net_ip6_kind_name(config->gw_ip6_kind), 1);
		json_prop_string(fp, "    ", "gatewayaddress6_state", "not running", 1);
	} else {
		json_prop_string(fp, "    ", "gatewayaddress6", "", 1);
		json_prop_string(fp, "    ", "gatewayaddress6_kind", "none", 1);
		json_prop_string(fp, "    ", "gatewayaddress6_state", "none", 1);
	}

	json_prop_fmt(fp, "    ", "html_max_size", 1, "%llu", HTMLMAXSIZE);
	json_prop_string(fp, "    ", "preemptive_authentication",
		config->allow_preemptive_authentication > 0 ? "Enabled" : "Disabled", 1);

	if (config->custombinauth_enable == 1 && config->custombinauth) {
		json_prop_string(fp, "    ", "custombinauth", config->custombinauth, 1);
	} else {
		json_prop_string(fp, "    ", "custombinauth", "Disabled", 1);
	}

	if (config->login_option_enabled == LOGIN_OPTION_THEME) {
		char theme_status[400];

		portal_theme_status(theme_status, sizeof(theme_status));
		json_prop_string(fp, "    ", "theme", config->theme_path ? config->theme_path : "", 1);
		json_prop_string(fp, "    ", "theme_status", theme_status, 1);
	}

	if (config->preauth) {
		json_prop_string(fp, "    ", "themespec", config->preauth, 1);
	} else {
		json_prop_string(fp, "    ", "themespec", "Disabled", 1);
	}

	if (status_fas_in_use(config)) {
		fprintf(fp, "    \"fas\":{\n");
		json_prop_fmt(fp, "      ", "secure_level", 1, "%u", config->fas_secure_enabled);
		json_prop_string(fp, "      ", "url", config->fas_url, 1);

		if (config->fas_gatewayhash) {
			json_prop_string(fp, "      ", "gateway_hash", config->fas_gatewayhash, 1);
		}

		if (enrol_enabled()) {
			enrol_status_text(enrol_text, sizeof(enrol_text));
			len = strlen(enrol_text);

			while (len > 0 && (enrol_text[len - 1] == '\n' || enrol_text[len - 1] == '\r')) {
				enrol_text[len - 1] = '\0';
				len--;
			}

			json_prop_string(fp, "      ", "enrolment", enrol_text, 0);
		} else {
			json_prop_string(fp, "      ", "enrolment", "", 0);
		}

		fprintf(fp, "    },\n");
	} else {
		json_prop_string(fp, "    ", "fas", "Disabled", 1);
	}

	json_prop_fmt(fp, "    ", "client_check_interval_seconds", 1, "%d", config->checkinterval);
	json_prop_fmt(fp, "    ", "rate_check_window", 1, "%d", config->rate_check_window);
	json_prop_fmt(fp, "    ", "rate_check_window_seconds", 1, "%d",
		config->rate_check_window * config->checkinterval);
	json_prop_fmt(fp, "    ", "preauth_idle_timeout_minutes", 1, "%d", config->preauth_idle_timeout);
	json_prop_fmt(fp, "    ", "auth_idle_timeout_minutes", 1, "%d", config->auth_idle_timeout);

	if (config->download_rate > 0) {
		json_prop_fmt(fp, "    ", "download_rate", 1, "%llu", config->download_rate);
	} else {
		json_prop_string(fp, "    ", "download_rate", "no limit", 1);
	}

	if (config->upload_rate > 0) {
		json_prop_fmt(fp, "    ", "upload_rate", 1, "%llu", config->upload_rate);
	} else {
		json_prop_string(fp, "    ", "upload_rate", "no limit", 1);
	}

	if (config->download_quota > 0) {
		json_prop_fmt(fp, "    ", "download_quota", 1, "%llu", config->download_quota);
	} else {
		json_prop_string(fp, "    ", "download_quota", "no limit", 1);
	}

	if (config->upload_quota > 0) {
		json_prop_fmt(fp, "    ", "upload_quota", 1, "%llu", config->upload_quota);
	} else {
		json_prop_string(fp, "    ", "upload_quota", "no limit", 1);
	}

	if (config->flow_offloading_enable == 1) {
		json_prop_string(fp, "    ", "flow_offloading", "Enabled", 0);
	} else if (config->flow_offloading_kernel_refused == 1) {
		json_prop_string(fp, "    ", "flow_offloading", "Disabled by kernel", 0);
	} else {
		json_prop_string(fp, "    ", "flow_offloading", "Disabled", 0);
	}
	fprintf(fp, "  },\n");
}

void
control_status(FILE *fp)
{
	unsigned long int uptimesecs;
	unsigned long long int download_bytes;
	unsigned long long int upload_bytes;
	char *walledgarden_fqdns;
	char *walledgarden_ports;
	char *blocklist_fqdns;
	char *blocklist_ports;
	char indent[5] = {0};

	uptimesecs = status_uptime_seconds();
	snprintf(indent, sizeof(indent), "%s", "    ");

	fprintf(fp, "{\n");
	status_json_gateway(fp, uptimesecs);

	download_bytes = firewall_total_download();
	upload_bytes = firewall_total_upload();

	fprintf(fp, "  \"totals\":{\n");
	json_prop_fmt(fp, "    ", "download_kbyte", 1, "%llu", download_bytes / 1024);
	json_prop_fmt(fp, "    ", "download_average_kbit_s", 1, "%.2f",
		((double)download_bytes) / 125 / uptimesecs);
	json_prop_fmt(fp, "    ", "upload_kbyte", 1, "%llu", upload_bytes / 1024);
	json_prop_fmt(fp, "    ", "upload_average_kbit_s", 1, "%.2f",
		((double)upload_bytes) / 125 / uptimesecs);
	json_prop_fmt(fp, "    ", "client_authentications_since_start", 0, "%u", authenticated_since_start);
	fprintf(fp, "  },\n");

	LOCK_CLIENT_LIST();
	firewall_counters_update();
	fprintf(fp, "  \"client_list_length\":\"%d\",\n", get_client_list_length());
	status_write_clients_object(fp, indent);
	UNLOCK_CLIENT_LIST();

	fputs(",\n", fp);
	status_write_trusted_array(fp);
	fputs(",\n", fp);
	status_write_preemptive_array(fp);
	fputs(",\n", fp);
	email_status_json(fp, 1);

	walledgarden_fqdns = status_legacy_list("walledgarden_fqdn_list", "none");
	walledgarden_ports = status_legacy_list("walledgarden_port_list", "all");
	blocklist_fqdns = status_legacy_list("blocklist_fqdn_list", "none");
	blocklist_ports = status_legacy_list("blocklist_port_list", "all");

	json_prop_string(fp, "  ", "walledgarden_fqdns", walledgarden_fqdns, 1);
	json_prop_string(fp, "  ", "walledgarden_ports", walledgarden_ports, 1);
	json_prop_string(fp, "  ", "blocklist_fqdns", blocklist_fqdns, 1);
	json_prop_string(fp, "  ", "blocklist_ports", blocklist_ports, 0);

	free(walledgarden_fqdns);
	free(walledgarden_ports);
	free(blocklist_fqdns);
	free(blocklist_ports);

	fprintf(fp, "}\n");
}

void
control_status_table(FILE *fp)
{
	char enrol_text[1024];
	char durationbuf[64];
	char running_hash[CRYPTO_SHA256_HEX_SIZE];
	char installed_hash[CRYPTO_SHA256_HEX_SIZE];
	char label_mac[LABEL_MAC_TEXT_SIZE];
	struct ident_report report;
	s_config *config;
	t_client *client;
	unsigned long int now;
	unsigned long int uptimesecs;
	unsigned long long int download_bytes;
	unsigned long long int upload_bytes;
	t_MAC *trust_mac;
	const char *mhdversion;
	char *msg;
	int watchdog = 0;
	int routercheck;
	int client_count;

	config = config_get_config();
	mhdversion = MHD_get_version();
	uptimesecs = status_uptime_seconds();
	format_duration(0, uptimesecs, durationbuf);

	fprintf(fp, "Full status. Short table: opennds status table   JSON: opennds status\n\n");
	fprintf(fp, "openNDS Status\n");
	fprintf(fp, "==============\n\n");

	status_identity(&report, running_hash, installed_hash, label_mac, sizeof(running_hash));

	status_line(fp, "Version:", report.version);
	status_line(fp, "Package version:", report.package_version);
	status_line(fp, "Build commit:", report.build_commit);
	status_linef(fp, "PID:", "%ld", report.pid);
	status_line(fp, "Crypto:", report.crypto);
	status_line(fp, "Running SHA-256:", report.running_sha256);
	status_line(fp, "Installed SHA-256:", report.installed_sha256);
	status_line(fp, "Restart needed:", report.restart_needed ? "1" : "0");
	status_line(fp, "Enabled:", report.enabled ? "1" : "0");
	status_line(fp, "Auto run:", report.auto_run ? "1" : "0");
	status_line(fp, "Portal type:", report.portal_type);
	status_linef(fp, "Login option:", "%d", report.login_option);

	if (report.login_option == LOGIN_OPTION_THEME) {
		char theme_status[400];

		portal_theme_status(theme_status, sizeof(theme_status));
		status_line(fp, "Theme:", theme_status);
	}

	status_line(fp, "Label MAC:", report.label_mac);
	status_line(fp, "Uptime:", durationbuf);
	status_line(fp, "Gateway Name:", config->gw_name);
	status_linef(fp, "Debug Level:", "%d", config->debuglevel);
	status_line(fp, "Gateway FQDN:", config->gw_fqdn);
	status_line(fp, "Managed interface:", config->gw_interface);

	routercheck = check_routing(watchdog);

	if (routercheck > 0) {
		status_line(fp, "Upstream gateway(s):", config->ext_gateway);
		status_line(fp, "Upstream online:", "yes");
	} else {
		status_line(fp, "Upstream gateway(s):", config->ext_gateway);
		status_line(fp, "Upstream online:", "no");
	}

	status_line(fp, "MHD version:", mhdversion);
	status_linef(fp, "Listening:", "http://%s", config->gw_address);

	if (config->gw_address6 != NULL && http_ip6_server_running()) {
		status_linef(fp, "Listening (IPv6):", "http://%s (%s)",
			config->gw_address6, net_ip6_kind_name(config->gw_ip6_kind));
	} else if (config->gw_address6 != NULL) {
		status_linef(fp, "Listening (IPv6):", "not running, address %s (%s)",
			config->gw_address6, net_ip6_kind_name(config->gw_ip6_kind));
	} else if (!config->ip6) {
		status_linef(fp, "Listening (IPv6):", "none (no global or ULA IPv6 address on %s)",
			config->gw_interface);
	}

	status_linef(fp, "Maximum HTML page size:", "%llu Bytes", HTMLMAXSIZE);
	status_line(fp, "Preemptive Authentication:",
		config->allow_preemptive_authentication > 0 ? "Enabled" : "Disabled");

	if (config->custombinauth_enable == 1 && config->custombinauth) {
		status_line(fp, "Custom Binauth Script:", config->custombinauth);
	} else {
		status_line(fp, "Custom Binauth:", "Disabled");
	}

	if (config->preauth) {
		status_line(fp, "ThemeSpec Core Library:", config->preauth);
	} else {
		status_line(fp, "ThemeSpec:", "Disabled");
	}

	if (status_fas_in_use(config)) {
		status_linef(fp, "FAS:", "Secure Level %u, URL: %s",
			config->fas_secure_enabled, config->fas_url);

		if (config->fas_gatewayhash) {
			status_line(fp, "FAS gateway hash:", config->fas_gatewayhash);
		}

		if (enrol_enabled()) {
			enrol_status_text(enrol_text, sizeof(enrol_text));
			fprintf(fp, "%s", enrol_text);
		}
	} else {
		status_line(fp, "FAS:", "Disabled");
	}

	status_linef(fp, "Client Check Interval:", "%ds", config->checkinterval);
	status_linef(fp, "Rate Check Window:", "%d check intervals (%ds)",
		config->rate_check_window, (config->rate_check_window * config->checkinterval));
	status_linef(fp, "Preauthenticated Idle Timeout:", "%dm", config->preauth_idle_timeout);
	status_linef(fp, "Authenticated Idle Timeout:", "%dm", config->auth_idle_timeout);

	if (config->download_rate > 0) {
		status_linef(fp, "Download rate limit (default):", "%llu kbit/s", config->download_rate);
	} else {
		status_line(fp, "Download rate limit (default):", "no limit");
	}

	if (config->upload_rate > 0) {
		status_linef(fp, "Upload rate limit (default):", "%llu kbit/s", config->upload_rate);
	} else {
		status_line(fp, "Upload rate limit (default):", "no limit");
	}

	if (config->download_quota > 0) {
		status_linef(fp, "Download quota (default):", "%llu kB", config->download_quota);
	} else {
		status_line(fp, "Download quota (default):", "no limit");
	}

	if (config->upload_quota > 0) {
		status_linef(fp, "Upload quota (default):", "%llu kB", config->upload_quota);
	} else {
		status_line(fp, "Upload quota (default):", "no limit");
	}

	if (config->flow_offloading_enable == 1) {
		status_line(fp, "Flow offloading:", "Enabled (client usage is counted from conntrack)");
	} else if (config->flow_offloading_kernel_refused == 1) {
		status_linef(fp, "Flow offloading:", "Disabled by kernel (%s is older than %d.%d.%d, which software flow offload needs)",
			config->flow_offloading_kernel, CT_OFFLOAD_KERNEL_MAJOR, CT_OFFLOAD_KERNEL_MINOR, CT_OFFLOAD_KERNEL_PATCH);
	} else {
		status_line(fp, "Flow offloading:", "Disabled");
	}

	fprintf(fp, "\nTotals\n------\n");

	download_bytes = firewall_total_download();
	status_linef(fp, "Total download:", "%llu kByte; average: %.2f kbit/s",
		download_bytes / 1024, ((double)download_bytes) / 125 / uptimesecs);

	upload_bytes = firewall_total_upload();
	status_linef(fp, "Total upload:", "%llu kByte; average: %.2f kbit/s",
		upload_bytes / 1024, ((double)upload_bytes) / 125 / uptimesecs);

	status_linef(fp, "Authentications since start:", "%u", authenticated_since_start);

	LOCK_CLIENT_LIST();
	firewall_counters_update();
	client_count = get_client_list_length();

	fprintf(fp, "\nClients: %d\n", client_count);

	if (client_count > 0) {
		fprintf(fp, "  %-17s %-15s %-16s %-10s %-10s %s\n",
			"MAC", "IPv4", "State", "Down kB", "Up kB", "Last activity");
	}

	now = time(NULL);
	client = client_get_first_client();

	while (client != NULL) {
		status_client_table_row(fp, client, now);
		client = client->next;
	}

	UNLOCK_CLIENT_LIST();

	fprintf(fp, "\nTrusted MAC addresses\n---------------------\n");

	LOCK_CONFIG();

	if (config->trustedmaclist != NULL) {
		for (trust_mac = config->trustedmaclist; trust_mac != NULL; trust_mac = trust_mac->next) {
			fprintf(fp, "  %s\n", trust_mac->mac);
		}
	} else {
		fprintf(fp, "  none\n");
	}

	UNLOCK_CONFIG();

	status_write_preemptive_table(fp);

	fprintf(fp, "\nWalled garden\n-------------\n");

	msg = status_legacy_list("walledgarden_fqdn_list", "none");
	status_line(fp, "FQDNs:", msg);
	free(msg);

	msg = status_legacy_list("walledgarden_port_list", "all");
	status_line(fp, "Ports:", msg);
	free(msg);

	fprintf(fp, "\nBlocklist\n---------\n");

	msg = status_legacy_list("blocklist_fqdn_list", "none");
	status_line(fp, "FQDNs:", msg);
	free(msg);

	msg = status_legacy_list("blocklist_port_list", "all");
	status_line(fp, "Ports:", msg);
	free(msg);
}

void
control_status_table_short(FILE *fp)
{
	char durationbuf[64];
	char running_hash[CRYPTO_SHA256_HEX_SIZE];
	char installed_hash[CRYPTO_SHA256_HEX_SIZE];
	char label_mac[LABEL_MAC_TEXT_SIZE];
	struct ident_report report;
	s_config *config;
	t_client *client;
	unsigned long int uptimesecs;
	unsigned long long int down_bytes;
	unsigned long long int up_bytes;
	const char *state;
	int watchdog = 0;
	int routercheck;
	int client_count;
	int authenticated_count = 0;
	int preauthenticated_count = 0;

	config = config_get_config();
	uptimesecs = status_uptime_seconds();
	format_duration(0, uptimesecs, durationbuf);

	fprintf(fp, "Short status. Full table: opennds status table full   JSON: opennds status\n\n");
	fprintf(fp, "openNDS Status\n");
	fprintf(fp, "==============\n\n");

	status_identity(&report, running_hash, installed_hash, label_mac, sizeof(running_hash));

	status_line(fp, "Version:", report.version);
	status_line(fp, "Uptime:", durationbuf);
	status_line(fp, "Gateway Name:", config->gw_name);
	status_line(fp, "Managed interface:", config->gw_interface);

	routercheck = check_routing(watchdog);

	if (routercheck > 0) {
		status_line(fp, "Upstream online:", "yes");
	} else {
		status_line(fp, "Upstream online:", "no");
	}

	status_line(fp, "Portal type:", report.portal_type);
	status_linef(fp, "Login option:", "%d", report.login_option);

	LOCK_CLIENT_LIST();
	firewall_counters_update();
	client_count = get_client_list_length();
	client = client_get_first_client();

	while (client != NULL) {
		if ((unsigned int)client->fw_connection_state == FW_MARK_AUTHENTICATED) {
			authenticated_count++;
		} else if ((unsigned int)client->fw_connection_state == FW_MARK_PREAUTHENTICATED) {
			preauthenticated_count++;
		}

		client = client->next;
	}

	fprintf(fp, "\nClients: %d (authenticated %d, preauthenticated %d)\n",
		client_count, authenticated_count, preauthenticated_count);

	if (client_count > 0) {
		fprintf(fp, "  %-17s %-15s %-16s %-10s %s\n",
			"MAC", "IPv4", "State", "Down kB", "Up kB");
	}

	client = client_get_first_client();

	while (client != NULL) {
		state = fw_connection_state_as_string(client->fw_connection_state);
		down_bytes = client->counters.incoming;
		up_bytes = client->counters.outgoing;

		fprintf(fp, "  %-17s %-15s %-16s %-10llu %llu\n",
			client->mac,
			client->ip,
			state,
			down_bytes / 1024,
			up_bytes / 1024);
		client = client->next;
	}

	UNLOCK_CLIENT_LIST();
}

static void
status_json_client(FILE *fp, const t_client *client, time_t now, char *indent)
{
	unsigned long int durationsecs;
	unsigned long long int download_bytes, upload_bytes;
	char *clientif;
	int i6;
	int idle_minutes;
	int idle_from_client;
	s_config *config;

	config = config_get_config();

	clientif = safe_calloc(STATUS_BUF);
	get_client_interface(clientif, STATUS_BUF, client->mac);

	fprintf(fp, "  %s\"gatewayname\":\"%s\",\n", indent, config->url_encoded_gw_name);
	fprintf(fp, "  %s\"gatewayaddress\":\"%s\",\n", indent, config->gw_address);
	fprintf(fp, "  %s\"gatewayfqdn\":\"%s\",\n", indent, config->gw_fqdn);

	if (config->gw_address6 != NULL) {
		fprintf(fp, "  %s\"gatewayaddress6\":\"%s\",\n", indent, config->gw_address6);
	} else {
		fprintf(fp, "  %s\"gatewayaddress6\":\"\",\n", indent);
	}

	fprintf(fp, "  %s\"gatewayaddress6_kind\":\"%s\",\n", indent, net_ip6_kind_name(config->gw_ip6_kind));
	fprintf(fp, "  %s\"version\":\"%s\",\n", indent, VERSION);

	if (!client->client_type || strlen(client->client_type) == 0) {
		fprintf(fp, "  %s\"client_type\":\"%s\",\n", indent, "cpd_can");
	} else {
		fprintf(fp, "  %s\"client_type\":\"%s\",\n", indent, client->client_type);
	}

	fprintf(fp, "  %s\"mac\":\"%s\",\n", indent, client->mac);
	fprintf(fp, "  %s\"ip\":\"%s\",\n", indent, client->ip);
	// The IPv6 addresses, one per line; an empty list stays on one line
	if (client->ip6_count < 1) {
		fprintf(fp, "  %s\"ip6\":[],\n", indent);
	} else {
		fprintf(fp, "  %s\"ip6\":[\n", indent);

		for (i6 = 0; i6 < client->ip6_count; i6++) {
			fprintf(fp, "    %s\"%s\"", indent, client->ip6[i6]);

			if (i6 + 1 < client->ip6_count) {
				fprintf(fp, ",\n");
			} else {
				fprintf(fp, "\n");
			}
		}

		fprintf(fp, "  %s],\n", indent);
	}
	fprintf(fp, "  %s\"clientif\":\"%s\",\n", indent, clientif);
	fprintf(fp, "  %s\"session_start\":\"%lld\",\n", indent, (long long) client->session_start);

	free(clientif);

	if (client->session_end == 0) {
		fprintf(fp, "  %s\"session_end\":\"null\",\n", indent);
	} else {
		fprintf(fp, "  %s\"session_end\":\"%lld\",\n", indent, (long long) client->session_end);
	}

	idle_minutes = client_idle_minutes(client, &idle_from_client);

	if (idle_minutes <= 0) {
		fprintf(fp, "  %s\"idle_timeout\":\"null\",\n", indent);
	} else {
		fprintf(fp, "  %s\"idle_timeout\":\"%d\",\n", indent, idle_minutes);
	}

	fprintf(fp, "  %s\"idle_timeout_source\":\"%s\",\n", indent, idle_from_client ? "client" : "global");
	fprintf(fp, "  %s\"last_active\":\"%lld\",\n", indent, (long long) client->counters.last_updated);
	fprintf(fp, "  %s\"token\":\"%s\",\n", indent, client->token ? client->token : "none");
	fprintf(fp, "  %s\"state\":\"%s\",\n", indent, fw_connection_state_as_string(client->fw_connection_state));

	if (!client->custom || strlen(client->custom) == 0) {
		fprintf(fp, "  %s\"custom\":\"%s\",\n", indent, "none");
	} else {
		fprintf(fp, "  %s\"custom\":\"%s\",\n", indent, client->custom);
	}

	durationsecs = now - client->session_start;
	download_bytes = client->counters.incoming;
	upload_bytes = client->counters.outgoing;

	if (client->download_rate == 0) {
		fprintf(fp, "  %s\"download_rate_limit_threshold\":\"null\",\n", indent);
		fprintf(fp, "  %s\"download_byte_rate\":\"null\",\n", indent);
		fprintf(fp, "  %s\"download_burst_bytes\":\"null\",\n", indent);
	} else {
		fprintf(fp, "  %s\"download_rate_limit_threshold\":\"%llu\",\n", indent, client->download_rate);

		if (client->inc_byte_limit == 0) {
			fprintf(fp, "  %s\"download_byte_rate\":\"null\",\n", indent);
			fprintf(fp, "  %s\"download_burst_bytes\":\"null\",\n", indent);
		} else {
			fprintf(fp, "  %s\"download_byte_rate\":\"%llu\",\n", indent, client->inc_byte_limit);
			fprintf(fp, "  %s\"download_burst_bytes\":\"%llu\",\n", indent, client->download_burst);
		}
	}

	if (client->upload_rate == 0) {
		fprintf(fp, "  %s\"upload_rate_limit_threshold\":\"null\",\n", indent);
		fprintf(fp, "  %s\"upload_byte_rate\":\"null\",\n", indent);
		fprintf(fp, "  %s\"upload_burst_bytes\":\"null\",\n", indent);
	} else {
		fprintf(fp, "  %s\"upload_rate_limit_threshold\":\"%llu\",\n", indent, client->upload_rate);

		if (client->out_byte_limit == 0) {
			fprintf(fp, "  %s\"upload_byte_rate\":\"null\",\n", indent);
			fprintf(fp, "  %s\"upload_burst_bytes\":\"null\",\n", indent);
		} else {
			fprintf(fp, "  %s\"upload_byte_rate\":\"%llu\",\n", indent, client->out_byte_limit);
			fprintf(fp, "  %s\"upload_burst_bytes\":\"%llu\",\n", indent, client->upload_burst);
		}
	}

	if (client->download_quota == 0) {
		fprintf(fp, "  %s\"download_quota\":\"null\",\n", indent);
	} else {
		fprintf(fp, "  %s\"download_quota\":\"%llu\",\n", indent, client->download_quota);
	}

	if (client->upload_quota == 0) {
		fprintf(fp, "  %s\"upload_quota\":\"null\",\n", indent);
	} else {
		fprintf(fp, "  %s\"upload_quota\":\"%llu\",\n", indent, client->upload_quota);
	}

	// prevent divison by 0
	if (durationsecs < 1) {
		durationsecs = 1;
	}

	fprintf(fp, "  %s\"download_this_session\":\"%llu\",\n",
		indent,
		(download_bytes / 1024)
	);

	fprintf(fp, "  %s\"download_session_avg\":\"%.2f\",\n",
		indent,
		(double)download_bytes / 125 / durationsecs
	);

	fprintf(fp, "  %s\"upload_this_session\":\"%llu\",\n",
		indent,
		(upload_bytes / 1024)
	);

	fprintf(fp, "  %s\"upload_session_avg\":\"%.2f\"\n",
		indent,
		(double)upload_bytes / 125 / durationsecs
	);
}

static void
status_json_one(FILE *fp, const char *arg, char *indent, int warn)
{
	t_client *client;
	time_t now;

	now = time(NULL);

	// Update the client's counters so info is current. Hold the list lock for the walk.
	LOCK_CLIENT_LIST();
	firewall_counters_update();

	client = client_list_find_by_any(arg, arg, arg);

	if (client) {
		fprintf(fp, "{\n");

		if (warn) {
			json_write_deprecation_warning(fp);
			fputs(",\n", fp);
		}

		status_json_client(fp, client, now, indent);
		fprintf(fp, "}\n");
	} else if (warn) {
		fprintf(fp, "{\n");
		json_write_deprecation_warning(fp);
		fputs("\n}\n", fp);
	} else {
		fprintf(fp, "{}\n");
	}

	UNLOCK_CLIENT_LIST();
}

static void
status_json_all(FILE *fp, char *indent, int warn)
{
	t_client *client;
	time_t now;
	t_MAC *trust_mac;
	s_config *config;
	int count = 0;

	now = time(NULL);

	config = config_get_config();

	// Update the client's counters so info is current. Hold the list lock for the walk.
	LOCK_CLIENT_LIST();
	firewall_counters_update();

	fprintf(fp, "{\n");

	if (warn) {
		json_write_deprecation_warning(fp);
		fputs(",\n", fp);
	}

	fprintf(fp, "  \"client_list_length\":\"%d\",\n", get_client_list_length());

	client = client_get_first_client();

	fprintf(fp, "  \"clients\":{\n");

	while (client != NULL) {
		fprintf(fp, "%s\"%s\":{\n", indent, client->mac);
		status_json_client(fp, client, now, indent);

		client = client->next;
		if (client) {
			fprintf(fp, "%s},\n", indent);
		} else {
			fprintf(fp, "%s}\n", indent);
		}
	}

	UNLOCK_CLIENT_LIST();

	// Trusted mac list. The client-list lock was released above.
	LOCK_CONFIG();

	if (config->trustedmaclist != NULL) {
		fprintf(fp, "  },\n");
		// count the number of trusted mac addresses
		for (trust_mac = config->trustedmaclist; trust_mac != NULL; trust_mac = trust_mac->next) {
			count++;
		}

		// output the count of trusted macs and list them in json array format
		fprintf(fp, "  \"trusted_list_length\":\"%d\",\n", count);
		fprintf(fp, "  \"trusted\":[\n");

		for (trust_mac = config->trustedmaclist; trust_mac != NULL; trust_mac = trust_mac->next) {

			if (count > 1) {
				fprintf(fp, "    \"%s\",\n", trust_mac->mac);
				count--;
			} else {
				fprintf(fp, "    \"%s\"\n", trust_mac->mac);
			}
		}

		fprintf(fp, "  ],\n");
	} else {
		fprintf(fp, "  },\n");
	}

	UNLOCK_CONFIG();
	status_write_preemptive_array(fp);
	fprintf(fp, "\n}\n");
}

static void
status_json_body(FILE *fp, const char *arg, int warn, int legacy_arg_len)
{
	char indent[5] = {0};
	int one;

	if (arg == NULL) {
		arg = "";
	}

	debug(LOG_DEBUG, "arg [%s %d]", arg, (int)strlen(arg));

	if (legacy_arg_len) {
		one = (strlen(arg) > 6);
	} else {
		one = (arg[0] != '\0');
	}

	if (one) {
		status_json_one(fp, arg, indent, warn);
	} else {
		snprintf(indent, sizeof(indent), "%s", "    ");
		status_json_all(fp, indent, warn);
	}
}

void
control_clients(FILE *fp, const char *arg)
{
	// Any non-empty argument selects one client (including short IPv6 such as ::1)
	status_json_body(fp, arg, 0, 0);
}

void
control_json(FILE *fp, const char *arg)
{
	// Keep the previous "argument longer than 6 characters" rule for one vs all
	status_json_body(fp, arg, 1, 1);
}


unsigned short
rand16(void)
{
	static int been_seeded = 0;

	if (!been_seeded) {
		unsigned int seed = 0;
		struct timeval now;

		// not a very good seed but what the heck, it needs to be quickly acquired
		gettimeofday(&now, NULL);
		seed = now.tv_sec ^ now.tv_usec ^ (getpid() << 16);

		srand(seed);
		been_seeded = 1;
	}

	/* Some rand() implementations have less randomness in low bits
	 than in high bits, so we only pay attention to the high ones.
	 But most implementations don't touch the high bit, so we
	 ignore that one.
	 */
	return( (unsigned short) (rand() >> 15) );
}

int 
semver_is_outdated(const char *version, const char *min_version)
{
	int major, minor, patch;
	int min_major, min_minor, min_patch;

	if (sscanf(min_version, "%d.%d.%d", &min_major, &min_minor, &min_patch) != 3) {
		debug(LOG_ERR, "BUG: Invalid minimum version format: %s", min_version);
		return 1; // assume outdated
	}

	if (sscanf(version, "%d.%d.%d", &major, &minor, &patch) != 3) {
		debug(LOG_ERR, "Invalid version format: %s", version);
		return 1; // assume outdated
	}

	return (
			major < min_major ||
			(major == min_major && minor < min_minor) ||
			(major == min_major && minor == min_minor && patch < min_patch)
		);
}
