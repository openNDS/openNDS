<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: users, sessions, CSRF, login throttling and the
 * second step (design note 10.1, E9).
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

/* ---- Users: listed in private/credentials.php (lib/credentials.php) ---- */

function fas_valid_username(string $u): bool
{
	return preg_match('/^[a-z0-9][a-z0-9._-]{1,31}$/', $u) === 1;
}

function fas_password_algo()
{
	return defined('PASSWORD_ARGON2ID') ? PASSWORD_ARGON2ID : PASSWORD_BCRYPT;
}

function fas_password_problem(string $pw): ?string
{
	if (strlen($pw) < 12) {
		return 'The password must be at least 12 characters.';
	}
	if (strlen($pw) > 1024) {
		return 'The password is too long.';
	}

	return null;
}

/* A hash of a random password, made with the same algorithm, so a login
 * with an unknown user name takes as long as one with a known name. */
function fas_dummy_hash(): string
{
	$m = fas_store()->get('meta', 'dummy_hash');
	if ($m === null || password_needs_rehash($m['hash'], fas_password_algo())) {
		$m = ['hash' => password_hash(fas_random_hex(16), fas_password_algo())];
		fas_store()->put('meta', 'dummy_hash', $m);
	}

	return $m['hash'];
}

function fas_users_exist(): bool
{
	return fas_credentials()['admins'] !== [];
}

/* ---- Sessions ---- */

function fas_session_start(): void
{
	if (session_status() === PHP_SESSION_ACTIVE) {
		return;
	}
	$dir = fas_data_dir() . '/sessions';
	fas_private_mkdir($dir);
	session_save_path($dir);   // not the shared /tmp of a shared host
	ini_set('session.use_strict_mode', '1');
	ini_set('session.use_only_cookies', '1');
	ini_set('session.use_trans_sid', '0');
	ini_set('session.cookie_httponly', '1');
	ini_set('session.gc_maxlifetime', (string)(int)fas_cfg('session_max', 28800));
	ini_set('session.gc_probability', '1');
	ini_set('session.gc_divisor', '100');
	if (PHP_VERSION_ID < 80400) {
		ini_set('session.sid_length', '48');
		ini_set('session.sid_bits_per_character', '6');
	}
	$path = rtrim(str_replace('\\', '/', dirname((string)($_SERVER['SCRIPT_NAME'] ?? '/'))), '/') . '/';
	session_name(fas_is_https() ? '__Host-ondsfas' : 'ondsfas');
	session_set_cookie_params([
		'lifetime' => 0,
		'path' => fas_is_https() ? '/' : $path,   // __Host- needs path=/
		'secure' => fas_is_https(),
		'httponly' => true,
		'samesite' => 'Strict',
	]);
	session_start();

	$now = fas_now();
	if (isset($_SESSION['fas_user'])) {
		$idle = $now - (int)($_SESSION['fas_last'] ?? 0);
		$age = $now - (int)($_SESSION['fas_auth_at'] ?? 0);
		if ($idle > (int)fas_cfg('session_idle', 900) || $age > (int)fas_cfg('session_max', 28800)) {
			$user = $_SESSION['fas_user'];
			fas_session_end();
			fas_audit('session_timeout', ['user' => $user]);
			fas_session_start();
			$_SESSION['fas_flash'] = ['warn', 'You were logged out after a time without use. Please log in again.'];
			return;
		}
		$_SESSION['fas_last'] = $now;
	}
	if (isset($_SESSION['fas_pending']) && $now - (int)$_SESSION['fas_pending']['at'] > (int)fas_cfg('otp_ttl', 600)) {
		unset($_SESSION['fas_pending']);
	}
	if (empty($_SESSION['fas_csrf'])) {
		$_SESSION['fas_csrf'] = fas_random_hex(32);
	}
}

function fas_session_end(): void
{
	$_SESSION = [];
	if (session_status() === PHP_SESSION_ACTIVE) {
		$p = session_get_cookie_params();
		setcookie(session_name(), '', [
			'expires' => 1, 'path' => $p['path'], 'secure' => $p['secure'], 'httponly' => true, 'samesite' => 'Strict',
		]);
		session_destroy();
	}
}

function fas_user(): ?string
{
	return isset($_SESSION['fas_user']) ? (string)$_SESSION['fas_user'] : null;
}

/* ---- CSRF (every POST) ---- */

