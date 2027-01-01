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

/** @file conf.c
  @brief Config file parsing
  @author Copyright (C) 2004 Philippe April <papril777@yahoo.com>
  @author Copyright (C) 2007 Paul Kube <nodogsplash@kokoro.ucsd.edu>
  @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
 */

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <syslog.h>

#include <pthread.h>

#include <string.h>
#include <time.h>
#include <unistd.h>
#include <ctype.h>
#include <sys/utsname.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <netinet/ether.h>

#include "common.h"
#include "safe.h"
#include "debug.h"
#include "lib/net.h"
#include "conf.h"
#include "auth.h"
#include "util.h"
#include "http_microhttpd_utils.h"
#include "firewall.h"
#include "commandline.h"
#include "main.h"
#include "lib/log.h"
#include "lib/crypto.h"
#include "lib/faskey.h"
#include "lib/cfg.h"
#include "lib/autorun.h"
#include "lib/dns.h"
#include "lib/pages.h"
#include "lib/loginfields.h"
#include "lib/brand.h"
#include "lib/codec.h"
#include "lib/ct.h"
#include "gateway.h"

/** @internal
 * Holds the current configuration of the gateway */
static s_config config = {{0}};

/**
 * Mutex for the configuration file, used by the auth_servers related
 * functions. */
pthread_mutex_t config_mutex = PTHREAD_MUTEX_INITIALIZER;


/** Accessor for the current gateway configuration
@return:  A pointer to the current config.  The pointer isn't opaque, but should be treated as READ-ONLY
 */
s_config *
config_get_config(void)
{
	return &config;
}

char *set_list_str(char *list, const char *default_list, char *debug_level)
{
	char msg[MID_BUF];
	char debuglevel[STATUS_BUF];

	memset(msg, 0, MID_BUF);
	memset(debuglevel, 0, STATUS_BUF);

	get_list_from_config(msg, MID_BUF, list);

	if (strcmp(msg, "") == 0) {

		if (strcmp(debug_level, "3") == 0 || (strcmp(debug_level, "2") == 0)) {
			openlog ("opennds", LOG_CONS | LOG_PID | LOG_NDELAY, LOG_DAEMON);
			syslog (LOG_INFO, "list %s is [ %s ]", list, default_list);
			closelog ();
		}

		return strdup(default_list);
	} else {

		if (strcmp(debug_level, "3") == 0 || (strcmp(debug_level, "2") == 0)) {
			openlog ("opennds", LOG_CONS | LOG_PID | LOG_NDELAY, LOG_DAEMON);
			syslog (LOG_INFO, "list %s is [ %s ]", list, msg);
			closelog ();
		}

		return safe_strdup(msg);
	}
}

char *set_option_str(char *option, const char *default_option, char *debug_level)
{
	char msg[SMALL_BUF];

	memset(msg, 0, SMALL_BUF);
	get_option_from_config(msg, SMALL_BUF, option);

	if (strcmp(msg, "") == 0) {

		if (strcmp(debug_level, "3") == 0 || (strcmp(debug_level, "2") == 0)) {
			openlog ("opennds", LOG_CONS | LOG_PID | LOG_NDELAY, LOG_DAEMON);
			syslog (LOG_INFO, "option %s is [ %s ]", option, default_option);
			closelog ();
		}

		return strdup(default_option);
	} else {

		if (strcmp(debug_level, "3") == 0 || (strcmp(debug_level, "2") == 0)) {
			openlog ("opennds", LOG_CONS | LOG_PID | LOG_NDELAY, LOG_DAEMON);

			// The faskey is never logged
			if (strcmp(option, "faskey") == 0) {
				syslog (LOG_INFO, "option %s is [ set ]", option);
			} else {
				syslog (LOG_INFO, "option %s is [ %s ]", option, msg);
			}

			closelog ();
		}

		return safe_strdup(msg);
	}
}


/*
 * set_option_text - an option shown as it is on the pages (not url encoded,
 * unlike set_option_str), or the default if it is not set.
 */
static char *set_option_text(const char *option, const char *default_option)
{
	char msg[SMALL_BUF];

	if (cfg_get_option("opennds", "opennds", option, msg, sizeof(msg)) != 0) {
		return safe_strdup(default_option);
	}

	debug(LOG_DEBUG, "option %s is [ %s ]", option, msg);
	return safe_strdup(msg);
}

/*
 * set_brand_colour - a colour option as "#rrggbb", or "" (with a warning) if it
 * is not "#rgb" or "#rrggbb".
 */
static char *set_brand_colour(const char *option)
{
	char value[SMALL_BUF];
	char colour[8];

	if (cfg_get_option("opennds", "opennds", option, value, sizeof(value)) != 0 || value[0] == '\0') {
		return safe_strdup("");
	}

	if (brand_colour_parse(value, colour, sizeof(colour)) != 0) {
		debug(LOG_WARNING, "%s [%s] is not a colour like #1b4f86 or #fff, so it is not used", option, value);
		return safe_strdup("");
	}

	debug(LOG_DEBUG, "option %s is [ %s ]", option, colour);
	return safe_strdup(colour);
}

/*
 * set_brand_footer_text - brand_footer_text, cut (with a warning) to
 * BRAND_FOOTER_MAX_CHARS characters.
 */
static char *set_brand_footer_text(void)
{
	char value[SMALL_BUF];
	char text[BRAND_FOOTER_MAX_CHARS * 4 + 1];

	if (cfg_get_option("opennds", "opennds", "brand_footer_text", value, sizeof(value)) != 0) {
		return safe_strdup("");
	}

	if (brand_text_cut(value, BRAND_FOOTER_MAX_CHARS, text, sizeof(text))) {
		debug(LOG_WARNING, "brand_footer_text is longer than %d characters, so it is cut short", BRAND_FOOTER_MAX_CHARS);
	}

	return safe_strdup(text);
}

static void login_fields_warning(const char *text)
{
	debug(LOG_WARNING, "%s", text);
}

/*
 * set_login_fields - the list login_fields. Entries that are not good are left
 * out with a warning. If the list is not set, or nothing in it is good, the
 * fields are username and email, as before.
 */
static void set_login_fields(void)
{
	char list[4096];
	int rc;

	rc = cfg_get_list("opennds", "opennds", "login_fields", "\n", list, sizeof(list));
	config.login_fields_custom = 0;

	if (rc == -1) {
		debug(LOG_WARNING, "login_fields is too long to read, so username and email are used");
	} else if (rc == 0) {
		if (loginfields_parse_list(list, &config.login_fields, login_fields_warning) > 0) {
			config.login_fields_custom = 1;
			debug(LOG_NOTICE, "login_fields: %d fields", config.login_fields.count);
			return;
		}

		debug(LOG_WARNING, "login_fields has no good entry, so username and email are used");
	}

	loginfields_default(&config.login_fields);
}

