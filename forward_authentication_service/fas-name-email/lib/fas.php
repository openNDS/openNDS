<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * openNDS v12 remote name/email FAS: the FAS protocol.
 *
 * The client redirect (fas= encrypted with AES-256-CBC, iv=, gatewayhash=)
 * and the openNDS polls (auth_get by HTTP POST: list, view, clear,
 * deauthed and custom), as described in docs/source/fas_api.rst.
 *
 * Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
 */

if (!defined("NDS_FAS")) {
	http_response_code(404);
	exit(0);
}

/* The parameters of fas= that this FAS uses */
const NDS_FAS_PARAMS = [
	"hid",
	"clientip",
	"clientmac",
	"client_type",
	"cpi_query",
	"gatewayname",
	"gatewayurl",
	"version",
	"gatewayaddress",
	"gatewaymac",
	"authdir",
	"originurl",
	"clientif",
];

function nds_fas_hex($text, $len)
{
	return is_string($text) && strlen($text) === $len && ctype_xdigit($text);
}

/* The folder for the queue and the logs, made if needed */
function nds_fas_data_dir()
{
	$dir = $GLOBALS["data_dir"];

	if ($dir === "") {
		$dir = sys_get_temp_dir() . "/opennds-fas-name-email";
	}

	$dir = rtrim($dir, "/");

	if (!is_dir($dir)) {
		@mkdir($dir, 0700, true);
	}

	return $dir;
}

/* Append a line to one of the log files in the data folder */
function nds_fas_log($name, $line)
{
	$dir = nds_fas_data_dir() . "/ndslog";

	if (!is_dir($dir)) {
		@mkdir($dir, 0700);
	}

	@file_put_contents("$dir/$name", date("Y-m-d H:i:s") . ", " . $line . "\n", FILE_APPEND | LOCK_EX);
}

/*
 * Decrypt fas= as openNDS writes it at level 3: base64 of the base64 of the
 * AES-256-CBC cipher text, with the first 32 characters of the key as the
 * AES key and the 16 hex characters of iv= as the IV.
 * Returns the parameters, or null if it cannot be read.
 */
function nds_fas_decrypt($fas, $iv, $key)
{
	if (!is_string($fas) || $fas === "" || !nds_fas_hex($iv, 16) || !is_string($key) || $key === "") {
		return null;
	}

	$inner = base64_decode($fas, true);

	if ($inner === false) {
		return null;
	}

	$text = openssl_decrypt($inner, "AES-256-CBC", $key, 0, $iv);

	if ($text === false) {
		return null;
	}

	$params = [];

	foreach (explode(", ", $text) as $pair) {
		$kv = explode("=", $pair, 2);

		if (count($kv) === 2 && in_array($kv[0], NDS_FAS_PARAMS, true) && !isset($params[$kv[0]])) {
			$params[$kv[0]] = $kv[1];
		}
	}

	if (!isset($params["hid"], $params["clientmac"], $params["gatewayname"])) {
		return null;
	}

	foreach (NDS_FAS_PARAMS as $name) {
		if (!isset($params[$name])) {
			$params[$name] = "";
		}
	}

	return $params;
}

/* The gateway hash: sha256 of the gatewayname as it is sent (url encoded) */
function nds_fas_gatewayhash($gatewayname)
{
	return hash("sha256", trim($gatewayname));
}

/* The id of a client's entry in the auth list */
function nds_fas_rhid($hid, $key)
{
	return hash("sha256", trim($hid) . trim($key));
}

/* A value for the custom string: a space, =, & or % written as %20, %3D, %26 or %25 (loginfields_custom) */
function nds_fas_custom_value($value)
{
	return strtr($value, [
		" " => "%20",
		"=" => "%3D",
		"&" => "%26",
		"%" => "%25",
	]);
}

/*
 * The custom string for BinAuth, with the field names of the built-in
 * login: "username=... emailaddress=... lang=...". Returns null if it is
 * too long for openNDS.
 */
function nds_fas_custom($username, $email, $lang)
{
	$custom = "username=" . nds_fas_custom_value($username)
		. " emailaddress=" . nds_fas_custom_value($email)
		. " lang=" . nds_fas_custom_value($lang);

	if (strlen($custom) > NDS_CUSTOM_MAX) {
		return null;
	}

	return $custom;
}

