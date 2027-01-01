<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * openNDS v12 remote name/email FAS: the page builder.
 *
 * A PHP copy of what openNDS does in src/lib/pages.c for the login, terms,
 * wait, welcome and error pages, so this FAS shows the same pages, in the
 * same languages, as the built-in login. The templates, language files and
 * terms files are the openNDS ones (resources/pages), copied next to this
 * FAS by make-installer.php or make-bundle.sh.
 *
 * Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
 */

if (!defined("NDS_FAS")) {
	http_response_code(404);
	exit(0);
}

const NDS_FSI = "\u{2068}";
const NDS_PDI = "\u{2069}";

/* Used in attributes (lang, dir, URLs, CSS classes): escaped but not isolated */
const NDS_BARE_VALUES = [
	"lang",
	"dir",
	"asset_prefix",
	"form_action",
	"terms_url",
	"meter_pct",
	"meter_hidden",
	"lang_form_action",
	"langform_class",
	"terms_fallback_class",
	"terms_info_class",
	"terms_dir",
	"terms_lang",
	"continue_url",
	"code_hidden",
	"logo_url",
	"banner_url",
	"username",
	"email",
	"terms_checked",
	"before_continue_url",
];

/* Already built markup: inserted as it is */
const NDS_TRUSTED_VALUES = [
	"lang_options",
	"terms_html",
	"details_html",
	"brand_text_html",
	"brand_link_html",
	"brand_style_html",
	"brand_footer_html",
	"login_fields_html",
	"login_error_html",
	"theme_fields_html",
	"theme_css_html",
	"before_continue_html",
];

/* Languages whose terms are the legal text (the others are informational translations) */
const NDS_TERMS_CANONICAL = [
	"en",
	"de",
];

/* The standard login fields of the built-in login (loginfields_default) */
const NDS_LOGIN_FIELDS = [
	["name" => "username", "type" => "text", "label" => "login.username", "max_len" => 64],
	["name" => "email", "type" => "email", "label" => "login.email", "max_len" => 128],
];

/* LOGINFIELDS_TOTAL_MAX and LOGINFIELDS_CUSTOM_MAX in src/lib/loginfields.h */
const NDS_LOGIN_TOTAL_MAX = 512;
const NDS_CUSTOM_MAX = 760;

const NDS_CODE_MAX = 32;

function nds_escape($text)
{
	return strtr((string)$text, [
		"&" => "&amp;",
		"<" => "&lt;",
		">" => "&gt;",
		"\"" => "&quot;",
		"'" => "&#x27;",
	]);
}

function nds_isolate($text)
{
	return NDS_FSI . $text . NDS_PDI;
}

/* A language code as openNDS accepts it: letters, digits, - and _, starting with a letter or digit */
function nds_code_valid($code)
{
	if (!is_string($code) || $code === "" || strlen($code) >= NDS_CODE_MAX) {
		return false;
	}

	return preg_match('/\A[A-Za-z0-9][A-Za-z0-9_-]*\z/', $code) === 1;
}

/* Read a strings file (key=value lines) on top of $dict */
function nds_load_strings($path, &$dict)
{
	if (!is_file($path)) {
		return false;
	}

	$data = file_get_contents($path);

	if ($data === false) {
		return false;
	}

	if (substr($data, 0, 3) === "\xef\xbb\xbf") {
		$data = substr($data, 3);
	}

	foreach (explode("\n", $data) as $line) {
		$line = rtrim($line, "\r");

		if (ltrim($line, " ") === "" || ltrim($line, " ")[0] === "#") {
			continue;
		}

		$equals = strpos($line, "=");

		if ($equals === false) {
			continue;
		}

		$key = trim(substr($line, 0, $equals));

		if (preg_match('/\A[a-z0-9_.]+\z/', $key) !== 1) {
			continue;
		}

		// The value is not trimmed: leading and trailing spaces matter
		$dict[$key] = strtr(substr($line, $equals + 1), ["\\\\" => "\\", "\\n" => "\n"]);
	}

	return true;
}

