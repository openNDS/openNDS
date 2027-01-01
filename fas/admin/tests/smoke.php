<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * Smoke test against a running `php -S` (see run-tests.sh):
 * first login, emailed code (file outbox), join request, approve, key
 * pickup, confirm, status, disable, re-enable, re-approval with a fresh
 * key, delete, the backup download, limits and the security headers.
 *
 *   php smoke.php <base url of the fas folder> <private dir> <docroot> <expect: outside|inside>
 */
require __DIR__ . '/lib.php';

[, $base, $priv, $docroot, $expect] = $argv;
$c = new TClient($base);
$enrol = function (array $form) use ($base): array {
	$r = (new TClient($base))->req('POST', '/enrol.php', $form);
	$r['line'] = trim($r['body']);
	return $r;
};
/* Retry while the FAS says busy 10 (polls are limited to one per 5 s) */
$enrol_wait = function (array $form) use ($enrol): array {
	for ($i = 0; $i < 4; $i++) {
		$r = $enrol($form);
		if ($r['line'] !== 'busy 10') {
			return $r;
		}
		sleep(5);
	}
	return $r;
};
$outbox_code = function () use ($priv): ?string {
	$files = glob("$priv/data/outbox/*.eml.php");
	sort($files);
	$s = $files ? file_get_contents(end($files)) : '';
	return preg_match('/^\s+(\d{4} \d{4})\s*$/m', $s, $m) ? $m[1] : null;
};
$cfg = require "$priv/config.php";
$master = function () use ($cfg): string {
	$s = file_get_contents($cfg['key_dir'] . '/master.key.php');
	return explode("\n", $s)[1];
};
$derive = function (string $m, string $gh, int $gen): string {
	$ikm = hash_pbkdf2('sha256', $m, 'opennds/12 faskey pbkdf2', 50000, 32, true);
	return bin2hex(hash_hkdf('sha256', $ikm, 32, 'opennds/12 fas ' . $gh . ':' . $gen, 'opennds/12 faskey salt'));
};

echo "Smoke test: $base (storage: {$cfg['storage']}, key folder $expect the web root)\n";

// --- First start: no admin, no default login
$r = $c->get('/admin.php');
t_ok($r['status'] === 200 && strpos($r['body'], 'No admin users yet') !== false, 'fresh install shows setup, no default login');
$h = $r['headers'];
t_ok(strpos($h['content-security-policy'][0] ?? '', "default-src 'none'") !== false, 'CSP header');
t_ok(($h['x-frame-options'][0] ?? '') === 'DENY' && ($h['referrer-policy'][0] ?? '') === 'no-referrer' && strpos($h['cache-control'][0] ?? '', 'no-store') !== false, 'X-Frame-Options, Referrer-Policy, Cache-Control');
t_ok(strpos($h['set-cookie'][0] ?? '', 'HttpOnly') !== false && stripos($h['set-cookie'][0] ?? '', 'SameSite=Strict') !== false, 'session cookie is HttpOnly and SameSite=Strict');
t_ok(strpos($r['body'], '<script') === false, 'no JavaScript');

// --- First admin: credentials.php, edited before upload (no setup token, no CLI)
$cred = "$priv/credentials.php";
$guard = "<?php if (!defined('OPENNDS_FAS')) { http_response_code(404); exit; }";
$cred_put = function (array $entries, int $mode = 0600) use ($cred, $guard): void {
	@chmod($cred, 0600);
	$s = "$guard\n// uploaded by the operator\nreturn [\n";
	foreach ($entries as $e) {
		$s .= "\t[";
		foreach ($e as $k => $v) {
			$s .= var_export($k, true) . ' => ' . var_export($v, true) . ', ';
		}
		$s .= "],\n";
	}
	file_put_contents($cred, $s . "];\n");
	chmod($cred, $mode);
	clearstatcache();
};
t_ok(strpos($r['body'], 'Setup is not complete') !== false && strpos($r['body'], 'credentials.php is missing') !== false, 'setup warning: no credentials.php');
t_ok(strpos($r['body'], 'name="token"') === false && strpos($r['body'], 'setup-token') === false, 'no setup token');
t_ok(!is_file("$priv/bin/add-admin.php"), 'no command line tool for admins');

