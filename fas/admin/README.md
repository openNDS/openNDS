# openNDS v12 FAS: router enrolment and admin page

One remote FAS (Forward Authentication Service) can serve many openNDS
v12 routers, each with its own key, without anyone copying keys by hand.

- A router with `option fas_enrol '1'` and no key sends a **join request**
  to `enrol.php`.
- The operator logs into `admin.php` (password, then a code sent by email),
  gets the **8-digit pairing code** from the router and types it in to
  **approve**. The router's waiting page shows the code to any phone on
  its Wi-Fi, so someone on site (eg the coffee shop staff) can connect a
  phone and read it out; technical users can use `opennds status table full` (or the JSON from `opennds status`). This
  is the only way to approve a router.
- The FAS works out the router key from its **master key** and the router's
  gateway hash and generation, wraps it for the router (X25519 +
  AES-256-GCM) and hands it over at the router's next poll. No router key
  is ever stored.
- The operator can **disable** a router. The FAS refuses its logins and
  polls at once and tells the router (signed), which logs its clients out
  and has to ask to join again. Approving it again gives a fresh key.

Built against the design note `notes/v12-fas-enrolment-design.md` in the
openNDS repo, branch `12.0.0beta`, commit **562b154** (the waiting page
shows the pairing code, E1 to E12), and `docs/source/fas_api.rst` at
**40041e8** (`&gatewayhash=` in the client redirect); copies in
[spec/](spec/). Tested end to end against the router library
`src/lib/enrol.c` at openNDS **229f83c** (see Tests). See [docs/design-decisions.md](docs/design-decisions.md)
for the choices made where the note is silent, and the open questions.

## What is in here

```
public/                  goes in the web root (eg public_html/fas/)
  admin.php              the admin page
  enrol.php              the script routers talk to (no login)
  config.php             one line: where the private folder is
  index.php, .htaccess   redirect to admin.php; HTTPS and deny rules
  assets/                admin.css (the v12 design kit's splash.css + admin rules), logo, favicon
private/                 goes ABOVE the web root (eg ~/opennds-fas-private/,
                         or ~/onboard-wifi-net/opennds-fas-private/ for one
                         domain, so that FASes for different domains on one
                         hosting account do not share it)
  config.sample.php      copy to config.php and edit
  credentials.sample.php copy to credentials.php: the admin users (see "First admin")
  lib/                   the code (fas_bridge.php is for your FAS pages)
  bin/                   OPTIONAL extras for hosts with a shell; nothing needs them:
    selfcheck.php        check the host (the Self-check page does the same)
    new-master-key.php   replace a lost or leaked master key
    housekeeping.php     optional cron job (housekeeping also runs from page views)
  data/  keys/           made at first use (database, sessions, audit log; master key)
docs/                    email deliverability, FAS integration, design decisions
SECURITY.md              threat model
tests/                   php -l, unit tests, php -S smoke test, screenshots
```

## Requirements

Typical cheap shared PHP hosting is enough:

- PHP **7.4 or later** (8.x recommended), with the usual extensions:
  `hash`, `openssl` (AES-256-GCM), `session`, `json`, and **`sodium`**
  (standard since PHP 7.2) for X25519. Without sodium, PHP 8.4+ with
  openssl also works.
- `pdo_sqlite` is used if present; otherwise flat files with `flock`.
- PHP `mail()` working, and a From address at your own domain with SPF,
  DKIM and DMARC set up: see [docs/email-deliverability.md](docs/email-deliverability.md).
  **Every admin login needs a code sent by email**; there is no way to
  turn that off. A host where mail does not work is the wrong kind of
  hosting for this: use another host.
- HTTPS with a real certificate (eg the free AutoSSL / Let's Encrypt
  certificate cPanel provides). Routers check it.
- No Composer, no shell commands, no daemons, no JavaScript, no remote
  assets.

`php bin/selfcheck.php` (or the Self-check page) says what is missing.

## Install (cPanel or similar)

With the openNDS name/email FAS, its installer
(forward_authentication_service/fas-name-email/opennds-fas-install.php)
can do steps 1 to 5 for you: tick Enable Enrolment, and if this folder
has no admin pages yet it installs them, the private files in the
enrolment private folder and the public files in `admin/` in the FAS
folder, and writes `config.php` and `credentials.php` (password
hashed) for the first admin. If the admin pages are already installed,
it asks an admin to log in (password, then the emailed code) before
that FAS uses them, and changes none of their files. See its README.
By hand:

