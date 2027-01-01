<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: the controller for public/admin.php.
 * GET shows pages and never changes anything. Every change is a POST with
 * the session's CSRF token, then a redirect (POST, redirect, GET).
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

require_once __DIR__ . '/view.php';

function fas_security_headers(): void
{
	header("Content-Security-Policy: default-src 'none'; style-src 'self'; img-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'");
	header('X-Frame-Options: DENY');
	header('X-Content-Type-Options: nosniff');
	header('Referrer-Policy: no-referrer');
	header('Cache-Control: no-store, max-age=0');
	header('Pragma: no-cache');
	header('Cross-Origin-Opener-Policy: same-origin');
	header('Cross-Origin-Resource-Policy: same-origin');
	header('Permissions-Policy: camera=(), microphone=(), geolocation=(), interest-cohort=()');
	if (fas_is_https()) {
		header('Strict-Transport-Security: max-age=31536000');
	}
	header_remove('X-Powered-By');
}

function fas_redirect(string $page = 'requests'): void
{
	header('Location: admin.php?p=' . rawurlencode($page), true, 303);
	exit;
}

function fas_flash(string $lvl, string $text): void
{
	$_SESSION['fas_flash'] = [$lvl, $text];
}

/* Banners shown on every logged-in page */
function fas_banners(): array
{
	$out = [];
	$exp = fas_store()->get('meta', 'exposure');
	if ($exp && $exp['level'] === 'danger') {
		$out[] = ['danger', fas_h($exp['text']) . ' <a href="admin.php?p=key">Details</a>'];
	} elseif ($exp && $exp['level'] === 'warn') {
		$out[] = ['warn', fas_h($exp['text']) . ' <a href="admin.php?p=key">Details</a>'];
	}
	$why = '';
	$m = fas_master_load($why);
	$meta = fas_store()->get('meta', 'master');
	if ($m === null && $meta !== null) {
		$out[] = ['danger', 'The master key (fingerprint ' . fas_h($meta['fingerprint']) . ') cannot be loaded: ' . fas_h($why) . ' Restore it from the backup into ' . fas_h(fas_key_dir()) . '. Only if it is lost for good, make a new one with php bin/new-master-key.php (every router must then enrol again).'];
	} elseif ($m === null) {
		$out[] = ['danger', 'Master key: ' . fas_h($why) . ' Approvals and enrolment are refused until it loads.'];
	} elseif ($meta !== null && !hash_equals((string)$meta['fingerprint'], opennds_master_fingerprint($m))) {
		$out[] = ['danger', 'The master key file has changed (fingerprint was ' . fas_h($meta['fingerprint']) . ', now ' . fas_h(opennds_master_fingerprint($m)) . '). Routers enrolled with the old key will be refused. If this was not you, investigate now.'];
	} elseif (($kc = fas_store()->get('meta', 'keycheck')) && !$kc['ok']) {
		$out[] = ['danger', 'The ikm line in the master key file does not belong to the master key, so router keys are wrong. Restore the key file from the backup (the ikm line can be left out: it is added again at the next login).'];
	} elseif (fas_store()->get('meta', 'master_backup') === null) {
		$out[] = ['warn', 'The master key has no backup yet. <a href="admin.php?p=key">Download it once</a>.'];
	}
	fas_wipe($m);
	if (!fas_is_https()) {
		$out[] = ['warn', 'This page is not on HTTPS (dev_allow_http is on). Never use this on a real server.'];
	}

	return $out;
}

/* After a full login: make the master key if there has never been one,
 * then test it over the web (E1). A key that was made before and is now
 * missing is never silently replaced: that would cut off every router. */
function fas_after_login(string $user): void
{
	$why = '';
	$meta = fas_store()->get('meta', 'master');
	if ($meta === null) {
		if (fas_master_create($why)) {
			$m = fas_master_load();
			$fp = $m ? opennds_master_fingerprint($m) : '?';
			fas_wipe($m);
			fas_store()->put('meta', 'master', ['fingerprint' => $fp, 'created_at' => fas_now(), 'created_by' => $user]);
			fas_store()->del('meta', 'master_backup');
			fas_audit('master_key_created', ['user' => $user, 'detail' => "fingerprint $fp in " . fas_key_dir()]);
			fas_flash('ok', 'A new master key has been made. Download its backup once from the Master key page.');
		} elseif ($why !== '') {
			fas_audit('master_key_error', ['user' => $user, 'detail' => $why]);
		} else {
			// A key file was put there by hand (eg a restored backup): adopt it
			$m = fas_master_load();
			if ($m !== null) {
				fas_store()->put('meta', 'master', ['fingerprint' => opennds_master_fingerprint($m), 'created_at' => fas_now(), 'created_by' => "$user (existing file)"]);
				fas_audit('master_key_adopted', ['user' => $user, 'detail' => 'fingerprint ' . opennds_master_fingerprint($m)]);
			}
			fas_wipe($m);
		}
	} elseif (fas_master_load() === null) {
		fas_audit('master_key_missing', ['user' => $user, 'detail' => "the key with fingerprint {$meta['fingerprint']} cannot be loaded"]);
	}
	// A key file without the ikm gets it now (once), then the ikm is checked
	// against the master key: one PBKDF2 per login, none per poll.
	$ikm = fas_key_ikm();
	fas_wipe($ikm);
	$check = fas_key_check();
	if ($check !== null) {
		fas_store()->put('meta', 'keycheck', ['ok' => $check, 't' => fas_now()]);
		if (!$check) {
			fas_audit('master_key_ikm_mismatch', ['user' => $user, 'detail' => 'the ikm line in the key file does not belong to the master key']);
		}
	}
	$exp = fas_exposure_check();
	fas_store()->put('meta', 'exposure', $exp);
	if ($exp['level'] !== 'ok') {
		fas_audit('exposure_' . $exp['level'], ['user' => $user, 'detail' => $exp['text']]);
	}
}

