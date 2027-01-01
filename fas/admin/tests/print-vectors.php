<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * Fixed test vectors for the router (C) side of FAS enrolment, made with
 * the FAS's own PHP code (private/lib/crypto.php), so both sides agree.
 *
 *   php tests/print-vectors.php             readable text, with the steps
 *   php tests/print-vectors.php --c-header  tests/vectors/enrol_vectors.h
 *
 * Every input is fixed (sha256 of a label), so the output never changes.
 * The fixed ephemeral key and iv are for tests only.
 *
 * Covers design note 4.2 (router key with generation, via the stored
 * ikm), 7.2 (pairing code), 7.4 (wrap: X25519, HKDF-SHA256, AES-256-GCM),
 * 7.5/7.6 (authmac and signed status replies) and the level 3/4
 * "disabled <sig>" poll reply.
 */
if (PHP_SAPI !== 'cli') {
	http_response_code(404);
	exit;
}
define('OPENNDS_FAS_PRIVATE', dirname(__DIR__) . '/private');
define('OPENNDS_FAS', 'vectors');
require OPENNDS_FAS_PRIVATE . '/lib/util.php';
require OPENNDS_FAS_PRIVATE . '/lib/crypto.php';

function fixed(string $label, int $bytes = 32): string
{
	return substr(hash('sha256', "opennds/12 test vector $label", true), 0, $bytes);
}

function vectors(): array
{
	$v = ['routerkey' => [], 'wrap' => [], 'pairing' => [], 'authmac' => [], 'status' => [], 'disabled' => []];

	$names = ['Cafe%20Test%20Node%3a020000005001%20', 'Library%20Node%3a0200000051b3%20', 'X%20Node%3a02000000ffff%20'];
	$masters = [bin2hex(fixed('master 1')), bin2hex(fixed('master 2')), '1234567890abcdefXYZ'];

	foreach ($masters as $i => $master) {
		$ikm = opennds_ikm($master);
		foreach ([1, 2, 17] as $gen) {
			$gh = hash('sha256', $names[$i]);
			$v['routerkey'][] = [
				'master' => $master, 'gatewayhash' => $gh, 'generation' => $gen,
				'ikm' => bin2hex($ikm), 'key' => opennds_router_key_ikm($ikm, $gh, $gen),
			];
		}
	}

	foreach ([1, 2, 3] as $n) {
		$gname = $names[$n - 1];
		$gh = hash('sha256', $gname);
		$router_sk = fixed("router sk $n");
		$router_pk = bin2hex(sodium_crypto_scalarmult_base($router_sk));
		$eph_sk = fixed("ephemeral sk $n");
		$eph_pk = bin2hex(sodium_crypto_scalarmult_base($eph_sk));
		$rid = bin2hex(fixed("request id $n", 16));
		$iv = fixed("iv $n", 12);
		$key = $v['routerkey'][($n - 1) * 3]['key'];
		$shared = sodium_crypto_scalarmult($eph_sk, hex2bin($router_pk));
		$info = opennds_wrap_info($gh, $rid, $eph_pk, $router_pk);
		$wrap = hash_hkdf('sha256', $shared, 32, $info, 'opennds/12 enrol salt');
		$reply = opennds_wrap_key_fixed($key, $router_pk, $gh, $rid, $eph_sk, $iv);
		[, , , $ct, $tag] = explode(' ', $reply);
		// The router side: its secret key and the ephemeral public key give the same shared secret
		if (!hash_equals($shared, sodium_crypto_scalarmult($router_sk, hex2bin($eph_pk)))) {
			throw new RuntimeException('X25519 mismatch');
		}
		$v['wrap'][] = [
			'gatewayname' => $gname, 'gatewayhash' => $gh, 'request_id' => $rid,
			'router_sk' => bin2hex($router_sk), 'router_pk' => $router_pk,
			'eph_sk' => bin2hex($eph_sk), 'eph_pk' => $eph_pk,
			'shared' => bin2hex($shared), 'wrap_key' => bin2hex($wrap),
			'iv' => bin2hex($iv), 'router_key' => $key,
			'ciphertext' => $ct, 'tag' => $tag, 'reply' => $reply,
			'_info' => $info, '_aad' => opennds_wrap_aad($gh, $rid),
		];

		$nonce = bin2hex(fixed("fas nonce $n", 16));
		$v['pairing'][] = ['gatewayhash' => $gh, 'request_id' => $rid, 'pubkey' => $router_pk, 'fas_nonce' => $nonce,
			'code' => opennds_pairing_code($gh, $rid, $router_pk, $nonce)];
		$v['pairing'][count($v['pairing']) - 1]['digits'] = str_replace(' ', '', end($v['pairing'])['code']);

		$p_confirm = base64_encode("request_id=$rid, time=1796008045, ");
		$v['authmac'][] = ['key' => $key, 'action' => 'confirm', 'gatewayhash' => $gh, 'payload' => $p_confirm, 'mac' => opennds_authmac($key, 'confirm', $gh, $p_confirm)];
		$snonce = bin2hex(fixed("status nonce $n", 16));
		$p_status = base64_encode("nonce=$snonce, time=1796008045, version=12.0.0, ");
		$v['authmac'][] = ['key' => $key, 'action' => 'status', 'gatewayhash' => $gh, 'payload' => $p_status, 'mac' => opennds_authmac($key, 'status', $gh, $p_status)];
		foreach (['ok', 'disabled', 'unknown'] as $word) {
			$v['status'][] = ['key' => $key, 'word' => $word, 'gatewayhash' => $gh, 'nonce' => $snonce, 'sig' => opennds_status_sig($key, $word, $gh, $snonce)];
		}
		$v['disabled'][] = ['key' => $key, 'gatewayhash' => $gh, 'sig' => hash_hmac('sha256', "disabled\n" . $gh, $key)];
	}

	// A pairing code with a leading zero (the code is always eight digits)
	$gh = $v['pairing'][0]['gatewayhash'];
	for ($i = 0; ; $i++) {
		$nonce = bin2hex(fixed("fas nonce zero $i", 16));
		$code = opennds_pairing_code($gh, $v['pairing'][0]['request_id'], $v['pairing'][0]['pubkey'], $nonce);
		if ($code[0] === '0') {
			$v['pairing'][] = ['gatewayhash' => $gh, 'request_id' => $v['pairing'][0]['request_id'], 'pubkey' => $v['pairing'][0]['pubkey'], 'fas_nonce' => $nonce, 'code' => $code, 'digits' => str_replace(' ', '', $code)];
			break;
		}
	}

	return $v;
}