/* The strings of a language: English first, so a missing string is shown in English */
function nds_load_language($pages_dir, $code)
{
	$strings = [];
	nds_load_strings("$pages_dir/lang/en.txt", $strings);

	if ($code !== "en" && nds_code_valid($code)) {
		nds_load_strings("$pages_dir/lang/$code.txt", $strings);
	}

	if (!isset($strings["dir"]) || ($strings["dir"] !== "ltr" && $strings["dir"] !== "rtl")) {
		$strings["dir"] = "ltr";
	}

	if (!isset($strings["lang"])) {
		if (preg_match('/\A[a-z][a-z]/', $code) === 1) {
			$strings["lang"] = $code;
		} else {
			$strings["lang"] = "en";
		}
	}

	if (!isset($strings["name"])) {
		$strings["name"] = $code;
	}

	return $strings;
}

/* %1, %2 ... filled from $args, %% is a percent sign */
function nds_format($text, $args)
{
	return preg_replace_callback('/%(%|[0-9]+)?/', function ($m) use ($args) {
		if (!isset($m[1])) {
			return "%";
		}

		if ($m[1] === "%") {
			return "%";
		}

		$slot = (int)$m[1];

		if ($slot >= 1 && $slot <= count($args)) {
			return $args[$slot - 1];
		}

		// No argument for this slot: leave it as it is
		return $m[0];
	}, $text);
}

function nds_lookup($strings, $key)
{
	if (isset($strings[$key])) {
		return $strings[$key];
	}

	return $key;
}

function nds_resolve_value($name, $values)
{
	if (!isset($values[$name])) {
		return "";
	}

	if (in_array($name, NDS_TRUSTED_VALUES, true)) {
		return $values[$name];
	}

	if (in_array($name, NDS_BARE_VALUES, true)) {
		return nds_escape($values[$name]);
	}

	return nds_isolate(nds_escape($values[$name]));
}

/* {{t:key}} and {{t:key:v:name:t:key...}} */
function nds_resolve_text($tokens, $strings, $values)
{
	$args = [];
	$count = count($tokens);
	$i = 2;

	while ($i + 1 < $count) {
		if ($tokens[$i] === "v") {
			$arg = isset($values[$tokens[$i + 1]]) ? $values[$tokens[$i + 1]] : "";
		} elseif ($tokens[$i] === "t") {
			$arg = nds_lookup($strings, $tokens[$i + 1]);
		} else {
			break;
		}

		// Each argument is isolated, then the whole result, so "247 MB" stays together
		$args[] = nds_isolate($arg);
		$i += 2;
	}

	if (count($args) === 0) {
		return nds_escape(nds_lookup($strings, $tokens[1]));
	}

	return nds_isolate(nds_escape(nds_format(nds_lookup($strings, $tokens[1]), $args)));
}

function nds_resolve_placeholder($inner, $strings, $values)
{
	$tokens = explode(":", $inner);

	if (count($tokens) > 32 || count($tokens) < 2 || $tokens[0] === "") {
		return "";
	}

	if ($tokens[0] === "v") {
		return nds_resolve_value($tokens[1], $values);
	}

	if ($tokens[0] === "t") {
		return nds_resolve_text($tokens, $strings, $values);
	}

	return "";
}

/* Fill in each {{...}} of a template */
function nds_render($source, $strings, $values)
{
	return preg_replace_callback('/\{\{([^}]*)\}\}/', function ($m) use ($strings, $values) {
		return nds_resolve_placeholder($m[1], $strings, $values);
	}, $source);
}

/* The terms markup (headings, bullets, numbered items, paragraphs) of already escaped text */
function nds_terms_markup($escaped)
{
	$out = "";
	$mode = "";

	$close = function () use (&$out, &$mode) {
		if ($mode === "p") {
			$out .= "</p>\n";
		} elseif ($mode === "ul") {
			$out .= "</li>\n</ul>\n";
		} elseif ($mode === "ol") {
			$out .= "</li>\n</ol>\n";
		}

		$mode = "";
	};

	$item = function ($list, $text) use (&$out, &$mode, $close) {
		if ($mode !== $list) {
			$close();
			$out .= "<$list>\n<li>";
			$mode = $list;
		} else {
			$out .= "</li>\n<li>";
		}

		$out .= $text;
	};

	foreach (explode("\n", $escaped) as $line) {
		$line = rtrim($line, "\r");

		if (strncmp($line, "## ", 3) === 0) {
			$close();
			$out .= "<h2>" . substr($line, 3) . "</h2>\n";
			continue;
		}

		if ($line !== "" && $line[0] === "#") {
			// A comment
			continue;
		}

		if (strncmp($line, "- ", 2) === 0) {
			$item("ul", substr($line, 2));
			continue;
		}

		if (preg_match('/\A[0-9]+\. /', $line, $m) === 1) {
			$item("ol", substr($line, strlen($m[0])));
			continue;
		}

		if (trim($line) === "") {
			$close();
			continue;
		}

		if ($mode === "ul" || $mode === "ol" || $mode === "p") {
			// More text for the same item or paragraph
			$out .= " " . $line;
			continue;
		}

		$close();
		$out .= "<p>" . $line;
		$mode = "p";
	}

	$close();
	return $out;
}

