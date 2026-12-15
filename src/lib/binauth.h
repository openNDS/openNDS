/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file binauth.h
    @brief The built-in BinAuth: the binauthlog and authlog logs, the reauth interval and the custom hook
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This replaces binauth_log.sh and check_reauth_interval.sh. It gets the
    same arguments the BinAuth script got, writes the same log lines and
    gives the same answer: allow or deny, and the five numbers (session
    length, upload and download rate, upload and download quota).

    The custom hook (option custombinauth) is still a shell script. It is
    only given to BinAuth when option custombinauth_enable is 1 (default 0),
    so with it off the shell is never started. It is run in its own shell with the same variables binauth_log.sh gave it.
*/

#ifndef _NDS_BINAUTH_H_
#define _NDS_BINAUTH_H_

#include <time.h>

#include "lib/log.h"

/* The logs BinAuth writes, in the log directory */
#define BINAUTH_LOG "binauthlog.log"
#define BINAUTH_AUTHLOG "authlog.log"

/* The longest log line kept */
#define BINAUTH_INFO_SIZE 8192

/* How long the custom hook may run. A hook that runs longer is stopped and the client is refused. */
#define BINAUTH_HOOK_TIMEOUT_MS 60000

/* What happened to the custom hook */
#define BINAUTH_HOOK_NOT_RUN 0		/* no hook set, or the client was already refused */
#define BINAUTH_HOOK_RAN 1
#define BINAUTH_HOOK_MISSING 2		/* the hook file does not exist */
#define BINAUTH_HOOK_FAILED 3		/* it could not be run (it is then ignored), or ran too long (the client is refused) */

/* What BinAuth needs besides its arguments */
struct binauth_context {
	time_t now;
	const char *tmpfs;			/* the tmpfs mountpoint, for the client data files */
	const struct log_place *place;		/* where the logs are */
	const char *clientif;			/* the clientif string for the client, or "" */
	long long reauth_interval;		/* seconds, 0 for no check */
	const char *hook;			/* the custombinauth script, or NULL */
	const char *hook_shell;			/* the shell that runs it, normally "/bin/sh" */
	int hook_timeout_ms;
	int ndspid;
};

/* BinAuth's answer */
struct binauth_result {
	int exitlevel;				/* 0 allow, 1 deny */
	long long sessiontimeout;		/* minutes, 0 for the default */
	long long upload_rate;
	long long download_rate;
	long long upload_quota;
	long long download_quota;
	long long idle_timeout;			/* minutes, 0 for the authidletimeout option */
	int deauth;				/* the method ends in "_deauth" */
	int reauth_refused;			/* refused by reauth_interval */
	int hook;				/* a BINAUTH_HOOK value */
	int hook_status;			/* the hook's spawn result, for the log */
	char deauth_info[BINAUTH_INFO_SIZE];	/* the deauth line sent to a level 3 FAS */
	char loginfo[BINAUTH_INFO_SIZE];	/* the line written to binauthlog */
};

/** @brief Run the built-in BinAuth
 *
 * argv holds the BinAuth arguments, without the program name:
 * - auth_client: method, mac, originurl, useragent, ip, token, custom (argc 7)
 * - anything else: method, mac, bytes incoming, bytes outgoing,
 *   session start, session end, token, custom (argc 8)
 * Returns 0, or -1 if the arguments are wrong (result->exitlevel is then 1).
 */
int binauth_run(const struct binauth_context *ctx, int argc, char *const argv[], struct binauth_result *result);

/** @brief The time of the last deauth of mac in binauthlog, or 0 if there is none */
long long binauth_last_deauth(const char *binauthlog, const char *mac);

/** @brief The client_zone text for a clientif string
 *
 * "LocalZone:<interface>", or "MeshZone:<node mac without colons>
 * LocalInterface:<node interface>" when the client is on another node.
 * Empty if clientif is empty. Returns 0, or -1 if out is too small.
 */
int binauth_client_zone(const char *clientif, char *out, size_t out_size);

#endif /* _NDS_BINAUTH_H_ */
