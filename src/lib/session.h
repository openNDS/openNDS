/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file session.h
    @brief Client data files, the pre-emptive auth queue, saved sessions, the heartbeat and the watchdog checks
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    These replace the libopennds.sh write, parse, rmcid, get_quotas_by_mac,
    preemptivemac, get_next_preemptive_auth, auth_restore, check_heartbeat
    and mhdcheck subcommands.

    Client data (cid) files and ndsinfo are still written for themespecs,
    BinAuth and other scripts, which read them with the shell "." command.
    Every value is written in single quotes, so a value is always data
    and never shell code.
*/

#ifndef _NDS_SESSION_H_
#define _NDS_SESSION_H_

#include <limits.h>
#include <stddef.h>
#include <time.h>

/* The client data directory, under the tmpfs mountpoint */
#define SESSION_CID_DIR "ndscids"

/* Files in the client data directory that are not client data */
#define SESSION_NDSINFO "ndsinfo"
#define SESSION_HEARTBEAT "heartbeat"
#define SESSION_AUTHMONARGS "authmonargs"

/* The saved sessions, in the log directory next to authlog.log */
#define SESSION_STORE "sessions"

/* The longest base64 custom string kept for a client */
#define SESSION_CUSTOM_SIZE 1024

/* A restored client keeps its own custom string. Set this to 0 to give it
 * the v11 custom string "auth_restore" (base64 YXV0aF9yZXN0b3Jl) instead.
 */
#define SESSION_RESTORE_OWN_CUSTOM 1

/* The v11 custom string for a restored client */
#define SESSION_RESTORE_V11_CUSTOM "YXV0aF9yZXN0b3Jl"

/* A session with less time left than this is not restored */
#define SESSION_MIN_LEFT 60

/* The longest per-client idle timeout, in minutes, so that it fits in seconds */
#define SESSION_IDLE_MAX_MINUTES (INT_MAX / 60)

/* The most queued pre-emptive authentications */
#define SESSION_QUEUE_MAX 4096

/* One client to authenticate pre-emptively, by mac
 *
 * seconds is the session length; 0 means the sessiontimeout option.
 * restore is set for a session restored after a restart: its own rates,
 * quotas and end time are used as they are.
 * idle_timeout is the client's own idle timeout in minutes; 0 means the
 * authidletimeout option.
 */
struct session_auth {
	char mac[18];
	long long seconds;
	unsigned long long upload_rate;		/* kb/s */
	unsigned long long download_rate;	/* kb/s */
	unsigned long long upload_quota;	/* kB, 0 for none */
	unsigned long long download_quota;	/* kB, 0 for none */
	char custom[SESSION_CUSTOM_SIZE];	/* base64, may be empty */
	int restore;
	int idle_timeout;			/* minutes, 0 for the authidletimeout option */
};

/* One saved session: what a client still has left */
struct session_record {
	char mac[18];
	long long session_end;			/* time the session ends, 0 for no end */
	unsigned long long upload_rate;
	unsigned long long download_rate;
	unsigned long long upload_quota;	/* kB left, 0 for no quota */
	unsigned long long download_quota;	/* kB left, 0 for no quota */
	char custom[SESSION_CUSTOM_SIZE];
	int idle_timeout;			/* minutes, 0 for the authidletimeout option */
};

/* The numbers BinAuth gives for a client */
struct session_quotas {
	long long sessiontimeout;		/* minutes */
	long long upload_rate;
	long long download_rate;
	long long upload_quota;
	long long download_quota;
	long long idle_timeout;			/* minutes, 0 for the authidletimeout option */
};

/** @brief A per-client idle timeout in minutes, kept within 0 to SESSION_IDLE_MAX_MINUTES
 *
 * A negative value is 0, which means the authidletimeout option.
 */
int session_idle_clamp(long long minutes);

/** @brief The idle timeout in seconds that applies to an authenticated client
 *
 * client_minutes is the client's own idle timeout, global_minutes the
 * authidletimeout option. The client's own value is used when it is more
 * than 0; otherwise the global one. 0 means no idle timeout.
 */
int session_idle_seconds(int client_minutes, int global_minutes);

/** @brief Is cid usable as a client data file name? Not empty, no '/', not "." or "..". */
int session_cid_valid(const char *cid);

/** @brief Remove a client data file (rmcid). A missing file is not an error. Returns 0 or -1. */
int session_cid_remove(const char *tmpfs, const char *cid);

/** @brief Append name='value' to a client data file (write)
 *
 * name must be a shell variable name. A ' in value is written as '\''.
 * Returns 0 or -1.
 */
int session_cid_set(const char *tmpfs, const char *cid, const char *name, const char *value);

/** @brief Append each "name=value" of a list to a client data file (parse)
 *
 * The list is the custom parameters, variables, images or files string:
 * items separated by ", ", each value percent-encoded. Each value is
 * decoded once and written with session_cid_set. Items without a valid
 * name are skipped. Returns 0 or -1.
 */
int session_cid_parse(const char *tmpfs, const char *cid, const char *list);

/** @brief The client data file for mac: the last one, in name order, that mentions it
 *
 * cid receives the file name (not the path). Returns 0 if found, 1 if not.
 */
int session_cid_find(const char *tmpfs, const char *mac, char *cid, size_t cid_size);

/** @brief The value of name in a client data file, as the shell "." command would set it
 *
 * The last assignment wins. Values in single quotes (as session_cid_set
 * writes them, '\'' included), in double quotes, or bare up to the end
 * of the line are read. Returns 0 if found, 1 if not, -1 on error.
 */
int session_cid_get(const char *tmpfs, const char *cid, const char *name, char *out, size_t out_size);

