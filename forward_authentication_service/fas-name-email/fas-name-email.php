<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * openNDS v12 remote name/email FAS.
 *
 * A Forward Authentication Service for a remote HTTPS server. It asks
 * for a name and an email address, with the same pages, languages and
 * terms of service as the openNDS built-in login (login_option_enabled 2).
 *
 * The router uses fas_secure_enabled 3: openNDS sends the client details
 * encrypted (AES-256-CBC) and reads the logins from this FAS with signed
 * HTTP POST polls. The name, email address and chosen language go back to
 * openNDS in the custom string, which BinAuth receives:
 *   username=<name> emailaddress=<email> lang=<code>
 *
 * Settings are in config.php. See README.md.
 *
 * Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
 */

define("NDS_FAS", 1);

require __DIR__ . "/config.php";
require __DIR__ . "/lib/pages.php";
require __DIR__ . "/lib/fas.php";

$pages_dir = __DIR__ . "/pages";

if ($enrol_private !== "") {
	define("OPENNDS_FAS_PRIVATE", rtrim($enrol_private, "/"));
	require OPENNDS_FAS_PRIVATE . "/lib/fas_bridge.php";
	// Routers with no fas_enrol_url send their enrolment requests here
	opennds_enrol_dispatch();
}

// Plain HTTP goes to the same page over HTTPS, at the configured name only (never the request Host)
if (empty($_SERVER["HTTPS"]) || $_SERVER["HTTPS"] === "off") {
	$request_uri = isset($_SERVER["REQUEST_URI"]) ? (string)$_SERVER["REQUEST_URI"] : "/";

	if ($fasremotefqdn !== ""
			&& preg_match('/\A[A-Za-z0-9.-]+(:[0-9]{1,5})?\z/', $fasremotefqdn) === 1
			&& preg_match('/\A\/(?![\/\\\\])[^\x00-\x20\x7f]*\z/', $request_uri) === 1) {
		header("Location: https://" . $fasremotefqdn . $request_uri, true, 301);
		exit(0);
	}
}

// An openNDS poll
if (($_SERVER["REQUEST_METHOD"] ?? "") === "POST" && isset($_POST["auth_get"])) {
	if ($enrol_private !== "") {
		// The router's own key; this answers and exits for a router that may not poll
		nds_fas_poll(opennds_enrolled_poll_key($_POST));
	}

	nds_fas_poll($key);
}

header("Content-Type: text/html; charset=utf-8");
header("Cache-Control: no-store");

/* A request value as a string, or "" */
function nds_get($name)
{
	if (isset($_GET[$name]) && is_string($_GET[$name])) {
		return $_GET[$name];
	}

	return "";
}

/* A URL for a link, if it is http or https, or "" */
function nds_link($url)
{
	if (preg_match('/\Ahttps?:\/\/[^\x00-\x20\x7f"<>]+\z/i', $url) === 1) {
		return $url;
	}

	return "";
}

function nds_refuse($reason)
{
	http_response_code(403);
	error_log("openNDS name/email FAS: request refused: " . $reason);
	echo "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><title>403</title></head>"
		. "<body><p>This Wi-Fi is not set up for sign-in yet. Please tell the network operator.</p></body></html>\n";
	exit(0);
}

$langs = nds_languages($pages_dir, $languages);
$accept_language = isset($_SERVER["HTTP_ACCEPT_LANGUAGE"]) ? (string)$_SERVER["HTTP_ACCEPT_LANGUAGE"] : "";
$lang = nds_choose_language($langs, nds_get("lang"), $accept_language, $language);
$me = isset($_SERVER["SCRIPT_NAME"]) ? (string)$_SERVER["SCRIPT_NAME"] : "/";
$asset_prefix = rtrim(dirname($me), "/") . "/";

$values = [
	"gateway_name" => "",
	"asset_prefix" => $asset_prefix,
	"form_action" => $me,
	"lang_form_action" => $me,
	"logo_url" => $asset_prefix . "images/logo.png",
	"banner_url" => $asset_prefix . "images/splash.jpg",
	"operator_name" => $terms_operator,
	"contact_email" => $terms_email,
	"data_retention" => $terms_retention,
];

