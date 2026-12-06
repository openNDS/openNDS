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

/** @file auth.c
    @brief Authentication handling thread
    @author Copyright (C) 2004 Alexandre Carmel-Veilleux <acv@miniguru.ca>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <unistd.h>
#include <syslog.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <spawn.h>
#include <net/if.h>
#include <sys/stat.h>

#include "safe.h"
#include "conf.h"
#include "common.h"
#include "debug.h"
#include "auth.h"
#include "firewall.h"
#include "client_list.h"
#include "util.h"
#include "fas.h"
#include "http_microhttpd_utils.h"
#include "http_microhttpd.h"
#include "lib/log.h"
#include "lib/session.h"
#include "lib/net.h"
#include "gateway.h"
#include "lib/cfg.h"
#include "lib/dns.h"
#include "main.h"
#include "lib/binauth.h"
#include "lib/spawn.h"

#define ENABLE 1
#define DISABLE 0

extern pthread_mutex_t client_list_mutex;
extern pthread_mutex_t config_mutex;

// Count number of authentications
unsigned int authenticated_since_start = 0;

/* Saved sessions are not written until the first checkinterval has run,
 * so a quick restart does not lose the sessions saved by the last run.
 * Later writes include still-pending restores. They are not written again
 * once the clients are logged out for a shutdown.
 */
static int sessions_ready = 0;

/* The sessions file is also written every checkinterval, so the quota left
 * is up to date if openNDS stops without a shutdown. Set this to 0 to write
 * it only when a client logs in or out and at shutdown (less flash wear when
 * log_mountpoint is on flash or USB).
 */
#define SAVE_SESSIONS_EACH_CHECK 1

static int sessions_frozen = 0;

/* A file in the log directory */
static const char *log_path(const char *name, char *out, size_t out_size)
{
	s_config *config = config_get_config();
	char logdir[512];

	if (log_logdir(config->tmpfsmountpoint, config->log_mountpoint, logdir, sizeof(logdir)) != 0) {
		logdir[0] = '\0';
	}

	snprintf(out, out_size, "%s%s", logdir, name);
	return out;
}

static const char *binauthlog_path(char *out, size_t out_size)
{
	return log_path("binauthlog.log", out, out_size);
}

/* Save what each authenticated client has left, so a restart can restore it.
 * The caller holds the client list lock.
 */
static void save_sessions(void)
{
	s_config *config = config_get_config();
	struct session_record *records;
	struct session_record *record;
	struct session_record *pending;
	t_client *client;
	char path[600];
	char logdir[512];
	time_t now;
	int count = 0;
	int size = 0;
	int npending;
	int copied;
	int i;
	int j;

	if (sessions_ready == 0 || sessions_frozen == 1) {
		return;
	}

	npending = session_pending_count();

	for (client = client_get_first_client(); client != NULL; client = client->next) {
		size++;
	}

	records = calloc((size_t)size + (size_t)npending + 1, sizeof(*records));

	if (records == NULL) {
		debug(LOG_ERR, "Out of memory saving sessions");
		return;
	}

	for (client = client_get_first_client(); client != NULL; client = client->next) {
		if (client->fw_connection_state != FW_MARK_AUTHENTICATED && client->fw_connection_state != FW_MARK_AUTH_BLOCKED) {
			continue;
		}

		record = &records[count];

		// A used up quota is not saved: the client is about to be logged out
		if (session_quota_left(client->upload_quota, client->counters.outgoing, &record->upload_quota) != 0) {
			continue;
		}

		if (session_quota_left(client->download_quota, client->counters.incoming, &record->download_quota) != 0) {
			continue;
		}

		snprintf(record->mac, sizeof(record->mac), "%s", client->mac);
		record->session_end = (long long)client->session_end;
		record->upload_rate = client->upload_rate;
		record->download_rate = client->download_rate;
		record->idle_timeout = client->idle_timeout;

		if (client->custom != NULL && strlen(client->custom) < sizeof(record->custom)) {
			snprintf(record->custom, sizeof(record->custom), "%s", client->custom);
		}

		count++;
	}

	// Still-pending restores stay in the same store so a later restart can retry them
	if (npending > 0) {
		pending = calloc((size_t)npending, sizeof(*pending));

		if (pending != NULL) {
			now = time(NULL);
			copied = session_pending_copy(pending, npending);

			for (i = 0; i < copied; i++) {
				if (!session_pending_keep(&pending[i], now, 0)) {
					continue;
				}

				for (j = 0; j < count; j++) {
					if (strcasecmp(records[j].mac, pending[i].mac) == 0) {
						break;
					}
				}

				if (j < count) {
					continue;
				}

				records[count] = pending[i];
				count++;
			}

			free(pending);
		}
	}

	if (log_logdir(config->tmpfsmountpoint, config->log_mountpoint, logdir, sizeof(logdir)) == 0) {
		mkdir(logdir, 0755);
	}

	if (session_store_write(log_path(SESSION_STORE, path, sizeof(path)), records, count) != 0) {
		debug(LOG_ERR, "Unable to save the sessions to [%s]", path);
	} else {
		debug(LOG_DEBUG, "Saved [%d] session(s) to [%s]", count, path);
	}

	free(records);
}

/* Is mac in the UCI preemptivemac list? Those clients are authenticated from the list. */
int auth_is_preemptive_mac(const char *mac)
{
	struct session_auth defaults;
	struct session_auth entry;
	char list[MID_BUF];
	char *rest;
	char *line;

	if (cfg_get_list("opennds", "opennds", "preemptivemac", "\n", list, sizeof(list)) != 0) {
		return 0;
	}

	memset(&defaults, 0, sizeof(defaults));
	rest = list;

	while ((line = strsep(&rest, "\n")) != NULL) {
		if (session_preemptive_parse(line, &defaults, &entry) == 0 && strcasecmp(entry.mac, mac) == 0) {
			return 1;
		}
	}

	return 0;
}

/* After a restart from v11, there are no saved sessions yet. Restore from
 * authlog.log, as v11 did: the time left with the global rates and quotas.
 * A client whose last BinAuth event was a logout other than at shutdown is
 * not restored.
 */
static int restore_from_authlog(time_t now)
{
	s_config *config = config_get_config();
	struct session_auth auth;
	struct session_record rec;
	char authlog[600];
	char binauthlog[600];
	char line[256];
	char method[64];
	long long session_end;
	long long left;
	FILE *fp;
	int count = 0;

	fp = fopen(log_path("authlog.log", authlog, sizeof(authlog)), "r");

	if (fp == NULL) {
		return 0;
	}

	binauthlog_path(binauthlog, sizeof(binauthlog));

	while (fgets(line, sizeof(line), fp) != NULL) {
		memset(&auth, 0, sizeof(auth));

		if (session_authlog_parse(line, auth.mac, sizeof(auth.mac), &session_end) != 0) {
			continue;
		}

		if (auth_is_preemptive_mac(auth.mac)) {
			continue;
		}

		if (session_end != 0) {
			left = session_end - (long long)now;

			if (left < SESSION_MIN_LEFT) {
				continue;
			}
		}

		session_last_method(binauthlog, auth.mac, method, sizeof(method));

		if (strstr(method, "deauth") != NULL && strstr(method, "shutdown_deauth") == NULL) {
			continue;
		}

		auth.upload_rate = config->upload_rate;
		auth.download_rate = config->download_rate;
		auth.upload_quota = config->upload_quota;
		auth.download_quota = config->download_quota;
		snprintf(auth.custom, sizeof(auth.custom), "%s", SESSION_RESTORE_V11_CUSTOM);

		memset(&rec, 0, sizeof(rec));
		snprintf(rec.mac, sizeof(rec.mac), "%s", auth.mac);
		rec.session_end = session_end;
		rec.upload_rate = auth.upload_rate;
		rec.download_rate = auth.download_rate;
		rec.upload_quota = auth.upload_quota;
		rec.download_quota = auth.download_quota;
		snprintf(rec.custom, sizeof(rec.custom), "%s", auth.custom);

		if (session_pending_add(&rec) == 0) {
			count++;
		}
	}

	fclose(fp);
	return count;
}