/* The CLDR plural category for n in this language */
function nds_plural_category($lang, $n)
{
	$prefix = function ($code) use ($lang) {
		$len = strlen($code);
		return strncmp($lang, $code, $len) === 0 && (strlen($lang) === $len || $lang[$len] === "-");
	};

	foreach (["ja", "zh", "ko", "vi", "id"] as $code) {
		if ($prefix($code)) {
			return "other";
		}
	}

	$n10 = $n % 10;
	$n100 = $n % 100;

	if ($prefix("ar")) {
		if ($n === 0) {
			return "zero";
		}

		if ($n === 1) {
			return "one";
		}

		if ($n === 2) {
			return "two";
		}

		if ($n100 >= 3 && $n100 <= 10) {
			return "few";
		}

		if ($n100 >= 11 && $n100 <= 99) {
			return "many";
		}

		return "other";
	}

	if ($prefix("ru") || $prefix("uk")) {
		if ($n10 === 1 && $n100 !== 11) {
			return "one";
		}

		if ($n10 >= 2 && $n10 <= 4 && ($n100 < 12 || $n100 > 14)) {
			return "few";
		}

		return "other";
	}

	if ($prefix("pl")) {
		if ($n === 1) {
			return "one";
		}

		if ($n10 >= 2 && $n10 <= 4 && ($n100 < 12 || $n100 > 14)) {
			return "few";
		}

		return "many";
	}

	if ($prefix("cs")) {
		if ($n === 1) {
			return "one";
		}

		if ($n >= 2 && $n <= 4) {
			return "few";
		}

		return "other";
	}

	if ($prefix("ro")) {
		if ($n === 1) {
			return "one";
		}

		if ($n === 0 || ($n100 >= 2 && $n100 <= 19)) {
			return "few";
		}

		return "other";
	}

	if ($prefix("fr")) {
		if ($n === 0 || $n === 1) {
			return "one";
		}

		return "other";
	}

	if ($prefix("ga")) {
		if ($n === 1) {
			return "one";
		}

		if ($n === 2) {
			return "two";
		}

		if ($n >= 3 && $n <= 6) {
			return "few";
		}

		if ($n >= 7 && $n <= 10) {
			return "many";
		}

		return "other";
	}

	if ($prefix("gd")) {
		if ($n === 1 || $n === 11) {
			return "one";
		}

		if ($n === 2 || $n === 12) {
			return "two";
		}

		if (($n >= 3 && $n <= 10) || ($n >= 13 && $n <= 19)) {
			return "few";
		}

		return "other";
	}

	if ($n === 1) {
		return "one";
	}

	return "other";
}

/* A data retention time such as "30 days" in the page language; empty is 90 days */
function nds_format_retention($strings, $text)
{
	$text = trim((string)$text);

	if ($text === "") {
		$n = 90;
		$base = "fmt.days";
	} elseif (preg_match('/\A([0-9]+)[ \t]*([A-Za-z]*)\z/', $text, $m) === 1) {
		$n = (int)$m[1];
		$units = [
			"" => "fmt.days",
			"day" => "fmt.days",
			"days" => "fmt.days",
			"hour" => "fmt.hours",
			"hours" => "fmt.hours",
			"week" => "fmt.weeks",
			"weeks" => "fmt.weeks",
			"month" => "fmt.months",
			"months" => "fmt.months",
			"year" => "fmt.years",
			"years" => "fmt.years",
		];
		$unit = strtolower($m[2]);

		if (!isset($units[$unit])) {
			return $text;
		}

		$base = $units[$unit];
	} else {
		return $text;
	}

	$key = $base . "." . nds_plural_category(isset($strings["lang"]) ? $strings["lang"] : "en", $n);

	if (isset($strings[$key])) {
		$pattern = $strings[$key];
	} else {
		$pattern = nds_lookup($strings, $base);
	}

	return nds_format($pattern, [(string)$n]);
}

