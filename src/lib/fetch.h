/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fetch.h
    @brief HTTP and HTTPS requests with libuclient
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This replaces uclient-fetch, wget and php-cli for requests to a FAS.
    libuclient runs on uloop, which has one event loop per process, so
    only one thread of a process may use these functions: in the daemon
    that is the FAS thread (src/fas.c).

    HTTPS uses libustream-ssl, loaded when it is first needed, as
    uclient-fetch does, and the certificate authorities in
    /etc/ssl/certs, files ending .crt (the ca-bundle package). The certificate of the
    server is always checked.
*/

#ifndef _NDS_FETCH_H_
#define _NDS_FETCH_H_

#include <stddef.h>

/** @brief Where the certificate authorities are read from */
#define FETCH_CA_GLOB "/etc/ssl/certs/*.crt"

/** @brief Set up uloop, once per process
 *
 * A program with threads calls this before it starts them, as libubus
 * (used by other threads) also sets up uloop. fetch_post() calls it too.
 * Returns 0 or -1.
 */
int fetch_init(void);

/** @brief POST a body to a URL and read the reply
 *
 * content_type is sent as the Content-Type header and user_agent as the
 * User-Agent header. The reply is copied into reply (always ended with a
 * NUL; a longer reply is cut). timeout_ms limits the whole request.
 *
 * Returns 0 if the server answered with a 2xx status. Otherwise returns -1
 * and puts a short reason in err. The reason says what went wrong:
 * "name lookup failed for <host> (...)" (or "name lookup for <host> gave only 0.0.0.0 or ::"),
 * "connection failed", "the secure connection failed: <what the TLS library said>",
 * "the server certificate failed the check: <why>" (for example it has expired, or is self signed;
 * it suggests installing ca-bundle only when no certificate authority is installed),
 * "timed out", or "HTTP 404".
 */
int fetch_post(const char *url, const char *user_agent, const char *content_type, const char *body,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size);

/** @brief GET a URL and read the reply
 *
 * The same as fetch_post(), with no body.
 */
int fetch_get(const char *url, const char *user_agent,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size);

/** @brief fetch_post(), and status gets the HTTP status (0 if no reply came) */
int fetch_post_status(const char *url, const char *user_agent, const char *content_type, const char *body,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size, int *status);

/** @brief fetch_get(), and status gets the HTTP status (0 if no reply came) */
int fetch_get_status(const char *url, const char *user_agent,
	char *reply, size_t reply_size, int timeout_ms, char *err, size_t err_size, int *status);

/** @brief Trust one more certificate authority (a PEM file), as well as ca-bundle. Returns 0 or -1. */
int fetch_add_ca(const char *path);

/**
 * @brief GET a URL into a file
 *
 * The reply is written to <path>.part, then renamed to path when it is
 * complete, so a failed download leaves the old file. A reply longer
 * than max_bytes fails. Returns 0 on success, -1 with err set.
 */
int fetch_to_file(const char *url, const char *user_agent, const char *path, size_t max_bytes,
	int timeout_ms, char *err, size_t err_size);

#endif /* _NDS_FETCH_H_ */