/* Send one page */
function nds_show($name, $values, $hidden_main, $hidden_lang, $login_error = "", $attempts_left = 0)
{
	$html = nds_build_page($GLOBALS["pages_dir"], [
		"name" => $name,
		"code" => $GLOBALS["lang"],
		"langs" => $GLOBALS["langs"],
		"values" => $values,
		"hidden_main" => $hidden_main,
		"hidden_lang" => $hidden_lang,
		"login_error" => $login_error,
		"attempts_left" => $attempts_left,
	]);

	if ($html === null) {
		http_response_code(500);
		error_log("openNDS name/email FAS: the $name page template is missing from " . $GLOBALS["pages_dir"]);
		exit(0);
	}

	echo $html;
	exit(0);
}

// A client that is already logged in, sent here by openNDS
if (nds_get("status") === "authenticated") {
	$html = nds_build_page($pages_dir, [
		"name" => "welcome",
		"code" => $lang,
		"langs" => $langs,
		"values" => $values + ["continue_url" => ""],
		"hidden_main" => "",
		"hidden_lang" => nds_hidden(["status" => "authenticated"]),
	]);
	// No link to go on to: the page has no Continue button
	echo preg_replace('/\s*<p class="btn-row">.*?<\/p>/s', "", (string)$html);
	exit(0);
}

// The client redirect: fas= (encrypted), iv= and gatewayhash=
$fas = nds_get("fas");
$iv = nds_get("iv");
$gatewayhash = nds_get("gatewayhash");

if ($fas === "" || $iv === "") {
	nds_refuse("no fas= or iv= in the query");
}

if ($enrol_private !== "") {
	$client_key = opennds_enrolled_redirect_key($_GET, $state);

	if ($client_key === null) {
		nds_refuse("enrolment: $state");
	}
} else {
	$client_key = $key;

	if ($client_key === "") {
		nds_refuse("no key in config.php");
	}
}

$client = nds_fas_decrypt($fas, $iv, $client_key);

if ($client === null) {
	nds_refuse("fas= cannot be decrypted with this key");
}

// The gateway hash only says which key to use; the gatewayname inside fas= must match it
if ($gatewayhash !== "" || $enrol_private !== "") {
	if (!nds_fas_hex($gatewayhash, 64) || !hash_equals(nds_fas_gatewayhash($client["gatewayname"]), strtolower($gatewayhash))) {
		nds_refuse("the gatewayname does not match the gateway hash");
	}
}

$gwhash = nds_fas_gatewayhash($client["gatewayname"]);
$rhid = nds_fas_rhid($client["hid"], $client_key);
$values["gateway_name"] = rawurldecode($client["gatewayname"]);

// Every link back here carries the client redirect, so no session is kept on this server
$redirect = [
	"fas" => $fas,
	"iv" => $iv,
	"gatewayhash" => $gatewayhash,
];

$login_url = $me . "?" . http_build_query($redirect + ["lang" => $lang]);

// What the visitor typed
$typed = [
	"username" => trim(nds_get("username")),
	"email" => trim(nds_get("email")),
];
$agreed = (nds_get("terms") === "yes" || nds_get("agreed") === "yes");

