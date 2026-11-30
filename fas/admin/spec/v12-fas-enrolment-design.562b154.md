# openNDS v12: FAS router enrolment (design)

Status: design, reviewed by Rob on Nov 30 2026 (answers in section 0),
with clarifications agreed with Webby the same day (HTTP 200 `disabled
<sig>` and 403 `invalid` for level 3/4 polls, the pairing code not
shown on the admin page, forgotten routers, `busy` on every action, the
generation as ":<n>", a shared database for a second FAS, and the ikm
in the key file). Rob's later decision the same day: the waiting page
shows the pairing code, so staff on site can read it from a phone
without SSH; pre-registering MACs on the FAS is dropped. The router
side is being built in v12.

This note describes how a router running openNDS gets its FAS key from
the FAS, with an operator approving each router. The FAS side is written
out exactly, so that Webby can build the FAS enrolment script and the
admin page from it.

## 0. Rob's answers (Nov 30 2026)

These replace the proposals where they differ; the sections below are
updated to match.

- **E1 Master key.** The FAS makes the master key itself, the first
  time the operator logs into the admin page. It is stored above the
  web root, or, if that is not possible, in a folder with a deny-all
  rule; the admin page then tests whether the file can be fetched over
  the web and shows a warning if it can. The operator can download a
  backup of the key once. The operator does not need to know the key.
- **E2 Waiting page.** Shows, in the client's language:

      Portal configuration pending.
      If this persists, please inform a responsible person.
      Pairing code: 1234 5678

  The pairing code is shown on the page (Rob, later on Nov 30 2026), so
  staff on site read it from any phone that joins the network, with no
  SSH. Pre-registering MACs on the FAS is not done.
- **E3** With `fas_enrol` set to 1, a faskey set by hand is ignored.
- **E4** The pairing code has 8 digits.
- **E5** Disabling a router logs its clients out.
- **E6** Approving a router again gives it a fresh key: the FAS keeps a
  generation number for each router and mixes it into the derivation
  (section 4.2). The router just uses the key it is given.
- **E7** A router whose signed requests are refused (eg after the
  master key changed) sends a new join request by itself after 1 hour,
  then retries with backoff.
- **E8** No separate status check at levels 3 and 4: the disable notice
  rides on the normal poll replies. At levels 1 and 2 a light status
  check runs every 15 minutes.
- **E9** The admin login's second step is a one-time code sent by email
  (Webby documents the SPF, DKIM and DMARC set-up). An authenticator app
  is future work.
- **E10** `opennds faskey derive` and faskey_derived are removed. With
  no remote FAS (the built-in pages, or a themespec on the router) the
  router keeps its own random faskey and enrolment does not apply.
- **E11** The gateway hash is always added in clear to the redirect, at
  levels 1 to 4.
- **E12** The enrolment url defaults to the FAS url; `fas_enrol_url`
  overrides it.

## 1. What this is for

Today every router has its own `option faskey`, and the operator copies
each key into the FAS by hand. With many routers this is slow and easy
to get wrong, and the FAS ends up holding a list of every router's key.

With enrolment:

- The operator makes **one master key** and gives it to the FAS only.
- Each router's key is worked out from the master key and the router's
  gateway hash. The FAS can work it out again at any time, so it does
  not need to store any router keys.
- A new router asks the FAS to join. Someone on site joins the guest
  network with a phone, opens any web page and reads the pairing code
  from the waiting page (or an admin reads it with `opennds status`).
  The operator finds the request on the admin page, types in that code
  and approves it. The router then picks up its key from
  the FAS, stores it as its normal `option faskey`, and starts working.
- The operator can switch a router off (disable it). It then has to ask
  to join again.

A router never sees the master key. A single router without enrolment
works exactly as it does today (section 12).

## 2. Words used here

- **FAS**: the operator's Forward Authentication Service, eg PHP on a
  web server.
- **Enrolment script**: the part of the FAS that routers talk to when
  they ask to join (a new script, eg `enrol.php`). It has no login.
- **Admin page**: the part of the FAS the operator logs into. Separate
  from the enrolment script.
- **Master key**: the operator's secret, held only by the FAS.
- **Router key**: the key worked out for one router. On the router it
  is `option faskey`.
- **Gateway hash**: the router's identity (section 3).
- **Join request**: the router's request to be given a key.
- **Pairing code**: eight digits that the router works out for its
  request and shows on its waiting page, in `opennds status` and in the
  log. The FAS works out the same code. The operator types the code into
  the admin page, which approves only if it matches.

## 3. The gateway hash

As described in docs/source/fas_api.rst: the SHA-256, in lowercase hex,
of the gateway name, url-encoded, exactly as it appears in the query
sent to the FAS. `opennds status` shows it as "FAS gateway hash".

The gateway name includes the gateway's MAC address, because
`enable_serial_number_suffix` is on by default (eg
`Cafe Test Node:020000005001 `). So routers in a rollout can all have
the same `gatewayname` and still get different gateway hashes and
different keys.

