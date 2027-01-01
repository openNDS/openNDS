<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: settings, paths, guarded files, small helpers.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

const FAS_GUARD = "<?php http_response_code(404); exit; ?>\n";

function fas_private_dir(): string
{
	return OPENNDS_FAS_PRIVATE;
}

/* Settings: config.php in the private folder, over the built-in defaults. */
function fas_cfg(string $name, $default = null)
{
	static $cfg = null;

	if ($cfg === null) {
		$defaults = [
			'site_name' => 'openNDS FAS',
			'data_dir' => fas_private_dir() . '/data',
			'key_dir' => fas_private_dir() . '/keys',
			'extra_web_roots' => [],
			'storage' => 'auto',
			'mail_from' => '',
			'mail_from_name' => 'openNDS FAS',
			'mail_envelope_from' => '',
			'mail_transport' => 'mail',
			'timezone' => 'UTC',
			'trusted_proxies' => [],
			'dev_allow_http' => false,
			// Limits from the design note, sections 9 and 10.
			'session_idle' => 900,
			'session_max' => 28800,
			'otp_ttl' => 600,
			'otp_attempts' => 5,
			'throttle_max' => 900,
			'pairing_attempts' => 3,
			'show_pairing_code' => false,
		];
		$file = fas_private_dir() . '/config.php';
		$local = is_file($file) ? require $file : [];
		$cfg = array_merge($defaults, is_array($local) ? $local : []);
	}

	return array_key_exists($name, $cfg) ? $cfg[$name] : $default;
}

function fas_now(): int
{
	return time();
}

function fas_data_dir(): string
{
	return rtrim((string)fas_cfg('data_dir'), '/');
}

function fas_random_hex(int $bytes): string
{
	return bin2hex(random_bytes($bytes));
}

/* Best effort: PHP strings are copied freely, so this only wipes this copy. */
function fas_wipe(?string &$s): void
{
	if ($s === null) {
		return;
	}
	if (function_exists('sodium_memzero')) {
		sodium_memzero($s);
	} else {
		$s = str_repeat("\0", strlen($s));
	}
	$s = null;
}

function fas_h($s): string
{
	return htmlspecialchars((string)$s, ENT_QUOTES | ENT_SUBSTITUTE | ENT_HTML5, 'UTF-8');
}

/* Text that came from a router, made safe to read: valid UTF-8, no control
 * or bidi-override characters (they could make one name look like another).
 * The result must still be escaped with fas_h(). */
function fas_clean_text(string $s, int $max = 200): string
{
	if (!preg_match('//u', $s)) {
		$s = preg_replace('/[\x80-\xff]/', "\u{FFFD}", $s);
	}
	$s = preg_replace('/[\x00-\x1f\x7f]|\xc2[\x80-\x9f]|\xe2\x80[\x8b-\x8f\xaa-\xae]|\xe2\x81[\xa6-\xa9]|\xef\xbb\xbf/', "\u{FFFD}", $s);
	if (strlen($s) > $max) {
		$s = substr($s, 0, $max);
		$s = preg_match('//u', $s) ? $s : substr($s, 0, -1);
		$s .= '…';
	}

	return $s;
}

function fas_time(?int $t): string
{
	if (!$t) {
		return '—';
	}
	try {
		$tz = new DateTimeZone((string)fas_cfg('timezone', 'UTC'));
	} catch (Exception $e) {
		$tz = new DateTimeZone('UTC');
	}
	$d = (new DateTime('@' . $t))->setTimezone($tz);

	return $d->format('Y-m-d H:i') . ' ' . $d->format('T');
}

/* The client address. X-Forwarded-For is only believed from trusted proxies. */
function fas_client_ip(): string
{
	$ip = (string)($_SERVER['REMOTE_ADDR'] ?? '');
	$proxies = (array)fas_cfg('trusted_proxies', []);

	if ($proxies && in_array($ip, $proxies, true) && !empty($_SERVER['HTTP_X_FORWARDED_FOR'])) {
		$chain = array_reverse(array_map('trim', explode(',', (string)$_SERVER['HTTP_X_FORWARDED_FOR'])));
		foreach ($chain as $hop) {
			if (filter_var($hop, FILTER_VALIDATE_IP) && !in_array($hop, $proxies, true)) {
				return $hop;
			}
		}
	}

	return filter_var($ip, FILTER_VALIDATE_IP) ? $ip : '0.0.0.0';
}