// The wait page: openNDS removes the entry from the auth list when it lets the client in
if (nds_get("wait") !== "") {
	// openNDS refused the login (its email checks or BinAuth) and said why before it removed the entry
	$refusal = nds_fas_refusal($gwhash, $rhid);

	if ($refusal !== null) {
		nds_fas_unqueue($gwhash, $rhid);
		nds_fas_log("ndslog.log", "refused, reason=" . $refusal["reason"] . ", mac=" . $client["clientmac"] . ", ip=" . $client["clientip"] . ", gatewayname=" . $values["gateway_name"]);

		// A blacklisted device gets the blocked page, with no login form, as with the built-in login
		if ($refusal["reason"] === "blacklisted") {
			nds_show("blacklisted", $values, "", nds_hidden($redirect));
		}

		// BinAuth refused it: the error page (could not authorise this device, try again), as with the built-in login
		if ($refusal["reason"] === "binauth") {
			$values["form_action"] = $login_url;
			nds_show("error", $values, "", nds_hidden($redirect));
		}

		$key = ($refusal["reason"] === "email_blocked") ? "login.email_blocked" : "login.invalid";
		$values["username"] = "";
		$values["email"] = "";
		$values["terms_checked"] = "";
		nds_show("login", $values, nds_hidden($redirect + ["lang" => $lang, "login" => "yes"]), nds_hidden($redirect), $key, $refusal["attempts_left"]);
	}

	if (nds_fas_queued($gwhash, $rhid)) {
		$started = (int)nds_get("wait");

		if (time() - $started > (int)$wait_seconds) {
			nds_fas_unqueue($gwhash, $rhid);
			nds_fas_log("ndslog.log", "timed out, mac=" . $client["clientmac"] . ", ip=" . $client["clientip"] . ", gatewayname=" . $values["gateway_name"]);
			$values["form_action"] = $login_url;
			nds_show("error", $values, "", nds_hidden($redirect));
		}

		header("Refresh: 2; url=" . $me . "?" . http_build_query($redirect + ["lang" => $lang, "wait" => (string)$started]));
		nds_show("wait", $values, "", nds_hidden($redirect + ["wait" => (string)$started]));
	}

	nds_fas_log("ndslog.log", "authenticated, mac=" . $client["clientmac"] . ", ip=" . $client["clientip"] . ", gatewayname=" . $values["gateway_name"]);

	// As the built-in login, Continue goes to the status page on the router
	$continue = nds_link(rawurldecode($client["gatewayurl"]));

	if ($continue === "") {
		$continue = nds_link(rawurldecode($client["originurl"]));
	}

	$values["continue_url"] = $continue;
	nds_show("welcome", $values, "", nds_hidden($redirect + ["wait" => nds_get("wait")]));
}

$keep = $typed;

if ($agreed) {
	$keep["agreed"] = "yes";
}

// The terms of service: Back returns to the login page with what was typed
if (nds_get("show_terms") === "yes") {
	nds_show("terms", $values,
		nds_hidden($redirect + ["lang" => $lang] + $keep),
		nds_hidden($redirect + ["show_terms" => "yes"] + $keep));
}

$values["username"] = $typed["username"];
$values["email"] = $typed["email"];
$values["terms_checked"] = $agreed ? " checked" : "";
$hidden_main = nds_hidden($redirect + ["lang" => $lang, "login" => "yes"]);
$hidden_lang = nds_hidden($redirect + $keep);

// The login form was sent
if (nds_get("login") === "yes") {
	$custom = null;

	if (nds_fas_login_ok($typed + ["terms" => nds_get("terms")])) {
		$custom = nds_fas_custom($typed["username"], $typed["email"], $lang);
	}

	if ($custom === null) {
		nds_show("login", $values, $hidden_main, $hidden_lang, "login.invalid");
	}

	if (!nds_fas_queue($gwhash, $rhid, $custom)) {
		error_log("openNDS name/email FAS: cannot write to " . nds_fas_data_dir());
		$values["form_action"] = $login_url;
		nds_show("error", $values, "", nds_hidden($redirect));
	}

	nds_fas_log("ndslog.log", "requested, mac=" . $client["clientmac"] . ", ip=" . $client["clientip"]
		. ", gatewayname=" . $values["gateway_name"] . ", " . $custom
		. ", client_type=" . $client["client_type"] . ", clientif=" . $client["clientif"]
		. ", ua=" . (isset($_SERVER["HTTP_USER_AGENT"]) ? (string)$_SERVER["HTTP_USER_AGENT"] : ""));

	header("Location: " . $me . "?" . http_build_query($redirect + ["lang" => $lang, "wait" => (string)time()]), true, 303);
	exit(0);
}

nds_show("login", $values, $hidden_main, $hidden_lang);