/*
 * option_in_range - a whole number option between low and high, or the
 * default (with a warning) if it is set to anything else.
 */
static unsigned int option_in_range(const char *option, unsigned int default_value, unsigned int low, unsigned int high)
{
	char value[32];
	char *end;
	long number;

	if (cfg_get_option("opennds", "opennds", option, value, sizeof(value)) != 0 || value[0] == '\0') {
		return default_value;
	}

	number = strtol(value, &end, 10);

	if (end == value || *end != '\0' || number < (long)low || number > (long)high) {
		debug(LOG_WARNING, "%s [%s] must be %u to %u, so %u is used", option, value, low, high, default_value);
		return default_value;
	}

	return (unsigned int)number;
}

/*
 * deprecated_rate_options_check - the options of the old packet bucket rate limiter.
 * Rate limits are byte rates with a burst worked out from the rate, and a limit is applied
 * only while a client is over its threshold, so these options have no effect any more.
 * They are accepted, so existing configs load, and each one that is set is noted in the log.
 */
static void deprecated_rate_options_check(void)
{
	const char *options[] = {
		"upload_bucket_ratio",
		"download_bucket_ratio",
		"max_upload_bucket_size",
		"max_download_bucket_size",
		"upload_unrestricted_bursting",
		"download_unrestricted_bursting",
		NULL
	};
	char value[SMALL_BUF];
	int i;

	for (i = 0; options[i] != NULL; i++) {
		if (cfg_get_option("opennds", "opennds", options[i], value, sizeof(value)) != 0 || value[0] == '\0') {
			continue;
		}

		debug(LOG_NOTICE, "Option %s is deprecated and ignored: rate limits are byte rates, applied while a client is over its rate threshold (see ratecheckwindow)",
			options[i]);
	}
}

/*
 * flow_offloading_kernel_check - software flow offload needs kernel 6.18.45 or later.
 * Older kernels (OpenWrt 25.12 has 6.12) send offloaded packets with neigh_xmit(),
 * which skips the netdev egress hook, so the download rate limit of a client (in the
 * netdev table, on the bridge ports) would not hold for offloaded flows. There flow_offloading_enable 1 is refused
 * with a warning, and the status shows why offload is off.
 */
static void flow_offloading_kernel_check(void)
{
	struct utsname uts;

	config.flow_offloading_kernel_refused = 0;
	config.flow_offloading_kernel[0] = '\0';

	if (uname(&uts) == 0) {
		snprintf(config.flow_offloading_kernel, sizeof(config.flow_offloading_kernel), "%s", uts.release);
	}

	if (config.flow_offloading_enable != 1) {
		return;
	}

	if (ct_kernel_offload_ok(config.flow_offloading_kernel) == 1) {
		return;
	}

	config.flow_offloading_enable = 0;
	config.flow_offloading_kernel_refused = 1;

	debug(LOG_WARNING,
		"flow_offloading_enable is 1, but kernel [%s] is older than %d.%d.%d, so flow offloading stays disabled: "
		"its software flow offload sends packets with neigh_xmit(), skipping the netdev egress hook, so download rate limits would not hold for offloaded flows",
		config.flow_offloading_kernel[0] != '\0' ? config.flow_offloading_kernel : "unknown",
		CT_OFFLOAD_KERNEL_MAJOR, CT_OFFLOAD_KERNEL_MINOR, CT_OFFLOAD_KERNEL_PATCH);
}

/* The key shared with the FAS. MHD threads read it while the FAS thread may change it (FAS enrolment). */
static pthread_mutex_t fas_key_mutex = PTHREAD_MUTEX_INITIALIZER;
static char fas_key_now[FASKEY_MAX_LEN + 1];

int config_fas_key(char *out, size_t out_size)
{
	int rc = -1;

	pthread_mutex_lock(&fas_key_mutex);

	if (fas_key_now[0] != '\0' && strlen(fas_key_now) < out_size) {
		strcpy(out, fas_key_now);
		rc = 0;
	}

	pthread_mutex_unlock(&fas_key_mutex);

	if (rc != 0 && out_size > 0) {
		out[0] = '\0';
	}

	return rc;
}

void config_set_fas_key(const char *key)
{
	pthread_mutex_lock(&fas_key_mutex);
	crypto_wipe(fas_key_now, sizeof(fas_key_now));

	if (key != NULL && strlen(key) < sizeof(fas_key_now)) {
		strcpy(fas_key_now, key);
	}

	pthread_mutex_unlock(&fas_key_mutex);
}

void config_generate_faskey(void)
{
	char newkey[FASKEY_HEX_SIZE];

	// The key itself is never logged
	if (config.fas_key != NULL && strcmp(config.fas_key, DEFAULT_FASKEY) != 0) {
		return;
	}

	if (faskey_generate(newkey) != 0) {
		debug(LOG_ERR, "Unable to generate a faskey");
		return;
	}

	free(config.fas_key);
	config.fas_key = safe_strdup(newkey);

	if (cfg_commit_option("opennds", "opennds", "faskey", newkey) == 0) {
		debug(LOG_NOTICE, "faskey generated");
	} else {
		debug(LOG_ERR, "faskey generated but could not be saved to the opennds config");
	}

	crypto_wipe(newkey, sizeof(newkey));
}

// While dormant, check the configuration every DORMANT_CHECK_INTERVAL seconds
#define DORMANT_CHECK_INTERVAL 15

// While dormant, repeat the log message every DORMANT_LOG_INTERVAL seconds, or sooner if it changes
#define DORMANT_LOG_INTERVAL 300

/* Writes a short reason why the gateway interface cannot be used into reason.
 * Returns 1 if it can be used (reason is then empty), otherwise 0.
 */
static int gateway_not_ready_reason(const char gw_interface[], char *reason, size_t reason_len)
{
	char addr[INET_ADDRSTRLEN];

	reason[0] = '\0';

	if (iface_exists(gw_interface) != 1) {
		snprintf(reason, reason_len, "does not exist");
		return 0;
	}

	if (iface_is_bridge(gw_interface) != 1) {

		if (iface_is_vlan(gw_interface) == 1) {
			snprintf(reason, reason_len,
				"is a VLAN device, not a bridge, which is required - create a bridge device, for example br-guests, with list ports '%s', set the network interface of that VLAN to use the new bridge, and set gatewayinterface to the new bridge - see \"Using openNDS with a DSA VLAN-filtering bridge\" in the documentation",
				gw_interface
			);
			return 0;
		}

		snprintf(reason, reason_len, "is not a bridge, which is required");
		return 0;
	}

	if (get_iface_ipv4(gw_interface, addr, sizeof(addr)) != 1) {
		snprintf(reason, reason_len, "is a bridge with no IPv4 address");
		return 0;
	}

	return 1;
}