// The hash form (only while setup is incomplete)
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'make_hash', 'password' => 'short', 'password2' => 'short']);
t_ok(strpos($r['body'], 'at least 12 characters') !== false, 'hash form: short password refused');
sleep(1);
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'make_hash', 'password' => 'correct horse battery staple', 'password2' => 'correct horse battery staple']);
$made_hash = preg_match("/'password_hash' =&gt; '([^']+)'/", $r['body'], $mh) ? html_entity_decode($mh[1], ENT_QUOTES | ENT_HTML5) : '';
t_ok($made_hash !== '' && password_verify('correct horse battery staple', $made_hash), 'hash form shows a hash of the password, ready to paste');
t_ok(strpos($r['body'], 'correct horse battery staple') === false, 'the hash page does not echo the password');

// Sample values, no guard line, a syntax error
copy(dirname(__DIR__) . '/private/credentials.sample.php', $cred);
$r = $c->get('/admin.php');
t_ok(strpos($r['body'], 'still the sample user name') !== false && strpos($r['body'], 'No admin users yet') !== false, 'credentials.sample.php as it is: refused, setup warning');
$cred_put([['username' => 'rob', 'email' => 'rob@example.org', 'password' => 'correct horse battery staple']]);
t_ok(strpos($c->get('/admin.php')['body'], 'still a sample address') !== false, 'a sample email domain is refused');
$cred_put([['username' => 'rob', 'password' => 'correct horse battery staple']]);
t_ok(strpos($c->get('/admin.php')['body'], 'an email address is required') !== false, 'the email is mandatory');
file_put_contents($cred, "<?php\nreturn [['username' => 'rob', 'email' => 'rob@fas.test', 'password' => 'correct horse battery staple']];\n");
t_ok(strpos($c->get('/admin.php')['body'], 'must start with the guard line') !== false, 'a file without the guard line is refused');
file_put_contents($cred, "$guard\nreturn [[ 'username' => 'rob' 'email' ]];\n");
t_ok(strpos($c->get('/admin.php')['body'], 'PHP syntax error') !== false, 'a syntax error is reported, not a blank page');

// Plain password, file not writable: every login refused until it is a hash
$cred_put([['username' => 'rob', 'email' => 'rob@fas.test', 'password' => 'correct horse battery staple']], 0400);
chmod($priv, 0500);
$r = $c->get('/admin.php');
t_ok(strpos($r['body'], 'PHP cannot rewrite the file') !== false && strpos($r['body'], 'Make a password hash') !== false, 'plain password that cannot be removed: clear error, and the hash form');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'login', 'username' => 'rob', 'password' => 'correct horse battery staple']);
t_ok(strpos($r['body'], 'Logins are refused until setup is complete') !== false, 'login refused while a plain password cannot be removed');
t_ok(strpos(file_get_contents($cred), "'password' =>") !== false, 'the read-only file was not changed');
// The operator pastes the hash from the form (file still read-only)
$cred_put([['username' => 'rob', 'email' => 'rob@fas.test', 'password_hash' => $made_hash]], 0400);
$r = $c->get('/admin.php');
t_ok(strpos($r['body'], 'Setup is not complete') === false && strpos($r['body'], 'Log in') !== false && strpos($r['body'], 'Make a password hash') === false, 'with the hash: setup complete, no warning, hash form gone');
chmod($priv, 0700);

// Plain password in a writable file: hashed and wiped at the first page load
$cred_put([['username' => 'rob', 'email' => 'rob@fas.test', 'password' => 'correct horse battery staple']]);
$r = $c->get('/admin.php');
$cf = file_get_contents($cred);
clearstatcache();
t_ok(strpos($cf, 'correct horse battery staple') === false && strpos($cf, "'password_hash' =>") !== false && strpos($cf, "'password' =>") === false, 'plain password replaced by its hash in credentials.php');
t_ok(strncmp($cf, $guard . "\n", strlen($guard) + 1) === 0 && (fileperms($cred) & 0777) === 0600, 'rewritten file keeps the guard line, mode 0600');
preg_match("/'password_hash' => '([^']+)'/", $cf, $mh);
t_ok(password_verify('correct horse battery staple', $mh[1] ?? ''), 'the stored hash is of the password');
t_ok(strpos($r['body'], 'Setup is not complete') === false, 'no setup warning once done');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'make_hash', 'password' => 'correct horse battery staple', 'password2' => 'correct horse battery staple']);
t_ok(strpos($r['body'], 'Setup is complete, so the hash form is off') !== false, 'hash form refused once setup is complete');

