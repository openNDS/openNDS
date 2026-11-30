<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS enrolment and admin: load everything.
 * Included by public/admin.php, public/enrol.php, bin/*.php and
 * lib/fas_bridge.php, after OPENNDS_FAS_PRIVATE is defined.
 */

if (!defined('OPENNDS_FAS_PRIVATE')) {
	http_response_code(404);
	exit;
}
if (!defined('OPENNDS_FAS')) {
	define('OPENNDS_FAS', '12.0.0-admin.1');
}
if (PHP_VERSION_ID < 70400) {
	http_response_code(500);
	exit("openNDS FAS needs PHP 7.4 or later.\n");
}

ini_set('display_errors', '0');
ini_set('log_errors', '1');
ini_set('expose_php', '0');

require_once __DIR__ . '/util.php';
require_once __DIR__ . '/store.php';
require_once __DIR__ . '/audit.php';
require_once __DIR__ . '/crypto.php';
require_once __DIR__ . '/keyfile.php';
require_once __DIR__ . '/enrol_core.php';
require_once __DIR__ . '/mail.php';
require_once __DIR__ . '/auth.php';
require_once __DIR__ . '/credentials.php';
require_once __DIR__ . '/selfcheck.php';
