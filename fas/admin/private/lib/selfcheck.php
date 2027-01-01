<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: what this host has, and what it lacks.
 * Used by the Self-check page and bin/selfcheck.php.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

/* Returns a list of ['ok'|'warn'|'fail', label, detail]. $deep adds the
 * slower and the private items (paths, timing), for logged-in admins and
 * the command line only. */
function fas_selfcheck(bool $deep): array
{
	$c = [];
	$add = function (string $lvl, string $label, string $detail = '') use (&$c) {
		$c[] = [$lvl, $label, $detail];
	};

	$add(PHP_VERSION_ID >= 70400 ? 'ok' : 'fail', 'PHP 7.4 or later', 'This is PHP ' . PHP_VERSION . '.');
	$add(function_exists('hash_hkdf') && in_array('sha256', hash_algos(), true) ? 'ok' : 'fail', 'hash: SHA-256, PBKDF2, HKDF');
	$gcm = function_exists('openssl_encrypt') && in_array('aes-256-gcm', openssl_get_cipher_methods(), true);
	$add($gcm ? 'ok' : 'fail', 'openssl: AES-256-GCM', $gcm ? '' : 'Ask your host to enable the openssl extension.');
	$x = opennds_x25519_backend();
	$add($x ? 'ok' : 'fail', 'X25519', $x === 'sodium' ? 'sodium extension.' : ($x === 'openssl' ? 'openssl (PHP 8.4+); sodium is not enabled.' : 'Enable the sodium extension (standard since PHP 7.2).'));
	$add(function_exists('random_bytes') ? 'ok' : 'fail', 'random_bytes');
	$add(defined('PASSWORD_ARGON2ID') ? 'ok' : 'warn', 'Password hashing', defined('PASSWORD_ARGON2ID') ? 'argon2id.' : 'bcrypt (argon2id is not built in; bcrypt is fine).');
	$add(function_exists('session_start') ? 'ok' : 'fail', 'Sessions');
	$disabled = array_map('trim', explode(',', (string)ini_get('disable_functions')));
	$mail_ok = function_exists('mail') && !in_array('mail', $disabled, true);
	$add($mail_ok ? 'ok' : 'fail', 'PHP mail()', $mail_ok ? '' : 'mail() is disabled on this host: the sign-in code cannot be sent.');
	$from = (string)fas_cfg('mail_from', '');
	$add(filter_var($from, FILTER_VALIDATE_EMAIL) && substr($from, -12) !== '@example.org' ? 'ok' : 'fail', 'mail_from is set', 'See config.php and docs/email-deliverability.md.');
	if (fas_cfg('mail_transport') === 'file') {
		$add('warn', 'Mail goes to a file', 'mail_transport is "file" (testing). Sign-in codes are not emailed.');
	}
	$add(fas_sqlite_available() ? 'ok' : 'warn', 'SQLite (pdo_sqlite)', fas_sqlite_available() ? 'Available.' : 'Not available: flat files with locking are used instead.');
	$add('ok', 'Storage in use', fas_storage_choice() === 'sqlite' ? 'SQLite.' : 'Flat files.');

	$https = fas_is_https();
	if (PHP_SAPI !== 'cli') {
		$add($https ? 'ok' : (fas_cfg('dev_allow_http') ? 'warn' : 'fail'), 'HTTPS', $https ? '' : 'This page was not loaded over HTTPS' . (fas_cfg('dev_allow_http') ? ' (dev_allow_http is on: never on a real server).' : '.'));
	}
	if (fas_cfg('dev_allow_http')) {
		$add('warn', 'dev_allow_http is on', 'Turn it off in config.php on a real server.');
	}
	$add(ini_get('display_errors') ? 'warn' : 'ok', 'display_errors is off');

	$data = fas_data_dir();
	$add(fas_private_mkdir($data) ? 'ok' : 'fail', 'Data folder is writable', $deep ? $data : '');
	$add(fas_inside_web_root($data) === null ? 'ok' : 'warn', 'Data folder is outside the web root', $deep ? $data : '');

	if ($deep) {
		$keyin = fas_key_location();
		$add($keyin['where'] === 'outside' ? 'ok' : 'warn', 'Master key folder is outside the web root', fas_key_dir());
		$m = fas_master_load($why);
		if ($m !== null) {
			$perm = @fileperms(fas_key_file()) & 0777;
			$add('ok', 'Master key loaded', 'Fingerprint ' . opennds_master_fingerprint($m) . '.');
			$add(($perm & 0077) === 0 ? 'ok' : 'warn', 'Master key file mode', sprintf('%04o', $perm) . (($perm & 0077) === 0 ? '' : ': others can read it. chmod 0400.'));
			$has = fas_key_has_ikm();
			$t = microtime(true);
			$ikm = fas_key_ikm();
			$ms = round((microtime(true) - $t) * 1000, 1);
			if ($ikm !== null) {
				$t = microtime(true);
				$k = opennds_router_key_ikm($ikm, str_repeat('0', 64), 1);
				$us = (int)round((microtime(true) - $t) * 1e6);
				fas_wipe($k);
			}
			fas_wipe($ikm);
			$add($has ? 'ok' : 'warn', 'Key derivation', $has
				? "ikm stored with the master key: each router key is one HKDF ($us µs), no PBKDF2 per poll."
				: "The key file could not take the ikm line: PBKDF2 runs on every request ($ms ms). Make the key folder writable by PHP.");
			$chk = fas_key_check();
			$add($chk === false ? 'fail' : 'ok', 'Stored ikm matches the master key', $chk === false ? 'Restore the key file from the backup.' : '');
		} else {
			$add('warn', 'Master key', (string)$why);
		}
		fas_wipe($m);
		$sp = $data . '/sessions';
		$add(is_dir($sp) || PHP_SAPI === 'cli' ? 'ok' : 'warn', 'Sessions are kept in the data folder', $sp);
		$cr = fas_credentials();
		$n = count($cr['admins']);
		$add($n > 0 ? 'ok' : 'fail', 'At least one admin in credentials.php', $n > 0 ? "$n admin(s)." : 'See the README, "First admin".');
		$add($cr['problems'] === [] ? 'ok' : 'fail', 'Setup complete', $cr['problems'] === [] ? 'credentials.php: no plain passwords, no sample values.' : implode(' ', $cr['problems']));
		$cf = fas_credentials_file();
		if (is_file($cf)) {
			$mode = fileperms($cf) & 0777;
			$add(($mode & 0077) === 0 ? 'ok' : 'warn', 'credentials.php file mode', sprintf('%04o', $mode) . (($mode & 0077) === 0 ? '' : ': make it 0600 (others on the host could read it).'));
		}
	}

	return $c;
}