/* The offered languages: left to right ones by code, then right to left ones by code */
function nds_languages($pages_dir, $allowlist)
{
	$found = [];

	foreach (glob("$pages_dir/lang/*.txt") as $path) {
		$code = basename($path, ".txt");

		if (!nds_code_valid($code)) {
			continue;
		}

		$meta = [];

		if (!nds_load_strings($path, $meta)) {
			continue;
		}

		$found[] = [
			"code" => $code,
			"name" => (isset($meta["name"]) && $meta["name"] !== "") ? $meta["name"] : $code,
			"lang" => (isset($meta["lang"]) && $meta["lang"] !== "") ? $meta["lang"] : $code,
			"dir" => (isset($meta["dir"]) && $meta["dir"] === "rtl") ? "rtl" : "ltr",
		];
	}

	usort($found, function ($a, $b) {
		if ($a["dir"] !== $b["dir"]) {
			return ($a["dir"] === "rtl") ? 1 : -1;
		}

		return strcmp($a["code"], $b["code"]);
	});

	$allowlist = trim((string)$allowlist);

	if ($allowlist === "") {
		return $found;
	}

	$allowed = preg_split('/\s+/', $allowlist);
	$langs = [];

	foreach ($found as $lang) {
		if (in_array($lang["code"], $allowed, true)) {
			$langs[] = $lang;
		}
	}

	return $langs;
}

function nds_lang_options($langs, $current)
{
	$options = [];

	foreach ($langs as $lang) {
		$option = "<option value=\"" . nds_escape($lang["code"]) . "\" lang=\"" . nds_escape($lang["lang"]) . "\" dir=\"" . $lang["dir"] . "\"";

		if ($lang["code"] === $current) {
			$option .= " selected";
		}

		$options[] = $option . ">" . nds_escape($lang["name"]) . "</option>";
	}

	return implode("\n          ", $options);
}

function nds_offered_code($langs, $code, $any_case)
{
	if (!is_string($code) || $code === "") {
		return null;
	}

	foreach ($langs as $lang) {
		if ($lang["code"] === $code) {
			return $lang["code"];
		}

		if ($any_case && strcasecmp($lang["code"], $code) === 0) {
			return $lang["code"];
		}
	}

	return null;
}

/* A browser language tag that should be tried as a different offered code */
function nds_accept_alias($tag)
{
	$aliases = [
		"zh-tw" => "zh-Hant",
		"zh-hk" => "zh-Hant",
		"zh-mo" => "zh-Hant",
		"zh-cn" => "zh-Hans",
		"zh-sg" => "zh-Hans",
		"zh" => "zh-Hans",
		"no" => "nb",
		"no-no" => "nb",
	];
	$tag = strtolower($tag);

	if (isset($aliases[$tag])) {
		return $aliases[$tag];
	}

	return null;
}

/* Match one Accept-Language tag to an offered code: the tag, its alias, then shorter forms of it */
function nds_match_accept_tag($langs, $tag)
{
	while ($tag !== "") {
		$found = nds_offered_code($langs, $tag, true);

		if ($found !== null) {
			return $found;
		}

		$alias = nds_accept_alias($tag);

		if ($alias !== null) {
			$found = nds_offered_code($langs, $alias, true);

			if ($found !== null) {
				return $found;
			}
		}

		$cut = strrpos($tag, "-");

		if ($cut === false) {
			break;
		}

		$tag = substr($tag, 0, $cut);
	}

	return null;
}

