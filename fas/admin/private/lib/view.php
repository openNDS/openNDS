<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: the pages. Plain HTML, no JavaScript, the look of
 * the v12 design kit (assets/admin.css is splash.css plus a few rules).
 * Everything from a router or a user is escaped with fas_h().
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

function fas_short_hash(?string $gh, int $n = 12): string
{
	if ($gh === null || $gh === '') {
		return '—';
	}

	return '<abbr class="mono" title="' . fas_h($gh) . '">' . fas_h(substr($gh, 0, $n)) . '…</abbr>';
}

function fas_name(?string $enc): string
{
	return '<bdi>' . fas_h(fas_clean_text(trim(rawurldecode((string)$enc)))) . '</bdi>';
}

function fas_csrf_field(): string
{
	return '<input type="hidden" name="csrf" value="' . fas_h(fas_csrf_token()) . '">';
}

function fas_stat(string $label, string $html): string
{
	return '<div class="stat"><dt>' . fas_h($label) . '</dt><dd>' . $html . '</dd></div>';
}

function fas_layout(string $title, string $body, string $current = '', array $opt = []): string
{
	$site = (string)fas_cfg('site_name', 'openNDS FAS');
	$user = fas_user();
	$nav = '';
	if ($user !== null) {
		$items = ['requests' => 'Requests', 'routers' => 'Routers', 'audit' => 'Audit log', 'key' => 'Master key', 'check' => 'Self-check'];
		$nav = '<nav class="nav" aria-label="Admin pages"><ul class="nav__list">';
		foreach ($items as $p => $label) {
			$cur = $p === $current ? ' aria-current="page"' : '';
			$extra = ($p === 'requests' && !empty($opt['pending'])) ? ' <span class="count">' . (int)$opt['pending'] . '</span>' : '';
			$nav .= '<li><a class="nav__link" href="admin.php?p=' . $p . '"' . $cur . '>' . fas_h($label) . $extra . '</a></li>';
		}
		$nav .= '</ul><form class="nav__out" method="post" action="admin.php">' . fas_csrf_field()
			. '<input type="hidden" name="do" value="logout"><button class="btn btn--quiet" type="submit">Log out</button></form></nav>';
	}

	$banners = '';
	// Until setup is complete, on every page (README, "First admin")
	try {
		$setup = fas_credentials();
		foreach ($setup['problems'] as $text) {
			$banners .= '<div class="banner banner--danger" role="alert"><p><b>Setup is not complete.</b> ' . fas_h($text) . '</p></div>';
		}
	} catch (Throwable $e) {
		error_log('openNDS FAS: ' . $e->getMessage());
	}
	foreach ($opt['banners'] ?? [] as [$lvl, $text]) {
		$banners .= '<div class="banner banner--' . fas_h($lvl) . '" role="' . ($lvl === 'danger' ? 'alert' : 'status') . '"><p>' . $text . '</p></div>';
	}
	if (!empty($_SESSION['fas_flash'])) {
		[$lvl, $text] = $_SESSION['fas_flash'];
		unset($_SESSION['fas_flash']);
		$banners .= '<div class="banner banner--' . fas_h($lvl) . '" role="' . ($lvl === 'ok' ? 'status' : 'alert') . '"><p>' . fas_h($text) . '</p></div>';
	}

	$foot = $user !== null ? 'Signed in as <b>' . fas_h($user) . '</b>. Times are ' . fas_h((string)fas_cfg('timezone', 'UTC')) . '.' : 'Admin access only. Every login is logged.';

	return '<!DOCTYPE html>
<html lang="en" dir="ltr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="robots" content="noindex, nofollow">
<title>' . fas_h($title) . ' — ' . fas_h($site) . '</title>
<link rel="stylesheet" href="assets/admin.css">
<link rel="icon" href="assets/favicon.png" type="image/png">
</head>
<body>
<a class="skip" href="#main">Skip to content</a>
<div class="wrap' . ($user !== null ? ' wrap--wide' : '') . '">
<header class="brand">
<img class="logo" src="assets/logo.png" width="200" height="99" alt="openNDS">
<p class="brand__name">' . fas_h($site) . ' · router enrolment</p>
</header>
' . $nav . $banners . '
<main id="main">
' . $body . '
</main>
<footer class="foot"><p>' . $foot . '</p></footer>
</div>
</body>
</html>
';
}

/* ---- Before login ---- */

