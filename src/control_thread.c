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

/* @file control_thread.c
    @brief Monitoring and control of opennds, server part
    @author Copyright (C) 2004 Alexandre Carmel-Veilleux <acv@acv.ca>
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
#include <sys/un.h>
#include <unistd.h>
#include <syslog.h>
#include <signal.h>
#include <errno.h>
#include <sys/epoll.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <arpa/inet.h>

#include "enrol.h"
#include "common.h"
#include "util.h"
#include "conf.h"
#include "debug.h"
#include "auth.h"
#include "safe.h"
#include "client_list.h"
#include "firewall.h"
#include "main.h"
#include "fas.h"
#include "lib/codec.h"
#include "lib/session.h"
#include "lib/fasapi.h"

#include "control_thread.h"
#include "email.h"
#include "portal.h"
#include "http_microhttpd_utils.h"

#define MAX_EVENT_SIZE 30

// Defined in clientlist.c
extern pthread_mutex_t client_list_mutex;
extern pthread_mutex_t config_mutex;

static int control_handler(int fd);
static void control_trust(FILE *fp, char *arg);
static void control_untrust(FILE *fp, char *arg);
static void control_auth(FILE *fp, char *arg);
static void control_deauth(FILE *fp, char *arg);
static void control_debuglevel(FILE *fp, char *arg);
static void control_fas(FILE *fp, const char *action, const char *arg);
static void control_enrol_status(FILE *fp);
static int auth_request(const char *arg, int remote_fas, int *refused, int *attempts_left);

static int socket_set_non_blocking(int sockfd);
static int control_resume_accept(int epoll_fd, int sock);

/* Put the listen socket back into the epoll set once a client slot is free.
 * It is removed while the set is full so epoll_wait cannot write past events.
 */
static int
control_resume_accept(int epoll_fd, int sock)
{
	struct epoll_event ev;

	memset(&ev, 0, sizeof(ev));
	// Level-triggered: one client is accepted per event, more may be waiting.
	ev.events = EPOLLIN;
	ev.data.fd = sock;

	if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, sock, &ev) < 0) {

		if (errno == EEXIST) {
			return 0;
		}

		debug(LOG_ERR, "Could not resume accepting control socket connections: %s", strerror(errno));
		return -1;
	}

	return 0;
}

/* Launches a thread that monitors the control socket for request
 @param arg Must contain a pointer to a string containing the Unix domain socket to open
 @todo This thread loops infinitely, need a watchdog to verify that it is still running?
 */