// --- Login, step 1
$r = $c->get('/admin.php');
t_ok(strpos($r['body'], 'Log in') !== false, 'login page');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['do' => 'login', 'username' => 'rob', 'password' => 'correct horse battery staple'], false);
t_ok($r['status'] === 400 && strpos($r['body'], 'Form expired') !== false, 'POST without CSRF token is refused');
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'login', 'username' => 'rob', 'password' => 'wrong password!!']);
t_ok(strpos($r['body'], 'Wrong user name or password') !== false, 'wrong password refused');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'login', 'username' => 'rob', 'password' => 'correct horse battery staple']);
t_ok(strpos($r['body'], 'Too many failed logins') !== false, 'an immediate retry is throttled (growing delay)');
sleep(3);
$csrf = t_csrf($r['body']);
$sid_before = $c->cookies['ondsfas'] ?? '';
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'login', 'username' => 'rob', 'password' => 'correct horse battery staple']);
t_ok(strpos($r['body'], 'Enter your sign-in code') !== false, 'password accepted, second step');
t_ok(($c->cookies['ondsfas'] ?? '') !== $sid_before, 'session id changed at login');
$code = $outbox_code();
t_ok($code !== null, "sign-in code emailed (mail stub): $code");
$eml = implode('', array_map('file_get_contents', glob("$priv/data/outbox/*.eml.php")));
t_ok(strpos($eml, 'From: openNDS FAS <fas@fas.test>') !== false && strpos($eml, 'Message-ID: <') !== false, 'email has From and Message-ID');

// --- Step 2
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'otp', 'code' => '0000 0000']);
t_ok(strpos($r['body'], 'Wrong or expired code') !== false, 'wrong code refused');
sleep(5);
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'otp', 'code' => $code]);
t_ok(strpos($r['body'], 'Requests waiting (0)') !== false, 'logged in: requests page');

t_ok(strpos($r['body'], 'A new master key has been made') !== false, 'master key made at first login');

// A bad second entry in credentials.php: warning on every page; the good admin carries on
$cf_ok = file_get_contents($cred);
file_put_contents($cred, str_replace("];\n", "\t['username' => 'portia', 'email' => 'portia@fas.test', 'password' => 'short'],\n];\n", $cf_ok));
$r = $c->get('/admin.php?p=routers');
t_ok(strpos($r['body'], 'Setup is not complete') !== false && strpos($r['body'], 'admin 2 (portia)') !== false && strpos($r['body'], 'Routers') !== false, 'a bad entry: setup warning on every page, logged-in admin carries on');
file_put_contents($cred, $cf_ok);
t_ok(strpos($c->get('/admin.php?p=routers')['body'], 'Setup is not complete') === false, 'fixed: the warning goes');
$kf = $cfg['key_dir'] . '/master.key.php';
t_ok(is_file($kf) && (fileperms($kf) & 0777) === 0400, 'master key file has mode 0400');
t_ok(preg_match('/^[0-9a-f]{64}$/', $master()) === 1, 'master key is 64 lowercase hex');
$kfile = file_get_contents($kf);
t_ok(preg_match('/^ikm=([0-9a-f]{64})$/m', $kfile, $km) === 1 && $km[1] === bin2hex(hash_pbkdf2('sha256', $master(), 'opennds/12 faskey pbkdf2', 50000, 32, true)), 'key file holds ikm = PBKDF2(master) (no PBKDF2 per poll)');
$ikm_hex = $km[1] ?? 'none';
t_ok(strpos($r['body'], $master()) === false, 'master key not on the page');
$csrf = t_csrf($r['body']);
$r2 = (new TClient($base))->get('/admin.php');
$r3 = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'otp', 'code' => $code]);
t_ok(strpos($r3['body'], 'Requests waiting') !== false && strpos($r2['body'], 'Log in') !== false, 'code is single use; a new browser is not logged in');