function fas_page_login(): string
{
	$b = '<p class="kicker">Admin</p><h1 class="title">Log in</h1>
<p class="lede">Step 1 of 2. A one-time code is then emailed to you.</p>
<form class="form" method="post" action="admin.php">' . fas_csrf_field() . '
<input type="hidden" name="do" value="login">
<div class="field"><label for="username">User name</label>
<input class="input" type="text" id="username" name="username" autocomplete="username" autocapitalize="none" autocorrect="off" spellcheck="false" required maxlength="32"></div>
<div class="field"><label for="password">Password</label>
<input class="input" type="password" id="password" name="password" autocomplete="current-password" required maxlength="1024"></div>
<button class="btn" type="submit">Continue</button>
</form>' . fas_hash_form();

	return fas_layout('Log in', $b);
}

function fas_page_otp(string $info): string
{
	$b = '<p class="kicker">Admin</p><h1 class="title">Enter your sign-in code</h1>
<p class="lede">Step 2 of 2. ' . fas_h($info) . ' It works once and runs out after ' . intdiv((int)fas_cfg('otp_ttl', 600), 60) . ' minutes.</p>
<form class="form" method="post" action="admin.php">' . fas_csrf_field() . '
<input type="hidden" name="do" value="otp">
<div class="field"><label for="code">Sign-in code (8 digits)</label>
<input class="input input--code" type="text" id="code" name="code" inputmode="numeric" autocomplete="one-time-code" pattern="[0-9 ]{8,9}" maxlength="9" required aria-describedby="code-help"></div>
<p class="hint" id="code-help">No email? Check the spam folder, then start again.</p>
<button class="btn" type="submit">Log in</button>
</form>
<form class="form form--after" method="post" action="admin.php">' . fas_csrf_field() . '
<input type="hidden" name="do" value="restart"><button class="btn btn--quiet" type="submit">Start again</button></form>';

	return fas_layout('Sign-in code', $b);
}

/* The setup steps, shown while no admin can log in (README, "First admin"). */
function fas_page_setup(): string
{
	$b = '<p class="kicker">First start</p><h1 class="title">No admin users yet</h1>
<p class="lede">There is no default login and no setup page: the first admin is made by uploading a file.</p>
<ol class="steps">
<li>On your computer, copy <code>credentials.sample.php</code> (in the private folder) to <code>credentials.php</code>.</li>
<li>Open it in a text editor. Put in your user name, your email address (required: sign-in codes are emailed) and a password of 12 characters or more. Keep the first line as it is.</li>
<li>Upload <code>credentials.php</code> by SFTP into the private folder, next to <code>config.php</code>.</li>
<li>Reload this page. The FAS replaces the password in the file with its hash at once. If it cannot (the file is not writable by PHP), make the hash with the form below and put it in the file as <code>\'password_hash\' =&gt; \'…\'</code> instead.</li>
<li>Delete the copy with the plain password from your computer.</li>
</ol>' . fas_hash_form();

	return fas_layout('Setup', $b);
}

/* Only while setup is not complete. */
function fas_hash_form(): string
{
	if (fas_setup_complete()) {
		return '';
	}

	return '<h2 class="sub" id="hash">Make a password hash</h2>
<p class="soft">For hosts where PHP cannot rewrite credentials.php. The password is not stored or logged; only the hash is shown. This form is only here until setup is complete.</p>
<form class="form" method="post" action="admin.php">' . fas_csrf_field() . '
<input type="hidden" name="do" value="make_hash">
<div class="field"><label for="hpw">Password (12 characters or more)</label>
<input class="input" type="password" id="hpw" name="password" autocomplete="new-password" minlength="12" maxlength="1024" required></div>
<div class="field"><label for="hpw2">Password again</label>
<input class="input" type="password" id="hpw2" name="password2" autocomplete="new-password" minlength="12" maxlength="1024" required></div>
<button class="btn btn--quiet" type="submit">Make the hash</button>
</form>';
}

function fas_page_hash(string $hash): string
{
	$b = '<p class="kicker">Setup</p><h1 class="title">Password hash</h1>
<p class="lede">In credentials.php, replace the <code>\'password\'</code> line of your admin with this line (single quotes, as shown), upload the file again and reload the admin page:</p>
<pre class="code">\'password_hash\' =&gt; \'' . fas_h($hash) . '\',</pre>
<p><a href="admin.php">Back to the admin page</a></p>';

	return fas_layout('Password hash', $b);
}

