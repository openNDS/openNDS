/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailnet.c
    @brief A TCP connection to a mail server, with TLS from libustream-ssl
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <libubox/uclient.h>
#include <libubox/uloop.h>
#include <libubox/ustream.h>
#include <libubox/ustream-ssl.h>
#include <libubox/utils.h>

#include "mailnet.h"

/* uloop_run_timeout() runs in short slices, so a timeout is seen soon */
#define MAILNET_SLICE_MS 200

struct mailnet {
	int fd;
	int tls;
	int connected;
	int failed;
	int eof;
	char host[256];
	char err[192];
	struct ustream_ssl ssl;
};

static void (*trace_cb)(const char *direction, const char *line) = NULL;
static const char *ca_glob = MAILNET_CA_GLOB;
static int ssl_tried = 0;
static int ca_loaded = 0;
static int uloop_ready = 0;
static struct ustream_ssl_ctx *ssl_ctx = NULL;
static const struct ustream_ssl_ops *ssl_ops = NULL;

void mailnet_set_trace(void (*trace)(const char *direction, const char *line))
{
	trace_cb = trace;
}

void mailnet_set_ca_glob(const char *pattern)
{
	ca_glob = pattern;
}

static void trace(const char *direction, const char *line)
{
	if (trace_cb != NULL) {
		trace_cb(direction, line);
	}
}

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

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

	if (glob(ca_glob, 0, NULL, &found) == 0) {
		for (i = 0; i < found.gl_pathc; i++) {
			if (ssl_ops->context_add_ca_crt_file(ssl_ctx, found.gl_pathv[i]) == 0) {
				ca_loaded++;
			}
		}
	}

	globfree(&found);
}

int mailnet_tls_available(void)
{
	ssl_setup();
	return ssl_ctx != NULL;
}

static void fail(struct mailnet *net, const char *reason)
{
	if (!net->failed) {
		net->failed = 1;
		snprintf(net->err, sizeof(net->err), "%s", reason);
	}

	uloop_end();
}

static void clean_text(const char *in, char *out, size_t out_size)
{
	size_t i;

	snprintf(out, out_size, "%s", in ? in : "");

	for (i = 0; out[i] != '\0'; i++) {
		if ((unsigned char)out[i] < 0x20 || out[i] == 0x7f) {
			out[i] = ' ';
		}
	}
}

static void ssl_notify_error(struct ustream_ssl *us, int error, const char *str)
{
	struct mailnet *net = container_of(us, struct mailnet, ssl);
	char text[96];
	char reason[160];

	(void)error;
	clean_text(str, text, sizeof(text));
	snprintf(reason, sizeof(reason), "the secure connection failed: %s", text);
	fail(net, reason);
}

static void ssl_notify_verify_error(struct ustream_ssl *us, int error, const char *str)
{
	struct mailnet *net = container_of(us, struct mailnet, ssl);
	char text[96];
	char reason[160];

	(void)error;

	if (ca_loaded == 0) {
		fail(net, "the server certificate cannot be checked: no certificate authorities are installed (install ca-bundle)");
		return;
	}

	clean_text(str, text, sizeof(text));
	snprintf(reason, sizeof(reason), "the server certificate failed the check: %s", text);
	fail(net, reason);
}

static void ssl_notify_connected(struct ustream_ssl *us)
{
	struct mailnet *net = container_of(us, struct mailnet, ssl);

	/* valid_cn is only set once the certificate has passed the check against the CAs, by every
	 * backend; the mbedtls backend never sets valid_cert, so valid_cn alone decides */
	if (!us->valid_cn) {
		if (ca_loaded == 0) {
			fail(net, "the server certificate cannot be checked: no certificate authorities are installed (install ca-bundle)");
		} else if (us->valid_cert) {
			fail(net, "the server certificate failed the check: it is for another name");
		} else {
			fail(net, "the server certificate failed the check (not from a trusted CA, or for another name)");
		}

		return;
	}

	net->connected = 1;
	uloop_end();
}

static void stream_notify_read(struct ustream *s, int bytes)
{
	(void)s;
	(void)bytes;
	uloop_end();
}

static void stream_notify_write(struct ustream *s, int bytes)
{
	(void)s;
	(void)bytes;
	uloop_end();
}

