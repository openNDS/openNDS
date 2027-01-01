# Security: threat model of the FAS enrolment and admin page

Scope: `public/enrol.php` (routers, no login), `public/admin.php` (the
operator), `private/` (code, data, master key) and `lib/fas_bridge.php`
(used by the FAS pages). The router side is in openNDS; its threats are in
section 11 of the design note.

## What is worth protecting

| Asset | Where | Why it matters |
|---|---|---|
| Master key | `keys/master.key.php`, mode 0400, above the web root | Every router key follows from it. Leak = every router can be impersonated. |
| ikm (PBKDF2 output of the master key) | The same file, line `ikm=<hex>` | **As secret as the master key**: every router key is one HKDF of it, no master key needed. Same file, same protection, in the backup, never in the database. |
| Router keys | Nowhere (worked out per request from the ikm, wiped after use) | Let someone sign polls and decrypt client queries for one router. |
| Admin accounts | `users` table: argon2id (or bcrypt) hashes | Approve rogue routers, disable real ones. |
| Generations | `routers` table | Losing them could hand out an old (stolen) key again. |
| Audit log | `data/audit.log.php` | Evidence after an incident. |
| Router metadata | `requests`, `routers` | Names, MACs, addresses: personal-ish data. |

## Trust boundaries

1. Internet → `enrol.php`: anyone can send anything.
2. Internet → `admin.php`: anyone can reach the login.
3. Operator's browser ↔ `admin.php`: authenticated, but the browser can be
   tricked by other sites (CSRF, clickjacking).
4. Router-supplied text → admin page: untrusted data shown to the operator.
5. Web server ↔ filesystem: misconfiguration can expose private files.
6. Shared host neighbours: other accounts on the same server.

## Threats and controls

### Enrolment script (`enrol.php`)

| Threat | Controls |
|---|---|
| False router asks to join, for a real router's gateway hash or a made-up one | Nothing happens without an operator approving with the **8-digit pairing code typed from the router** (read from its Wi-Fi waiting page by someone on site, or with `opennds status`). This is the only way to approve: there is no auto-approval, eg by MAC address (MACs can be faked). The code mixes a FAS nonce chosen after the request arrives, so it cannot be ground in advance (1 in 10^8). The code is **not shown** on the page by default, so it cannot be copied from the page. Three wrong codes reject the request; a badly formed code (letters, wrong number of digits) counts as a wrong try. The typed code is normalised to 8 digits and compared in constant time. Warnings: duplicate pending request, router already working or disabled. |
| Stealing a key by polling someone else's request id | The key is wrapped (X25519 + HKDF-SHA256 + AES-256-GCM, AAD bound to gateway hash and request id) for the router's own key pair; only its private key opens it. |
| Flooding | 5 join requests a minute per address, 3 pending per gateway hash, 1000 pending in all, one poll/confirm/status per 5 s per request or router, payload at most 4096 bytes, body at most 16 KB, strict field formats. Limit hits are audited (at most one entry per key per minute, so the log cannot be flooded). |
| Malformed input, injection | Strict base64; exact `name=value, ` grammar; repeated names refused; every field by regex; `sha256(gatewayname) == gatewayhash` and the MAC in the name must match `gatewaymac`; public keys tested (low-order points refused). Storage uses prepared statements (SQLite) or validated ids (files). |
| Replay of `status` / `disabled` | `status` replies are signed over the router's fresh nonce. The level 3/4 `disabled <sig>` reply has no nonce, so the router only uses it as a trigger for a signed `status` check. |
| Key confusion after re-approval | Each approval bumps the generation; confirm and status are checked with the current generation only. Deleting a router keeps a tombstone with its generation, so a later approval never repeats an old key. |
| Master key missing or changed | Approvals, confirm and status refuse (`503 invalid`). A key that existed is never silently re-made; a changed fingerprint is shown as a red banner. |

### Admin page (`admin.php`)

| Threat | Controls |
|---|---|
| Password guessing | `password_hash()` (argon2id, else bcrypt), `password_verify()`; a growing delay per address and per account (2, 4, 8 … s up to 15 min), enforced by refusing early tries (no sleeping PHP workers). Same work and message for unknown users. Every failure audited. |
| Stolen password | Second step: 8-digit code by email, valid 10 minutes, single use, 5 tries, stored only as an HMAC with a random salt in the server-side session. Failures feed the same throttle. The email says which address asked. |
| Session theft / fixation | Cookie `__Host-` prefix, `Secure`, `HttpOnly`, `SameSite=Strict`; `session.use_strict_mode`; new id after the password and after the code; 15 min idle and 8 h absolute limits; log out destroys the server session. Sessions are stored in the private data folder, not the shared `/tmp`. |
| CSRF | Every change is a POST with a per-session token checked with `hash_equals()`; `Sec-Fetch-Site` and `Origin` checked when sent; GET never changes anything (tested). |
| XSS through router data | Everything is escaped with `htmlspecialchars()` with ENT_QUOTES and ENT_SUBSTITUTE; control and bidi-override characters are replaced so one name cannot pose as another; names in `<bdi>`. CSP `default-src 'none'; style-src 'self'; img-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'`; no JavaScript at all. |
| Clickjacking | `X-Frame-Options: DENY`, `frame-ancestors 'none'`. |
| Leaks via caches and referrers | `Cache-Control: no-store`, `Referrer-Policy: no-referrer`, `noindex`. |
| Plain HTTP | Both scripts refuse non-HTTPS (unless `dev_allow_http`, for `php -S` tests, which shows a warning on every page); HSTS when on HTTPS; `.htaccess` redirects. |
| No default login | A fresh install has no users, no setup page, no setup token and no command line tool. Admins exist only in `private/credentials.php`, which the operator edits and uploads by SFTP. Sample values, a missing email, a bad hash or a missing guard line are refused, and a red "Setup is not complete" warning is on every page until fixed. |
| credentials.php | Line 1 is a PHP guard (404 when fetched over the web), the file is in the private folder (above the web root, or behind deny-all), rewritten with mode 0600; Self-check warns about a looser mode; the HTTP exposure test also fetches it when it is inside a web root. It holds password hashes and emails, never router or master keys. |
| Plain password in credentials.php | Allowed only until the first page load: it is then hashed (argon2id, else bcrypt) and the file is rewritten without it (atomic rename, under a lock; audited `credentials_password_hashed`). If PHP cannot rewrite the file, **every login is refused** until the operator replaces it with a hash. The old file's disk blocks are not overwritten (the filesystem may keep them), and the operator's SFTP client may keep a local copy: the README says to delete it, or to put a hash in from the start. |
| Hash form | "Make a password hash" is only there while setup is incomplete, needs CSRF, stores and logs nothing but the event, and is rate-limited (5 a minute per address, 20 in all) because hashing is slow on purpose. It gives no access: the hash only works once the operator uploads it. |
| Insider / mistakes | Append-only audit log with a SHA-256 hash chain (the page shows if it is broken); every decision records who and when. |

