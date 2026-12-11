/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file imap.h
    @brief A small IMAP client: log in, search the mailbox, delete messages
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The mailbox is the record of the email features, as it was for the original BlueWave portal:
    bounces, and the "New Blocked Login" messages. Every string put into a command goes through
    imap_quote(), which allows printable ASCII only and escapes " and \, so a typed address can
    never change a command. The searches are built from fixed keywords and quoted strings only.
*/

#ifndef _NDS_IMAP_H_
#define _NDS_IMAP_H_

#include <stddef.h>
#include <time.h>

#include "mailio.h"

/** @brief The subject of the record of a blocked attempt, as the original portal wrote it */
#define IMAP_RECORD_SUBJECT "New Blocked Login"

/** @brief The most message numbers taken from one search */
#define IMAP_UIDS_MAX 1000

/* What the server said it can do */
#define IMAP_CAP_STARTTLS 1
#define IMAP_CAP_LOGINDISABLED 2
#define IMAP_CAP_AUTH_PLAIN 4
#define IMAP_CAP_UIDPLUS 8
#define IMAP_CAP_IMAP4REV1 16

/* The status of a tagged reply */
#define IMAP_OK 0
#define IMAP_NO 1
#define IMAP_BAD 2

struct imap_session {
	const struct mailio *io;
	unsigned int tag;
	int caps;
};

/**
 * @brief Make an IMAP quoted string: "text" with " and \ escaped by a backslash
 *
 * Only printable ASCII (0x20 to 0x7e) is allowed; anything else (control characters, CR, LF, NUL,
 * non-ASCII) is refused. Returns 0, or -1 if refused or out is too small.
 */
int imap_quote(const char *text, char *out, size_t out_size);

/** @brief The capabilities in a CAPABILITY list (the text after "CAPABILITY"), as IMAP_CAP_ bits */
int imap_caps(const char *list);

/**
 * @brief The status of a tagged reply line, if line is the reply to tag
 *
 * Returns IMAP_OK, IMAP_NO or IMAP_BAD, or -1 if the line is not tagged with tag.
 */
int imap_tagged_status(const char *line, const char *tag);

/**
 * @brief Add the numbers of a "* SEARCH 4 9 12" line to uids (count is how many it holds)
 *
 * Returns 1 if the line is a SEARCH line, 0 if not, -1 if it is not well formed.
 */
int imap_parse_search(const char *line, unsigned long *uids, int max, int *count);

/**
 * @brief Search criteria for a bounce of address
 *
 * OR FROM "postmaster" OR FROM "mailer-daemon" FROM "mail delivery" BODY "<address>", with
 * HEADER Content-Type "delivery-status" added when confirmed is 1. Returns 0 or -1.
 */
int imap_bounce_criteria(const char *address, int confirmed, char *out, size_t out_size);

/** @brief Search criteria for the records of a blocked address: SUBJECT "New Blocked Login" BODY "Email: <address>". Returns 0 or -1. */
int imap_record_email_criteria(const char *address, char *out, size_t out_size);

/** @brief Search criteria for the records of a MAC address: SUBJECT "New Blocked Login" BODY "MAC Address: <mac>". Returns 0 or -1. */
int imap_record_mac_criteria(const char *mac, char *out, size_t out_size);

/**
 * @brief Search criteria for housekeeping: records and bounces that arrived before
 * days_old days ago and in the window_days before that. Returns 0 or -1.
 */
int imap_housekeeping_criteria(time_t now, int days_old, int window_days, char *out, size_t out_size);

/** @brief A message number set "4,9,12" of uids[start] to the end, as long as it fits. Returns how many were put in. */
int imap_uid_set(const unsigned long *uids, int start, int count, char *out, size_t out_size);

/**
 * @brief Start a session on a connection that is up: greeting, STARTTLS if starttls, then log in
 * (LOGIN with quoted strings, or AUTHENTICATE PLAIN if LOGIN is disabled), then SELECT folder.
 *
 * The password is never traced. Returns 0, or -1 with the reason in err.
 */
int imap_open(struct imap_session *s, const struct mailio *io, int starttls, const char *user, const char *password, const char *folder, char *err, size_t err_size);

/** @brief UID SEARCH criteria. The numbers found go into uids. Returns 0, or -1 with the reason in err. */
int imap_search(struct imap_session *s, const char *criteria, unsigned long *uids, int max, int *count, char *err, size_t err_size);

/**
 * @brief Flag messages \Deleted, then expunge just those if the server has UIDPLUS
 *
 * Without UIDPLUS the messages are only flagged, so nothing else is removed. expunged is set to 1
 * if they were expunged. Returns 0, or -1 with the reason in err.
 */
int imap_delete(struct imap_session *s, const unsigned long *uids, int count, int *expunged, char *err, size_t err_size);

/** @brief LOGOUT. Errors do not matter. */
void imap_logout(struct imap_session *s);

#endif /* _NDS_IMAP_H_ */