function c_header(array $v): string
{
	$q = function ($s) {
		return '"' . addcslashes((string)$s, "\"\\\n") . '"';
	};
	$fields = [
		'routerkey' => ['enrol_routerkey_vector', ['master', 'gatewayhash', 'generation:int', 'ikm', 'key'],
			'Router key (design note 4.2, E6): ikm = PBKDF2-HMAC-SHA256(master, "opennds/12 faskey pbkdf2", 50000, 32);\n   key = HKDF-SHA256(ikm, salt "opennds/12 faskey salt", info "opennds/12 fas " gatewayhash ":" generation, 32), hex'],
		'wrap' => ['enrol_wrap_vector', ['gatewayname', 'gatewayhash', 'request_id', 'router_sk', 'router_pk', 'eph_sk', 'eph_pk', 'shared', 'wrap_key', 'iv', 'router_key', 'ciphertext', 'tag', 'reply'],
			'Key wrap (7.4). The router has router_sk; it gets reply. shared = X25519(router_sk, eph_pk) = X25519(eph_sk, router_pk);\n   wrap_key = HKDF-SHA256(shared, salt "opennds/12 enrol salt", info "opennds/12 enrol wrap\\n" gh "\\n" rid "\\n" eph_pk "\\n" router_pk, 32);\n   router_key (the 64 character lowercase hex text) = AES-256-GCM-decrypt(wrap_key, iv, ciphertext, tag, aad "opennds/12 enrol\\n" gh "\\n" rid). Secret keys are raw (unclamped) bytes: X25519 clamps them.'],
		'pairing' => ['enrol_pairing_vector', ['gatewayhash', 'request_id', 'pubkey', 'fas_nonce', 'code', 'digits'],
			'Pairing code (7.2): first 4 bytes of SHA-256("opennds/12 pairing\\n" gh "\\n" rid "\\n" pubkey "\\n" fas_nonce), big endian, mod 100000000;\n   code = display form, two groups of 4; digits = the 8 digits ("%08u"): "Pairing code: <code>" on the waiting page'],
		'authmac' => ['enrol_authmac_vector', ['key', 'action', 'gatewayhash', 'payload', 'mac'],
			'authmac of confirm and status (7, as faskey_sign_v11): HMAC-SHA256(key, action "\\n" gatewayhash "\\n" payload_b64)'],
		'status' => ['enrol_status_vector', ['key', 'word', 'gatewayhash', 'nonce', 'sig'],
			'Status reply (7.6): "<word> <sig>", sig = HMAC-SHA256(key, word "\\n" gatewayhash "\\n" nonce)'],
		'disabled' => ['enrol_disabled_vector', ['key', 'gatewayhash', 'sig'],
			'Level 3/4 poll reply for a disabled router (7.6, E8): HTTP 200 "disabled <sig>", sig = HMAC-SHA256(key, "disabled\\n" gatewayhash)'],
	];
	$out = "/* Generated by tests/print-vectors.php (openNDS v12 FAS admin) - do not edit */\n"
		. "/* Inputs are fixed; values come from the FAS PHP code. All hex is lowercase. */\n";
	foreach ($fields as $name => [$struct, $cols, $doc]) {
		$out .= "\n/* " . str_replace(";\\n   ", ";\n   ", $doc) . " */\nstruct $struct {";
		foreach ($cols as $c) {
			[$cn, $type] = explode(':', $c) + [1 => 'str'];
			$out .= $type === 'int' ? " int $cn;" : " const char *$cn;";
		}
		$out .= " };\nstatic const struct $struct {$name}_vectors[] = {\n";
		foreach ($v[$name] as $row) {
			$vals = [];
			foreach ($cols as $c) {
				[$cn, $type] = explode(':', $c) + [1 => 'str'];
				$vals[] = $type === 'int' ? (string)(int)$row[$cn] : $q($row[$cn]);
			}
			$out .= "\t{" . implode(', ', $vals) . "},\n";
		}
		$nulls = array_map(function ($c) {
			return strpos($c, ':int') ? '0' : 'NULL';
		}, $cols);
		$out .= "\t{" . implode(', ', $nulls) . "}\n};\n";
	}

	return $out;
}

$v = vectors();
foreach ($v['pairing'] as &$row) {
	$row['_shown'] = 'Pairing code: ' . $row['code'];   // the waiting page line (text output only)
}
unset($row);
if (in_array('--c-header', $argv, true)) {
	echo c_header($v);
	exit(0);
}
foreach ($v as $group => $rows) {
	echo "== $group\n";
	foreach ($rows as $i => $row) {
		echo "-- $group $i\n";
		foreach ($row as $k => $val) {
			printf("  %-12s %s\n", ltrim($k, '_'), str_replace("\n", '\n', (string)$val));
		}
	}
	echo "\n";
}