function fas_request_warnings(array $r, array $all, array $routers): array
{
	$w = [];
	foreach ($all as $id => $o) {
		if ($id !== $r['request_id'] && $o['state'] === 'pending' && $o['gatewayhash'] === $r['gatewayhash']) {
			$w[] = 'Another request is waiting for the same gateway hash. Only one of them can be the real router: check the pairing code carefully.';
			break;
		}
	}
	$rt = $routers[$r['gatewayhash']] ?? null;
	if ($rt !== null && in_array($rt['state'], ['approved', 'working'], true)) {
		$w[] = 'This gateway hash is already ' . fas_h($rt['state']) . '. Someone may be pretending to be that router. Approving gives a new key and the router now in use stops working.';
	} elseif ($rt !== null && $rt['state'] === 'disabled') {
		$w[] = 'This router was disabled on ' . fas_h(fas_time($rt['disabled_at'])) . ($rt['disabled_reason'] ? ' (' . fas_h($rt['disabled_reason']) . ')' : '') . '. Approving enables it again with a new key.';
	}
	if (fas_mac_in_name($r['gatewayname']) !== $r['gatewaymac']) {
		$w[] = 'The MAC address in the gateway name differs from the gateway MAC.';
	}

	return $w;
}

function fas_page_requests(array $banners): string
{
	$s = fas_store();
	$all = $s->all('requests');
	$routers = $s->all('routers');
	$pending = array_filter($all, function ($r) {
		return $r['state'] === 'pending';
	});
	uasort($pending, function ($a, $b) {
		return $b['received_at'] <=> $a['received_at'];
	});

	$b = '<p class="kicker">Join requests</p><h1 class="title">Requests waiting (' . count($pending) . ')</h1>
<p class="lede">Approve a router only with the pairing code shown by the router itself. Ask someone on site (eg the shop staff) to connect a phone to the router\'s Wi-Fi: the page that opens says &quot;Portal configuration pending. If this persists, please inform a responsible person. Pairing code: 1234 5678&quot;. Technical users can also read it with <code>opennds status</code> on the router.</p>';
	if (!$pending) {
		$b .= '<p class="empty">No requests are waiting. A router with <code>option fas_enrol \'1\'</code> sends one when it starts.</p>';
	}
	foreach ($pending as $id => $r) {
		$hid = 'r-' . fas_h(substr($id, 0, 12));
		$b .= '<article class="card" aria-labelledby="' . $hid . '"><h2 class="card__title" id="' . $hid . '">' . fas_name($r['gatewayname']) . '</h2>';
		$warn = fas_request_warnings($r, $all, $routers);
		if ($warn) {
			$b .= '<ul class="warnlist" aria-label="Warnings">';
			foreach ($warn as $w) {
				$b .= '<li>' . $w . '</li>';
			}
			$b .= '</ul>';
		}
		$b .= '<dl class="stats stats--grid">'
			. fas_stat('MAC', '<span class="mono">' . fas_h(implode(':', str_split($r['gatewaymac'], 2))) . '</span>')
			. fas_stat('Gateway hash', fas_short_hash($r['gatewayhash']))
			. fas_stat('Hostname', fas_name($r['hostname']))
			. fas_stat('Model', $r['model'] === '' ? '—' : fas_name($r['model']))
			. fas_stat('openNDS', fas_h($r['version']))
			. fas_stat('Gateway address', '<span class="mono">' . fas_h($r['gatewayaddress']) . '</span>')
			. fas_stat('Sent from', '<span class="mono">' . fas_h($r['source_ip']) . '</span>')
			. fas_stat('Received', fas_h(fas_time($r['received_at'])))
			. fas_stat('Last poll', fas_h(fas_time($r['last_poll_at'])));
		if (fas_cfg('show_pairing_code', false)) {
			$b .= fas_stat('Pairing code', '<span class="mono">' . fas_h($r['pairing_code']) . '</span>');
		}
		if ((int)$r['wrong_codes'] > 0) {
			$b .= fas_stat('Wrong codes', (int)$r['wrong_codes'] . ' of ' . (int)fas_cfg('pairing_attempts', 3));
		}
		$b .= '</dl>
<div class="actions">
<form class="form act act--main" method="post" action="admin.php">' . fas_csrf_field() . '
<input type="hidden" name="do" value="approve"><input type="hidden" name="request_id" value="' . fas_h($id) . '">
<div class="field"><label for="code-' . fas_h($id) . '">Pairing code shown on the router</label>
<input class="input input--code" type="text" id="code-' . fas_h($id) . '" name="code" inputmode="numeric" autocomplete="off" spellcheck="false" placeholder="1234 5678" pattern="\s*[0-9]{4}[\s\-]*[0-9]{4}\s*" maxlength="16" required aria-describedby="code-help-' . fas_h($id) . '">
<p class="hint" id="code-help-' . fas_h($id) . '">Ask someone on site to connect to the router\'s Wi-Fi and read the code shown on its &quot;Portal configuration pending&quot; page as <span class="mono">Pairing code: 1234 5678</span> (8 digits; with or without the space). Or run <code>opennds status</code> on the router. The code is not shown here on purpose: typing it proves the request is from that router.</p></div>
<button class="btn" type="submit">Approve</button>
</form>
<form class="form act" method="post" action="admin.php">' . fas_csrf_field() . '
<input type="hidden" name="do" value="reject"><input type="hidden" name="request_id" value="' . fas_h($id) . '">
<div class="field"><label for="why-' . fas_h($id) . '">Reason (optional)</label>
<input class="input" type="text" id="why-' . fas_h($id) . '" name="reason" maxlength="200" autocomplete="off"></div>
<button class="btn btn--quiet" type="submit">Reject</button>
</form>
</div></article>';
	}

	$done = array_filter($all, function ($r) {
		return $r['state'] !== 'pending';
	});
	uasort($done, function ($a, $b) {
		return max($b['decided_at'] ?? 0, $b['expired_at'] ?? 0, $b['received_at']) <=> max($a['decided_at'] ?? 0, $a['expired_at'] ?? 0, $a['received_at']);
	});
	if ($done) {
		$b .= '<h2 class="sub">Recent decisions</h2><ul class="rows">';
		foreach (array_slice($done, 0, 10, true) as $id => $r) {
			$b .= '<li class="row"><span class="pill pill--' . fas_h($r['state']) . '">' . fas_h($r['state']) . '</span> '
				. fas_name($r['gatewayname']) . ' <span class="soft">' . fas_h(fas_time($r['decided_at'] ?? $r['expired_at'] ?? $r['received_at']))
				. (isset($r['decided_by']) ? ' by ' . fas_h($r['decided_by']) : '') . (!empty($r['reason']) ? ' · ' . fas_h($r['reason']) : '') . '</span></li>';
		}
		$b .= '</ul>';
	}

	return fas_layout('Requests', $b, 'requests', ['banners' => $banners, 'pending' => count($pending)]);
}