// --- Key page: never the key; the web exposure check
$r = $c->get('/admin.php?p=key');
t_ok(strpos($r['body'], 'Fingerprint') !== false && strpos($r['body'], $master()) === false, 'key page shows a fingerprint, not the key');
if ($expect === 'outside') {
	t_ok(strpos($r['body'], 'outside the web root') !== false, 'exposure check: outside the web root');
} else {
	t_ok(strpos($r['body'], 'deny-all rule is NOT working') !== false && strpos($r['body'], 'THE KEY CAN BE READ') === false, 'exposure check: php -S ignores .htaccess (warning shown), the PHP guard still hides the key');
	$raw = (new TClient(preg_replace('#/fas$#', '', $base)))->get('/fas-keys/master.key.php');
	t_ok(strpos($raw['body'], $master()) === false, 'fetching master.key.php over HTTP gives nothing');
}

// --- Enrolment script: bad input
t_ok($enrol(['enrol' => 'request'])['line'] === 'invalid', 'missing fields: invalid');
$x = $enrol(['enrol' => 'nope', 'gatewayhash' => str_repeat('a', 64), 'payload' => 'eA==']);
t_ok($x['status'] === 400 && $x['line'] === 'invalid', 'unknown action: HTTP 400 invalid');
t_ok((new TClient($base))->get('/enrol.php')['status'] === 400, 'GET enrol.php: 400');

// --- Join request
$rt = new TRouter('Cafe Test', '020000005001');
$req = $rt->newRequest();
$bad = $req;
$bad['gatewayhash'] = hash('sha256', 'something else');
t_ok($enrol($bad)['line'] === 'invalid', 'gateway hash that is not sha256(gatewayname): invalid');
$x = $enrol($req);
t_ok(preg_match('/^received ([0-9a-f]{32})$/', $x['line'], $m) === 1, 'join request: received <fas_nonce>');
$rt->nonce = $m[1] ?? '';
t_ok($enrol($req)['line'] === $x['line'], 'the same request again gets the same answer');
t_ok($enrol($rt->poll())['line'] === 'pending', 'poll: pending');
t_ok($enrol($rt->poll())['line'] === 'busy 10', 'poll again at once: busy 10');

// --- Admin sees the request (escaped, no pairing code shown)
$r = $c->get('/admin.php?p=requests');
t_ok(strpos($r['body'], 'Cafe Test Node:020000005001') !== false && strpos($r['body'], '02:00:00:00:50:01') !== false, 'request listed with name and MAC');
t_ok(strpos($r['body'], $rt->pairingCode()) === false, 'pairing code is not shown (the operator types it from the router)');
t_ok(strpos($r['body'], 'GL.iNet GL-MT3000') !== false, 'model decoded for reading');
t_ok(strpos($r['body'], 'Ask someone on site to connect to the router\'s Wi-Fi and read the code shown on its &quot;Portal configuration pending&quot; page as <span class="mono">Pairing code: 1234 5678</span>') !== false
	&& strpos($r['body'], 'placeholder="1234 5678"') !== false && strpos($r['body'], 'inputmode="numeric"') !== false
	&& strpos($r['body'], '<code>opennds status</code>') !== false, 'the code field says how to get the code: on-site Wi-Fi, or opennds status');

// --- GET never changes anything
$c->get('/admin.php?do=approve&request_id=' . $rt->rid . '&code=' . urlencode($rt->pairingCode()));
sleep(5);
t_ok($enrol($rt->poll())['line'] === 'pending', 'a GET with action parameters approves nothing');

// --- Approve: wrong code, then the right one
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'approve', 'request_id' => $rt->rid, 'code' => '1111 1111']);
t_ok(strpos($r['body'], 'Wrong pairing code') !== false && strpos($r['body'], '2 more tries') !== false, 'wrong pairing code refused and counted');
$csrf = t_csrf($r['body']);
$pc = $rt->pairingCode();
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'approve', 'request_id' => $rt->rid, 'code' => substr($pc, 0, 2) . 'x' . substr($pc, 2)]);
t_ok(strpos($r['body'], 'Wrong pairing code') !== false && strpos($r['body'], '1 more try') !== false, 'the right digits with a letter in them: refused, and counted as a wrong try');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'approve', 'request_id' => $rt->rid, 'code' => str_replace(' ', '', $rt->pairingCode())]);
t_ok(strpos($r['body'], 'Approved') !== false, 'right pairing code without the space (12345678): approved');

