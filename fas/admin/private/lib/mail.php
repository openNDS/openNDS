<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: sending the sign-in email.
 * PHP mail() (no SMTP library, no Composer), or a file outbox for tests.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

function fas_mail_header_safe(string $s): string
{
	return str_replace(["\r", "\n", "\0"], '', $s);
}

function fas_mail_encode_name(string $s): string
{
	$s = fas_mail_header_safe($s);

	return preg_match('/^[A-Za-z0-9 ._-]*$/', $s) ? $s : '=?UTF-8?B?' . base64_encode($s) . '?=';
}

function fas_send_mail(string $to, string $subject, string $body): bool
{
	$to = fas_mail_header_safe($to);
	if (!filter_var($to, FILTER_VALIDATE_EMAIL)) {
		return false;
	}
	$from = fas_mail_header_safe((string)fas_cfg('mail_from', ''));
	if (!filter_var($from, FILTER_VALIDATE_EMAIL)) {
		error_log('openNDS FAS: mail_from is not set in config.php');
		return false;
	}
	$domain = substr(strrchr($from, '@'), 1);
	$headers = [
		'From' => fas_mail_encode_name((string)fas_cfg('mail_from_name', 'openNDS FAS')) . " <$from>",
		'Message-ID' => '<' . fas_random_hex(16) . '@' . $domain . '>',
		'Date' => date(DATE_RFC2822),
		'MIME-Version' => '1.0',
		'Content-Type' => 'text/plain; charset=UTF-8',
		'Content-Transfer-Encoding' => '8bit',
		'Auto-Submitted' => 'auto-generated',
		'X-Auto-Response-Suppress' => 'All',
	];
	$subject_enc = fas_mail_encode_name($subject);
	$body = str_replace(["\r\n", "\r"], "\n", $body);

	if (fas_cfg('mail_transport', 'mail') === 'file') {
		$dir = fas_data_dir() . '/outbox';
		fas_private_mkdir($dir);
		$msg = "To: $to\nSubject: $subject_enc\n";
		foreach ($headers as $k => $v) {
			$msg .= "$k: $v\n";
		}
		return fas_guarded_write($dir . '/' . sprintf('%d-%s.eml.php', fas_now(), fas_random_hex(4)), $msg . "\n" . $body);
	}

	$envelope = fas_mail_header_safe((string)fas_cfg('mail_envelope_from', ''));
	$extra = filter_var($envelope, FILTER_VALIDATE_EMAIL) ? '-f' . $envelope : '';
	$hdr = '';
	foreach ($headers as $k => $v) {
		$hdr .= "$k: $v\r\n";
	}
	$hdr = rtrim($hdr, "\r\n");

	return $extra !== '' ? @mail($to, $subject_enc, $body, $hdr, $extra) : @mail($to, $subject_enc, $body, $hdr);
}