function fas_page_routers(array $banners, int $pending): string
{
	$routers = array_filter(fas_store()->all('routers'), function ($r) {
		return $r['state'] !== 'deleted';
	});
	uasort($routers, function ($a, $b) {
		return strcmp(rawurldecode((string)$a['gatewayname']), rawurldecode((string)$b['gatewayname']));
	});
	$counts = array_count_values(array_column($routers, 'state'));
	$b = '<p class="kicker">Routers</p><h1 class="title">Routers (' . count($routers) . ')</h1>
<p class="lede">' . (int)($counts['working'] ?? 0) . ' working, ' . (int)($counts['approved'] ?? 0) . ' approved and waiting to confirm, ' . (int)($counts['disabled'] ?? 0) . ' disabled. Disabling a router stops its logins at once; the router logs its clients out when it next hears from the FAS.</p>';
	if (!$routers) {
		$b .= '<p class="empty">No routers yet. Approve a join request first.</p>';
	}
	foreach ($routers as $gh => $r) {
		$hid = 'g-' . fas_h(substr($gh, 0, 12));
		$b .= '<article class="card" aria-labelledby="' . $hid . '"><h2 class="card__title" id="' . $hid . '"><span class="pill pill--' . fas_h($r['state']) . '">' . fas_h($r['state']) . '</span> ' . fas_name($r['gatewayname']) . '</h2>
<dl class="stats stats--grid">'
			. fas_stat('MAC', '<span class="mono">' . fas_h(implode(':', str_split((string)$r['gatewaymac'], 2))) . '</span>')
			. fas_stat('Gateway hash', fas_short_hash($gh))
			. fas_stat('Hostname', fas_name($r['hostname']))
			. fas_stat('openNDS', fas_h($r['version']))
			. fas_stat('Key generation', (string)(int)$r['generation'])
			. fas_stat('Approved', fas_h(fas_time($r['approved_at'])) . ' by ' . fas_h($r['approved_by']))
			. fas_stat('Key confirmed', fas_h(fas_time($r['confirmed_at'])))
			. fas_stat('Last seen', fas_h(fas_time($r['last_seen_at'])) . ($r['last_seen_ip'] ? ' from <span class="mono">' . fas_h($r['last_seen_ip']) . '</span>' : ''));
		if ($r['state'] === 'disabled') {
			$b .= fas_stat('Disabled', fas_h(fas_time($r['disabled_at'])) . ' by ' . fas_h($r['disabled_by']) . ($r['disabled_reason'] ? ' · ' . fas_h($r['disabled_reason']) : ''));
		}
		$b .= '</dl><div class="actions">';
		$hidden = fas_csrf_field() . '<input type="hidden" name="gatewayhash" value="' . fas_h($gh) . '">';
		if (in_array($r['state'], ['approved', 'working'], true)) {
			$b .= '<form class="form act" method="post" action="admin.php">' . $hidden . '<input type="hidden" name="do" value="disable">
<div class="field"><label for="dr-' . fas_h($gh) . '">Reason for disabling (optional)</label>
<input class="input" type="text" id="dr-' . fas_h($gh) . '" name="reason" maxlength="200" autocomplete="off"></div>
<button class="btn btn--danger" type="submit">Disable</button></form>';
		} else {
			$b .= '<form class="form act act--inline" method="post" action="admin.php">' . $hidden . '<input type="hidden" name="do" value="reenable">
<button class="btn" type="submit">Re-enable</button></form>
<form class="form act act--inline" method="post" action="admin.php">' . $hidden . '<input type="hidden" name="do" value="delete">
<button class="btn btn--quiet" type="submit">Delete</button></form>';
		}
		$b .= '</div></article>';
	}

	return fas_layout('Routers', $b, 'routers', ['banners' => $banners, 'pending' => $pending]);
}