/* Logs optional packages that are missing */
static void log_missing_dependencies(void)
{
	if (!dns_dnsmasq_has_nftset()) {
		debug(LOG_NOTICE, "Optional: dnsmasq-full (dnsmasq with nftset support) is not installed. It is needed for walledgarden_fqdn_list and blocklist_fqdn_list.");
	}
}

/* Stays dormant until auto_run is 1, or auto_run test mode is on, and the
 * gateway interface is usable.
 *
 * While dormant, openNDS sets up no firewall rules, no portal and no dnsmasq changes.
 * auto_run and gatewayinterface are read again on every check, so setting them,
 * or the gateway interface getting an IPv4 address later (eg by DHCP), ends the
 * dormant state without a restart. A test-mode flag on the tmpfs is treated as
 * auto_run for this boot only; a reboot loses the flag. The rest of the
 * configuration is read after this returns.
 */
static void wait_while_dormant(void)
{
	char *option;
	char *gw_interface;
	char candidates[SMALL_BUF];
	char reason_text[SMALL_BUF];
	char message[MID_BUF];
	char last_message[MID_BUF];
	unsigned int auto_run;
	int test_mode;
	int run_now;
	int dormant = 0;
	int waited;
	time_t last_log = 0;
	time_t now;

	last_message[0] = '\0';

	for (;;) {
		option = set_option_str("auto_run", DEFAULT_AUTO_RUN, "0");
		auto_run = 0;
		sscanf(option, "%u", &auto_run);
		free(option);

		if (auto_run == 1) {
			auto_run_test_flag_remove();
			test_mode = 0;
		} else {
			test_mode = auto_run_test_flag_present();
		}

		run_now = (auto_run == 1 || test_mode);

		gw_interface = set_option_str("gatewayinterface", DEFAULT_GATEWAYINTERFACE, "0");
		reason_text[0] = '\0';

		if (run_now) {

			if (gateway_not_ready_reason(gw_interface, reason_text, sizeof(reason_text)) == 1) {

				if (dormant == 1) {

					if (test_mode) {
						debug(LOG_NOTICE, "auto_run test mode is on and gateway interface %s is ready - openNDS is leaving the dormant state for this boot only (a reboot returns to the dormant state)", gw_interface);
					} else {
						debug(LOG_NOTICE, "auto_run is 1 and gateway interface %s is ready - openNDS is leaving the dormant state", gw_interface);
					}
				} else if (test_mode) {
					debug(LOG_NOTICE, "auto_run test mode is on and gateway interface %s is ready - openNDS is starting for this boot only (a reboot returns to the dormant state)", gw_interface);
				}

				free(gw_interface);
				return;
			}
		}

		if (dormant == 0) {
			// Remove anything left by an earlier run that did not exit cleanly
			firewall_destroy();
			dormant = 1;
		}

		get_gateway_candidates(candidates, sizeof(candidates));

		if (candidates[0] == '\0') {
			strncpy(candidates, "none - no bridge has an IPv4 address", sizeof(candidates) - 1);
			candidates[sizeof(candidates) - 1] = '\0';
		}

		if (!run_now) {
			snprintf(message, sizeof(message),
				"auto_run is %u - openNDS is dormant - candidate gateway interfaces: %s - set gatewayinterface, then set auto_run 1",
				auto_run,
				candidates
			);

			// A configured gateway interface that is a VLAN device gets the same hint while auto_run is 0
			if (iface_exists(gw_interface) == 1 && iface_is_bridge(gw_interface) != 1 && iface_is_vlan(gw_interface) == 1) {
				gateway_not_ready_reason(gw_interface, reason_text, sizeof(reason_text));
				snprintf(message + strlen(message), sizeof(message) - strlen(message),
					" - gateway interface %s %s",
					gw_interface,
					reason_text
				);
			}
		} else if (test_mode) {
			snprintf(message, sizeof(message),
				"auto_run test mode is on - gateway interface %s %s - openNDS is dormant and checks again every %d seconds - candidate gateway interfaces: %s",
				gw_interface,
				reason_text,
				DORMANT_CHECK_INTERVAL,
				candidates
			);
		} else {
			snprintf(message, sizeof(message),
				"Gateway interface %s %s - openNDS is dormant and checks again every %d seconds - candidate gateway interfaces: %s",
				gw_interface,
				reason_text,
				DORMANT_CHECK_INTERVAL,
				candidates
			);
		}

		free(gw_interface);

		now = time(NULL);

		if (strcmp(message, last_message) != 0 || (now - last_log) >= DORMANT_LOG_INTERVAL) {
			debug(LOG_NOTICE, "%s", message);
			log_missing_dependencies();
			strncpy(last_message, message, sizeof(last_message) - 1);
			last_message[sizeof(last_message) - 1] = '\0';
			last_log = now;
		}

		for (waited = 0; waited < DORMANT_CHECK_INTERVAL; waited++) {

			if (opennds_shutdown_requested()) {
				debug(LOG_NOTICE, "openNDS is stopping from the dormant state");
				exit(0);
			}

			sleep(1);
		}
	}
}

/* Is nodogsplash installed? (v11 asked libopennds.sh is_nodog, which ran "type nodogsplash") */
static int nodogsplash_installed(void)
{
	static const char *const paths[] = {
		"/usr/bin/nodogsplash",
		"/usr/sbin/nodogsplash",
		"/bin/nodogsplash",
		"/sbin/nodogsplash",
		NULL
	};
	int i;

	for (i = 0; paths[i] != NULL; i++) {

		if (access(paths[i], X_OK) == 0) {
			return 1;
		}
	}

	return 0;
}

