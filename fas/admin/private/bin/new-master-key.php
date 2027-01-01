<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: replace a lost (or leaked) master key.
 *   php bin/new-master-key.php --yes
 * Every router key changes: routers are refused, re-enrol by themselves
 * within about an hour (design note E7), and must each be approved again.
 * The old key file, if any, is kept as master.key.old-<time>.php.
 */
if (PHP_SAPI !== 'cli') {
	http_response_code(404);
	exit;
}
define('OPENNDS_FAS_PRIVATE', dirname(__DIR__));
require OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';

if (!in_array('--yes', $argv, true)) {
	fwrite(STDERR, "This makes a new master key. Every router must enrol and be approved again.\nRun again with --yes to go ahead.\n");
	exit(2);
}
$dir = fas_key_dir();
foreach (['master.key.php', 'master.key'] as $f) {
	if (is_file("$dir/$f")) {
		rename("$dir/$f", "$dir/master.key.old-" . date('Ymd-His') . '.php');
	}
}
fas_store()->del('meta', 'master');
fas_store()->del('meta', 'master_backup');
fas_store()->del('meta', 'keycheck');
$why = '';
if (!fas_master_create($why)) {
	fwrite(STDERR, "Failed: $why\n");
	exit(1);
}
$m = fas_master_load();
$fp = opennds_master_fingerprint($m);
fas_wipe($m);
fas_store()->put('meta', 'master', ['fingerprint' => $fp, 'created_at' => fas_now(), 'created_by' => 'cli']);
fas_audit('master_key_replaced', ['user' => 'cli', 'ip' => 'cli', 'detail' => "new fingerprint $fp"]);
echo "New master key made, fingerprint $fp. Download its backup once from the Master key page.\n";
echo "Delete the old key file(s) master.key.old-*.php when you no longer need them.\n";
