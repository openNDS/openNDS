<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: the master key file (design note 4.1, E1).
 *
 * Made by the FAS at the first full admin login: 32 bytes from
 * random_bytes() as 64 lowercase hex characters. Never shown, never in the
 * database, never sent anywhere except the one-off backup download.
 *
 * Files in key_dir (either is read; master.key.php is written):
 *   master.key.php  guarded: a PHP exit line, then the key material
 *   master.key      plain: the key material (eg a restored backup file)
 *
 * Key material, one item per line ('#' lines and blank lines ignored):
 *   <master key>                 64 lowercase hex (or 16-128 letters/digits)
 *   ikm=<64 lowercase hex>       PBKDF2-HMAC-SHA256(master, "opennds/12 faskey pbkdf2", 50000, 32)
 *
 * The ikm is the slow, master-key-only half of the router key derivation
 * (design note 4.2). Keeping it here means each router key is one HKDF,
 * so polls cost no PBKDF2. It is exactly as secret as the master key.
 * A file without the ikm line (made before it existed, or restored from
 * an old backup) gets it added the first time a key is needed; if the
 * file cannot be rewritten the ikm is worked out on each request instead.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

function fas_key_dir(): string
{
	return rtrim((string)fas_cfg('key_dir'), '/');
}

function fas_key_file(): string
{
	$dir = fas_key_dir();

	return is_file("$dir/master.key") && !is_file("$dir/master.key.php") ? "$dir/master.key" : "$dir/master.key.php";
}

/* Any string of letters and digits, 16 to 128 characters (section 4.1) */
function fas_master_valid(string $k): bool
{
	return preg_match('/^[A-Za-z0-9]{16,128}$/', $k) === 1;
}

/* Parse key material: ['master' => string, 'ikm' => 32 raw bytes or null], or null. */
function fas_key_parse(string $s): ?array
{
	$master = null;
	$ikm = null;
	foreach (preg_split('/\r?\n/', $s) as $line) {
		$line = trim($line);
		if ($line === '' || $line[0] === '#') {
			continue;
		}
		if (strncmp($line, 'ikm=', 4) === 0) {
			if ($ikm !== null || !opennds_valid_hex(substr($line, 4), 64)) {
				return null;
			}
			$ikm = hex2bin(substr($line, 4));
		} elseif ($master === null) {
			$master = $line;
		} else {
			return null;
		}
	}
	if ($master === null || !fas_master_valid($master)) {
		return null;
	}

	return ['master' => $master, 'ikm' => $ikm];
}

function fas_key_material_text(string $master, string $ikm): string
{
	return $master . "\nikm=" . bin2hex($ikm) . "\n";
}

/* The key material, or null with $why set. Callers wipe what they use. */
function fas_key_load(?string &$why = null): ?array
{
	$file = fas_key_file();
	if (!is_file($file)) {
		$why = 'The master key has not been made yet. It is made at the first admin login.';
		return null;
	}
	$s = fas_guarded_read($file);
	if ($s === null) {
		$why = 'The master key file cannot be read by PHP (check its owner and mode 0400).';
		return null;
	}
	$k = fas_key_parse($s);
	fas_wipe($s);
	if ($k === null) {
		$why = 'The master key file is damaged (expected the key, then an optional ikm= line).';
		return null;
	}

	return $k;
}

/* The master key itself: only for the fingerprint, the backup and checks. */
function fas_master_load(?string &$why = null): ?string
{
	$k = fas_key_load($why);

	return $k === null ? null : $k['master'];
}

/* True if the ikm is stored in the key file (no PBKDF2 per request). */
function fas_key_has_ikm(): bool
{
	$k = fas_key_load();

	return $k !== null && $k['ikm'] !== null;
}

/* The ikm (32 raw bytes) for router keys, or null with $why set.
 * Adds a missing ikm line to the key file once (lazy upgrade). */
function fas_key_ikm(?string &$why = null): ?string
{
	$k = fas_key_load($why);
	if ($k === null) {
		return null;
	}
	if ($k['ikm'] !== null) {
		fas_wipe($k['master']);
		return $k['ikm'];
	}
	$ikm = opennds_ikm($k['master']);
	$dir = fas_key_dir();
	if (fas_guarded_write("$dir/master.key.php", fas_key_material_text($k['master'], $ikm), 0400)) {
		if (fas_key_file() !== "$dir/master.key.php" || is_file("$dir/master.key")) {
			@unlink("$dir/master.key");
		}
		fas_audit('master_key_ikm_added', ['user' => null, 'ip' => PHP_SAPI === 'cli' ? 'cli' : 'server',
			'detail' => 'stored the PBKDF2 output (ikm) in master.key.php, fingerprint ' . opennds_master_fingerprint($k['master'])]);
	} else {
		error_log('openNDS FAS: cannot add the ikm to the master key file; working it out on each request');
	}
	fas_wipe($k['master']);

	return $ikm;
}

