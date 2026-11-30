/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fetch.c
    @brief HTTP and HTTPS requests with libuclient
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <glob.h>
#include <stdio.h>
#include <string.h>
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
	char err[96];
};

static int uloop_ready = 0;
static int ssl_tried = 0;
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

static void error_cb(struct uclient *cl, int code)
{
	if (code == UCLIENT_ERROR_CONNECT) {
		finish(cl, "connection failed");
	} else if (code == UCLIENT_ERROR_TIMEDOUT) {
		finish(cl, "timed out");
	} else if (code == UCLIENT_ERROR_SSL_INVALID_CERT) {
		finish(cl, "the server certificate is not trusted (is ca-bundle installed?)");
	} else if (code == UCLIENT_ERROR_SSL_CN_MISMATCH) {
		finish(cl, "the server certificate is for another name");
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
			ssl_ops->context_add_ca_crt_file(ssl_ctx, found.gl_pathv[i]);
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
