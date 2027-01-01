<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS enrolment: the cryptography, exactly as in
 * notes/v12-fas-enrolment-design.md (sections 4.2, 7.2, 7.4, 7.6, 10.3).
 *
 * Needs: hash (PBKDF2, HKDF: PHP 7.1.2+), openssl (AES-256-GCM), and for
 * X25519 either sodium (PHP 7.2+, usual) or openssl on PHP 8.4+.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

const OPENNDS_PBKDF2_SALT = 'opennds/12 faskey pbkdf2';
const OPENNDS_PBKDF2_ROUNDS = 50000;
const OPENNDS_HKDF_SALT = 'opennds/12 faskey salt';
const OPENNDS_HKDF_INFO = 'opennds/12 fas ';

function opennds_valid_hex(string $s, int $len): bool
{
	return strlen($s) === $len && preg_match('/^[0-9a-f]+$/', $s) === 1;
}

/* The master-key-only part (section 4.2). As secret as the master key. */
function opennds_ikm(string $master): string
{
	return hash_pbkdf2('sha256', $master, OPENNDS_PBKDF2_SALT, OPENNDS_PBKDF2_ROUNDS, 32, true);
}

/* HKDF step with any info: lets the tests check the C vectors (no generation). */
function opennds_key_from_ikm(string $ikm, string $info): string
{
	return bin2hex(hash_hkdf('sha256', $ikm, 32, $info, OPENNDS_HKDF_SALT));
}

/* router key = derive(master, gatewayhash, generation) (section 4.2, E6).
 * $ikm (opennds_ikm($master)) skips the PBKDF2 step; the result is the same. */
function opennds_router_key(string $master, string $gatewayhash, int $generation, ?string $ikm = null): string
{
	$own = $ikm === null;
	if ($own) {
		$ikm = opennds_ikm($master);
	}
	$key = opennds_router_key_ikm($ikm, $gatewayhash, $generation);
	if ($own) {
		fas_wipe($ikm);
	}

	return $key;
}

/* The per-router step only: HKDF-SHA256 from the stored ikm (32 raw bytes). */
function opennds_router_key_ikm(string $ikm, string $gatewayhash, int $generation): string
{
	if (strlen($ikm) !== 32 || !opennds_valid_hex($gatewayhash, 64) || $generation < 1) {
		throw new InvalidArgumentException('bad ikm, gateway hash or generation');
	}

	return opennds_key_from_ikm($ikm, OPENNDS_HKDF_INFO . $gatewayhash . ':' . $generation);
}

/* Section 7.2 */
function opennds_pairing_code(string $gatewayhash, string $request_id, string $pubkey, string $fas_nonce): string
{
	$d = hash('sha256', "opennds/12 pairing\n$gatewayhash\n$request_id\n$pubkey\n$fas_nonce", true);
	$n = unpack('N', substr($d, 0, 4))[1] % 100000000;
	$s = sprintf('%08d', $n);

	return substr($s, 0, 4) . ' ' . substr($s, 4, 4);
}

/* HMAC-SHA256(key, action "\n" gatewayhash "\n" payload_b64), as faskey_sign_v11 */
function opennds_authmac(string $key, string $action, string $gatewayhash, string $payload_b64): string
{
	return hash_hmac('sha256', $action . "\n" . $gatewayhash . "\n" . $payload_b64, $key);
}

/* Section 7.6: sig = HMAC-SHA256(router key, word "\n" gatewayhash "\n" nonce) */
function opennds_status_sig(string $key, string $word, string $gatewayhash, string $nonce): string
{
	return hash_hmac('sha256', $word . "\n" . $gatewayhash . "\n" . $nonce, $key);
}

/* Section 10.3 */
function opennds_master_fingerprint(string $master): string
{
	return substr(hash('sha256', "opennds/12 master fingerprint\n" . $master), 0, 16);
}

/* ---- X25519: sodium, or openssl on PHP 8.4+ ---- */

function opennds_x25519_backend(): ?string
{
	if (function_exists('sodium_crypto_scalarmult') && function_exists('sodium_crypto_box_keypair')) {
		return 'sodium';
	}
	if (defined('OPENSSL_KEYTYPE_X25519') && function_exists('openssl_pkey_derive')) {
		return 'openssl';
	}

	return null;
}

/* SubjectPublicKeyInfo for a raw X25519 public key (RFC 8410) */
function opennds_x25519_pem(string $raw_pub): string
{
	$der = hex2bin('302a300506032b656e032100') . $raw_pub;

	return "-----BEGIN PUBLIC KEY-----\n" . chunk_split(base64_encode($der), 64, "\n") . "-----END PUBLIC KEY-----\n";
}

/* An ephemeral key pair and the shared secret with $peer_pub (raw 32 bytes).
 * Returns [eph_pub_raw, shared_raw]. Throws on a bad public key. */
