<?php
/* SPDX-License-Identifier: GPL-2.0-or-later
 * Test helpers: asserts, a tiny HTTP client with a cookie jar, and a
 * router simulator that speaks the enrolment exchange as the C side will.
 */

$GLOBALS['T_PASS'] = 0;
$GLOBALS['T_FAIL'] = 0;

function t_ok(bool $cond, string $what): bool
{
	if ($cond) {
		$GLOBALS['T_PASS']++;
		echo "  ok   $what\n";
	} else {
		$GLOBALS['T_FAIL']++;
		echo "  FAIL $what\n";
	}

	return $cond;
}

function t_done(): void
{
	printf("\n%d passed, %d failed\n", $GLOBALS['T_PASS'], $GLOBALS['T_FAIL']);
	exit($GLOBALS['T_FAIL'] ? 1 : 0);
}

final class TClient
{
	public $base;
	public $cookies = [];

	public function __construct(string $base)
	{
		$this->base = $base;
	}

	public function req(string $method, string $path, array $form = null, array $headers = []): array
	{
		$u = parse_url($this->base . $path);
		$fp = stream_socket_client('tcp://' . $u['host'] . ':' . $u['port'], $no, $err, 10);
		if (!$fp) {
			throw new RuntimeException("connect: $err");
		}
		stream_set_timeout($fp, 30);
		$body = $form === null ? '' : http_build_query($form, '', '&', PHP_QUERY_RFC1738);
		$h = "$method {$u['path']}" . (isset($u['query']) ? '?' . $u['query'] : '') . " HTTP/1.0\r\nHost: {$u['host']}:{$u['port']}\r\nUser-Agent: smoke\r\n";
		if ($this->cookies) {
			$h .= 'Cookie: ' . implode('; ', array_map(function ($k, $v) { return "$k=$v"; }, array_keys($this->cookies), $this->cookies)) . "\r\n";
		}
		foreach ($headers as $k => $v) {
			$h .= "$k: $v\r\n";
		}
		if ($form !== null) {
			$h .= "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " . strlen($body) . "\r\n";
		}
		fwrite($fp, $h . "\r\n" . $body);
		$raw = stream_get_contents($fp);
		fclose($fp);
		[$head, $resp] = explode("\r\n\r\n", $raw, 2) + [1 => ''];
		preg_match('#^HTTP/\S+ (\d+)#', $head, $m);
		$hdrs = [];
		foreach (array_slice(explode("\r\n", $head), 1) as $line) {
			[$k, $v] = array_map('trim', explode(':', $line, 2)) + [1 => ''];
			$hdrs[strtolower($k)][] = $v;
			if (strtolower($k) === 'set-cookie') {
				[$pair] = explode(';', $v, 2);
				[$ck, $cv] = explode('=', $pair, 2);
				if ($cv === '' || stripos($v, 'expires=Thu, 01 Jan 1970') !== false || stripos($v, 'Max-Age=0') !== false) {
					unset($this->cookies[$ck]);
				} else {
					$this->cookies[$ck] = $cv;
				}
			}
		}

		return ['status' => (int)($m[1] ?? 0), 'headers' => $hdrs, 'body' => $resp];
	}

	public function get(string $path): array
	{
		return $this->req('GET', $path);
	}

	/* POST, then follow a 303 like a browser */
	public function post(string $path, array $form, bool $follow = true): array
	{
		$r = $this->req('POST', $path, $form);
		if ($follow && $r['status'] === 303) {
			$loc = $r['headers']['location'][0];
			return $this->get(dirname($path) . '/' . $loc);
		}

		return $r;
	}
}

function t_csrf(string $html): string
{
	preg_match('/name="csrf" value="([0-9a-f]{64})"/', $html, $m);

	return $m[1] ?? '';
}

/* ---- Router simulator ---- */

final class TRouter
{
	public $name_enc;
	public $gh;
	public $mac;
	public $sk;
	public $pk;
	public $rid;
	public $nonce;
	public $key;

	public function __construct(string $gwname, string $mac)
	{
		$this->mac = $mac;
		$this->name_enc = rawurlencode("$gwname Node:$mac ");
		$this->gh = hash('sha256', $this->name_enc);
	}

	public static function payload(array $pairs): string
	{
		$s = '';
		foreach ($pairs as $k => $v) {
			$s .= "$k=$v, ";
		}

		return base64_encode($s);
	}