/* Is the value fine for the field? As loginfields_value_ok() in openNDS */
function nds_fas_value_ok($field, $value)
{
	if (!is_string($value) || $value === "") {
		return false;
	}

	if (strlen($value) > $field["max_len"]) {
		return false;
	}

	if (preg_match('/[\x00-\x1f\x7f]/', $value) === 1) {
		return false;
	}

	if (preg_match("//u", $value) !== 1) {
		return false;
	}

	if ($field["type"] === "email" && strpos($value, "@") === false) {
		return false;
	}

	return true;
}

/* Are the name, the email address and the terms tick all fine? */
function nds_fas_login_ok($values)
{
	$total = 0;

	foreach (NDS_LOGIN_FIELDS as $field) {
		$value = isset($values[$field["name"]]) ? $values[$field["name"]] : "";

		if (!nds_fas_value_ok($field, $value)) {
			return false;
		}

		$total += strlen($value);
	}

	if ($total > NDS_LOGIN_TOTAL_MAX) {
		return false;
	}

	return isset($values["terms"]) && $values["terms"] === "yes";
}

/* The auth list folder of a gateway */
function nds_fas_queue_dir($gatewayhash)
{
	return nds_fas_data_dir() . "/" . $gatewayhash;
}

/*
 * Ask openNDS to let a client in: an entry in the auth list, which openNDS
 * reads at its next poll.
 * "rhid sessionlength uploadrate downloadrate uploadquota downloadquota custom [idletimeout]"
 */
function nds_fas_queue($gatewayhash, $rhid, $custom)
{
	$dir = nds_fas_queue_dir($gatewayhash);

	if (!is_dir($dir) && !@mkdir($dir, 0700)) {
		return false;
	}

	// A new login: a refusal of an earlier one is out of date
	if (is_file("$dir/$rhid.refused")) {
		@unlink("$dir/$rhid.refused");
	}

	$entry = $rhid
		. " " . (int)$GLOBALS["sessionlength"]
		. " " . (int)$GLOBALS["uploadrate"]
		. " " . (int)$GLOBALS["downloadrate"]
		. " " . (int)$GLOBALS["uploadquota"]
		. " " . (int)$GLOBALS["downloadquota"]
		. " " . base64_encode($custom);

	// The idle timeout is an optional last field, so an entry for an older openNDS is unchanged when it is 0
	if ((int)$GLOBALS["idletimeout"] > 0) {
		$entry .= " " . (int)$GLOBALS["idletimeout"];
	}

	return @file_put_contents("$dir/$rhid", $entry . " \n", LOCK_EX) !== false;
}

/*
 * openNDS refused a login (custom notice "refused rhid=<rhid> reason=<reason> attempts_left=<n>").
 * The reason is kept for the wait page; openNDS then acknowledges the entry, which removes it.
 */
function nds_fas_refused_notice($gatewayhash, $notice)
{
	if (preg_match('/\Arefused rhid=([0-9a-f]{64}) reason=(invalid|email_blocked|blacklisted|binauth) attempts_left=([0-9]{1,4})\z/', trim($notice), $m) !== 1) {
		return;
	}

	$dir = nds_fas_queue_dir($gatewayhash);

	if (!is_dir($dir) && !@mkdir($dir, 0700)) {
		return;
	}

	@file_put_contents("$dir/" . $m[1] . ".refused", $m[2] . " " . $m[3] . "\n", LOCK_EX);
}

/*
 * Why openNDS refused the client's login, as ["reason" => ..., "attempts_left" => ...], or null.
 * The reason is read once: it is removed here.
 */
function nds_fas_refusal($gatewayhash, $rhid)
{
	$file = nds_fas_queue_dir($gatewayhash) . "/" . $rhid . ".refused";

	if (!is_file($file)) {
		return null;
	}

	$text = trim((string)@file_get_contents($file));
	@unlink($file);

	if (preg_match('/\A(invalid|email_blocked|blacklisted|binauth) ([0-9]{1,4})\z/', $text, $m) !== 1) {
		return null;
	}

	return ["reason" => $m[1], "attempts_left" => (int)$m[2]];
}