// Sets the default config parameters and initialises the configuration system
void
config_init(int argc, char **argv)
{
	const char *gatewayname;
	char *gatewayname_raw;
	char debug_level[STATUS_BUF];
	FILE *fd;
	char *lockfile;
	char tmpfs[128];
	char logplace[256];
	int setlevel;

	// Check if nodogsplash is installed. If it is, issue a warning and exit
	if (nodogsplash_installed()) {
		debug(LOG_ERR, "NoDogSplash is installed, to continue please uninstall it and restart openNDS, exiting.....");
		exit (1);
	}

	// get configured debuglevel
	memset(debug_level, 0, STATUS_BUF);
	get_option_from_config(debug_level, STATUS_BUF, "debuglevel");

	// Are we enabled?
	config.debuglevel = 3;
	sscanf(set_option_str("enabled", DEFAULT_ENABLED, debug_level), "%u", &config.enabled);

	if(config.enabled != 1) {
		debug(LOG_NOTICE, "openNDS is disabled (see \"option enabled\" in config).\n");
		exit(0);
	}

	//parse_commandline(argc, argv);
	strncpy(config.configfile, DEFAULT_CONFIGFILE, sizeof(config.configfile)-1);

	debug(LOG_NOTICE, "openNDS Version %s is in startup", VERSION);

	printf ("openNDS Version %s is in startup - Please wait....\n", VERSION);

	// Stay dormant until auto_run is set and the gateway interface is usable
	wait_while_dormant();

	// get configured debuglevel
	memset(debug_level, 0, STATUS_BUF);
	get_option_from_config(debug_level, STATUS_BUF, "debuglevel");

	/*
	********** String config parameters **********
	*/

	// Special handling for gatewayname as library call returns a url-encoded response
	gatewayname_raw = safe_calloc(SMALL_BUF);
	gatewayname = set_option_str("gatewayname", DEFAULT_GATEWAYNAME, debug_level);
	uh_urldecode(gatewayname_raw, SMALL_BUF, gatewayname, strlen(gatewayname));
	config.gw_name = safe_strdup(gatewayname_raw);

	debug(LOG_NOTICE, "The name of this gateway is %s", gatewayname_raw);

	free(gatewayname_raw);
	//

	config.gw_fqdn = set_option_str("gatewayfqdn", DEFAULT_GATEWAYFQDN, debug_level);
	config.status_path = set_option_str("statuspath", DEFAULT_STATUSPATH, debug_level);
	config.pages_dir = set_option_str("pagesdir", DEFAULT_PAGESDIR, debug_level);
	config.language = set_option_str("language", DEFAULT_LANGUAGE, debug_level);
	config.terms_operator = set_option_text("terms_operator", "");
	config.terms_email = set_option_text("terms_email", "");
	config.terms_retention = set_option_text("terms_retention", "");
	config.brand_logo = set_option_text("brand_logo", "");
	config.brand_banner = set_option_text("brand_banner", "");
	config.brand_text = set_option_text("brand_text", "");
	config.brand_link = set_option_text("brand_link", "");
	config.brand_link_text = set_option_text("brand_link_text", "");
	config.brand_colour = set_brand_colour("brand_colour");
	config.brand_background_colour = set_brand_colour("brand_background_colour");
	config.brand_background_image = set_option_text("brand_background_image", "");
	config.brand_footer_text = set_brand_footer_text();
	config.prefetch_resources = (int)option_in_range("prefetch_resources", 0, 0, 1);
	set_login_fields();
	config.fas_enrol_url = set_option_text("fas_enrol_url", "");
	config.fas_enrol_ca = set_option_text("fas_enrol_ca", "");

	if (config.brand_logo[0] != '\0' && !pages_link_ok(config.brand_logo) && !pages_asset_ok(config.brand_logo)) {
		debug(LOG_WARNING, "brand_logo [%s] is not a file under webroot or an http(s) address, so the default logo is used", config.brand_logo);
	}

	if (config.brand_banner[0] != '\0' && !pages_link_ok(config.brand_banner) && !pages_asset_ok(config.brand_banner)) {
		debug(LOG_WARNING, "brand_banner [%s] is not a file under webroot or an http(s) address, so the default banner is used", config.brand_banner);
	}

	if (config.brand_background_image[0] != '\0' && !pages_link_ok(config.brand_background_image) && !pages_asset_ok(config.brand_background_image)) {
		debug(LOG_WARNING, "brand_background_image [%s] is not a file under webroot or an http(s) address, so no background picture is used", config.brand_background_image);
	}

	if (config.brand_link[0] != '\0' && !pages_link_ok(config.brand_link)) {
		debug(LOG_WARNING, "brand_link [%s] is not an http(s) address, so it is not shown", config.brand_link);
	}
	config.gw_interface = set_option_str("gatewayinterface", DEFAULT_GATEWAYINTERFACE, debug_level);
	// Still read so that old configs load: it has no effect on the firewall and is not in the status
	config.gw_iprange = set_option_str("gateway_iprange", DEFAULT_GATEWAY_IPRANGE, debug_level);
	config.fas_key = set_option_str("faskey", DEFAULT_FASKEY, debug_level);
	config.log_mountpoint = set_option_str("log_mountpoint", DEFAULT_LOG_MOUNTPOINT, debug_level);
	config.webroot = set_option_str("webroot", DEFAULT_WEBROOT, debug_level);
	config.authdir = set_option_str("authdir", DEFAULT_AUTHDIR, debug_level);
	config.denydir = set_option_str("denydir", DEFAULT_DENYDIR, debug_level);
	config.preauthdir = set_option_str("preauthdir", DEFAULT_PREAUTHDIR, debug_level);
	// The socket name, relative to the tmpfs mountpoint, as ndsctl and the opennds CLI read it
	config.control_sock = set_option_str("ndsctlsocket", DEFAULT_CONTROL_SOCK, debug_level);
	config.authentication_mark = set_option_str("authentication_mark", DEFAULT_AUTHENTICATION_MARK, debug_level);
	config.custombinauth = set_option_str("custombinauth", DEFAULT_CUSTOMBINAUTH, debug_level);
	sscanf(set_option_str("custombinauth_enable", DEFAULT_CUSTOMBINAUTH_ENABLE, debug_level), "%u", &config.custombinauth_enable);
	config.fas_path = set_option_str("faspath", DEFAULT_FASPATH, debug_level);
	config.themespec_path = set_option_str("themespec_path", DEFAULT_THEMESPEC_PATH, debug_level);
	config.theme_path = set_option_str("theme_path", DEFAULT_THEME_PATH, debug_level);
	config.fas_remoteip = set_option_str("fasremoteip", DEFAULT_FAS_REMOTEIP, debug_level);
	config.fas_remotefqdn = set_option_str("fasremotefqdn", DEFAULT_FAS_REMOTEFQDN, debug_level);

	/*
	********** Integer config parameters **********
	*/

	// Special handling of debuglevel - check valid level and inform externals
	sscanf(set_option_str("debuglevel", DEFAULT_DEBUGLEVEL, debug_level), "%u", &config.debuglevel);

	if (config.debuglevel > DEBUGLEVEL_MAX) {
		config.debuglevel = DEBUGLEVEL_MAX;
	}

	// The tmpfs mountpoint is not known yet (it is set below), so look it up here
	log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs));
	setlevel = log_set_debuglevel(tmpfs, (int)config.debuglevel);

	if (setlevel >= 0) {
		debug(LOG_DEBUG, "debuglevel [%u] signaled to externals - [%d] acknowledged", config.debuglevel, setlevel);
	} else {
		debug(LOG_ERR, "debuglevel [%u] signaled to externals - unable to set", config.debuglevel);
	}
	//

	sscanf(set_option_str("sessiontimeout", DEFAULT_SESSIONTIMEOUT, debug_level), "%u", &config.sessiontimeout);
	sscanf(set_option_str("preauthidletimeout", DEFAULT_PREAUTH_IDLE_TIMEOUT, debug_level), "%u", &config.preauth_idle_timeout);
	sscanf(set_option_str("authidletimeout", DEFAULT_AUTH_IDLE_TIMEOUT, debug_level), "%u", &config.auth_idle_timeout);
	sscanf(set_option_str("maxclients", DEFAULT_MAXCLIENTS, debug_level), "%u", &config.maxclients);
	sscanf(set_option_str("enable_serial_number_suffix", DEFAULT_ENABLE_SERIAL_NUMBER_SUFFIX, debug_level), "%u", &config.enable_serial_number_suffix);
	sscanf(set_option_str("dhcp_default_url_enable", DEFAULT_DHCP_DEFAULT_URL_ENABLE, debug_level), "%u", &config.dhcp_default_url_enable);
	sscanf(set_option_str("gatewayport", DEFAULT_GATEWAYPORT, debug_level), "%u", &config.gw_port);
	sscanf(set_option_str("fasport", DEFAULT_FASPORT, debug_level), "%u", &config.fas_port);
	sscanf(set_option_str("login_option_enabled", DEFAULT_LOGIN_OPTION_ENABLED, debug_level), "%u", &config.login_option_enabled);
	sscanf(set_option_str("use_outdated_mhd", DEFAULT_USE_OUTDATED_MHD, debug_level), "%u", &config.use_outdated_mhd);
	sscanf(set_option_str("max_page_size", DEFAULT_MAX_PAGE_SIZE, debug_level), "%llu", &config.max_page_size);
	sscanf(set_option_str("max_log_entries", DEFAULT_MAX_LOG_ENTRIES, debug_level), "%llu", &config.max_log_entries);
	sscanf(set_option_str("allow_preemptive_authentication", DEFAULT_ALLOW_PREEMPTIVE_AUTHENTICATION, debug_level), "%u", &config.allow_preemptive_authentication);
	sscanf(set_option_str("flow_offloading_enable", DEFAULT_FLOW_OFFLOADING_ENABLE, debug_level), "%u", &config.flow_offloading_enable);
	flow_offloading_kernel_check();
	sscanf(set_option_str("users_to_router_passthrough", DEFAULT_USERS_TO_ROUTER_PASSTHROUGH, debug_level), "%d", &config.users_to_router_passthrough);
	sscanf(set_option_str("fas_secure_enabled", DEFAULT_FAS_SECURE_ENABLED, debug_level), "%u", &config.fas_secure_enabled);
	sscanf(set_option_str("faskey_derived", DEFAULT_FASKEY_DERIVED, debug_level), "%u", &config.fas_key_derived);
	sscanf(set_option_str("fas_enrol", DEFAULT_FAS_ENROL, debug_level), "%d", &config.fas_enrol);
	config.fas_enrol_poll_interval = option_in_range("fas_enrol_poll_interval", DEFAULT_FAS_ENROL_POLL_INTERVAL, 10, 3600);
	config.fas_enrol_check_interval = option_in_range("fas_enrol_check_interval", DEFAULT_FAS_ENROL_CHECK_INTERVAL, 60, 86400);
	sscanf(set_option_str("remotes_refresh_interval", DEFAULT_REMOTES_REFRESH_INTERVAL, debug_level), "%u", &config.remotes_refresh_interval);
	sscanf(set_option_str("checkinterval", DEFAULT_CHECKINTERVAL, debug_level), "%u", &config.checkinterval);
	sscanf(set_option_str("ratecheckwindow", DEFAULT_RATE_CHECK_WINDOW, debug_level), "%u", &config.rate_check_window);
	sscanf(set_option_str("uploadrate", DEFAULT_UPLOAD_RATE, debug_level), "%llu", &config.upload_rate);
	sscanf(set_option_str("downloadrate", DEFAULT_DOWNLOAD_RATE, debug_level), "%llu", &config.download_rate);
	deprecated_rate_options_check();
	sscanf(set_option_str("uploadquota", DEFAULT_UPLOAD_QUOTA, debug_level), "%llu", &config.upload_quota);
	sscanf(set_option_str("downloadquota", DEFAULT_DOWNLOAD_QUOTA, debug_level), "%llu", &config.download_quota);
	sscanf(set_option_str("fup_upload_throttle_rate", DEFAULT_FUP_UPLOAD_THROTTLE_RATE, debug_level), "%llu", &config.fup_upload_throttle_rate);
	sscanf(set_option_str("fup_download_throttle_rate", DEFAULT_FUP_DOWNLOAD_THROTTLE_RATE, debug_level), "%llu", &config.fup_download_throttle_rate);
	sscanf(set_option_str("fw_mark_authenticated", DEFAULT_FW_MARK_AUTHENTICATED, debug_level), "%x", &config.fw_mark_authenticated);
	sscanf(set_option_str("fw_mark_auth_blocked", DEFAULT_FW_MARK_AUTH_BLOCKED, debug_level), "%x", &config.fw_mark_auth_blocked);
	sscanf(set_option_str("fw_mark_trusted", DEFAULT_FW_MARK_TRUSTED, debug_level), "%x", &config.fw_mark_trusted);

	// config.ip6 = DEFAULT_IP6;

	// Parameters kept in config but have no default or config value
	config.gw_address = NULL;
	config.gw_ip = NULL;
	config.gw_ip6 = NULL;
	config.gw_host6 = NULL;
	config.gw_address6 = NULL;
	config.fas_url4 = NULL;
	config.fas_url6 = NULL;
	config.gw_ip6_kind = NET_IP6_NONE;
	config.ula_prefix = NULL;
	config.gw_fqdn_dns = NULL;
	config.fas_local_ip6 = 0;
	config.http_encoded_gw_name = NULL;
	config.url_encoded_gw_name = NULL;
	config.fas_url = NULL;
	config.fas_hid = NULL;
	config.fas_gatewayhash = NULL;
	config.custom_params = NULL;
	config.custom_vars = NULL;
	config.custom_images = NULL;
	config.custom_files = NULL;
	config.tmpfsmountpoint = NULL;
	config.preauth = NULL;
	config.lockfd = 0;
	config.online_status = 0;

	// Lists
	{
		char *liststr;

		liststr = set_list_str("trustedmac", DEFAULT_TRUSTEDMACLIST, debug_level);
		parse_trusted_mac_list(liststr);
		free(liststr);

		liststr = set_list_str("fas_custom_parameters_list", DEFAULT_FAS_CUSTOM_PARAMETERS_LIST, debug_level);
		parse_fas_custom_parameters_list(liststr);
		free(liststr);

		liststr = set_list_str("fas_custom_variables_list", DEFAULT_FAS_CUSTOM_VARIABLES_LIST, debug_level);
		parse_fas_custom_variables_list(liststr);
		free(liststr);

		liststr = set_list_str("fas_custom_images_list", DEFAULT_FAS_CUSTOM_IMAGES_LIST, debug_level);
		parse_fas_custom_images_list(liststr);
		free(liststr);

		liststr = set_list_str("fas_custom_files_list", DEFAULT_FAS_CUSTOM_FILES_LIST, debug_level);
		parse_fas_custom_files_list(liststr);
		free(liststr);

		// Kept as a space separated list of language codes
		config.languages = set_list_str("languages", DEFAULT_LANGUAGES, debug_level);
	}

	// Before we do anything else, reset the firewall (cleans it, in case we are restarting or after an opennds crash)
	firewall_destroy();

	// If we don't have the Gateway IP address, get it. Exit on failure.
	if (!config.gw_ip) {
		debug(LOG_DEBUG, "Finding IP address of %s", config.gw_interface);
		config.gw_ip = get_iface_ip(config.gw_interface, config.ip6);

		if (is_addr(config.gw_ip) != 1) {
			debug(LOG_ERR, "Could not get IP address information of %s, exiting...", config.gw_interface);
			exit(1);
		} else {
			debug(LOG_NOTICE, "Interface %s is up", config.gw_interface);
		}
	}

	// format gw_address accordingly depending on if gw_ip is v4 or v6
	const char *ipfmt = config.ip6 ? "[%s]:%d" : "%s:%d";
	safe_asprintf(&config.gw_address, ipfmt, config.gw_ip, config.gw_port);

	// IPv6 clients use the interface's most stable IPv6 address (see gateway.c)
	if (!config.ip6) {
		gateway_ip6_init(&config);
	}

	config.gw_mac = get_iface_mac(config.gw_interface);

	if (config.gw_mac == NULL || config.gw_mac[0] == '\0' || strcmp(config.gw_mac, "00:00:00:00:00:00") == 0) {
		debug(LOG_ERR, "Could not get MAC address information of %s, exiting...", config.gw_interface);
		exit(1);
	}

	debug(LOG_NOTICE, "Interface %s is at %s (%s)", config.gw_interface, config.gw_ip, config.gw_mac);

	// Generate a unique faskey if not set in config, except with FAS enrolment, where the FAS gives the key.
	// If enrolment turns out not to apply (no remote FAS), setup_from_config makes one then.
	if (config.fas_enrol != 1) {
		config_generate_faskey();
	}

	// The key shared with a FAS. With enrolment, src/enrol.c decides whether this key is used.
	config_set_fas_key(config.fas_key);

	// Clean up any old database files and set some needed parameters
	log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs));

	if (log_clean(tmpfs) != 0) {
		debug(LOG_ERR, "Unable to remove old data from %s", tmpfs);
	}

	config.tmpfsmountpoint = safe_strdup(tmpfs);

	// Logs never go on the router's own flash, nor on a folder that is not a mountpoint
	config.log_mountpoint_refused = NULL;
	config.log_mountpoint_problem = log_mountpoint_resolve("/proc/mounts", tmpfs, config.log_mountpoint, logplace, sizeof(logplace));

	if (config.log_mountpoint_problem > 0) {
		config.log_mountpoint_refused = config.log_mountpoint;
	} else if (config.log_mountpoint_problem < 0) {
		snprintf(logplace, sizeof(logplace), "%s", tmpfs);
	}

	config.log_mountpoint = safe_strdup(logplace);
	debug_log_to_file(config.log_mountpoint, config.tmpfsmountpoint, (long long)config.max_log_entries);
	log_mountpoint_warn();

	lockfile = safe_calloc(STATUS_BUF);
	safe_snprintf(lockfile, STATUS_BUF, "%s/ndsctl.lock", config.tmpfsmountpoint);

	//Remove the control lock file if it exists
	if ((fd = fopen(lockfile, "r")) != NULL) {
		fclose(fd);
		remove(lockfile);
	}

	free (lockfile);
}