function opennds_x25519_ephemeral(string $peer_pub, ?string $backend = null): array
{
	$backend = $backend ?? opennds_x25519_backend();
	if (strlen($peer_pub) !== 32) {
		throw new InvalidArgumentException('bad public key');
	}

	if ($backend === 'sodium') {
		$eph = sodium_crypto_box_keypair();
		$sk = sodium_crypto_box_secretkey($eph);
		$pub = sodium_crypto_box_publickey($eph);
		sodium_memzero($eph);
		try {
			$shared = sodium_crypto_scalarmult($sk, $peer_pub);
		} catch (SodiumException $e) {
			throw new InvalidArgumentException('bad public key');
		} finally {
			sodium_memzero($sk);
		}
	} elseif ($backend === 'openssl') {
		$k = openssl_pkey_new(['private_key_type' => OPENSSL_KEYTYPE_X25519]);
		$peer = $k ? openssl_pkey_get_public(opennds_x25519_pem($peer_pub)) : false;
		$shared = $peer ? openssl_pkey_derive($peer, $k, 32) : false;
		$pub = $k ? (openssl_pkey_get_details($k)['x25519']['pub_key'] ?? '') : '';
		$k = null;
		if ($shared === false || strlen($pub) !== 32) {
			throw new InvalidArgumentException('bad public key');
		}
	} else {
		throw new RuntimeException('no X25519: enable the sodium extension (or use PHP 8.4+ with openssl)');
	}

	// A low-order public key gives an all-zero secret (sodium already refuses it)
	if (strlen($shared) !== 32 || hash_equals(str_repeat("\0", 32), $shared)) {
		throw new InvalidArgumentException('bad public key');
	}

	return [$pub, $shared];
}

/* Is this a usable X25519 public key (64 lowercase hex)? */
function opennds_x25519_pub_ok(string $pub_hex): bool
{
	if (!opennds_valid_hex($pub_hex, 64)) {
		return false;
	}
	try {
		[, $shared] = opennds_x25519_ephemeral(hex2bin($pub_hex));
		fas_wipe($shared);
		return true;
	} catch (Throwable $e) {
		return false;
	}
}

/* Section 7.4. Returns the line "approved <eph_pub> <iv> <ct> <tag>". */
function opennds_wrap_key(string $router_key, string $router_pub, string $gatewayhash, string $request_id, ?string $backend = null): string
{
	opennds_wrap_check($router_key, $router_pub, $gatewayhash, $request_id);
	[$eph_pub_raw, $shared] = opennds_x25519_ephemeral(hex2bin($router_pub), $backend);

	return opennds_wrap_finish($router_key, $router_pub, $gatewayhash, $request_id, $eph_pub_raw, $shared, random_bytes(12));
}

/* The same with a fixed ephemeral secret key and iv: for test vectors only
 * (tests/print-vectors.php). Never use a fixed key or iv for real. Sodium. */
function opennds_wrap_key_fixed(string $router_key, string $router_pub, string $gatewayhash, string $request_id, string $eph_secret, string $iv): string
{
	opennds_wrap_check($router_key, $router_pub, $gatewayhash, $request_id);
	if (strlen($eph_secret) !== 32 || strlen($iv) !== 12) {
		throw new InvalidArgumentException('bad fixed input');
	}
	$eph_pub_raw = sodium_crypto_scalarmult_base($eph_secret);
	$shared = sodium_crypto_scalarmult($eph_secret, hex2bin($router_pub));

	return opennds_wrap_finish($router_key, $router_pub, $gatewayhash, $request_id, $eph_pub_raw, $shared, $iv);
}

function opennds_wrap_check(string $router_key, string $router_pub, string $gatewayhash, string $request_id): void
{
	if (!opennds_valid_hex($router_key, 64) || !opennds_valid_hex($router_pub, 64)
		|| !opennds_valid_hex($gatewayhash, 64) || !opennds_valid_hex($request_id, 32)) {
		throw new InvalidArgumentException('bad wrap input');
	}
}

/* Steps 3 to 6 of section 7.4. */
function opennds_wrap_info(string $gatewayhash, string $request_id, string $eph_pub, string $router_pub): string
{
	return "opennds/12 enrol wrap\n$gatewayhash\n$request_id\n$eph_pub\n$router_pub";
}

function opennds_wrap_aad(string $gatewayhash, string $request_id): string
{
	return "opennds/12 enrol\n$gatewayhash\n$request_id";
}

function opennds_wrap_finish(string $router_key, string $router_pub, string $gatewayhash, string $request_id, string $eph_pub_raw, string $shared, string $iv): string
{
	$eph_pub = bin2hex($eph_pub_raw);
	$wrap = hash_hkdf('sha256', $shared, 32, opennds_wrap_info($gatewayhash, $request_id, $eph_pub, $router_pub), 'opennds/12 enrol salt');
	$tag = '';
	$ct = openssl_encrypt($router_key, 'aes-256-gcm', $wrap, OPENSSL_RAW_DATA, $iv, $tag, opennds_wrap_aad($gatewayhash, $request_id), 16);

	fas_wipe($shared);
	fas_wipe($wrap);

	if ($ct === false || strlen($ct) !== 64 || strlen($tag) !== 16) {
		throw new RuntimeException('AES-256-GCM failed');
	}

	return 'approved ' . $eph_pub . ' ' . bin2hex($iv) . ' ' . bin2hex($ct) . ' ' . bin2hex($tag);
}
