/* SPDX-License-Identifier: GPL-2.0-or-later */
/************************************************************************\
 * This program is free software; you can redistribute it and/or	*
 * modify it under the terms of the GNU General Public License as	*
 * published by the Free:Software Foundation; either version 2 of	*
 * the License, or (at your option) any later version.			*
 *									*
 * This program is distributed in the hope that it will be useful,	*
 * but WITHOUT ANY WARRANTY; without even the implied warranty of	*
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.		*
 * See the GNU General Public License for more details.		*
\************************************************************************/

/** @internal
 * @file http_microhttpd.c
 * @brief a httpd implementation using libmicrohttpd
 * @author Copyright (C) 2015 Alexander Couzens <lynxis@fe80.eu>
 * @author Copyright (C) 2015-2023 The openNDS contributors <opennds@blue-wave.net>
 * @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
 */

#include <sys/resource.h>
#include <microhttpd.h>
#include <syslog.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <pthread.h>
#include <linux/limits.h>
#include <limits.h>
#include <fcntl.h>
#include <unistd.h>

#include "client_list.h"
#include "conf.h"
#include "common.h"
#include "debug.h"
#include "auth.h"
#include "http_microhttpd.h"
#include "http_microhttpd_utils.h"
#include "firewall.h"
#include "mimetypes.h"
#include "safe.h"
#include "util.h"
#include "lib/spawn.h"
#include "lib/binauth.h"
#include "lib/session.h"
#include "lib/codec.h"
#include "lib/loginfields.h"
#include "enrol.h"
#include "lib/crypto.h"
#include "lib/faskey.h"
#include "lib/fasapi.h"
#include "main.h"
#include "portal.h"
#include "email.h"
#include "lib/pages.h"
#include "lib/net.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))


// Max length of a query string QUERYMAXLEN in bytes defined in common.h

// Max dynamic html page size HTMLMAXSIZE in bytes defined in common.h


static t_client *add_client(const char mac[], const char ip[]);
static int authenticated(struct MHD_Connection *connection, const char *url, t_client *client);
static int preauthenticated(struct MHD_Connection *connection, const char *url, t_client *client);
static int authenticate_client(struct MHD_Connection *connection, const char *redirect_url, t_client *client);
static enum MHD_Result get_host_value_callback(void *cls, enum MHD_ValueKind kind, const char *key, const char *value);
static enum MHD_Result get_user_agent_callback(void *cls, enum MHD_ValueKind kind, const char *key, const char *value);
static enum MHD_Result get_accept_callback(void *cls, enum MHD_ValueKind kind, const char *key, const char *value);
static int serve_file(struct MHD_Connection *connection, t_client *client, const char *url);
static int serve_theme_asset(struct MHD_Connection *connection, const char *name);
static int show_preauthpage(struct MHD_Connection *connection, const char *query);
static int send_json(struct MHD_Connection *connection, const char *json);
static int encode_and_redirect_to_splashpage(struct MHD_Connection *connection, t_client *client, const char *originurl, const char *querystr);
static int redirect_to_splashpage(struct MHD_Connection *connection, t_client *client, const char *host, const char *url);
static int send_error(struct MHD_Connection *connection, int error);
static int send_redirect_temp(struct MHD_Connection *connection, t_client *client, const char *url);
static int is_foreign_hosts(struct MHD_Connection *connection, const char *host);
static int get_query(struct MHD_Connection *connection, char **collect_query, const char *separator);
static char *construct_querystring(struct MHD_Connection *connection, t_client *client, char *originurl, char *querystr);
static const char *lookup_mimetype(const char *filename);
static int send_page(struct MHD_Connection *connection, char *html, unsigned int code, const char *refresh_url);
static int show_builtin_preauth(struct MHD_Connection *connection, t_client *client);
static int show_builtin_status(struct MHD_Connection *connection, t_client *client);
static int show_pending(struct MHD_Connection *connection, t_client *client);
static int show_trusted_only(struct MHD_Connection *connection, t_client *client);
static int show_dhcp_denied(struct MHD_Connection *connection, t_client *client, const char *mac, const char *ip);
static int dhcp_auto_login(struct MHD_Connection *connection, const char *url, t_client *client);

struct MHD_Daemon * webserver = NULL;

/* The IPv6 web server, on the same port, when the gateway interface has an IPv6 address */
static struct MHD_Daemon *webserver6 = NULL;

void custom_logger(void *arg, const char *fmt, va_list ap) {
	char buf[256];
	vsnprintf(buf, sizeof(buf), fmt, ap);
	debug(LOG_ERR, "MHD: %s (errno: %s)", buf, strerror(errno));
}

void stop_mhd(void) {
    debug(LOG_INFO, "Quiescing MHD daemon [%lu]", webserver);
    if (webserver) {
        MHD_quiesce_daemon(webserver);
        usleep(100000); // Wait 100ms for connections to close
        debug(LOG_INFO, "Calling MHD_stop_daemon [%lu]", webserver);
        MHD_stop_daemon(webserver);
        webserver = NULL; // Prevent reuse of stale pointer
    }

	if (webserver6) {
		MHD_quiesce_daemon(webserver6);
		MHD_stop_daemon(webserver6);
		webserver6 = NULL;
	}
}

/* The IPv6 web server listens on the port at every IPv6 address of the router (the
 * firewall sends IPv6 clients to the gateway IPv6 address), so a new gateway IPv6
 * address needs no new server: it is started once, when there is an address.
 */
static void start_ip6_server(s_config *config)
{
	webserver6 = MHD_start_daemon(
		MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_EPOLL | MHD_USE_TCP_FASTOPEN | MHD_USE_IPv6,
		config->gw_port,
		NULL,
		NULL,
		libmicrohttpd_cb,
		NULL,
		MHD_OPTION_EXTERNAL_LOGGER, custom_logger, NULL,
		MHD_OPTION_CONNECTION_LIMIT, (unsigned int) 100,
		MHD_OPTION_CONNECTION_TIMEOUT, (unsigned int) 10,
		MHD_OPTION_PER_IP_CONNECTION_LIMIT, (unsigned int) 10,
		MHD_OPTION_END);

	if (webserver6 == NULL) {
		debug(LOG_ERR, "Could not create the IPv6 web server: %s. IPv6 clients cannot reach the portal.", strerror(errno));
	} else {
		debug(LOG_NOTICE, "Created IPv6 web server on port %u, for IPv6 clients at %s", config->gw_port, config->gw_address6);
	}
}

void http_ip6_server_update(void)
{
	s_config *config = config_get_config();

	if (webserver6 != NULL) {
		return;
	}

	if (webserver == NULL || config->gw_ip6 == NULL) {
		return;
	}

	start_ip6_server(config);
}

int http_ip6_server_running(void)
{
	if (webserver6 != NULL) {
		return 1;
	}

	return 0;
}

void start_mhd(void)
{
	// Initializes the web server
	s_config *config;
	config = config_get_config();

	// Set ulimit to 4096
	struct rlimit rl;
	getrlimit(RLIMIT_NOFILE, &rl);
	rl.rlim_cur = 4096;
	setrlimit(RLIMIT_NOFILE, &rl);

	if ((webserver = MHD_start_daemon(
		MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_EPOLL | MHD_USE_TCP_FASTOPEN,
		config->gw_port,
		NULL,
		NULL,
		libmicrohttpd_cb,
		NULL,
		MHD_OPTION_EXTERNAL_LOGGER, custom_logger, NULL,
		MHD_OPTION_CONNECTION_LIMIT, (unsigned int) 100,
		MHD_OPTION_CONNECTION_TIMEOUT, (unsigned int) 10,
		MHD_OPTION_PER_IP_CONNECTION_LIMIT, (unsigned int) 10,
		MHD_OPTION_END)) == NULL) {

		debug(LOG_ERR, "Could not create web server: %s", strerror(errno));
		exit(1);

	}

	debug(LOG_INFO, "MHD Handle [%lu]", webserver);

	// The same web server for IPv6 clients, on its own IPv6 only socket and thread
	if (config->gw_ip6 != NULL) {
		start_ip6_server(config);
	}
}


/* Call the BinAuth script or program with output and input arguments.
 * Output arguments to BinAuth:
 * We will send client->mac, username_enc, password_enc, redirect_url_enc_buf, enc_user_agent, client->ip, client->token, custom_enc.
 * The BinAuth script will return &seconds, &upload_rate, &download_rate, &upload_quota, &download_quota, &idle_timeout
 *
 * Input arguments from BinAuth:
 * BinAuth will return values for Session length, rates and quotas.
 * It is the responsibility of the script to obtain/calculate/generate these values.
*/

static int do_binauth(
	struct MHD_Connection *connection,
	t_client *client,
	int *seconds_ret,
	unsigned long long int *upload_rate_ret,
	unsigned long long int *download_rate_ret,
	unsigned long long int *upload_quota_ret,
	unsigned long long int *download_quota_ret,
	int *idle_timeout_ret,
	const char *redirect_url
	)
{

	char *redirect_url_enc_buf;
	const char *custom;
	char *custom_enc;
	char *binauth_argv[8];
	struct binauth_result *result;
	const char *user_agent = NULL;
	char *enc_user_agent;
	int rc = 1;

	// Get the client user agent. The callback stores MHD's header pointer.
	MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);

	if (user_agent == NULL) {
		return send_error(connection, 403);
	}

	debug(LOG_DEBUG, "BinAuth: User Agent is [ %s ]", user_agent);

	// Get custom data string as passed in the query string

	custom = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "custom");

	if (!custom || strlen(custom) == 0) {
		custom="bmE=";
	}

	custom_enc = safe_calloc(CUSTOM_ENC);
	uh_urlencode(custom_enc, CUSTOM_ENC, custom, strlen(custom));

	debug(LOG_DEBUG, "BinAuth: custom data [ %s ]", custom_enc);

	redirect_url_enc_buf = safe_calloc(REDIRECT_URL_ENC_BUF);
	uh_urlencode(redirect_url_enc_buf, REDIRECT_URL_ENC_BUF, redirect_url, strlen(redirect_url));

	debug(LOG_DEBUG, "BinAuth: Redirect URL is [ %s ]", redirect_url_enc_buf);

	enc_user_agent = safe_calloc(ENC_USER_AGENT);
	uh_urlencode(enc_user_agent, ENC_USER_AGENT, user_agent, strlen(user_agent));

	debug(LOG_DEBUG, "BinAuth: User Agent is [ %s ]", enc_user_agent);

	// Each value is one argument. Nothing is run through a shell.
	binauth_argv[0] = "auth_client";
	binauth_argv[1] = client->mac;
	binauth_argv[2] = redirect_url_enc_buf;
	binauth_argv[3] = enc_user_agent;
	binauth_argv[4] = client->ip;
	binauth_argv[5] = client->token;
	binauth_argv[6] = custom_enc;
	binauth_argv[7] = NULL;

	debug(LOG_DEBUG, "BinAuth arguments: [%s] [%s] [%s] [%s] [%s] [%s] [%s]",
		binauth_argv[0], binauth_argv[1], binauth_argv[2], binauth_argv[3],
		binauth_argv[4], binauth_argv[5], binauth_argv[6]);

	// The opennds CLI or ndsctl will fail to get the lock if run within the custom binauth script, so lock it
	result = safe_calloc(sizeof(*result));

	if (control_lock() == 0) {
		rc = auth_binauth_builtin(7, binauth_argv, result);

		// unlock the control lock
		control_unlock();
	}

	free(custom_enc);
	free(redirect_url_enc_buf);
	free(enc_user_agent);

	if (rc != 0) {
		debug(LOG_DEBUG, "BinAuth refused the client");
		free(result);
		return 1;
	}

	// BinAuth gives the session length in minutes, as sessiontimeout is
	if (result->sessiontimeout <= 0) {
		*seconds_ret = 0;
	} else if (result->sessiontimeout > INT_MAX / 60) {
		*seconds_ret = (INT_MAX / 60) * 60;
	} else {
		*seconds_ret = (int)result->sessiontimeout * 60;
	}

	*upload_rate_ret = (unsigned long long)MAX(result->upload_rate, 0);
	*download_rate_ret = (unsigned long long)MAX(result->download_rate, 0);
	*upload_quota_ret = (unsigned long long)MAX(result->upload_quota, 0);
	*download_quota_ret = (unsigned long long)MAX(result->download_quota, 0);
	*idle_timeout_ret = session_idle_clamp(result->idle_timeout);
	debug(LOG_DEBUG, "BinAuth returned session length: %d seconds", *seconds_ret);
	free(result);
	return 0;
}

struct collect_query {
	int i;
	char **elements;
};

static enum MHD_Result collect_query_string(void *cls, enum MHD_ValueKind kind, const char *key, const char * value)
{
	// what happens when '?=foo' supplied?
	struct collect_query *collect_query = cls;
	if (key && !value) {
		collect_query->elements[collect_query->i] = safe_strdup(key);
	} else if (key && value) {
		safe_asprintf(&(collect_query->elements[collect_query->i]), "%s=%s", key, value);
	}
	collect_query->i++;
	return MHD_YES;
}

