<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS enrolment: the router exchange (design note section 7),
 * the stored requests and routers (section 9) and the operator's actions
 * (section 10.3).
 *
 * Tables: requests (by request_id), routers (by gatewayhash), meta.
 * No router key is ever stored: it is worked out (one HKDF) from the ikm
 * stored with the master key, the gateway hash and the router's generation
 * whenever it is needed.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

const FAS_PAYLOAD_MAX = 4096;
const FAS_PENDING_TTL = 7 * 86400;     // pending, no poll for 7 days
const FAS_APPROVED_TTL = 86400;        // approved, no confirm for 1 day
const FAS_KEEP_DECIDED = 90 * 86400;   // decided and expired: kept for the audit

/* ---- Parsing ---- */

/* "name=value, name=value, " (values rawurlencoded where needed).
 * Returns the pairs, or null. Unknown names are kept (and ignored by the
 * callers); a repeated name is refused. */
function fas_parse_payload(string $b64): ?array
{
	if ($b64 === '' || strlen($b64) > 6000 || !preg_match('#^[A-Za-z0-9+/]+={0,2}$#', $b64)) {
		return null;
	}
	$raw = base64_decode($b64, true);
	if ($raw === false || strlen($raw) > FAS_PAYLOAD_MAX) {
		return null;
	}
	if (!preg_match('/^(?:[a-z_]{1,32}=[^ ,=]{0,1024}, )+$/', $raw)) {
		return null;
	}
	$out = [];
	foreach (explode(', ', substr($raw, 0, -2)) as $pair) {
		[$k, $v] = explode('=', $pair, 2);
		if (array_key_exists($k, $out)) {
			return null;
		}
		$out[$k] = $v;
	}

	return $out;
}

/* Field forms (section 7). Each returns true if the value is acceptable. */
function fas_field_ok(string $name, ?string $v): bool
{
	if ($v === null) {
		return false;
	}
	switch ($name) {
		case 'request_id':
		case 'nonce':
			return opennds_valid_hex($v, 32);
		case 'pubkey':
			return opennds_valid_hex($v, 64);
		case 'gatewayname':
			return $v !== '' && strlen($v) <= 1024 && preg_match('/^[A-Za-z0-9%._~!*\'()+:@-]+$/', $v) === 1;
		case 'hostname':
		case 'model':
			return strlen($v) <= 768 && preg_match('/^[A-Za-z0-9%._~!*\'()+:@-]*$/', $v) === 1;
		case 'gatewaymac':
			return preg_match('/^[0-9a-f]{12}$/', $v) === 1;
		case 'gatewayaddress':
			return preg_match('/^[0-9A-Fa-f.:\[\]]{2,64}$/', $v) === 1;
		case 'version':
			return preg_match('/^[0-9A-Za-z.+~_-]{1,32}$/', $v) === 1;
		case 'time':
			return preg_match('/^[0-9]{1,12}$/', $v) === 1;
	}

	return false;
}

/* The gateway name ends with "Node:<mac> " (main.c, enable_serial_number_suffix). */
function fas_mac_in_name(string $gatewayname_enc): ?string
{
	$name = rawurldecode($gatewayname_enc);
	if (preg_match('/:([0-9A-Fa-f]{12})\s*$/', $name, $m)) {
		return strtolower($m[1]);
	}

	return null;
}

/* ---- Housekeeping: expiry and purge (section 9.1) ---- */