function fas_pending_count(): int
{
	return count(array_filter(fas_store()->all('requests'), function ($r) {
		return $r['state'] === 'pending';
	}));
}

function fas_admin_main(): void
{
	fas_security_headers();
	header('Content-Type: text/html; charset=utf-8');

	if (!fas_is_https() && !fas_cfg('dev_allow_http')) {
		echo fas_page_message('HTTPS only', 'The admin page only works over HTTPS. Open it with https:// .', 403);
		return;
	}
	try {
		fas_store();
	} catch (Throwable $e) {
		error_log('openNDS FAS: ' . $e->getMessage());
		echo fas_page_message('Setup problem', 'The data folder cannot be used. Run php bin/selfcheck.php on the server.', 500);
		return;
	}

	fas_session_start();
	$method = $_SERVER['REQUEST_METHOD'] ?? 'GET';

	if ($method === 'POST') {
		if (!fas_csrf_ok()) {
			fas_audit('csrf_refused', ['user' => fas_user(), 'detail' => 'POST without a valid CSRF token']);
			echo fas_page_message('Form expired', 'The form was too old or did not come from this page. Go back, reload and try again.', 400);
			return;
		}
		fas_admin_post((string)($_POST['do'] ?? ''));
		return;
	}
	if ($method !== 'GET' && $method !== 'HEAD') {
		http_response_code(405);
		return;
	}

	$user = fas_user();
	if ($user === null) {
		if (!fas_users_exist()) {
			echo fas_page_setup();
		} elseif (isset($_SESSION['fas_pending']['user'], $_SESSION['fas_pending']['otp'])) {
			echo fas_page_otp((string)($_SESSION['fas_pending']['info'] ?? 'We have emailed you a sign-in code.'));
		} else {
			echo fas_page_login();
		}
		return;
	}
	if (fas_admin_get($user) === null) {   // removed from credentials.php
		fas_session_end();
		fas_redirect('login');
	}

	fas_housekeeping();
	$p = (string)($_GET['p'] ?? 'requests');
	$banners = fas_banners();
	switch ($p) {
		case 'routers':
			echo fas_page_routers($banners, fas_pending_count());
			break;
		case 'audit':
			echo fas_page_audit($banners, fas_pending_count(), max(0, min(100000, (int)($_GET['page'] ?? 0))));
			break;
		case 'key':
			echo fas_page_key($banners, fas_pending_count());
			break;
		case 'check':
			echo fas_page_check($banners, fas_pending_count());
			break;
		default:
			echo fas_page_requests($banners);
	}
}

function fas_post_str(string $name, int $max = 1024): string
{
	$v = $_POST[$name] ?? '';

	return is_string($v) ? substr($v, 0, $max) : '';
}