// a dump iterator required for counting all elements
static enum MHD_Result counter_iterator(void *cls, enum MHD_ValueKind kind, const char *key, const char *value)
{
	return MHD_YES;
}

static int is_foreign_hosts(struct MHD_Connection *connection, const char *host)
{
	s_config *config = config_get_config();
	const char *ip4 = NULL;
	const char *ip6 = NULL;

	// A request with no Host header is served
	if (host == NULL) {
		return 0;
	}

	debug(LOG_DEBUG, "Our host: %s Requested host: %s", config->gw_address, host);

	if (strchr(config->gw_ip, ':') != NULL) {
		ip6 = config->gw_ip;
	} else {
		ip4 = config->gw_ip;
		ip6 = config->gw_ip6;
	}

	if (net_host_is_gateway(host, ip4, ip6, config->gw_port, config->gw_fqdn)) {
		return 0;
	}

	return 1;
}

// @brief Get the client MAC for an IP address from the neighbour table (netlink)
int
get_client_mac(char mac[18], const char req_ip[])
{
	char ip[NET_ADDR_SIZE];
	char found[NET_MAC_SIZE];
	int state;

	state = net_neigh_find(req_ip, ip, sizeof(ip), found, sizeof(found));

	if (state < 0 || found[0] == '\0') {
		return -1;
	}

	snprintf(mac, 18, "%s", found);
	return 0;
}

/**
 * @brief get_client_ip
 * @param connection
 * @return ip address - must be freed by caller
 */
static int
get_client_ip(char ip_addr[INET6_ADDRSTRLEN], struct MHD_Connection *connection)
{
	const union MHD_ConnectionInfo *connection_info;
	const struct sockaddr *client_addr;
	const struct sockaddr_in *addrin;
	const struct sockaddr_in6 *addrin6;

	if (!(connection_info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CLIENT_ADDRESS))) {
		return -1;
	}

	// cast required for legacy MHD API < 0.9.6
	client_addr = (const struct sockaddr *) connection_info->client_addr;
	addrin = (const struct sockaddr_in *) client_addr;
	addrin6 = (const struct sockaddr_in6 *) client_addr;

	switch (client_addr->sa_family) {
	case AF_INET:
		if (inet_ntop(AF_INET, &addrin->sin_addr, ip_addr, INET_ADDRSTRLEN)) {
		debug(LOG_DEBUG, "client ip address is [ %s ]", ip_addr);
			return 0;
		}
		break;

	case AF_INET6:
		if (inet_ntop(AF_INET6, &addrin6->sin6_addr, ip_addr, INET6_ADDRSTRLEN)) {
		debug(LOG_DEBUG, "client ip address is [ %s ]", ip_addr);
			return 0;
		}
		break;
	}

	return -1;
}

/**
 * @brief libmicrohttpd_cb called when the client does a request to this server
 * @param cls unused
 * @param connection - client connection
 * @param url - which url was called
 * @param method - POST / GET / ...
 * @param version http 1.0 or 1.1
 * @param upload_data - unused
 * @param upload_data_size - unused
 * @param ptr - unused
 * @return
 */
enum MHD_Result libmicrohttpd_cb(
	void *cls,
	struct MHD_Connection *connection,
	const char *url,
	const char *method,
	const char *version,
	const char *upload_data,
	size_t *upload_data_size,
	void **ptr) {

	t_client *client;
	char ip[INET6_ADDRSTRLEN+1];
	char mac[18];
	const char *dds = "../";
	const char *mhdstatus = "/mhdstatus";
	int rc = 0;
	int change;
	char *msg;
	s_config *config;

	config = config_get_config();

	debug(LOG_DEBUG, "client access: %s %s", method, url);

	// only allow get
	if (0 != strcmp(method, "GET")) {
		debug(LOG_DEBUG, "Unsupported http method %s, Network Authentication required (Error 511)", method);
		return send_error(connection, 511);
	}

	// block path traversal
	if (strstr(url, dds) != NULL) {
		debug(LOG_WARNING, "Probable Path Traversal Attack Detected - %s", url);
		return send_error(connection, 403);
	}

	// check for mhdstatus request
	if (strstr(url, mhdstatus) != NULL) {
		debug(LOG_DEBUG, "MHD Status Request - %s", url);
		return send_error(connection, 200);
	}


	/* switch between preauth, authenticated
	 * - always - set caching headers
	 * a) possible implementation - redirect first and serve them using a tempo redirect
	 * b) serve direct
	 * should all requests redirected? even those to .css, .js, ... or respond with 404/503/...
	 */

	rc = get_client_ip(ip, connection);
	if (rc != 0) {
		return send_error(connection, 503);
	}

	// The portal addresses in this answer are those of the client's address family
	portal_request_from(ip,
		MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_HOST),
		MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_ACCEPT_LANGUAGE));


	// check if client ip is on our subnet
	msg = safe_calloc(SMALL_BUF);
	rc = get_interface_by_ip(ip, msg, SMALL_BUF);

	if (rc == 0) {
		debug(LOG_DEBUG, "Interface used to route ip [%s] is [%s]", ip, msg);
		debug(LOG_DEBUG, "Gateway Interface is [%s]", config->gw_interface);

		if (strcmp(config->gw_interface, msg) == 0) {
			debug(LOG_DEBUG, "Client ip address [%s] is on our subnet using interface [%s]", ip, msg);
		} else {
			debug(LOG_NOTICE, "Client ip address [%s] is  NOT on our subnet and is using interface [%s]", ip, msg);
			free(msg);
			return send_error(connection, 403);
		}
	} else {
		debug(LOG_DEBUG, "ip subnet test failed: Continuing...");
	}

	free (msg);

	rc = get_client_mac(mac, ip);
	if (rc != 0) {
		return send_error(connection, 503);
	}

	LOCK_CLIENT_LIST();
	client = client_list_find(mac, ip);

	if (client) {
		client->refcount++;
		change = client_note_address(client, ip);

		if (change != 0 && (client->fw_connection_state == FW_MARK_AUTHENTICATED || client->fw_connection_state == FW_MARK_AUTH_BLOCKED)) {
			firewall_client_address(client, change, ip);
		}
	}

	UNLOCK_CLIENT_LIST();

	if (!client) {
		client = add_client(mac, ip);

		if (!client) {
			// DHCP clients only: an IPv4 client with no DHCP lease gets the styled access denied page
			if (config->builtin_login == LOGIN_OPTION_DHCP_AUTO) {
				return show_dhcp_denied(connection, NULL, mac, ip);
			}

			return send_error(connection, 403);
		}
	}

	// A language chosen on any page is remembered for this client
	portal_remember_language(client, MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "lang"));

	if (client->fw_connection_state == FW_MARK_AUTHENTICATED ||
			client->fw_connection_state == FW_MARK_TRUSTED) {
		// client is already authenticated, maybe they clicked/tapped "back" on the CPD browser or maybe they want the info page.
		rc = authenticated(connection, url, client);
	} else {
		rc = preauthenticated(connection, url, client);
	}

	client_list_unpin(client);
	return rc;
}

/**
 * @brief check if url contains authdir
 * @param url
 * @param authdir
 * @return
 *
 * url must look ("/%s/", authdir) to match this
 */
static int check_authdir_match(const char *url, const char *authdir)
{
	debug(LOG_DEBUG, "url is [ %s ], checking for [ %s ]", url, authdir);

	if (strlen(url) != (2 + strlen(authdir)))
		return 0;

	if (strncmp(url + 1, authdir, strlen(authdir)))
		return 0;

	// match
	return 1;
}

/**
 * @brief try_to_authenticate
 * @param connection
 * @param client
 * @param host
 * @param url
 * @return
 */
static int try_to_authenticate(struct MHD_Connection *connection, t_client *client, const char *host, const char *url)
{
	s_config *config;
	const char *tok;
	char *rhid;
	char *rhidraw;
	char faskey[FASKEY_MAX_LEN + 1];

	config = config_get_config();

	// Check for authdir
	if (check_authdir_match(url, config->authdir)) {
		tok = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "tok");

		if (tok == NULL) {
			return send_error(connection, 403);
		}

		debug(LOG_DEBUG, "client->token=%s tok=%s ", client->token, tok );

		//Check if token (tok) or hash_id (hid) mode
		if (strlen(tok) > 8) {
			// hid mode
			rhidraw = safe_calloc(SMALL_BUF);
			config_fas_key(faskey, sizeof(faskey));
			safe_snprintf(rhidraw, SMALL_BUF, "%s%s", client->hid, faskey);
			crypto_wipe(faskey, sizeof(faskey));
			rhid = safe_calloc(STATUS_BUF);
			hash_str(rhid, STATUS_BUF, rhidraw);
			crypto_wipe(rhidraw, SMALL_BUF);
			free (rhidraw);
			if (tok && !strcmp(rhid, tok)) {
				// rhid is valid
				free(rhid);
				return 1;
			}
			free(rhid);
		} else {
			// tok mode
			if (tok && !strcmp(client->token, tok)) {
				// Token is valid
				return 1;
			}
		}
	}

	debug(LOG_WARNING, "Token is invalid" );

/*	//TODO: do we need denydir?
	if (check_authdir_match(url, config->denydir)) {
		// matched to deauth
		return 0;
	}
*/

	return 0;
}

/**
 * @brief authenticate the client and redirect them
 * @param connection
 * @param ip_addr - needs to be freed
 * @param mac - needs to be freed
 * @param redirect_url - redirect the client to this url
 * @return
 */
static int authenticate_client(struct MHD_Connection *connection,
							const char *redirect_url,
							t_client *client)
{
	s_config *config = config_get_config();
	time_t now = time(NULL);
	int seconds = 60 * config->sessiontimeout;
	unsigned long long int uploadrate = 0;
	unsigned long long int downloadrate = 0;
	unsigned long long int uploadquota = 0;
	unsigned long long int downloadquota = 0;
	int idletimeout = 0;
	int rc;
	int ret;
	char *redirect_url_enc;
	char *querystr;
	const char *custom;
	struct email_fas_login login;
	int attempts_left = 0;
	int refused;

	// Trusted only: the portal never authenticates a client
	if (config->builtin_login == LOGIN_OPTION_TRUSTED_ONLY) {
		return send_error(connection, 403);
	}

	client->window_counter = 0;
	client->rate_exceeded = 0;
	client->upload_limiting = 0;
	client->download_limiting = 0;
	client->upload_rate = 0;
	client->download_rate = 0;
	client->uprate = 0;
	client->downrate = 0;
	client->upload_quota = 0;
	client->download_quota = 0;
	client->idle_timeout = 0;
	client->download_burst = 0;
	client->upload_burst = 0;
	client->inc_byte_limit = 0;
	client->out_byte_limit = 0;

	client->session_start = now;

	if (seconds > 0) {
		client->session_end = now + seconds;
	} else {
		client->session_end = 0;
	}

	debug(LOG_DEBUG, "redirect_url is [ %s ]", redirect_url);

	// get custom string
	custom = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "custom");

	if (!custom || strlen(custom) == 0) {
		custom="bmE=";
	}

	/* A FAS login with an email address gets the email checks of the built-in login. They run
		once, here, before BinAuth, which runs twice on this path (auth_client, then client_auth). */
	refused = email_fas_check(client->mac, custom, &login, &attempts_left);

	if (refused != 0) {
		debug(LOG_INFO, "FAS login from [%s] refused: the email address cannot be used", client->mac);
		rc = 1;
	} else {
		rc = do_binauth(
			connection,
			client,
			&seconds,
			&uploadrate,
			&downloadrate,
			&uploadquota,
			&downloadquota,
			&idletimeout,
			redirect_url
		);
	}

	if (rc != 0) {
		/*BinAuth denies access so redirect client back to login/splash page where they can try again.
			If FAS is enabled, this will cause nesting of the contents of redirect_url,
			FAS should account for this if used with BinAuth.
		*/

		redirect_url_enc = safe_calloc(REDIRECT_URL_ENC_BUF);
		uh_urlencode(redirect_url_enc, REDIRECT_URL_ENC_BUF, redirect_url, strlen(redirect_url));

		debug(LOG_DEBUG, "redirect_url after binauth deny: %s", redirect_url);
		debug(LOG_DEBUG, "redirect_url_enc after binauth deny: %s", redirect_url_enc);

		querystr = safe_calloc(ENC_QUERYSTR);
		querystr=construct_querystring(connection, client, redirect_url_enc, querystr);
		ret = encode_and_redirect_to_splashpage(connection, client, redirect_url_enc, querystr);
		free(querystr);
		free(redirect_url_enc);
		return ret;
	}
	rc = auth_client_auth(client->id, "client_auth", custom);

	// override remaining client values that might have been set by binauth

	if (seconds == 0) {
		seconds = (60 * config->sessiontimeout);
	}

	debug(LOG_DEBUG, "timeout seconds: %d", seconds);

	if (seconds != (60 * config->sessiontimeout)) {
		client->session_end = (client->session_start + seconds);
	}

	if (downloadrate > 0) {
		client->download_rate = downloadrate;
	}
	if (uploadrate > 0) {
		client->upload_rate = uploadrate;
	}

	if (downloadquota > 0) {
		client->download_quota = downloadquota;
	}
	if (uploadquota > 0) {
		client->upload_quota = uploadquota;
	}

	// 0 from BinAuth is the authidletimeout option
	if (idletimeout > 0) {
		client->idle_timeout = idletimeout;
	}

	// error checking
	if (rc != 0) {
		return send_error(connection, 503);
	}

	// With email_enable 1, the welcome email in the visitor's language
	if (login.address[0] != '\0') {
		const char *user_agent = NULL;
		char client_lang[32];
		char lang[32];
		char origin[512];

		LOCK_CLIENT_LIST();
		snprintf(client_lang, sizeof(client_lang), "%s", client->lang);
		snprintf(origin, sizeof(origin), "%s", client->origin_url);
		UNLOCK_CLIENT_LIST();

		MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);
		portal_fas_language(client->mac, login.lang, client_lang, lang, sizeof(lang));
		email_login_done(client->mac, client->ip, login.address, lang, login.details,
			client->client_type ? client->client_type : "cpd_can", user_agent, origin);
	}

	if (redirect_url) {
		return send_redirect_temp(connection, client, redirect_url);
	} else {
		return send_error(connection, 200);
	}

	debug(LOG_DEBUG, "authenticate: Session Start - %lu Session End - %lu", client->session_start, client->session_end);
}