function fas_housekeeping(bool $force = false): void
{
	$now = fas_now();
	$meta = fas_store()->get('meta', 'housekeeping') ?? ['t' => 0];
	if (!$force && $meta['t'] > $now - 600) {
		return;
	}
	fas_tx(function (FasStore $s) use ($now) {
		$s->put('meta', 'housekeeping', ['t' => $now]);
		foreach ($s->all('requests') as $id => $r) {
			$last = max((int)$r['received_at'], (int)($r['last_poll_at'] ?? 0));
			if ($r['state'] === 'pending' && $last < $now - FAS_PENDING_TTL) {
				$r['state'] = 'expired';
				$r['expired_at'] = $now;
				$s->put('requests', $id, $r);
				fas_audit('request_expired', ['user' => null, 'ip' => 'housekeeping', 'gatewayhash' => $r['gatewayhash'], 'request_id' => $id, 'detail' => 'pending: no poll for 7 days']);
			} elseif ($r['state'] === 'approved' && (int)$r['decided_at'] < $now - FAS_APPROVED_TTL) {
				$r['state'] = 'expired';
				$r['expired_at'] = $now;
				unset($r['wrapped_reply']);
				$s->put('requests', $id, $r);
				fas_audit('request_expired', ['user' => null, 'ip' => 'housekeeping', 'gatewayhash' => $r['gatewayhash'], 'request_id' => $id, 'detail' => 'approved: no confirm for 1 day']);
			} elseif (in_array($r['state'], ['rejected', 'confirmed', 'expired'], true)
				&& max((int)($r['decided_at'] ?? 0), (int)($r['expired_at'] ?? 0), (int)($r['confirmed_at'] ?? 0)) < $now - FAS_KEEP_DECIDED) {
				$s->del('requests', $id);
			}
		}
		foreach ($s->all('rl') as $id => $r) {
			if ((int)($r['exp'] ?? 0) < $now - 60) {
				$s->del('rl', $id);
			}
		}
		foreach ($s->all('fail') as $id => $r) {
			if ((int)($r['last'] ?? 0) < $now - 86400) {
				$s->del('fail', $id);
			}
		}
	});
}

/* ---- The enrolment script (section 7) ----
 * fas_enrol_handle($post, $ip) returns [http status, reply line]. */

/* Answer one enrolment request (POST enrol, gatewayhash, payload[, authmac])
 * and exit: used by public/enrol.php, and by opennds_enrol_dispatch() in
 * fas_bridge.php when the routers use the FAS url itself (E12). */
function fas_enrol_serve(): void
{
	header('Content-Type: text/plain; charset=utf-8');
	header('Cache-Control: no-store');
	header('X-Content-Type-Options: nosniff');
	header("Content-Security-Policy: default-src 'none'; frame-ancestors 'none'");
	header_remove('X-Powered-By');

	if (!fas_is_https() && !fas_cfg('dev_allow_http')) {
		http_response_code(403);
		exit("invalid\n");
	}
	if (($_SERVER['REQUEST_METHOD'] ?? '') !== 'POST' || (int)($_SERVER['CONTENT_LENGTH'] ?? 0) > 16384) {
		http_response_code(400);
		exit("invalid\n");
	}
	try {
		[$status, $line] = fas_enrol_handle($_POST, fas_client_ip());
	} catch (Throwable $e) {
		error_log('openNDS FAS enrol: ' . $e->getMessage());
		[$status, $line] = [500, 'invalid'];
	}
	http_response_code($status);
	echo $line, "\n";
	exit;
}

function fas_enrol_invalid(): array
{
	return [400, 'invalid'];
}

function fas_enrol_handle(array $post, string $ip): array
{
	$action = $post['enrol'] ?? null;
	$gh = $post['gatewayhash'] ?? null;
	$b64 = $post['payload'] ?? null;

	if (!is_string($action) || !in_array($action, ['request', 'poll', 'confirm', 'status'], true)
		|| !is_string($gh) || !opennds_valid_hex($gh, 64) || !is_string($b64)) {
		return fas_enrol_invalid();
	}
	$p = fas_parse_payload($b64);
	if ($p === null) {
		return fas_enrol_invalid();
	}
	$authmac = $post['authmac'] ?? null;
	if (in_array($action, ['confirm', 'status'], true) && (!is_string($authmac) || !opennds_valid_hex($authmac, 64))) {
		return fas_enrol_invalid();
	}

	if (mt_rand(1, 20) === 1) {
		fas_housekeeping();
	}

	switch ($action) {
		case 'request':
			return fas_enrol_request($gh, $p, $ip);
		case 'poll':
			return fas_enrol_poll($gh, $p, $ip);
		case 'confirm':
			return fas_enrol_confirm($gh, $p, $b64, $authmac, $ip);
		default:
			return fas_enrol_status($gh, $p, $b64, $authmac, $ip);
	}
}

