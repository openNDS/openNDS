# openNDS v12: FAS router enrolment (design)

Status: design for Rob to review, Nov 30 2026. No code yet.

This note describes how a router running openNDS gets its FAS key from
the FAS, with an operator approving each router. The FAS side is written
out exactly, so that Webby can build the FAS enrolment script and the
admin page from it.

## 1. What this is for

Today every router has its own `option faskey`, and the operator copies
each key into the FAS by hand. With many routers this is slow and easy
to get wrong, and the FAS ends up holding a list of every router's key.

With enrolment:

- The operator makes **one master key** and gives it to the FAS only.
- Each router's key is worked out from the master key and the router's
  gateway hash. The FAS can work it out again at any time, so it does
  not need to store any router keys.
- A new router asks the FAS to join. The operator checks the request on
  the admin page and approves it. The router then picks up its key from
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
- **Pairing code**: six digits that the router shows and the admin page
  shows for the same request. The operator approves only if they match.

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

Made by the operator. The docs will recommend:

    openssl rand -hex 32

64 hex characters. Any string of letters and digits, 16 to 128
characters, is accepted, but the docs only show the recommended form.

It is held only by the FAS, ideally in a file outside the web root,
readable only by the user the FAS runs as (eg
`/etc/opennds-fas/master.key`, mode 0400). It is never stored in the
FAS database, never shown on the admin page, and never sent anywhere.
(Rob: "we can come back to this". See the questions.)

### 4.2 Router key

    router key = derive(master key, gateway hash)

This uses the existing derivation in src/lib/faskey.c (faskey_derive),
unchanged:

    ikm = PBKDF2-HMAC-SHA256(master, "opennds/12 faskey pbkdf2", 50000 rounds, 32 bytes)
    prk = HKDF-Extract(salt "opennds/12 faskey salt", ikm)
    key = HKDF-Expand(prk, info "opennds/12 fas " + gatewayhash, 32 bytes)
    router key = key as 64 lowercase hex characters

PHP reproduces it exactly with its own built-in functions. Checked on
the box (PHP 8.4) against all six test vectors in
tests/vectors/faskey_vectors.h; all match:

```php
function opennds_router_key(string $master, string $gatewayhash): string
{
	if (!preg_match('/^[0-9a-f]{64}$/', $gatewayhash)) {
		throw new InvalidArgumentException('bad gateway hash');
	}

	$ikm = hash_pbkdf2('sha256', $master, 'opennds/12 faskey pbkdf2', 50000, 32, true);
	$key = hash_hkdf('sha256', $ikm, 32, 'opennds/12 fas ' . $gatewayhash, 'opennds/12 faskey salt');

	return bin2hex($key);
}
```

(hash_pbkdf2 needs PHP 5.5 or later, hash_hkdf PHP 7.1.2 or later.)

Notes for the FAS:

- `$ikm` is the same for every router, because it depends only on the
  master key. A FAS can work it out once per request and use it for
  several routers. It is as secret as the master key itself.
- 50000 rounds take about 20 to 50 ms on a server. That is fine for one
  request. A FAS that checks many routers in one request should reuse
  `$ikm`.

The router stores the router key as its normal `option faskey`. Every
FAS level then works as today, with the router key as the shared key.

### 4.3 Remove `faskey_derived`

With enrolment, the router never derives keys itself: the FAS works
the key out and sends it. The router-side option `faskey_derived`
(added in phase 8, off by default, never released) is no longer needed.
Proposal: remove it, and the code in main.c that uses it. If it is set,
openNDS logs that it is ignored. faskey_derive() stays in src/lib for
the test vectors (and see question 10 about `opennds faskey derive`).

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
- **Levels 2 and 3 need one addition.** At these levels the query to
  the FAS is encrypted with the key, so the FAS cannot tell which key
  to use until it knows which router it is. With `fas_enrol` on, the
  redirect gets one more parameter in clear: `&gatewayhash=<hash>`,
  after `fas` and `iv`. The gateway hash is not secret (it is already
  sent in clear with every level 3 and 4 poll). The PHP examples ignore
  parameters they do not know, so they keep working. At levels 1 and 4
  the FAS can work the hash out from the gatewayname in the query, but
  the parameter is added there too, so a FAS has one way to find it.

## 6. On the router

### 6.1 New options

| Option | Default | Meaning |
|---|---|---|
| `fas_enrol` | `0` | `1` turns enrolment on. |
| `fas_enrol_url` | (empty) | The https url of the enrolment script. Empty means the FAS url, which only works at levels 3 and 4. |
| `fas_enrol_ca` | (empty) | A CA certificate file (PEM) to trust for the enrolment url, as well as ca-bundle. |
| `fas_enrol_poll_interval` | `60` | Seconds between asks while waiting for approval. 10 to 3600. |
| `fas_enrol_check_interval` | `300` | Seconds between checks, once working, that the router has not been disabled. 60 to 86400. |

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
turned on still enrols, and a key typed in by hand is not used while
enrolment is on. (An operator who wants a hand-made key turns
enrolment off.)