void log_mountpoint_warn(void)
{
	if (config.log_mountpoint_refused == NULL) {
		return;
	}

	debug_allow_repeat();
	debug(LOG_ERR, "WARNING! option log_mountpoint [ %s ] cannot be used: %s. Logs are going to [ %s ] instead and will be lost at reboot. Use a USB storage device, or remove the option.",
		config.log_mountpoint_refused, log_mountpoint_problem(config.log_mountpoint_problem), config.log_mountpoint);
}

// Parse a string to see if it is valid decimal dotted quad IP V4 format
int check_ip_format(const char *possibleip)
{
	unsigned char buf[sizeof(struct in6_addr)];

	if (inet_pton(AF_INET, possibleip, buf) > 0) {
		return 1;
	}

	return inet_pton(AF_INET6, possibleip, buf) > 0;
}

// The whole argument must be a MAC. ether_aton() accepts trailing junk.
int check_mac_format(const char possiblemac[])
{
	int i;

	if (possiblemac == NULL || strlen(possiblemac) != 17) {
		return 0;
	}

	for (i = 0; i < 17; i++) {
		if ((i % 3) == 2) {
			if (possiblemac[i] != ':') {
				return 0;
			}
		} else if (!isxdigit((unsigned char)possiblemac[i])) {
			return 0;
		}
	}

	return 1;
}