function fas_enrol_request(string $gh, array $p, string $ip): array
{
	if (!fas_rate_ok("req-ip:$ip", 5, 60)) {
		fas_audit_limit("req-ip:$ip", 'limit_hit', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'detail' => 'more than 5 join requests a minute from this address: busy 600']);
		return [200, 'busy 600'];
	}
	foreach (['request_id', 'pubkey', 'gatewayname', 'gatewaymac', 'gatewayaddress', 'hostname', 'version', 'time'] as $f) {
		if (!fas_field_ok($f, $p[$f] ?? null)) {
			return fas_enrol_invalid();
		}
	}
	if (isset($p['model']) && !fas_field_ok('model', $p['model'])) {
		return fas_enrol_invalid();
	}
	if (!hash_equals(hash('sha256', $p['gatewayname']), $gh) || fas_mac_in_name($p['gatewayname']) !== $p['gatewaymac']) {
		return fas_enrol_invalid();
	}
	if (!opennds_x25519_pub_ok($p['pubkey'])) {
		return fas_enrol_invalid();
	}

	$rid = $p['request_id'];

	return fas_tx(function (FasStore $s) use ($gh, $p, $ip, $rid) {
		$old = $s->get('requests', $rid);
		if ($old !== null) {
			// The same request sent again (eg the reply was lost): same answer
			if ($old['state'] === 'pending' && $old['gatewayhash'] === $gh && $old['pubkey'] === $p['pubkey']) {
				return [200, 'received ' . $old['fas_nonce']];
			}
			return fas_enrol_invalid();
		}

		$pending_all = 0;
		$pending_gh = 0;
		foreach ($s->all('requests') as $r) {
			if ($r['state'] === 'pending') {
				$pending_all++;
				if ($r['gatewayhash'] === $gh) {
					$pending_gh++;
				}
			}
		}
		if ($pending_all >= 1000) {
			fas_audit_limit('pending-all', 'limit_hit', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'detail' => '1000 pending requests: busy 3600']);
			return [200, 'busy 3600'];
		}
		if ($pending_gh >= 3) {
			fas_audit_limit("pending-gh:$gh", 'limit_hit', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'detail' => '3 pending requests for this gateway hash: busy 600']);
			return [200, 'busy 600'];
		}

		$nonce = fas_random_hex(16);
		$now = fas_now();
		$s->put('requests', $rid, [
			'request_id' => $rid,
			'gatewayhash' => $gh,
			'pubkey' => $p['pubkey'],
			'fas_nonce' => $nonce,
			'pairing_code' => opennds_pairing_code($gh, $rid, $p['pubkey'], $nonce),
			'gatewayname' => $p['gatewayname'],
			'gatewaymac' => $p['gatewaymac'],
			'gatewayaddress' => $p['gatewayaddress'],
			'hostname' => $p['hostname'],
			'model' => $p['model'] ?? '',
			'version' => $p['version'],
			'router_time' => (int)$p['time'],
			'source_ip' => $ip,
			'received_at' => $now,
			'last_poll_at' => null,
			'state' => 'pending',
			'wrong_codes' => 0,
		]);
		fas_audit('join_request', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'request_id' => $rid,
			'detail' => 'from ' . trim(rawurldecode($p['gatewayname']))]);

		return [200, 'received ' . $nonce];
	});
}

