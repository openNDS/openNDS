<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS enrolment: the bridge for existing FAS scripts
 * (eg fas-aes-https.php, fas-hid-https.php) on the same server.
 *
 * With enrolment, a FAS has no fixed $key: it works out each router's key
 * from the gateway hash the router sends in clear (design note 5, E11).
 * At fas_secure_enabled 1 to 4 the client redirect ends in
 * &gatewayhash=<hash> (openNDS 40041e8, docs/source/fas_api.rst):
 *   level 1/4: ?fas=<b64>&gatewayhash=<hash>
 *   level 2/3: ?fas=<b64>&iv=<iv>&gatewayhash=<hash>
 * Level 0 sends no gateway hash and cannot be used with enrolment.
 *
 *   define('OPENNDS_FAS_PRIVATE', '/home/me/opennds-fas-private');
 *   require OPENNDS_FAS_PRIVATE . '/lib/fas_bridge.php';
 *
 *   // Client login (levels 1 to 4): the key, or null = refuse the login
 *   $key = opennds_enrolled_redirect_key($_GET, $state);
 *   // ... decode or decrypt fas= with $key as the example script does, then:
 *   if (!opennds_gatewayhash_matches($gatewayname, $_GET['gatewayhash'])) refuse;
 *
 *   // At the very top of the FAS script, if routers send their enrolment
 *   // requests to the FAS url itself (no fas_enrol_url, levels 3/4, E12):
 *   opennds_enrol_dispatch();
 *
 *   // Level 3/4 polls (auth_get, POST at level 3, GET at level 4):
 *   // the key for a router that may poll; otherwise this answers and exits.
 *   $key = opennds_enrolled_poll_key($_POST);
 */

if (!defined('OPENNDS_FAS_PRIVATE')) {
	http_response_code(404);
	exit;
}
require_once OPENNDS_FAS_PRIVATE . '/lib/bootstrap.php';

/* E12: with no fas_enrol_url, routers send enrolment requests to the FAS
 * url. Call this first in the FAS script: a POST with an `enrol` field is
 * answered as enrol.php would and the script exits; anything else returns. */
function opennds_enrol_dispatch(): void
{
	if (($_SERVER['REQUEST_METHOD'] ?? '') === 'POST' && isset($_POST['enrol'])) {
		fas_enrol_serve();
	}
}

/* The router key for an approved or working router, else null. */
function opennds_enrolled_key(string $gatewayhash, ?string &$state = null): ?string
{
	try {
		return fas_router_key_for($gatewayhash, $state);
	} catch (Throwable $e) {
		error_log('openNDS FAS bridge: ' . $e->getMessage());
		$state = 'error';
		return null;
	}
}

/* The key for a client redirect (levels 1 to 4), from the gateway hash
 * sent in clear at the end of the query; null with $state if the login
 * must be refused ('missing' if the query has no valid gateway hash).
 * The gateway hash in the query is not signed: once fas= is decoded (or
 * decrypted with this key), check opennds_gatewayhash_matches() with the
 * gatewayname inside it. */
function opennds_enrolled_redirect_key(array $get, ?string &$state = null): ?string
{
	$gh = $get['gatewayhash'] ?? null;
	if (!is_string($gh) || !opennds_valid_hex($gh, 64)) {
		$state = 'missing';
		return null;
	}

	return opennds_enrolled_key($gh, $state);
}

/* Does the gatewayname from the decoded fas= payload (url-encoded, as
 * sent) belong to the gateway hash in the query? sha256(gatewayname). */
function opennds_gatewayhash_matches(string $gatewayname_enc, $gatewayhash): bool
{
	return is_string($gatewayhash) && opennds_valid_hex($gatewayhash, 64)
		&& hash_equals($gatewayhash, hash('sha256', $gatewayname_enc));
}

/* For level 3/4 polls (design note 7.6 and 9.2, E8).
 *  - approved or working: returns the key; the caller checks authmac as today.
 *  - disabled (or deleted) and the poll's authmac is right for its last key:
 *    HTTP 200 "disabled <sig>", sig = HMAC-SHA256(key, "disabled\n" + gatewayhash).
 *    The router then confirms with a signed `status` request (fresh nonce).
 *  - anything else (unknown gateway hash, wrong authmac): HTTP 403 "invalid".
 *  - no master key or a storage error: HTTP 503. */
function opennds_enrolled_poll_key(array $req): string
{
	$gh = is_string($req['gatewayhash'] ?? null) ? $req['gatewayhash'] : '';
	$state = null;
	$key = opennds_enrolled_key($gh, $state);
	if ($key !== null) {
		return $key;
	}
	header('Content-Type: text/plain; charset=utf-8');
	header('Cache-Control: no-store');
	if (in_array($state, ['error', 'no-master-key'], true)) {
		http_response_code(503);
		exit("invalid\n");
	}
	if (in_array($state, ['disabled', 'deleted'], true)) {
		$router = fas_store()->get('routers', $gh);
		$ikm = fas_key_ikm();
		if ($router !== null && $ikm !== null) {
			$k = opennds_router_key_ikm($ikm, $gh, (int)$router['generation']);
			fas_wipe($ikm);
			$action = is_string($req['auth_get'] ?? null) ? $req['auth_get'] : '';
			$payload = is_string($req['payload'] ?? null) ? $req['payload'] : '';
			$mac = is_string($req['authmac'] ?? null) ? $req['authmac'] : '';
			if (opennds_valid_hex($mac, 64) && hash_equals(opennds_authmac($k, $action, $gh, $payload), $mac)) {
				$sig = hash_hmac('sha256', "disabled\n" . $gh, $k);
				fas_wipe($k);
				http_response_code(200);
				exit("disabled $sig\n");
			}
			fas_wipe($k);
		}
	}
	http_response_code(403);
	exit("invalid\n");
}