function fas_csrf_token(): string
{
	return (string)($_SESSION['fas_csrf'] ?? '');
}

function fas_csrf_ok(): bool
{
	$sent = $_POST['csrf'] ?? '';
	$want = fas_csrf_token();
	if (!is_string($sent) || $want === '' || !hash_equals($want, $sent)) {
		return false;
	}
	// Belt and braces: a browser that says where the form came from must say "here"
	$site = $_SERVER['HTTP_SEC_FETCH_SITE'] ?? '';
	if ($site !== '' && !in_array($site, ['same-origin', 'none'], true)) {
		return false;
	}
	$origin = $_SERVER['HTTP_ORIGIN'] ?? '';
	if ($origin !== '' && $origin !== 'null') {
		$host = parse_url($origin, PHP_URL_HOST) . (parse_url($origin, PHP_URL_PORT) ? ':' . parse_url($origin, PHP_URL_PORT) : '');
		if (strcasecmp($host, (string)($_SERVER['HTTP_HOST'] ?? '')) !== 0) {
			return false;
		}
	}

	return true;
}

/* ---- Throttling: per address and per account (table fail) ----
 * After n failures the next try is allowed after 2^(n-1) seconds, up to
 * throttle_max (15 minutes). Nothing sleeps: early tries are refused. */

function fas_fail_id(string $kind, string $v): string
{
	return hash('sha256', "$kind:" . strtolower($v));
}

/* Seconds to wait before another try, 0 if allowed now. */
function fas_throttle_wait(string $ip, string $username): int
{
	$s = fas_store();
	$now = fas_now();
	$wait = 0;
	foreach ([fas_fail_id('ip', $ip), fas_fail_id('user', $username)] as $id) {
		$r = $s->get('fail', $id);
		if ($r !== null) {
			$wait = max($wait, (int)$r['next'] - $now);
		}
	}

	return max(0, $wait);
}

function fas_throttle_fail(string $ip, string $username): void
{
	fas_tx(function (FasStore $s) use ($ip, $username) {
		$now = fas_now();
		foreach ([fas_fail_id('ip', $ip), fas_fail_id('user', $username)] as $id) {
			$r = $s->get('fail', $id) ?? ['n' => 0];
			$r['n'] = (int)$r['n'] + 1;
			$r['last'] = $now;
			$r['next'] = $now + min((int)fas_cfg('throttle_max', 900), 2 ** min($r['n'], 20));   // 2, 4, 8 ... s
			$s->put('fail', $id, $r);
		}
	});
}

function fas_throttle_clear_user(string $username): void
{
	fas_store()->del('fail', fas_fail_id('user', $username));
}

/* ---- Second step (E9). Email now; an authenticator app later. ---- */

interface FasSecondFactor
{
	public function id(): string;
	/** Start the step for $user (eg send the code). Returns a message for the page, or null on failure. */
	public function begin(array $user): ?string;
	/** Check what the user typed. */
	public function verify(array $user, string $input): bool;
}

final class FasEmailOtp implements FasSecondFactor
{
	public function id(): string
	{
		return 'email';
	}

	public function begin(array $user): ?string
	{
		$code = sprintf('%08d', random_int(0, 99999999));
		$salt = fas_random_hex(16);
		$_SESSION['fas_pending']['otp'] = [
			'salt' => $salt,
			'hash' => hash_hmac('sha256', $code, $salt),   // hashed at rest; the code is never stored
			'exp' => fas_now() + (int)fas_cfg('otp_ttl', 600),
			'tries' => 0,
		];
		$pretty = substr($code, 0, 4) . ' ' . substr($code, 4);
		$mins = intdiv((int)fas_cfg('otp_ttl', 600), 60);
		$site = (string)fas_cfg('site_name', 'openNDS FAS');
		$body = "Your sign-in code for $site is:\n\n    $pretty\n\n"
			. "It works once, for $mins minutes.\n\n"
			. 'Asked for from ' . fas_client_ip() . ' at ' . fas_time(fas_now()) . ".\n"
			. "If this was not you, someone knows your password: change it now\n"
			. "(a new password for {$user['username']} in credentials.php on the server).\n";
		$sent = fas_send_mail((string)$user['email'], "$site sign-in code $pretty", $body);
		fas_wipe($code);
		fas_wipe($pretty);
		if (!$sent) {
			return null;
		}
		$at = strpos((string)$user['email'], '@');
		$masked = substr((string)$user['email'], 0, 1) . '…' . substr((string)$user['email'], $at);

		return "We have emailed a sign-in code to $masked.";
	}

