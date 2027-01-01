# Using the enrolled keys in your FAS pages

With enrolment there is no single `$key` in the FAS script: each router
has its own key, worked out from the master key, its gateway hash and its
generation. openNDS v12 sends the gateway hash in clear with every
redirect (`&gatewayhash=<hash>`, design note section 5, E11) and with
every level 3/4 poll, so the FAS knows which key to use.

`private/lib/fas_bridge.php` gives your FAS pages three functions. Include
it near the top of the FAS script (eg `fas-aes-https.php` or
`fas-hid-https.php` from the openNDS examples):

```php
define('OPENNDS_FAS_PRIVATE', '/home/you/opennds-fas-private');
require OPENNDS_FAS_PRIVATE . '/lib/fas_bridge.php';
opennds_enrol_dispatch();   // E12, see below
```

## Enrolment at the FAS url (E12)

A router with `fas_enrol='1'` and no `fas_enrol_url` sends its
enrolment requests (POST with an `enrol` field) to the FAS url itself.
`opennds_enrol_dispatch()` answers those exactly as `enrol.php` does
(same checks, limits and replies) and exits; any other request returns
at once and your page carries on. Call it before the page prints
anything. If every router has `fas_enrol_url` pointing at `enrol.php`,
the call is not needed, but it does no harm.

## Client logins (levels 1 to 4)

At `fas_secure_enabled` 1 to 4, openNDS 12 ends the client redirect with
the gateway hash in clear (openNDS commit 40041e8, `fas_api.rst`, E11):

    level 1 and 4:  ?fas=<base64>&gatewayhash=<64 hex>
    level 2 and 3:  ?fas=<base64>&iv=<16 hex>&gatewayhash=<64 hex>

Level 0 sends no gateway hash, so it cannot be used with enrolment.

```php
$key = opennds_enrolled_redirect_key($_GET, $state);
if ($key === null) {
	// $state: 'missing' (no gatewayhash in the query), 'unknown', 'disabled',
	// 'deleted', 'invalid', 'no-master-key' or 'error'
	http_response_code(403);
	exit('This Wi-Fi is not set up for sign-in yet. Please tell the staff.');
}
// Use $key where the example script used $GLOBALS["key"]: level 2/3
// openssl_decrypt(base64_decode($_GET['fas']), 'aes-256-cbc', $key, 0, $_GET['iv']),
// level 1/4 base64_decode($_GET['fas']); rhid = sha256(hid . $key).
// Then, with the gatewayname from the decoded fas= pairs:
if (!opennds_gatewayhash_matches($gatewayname, $_GET['gatewayhash'])) {
	http_response_code(403);
	exit('This Wi-Fi is not set up for sign-in yet. Please tell the staff.');
}
```

The gateway hash in the query is not signed: it only says which key to
try. Checking that the gatewayname inside `fas=` hashes to it stops a
client of one router being shown as another's. `tests/fas-login-stub.php`
does all of this and the smoke test drives it at levels 3 and 4.

## Level 3 and 4 polls (`auth_get`)

In `auth_get()` of `fas-aes-https.php` (POST) or `fas-hid-https.php`
(GET at level 4), before the authmac check:

```php
$req = ($_SERVER['REQUEST_METHOD'] === 'POST') ? $_POST : $_GET;
$GLOBALS['key'] = opennds_enrolled_poll_key($req);
// ... the existing check then runs unchanged:
// $expect = hash_hmac("sha256", $auth_get . "\n" . $gatewayhash . "\n" . $payload, $GLOBALS["key"]);
```

`opennds_enrolled_poll_key()`:

| Router state | Reply |
|---|---|
| approved, working | returns the key; your script carries on |
| disabled (or deleted), poll authmac right for its last key | HTTP 200 `disabled <sig>`, `sig = HMAC-SHA256(key, "disabled\n" + gatewayhash)`; exits |
| unknown gateway hash, or a wrong authmac | HTTP 403 `invalid`; exits |
| master key missing, storage error | HTTP 503 `invalid`; exits |

On a correctly signed `disabled` the router does one signed `status`
request to `enrol.php` (with a fresh nonce), and on a signed `disabled`
or `unknown` there it logs its clients out, drops its key and asks to
join again (design note 7.6, E5, E8).

## Cost

Each call reads the key file and works the router key out with one
HKDF-SHA256 from the stored ikm (the PBKDF2 output of the master key,
kept in the same file): microseconds, not the 20 to 50 ms of a full
`faskey_derive`. The key is byte for byte the same. A key file from
before the ikm was stored is upgraded on first use (README, "The key
file"). Nothing is cached in APCu or the database.

## HTTP replies, in short

The router side relies on these (confirmed with the openNDS side):

- HTTP 200 and the key: approved, carry on.
- HTTP 200 `disabled <sig>`: the router is disabled or deleted, and the
  poll authmac was right for its last key.
- HTTP 403 `invalid`: unknown gateway hash, or a wrong authmac.
- HTTP 503 `invalid`: the master key is missing, or storage failed.

## More than one FAS server

A second FAS must share the database (`data_dir`: the SQLite file or
the flat files) as well as the master key. Router generations live
there; separate copies would give routers keys for the wrong generation.
