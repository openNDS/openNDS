/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fetch.c
    @brief HTTP and HTTPS requests with libuclient
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <arpa/inet.h>
#include <glob.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <time.h>

#include <libubox/blobmsg.h>
#include <libubox/uclient.h>
#include <libubox/uloop.h>

#include "fetch.h"

/* uloop_run_timeout() runs in short slices, so a finished request is seen soon */
#define FETCH_SLICE_MS 200

struct fetch_state {
	char *reply;
	size_t reply_size;
	FILE *out;
	size_t max_bytes;
	size_t used;
	int done;
	int failed;
	int status;
	char err[192];
	char detail[96];	/* what the TLS library said about a failed handshake or certificate check, or "" */
};

static int uloop_ready = 0;
static int ssl_tried = 0;
static int ca_loaded = 0;	/* how many certificate authority files were loaded */
static struct ustream_ssl_ctx *ssl_ctx = NULL;
static const struct ustream_ssl_ops *ssl_ops = NULL;

static void finish(struct uclient *cl, const char *reason)
{
	struct fetch_state *st = cl->priv;

	if (st->done) {
		return;
	}

	if (reason != NULL) {
		st->failed = 1;
		snprintf(st->err, sizeof(st->err), "%s", reason);
	}

	st->done = 1;
	uclient_disconnect(cl);
	uloop_end();
}

static void header_done_cb(struct uclient *cl)
{
	struct fetch_state *st = cl->priv;
	char reason[32];

	st->status = cl->status_code;

	if (cl->status_code < 200 || cl->status_code > 299) {
		snprintf(reason, sizeof(reason), "HTTP %d", cl->status_code);
		finish(cl, reason);
	}
}

/* The reply goes to a file: write it as it comes, up to max_bytes */
static void data_to_file(struct uclient *cl)
{
	struct fetch_state *st = cl->priv;
	char chunk[4096];
	int len;

	while (!st->done) {
		len = uclient_read(cl, chunk, sizeof(chunk));

		if (len <= 0) {
			return;
		}

		if (st->used + (size_t)len > st->max_bytes) {
			finish(cl, "the file is too big");
			return;
		}

		if (fwrite(chunk, 1, (size_t)len, st->out) != (size_t)len) {
			finish(cl, "cannot write the file");
			return;
		}

		st->used += (size_t)len;
	}
}

static void data_read_cb(struct uclient *cl)
{
	struct fetch_state *st = cl->priv;
	char scratch[256];
	char *dest;
	int room;
	int len;

	if (st->out != NULL) {
		data_to_file(cl);
		return;
	}

	while (1) {
		room = (int)(st->reply_size - 1 - st->used);

		if (room > 0) {
			dest = st->reply + st->used;
		} else {
			/* The reply is full: read the rest and drop it */
			dest = scratch;
			room = sizeof(scratch);
		}

		len = uclient_read(cl, dest, room);

		if (len <= 0) {
			return;
		}

		if (dest != scratch) {
			st->used += (size_t)len;
			st->reply[st->used] = '\0';
		}
	}
}

/* A reply with neither a length nor chunks ends when the server closes the connection */
static int reply_ends_at_close(struct uclient *cl)
{
	enum {
		HDR_CONTENT_LENGTH,
		HDR_TRANSFER_ENCODING,
		HDR_MAX
	};
	static const struct blobmsg_policy policy[HDR_MAX] = {
		[HDR_CONTENT_LENGTH] = { .name = "content-length", .type = BLOBMSG_TYPE_STRING },
		[HDR_TRANSFER_ENCODING] = { .name = "transfer-encoding", .type = BLOBMSG_TYPE_STRING },
	};
	struct blob_attr *tb[HDR_MAX];

	if (cl->meta == NULL || cl->status_code == 0) {
		return 0;
	}

	blobmsg_parse(policy, HDR_MAX, tb, blob_data(cl->meta), blob_len(cl->meta));

	if (tb[HDR_CONTENT_LENGTH] != NULL || tb[HDR_TRANSFER_ENCODING] != NULL) {
		return 0;
	}

	return 1;
}

static void data_eof_cb(struct uclient *cl)
{
	if (!cl->data_eof && !reply_ends_at_close(cl)) {
		finish(cl, "the connection closed early");
		return;
	}

	finish(cl, NULL);
}

/* What the TLS library said, kept for the reason shown when the request fails */
static void log_cb(struct uclient *cl, enum uclient_log_type type, const char *msg)
{
	struct fetch_state *st = cl->priv;
	size_t i;

	if (st == NULL || msg == NULL) {
		return;
	}

	if (type != UCLIENT_LOG_SSL_ERROR && type != UCLIENT_LOG_SSL_VERIFY_ERROR) {
		return;
	}

	snprintf(st->detail, sizeof(st->detail), "%s", msg);

	for (i = 0; st->detail[i] != '\0'; i++) {
		if ((unsigned char)st->detail[i] < 0x20 || st->detail[i] == 0x7f) {
			st->detail[i] = ' ';
		}
	}

	i = strlen(st->detail);

	while (i > 0 && st->detail[i - 1] == ' ') {
		st->detail[i - 1] = '\0';
		i--;
	}
}