	public function newRequest(): array
	{
		$kp = sodium_crypto_box_keypair();
		$this->sk = sodium_crypto_box_secretkey($kp);
		$this->pk = bin2hex(sodium_crypto_box_publickey($kp));
		$this->rid = bin2hex(random_bytes(16));

		return ['enrol' => 'request', 'gatewayhash' => $this->gh, 'payload' => self::payload([
			'request_id' => $this->rid,
			'pubkey' => $this->pk,
			'gatewayname' => $this->name_enc,
			'gatewaymac' => $this->mac,
			'gatewayaddress' => '192.168.50.1:2050',
			'hostname' => 'OpenWrt',
			'model' => rawurlencode('GL.iNet GL-MT3000'),
			'version' => '12.0.0',
			'time' => (string)time(),
		])];
	}

	public function poll(): array
	{
		return ['enrol' => 'poll', 'gatewayhash' => $this->gh, 'payload' => self::payload(['request_id' => $this->rid])];
	}

	public function pairingCode(): string
	{
		$d = hash('sha256', "opennds/12 pairing\n{$this->gh}\n{$this->rid}\n{$this->pk}\n{$this->nonce}", true);
		$s = sprintf('%08d', unpack('N', substr($d, 0, 4))[1] % 100000000);

		return substr($s, 0, 4) . ' ' . substr($s, 4);
	}

	/* Section 7.4, the router's side. Returns the key or null. */
	/* The client redirect query at level 3 (encrypted, iv=) or 4 (base64),
	 * ending in &gatewayhash= as openNDS 40041e8 sends it. */
	public function redirectQuery(int $level, string $hid, ?string $key = null, ?string $gh = null): string
	{
		$key = $key ?? $this->key;
		$text = "hid=$hid, clientip=192.168.50.20, clientmac=02:00:00:00:00:20, client_type=cpd_can, cpi_query=, gatewayname={$this->name_enc}, "
			. "gatewayurl=http%3a%2f%2f192.168.50.1, version=12.0.0, gatewayaddress=192.168.50.1:2050, gatewaymac={$this->mac}, originurl=, clientif=br-test, themespec=, ";
		if ($level === 2 || $level === 3) {
			$iv = bin2hex(random_bytes(8));
			$fas = base64_encode(openssl_encrypt($text, 'aes-256-cbc', substr($key, 0, 32), 0, $iv));
			$q = '?fas=' . rawurlencode($fas) . "&iv=$iv";
		} else {
			$q = '?fas=' . rawurlencode(base64_encode($text));
		}

		return $q . '&gatewayhash=' . ($gh ?? $this->gh);
	}

	public function unwrap(string $line): ?string
	{
		$f = explode(' ', trim($line));
		if (count($f) !== 5 || $f[0] !== 'approved') {
			return null;
		}
		[, $eph, $iv, $ct, $tag] = $f;
		$shared = sodium_crypto_scalarmult($this->sk, hex2bin($eph));
		$info = "opennds/12 enrol wrap\n{$this->gh}\n{$this->rid}\n$eph\n{$this->pk}";
		$wrap = hash_hkdf('sha256', $shared, 32, $info, 'opennds/12 enrol salt');
		$aad = "opennds/12 enrol\n{$this->gh}\n{$this->rid}";
		$key = openssl_decrypt(hex2bin($ct), 'aes-256-gcm', $wrap, OPENSSL_RAW_DATA, hex2bin($iv), hex2bin($tag), $aad);
		if ($key === false || !preg_match('/^[0-9a-f]{64}$/', $key)) {
			return null;
		}
		$this->key = $key;
		$this->sk = null;   // enrol.key is deleted once the key is picked up

		return $key;
	}

	public function signed(string $action, array $pairs, ?string $key = null): array
	{
		$b64 = self::payload($pairs);

		return ['enrol' => $action, 'gatewayhash' => $this->gh, 'payload' => $b64,
			'authmac' => hash_hmac('sha256', "$action\n{$this->gh}\n$b64", $key ?? $this->key)];
	}

	public function confirm(): array
	{
		return $this->signed('confirm', ['request_id' => $this->rid, 'time' => (string)time()]);
	}

	/* Returns [request, nonce] */
	public function status(?string $key = null): array
	{
		$n = bin2hex(random_bytes(16));

		return [$this->signed('status', ['nonce' => $n, 'time' => (string)time(), 'version' => '12.0.0'], $key), $n];
	}

	/* Check a "<word> <sig>" status reply. Returns the word, or null if the signature is wrong. */
	public function checkStatus(string $line, string $nonce, ?string $key = null): ?string
	{
		$f = explode(' ', trim($line));
		if (count($f) !== 2) {
			return null;
		}
		$want = hash_hmac('sha256', $f[0] . "\n" . $this->gh . "\n" . $nonce, $key ?? $this->key);

		return hash_equals($want, $f[1]) ? $f[0] : null;
	}
}