// --- Key pickup
$x = $enrol_wait($rt->poll());
t_ok(strpos($x['line'], 'approved ') === 0, 'poll: approved <eph_pub> <iv> <ct> <tag>');
$key1 = $rt->unwrap($x['line']);
t_ok($key1 !== null, 'router unwraps its key (X25519 + HKDF + AES-256-GCM)');
t_ok($key1 === $derive($master(), $rt->gh, 1), 'key = derive(master, gatewayhash, generation 1)');
t_ok($enrol_wait($rt->poll())['line'] === $x['line'], 'a later poll gets the same reply until confirm');
$store_dump = implode('', array_map('file_get_contents', array_merge(glob("$priv/data/db/*/*.php") ?: [], glob("$priv/data/*.sqlite") ?: [])));
t_ok(strpos($store_dump, $key1) === false && strpos($store_dump, $master()) === false && strpos($store_dump, $ikm_hex) === false, 'no router key, master key or ikm in the database');

// --- Confirm
$bad = $rt->confirm();
$bad['authmac'] = str_repeat('0', 64);
t_ok($enrol($bad)['line'] === 'invalid', 'confirm with a bad authmac: invalid');
sleep(5);
t_ok($enrol($rt->confirm())['line'] === 'ack', 'confirm: ack');
t_ok($enrol_wait($rt->poll())['line'] === 'unknown', 'poll after confirm: unknown (wrapped key deleted)');
$r = $c->get('/admin.php?p=routers');
t_ok(strpos($r['body'], 'pill--working') !== false, 'router is working');

// --- Status (levels 1 and 2)
[$st, $n] = $rt->status();
$x = $enrol_wait($st);
t_ok($rt->checkStatus($x['line'], $n) === 'ok', 'status: signed ok');

// --- The bridge for FAS pages and level 3/4 polls
$poll = function () use ($base, $rt): array {
	$b64 = base64_encode('none');
	return (new TClient($base))->req('POST', '/fas-poll-stub.php', ['auth_get' => 'view', 'gatewayhash' => $rt->gh, 'payload' => $b64,
		'authmac' => hash_hmac('sha256', "view\n{$rt->gh}\n$b64", $rt->key)]);
};
$p = $poll();
t_ok($p['status'] === 200 && trim($p['body']) === '*', 'level 3 poll with the enrolled key is accepted');

// Client redirects with &gatewayhash= in clear (openNDS 40041e8, E11)
$login = function (string $q) use ($base): array {
	return (new TClient($base))->get('/fas-login-stub.php' . $q);
};
$hid = bin2hex(random_bytes(32));
foreach ([3, 4] as $lvl) {
	$l = $login($rt->redirectQuery($lvl, $hid));
	t_ok($l['status'] === 200 && trim($l['body']) === 'ok ' . hash('sha256', $hid . $rt->key), "level $lvl redirect: key picked by the gateway hash in the query, fas= read, rhid right");
}
$l = $login(substr($rt->redirectQuery(3, $hid), 0, strpos($rt->redirectQuery(3, $hid), '&gatewayhash=')));
t_ok($l['status'] === 403 && trim($l['body']) === 'refused missing', 'a redirect without &gatewayhash= is refused');
$l = $login($rt->redirectQuery(4, $hid, null, str_repeat('e', 64)));
t_ok($l['status'] === 403 && trim($l['body']) === 'refused unknown', 'a redirect with an unknown gateway hash is refused');
$other = new TRouter('Other Cafe', '020000005099');
$other->key = $rt->key;
$l = $login($other->redirectQuery(4, $hid, null, $rt->gh));
t_ok($l['status'] === 403 && trim($l['body']) === 'refused mismatch', 'a gatewayname in fas= that does not hash to the gateway hash in the query is refused');

