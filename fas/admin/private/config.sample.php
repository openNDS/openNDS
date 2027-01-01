<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS enrolment and admin: settings.
 *
 * Copy this file to config.php in the same (private) folder and edit it.
 * Nothing secret lives here: no passwords and no keys.
 */

return [
	// Shown in the page header and in the sign-in email.
	'site_name' => 'openNDS FAS',

	// Where data (database, sessions, audit log, rate limits) is kept.
	// Must be writable by PHP and should be outside the web root.
	'data_dir' => __DIR__ . '/data',

	// Where the master key is kept. Outside the web root, please.
	// If it has to be inside the web root, the folder gets a deny-all
	// .htaccess and an index.php guard, the key file is wrapped in a
	// PHP exit guard, and the admin page tests it over HTTP at every login.
	'key_dir' => __DIR__ . '/keys',

	// Extra folders that a web server serves (eg cPanel addon domains
	// that live inside public_html). A key or data folder inside any of
	// these is treated as "inside the web root". DOCUMENT_ROOT is always
	// included.
	'extra_web_roots' => [],

	// 'auto' (SQLite if pdo_sqlite is there and data_dir is outside the
	// web root, else flat files), 'sqlite' or 'files'.
	'storage' => 'auto',

	// Sign-in email (second step). Use an address at your own domain, so
	// SPF and DKIM line up (see docs/email-deliverability.md).
	'mail_from' => 'fas@example.org',
	'mail_from_name' => 'openNDS FAS',
	// Envelope sender (Return-Path) passed to mail() as -f. Leave empty
	// if your host refuses the fifth mail() argument.
	'mail_envelope_from' => 'fas@example.org',
	// 'mail' (PHP mail()) or 'file' (write to data_dir/outbox; testing only).
	'mail_transport' => 'mail',

	// Times shown on the admin page.
	'timezone' => 'UTC',

	// Client address: REMOTE_ADDR, unless the request came from one of
	// these proxies (eg Cloudflare or a host's front proxy). Then the
	// last untrusted address in X-Forwarded-For is used.
	'trusted_proxies' => [],

	// Development only: allow plain http (eg php -S on 127.0.0.1).
	// Never set this on a real server.
	'dev_allow_http' => false,
];