With `fas_enrol` set to `0` (the default): exactly as today.

### 6.3 What the router does while it waits

While the router has no enrolled key (waiting for approval, or after
being disabled):

- The firewall rules are set up as normal, so the router stays
  reachable, users_to_router works, trusted MACs and the walled garden
  work.
- Clients that are not logged in are **not let in**. Instead of being
  sent to the FAS, they get a short page in their language: "This
  hotspot is being set up. Please try again later." (a new strings
  entry for the shared page design, HTTP 503).
- Clients already logged in before a disable stay logged in until
  their session ends (see question 5).
- `opennds status` and the log say that the router is waiting, with
  the pairing code.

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
    n = the first 4 bytes of d, as an unsigned number, most significant byte first, modulo 1000000
    code = n as six digits with leading zeros, shown as "123 456"

```php
function opennds_pairing_code(string $gatewayhash, string $request_id, string $pubkey, string $fas_nonce): string
{
	$d = hash('sha256', "opennds/12 pairing\n$gatewayhash\n$request_id\n$pubkey\n$fas_nonce", true);
	$n = unpack('N', substr($d, 0, 4))[1] % 1000000;
	$s = sprintf('%06d', $n);

	return substr($s, 0, 3) . ' ' . substr($s, 3, 3);
}
```

Why the FAS nonce: someone who sends a false request for a router's
gateway hash chooses their own public key. Because the code also
depends on a number the FAS picks after the request has arrived, they
cannot try many keys in advance to get the same code as the real
router. Their chance of a matching code is one in a million per
request, and the admin page also warns when two requests share a
gateway hash.

The router shows the code in `opennds status`, `opennds enrol status`
and the log (notice level): "FAS enrolment: waiting for approval,
pairing code 123 456". The code is not a secret; it only confirms that
the request on the admin page is the one from this router.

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
A bad authmac gets `invalid`. The router repeats `confirm` at each poll
interval until it gets `ack` (up to one day), but starts working at
once: the FAS lets an approved router in from the moment it approves
it (section 9.2).

### 7.6 Step 4: checking while working (`status`)

Every `fas_enrol_check_interval` seconds, and once at each start:

Payload: `nonce=<32 hex, new random each time>, time=<unix>, version=<version>, `
`authmac`: signed with the router key.

The FAS checks the authmac and replies with a word and a signature:

    <word> <sig>
    sig = HMAC-SHA256(router key, word + "\n" + gatewayhash + "\n" + nonce), lowercase hex

Words:

- `ok`: carry on.
- `disabled`: the operator has disabled this router.
- `unknown`: the FAS has no record of this router as working.

Because the reply is signed with the router key and includes the
router's fresh nonce, nobody else can make a router drop its key, and
an old reply cannot be replayed.