function fas_enrol_poll(string $gh, array $p, string $ip): array
{
	if (!fas_field_ok('request_id', $p['request_id'] ?? null)) {
		return fas_enrol_invalid();
	}
	$rid = $p['request_id'];
	if (!fas_rate_ok("poll:$rid", 1, 5)) {
		fas_audit_limit("poll:$rid", 'limit_hit', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'request_id' => $rid, 'detail' => 'poll faster than every 5 s: busy 10']);
		return [200, 'busy 10'];
	}

	return fas_tx(function (FasStore $s) use ($gh, $rid) {
		$r = $s->get('requests', $rid);
		if ($r === null || $r['gatewayhash'] !== $gh) {
			return [200, 'unknown'];
		}
		$now = fas_now();
		if ($r['state'] === 'pending') {
			if (max((int)$r['received_at'], (int)$r['last_poll_at']) < $now - FAS_PENDING_TTL) {
				$r['state'] = 'expired';
				$r['expired_at'] = $now;
				$s->put('requests', $rid, $r);
				return [200, 'unknown'];
			}
			$r['last_poll_at'] = $now;
			$s->put('requests', $rid, $r);
			return [200, 'pending'];
		}
		if ($r['state'] === 'approved' && !empty($r['wrapped_reply'])) {
			$r['last_poll_at'] = $now;
			$s->put('requests', $rid, $r);
			return [200, $r['wrapped_reply']];
		}
		if ($r['state'] === 'rejected') {
			return [200, 'rejected'];
		}

		return [200, 'unknown'];   // confirmed, expired
	});
}

function fas_enrol_confirm(string $gh, array $p, string $b64, string $authmac, string $ip): array
{
	if (!fas_field_ok('request_id', $p['request_id'] ?? null) || !fas_field_ok('time', $p['time'] ?? null)) {
		return fas_enrol_invalid();
	}
	$rid = $p['request_id'];
	if (!fas_rate_ok("confirm:$rid", 1, 5)) {
		return [200, 'busy 10'];
	}
	$ikm = fas_key_ikm();
	if ($ikm === null) {
		return [503, 'invalid'];
	}

	$reply = fas_tx(function (FasStore $s) use ($gh, $rid, $b64, $authmac, $ip, $ikm) {
		$r = $s->get('requests', $rid);
		$router = $s->get('routers', $gh);
		if ($r === null || $r['gatewayhash'] !== $gh || !in_array($r['state'], ['approved', 'confirmed'], true)
			|| $router === null || (int)$router['generation'] !== (int)$r['generation']
			|| !in_array($router['state'], ['approved', 'working'], true)) {
			return [200, 'invalid'];
		}
		$key = opennds_router_key_ikm($ikm, $gh, (int)$r['generation']);
		$ok = hash_equals(opennds_authmac($key, 'confirm', $gh, $b64), $authmac);
		fas_wipe($key);
		if (!$ok) {
			fas_audit_limit("badmac:$gh", 'bad_authmac', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'request_id' => $rid, 'detail' => 'confirm with a wrong authmac']);
			return [200, 'invalid'];
		}
		$now = fas_now();
		if ($r['state'] === 'approved') {
			$r['state'] = 'confirmed';
			$r['confirmed_at'] = $now;
			unset($r['wrapped_reply']);
			$s->put('requests', $rid, $r);
			$router['state'] = 'working';
			$router['confirmed_at'] = $now;
			fas_audit('confirmed', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'request_id' => $rid, 'detail' => 'router has its key (generation ' . $r['generation'] . ')']);
		}
		$router['last_seen_at'] = $now;
		$router['last_seen_ip'] = $ip;
		$s->put('routers', $gh, $router);

		return [200, 'ack'];
	});
	fas_wipe($ikm);

	return $reply;
}