/* Does the stored ikm belong to the stored master key? null = no key or no ikm. */
function fas_key_check(): ?bool
{
	$k = fas_key_load();
	if ($k === null || $k['ikm'] === null) {
		return null;
	}
	$want = opennds_ikm($k['master']);
	$ok = hash_equals($want, $k['ikm']);
	fas_wipe($want);
	fas_wipe($k['master']);
	fas_wipe($k['ikm']);

	return $ok;
}

/* Make the key if there is none. Returns true if this call made it. */
function fas_master_create(?string &$why = null): bool
{
	$dir = fas_key_dir();
	if (is_file("$dir/master.key.php") || is_file("$dir/master.key")) {
		return false;
	}
	if (!fas_private_mkdir($dir)) {
		$why = "Cannot create the key folder $dir.";
		return false;
	}
	$path = "$dir/master.key.php";
	$old = umask(0377);
	$fh = @fopen($path, 'x');   // never overwrite
	umask($old);
	if ($fh === false) {
		$why = 'Cannot create the master key file.';
		return false;
	}
	$key = fas_random_hex(32);
	$ikm = opennds_ikm($key);
	$ok = fwrite($fh, FAS_GUARD . fas_key_material_text($key, $ikm)) !== false && fflush($fh);
	fclose($fh);
	fas_wipe($key);
	fas_wipe($ikm);
	@chmod($path, 0400);
	if (!$ok) {
		@unlink($path);
		$why = 'Writing the master key failed.';
		return false;
	}

	return true;
}

/* Where the key lives, for the page: 'outside' or 'inside' the web root. */
function fas_key_location(): array
{
	$in = fas_inside_web_root(fas_key_file());

	return $in === null ? ['where' => 'outside', 'url_path' => null] : ['where' => 'inside', 'url_path' => $in[1]];
}

/* ---- The HTTP self-check ----
 * Fetch the key file (and a canary file next to it) over the web, as a
 * stranger would. A plain socket client: works with allow_url_fopen off
 * and without curl. */

function fas_http_get(string $url, int $timeout = 4, int $redirects = 2): ?array
{
	$u = parse_url($url);
	if (!$u || !isset($u['scheme'], $u['host']) || !in_array($u['scheme'], ['http', 'https'], true)) {
		return null;
	}
	$tls = $u['scheme'] === 'https';
	$port = $u['port'] ?? ($tls ? 443 : 80);
	$path = ($u['path'] ?? '/') . (isset($u['query']) ? '?' . $u['query'] : '');
	$host = $u['host'];

	foreach ([true, false] as $verify) {
		$ctx = stream_context_create(['ssl' => [
			'verify_peer' => $verify, 'verify_peer_name' => $verify, 'peer_name' => $host, 'SNI_enabled' => true,
		]]);
		$fp = @stream_socket_client(($tls ? 'tls://' : 'tcp://') . $host . ':' . $port, $errno, $err, $timeout, STREAM_CLIENT_CONNECT, $ctx);
		if ($fp || !$tls) {
			break;
		}
	}
	if (!$fp) {
		return null;
	}
	stream_set_timeout($fp, $timeout);
	$hosthdr = $host . (isset($u['port']) ? ':' . $u['port'] : '');
	fwrite($fp, "GET $path HTTP/1.0\r\nHost: $hosthdr\r\nUser-Agent: openNDS-FAS-selfcheck\r\nConnection: close\r\n\r\n");
	$raw = '';
	while (!feof($fp) && strlen($raw) < 65536) {
		$chunk = fread($fp, 8192);
		if ($chunk === false || $chunk === '') {
			$meta = stream_get_meta_data($fp);
			if ($meta['timed_out']) {
				break;
			}
			if ($chunk === false) {
				break;
			}
		}
		$raw .= $chunk;
	}
	fclose($fp);

	$parts = explode("\r\n\r\n", $raw, 2);
	if (!preg_match('#^HTTP/\d\.\d (\d{3})#', $parts[0], $m)) {
		return null;
	}
	$status = (int)$m[1];
	if ($status >= 300 && $status < 400 && $redirects > 0 && preg_match('/^Location:\s*(\S+)/mi', $parts[0], $l)) {
		$next = $l[1];
		$nu = parse_url($next);
		if ($nu && isset($nu['host']) && strcasecmp($nu['host'], $host) === 0) {
			return fas_http_get($next, $timeout, $redirects - 1);
		}
		if ($nu && !isset($nu['host']) && isset($nu['path']) && $nu['path'][0] === '/') {
			return fas_http_get($u['scheme'] . '://' . $hosthdr . $next, $timeout, $redirects - 1);
		}
	}

	return ['status' => $status, 'body' => $parts[1] ?? ''];
}

/* Base urls of this site, from the request (only an admin's own browser
 * request reaches this). */