/* The offered language that best matches an Accept-Language header, or null */
function nds_match_accept_language($langs, $header)
{
	if (!is_string($header) || $header === "") {
		return null;
	}

	$tags = [];

	foreach (array_slice(explode(",", $header), 0, 16) as $token) {
		$q = 1000;
		$parts = explode(";", $token, 2);

		if (isset($parts[1]) && preg_match('/[qQ]=[ \t]*(\S*)/', $parts[1], $m) === 1) {
			if (preg_match('/\A(0(\.[0-9]{0,3})?|1(\.0{0,3})?)\z/', $m[1]) !== 1) {
				continue;
			}

			$q = (int)round((float)$m[1] * 1000);
		}

		$tag = str_replace([" ", "\t"], "", $parts[0]);

		if ($tag === "" || $tag === "*" || strlen($tag) >= NDS_CODE_MAX) {
			continue;
		}

		if (preg_match('/\A[A-Za-z0-9][A-Za-z0-9_-]*\z/', $tag) !== 1) {
			continue;
		}

		$tags[] = ["tag" => $tag, "q" => $q, "order" => count($tags)];
	}

	// Highest q first; at the same q, the earlier tag in the header wins
	usort($tags, function ($a, $b) {
		if ($a["q"] !== $b["q"]) {
			return $b["q"] - $a["q"];
		}

		return $a["order"] - $b["order"];
	});

	foreach ($tags as $tag) {
		$found = nds_match_accept_tag($langs, $tag["tag"]);

		if ($found !== null) {
			return $found;
		}
	}

	return null;
}

/*
 * The page language, as openNDS chooses it: the visitor's choice, then the
 * browser's Accept-Language, then the configured language, then English,
 * then the first offered language.
 */
function nds_choose_language($langs, $requested, $accept_language, $configured)
{
	$code = nds_offered_code($langs, $requested, false);

	if ($code === null) {
		$code = nds_match_accept_language($langs, $accept_language);
	}

	if ($code === null) {
		$code = nds_offered_code($langs, $configured, false);
	}

	if ($code === null) {
		$code = nds_offered_code($langs, "en", false);
	}

	if ($code === null && count($langs) > 0) {
		$code = $langs[0]["code"];
	}

	if ($code === null) {
		$code = "en";
	}

	return $code;
}

/* Hidden inputs, one per line, as openNDS writes them where the template comment is */
function nds_hidden($fields)
{
	$html = [];

	foreach ($fields as $name => $value) {
		if ($value === null || $value === "") {
			continue;
		}

		$html[] = "<input type=\"hidden\" name=\"" . nds_escape($name) . "\" value=\"" . nds_escape($value) . "\">";
	}

	return implode("\n        ", $html);
}

/* Replace each "<!-- openNDS: ... -->" comment: the language form's with $hidden_lang, the others with $hidden_main */
function nds_insert_hidden($html, $hidden_main, $hidden_lang)
{
	return preg_replace_callback('/<!-- openNDS:.*?-->/s', function ($m) use ($hidden_main, $hidden_lang) {
		if (strpos($m[0], "language") !== false) {
			return $hidden_lang;
		}

		return $hidden_main;
	}, $html);
}

/* The name and email fields, as the built-in login writes them (the kit's markup, without maxlength) */
function nds_login_fields_html($strings, $values)
{
	$html = [];

	foreach (NDS_LOGIN_FIELDS as $field) {
		$name = nds_escape($field["name"]);
		$value = isset($values[$field["name"]]) ? $values[$field["name"]] : "";

		if ($field["type"] === "email") {
			$type = "email";
			$attrs = " autocomplete=\"email\" autocapitalize=\"none\" spellcheck=\"false\"";
		} else {
			$type = "text";
			$attrs = " autocomplete=\"username\" autocapitalize=\"none\" autocorrect=\"off\" spellcheck=\"false\"";
		}

		$html[] = "<div class=\"field\">\n          <label for=\"$name\">" . nds_escape(nds_lookup($strings, $field["label"])) . "</label>\n"
			. "          <input class=\"input\" type=\"$type\" id=\"$name\" name=\"$name\"$attrs value=\"" . nds_escape($value) . "\" required>\n"
			. "        </div>";
	}

	return implode("\n        ", $html);
}