function fas_enrol_status(string $gh, array $p, string $b64, string $authmac, string $ip): array
{
	if (!fas_field_ok('nonce', $p['nonce'] ?? null) || !fas_field_ok('time', $p['time'] ?? null)
		|| !fas_field_ok('version', $p['version'] ?? null)) {
		return fas_enrol_invalid();
	}
	if (!fas_rate_ok("status:$gh", 1, 5)) {
		return [200, 'busy 10'];
	}
	$router = fas_store()->get('routers', $gh);
	if ($router === null) {
		return [200, 'invalid'];   // never had a key from us: nothing to sign with
	}
	$ikm = fas_key_ikm();
	if ($ikm === null) {
		return [503, 'invalid'];
	}
	$key = opennds_router_key_ikm($ikm, $gh, (int)$router['generation']);
	fas_wipe($ikm);

	if (!hash_equals(opennds_authmac($key, 'status', $gh, $b64), $authmac)) {
		fas_wipe($key);
		fas_audit_limit("badmac:$gh", 'bad_authmac', ['user' => null, 'ip' => $ip, 'gatewayhash' => $gh, 'detail' => 'status with a wrong authmac (old key, or the master key changed)']);
		return [200, 'invalid'];
	}

	$word = fas_tx(function (FasStore $s) use ($gh, $p, $ip) {
		$router = $s->get('routers', $gh);
		$state = $router['state'] ?? 'deleted';
		if (in_array($state, ['approved', 'working'], true)) {
			$router['last_seen_at'] = fas_now();
			$router['last_seen_ip'] = $ip;
			$router['version'] = $p['version'];
			$s->put('routers', $gh, $router);
			return 'ok';
		}

		return $state === 'disabled' ? 'disabled' : 'unknown';
	});
	$sig = opennds_status_sig($key, $word, $gh, $p['nonce']);
	fas_wipe($key);

	return [200, "$word $sig"];
}

/* ---- For the FAS pages and level 3/4 polls (section 9.2) ---- */

/* The router key for client logins and polls, or null if this gateway hash
 * is not approved or working. */
function fas_router_key_for(string $gatewayhash, ?string &$state = null): ?string
{
	if (!opennds_valid_hex($gatewayhash, 64)) {
		$state = 'invalid';
		return null;
	}
	$router = fas_store()->get('routers', $gatewayhash);
	$state = $router['state'] ?? 'unknown';
	if (!in_array($state, ['approved', 'working'], true)) {
		return null;
	}
	$ikm = fas_key_ikm();
	if ($ikm === null) {
		$state = 'no-master-key';
		return null;
	}
	$key = opennds_router_key_ikm($ikm, $gatewayhash, (int)$router['generation']);
	fas_wipe($ikm);

	return $key;
}

/* ---- The operator's actions (section 10.3) ----
 * Each returns [ok, message]. The caller has checked the session and CSRF. */

function fas_digits(string $s): string
{
	return preg_replace('/[^0-9]/', '', $s);
}

/* A typed pairing code as 8 ASCII digits, or null. The router shows it as
 * "Pairing code: 1234 5678". Accepted: the 8 digits with or without a
 * separator between the two groups of 4 (spaces, no-break, thin, narrow
 * no-break or figure spaces, and/or one hyphen), and any such spaces
 * before or after. Anything else (letters, other digits, 3+5 groups,
 * full-width digits, bad UTF-8) is null: a wrong try. */
function fas_pairing_normalise(string $typed): ?string
{
	if (strlen($typed) > 64) {
		return null;
	}
	$sp = '[\x{0009}\x{0020}\x{00A0}\x{2007}\x{2009}\x{202F}]';
	$re = '/^' . $sp . '*([0-9]{4})' . $sp . '*(?:[-\x{2010}\x{2011}]' . $sp . '*)?([0-9]{4})' . $sp . '*$/uD';
	if (preg_match($re, $typed, $m) !== 1) {
		return null;
	}

	return $m[1] . $m[2];
}

