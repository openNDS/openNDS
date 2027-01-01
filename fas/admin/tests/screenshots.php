<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * Make a demo state and render the admin pages to static HTML, for
 * screenshots (see make-screenshots.sh). Uses the real page code with a
 * stand-in session; nothing here is used by the app.
 *   php screenshots.php <out dir> <private dir>
 */
[, $out, $priv] = $argv;
define('OPENNDS_FAS_PRIVATE', $priv);
require __DIR__ . '/lib.php';
require OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';
require OPENNDS_FAS_PRIVATE . '/lib/view.php';
require OPENNDS_FAS_PRIVATE . '/lib/app.php';
$_SERVER['DOCUMENT_ROOT'] = $out;
$_SERVER['REMOTE_ADDR'] = '203.0.113.10';
$_SERVER['HTTPS'] = 'on';
$_SESSION = ['fas_csrf' => str_repeat('c', 64)];

// Setup pages: no credentials.php yet, then a plain password PHP cannot remove
$cred = "$priv/credentials.php";
$setup = [];
fas_credentials(true);
$setup['setup'] = fas_page_setup();
file_put_contents($cred, FAS_CRED_GUARD . "\nreturn [['username' => 'rob', 'email' => 'rob@blue-wave.net', 'password' => 'correct horse battery staple']];\n");
chmod($cred, 0400);
chmod($priv, 0500);
fas_credentials(true);
$setup['setup-warning'] = fas_page_login();
chmod($priv, 0700);
chmod($cred, 0600);
fas_credentials(true);   // now writable: hashed at once
unset($_SESSION['fas_flash']);

fas_after_login('rob');
unset($_SESSION['fas_flash']);
fas_store()->put('meta', 'exposure', ['level' => 'ok', 'text' => 'The master key and the data are outside the web root.', 'detail' => [], 't' => time()]);

$mk = function (string $name, string $mac, string $ip, string $host = 'OpenWrt', string $model = 'GL.iNet GL-MT3000') {
	$r = new TRouter($name, $mac);
	$req = $r->newRequest();
	$p = fas_parse_payload($req['payload']);
	$p['hostname'] = rawurlencode($host);
	$p['model'] = rawurlencode($model);
	$req['payload'] = TRouter::payload($p);
	[, $line] = fas_enrol_handle($req, $ip);
	$r->nonce = substr($line, 9);
	return $r;
};

// Working and disabled routers
foreach ([['Harbour Cafe', '0200000050a1', '198.51.100.21'], ['Harbour Cafe', '0200000050a2', '198.51.100.22'], ['Library Floor 2', '0200000051b3', '198.51.100.40']] as $i => [$n, $m, $ip]) {
	$r = $mk($n, $m, $ip);
	fas_action_approve($r->rid, $r->pairingCode(), 'rob');
	$req = fas_store()->get('requests', $r->rid);
	$r->unwrap($req['wrapped_reply']);
	fas_enrol_handle($r->confirm(), $ip);
	[$st] = $r->status();
	fas_enrol_handle($st, $ip);
}
$last = $r;
fas_action_disable($last->gh, 'Router reported stolen', 'rob');

// Waiting requests: a new one, a second one from the same router, one for a working router
$a = $mk('Town Hall', '020000005204', '198.51.100.60', 'townhall-ap1', 'Raspberry Pi 4 Model B');
fas_action_approve($a->rid, '1234 5678', 'rob');
$b = $mk('Town Hall', '020000005204', '192.0.2.99', 'OpenWrt', '');
$c = $mk('Harbour Cafe', '0200000050a1', '192.0.2.77');
$_SESSION['fas_user'] = 'rob';
$_SESSION['fas_flash'] = ['ok', 'Approved. The router picks up its key at its next poll.'];

$pages = [
	'requests' => fas_page_requests(fas_banners()),
	'routers' => fas_page_routers(fas_banners(), 3),
	'audit' => fas_page_audit(fas_banners(), 3, 0),
	'key' => fas_page_key(fas_banners(), 3),
	'check' => fas_page_check(fas_banners(), 3),
];
$_SESSION = ['fas_csrf' => str_repeat('c', 64)];
$pages['login'] = fas_page_login();
$pages += $setup;
$pages['otp'] = fas_page_otp('We have emailed a sign-in code to r…@blue-wave.net.');
foreach ($pages as $name => $html) {
	file_put_contents("$out/$name.html", $html);
}
echo "rendered " . implode(', ', array_keys($pages)) . "\n";