int add_to_fas_custom_parameters_list(const char possibleparam[])
{
	char param[512];
	t_FASPARAM *p = NULL;
	const char *rest;

	if (possibleparam == NULL || sscanf(possibleparam, "%511s", param) != 1) {
		debug(LOG_WARNING, "Custom Parameter is empty or invalid");
		return 1;
	}

	if (strlen(param) == sizeof(param) - 1) {
		rest = possibleparam;

		while (*rest == ' ' || *rest == '\t') {
			rest++;
		}

		rest += sizeof(param) - 1;

		if (*rest != '\0' && !isspace((unsigned char)*rest)) {
			debug(LOG_WARNING, "Custom Parameter does not fit");
			return 1;
		}
	}

	// Add Parameter to head of list
	p = safe_calloc(sizeof(t_FASPARAM));
	p->fasparam = safe_strdup(param);
	p->next = config.fas_custom_parameters_list;

	config.fas_custom_parameters_list = p;
	debug(LOG_INFO, "Added Custom Parameter [%s]", possibleparam);
	return 0;
}

int add_to_fas_custom_variables_list(const char possiblevar[])
{
	char var[512];
	t_FASVAR *p = NULL;
	const char *rest;

	if (possiblevar == NULL || sscanf(possiblevar, "%511s", var) != 1) {
		debug(LOG_WARNING, "Custom Variable is empty or invalid");
		return 1;
	}

	if (strlen(var) == sizeof(var) - 1) {
		rest = possiblevar;

		while (*rest == ' ' || *rest == '\t') {
			rest++;
		}

		rest += sizeof(var) - 1;

		if (*rest != '\0' && !isspace((unsigned char)*rest)) {
			debug(LOG_WARNING, "Custom Variable does not fit");
			return 1;
		}
	}

	// Add Variable to head of list
	p = safe_calloc(sizeof(t_FASVAR));
	p->fasvar = safe_strdup(var);
	p->next = config.fas_custom_variables_list;

	config.fas_custom_variables_list = p;
	debug(LOG_INFO, "Added Custom Variable [%s]", possiblevar);
	return 0;
}