1. **Upload.** Put `private/` *above* the web root, eg
   `/home/you/opennds-fas-private/`, and `public/` inside it, eg
   `/home/you/public_html/fas/`. (Only `public/` may be reachable by URL.)
   With more than one domain on the hosting account, give each domain
   its own private folder, eg `/home/you/onboard-wifi-net/opennds-fas-private/`
   for onboard-wifi.net, as the FAS installer suggests, so that two FASes
   do not share their enrolled routers and admins.
2. **Point the public folder at the private one.** Edit
   `public_html/fas/config.php`:
   ```php
   <?php
   return '/home/you/opennds-fas-private';
   ```
3. **Settings.** Copy `private/config.sample.php` to `private/config.php`
   and set at least `site_name`, `mail_from`, `mail_from_name` and
   `mail_envelope_from`. Defaults keep data in `private/data` and the
   master key in `private/keys`, both above the web root.
4. **Permissions.** `private/` must be writable by PHP (on suPHP / PHP-FPM
   hosts PHP runs as your own user, so this is normal). PHP creates
   `data/` and `keys/` with mode 0700 and the key file with mode 0400.
5. **First admin** (see "First admin" below for the details). There is
   no default login, no setup page and no command line tool: you write
   the admin into `private/credentials.php` on your computer and upload
   it with the rest.
6. **Log in** at `https://your.site/fas/admin.php`: user name and
   password, then the 8-digit code from the email. At this **first login
   the master key is made** (32 random bytes, `keys/master.key.php`,
   mode 0400). The same file also holds the key's PBKDF2 output (the
   `ikm`), so each router key then costs one HKDF, not 50000 PBKDF2
   rounds (see "The key file" below).
7. **Back up the master key** on the Master key page: it can be
   downloaded **once**. Keep it offline (password manager). Without it,
   losing the server means approving every router again.
8. **Check the warnings.** The page tests at every login whether the key
   or data folder can be fetched over the web, and shows a red banner if
   the key can be read. Fix that before enrolling routers.
9. **Set up the routers** (openNDS v12):
   ```
   uci set opennds.@opennds[0].fas_enrol='1'
   uci set opennds.@opennds[0].fas_enrol_url='https://your.site/fas/enrol.php'
   uci commit opennds && service opennds restart
   opennds status table full    # shows "FAS enrolment: waiting", and the pairing code
   ```
   Or, with no SSH: Ask someone on site (eg the coffee shop staff) to plug the router in,
   connect a phone to its Wi-Fi and read out the code on the page that
   opens, which says exactly:
   ```
   Portal configuration pending.
   If this persists, please inform a responsible person.
   Pairing code: 1234 5678
   ``` No SSH is needed. Technical users can read it with
   `opennds status table full` on the router instead.
   `enable_serial_number_suffix` must stay on (the default). At levels 3
   and 4 the enrolment url defaults to the FAS url; set it when
   `enrol.php` is a separate script, as here.
10. **Connect your FAS pages** to the enrolled keys: see
    [docs/fas-integration.md](docs/fas-integration.md).

### If nothing above the web root is writable

Set `key_dir` and `data_dir` in `config.php` to folders inside the web
root (eg `public_html/fas-private/keys`). The app then:

- adds a deny-all `.htaccess` (Apache 2.2 and 2.4 syntax), an `index.php`
  guard and an empty `index.html` to each folder;
- starts every private file with a PHP exit line and gives it a `.php`
  name, so even a server that ignores `.htaccess` (nginx) runs the guard
  and returns nothing;
- uses flat files, never SQLite (an SQLite file cannot carry the guard);
- fetches the key file and a canary file over HTTP and HTTPS at every
  login, and warns: red if the key can be read, amber if the deny rule is
  not honoured.

For nginx add `location ^~ /fas-private/ { deny all; }`.

On cPanel, an addon domain's folder often lives inside `public_html`,
so "above this site's web root" can still be inside the main domain's.
Add such folders to `extra_web_roots` in `config.php`; the exposure test
is the final check.