static void stream_notify_state(struct ustream *s)
{
	struct mailnet *net = container_of(s, struct mailnet, ssl.stream);

	if (s->eof || s->write_error) {
		net->eof = 1;
	}

	uloop_end();
}

/* Run uloop until done(net) is true, net fails, or timeout_ms passes. Returns 0 or -1. */
static int wait_for(struct mailnet *net, int (*done)(struct mailnet *net), int timeout_ms, const char *what)
{
	long long deadline = now_ms() + timeout_ms;
	char reason[96];

	while (!done(net)) {
		long long left;
		int slice;

		if (net->failed) {
			return -1;
		}

		left = deadline - now_ms();

		if (left <= 0) {
			snprintf(reason, sizeof(reason), "timed out waiting for %s", what);
			fail(net, reason);
			return -1;
		}

		slice = left > MAILNET_SLICE_MS ? MAILNET_SLICE_MS : (int)left;
		uloop_run_timeout(slice);
	}

	return net->failed ? -1 : 0;
}

static int is_connected(struct mailnet *net)
{
	return net->connected;
}

static int write_done(struct mailnet *net)
{
	return net->ssl.stream.w.data_bytes == 0 || net->eof;
}

static int tls_start(struct mailnet *net, char *err, size_t err_size)
{
	int flags;

	ssl_setup();

	if (ssl_ctx == NULL) {
		snprintf(err, err_size, "email needs libustream-mbedtls (or -openssl or -wolfssl) and ca-bundle");
		return -1;
	}

	if (ca_loaded == 0) {
		snprintf(err, err_size, "the server certificate cannot be checked: no certificate authorities are installed (install ca-bundle)");
		return -1;
	}

	if (!uloop_ready) {
		if (uloop_init() != 0) {
			snprintf(err, err_size, "uloop could not be set up");
			return -1;
		}

		uloop_ready = 1;
	}

	flags = fcntl(net->fd, F_GETFL, 0);

	if (flags < 0 || fcntl(net->fd, F_SETFL, flags | O_NONBLOCK) != 0) {
		snprintf(err, err_size, "the socket could not be set up");
		return -1;
	}

	memset(&net->ssl, 0, sizeof(net->ssl));
	net->ssl.stream.notify_read = stream_notify_read;
	net->ssl.stream.notify_write = stream_notify_write;
	net->ssl.stream.notify_state = stream_notify_state;
	net->ssl.notify_error = ssl_notify_error;
	net->ssl.notify_verify_error = ssl_notify_verify_error;
	net->ssl.notify_connected = ssl_notify_connected;
	net->ssl.server_name = net->host;

	if (ssl_ops->init_fd(&net->ssl, net->fd, ssl_ctx, false) != 0) {
		snprintf(err, err_size, "the secure connection could not be started");
		return -1;
	}

	net->tls = 1;
	ssl_ops->set_peer_cn(&net->ssl, net->host);

	if (wait_for(net, is_connected, MAILNET_REPLY_MS, "the secure connection") != 0) {
		snprintf(err, err_size, "%s", net->err);
		return -1;
	}

	trace("-", "TLS is up and the server certificate passed the check");
	return 0;
}

/* Wait for the socket to be readable or writable. Returns 1 when ready, 0 on timeout, -1 on error. */
static int wait_fd(int fd, short events, long long deadline)
{
	struct pollfd pfd;
	int rc;

	for (;;) {
		long long left = deadline - now_ms();

		if (left <= 0) {
			return 0;
		}

		pfd.fd = fd;
		pfd.events = events;
		pfd.revents = 0;
		rc = poll(&pfd, 1, (int)left);

		if (rc < 0 && errno == EINTR) {
			continue;
		}

		if (rc < 0) {
			return -1;
		}

		if (rc == 0) {
			return 0;
		}

		return 1;
	}
}

static int connect_one(const struct addrinfo *ai, long long deadline)
{
	int fd;
	int soerr = 0;
	socklen_t len = sizeof(soerr);

	fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);

	if (fd < 0) {
		return -1;
	}

	if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
		return fd;
	}

	if (errno != EINPROGRESS) {
		close(fd);
		return -1;
	}

	if (wait_fd(fd, POLLOUT, deadline) != 1) {
		close(fd);
		return -2;
	}

	if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len) != 0 || soerr != 0) {
		close(fd);
		return -1;
	}

	return fd;
}