function fas_page_audit(array $banners, int $pending, int $page): string
{
	$per = 100;
	[$entries, $chain_ok, $total] = fas_audit_read($page * $per, $per);
	$b = '<p class="kicker">Audit log</p><h1 class="title">Audit log</h1>
<p class="lede">' . $total . ' entries, newest first. Append only; each entry carries a hash of the one before.</p>';
	if (!$chain_ok) {
		$banners[] = ['danger', 'The audit log hash chain is broken: an entry has been changed or removed.'];
	}
	$b .= '<ol class="log">';
	foreach ($entries as $e) {
		$b .= '<li class="log__row"><span class="log__t">' . fas_h(fas_time($e['t'])) . '</span> <span class="log__ev ev--' . fas_h($e['event']) . '">' . fas_h($e['event']) . '</span> '
			. '<span class="log__who">' . fas_h($e['user'] ?? '—') . ' · <span class="mono">' . fas_h($e['ip']) . '</span></span> '
			. ($e['gatewayhash'] ? '<span class="log__gh">' . fas_short_hash($e['gatewayhash'], 8) . '</span> ' : '')
			. ($e['request_id'] ? '<span class="log__rid">req ' . fas_short_hash($e['request_id'], 8) . '</span> ' : '')
			. ($e['detail'] ? '<span class="log__d">' . fas_h($e['detail']) . '</span>' : '') . '</li>';
	}
	$b .= '</ol><p class="pager">';
	if ($page > 0) {
		$b .= '<a href="admin.php?p=audit&amp;page=' . ($page - 1) . '">Newer</a> ';
	}
	if (($page + 1) * $per < $total) {
		$b .= '<a href="admin.php?p=audit&amp;page=' . ($page + 1) . '">Older</a>';
	}
	$b .= '</p>';

	return fas_layout('Audit log', $b, 'audit', ['banners' => $banners, 'pending' => $pending]);
}