void*
thread_control(void *arg)
{
	int sock, fd, epoll_fd;
	const char *sock_name;
	struct sockaddr_un sa_un;
	socklen_t len;
	struct epoll_event ev;
	struct epoll_event *events;
	int current_fd_count;
	int number_of_count;
	int maxevents;
	int accepting;
	int dead;
	int i;
	int watch_shutdown;
	mode_t old_umask;

	debug(LOG_DEBUG, "Starting control thread");

	memset(&sa_un, 0, sizeof(sa_un));
	sock_name = (char *)arg;
	debug(LOG_DEBUG, "Socket name: %s", sock_name);

	if (strlen(sock_name) > (sizeof(sa_un.sun_path) - 1)) {
		debug(LOG_ERR, "Control socket name too long");
		exit(1);
	}

	// Use AF_UNIX, not PF_UNIX, AF_LOCAL or PF_LOCAL
	sock = socket(AF_UNIX, SOCK_STREAM, 0);

	// If socket file exists, delete it..
	unlink(sock_name);

	strcpy(sa_un.sun_path, sock_name);
	sa_un.sun_family = AF_UNIX;

	debug(LOG_DEBUG, "Binding socket [%s] Socket descriptor [%d]", sa_un.sun_path, sock);

	// Owner-only. The previous mode followed the daemon umask.
	old_umask = umask(S_IRWXG | S_IRWXO);

	if (bind(sock, (struct sockaddr *)&sa_un, strlen(sock_name) + sizeof(sa_un.sun_family))) {
		umask(old_umask);
		debug(LOG_ERR, "Could not bind control socket: [%s] Terminating...", strerror(errno));
		pthread_exit(NULL);
	}

	if (chmod(sock_name, S_IRUSR | S_IWUSR) != 0) {
		umask(old_umask);
		debug(LOG_ERR, "Could not restrict control socket: [%s] Terminating...", strerror(errno));
		pthread_exit(NULL);
	}

	umask(old_umask);

	if (listen(sock, 5)) {
		debug(LOG_ERR, "Could not listen on control socket: [%s] Terminating...", strerror(errno));
		pthread_exit(NULL);
	}

	memset(&ev, 0, sizeof(struct epoll_event));
	epoll_fd = epoll_create(MAX_EVENT_SIZE);

	ev.events = EPOLLIN;
	ev.data.fd = sock;

	if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, sock, &ev) < 0) {
		debug(LOG_ERR, "Could not insert socket fd to epoll set: [%s] Terminating...", strerror(errno));
		pthread_exit(NULL);
	}

	/* Level-triggered, so a shutdown write is seen even if other fds are ready. */
	watch_shutdown = 0;

	if (main_shutdown_fd() >= 0) {
		ev.events = EPOLLIN;
		ev.data.fd = main_shutdown_fd();

		if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, main_shutdown_fd(), &ev) < 0) {
			debug(LOG_ERR, "Could not watch shutdown pipe: [%s]", strerror(errno));
		} else {
			watch_shutdown = 1;
		}
	}

	events = (struct epoll_event*) calloc(MAX_EVENT_SIZE, sizeof(struct epoll_event));

	if (!events) {
		close(sock);
		pthread_exit(NULL);
	}

	current_fd_count = 1;
	accepting = 1;

	debug(LOG_DEBUG, "Entering control thread loop");

	while (1) {
		int wait_ms = -1;

		if (opennds_shutdown_requested()) {
			free(events);
			pthread_exit(NULL);
		}

		/* Without the pipe, a signal only sets the flag. Wake up to notice it. */
		if (!watch_shutdown) {
			wait_ms = 1000;
		}
		memset(&sa_un, 0, sizeof(sa_un));
		len = (socklen_t) sizeof(sa_un);

		// events has MAX_EVENT_SIZE slots. current_fd_count grows with every
		// accepted client that has not yet completed a command, so it must
		// not be passed to epoll_wait once it is larger than the array.
		maxevents = current_fd_count;

		if (maxevents > MAX_EVENT_SIZE) {
			maxevents = MAX_EVENT_SIZE;
		}

		if (maxevents < 1) {
			maxevents = 1;
		}

		number_of_count = epoll_wait(epoll_fd, events, maxevents, wait_ms);

		if (number_of_count == -1) {
			// interupted is not an error
			if (errno == EINTR)
				continue;

			debug(LOG_ERR, "Failed to wait epoll events: %s", strerror(errno));
			free(events);
			pthread_exit(NULL);
		}

		for (i = 0; i < number_of_count; i++) {

			if (events[i].data.fd == main_shutdown_fd()) {
				free(events);
				pthread_exit(NULL);
			}

			if ((events[i].events & EPOLLERR) || (events[i].events & EPOLLHUP) ||
					(!(events[i].events & EPOLLIN))) {
				debug(LOG_ERR, "Socket is not ready for communication : %s", strerror(errno));

				dead = events[i].data.fd;

				if (dead > 0) {
					shutdown(dead, 2);
					close(dead);
					events[i].data.fd = 0;
				}

				// close() drops the fd from the epoll set. A client that never
				// sent a command must not keep its slot, or the cap stays full.
				if (dead > 0 && dead != sock && current_fd_count > 1) {
					current_fd_count -= 1;

					if (!accepting && current_fd_count < MAX_EVENT_SIZE) {
						if (control_resume_accept(epoll_fd, sock) == 0) {
							accepting = 1;
						} else {
							free(events);
							pthread_exit(NULL);
						}
					}
				}

				continue;
			}

			if (events[i].data.fd == sock) {
				// The event array is full. Leave this connection in the listen
				// backlog and stop watching the listen socket until a slot frees.
				if (current_fd_count >= MAX_EVENT_SIZE) {
					if (accepting) {
						debug(LOG_WARNING, "Too many control socket connections, not accepting more");

						if (epoll_ctl(epoll_fd, EPOLL_CTL_DEL, sock, NULL) < 0) {
							debug(LOG_ERR, "Could not stop accepting control socket connections: %s", strerror(errno));
						}

						accepting = 0;
					}

					continue;
				}

				if ((fd = accept(events[i].data.fd, (struct sockaddr *)&sa_un, &len)) == -1) {
					debug(LOG_ERR, "Accept failed on control socket: %s", strerror(errno));
					free(events);
					pthread_exit(NULL);
				} else {
					socket_set_non_blocking(fd);
					ev.events = EPOLLIN | EPOLLET;
					ev.data.fd = fd;

					if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev) < 0) {
						debug(LOG_ERR, "Could not insert socket fd to epoll set: %s", strerror(errno));
						free(events);
						pthread_exit(NULL);
					}

					current_fd_count += 1;

					if (current_fd_count >= MAX_EVENT_SIZE) {
						debug(LOG_WARNING, "Too many control socket connections, not accepting more");

						if (epoll_ctl(epoll_fd, EPOLL_CTL_DEL, sock, NULL) < 0) {
							debug(LOG_ERR, "Could not stop accepting control socket connections: %s", strerror(errno));
						}

						accepting = 0;
					}
				}

			} else {
				if (control_handler(events[i].data.fd)) {
					free(events);
					pthread_exit(NULL);
				}
				epoll_ctl(epoll_fd, EPOLL_CTL_DEL, events[i].data.fd, &ev);
				current_fd_count -= 1;

				// socket was closed on 'control_handler'
				if (events[i].data.fd > 0) {
					events[i].data.fd = 0;
				}

				if (!accepting && current_fd_count < MAX_EVENT_SIZE) {
					if (control_resume_accept(epoll_fd, sock) == 0) {
						accepting = 1;
					} else {
						free(events);
						pthread_exit(NULL);
					}
				}
			}
		}
	}

	return NULL;
}

