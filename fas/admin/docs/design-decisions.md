# Design decisions, assumptions and open questions

Built against `notes/v12-fas-enrolment-design.md`, openNDS branch
`12.0.0beta`, commit **562b154f083ab462ce2dcf80265feac347179f44** (the
waiting page shows the pairing code; E2, 7.2 and 10.3 reworded; before
that af74eaa, "notes: enrolment design clarifications agreed with
Webby"), and
`docs/source/fas_api.rst` at **40041e8d4b8c7f7bdc1f29fb15ab3b8b79c82417**
("faskey: remove faskey_derived, send gatewayhash in the redirect", E10
and E11). First built against 9e517fb. Copies:
`spec/v12-fas-enrolment-design.562b154.md`, the earlier
`spec/…af74eaa.md`, `spec/fas_api.40041e8.rst` (unchanged at 562b154),
and the earlier `spec/…9e517fb.md` (sha256 5367792d…c087) and
`spec/…6349f68.md`. 40041e8 removes `faskey_derive` and its vectors from
openNDS; the FAS still derives router keys the same way (note 4.2), so
the copied vectors stay in `tests/unit.php` as the reference. Wire formats
were checked against `src/lib/faskey.c` (faskey_sign_v11, faskey_derive),
`src/lib/fasapi.c`, `src/fas.c`, `src/main.c` (gateway name suffix and
hash) and `tests/vectors/faskey_vectors.h` (all 6 derive and 4 sign
vectors pass in `tests/unit.php`).

## Where the note is silent: what was chosen

1. **Storage.** SQLite through PDO (`kv(tbl, id, data)` with JSON records)
   when `pdo_sqlite` is there and the data folder is outside the web
   root; otherwise flat files, one guarded `.php` file per record, with
   `flock` on a lock file and atomic rename. Both run every change in one
   exclusive transaction. Both are tested.
2. **Layout.** `public/` (3 scripts, assets) in the web root, `private/`
   (code, config, data, key) above it, linked by a one-line
   `public/config.php`. Fallback inside the web root: deny-all
   `.htaccess` + `index.php` + `index.html`, every private file starts
   with a PHP exit guard and has a `.php` name, flat files only.
3. **Exposure self-check.** At every full login (and on demand) the page
   fetches the key file's url and a canary file in each private folder
   over http and https with a plain socket client (works without
   `allow_url_fopen` or curl), using the Host of the operator's own
   request. Red if the key text comes back; amber if the canary does
   (deny rule ignored, guard still protects) or nothing could be tested.
4. **Master key is made once.** Made at the first full login (after the
   email code, not after the password alone). Its fingerprint is kept;
   if the file later goes missing or changes, every page shows a red
   banner and nothing is re-made silently. `bin/new-master-key.php --yes`
   is the only way to replace it.
5. **Backup download.** Offered to any admin until one downloads it or
   clicks "No backup, stop offering it". POST + CSRF, marked done before
   sending, audited. File: comment lines with the fingerprint, then the
   key.
6. **Admins come from `private/credentials.php` (Rob, question 2).** No
   setup token and no command line tool for admins (`bin/add-admin.php`
   and the setup form are gone). Operators upload by SFTP, so they edit
   the file before upload, from `credentials.sample.php`: user name,
   email (required) and `password` or `password_hash`. The file is PHP
   with a guard first line (`if (!defined('OPENNDS_FAS')) 404`), so it is
   easy to edit, cannot be fetched, and a syntax error is reported
   instead of a blank page. A plain password is hashed at the first page
   load and the file rewritten (canonical form; the operator's comments
   are not kept; atomic rename under a lock; 0600; opcache invalidated).
   If the file cannot be rewritten, every login is refused until it holds
   a hash; a "Make a password hash" form is offered only until setup is
   complete, and the README gives the `php -r` line. Users are no longer
   kept in the database. Rehashing at login (if PHP's default algorithm
   changes) is not done; it would need a file write at login.
7. **Setup warning.** Until setup is complete (at least one usable
   admin and nothing wrong in the file: missing file, plain password
   still there, sample values, no or sample email, bad hash, both or
   neither of password and hash, duplicate names, no guard line, syntax
   error), every page, before and after login, shows a red "Setup is not
   complete" banner with what to fix. Entries with a problem cannot log
   in; good entries can. `bin/` keeps `selfcheck.php`,
   `new-master-key.php` and `housekeeping.php` as optional extras for
   hosts with a shell.
8. **Pairing code is not shown** on the requests page (`show_pairing_code`
   is false). The operator must type it from the router; if the page
   showed it, the check would be copying from the page. (Question 1.)
9. **Email code.** 8 digits (as the note says), 10 minutes, one use, 5
   tries, then back to the password. Stored only as HMAC-SHA256 with a
   random salt inside the server-side session. Sent with `mail()`, plain
   text, no links, with Message-ID, Date, Auto-Submitted, and `-f` for
   the envelope sender. **Required** for every login (Rob, question 8):
   there is no `second_factor` setting any more, and nothing was built
   for 'none'. A host whose mail does not work is the wrong hosting for
   this. Hook for a later TOTP: `fas_second_factor()`.
10. **Throttle.** Failures (password, email code) count per
    address and per account; next try allowed after 2^n s (2, 4, 8 …), up to
    15 minutes; refused tries are not slept on. A good login clears the
    account counter; the address counter fades after a day.
11. **Session.** Cookie `__Host-ondsfas` on HTTPS; sessions stored in
    `data/sessions` (not the shared `/tmp`); idle 15 min, absolute 8 h.
12. **Headers.** Stricter than the note's `default-src 'self'`:
    `default-src 'none'; style-src 'self'; img-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'`,
    plus nosniff, COOP/CORP, Permissions-Policy, HSTS on HTTPS.
13. **Approving a request** whose gateway hash is already known always
    bumps the generation (E6), whatever the state. Other pending or
    approved requests for the same gateway hash are closed ("superseded").
    Approving while a router is `working` is allowed, with a warning.
14. **Delete** keeps a tombstone (gateway hash + generation, state
    `deleted`), hidden from the list, so a later approval never repeats
    an old key, and the router's `status` can still get a signed
    `unknown`.
15. **Disable** also expires any approved-but-unconfirmed request for that
    router (its wrapped key is dropped).
16. **Re-enable** keeps the same generation (same key), and is refused if
    any request for the gateway hash arrived after the disable.
17. **Confirm** is accepted only if the request is approved (or already
    confirmed: idempotent `ack`), the router is approved/working and its
    generation equals the request's. A disabled router's confirm gets
    `invalid`.
18. **Status** for a gateway hash the FAS has never approved gets an
    unsigned `invalid` (there is no key to sign `unknown` with).
19. **Duplicate join request** (same request id, gateway hash and public
    key, still pending) gets the same `received <nonce>` again; any other
    reuse of a request id is `invalid`.
20. **Payload.** Unknown names are ignored, repeated names refused, the
    text must be exactly `name=value, ` pairs. `model` may be missing or
    empty; all other request fields are required. `gatewaymac` must be
    12 lowercase hex; the MAC in the name is matched case-insensitively
    after `rawurldecode`.
21. **Limits** (9.3): "5 requests a minute from one source address" is
    applied to join requests only (polls have their own limit), so many
    routers behind one NAT can still poll. (Question 4.) `confirm` has
    the same 5 s limit as `poll`.
22. **Audit of limit hits** is capped at one entry per key per minute.
    Join requests, confirmations, expiries, key events, CSRF refusals and
    session timeouts are logged too.
23. **Housekeeping** (expiry, 90-day purge, old counters) runs at most
    every 10 minutes from admin page views and 1 in 20 enrolment
    requests; `bin/housekeeping.php` for cron is optional.
24. **HTTPS.** Both scripts refuse plain http (403) unless
    `dev_allow_http` (tests only, with a banner on every page).
    `X-Forwarded-*` is only believed from `trusted_proxies`.
25. **Level 3/4 polls** go through `opennds_enrolled_poll_key()` in
    `fas_bridge.php` (docs/fas-integration.md). Disabled *and deleted*
    routers with a correct poll authmac get HTTP 200 `disabled <sig>`;
    unknown gateway hashes and wrong authmacs get HTTP 403 `invalid`; no
    master key or a storage error HTTP 503 `invalid` (confirmed by Portia).
26. **Look.** `assets/admin.css` is the design kit's `splash.css`
    verbatim plus admin rules, so it rebrands through the same `:root`
    variables and follows dark mode. Mobile first, flexbox, 44 px
    targets, labels on every field, skip link, `aria-current`, alerts as
    `role="alert"`.
27. **Stored ikm.** The master key file also holds the key's PBKDF2
    output (`ikm=` line); router keys are HKDF of it only, so a poll costs
    one HKDF. The output is the same as `faskey_derive` (the 6 derivation
    and 4 signature vectors still pass, and the unit test compares both
    ways). Old key files are upgraded **lazily**: the first request or
    login that needs the ikm works it out once and rewrites the file
    (guarded, 0400, audited `master_key_ikm_added`). Chosen over an
    upgrade at login only, because routers may poll before anyone logs
    in, and over a CLI step, because cheap hosts have no shell. If the
    rewrite fails it falls back to PBKDF2 per request and Self-check
    warns. Logins compare the ikm with PBKDF2(master). The backup is the
    whole file and restores as it is. No APCu.
28. **Test vectors** for the router side: `tests/print-vectors.php`
    (text with every step, or `--c-header`) makes
    `tests/vectors/enrol_vectors.h` from fixed inputs. The wrap uses
    `opennds_wrap_key_fixed()` (fixed ephemeral key and iv, tests only),
    which shares its HKDF and AES-GCM steps with the real
    `opennds_wrap_key()`.
29. **A second FAS shares the database.** Documented (README, SECURITY,
    fas-integration): the generations live in `data_dir`, so two FAS
    servers need the same database as well as the same master key.

30. **Spec af74eaa clarifications (a) to (g)** checked against the
    code: 200 `disabled <sig>` / 403 `invalid` for polls; the pairing
    code not on the admin page; deleted routers (signed `disabled`, then
    signed `unknown`); `busy` on any action; the generation as `:<n>`; a
    shared database for a second FAS; the ikm in the key file. All were
    already built (decisions 25, 27, 29); no code change was needed.
31. **`&gatewayhash=` in the redirect (40041e8, E11).** The bridge has
    `opennds_enrolled_redirect_key($_GET)` (picks the key from the clear
    gateway hash; 'missing' if absent) and `opennds_gatewayhash_matches()`
    (the gatewayname inside `fas=` must hash to it, because the clear
    hash is not signed). Tested at levels 3 and 4 through
    `tests/fas-login-stub.php`.
32. **Pairing code: the only way to approve (Rob).** The router's
    waiting page shows the 8-digit code to any phone on its Wi-Fi, so
    someone on site connects and reads it out; `opennds status` for
    technical users. The admin page still never shows the code (the
    `show_pairing_code` option stays off). There is no other approval
    route: pre-registering MAC addresses for auto-approval was
    considered and dropped by Rob (MACs can be faked), and nothing of it
    is built.

33. **Typed pairing codes.** The router shows "Pairing code: 1234 5678"
    (two groups of 4) on its "Portal configuration pending" waiting page
    (wording confirmed by Portia). `fas_pairing_normalise()` accepts the
    8 ASCII digits with or without a separator between the groups
    (spaces, tab, no-break, thin, narrow no-break or figure spaces, and
    at most one hyphen) and such spaces around them, and gives 8 digits
    for the constant-time compare. Anything else (letters, other counts,
    other groupings, full-width or Arabic-Indic digits, newlines, bad
    UTF-8, more than 64 bytes) is refused and counts as a wrong try. The
    field has `inputmode="numeric"`, placeholder `1234 5678`,
    `maxlength="16"` and a pattern that allows the space or a hyphen.
    The router's derivation is unchanged (Portia), so
    `tests/vectors/enrol_vectors.h` stays the reference; its pairing
    vectors now give both `digits` and the display `code`.
34. **Spec 562b154.** Against af74eaa only E2, 7.2 and 10.3 change
    wording: the waiting page shows "Pairing code: dddd dddd" (two
    groups of 4, one space) and the admin accepts it with or without the
    space. Already so (33); no wire change.
35. **E12 (enrolment url defaults to the FAS url).** `enrol.php` is now
    `fas_enrol_serve()`, and `fas_bridge.php` has
    `opennds_enrol_dispatch()`: called near the top of the FAS script,
    it answers any POST with an `enrol` field as `enrol.php` would and
    exits; anything else carries on. So routers work with
    `fas_enrol_url` unset if the FAS script calls it; setting
    `fas_enrol_url` to `enrol.php` (the README's way) also works and
    keeps enrolment out of the client page. See `fas-integration.md`.
36. **Interop with the router library (229f83c).** `src/lib/enrol.c`
    was checked line by line against this FAS (join, poll, confirm and
    status fields and encoding; `received`, `pending`, `rejected`,
    `busy N`, `approved eph iv ct tag` with a 64-hex plaintext, `ack`,
    signed `ok`/`disabled`/`unknown`, `invalid`; `disabled <sig>` on
    polls; HTTP 200 for replies, 403/400/503 as failures; the pairing
    code and `%04lu %04lu`) and run end to end with
    `tests/interop/run-interop.sh`: 23 checks, no mismatch. Its
    `test_enrol` also passes with our current `enrol_vectors.h` (the
    pairing struct has `digits` after `code`, so their copy can take the
    new file as is). Our replies end with a newline, which the library
    strips.

## Answers (from Portia)

- 1: keep `show_pairing_code` off by default. No change.
- 2 (Rob): no setup-token file and no CLI for admins; admins come from
  `credentials.php` (decisions 6 and 7).
- 3: keep HTTP 200 `disabled <sig>` and HTTP 403 `invalid`. No change;
  documented in fas-integration.md and SECURITY.md.
- 4, 5, 6: keep as built.
- 7: no APCu; store the ikm in the key file and use HKDF only per router
  (decision 27).
- 8 (Rob): no `second_factor 'none'`; the emailed code is required, and
  a host without working mail is the wrong hosting (decision 9).
- 9: vectors script and C header added (decision 28).
- 10: document that a second FAS must share the database (decision 29).

## Questions for Portia (please pass to Rob where needed)

1. "Section 10.3 lists the pairing code among the things shown for each
   waiting request, but also says the operator types the code read on the
   router and the page compares it. If the page shows the code, the
   operator can copy it from the page and the check proves nothing. I
   have hidden it by default (config `show_pairing_code`). Is that right,
   or should it be shown?"
2. "Section 10.1 says admin users are made from the command line, not
   the web page. Many cheap hosts have no SSH, so I added a one-time
   setup token file (made by the operator with the host's file manager,
   only works while there are no admins, deleted on use). Is that
   acceptable, or should it be CLI only?"
3. "Section 7.6 says a disabled router's level 3/4 poll gets
   `disabled <sig>`, but section 9.2 says polls of disabled routers get
   HTTP 403, and section 8 treats any non-2xx reply as a failure. I send
   `disabled <sig>` with HTTP 200, and HTTP 403 `invalid` for unknown
   gateway hashes and wrong authmacs. Does the router side expect 200 or
   403 with `disabled <sig>`?"
4. "Section 9.3: does 'at most 5 requests a minute from one source
   address' mean join requests only (what I did), or every enrolment
   request? With all requests, more than about 5 routers behind one NAT
   address polling every 60 s would be refused."
5. "Should a deleted router (forgotten after being disabled) also get
   the signed `disabled` reply to its polls, so it re-enrols at once? I
   did that; its `status` then gets a signed `unknown`."
6. "When a router polls with `disabled <sig>` and then sends `status`,
   the 5-second `status` limit can answer `busy 10` if it checked just
   before. Is the router fine to wait and retry, as section 8 says?"
7. "Each level 3 poll needs the router key, which costs one PBKDF2 of
   50000 rounds (20 to 50 ms) per poll. 100 routers polling every 5 s is
   roughly half a CPU core on shared hosting. Is a longer default poll
   interval with enrolment on, or caching the PBKDF2 result (the `ikm`,
   as secret as the master key) in APCu where available, acceptable?"
8. "Section 14, open question 1 (switch off the email step when the host
   has no mail): not built. If Rob wants it, I suggest a config setting
   `second_factor => 'none'` with a red banner on every page, rather than
   anything on the web page."
9. "The C side will need test vectors from the PHP side for the wrap
   (X25519, HKDF, AES-256-GCM) and the pairing code. Shall I add a script
   that prints fixed vectors (with a fixed ephemeral key) for your
   tests?"
10. "Two FAS servers with the same master key also need the same
    generations (the data folder). Should the note say that a second FAS
    must share the database, or should the generation be sent with the
    approval somehow?"