/* Hold the sessions saved by the last run, and retry them each
 * checkinterval until the client is active or the session is no longer valid.
 */
void auth_restore_sessions(void)
{
	s_config *config = config_get_config();
	struct session_record *records = NULL;
	char path[600];
	time_t now = time(NULL);
	int count = 0;
	int queued = 0;
	int rc;
	int i;

	// Trusted only: the portal logs nobody in, so no session is restored either
	if (config->login_option_enabled == LOGIN_OPTION_TRUSTED_ONLY) {
		debug(LOG_NOTICE, "Trusted only mode (login_option_enabled 4): saved sessions are not restored");
		return;
	}

	rc = session_store_read(log_path(SESSION_STORE, path, sizeof(path)), &records, &count);

	if (rc == 1) {
		queued = restore_from_authlog(now);
		debug(LOG_NOTICE, "No saved sessions, [%d] client(s) held from the authlog", queued);
		return;
	}

	if (rc != 0) {
		debug(LOG_ERR, "Unable to read the saved sessions [%s]", path);
		return;
	}

	for (i = 0; i < count; i++) {
		if (auth_is_preemptive_mac(records[i].mac)) {
			continue;
		}

		if (session_pending_add(&records[i]) == 0) {
			queued++;
		}
	}

	free(records);
	debug(LOG_NOTICE, "[%d] saved session(s) held to restore when the client is active", queued);
}

/* Authenticate a client from the pre-emptive auth queue.
 * A client that is not on the client list is added, by mac, if it is
 * connected to the gateway interface and pre-emptive authentication is
 * allowed.
 */
static void
client_auth(const struct session_auth *entry)
{
	s_config *config = config_get_config();
	t_client *client;
	unsigned id;
	char ip[NET_ADDR_SIZE];
	char mac[NET_MAC_SIZE];
	char loginfo[256];
	long long seconds = 60LL * config->sessiontimeout;
	time_t now = time(NULL);

	debug(LOG_DEBUG, "Entering client_auth [%s] seconds [%lld] restore [%d]", entry->mac, entry->seconds, entry->restore);

	// Trusted only: saved sessions are not restored. A UCI preemptivemac is honoured.
	if (!session_queue_allowed(config->login_option_enabled == LOGIN_OPTION_TRUSTED_ONLY,
			entry->restore, auth_is_preemptive_mac(entry->mac))) {
		debug(LOG_DEBUG, "Trusted only mode: [%s] is not authenticated from the queue", entry->mac);
		return;
	}

	if (entry->seconds > 0) {
		seconds = entry->seconds;
	}

	// A UCI preemptivemac or a restored session is honoured only while the client is active.
	// A restored session that is not active stays pending and is tried again next checkinterval.
	if (!client_active_on_gateway(entry->mac, ip, sizeof(ip), mac, sizeof(mac))) {
		debug(LOG_DEBUG, "Client [%s] is not active on the gateway interface", entry->mac);
		return;
	}

	LOCK_CLIENT_LIST();
	client = client_list_find_by_mac(entry->mac);
	id = client ? client->id : 0;

	if (!id && config->allow_preemptive_authentication == 1) {
		debug(LOG_DEBUG, "Pre-emptive Authentication: Client [%s] is on our subnet using interface [%s]",
			ip, config->gw_interface);
		client = client_list_add_client(mac, ip);

		if (client) {
			id = client->id;
			free(client->client_type);
			client->client_type = safe_strdup("preemptive");

			// log the preemptive authentication
			snprintf(loginfo, sizeof(loginfo), "mac=%s, ip=%s, client_type=%s", mac, ip, client->client_type);
			write_ndslog(NULL, loginfo, 0);
		}
	}

	if (!id) {
		debug(LOG_DEBUG, "Client is not in client list.");
	} else if (client->fw_connection_state == FW_MARK_PREAUTHENTICATED) {
		client->session_start = now;

		if (seconds > 0) {
			client->session_end = now + seconds;
		} else {
			client->session_end = 0;
		}

		client->upload_rate = entry->upload_rate;
		client->download_rate = entry->download_rate;
		client->upload_quota = entry->upload_quota;
		client->download_quota = entry->download_quota;
		client->idle_timeout = entry->idle_timeout;

		// A restored session keeps its own end time and limits
		if (entry->restore) {
			client->session_end_explicit = 1;
			client->restored = 1;
		}

		debug(LOG_DEBUG, "auth_client: client session start time [ %lu ], end time [ %lu ]", now, client->session_end);

		auth_client_auth_nolock(id, "preemptive_auth", entry->custom);
		client->restored = 0;

		if (entry->restore) {
			session_pending_remove(entry->mac);
		}
	} else if (entry->restore) {
		if (client->fw_connection_state == FW_MARK_AUTHENTICATED
				|| client->fw_connection_state == FW_MARK_AUTH_BLOCKED) {
			// Already authenticated another way: do not restore again
			session_pending_remove(entry->mac);
		}
	}

	UNLOCK_CLIENT_LIST();
	debug(LOG_DEBUG, "Exiting client_auth...");
}

/* A level 3 or 4 FAS is told about each deauth. The FAS thread sends it. */
static void send_deauth_to_fas(const char *deauth_info)
{
	if (fas_send_deauthed(deauth_info) != 0) {
		debug(LOG_DEBUG, "No FAS thread, so the deauth is not sent to a FAS");
	}
}