Consequences:

- If the name or the MAC changes, the gateway hash changes. The router
  then has no valid key. It notices this at start and sends a new join
  request (section 7.6).
- Enrolment needs `enable_serial_number_suffix` on. With it off, two
  routers with the same name would get the same key. If it is off and
  enrolment is on, openNDS logs an error and does not enrol.

## 4. Keys

### 4.1 Master key

Made by the FAS itself, the first time an operator logs into the admin
page (E1): 32 random bytes from `random_bytes()`, stored as 64
lowercase hex characters.

It is stored above the web root (eg `/etc/opennds-fas/master.key` or
`<web root>/../opennds-private/master.key`), mode 0400, readable only by
the user the FAS runs as. If no folder above the web root is writable,
it goes in a folder inside the web root with a deny-all rule (an
`.htaccess` with `Require all denied` for Apache, and a note for nginx).
The admin page then fetches the file's url over the web itself on every
login and shows a red warning if that works.

The operator can download a backup of the key once, from the admin
page, right after it is made (the download is logged and then no longer
offered). It is never stored in the database, never shown on a page and
never sent anywhere else. The operator does not need to know it.

### 4.2 Router key

    router key = derive(master key, gateway hash, generation)

The generation is a whole number the FAS keeps for each router,
starting at 1 and going up by one each time the router is approved
again (E6), so a re-approved router gets a fresh key.

This uses the derivation in src/lib/faskey.c (PBKDF2 then HKDF), with
the generation added to the HKDF info:

    ikm = PBKDF2-HMAC-SHA256(master, "opennds/12 faskey pbkdf2", 50000 rounds, 32 bytes)
    prk = HKDF-Extract(salt "opennds/12 faskey salt", ikm)
    key = HKDF-Expand(prk, info "opennds/12 fas " + gatewayhash + ":" + generation, 32 bytes)
    router key = key as 64 lowercase hex characters

(The generation is added to the info as ":" and the number in decimal
with no leading zeros, eg `...a25d:1`, `...a25d:2`. The router never
works this out: it is given the key. The test vectors in
tests/vectors/faskey_vectors.h are for the info without the generation,
which shows that PHP matches the C code; the generation is only extra
text in the info.)

PHP reproduces the C derivation exactly with its own built-in
functions. Checked on the box (PHP 8.4) against all six test vectors in
tests/vectors/faskey_vectors.h (generation left out); all match. With
the generation:

```php
function opennds_router_key(string $master, string $gatewayhash, int $generation): string
{
	if (!preg_match('/^[0-9a-f]{64}$/', $gatewayhash) || $generation < 1) {
		throw new InvalidArgumentException('bad gateway hash or generation');
	}

	$ikm = hash_pbkdf2('sha256', $master, 'opennds/12 faskey pbkdf2', 50000, 32, true);
	$key = hash_hkdf('sha256', $ikm, 32, 'opennds/12 fas ' . $gatewayhash . ':' . $generation, 'opennds/12 faskey salt');

	return bin2hex($key);
}
```

(hash_pbkdf2 needs PHP 5.5 or later, hash_hkdf PHP 7.1.2 or later.)

Notes for the FAS:

- `$ikm` is the same for every router, because it depends only on the
  master key. A FAS can work it out once per request and use it for
  several routers. It is as secret as the master key itself.
- The FAS may keep `$ikm` in its protected key file next to (or instead
  of working it out from) the master key, so it does not run PBKDF2 on
  every request. The file then needs exactly the same protection as the
  master key (section 10.4).
- 50000 rounds take about 20 to 50 ms on a server. That is fine for one
  request. A FAS that checks many routers in one request should reuse
  `$ikm`.

The router stores the router key as its normal `option faskey`. Every
FAS level then works as today, with the router key as the shared key.

### 4.3 `faskey_derived` and `opennds faskey derive` are removed

With enrolment the router never derives keys itself (E10). The option
faskey_derived and the command `opennds faskey derive` are removed. If
faskey_derived is still set, openNDS logs that it is ignored.
faskey_derive() is removed from src/lib with them; the PHP above and
its test vectors are kept in this note and in the FAS reference script.

With no remote FAS (the built-in pages, or a themespec on the router),
the router keeps its own random faskey, and enrolment does not apply.

## 5. How it fits with the FAS levels

The join request, the polls and the key pickup **always use HTTPS with
the certificate checked**, whatever `fas_secure_enabled` is. The client
redirects still use the level as today.

| fas_secure_enabled | Client redirect | Enrolment |
|---|---|---|
| 0 | http, no key used | Not allowed: there is no key to enrol. Logged as an error. |
| 1, 2 | http | Allowed. `fas_enrol_url` must be set (an https url), as the FAS url is http. |
| 3, 4 | https | Allowed. `fas_enrol_url` defaults to the FAS url (same host, port and path). |