On a signed `disabled` or `unknown`: the router logs it, deletes
`option faskey`, stops letting new clients in through the FAS, sets
the record to "disabled", and starts a new join request (Rob's step 9).

If the authmac sent by the router is wrong (eg the master key was
changed on the FAS), the FAS cannot sign a reply the router can check.
It replies `invalid` (unsigned). The router logs an error each time
(once per hour after the first) and carries on; see question 7.

At start, the router also compares the gateway hash in the record
with the current one. If they differ (name or MAC changed), the key is
for another identity: the router logs it, deletes faskey and sends a
new join request.

At levels 3 and 4, a FAS should also refuse the normal polls of a
disabled router (HTTP 403). openNDS logs this as a FAS failure and
learns the reason at its next `status` check.

## 8. Retries and backoff

- A failed request (no connection, timeout, certificate not trusted,
  HTTP status not 2xx, a reply that is not one of the expected forms)
  is retried after 10 s, then 20 s, 40 s and so on, up to 10 minutes,
  with up to 20 % random extra so that many routers that start
  together (after a power cut) do not all ask at once.
- `busy <seconds>`: wait that long (at most 1 hour), then go on.
- The first failure is logged as an error, then once an hour while it
  lasts, then "the FAS answered again" when it recovers. This is how
  the FAS thread logs today.
- A working router never drops its key because of failed `status`
  checks. Only a signed `disabled` or `unknown` makes it drop the key.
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
| state | `approved` (key issued, not yet confirmed), `working`, `disabled` |
| gatewayname, gatewaymac, hostname, model, version | from the last approved request; version also from `status` |
| approved_at, approved_by, confirmed_at | |
| last_seen_at, last_seen_ip | any signed request from this router |
| disabled_at, disabled_by, disabled_reason | |

No router keys are stored. The FAS works a key out from the master key
when it needs it.

How the FAS uses the state:

- Client logins (all levels) and level 3/4 polls: allowed only for
  `approved` and `working`. For `disabled` and unknown gateway hashes:
  refused (the client gets an error page; polls get HTTP 403).
- `status` replies: `ok` for `approved` and `working`, `disabled` for
  `disabled`, `unknown` otherwise.
- Approving a new request for a gateway hash that is `disabled` puts it
  back to `approved`. (The router gets the same key again, because the
  key depends only on the master key and the gateway hash; see
  question 6.)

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
- Optional: a second step with a time-based one-time code (TOTP).
  See question 9.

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
  hostname, model, version, source address, when received, when last
  polled, and the pairing code.
- **Warnings** next to a request: another pending request with the same
  gateway hash; the gateway hash is already `working` (someone may be
  pretending to be a working router); the MAC in the name differs from
  gatewaymac (should not happen, as the script refuses it).
- **Approve**: the operator types the pairing code they read on the
  router (from `opennds status` or the log). The page compares it with
  the stored code and approves only if it matches. A wrong code is
  logged and counted; after 3 wrong codes the request is rejected.
  Approving makes the wrapped reply (section 7.4).
- **Reject**: with an optional reason.
- **Routers**: the list with state, name, last seen, version. Actions:
  disable (with a reason), re-enable (only to `approved` from
  `disabled` if no new request has been made; otherwise approve the new
  request), delete (forget a disabled router).
- **Master key**: the page never shows it. It shows only whether it
  was loaded and a fingerprint, so the operator can check that two FAS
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
- Database: outside the web root.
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
  on the real router. The code cannot be guessed in advance (section
  7.2). The page warns about duplicates.
- **Someone floods the enrolment script.** The limits in section 9.3.
- **The FAS database leaks.** It holds no keys: router keys are not
  stored, and wrapped replies can only be opened with the routers'
  private keys. It does hold router names and addresses.
- **The master key leaks.** Every router key can be worked out. The
  operator must make a new master key and re-enrol every router
  (question 7).
- **A router is stolen.** Its faskey can be read from it. The operator
  disables it: the FAS then refuses its logins and polls, whatever it
  does. The key of a disabled router stays valid in the sense that the
  same key would come back if the same gateway hash is approved again
  (question 6).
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
- The `gatewayhash` parameter added at levels 2 and 3 (section 5) is
  only added when `fas_enrol` is on.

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

1. **Master key file.** Is "a file outside the web root, readable only
   by the FAS user" enough for v12, or do you want something else (eg
   an environment variable set by the web server, or typed in once when
   the FAS starts)? You said we can come back to this.
2. **Waiting routers.** While a router waits for approval, should new
   clients get the "being set up, try later" page (proposed), or should
   it fall back to something else (eg click-to-continue)?
3. **Enrolment record decides.** With `fas_enrol` on, a key typed in
   by hand or made at first start is not used; the router always
   enrols. OK?
4. **Pairing code length.** Six digits (one in a million per false
   request, with a duplicate warning on the page), or eight?
5. **Disabled router and its logged-in clients.** When a router is
   disabled, clients already logged in stay until their session ends
   (proposed), or should the router log them all out?
6. **Same key after re-approval.** Because the key depends only on the
   master key and the gateway hash, a disabled router that is approved
   again gets the same key. Fine for v12, or do you want a "key number"
   per router (stored on the FAS, mixed into the derivation) so a
   re-approval gives a fresh key?
7. **Changing the master key.** Every router then has a key the FAS no
   longer accepts, and the FAS cannot sign a reply they can check. Is
   "run `opennds enrol request --yes` on each router" acceptable, or
   should a router that gets `invalid` for, say, a day start a new
   request by itself?
8. **Status check interval.** 5 minutes by default: a disabled router
   stops at the latest 5 minutes later (the FAS refuses its logins at
   once anyway). OK?
9. **Second login step.** Should the admin page have a one-time code
   (TOTP) as well as a password in v12, or later?
10. **`opennds faskey derive`.** Without faskey_derived it only derives
    from the router's own faskey, which is not the master key. Remove
    the command, or keep it for testing?
11. **The extra `gatewayhash` parameter** at levels 2 and 3 (needed so
    the FAS knows which key to use). Add it only with enrolment on
    (proposed), or always in v12?
12. **Enrolment URL.** At levels 3 and 4 it defaults to the FAS url
    (one script answers both the polls and the enrolment, told apart by
    the `enrol` field). Or should it always be a separate setting?
