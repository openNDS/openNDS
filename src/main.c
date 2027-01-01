/* SPDX-License-Identifier: GPL-2.0-or-later */
/********************************************************************\
 * This program is free software; you can redistribute it and/or    *
 * modify it under the terms of the GNU General Public License as   *
 * published by the Free:Software Foundation; either version 2 of   *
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

/** @internal
  @file main.c
  @brief Main loop
  @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
  @author Copyright (C) 2004 Alexandre Carmel-Veilleux <acv@miniguru.ca>
  @author Copyright (C) 2008 Paul Kube <nodogsplash@kokoro.ucsd.edu>
  @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
 */



#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <syslog.h>
#include <pthread.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <arpa/inet.h>

// for strerror()
#include <string.h>

// for wait()
#include <sys/wait.h>

// for unix socket communication
#include <sys/socket.h>
#include <sys/un.h>

#include "common.h"
#include "http_microhttpd.h"
#include "http_microhttpd_utils.h"
#include "safe.h"
#include "debug.h"
#include "lib/net.h"
#include "lib/crypto.h"
#include "lib/session.h"
#include "lib/codec.h"
#include "lib/dns.h"
#include "lib/faskey.h"
#include "lib/fetch.h"
#include "lib/log.h"
#include "conf.h"
#include "main.h"
#include "commandline.h"
#include "auth.h"
#include "client_list.h"
#include "control_thread.h"
#include "enrol.h"
#include "firewall.h"
#include "fas.h"
#include "util.h"
#include "email.h"
#include "gateway.h"
#include "portal.h"

#include <microhttpd.h>

/* Check for libmicrohttp version in compiler
 *0.9.71 is the minimum version for NDS to work with the new API
 */
#if MHD_VERSION < 0x00095100
#error libmicrohttp version >= 0.9.71 required
#endif
/* Check for libmicrohttp version at runtime
 *0.9.69 is the minimum version to prevent loss of special characters in form data (BinAuth and PreAuth) 
 */
#define MIN_MHD_VERSION "0.9.71"

/** 
 * Remember the thread IDs of threads that simulate wait with pthread_cond_timedwait
 * in case we need them
 */
static pthread_t tid_client_check = 0;
static pthread_t tid_fw_check = 0;

// Time when opennds started
time_t started_time = 0;

/* Set by the termination signal handler. Cleanup runs on the main thread. */
static volatile sig_atomic_t shutdown_requested = 0;
static volatile sig_atomic_t shutdown_signal = 0;
static int shutdown_pipe[2] = {-1, -1};

static void open_shutdown_pipe(void)
{
	int flags;

	if (pipe(shutdown_pipe) != 0) {
		shutdown_pipe[0] = -1;
		shutdown_pipe[1] = -1;
		return;
	}

	flags = fcntl(shutdown_pipe[0], F_GETFL, 0);

	if (flags >= 0) {
		fcntl(shutdown_pipe[0], F_SETFL, flags | O_NONBLOCK);
	}

	flags = fcntl(shutdown_pipe[1], F_GETFL, 0);

	if (flags >= 0) {
		fcntl(shutdown_pipe[1], F_SETFL, flags | O_NONBLOCK);
	}
}

int main_shutdown_fd(void)
{
	return shutdown_pipe[0];
}

int opennds_shutdown_requested(void)
{
	return shutdown_requested != 0;
}

/** Async-signal-safe. The main thread performs logging and firewall cleanup. */
static void request_termination(int s)
{
	int saved_errno;
	char byte = 1;
	ssize_t written;

	saved_errno = errno;
	shutdown_signal = s;
	shutdown_requested = 1;

	if (shutdown_pipe[1] >= 0) {
		written = write(shutdown_pipe[1], &byte, 1);
		(void)written;
	}

	errno = saved_errno;
}

/* SHA-256 of "test", for the self test at startup */
#define SHA256_OF_TEST "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"

static void catcher(int sig) {
}

static void ignore_sigpipe(void) {
	struct sigaction oldsig;
	struct sigaction sig;

	sig.sa_handler = &catcher;
	sigemptyset (&sig.sa_mask);
	#ifdef SA_INTERRUPT
	sig.sa_flags = SA_INTERRUPT;  /* SunOS */
	#else
	sig.sa_flags = SA_RESTART;
	#endif
	if (0 != sigaction (SIGPIPE, &sig, &oldsig)) {
		fprintf (stderr, "Failed to install SIGPIPE handler: %s\n", strerror (errno));
	}
}



/* Drop the pending dhcp changes openNDS made (not if mesh11sd is installed: it keeps its own there) */
static void revert_dhcp_changes(void)
{
	int rc = dns_revert();

	if (rc == 0) {
		debug(LOG_INFO, "Pending dhcp config changes reverted");
	} else if (rc == 1) {
		debug(LOG_INFO, "mesh11sd is installed, so pending dhcp config changes are kept");
	} else {
		debug(LOG_ERR, "Could not revert the pending dhcp config changes");
	}
}