/**
 * @brief authenticated - called for all request from authenticated clients.
 * @param connection
 * @param ip_addr
 * @param mac
 * @param url
 * @param client
 * @return
 *
 * It's unsual to received request from clients which are already authenticated.
 * Happens when the user:
 * - clicked in multiple windows on "accept" -> redirect to origin - no checking
 * - when the user reloaded a splashpage -> redirect to origin
 * - when a user calls deny url -> deauth it
 */
static int authenticated(struct MHD_Connection *connection,
						const char *url,
						t_client *client)
{
	s_config *config = config_get_config();
	const char *host = portal_gw_address();
	char *redirect_to_us = NULL;
	char *fasurl;
	char *query;
	char *msg;
	char *clientif;
	const char *accept = NULL;
	char *originurl_raw = NULL;
	char *captive_json = NULL;
	char *buff;
	int rc;
	int ret;
	struct MHD_Response *response;

	ret = MHD_get_connection_values(connection, MHD_HEADER_KIND, get_host_value_callback, &host);

	if (ret < 1) {
		debug(LOG_ERR, "authenticated: Error getting host");
		return MHD_NO;
	} else {
		debug(LOG_DEBUG, "An authenticated client is requesting: host [%s] url [%s]", host, url);
	}

	if (host == NULL) {
		debug(LOG_ERR, "authenticated: Error getting host");
		host = portal_gw_address();
	}

	// Is it an RFC8908 type request? - check Accept: header
	// The callback stores MHD's header pointer. Do not allocate a buffer for it.
	ret = MHD_get_connection_values(connection, MHD_HEADER_KIND, get_accept_callback, &accept);

	if (ret < 1) {
		debug(LOG_ERR, "authenticated: Error getting Accept header");
		return MHD_NO;
	}

	if (accept && strcmp(accept, "application/captive+json") == 0) {
		debug(LOG_NOTICE, "authenticated: Accept header [%s]", accept);
		debug(LOG_NOTICE, "authenticated: RFC 8908 captive+json request received");

		originurl_raw = safe_calloc(SMALL_BUF);
		captive_json = safe_calloc(SMALL_BUF);

		safe_snprintf(originurl_raw, SMALL_BUF, "http://%s", portal_gw_url_host());

		safe_snprintf(captive_json, SMALL_BUF,
			"{ \"captive\": false, \"user-portal-url\": \"%s\", \"venue-info-url\": \"%s\", \"can-extend-session\": false }",
			originurl_raw,
			originurl_raw
		);

		debug(LOG_DEBUG, "captive_json [%s]", captive_json);
		ret = send_json(connection, captive_json);

		free(originurl_raw);
		free(captive_json);
		return ret;
	}

	/* check if this is a late request, meaning the user tries to get the internet, but ended up here,
	 * because the nftables rule came too late
	 */
	if (is_foreign_hosts(connection, host)) {
		// might happen if the firewall rule isn't yet installed
			return send_error(connection, 511);
	}

	if (check_authdir_match(url, config->denydir)) {
		debug(LOG_NOTICE, "Deauthentication request - client  [%s]", client->mac);
		auth_client_deauth(client->id, "client_deauth");
		debug(LOG_DEBUG, "Post deauth redirection [%s]", portal_gw_address());

		redirect_to_us = safe_calloc(QUERYMAXLEN);

		if (!redirect_to_us) {
			ret = send_error(connection, 503);
			free(redirect_to_us);
			return ret;
		}

		safe_snprintf(redirect_to_us, QUERYMAXLEN, "http://%s/", portal_gw_address());

		ret = send_redirect_temp(connection, client, redirect_to_us);
		free (redirect_to_us);
		return ret;
	}

	if (check_authdir_match(url, config->authdir)) {
		clientif = safe_calloc(STATUS_BUF);
		get_client_interface(clientif, STATUS_BUF, client->mac);

		if (config->fas_port && !config->preauth) {
			query = safe_calloc(QUERYMAXLEN);

			if (!query) {
				ret = send_error(connection, 503);
				free(query);
				return ret;
			}

			fasurl = safe_calloc(QUERYMAXLEN);

			if (!fasurl) {
				ret = send_error(connection, 503);
				free(clientif);
				free(query);
				free(fasurl);
				return ret;
			}

			get_query(connection, &query, HTMLQUERYSEPARATOR);

			safe_snprintf(fasurl, QUERYMAXLEN, "%s%s%sstatus=authenticated",
				config->fas_url,
				query,
				HTMLQUERYSEPARATOR
			);
			debug(LOG_DEBUG, "fasurl [%s]", fasurl);
			debug(LOG_DEBUG, "query [%s]", query);
			ret = send_redirect_temp(connection, client, fasurl);
			free(clientif);
			free(query);
			free(fasurl);
			return ret;
		} else if (config->fas_port && config->builtin_login > 0) {
			free(clientif);
			return show_builtin_status(connection, client);
		} else if (config->fas_port && config->preauth) {
			fasurl = safe_calloc(QUERYMAXLEN);
			safe_snprintf(fasurl, QUERYMAXLEN, "?clientip=%s%sgatewayname=%s%sgatewayaddress=%s%sclientif=%s%sstatus=authenticated",
				client->ip,
				QUERYSEPARATOR,
				config->url_encoded_gw_name,
				QUERYSEPARATOR,
				portal_gw_ip_address(),
				QUERYSEPARATOR,
				clientif,
				QUERYSEPARATOR
			);
			debug(LOG_DEBUG, "fasurl %s", fasurl);
			ret = show_preauthpage(connection, fasurl);
			free(fasurl);
			free(clientif);
			return ret;	
		}
		free(clientif);
	}

	if (check_authdir_match(url, config->preauthdir)) {

		if (config->fas_port && config->builtin_login > 0) {
			return show_builtin_preauth(connection, client);
		}

		if (config->fas_port) {
			query = safe_calloc(QUERYMAXLEN);
			fasurl = safe_calloc(QUERYMAXLEN);

			if (!query) {
				ret = send_error(connection, 503);
				free(query);
				free(fasurl);
				return ret;
			}

			get_query(connection, &query, QUERYSEPARATOR);

			safe_snprintf(fasurl, QUERYMAXLEN, "%s%sstatus=authenticated",
				query,
				QUERYSEPARATOR
			);

			debug(LOG_DEBUG, "preauthdir: fasurl %s", fasurl);
			ret = show_preauthpage(connection, fasurl);
			free(query);
			free(fasurl);
			return ret;
		}
	}

	// User just entered gatewayaddress:gatewayport so give them the info page
	if ((strcmp(url, "/") == 0 || strcmp(url, "/login") == 0) && portal_builtin_status()) {
		return show_builtin_status(connection, client);
	}

	// A custom statuspath script (legacy, v12 only)
	if (strcmp(url, "/") == 0 || strcmp(url, "/login") == 0) {
		query = safe_calloc(QUERYMAXLEN);

		if (!query) {
			ret = send_error(connection, 503);
			free(query);
			return ret;
		}

		get_query(connection, &query, QUERYSEPARATOR);
		debug(LOG_DEBUG, "status_query=[%s]", query);

		buff = safe_calloc(MID_BUF);

		if (!buff) {
			free(query);
			ret = send_error(connection, 503);
			return ret;
		}

		b64_encode(buff, MID_BUF, query, strlen(query));

		debug(LOG_DEBUG, "b64_status_query=[%s]", buff);

		msg = safe_calloc(HTMLMAXSIZE);

		if (!msg) {
			free(query);
			free(buff);
			ret = send_error(connection, 503);
			return ret;
		}

		rc = execute_ret(msg, HTMLMAXSIZE - 1, "%s status '%s' '%s'", config->status_path, client->ip, buff);

		free(query);
		free(buff);

		if (rc != 0) {
			debug(LOG_WARNING, "Script: %s - failed to execute", config->status_path);
			free(msg);
			ret = send_error(connection, 503);
			return ret;
		}

		// serve the script output (in msg)
		response = MHD_create_response_from_buffer(strlen(msg), (char *)msg, MHD_RESPMEM_MUST_FREE);

		if (!response) {
			free(msg);
			return send_error(connection, 503);
		}

		MHD_add_response_header(response, "Content-Type", "text/html; charset=utf-8");
		ret = MHD_queue_response(connection, MHD_HTTP_OK, response);
		MHD_destroy_response(response);
		return ret;
	}

	// A login option 5 theme's picture, style sheet or font
	if (strncmp(url, "/theme/", 7) == 0) {
		return serve_theme_asset(connection, url + 7);
	}

	// Client wants a specific file eg /images/splash.jpg etc.:
	return serve_file(connection, client, url);
}

/**
 * @brief show_preauthpage - run preauth script and serve output.
 */
static int show_preauthpage(struct MHD_Connection *connection, const char *query)
{
	s_config *config = config_get_config();

	char *msg;
	const char *user_agent = NULL;
	char *enc_user_agent;
	char *preauthpath;
	char *cmd;
	char *enc_query;

	int rc;
	int ret;
	struct MHD_Response *response;

	if ( strlen(query) < 1 ) {
		// query string is blank, too long or corrupt
		return send_error(connection, 511);
	} else {	
		preauthpath = safe_calloc(SMALL_BUF);
		safe_snprintf(preauthpath, SMALL_BUF, "/%s/", config->preauthdir);

		if (strcmp(preauthpath, config->fas_path) == 0) {
			free (preauthpath);

			MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);
			debug(LOG_DEBUG, "PreAuth: MHD User Agent ptr is [ %llu ]", &user_agent);

			if (user_agent == NULL) {
				return send_error(connection, 403);
			}

			enc_user_agent = safe_calloc(ENC_USER_AGENT);
			uh_urlencode(enc_user_agent, ENC_USER_AGENT, user_agent, strlen(user_agent));
			debug(LOG_DEBUG, "PreAuth: Encoded User Agent is [ %s ]", enc_user_agent);

			enc_query = safe_calloc(ENC_QUERYSTR);
			uh_urlencode(enc_query, ENC_QUERYSTR, query, strlen(query));
			debug(LOG_DEBUG, "PreAuth: Encoded query: %s", enc_query);

			msg = safe_calloc(HTMLMAXSIZE);

			if (!msg) {
				ret = send_error(connection, 503);
				free(msg);
				free(enc_user_agent);
				free(enc_query);
				return ret;
			}

			cmd = safe_calloc(QUERYMAXLEN);
			safe_snprintf(cmd, QUERYMAXLEN, "%s '%s' '%s' '%d' '%s'", config->preauth, enc_query, enc_user_agent, config->login_option_enabled, config->themespec_path);
			rc = execute_ret_url_encoded(msg, HTMLMAXSIZE - 1, cmd);
			free(cmd);

			if (rc != 0) {
				debug(LOG_WARNING, "Preauth script - failed to execute: %s, Query[%s]", config->preauth, query);
				free(msg);
				free(enc_user_agent);
				free(enc_query);

				return send_error(connection, 511);
			}

			// serve the script output (in msg)
			response = MHD_create_response_from_buffer(strlen(msg), (char *)msg, MHD_RESPMEM_MUST_FREE);

			if (!response) {
				free(msg);
				free(enc_user_agent);
				free(enc_query);

				return send_error(connection, 503);
			}

			MHD_add_response_header(response, "Content-Type", "text/html; charset=utf-8");
			ret = MHD_queue_response(connection, MHD_HTTP_OK, response);
			MHD_destroy_response(response);

			// MHD will free(msg) when it has finished with it ( ie MHD_RESPMEM_MUST_FREE). Do not free here or MHD will page fault.
			free(enc_user_agent);
			free(enc_query);
			return ret;
		} else {
			free (preauthpath);
			return send_error(connection, 404);
		}
	}
}

