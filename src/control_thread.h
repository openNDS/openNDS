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

/** @file control_thread.h
    @brief opennds monitoring thread
    @author Copyright (C) 2004 Alexandre Carmel-Veilleux <acv@acv.ca>
    @author Copyright (C) 2015-2026 Modifications and additions by BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _CONTROL_THREAD_H_
#define _CONTROL_THREAD_H_

/** @brief Listen for opennds control messages on a unix domain socket */
void *thread_control(void *arg);

/** @brief Authenticate a client as "ndsctl auth" does
 *
 * arg is the ndsctl auth argument: "mac|ip|token|rhid,sessiontimeout,
 * uploadrate,downloadrate,uploadquota,downloadquota,custom,idletimeout".
 * Every field after the first is optional. Returns 0 if the client was
 * authenticated, -1 if not.
 */
int control_auth_request(const char *arg);

/** @brief control_auth_request() for a client in a FAS auth list (level 3 polls)
 *
 * When the custom string holds an email address (emailaddress=), the login first gets the email
 * checks of the built-in login (email_fas_check()), and with email_enable 1 a successful login
 * queues the welcome email in the lang= language. refused gets 0, the PAGES_LOGIN_ reason when
 * the email checks refused the login, or FASAPI_REFUSED_BINAUTH when BinAuth refused it, and
 * attempts_left the blocked attempts left before the device is blacklisted (0 for a BinAuth
 * refusal, which is not counted). Returns 0 if the client was authenticated, -1 if not.
 */
int control_fas_auth_request(const char *arg, int *refused, int *attempts_left);

#endif