function fas_action_approve(string $rid, string $code, string $user): array
{
	if (!opennds_valid_hex($rid, 32)) {
		return [false, 'No such request.'];
	}
	$why = '';
	$ikm = fas_key_ikm($why);
	if ($ikm === null) {
		return [false, 'Cannot approve: ' . $why];
	}

	$res = fas_tx(function (FasStore $s) use ($rid, $code, $user, $ikm) {
		$r = $s->get('requests', $rid);
		if ($r === null || $r['state'] !== 'pending') {
			return [false, 'That request is no longer waiting.'];
		}
		$gh = $r['gatewayhash'];
		$typed = fas_pairing_normalise($code) ?? '';   // a bad format is a wrong try too
		if (strlen($typed) !== 8 || !hash_equals(fas_digits($r['pairing_code']), $typed)) {
			$r['wrong_codes'] = (int)$r['wrong_codes'] + 1;
			$limit = (int)fas_cfg('pairing_attempts', 3);
			fas_audit('pairing_code_wrong', ['user' => $user, 'gatewayhash' => $gh, 'request_id' => $rid, 'detail' => "wrong pairing code ({$r['wrong_codes']} of $limit)"]);
			if ($r['wrong_codes'] >= $limit) {
				$r['state'] = 'rejected';
				$r['decided_by'] = $user;
				$r['decided_at'] = fas_now();
				$r['reason'] = "$limit wrong pairing codes";
				$s->put('requests', $rid, $r);
				fas_audit('reject', ['user' => $user, 'gatewayhash' => $gh, 'request_id' => $rid, 'detail' => $r['reason']]);
				return [false, "Wrong pairing code. After $limit wrong codes the request has been rejected. If this is a real router, run \"opennds enrol request\" on it to send a new request."];
			}
			$s->put('requests', $rid, $r);
			$left = $limit - $r['wrong_codes'];
			return [false, "Wrong pairing code. Read it again on the router (its \"Portal configuration pending\" page, or opennds status) and type the 8 digits, eg 1234 5678. $left more " . ($left === 1 ? 'try' : 'tries') . ' before this request is rejected.'];
		}

		$now = fas_now();
		$router = $s->get('routers', $gh);
		$gen = $router === null ? 1 : (int)$router['generation'] + 1;
		$key = opennds_router_key_ikm($ikm, $gh, $gen);
		try {
			$reply = opennds_wrap_key($key, $r['pubkey'], $gh, $rid);
		} catch (Throwable $e) {
			fas_wipe($key);
			return [false, 'The router sent an unusable public key. Reject this request.'];
		}
		fas_wipe($key);

		$r['state'] = 'approved';
		$r['decided_by'] = $user;
		$r['decided_at'] = $now;
		$r['generation'] = $gen;
		$r['wrapped_reply'] = $reply;
		$s->put('requests', $rid, $r);

		$s->put('routers', $gh, [
			'gatewayhash' => $gh,
			'state' => 'approved',
			'generation' => $gen,
			'request_id' => $rid,
			'gatewayname' => $r['gatewayname'],
			'gatewaymac' => $r['gatewaymac'],
			'hostname' => $r['hostname'],
			'model' => $r['model'],
			'version' => $r['version'],
			'approved_at' => $now,
			'approved_by' => $user,
			'confirmed_at' => null,
			'last_seen_at' => $router['last_seen_at'] ?? null,
			'last_seen_ip' => $router['last_seen_ip'] ?? null,
			'disabled_at' => null,
			'disabled_by' => null,
			'disabled_reason' => null,
		]);

		// Other requests for this gateway hash are now out of date
		foreach ($s->all('requests') as $oid => $o) {
			if ($oid !== $rid && $o['gatewayhash'] === $gh && in_array($o['state'], ['pending', 'approved'], true)) {
				$o['state'] = $o['state'] === 'pending' ? 'rejected' : 'expired';
				$o['decided_at'] = $o['decided_at'] ?? $now;
				$o['decided_by'] = $o['decided_by'] ?? $user;
				$o['reason'] = "superseded by request $rid";
				unset($o['wrapped_reply']);
				$s->put('requests', $oid, $o);
			}
		}
		fas_audit('approve', ['user' => $user, 'gatewayhash' => $gh, 'request_id' => $rid,
			'detail' => 'approved ' . trim(rawurldecode($r['gatewayname'])) . ", key generation $gen" . ($router ? " (was {$router['state']})" : '')]);

		return [true, 'Approved. The router picks up its key at its next poll.'];
	});
	fas_wipe($ikm);

	return $res;
}

