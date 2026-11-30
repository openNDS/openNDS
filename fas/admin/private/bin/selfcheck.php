<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: check this host from the command line.
 *   php bin/selfcheck.php
 * Exit status 0 if nothing must be fixed, 1 otherwise.
 */
if (PHP_SAPI !== 'cli') {
	http_response_code(404);
	exit;
}
define('OPENNDS_FAS_PRIVATE', dirname(__DIR__));
require OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';

$fail = 0;
foreach (fas_selfcheck(true) as [$lvl, $label, $detail]) {
	printf("%-5s %s%s\n", strtoupper($lvl), $label, $detail !== '' ? " — $detail" : '');
	$fail += $lvl === 'fail' ? 1 : 0;
}
echo "\nThe web exposure test runs on the admin page at every login (it needs the site's own address).\n";
exit($fail ? 1 : 0);