### Files and the host

| Threat | Controls |
|---|---|
| Key or data served over HTTP | Default layout keeps `private/` above the web root. If it has to be inside: deny-all `.htaccess` + `index.php` + `index.html` in every private folder, every private file wrapped in a PHP exit guard with a `.php` name (so nginx, which ignores `.htaccess`, still returns nothing), flat files instead of SQLite, and an **HTTP self-test at every login** that fetches the key file and a canary over http and https: red banner if the key can be read, amber if the deny rule is ignored. |
| Other accounts on a shared host | Folders 0700, files 0600, key 0400, created under a tight umask. This relies on the host running PHP as your user (suPHP, PHP-FPM pools, CloudLinux). On a host where PHP runs as a shared `nobody`, any neighbour's PHP can read your files: do not use such a host. |
| Key lingering in memory | Keys are wiped with `sodium_memzero()` after use (best effort: PHP copies strings). |
| Error messages leaking paths | `display_errors` off; errors go to the log; the pre-login pages show no paths or versions. |
| Backup copy of the master key | Offered once, by POST with CSRF, marked as done before it is sent, audited. It holds the key and the ikm. Store it offline. |
| Key and ikm exposure | The HTTP self-test reports DANGER if the reply holds the master key **or** the ikm (hex). The database dump test in `tests/smoke.php` checks neither is in the data folder. The fingerprint stays of the master key (section 4.1), so it matches the router side and older notes. |
| Wrong or edited ikm | At every login the stored ikm is checked against PBKDF2(master); a mismatch is a red banner and `master_key_ikm_mismatch` in the audit log (routers would get the wrong keys). |

| Forged `&gatewayhash=` in a client redirect | The gateway hash in the redirect (levels 1 to 4) is in clear and not signed; it only picks the key. At levels 2/3 a wrong hash gives a key that cannot decrypt `fas=`. At every level the bridge's `opennds_gatewayhash_matches()` checks that the gatewayname inside `fas=` hashes to it, and the rhid made with the wrong key is refused by the router. Disabled, deleted and unknown routers get no key. |

## Not covered, or accepted

- **Anyone on the router's Wi-Fi can read the pairing code** on the
  waiting page. That is intended: the code is not a secret, it only
  proves the request on the admin page came from that router (design
  note 7.2). Someone who wants to approve a false router would also need
  the admin login and second step.

- **A compromised web host or account** (cPanel password, FTP, a
  vulnerable other script in the same account) can read the master key.
  Keep the hosting account itself secure (2FA on cPanel), and keep other
  apps out of this account.
- **Email account takeover** defeats the second step together with a
  stolen password. The emailed code is always required: there is no
  option to turn it off (Rob), and a host without working mail is the
  wrong hosting for this FAS. TOTP could be added later (hook:
  `fas_second_factor()` in `lib/auth.php`).
- **Anyone who can write the private folder** (the hosting account) can
  add an admin to credentials.php. That is the same trust as the master
  key: keep the hosting account itself secure.
- **Denial of service** beyond the rate limits (eg filling the pending
  list from many addresses) is limited, not prevented: at worst new
  routers wait (`busy 3600`).
- **Per-poll cost.** With the ikm stored, a router key is one HKDF (a few
  microseconds), so there is no PBKDF2 per poll and nothing is cached
  outside the key file (no APCu). Only an old key file that cannot be
  rewritten falls back to PBKDF2 per request (Self-check warns). The
  poll bridge has no rate limit of its own.
- **Replies to polls.** A disabled (or deleted) router with a correct
  poll authmac gets HTTP 200 `disabled <sig>`; an unknown gateway hash or
  a wrong authmac gets HTTP 403 `invalid`; no master key or a storage
  error gets HTTP 503 `invalid`. The 200 tells a caller that knows the
  gateway hash and the router's key that it is disabled, nothing more.
- **Clock**: expiry uses the FAS clock; router clocks are only logged.

## Reporting

Report security problems privately to Rob White <rob@blue-wave.net>.
