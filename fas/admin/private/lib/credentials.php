<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: the admin users, from private/credentials.php.
 *
 * There is no setup token and no command line tool for admins (Rob). The
 * operator edits credentials.php (copied from credentials.sample.php)
 * before uploading it by SFTP: user name, email (required: the second
 * step is an emailed code) and either password_hash or a plain password.
 * A plain password is hashed and removed from the file the first time
 * the file is read. If PHP cannot rewrite the file, every login is
 * refused until the operator replaces the password with its hash.
 *
 * The file is PHP: line 1 is a guard that answers 404 when the file is
 * fetched over the web (only the FAS defines OPENNDS_FAS), then it
 * returns a list of admins.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

const FAS_CRED_GUARD = "<?php if (!defined('OPENNDS_FAS')) { http_response_code(404); exit; }";
/* Values from credentials.sample.php: an entry still holding one is not used. */
const FAS_CRED_SAMPLE_USERS = ['yourname', 'admin', 'username'];
const FAS_CRED_SAMPLE_PASSWORD = 'change this to a long password of your own';
const FAS_CRED_SAMPLE_DOMAINS = ['example.org', 'example.com', 'example.net'];

function fas_credentials_file(): string
{
	return fas_private_dir() . '/credentials.php';
}

/* What the file says, checked. Cached for the request; $reload re-reads.
 *  admins:   [username => ['username', 'email', 'hash']] usable for login
 *  problems: [text] shown on every page until fixed (setup incomplete)
 *  blocked:  null, or why every login is refused (eg a plain password
 *            that cannot be removed from the file)
 * A plain password is hashed and written back here (fas_credentials_upgrade). */
function fas_credentials(bool $reload = false): array
{
	static $c = null;
	if ($c !== null && !$reload) {
		return $c;
	}
	$c = fas_credentials_read();
	if ($c['plain'] !== []) {
		fas_credentials_upgrade($c);
	}
	unset($c['plain'], $c['raw']);

	return $c;
}

function fas_credentials_read(): array
{
	$out = ['admins' => [], 'problems' => [], 'blocked' => null, 'plain' => [], 'raw' => []];
	$file = fas_credentials_file();
	if (!is_file($file)) {
		$out['problems'][] = 'No admin yet: credentials.php is missing from the private folder. Copy credentials.sample.php to credentials.php, fill it in and upload it (README, "First admin").';
		return $out;
	}
	$text = @file_get_contents($file);
	if ($text === false) {
		$out['problems'][] = 'credentials.php cannot be read by PHP (check its owner; mode 0600).';
		$out['blocked'] = 'credentials.php cannot be read.';
		return $out;
	}
	$first = strtok($text, "\n");
	if ($first === false || rtrim($first, "\r ") !== FAS_CRED_GUARD) {
		$out['problems'][] = 'credentials.php must start with the guard line from credentials.sample.php, so it cannot be read over the web. Logins are refused until it does.';
		$out['blocked'] = 'credentials.php has no guard line.';
		return $out;
	}
	if (function_exists('opcache_invalidate')) {
		@opcache_invalidate($file, true);   // the operator may have just uploaded it
	}
	try {
		$list = (static function (string $f) {
			return include $f;
		})($file);
	} catch (Throwable $e) {
		error_log('openNDS FAS: credentials.php: ' . $e->getMessage());
		$out['problems'][] = 'credentials.php has a PHP syntax error (line ' . (int)$e->getLine() . '). Compare it with credentials.sample.php.';
		$out['blocked'] = 'credentials.php cannot be read.';
		return $out;
	}
	if (!is_array($list)) {
		$out['problems'][] = 'credentials.php must return a list of admins, as in credentials.sample.php.';
		$out['blocked'] = 'credentials.php cannot be read.';
		return $out;
	}
	$out['raw'] = $list;
	foreach (array_values($list) as $i => $a) {
		$n = $i + 1;
		if (!is_array($a)) {
			$out['problems'][] = "credentials.php, admin $n: not a list of settings.";
			continue;
		}
		$u = strtolower(trim((string)($a['username'] ?? '')));
		$email = trim((string)($a['email'] ?? ''));
		$pw = $a['password'] ?? null;
		$hash = $a['password_hash'] ?? null;
		$at = strrpos($email, '@');
		$domain = $at === false ? '' : strtolower(substr($email, $at + 1));
		$who = $u === '' ? "admin $n" : "admin $n ($u)";
		$problem = null;
		if (!fas_valid_username($u)) {
			$problem = 'the user name must be 2 to 32 characters: lower-case letters, digits, dot, dash, underscore.';
		} elseif (in_array($u, FAS_CRED_SAMPLE_USERS, true)) {
			$problem = 'still the sample user name. Choose your own.';
		} elseif (isset($out['admins'][$u])) {
			$problem = 'the user name is listed twice.';
		} elseif ($email === '' || !filter_var($email, FILTER_VALIDATE_EMAIL)) {
			$problem = 'an email address is required (sign-in codes are emailed).';
		} elseif (in_array($domain, FAS_CRED_SAMPLE_DOMAINS, true)) {
			$problem = 'the email is still a sample address (' . $domain . ').';
		} elseif (($pw === null) === ($hash === null)) {
			$problem = "give either 'password' or 'password_hash', not both or neither.";
		} elseif ($pw !== null) {
			if (!is_string($pw) || $pw === FAS_CRED_SAMPLE_PASSWORD) {
				$problem = 'the password is still the sample one.';
			} elseif (($pp = fas_password_problem($pw)) !== null) {
				$problem = $pp;
			}
		} elseif (!is_string($hash) || (password_get_info($hash)['algo'] ?? null) === null || password_get_info($hash)['algo'] === 0) {
			$problem = "password_hash is not a password hash (make one with the form on the login page, or php -r, see the README).";
		}
		if ($problem !== null) {
			$out['problems'][] = "credentials.php, $who: $problem This admin cannot log in.";
			continue;
		}
		if ($pw !== null) {
			$out['plain'][$u] = $pw;
			$out['admins'][$u] = ['username' => $u, 'email' => $email, 'hash' => null];
		} else {
			$out['admins'][$u] = ['username' => $u, 'email' => $email, 'hash' => $hash];
		}
	}
	if ($out['admins'] === [] && $out['problems'] === []) {
		$out['problems'][] = 'No admin yet: credentials.php lists no admins.';
	}

	return $out;
}