int add_to_fas_custom_images_list(const char possibleimage[])
{
	char image[512];
	t_FASIMG *p = NULL;
	const char *rest;

	if (possibleimage == NULL || sscanf(possibleimage, "%511s", image) != 1) {
		debug(LOG_WARNING, "Custom Image is empty or invalid");
		return 1;
	}

	if (strlen(image) == sizeof(image) - 1) {
		rest = possibleimage;

		while (*rest == ' ' || *rest == '\t') {
			rest++;
		}

		rest += sizeof(image) - 1;

		if (*rest != '\0' && !isspace((unsigned char)*rest)) {
			debug(LOG_WARNING, "Custom Image does not fit");
			return 1;
		}
	}

	// Add Image to head of list
	p = safe_calloc(sizeof(t_FASIMG));
	p->fasimg = safe_strdup(image);
	p->next = config.fas_custom_images_list;

	config.fas_custom_images_list = p;
	debug(LOG_INFO, "Added Custom Image [%s]", possibleimage);
	return 0;
}

int add_to_fas_custom_files_list(const char possiblefile[])
{
	char file[512];
	t_FASFILE *p = NULL;
	const char *rest;

	if (possiblefile == NULL || sscanf(possiblefile, "%511s", file) != 1) {
		debug(LOG_WARNING, "Custom File is empty or invalid");
		return 1;
	}

	if (strlen(file) == sizeof(file) - 1) {
		rest = possiblefile;

		while (*rest == ' ' || *rest == '\t') {
			rest++;
		}

		rest += sizeof(file) - 1;

		if (*rest != '\0' && !isspace((unsigned char)*rest)) {
			debug(LOG_WARNING, "Custom File does not fit");
			return 1;
		}
	}

	// Add File to head of list
	p = safe_calloc(sizeof(t_FASFILE));
	p->fasfile = safe_strdup(file);
	p->next = config.fas_custom_files_list;

	config.fas_custom_files_list = p;
	debug(LOG_INFO, "Added Custom File [%s]", possiblefile);
	return 0;
}


int add_to_trusted_mac_list(const char possiblemac[])
{
	char mac[18];
	t_MAC *p = NULL;
	int i;

	// check for valid format
	if (!check_mac_format(possiblemac)) {
		debug(LOG_WARNING, "[%s] is not a valid MAC address", possiblemac);
		debug(LOG_WARNING, "[%s]  - please remove from trustedmac list in config file", possiblemac);
		return 1;
	}

	sscanf(possiblemac, "%17[A-Fa-f0-9:]", mac);

	for (i = 0; mac[i] != '\0'; i++) {
		mac[i] = (char)tolower((unsigned char)mac[i]);
	}

	// See if MAC is already on the list; don't add duplicates
	for (p = config.trustedmaclist; p != NULL; p = p->next) {
		if (!strcasecmp(p->mac, mac)) {
			debug(LOG_INFO, "MAC address [%s] already on trusted list", mac);
			return 1;
		}
	}

	// Add MAC to head of list
	p = safe_calloc(sizeof(t_MAC));
	p->mac = safe_strdup(mac);
	p->next = config.trustedmaclist;
	config.trustedmaclist = p;
	debug(LOG_INFO, "Added MAC address [%s] to trusted list", mac);
	return 0;
}


/* Remove given MAC address from the config's trusted mac list.
 * Return 0 on success, nonzero on failure
 */
int remove_from_trusted_mac_list(const char possiblemac[])
{
	char mac[18];
	t_MAC **p = NULL;
	t_MAC *del = NULL;

	// check for valid format
	if (!check_mac_format(possiblemac)) {
		debug(LOG_ERR, "[%s] not a valid MAC address", possiblemac);
		return -1;
	}

	sscanf(possiblemac, "%17[A-Fa-f0-9:]", mac);

	// If empty list, nothing to do
	if (config.trustedmaclist == NULL) {
		debug(LOG_INFO, "MAC address [%s] not on empty trusted list", mac);
		return -1;
	}

	// Find MAC on the list, remove it
	for (p = &(config.trustedmaclist); *p != NULL; p = &((*p)->next)) {
		if (!strcasecmp((*p)->mac, mac)) {
			// found it
			del = *p;
			*p = del->next;
			debug(LOG_INFO, "Removed MAC address [%s] from trusted list", mac);
			free(del->mac);
			free(del);
			return 0;
		}
	}

	// MAC was not on list
	debug(LOG_INFO, "MAC address [%s] not on  trusted list", mac);
	return -1;
}


/* Given a pointer to a comma or whitespace delimited sequence of
 * MAC addresses, add each MAC address to config.trustedmaclist.
 */
void parse_trusted_mac_list(const char ptr[])
{
	char *ptrcopy = NULL, *ptrcopyptr;
	char *possiblemac = NULL;

	// strsep modifies original, so let's make a copy
	ptrcopyptr = ptrcopy = safe_strdup(ptr);

	while ((possiblemac = strsep(&ptrcopy, ", \t"))) {
		if (strlen(possiblemac) > 0) {
			if (add_to_trusted_mac_list(possiblemac) < 0) {
				exit(1);
			}
		}
	}

	free(ptrcopy);
	free(ptrcopyptr);
}

int is_trusted_mac(const char *mac)
{
	s_config *config;
	t_MAC *trust_mac;

	int found = 0;

	config = config_get_config();

	/* Callers may already hold the client-list lock. Do not take that lock here. */
	LOCK_CONFIG();

	for (trust_mac = config->trustedmaclist; trust_mac != NULL; trust_mac = trust_mac->next) {
		if (!strcasecmp(trust_mac->mac, mac)) {
			found = 1;
			break;
		}
	}

	UNLOCK_CONFIG();

	return found;
}

/* Given a pointer to a comma or whitespace delimited sequence of
 * Custom FAS Parameters, add each parameter to config.fas_custom_parameters_list
 */