function fas_is_https(): bool
{
	if (!empty($_SERVER['HTTPS']) && strtolower((string)$_SERVER['HTTPS']) !== 'off') {
		return true;
	}
	if ((string)($_SERVER['SERVER_PORT'] ?? '') === '443') {
		return true;
	}
	$proxies = (array)fas_cfg('trusted_proxies', []);
	if ($proxies && in_array((string)($_SERVER['REMOTE_ADDR'] ?? ''), $proxies, true)) {
		return strtolower((string)($_SERVER['HTTP_X_FORWARDED_PROTO'] ?? '')) === 'https';
	}

	return false;
}

/* ---- Guarded files ----
 * Secret and private files start with a PHP exit line and end in .php, so
 * even if a web server serves the folder, PHP runs the guard and nothing
 * comes out. */

function fas_guarded_read(string $path): ?string
{
	$s = @file_get_contents($path);
	if ($s === false) {
		return null;
	}
	if (strncmp($s, FAS_GUARD, strlen(FAS_GUARD)) === 0) {
		$s = substr($s, strlen(FAS_GUARD));
	}

	return $s;
}

/* Atomic write: a temporary file in the same folder, then rename. */
function fas_guarded_write(string $path, string $content, int $mode = 0600): bool
{
	$tmp = $path . '.' . fas_random_hex(6) . '.tmp';
	$old = umask(0077);
	$ok = @file_put_contents($tmp, FAS_GUARD . $content, LOCK_EX) !== false;
	umask($old);
	if (!$ok) {
		@unlink($tmp);
		return false;
	}
	@chmod($tmp, $mode);
	if (!@rename($tmp, $path)) {
		@unlink($tmp);
		return false;
	}

	return true;
}

/* A private folder: mode 0700, with a deny-all .htaccess and an index.php
 * guard in case it ends up inside a web root. */
function fas_private_mkdir(string $dir): bool
{
	if (!is_dir($dir)) {
		$old = umask(0077);
		$ok = @mkdir($dir, 0700, true);
		umask($old);
		if (!$ok && !is_dir($dir)) {
			return false;
		}
	}
	if (!is_file("$dir/.htaccess")) {
		@file_put_contents("$dir/.htaccess", "# openNDS FAS: never serve this folder\n"
			. "<IfModule mod_authz_core.c>\n\tRequire all denied\n</IfModule>\n"
			. "<IfModule !mod_authz_core.c>\n\tOrder allow,deny\n\tDeny from all\n</IfModule>\n"
			. "Options -Indexes\n");
	}
	if (!is_file("$dir/index.php")) {
		@file_put_contents("$dir/index.php", FAS_GUARD);
	}
	if (!is_file("$dir/index.html")) {
		@file_put_contents("$dir/index.html", '');
	}

	return is_writable($dir);
}

/* ---- Web roots ---- */

function fas_web_roots(): array
{
	$roots = [];
	foreach (array_merge([(string)($_SERVER['DOCUMENT_ROOT'] ?? '')], (array)fas_cfg('extra_web_roots', [])) as $r) {
		$real = $r !== '' ? realpath($r) : false;
		if ($real !== false && $real !== '/') {
			$roots[] = rtrim($real, '/');
		}
	}

	return array_values(array_unique($roots));
}

/* Is a path inside a web root? Returns [root, relative url path] or null. */
function fas_inside_web_root(string $path): ?array
{
	$real = realpath($path);
	if ($real === false) {
		$real = realpath(dirname($path));
		if ($real === false) {
			return null;
		}
		$real .= '/' . basename($path);
	}
	foreach (fas_web_roots() as $root) {
		if ($real === $root || strncmp($real, $root . '/', strlen($root) + 1) === 0) {
			return [$root, substr($real, strlen($root))];
		}
	}

	return null;
}