static void error_cb(struct uclient *cl, int code)
{
	struct fetch_state *st = cl->priv;
	char reason[sizeof(st->err)];

	if (code == UCLIENT_ERROR_CONNECT) {
		if (st->detail[0] != '\0') {
			snprintf(reason, sizeof(reason), "the secure connection failed: %s", st->detail);
			finish(cl, reason);
		} else {
			finish(cl, "connection failed");
		}
	} else if (code == UCLIENT_ERROR_TIMEDOUT) {
		finish(cl, "timed out");
	} else if (code == UCLIENT_ERROR_SSL_INVALID_CERT) {
		if (ca_loaded == 0) {
			finish(cl, "the server certificate cannot be checked: no certificate authorities are installed (install ca-bundle)");
		} else if (st->detail[0] != '\0') {
			snprintf(reason, sizeof(reason), "the server certificate failed the check: %s", st->detail);
			finish(cl, reason);
		} else {
			finish(cl, "the server certificate failed the check");
		}
	} else if (code == UCLIENT_ERROR_SSL_CN_MISMATCH) {
		finish(cl, "the server certificate failed the check: it is for another name");
	} else if (code == UCLIENT_ERROR_MISSING_SSL_CONTEXT) {
		finish(cl, "HTTPS needs libustream-mbedtls or libustream-openssl");
	} else {
		finish(cl, "request failed");
	}
}

static const struct uclient_cb callbacks = {
	.header_done = header_done_cb,
	.data_read = data_read_cb,
	.data_eof = data_eof_cb,
	.error = error_cb,
	.log_msg = log_cb,
};

/* Load libustream-ssl and the certificate authorities, once */
static void ssl_setup(void)
{
	glob_t found;
	size_t i;

	if (ssl_tried) {
		return;
	}

	ssl_tried = 1;
	ssl_ctx = uclient_new_ssl_context(&ssl_ops);

	if (ssl_ctx == NULL) {
		return;
	}

	ssl_ops->context_set_require_validation(ssl_ctx, true);
	memset(&found, 0, sizeof(found));

	if (glob(FETCH_CA_GLOB, 0, NULL, &found) == 0) {
		for (i = 0; i < found.gl_pathc; i++) {
			if (ssl_ops->context_add_ca_crt_file(ssl_ctx, found.gl_pathv[i]) == 0) {
				ca_loaded++;
			}
		}
	}

	globfree(&found);
}

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int fetch_init(void)
{
	if (uloop_ready) {
		return 0;
	}

	if (uloop_init() != 0) {
		return -1;
	}

	uloop_ready = 1;

	return 0;
}

int fetch_add_ca(const char *path)
{
	ssl_setup();

	if (ssl_ctx == NULL) {
		return -1;
	}

	if (ssl_ops->context_add_ca_crt_file(ssl_ctx, path) != 0) {
		return -1;
	}

	return 0;
}

/*
 * Look the host name up before the request, so a failed lookup is reported as that, and not as a failed
 * connection. A name that resolves only to 0.0.0.0 or :: (as a blocked name does) has no real address.
 * Returns 0 if the name is fine or the URL is not one to check, -1 with err set if not.
 */
static int check_host_name(const char *url, char *err, size_t err_size)
{
	struct addrinfo hints;
	struct addrinfo *found = NULL;
	struct addrinfo *entry;
	const char *host;
	const char *end;
	const char *at;
	char name[256];
	size_t len;
	int rc;
	int usable = 0;

	if (strncmp(url, "https://", 8) == 0) {
		host = url + 8;
	} else if (strncmp(url, "http://", 7) == 0) {
		host = url + 7;
	} else {
		return 0;
	}

	at = strchr(host, '@');
	end = strpbrk(host, "/?#");

	if (at != NULL && (end == NULL || at < end)) {
		host = at + 1;
	}

	if (host[0] == '[') {
		host++;
		end = strchr(host, ']');
	} else {
		end = strpbrk(host, ":/?#");
	}

	if (end == NULL) {
		len = strlen(host);
	} else {
		len = (size_t)(end - host);
	}

	if (len == 0 || len >= sizeof(name)) {
		return 0;
	}

	memcpy(name, host, len);
	name[len] = '\0';

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	rc = getaddrinfo(name, NULL, &hints, &found);

	if (rc != 0) {
		snprintf(err, err_size, "name lookup failed for %s (%s)", name, gai_strerror(rc));
		return -1;
	}

	for (entry = found; entry != NULL; entry = entry->ai_next) {
		if (entry->ai_family == AF_INET) {
			if (((struct sockaddr_in *)entry->ai_addr)->sin_addr.s_addr != 0) {
				usable = 1;
			}
		} else if (entry->ai_family == AF_INET6) {
			if (!IN6_IS_ADDR_UNSPECIFIED(&((struct sockaddr_in6 *)entry->ai_addr)->sin6_addr)) {
				usable = 1;
			}
		}
	}

	freeaddrinfo(found);

	if (!usable) {
		snprintf(err, err_size, "name lookup for %s gave only 0.0.0.0 or :: (no real address)", name);
		return -1;
	}

	return 0;
}