- **Certificate check.** openNDS already checks the FAS certificate for
  https (src/lib/fetch.c, with the CA files from ca-bundle). There is no
  option to switch the check off. A FAS with its own (private)
  certificate authority sets `fas_enrol_ca` to the CA file on the
  router.
- **Local FAS** (the FAS runs on the router itself, ie fasremoteip is
  the gateway address, or the local themespec): enrolment makes no
  sense, as that FAS can read faskey from the router's config. If
  `fas_enrol` is on with a local FAS, openNDS logs an error and does
  not enrol; faskey works as today.
- **The gateway hash in clear (E11).** At levels 2 and 3 the query to
  the FAS is encrypted with the key, so the FAS cannot tell which key
  to use until it knows which router it is. So at levels 1 to 4 the
  redirect always gets one more parameter in clear,
  `&gatewayhash=<hash>`, after the others (after `fas` and `iv` at
  levels 2 and 3). The gateway hash is not secret (it is already sent
  in clear with every level 3 and 4 poll). The PHP examples ignore
  parameters they do not know, so they keep working.

## 6. On the router

### 6.1 New options

| Option | Default | Meaning |
|---|---|---|
| `fas_enrol` | `0` | `1` turns enrolment on. |
| `fas_enrol_url` | (empty) | The https url of the enrolment script. Empty means the FAS url, which only works at levels 3 and 4. |
| `fas_enrol_ca` | (empty) | A CA certificate file (PEM) to trust for the enrolment url, as well as ca-bundle. |
| `fas_enrol_poll_interval` | `60` | Seconds between asks while waiting for approval. 10 to 3600. |
| `fas_enrol_check_interval` | `900` | Levels 1 and 2 only: seconds between checks, once working, that the router has not been disabled. 60 to 86400. At levels 3 and 4 the normal polls carry the notice (E8). |

No other option changes. `faskey` stays where it is. `faskey_derived`
goes (section 4.3).

### 6.2 What enrolment changes at start

Today a router with no faskey makes a random one at first start
(src/conf.c, "Generate a unique faskey if not set in config").

With `fas_enrol` set to `1`:

- No random faskey is made.
- openNDS keeps an **enrolment record** (section 6.4). It uses
  `option faskey` only if the record says that this key came from
  enrolment for the current gateway hash. Otherwise faskey is treated
  as missing, and the router starts a join request. When a key arrives
  it replaces faskey.

So "enrolment on" is what decides, not "faskey empty". A router that
already had a random key from a first start before enrolment was
turned on still enrols, and a key typed in by hand is ignored while
enrolment is on (E3). (An operator who wants a hand-made key turns
enrolment off.)

Enrolment only applies with a remote FAS: `fas_secure_enabled` 1 to 4
and a FAS that is not on the router. Otherwise `fas_enrol` is ignored
with a log line, and the router keeps its own random faskey (E10).

With `fas_enrol` set to `0` (the default): exactly as today.

### 6.3 What the router does while it waits

While the router has no enrolled key (waiting for approval, or after
being disabled):

- The firewall rules are set up as normal, so the router stays
  reachable, users_to_router works, trusted MACs and the walled garden
  work.
- Clients that are not logged in are **not let in**. Instead of being
  sent to the FAS, they get a short page in their language (E2), HTTP
  503, built from the shared page design with new strings entries:

      Portal configuration pending.
      If this persists, please inform a responsible person.
      Pairing code: 1234 5678

  The code line is shown while a join request is waiting. Before the
  FAS has answered the first request (so there is no code yet), and
  while the router waits after a rejection, the page has only the first
  two lines.
- When a router is disabled, its logged-in clients are logged out
  (E5).
- The waiting page, `opennds status`, `opennds enrol status` and the
  log say that the router is waiting, with the pairing code.

### 6.4 Files on the router

- `/etc/opennds/enrol` (mode 0600, written only when the state
  changes, so flash is not worn): the state, the gateway hash the
  request or key is for, the request id, the router's public key, the
  FAS nonce, the pairing code and the time of the last change. Written
  as `name='value'` lines, like the cid files.
- `/etc/opennds/enrol.key` (mode 0600): the router's private key for
  the current request. It is kept across reboots, because approval may
  take days. It is deleted as soon as the router key has been picked
  up, and when a new request is started.

Both are in /etc, so they survive a reboot and go into a sysupgrade
backup. The private key is useless once the request is over.

### 6.5 New commands

- `opennds enrol status`: the state (off, requesting, waiting,
  working, disabled, error), the gateway hash, the pairing code (while
  waiting), the enrolment url, the time of the last answer from the FAS
  and the last error.
- `opennds enrol request`: drop the current request (if any) and start
  a new one, with a new key pair and a new pairing code. On a working
  router it asks y/N first (as `opennds faskey rotate` does; `--yes` for
  scripts), because the router stops letting clients in until it is
  approved again.
- `opennds status` gets one more block: "FAS enrolment: <state>", the
  pairing code while waiting.

The commands talk to the daemon through the existing ndsctl socket
(new socket commands `enrol_status` and `enrol_request`).

## 7. The exchange