### Behind Cloudflare or a host proxy

Add the proxy addresses to `trusted_proxies`, so the audit log and the
rate limits see the real address (from `X-Forwarded-For`) and HTTPS is
detected from `X-Forwarded-Proto`.

## Using it

- **Requests**: each waiting join request with the router's name, MAC,
  gateway hash, hostname, model, version, addresses and times, plus
  warnings (another request for the same router, router already working,
  router disabled). Type the pairing code read **from the router** (its
  Wi-Fi waiting page, or `opennds status table full`) and Approve. The code is never
  shown on the admin page. It can be typed as `1234 5678` or `12345678`;
  spaces around it, a hyphen (`1234-5678`) and no-break or thin spaces
  (from copy and paste) are fine. Anything else (a letter, 7 or 9 digits)
  is refused and counts as a wrong try, or Reject with a reason. Three wrong codes reject the request.
- **Routers**: state (approved, working, disabled), key generation, last
  seen. Disable (with a reason), re-enable (only if the router has not
  asked again since), delete (forget a disabled router; the generation
  is kept so an old key never comes back).
- **Audit log**: every login, failed login, approval, rejection, wrong
  pairing code, disable, re-enable, delete, limit hit and key event, with
  a hash chain so changes show.
- **Master key**: loaded or not, fingerprint (to compare two FAS
  servers), location, exposure check, one-off backup.
- **Self-check**: what the host has and lacks.

Times are shown in the `timezone` set in `config.php` (default UTC).

## First admin, and admin users

Admins are listed in `private/credentials.php`, a file you edit on your
own computer and upload by SFTP. Step by step:

1. In the private folder you downloaded, copy `credentials.sample.php`
   to `credentials.php`.
2. Open `credentials.php` in a text editor (not a word processor). Keep
   the first line exactly as it is: it makes the file answer "404" if
   anyone fetches it over the web.
3. Fill in your entry, in single quotes:
   ```php
   return [
   	[
   		'username' => 'rob',                      // 2 to 32: a-z 0-9 . - _
   		'email' => 'rob@blue-wave.net',           // required: sign-in codes go here
   		'password' => 'a long password of your own',   // 12 characters or more
   	],
   ];
   ```
   The sample values (`yourname`, addresses at example.org/.com/.net,
   the sample password) are refused.
4. Upload `credentials.php` by SFTP into the private folder, next to
   `config.php`, and open `https://your.site/fas/admin.php`.
5. At that first page load the FAS replaces the plain password in the
   file with its hash (argon2id, else bcrypt), rewrites the file with mode
   0600 and writes `credentials_password_hashed` to the audit log. Your
   own comments in the file are not kept.
6. **If PHP cannot rewrite the file** (it is read-only, or owned by
   another user), the page says so and **every login is refused** until
   the plain password is gone. Make the hash with the "Make a password
   hash" form on the admin page (it is only there until setup is
   complete; nothing is stored), or with a shell:
   ```
   php -r 'echo password_hash($argv[1], PASSWORD_DEFAULT), "\n";' 'a long password of your own'
   ```
   and replace the `'password'` line with
   `'password_hash' => '$argon2id$...',` (single quotes: the hash holds
   `$` signs). Upload the file again.
7. Delete your local copy if it still holds the plain password.
8. Log in: user name, password, then the 8-digit code emailed to you.

Until setup is complete, **every page shows a red "Setup is not complete"
warning** saying what to fix: no `credentials.php`, a plain password still
in it, sample values, a missing or bad email, a bad hash, a missing guard
line, or a PHP syntax error. The Self-check page shows the same.

More admins: add an entry each (with a password, hashed at the next page
load, or a hash). Remove an admin by deleting their entry; their session
ends at their next page. Change a password the same way. Every admin
needs their own email address, as every login sends a code there.

## The key file

`keys/master.key.php` is the PHP exit guard line, then the master key on
its own line, then `ikm=<64 hex>`: the 32-byte PBKDF2-HMAC-SHA256 of the
master key (`"opennds/12 faskey pbkdf2"`, 50000 rounds), the first half of
`faskey_derive`. Router keys are HKDF-SHA256 of the ikm only, byte for
byte what the router side works out from the master key. Lines starting
with `#` and blank lines are ignored. The ikm is **as secret as the
master key** (every router key follows from it alone).