/**
 * @brief send_page - send a page built by portal.c
 *
 * html is freed. refresh_url, if not NULL, sends the browser on to that
 * URL after two seconds, with a Refresh header (no JavaScript).
 */
static int send_page(struct MHD_Connection *connection, char *html, unsigned int code, const char *refresh_url)
{
	struct MHD_Response *response;
	char refresh[512];
	int ret;

	if (html == NULL) {
		return send_error(connection, 503);
	}

	response = MHD_create_response_from_buffer(strlen(html), html, MHD_RESPMEM_MUST_FREE);

	if (!response) {
		free(html);
		return send_error(connection, 503);
	}

	MHD_add_response_header(response, "Content-Type", "text/html; charset=utf-8");
	MHD_add_response_header(response, "Cache-Control", "no-cache, no-store, must-revalidate");

	if (refresh_url != NULL) {
		snprintf(refresh, sizeof(refresh), "2; url=%s", refresh_url);
		MHD_add_response_header(response, "Refresh", refresh);
	}

	if (code == MHD_HTTP_NETWORK_AUTHENTICATION_REQUIRED) {
		MHD_add_response_header(response, MHD_HTTP_HEADER_CONNECTION, "close");
	}

	ret = MHD_queue_response(connection, code, response);
	MHD_destroy_response(response);
	return ret;
}

/**
 * @brief show_builtin_status - the built-in status page for an authenticated client
 */
/**
 * @brief The FAS enrolment waiting page, HTTP 503, with the pairing code
 *
 * Shown to clients that are not logged in while the router waits for its
 * FAS key, so staff on site can read the pairing code from a phone.
 */
static int show_pending(struct MHD_Connection *connection, t_client *client)
{
	char code[16];

	portal_remember_language(client, MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "lang"));
	enrol_code(code, sizeof(code));

	return send_page(connection, portal_pending_page(client, code), MHD_HTTP_SERVICE_UNAVAILABLE, NULL);
}

/**
 * @brief show_trusted_only - login_option_enabled 4: the access denied page
 *
 * The portal never authenticates a client in this mode. Trusted MAC addresses
 * do not come here: they bypass the portal. The attempt is logged once per
 * request that has no lang= argument, so a crafted lang= is not a second log
 * line. There is no language picker; the page is always English.
 */
static int show_trusted_only(struct MHD_Connection *connection, t_client *client)
{
	const char *lang;
	const char *user_agent = NULL;
	char loginfo[1024];

	lang = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "lang");

	if (lang == NULL) {
		MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);
		snprintf(loginfo, sizeof(loginfo), "trusted-only, status=denied, mac=%s, ip=%s, client_type=%s, ua=%s",
			client->mac,
			client->ip,
			client->client_type ? client->client_type : "cpd_can",
			user_agent ? user_agent : "");
		write_ndslog(NULL, loginfo, 0);
	}

	return send_page(connection, portal_denied_page(client), MHD_HTTP_OK, NULL);
}

static int show_builtin_status(struct MHD_Connection *connection, t_client *client)
{
	const char *welcome;
	const char *terms;

	welcome = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "welcome");

	if (welcome != NULL && strcmp(welcome, "yes") == 0) {
		return send_page(connection, portal_welcome_page(client), MHD_HTTP_OK, NULL);
	}

	terms = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "terms");

	if (terms != NULL && strcmp(terms, "yes") == 0) {
		return send_page(connection, portal_terms_page(client, NULL, NULL), MHD_HTTP_OK, NULL);
	}

	return send_page(connection, portal_status_page(client), MHD_HTTP_OK, NULL);
}

/**
 * @brief fas_matches_client - is fas the one the gateway made for this client?
 *
 * The fas value is base64 of "hid=<hid>, clientip=...". It must carry the
 * client's current hid, so an old or made up link does not log anyone in.
 */
static int fas_matches_client(const char *fas, t_client *client)
{
	unsigned char *decoded;
	char hid[128];
	size_t decoded_len = 0;
	size_t hid_len;
	int match = 0;

	hid[0] = '\0';
	LOCK_CLIENT_LIST();

	if (client->hid) {
		snprintf(hid, sizeof(hid), "%s", client->hid);
	}

	UNLOCK_CLIENT_LIST();
	hid_len = strlen(hid);

	if (hid_len == 0) {
		return 0;
	}

	decoded = safe_calloc(strlen(fas) + 1);

	if (codec_b64decode(fas, decoded, strlen(fas) + 1, &decoded_len) == 0
			&& decoded_len > 4 + hid_len
			&& strncmp((char *)decoded, "hid=", 4) == 0
			&& strncmp((char *)decoded + 4, hid, hid_len) == 0
			&& strncmp((char *)decoded + 4 + hid_len, QUERYSEPARATOR, strlen(QUERYSEPARATOR)) == 0) {
		match = 1;
	}

	free(decoded);
	return match;
}

/**
 * @brief remember_origin - keep the client's originurl from the fas value for the welcome page
 *
 * The fas value is base64 of "hid=..., ..., originurl=<url encoded>, ...".
 * A web address that is not a plain http(s) link, or that only points at
 * the gateway, is not kept.
 */
static void remember_origin(const char *fas, t_client *client)
{
	s_config *config = config_get_config();
	unsigned char *decoded;
	char *start;
	char *end;
	char encoded[PAGES_LINK_MAX * 3];
	char origin[PAGES_LINK_MAX * 3];
	char gateway[PAGES_LINK_MAX];
	size_t decoded_len = 0;
	size_t len;

	origin[0] = '\0';
	decoded = safe_calloc(strlen(fas) + 1);

	if (codec_b64decode(fas, decoded, strlen(fas) + 1, &decoded_len) == 0) {
		start = strstr((char *)decoded, QUERYSEPARATOR "originurl=");

		if (start != NULL) {
			start += strlen(QUERYSEPARATOR "originurl=");
			end = strstr(start, QUERYSEPARATOR);

			if (end == NULL) {
				len = strlen(start);
			} else {
				len = (size_t)(end - start);
			}

			if (len < sizeof(encoded)) {
				memcpy(encoded, start, len);
				encoded[len] = '\0';

				if (codec_url_decode(encoded, origin, sizeof(origin)) != 0) {
					origin[0] = '\0';
				}
			}
		}
	}

	free(decoded);

	if (!pages_link_ok(origin)) {
		origin[0] = '\0';
	}

	// The gateway itself is not somewhere to continue to
	snprintf(gateway, sizeof(gateway), "http://%s", portal_gw_host());

	if (strcmp(origin, gateway) == 0) {
		origin[0] = '\0';
	}

	snprintf(gateway, sizeof(gateway), "http://%s", config->gw_fqdn);

	if (strcmp(origin, gateway) == 0) {
		origin[0] = '\0';
	}

	LOCK_CLIENT_LIST();
	snprintf(client->origin_url, sizeof(client->origin_url), "%s", origin);
	UNLOCK_CLIENT_LIST();
}

/* The login fields and the terms tick from the query. A value that cannot be shown again is left out. */
static void login_form_from_query(struct MHD_Connection *connection, struct portal_login_form *form)
{
	const struct loginfields *fields = login_fields_in_use();
	const char *value;
	const char *terms;
	const char *agreed;
	int i;

	memset(form, 0, sizeof(*form));

	for (i = 0; i < fields->count; i++) {
		value = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, fields->field[i].name);

		if (loginfields_value_keep(&fields->field[i], value)) {
			form->value[i] = value;
		}
	}

	terms = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "terms");
	agreed = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "agreed");

	if ((terms != NULL && strcmp(terms, "yes") == 0)
			|| (agreed != NULL && strcmp(agreed, "yes") == 0)) {
		form->agreed = 1;
	}
}

/**
 * @brief builtin_auth - log in a client from a built-in page
 *
 * As "ndsctl auth" did for the v11 themespecs: the global session length,
 * rates and quotas, and BinAuth with the "ndsctl_auth" method, so existing
 * BinAuth scripts see the same thing. Returns 0 if the client is logged in.
 */
static int builtin_auth(t_client *client, const char *custom)
{
	s_config *config = config_get_config();
	time_t now = time(NULL);
	int seconds = 60 * config->sessiontimeout;
	int rc = -1;

	if (opennds_shutdown_requested()) {
		return -1;
	}

	// Trusted only: the portal never logs a client in
	if (config->builtin_login == LOGIN_OPTION_TRUSTED_ONLY) {
		return -1;
	}

	LOCK_CLIENT_LIST();

	if (client->dead == 0 && client->fw_connection_state == FW_MARK_PREAUTHENTICATED) {
		client->session_start = now;

		if (seconds > 0) {
			client->session_end = now + seconds;
		} else {
			client->session_end = 0;
		}

		client->session_end_explicit = 0;
		client->upload_rate = config->upload_rate;
		client->download_rate = config->download_rate;
		client->upload_quota = config->upload_quota;
		client->download_quota = config->download_quota;
		client->idle_timeout = 0;
		rc = auth_client_auth_nolock(client->id, "ndsctl_auth", custom);
	} else if (client->fw_connection_state == FW_MARK_AUTHENTICATED) {
		// Already logged in, eg the form was sent twice
		rc = 0;
	}

	UNLOCK_CLIENT_LIST();
	return rc;
}

/**
 * @brief builtin_login - the Continue or Sign in button was pressed
 */
static int builtin_login(struct MHD_Connection *connection, t_client *client, const char *fas)
{
	s_config *config = config_get_config();
	const struct loginfields *fields = login_fields_in_use();
	const char *values[LOGINFIELDS_MAX];
	const char *terms;
	const char *user_agent = NULL;
	const char *email_address = NULL;
	char custom_raw[LOGINFIELDS_CUSTOM_MAX + 1];
	char custom[SESSION_CUSTOM_SIZE];
	char fieldinfo[1024];
	char userinfo[1100];
	char loginfo[2048];
	char status_url[256];
	int legacy;
	int i;
	int rc;

	// Trusted only: a hand made continue=clicked request must not log anyone in
	if (config->builtin_login == LOGIN_OPTION_TRUSTED_ONLY) {
		return show_trusted_only(connection, client);
	}

	// A blacklisted device gets the blocked page, never a login
	if (email_mac_blacklisted(client->mac)) {
		debug(LOG_INFO, "Login from [%s] refused: the device is blacklisted", client->mac);
		return send_page(connection, portal_blacklisted_page(client), MHD_HTTP_OK, NULL);
	}

	custom[0] = '\0';

	if (portal_login_is_form()) {
		for (i = 0; i < fields->count; i++) {
			values[i] = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, fields->field[i].name);
		}

		terms = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "terms");

		// The browser checks these too, so this is only for a hand made request
		if (!loginfields_values_ok(fields, values) || terms == NULL || strcmp(terms, "yes") != 0) {
			struct portal_login_form form;

			debug(LOG_INFO, "Login from [%s] is missing a field, has one that is not valid, or is missing the terms", client->mac);
			login_form_from_query(connection, &form);
			form.invalid = 1;
			return send_page(connection, portal_login_page(client, fas, &form), MHD_HTTP_OK, NULL);
		}

		// The email block list (and with email_enable 1, the MAC blacklist and known bounces)
		for (i = 0; i < fields->count; i++) {
			int refused;
			int attempts_left = 0;

			if (fields->field[i].type != LOGINFIELD_EMAIL || values[i] == NULL || values[i][0] == '\0') {
				continue;
			}

			refused = email_login_check(client->mac, values[i], &attempts_left);

			if (refused != 0) {
				struct portal_login_form form;

				debug(LOG_INFO, "Login from [%s] refused: the email address cannot be used", client->mac);

				// The device is blacklisted: the blocked page has no login form
				if (refused == PAGES_LOGIN_BLACKLISTED) {
					return send_page(connection, portal_blacklisted_page(client), MHD_HTTP_OK, NULL);
				}

				login_form_from_query(connection, &form);
				form.invalid = refused;
				form.attempts_left = attempts_left;
				return send_page(connection, portal_login_page(client, fas, &form), MHD_HTTP_OK, NULL);
			}

			if (email_address == NULL) {
				email_address = values[i];
			}
		}

		// Login option 2 without login_fields writes the values as typed, as before
		legacy = 0;

		if (config->builtin_login == 2 && !config->login_fields_custom) {
			legacy = 1;
		}

		// BinAuth gets the fields in the custom string: name and email as with the v11 login themespec, and any others
		if (loginfields_custom(fields, values, legacy, custom_raw, sizeof(custom_raw)) != 0
				|| loginfields_log(fields, values, fieldinfo, sizeof(fieldinfo)) != 0) {
			debug(LOG_WARNING, "Login from [%s] refused: the login_fields values are too long for the custom string", client->mac);
			return send_page(connection, portal_error_page(client), MHD_HTTP_OK, NULL);
		}

		if (codec_b64encode((const unsigned char *)custom_raw, strlen(custom_raw), custom, sizeof(custom)) != 0) {
			custom[0] = '\0';
		}

		if (config->builtin_login == LOGIN_OPTION_THEME && portal_theme_active()) {
			snprintf(userinfo, sizeof(userinfo), "theme-login, %s", fieldinfo);
		} else {
			snprintf(userinfo, sizeof(userinfo), "user-email-login, %s", fieldinfo);
		}
	} else {
		snprintf(userinfo, sizeof(userinfo), "click-to-continue");
	}

	rc = builtin_auth(client, custom);

	MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);
	snprintf(loginfo, sizeof(loginfo), "%s, status=%s, mac=%s, ip=%s, client_type=%s, ua=%s",
		userinfo,
		rc == 0 ? "authenticated" : "failed",
		client->mac,
		client->ip,
		client->client_type ? client->client_type : "cpd_can",
		user_agent ? user_agent : "");
	write_ndslog(NULL, loginfo, 0);

	if (rc != 0) {
		debug(LOG_NOTICE, "Built-in login failed for [%s]", client->mac);
		return send_page(connection, portal_error_page(client), MHD_HTTP_OK, NULL);
	}

	// Please wait, then on to the welcome page
	remember_origin(fas, client);

	if (email_address != NULL) {
		char lang[32];
		char origin[512];

		LOCK_CLIENT_LIST();
		snprintf(lang, sizeof(lang), "%s", client->lang);
		snprintf(origin, sizeof(origin), "%s", client->origin_url);
		UNLOCK_CLIENT_LIST();

		if (lang[0] == '\0') {
			portal_remembered_language(client->mac, lang, sizeof(lang));
		}

		email_login_done(client->mac, client->ip, email_address, lang, fieldinfo,
			client->client_type ? client->client_type : "cpd_can", user_agent, origin);
	}

	portal_url(status_url, sizeof(status_url), NULL);
	strncat(status_url, "?welcome=yes", sizeof(status_url) - strlen(status_url) - 1);
	return send_page(connection, portal_wait_page(client), MHD_HTTP_OK, status_url);
}

