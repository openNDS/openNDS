<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: expire old requests and purge old records.
 * This also happens by itself during normal use; a cron job is optional:
 *   17 * * * * php /home/me/opennds-fas-private/bin/housekeeping.php
 */
if (PHP_SAPI !== 'cli') {
	http_response_code(404);
	exit;
}
define('OPENNDS_FAS_PRIVATE', dirname(__DIR__));
require OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';
fas_housekeeping(true);
echo "Done.\n";
