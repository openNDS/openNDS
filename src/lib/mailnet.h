/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailnet.h
    @brief A TCP connection to a mail server, with TLS from libustream-ssl
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Used only by the short lived email helper process ("opennds email_job" and "opennds email_test"),
    never by the daemon. TLS uses libustream-ssl, loaded when first needed through
    uclient_new_ssl_context(), the same way src/lib/fetch.c does for HTTPS, so openNDS has no new
    dependency. The server certificate is always checked against the certificate authorities in
    /etc/ssl/certs (ca-bundle), with the host name. There is no plain text fall back.

    The helper has its own uloop. The first part of a STARTTLS connection is read and written on the
    socket a line at a time, so no data is waiting when TLS starts.
*/

#ifndef _NDS_MAILNET_H_
#define _NDS_MAILNET_H_

#include <stddef.h>

#include "mailio.h"

/** @brief Timeouts: TCP connect, and each reply from the server */
#define MAILNET_CONNECT_MS 10000
#define MAILNET_REPLY_MS 15000

/** @brief Where the certificate authorities are read from */
#define MAILNET_CA_GLOB "/etc/ssl/certs/*.crt"

struct mailnet;

/**
 * @brief Connect to host and port. With implicit_tls 1, start TLS at once and check the certificate.
 *
 * Returns the connection, or NULL with the reason in err.
 */
struct mailnet *mailnet_connect(const char *host, int port, int implicit_tls, char *err, size_t err_size);

/** @brief Fill in io so the SMTP and IMAP code can use the connection */
void mailnet_io(struct mailnet *net, struct mailio *io);

/** @brief Is TLS up on the connection? Returns 1 or 0. */
int mailnet_tls_up(const struct mailnet *net);

void mailnet_close(struct mailnet *net);

/** @brief Called with each line sent (">") and received ("<"), secrets already replaced by ***, or NULL for no trace */
void mailnet_set_trace(void (*trace)(const char *direction, const char *line));

/** @brief Is libustream-ssl there? Returns 1 or 0. */
int mailnet_tls_available(void);

/** @brief Tests only: read the certificate authorities from another pattern */
void mailnet_set_ca_glob(const char *pattern);
#endif /* _NDS_MAILNET_H_ */