static int address_usable(const struct addrinfo *ai)
{
	if (ai->ai_family == AF_INET) {
		return ((const struct sockaddr_in *)ai->ai_addr)->sin_addr.s_addr != 0;
	}

	if (ai->ai_family == AF_INET6) {
		return !IN6_IS_ADDR_UNSPECIFIED(&((const struct sockaddr_in6 *)ai->ai_addr)->sin6_addr);
	}

	return 0;
}

struct mailnet *mailnet_connect(const char *host, int port, int implicit_tls, char *err, size_t err_size)
{
	struct addrinfo hints;
	struct addrinfo *found = NULL;
	struct addrinfo *ai;
	struct mailnet *net;
	char port_text[16];
	long long deadline;
	int fd = -1;
	int timed_out = 0;
	int flags;
	int rc;

	err[0] = '\0';

	if (host == NULL || host[0] == '\0' || strlen(host) >= sizeof(net->host) || port <= 0 || port > 65535) {
		snprintf(err, err_size, "no server, or the server or port is not valid");
		return NULL;
	}

	// Never connect for a password exchange without TLS
	if (implicit_tls && !mailnet_tls_available()) {
		snprintf(err, err_size, "email needs libustream-mbedtls (or -openssl or -wolfssl) and ca-bundle");
		return NULL;
	}

	snprintf(port_text, sizeof(port_text), "%d", port);
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	rc = getaddrinfo(host, port_text, &hints, &found);

	if (rc != 0) {
		snprintf(err, err_size, "name lookup failed for %s (%s)", host, gai_strerror(rc));
		return NULL;
	}

	deadline = now_ms() + MAILNET_CONNECT_MS;

	for (ai = found; ai != NULL && fd < 0; ai = ai->ai_next) {
		if (!address_usable(ai)) {
			continue;
		}

		fd = connect_one(ai, deadline);

		if (fd == -2) {
			timed_out = 1;
			fd = -1;
		}
	}

	freeaddrinfo(found);

	if (fd < 0) {
		if (timed_out) {
			snprintf(err, err_size, "the connection to %s port %d timed out", host, port);
		} else {
			snprintf(err, err_size, "the connection to %s port %d failed", host, port);
		}

		return NULL;
	}

	// The plain part of a connection is read and written with poll timeouts
	flags = fcntl(fd, F_GETFL, 0);

	if (flags >= 0) {
		fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
	}

	net = calloc(1, sizeof(*net));

	if (net == NULL) {
		close(fd);
		snprintf(err, err_size, "out of memory");
		return NULL;
	}

	net->fd = fd;
	snprintf(net->host, sizeof(net->host), "%s", host);
	trace("-", "connected");

	if (implicit_tls && tls_start(net, err, err_size) != 0) {
		mailnet_close(net);
		return NULL;
	}

	return net;
}

int mailnet_tls_up(const struct mailnet *net)
{
	return net != NULL && net->tls && net->connected;
}

void mailnet_close(struct mailnet *net)
{
	if (net == NULL) {
		return;
	}

	if (net->tls) {
		ustream_free(&net->ssl.stream);
	}

	if (net->fd >= 0) {
		close(net->fd);
	}

	free(net);
}

static int plain_read_line(struct mailnet *net, char *buf, size_t size, char *err, size_t err_size)
{
	long long deadline = now_ms() + MAILNET_REPLY_MS;
	size_t used = 0;
	char c;
	ssize_t got;
	int ready;

	for (;;) {
		ready = wait_fd(net->fd, POLLIN, deadline);

		if (ready == 0) {
			snprintf(err, err_size, "timed out waiting for the server");
			return -1;
		}

		if (ready < 0) {
			snprintf(err, err_size, "the connection failed");
			return -1;
		}

		got = recv(net->fd, &c, 1, 0);

		if (got < 0 && errno == EINTR) {
			continue;
		}

		if (got <= 0) {
			snprintf(err, err_size, "the server closed the connection");
			return -1;
		}

		if (c == '\n') {
			break;
		}

		if (used + 1 >= size) {
			snprintf(err, err_size, "a reply line from the server is too long");
			return -1;
		}

		buf[used] = c;
		used++;
	}

	if (used > 0 && buf[used - 1] == '\r') {
		used--;
	}

	buf[used] = '\0';
	return 0;
}