// --- Disable
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'disable', 'gatewayhash' => $rt->gh, 'reason' => 'stolen <b>router</b>']);
t_ok(strpos($r['body'], 'pill--disabled') !== false, 'router disabled');
t_ok(strpos($r['body'], 'stolen &lt;b&gt;router&lt;/b&gt;') !== false, 'reason is escaped');
$p = $poll();
t_ok($p['status'] === 200 && trim($p['body']) === 'disabled ' . hash_hmac('sha256', "disabled\n" . $rt->gh, $rt->key), 'level 3 poll of a disabled router: "disabled <sig>", sig = HMAC(key, "disabled\\n" + gatewayhash)');
$bad = (new TClient($base))->req('POST', '/fas-poll-stub.php', ['auth_get' => 'view', 'gatewayhash' => $rt->gh, 'payload' => 'bm9uZQ==', 'authmac' => str_repeat('0', 64)]);
t_ok($bad['status'] === 403 && trim($bad['body']) === 'invalid', 'a disabled router\'s poll with a wrong authmac: HTTP 403 invalid (unsigned)');
$unk = (new TClient($base))->req('POST', '/fas-poll-stub.php', ['auth_get' => 'view', 'gatewayhash' => str_repeat('e', 64), 'payload' => 'bm9uZQ==', 'authmac' => str_repeat('0', 64)]);
t_ok($unk['status'] === 403, 'poll for an unknown gateway hash: HTTP 403');
$l = $login($rt->redirectQuery(3, $hid));
t_ok($l['status'] === 403 && trim($l['body']) === 'refused disabled', 'client redirect for a disabled router is refused');
[$st, $n] = $rt->status();
$x = $enrol_wait($st);
t_ok($rt->checkStatus($x['line'], $n) === 'disabled', 'status: signed disabled');
t_ok($rt->checkStatus($x['line'], bin2hex(random_bytes(16))) === null, 'a status reply does not verify with another nonce (no replay)');

// --- Re-enable (no new request since), then disable again
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'reenable', 'gatewayhash' => $rt->gh]);
t_ok(strpos($r['body'], 'Re-enabled') !== false, 're-enable (same key)');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'disable', 'gatewayhash' => $rt->gh, 'reason' => '']);

// --- The disabled router asks again: re-approval gives a fresh key (E6)
$old_key = $rt->key;
$req = $rt->newRequest();
$x = $enrol($req);
preg_match('/^received ([0-9a-f]{32})$/', $x['line'], $m);
$rt->nonce = $m[1] ?? '';
$r = $c->get('/admin.php?p=requests');
t_ok(strpos($r['body'], 'was disabled on') !== false, 'request from a disabled router carries a warning');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'approve', 'request_id' => $rt->rid, 'code' => ' ' . str_replace(' ', "\u{00A0}", $rt->pairingCode()) . "\u{2009}"]);
t_ok(strpos($r['body'], 'Approved') !== false, 're-approved, code typed as shown with a no-break space and stray spaces');
$x = $enrol_wait($rt->poll());
$key2 = $rt->unwrap($x['line']);
t_ok($key2 !== null && $key2 !== $old_key && $key2 === $derive($master(), $rt->gh, 2), 'fresh key, generation 2');
sleep(5);
t_ok($enrol($rt->confirm())['line'] === 'ack', 'confirm generation 2');
[$st, $n] = $rt->status($old_key);
t_ok($enrol_wait($st)['line'] === 'invalid', 'status signed with the old key: invalid');

// --- Delete keeps a tombstone: the router hears a signed "unknown"
$r = $c->get('/admin.php?p=routers');
$csrf = t_csrf($r['body']);
$c->post('/admin.php', ['csrf' => $csrf, 'do' => 'disable', 'gatewayhash' => $rt->gh, 'reason' => 'retired']);
$r = $c->get('/admin.php?p=routers');
$csrf = t_csrf($r['body']);
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'delete', 'gatewayhash' => $rt->gh]);
t_ok(strpos($r['body'], 'Deleted') !== false && strpos($r['body'], 'Routers (0)') !== false, 'deleted');
sleep(5);
[$st, $n] = $rt->status();
t_ok($rt->checkStatus($enrol_wait($st)['line'], $n) === 'unknown', 'status after delete: signed unknown');