static int
control_handler(int fd)
{
	int done, i, ret = 0;
	char request[MAX_BUF];
	int read_bytes;
	ssize_t len;
	FILE* fp;

	debug(LOG_DEBUG, "Entering control_handler....");

	// Init variables
	read_bytes = 0;
	done = 0;
	memset(request, 0, sizeof(request));
	fp = fdopen(fd, "w");

	debug(LOG_DEBUG, "Read bytes and stuff from socket descriptor [%d], pointer [%lu]", fd, fp);

	// Read....
	// The accepted socket is non-blocking. read() returns -1 on EAGAIN and 0
	// on EOF. Neither is a byte count: adding it walks off the front of
	// request, and a 0 return spins this thread so later control commands stall.
	while (!done && read_bytes < (int)sizeof(request) - 1) {
		len = read(fd, request + read_bytes, sizeof(request) - (size_t)read_bytes - 1);

		if (len < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}

		if (len == 0) {
			break;
		}

		// Have we gotten a command yet?
		for (i = read_bytes; i < read_bytes + (int)len; i++) {
			if (request[i] == '\r' || request[i] == '\n') {
				request[i] = '\0';
				done = 1;
			}
		}

		// Increment position
		read_bytes += (int)len;
	}

	debug(LOG_DEBUG, "Control request received: [%s]", request);

	if (strcmp(request, "status") == 0) {
		control_status(fp);
	} else if (strcmp(request, "status table") == 0) {
		// Kept as the full table, so anything that already sends "status table" gets what it got before
		control_status_table(fp);
	} else if (strcmp(request, "status table,short") == 0) {
		control_status_table_short(fp);
	} else if (strncmp(request, "status ", 7) == 0) {
		fprintf(fp, "Unknown status option. Use 'status', 'status table' or 'status table full'.\n");
	} else if (strcmp(request, "email_status") == 0) {
		email_status(fp);
	} else if (strcmp(request, "blacklist") == 0) {
		email_blacklist(fp, "");
	} else if (strncmp(request, "blacklist ", 10) == 0) {
		email_blacklist(fp, request + 10);
	} else if (strcmp(request, "blocklist") == 0) {
		email_blocklist(fp, "");
	} else if (strncmp(request, "blocklist ", 10) == 0) {
		email_blocklist(fp, request + 10);
	} else if (strcmp(request, "clients") == 0) {
		control_clients(fp, "");
	} else if (strncmp(request, "clients ", 8) == 0) {
		control_clients(fp, request + 8);
	} else if (strcmp(request, "json") == 0) {
		control_json(fp, "");
	} else if (strncmp(request, "json ", 5) == 0) {
		control_json(fp, request + 5);
	} else if (strncmp(request, "stop", 4) == 0) {
		// tell the caller to stop the thread
		ret = 1;
	} else if (strncmp(request, "trust", 5) == 0) {
		control_trust(fp, (request + 6));
	} else if (strncmp(request, "untrust", 7) == 0) {
		control_untrust(fp, (request + 8));
	} else if (strncmp(request, "auth", 4) == 0) {
		control_auth(fp, (request + 5));
	} else if (strncmp(request, "deauth", 6) == 0) {
		control_deauth(fp, (request + 7));
	} else if (strncmp(request, "fas_custom ", 11) == 0) {
		control_fas(fp, "custom", (request + 11));
	} else if (strncmp(request, "fas_deauthed ", 13) == 0) {
		control_fas(fp, "deauthed", (request + 13));
	} else if (strncmp(request, "enrol_status", 12) == 0) {
		control_enrol_status(fp);
	} else if (strncmp(request, "enrol_request", 13) == 0) {
		if (enrol_request_new() == 0) {
			fprintf(fp, "Yes");
		} else {
			fprintf(fp, "No");
		}
	} else if (strncmp(request, "debuglevel", 10) == 0) {
		// "debuglevel" is 10 bytes. The first \r or \n is overwritten with a
		// NUL, and request is memset to 0, so with no argument request[10]
		// is that NUL (request+11 would still be safe: a following \n is
		// also turned to NUL, or stays 0 if it was not read). With an
		// argument, a space is at [10] and the value starts at [11].
		if (request[10] == ' ') {
			control_debuglevel(fp, request + 11);
		} else {
			control_debuglevel(fp, "");
		}
	}

	if (!done) {
		debug(LOG_ERR, "Invalid control request.");
	}

	debug(LOG_DEBUG, "Control request processed: [%s]", request);
	debug(LOG_DEBUG, "Exiting control_handler....");

	// Close and flush fp, also closes underlying fd
	fclose(fp);
	return ret;
}