int auth_binauth_builtin(int argc, char *argv[], struct binauth_result *result)
{
	s_config *config = config_get_config();
	struct binauth_context ctx;
	struct log_place place;
	char clientif[256];
	char value[32];
	long long reauth_interval = 0;

	place.mounts = "/proc/mounts";
	place.tmpfs = config->tmpfsmountpoint;
	place.log_mountpoint = config->log_mountpoint;
	place.max_entries = (long long)config->max_log_entries;

	clientif[0] = '\0';

	if (argc > 1 && argv[1] != NULL && argv[1][0] != '\0') {
		get_client_interface(clientif, sizeof(clientif), argv[1]);
	}

	// Read every time, as check_reauth_interval.sh did, so a change needs no restart
	if (cfg_get_option("opennds", "opennds", "reauth_interval", value, sizeof(value)) == 0) {
		reauth_interval = strtoll(value, NULL, 10);
	}

	memset(&ctx, 0, sizeof(ctx));
	ctx.now = time(NULL);
	ctx.tmpfs = config->tmpfsmountpoint;
	ctx.place = &place;
	ctx.clientif = clientif;
	ctx.reauth_interval = reauth_interval;
	ctx.hook = config->custombinauth;
	ctx.hook_shell = "/bin/sh";
	ctx.hook_timeout_ms = BINAUTH_HOOK_TIMEOUT_MS;
	ctx.ndspid = (int)getpid();

	debug(LOG_DEBUG, "binauth action [ %s ]", argc > 0 ? argv[0] : "");

	if (binauth_run(&ctx, argc, argv, result) != 0) {
		debug(LOG_ERR, "BinAuth: wrong arguments for [ %s ]", argc > 0 ? argv[0] : "");
		return 1;
	}

	if (result->reauth_refused) {
		debug(LOG_NOTICE, "clientmac [%s] attempted login before reauth interval expired", argv[1]);
	}

	if (result->hook == BINAUTH_HOOK_MISSING) {
		debug(LOG_ERR, "custom binauth script [ %s ] not found", config->custombinauth);
	} else if (result->hook == BINAUTH_HOOK_FAILED && result->hook_status == SPAWN_ERR_TIMEOUT) {
		debug(LOG_ERR, "custom binauth script [ %s ] did not finish within %d seconds, so the client is refused",
			config->custombinauth, BINAUTH_HOOK_TIMEOUT_MS / 1000);
	} else if (result->hook == BINAUTH_HOOK_FAILED) {
		debug(LOG_ERR, "custom binauth script [ %s ] failed: %s", config->custombinauth, spawn_strerror(result->hook_status));
	}

	debug(LOG_DEBUG, "BinAuth log: %s", result->loginfo);

	if (result->deauth) {
		send_deauth_to_fas(result->deauth_info);
	}

	return result->exitlevel;
}

static int binauth_action(t_client *client, const char *reason, const char *customdata)
{
	s_config *config = config_get_config();
	time_t now = time(NULL);
	int seconds = 60 * config->sessiontimeout;
	unsigned long int sessionstart;
	unsigned long int sessionend;
	char *deauth = "deauth";
	char *client_auth = "client_auth";
	char *ndsctl_auth = "ndsctl_auth";
	const char *custom_arg;
	char *custom_copy;
	char *binauth_argv[9];
	char incoming[32];
	char outgoing[32];
	char session_start_arg[32];
	char session_end_arg[32];
	struct binauth_result *result;
	int ret = 1;
	int rc = 0;

	/* Deauth does not pass a new string. Keep the one stored at authentication.
	   Copy before free: that stored value may be the source. */
	custom_arg = customdata;

	if ((!custom_arg || custom_arg[0] == '\0') && client->custom && client->custom[0] != '\0') {
		custom_arg = client->custom;
	}

	if (!custom_arg || custom_arg[0] == '\0') {
		custom_arg = "ZW1wdHk=";
	}

	custom_copy = safe_strdup(custom_arg);
	debug(LOG_DEBUG, "customdata=%s", custom_copy);
	free(client->custom);
	client->custom = custom_copy;
	custom_arg = client->custom;
	debug(LOG_DEBUG, "binauth_action: client->custom [%s]", client->custom);

	// get client's current session start and end
	sessionstart = client->session_start;
	sessionend = client->session_end;
	debug(LOG_DEBUG, "binauth_action client: seconds=%lu, sessionstart=%lu, sessionend=%lu", seconds, sessionstart, sessionend);

	// Check for client_auth reason
	if (strstr(reason, client_auth) != NULL) {
		sessionstart = now;
	}

	// Check for a deauth reason
	if (strstr(reason, deauth) != NULL) {
		sessionend = now;
	}

	// Check for ndsctl_auth reason
	if (strstr(reason, ndsctl_auth) != NULL) {
		sessionstart = now;
	}

	// ndsctl will deadlock if run within the custom binauth script so lock it.
	// But if a call to ndsctl auth or deauth brought us here then it is locked already.
	if (strstr(reason, deauth) == NULL && strstr(reason, ndsctl_auth) == NULL) {
		ret = ndsctl_lock();
	}

	debug(LOG_DEBUG, "BinAuth %s - client session end time: [ %lu ]", reason, sessionend);

	safe_snprintf(incoming, sizeof(incoming), "%llu", client->counters.incoming);
	safe_snprintf(outgoing, sizeof(outgoing), "%llu", client->counters.outgoing);
	safe_snprintf(session_start_arg, sizeof(session_start_arg), "%lu", sessionstart);
	safe_snprintf(session_end_arg, sizeof(session_end_arg), "%lu", sessionend);

	binauth_argv[0] = (char *)(reason ? reason : "unknown");
	binauth_argv[1] = client->mac ? client->mac : (char *)"";
	binauth_argv[2] = incoming;
	binauth_argv[3] = outgoing;
	binauth_argv[4] = session_start_arg;
	binauth_argv[5] = session_end_arg;
	binauth_argv[6] = client->token ? client->token : (char *)"";
	binauth_argv[7] = (char *)custom_arg;
	binauth_argv[8] = NULL;

	debug(LOG_DEBUG, "BinAuth arguments: [%s] [%s] [%s] [%s] [%s] [%s] [%s] [%s]",
		binauth_argv[0], binauth_argv[1], binauth_argv[2], binauth_argv[3],
		binauth_argv[4], binauth_argv[5], binauth_argv[6], binauth_argv[7]);

	result = safe_calloc(sizeof(*result));
	rc = auth_binauth_builtin(8, binauth_argv, result);
	free(result);

	debug(LOG_DEBUG, "binauth return code %d", rc);

	if (strstr(reason, deauth) == NULL && strstr(reason, ndsctl_auth) == NULL) {
		// unlock ndsctl
		if (ret == 0) {
			ndsctl_unlock();
		}
	}

	return rc;
}