function fas_admin_post(string $do): void
{
	$user = fas_user();

	// Before login
	if ($do === 'login') {
		if ($user !== null) {
			fas_redirect();
		}
		[$ok, $msg] = fas_login_password(fas_post_str('username', 64), fas_post_str('password', 1024));
		if ($ok) {
			$_SESSION['fas_pending']['info'] = $msg;
		} else {
			fas_flash('error', $msg);
		}
		fas_redirect('login');
	}
	if ($do === 'otp') {
		[$ok, $msg] = fas_login_second(fas_post_str('code', 32));
		if (!$ok) {
			fas_flash('error', $msg);
			fas_redirect('login');
		}
		fas_after_login((string)fas_user());
		fas_redirect();
	}
	if ($do === 'restart') {
		unset($_SESSION['fas_pending']);
		fas_redirect('login');
	}
	if ($do === 'make_hash') {
		fas_admin_make_hash();
		return;
	}

	if ($user === null) {
		fas_flash('error', 'Please log in.');
		fas_redirect('login');
	}

	switch ($do) {
		case 'logout':
			fas_audit('logout', ['user' => $user]);
			fas_session_end();
			fas_redirect('login');
			break;
		case 'approve':
			[$ok, $msg] = fas_action_approve(fas_post_str('request_id', 64), fas_post_str('code', 65), $user);
			fas_flash($ok ? 'ok' : 'error', $msg);
			fas_redirect('requests');
			break;
		case 'reject':
			[$ok, $msg] = fas_action_reject(fas_post_str('request_id', 64), fas_post_str('reason', 400), $user);
			fas_flash($ok ? 'ok' : 'error', $msg);
			fas_redirect('requests');
			break;
		case 'disable':
			[$ok, $msg] = fas_action_disable(fas_post_str('gatewayhash', 64), fas_post_str('reason', 400), $user);
			fas_flash($ok ? 'ok' : 'error', $msg);
			fas_redirect('routers');
			break;
		case 'reenable':
			[$ok, $msg] = fas_action_reenable(fas_post_str('gatewayhash', 64), $user);
			fas_flash($ok ? 'ok' : 'error', $msg);
			fas_redirect('routers');
			break;
		case 'delete':
			[$ok, $msg] = fas_action_delete(fas_post_str('gatewayhash', 64), $user);
			fas_flash($ok ? 'ok' : 'error', $msg);
			fas_redirect('routers');
			break;
		case 'recheck':
			$exp = fas_exposure_check();
			fas_store()->put('meta', 'exposure', $exp);
			fas_audit('exposure_check', ['user' => $user, 'detail' => $exp['level'] . ': ' . $exp['text']]);
			fas_flash($exp['level'] === 'ok' ? 'ok' : 'error', $exp['text']);
			fas_redirect('key');
			break;
		case 'key_backup':
			fas_admin_key_backup($user);
			break;
		case 'key_backup_skip':
			$done = fas_tx(function (FasStore $s) use ($user) {
				if ($s->get('meta', 'master_backup') !== null) {
					return false;
				}
				$s->put('meta', 'master_backup', ['t' => fas_now(), 'user' => $user, 'skipped' => true]);
				return true;
			});
			if ($done) {
				fas_audit('master_key_backup_declined', ['user' => $user]);
			}
			fas_redirect('key');
			break;
		default:
			fas_redirect();
	}
}

/* The one-off backup download (E1). Marked as done before it is sent, so
 * two clicks can never give two copies. */
function fas_admin_key_backup(string $user): void
{
	$m = fas_master_load();
	if ($m === null) {
		fas_flash('error', 'There is no master key to back up.');
		fas_redirect('key');
	}
	$first = fas_tx(function (FasStore $s) use ($user) {
		if ($s->get('meta', 'master_backup') !== null) {
			return false;
		}
		$s->put('meta', 'master_backup', ['t' => fas_now(), 'user' => $user, 'skipped' => false]);
		return true;
	});
	if (!$first) {
		fas_wipe($m);
		fas_flash('error', 'The backup has already been downloaded (or declined). It is offered only once.');
		fas_redirect('key');
	}
	$fp = opennds_master_fingerprint($m);
	$ikm = fas_key_ikm();
	$ikm = $ikm ?? opennds_ikm($m);
	fas_audit('master_key_backup', ['user' => $user, 'detail' => "backup downloaded, fingerprint $fp"]);
	header('Content-Type: text/plain; charset=utf-8');
	header('Content-Disposition: attachment; filename="opennds-fas-master-key-' . $fp . '.txt"');
	echo "# openNDS v12 FAS master key. Keep this offline and secret.\n"
		. "# Fingerprint: $fp\n"
		. '# Made by ' . fas_cfg('site_name') . ', downloaded ' . gmdate('Y-m-d H:i') . " UTC by $user.\n"
		. "# Line 1 is the master key. The ikm= line is PBKDF2 of it (as secret as the key;\n"
		. "# it can be left out and is then worked out again).\n"
		. "# To restore: copy this whole file to key_dir/master.key and chmod 0400.\n"
		. fas_key_material_text($m, $ikm);
	fas_wipe($m);
	fas_wipe($ikm);
	exit;
}

/* While setup is not complete: make a password hash to paste into
 * credentials.php, for operators without a shell. Nothing is stored. */
function fas_admin_make_hash(): void
{
	if (fas_setup_complete()) {
		fas_flash('error', 'Setup is complete, so the hash form is off. Put a plain password in credentials.php instead: it is hashed at the next page load.');
		fas_redirect('login');
	}
	$ip = fas_client_ip();
	// Hashing is slow on purpose: at most 5 a minute from one address, 20 in all
	if (!fas_rate_ok("make-hash:$ip", 5, 60) || !fas_rate_ok('make-hash', 20, 60)) {
		fas_flash('error', 'Too many tries. Wait a minute and try again.');
		fas_redirect('login');
	}
	$pw = fas_post_str('password', 1025);
	$problem = fas_password_problem($pw) ?? ($pw !== fas_post_str('password2', 1025) ? 'The two passwords differ.' : null);
	if ($problem !== null) {
		fas_wipe($pw);
		fas_flash('error', $problem);
		fas_redirect('login');
	}
	$hash = password_hash($pw, fas_password_algo());
	fas_wipe($pw);
	fas_audit('password_hash_made', ['user' => null, 'ip' => $ip, 'detail' => 'hash form used during setup (nothing stored)']);
	echo fas_page_hash($hash);
	exit;
}
