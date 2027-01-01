<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * openNDS v12 remote name/email FAS: make the installer.
 *
 * For developers, run from the openNDS source:
 *
 *   php forward_authentication_service/fas-name-email/make-installer.php /tmp/opennds-fas-install.php
 *
 * Packs this FAS and the openNDS page files it uses (templates, every
 * language file, every terms file, splash.css and images), and the FAS
 * admin pages (fas/admin, for enrolment), compressed, into one PHP file,
 * from installer.php.in. The operator uploads that one
 * file to the FAS server and opens it in a browser. See README.md.
 *
 * Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
 */

if (PHP_SAPI !== "cli") {
	http_response_code(404);
	exit(0);
}

function fail($message)
{
	fwrite(STDERR, "make-installer: " . $message . "\n");
	exit(1);
}

if ($argc !== 2) {
	fwrite(STDERR, "Usage: php make-installer.php <output-file.php>\n");
	exit(1);
}

if (!function_exists("gzdeflate")) {
	fail("the PHP zlib module is needed");
}

$here = __DIR__;
$top = dirname(dirname($here));
$pages = $top . "/resources/pages";
$htdocs = $top . "/resources/htdocs";
$out = $argv[1];

/* [path in the installed FAS => source file] */
$files = [
	"fas-name-email.php" => "$here/fas-name-email.php",
	"config.php" => "$here/config.php",
	"lib/pages.php" => "$here/lib/pages.php",
	"lib/fas.php" => "$here/lib/fas.php",
	"splash.css" => "$htdocs/splash.css",
	"images/logo.png" => "$htdocs/images/logo.png",
	"images/favicon.png" => "$htdocs/images/favicon.png",
	"images/splash.jpg" => "$htdocs/images/splash.jpg",
];

foreach (["login", "terms", "wait", "welcome", "error", "blacklisted"] as $page) {
	$files["pages/templates/$page.html"] = "$pages/templates/$page.html";
}

$lang_count = 0;
$terms_count = 0;

foreach (["lang", "terms"] as $folder) {
	$found = glob("$pages/$folder/*.txt");
	sort($found);

	foreach ($found as $path) {
		$files["pages/$folder/" . basename($path)] = $path;

		if ($folder === "lang") {
			$lang_count++;
		} else {
			$terms_count++;
		}
	}
}

if ($lang_count === 0 || $lang_count !== $terms_count) {
	fail("expected one terms file for each language file in $pages (found $lang_count and $terms_count)");
}

/*
 * The FAS admin pages, installed by the installer with enrolment.
 * Not packed: private config.php and credentials.php (the installer writes
 * them), public config.php (written to name the private folder), data,
 * keys, tests and docs.
 */
$admin = "$top/fas/admin";
$admin_sources = [
	"private" => [".htaccess", "index.php", "config.sample.php", "credentials.sample.php"],
	"public" => [".htaccess", "index.php", "admin.php", "enrol.php"],
];

foreach (["private/lib", "private/bin"] as $folder) {
	$admin_sources["private"][] = substr($folder, strlen("private/")) . "/.htaccess";
	$found = glob("$admin/$folder/*.php");
	sort($found);

	foreach ($found as $path) {
		$admin_sources["private"][] = substr($folder, strlen("private/")) . "/" . basename($path);
	}
}

// No GLOB_BRACE: it is not there on every system
$found = array_merge(glob("$admin/public/assets/*.png"), glob("$admin/public/assets/*.css"));
sort($found);

foreach ($found as $path) {
	$admin_sources["public"][] = "assets/" . basename($path);
}

foreach ($admin_sources as $side => $paths) {
	foreach ($paths as $path) {
		$files["admin/$side/$path"] = "$admin/$side/$path";
	}
}

if (!isset($files["admin/private/lib/fas_bridge.php"], $files["admin/private/lib/bootstrap.php"])) {
	fail("cannot find the FAS admin pages in $admin");
}

// The installer fills these in config.sample.php; each must be there once
$admin_config = (string)@file_get_contents("$admin/private/config.sample.php");

foreach (["mail_from", "mail_from_name", "mail_envelope_from"] as $name) {
	if (preg_match_all("/^\\t'" . $name . "' => '[^'\\n]*',\$/m", $admin_config) !== 1) {
		fail("fas/admin/private/config.sample.php has no single line '$name' => '...',");
	}
}

$template = file_get_contents("$here/installer.php.in");

if ($template === false || !preg_match("/const NDS_INSTALL_PATH_RE = '([^']+)';/", $template, $m)) {
	fail("cannot read installer.php.in");
}

$path_re = $m[1];

if (!preg_match("/const NDS_INSTALL_ADMIN_RE = '([^']+)';/", $template, $m)) {
	fail("installer.php.in has no NDS_INSTALL_ADMIN_RE");
}

$admin_re = $m[1];
$data = "NDSFAS1\n";

foreach ($files as $path => $source) {
	if (preg_match('/\Aadmin\/(?:private|public)\/(.+)\z/s', $path, $m)) {
		$path_ok = preg_match($admin_re, $m[1]) === 1;
	} else {
		$path_ok = preg_match($path_re, $path) === 1;
	}

	if (!$path_ok) {
		fail("$path is not a path the installer accepts");
	}

	$bytes = file_get_contents($source);

	if ($bytes === false) {
		fail("cannot read $source");
	}

	$data .= $path . "\n" . strlen($bytes) . "\n" . $bytes;
}

// The installer fills these in config.php; each must be there once, as name = "";
$config = file_get_contents("$here/config.php");

foreach (["key", "enrol_private", "fasremotefqdn", "data_dir", "language", "languages", "terms_operator", "terms_email", "terms_retention"] as $name) {
	if (preg_match_all('/^\$' . $name . ' = "[^"\n]*";$/m', $config) !== 1) {
		fail("config.php has no single line \$$name = \"...\";");
	}
}

$packed = gzdeflate($data, 9);
$version = "unknown";

if (preg_match('/#define VERSION "([^"]+)"/', (string)@file_get_contents("$top/src/conf.h"), $v)) {
	$version = $v[1];
}

$commit = trim((string)@shell_exec("git -C " . escapeshellarg($top) . " rev-parse --short=12 HEAD 2>/dev/null"));

if (preg_match('/\A[0-9a-f]{12}\z/', $commit)) {
	$version .= " " . $commit;
}

$installer = str_replace(
	["@VERSION@", "@PAYLOAD_SHA256@"],
	[$version, hash("sha256", $packed)],
	$template);

if (substr(rtrim($installer), -strlen("__halt_compiler();")) !== "__halt_compiler();") {
	fail("installer.php.in must end with __halt_compiler();");
}

$installer = rtrim($installer) . "\n" . chunk_split(base64_encode($packed), 76, "\n");

if (file_put_contents($out, $installer) === false) {
	fail("cannot write $out");
}

printf("%s: %d files (%d languages, %d terms), %d bytes packed into %d bytes\n",
	$out, count($files), $lang_count, $terms_count, strlen($data), strlen($installer));