function fas_page_key(array $banners, int $pending): string
{
	$why = '';
	$m = fas_master_load($why);
	$fp = $m !== null ? opennds_master_fingerprint($m) : null;
	fas_wipe($m);
	$loc = fas_key_location();
	$exp = fas_store()->get('meta', 'exposure');
	$bk = fas_store()->get('meta', 'master_backup');

	$b = '<p class="kicker">Master key</p><h1 class="title">Master key</h1>
<p class="lede">Every router key is worked out from this key. The key file also holds its PBKDF2 output (the ikm), which is just as secret. Neither is ever shown here or leaves this server, except once as a backup file.</p>
<dl class="stats">'
		. fas_stat('Status', $fp !== null ? '<span class="ok">Loaded</span>' : '<span class="bad">Not loaded</span>')
		. fas_stat('Fingerprint', $fp !== null ? '<span class="mono">' . fas_h(implode(' ', str_split($fp, 4))) . '</span>' : '—')
		. fas_stat('Where', $loc['where'] === 'outside' ? 'Outside the web root' : 'Inside the web root (deny-all folder)')
		. fas_stat('Folder', '<span class="mono">' . fas_h(fas_key_dir()) . '</span>')
		. fas_stat('Router keys', $fp === null ? '—' : (fas_key_has_ikm() ? 'One HKDF each (PBKDF2 output stored with the key)' : 'PBKDF2 on every request (ikm not stored yet)'))
		. '</dl>';
	if ($fp === null) {
		$b .= '<p class="banner banner--danger">' . fas_h($why) . ' Approvals are refused until it loads.</p>';
	}
	$b .= '<p class="hint">A second FAS server needs the same fingerprint <strong>and must share this database</strong> (the data folder): router key generations live there.</p>';

	$b .= '<h2 class="sub">Web exposure check</h2>';
	if ($exp) {
		$b .= '<div class="banner banner--' . fas_h($exp['level']) . '"><p>' . fas_h($exp['text']) . '</p>';
		if ($exp['detail']) {
			$b .= '<ul class="small">';
			foreach ($exp['detail'] as $d) {
				$b .= '<li class="mono">' . fas_h($d) . '</li>';
			}
			$b .= '</ul>';
		}
		$b .= '<p class="small">Checked ' . fas_h(fas_time($exp['t'])) . '. It runs at every login.</p></div>';
	}
	$b .= '<form class="form" method="post" action="admin.php">' . fas_csrf_field() . '<input type="hidden" name="do" value="recheck"><button class="btn btn--quiet" type="submit">Check again now</button></form>';

	$b .= '<h2 class="sub">Backup</h2>';
	if ($fp !== null && $bk === null) {
		$b .= '<p>Download a copy of the master key <b>once</b> and keep it offline (eg in a password manager). Without it, losing this server means re-enrolling every router. This is offered only once.</p>
<form class="form act--inline" method="post" action="admin.php">' . fas_csrf_field() . '<input type="hidden" name="do" value="key_backup"><button class="btn" type="submit">Download the backup (once)</button></form>
<form class="form act--inline" method="post" action="admin.php">' . fas_csrf_field() . '<input type="hidden" name="do" value="key_backup_skip"><button class="btn btn--quiet" type="submit">No backup, stop offering it</button></form>';
	} elseif ($bk !== null) {
		$b .= '<p>' . ($bk['skipped'] ? 'The backup was declined' : 'The backup was downloaded') . ' on ' . fas_h(fas_time($bk['t'])) . ' by ' . fas_h($bk['user']) . '. It is not offered again.</p>';
	}

	return fas_layout('Master key', $b, 'key', ['banners' => $banners, 'pending' => $pending]);
}

function fas_page_check(array $banners, int $pending): string
{
	$b = '<p class="kicker">Self-check</p><h1 class="title">Self-check</h1>
<p class="lede">What this host offers, and what to fix. Also on the command line: <code>php bin/selfcheck.php</code>.</p><ul class="checks">';
	foreach (fas_selfcheck(true) as [$lvl, $label, $detail]) {
		$sym = ['ok' => 'OK', 'warn' => 'Check', 'fail' => 'Fix'][$lvl];
		$b .= '<li class="check-row check-row--' . $lvl . '"><span class="pill pill--' . $lvl . '">' . $sym . '</span> <span><b>' . fas_h($label) . '</b>' . ($detail !== '' ? ' — ' . fas_h($detail) : '') . '</span></li>';
	}
	$b .= '</ul>';

	return fas_layout('Self-check', $b, 'check', ['banners' => $banners, 'pending' => $pending]);
}

function fas_page_message(string $title, string $text, int $code = 400): string
{
	http_response_code($code);

	return fas_layout($title, '<div class="msg msg--error"><p class="kicker">Error</p><h1 class="title">' . fas_h($title) . '</h1><p>' . fas_h($text) . '</p><p><a href="admin.php">Back to the admin page</a></p></div>');
}