/* opennds enrol status */
static void
control_enrol_status(FILE *fp)
{
	char text[1024];

	enrol_status_text(text, sizeof(text));
	fprintf(fp, "%s", text);
}

/* A string for the FAS, base64 encoded by the CLI. The FAS thread sends it. */
static void
control_fas(FILE *fp, const char *action, const char *arg)
{
	char *text;
	size_t len = 0;
	int rc;

	text = safe_calloc(MAX_BUF);

	if (codec_b64decode(arg, (unsigned char *)text, MAX_BUF - 1, &len) != 0 || len == 0) {
		free(text);
		fprintf(fp, "No");
		return;
	}

	text[len] = '\0';

	if (strcmp(action, "custom") == 0) {
		rc = fas_send_custom(text);
	} else {
		rc = fas_send_deauthed(text);
	}

	free(text);

	if (rc == 0) {
		fprintf(fp, "Yes");
	} else {
		fprintf(fp, "No");
	}
}

static void
control_auth(FILE *fp, char *arg)
{
	if (control_auth_request(arg) == 0) {
		fprintf(fp, "Yes");
	} else {
		fprintf(fp, "No");
	}
}

int
control_auth_request(const char *arg)
{
	return auth_request(arg, 0, NULL, NULL);
}

int
control_fas_auth_request(const char *arg, int *refused, int *attempts_left)
{
	*refused = 0;
	*attempts_left = 0;
	return auth_request(arg, 1, refused, attempts_left);
}