/**
 * @brief show_builtin_preauth - the built-in click to continue and login pages
 *
 * Used for login_option_enabled 1, 2 and 5 (and 0 without a FAS), and 4 (access denied for every request). The query is:
 *  fas=...                     the welcome or login page
 *  fas=...&terms=yes           the terms of service (splash and status still use this link)
 *  fas=...&show_terms=yes      the terms of service from the login form (name and email are kept)
 *  fas=...&continue=clicked    log in (with username, email and terms=yes for the login page)
 *  fas=...&lang=xx             the same page in another language
 *  fas=...&before=done         login option 5: the page before login has been shown
 */
static int show_builtin_preauth(struct MHD_Connection *connection, t_client *client)
{
	s_config *config = config_get_config();
	struct portal_login_form form;
	const char *fas;
	const char *cont;
	const char *terms;
	const char *show_terms;
	const char *lang;
	const char *before;
	unsigned int state;

	LOCK_CLIENT_LIST();
	state = client->fw_connection_state;
	UNLOCK_CLIENT_LIST();

	if (state == FW_MARK_AUTHENTICATED || state == FW_MARK_TRUSTED) {
		return show_builtin_status(connection, client);
	}

	// Trusted only: every request, with any query, gets the access denied page
	if (config->builtin_login == LOGIN_OPTION_TRUSTED_ONLY) {
		return show_trusted_only(connection, client);
	}

	// A blacklisted device gets the blocked page for any request, with or without a valid fas value
	if (email_mac_blacklisted(client->mac)) {
		debug(LOG_INFO, "Login page request from [%s]: the device is blacklisted", client->mac);
		return send_page(connection, portal_blacklisted_page(client), MHD_HTTP_OK, NULL);
	}

	fas = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "fas");

	if (fas == NULL || !fas_matches_client(fas, client)) {
		// An old or made up link: the 511 page starts the login again
		debug(LOG_INFO, "Login page request from [%s] has no valid fas value", client->mac);
		return send_error(connection, 511);
	}

	cont = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "continue");
	terms = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "terms");
	show_terms = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "show_terms");
	lang = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "lang");
	before = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "before");
	login_form_from_query(connection, &form);

	// Login option 5: the theme's page before login, once, before the first login page
	if (cont == NULL && terms == NULL && show_terms == NULL
			&& (before == NULL || strcmp(before, "done") != 0)
			&& portal_before_login()) {
		return send_page(connection, portal_before_page(client, fas), MHD_HTTP_OK, NULL);
	}

	// Read Terms of Service from the login form also sends continue=clicked, so this comes first
	if (show_terms != NULL && strcmp(show_terms, "yes") == 0) {
		return send_page(connection, portal_terms_page(client, fas, &form), MHD_HTTP_OK, NULL);
	}

	// The language form only shows the page again
	if (lang == NULL && cont != NULL && strcmp(cont, "clicked") == 0) {
		return builtin_login(connection, client, fas);
	}

	if (terms != NULL && strcmp(terms, "yes") == 0) {
		return send_page(connection, portal_terms_page(client, fas, &form), MHD_HTTP_OK, NULL);
	}

	return send_page(connection, portal_login_page(client, fas, &form), MHD_HTTP_OK, NULL);
}

/**
 * @brief show_dhcp_denied - login_option_enabled 6: the access denied page
 *
 * Shown to a client with no DHCP lease, or whose login was refused. client is
 * NULL when the client could not be added to the client list. The attempt is
 * logged once per request that has no lang= argument, as in trusted only mode.
 */
static int show_dhcp_denied(struct MHD_Connection *connection, t_client *client, const char *mac, const char *ip)
{
	const char *lang;
	const char *user_agent = NULL;
	const char *client_type = "cpd_can";
	char loginfo[1024];

	lang = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "lang");

	if (lang == NULL) {
		if (client != NULL && client->client_type != NULL) {
			client_type = client->client_type;
		}

		MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);
		snprintf(loginfo, sizeof(loginfo), "dhcp-auto-login, status=denied, mac=%s, ip=%s, client_type=%s, ua=%s",
			mac,
			ip,
			client_type,
			user_agent ? user_agent : "");
		write_ndslog(NULL, loginfo, 0);
	}

	return send_page(connection, portal_denied_page(client), MHD_HTTP_OK, NULL);
}

/**
 * @brief dhcp_auto_login - login_option_enabled 6: log in a DHCP client with no input
 *
 * Called for every request of a client that is not logged in. A client whose
 * MAC, and for IPv4 its IP, is in the DHCP leases is logged in as the built-in
 * click to continue does, so session timeout, rates, quotas, BinAuth and
 * reauth_interval apply. It is then sent back to the page it asked for, or to
 * the status page when it asked the gateway itself. Any other client, and a
 * client whose login is refused, gets the access denied page.
 */
static int dhcp_auto_login(struct MHD_Connection *connection, const char *url, t_client *client)
{
	const char *host = NULL;
	const char *accept = NULL;
	const char *user_agent = NULL;
	char mac[18];
	char ip[INET6_ADDRSTRLEN + 1];
	char origin[QUERYMAXLEN];
	char loginfo[1024];
	char *query = NULL;
	char *originurl_raw;
	char *captive_json;
	int rc;

	LOCK_CLIENT_LIST();
	snprintf(mac, sizeof(mac), "%s", client->mac);
	snprintf(ip, sizeof(ip), "%s", client->ip);
	UNLOCK_CLIENT_LIST();

	// A blacklisted device gets the blocked page
	if (email_mac_blacklisted(mac)) {
		debug(LOG_INFO, "DHCP auto login from [%s] refused: the device is blacklisted", mac);
		return send_page(connection, portal_blacklisted_page(client), MHD_HTTP_OK, NULL);
	}

	if (!dhcp_lease_client(ip, mac)) {
		debug(LOG_INFO, "DHCP auto login from [%s] [%s] refused: no DHCP lease for this MAC and IP", mac, ip);
		return show_dhcp_denied(connection, client, mac, ip);
	}

	rc = builtin_auth(client, "");

	if (rc != 0) {
		debug(LOG_NOTICE, "DHCP auto login failed for [%s]", mac);
		return show_dhcp_denied(connection, client, mac, ip);
	}

	MHD_get_connection_values(connection, MHD_HEADER_KIND, get_user_agent_callback, &user_agent);
	snprintf(loginfo, sizeof(loginfo), "dhcp-auto-login, status=authenticated, mac=%s, ip=%s, client_type=%s, ua=%s",
		mac,
		ip,
		client->client_type ? client->client_type : "cpd_can",
		user_agent ? user_agent : "");
	write_ndslog(NULL, loginfo, 0);

	// RFC 8908: the client is logged in now, as authenticated() answers
	MHD_get_connection_values(connection, MHD_HEADER_KIND, get_accept_callback, &accept);

	if (accept != NULL && strcmp(accept, "application/captive+json") == 0) {
		originurl_raw = safe_calloc(SMALL_BUF);
		captive_json = safe_calloc(SMALL_BUF);
		safe_snprintf(originurl_raw, SMALL_BUF, "http://%s", portal_gw_url_host());
		safe_snprintf(captive_json, SMALL_BUF,
			"{ \"captive\": false, \"user-portal-url\": \"%s\", \"venue-info-url\": \"%s\", \"can-extend-session\": false }",
			originurl_raw,
			originurl_raw);
		rc = send_json(connection, captive_json);
		free(originurl_raw);
		free(captive_json);
		return rc;
	}

	MHD_get_connection_values(connection, MHD_HEADER_KIND, get_host_value_callback, &host);

	// A request for another site, such as a captive portal check: send the client back to it
	if (host != NULL && is_foreign_hosts(connection, host)) {
		query = safe_calloc(QUERYMAXLEN);
		get_query(connection, &query, "&");

		if (query != NULL) {
			if (safe_snprintf(origin, sizeof(origin), "http://%s%s%s", host, url, query) > 0
					&& pages_link_ok(origin)) {
				free(query);
				return send_redirect_temp(connection, client, origin);
			}

			free(query);
		}
	}

	// A request to the gateway itself (/ or /login): the status page
	return show_builtin_status(connection, client);
}

/**
 * @brief send_json - send the rfc8908 json response.
 */
static int send_json(struct MHD_Connection *connection, const char *json)
{
	char *msg;
	size_t len;
	int ret;
	struct MHD_Response *response;

	if (json == NULL) {
		return send_error(connection, 503);
	}

	/* The preauth document is built in QUERYMAXLEN and does not fit in SMALL_BUF * 2. */
	len = strlen(json);
	msg = safe_calloc(len + 1);

	if (safe_snprintf(msg, len + 1, "%s", json) < 0) {
		free(msg);
		return send_error(connection, 503);
	}

	debug(LOG_DEBUG, "json string [%s]", json);

	response = MHD_create_response_from_buffer(len, (char *)msg, MHD_RESPMEM_MUST_FREE);

	if (!response) {
		free(msg);
		ret = send_error(connection, 503);
		return ret;
	}

	MHD_add_response_header(response, "Cache-Control", "private");
	MHD_add_response_header(response, "Content-Type", "application/captive+json");
	ret = MHD_queue_response(connection, MHD_HTTP_OK, response);
	MHD_destroy_response(response);

	// MHD will free(msg) when it has finished with it ( ie MHD_RESPMEM_MUST_FREE). Do not free here or MHD will page fault.
	return ret;

}

/**
 * @brief preauthenticated - called for all request of a client in this state.
 * @param connection
 * @param ip_addr
 * @param mac
 * @return
 */