/** @brief Write the time to the heartbeat file. Returns 0 or -1. */
int session_heartbeat_write(const char *tmpfs, time_t now);

/** @brief Remove the heartbeat file, when the daemon stops. Returns 0 or -1. */
int session_heartbeat_remove(const char *tmpfs);

/** @brief Seconds since the last heartbeat, or -1 if there is no heartbeat file */
long long session_heartbeat_age(const char *tmpfs, time_t now);

/** @brief A client's BinAuth numbers (get_quotas_by_mac)
 *
 * From the last client data file that mentions mac, if BinAuth added
 * binauth_quotas=1 to it; all zero if it did not. With no such file,
 * from the last shutdown_deauth line for mac in binauthlog, where
 * anything that is not a number is 0. The idle timeout is optional in the
 * client data file (it is 0 if it is missing). Returns 0.
 */
int session_quotas_by_mac(const char *tmpfs, const char *binauthlog, const char *mac, struct session_quotas *quotas);

/** @brief The method of the last binauthlog line for mac, eg "timeout_deauth"
 *
 * Returns 0, or 1 if there is no line for mac (out is then "").
 */
int session_last_method(const char *binauthlog, const char *mac, char *out, size_t out_size);

/** @brief Read one preemptivemac list entry
 *
 * The entry is "mac=<mac>;sessiontimeout=<minutes>;uploadrate=...;
 * downloadrate=...;uploadquota=...;downloadquota=...;idletimeout=<minutes>;
 * custom=<text>". Only mac is needed; missing numbers come from defaults,
 * and an idletimeout of 0 or none means the authidletimeout option. The custom text
 * is base64 encoded. Returns 0, or -1 if there is no valid mac.
 */
int session_preemptive_parse(const char *entry, const struct session_auth *defaults, struct session_auth *out);

/** @brief Collect the MAC addresses from a newline-separated UCI preemptivemac list
 *
 * Invalid entries are skipped. If macs is not NULL, up to max addresses
 * are copied into macs[i] (18-byte slots). Returns the number of valid
 * addresses in the list (which may be greater than max). list may be NULL.
 */
int session_preemptive_macs(const char *list, char macs[][18], int max);

/** @brief Add a pre-emptive authentication to the queue. One entry per mac: a new one replaces the old. Returns 0 or -1. */
int session_queue_push(const struct session_auth *entry);

/** @brief Take the oldest entry from the queue. Returns 1, or 0 if the queue is empty. */
int session_queue_pop(struct session_auth *entry);

/** @brief The number of queued entries */
int session_queue_length(void);

/** @brief Empty the queue */
void session_queue_clear(void);

/** @brief Hold a saved session until the client is active or the session ends
 *
 * Retried each checkinterval, like the UCI preemptivemac list. One entry
 * per mac: a new one replaces the old. A session with no end time stays
 * until the client appears or is authenticated another way. The list is
 * limited to SESSION_QUEUE_MAX entries. Returns 0, or -1 if the mac is
 * invalid, the session has ended, or the list is full.
 */
int session_pending_add(const struct session_record *record);

/** @brief Remove a pending session, if it is there */
void session_pending_remove(const char *mac);

/** @brief The number of pending sessions */
int session_pending_count(void);

/** @brief Empty the pending list */
void session_pending_clear(void);

/** @brief Copy pending sessions into out (up to max)
 *
 * Returns the number in the list, which may be greater than max.
 */
int session_pending_copy(struct session_record *out, int max);

/** @brief Should this pending session still be retried?
 *
 * Returns 0 if the MAC is already authenticated, or if the session has
 * ended or has less than SESSION_MIN_LEFT seconds left. Otherwise 1.
 * A session with no end time (session_end 0) is kept while it is not
 * already authenticated.
 */
int session_pending_keep(const struct session_record *record, time_t now, int already_authenticated);

/** @brief May a queued authentication run?
 *
 * trusted_only is 1 when login_option_enabled is 4. In that mode only a
 * UCI preemptivemac is honoured; a saved session (restore) is not.
 * In other modes every queued entry is allowed; activity is checked later.
 */
int session_queue_allowed(int trusted_only, int restore, int is_preemptive_mac);

/** @brief The quota left after used_bytes, in kB
 *
 * Returns 0 with left set (0 when there is no quota), or 1 if the quota
 * is used up.
 */
int session_quota_left(unsigned long long quota, unsigned long long used_bytes, unsigned long long *left);

/** @brief Save the sessions, replacing the file in one step. Returns 0 or -1. */
int session_store_write(const char *path, const struct session_record *records, int count);

/** @brief Read saved sessions
 *
 * *records is set to a malloc'd array (free it), *count to its length.
 * Bad lines are skipped. Returns 0, 1 if there is no file, -1 on error.
 */
int session_store_read(const char *path, struct session_record **records, int *count);

/** @brief Turn a saved session into a queued restore
 *
 * Returns 0, or 1 if the session has ended or has less than
 * SESSION_MIN_LEFT seconds left.
 */
int session_record_to_auth(const struct session_record *record, time_t now, struct session_auth *auth);

/** @brief Read a v11 authlog line "<base64 mac without =>=<session end>"
 *
 * Returns 0, or -1 if the line is not one.
 */
int session_authlog_parse(const char *line, char *mac, size_t mac_size, long long *session_end);

/** @brief Does the web server at gw_address ("ip:port" or "[ip6]:port") answer /mhdstatus with OK? 1 if it does, 0 if not */
int session_mhd_alive(const char *gw_address, int timeout_ms);

#endif /* _NDS_SESSION_H_ */