/*
 * Authenticate a client, as "ndsctl auth" does. remote_fas is 1 for a login read from the
 * auth list of a FAS (level 3 polls): a login with an email address then gets the email
 * checks of the built-in login, once, before BinAuth, and with email_enable 1 the welcome email.
 * refused gets the PAGES_LOGIN_ reason when the email checks refuse the login, or
 * FASAPI_REFUSED_BINAUTH when BinAuth refuses it (auth_client_auth_nolock() returns 1).
 */
static int
auth_request(const char *arg, int remote_fas, int *refused, int *attempts_left)
{
	s_config *config = config_get_config();
	t_client *client;
	unsigned id;
	int rc = -1;
	int seconds = 60 * config->sessiontimeout;
	int custom_seconds = 0;
	int uploadrate = config->upload_rate;
	int downloadrate = config->download_rate;
	unsigned long long int uploadquota = config->upload_quota;
	unsigned long long int downloadquota = config->download_quota;
	char loginfo[256];
	char *msg;
	char *msg2;
	char *customdata;
	char *argcopy;
	char *argbase;
	const char *arg2;
	const char *arg3;
	const char *arg4;
	const char *arg5;
	const char *arg6;
	const char *arg7;
	const char *arg8;
	const char *arg9;
	int idle_timeout = 0;
	char *ptr;
	const char *ipclient;
	const char *macclient;
	time_t now = time(NULL);
	struct email_fas_login login;
	char fas_mac[32];
	char fas_ip[64];
	char fas_lang[32];
	char fas_type[32];
	char fas_origin[512];
	int found;
	int refusal;

	debug(LOG_DEBUG, "Entering control_auth [%s]", arg);

	argbase = strdup(arg);

	if (argbase == NULL) {
		debug(LOG_ERR, "control_auth: out of memory");
		return -1;
	}

	argcopy = argbase;

	// arg2 = ip|mac|tok
	arg2 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg2 [%s]", arg2);

	// arg3 = scheduled duration (minutes) until deauth
	arg3 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg3 [%s]", arg3);

	if (arg3 != NULL) {
		custom_seconds = 60 * strtol(arg3, &ptr, 10);
		if (custom_seconds > 0) {
			seconds = custom_seconds;
		}
	}
	debug(LOG_DEBUG, "Client session duration [%d] seconds", seconds);

	// arg4 = upload rate (kb/s)
	arg4 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg4 [%s]", arg4);

	if (arg4 != NULL) {
		uploadrate = strtol(arg4, &ptr, 10);
	}

	// arg5 = download rate (kb/s)
	arg5 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg5 [%s]", arg5);

	if (arg5 != NULL) {
		downloadrate = strtol(arg5, &ptr, 10);
	}

	// arg6 = upload quota (kB)
	arg6 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg6 [%s]", arg6);

	if (arg6 != NULL) {
		uploadquota = strtoll(arg6, &ptr, 10);
	}

	// arg7 = download quota (kB)
	arg7 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg7 [%s]", arg7);

	if (arg7 != NULL) {
		downloadquota = strtoll(arg7, &ptr, 10);
	}

	// arg8 = custom data string - max 256 characters
	arg8 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg8 [%s]", arg8);

	customdata = safe_calloc(CUSTOM_ENC);

	if (arg8 != NULL) {
	snprintf(customdata, CUSTOM_ENC, "%s", arg8);
	debug(LOG_DEBUG, "customdata [%s]", customdata);
	}

	// arg9 = idle timeout (minutes) for this client. 0, null or missing means the authidletimeout option
	arg9 = strsep(&argcopy, ",");
	debug(LOG_DEBUG, "arg9 [%s]", arg9);

	if (arg9 != NULL) {
		idle_timeout = session_idle_clamp(strtoll(arg9, &ptr, 10));
	}

	login.address[0] = '\0';
	fas_mac[0] = '\0';

	// A remote FAS login: the email checks come first, while the client is still preauthenticated
	if (remote_fas) {
		found = 0;
		LOCK_CLIENT_LIST();
		client = client_list_find_by_any(arg2, arg2, arg2);

		if (client != NULL && client->fw_connection_state == FW_MARK_PREAUTHENTICATED) {
			snprintf(fas_mac, sizeof(fas_mac), "%s", client->mac);
			snprintf(fas_ip, sizeof(fas_ip), "%s", client->ip);
			snprintf(fas_lang, sizeof(fas_lang), "%s", client->lang);
			snprintf(fas_type, sizeof(fas_type), "%s", client->client_type ? client->client_type : "");
			snprintf(fas_origin, sizeof(fas_origin), "%s", client->origin_url);
			found = 1;
		}

		UNLOCK_CLIENT_LIST();

		if (found) {
			refusal = email_fas_check(fas_mac, customdata, &login, attempts_left);

			if (refusal != 0) {
				debug(LOG_INFO, "FAS: login from [%s] refused: the email address cannot be used", fas_mac);
				*refused = refusal;
				free(argbase);
				free(customdata);
				return -1;
			}
		}
	}

	LOCK_CLIENT_LIST();
	debug(LOG_DEBUG, "find in client list - arg2: [%s]", arg2);
	client = client_list_find_by_any(arg2, arg2, arg2);
	id = client ? client->id : 0;
	debug(LOG_DEBUG, "client id: [%d]", id);

	if (!id && config->allow_preemptive_authentication == 1) {
		// Client is neither preauthenticated nor authenticated.
		// Try to add them by mac if they are active on the gateway.
		// In trusted only mode, only a UCI preemptivemac is added this way.
		debug(LOG_DEBUG, "Client is not in client list.");
		// Get the client ip and mac from the neighbour table
		msg = safe_calloc(64);
		rc = get_client_address(arg2, msg, 64);

		if (rc == 0) {
			debug(LOG_DEBUG, "Client ip/mac: %s", msg);

			if (strcmp(msg, "-") == 0) {
				debug(LOG_DEBUG, "Client [%s] is not connected", arg2);
			} else {
				ipclient = strtok(msg, " ");
				macclient = strtok(NULL, " ");
				debug(LOG_DEBUG, "Client ip [%s], mac [%s]", ipclient, macclient);

				// check if client ip is on our subnet
				msg2 = safe_calloc(64);
				rc = get_interface_by_ip(ipclient, msg2, 64);

				if (rc == 0) {

					if (strcmp(config->gw_interface, msg2) == 0) {
						debug(LOG_DEBUG, "Pre-emptive Authentication: Client [%s] is on our subnet using interface [%s]", ipclient, msg2);

						if (config->login_option_enabled == LOGIN_OPTION_TRUSTED_ONLY
								&& !auth_is_preemptive_mac(macclient)) {
							debug(LOG_DEBUG, "Trusted only mode: an unknown MAC [%s] is not added", macclient);
							id = 0;
						} else {
							client = client_list_add_client(macclient, ipclient);

							if (client) {
								id = client ? client->id : 0;
								debug(LOG_DEBUG, "client id: [%d]", id);
								free(client->client_type);
								client->client_type = safe_strdup("preemptive");

								// log the preemptive authentication
								snprintf(loginfo, sizeof(loginfo), "mac=%s, ip=%s, client_type=%s", macclient, ipclient, client->client_type);
								write_ndslog(NULL, loginfo, 0);
							}
						}

					} else {
						debug(LOG_NOTICE, "Pre-emptive Authentication: Client ip address [%s] is  NOT on our subnet", ipclient);
						id = 0;
					}
				} else {
					debug(LOG_DEBUG, "ip subnet test failed: Continuing...");
				}
				free(msg2);
			}
		free(msg);

		} else {
			debug(LOG_DEBUG, "Client connection not found: Continuing...");
			free(msg);
			rc = -1;
		}
	}

	if (id) {

		if (strcmp(fw_connection_state_as_string(client->fw_connection_state), "Preauthenticated") == 0) {
			// set client values
			client->session_start = now;

			if (seconds > 0) {
				client->session_end = now + seconds;
			} else {
				client->session_end = 0;
			}

			// An explicit duration (eg from a remote FAS) wins over binauth
			client->session_end_explicit = (custom_seconds > 0);

			client->upload_rate = uploadrate;
			client->download_rate = downloadrate;
			client->upload_quota = uploadquota;
			client->download_quota = downloadquota;
			client->idle_timeout = idle_timeout;

			debug(LOG_DEBUG, "control_thread: client session start time [ %lu ], end time [ %lu ]", now, client->session_end);

			rc = auth_client_auth_nolock(id, "ndsctl_auth", customdata);
		}

	} else {
		// Client is neither preauthenticated nor authenticated
		// If Preemptive authentication is enabled we should have tried to auth by mac
		debug(LOG_DEBUG, "Client is not in client list.");
		rc = -1;
	}

	UNLOCK_CLIENT_LIST();

	// A remote FAS login that BinAuth refused: the FAS is told, so the visitor is not left waiting
	if (remote_fas && rc == 1) {
		debug(LOG_INFO, "FAS: login from [%s] refused by BinAuth", arg2);
		*refused = FASAPI_REFUSED_BINAUTH;
		*attempts_left = 0;
		rc = -1;
	}

	// With email_enable 1, the welcome email in the visitor's language
	if (rc == 0 && login.address[0] != '\0') {
		char lang[32];

		portal_fas_language(fas_mac, login.lang, fas_lang, lang, sizeof(lang));
		email_login_done(fas_mac, fas_ip, login.address, lang, login.details, fas_type, NULL, fas_origin);
	}

	free(argbase);
	free(customdata);
	debug(LOG_DEBUG, "Exiting control_auth...");

	return rc;
}

