<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * End-to-end interop: the openNDS router library (enrol_cli, built from
 * openNDS src/lib/enrol.c) against this FAS under php -S. Every router
 * request body is made by the C library and every FAS reply is parsed,
 * checked and unwrapped by it. Only the admin's clicks and the level 3
 * poll's v11 authmac (fasapi, not enrolment) are made here.
 *
 *   php run-interop.php <base url> <private dir> <enrol_cli> <state dir>
 */
require dirname(__DIR__) . '/lib.php';
[, $base, $priv, $cli, $state] = $argv;

$router = function (string ...$args) use ($cli, $state): string {
	exec(escapeshellarg($cli) . ' ' . escapeshellarg($state) . ' ' . implode(' ', array_map('escapeshellarg', $args)) . ' 2>&1', $out, $rc);
	return trim(implode("\n", $out)) . ($rc ? " [exit $rc]" : '');
};
/* POST the body exactly as the C library made it, as the router's FAS thread would */
$post = function (string $path, string $body) use ($base): array {
	$ctx = stream_context_create(['http' => ['method' => 'POST', 'ignore_errors' => true, 'timeout' => 10,
		'header' => "Content-Type: application/x-www-form-urlencoded\r\nUser-Agent: openNDS(enrol;NDS:12.0.0;)\r\n", 'content' => $body]]);
	$text = (string)@file_get_contents($base . $path, false, $ctx);
	$status = preg_match('#^HTTP/\S+ (\d+)#', $http_response_header[0] ?? '', $m) ? (int)$m[1] : 0;
	return [$status, rtrim($text, "\r\n")];
};
/* One router step: body from C, reply into C. Waits out "busy" as the router does. */
$step = function (string $action, string $path = '/enrol.php') use ($router, $post): array {
	for ($i = 0; $i < 5; $i++) {
		[$st, $text] = $post($path, $router('body', $action));
		$seen = $router('reply', $action, $text);
		if (strncmp($seen, 'busy ', 5) !== 0) {
			return [$st, $text, $seen];
		}
		sleep(min(10, (int)substr($seen, 5)));
	}
	return [$st, $text, $seen];
};

$c = new TClient($base);
$name = rawurlencode('Interop Cafe Node:020000007001 ');
echo "Interop: openNDS router library vs this FAS at $base\n";

// --- Admin: credentials.php and first login
$guard = "<?php if (!defined('OPENNDS_FAS')) { http_response_code(404); exit; }";
file_put_contents("$priv/credentials.php", "$guard\nreturn [['username' => 'rob', 'email' => 'rob@fas.test', 'password' => 'correct horse battery staple']];\n");
$r = $c->get('/admin.php');
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'login', 'username' => 'rob', 'password' => 'correct horse battery staple']);
$files = glob("$priv/data/outbox/*.eml.php");
$code = preg_match('/^\s+(\d{4} \d{4})\s*$/m', (string)@file_get_contents(end($files)), $m) ? $m[1] : '';
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'otp', 'code' => $code]);
t_ok(strpos($r['body'], 'Requests waiting') !== false, 'admin logged in (credentials.php, emailed code)');
$cfg = require "$priv/config.php";
$master = explode("\n", (string)file_get_contents($cfg['key_dir'] . '/master.key.php'))[1] ?? '';
$want_key = function (string $gh, int $gen) use ($master): string {
	$ikm = hash_pbkdf2('sha256', $master, 'opennds/12 faskey pbkdf2', 50000, 32, true);
	return bin2hex(hash_hkdf('sha256', $ikm, 32, "opennds/12 fas $gh:$gen", 'opennds/12 faskey salt'));
};

// --- Join request, made by the C library
$gh = $router('new', $name, '02:00:00:00:70:01', '192.168.50.1:2050', 'OpenWrt', 'GL.iNet GL-MT3000', '12.0.0');
t_ok($gh === hash('sha256', $name), 'C: gateway hash = sha256(url-encoded gateway name)');
[$st, $text, $seen] = $step('request');
t_ok($st === 200 && preg_match('/^received code=(\d{4} \d{4})$/', $seen, $mm) === 1, "request: HTTP $st \"$text\" -> C: $seen");
$shown = $router('code');
t_ok($shown === 'Pairing code: ' . $mm[1], "waiting page line from C: \"$shown\"");
[$st, $text, $seen] = $step('poll');
t_ok($st === 200 && $seen === 'pending', "poll: \"$text\" -> C: $seen");

// --- The operator types the code from the waiting page
$r = $c->get('/admin.php?p=requests');
t_ok(strpos($r['body'], 'Interop Cafe Node:020000007001') !== false && strpos($r['body'], 'GL.iNet GL-MT3000') !== false && strpos($r['body'], '02:00:00:00:70:01') !== false,
	'request listed with the name, model and MAC the C library sent');