static int preauthenticated(struct MHD_Connection *connection, const char *url, t_client *client)
{
	s_config *config = config_get_config();
	const char *host = portal_gw_address();
	const char *accept = NULL;
	const char *redirect_url;
	char *query;
	char *querystr;
	char *originurl;
	char *originurl_raw = NULL;
	char *captive_json = NULL;

	int ret;

	ret = MHD_get_connection_values(connection, MHD_HEADER_KIND, get_host_value_callback, &host);

	if (ret < 1) {
		debug(LOG_ERR, "preauthenticated: Error getting host");
		return MHD_NO;
	}

	// DHCP clients only: log in a client with a DHCP lease, or deny it
	if (config->builtin_login == LOGIN_OPTION_DHCP_AUTO) {
		if (enrol_waiting()) {
			return show_pending(connection, client);
		}

		return dhcp_auto_login(connection, url, client);
	}

	debug(LOG_DEBUG, "preauthenticated: host [%s] url [%s]", host, url);

	if (host == NULL) {
		debug(LOG_ERR, "preauthenticated: Error getting host");
		host = portal_gw_address();
	}

	// check if this is an RFC8910 login request
	if (strcmp(url, "/login") == 0) {
		debug(LOG_INFO, "preauthenticated: RFC8910 login request received from client at [%s] [%s]", client->ip, client->mac);
		free(client->client_type);
		client->client_type = safe_strdup("cpi_url");
		return redirect_to_splashpage(connection, client, host, "/login");
	}

	// Is it an RFC8908 type request? - check Accept: header
	ret = MHD_get_connection_values(connection, MHD_HEADER_KIND, get_accept_callback, &accept);

	if (ret < 1) {
		debug(LOG_ERR, "preauthenticated: Error getting Accept header");
		return MHD_NO;
	}

	if (accept && strcmp(accept, "application/captive+json") == 0 && enrol_waiting()) {
		// FAS enrolment: no portal to send the client to yet
		return send_json(connection, "{ \"captive\": true }");
	}

	if (accept && strcmp(accept, "application/captive+json") == 0) {
		debug(LOG_DEBUG, "preauthenticated: Accept header [%s]", accept);
		debug(LOG_NOTICE, "preauthenticated: RFC 8908 captive+json request received from client at [%s] [%s]", client->ip, client->mac);

		free(client->client_type);
		client->client_type = safe_strdup("cpi_api");

		originurl_raw = safe_calloc(REDIRECT_URL);

		safe_snprintf(originurl_raw, REDIRECT_URL, "http://%s", portal_gw_url_host());

		originurl = safe_calloc(REDIRECT_URL_ENC_BUF);
		uh_urlencode(originurl, REDIRECT_URL_ENC_BUF, originurl_raw, strlen(originurl_raw));
		debug(LOG_DEBUG, "originurl: %s", originurl);

		querystr = safe_calloc(ENC_QUERYSTR);

		if (!querystr) {
			ret = send_error(connection, 503);
			free(originurl);
			free(originurl_raw);
			free(querystr);
			return ret;
		}

		querystr=construct_querystring(connection, client, originurl, querystr);
		debug(LOG_DEBUG, "Constructed query string [%s]", querystr);
		debug(LOG_DEBUG, "FAS url [%s]", config->fas_url);

		captive_json = safe_calloc(QUERYMAXLEN);

		if (!captive_json) {
			ret = send_error(connection, 503);
			free(originurl);
			free(originurl_raw);
			free(querystr);
			free(captive_json);
			return ret;
		}

		if (safe_snprintf(captive_json, QUERYMAXLEN, "{ \"captive\": true, \"user-portal-url\": \"%s%s\" }", config->fas_url, querystr) < 0) {
			debug(LOG_ERR, "Captive portal json does not fit");
			free(originurl);
			free(originurl_raw);
			free(querystr);
			free(captive_json);
			return send_error(connection, 503);
		}

		debug(LOG_DEBUG, "captive_json [%s]", captive_json);
		ret = send_json(connection, captive_json);

		free(originurl);
		free(originurl_raw);
		free(querystr);
		free(captive_json);
		return ret;
	}

	// Did user just access gatewayaddress:gatewayport directly or by redirect: send it on to the splash page with a fas value,
	// the same as a captured request for another site
	if (strcmp(url, "/") == 0) {
		if (is_foreign_hosts(connection, host) == 0) {
			if (enrol_waiting()) {
				return show_pending(connection, client);
			}

			return redirect_to_splashpage(connection, client, host, url);
		}
	}

	// FAS enrolment: until the FAS has given the key, the portal pages and logins wait
	if (enrol_waiting() && (check_authdir_match(url, config->preauthdir) || check_authdir_match(url, config->authdir))) {
		return show_pending(connection, client);
	}

	// Check for preauthdir
	if (check_authdir_match(url, config->preauthdir)) {

		debug(LOG_DEBUG, "preauthdir url detected: %s", url);

		if (config->builtin_login > 0) {
			return show_builtin_preauth(connection, client);
		}

		query = safe_calloc(QUERYMAXLEN);

		if (!query) {
			ret = send_error(connection, 503);
			free(query);
			return ret;
		}

		get_query(connection, &query, QUERYSEPARATOR);
		debug(LOG_DEBUG, "preauthenticated: show_preauthpage [%s]", query);
		ret = show_preauthpage(connection, query);
		free(query);
		return ret;
	}

	// Check for denydir: a client that is not logged in (after a logout, or an old logout link) is sent to the gateway root,
	// which sends it on through the normal splash flow with a fas value
	if (check_authdir_match(url, config->denydir)) {
		char *gateway_url = NULL;

		debug(LOG_DEBUG, "denydir url detected: %s", url);

		if (safe_asprintf(&gateway_url, "http://%s/", portal_gw_address()) < 0) {
			return send_error(connection, 503);
		}

		ret = send_redirect_temp(connection, client, gateway_url);
		free(gateway_url);
		return ret;
	}

	debug(LOG_DEBUG, "preauthenticated: Requested Host is [ %s ], url is [%s]", host, url);

	// check if this is a redirect query with a foreign host as target
	if (is_foreign_hosts(connection, host)) {
		debug(LOG_DEBUG, "preauthenticated: foreign host [%s] detected", host);
		return redirect_to_splashpage(connection, client, host, url);
	}

	// request is directed to us, check if client wants to be authenticated
	if (check_authdir_match(url, config->authdir)) {
		debug(LOG_DEBUG, "authdir url detected: %s", url);

		// Trusted only: a token, valid or not, never logs a client in
		if (config->builtin_login == LOGIN_OPTION_TRUSTED_ONLY) {
			return show_trusted_only(connection, client);
		}

		redirect_url = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "redir");

		if (redirect_url == NULL) {
			return send_error(connection, 403);
		}

		if (!try_to_authenticate(connection, client, host, url)) {
			// user used an invalid token, redirect to splashpage but hold query "redir" intact
			originurl = safe_calloc(REDIRECT_URL_ENC_BUF);
			uh_urlencode(originurl, REDIRECT_URL_ENC_BUF, redirect_url, strlen(redirect_url));

			querystr = safe_calloc(ENC_QUERYSTR);

			if (!querystr) {
				ret = send_error(connection, 503);
				free(originurl);
				free(querystr);
				return ret;
			}

			querystr = construct_querystring(connection, client, originurl, querystr);

			ret = encode_and_redirect_to_splashpage(connection, client, originurl, querystr);
			free(originurl);
			free(querystr);
			return ret;
		}

		ret = authenticate_client(connection, redirect_url, client);
		return ret;
	}

	// A login option 5 theme's picture, style sheet or font
	if (strncmp(url, "/theme/", 7) == 0) {
		return serve_theme_asset(connection, url + 7);
	}

	// no special handling left - try to serve static content to the user
	return serve_file(connection, client, url);
}

/**
 * @brief encode originurl and redirect the client to the splash page
 * @param connection
 * @param client
 * @param originurl
 * @return
 */
static int encode_and_redirect_to_splashpage(struct MHD_Connection *connection, t_client *client, const char *originurl, const char *querystr)
{
	char *splashpageurl = NULL;
	s_config *config;
	int ret;

	config = config_get_config();
	splashpageurl = safe_calloc(QUERYMAXLEN);

	if (config->fas_port) {
		// Generate secure query string or authaction url
		// Note: config->fas_path contains a leading / as it is the path from the FAS web root.
		// Levels 1 to 3 (level 0 has been removed)
		safe_snprintf(splashpageurl, QUERYMAXLEN, "%s%s",
			portal_fas_url(), querystr);
	}

	debug(LOG_DEBUG, "splashpageurl: %s", splashpageurl);

	ret = send_redirect_temp(connection, client, splashpageurl);
	free(splashpageurl);
	return ret;
}

/**
 * @brief redirect_to_splashpage
 * @param connection
 * @param client
 * @param host
 * @param url
 * @return
 */
static int redirect_to_splashpage(struct MHD_Connection *connection, t_client *client, const char *host, const char *url)
{
	char *originurl_raw = NULL;
	char *originurl = NULL;
	char *query = NULL;
	int ret = 0;
	const char *separator = "&";
	const char *terms;
	char *querystr = NULL;
	size_t used;

	// FAS enrolment: instead of the FAS, the waiting page with the pairing code
	if (enrol_waiting()) {
		return show_pending(connection, client);
	}

	query = safe_calloc(QUERYMAXLEN);

	if (!query) {
		return send_error(connection, 503);
	}

	querystr = safe_calloc(ENC_QUERYSTR);

	if (!querystr) {
		free(query);
		return send_error(connection, 503);
	}

	originurl = safe_calloc(CUSTOM_ENC);

	if (!originurl) {
		free(query);
		free(querystr);
		return send_error(connection, 503);
	}

	get_query(connection, &query, separator);

	if (!query) {
		debug(LOG_DEBUG, "Unable to get query string - error 503");
		free(querystr);
		free(originurl);
		return send_error(connection, 503);
	}

	debug(LOG_DEBUG, "Query string is [ %s ]", query);

	// asprintf allocates its own buffer. A calloc here would be leaked,
	// and a failed vasprintf leaves the pointer undefined.
	if (safe_asprintf(&originurl_raw, "http://%s%s%s", host, url, query) < 0) {
		debug(LOG_ERR, "Failed to build origin url");
		free(query);
		free(querystr);
		free(originurl);
		return send_error(connection, 503);
	}

	uh_urlencode(originurl, CUSTOM_ENC, originurl_raw, strlen(originurl_raw));

	if (strcmp(url, "/login") == 0) {
		free(client->cpi_query);
		client->cpi_query = safe_strdup(originurl);
		debug(LOG_DEBUG, "RFC8910 request: %s", client->cpi_query);
	}

	debug(LOG_DEBUG, "originurl_raw: %s", originurl_raw);
	debug(LOG_DEBUG, "originurl: %s", originurl);

	querystr = construct_querystring(connection, client, originurl, querystr);

	// The Read Terms of Service button of the 511 page goes to /login?terms=yes: carry terms=yes on to the preauth page, which shows the terms
	if (strcmp(url, "/login") == 0) {
		terms = MHD_lookup_connection_value(connection, MHD_GET_ARGUMENT_KIND, "terms");

		if (terms != NULL && strcmp(terms, "yes") == 0 && querystr[0] == '?') {
			used = strlen(querystr);

			if (used + strlen("&terms=yes") < (size_t)ENC_QUERYSTR) {
				snprintf(querystr + used, (size_t)ENC_QUERYSTR - used, "&terms=yes");
			}
		}
	}

	ret = encode_and_redirect_to_splashpage(connection, client, originurl, querystr);
	free(originurl_raw);
	free(originurl);
	free(query);
	free(querystr);
	return ret;
}

/**
 * @brief construct_querystring
 * @return the querystring
 */
