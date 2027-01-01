<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * openNDS v12 remote name/email FAS: settings.
 *
 * Edit this file on the FAS server. It is read by fas-name-email.php.
 */

if (!defined("NDS_FAS")) {
	http_response_code(404);
	exit(0);
}

/*
 * The FAS key, when enrolment is not used.
 * This MUST be the same as faskey in the openNDS config of every router
 * that uses this FAS. Leave it empty when $enrol_private is set.
 */
$key = "";

/*
 * Enrolment (openNDS v12, fas_enrol 1 on the routers).
 * The folder of the FAS admin "private" files (fas/admin/private in the
 * openNDS source), outside the web root, eg "/home/you/opennds-fas-private".
 * Each router then has its own key and $key above is not used.
 * Leave it empty to use $key.
 */
$enrol_private = "";

/*
 * The same value as fasremotefqdn on the routers. A plain HTTP request is
 * redirected to https://<this name>/... Leave it empty to skip that redirect.
 */
$fasremotefqdn = "";

/*
 * Where this FAS keeps its queue of logins waiting for openNDS and its
 * log files. It must be writable by the web server and should not be
 * inside the web root. Empty is a folder in the system temporary folder.
 */
$data_dir = "";

/*
 * Languages, as in the openNDS config:
 * $language is the language used when the visitor has not chosen one and
 * the browser asks for none that is offered (openNDS option language).
 * $languages limits the languages offered, eg "en de fr" (openNDS option
 * languages). Empty offers every language in pages/lang.
 */
$language = "en";
$languages = "";

/*
 * The terms of service fill-ins, as the openNDS options terms_operator,
 * terms_email and terms_retention. Empty values show the gateway name,
 * "the network operator" and "90 days", in the page language.
 */
$terms_operator = "";
$terms_email = "";
$terms_retention = "";

/*
 * Session limits for each client logged in by this FAS. 0 means the
 * openNDS config value (or no limit).
 */
$sessionlength = 0;	// minutes
$uploadrate = 0;	// kbit/s
$downloadrate = 0;	// kbit/s
$uploadquota = 0;	// kB
$downloadquota = 0;	// kB
$idletimeout = 0;	// minutes (0 = the openNDS authidletimeout option)

/* How long the wait page waits for openNDS to let the client in, in seconds */
$wait_seconds = 30;
