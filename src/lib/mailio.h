/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailio.h
    @brief The line reader and writer the SMTP and IMAP clients talk through
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    src/lib/mailnet.c gives one over a TCP connection with TLS. The host tests give a scripted one,
    so the SMTP and IMAP conversations are tested with no network.
*/

#ifndef _NDS_MAILIO_H_
#define _NDS_MAILIO_H_

#include <stddef.h>

/** @brief The longest SMTP reply line, and most IMAP lines (longer: the job fails) */
#define MAILIO_LINE_MAX 1000

/** @brief The longest IMAP SEARCH result line, which lists message numbers */
#define MAILIO_SEARCH_LINE_MAX 8192

struct mailio {
	/** Read one line, without its CR LF, into buf. A line that does not fit in size is an error.
	 *  Returns 0, or -1 with the reason in err (closed, timed out, line too long). */
	int (*read_line)(void *ctx, char *buf, size_t size, char *err, size_t err_size);

	/** Send a line and CR LF. shown is what a trace shows in its place ("AUTH PLAIN ***"), or
	 *  NULL to show the line itself. Returns 0 or -1. */
	int (*write_line)(void *ctx, const char *line, const char *shown);

	/** Send bytes as they are (the message after DATA). Not traced. Returns 0 or -1. */
	int (*write_raw)(void *ctx, const char *data, size_t len);

	/** Start TLS on the connection (after STARTTLS was accepted) and check the server
	 *  certificate. Returns 0, or -1 with the reason in err. */
	int (*starttls)(void *ctx, char *err, size_t err_size);

	void *ctx;
};

#endif /* _NDS_MAILIO_H_ */