static char *construct_querystring(struct MHD_Connection *connection, t_client *client, char *originurl, char *querystr ) {

	char cid[87] = {0};
	char faskey[FASKEY_MAX_LEN + 1];
	char *clienttype;
	char *clientif;
	char *query_str;
	char *query_str_b64;
	char *msg;
	char *gw_url_raw;
	char *gw_url;
	const char *cpi_query;
	const char *custom_params;
	const char *custom_vars;
	const char *custom_images;
	const char *custom_files;

	s_config *config = config_get_config();

	// These stay NULL until set. Passing NULL to %s is undefined.
	cpi_query = client->cpi_query ? client->cpi_query : "";
	custom_params = config->custom_params ? config->custom_params : "";
	custom_vars = config->custom_vars ? config->custom_vars : "";
	custom_images = config->custom_images ? config->custom_images : "";
	custom_files = config->custom_files ? config->custom_files : "";

	gw_url_raw = safe_calloc(REDIRECT_URL);

	safe_snprintf(gw_url_raw, REDIRECT_URL, "http://%s", portal_gw_url_host());

	gw_url = safe_calloc(REDIRECT_URL_ENC_BUF);
	uh_urlencode(gw_url, REDIRECT_URL_ENC_BUF, gw_url_raw, strlen(gw_url_raw));
	debug(LOG_DEBUG, "gw_url: %s", gw_url);
	free (gw_url_raw);

	if (!client->client_type || strlen(client->client_type) == 0) {
		clienttype = safe_strdup("cpd_can");
	} else {
		clienttype = safe_strdup(client->client_type);
	}

	// Level 1: hid (the built-in login and a FAS on this router). Levels 2 and 3: the encrypted query.
	// Levels 0 and 4 have been removed (main.c fas_level_set()).
	if (config->fas_secure_enabled == 1) {

			if (config->fas_hid) {
				debug(LOG_DEBUG, "hid=%s", client->hid);

				clientif = safe_calloc(STATUS_BUF);

				get_client_interface(clientif, STATUS_BUF, client->mac);
				debug(LOG_DEBUG, "FAS path [%s], clientif: [%s] url_encoded_gw_name: [%s]", config->fas_path, clientif, config->url_encoded_gw_name);

				query_str = safe_calloc(QUERYMAXLEN);

				snprintf(query_str, QUERYMAXLEN,
					"hid=%s%sclientip=%s%sclientmac=%s%sclient_type=%s%scpi_query=%s%sgatewayname=%s%sgatewayurl=%s%sversion=%s%sgatewayaddress=%s%sgatewaymac=%s%soriginurl=%s%sclientif=%s%sthemespec=%s%s%s%s%s%s",
					client->hid, QUERYSEPARATOR,
					client->ip, QUERYSEPARATOR,
					client->mac, QUERYSEPARATOR,
					clienttype, QUERYSEPARATOR,
					cpi_query, QUERYSEPARATOR,
					config->url_encoded_gw_name, QUERYSEPARATOR,
					gw_url, QUERYSEPARATOR,
					VERSION, QUERYSEPARATOR,
					portal_gw_ip_address(), QUERYSEPARATOR,
					config->gw_mac, QUERYSEPARATOR,
					originurl, QUERYSEPARATOR,
					clientif, QUERYSEPARATOR,
					config->themespec_path, QUERYSEPARATOR,
					custom_params,
					custom_vars,
					custom_images,
					custom_files
				);

				query_str_b64 = safe_calloc(ENC_QUERYSTR);

				b64_encode(query_str_b64, ENC_QUERYSTR, query_str, strlen(query_str));

				/* '+' in the blob would be a space in the query, so percent-encode it. */
				{
					size_t raw_len = strlen(query_str_b64);
					char *fas_enc = safe_calloc(raw_len * 3 + 1);
					int enc_len = uh_urlencode(fas_enc, (int)(raw_len * 3 + 1), query_str_b64, (int)raw_len);

					if (enc_len < 0 || safe_snprintf(querystr, ENC_QUERYSTR, "?fas=%s", fas_enc) < 0) {
						debug(LOG_ERR, "FAS query does not fit");
						querystr[0] = '\0';
					}

					free(fas_enc);
				}

				strncpy(cid, query_str_b64+5, 86);

				/* Standard base64 includes '/'. The cid is one file name. */
				for (char *slash = cid; *slash != '\0'; slash++) {
					if (*slash == '/') {
						*slash = '_';
					}
				}

				// Write the new cidfile for themespecs and BinAuth
				if (client->cid && client->cid[0] != '\0') {
					debug(LOG_DEBUG, "removing previous cid file [%s]", client->cid);
					cid_remove(client->cid);
				}

				free(client->cid);
				client->cid = safe_strdup(cid);
				debug(LOG_DEBUG, "writing cid file [%s]", cid);

				cid_remove(cid);
				cid_set(cid, "hid", client->hid);
				cid_set(cid, "clientip", client->ip);
				cid_set(cid, "clientmac", client->mac);
				cid_set(cid, "cpi_query", cpi_query);
				cid_set(cid, "client_type", clienttype);
				cid_set(cid, "gatewayname", config->http_encoded_gw_name);
				cid_set(cid, "gatewayurl", gw_url);
				cid_set(cid, "version", VERSION);
				cid_set(cid, "gatewayaddress", portal_gw_ip_address());
				cid_set(cid, "gatewaymac", config->gw_mac);
				cid_set(cid, "originurl", originurl);
				cid_set(cid, "clientif", clientif);

				if (config->themespec_path) {
					cid_set(cid, "themespec", config->themespec_path);
				}

				if (custom_params[0] != '\0') {
					cid_parse(cid, custom_params);
				}

				if (custom_vars[0] != '\0') {
					cid_parse(cid, custom_vars);
				}

				if (custom_images[0] != '\0') {
					cid_parse(cid, custom_images);
				}

				if (custom_files[0] != '\0') {
					cid_parse(cid, custom_files);
				}

				free(query_str);
				free(query_str_b64);
				free(clientif);

			} else {
				snprintf(querystr, QUERYMAXLEN,
					"?clientip=%s&gatewayname=%s&redir=%s",
					client->ip,
					config->url_encoded_gw_name,
					originurl
				);
			}

	} else if (config->fas_secure_enabled == 2 || config->fas_secure_enabled == 3) {

		debug(LOG_DEBUG, "hid=%s", client->hid);

		clientif = safe_calloc(STATUS_BUF);
		get_client_interface(clientif, STATUS_BUF, client->mac);
		debug(LOG_DEBUG, "clientif: [%s], gatewayaddress: [%s], gatewayurl: [%s]", clientif, portal_gw_ip_address(), gw_url);
		snprintf(querystr, QUERYMAXLEN,
			"hid=%s%sclientip=%s%sclientmac=%s%sclient_type=%s%scpi_query=%s%sgatewayname=%s%sgatewayurl=%s%sversion=%s%sgatewayaddress=%s%sgatewaymac=%s%sauthdir=%s%soriginurl=%s%sclientif=%s%sthemespec=%s%s%s%s%s%s",
			client->hid, QUERYSEPARATOR,
			client->ip, QUERYSEPARATOR,
			client->mac, QUERYSEPARATOR,
			clienttype, QUERYSEPARATOR,
			cpi_query, QUERYSEPARATOR,
			config->url_encoded_gw_name, QUERYSEPARATOR,
			gw_url, QUERYSEPARATOR,
			VERSION, QUERYSEPARATOR,
			portal_gw_ip_address(), QUERYSEPARATOR,
			config->gw_mac, QUERYSEPARATOR,
			config->authdir, QUERYSEPARATOR,
			originurl, QUERYSEPARATOR,
			clientif, QUERYSEPARATOR,
			config->themespec_path, QUERYSEPARATOR,
			custom_params,
			custom_vars,
			custom_images,
			custom_files
		);

		/* Encrypted as the v11 php-cli call did it, so the PHP FAS examples can read it */
		msg = safe_calloc(QUERYMAXLEN);

		config_fas_key(faskey, sizeof(faskey));

		if (fasapi_encrypt_query(faskey, querystr, NULL, msg, QUERYMAXLEN) == 0) {
			snprintf(querystr, QUERYMAXLEN, "%s", msg);
		} else {
			debug(LOG_ERR, "Error encrypting query string - too long");
			querystr[0] = '\0';
		}

		crypto_wipe(msg, QUERYMAXLEN);
		crypto_wipe(faskey, sizeof(faskey));
		free(msg);
		free(clientif);

	} else {
		snprintf(querystr, QUERYMAXLEN, "?clientip=%s&gatewayname=%s", client->ip, config->url_encoded_gw_name);
	}

	// The gateway hash in clear at levels 1 to 3, so a FAS can find the router's key before it decrypts anything
	if (config->fas_secure_enabled >= 1 && config->fas_gatewayhash != NULL && querystr[0] == '?') {
		size_t used = strlen(querystr);

		// querystr is ENC_QUERYSTR bytes, as every caller allocates it
		if (used + strlen("&gatewayhash=") + strlen(config->fas_gatewayhash) < (size_t)ENC_QUERYSTR) {
			snprintf(querystr + used, (size_t)ENC_QUERYSTR - used, "&gatewayhash=%s", config->fas_gatewayhash);
		}
	}

	debug(LOG_DEBUG, "Constructed Query String [%s]", querystr);
	free(clienttype);
	free(gw_url);
	return querystr;
}

/**
 *	Add client making a request to client list.
 *	Return pointer to the client list entry for this client.
 *
 *	N.B.: This does not authenticate the client; it only makes
 *	their information available on the client list.
 */
static t_client *
add_client(const char *mac, const char *ip)
{
	/* Pins the node. The dhcp check runs before the list lock is taken. */
	return client_list_add_client_pinned(mac, ip);
}

/* Escape a URL for a single-quoted HTML attribute. Reject controls so the
 * Location header cannot be split. */
static char *
html_attr_escape(const char *src)
{
	const unsigned char *in;
	size_t len = 0;
	char *dst;
	char *out;

	if (src == NULL) {
		return NULL;
	}

	for (in = (const unsigned char *)src; *in != '\0'; in++) {
		if (*in < 0x20 || *in == 0x7f) {
			return NULL;
		}

		if (*in == '&') {
			len += 5;
		} else if (*in == '"') {
			len += 6;
		} else if (*in == '\'') {
			len += 5;
		} else if (*in == '<' || *in == '>') {
			len += 4;
		} else {
			len += 1;
		}
	}

	dst = safe_calloc(len + 1);
	out = dst;

	for (in = (const unsigned char *)src; *in != '\0'; in++) {
		const char *ent = NULL;

		if (*in == '&') {
			ent = "&amp;";
		} else if (*in == '"') {
			ent = "&quot;";
		} else if (*in == '\'') {
			ent = "&#39;";
		} else if (*in == '<') {
			ent = "&lt;";
		} else if (*in == '>') {
			ent = "&gt;";
		}

		if (ent != NULL) {
			size_t n = strlen(ent);

			memcpy(out, ent, n);
			out += n;
		} else {
			*out++ = (char)*in;
		}
	}

	*out = '\0';
	return dst;
}

int send_redirect_temp(struct MHD_Connection *connection, t_client *client, const char *url)
{
	// Warning - *client will be undefined if not authenticated
	struct MHD_Response *response;
	int ret;
	int needed;
	char *redirect;
	char *escaped;
	const char *fmt = "<html><head></head><body><a href='%s'>Click here to continue to<br>%s</a></body></html>";

	escaped = html_attr_escape(url);

	if (escaped == NULL) {
		return send_error(connection, 400);
	}

	/* The destination is written twice. A splash query is longer than SMALL_BUF. */
	needed = snprintf(NULL, 0, fmt, escaped, escaped);

	if (needed < 1) {
		free(escaped);
		return send_error(connection, 503);
	}

	redirect = safe_calloc((size_t)needed + 1);

	if (safe_snprintf(redirect, (size_t)needed + 1, fmt, escaped, escaped) < 0) {
		free(escaped);
		free(redirect);
		return send_error(connection, 503);
	}

	free(escaped);

	debug(LOG_DEBUG, "send_redirect_temp: MHD_create_response_from_buffer. url [%s]", url);
	debug(LOG_DEBUG, "send_redirect_temp: Redirect to [%s]", redirect);

	response = MHD_create_response_from_buffer(strlen(redirect), redirect, MHD_RESPMEM_MUST_FREE);

	if (!response) {
		debug(LOG_DEBUG, "send_redirect_temp: Failed to create response....");
		free(redirect);
		return send_error(connection, 503);
	} else {
		debug(LOG_DEBUG, "send_redirect_temp: Response created");
	}

	ret = MHD_add_response_header(response, "Location", url);

	if (ret == MHD_NO) {
		debug(LOG_ERR, "send_redirect_temp: Error adding Location header to redirection page");
	} else {
		debug(LOG_DEBUG, "send_redirect_temp: Location header added to redirection page");
	}

	ret = MHD_add_response_header(response, "Connection", "close");

	if (ret == MHD_NO) {
		debug(LOG_ERR, "send_redirect_temp: Error adding Connection header to redirection page");
	} else {
		debug(LOG_DEBUG, "send_redirect_temp: Connection header added to redirection page");
	}

	debug(LOG_DEBUG, "send_redirect_temp: Queueing response");

	ret = MHD_queue_response(connection, MHD_HTTP_TEMPORARY_REDIRECT, response);

	if (ret == MHD_NO) {
		debug(LOG_ERR, "send_redirect_temp: Error queueing response");
	} else {
		debug(LOG_DEBUG, "send_redirect_temp: Response is Queued");
	}

	MHD_destroy_response(response);

	return ret;
}

// save the query or empty string into **query.
// *query is QUERYMAXLEN bytes. The result is "?" plus the arguments joined by
// separator, or an empty string when there are none or they do not fit.
static int get_query(struct MHD_Connection *connection, char **query, const char *separator)
{
	int element_counter;
	char **elements;
	char *out;
	struct collect_query collect_query;
	int i;
	size_t separator_len;
	size_t used = 0;
	int too_long = 0;

	debug(LOG_DEBUG, " Getting query, separator is [%s].", separator);

	separator_len = strlen(separator);

	element_counter = MHD_get_connection_values(connection, MHD_GET_ARGUMENT_KIND, counter_iterator, NULL);
	if (element_counter < 0) {
		*query = safe_strdup("");
		return MHD_NO;
	}
	elements = calloc(element_counter, sizeof(char *));
	if (elements == NULL) {
		return MHD_NO;
	}
	collect_query.i = 0;
	collect_query.elements = elements;

	// Collect the arguments of the query string from MHD
	MHD_get_connection_values(connection, MHD_GET_ARGUMENT_KIND, collect_query_string, &collect_query);

	// don't miss the zero terminator
	if (*query == NULL) {
		for (i = 0; i < element_counter; i++) {
			free(elements[i]);
		}
		free(elements);
		return 0;
	}

	out = *query;
	out[0] = '\0';

	for (i = 0; i < element_counter; i++) {
		size_t element_len;
		size_t need;
		size_t room;

		if (!elements[i]) {
			continue;
		}

		element_len = strlen(elements[i]);
		debug(LOG_DEBUG, " element [%d] is [%s]", i, elements[i]);

		// A single argument can be longer than QUERYMAXLEN. Reject that before
		// adding, or the size check wraps and the copy runs off the buffer.
		if (element_len >= QUERYMAXLEN || separator_len >= QUERYMAXLEN) {
			too_long = 1;
			break;
		}

		// First MHD slot is prefixed with '?'. Later slots take separator, which
		// is ", " (2 bytes) or "&" (1 byte). Reserve one byte for the NUL.
		need = (i == 0) ? (1 + element_len) : (separator_len + element_len);
		room = (QUERYMAXLEN - 1) - used;

		if (need > room) {
			too_long = 1;
			break;
		}

		if (i == 0) {
			out[used++] = '?';
		} else {
			memcpy(out + used, separator, separator_len);
			used += separator_len;
		}

		memcpy(out + used, elements[i], element_len);
		used += element_len;
		out[used] = '\0';

		debug(LOG_DEBUG, " cumulative element length is [%d]", (int)used);
	}

	if (too_long) {
		debug(LOG_WARNING, " Query string is too long, invalid or corrupt so is ignored.");
		out[0] = '\0';
	}

	for (i = 0; i < element_counter; i++) {
		free(elements[i]);
	}

	debug(LOG_DEBUG, " query is [%s]", out);
	free(elements);
	return 0;
}