	public function verify(array $user, string $input): bool
	{
		$o = $_SESSION['fas_pending']['otp'] ?? null;
		if (!is_array($o)) {
			return false;
		}
		$code = fas_digits($input);
		$ok = strlen($code) === 8 && fas_now() <= (int)$o['exp']
			&& hash_equals((string)$o['hash'], hash_hmac('sha256', $code, (string)$o['salt']));
		if ($ok) {
			unset($_SESSION['fas_pending']['otp']);   // single use
			return true;
		}
		$_SESSION['fas_pending']['otp']['tries'] = (int)$o['tries'] + 1;
		if ($_SESSION['fas_pending']['otp']['tries'] >= (int)fas_cfg('otp_attempts', 5)) {
			unset($_SESSION['fas_pending']);    // start again from the password
		}

		return false;
	}
}

/* The emailed code is required for every admin (Rob: no 'none' option).
 * Hook: an authenticator app (RFC 6238) could be added here later. */
function fas_second_factor(array $user): FasSecondFactor
{
	return new FasEmailOtp();
}

/* ---- Login steps ---- */

/* Step 1. Returns [ok, message]. */
function fas_login_password(string $username, string $password): array
{
	$ip = fas_client_ip();
	$username = strtolower(trim($username));
	$wait = fas_throttle_wait($ip, $username);
	if ($wait > 0) {
		fas_audit('login_throttled', ['user' => $username, 'ip' => $ip, 'detail' => "try again in $wait s"]);
		return [false, "Too many failed logins. Try again in $wait seconds."];
	}
	$blocked = fas_credentials()['blocked'];
	if ($blocked !== null) {
		fas_audit('login_refused', ['user' => $username, 'ip' => $ip, 'detail' => 'setup incomplete: ' . $blocked]);
		return [false, 'Logins are refused until setup is complete: ' . $blocked];
	}
	$user = fas_valid_username($username) ? fas_admin_get($username) : null;
	// Same work whether or not the user exists
	$hash = $user['hash'] ?? fas_dummy_hash();
	$ok = password_verify($password, $hash) && $user !== null;
	if (!$ok) {
		fas_throttle_fail($ip, $username);
		fas_audit('login_failed', ['user' => $username, 'ip' => $ip, 'detail' => 'wrong user name or password']);
		return [false, 'Wrong user name or password.'];
	}
	session_regenerate_id(true);
	$_SESSION['fas_pending'] = ['user' => $username, 'at' => fas_now()];
	$msg = fas_second_factor($user)->begin($user);
	if ($msg === null) {
		unset($_SESSION['fas_pending']);
		fas_audit('otp_send_failed', ['user' => $username, 'ip' => $ip]);
		return [false, 'The sign-in code could not be sent. Check mail_from in config.php and the server mail log.'];
	}
	fas_audit('login_password_ok', ['user' => $username, 'ip' => $ip, 'detail' => 'second step sent']);

	return [true, $msg];
}

/* Step 2. Returns [ok, message]. */
function fas_login_second(string $input): array
{
	$ip = fas_client_ip();
	$username = (string)($_SESSION['fas_pending']['user'] ?? '');
	if ($username === '') {
		return [false, 'Please log in again.'];
	}
	$wait = fas_throttle_wait($ip, $username);
	if ($wait > 0) {
		return [false, "Too many failed tries. Try again in $wait seconds."];
	}
	$user = fas_admin_get($username);
	if ($user === null || !fas_second_factor($user)->verify($user, $input)) {
		fas_throttle_fail($ip, $username);
		fas_audit('login_failed', ['user' => $username, 'ip' => $ip, 'detail' => 'wrong or expired sign-in code']);
		return [false, isset($_SESSION['fas_pending']) ? 'Wrong or expired code.' : 'Too many wrong codes. Please log in again.'];
	}
	fas_throttle_clear_user($username);
	unset($_SESSION['fas_pending']);
	session_regenerate_id(true);
	$_SESSION['fas_user'] = $username;
	$_SESSION['fas_auth_at'] = fas_now();
	$_SESSION['fas_last'] = fas_now();
	$_SESSION['fas_csrf'] = fas_random_hex(32);
	fas_audit('login', ['user' => $username, 'ip' => $ip]);

	return [true, ''];
}