function fas_self_bases(): array
{
	$host = (string)($_SERVER['HTTP_HOST'] ?? '');
	if (!preg_match('/^[A-Za-z0-9.-]{1,253}(:[0-9]{1,5})?$|^\[[0-9a-fA-F:.]+\](:[0-9]{1,5})?$/', $host)) {
		return [];
	}

	return fas_is_https() ? ["https://$host", "http://$host"] : ["http://$host", "https://$host"];
}

/* Returns ['level' => ok|warn|danger, 'text' => ..., 'detail' => [...]] */
function fas_exposure_check(): array
{
	$loc = fas_key_location();
	$data_in = fas_inside_web_root(fas_data_dir());
	$cred_in = is_file(fas_credentials_file()) ? fas_inside_web_root(fas_credentials_file()) : null;

	if ($loc['where'] === 'outside' && $data_in === null && $cred_in === null) {
		return ['level' => 'ok', 'text' => 'The master key and the data are outside the web root.', 'detail' => [], 't' => fas_now()];
	}

	// A canary file in each private folder inside a web root: if it can be
	// fetched, the deny-all rule is not working there.
	$canary_val = 'onds-canary-' . fas_random_hex(8);
	$canaries = [];
	foreach (array_unique([fas_key_dir(), fas_data_dir()]) as $dir) {
		if (fas_inside_web_root($dir) !== null && fas_private_mkdir($dir)) {
			@file_put_contents("$dir/selfcheck-canary.txt", $canary_val);
			$in = fas_inside_web_root("$dir/selfcheck-canary.txt");
			if ($in !== null) {
				$canaries["$dir/selfcheck-canary.txt"] = $in[1];
			}
		}
	}

	$km = fas_key_load();
	$secrets = $km === null ? [] : array_filter([$km['master'], $km['ikm'] === null ? null : bin2hex($km['ikm'])]);
	$detail = [];
	$level = 'ok';
	$tested = false;

	foreach (fas_self_bases() as $base) {
		if ($loc['url_path'] !== null) {
			$r = fas_http_get($base . $loc['url_path']);
			if ($r !== null) {
				$tested = true;
				$leak = false;
				foreach ($secrets as $secret) {
					$leak = $leak || strpos($r['body'], $secret) !== false;
				}
				$detail[] = "$base{$loc['url_path']}: HTTP {$r['status']}" . ($leak ? ' — THE KEY CAN BE READ' : ', neither the key nor its ikm is in the reply');
				if ($leak) {
					$level = 'danger';
				}
			} else {
				$detail[] = "$base{$loc['url_path']}: no answer";
			}
		}
		if ($cred_in !== null) {
			// credentials.php: its guard must answer, never its contents
			$r = fas_http_get($base . $cred_in[1]);
			if ($r !== null) {
				$tested = true;
				$leak = strpos($r['body'], 'password') !== false || strpos($r['body'], 'OPENNDS_FAS') !== false;
				foreach (fas_credentials()['admins'] as $a) {
					$leak = $leak || strpos($r['body'], $a['email']) !== false;
				}
				$detail[] = "$base{$cred_in[1]}: HTTP {$r['status']}" . ($leak ? ' — CREDENTIALS.PHP CAN BE READ' : ', credentials.php is not readable');
				if ($leak) {
					$level = 'danger';
					$cred_leak = true;
				}
			}
		}
		foreach ($canaries as $url_path) {
			$r = fas_http_get($base . $url_path);
			if ($r !== null) {
				$tested = true;
				$served = strpos($r['body'], $canary_val) !== false;
				$detail[] = "$base$url_path: HTTP {$r['status']}" . ($served ? ' — the deny-all rule is NOT working (eg nginx ignores .htaccess)' : ', deny-all rule works');
				if ($served && $level === 'ok') {
					$level = 'warn';
				}
			}
		}
	}
	foreach (array_keys($canaries) as $f) {
		@unlink($f);
	}
	foreach ($secrets as $i => $secret) {
		fas_wipe($secrets[$i]);
	}
	$km = null;

	if (!$tested) {
		return ['level' => 'warn', 'text' => 'A private folder is inside the web root and could not be tested over HTTP. Check by hand that it cannot be fetched.', 'detail' => $detail, 't' => fas_now()];
	}
	$text = [
		'ok' => 'A private folder is inside the web root, but nothing in it can be fetched over the web.',
		'warn' => 'The deny-all rule is not honoured. Private files are protected only by their PHP guard. Move key_dir and data_dir above the web root, or add a deny rule to the web server.',
		'danger' => 'DANGER: the master key can be fetched over the web. Move it above the web root now, then make a new master key and re-enrol every router.',
	][$level];
	if ($level === 'danger' && !empty($cred_leak)) {
		$text = 'DANGER: credentials.php can be fetched over the web. Move the private folder above the web root, or put the guard line back, and change the admin passwords.'
			. (strpos(implode("\n", $detail), 'THE KEY CAN BE READ') !== false ? ' The master key can be fetched too: move it, then make a new master key and re-enrol every router.' : '');
	}

	return ['level' => $level, 'text' => $text, 'detail' => $detail, 't' => fas_now()];
}