/* The gateway FQDN and DHCP option 114 (RFC8910), then reload dnsmasq and wait for it */
static void setup_dnsmasq(s_config *config)
{
	const char *cpid_name;
	int rc;

	// For the client status page, dnsmasq answers the gateway FQDN with the gateway address
	if (strcmp(config->gw_fqdn, "disable") != 0 && strcmp(config->gw_fqdn, "disabled") != 0) {
		// Kept, as the gateway IPv6 address dnsmasq answers with may change
		config->gw_fqdn_dns = safe_strdup(config->gw_fqdn);

		if (dns_gateway_fqdn(config->gw_interface, config->gw_ip, config->gw_fqdn) == 0) {
			debug(LOG_INFO, "Client status Page: Configured");
		} else {
			debug(LOG_ERR, "Client Status Page: could not set the gateway FQDN in the dhcp config");
		}

		// And an AAAA answer, for IPv6 clients
		if (config->gw_ip6 != NULL && dns_gateway_fqdn(config->gw_interface, config->gw_ip6, config->gw_fqdn) != 0) {
			debug(LOG_ERR, "Client Status Page: could not set the gateway FQDN IPv6 address in the dhcp config");
		}
	}

	if (config->dhcp_default_url_enable == 1) {
		debug(LOG_DEBUG, "Enabling RFC8910 support");

		if (strcmp(config->gw_fqdn, "disable") != 0 && strcmp(config->gw_fqdn, "disabled") != 0) {
			cpid_name = config->gw_fqdn;
		} else {
			cpid_name = config->gw_address;
		}

		rc = dns_captive_portal_url(config->gw_interface, cpid_name);

		if (rc == 0) {
			debug(LOG_INFO, "RFC8910 support is enabled");
		} else if (rc == 1) {
			debug(LOG_WARNING, "RFC8910: no network zone uses %s, so DHCP option 114 is not set", config->gw_interface);
		} else {
			debug(LOG_ERR, "RFC8910: could not set DHCP option 114 in the dhcp config");
		}
	} else {
		debug(LOG_DEBUG, "RFC8910 support is disabled");
	}

	// Reload dnsmasq (because we need it to resolve our gateway fqdn) and wait for it
	if (dns_dnsmasq("reload") == 0) {
		debug(LOG_INFO, "Dnsmasq reloaded");
	} else {
		debug(LOG_ERR, "Dnsmasq reload failed!");
	}
}

/**@internal
 * @brief Handles SIGCHLD signals to avoid zombie processes
 *
 * When a child process exits, it causes a SIGCHLD to be sent to the
 * parent process. This handler catches it and reaps the child process so it
 * can exit. Otherwise we'd get zombie processes.
 */
void
sigchld_handler(int s)
{
	int saved_errno;

	(void)s;
	saved_errno = errno;

	/* Only background downloads are collected here. waitpid(-1) would take a child another thread is waiting for. */
	reap_registered_children();

	errno = saved_errno;
}

/** Exits cleanly after cleaning up the firewall.
 *  Use this function anytime you need to exit after firewall initialization
 */
void
termination_handler(int s)
{
	static pthread_mutex_t sigterm_mutex = PTHREAD_MUTEX_INITIALIZER;
	s_config *config;
	config = config_get_config();

	debug(LOG_INFO, "Terminating with status %d", s);

	// Makes sure we only call firewall_destroy() once.
	if (pthread_mutex_trylock(&sigterm_mutex)) {
		debug(LOG_INFO, "Another thread already began global termination handler. I'm exiting");
		pthread_exit(NULL);
	} else {
		debug(LOG_INFO, "Cleaning up and exiting");
	}

	// Drop the pending dhcp changes openNDS made, then restart dnsmasq
	revert_dhcp_changes();

	// If the dhcp changes were kept (mesh11sd), remove the walled garden and block list sections
	dns_set_remove("walledgarden");
	dns_set_remove("blocklist");

	if (dns_dnsmasq("restart") == 0) {
		debug(LOG_INFO, "Dnsmasq restarted");
	} else {
		debug(LOG_ERR, "Dnsmasq restart failed!");
	}

	auth_client_deauth_all();

	// Send the FAS the deauth notices, then stop the FAS thread
	fas_stop();

	debug(LOG_INFO, "Flushing firewall rules...");
	firewall_destroy();

	// No heartbeat now, so a new openNDS can start at once
	if (config->tmpfsmountpoint != NULL && session_heartbeat_remove(config->tmpfsmountpoint) != 0) {
		debug(LOG_ERR, "Unable to remove the heartbeat");
	}

	if (config->tmpfsmountpoint != NULL) {
		log_pid_file_remove(config->tmpfsmountpoint);
	}

	debug(LOG_NOTICE, "Exiting...");
	exit(s == 0 ? 0 : 1);
}


