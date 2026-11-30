<?php
/* Test only: a level 1 to 4 client redirect handler using the bridge, the
 * way fas-aes-https.php (level 3, fas= encrypted with iv=) or
 * fas-hid-https.php (level 4, fas= base64) would use it. */
define('OPENNDS_FAS_PRIVATE', rtrim((string)require __DIR__ . '/config.php', '/'));
require OPENNDS_FAS_PRIVATE . '/lib/fas_bridge.php';
header('Content-Type: text/plain; charset=utf-8');
$key = opennds_enrolled_redirect_key($_GET, $state);
if ($key === null) {
	http_response_code(403);
	exit("refused $state\n");
}
$fas = (string)($_GET['fas'] ?? '');
$text = isset($_GET['iv']) ? openssl_decrypt(base64_decode($fas), 'aes-256-cbc', $key, 0, (string)$_GET['iv']) : base64_decode($fas, true);
$pairs = [];
foreach (explode(', ', (string)$text) as $pair) {
	$kv = explode('=', $pair, 2);
	if (count($kv) === 2) {
		$pairs[$kv[0]] = $kv[1];
	}
}
if (!isset($pairs['hid'], $pairs['gatewayname'])) {
	http_response_code(403);
	exit("refused undecodable\n");
}
if (!opennds_gatewayhash_matches($pairs['gatewayname'], $_GET['gatewayhash'])) {
	http_response_code(403);
	exit("refused mismatch\n");
}
echo 'ok ' . hash('sha256', $pairs['hid'] . $key) . "\n";