static int auth_change_state(t_client *client, const unsigned int new_state, const char *reason, const char *customdata)
{
	s_config *config = config_get_config();
	const unsigned int state = client->fw_connection_state;
	const time_t now = time(NULL);
	char binauthlog[600];
	int action;
	int exitcode;
	time_t sessionseconds_binauth;
	int session_end_explicit;
	unsigned long long int upload_rate;		/**< @brief Client Upload rate limit, kb/s */
	unsigned long long int download_rate;		/**< @brief Client Download rate limit, kb/s */
	unsigned long long int uprate;			/**< @brief Current Client Upload rate, kb/s */
	unsigned long long int downrate;		/**< @brief Client Download rate, kb/s */
	unsigned long long int upload_quota;		/**< @brief Client Upload quota, kB */
	unsigned long long int download_quota;		/**< @brief Client Download quota, kB */
	int idle_timeout;				/**< @brief Client idle timeout, minutes */

	if (state == new_state) {
		return -1;
	} else if (state == FW_MARK_PREAUTHENTICATED) {
		if (new_state == FW_MARK_AUTHENTICATED) {

			// Read and clear the flag here, so it cannot outlive this attempt if binauth refuses
			session_end_explicit = client->session_end_explicit;
			client->session_end_explicit = 0;

			exitcode = binauth_action(client, reason, customdata);

			if (exitcode != 0) {
				return 1;
			}

			firewall_authenticate(client);

			// Get parameters assigned by binauth, default to 0 if none assigned
			sessionseconds_binauth = 0;
			upload_rate = 0;
			download_rate = 0;
			upload_quota = 0;
			download_quota = 0;
			idle_timeout = 0;

			// A restored session keeps its own limits
			if (client->restored == 0) {
				struct session_quotas quotas;

				session_quotas_by_mac(config->tmpfsmountpoint, binauthlog_path(binauthlog, sizeof(binauthlog)), client->mac, &quotas);
				debug(LOG_DEBUG, "assigned parameters [ %lld %lld %lld %lld %lld %lld ]",
					quotas.sessiontimeout,
					quotas.upload_rate,
					quotas.download_rate,
					quotas.upload_quota,
					quotas.download_quota,
					quotas.idle_timeout
				);

				if (quotas.sessiontimeout > 0) {
					sessionseconds_binauth = 60 * quotas.sessiontimeout;
				}

				if (quotas.upload_rate > 0) {
					upload_rate = (unsigned long long)quotas.upload_rate;
				}

				if (quotas.download_rate > 0) {
					download_rate = (unsigned long long)quotas.download_rate;
				}

				if (quotas.upload_quota > 0) {
					upload_quota = (unsigned long long)quotas.upload_quota;
				}

				if (quotas.download_quota > 0) {
					download_quota = (unsigned long long)quotas.download_quota;
				}

				idle_timeout = session_idle_clamp(quotas.idle_timeout);
			}

			debug(LOG_DEBUG, "sessionseconds_binauth [ %ld ]", (long)sessionseconds_binauth);

			/* The caller (ndsctl auth, client_auth or preemptive_auth) has already set session_end,
			   from its own duration or the global sessiontimeout. Zero from binauth is "no override".
			   A duration given explicitly to ndsctl auth is never overridden. */
			if (sessionseconds_binauth > 0 && session_end_explicit == 0) {
				client->session_end = now + sessionseconds_binauth;
			}

			/* A zero from the quota script is "no override", not "replace with the global".
			   Apply the global only when this client does not already have a value. */
			if (upload_rate != 0) {
				client->upload_rate = upload_rate;
			} else if (client->upload_rate == 0) {
				client->upload_rate = config->upload_rate;
			}

			if (download_rate != 0) {
				client->download_rate = download_rate;
			} else if (client->download_rate == 0) {
				client->download_rate = config->download_rate;
			}

			if (upload_quota != 0) {
				client->upload_quota = upload_quota;
			} else if (client->upload_quota == 0) {
				client->upload_quota = config->upload_quota;
			}

			if (download_quota != 0) {
				client->download_quota = download_quota;
			} else if (client->download_quota == 0) {
				client->download_quota = config->download_quota;
			}

			/* A zero from BinAuth is "no override": the client keeps the idle timeout it was given,
			   or 0, which is the authidletimeout option. */
			if (idle_timeout != 0) {
				client->idle_timeout = idle_timeout;
			}

			debug(LOG_DEBUG, "auth_change_state > authenticated - download_rate [%llu] upload_rate [%llu] ",
				client->download_rate,
				client->upload_rate
			);

			// The limits are now set. A client with any limit must not have its flows offloaded.
			firewall_offload_update(client);

			client->window_start = now;
			client->window_counter = config->rate_check_window;
			client->initial_loop = 1;
			client->counters.in_window_start = client->counters.incoming;
			client->counters.out_window_start = client->counters.outgoing;


			free(client->custom);

			if (customdata && strlen(customdata) > 0) {
				client->custom = safe_strdup(customdata);
			} else {
				client->custom = safe_strdup("bmE=");
			}

			debug(LOG_DEBUG, "auth_change_state: client->custom=%s ", client->custom);

			action = ENABLE;

			// Update all the counters. The allow rules are already installed.
			// If this fails, remove them before the client stays preauthenticated.
			if (-1 == firewall_counters_update()) {
				debug(LOG_ERR, "Could not get counters from firewall!");
				firewall_deauthenticate(client);
				return -1;
			}


			if (config->download_unrestricted_bursting == 0 && config->download_bucket_ratio > 0) {
				firewall_download_ratelimit_enable(client, action);
				//bit 0 is not set so toggle it to signify rate limiting is on
				client->rate_exceeded = client->rate_exceeded^1;
			}

			if (config->upload_unrestricted_bursting == 0 && config->upload_bucket_ratio > 0) {
				firewall_upload_ratelimit_enable(client, action);
				//bit 1 is not set so toggle it to signify rate limiting is on
				client->rate_exceeded = client->rate_exceeded^2;
			}

			client->fw_connection_state = new_state;
			save_sessions();

		} else if (new_state == FW_MARK_TRUSTED) {
			return -1;
		} else {
			return -1;
		}
	} else if (state == FW_MARK_AUTHENTICATED) {

		if (new_state == FW_MARK_PREAUTHENTICATED) {
			// we now delete the client instead of changing state to preauthenticated
			if (client->cid != NULL && client->cid[0] != '\0') {
				debug(LOG_DEBUG, "Deleting client [ %s ] cid [ %s ] [ %s ]", client->mac, client->cid, reason);
			} else {
				debug(LOG_DEBUG, "Deleting client [ %s ] [ %s ]", client->mac, reason);
			}
			firewall_deauthenticate(client);
			binauth_action(client, reason, customdata);

			client_list_delete(client);
			save_sessions();

		} else if (new_state == FW_MARK_AUTH_BLOCKED) {
			client->window_start = now;
			client->window_counter = config->rate_check_window;
			client->initial_loop = 1;
			client->counters.in_window_start = client->counters.incoming;
			client->counters.out_window_start = client->counters.outgoing;

			action = ENABLE;

			// Update all the counters
			if (-1 == firewall_counters_update()) {
				debug(LOG_ERR, "Could not get counters from firewall!");
				return -1;
			}

			debug(LOG_DEBUG, "auth_change_state: state=%x, new state=%x ", client->fw_connection_state, new_state);

			if (config->download_unrestricted_bursting == 0 && config->download_bucket_ratio > 0) {
				firewall_download_ratelimit_enable(client, action);
				/* Bit 0 matches the download limit rule. It may already be set. */
				client->rate_exceeded |= 1;
			}

			if (config->upload_unrestricted_bursting == 0 && config->upload_bucket_ratio > 0) {
				firewall_upload_ratelimit_enable(client, action);
				/* Bit 1 matches the upload limit rule. It may already be set. */
				client->rate_exceeded |= 2;
			}

			client->fw_connection_state = new_state;

			binauth_action(client, reason, customdata);

		} else if (new_state == FW_MARK_TRUSTED) {
			return -1;
		} else {
			return -1;
		}
	} else if (state == FW_MARK_TRUSTED) {
		if (new_state == FW_MARK_PREAUTHENTICATED) {
			return -1;
		} else if (new_state == FW_MARK_AUTHENTICATED) {
			return -1;
		} else {
			return -1;
		}
	} else {
		return -1;
	}

	return 0;
}

/* Queue the clients in the UCI preemptivemac list that are active on the
 * gateway interface (a usable IPv4 or IPv6 neighbour entry) and are not
 * already authenticated. A DHCP lease is not required (IPv6 SLAAC has none).
 */