/** @internal
 * Registers all the signal handlers
 */
static void
init_signals(void)
{
	struct sigaction sa;

	debug(LOG_DEBUG, "Setting SIGCHLD handler to sigchld_handler()");
	sa.sa_handler = sigchld_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_RESTART;
	if (sigaction(SIGCHLD, &sa, NULL) == -1) {
		debug(LOG_ERR, "sigaction(): %s", strerror(errno));
		exit(1);
	}

	// Trap SIGPIPE

	/* This is done so that when libhttpd does a socket operation on
	 * a disconnected socket (i.e.: Broken Pipes) we catch the signal
	 * and do nothing. The alternative is to exit. SIGPIPE are harmless
	 * if not desirable.
	 */

	debug(LOG_DEBUG, "Setting SIGPIPE  handler to SIG_IGN");
	sa.sa_handler = SIG_IGN;
	if (sigaction(SIGPIPE, &sa, NULL) == -1) {
		debug(LOG_ERR, "sigaction(): %s", strerror(errno));
		exit(1);
	}

	debug(LOG_DEBUG, "Setting SIGTERM, SIGQUIT, SIGINT  handlers to request_termination()");
	sa.sa_handler = request_termination;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_RESTART;

	// Trap SIGTERM
	if (sigaction(SIGTERM, &sa, NULL) == -1) {
		debug(LOG_ERR, "sigaction(): %s", strerror(errno));
		exit(1);
	}

	// Trap SIGQUIT
	if (sigaction(SIGQUIT, &sa, NULL) == -1) {
		debug(LOG_ERR, "sigaction(): %s", strerror(errno));
		exit(1);
	}

	// Trap SIGINT
	if (sigaction(SIGINT, &sa, NULL) == -1) {
		debug(LOG_ERR, "sigaction(): %s", strerror(errno));
		exit(1);
	}
}

/**@internal
 * Setup from Configuration values
 */
/*
 * The FAS levels of v12 (fas_secure_enabled).
 * A remote FAS always uses level 3: https, the AES encrypted query and polls. A remote FAS set
 * to level 1, 2 or 4 runs as level 3.
 * A FAS on this router (fasremoteip or fasremotefqdn is the gateway) keeps level 1 (hid, http),
 * level 2 (AES encrypted query, http) and level 3.
 * Level 0 (no security) has been removed: it runs as level 3 for a remote FAS and as level 1 for
 * a FAS on this router. Level 4 has been removed as a mode of its own: it runs as level 3.
 */
static void
fas_level_set(s_config *config)
{
	int asked = config->fas_secure_enabled;
	int local = 0;
	int level;

	if (strcmp(config->fas_remoteip, config->gw_ip) == 0) {
		local = 1;
	}

	if (config->gw_fqdn != NULL && strcmp(config->fas_remotefqdn, config->gw_fqdn) == 0) {
		local = 1;
	}

	if (local == 1 && asked >= 1 && asked <= 3) {
		level = asked;
	} else if (local == 1 && asked <= 0) {
		level = 1;
	} else {
		level = 3;
	}

	if (level == asked) {
		return;
	}

	if (asked == 0) {
		debug(LOG_WARNING, "fas_secure_enabled 0 has been removed, so level %d is used", level);
	} else if (asked == 4) {
		debug(LOG_NOTICE, "fas_secure_enabled 4 has been removed, so level 3 is used");
	} else if (local == 0 && (asked == 1 || asked == 2)) {
		debug(LOG_NOTICE, "fas_secure_enabled %d is for a FAS on this router; a remote FAS uses level 3", asked);
	} else {
		debug(LOG_WARNING, "fas_secure_enabled %d is not a level, so level %d is used", asked, level);
	}

	config->fas_secure_enabled = level;
}