Key files made before the ikm was stored (just the key) still work: the
first time a router key or a login needs it, the FAS works the ikm out
once, rewrites `master.key.php` (guarded, 0400) with the ikm line,
removes a plain `master.key` if that was used, and writes
`master_key_ikm_added` to the audit log. If the file cannot be
rewritten, it logs that and works the ikm out on each request (slow, but
right); the Self-check page shows which. At every login the stored ikm is
checked against the master key, and a mismatch is a red banner.

## Restoring the master key, or a second FAS server

The backup download is the whole key file (comments, the key and the ikm
line). To restore, copy it as it is to `keys/master.key` and
`chmod 0400` it, or move `master.key.php` across. The ikm line may be
left out: it is worked out again and added. The fingerprint must match
the one you noted.

**A second FAS server must share the database** (the SQLite file or the
data folder, `data_dir`) with the first, not just the master key: each
router's key generation lives there, and a FAS with its own copy would
hand out or accept keys for the wrong generation. Two FAS servers only
serve the same routers if they show the same fingerprint and use the
same `data_dir`.

A key that was made once is never replaced silently: if it goes missing,
every page says so and approvals stop until it is restored. Only if it is
lost for good (or has leaked), run `php bin/new-master-key.php --yes`.
That changes every router key. Routers notice within an hour and send new
join requests by themselves (E7); approve each again.

## Tests

```
tests/run-tests.sh          # php -l on all files, unit tests, vector check, smoke test (php -S) with flat files and SQLite
php tests/print-vectors.php # fixed test vectors for the router side, with the steps
php tests/print-vectors.php --c-header > tests/vectors/enrol_vectors.h
tests/make-screenshots.sh   # screenshots/ with headless Chrome
OPENNDS_GIT=/path/to/openNDS tests/run-tests.sh   # all of the above, plus the interop run below
tests/interop/run-interop.sh /path/to/openNDS [commit]   # interop only, default commit 229f83c
```

The interop run takes the openNDS router library (`src/lib/enrol.c` and
the crypto it uses) from that commit with `git archive` (the openNDS
working tree is not touched), runs its own `tests/test_enrol` with our
`enrol_vectors.h`, builds `tests/interop/enrol_cli.c` (a small router
side command around the library) and drives this FAS under `php -S` with
it: join request, the code the C library shows on the waiting page,
approval with that code, key pickup and unwrap (checked against the key
the FAS derives), confirm, signed status (also sent to the FAS url,
E12), a level 3 poll, disable and the signed `disabled` reply, an
unknown gateway hash, a new request, re-approval with the code typed
without the space, `busy`, and the signed `unknown` after delete. Needs
gcc and the OpenSSL headers (`CRYPTO_BACKEND=mbedtls` for mbedTLS).

The smoke test runs a router simulator against `php -S`: first login with
the emailed code (file outbox), a join request, approval with the pairing
code, key pickup and unwrap, confirm, signed status, the level 3 poll
bridge, disable, re-enable, re-approval with a fresh key, delete, limits,
the backup download, the audit log and log out.

`tests/vectors/enrol_vectors.h` holds fixed vectors for the router (C)
tests, in the style of openNDS `tests/vectors/faskey_vectors.h`: router
keys with generations (and the ikm), the key wrap (X25519 with fixed
router and ephemeral keys, HKDF, AES-256-GCM, every step), pairing codes
(one with a leading zero), confirm/status authmacs, signed status replies
and the level 3/4 `disabled <sig>` reply. The unit test checks that the
file is what `print-vectors.php` makes now and unwraps each wrap vector;
`tests/vectors/check_vectors.py` checks every value again with Python's
`cryptography` package, without the FAS code.

## Limits and housekeeping (design note 9)

- Join requests: 5 a minute per address; 3 pending per gateway hash;
  1000 pending in all (`busy 600` / `busy 3600`).
- `poll`, `confirm`, `status`: once per 5 seconds per request or router
  (`busy 10`).
- Pending requests expire after 7 days without a poll; approved ones
  after 1 day without a confirm. Decided and expired requests are kept
  90 days. This runs by itself; `bin/housekeeping.php` can run from cron.
