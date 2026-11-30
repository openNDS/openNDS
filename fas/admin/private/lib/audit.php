<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * openNDS v12 FAS admin: the audit log.
 *
 * Append only: one JSON line per entry in data_dir/audit.log.php (guarded).
 * Each entry carries the SHA-256 of the previous entry's line, so removing
 * or changing a line breaks the chain, and the audit page says so.
 */

if (!defined('OPENNDS_FAS')) {
	http_response_code(404);
	exit;
}

function fas_audit_file(): string
{
	return fas_data_dir() . '/audit.log.php';
}

function fas_audit(string $event, array $f = []): void
{
	$file = fas_audit_file();
	$fh = @fopen($file, 'c+');
	if ($fh === false) {
		error_log('openNDS FAS: cannot open the audit log');
		return;
	}
	@chmod($file, 0600);
	flock($fh, LOCK_EX);

	$size = fstat($fh)['size'];
	$prev = '';
	if ($size === 0) {
		fwrite($fh, FAS_GUARD);
	} else {
		$tail = min($size, 8192);
		fseek($fh, -$tail, SEEK_END);
		$lines = explode("\n", rtrim((string)fread($fh, $tail), "\n"));
		$last = end($lines);
		$prev = ($last === false || $last === '' || strpos($last, '<?php') === 0) ? '' : hash('sha256', $last);
	}

	$entry = [
		't' => fas_now(),
		'event' => $event,
		'user' => $f['user'] ?? ($_SESSION['fas_user'] ?? null),
		'ip' => $f['ip'] ?? (PHP_SAPI === 'cli' ? 'cli' : fas_client_ip()),
		'gatewayhash' => $f['gatewayhash'] ?? null,
		'request_id' => $f['request_id'] ?? null,
		'detail' => isset($f['detail']) ? fas_clean_text((string)$f['detail'], 300) : null,
		'prev' => $prev,
	];
	fseek($fh, 0, SEEK_END);
	fwrite($fh, json_encode($entry, JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE | JSON_INVALID_UTF8_SUBSTITUTE) . "\n");
	fflush($fh);
	flock($fh, LOCK_UN);
	fclose($fh);
}

/* Newest first. Returns [entries, chain_ok, total]. */
function fas_audit_read(int $offset = 0, int $limit = 100): array
{
	$s = fas_guarded_read(fas_audit_file());
	if ($s === null || $s === '') {
		return [[], true, 0];
	}
	$lines = explode("\n", rtrim($s, "\n"));
	$ok = true;
	$prev = '';
	$entries = [];
	foreach ($lines as $line) {
		$e = json_decode($line, true);
		if (!is_array($e) || ($e['prev'] ?? null) !== $prev) {
			$ok = false;
		}
		$prev = hash('sha256', $line);
		if (is_array($e)) {
			$entries[] = $e;
		}
	}
	$total = count($entries);

	return [array_slice(array_reverse($entries), $offset, $limit), $ok, $total];
}

/* Limit hits can come in floods: log at most one per key per minute. */
function fas_audit_limit(string $key, string $event, array $f): void
{
	if (fas_rate_ok('audit:' . $key, 1, 60)) {
		fas_audit($event, $f);
	}
}