static void queue_preemptive_macs(void)
{
	s_config *config = config_get_config();
	struct session_auth defaults;
	struct session_auth entry;
	t_client *client;
	char *list;
	char *rest;
	char *line;
	int authed;
	int rc;

	// UCI preemptivemac is honoured in every mode, including trusted only,
	// once the client is active on the gateway interface. Saved sessions are not queued here.
	list = safe_calloc(STATUS_BUF * 64);
	rc = cfg_get_list("opennds", "opennds", "preemptivemac", "\n", list, STATUS_BUF * 64);

	if (rc < 0) {
		debug(LOG_ERR, "Unable to read the preemptivemac list");
	}

	if (rc != 0) {
		free(list);
		return;
	}

	memset(&defaults, 0, sizeof(defaults));
	defaults.upload_rate = config->upload_rate;
	defaults.download_rate = config->download_rate;
	defaults.upload_quota = config->upload_quota;
	defaults.download_quota = config->download_quota;
	rest = list;

	while ((line = strsep(&rest, "\n")) != NULL) {
		if (session_preemptive_parse(line, &defaults, &entry) != 0) {
			debug(LOG_WARNING, "preemptivemac entry without a valid mac [%s]", line);
			continue;
		}

		// skip this client unless it is active on the gateway (IPv4 or IPv6 neighbour)
		if (!client_active_on_gateway(entry.mac, NULL, 0, NULL, 0)) {
			continue;
		}

		// skip this client if already authenticated
		LOCK_CLIENT_LIST();
		client = client_list_find_by_mac(entry.mac);
		authed = 0;

		if (client != NULL && client->fw_connection_state != FW_MARK_PREAUTHENTICATED) {
			authed = 1;
		}

		UNLOCK_CLIENT_LIST();

		if (authed) {
			continue;
		}

		if (session_queue_push(&entry) != 0) {
			debug(LOG_WARNING, "Pre-emptive auth queue is full, [%s] not queued", entry.mac);
		}
	}

	free(list);
}

/* Retry saved sessions that are still valid. Expired sessions and MACs
 * already authenticated another way are dropped. The rest are queued;
 * client_auth restores them if they are active, otherwise they stay pending.
 */
static void queue_pending_restores(void)
{
	struct session_record *records;
	struct session_auth auth;
	t_client *client;
	time_t now;
	int npending;
	int count;
	int authed;
	int i;

	npending = session_pending_count();

	if (npending == 0) {
		return;
	}

	records = calloc((size_t)npending, sizeof(*records));

	if (records == NULL) {
		debug(LOG_ERR, "Out of memory reading pending sessions");
		return;
	}

	now = time(NULL);
	count = session_pending_copy(records, npending);

	for (i = 0; i < count; i++) {
		authed = 0;

		LOCK_CLIENT_LIST();
		client = client_list_find_by_mac(records[i].mac);

		if (client != NULL && client->fw_connection_state != FW_MARK_PREAUTHENTICATED) {
			authed = 1;
		}

		UNLOCK_CLIENT_LIST();

		if (!session_pending_keep(&records[i], now, authed)) {
			session_pending_remove(records[i].mac);
			continue;
		}

		if (session_record_to_auth(&records[i], now, &auth) != 0) {
			session_pending_remove(records[i].mac);
			continue;
		}

		if (session_queue_push(&auth) != 0) {
			debug(LOG_WARNING, "Pre-emptive auth queue is full, pending session [%s] not queued", records[i].mac);
		}
	}

	free(records);
}

/* If option log_mountpoint was refused (it is on the router's flash, or not a mountpoint),
 * warn every LOG_WARN_EVERY_CHECKS checkintervals. The first warning was at startup.
 */
#define LOG_WARN_EVERY_CHECKS 3

static void check_log_mountpoint(void)
{
	static unsigned int checks = 0;

	checks++;

	if (checks % LOG_WARN_EVERY_CHECKS == 0) {
		log_mountpoint_warn();
	}
}

/* walledgarden_fqdn_list and blocklist_fqdn_list need dnsmasq-full. Without it they are
 * not used, and this warns on the first check and then every DNS_WARN_EVERY_CHECKS checks.
 */
static void check_fqdn_lists(void)
{
	static unsigned int checks = 0;

	if (checks % DNS_WARN_EVERY_CHECKS == 0) {
		if (dns_fqdn_lists_configured() && !dns_dnsmasq_has_nftset()) {
			debug_allow_repeat();
			debug(LOG_WARNING, "walledgarden_fqdn_list or blocklist_fqdn_list is set, but dnsmasq-full is not installed,"
				" so these lists are not being used. Install dnsmasq-full (it replaces dnsmasq), then restart openNDS.");
		}
	}

	checks++;
}

/** See if they are still active,
 *  refresh their traffic counters,
 *  remove and deny them if timed out
 */