static void
setup_from_config(void)
{
	char protocol[8] = {0};
	char port[8] = {0};
	char *mark_auth;
	char mark_hex[16] = {0};
	char mark_padded[16] = {0};
	char test_hash[CRYPTO_SHA256_HEX_SIZE] = {0};
	char gwhash[66] = {0};
	char *socket;
	char *fasurl = NULL;
	int fas_by_ip = 0;
	int fas_by_name = 0;
	char *preauth_dir = NULL;
	char *debuglevel = NULL;
	char libscript[] = "/usr/lib/opennds/libopennds.sh";
	char gw_name_entityencoded[256] = {0};
	char gw_name_urlencoded[256] = {0};
	struct stat sb;
	time_t sysuptime;
	time_t now = time(NULL);

	s_config *config;

	config = config_get_config();

	// The authentication mark as 0x followed by eight hex digits
	snprintf(mark_hex, sizeof(mark_hex), "%x", config->fw_mark_authenticated);

	if (codec_pad_string("left", "00000000", mark_hex, mark_padded, sizeof(mark_padded)) != 0) {
		snprintf(mark_padded, sizeof(mark_padded), "%s", mark_hex);
	}

	safe_asprintf(&mark_auth, "0x%s", mark_padded);
	config->authentication_mark = safe_strdup(mark_auth);
	debug(LOG_DEBUG, "Authentication mark: %s", config->authentication_mark);
	free(mark_auth);

	// Drop pending dhcp changes left by an earlier run
	revert_dhcp_changes();

	debug(LOG_INFO, "tmpfs mountpoint is [%s]", config->tmpfsmountpoint);

	// Check for libmicrohttp version at runtime, ie actual installed version
	const char *version = MHD_get_version();

	debug(LOG_NOTICE, "MHD version is %s", version);

	if (semver_is_outdated(version, MIN_MHD_VERSION)) {
		debug(LOG_ERR, "libmicrohttpd is out of date, please upgrade to version %s or higher",
			MIN_MHD_VERSION);

		if (config->use_outdated_mhd == 0) {
			debug(LOG_ERR, "exiting...");
			exit(1);
		} else {
			debug(LOG_ERR, "Attempting use of outdated MHD - Data may be corrupted or openNDS may fail...");
		}
	}

	// Check routing configuration
	int watchdog = 0;
	int routercheck;

	// Initialise config->ext_gateway and check router config
	routercheck = check_routing(watchdog);

	// Warn if Preemptive Authentication is enabled
	if (config->allow_preemptive_authentication == 1 && config->login_option_enabled == LOGIN_OPTION_TRUSTED_ONLY) {
		debug(LOG_NOTICE, "Trusted only mode: UCI preemptivemac is honoured for clients active on the gateway interface; saved sessions and ndsctl auth of an unknown MAC are ignored");
	} else if (config->allow_preemptive_authentication == 1) {
		debug(LOG_NOTICE, "Preemptive authentication is enabled");
	}

	// Setup custom FAS parameters if configured
	char fasparam[MAX_BUF] = {0};
	t_FASPARAM *fas_fasparam;
	if (config->fas_custom_parameters_list) {
		for (fas_fasparam = config->fas_custom_parameters_list; fas_fasparam != NULL; fas_fasparam = fas_fasparam->next) {

			// Make sure we don't have a buffer overflow
			if ((sizeof(fasparam) - strlen(fasparam)) > (strlen(fas_fasparam->fasparam) + 4)) {
				strcat(fasparam, fas_fasparam->fasparam);
				strcat(fasparam, QUERYSEPARATOR);
			} else {
				break;
			}
		}
		config->custom_params = safe_strdup(fasparam);
		debug(LOG_DEBUG, "Custom FAS parameter string [%s]", config->custom_params);
	}

	// Setup custom FAS variables if configured
	char fasvar[MAX_BUF] = {0};
	t_FASVAR *fas_fasvar;
	if (config->fas_custom_variables_list) {
		for (fas_fasvar = config->fas_custom_variables_list; fas_fasvar != NULL; fas_fasvar = fas_fasvar->next) {

			// Make sure we don't have a buffer overflow
			if ((sizeof(fasvar) - strlen(fasvar)) > (strlen(fas_fasvar->fasvar) + 4)) {
				strcat(fasvar, fas_fasvar->fasvar);
				strcat(fasvar, QUERYSEPARATOR);
			} else {
				break;
			}
		}
		config->custom_vars = safe_strdup(fasvar);
		debug(LOG_DEBUG, "Custom FAS variables string [%s]", config->custom_vars);
	}

	// Setup custom FAS images if configured
	char fasimage[MAX_BUF] = {0};
	t_FASIMG *fas_fasimage;
	if (config->fas_custom_images_list) {
		for (fas_fasimage = config->fas_custom_images_list; fas_fasimage != NULL; fas_fasimage = fas_fasimage->next) {

			// Make sure we don't have a buffer overflow
			if ((sizeof(fasimage) - strlen(fasimage)) > (strlen(fas_fasimage->fasimg) + 4)) {
				strcat(fasimage, fas_fasimage->fasimg);
				strcat(fasimage, QUERYSEPARATOR);
			} else {
				break;
			}
		}
		config->custom_images = safe_strdup(fasimage);
		debug(LOG_DEBUG, "Custom FAS images string [%s]", config->custom_images);
	}

	// Setup custom FAS files if configured
	char fasfile[MAX_BUF] = {0};
	t_FASFILE *fas_fasfile;
	if (config->fas_custom_files_list) {
		for (fas_fasfile = config->fas_custom_files_list; fas_fasfile != NULL; fas_fasfile = fas_fasfile->next) {

			// Make sure we don't have a buffer overflow
			if ((sizeof(fasfile) - strlen(fasfile)) > (strlen(fas_fasfile->fasfile) + 4)) {
				strcat(fasfile, fas_fasfile->fasfile);
				strcat(fasfile, QUERYSEPARATOR);
			} else {
				break;
			}
		}
		config->custom_files = safe_strdup(fasfile);
		debug(LOG_DEBUG, "Custom FAS files string [%s]", config->custom_files);
	}

	/* Empty lists stay NULL. Download and the FAS query must not format that as %s. */
	if (!config->custom_images) {
		config->custom_images = safe_strdup("");
	}

	if (!config->custom_files) {
		config->custom_files = safe_strdup("");
	}

	// Do any required dnsmasq configurations and reload it
	setup_dnsmasq(config);

	// Encode gatewayname
	char idbuf[STATUS_BUF] = {0};
	char gatewayid[SMALL_BUF] = {0};

	if (config->enable_serial_number_suffix == 1) {

		// The gatewayid is the gateway interface mac without colons
		if (net_iface_mac(config->gw_interface, gatewayid, sizeof(gatewayid)) == 0) {
			mac_without_colons(gatewayid, idbuf, sizeof(idbuf));
			snprintf(gatewayid, SMALL_BUF, "%s Node:%s ",
				config->gw_name,
				idbuf
			);
			debug(LOG_NOTICE, "Adding Serial Number suffix [%s] to gatewayname", idbuf);
			config->gw_name = safe_strdup(gatewayid);
		}
	}

	htmlentityencode(gw_name_entityencoded, sizeof(gw_name_entityencoded), config->gw_name, strlen(config->gw_name));
	config->http_encoded_gw_name = safe_strdup(gw_name_entityencoded);

	uh_urlencode(gw_name_urlencoded, sizeof(gw_name_urlencoded), config->gw_name, strlen(config->gw_name));
	config->url_encoded_gw_name = safe_strdup(gw_name_urlencoded);

	// Set the time when opennds started
	sysuptime = get_system_uptime ();
	debug(LOG_INFO, "main: System Uptime is %li seconds", sysuptime);

	if (!started_time) {
		debug(LOG_INFO, "Setting started_time");
		started_time = time(NULL);
	} else if (started_time < (time(NULL) - sysuptime)) {
		debug(LOG_WARNING, "Detected possible clock skew - re-setting started_time");
		started_time = time(NULL);
	}

	// Initialize the web server
	start_mhd();
	debug(LOG_NOTICE, "Created web server on %s", config->gw_address);
	debug(LOG_NOTICE, "Maximum Html Page size is [ %llu ] Bytes", HTMLMAXSIZE);

	// The ndsctl socket name (option ndsctlsocket) is relative to the tmpfs mountpoint, as ndsctl reads it
	safe_asprintf(&socket, "%s/%s", config->tmpfsmountpoint, config->control_sock);
	free(config->control_sock);
	config->control_sock = socket;

	debug(LOG_NOTICE, "Socket access at %s", config->control_sock);

	// Check if login script or custom preauth script is enabled
	// Modes 1, 2, 4, 5 and 6 (and mode 0 without a FAS) use the built-in pages: 1 click to continue,
	// 2 name and email, 4 trusted only (an access denied page, nobody is logged in by the portal),
	// 5 a theme folder (theme_path) whose files win over the built-in ones, 6 DHCP clients only (logged in with no input).
	// Mode 3 runs a themespec with the legacy helper.
	if (config->login_option_enabled >= 1) {
		debug(LOG_NOTICE, "Login option is Enabled using mode %d.\n", config->login_option_enabled);
		config->preauth = safe_strdup(libscript);

		if (config->login_option_enabled == 1) {
			config->builtin_login = 1;
		} else if (config->login_option_enabled == 2) {
			config->builtin_login = 2;
		} else if (config->login_option_enabled == LOGIN_OPTION_TRUSTED_ONLY) {
			config->builtin_login = LOGIN_OPTION_TRUSTED_ONLY;
		} else if (config->login_option_enabled == LOGIN_OPTION_THEME) {
			config->builtin_login = LOGIN_OPTION_THEME;
		} else if (config->login_option_enabled == LOGIN_OPTION_DHCP_AUTO) {
			config->builtin_login = LOGIN_OPTION_DHCP_AUTO;
		}

	} else if (config->login_option_enabled == 0 && config->fas_port == 0 && config->preauth == NULL) {
		debug(LOG_NOTICE, "Click to Continue option is Enabled.\n");
		config->preauth = safe_strdup(libscript);
		config->builtin_login = 1;
	} else if (config->login_option_enabled == 0 && config->fas_port >= 1 ) {
		debug(LOG_NOTICE, "FAS Enabled.\n");
		config->preauth = NULL;
	}

	// Only a themespec (mode 3) still runs the legacy helper
	if (config->preauth != NULL && config->builtin_login == 0) {

		if (!((stat(config->preauth, &sb) == 0) && S_ISREG(sb.st_mode) && (sb.st_mode & S_IXUSR))) {
			debug(LOG_ERR, "The legacy themespec helper %s does not exist or is not executable", config->preauth);
			debug(LOG_ERR, "Exiting...");
			exit(1);
		}
	}

	// The built-in pages need no themespec, so nothing is downloaded for one
	if (config->builtin_login > 0) {
		free(config->themespec_path);
		config->themespec_path = safe_strdup("");
	}

	// Login option 5: say which theme is used, or why the built-in pages are used instead
	portal_theme_startup();

	if (config->login_option_enabled == 3) {
		if (config->themespec_path == NULL || config->themespec_path[0] == '\0') {
			debug(LOG_ERR, "ThemeSpec path is empty; clients will see \"Bad or Missing ThemeSpec\"\n");
		} else if (access(config->themespec_path, R_OK) != 0) {
			debug(LOG_ERR, "ThemeSpec file [%s] is missing or not readable; clients will see \"Bad or Missing ThemeSpec\"\n", config->themespec_path);
		}
	}

	// Check SHA-256 works. It is built in (the crypto library), so sha256sum is no longer needed.
	if (crypto_sha256_hex("test", test_hash) == 0 && strcmp(test_hash, SHA256_OF_TEST) == 0) {
		debug(LOG_NOTICE, "SHA-256 is available (%s)", crypto_backend());
	} else {
		debug(LOG_ERR, "SHA-256 self test failed (%s)", crypto_backend());
		debug(LOG_ERR, "Exiting...");
		exit(1);
	}

	// fas_hid only says hid mode is available; the name is kept from v11
	config->fas_hid = safe_strdup("sha256sum");

	// If fasport not set, override any FAS configuration.
	// Trusted only (4) never uses a FAS, so it is always served by the router whatever fasport is.
	if ((config->fas_port == 443 && config->login_option_enabled > 0) || config->login_option_enabled == LOGIN_OPTION_TRUSTED_ONLY
			|| config->login_option_enabled == LOGIN_OPTION_DHCP_AUTO) {
		debug(LOG_NOTICE, "Preauth is Enabled - Overriding FAS configuration.\n");
		debug(LOG_INFO, "Preauth Script is %s\n", config->preauth);

		//override all other FAS settings
		config->fas_remoteip = safe_strdup(config->gw_ip);
		config->fas_remotefqdn = safe_strdup(config->gw_fqdn);
		config->fas_port = config->gw_port;
		safe_asprintf(&preauth_dir, "/%s/", config->preauthdir);
		config->fas_path = safe_strdup(preauth_dir);
		config->fas_secure_enabled = 1;
		free(preauth_dir);
	}

	// If FAS is enabled then set it up
	if (config->fas_port) {
		debug(LOG_INFO, "fas_secure_enabled is set to level %d", config->fas_secure_enabled);
		debug(LOG_INFO, "fasremoteip is %s, fasremotefqdn is %s", config->fas_remoteip, config->fas_remotefqdn);

		// Check the FAS remote IP address
		if ((strcmp(config->fas_remoteip, "disabled") == 0) && (strcmp(config->fas_remotefqdn, "disabled") == 0)) {
			debug(LOG_WARNING, "Remote FAS addressing is undefined, please configure it");
			debug(LOG_DEBUG, "Setting undefined fas_remoteip");
			config->fas_remoteip = safe_strdup(config->gw_ip);
			config->fas_port = config->gw_port;
		}

		if (strcmp(config->fas_remoteip, "disabled") != 0) {

			if (is_addr(config->fas_remoteip) == 1) {
				debug(LOG_INFO, "fasremoteip - %s - is a valid IPv4 address...", config->fas_remoteip);
			} else {
				debug(LOG_ERR, "fasremoteip - %s - is NOT a valid IPv4 address format...", config->fas_remoteip);
				debug(LOG_ERR, "Exiting...");
				exit(1);
			}
		}

		// Block fas port 80 if local FAS
		snprintf(port, sizeof(port), "%u", config->fas_port);

		if ((strcmp(config->gw_ip, config->fas_remoteip) == 0) && (strcmp(port, "80") == 0)) {
			debug(LOG_ERR, "Invalid fasport - port 80 is reserved and cannot be used for local FAS...");
			debug(LOG_ERR, "Exiting...");
			exit(1);
		}

		// The v12 FAS levels: 3 for a remote FAS, 1, 2 or 3 for a FAS on this router
		fas_level_set(config);

		// set the protocol used, https at level 3
		if (config->fas_secure_enabled >= 3) {
			snprintf(protocol, sizeof(protocol), "https");
		} else {
			snprintf(protocol, sizeof(protocol), "http");
		}

		// Setup the FAS URL
		fasurl = safe_calloc(SMALL_BUF);

		if (strcmp(config->fas_remotefqdn, "disable") == 0 || strcmp(config->fas_remotefqdn, "disabled") == 0) {
			safe_snprintf(fasurl, SMALL_BUF, "%s://%s:%u%s",
				protocol, config->fas_remoteip, config->fas_port, config->fas_path);
			config->fas_url = safe_strdup(fasurl);
			debug(LOG_DEBUG, "fasurl (ip) is %s\n", fasurl);
			fas_by_ip = 1;
		} else {
			safe_snprintf(fasurl, SMALL_BUF, "%s://%s:%u%s",
				protocol, config->fas_remotefqdn, config->fas_port, config->fas_path);
			config->fas_url = safe_strdup(fasurl);
			debug(LOG_DEBUG, "fasurl (fqdn) is %s\n", fasurl);

			if (strcmp(config->fas_remotefqdn, config->gw_ip) == 0) {
				fas_by_ip = 1;
			}

			// The FAS on this router by the gateway FQDN (the built-in login): a client that uses an address gets an address
			if (config->gw_fqdn_dns != NULL
					&& strcmp(config->fas_remotefqdn, config->gw_fqdn) == 0
					&& strcmp(config->fas_remoteip, config->gw_ip) == 0) {
				safe_snprintf(fasurl, SMALL_BUF, "%s://%s:%u%s",
					protocol, config->gw_ip, config->fas_port, config->fas_path);
				config->fas_url4 = safe_strdup(fasurl);
				fas_by_name = 1;
			}
		}

		free(fasurl);

		// The FAS on this router: IPv6 clients reach it at the IPv6 address
		if ((fas_by_ip == 1 || fas_by_name == 1) && strcmp(config->fas_remoteip, config->gw_ip) == 0) {
			config->fas_local_ip6 = 1;
			gateway_fas_url6_update(config);
		}

		// The FAS gateway hash: SHA-256 of the urlencoded gatewayname, as the FAS examples compute it
		if (hash_str(gwhash, sizeof(gwhash), config->url_encoded_gw_name) == 0) {
			config->fas_gatewayhash = safe_strdup(gwhash);
			debug(LOG_DEBUG, "gatewayname digest is: %s\n", gwhash);
		} else {
			debug(LOG_ERR, "Error hashing gatewayname");
			debug(LOG_ERR, "Exiting...");
			exit(1);
		}

		if (config->fas_key_derived == 1) {
			debug(LOG_NOTICE, "option faskey_derived has been removed and is ignored. The FAS uses faskey (with fas_enrol, the key the FAS gave this router).");
		}

		// Report the FAS FQDN
		if (config->fas_remotefqdn) {
			debug(LOG_INFO, "FAS FQDN is: %s\n", config->fas_remotefqdn);
		}

		// Report the Pre-Shared key is not available
		if (config->fas_key == NULL) {
			debug(LOG_ERR, "Error - faskey is not set - exiting...\n");
			exit(1);
		}

		debug(LOG_NOTICE, "Forwarding Authentication is Enabled.\n");
	}

	// FAS enrolment: decide whether it applies, and which key to use (src/enrol.c)
	enrol_setup();

	// BinAuth is built in and always on
	if (config->custombinauth_enable == 1) {
		debug(LOG_INFO, "The custom binauth script is %s\n", config->custombinauth);
	} else {
		debug(LOG_INFO, "The custom binauth script is disabled (custombinauth_enable is not 1)\n");
	}

	// Preload remote files defined in themespec
	if (routercheck > 0) {
		download_remotes(1);
		download_brand_pictures(1);
		// Initial download is in progress, so sleep for a while before starting watchdog thread.
		sleep(2);
		config->remotes_last_refresh = now;
	}

	// Flag debuglevel to externals
	safe_asprintf(&debuglevel, "%d", config->debuglevel);
	if (!set_debuglevel(debuglevel)) {
		debug(LOG_NOTICE, "Externals flagged with debuglevel %s.", debuglevel);
	}
	free(debuglevel);

	// Create the ndsinfo database
	write_ndsinfo();

	// Scripts and commands log with the daemon's pid in their syslog tag
	if (log_pid_file_write(config->tmpfsmountpoint, (int)getpid()) != 0) {
		debug(LOG_WARNING, "Unable to write %s/%s", config->tmpfsmountpoint, LOG_PID_FILE);
	}

	// Test for Y2.038K bug

	if (sizeof(time_t) == 4) {
		debug(LOG_WARNING, "WARNING - Year 2038 bug detected in system (32 bit time). Continuing.....");
	}

	// Now initialize the firewall
	if (firewall_init() != 0) {
		debug(LOG_ERR, "Error initializing firewall rules! Cleaning up");
		firewall_destroy();
		debug(LOG_ERR, "Exiting because of error initializing firewall rules");
		exit(1);
	}

	// The users_to_router, preauthenticated_users and authenticated_users rulesets are part of the firewall rules

	// The walled garden and block list sets, filled by dnsmasq-full
	fw_fqdn_sets_setup();
}