// --- Three wrong pairing codes reject a request
$rt3 = new TRouter('Lobby', '020000005003');
$x = $enrol($rt3->newRequest());
$r = $c->get('/admin.php?p=requests');
$pc3 = str_replace(' ', '', $rt3->pairingCode());
foreach ([substr($pc3, 0, 7), 'abcd efgh', substr($pc3, 0, 4) . '_' . substr($pc3, 4)] as $bad) {   // bad formats count as wrong tries
	$csrf = t_csrf($r['body']);
	$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'approve', 'request_id' => $rt3->rid, 'code' => $bad]);
}
t_ok(strpos($r['body'], 'request has been rejected') !== false, 'three badly formed codes (7 digits, letters, 1234_5678) reject the request');
sleep(5);
t_ok($enrol_wait($rt3->poll())['line'] === 'rejected', 'poll: rejected');

// --- Join request limit: 5 a minute from one address
$busy = false;
for ($i = 0; $i < 6 && !$busy; $i++) {
	$busy = $enrol((new TRouter("Flood $i", sprintf('0200000060%02d', $i)))->newRequest())['line'] === 'busy 600';
}
t_ok($busy, 'more than 5 join requests a minute from one address: busy 600');

// --- The backup download, once
$r = $c->get('/admin.php?p=key');
$csrf = t_csrf($r['body']);
$d = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'key_backup'], false);
t_ok(strpos($d['headers']['content-disposition'][0] ?? '', 'attachment') !== false && strpos($d['body'], $master()) !== false, 'backup download holds the key, as an attachment');
t_ok(strpos($d['body'], "ikm=$ikm_hex") !== false, 'backup also holds the ikm line, so the file restores as it is');
$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'key_backup']);
t_ok(strpos($r['body'], 'offered only once') !== false && strpos($r['body'], $master()) === false, 'a second download is refused');

// --- The exposure check does catch a readable key
if ($expect === 'inside') {
	$kd = $cfg['key_dir'];
	$mk = $master();
	rename("$kd/master.key.php", "$kd/master.key.php.bak");
	// A restored backup file as it was downloaded (comments, key, ikm), plain text in the web root
	file_put_contents("$kd/master.key", "# openNDS v12 FAS master key\n" . $mk . "\nikm=$ikm_hex\n");
	$r = $c->get('/admin.php?p=key');
	$csrf = t_csrf($r['body']);
	$r = $c->post('/admin.php', ['csrf' => $csrf, 'do' => 'recheck']);
	t_ok(strpos($r['body'], 'DANGER: the master key can be fetched over the web') !== false && strpos($r['body'], 'THE KEY CAN BE READ') !== false, 'exposure check: a plain key file in the web root is reported as DANGER');
	t_ok(strpos($c->get('/admin.php?p=requests')['body'], 'banner--danger') !== false, 'the danger banner is on every page');
	unlink("$kd/master.key");
	$r = $c->get('/admin.php?p=requests');
	t_ok(strpos($r['body'], 'cannot be loaded') !== false && strpos($r['body'], 'new-master-key.php') !== false, 'a missing master key is reported, not silently replaced');
	t_ok(!is_file("$kd/master.key.php"), 'no new master key was made behind the operator\'s back');
	rename("$kd/master.key.php.bak", "$kd/master.key.php");
	$r = $c->post('/admin.php', ['csrf' => t_csrf($r['body']), 'do' => 'recheck']);
}

// --- Audit log and self-check
$r = $c->get('/admin.php?p=audit');
foreach (['login_failed', 'login', 'master_key_created', 'join_request', 'pairing_code_wrong', 'approve', 'confirmed', 'disable', 'reenable', 'delete', 'reject', 'limit_hit', 'master_key_backup', 'csrf_refused'] as $ev) {
	t_ok(strpos($r['body'], ">$ev<") !== false, "audit log has $ev");
}
t_ok(strpos($r['body'], 'hash chain is broken') === false, 'audit hash chain intact');
$r = $c->get('/admin.php?p=check');
t_ok(strpos($r['body'], 'X25519') !== false && strpos($r['body'], 'Storage in use') !== false, 'self-check page');

// --- Log out ends the session on the server
$csrf = t_csrf($r['body']);
$cookie = $c->cookies;
$c->post('/admin.php', ['csrf' => $csrf, 'do' => 'logout']);
$c2 = new TClient($base);
$c2->cookies = $cookie;
t_ok(strpos($c2->get('/admin.php?p=routers')['body'], 'Log in') !== false, 'old session cookie no longer works after log out');

t_done();