static int tls_read_line(struct mailnet *net, char *buf, size_t size, char *err, size_t err_size)
{
	long long deadline = now_ms() + MAILNET_REPLY_MS;

	for (;;) {
		int len = 0;
		char *data = ustream_get_read_buf(&net->ssl.stream, &len);
		char *nl = NULL;

		if (data != NULL && len > 0) {
			nl = memchr(data, '\n', (size_t)len);
		}

		if (nl != NULL) {
			size_t line_len = (size_t)(nl - data);
			size_t copy = line_len;

			if (line_len + 1 > size) {
				snprintf(err, err_size, "a reply line from the server is too long");
				return -1;
			}

			if (copy > 0 && data[copy - 1] == '\r') {
				copy--;
			}

			memcpy(buf, data, copy);
			buf[copy] = '\0';
			ustream_consume(&net->ssl.stream, (int)line_len + 1);
			return 0;
		}

		if ((size_t)len >= size) {
			snprintf(err, err_size, "a reply line from the server is too long");
			return -1;
		}

		if (net->failed) {
			snprintf(err, err_size, "%s", net->err);
			return -1;
		}

		if (net->eof) {
			snprintf(err, err_size, "the server closed the connection");
			return -1;
		}

		if (now_ms() >= deadline) {
			snprintf(err, err_size, "timed out waiting for the server");
			return -1;
		}

		uloop_run_timeout(MAILNET_SLICE_MS);
	}
}

static int io_read_line(void *ctx, char *buf, size_t size, char *err, size_t err_size)
{
	struct mailnet *net = ctx;
	int rc;

	if (net->tls) {
		rc = tls_read_line(net, buf, size, err, err_size);
	} else {
		rc = plain_read_line(net, buf, size, err, err_size);
	}

	if (rc == 0) {
		trace("<", buf);
	}

	return rc;
}

static int plain_write(struct mailnet *net, const char *data, size_t len)
{
	long long deadline = now_ms() + MAILNET_REPLY_MS;
	size_t done = 0;
	ssize_t sent;

	while (done < len) {
		if (wait_fd(net->fd, POLLOUT, deadline) != 1) {
			return -1;
		}

		sent = send(net->fd, data + done, len - done, MSG_NOSIGNAL);

		if (sent < 0 && errno == EINTR) {
			continue;
		}

		if (sent <= 0) {
			return -1;
		}

		done += (size_t)sent;
	}

	return 0;
}

static int tls_write(struct mailnet *net, const char *data, size_t len)
{
	if (net->failed || net->eof) {
		return -1;
	}

	if (ustream_write(&net->ssl.stream, data, (int)len, false) < 0) {
		return -1;
	}

	return wait_for(net, write_done, MAILNET_REPLY_MS, "the server to take the data");
}

static int io_write_raw(void *ctx, const char *data, size_t len)
{
	struct mailnet *net = ctx;

	if (net->tls) {
		return tls_write(net, data, len);
	}

	return plain_write(net, data, len);
}

static int io_write_line(void *ctx, const char *line, const char *shown)
{
	size_t len = strlen(line);
	char *buf;
	int rc;

	trace(">", shown != NULL ? shown : line);
	buf = malloc(len + 3);

	if (buf == NULL) {
		return -1;
	}

	memcpy(buf, line, len);
	buf[len] = '\r';
	buf[len + 1] = '\n';
	buf[len + 2] = '\0';
	rc = io_write_raw(ctx, buf, len + 2);
	free(buf);
	return rc;
}

static int io_starttls(void *ctx, char *err, size_t err_size)
{
	struct mailnet *net = ctx;

	if (net->tls) {
		snprintf(err, err_size, "TLS is already up");
		return -1;
	}

	return tls_start(net, err, err_size);
}

void mailnet_io(struct mailnet *net, struct mailio *io)
{
	io->read_line = io_read_line;
	io->write_line = io_write_line;
	io->write_raw = io_write_raw;
	io->starttls = io_starttls;
	io->ctx = net;
}