/**@internal
 * Main execution loop
 */
static void
main_loop(int argc, char **argv)
{
	int result = 0;
	pthread_t tid;
	s_config *config;

	config = config_get_config();

	// Initialise the crypto library before anything uses it
	if (crypto_init() != 0) {
		debug(LOG_ERR, "Unable to initialise the crypto library (%s) - exiting", crypto_backend());
		exit(1);
	}

	// The hash of the running daemon binary, for the status
	status_identity_init();

	// libuclient (FAS requests) and libubus share uloop. Set it up before any thread starts.
	if (fetch_init() != 0) {
		debug(LOG_ERR, "Unable to set up uloop - exiting");
		exit(1);
	}

	// Initialize the config
	config_init(argc, argv);

	// Initializes the linked list of connected clients
	client_list_init();

	// Set up everything we need based on the configuration
	setup_from_config();

	ignore_sigpipe();

	if (shutdown_requested) {
		debug(LOG_INFO, "Caught termination signal %d", (int)shutdown_signal);
		termination_handler(0);
	}

	// The email block list, and with email_enable 1 the email thread
	email_start();

	// Queue the sessions saved by the last run. The thread below restores them.
	auth_restore_sessions();

	// Start watchdog, client statistics and timeout clean-up thread
	result = pthread_create(&tid_client_check, NULL, thread_client_timeout_check, NULL);
	if (result != 0) {
		debug(LOG_ERR, "FATAL: Failed to create thread_client_timeout_check - exiting");
		termination_handler(1);
	}
	pthread_detach(tid_client_check);

	// Start the FAS thread (fas_secure_enabled 3, and FAS enrolment)
	if (fas_start() != 0) {
		debug(LOG_ERR, "FATAL: Failed to start the FAS thread - exiting");
		termination_handler(1);
	}

	// Start control thread
	result = pthread_create(&tid, NULL, thread_control, (void *)(config->control_sock));
	if (result != 0) {
		debug(LOG_ERR, "FATAL: Failed to create thread_control - exiting");
		termination_handler(1);
	}

	debug(LOG_NOTICE, "openNDS is now running.\n");

	// Let users reach the router through the system firewall. openNDS rules now control this access.
	if (fw_users_to_router(1) != 0) {
		debug(LOG_WARNING, "users_to_router allow failed");
	}

	// Put back the openNDS table and the users_to_router rule if another program removes them
	result = pthread_create(&tid_fw_check, NULL, thread_fw_check, NULL);
	if (result != 0) {
		debug(LOG_ERR, "FATAL: Failed to create thread_fw_check - exiting");
		termination_handler(1);
	}
	pthread_detach(tid_fw_check);

	result = pthread_join(tid, NULL);

	if (result) {
		debug(LOG_INFO, "Failed to wait for opennds thread.");
	}

	//MHD_stop_daemon(webserver);
	stop_mhd();

	if (shutdown_requested) {
		debug(LOG_INFO, "Caught termination signal %d", (int)shutdown_signal);
		termination_handler(0);
	}

	/* pthread_join returns 0 after ndsctl stop. A non-zero result failed to wait. */
	termination_handler(result == 0 ? 0 : 1);
}

/** Main entry point for opennds.
 * Reads the configuration file and then starts the main loop.
 */
int main(int argc, char **argv)
{
	s_config *config = config_get_config();

	// A first argument that is not an option is a command, eg "opennds status".
	// Commands talk to the running daemon. They never start it.
	if (argc > 1 && argv[1][0] != '-') {
		return run_command(argc, argv);
	}

	// The signal handler writes this pipe. Open it before the handler is installed.
	open_shutdown_pipe();

	// Init the signals to catch chld/quit/etc
	init_signals();

	// Get the command line arguments. Help, version and "already running" exit here.
	parse_commandline(argc, argv);

	// This process is the daemon: start its own log at /tmp before the config is read
	debug_daemon_start();

	// Choose forground or background according to commandline arguments
	if (config->daemon != 0) {

		switch(safe_fork()) {
		case 0: // child
			setsid();
			main_loop(argc, argv);
			break;

		default: // parent
			exit(0);
			break;
		}
	} else {
		main_loop(argc, argv);
	}

	return 0; // never reached
}