static void
fw_refresh_client_list(void)
{
	t_client *cp1, *cp2;
	s_config *config = config_get_config();
	const int preauth_idle_timeout_secs = 60 * config->preauth_idle_timeout;
	const int remotes_refresh_interval_secs = 60 * config->remotes_refresh_interval;
	const time_t now = time(NULL);
	unsigned long long int durationsecs;
	unsigned long long int download_bytes, upload_bytes;
	unsigned long long int uprate;
	unsigned long long int downrate;
	int action;
	int client_idle_timeout_secs;
	struct session_auth entry;

	// Check if router is online
	int watchdog = 1;
	int routercheck;
	routercheck = check_routing(watchdog);

	// Without dnsmasq-full the FQDN lists cannot be used: say so every few checkintervals
	check_fqdn_lists();

	// A refused log_mountpoint: say so every few checkintervals
	check_log_mountpoint();

	// Services on the router that clients reach before they log in, such as apmond, may have started or stopped
	fw_auto_rules_refresh();

	if (routercheck > 0) {
		/* If the refresh interval has expired, refresh the downloaded remote files.
			This can be used to update data files or images used by openNDS from storage on a remote server.
			Access to the openNDS router is not required to update these files as openNDS downloads them.
			The primary uses are:
				to provide up to date info to clients.
				to provide adverising content that automatically updates.
		*/

		if (remotes_refresh_interval_secs > 0 ) {
			// Refresh downloaded files with new ones
			if ((config->remotes_last_refresh + remotes_refresh_interval_secs) <= now) {
				download_remotes(1);
				config->remotes_last_refresh = now;
			} else {
				// Check if all required files are present, if any are missing, download them
				download_remotes(0);
			}
		}
	}

	debug(LOG_DEBUG, "Rate Check Window is set to %u period(s) of checkinterval", config->rate_check_window);

	// The gateway IPv6 address may have changed (a delegated prefix arriving, a ULA removed)
	gateway_addresses_check();

	// Update all the counters while the list cannot be freed underneath us.
	LOCK_CLIENT_LIST();

	if (-1 == firewall_counters_update()) {
		debug(LOG_ERR, "Could not get counters from firewall!");
		UNLOCK_CLIENT_LIST();
		return;
	}

	// IPv6 addresses the clients use that have made no portal request
	firewall_learn_ip6();

	for (cp1 = cp2 = client_get_first_client(); NULL != cp1; cp1 = cp2) {
		cp2 = cp1->next;

		if (!(cp1 = client_list_find_by_id(cp1->id))) {
			debug(LOG_ERR, "Client was freed while being re-validated!");
			continue;
		}

		time_t last_updated = cp1->counters.last_updated;

		unsigned int conn_state = cp1->fw_connection_state;

		debug(LOG_DEBUG, "conn_state [%x]", conn_state);

		if (conn_state == FW_MARK_PREAUTHENTICATED) {

			debug(LOG_DEBUG, "last_updated [ %lu ], now [ %lu ], preauth_idle_timeout_secs [ %lu ]",
				last_updated,
				now,
				preauth_idle_timeout_secs
			);


			// Preauthenticated client reached Idle Timeout without authenticating so delete from the client list
			if (preauth_idle_timeout_secs > 0
				&& conn_state == FW_MARK_PREAUTHENTICATED
				&& (last_updated + preauth_idle_timeout_secs) <= now)
				{

				debug(LOG_NOTICE, "Timeout preauthenticated idle user: %s %s, inactive: %lus",
					cp1->ip,
					cp1->mac, now - last_updated
				);

				client_list_delete(cp1);
			}
			continue;
		}

		debug(LOG_INFO, "Client @ %s %s, quotas: ", cp1->ip, cp1->mac);

		debug(LOG_INFO, "	Download DATA quota (kBytes): %llu, used: %llu ", cp1->download_quota, cp1->counters.incoming / 1024);

		debug(LOG_INFO, "	Upload DATA quota (kBytes): %llu, used: %llu \n", cp1->upload_quota, cp1->counters.outgoing / 1024);

		if (cp1->session_end > 0 && cp1->session_end <= now) {
			// Session Timeout so deauthenticate the client

			debug(LOG_NOTICE, "Session end time reached, deauthenticating: %s %s, connected: %lus, in: %llukB, out: %llukB",
				cp1->ip, cp1->mac, (unsigned long)(now - cp1->session_start),
				cp1->counters.incoming / 1024,
				cp1->counters.outgoing / 1024
			);

			auth_change_state(cp1, FW_MARK_PREAUTHENTICATED, "timeout_deauth", NULL);
			continue;

		}

		if (cp1->download_quota > 0 && cp1->download_quota <= (cp1->counters.incoming / 1024)) {
			// Download quota reached so deauthenticate or throttle limit the client

			if (config->fup_download_throttle_rate == 0) {
				debug(LOG_NOTICE, "Download quota exceeded, deauthenticating: %s %s, connected: %lus, in: %llukB, out: %llukB",
					cp1->ip,
					cp1->mac,
					(unsigned long)(now - cp1->session_start),
					cp1->counters.incoming / 1024,
					cp1->counters.outgoing / 1024
				);

				auth_change_state(cp1, FW_MARK_PREAUTHENTICATED, "download_quota_deauth", NULL);
				continue;

			} else {

				if (cp1->download_rate != config->fup_download_throttle_rate) {
					debug(LOG_NOTICE, "Download quota exceeded, throttling: %s %s, connected: %lus, in: %llukB, out: %llukB, rate: %llukbits/s",
						cp1->ip,
						cp1->mac,
						(unsigned long)(now - cp1->session_start),
						cp1->counters.incoming / 1024,
						cp1->counters.outgoing / 1024,
						config->fup_download_throttle_rate
					);

					cp1->download_rate = config->fup_download_throttle_rate;
					auth_change_state(cp1, FW_MARK_AUTH_BLOCKED, "download_throttle", NULL);
				}
			}

		}

		if (cp1->upload_quota > 0 && cp1->upload_quota <= (cp1->counters.outgoing / 1024)) {
			// Upload quota reached so deauthenticate or throttle limit the client

			if (config->fup_upload_throttle_rate == 0) {

				debug(LOG_NOTICE, "Upload quota exceeded, deauthenticating: %s %s, connected: %lus, in: %llukB, out: %llukB",
					cp1->ip,
					cp1->mac,
					(unsigned long)(now - cp1->session_start),
					cp1->counters.incoming / 1024,
					cp1->counters.outgoing / 1024
				);

				auth_change_state(cp1, FW_MARK_PREAUTHENTICATED, "upload_quota_deauth", NULL);
				continue;

			} else {

				if (cp1->upload_rate != config->fup_upload_throttle_rate) {
					debug(LOG_NOTICE, "Upload quota exceeded, throttling: %s %s, connected: %lus, in: %llukB, out: %llukB, rate: %llukbits/s",
						cp1->ip,
						cp1->mac,
						(unsigned long)(now - cp1->session_start),
						cp1->counters.incoming / 1024,
						cp1->counters.outgoing / 1024,
						config->fup_upload_throttle_rate
					);

					cp1->upload_rate = config->fup_upload_throttle_rate;
					auth_change_state(cp1, FW_MARK_AUTH_BLOCKED, "upload_throttle", NULL);
				}
			}

		}

		// The client's own idle timeout, if it has one, replaces authidletimeout
		client_idle_timeout_secs = session_idle_seconds(cp1->idle_timeout, config->auth_idle_timeout);

		if (client_idle_timeout_secs > 0
			&& conn_state == FW_MARK_AUTHENTICATED
			&& (last_updated + client_idle_timeout_secs) <= now) {
			// Authenticated client reached Idle Timeout so deauthenticate the client

			debug(LOG_NOTICE, "Timeout authenticated idle user: %s %s, inactive: %ds, idle timeout: %dm (%s), in: %llukB, out: %llukB",
				cp1->ip, cp1->mac, now - last_updated,
				client_idle_timeout_secs / 60,
				cp1->idle_timeout > 0 ? "client" : "authidletimeout",
				cp1->counters.incoming / 1024,
				cp1->counters.outgoing / 1024
			);

			auth_change_state(cp1, FW_MARK_PREAUTHENTICATED, "idle_deauth", NULL);
			continue;
		}

		// Now we need to process rate quotas, so first refresh the connection state in case it has changed
		conn_state = cp1->fw_connection_state;


		if (conn_state != FW_MARK_PREAUTHENTICATED) {

			debug(LOG_DEBUG, "Window start [%lu] - window counter [%u]",
				cp1->window_start,
				cp1->window_counter
			);

			debug(LOG_DEBUG, "in_window_start [%llu] - out_window_start [%llu]",
				cp1->counters.in_window_start,
				cp1->counters.out_window_start
			);

			durationsecs = ((now - cp1->window_start)+1);
			// Note: 1 second added to prevent divide by zero if this code runs within 1 second of the client being authenticated

			// Calculate actual rates
			download_bytes = (cp1->counters.incoming - cp1->counters.in_window_start);
			upload_bytes = (cp1->counters.outgoing - cp1->counters.out_window_start);
			downrate = (download_bytes / 125 / durationsecs); // kbits/sec
			uprate = (upload_bytes / 125 / durationsecs); // kbits/sec
			cp1->downrate = downrate;
			cp1->uprate = uprate;

			debug(LOG_DEBUG, "durationsecs [%llu] download_bytes [%llu] upload_bytes [%llu] ",
				durationsecs,
				download_bytes,
				upload_bytes
			);

			debug(LOG_INFO, "	Download RATE quota (kbits/s): %llu, Current average download rate (kbits/s): %llu",
				cp1->download_rate, downrate
			);

			debug(LOG_INFO, "	Upload RATE quota (kbits/s): %llu, Current average upload rate (kbits/s): %llu",
				cp1->upload_rate, uprate
			);

			/*	OR with set bit sets the bit in a variable
				AND with set bit checks if bit is set in a variable
				XOR with set bit toggles bit in a variable
				In variable rate_exceeded we are interested in bits zero and one
				Bit zero pertains to download
				Bit one pertains to upload
				So variable can have integer values of 0, 1, 2 or 3
			*/

			// ** ENABLE rate limiting **
			// Has the client exceeded its rate quotas?
			// If so we should enable limiting

			//Handle download rate limiting

			if ((cp1->rate_exceeded&1) == 0) {
				// note checked for bit 0 of rate_exceeded set to 0, it was so we are here 
				if (cp1->download_rate > 0 && cp1->download_rate <= downrate) {
					debug(LOG_INFO, "Download RATE quota reached for: %s %s, in: %llukbits/s, out: %llukbits/s",
						cp1->ip, cp1->mac,
						downrate,
						uprate
					);
					action = ENABLE;

					if (config->download_bucket_ratio > 0) {
						firewall_download_ratelimit_enable(cp1, action);
						//bit 0 is not set so toggle it to signify rate limiting is on
						cp1->rate_exceeded = cp1->rate_exceeded^1;
					} else {
						debug(LOG_INFO, "Download RATE limiting is disabled");
					}
				}
			}

			//Handle upload rate limiting

			if ((cp1->rate_exceeded&2) == 0) {
				// note checked for bit 1 of rate_exceeded set to 0, it was so we are here 
				if (cp1->upload_rate > 0 && cp1->upload_rate <= uprate) {
					debug(LOG_INFO, "Upload RATE quota reached for: %s %s, in: %llukbits/s, out: %llukbits/s",
						cp1->ip, cp1->mac,
						downrate,
						uprate
					);

					action = ENABLE;

					if (config->upload_bucket_ratio > 0) {
						firewall_upload_ratelimit_enable(cp1, action);
						//bit 1 is not set so toggle it to signify rate limiting is on
						cp1->rate_exceeded = cp1->rate_exceeded^2;
					} else {
						debug(LOG_INFO, "Upload RATE limiting is disabled");
					}
				}
			}

			// ** DISABLE or refresh rate limiting **
			// Has ratecheck window expired?
			// Has client rate dropped below threshold?
			// If so we should disable limiting
			if (cp1->window_counter > 1) {
				--cp1->window_counter;
				// skip to next client
				continue;

			} else if (cp1->window_counter < 2) {
				// we have decremented from ratecheckwindow value to expiry
				// so check clients upload and download
				// If rates are below threshold we can disable
				//reset ratecheckwindow
				cp1->window_counter = config->rate_check_window;
				cp1->window_start = now;
				cp1->counters.in_window_start = cp1->counters.incoming;
				cp1->counters.out_window_start = cp1->counters.outgoing;


				//Handle download rate limiting

				if (cp1->download_rate > 0 && (cp1->rate_exceeded&1) == 1) {
					// note checked for bit 0 of rate_exceeded set to 1, it was so we are here 
					if (cp1->download_rate > 0 && cp1->download_rate > downrate) {
						// dropped below threshold

						if (config->download_unrestricted_bursting > 0) {
							//Unrestricted bursting is enabled
							debug(LOG_INFO,
								"Download RATE below quota threshold - bursting allowed: %s %s, in: %llukbits/s, out: %llukbits/s",
								cp1->ip, cp1->mac,
								downrate,
								uprate
							);

							action = DISABLE;
							firewall_download_ratelimit_enable(cp1, action);
							debug(LOG_INFO, "Download Rate Limiting for [%s] [%s] is off", cp1->ip, cp1->mac);
							//bit 0 is set so toggle it to signify rate limiting is off
							cp1->rate_exceeded = cp1->rate_exceeded^1;
						} else {
							// refresh rate limiting
							//Unrestricted bursting is disabled
							debug(LOG_DEBUG, "Refreshing Download Rate Limiting for [%s] [%s]", cp1->ip, cp1->mac);
							action = DISABLE;
							debug(LOG_DEBUG, "Refresh - Disabling Download Rate Limiting for [%s] [%s]", cp1->ip, cp1->mac);
							firewall_download_ratelimit_enable(cp1, action);
							action = ENABLE;
							debug(LOG_DEBUG, "Refresh - Enabling Download Rate Limiting for [%s] [%s]", cp1->ip, cp1->mac);
							firewall_download_ratelimit_enable(cp1, action);
						}
					} else {
						// still above threshold
						// refresh rate limiting
						debug(LOG_DEBUG, "Above threshold - Refreshing Download Rate Limiting for [%s] [%s]", cp1->ip, cp1->mac);
						action = DISABLE;
						firewall_download_ratelimit_enable(cp1, action);
						action = ENABLE;
						firewall_download_ratelimit_enable(cp1, action);
					}
				}

				//Handle upload rate limiting
				debug(LOG_DEBUG, "cp1->upload_rate: %llu uprate: %llu", cp1->upload_rate, uprate);

				if (cp1->upload_rate > 0 && (cp1->rate_exceeded&2) == 2) {
					// note checked for bit 1 of rate_exceeded set to 1, it was so we are here 
					if (cp1->upload_rate > 0 && cp1->upload_rate > uprate) {

						if (config->upload_unrestricted_bursting > 0) {
							debug(LOG_INFO,
								"Upload RATE below quota threshold - bursting allowed: %s %s, in: %llukbits/s, out: %llukbits/s",
								cp1->ip, cp1->mac,
								downrate,
								uprate
							);

							action = DISABLE;
							firewall_upload_ratelimit_enable(cp1, action);
							debug(LOG_INFO, "Upload Rate Limiting for [%s] [%s] is off", cp1->ip, cp1->mac);
							//bit 1 is set so toggle it to signify rate limiting is off
							cp1->rate_exceeded = cp1->rate_exceeded^2;
						} else {
							// refresh rate limiting
							action = DISABLE;
							firewall_upload_ratelimit_enable(cp1, action);
							action = ENABLE;
							firewall_upload_ratelimit_enable(cp1, action);
						}
					} else {
						// refresh rate limiting
						debug(LOG_DEBUG, "Above threshold - Refreshing Upload Rate Limiting for [%s] [%s]", cp1->ip, cp1->mac);
						action = DISABLE;
						firewall_upload_ratelimit_enable(cp1, action);
						action = ENABLE;
						firewall_upload_ratelimit_enable(cp1, action);
					}
				}
			}
		}
	}

	// Keep the saved sessions up to date with what each client has used
	if (SAVE_SESSIONS_EACH_CHECK) {
		save_sessions();
	}

	UNLOCK_CLIENT_LIST();

	// Queue the clients in the preemptivemac list and any still-pending
	// saved sessions, then authenticate the queue.
	// Not while openNDS is stopping: the clients have just been deauthenticated.
	if (!opennds_shutdown_requested()) {
		queue_preemptive_macs();
		queue_pending_restores();

		while (session_queue_pop(&entry) == 1) {
			client_auth(&entry);
		}
	}

	debug(LOG_DEBUG, "done with preemptive_auth checks");

	// The first check has run: later saves can include live and still-pending sessions
	if (sessions_ready == 0) {
		LOCK_CLIENT_LIST();
		sessions_ready = 1;
		save_sessions();
		UNLOCK_CLIENT_LIST();
	}
}