/* One request. body is NULL for a GET. The reply goes to reply, or to out if out is not NULL.
   status, if not NULL, gets the HTTP status, or 0 if no reply came. */
static int fetch_request(const char *url, const char *user_agent, const char *content_type, const char *body,
	char *reply, size_t reply_size, FILE *out, size_t max_bytes, int timeout_ms, char *err, size_t err_size, int *status)
{
	struct fetch_state st;
	struct uclient *cl;
	long long deadline;
	long long left;
	int slice;

	memset(&st, 0, sizeof(st));
	st.reply = reply;
	st.reply_size = reply_size;
	st.out = out;
	st.max_bytes = max_bytes;
	err[0] = '\0';

	if (status != NULL) {
		*status = 0;
	}

	if (out == NULL && reply_size < 1) {
		snprintf(err, err_size, "no room for the reply");
		return -1;
	}

	if (out == NULL) {
		reply[0] = '\0';
	}

	if (fetch_init() != 0) {
		snprintf(err, err_size, "uloop_init failed");
		return -1;
	}

	if (check_host_name(url, err, err_size) != 0) {
		return -1;
	}

	cl = uclient_new(url, NULL, &callbacks);

	if (cl == NULL) {
		snprintf(err, err_size, "not a valid URL");
		return -1;
	}

	cl->priv = &st;
	cl->timeout_msecs = timeout_ms;

	if (strncmp(url, "https://", 8) == 0) {
		ssl_setup();

		if (ssl_ctx == NULL) {
			uclient_free(cl);
			snprintf(err, err_size, "HTTPS needs libustream-mbedtls or libustream-openssl");
			return -1;
		}

		uclient_http_set_ssl_ctx(cl, ssl_ops, ssl_ctx, true);
	}

	if (uclient_connect(cl) != 0) {
		uclient_free(cl);
		snprintf(err, err_size, "connection failed");
		return -1;
	}

	if (body != NULL) {
		uclient_http_set_request_type(cl, "POST");
	} else {
		uclient_http_set_request_type(cl, "GET");
	}

	uclient_http_reset_headers(cl);
	uclient_http_set_header(cl, "User-Agent", user_agent);

	if (body != NULL) {
		uclient_http_set_header(cl, "Content-Type", content_type);
		uclient_write(cl, body, (int)strlen(body));
	}

	if (uclient_request(cl) != 0) {
		uclient_free(cl);
		snprintf(err, err_size, "request failed");
		return -1;
	}

	deadline = now_ms() + timeout_ms;

	while (!st.done) {
		left = deadline - now_ms();

		if (left <= 0) {
			finish(cl, "timed out");
			break;
		}

		slice = FETCH_SLICE_MS;

		if (left < slice) {
			slice = (int)left;
		}

		uloop_run_timeout(slice);
	}

	uclient_free(cl);

	if (status != NULL) {
		*status = st.status;
	}

	if (st.failed) {
		snprintf(err, err_size, "%s", st.err);
		return -1;
	}

	return 0;
}

int fetch_post(const char *url, const char *user_agent, const char *content_type, const char *body,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size)
{
	return fetch_request(url, user_agent, content_type, body, reply, reply_size, NULL, 0, timeout_ms, err, err_size, NULL);
}

int fetch_post_status(const char *url, const char *user_agent, const char *content_type, const char *body,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size, int *status)
{
	return fetch_request(url, user_agent, content_type, body, reply, reply_size, NULL, 0, timeout_ms, err, err_size, status);
}

int fetch_get(const char *url, const char *user_agent,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size)
{
	return fetch_request(url, user_agent, NULL, NULL, reply, reply_size, NULL, 0, timeout_ms, err, err_size, NULL);
}

int fetch_get_status(const char *url, const char *user_agent,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size, int *status)
{
	return fetch_request(url, user_agent, NULL, NULL, reply, reply_size, NULL, 0, timeout_ms, err, err_size, status);
}

int fetch_to_file(const char *url, const char *user_agent, const char *path, size_t max_bytes,
	int timeout_ms, char *err, size_t err_size)
{
	char part[512];
	FILE *out;
	int rc;

	if (snprintf(part, sizeof(part), "%s.part", path) >= (int)sizeof(part)) {
		snprintf(err, err_size, "the file name is too long");
		return -1;
	}

	out = fopen(part, "w");

	if (out == NULL) {
		snprintf(err, err_size, "cannot write %s", part);
		return -1;
	}

	rc = fetch_request(url, user_agent, NULL, NULL, NULL, 0, out, max_bytes, timeout_ms, err, err_size, NULL);

	if (fclose(out) != 0 && rc == 0) {
		snprintf(err, err_size, "cannot write %s", part);
		rc = -1;
	}

	// The old file stays until the new one is complete
	if (rc == 0 && rename(part, path) != 0) {
		snprintf(err, err_size, "cannot rename %s", part);
		rc = -1;
	}

	if (rc != 0) {
		unlink(part);
	}

	return rc;
}