function fas_action_reject(string $rid, string $reason, string $user): array
{
	$reason = fas_clean_text(trim($reason), 200);

	return fas_tx(function (FasStore $s) use ($rid, $reason, $user) {
		$r = opennds_valid_hex($rid, 32) ? $s->get('requests', $rid) : null;
		if ($r === null || $r['state'] !== 'pending') {
			return [false, 'That request is no longer waiting.'];
		}
		$r['state'] = 'rejected';
		$r['decided_by'] = $user;
		$r['decided_at'] = fas_now();
		$r['reason'] = $reason;
		$s->put('requests', $rid, $r);
		fas_audit('reject', ['user' => $user, 'gatewayhash' => $r['gatewayhash'], 'request_id' => $rid, 'detail' => $reason === '' ? 'rejected' : "rejected: $reason"]);

		return [true, 'Rejected.'];
	});
}

function fas_action_disable(string $gh, string $reason, string $user): array
{
	$reason = fas_clean_text(trim($reason), 200);

	return fas_tx(function (FasStore $s) use ($gh, $reason, $user) {
		$router = opennds_valid_hex($gh, 64) ? $s->get('routers', $gh) : null;
		if ($router === null || !in_array($router['state'], ['approved', 'working'], true)) {
			return [false, 'That router is not enabled.'];
		}
		$now = fas_now();
		$router['state'] = 'disabled';
		$router['disabled_at'] = $now;
		$router['disabled_by'] = $user;
		$router['disabled_reason'] = $reason;
		$s->put('routers', $gh, $router);
		foreach ($s->all('requests') as $id => $r) {
			if ($r['gatewayhash'] === $gh && $r['state'] === 'approved') {
				$r['state'] = 'expired';
				$r['expired_at'] = $now;
				unset($r['wrapped_reply']);
				$s->put('requests', $id, $r);
			}
		}
		fas_audit('disable', ['user' => $user, 'gatewayhash' => $gh, 'detail' => $reason === '' ? 'disabled' : "disabled: $reason"]);

		return [true, 'Disabled. The FAS refuses its logins and polls now; the router logs its clients out when it next checks.'];
	});
}

function fas_action_reenable(string $gh, string $user): array
{
	return fas_tx(function (FasStore $s) use ($gh, $user) {
		$router = opennds_valid_hex($gh, 64) ? $s->get('routers', $gh) : null;
		if ($router === null || $router['state'] !== 'disabled') {
			return [false, 'That router is not disabled.'];
		}
		foreach ($s->all('requests') as $r) {
			if ($r['gatewayhash'] === $gh && (int)$r['received_at'] > (int)$router['disabled_at']) {
				return [false, 'This router has sent a new join request since it was disabled. Approve that request instead.'];
			}
		}
		$router['state'] = 'approved';
		$router['disabled_at'] = null;
		$router['disabled_by'] = null;
		$router['disabled_reason'] = null;
		$s->put('routers', $gh, $router);
		fas_audit('reenable', ['user' => $user, 'gatewayhash' => $gh, 'detail' => 're-enabled (same key, generation ' . $router['generation'] . ')']);

		return [true, 'Re-enabled with its old key.'];
	});
}

/* Forget a disabled router. A tombstone keeps the generation, so a later
 * approval never hands out an old key again. */
function fas_action_delete(string $gh, string $user): array
{
	return fas_tx(function (FasStore $s) use ($gh, $user) {
		$router = opennds_valid_hex($gh, 64) ? $s->get('routers', $gh) : null;
		if ($router === null || $router['state'] !== 'disabled') {
			return [false, 'Only a disabled router can be deleted.'];
		}
		$s->put('routers', $gh, [
			'gatewayhash' => $gh,
			'state' => 'deleted',
			'generation' => (int)$router['generation'],
			'deleted_at' => fas_now(),
			'deleted_by' => $user,
		]);
		fas_audit('delete', ['user' => $user, 'gatewayhash' => $gh, 'detail' => 'forgot ' . rawurldecode((string)$router['gatewayname'])]);

		return [true, 'Deleted.'];
	});
}