t_ok(strpos($r['body'], $mm[1]) === false, 'the code is not on the admin page');
preg_match('/name="request_id" value="([0-9a-f]{32})"/', $r['body'], $rid);
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'approve', 'request_id' => $rid[1], 'code' => $mm[1]]);
t_ok(strpos($r['body'], 'Approved') !== false, 'approved with the code as shown ("dddd dddd")');

// --- Pickup, unwrap, confirm, status
[$st, $text, $seen] = $step('poll');
t_ok($st === 200 && $seen === 'approved key=' . $want_key($gh, 1), 'poll: approved; C unwraps the 64-hex router key = HKDF(ikm, gh:1)');
$k1 = $router('key');
[$st, $text, $seen] = $step('confirm');
t_ok($st === 200 && $seen === 'ack', "confirm (signed by C): \"$text\" -> C: $seen");
[$st, $text, $seen] = $step('status');
t_ok($st === 200 && $seen === 'ok signed-ok', "status (signed by C, fresh nonce): \"" . substr($text, 0, 12) . "…\" -> C: $seen");

// --- E12: the same requests at the FAS url (a FAS script with opennds_enrol_dispatch())
[$st, $text, $seen] = $step('status', '/fas-poll-stub.php');
t_ok($st === 200 && $seen === 'ok signed-ok', "status sent to the FAS url (E12): C: $seen");

// --- Level 3 poll with the enrolled key (v11 authmac, as fasapi signs it)
$l3 = function () use ($c, $gh, $router): array {
	$k = $router('key');
	$p = base64_encode('none');
	return (new TClient($c->base))->req('POST', '/fas-poll-stub.php', ['auth_get' => 'view', 'gatewayhash' => $gh, 'payload' => $p,
		'authmac' => hash_hmac('sha256', "view\n$gh\n$p", $k)]);
};
$p = $l3();
t_ok($p['status'] === 200 && trim($p['body']) === '*' && $router('pollcheck', trim($p['body'])) === 'not-disabled', 'level 3 poll accepted; C: not disabled');

// --- Disable: signed "disabled" on the poll and on status
$r = $c->get('/admin.php?p=routers');
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'disable', 'gatewayhash' => $gh, 'reason' => 'interop']);
$p = $l3();
t_ok($p['status'] === 200 && $router('pollcheck', trim($p['body'])) === 'disabled signed-ok', 'level 3 poll of a disabled router: HTTP 200 "disabled <sig>"; C: sig right');
sleep(5);
[$st, $text, $seen] = $step('status');
t_ok($seen === 'disabled signed-ok', "status: C: $seen");
[$st, $text] = $post('/fas-poll-stub.php', 'auth_get=view&gatewayhash=' . str_repeat('e', 64) . '&payload=bm9uZQ%3D%3D&authmac=' . str_repeat('0', 64));
t_ok($st === 403 && $router('reply', 'poll', $text) === 'invalid', "poll for an unknown gateway hash: HTTP $st \"$text\" (C: invalid; a non-2xx never drops the key)");

// --- Re-approve: a new request (new key pair, new code), generation 2
$router('new', $name, '020000007001', '192.168.50.1:2050', 'OpenWrt', 'GL.iNet GL-MT3000', '12.0.0');
[$st, $text, $seen] = $step('request');
t_ok(preg_match('/^received code=(\d{4} \d{4})$/', $seen, $mm) === 1, "new request after disable: C: $seen");
$r = $c->get('/admin.php?p=requests');
preg_match('/name="request_id" value="([0-9a-f]{32})"/', $r['body'], $rid);
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'approve', 'request_id' => $rid[1], 'code' => str_replace(' ', '', $mm[1])]);
t_ok(strpos($r['body'], 'Approved') !== false, 're-approved (code typed without the space)');
sleep(5);
[$st, $text, $seen] = $step('poll');
t_ok($seen === 'approved key=' . $want_key($gh, 2) && $router('key') !== $k1, 'C unwraps a fresh key = HKDF(ikm, gh:2)');
[$st, $text, $seen] = $step('confirm');
t_ok($seen === 'ack', "confirm with the new key: C: $seen");
sleep(5);
[$st, $text, $seen] = $step('status');
t_ok($seen === 'ok signed-ok', "status: C: $seen");

// --- busy N: two status requests at once
[, $t1] = $post('/enrol.php', $router('body', 'status'));
[, $t2] = $post('/enrol.php', $router('body', 'status'));
t_ok($router('reply', 'status', $t2) === 'busy 10', "a second status within 5 s: \"$t2\" -> C: busy 10");

// --- Forget the router: signed "unknown"
$r = $c->get('/admin.php?p=routers');
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'disable', 'gatewayhash' => $gh, 'reason' => '']);
$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'delete', 'gatewayhash' => $gh]);
sleep(5);
[$st, $text, $seen] = $step('status');
t_ok($seen === 'unknown signed-ok', "status of a deleted router: C: $seen");

t_done();