/* Is the client's entry still waiting in the auth list? */
function nds_fas_queued($gatewayhash, $rhid)
{
	return is_file(nds_fas_queue_dir($gatewayhash) . "/" . $rhid);
}

function nds_fas_unqueue($gatewayhash, $rhid)
{
	$file = nds_fas_queue_dir($gatewayhash) . "/" . $rhid;

	if (is_file($file)) {
		@unlink($file);
	}
}

/* The entries of a gateway's auth list, as "* entry entry ..." */
function nds_fas_auth_list($dir, $remove)
{
	$list = "*";

	foreach (scandir($dir) as $client) {
		if (!nds_fas_hex($client, 64)) {
			continue;
		}

		$lines = @file("$dir/$client");

		if ($lines !== false && isset($lines[0])) {
			$list .= " " . rawurlencode(trim($lines[0]));
		}

		if ($remove) {
			@unlink("$dir/$client");
		}
	}

	return trim($list);
}

/*
 * An openNDS poll (POST auth_get). $key is the key for this router.
 * Each poll is signed: authmac = HMAC-SHA256(key, auth_get \n gatewayhash \n payload).
 *  list:     send the auth list and clear it
 *  view:     with an ack list, remove the clients openNDS let in and reply ack;
 *            with "none", send the auth list
 *  clear:    remove every entry (openNDS has just started)
 *  deauthed: a client was logged out (logged), reply ack
 *  custom:   a custom notice (logged), reply ack. "refused rhid=... reason=... attempts_left=..."
 *            says openNDS refused a login (its email checks or BinAuth): the wait page shows why
 */
function nds_fas_poll($key)
{
	header("Content-Type: text/plain; charset=utf-8");
	header("Cache-Control: no-store");

	$action = isset($_POST["auth_get"]) && is_string($_POST["auth_get"]) ? $_POST["auth_get"] : "";
	$gatewayhash = isset($_POST["gatewayhash"]) && is_string($_POST["gatewayhash"]) ? $_POST["gatewayhash"] : "";
	$payload = isset($_POST["payload"]) && is_string($_POST["payload"]) ? $_POST["payload"] : "";
	$authmac = isset($_POST["authmac"]) && is_string($_POST["authmac"]) ? $_POST["authmac"] : "";

	// The hash is one folder name in the data folder. Reject anything else.
	if (!preg_match('/\A[0-9a-f]{64}\z/', $gatewayhash)) {
		exit(0);
	}

	$expect = hash_hmac("sha256", $action . "\n" . $gatewayhash . "\n" . $payload, $key);

	if ($key === "" || !preg_match('/\A[0-9a-f]{64}\z/', $authmac) || !hash_equals($expect, $authmac)) {
		exit(0);
	}

	if ($action === "deauthed") {
		$notice = base64_decode($payload);

		if (strpos($notice, "method=") === false) {
			$notice = base64_decode($notice);
		}

		nds_fas_log("deauthlog.log", $notice);
		echo "ack";
		exit(0);
	}

	if ($action === "custom") {
		$notice = (string)base64_decode($payload);
		nds_fas_log("customlog.log", $notice);
		nds_fas_refused_notice($gatewayhash, $notice);
		echo "ack";
		exit(0);
	}

	$dir = nds_fas_queue_dir($gatewayhash);

	if (!is_dir($dir)) {
		// No clients waiting
		exit(0);
	}

	if ($action === "clear") {
		nds_fas_auth_list($dir, true);

		foreach (glob("$dir/*.refused") ?: [] as $file) {
			@unlink($file);
		}

		exit(0);
	}

	if ($action === "list") {
		echo nds_fas_auth_list($dir, true);
		exit(0);
	}

	if ($action === "view") {
		$acklist = base64_decode($payload);

		if ($acklist !== "none") {
			// openNDS sends "* <rhid> <rhid> ..."
			foreach (preg_split('/\s+/', trim($acklist)) as $client) {
				if (preg_match('/\A[0-9a-f]{64}\z/', $client) && is_file("$dir/$client")) {
					@unlink("$dir/$client");
				}
			}

			echo "ack";
		} else {
			echo nds_fas_auth_list($dir, false);
		}
	}

	exit(0);
}