All requests go from the router to `fas_enrol_url` as HTTP POST, form
encoded (`application/x-www-form-urlencoded`), with the user agent
`openNDS(enrol;NDS:<version>;)`. The FAS never connects to the router,
so this works behind address translation.

Every request has these fields:

| Field | Value |
|---|---|
| `enrol` | the action: `request`, `poll`, `confirm` or `status` |
| `gatewayhash` | the gateway hash, 64 lowercase hex characters |
| `payload` | base64 of a text of `name=value` pairs, each followed by a comma and a space, as in the FAS query of levels 1 and 4. Values that can hold spaces, commas or `=` are url-encoded (rawurlencode). |
| `authmac` | only for `confirm` and `status`: HMAC-SHA256, lowercase hex, with the router key, of the action, a newline, the gateway hash, a newline and the base64 payload as sent. The same form as the v11 poll signature (faskey_sign_v11). |

The FAS must check: `enrol` is one of the four words; `gatewayhash` is
64 lowercase hex characters; `payload` is valid base64 and at most
4096 bytes once decoded; every value in it has the expected form
(below). Anything else gets HTTP 400 and the text `invalid`.

Replies are plain text, one line, words separated by single spaces,
with HTTP 200. Any other HTTP status counts as a failure (section 8).
Any action may get `busy <seconds>`: the router waits that long and
then tries the same action again (section 8).

### 7.1 Step 1: the join request (`request`)

The router makes:

- a new X25519 key pair (the "router key pair"), used only for this
  request;
- a request id: 16 random bytes as 32 lowercase hex characters.

Payload pairs:

| Name | Value |
|---|---|
| `request_id` | 32 lowercase hex |
| `pubkey` | the router's X25519 public key, 64 lowercase hex |
| `gatewayname` | the url-encoded gateway name (as in the FAS query) |
| `gatewaymac` | the gateway MAC without colons, eg `020000005001` |
| `gatewayaddress` | eg `192.168.50.1:2050` |
| `hostname` | the system hostname, url-encoded |
| `model` | the board model from /tmp/sysinfo/model, url-encoded, or empty |
| `version` | the openNDS version |
| `time` | the router's clock, seconds since 1970 (for the log only; router clocks can be wrong at boot) |

Example payload before base64:

    request_id=8f1c...e0a2, pubkey=3b6a...91fe, gatewayname=Cafe%20Test%20Node%3a020000005001%20, gatewaymac=020000005001, gatewayaddress=192.168.50.1:2050, hostname=OpenWrt, model=GL.iNet%20GL-MT3000, version=12.0.0, time=1796008045, 

The FAS checks that sha256(gatewayname as given) equals `gatewayhash`,
and that the MAC in the gateway name equals `gatewaymac`. If not:
`invalid`.

The FAS stores the request (section 9) with a new **FAS nonce**: 16
random bytes as 32 lowercase hex characters, made by the FAS after it
has the request. It replies:

- `received <fas_nonce>`: stored, waiting for the operator.
- `busy <seconds>`: too many requests (section 9.3); try again after
  that many seconds.