/* The watchdog's check, as libopennds.sh mhdcheck did it: write the
 * heartbeat, then give the web server up to four tries, a second apart.
 * Returns 1 if the web server must be restarted.
 * The nftables ruleset is checked by thread_fw_check (firewall.c),
 * which puts it back if it has gone.
 */
static int watchdog_check(void)
{
	s_config *config = config_get_config();
	int mhd_ok = 0;
	int tic;

	if (session_heartbeat_write(config->tmpfsmountpoint, time(NULL)) != 0) {
		debug(LOG_ERR, "Unable to write the heartbeat");
	}

	for (tic = 0; tic < 4 && mhd_ok == 0; tic++) {
		if (tic > 0) {
			sleep(1);
		}

		mhd_ok = session_mhd_alive(config->gw_address, 1000);
	}

	if (mhd_ok == 0) {
		return 1;
	}

	return 0;
}

/** Launched in its own thread.
 *  This just wakes up every config.checkinterval seconds: it runs the
 *  watchdog checks and calls fw_refresh_client_list()
 */
void *
thread_client_timeout_check(void *arg)
{
	pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
	pthread_mutex_t cond_mutex = PTHREAD_MUTEX_INITIALIZER;
	struct timespec timeout;
	s_config *config = config_get_config();

	(void)arg;

	while (1) {
		// check gateway mac
		{
			char *new_mac = get_iface_mac(config->gw_interface);

			free(config->gw_mac);
			config->gw_mac = new_mac;
		}
		debug(LOG_DEBUG, "Watchdog: Gateway Interface [%s], mac [%s]", config->gw_interface, config->gw_mac);

		// check MHD and the ruleset
		if (watchdog_check() == 1) {
			debug(LOG_INFO, "MHD Watchdog - Restart requested");
			debug(LOG_DEBUG, "MHD Watchdog - Attempting to stop failing MHD instance");
			stop_mhd();
			debug(LOG_DEBUG, "MHD Watchdog - Restarting MHD");
			start_mhd();
			debug(LOG_INFO, "MHD Restarted");
		} else {
			debug(LOG_DEBUG, "MHD Test Result: 1");
		}

		debug(LOG_DEBUG, "Starting Refresh Client List");

		fw_refresh_client_list();

		debug(LOG_DEBUG, "Client List Refresh is Done");

		// Sleep for config.checkinterval seconds...
		timeout.tv_sec = time(NULL) + config_get_config()->checkinterval;
		timeout.tv_nsec = 0;

		// Mutex must be locked for pthread_cond_timedwait...
		pthread_mutex_lock(&cond_mutex);

		// Thread safe "sleep"
		pthread_cond_timedwait(&cond, &cond_mutex, &timeout);

		// No longer needs to be locked
		pthread_mutex_unlock(&cond_mutex);
	}

	return NULL;
}