/* The message shown above the form after a refused login, or "", with the attempts left if above 0 (as the built-in login) */
function nds_login_error_html($strings, $key, $attempts_left = 0)
{
	if ($key === null || $key === "") {
		return "";
	}

	$html = "\n      <div class=\"msg msg--error\">\n        <p class=\"lede\" role=\"alert\">" . nds_escape(nds_lookup($strings, $key)) . "</p>";

	if ($attempts_left > 0) {
		$html .= "\n        <p class=\"lede\">" . nds_escape(nds_format(nds_lookup($strings, "login.attempts_left"), [(string)$attempts_left])) . "</p>";
	}

	return $html . "\n      </div>";
}

/* The terms values: the terms body in the page language (or English), its notices, and the fill-ins */
function nds_terms_values($pages_dir, $code, $strings, &$values)
{
	$fallback = true;
	$path = "$pages_dir/terms/en.txt";

	if (nds_code_valid($code) && is_file("$pages_dir/terms/$code.txt")) {
		$path = "$pages_dir/terms/$code.txt";
		$fallback = false;
	}

	// English terms take the English defaults, so "90 days" is not in another language mid sentence
	$fill = $strings;

	if ($fallback) {
		$fill = nds_load_language($pages_dir, "en");
	}

	if (!isset($values["operator_name"]) || $values["operator_name"] === "") {
		$values["operator_name"] = $values["gateway_name"];
	}

	if (!isset($values["contact_email"]) || $values["contact_email"] === "") {
		$values["contact_email"] = nds_lookup($fill, "terms.contact_unset");
	}

	$values["data_retention"] = nds_format_retention($fill, isset($values["data_retention"]) ? $values["data_retention"] : "");

	$html = "";

	if (is_file($path)) {
		$data = file_get_contents($path);

		if (substr($data, 0, 3) === "\xef\xbb\xbf") {
			$data = substr($data, 3);
		}

		$html = nds_render(nds_terms_markup(nds_escape($data)), $strings, $values);
	} else {
		$fallback = true;
	}

	$values["terms_html"] = $html;
	$values["terms_fallback_class"] = $fallback ? "" : " notice--off";

	if (!$fallback && !in_array($code, NDS_TERMS_CANONICAL, true)) {
		$values["terms_info_class"] = "";
	} else {
		$values["terms_info_class"] = " notice--off";
	}

	// The terms body can be English on a right to left page
	if ($fallback) {
		$values["terms_dir"] = "ltr";
		$values["terms_lang"] = "en";
	} else {
		$values["terms_dir"] = $strings["dir"];
		$values["terms_lang"] = ($strings["lang"] !== "") ? $strings["lang"] : $code;
	}
}

/*
 * Build one page.
 * $page: name (login, terms, wait, welcome, error, blacklisted), code (the
 * language), langs (offered languages), values, hidden_main and hidden_lang,
 * and for the login page login_error (a string key or "") and attempts_left.
 */
function nds_build_page($pages_dir, $page)
{
	$path = "$pages_dir/templates/" . $page["name"] . ".html";

	if (!is_file($path)) {
		return null;
	}

	$source = file_get_contents($path);

	if (substr($source, 0, 3) === "\xef\xbb\xbf") {
		$source = substr($source, 3);
	}

	$strings = nds_load_language($pages_dir, $page["code"]);
	$values = $page["values"];
	$values["lang"] = $strings["lang"];
	$values["dir"] = $strings["dir"];
	$values["lang_options"] = nds_lang_options($page["langs"], $page["code"]);
	$values["langform_class"] = (count($page["langs"]) < 2) ? " langform--off" : "";

	foreach (["brand_text_html", "brand_link_html", "brand_style_html", "brand_footer_html", "theme_css_html"] as $key) {
		if (!isset($values[$key])) {
			$values[$key] = "";
		}
	}

	if ($page["name"] === "terms") {
		nds_terms_values($pages_dir, $page["code"], $strings, $values);
	}

	if ($page["name"] === "login") {
		$values["login_fields_html"] = nds_login_fields_html($strings, $values);
		$values["login_error_html"] = nds_login_error_html($strings,
			isset($page["login_error"]) ? $page["login_error"] : "",
			isset($page["attempts_left"]) ? (int)$page["attempts_left"] : 0);
	}

	$html = nds_render($source, $strings, $values);

	return nds_insert_hidden($html, $page["hidden_main"], $page["hidden_lang"]);
}