A disabled gateway hash may send a new request (Rob's step 9): the FAS
stores it like any other.

### 7.2 The pairing code

Both sides work it out the same way, from things fixed before the FAS
nonce is known plus the FAS nonce:

    d = SHA-256("opennds/12 pairing\n" + gatewayhash + "\n" + request_id + "\n" + pubkey + "\n" + fas_nonce)
    n = the first 4 bytes of d, as an unsigned number, most significant byte first, modulo 100000000
    code = n as eight digits with leading zeros, shown as "1234 5678"

```php
function opennds_pairing_code(string $gatewayhash, string $request_id, string $pubkey, string $fas_nonce): string
{
	$d = hash('sha256', "opennds/12 pairing\n$gatewayhash\n$request_id\n$pubkey\n$fas_nonce", true);
	$n = unpack('N', substr($d, 0, 4))[1] % 100000000;
	$s = sprintf('%08d', $n);

	return substr($s, 0, 4) . ' ' . substr($s, 4, 4);
}
```

Why the FAS nonce: someone who sends a false request for a router's
gateway hash chooses their own public key. Because the code also
depends on a number the FAS picks after the request has arrived, they
cannot try many keys in advance to get the same code as the real
router. Their chance of a matching code is one in a hundred million
per request (E4), and the admin page also warns when two requests
share a gateway hash.

The router shows the code:

- on the waiting page every client that is not logged in gets
  (section 6.3), as "Pairing code: 1234 5678", so staff on site read it
  from a phone, with no SSH;
- in `opennds status` and `opennds enrol status`;
- in the log (notice level): "FAS enrolment: waiting for approval,
  pairing code 1234 5678".

The 8 digits are always shown as two groups of 4 separated by one
space. The admin page accepts the code typed with or without the space.

The code is not a secret, so showing it to anyone on the guest network
is fine: it only confirms that the request on the admin page is the one
from this router. Someone who sends a false request cannot make their
request's code equal the real router's code, because the code depends
on the FAS nonce (above).

### 7.3 Step 2: waiting (`poll`)

Every `fas_enrol_poll_interval` seconds:

Payload: `request_id=<32 hex>, `

Replies:

- `pending`: not decided yet.
- `approved <eph_pub> <iv> <ciphertext> <tag>`: the key, wrapped
  (section 7.4).
- `rejected`: the operator turned the request down. The router logs it,
  deletes the request, and waits 1 hour before a new request (or until
  `opennds enrol request`).
- `unknown`: the FAS does not have this request (expired, or never
  received). The router starts a new request at once (new key pair,
  new code).
- `busy <seconds>`: as above.

Anyone who knows the request id can poll, but only the router that
made the request can unwrap the key, because only it has the private
key. The request id is random and only travels over HTTPS.

### 7.4 Wrapping the router key

When the operator approves, the FAS works out the router key
(section 4.2) and wraps it for the router's public key:

1. Make an X25519 key pair just for this (the "ephemeral" pair).
2. shared = X25519(ephemeral secret key, router public key)
3. wrapping key = HKDF-SHA256 (extract and expand) of shared, with
   salt `opennds/12 enrol salt`, info
   `"opennds/12 enrol wrap\n" + gatewayhash + "\n" + request_id + "\n" + eph_pub hex + "\n" + router pubkey hex`,
   32 bytes.
4. iv = 12 random bytes.
5. Encrypt the router key, as its 64 hex characters, with AES-256-GCM,
   the wrapping key and iv, extra data (AAD)
   `"opennds/12 enrol\n" + gatewayhash + "\n" + request_id`, and a
   16-byte tag.
6. Reply `approved <eph_pub> <iv> <ciphertext> <tag>`, each in
   lowercase hex (64, 24, 128 and 32 characters).

The FAS keeps this reply for the request until it is confirmed, so
later polls get the same answer. It throws away the ephemeral secret
key and the router key straight away.

```php
function opennds_wrap_key(string $router_key, string $router_pub, string $gatewayhash, string $request_id): string
{
	$eph = sodium_crypto_box_keypair();
	$eph_secret = sodium_crypto_box_secretkey($eph);
	$eph_pub = bin2hex(sodium_crypto_box_publickey($eph));

	// Throws on a bad public key (eg all zeros)
	$shared = sodium_crypto_scalarmult($eph_secret, hex2bin($router_pub));

	$info = "opennds/12 enrol wrap\n$gatewayhash\n$request_id\n$eph_pub\n$router_pub";
	$wrap = hash_hkdf('sha256', $shared, 32, $info, 'opennds/12 enrol salt');

	$iv = random_bytes(12);
	$tag = '';
	$aad = "opennds/12 enrol\n$gatewayhash\n$request_id";
	$ct = openssl_encrypt($router_key, 'aes-256-gcm', $wrap, OPENSSL_RAW_DATA, $iv, $tag, $aad, 16);

	sodium_memzero($eph_secret);
	sodium_memzero($shared);
	sodium_memzero($wrap);

	return 'approved ' . $eph_pub . ' ' . bin2hex($iv) . ' ' . bin2hex($ct) . ' ' . bin2hex($tag);
}
```

Checked on the box: this wraps and unwraps correctly, and a changed
tag is refused. X25519 is the same in PHP's sodium and PHP 8.4's
openssl functions (both checked, and both give the RFC 7748 test
value). Sodium is part of standard PHP since 7.2 (most hosts have it
enabled); a FAS without it can use `openssl_pkey_new` with
`OPENSSL_KEYTYPE_X25519` and `openssl_pkey_derive` on PHP 8.4.

On the router, the unwrap needs three small new functions in
src/lib/crypto (X25519 key pair, X25519 shared secret, AES-256-GCM
decrypt), one file per backend as now:

- mbedtls: mbedtls_ecdh_gen_public and mbedtls_ecdh_compute_shared on
  MBEDTLS_ECP_DP_CURVE25519, and mbedtls_gcm_auth_decrypt. All are in
  the OpenWrt 25.12 libmbedcrypto (checked in the SDK).
- openssl: EVP_PKEY_X25519 and EVP_aes_256_gcm.

No new packages. The C side gets tests against the RFC 7748 vectors
and against values made by the PHP above. (mbedtls stores Curve25519
values in the RFC 7748 byte order in 3.x; the tests will prove it.)

The router then checks that the unwrapped key is 64 lowercase hex
characters, saves it as `option faskey` (cfg_commit_option: only that
option is written), updates the enrolment record to "working" with the
gateway hash, deletes enrol.key, and starts the FAS parts that need the
key (the level 3/4 thread, the redirects). No restart is needed.

### 7.5 Step 3: confirming (`confirm`)

Straight after saving the key, the router proves it has it:

Payload: `request_id=<32 hex>, time=<unix>, `
`authmac`: signed with the new router key.

The FAS works out the router key again, checks the authmac, marks the
router "working", deletes the wrapped key it kept, and replies `ack`.
A bad authmac gets `invalid` (unsigned). `busy <seconds>`: wait and
try again. The router repeats `confirm` at each poll
interval until it gets `ack` (up to one day), but starts working at
once: the FAS lets an approved router in from the moment it approves
it (section 9.2).

### 7.6 Step 4: checking while working (`status`)

Once at each start, then:

- at levels 1 and 2: every `fas_enrol_check_interval` seconds (default
  900, 15 minutes);
- at levels 3 and 4: only when a normal poll reply says `disabled`
  (below, E8). There is no regular status check at these levels.

Payload: `nonce=<32 hex, new random each time>, time=<unix>, version=<version>, `
`authmac`: signed with the router key.

The FAS checks the authmac and replies with a word and a signature:

    <word> <sig>
    sig = HMAC-SHA256(router key, word + "\n" + gatewayhash + "\n" + nonce), lowercase hex

Words:

- `ok`: carry on.
- `disabled`: the operator has disabled this router.
- `unknown`: the FAS has no record of this router as working, for
  example because the operator deleted ("forgot") it. The FAS keeps the
  generation of a deleted router (section 9.2), so it can still sign
  this.

Other replies: `busy <seconds>` (wait and ask again); `invalid`
(unsigned) when the FAS never had this gateway hash or the authmac is
wrong.

Because the reply is signed with the router key and includes the
router's fresh nonce, nobody else can make a router drop its key, and
an old reply cannot be replayed.

On a signed `disabled` or `unknown`: the router logs it, deletes
`option faskey`, stops letting new clients in through the FAS, sets
the record to "disabled", and starts a new join request (Rob's step 9).

If the authmac sent by the router is wrong (eg the master key was
changed on the FAS), the FAS cannot sign a reply the router can check.
It replies `invalid` (unsigned). The router logs an error (then once
per hour) and carries on. If its signed requests (status, confirm, or
level 3/4 polls) have been refused like this for 1 hour without a
single good answer, it drops its key and sends a new join request by
itself, then retries with the backoff of section 8 (E7).

At start, the router also compares the gateway hash in the record
with the current one. If they differ (name or MAC changed), the key is
for another identity: the router logs it, deletes faskey and sends a
new join request.

At levels 3 and 4 (E8), the FAS answers a signed `view` poll from a
disabled router with:

    disabled <sig>
    sig = HMAC-SHA256(router key, "disabled\n" + gatewayhash), lowercase hex

with HTTP 200, instead of the client list. It does this only when the
poll's authmac is right for the router's last key. The FAS answers
every other poll action from it with the same reply. A deleted
("forgotten") router gets the same signed `disabled`, and then a signed
`unknown` to its `status` request.

A poll for a gateway hash the FAS never knew, or with a wrong authmac,
gets HTTP 403 and the text `invalid` (unsigned).

A router that gets a `disabled` reply with a correct sig does one
`status` request at once (it has a fresh nonce, so an old `disabled`
reply cannot be replayed to make the router drop its key). If that
confirms `disabled` or `unknown`, the router acts as above. A
`disabled` reply with a wrong sig is logged and ignored.

The router never drops its key because of an unsigned reply or an HTTP
status that is not 2xx (such as 403 `invalid`). Those count only
towards the 1 hour of refusals above (E7).

## 8. Retries and backoff

- A failed request (no connection, timeout, certificate not trusted,
  HTTP status not 2xx, a reply that is not one of the expected forms)
  is retried after 10 s, then 20 s, 40 s and so on, up to 10 minutes,
  with up to 20 % random extra so that many routers that start
  together (after a power cut) do not all ask at once.
- `busy <seconds>`: wait that long (at most 1 hour), then send the same
  action again. This is not a failure and does not count towards the
  backoff or the 1 hour of refusals.
- The first failure is logged as an error, then once an hour while it
  lasts, then "the FAS answered again" when it recovers. This is how
  the FAS thread logs today.
- A working router never drops its key because of failed `status`
  checks, unsigned replies or non-2xx HTTP statuses (including 403
  `invalid`). Only a signed `disabled` or `unknown` from `status`
  makes it drop the key, apart from the 1 hour of refusals (E7).
- Timeouts: 10 s per request.

## 9. On the FAS: storage

Webby chooses the storage (eg SQLite through PDO, which PHP has as
standard). This is what has to be kept.

### 9.1 Requests

| Field | Notes |
|---|---|
| request_id | from the router, unique |
| gatewayhash | |
| pubkey | the router's public key |
| fas_nonce | made by the FAS |
| pairing_code | worked out from the above (section 7.2) |
| gatewayname, gatewaymac, gatewayaddress, hostname, model, version, router_time | from the payload, stored as received |
| source_ip | the address the request came from, as the web server sees it |
| received_at, last_poll_at | FAS clock |
| state | `pending`, `approved`, `rejected`, `confirmed`, `expired` |
| decided_by, decided_at | admin user and time |
| wrapped_reply | the `approved ...` line, only between approval and confirm |

A pending request expires after 7 days without a poll, and an approved
one after 1 day without a confirm. Expired and decided requests are
kept for 90 days for the audit, then deleted.

### 9.2 Routers

One entry per gateway hash.

| Field | Notes |
|---|---|
| gatewayhash | unique |
| state | `approved` (key issued, not yet confirmed), `working`, `disabled`, `deleted` (forgotten by the operator; only the gateway hash and generation are kept) |
| generation | starts at 1; the FAS adds 1 each time it approves a new request for this gateway hash after the first (E6) |
| gatewayname, gatewaymac, hostname, model, version | from the last approved request; version also from `status` |
| approved_at, approved_by, confirmed_at | |
| last_seen_at, last_seen_ip | any signed request from this router |
| disabled_at, disabled_by, disabled_reason | |

No router keys are stored. The FAS works a key out from the master key
when it needs it.

How the FAS uses the state:

- Client logins (all levels): allowed only for `approved` and
  `working`. Otherwise the client gets an error page.
- Level 3/4 polls: answered as today for `approved` and `working`. For
  `disabled` and `deleted`, if the authmac is right for the router's
  last key: HTTP 200 `disabled <sig>` (section 7.6). A gateway hash the
  FAS never knew, or a wrong authmac: HTTP 403 `invalid` (unsigned).
- `status` replies (signed): `ok` for `approved` and `working`,
  `disabled` for `disabled`, `unknown` for `deleted`. A gateway hash
  the FAS never knew, or a wrong authmac: `invalid` (unsigned), as it
  has nothing to sign with.
- Deleting ("forgetting") a router keeps its gateway hash and
  generation as `deleted`, so it can still be told so with a signature,
  and a later approval never hands out an old key again.
- Approving a new request for a gateway hash that is already known
  (eg `disabled`) adds 1 to its generation and puts it back to
  `approved`, so the router gets a fresh key (E6). Its old key no
  longer works.
- Disabling a router logs its clients out (E5): the FAS stops
  answering for it at once, and the router logs out its clients when it
  learns of the disable.

### 9.3 Limits

The enrolment script has no login, so it must protect itself:

- At most 5 requests a minute from one source address, and at most 3
  pending requests for one gateway hash; beyond that `busy 600`.
- At most 1000 pending requests in total; beyond that `busy 3600`.
- `poll` and `status` at most once every 5 seconds per request id or
  gateway hash; faster gets `busy 10`.
- Field length limits as in section 7.

## 10. The admin page

Requirements for Webby. HTTPS only.

### 10.1 Login and sessions

- Username and password. Passwords stored with PHP `password_hash()`
  (argon2id where available, otherwise bcrypt), checked with
  `password_verify()`. No password in any file in the web root.
- Admin users are made from the command line on the FAS server (a small
  PHP script run by hand), not from the web page, so a fresh install
  has no default login.
- Failed logins: a growing delay per user and per address (eg 1 s,
  2 s, 4 s, up to 15 minutes), and a log entry each time.
- Session cookie: `Secure`, `HttpOnly`, `SameSite=Strict`, a new
  session id at login (`session_regenerate_id(true)`), logged out after
  15 minutes without use and after 8 hours in any case. A log out
  button that ends the session on the server.
- Second step (E9): after the password, the page emails a one-time
  code (8 digits, valid 10 minutes, one use, at most 5 tries) to the
  admin user's email address, and the operator types it in. Webby's
  docs explain setting up SPF, DKIM and DMARC for the FAS's mail so the
  codes are delivered. An authenticator app (TOTP) is future work.

### 10.2 Every page

- Every change (approve, reject, disable, re-enable, delete) is a POST
  with a CSRF token tied to the session, checked with `hash_equals()`.
  GET never changes anything.
- Everything that came from a router (gateway name, hostname, model,
  version, addresses) is shown escaped with
  `htmlspecialchars(..., ENT_QUOTES)`. It is untrusted input.
- Headers: `Content-Security-Policy: default-src 'self'`,
  `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer`,
  `Cache-Control: no-store`.
- No JavaScript is needed; if any is used, no inline script.

### 10.3 What the operator sees and does

- **Requests waiting**: for each request the gateway name (decoded for
  reading), MAC, gateway hash (first 12 characters, full on hover),
  hostname, model, version, source address, when received and when last
  polled. The pairing code is not shown: the operator gets it from the
  router (its waiting page, read on site from a phone, or `opennds
  status`) and types it in, which is what proves the request is from
  that router.
- **Warnings** next to a request: another pending request with the same
  gateway hash; the gateway hash is already `working` (someone may be
  pretending to be a working router); the MAC in the name differs from
  gatewaymac (should not happen, as the script refuses it).
- **Approve**: the operator types the 8-digit pairing code read from the
  router: on site from the waiting page on a phone, or from `opennds
  status` or the log. The page accepts it with or without the space
  between the two groups of 4, compares it with the stored code and
  approves only if it matches. A wrong code is
  logged and counted; after 3 wrong codes the request is rejected.
  Approving makes the wrapped reply (section 7.4).
- **Reject**: with an optional reason.
- **Routers**: the list with state, name, last seen, version. Actions:
  disable (with a reason), re-enable (only to `approved` from
  `disabled` if no new request has been made; otherwise approve the new
  request), delete (forget a disabled router).
- **Master key** (E1): made by the page at the first login (section
  4.1), with a one-off backup download and the web-reachability
  self-test. The page never shows it. It shows only whether it was
  loaded and a fingerprint, so the operator can check that two FAS
  servers use the same key:

      fingerprint = first 16 hex characters of SHA-256("opennds/12 master fingerprint\n" + master key)

  If the master key file cannot be read, the page and the enrolment
  script refuse to approve anything and say why.
- **Audit log**: append only, shown on a page and kept in a file or
  table. Every login (good and bad), log out, approve, reject, wrong
  pairing code, disable, re-enable, delete, and every refused request
  that hit a limit. Each entry: time, admin user (if any), source
  address, gateway hash, request id, what happened.

### 10.4 Files on the FAS

- Master key file: outside the web root, mode 0400, owner the FAS user.
  It may also hold the PBKDF2 ikm (section 4.2).
- Database: outside the web root.
- A second FAS server (for load or as a standby) must share the same
  database as well as the same master key, because the generation of
  each router, the pending requests and the router states are kept
  there. Two FAS servers with the same master key but separate
  databases would hand out different keys and disagree on which routers
  are disabled.
- The enrolment script and the admin page read the master key at each
  request and wipe it from memory afterwards (`sodium_memzero`) where
  possible.

## 11. Threats, and what stops them

- **Someone on the network reads the traffic.** HTTPS with the
  certificate checked. Even without it, the key travels wrapped for the
  router's private key, which never leaves the router.
- **A false FAS** (DNS or address trickery). The certificate check
  stops it. If it got past that, it could hand out a key of its own, but
  only the real FAS can sign `status` replies with the real key, and
  the real FAS would never see that router's logins.
- **A false router asks to join** (for a real router's gateway hash, or
  a made-up one). The operator approves only with the pairing code read
  from the real router (its waiting page or `opennds status`). The code cannot be guessed in advance (section
  7.2). The page warns about duplicates.
- **Someone floods the enrolment script.** The limits in section 9.3.
- **The FAS database leaks.** It holds no keys: router keys are not
  stored, and wrapped replies can only be opened with the routers'
  private keys. It does hold router names and addresses.
- **The master key leaks.** Every router key can be worked out. The
  operator must make a new master key; every router then re-enrols by
  itself after 1 hour (E7) and the operator approves each again.
- **A router is stolen.** Its faskey can be read from it. The operator
  disables it: the FAS then refuses its logins and polls, whatever it
  does. If the same gateway hash is approved again later, it gets a new
  key (the generation goes up), so the stolen key stays useless.
- **A router's clock is wrong.** Nothing depends on the router's time;
  it is only logged.
- **Someone replays an old reply to a router.** `status` replies include
  the router's fresh nonce; `approved` replies are bound to the request
  id and the router's key pair, which are used once.

## 12. Without enrolment

`fas_enrol` is `0` by default. Then nothing changes from today:

- A single router (or a few) can keep a faskey made at first start, or
  one typed in by hand, and the operator puts the same key in the FAS.
- The PHP examples keep working unchanged.
- The `gatewayhash` parameter added to the redirect (section 5) is
  always there at levels 1 to 4, and the PHP examples ignore it.

## 13. Work on the router (for later, after Rob's review)

Readable C, no ucode, no new packages:

- src/lib/crypto: X25519 and AES-256-GCM decrypt, both backends, with
  tests (RFC 7748 vectors, values made by PHP).
- src/lib/enrol.c: the record and key files, the payloads, the pairing
  code, parsing the replies, unwrapping. Host tests.
- src/enrol.c: the enrolment thread (like src/fas.c), the state, the
  backoff, starting the FAS parts when the key arrives.
- conf.c and main.c: the options; no random faskey with enrolment;
  remove faskey_derived; the waiting page; the extra `gatewayhash`
  parameter.
- commandline.c, ndsctl socket: `opennds enrol status|request`, and the
  block in `opennds status`.
- Docs: a new page for enrolment in plain words; fas_api.rst gets the
  exchange above; config docs for the new options.
- A reference enrolment script in PHP (enrol.php) next to the existing
  examples, matching this note, so Webby's admin page has something
  working to build on and so it can be tested on the box with php -S.

## 14. Questions for Rob

All twelve were answered on Nov 30 2026; the answers are in section 0
and the sections above follow them. Still open:

1. The second admin login step needs the FAS to send email. A FAS host
   without working mail cannot log in at all. Should there be a way to
   switch the email step off (eg a setting in the FAS config file, with
   a warning on every page)?