/** Take action on a client.
 * Alter the firewall rules and client list accordingly.
*/
int
auth_client_deauth(const unsigned id, const char *reason)
{
	t_client *client;
	int rc = -1;

	LOCK_CLIENT_LIST();

	client = client_list_find_by_id(id);

	// Client should already have hit the server and be on the client list
	if (client == NULL) {
		debug(LOG_ERR, "Client %u to deauthenticate is not on client list", id);
		goto end;
	}

	rc = auth_change_state(client, FW_MARK_PREAUTHENTICATED, reason, NULL);

end:
	UNLOCK_CLIENT_LIST();
	return rc;
}


/**
 * @brief auth_client_auth_nolock authenticate a client without holding the CLIENT_LIST lock
 * @param id the client id
 * @param reason can be NULL
 * @return 0 on success
 */
int
auth_client_auth_nolock(const unsigned id, const char *reason, const char *customdata)
{
	t_client *client;
	int rc;

	client = client_list_find_by_id(id);

	// Client should already have hit the server and be on the client list
	if (client == NULL) {
		debug(LOG_ERR, "Client %u to authenticate is not on client list", id);
		return -1;
	}

	rc = auth_change_state(client, FW_MARK_AUTHENTICATED, reason, customdata);
	if (rc == 0) {
		authenticated_since_start++;
	}

	return rc;
}

int
auth_client_auth(const unsigned id, const char *reason, const char *customdata)
{
	int rc;

	LOCK_CLIENT_LIST();
	rc = auth_client_auth_nolock(id, reason, customdata);
	UNLOCK_CLIENT_LIST();

	return rc;
}

int
auth_client_trust(const char *mac)
{
	char canonical[18];
	int rc = -1;

	if (!check_mac_format(mac)) {
		return -1;
	}

	memcpy(canonical, mac, 17);
	canonical[17] = '\0';

	LOCK_CONFIG();

	if (!add_to_trusted_mac_list(canonical) && !firewall_trust_mac(canonical)) {
		rc = 0;
	}

	UNLOCK_CONFIG();

	return rc;
}

int
auth_client_untrust(const char *mac)
{
	char canonical[18];
	int rc = -1;

	if (!check_mac_format(mac)) {
		return -1;
	}

	memcpy(canonical, mac, 17);
	canonical[17] = '\0';

	LOCK_CONFIG();

	if (!remove_from_trusted_mac_list(canonical) && !firewall_untrust_mac(canonical)) {
		rc = 0;
	}

	UNLOCK_CONFIG();
	return rc;
}

void
auth_client_deauth_all()
{
	t_client *cp1, *cp2;

	LOCK_CLIENT_LIST();

	// Save what each client has left before they are logged out, then keep it
	if (firewall_counters_update() == -1) {
		debug(LOG_ERR, "Could not get counters from firewall!");
	}

	save_sessions();
	sessions_frozen = 1;

	for (cp1 = cp2 = client_get_first_client(); NULL != cp1; cp1 = cp2) {
		cp2 = cp1->next;

		if (!(cp1 = client_list_find_by_id(cp1->id))) {
			debug(LOG_ERR, "Client was freed while being re-validated!");
			continue;
		}

		auth_change_state(cp1, FW_MARK_PREAUTHENTICATED, "shutdown_deauth", NULL);
	}

	UNLOCK_CLIENT_LIST();
}

/** Log out every logged-in client, eg when the FAS disables this router (FAS enrolment) */
void auth_client_deauth_authenticated(const char *reason)
{
	t_client *cp1;
	t_client *cp2;

	LOCK_CLIENT_LIST();

	for (cp1 = cp2 = client_get_first_client(); NULL != cp1; cp1 = cp2) {
		cp2 = cp1->next;

		if (cp1->fw_connection_state == FW_MARK_AUTHENTICATED || cp1->fw_connection_state == FW_MARK_AUTH_BLOCKED) {
			auth_change_state(cp1, FW_MARK_PREAUTHENTICATED, reason, NULL);
		}
	}

	UNLOCK_CLIENT_LIST();
}