static int send_error(struct MHD_Connection *connection, int error)
{
	struct MHD_Response *response = NULL;

	/* cannot automate since cannot translate automagically between error number and MHD's status codes
	 * -- and cannot rely on MHD_HTTP_ values to provide an upper bound for an array
	 */
	const char *page_200 = "<br>OK<br>";
	const char *page_202 = "<html><body><h1>Processing Request</h1></body></html>";
	const char *page_400 = "<html><head><title>Error 400</title></head><body><h1>Error 400 - Bad Request</h1></body></html>";
	const char *page_403 = "<html><head><title>Error 403</title></head><body><h1>Error 403 - Forbidden - Access Denied to this Client!</h1></body></html>";
	const char *page_404 = "<html><head><title>Error 404</title></head><body><h1>Error 404 - Not Found</h1></body></html>";
	const char *page_500 = "<html><head><title>Error 500</title></head><body><h1>Error 500 - Internal Server Error: Oh No!</h1></body></html>";
	const char *page_501 = "<html><head><title>Error 501</title></head><body><h1>Error 501 - Not Implemented</h1></body></html>";
	const char *page_503 = "<html><head><title>Error 503</title></head><body><h1>Error 503 - Service Unavailable. This may be a temporary condition."
		"</h1></body></html>";
	char *page_511;
	char *cmd;
	const char *mimetype = lookup_mimetype("foo.html");
	char ip[INET6_ADDRSTRLEN+1];

	int ret = MHD_NO;
	s_config *config = config_get_config();

	switch (error) {
	case 200:
		response = MHD_create_response_from_buffer(strlen(page_200), (char *)page_200, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_OK, response);
		break;

	case 202:
		response = MHD_create_response_from_buffer(strlen(page_202), (char *)page_202, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_ACCEPTED, response);
		break;

	case 400:
		response = MHD_create_response_from_buffer(strlen(page_400), (char *)page_400, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_BAD_REQUEST, response);
		break;

	case 403:
		response = MHD_create_response_from_buffer(strlen(page_403), (char *)page_403, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_FORBIDDEN, response);
		break;

	case 404:
		response = MHD_create_response_from_buffer(strlen(page_404), (char *)page_404, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_NOT_FOUND, response);
		break;

	case 500:
		response = MHD_create_response_from_buffer(strlen(page_500), (char *)page_500, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_INTERNAL_SERVER_ERROR, response);
		break;

	case 501:
		response = MHD_create_response_from_buffer(strlen(page_501), (char *)page_501, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_NOT_IMPLEMENTED, response);
		break;
	case 503:
		debug(LOG_INFO, "503: [%s] ", (char *)page_503);
		response = MHD_create_response_from_buffer(strlen(page_503), (char *)page_503, MHD_RESPMEM_MUST_COPY);
		MHD_add_response_header(response, "Content-Type", mimetype);
		ret = MHD_queue_response(connection, MHD_HTTP_SERVICE_UNAVAILABLE, response);
		break;
	case 511:
		get_client_ip(ip, connection);

		if (portal_builtin_status()) {
			char lang[sizeof(((t_client *)0)->lang)];
			t_client *found;

			lang[0] = '\0';
			LOCK_CLIENT_LIST();
			found = client_list_find_by_ip(ip);

			if (found) {
				snprintf(lang, sizeof(lang), "%s", found->lang);
			}

			UNLOCK_CLIENT_LIST();

			// No client record (logged out): the language this device chose before
			if (lang[0] == '\0') {
				char neigh_ip[NET_ADDR_SIZE];
				char neigh_mac[NET_MAC_SIZE];

				neigh_mac[0] = '\0';
				net_neigh_find(ip, neigh_ip, sizeof(neigh_ip), neigh_mac, sizeof(neigh_mac));

				if (neigh_mac[0] != '\0') {
					portal_remembered_language(neigh_mac, lang, sizeof(lang));
				}
			}
			debug(LOG_INFO, "Network Authentication Required - built-in page for [%s]", ip);
			return send_page(connection, portal_511_page(lang), MHD_HTTP_NETWORK_AUTHENTICATION_REQUIRED, NULL);
		}

		page_511 = safe_calloc(HTMLMAXSIZE);

		if (!page_511) {
			ret = send_error(connection, 503);
			free(page_511);
			break;
		}

		cmd = safe_calloc(SMALL_BUF);
		safe_snprintf(cmd, SMALL_BUF, "%s err511 '%s'", config->status_path, ip);

		if (execute_ret_url_encoded(page_511, HTMLMAXSIZE - 1, cmd) == 0) {
			debug(LOG_INFO, "Network Authentication Required - page_511 html generated for [%s]", ip);
		} else {
			debug(LOG_WARNING, "Script: %s - failed to execute", config->status_path);
			ret = send_error(connection, 503);
			free(cmd);
			free(page_511);
			return ret;
		}

		free(cmd);

		response = MHD_create_response_from_buffer(strlen(page_511), (char *)page_511, MHD_RESPMEM_MUST_FREE);

		if (response) {
			MHD_add_response_header(response, "Content-Type", mimetype);
			MHD_add_response_header(response, MHD_HTTP_HEADER_CONNECTION, "close");
			ret = MHD_queue_response(connection, MHD_HTTP_NETWORK_AUTHENTICATION_REQUIRED, response);

			if (ret == MHD_NO) {
				debug(LOG_ERR, "send_error 511: Error queueing response");
			} else {
				debug(LOG_DEBUG, "send_error 511: Response is Queued");
			}

			break;
		}

		debug(LOG_ERR, "send_error 511: Error queueing response");
		break;
	}

	if (response)
		MHD_destroy_response(response);
	return ret;
}

/**
 * @brief get_host_value_callback safe Host into cls which is a char**
 * @param cls - a char ** pointer to our target buffer. This buffer will be alloc in this function.
 * @param kind - see doc of	MHD_KeyValueIterator's
 * @param key
 * @param value
 * @return MHD_YES or MHD_NO. MHD_NO means we found our item and this callback will not called again.
 */
static enum MHD_Result get_host_value_callback(void *cls, enum MHD_ValueKind kind, const char *key, const char *value)
{
	const char **host = (const char **)cls;

	if (MHD_HEADER_KIND != kind) {
		*host = NULL;
		return MHD_NO;
	}

	if (!strcmp("Host", key)) {
		*host = value;
		return MHD_NO;
	}
	if (key && value) {

		if (!strcmp("Host", key)) {
			*host = value;
			return MHD_NO;
		}
	}

	return MHD_YES;
}

/**
 * @brief get_user_agent_callback save User-Agent into cls which is a char**
 * @param cls - a char ** pointer to our target buffer. This buffer will be alloc in this function.
 * @param kind - see doc of	MHD_KeyValueIterator's
 * @param key
 * @param value
 * @return MHD_YES or MHD_NO. MHD_NO means we found our item and this callback will not called again.
 */
static enum MHD_Result get_user_agent_callback(void *cls, enum MHD_ValueKind kind, const char *key, const char *value)
{
	const char **user_agent = (const char **)cls;

	if (MHD_HEADER_KIND != kind) {
		*user_agent = NULL;
		return MHD_NO;
	}

	if (key && value) {

		if (!strcmp("User-Agent", key)) {
			*user_agent = value;
			return MHD_NO;
		}
	}

	return MHD_YES;
}

/**
 * @brief get_accept_callback save Accept: into cls which is a char**
 * @param cls - a char ** pointer to our target buffer. This buffer will be alloc in this function.
 * @param kind - see doc of	MHD_KeyValueIterator's
 * @param key
 * @param value
 * @return MHD_YES or MHD_NO. MHD_NO means we found our item and this callback will not called again.
 */
static enum MHD_Result get_accept_callback(void *cls, enum MHD_ValueKind kind, const char *key, const char *value)
{
	const char **accept = (const char **)cls;

	if (MHD_HEADER_KIND != kind) {
		*accept = NULL;
		return MHD_NO;
	}

	if (key && value) {

		if (!strcmp("Accept", key)) {
			*accept = value;
			return MHD_NO;
		}
	}

	return MHD_YES;
}

/**
 * @brief return an extension like `csv` if file = '/bar/foobar.csv'.
 * @param filename
 * @return a pointer within file is returned. NULL can be returned as well as
 */
const char *get_extension(const char *filename)
{
	int pos = strlen(filename);
	while (pos > 0) {
		pos--;
		switch (filename[pos]) {
		case '/':
			return NULL;
		case '.':
			return (filename+pos+1);
		}
	}

	return NULL;
}

#define DEFAULT_MIME_TYPE "application/octet-stream"

const char *lookup_mimetype(const char *filename)
{
	int i;
	const char *extension;

	if (!filename) {
		return NULL;
	}

	extension = get_extension(filename);
	if (!extension)
		return DEFAULT_MIME_TYPE;

	for (i = 0; i< ARRAY_SIZE(uh_mime_types); i++) {
		if (strcmp(extension, uh_mime_types[i].extn) == 0) {
			return uh_mime_types[i].mime;
		}
	}

	debug(LOG_ERR, "Could not find corresponding mimetype for %s extension", extension);

	return DEFAULT_MIME_TYPE;
}

/**
 * @brief serve_file try to serve a request via filesystem. Using webroot as root.
 * @param connection
 * @param client
 * @return
 */
static int serve_file(struct MHD_Connection *connection, t_client *client, const char *url)
{
	struct stat stat_buf;
	s_config *config = config_get_config();
	struct MHD_Response *response;
	char filename[PATH_MAX];
	int ret = MHD_NO;
	const char *mimetype = NULL;
	off_t size;

	snprintf(filename, PATH_MAX, "%s/%s", config->webroot, url);

	// check if file exists and is not a directory
	ret = stat(filename, &stat_buf);
	if (ret) {
		// stat failed
		debug(LOG_DEBUG, "File %s could not be found", filename);
		return send_error(connection, 404);
	}

	if (!S_ISREG(stat_buf.st_mode)) {
#ifdef S_ISLNK
		// ignore links
		if (!S_ISLNK(stat_buf.st_mode))
#endif // S_ISLNK
		return send_error(connection, 404);
	}

	int fd = open(filename, O_RDONLY);
	if (fd < 0)
		return send_error(connection, 404);

	mimetype = lookup_mimetype(filename);

	// serving file and creating response
	size = lseek(fd, 0, SEEK_END);
	if (size < 0) {
		close(fd);
		return send_error(connection, 404);
	}

	response = MHD_create_response_from_fd(size, fd);
	if (!response) {
		close(fd);
		return send_error(connection, 503);
	}

	MHD_add_response_header(response, "Content-Type", mimetype);
	// The browser must use the Content-Type, never guess from the file (a picture must not run as a page)
	MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
	ret = MHD_queue_response(connection, MHD_HTTP_OK, response);
	MHD_destroy_response(response);

	return ret;
}

/**
 * @brief serve_theme_asset - /theme/<name>: a file in the assets folder of a login option 5 theme
 *
 * Only a file directly in assets/, with an allowed name and extension, within the size limits and
 * inside the theme folder (portal_theme_asset). Anything else is 404.
 */
static int serve_theme_asset(struct MHD_Connection *connection, const char *name)
{
	struct MHD_Response *response;
	char path[PATH_MAX];
	const char *mimetype;
	off_t size;
	int fd;
	int ret;

	if (portal_theme_asset(name, path, sizeof(path)) != 0) {
		return send_error(connection, 404);
	}

	fd = open(path, O_RDONLY);

	if (fd < 0) {
		return send_error(connection, 404);
	}

	size = lseek(fd, 0, SEEK_END);

	if (size < 0) {
		close(fd);
		return send_error(connection, 404);
	}

	response = MHD_create_response_from_fd(size, fd);

	if (!response) {
		close(fd);
		return send_error(connection, 503);
	}

	mimetype = lookup_mimetype(path);
	MHD_add_response_header(response, "Content-Type", mimetype);
	MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");

	// A picture opened on its own must not run anything (an SVG can hold a script)
	MHD_add_response_header(response, "Content-Security-Policy", "default-src 'none'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; font-src 'self'");
	ret = MHD_queue_response(connection, MHD_HTTP_OK, response);
	MHD_destroy_response(response);
	return ret;
}
