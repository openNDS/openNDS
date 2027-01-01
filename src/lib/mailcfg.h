/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailcfg.h
    @brief The mail server settings and passwords: the UCI file /etc/config/opennds_email
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

      config smtp 'smtp'
          option host 'smtp.example.org'
          option port '465'
          option tls 'implicit'          # implicit (465) or starttls (587). There is no "none".
          option user 'portal@example.org'
          option password '********'
          option from 'portal@example.org'

      config imap 'imap'
          option host 'imap.example.org'    # if missing, the smtp host is used
          option port '993'
          option tls 'implicit'          # implicit (993) or starttls (143)
          option folder 'INBOX'
          # option user and option password: if missing, the smtp values are used

    The file is kept apart from /etc/config/opennds, which is often shown with "uci show", and
    should have mode 600. It is read by the email helper process when it needs it, and by the daemon
    only to see which sections are there. Passwords are never logged or shown.
*/

#ifndef _NDS_MAILCFG_H_
#define _NDS_MAILCFG_H_

#include <stddef.h>

#define MAILCFG_PACKAGE "opennds_email"
#define MAILCFG_PATH "/etc/config/opennds_email"

struct mailcfg_server {
	int section;		/**< 1 if the file has a section of this type, usable or not */
	int present;		/**< 1 if the section has a host (its own, or for imap the smtp host) and is usable */
	char host[256];
	int port;
	int starttls;		/**< 0: TLS at once (465, 993); 1: STARTTLS (587, 143) */
	char user[256];
	char password[256];
	char from[129];		/**< smtp only: the sender */
	char folder[128];	/**< imap only */
};

struct mailcfg {
	struct mailcfg_server smtp;
	struct mailcfg_server imap;
};

/**
 * @brief Read the file (through libuci, package opennds_email)
 *
 * A section with a setting that is not good (port, tls, from) is not usable, and warn (if not NULL)
 * is called with the reason (never with a password). Returns 0 if the file was read (with or
 * without usable sections), -1 if there is no such file.
 */
int mailcfg_load(struct mailcfg *cfg, void (*warn)(const char *text));

/** @brief Wipe the passwords from memory */
void mailcfg_wipe(struct mailcfg *cfg);

/**
 * @brief Is the file readable by group or others?
 *
 * mode (if not NULL) gets the permission bits. Returns 1 if it is, 0 if not, -1 if there is no file.
 */
int mailcfg_mode_open(const char *path, unsigned int *mode);

#endif /* _NDS_MAILCFG_H_ */