/* Hash the plain passwords and write the file back without them. */
function fas_credentials_upgrade(array &$c): void
{
	$file = fas_credentials_file();
	$dir = dirname($file);
	if (!is_writable($file) || !is_writable($dir)) {
		foreach (array_keys($c['plain']) as $u) {
			unset($c['admins'][$u]);
		}
		$c['problems'][] = 'credentials.php holds a plain password, but PHP cannot rewrite the file to remove it. Every login is refused until you replace \'password\' with \'password_hash\' (make the hash with the form on the login page, or with php -r, see the README), or make the file writable by PHP.';
		$c['blocked'] = 'credentials.php still holds a plain password that PHP cannot remove. Replace it with its hash (form below, or see the README).';
		foreach ($c['plain'] as $u => $pw) {
			fas_wipe($c['plain'][$u]);
		}
		return;
	}

	$lock = @fopen(fas_data_dir() . '/credentials.lock.php', 'c');
	if ($lock !== false) {
		flock($lock, LOCK_EX);
	}
	// Read again under the lock: another request may have done it
	$again = fas_credentials_read();
	if ($again['plain'] !== [] && $again['blocked'] === null) {
		$entries = [];
		$hashed = [];
		foreach ($again['raw'] as $a) {
			$u = is_array($a) ? strtolower(trim((string)($a['username'] ?? ''))) : '';
			if (isset($again['plain'][$u])) {
				$a = ['username' => $u, 'email' => trim((string)$a['email']), 'password_hash' => password_hash($again['plain'][$u], fas_password_algo())];
				$hashed[] = $u;
			}
			$entries[] = $a;
		}
		if (fas_credentials_write($entries)) {
			foreach ($hashed as $u) {
				fas_audit('credentials_password_hashed', ['user' => $u, 'ip' => PHP_SAPI === 'cli' ? 'cli' : fas_client_ip(),
					'detail' => 'plain password in credentials.php replaced by its hash']);
			}
		} else {
			error_log('openNDS FAS: could not rewrite credentials.php');
		}
		foreach ($again['plain'] as $u => $pw) {
			fas_wipe($again['plain'][$u]);
		}
	}
	if ($lock !== false) {
		flock($lock, LOCK_UN);
		fclose($lock);
	}
	foreach ($c['plain'] as $u => $pw) {
		fas_wipe($c['plain'][$u]);
	}
	$fresh = fas_credentials_read();
	if ($fresh['plain'] !== []) {
		foreach (array_keys($fresh['plain']) as $u) {
			unset($fresh['admins'][$u]);
		}
		$fresh['problems'][] = 'credentials.php holds a plain password and could not be rewritten. Every login is refused until you replace it with its hash.';
		$fresh['blocked'] = 'credentials.php still holds a plain password that could not be removed. Replace it with its hash (form below, or see the README).';
	}
	$c = $fresh;
}

/* The file as the FAS writes it back (comments of the operator are not kept). */
function fas_credentials_text(array $entries): string
{
	$s = FAS_CRED_GUARD . "\n"
		. "/* openNDS FAS admins. Rewritten by the FAS on " . gmdate('Y-m-d H:i') . " UTC to replace plain\n"
		. " * passwords with their hashes. To add an admin, copy an entry and give\n"
		. " * it a password (12 characters or more; hashed at the next page load)\n"
		. " * or a password hash. To remove one, delete the entry.\n"
		. " * Keep the first line: it stops the file being read over the web. */\n"
		. "return [\n";
	foreach ($entries as $a) {
		if (!is_array($a)) {
			continue;
		}
		$s .= "\t[\n";
		foreach ($a as $k => $v) {
			if (is_string($k) && (is_string($v) || is_int($v) || is_bool($v))) {
				$s .= "\t\t" . var_export($k, true) . ' => ' . var_export($v, true) . ",\n";
			}
		}
		$s .= "\t],\n";
	}

	return $s . "];\n";
}

function fas_credentials_write(array $entries): bool
{
	$file = fas_credentials_file();
	$tmp = $file . '.' . fas_random_hex(6) . '.tmp';
	$old = umask(0077);
	$ok = @file_put_contents($tmp, fas_credentials_text($entries), LOCK_EX) !== false;
	umask($old);
	if (!$ok || !@chmod($tmp, 0600) || !@rename($tmp, $file)) {
		@unlink($tmp);
		return false;
	}
	if (function_exists('opcache_invalidate')) {
		@opcache_invalidate($file, true);
	}

	return true;
}

/* Setup is complete when there is at least one admin who can log in and
 * nothing in the file needs fixing. */
function fas_setup_complete(): bool
{
	$c = fas_credentials();

	return $c['admins'] !== [] && $c['problems'] === [] && $c['blocked'] === null;
}

function fas_admin_get(string $username): ?array
{
	return fas_credentials()['admins'][$username] ?? null;
}