void parse_fas_custom_parameters_list(const char ptr[])
{
	char *ptrcopy = NULL;
	char *ptrcopyptr;
	char *possibleparam = NULL;
	char possibleparam_urlencoded[512] = {0};

	// strsep modifies original, so let's make a copy
	ptrcopyptr = ptrcopy = safe_strdup(ptr);

	while ((possibleparam = strsep(&ptrcopy, ", \t"))) {
		if (strlen(possibleparam) > 0) {

			// URL encode Parameter before parsing
			memset(possibleparam_urlencoded, 0, sizeof(possibleparam_urlencoded));
			uh_urlencode(possibleparam_urlencoded, sizeof(possibleparam_urlencoded), possibleparam, strlen(possibleparam));
			debug(LOG_DEBUG, "[%s] is the urlencoded Custom FAS Parameter", possibleparam_urlencoded);

			// name=value, both not empty, as the v11 awk check
			if (codec_pair_ok(possibleparam_urlencoded, CUSTOM_SEPARATOR)) {
				debug(LOG_INFO, "Adding parameter [%s]", possibleparam);
				add_to_fas_custom_parameters_list(possibleparam);
			} else {
				debug(LOG_WARNING, "Invalid Custom Parameter [%s] - skipping", possibleparam);
			}
		}
	}

	free(ptrcopy);
	free(ptrcopyptr);
}

/* Given a pointer to a comma or whitespace delimited sequence of
 * Custom FAS Variables, add each parameter to config.fas_custom_variables_list
 */
void parse_fas_custom_variables_list(const char ptr[])
{
	char *ptrcopy = NULL;
	char *ptrcopyptr;
	char *possiblevar = NULL;
	char possiblevar_urlencoded[512] = {0};

	debug(LOG_INFO, "Parsing list [%s] for Custom FAS Variables", ptr);

	// strsep modifies original, so let's make a copy
	ptrcopyptr = ptrcopy = safe_strdup(ptr);

	while ((possiblevar = strsep(&ptrcopy, ", \t"))) {
		if (strlen(possiblevar) > 0) {

			// URL encode Variable before parsing
			memset(possiblevar_urlencoded, 0, sizeof(possiblevar_urlencoded));
			uh_urlencode(possiblevar_urlencoded, sizeof(possiblevar_urlencoded), possiblevar, strlen(possiblevar));
			debug(LOG_DEBUG, "[%s] is the urlencoded Custom FAS Variable", possiblevar_urlencoded);

			// name=value, both not empty, as the v11 awk check
			if (codec_pair_ok(possiblevar_urlencoded, CUSTOM_SEPARATOR)) {
				debug(LOG_INFO, "Adding variable [%s]", possiblevar);
				add_to_fas_custom_variables_list(possiblevar);
			} else {
				debug(LOG_WARNING, "Invalid Custom Variable [%s] - skipping", possiblevar);
			}
		}
	}

	free(ptrcopy);
	free(ptrcopyptr);
}

/* Given a pointer to a comma or whitespace delimited sequence of
 * Custom FAS Images, add each image to config.fas_custom_images_list
 */
void parse_fas_custom_images_list(const char ptr[])
{
	char *ptrcopy = NULL;
	char *ptrcopyptr;
	char *possibleimage = NULL;
	char possibleimage_urlencoded[512] = {0};

	debug(LOG_INFO, "Parsing list [%s] for Custom FAS Images", ptr);

	// strsep modifies original, so let's make a copy
	ptrcopyptr = ptrcopy = safe_strdup(ptr);

	while ((possibleimage = strsep(&ptrcopy, ", \t"))) {
		if (strlen(possibleimage) > 0) {

			// URL encode Image before parsing
			memset(possibleimage_urlencoded, 0, sizeof(possibleimage_urlencoded));
			uh_urlencode(possibleimage_urlencoded, sizeof(possibleimage_urlencoded), possibleimage, strlen(possibleimage));
			debug(LOG_DEBUG, "[%s] is the urlencoded Custom FAS Image", possibleimage_urlencoded);

			// name=value, both not empty, as the v11 awk check
			if (codec_pair_ok(possibleimage_urlencoded, CUSTOM_SEPARATOR)) {
				debug(LOG_INFO, "Adding image [%s]", possibleimage);
				add_to_fas_custom_images_list(possibleimage);
			} else {
				debug(LOG_WARNING, "Invalid Custom Image [%s] - skipping", possibleimage);
			}
		}
	}

	free(ptrcopy);
	free(ptrcopyptr);
}

/* Given a pointer to a comma or whitespace delimited sequence of
 * Custom FAS Files, add each image to config.fas_custom_files_list
 */
void parse_fas_custom_files_list(const char ptr[])
{
	char *ptrcopy = NULL;
	char *ptrcopyptr;
	char *possiblefile = NULL;
	char possiblefile_urlencoded[512] = {0};

	debug(LOG_INFO, "Parsing list [%s] for Custom FAS Files", ptr);

	// strsep modifies original, so let's make a copy
	ptrcopyptr = ptrcopy = safe_strdup(ptr);

	while ((possiblefile = strsep(&ptrcopy, ", \t"))) {
		if (strlen(possiblefile) > 0) {

			// URL encode Image before parsing
			memset(possiblefile_urlencoded, 0, sizeof(possiblefile_urlencoded));
			uh_urlencode(possiblefile_urlencoded, sizeof(possiblefile_urlencoded), possiblefile, strlen(possiblefile));
			debug(LOG_DEBUG, "[%s] is the urlencoded Custom FAS Image", possiblefile_urlencoded);

			// name=value, both not empty, as the v11 awk check
			if (codec_pair_ok(possiblefile_urlencoded, CUSTOM_SEPARATOR)) {
				debug(LOG_INFO, "Adding file [%s]", possiblefile);
				add_to_fas_custom_files_list(possiblefile);
			} else {
				debug(LOG_WARNING, "Invalid Custom File [%s] - skipping", possiblefile);
			}
		}
	}

	free(ptrcopy);
	free(ptrcopyptr);
}

/** Set the debug log level.  See syslog.h
 *  Return 0 on success.
 */
int set_debuglevel(const char opt[])
{
	int setlevel;
	int level;

	if (debuglevel_parse(opt, &level) != 0) {
		return 1;
	}

	config.debuglevel = level;

	setlevel = log_set_debuglevel(config.tmpfsmountpoint, level);

	if (setlevel >= 0) {
		debug(LOG_DEBUG, "debuglevel [%d] signaled to externals - [%d] acknowledged", level, setlevel);
	} else {
		debug(LOG_ERR, "debuglevel [%d] signaled to externals - unable to set", level);
	}

	return 0;
}