static void
control_deauth(FILE *fp, char *arg)
{
	t_client *client;
	unsigned id;
	int rc;

	debug(LOG_DEBUG, "Entering control_deauth [%s]", arg);

	LOCK_CLIENT_LIST();
	client = client_list_find_by_any(arg, arg, arg);
	id = client ? client->id : 0;
	UNLOCK_CLIENT_LIST();

	if (id) {
		rc = auth_client_deauth(id, "ndsctl_deauth");
	} else {
		debug(LOG_DEBUG, "Client not found.");
		rc = -1;
	}

	if (rc == 0) {
		fprintf(fp, "Yes");
	} else {
		fprintf(fp, "No");
	}

	debug(LOG_DEBUG, "Exiting control_deauth...");
}

static void
control_trust(FILE *fp, char *arg)
{
	int rc;

	debug(LOG_DEBUG, "Entering control_trust [%s]", arg);

	rc = auth_client_trust(arg);
	if (rc == 0) {
		fprintf(fp, "Yes");
	} else {
		fprintf(fp, "No");
	}

	debug(LOG_DEBUG, "Exiting control_trust.");
}

static void
control_untrust(FILE *fp, char *arg)
{
	int rc;

	debug(LOG_DEBUG, "Entering control_untrust [%s]", arg);

	rc = auth_client_untrust(arg);
	if (rc == 0) {
		fprintf(fp, "Yes");
	} else {
		fprintf(fp, "No");
	}

	debug(LOG_DEBUG, "Exiting control_untrust.");
}

static void
control_debuglevel(FILE *fp, char *arg)
{
	s_config *config = config_get_config();

	debug(LOG_DEBUG, "Entering control_debuglevel [%s]", arg);

	LOCK_CONFIG();

	if (arg == NULL || arg[0] == '\0') {
		fprintf(fp, "%d", config->debuglevel);
	} else if (!set_debuglevel(arg)) {
		fprintf(fp, "Yes");
		debug(LOG_NOTICE, "Set debug debuglevel to %s.", arg);
	} else {
		fprintf(fp, "No");
	}

	UNLOCK_CONFIG();

	debug(LOG_DEBUG, "Exiting control_debuglevel.");
}

static int
socket_set_non_blocking(int sockfd)
{
	int rc;

	rc = fcntl(sockfd, F_GETFL, 0);

	if (rc) {
		rc |= O_NONBLOCK;
		rc = fcntl(sockfd, F_SETFL, rc);
	}

	return rc;
}
