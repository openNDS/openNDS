# openNDS v12: libopennds.sh C porting plan (requirement 1)

Analysis only. No C has been written yet. Line numbers refer to
12.0.0beta at 68bc441dcd824d158999a70343f45c22a8f8f999.

## Summary

`libopennds.sh` (3833 lines, 60 functions, 58 subcommands) and 13 other
helper scripts do most of openNDS's work outside the C daemon. The C
code calls them more than 80 times, through `execute()`, `popen()`,
`system()` and `posix_spawn()`. Each call forks a shell, so the daemon
is slower than it needs to be. Each call also turns data into text and
back, and a few of those calls are injection risks.

Destinations of the 58 `libopennds.sh` subcommands:

| Destination | Count |
|---|---|
| (a) C library | 45 |
| (b) `opennds` CLI command | 2 |
| (c) legacy themespec/FAS helper | 3 |
| (d) drop | 8 |

Destinations of the other helper scripts:

- (a) C library: 6. These are dnsconfig, client_params,
  download_resources, authmon, binauth_log and check_reauth_interval.
- (c) legacy helper: 2. These are custombinauth and ndscfg.
- (d) drop: 4. These are get_client_interface.sh, post-request.php,
  fw_include.sh and restart.sh.
- The procd init script stays as shell and calls the new CLI.
- The 8 themespec scripts are out of scope. They run under the legacy
  helper.

Generic Linux support is dropped in v12, so the C code uses libuci,
libubox, libubus, libblobmsg-json and libuclient directly. That removes
every `uci export | grep | awk`, every `systemctl` branch and every
`/etc/dnsmasq.conf` branch. Everything is IPv4/IPv6 from the start.
Rob's decisions on the open questions are recorded at the end.

## Inventory: libopennds.sh subcommands

"C call sites" are in src/. "Scripts" are other callers in the repo.
"Doc" means the subcommand is listed in docs/source/libraries.rst as a
user utility through `ndscfg`.

| Subcommand (line) | What it does | Callers | Tools used | Dest |
|---|---|---|---|---|
| `?fas=...` (2487) | Generates the themespec splash page: decodes the query, sources the themespec, writes HTML | http_microhttpd.c:1063 (config->preauth, set main.c:647,657) | ndsctl b64decode, sha256sum | c (built-in modes 1/2 move to C, items 3/4) |
| get_option_from_config (2647) | Reads a UCI option, urlencoded | util.c:605, ndsctl.c:488; authmon, client_params, get_client_interface, ndscfg; Doc | uci export, grep, awk | a (+c shim) |
| get_list_from_config (2656) | Reads a UCI list | util.c:631, 1359, 1377, 1395, 1413; download_resources | uci export, awk | a |
| create_client_ruleset (2678) | Builds the nft rules for users_to_router and the pre-auth and auth rulesets | fw_iptables.c:277 | nft | a |
| clean (2687) | Removes ndsremote, ndsdata and ndscids from tmpfs | conf.c:540; Doc | rm, df | a |
| tmpfs (2706) | Prints the tmpfs mountpoint | ndsctl.c:464; authmon, client_params; Doc | df | a (+c shim) |
| mhdcheck (2712) | Watchdog: fetches /mhdstatus and checks the nft table. Restarts openNDS on failure | auth.c:1108 | uclient-fetch/wget, nft, init.d | a |
| gatewaymac (2724) | Gateway interface MAC from sysfs | util.c:978; Doc | sysfs | a |
| gatewayid (2733) | Gateway MAC without colons | main.c:598 | sysfs, awk | a |
| gatewayip (2741) | Waits for the interface, rejects wireless or aliased interfaces, gets the IPv4 address | util.c:797 | ip, iw | a (IPv4 and IPv6; bridge-only check via sysfs, no iw) |
| gatewayroute (2762) | Checks upstream online/offline and maintains the flowtables | util.c:303; Doc | ip route/neigh/link, ping, nft | a (IPv4 and IPv6) |
| clientaddress (2995) | Finds a client's IP and MAC from the neighbour table | auth.c:178, ndsctl_thread.c:550; Doc | ip neigh | a (IPv4 and IPv6 neighbours) |
| rmcid (3023) | Deletes a client cid file | util.c:563 via client_list.c:479, http_microhttpd.c:1580,1588; Doc | rm | a |
| write (3038) | Appends a line to a cid/ndsinfo file | util.c:211-275, 563 via http_microhttpd.c:1591-1628; Doc | sh | a |
| parse (3059) | Turns a parameter list into shell assignments in a cid file | util.c:563 via http_microhttpd.c:1633-1648; Doc | sh | a |
| download (3083) | Downloads custom images and files. Sources the themespec for its download_* functions | util.c:525 (posix_spawn); client_params.sh:354; Doc | uclient-fetch/wget, cp | a (libuclient; themespec download_* via c) |
| debuglevel (3120) | Sets or prints the debug level file | conf.c:381, 1076; Doc | | a |
| get_debuglevel (3137) | Prints the debug level | Doc only | | a |
| syslog (3143) | Writes to syslog for scripts | binauth_log.sh; Doc | logger | c |
| startdaemon (3159) | Runs a base64-encoded command line in a background shell | util.c:132 (startdaemon() has no callers); daemon_auth/deauth; Doc | sh, pgrep | d |
| stopdaemon (3196) | Kills a pid | util.c:176 (stopdaemon() has no callers); Doc | kill | d |
| get_interface_by_ip (3222) | Gets the egress interface for an IP | auth.c:195, ndsctl_thread.c:567, http_microhttpd.c:461; Doc | ip route get | a |
| write_log (3231) | Appends to ndslog, binauthlog or authlog, with size and mountpoint checks | auth.c:215, ndsctl_thread.c:587; binauth_log.sh; themespecs; Doc | df, tail, mv | a (+c shim) |
| dhcpcheck (3253) | Looks up an IP or MAC in the dnsmasq lease file | client_list.c:218; Doc | grep | a |
| auth (3274) | Authenticates a client from a b64 auth string through ndsctl | daemon_auth | ndsctl | b |
| daemon_auth (3305) | Runs auth in the background through startdaemon | none (commented out in preemptivemac) | | d |
| deauth (3333) | Deauthenticates through ndsctl | daemon_deauth; Doc | ndsctl | b |
| daemon_deauth (3352) | Runs deauth in the background | Doc only | | d |
| urlencode (3374) | Partial URL encode | Doc; themespec-internal | sed, awk | a (+c shim) |
| urldecode (3387) | Partial URL decode | Doc; themespecs | sed, awk | a (+c shim) |
| htmlentityencode (3400) | HTML entity encode (the injection guard) | themespec-internal | sed, awk | a (+c shim) |
| htmlentitydecode (3413) | HTML entity decode | themespecs | sed, awk | a (+c shim) |
| send_to_fas_deauthed (3426) | Tells the FAS about a deauth (level 3) | binauth_log.sh:209; Doc | authmon request | a |
| send_to_fas_custom (3447) | Sends a custom payload to the FAS (level 3) | Doc only | authmon request | a |
| users_to_router (3465) | Inserts or removes the opennds accept in fw4's input chain | conf.c:222, main.c:1043; init.d stop_service; restart.sh; Doc | nft, fw4 | a (vital: re-added by the marker check, see decision 6) |
| pre_setup (3483) | Creates the nds tables, chains and sets, and disables fw4 offload | conf.c:475; Doc | nft, uci, fw_include.sh | a |
| delete_chains (3491) | Deletes the nds tables and pre-10.x jump rules | fw_iptables.c:561; init.d service_stopped; Doc | nft | a |
| delete_client_rule (3498) | Deletes a client's rules by handle | fw_iptables.c:258 (untrust), 808-811; Doc | nft | a |
| replace_client_rule (3523) | Replaces a client's rate or counter rule by handle | fw_iptables.c:636, 658, 730, 750 | nft | a |
| ipt_to_nft (3549) | Old iptables-to-nft translation logger | none | iptables-translate | d |
| nftset (3572) | Walled garden or blocklist nft set plus dnsmasq nftset/ipset config | main.c:239, 244, 955-975 | nft, uci, dnsmasq, ipset | a (paired IPv4/IPv6 sets; ipset fallback dropped, see decision 5) |
| pad_string (3615) | Pads a string left or right | main.c:359 | printf | a (snprintf) |
| write_to_syslog (3633) | Syslog for scripts | get_client_interface.sh, binauth_log.sh, check_reauth_interval.sh | logger | c |
| check_heartbeat (3648) | Checks that mhdcheck's heartbeat is fresh | util.c:591 | date | a |
| auth_restore (3656) | After a restart, queues pre-emptive auths from authlog | main.c:1047 | ndsctl b64, grep, awk | a |
| configure_log_location (3663) | Works out the tmpfs and log directories | themespecs, binauth_log.sh | df, pgrep | a (+c shim) |
| is_nodog (3671) | Detects nodogsplash | conf.c:290 | | d (the package CONFLICTS and apk `!nodogsplash` already cover this) |
| generate_key (3685) | Generates a faskey from date and urandom digits | conf.c:514 | sha256sum, tr | a (getrandom; `opennds faskey`, decision 2) |
| set_key (3693) | Appends the faskey to /etc/config/opennds through a shell | conf.c:525 | sh | a (libuci) |
| hash_str (3707) | SHA-256 of a string | main.c:819 | sha256sum | a |
| wget_request (3718) | Signed FAS request (HMAC-SHA256) for authmon | authmon.sh (remoterequest) | uclient-fetch/wget, sha256sum | a (libuclient, crypto variant) |
| preemptivemac (3735) | Queues pre-emptive auths for configured MACs that have a DHCP lease | auth.c:1063 | grep, awk | a |
| resolve_fqdn (3750) | Resolves the FAS FQDN, falling back to the gateway IP | fw_iptables.c:405 | nslookup | a (getaddrinfo, A and AAAA) |
| config_input_fields (3756) | Builds the themespec custom input and hidden fields | themespec entry only | awk | a (items 3/4) |
| get_meshnode_list (3763) | Lists mesh peers | none | mesh11sd | d |
| get_next_preemptive_auth (3769) | Pops one queued pre-emptive auth file | auth.c:1073, 1077 | cat, rm | a (in-memory queue) |
| ipv6_routing (3784) | Saves or restores wan6.proto | init.d stop_service (allow only). "block" was removed in v11 | uci, service | d (init.d call removed too; no migration step) |
| get_quotas_by_mac (3817) | A client's quotas from its cid file or the last shutdown_deauth log line | auth.c:449 | grep, sed | a |

Internal functions with no subcommand of their own go with their callers:

- Logging: write_to_syslog, get_debuglevel. (a)
- Downloads: webget, get_image_file, get_data_file, assign_config_list.
  (a) for the config-list downloads, and the legacy helper keeps
  get_image_file and get_data_file for themespecs.
- Themespec: do_ndsctl, get_theme_environment, get_arguments,
  parse_variables, check_authenticated, encode_custom and auth_log.
  These are the legacy helper's API. The built-in themespecs use the C
  equivalents.
- HTML: default_header, default_footer, busy_page and
  serve_error_message. (a), as page templates (item 11).
- Network: get_client_zone, check_gw_mac, check_gw_ip, dhcp_check,
  normalise_devices and wait_for_interface. (a). The client zone comes
  from apmond when installed, otherwise the gatewayinterface.
- Firewall: fw4_flow_offloading_disable, delete_rule and
  get_dnsmasq_section. (a). The pre-10.x part of delete_rule is dropped.
- Session: check_mhd, nft_get_status, mhd_get_status,
  get_key_from_config and pad_str. (a)
- Crypto and FAS: hmac_sha256 and send_post_data. (a)
- convert_to_la and convert_from_la. (d), since nothing calls them.

## Inventory: other helper scripts

| Script | What it does | Callers | Tools used | Dest |
|---|---|---|---|---|
| libs/dnsconfig.sh | dnsmasq: hostconf (gateway FQDN), cpidconf (DHCP option 114), revert, reload/restart, get_dnsmasq_section, ipset_to_nftset | main.c:227, 249, 372, 509, 550, 568, 582, 983; auth.c:672, 678; fw_iptables.c:527; libopennds.sh:1560 | uci batch (no commit), service dnsmasq, ipset, nft | a. Generic-Linux branches, ipset and ipset_to_nftset: d |
| libs/get_client_interface.sh | Client's local interface, and its mesh peer if there is one | util.c:649 (from http_microhttpd.c:861, 1521, 1671; util.c:1440); libopennds, binauth_log, ndscfg | ip neigh, iw, mesh11sd (optional) | d (slow: runs on every authdir hit, status request and get_client_zone, with a 1 s retry sleep. Replaced by apmond or gatewayinterface, decision 4) |
| libs/client_params.sh | Default statuspath: the CPI status page and the 511 page | http_microhttpd.c:979, 2087 (config->status_path) | ndsctl json/b64decode | a (built-in page, item 11). A custom statuspath runs via c, v12 only |
| libs/download_resources.sh | Download list for the status page | client_params.sh:354 | libopennds download | a |
| libs/authmon.sh | Level 3 FAS poll loop: clear, view, auth list, ack | main.c:835 (start), 217, 808 (kill) | ndsctl, libopennds wget_request or php | a (thread in the daemon, items 7/10) |
| libs/post-request.php | php-cli alternative to wget_request | authmon.sh | php-cli | d (php-cli removed, item 7) |
| libs/ndscfg | /usr/bin wrapper that passes arguments to libopennds.sh | binauth_log.sh, check_reauth_interval.sh; Doc | sh | c (shim onto the `opennds` CLI) |
| binauth/binauth_log.sh | Default BinAuth: binauthlog, authlog, deauth notice to the FAS, quotas to cid | auth.c:361 (argv), http_microhttpd.c:213 (shell string) | ndsctl, libopennds, sed | a (built in) |
| binauth/check_reauth_interval.sh | Enforces reauth_interval (sourced) | binauth_log.sh:286 | grep, awk | a |
| binauth/custombinauth.sh | User hook template (sourced) | binauth_log.sh:303 | | c (kept as an external hook with documented args and output) |
| openwrt/.../fw_include.sh | Adds or removes the fw4 include. offload_off | init.d start, package prerm, libopennds pre_setup | uci (private copy) | d (item 9). The offload_off logic moves to a |
| openwrt/.../restart.sh | fw4 include target: re-adds users_to_router | fw4 on reload | nft, uci | d (replaced by the marker-chain check, item 9) |
| openwrt/.../init.d/opennds | procd service | procd | libopennds users_to_router, ipv6_routing, delete_chains | Stays shell and calls `opennds` CLI commands. The ipv6_routing call is removed |
| PreAuth/theme_*.sh (6), community/themespec (2) | Themespec splash sequences | libopennds `?fas=` | libopennds functions | Out of scope. Run by c |

Out of scope: community/testing, community/local_fas,
resources/build_libmicrohttpd.sh and linux_generic (d with generic
Linux).

## Direct shell-outs already in C

These go in the same phases as the scripts they sit next to:

- `nft` through execute and popen in fw_iptables.c:159, 883, 884, 933,
  952, 990, 1036 and 1092.
- `ip neigh show` at http_microhttpd.c:331.
- `printf | sha256sum` in hash_str at util.c:669 and main.c:675
  (done in phase 1).
- `php -v` and the php-cli encryption at main.c:741-772 and
  http_microhttpd.c:1695-1724 (item 7).
- `dnsmasq --version` at conf.c:167.
- `echo | awk` custom-parameter parsing at conf.c:884-1039.
- `kill $(pgrep ...)` for authmon at main.c:217 and 808.

## Security-sensitive behaviour

These need direct C equivalents and tests that compare the output with
v11 byte for byte:

- **Themespec query handling.** This covers the `?fas=` base64 check,
  percent-decoding, `parse_variables` and `get_theme_environment`. They
  use `eval`, guarded by htmlentityencode. Cid files are sourced with
  `.`, so they are shell code. In C, client data stays in memory. Cid
  files are written only for the legacy helper, with strict quoting.
- **Encoders.** urlencode, urldecode, htmlentityencode and
  htmlentitydecode only cover some characters. The C versions must
  match the legacy behaviour exactly where pages and FAS depend on it.
  The new API (item 10) should use full RFC 3986 encoding.
- **Token and hash handling.** hash_str hashes the token to the hid,
  and auth_log computes rhid = sha256(hid + faskey). The C hash_str
  (util.c:669) builds a shell command from its input, so it is
  injectable and should be fixed first.
- **FAS signing.** hmac_sha256 and wget_request sign over
  `action\ngatewayhash\npayload` with the faskey. The C version must be
  byte-compatible with the existing PHP FAS examples (item 10). The
  faskey must never be logged.
- **Key generation.** generate_key uses `date` and urandom digits. Use
  getrandom() instead. set_key appends to the config through a shell;
  use libuci instead.
- **startdaemon.** It runs a decoded command line through a shell. Drop
  it.
- **Script command lines.** send_post_data and authmon `eval` a command
  line. BinAuth auth_client is run as a shell string
  (http_microhttpd.c:213). Use argv-only spawning.
- **Custom string.** The custom string must be base64 before it is
  passed to auth. The C version must keep that check.
- **Pre-emptive auth queue.** The queue files are trusted input to auth.
  In C it becomes an in-memory queue.
- **Firewall setup.** pre_setup, users_to_router and delete_chains can
  lock users out. Port these last, with router tests.

## Proposed C module layout

This follows the apmond and mesh11sd layout: a `src/lib/` library
linked into the single `opennds` binary.

| File | Contents |
|---|---|
| src/lib/spawn.c | argv-only posix_spawn with optional captured output. Replaces execute and popen, and never uses a shell |
| src/lib/cfg.c | libuci: options and lists, and edits to the dhcp and firewall packages. These edits are saved to the /tmp delta and not committed, keeping the current revert-on-reboot behaviour |
| src/lib/log.c | syslog, debug level, tmpfs and log locations, ndslog, binauthlog and authlog writing |
| src/lib/codec.c | URL and HTML-entity encode/decode (legacy-exact and RFC 3986), base64 |
| src/lib/crypto.h, crypto_mbedtls.c, crypto_openssl.c | SHA-256, HMAC-SHA256, random keys, PBKDF2 and HKDF. One backend file is compiled in (CRYPTO_BACKEND): mbedtls (default) or openssl, as apmond does |
| src/lib/faskey.c | The FAS key: generate, store in UCI, show once, export to a file, rotate, and derive the per-gateway FAS key (decision 2) |
| src/lib/net.c | rtnetlink queries for IPv4 and IPv6: neighbours, route get, default routes, interface address, MAC and up state. Lease lookup and getaddrinfo |
| src/lib/clientif.c | A client's zone: from apmond when installed, otherwise the gatewayinterface |
| src/lib/fw.c | nft: own table, chains, paired IPv4/IPv6 sets, flowtables, client rules, rulesets and counters. Marker check that re-adds users_to_router, the full openNDS ruleset and client rules (item 9, decision 6) |
| src/lib/dns.c | dnsmasq: gateway FQDN, option 114, walled garden and blocklist nftsets (A and AAAA). Logs a warning every 3 checkintervals without dnsmasq-full |
| src/lib/session.c | Client data store, pre-emptive auth queue, auth_restore, per-client quotas, heartbeat and watchdog |
| src/lib/binauth.c | Built-in BinAuth logging, reauth interval and the custom hook |
| src/lib/fasapi.c | authmon thread and signed FAS requests (items 7/10) |
| src/lib/fetch.c | HTTP(S) client on libuclient for downloads and FAS requests |
| src/lib/pages.c | Page templates, the CPI and 511 pages, the built-in themespecs, and language strings (items 3/4/11/15) |
| src/cli.c | `opennds <command>` dispatch (item 12), including `opennds faskey`. It talks to the running daemon over the existing socket |

## Using OpenWrt libraries directly

Dependencies are kept to the minimum: libubox, libubus, libuci,
libblobmsg-json and libuclient, plus libmbedtls or libopenssl for the
variant. apmond 2.x and mesh11sd v8 use the same libraries. apmond and
dnsmasq-full are optional extras, not dependencies.

- **libuci** replaces `uci export | grep | awk`, `uci batch` and
  `set_key`. For the dhcp package it saves the change to the /tmp delta
  and does not commit, which is the current behaviour.
- **libubox** provides uloop, a runqueue for spawned helpers, blobmsg
  and json, avl lists and ustream. ustream is also the base for
  ustream-ssl (item 5).
- **libubus** handles service reloads (dnsmasq, firewall) through
  procd, and the optional apmond queries.
- **libuclient** is the HTTP(S) client. uclient-fetch and wget are no
  longer spawned.
- **rtnetlink** comes from the kernel, so it needs no library. It
  replaces `ip neigh`, `ip route` and `ip addr`, for IPv4 and IPv6.
- **nft** stays a CLI, as in mesh11sd. Rules are applied with
  `nft -f -` batches through spawn.c, and counters are read with
  `nft -j` and parsed with libblobmsg-json.
- `iw`, `ipset`, `systemctl`, `/etc/dnsmasq.conf`, `/etc/hosts` and the
  bash-versus-ash branches all go.

## Phased porting order

Each phase leaves the daemon fully working, so it can be router-tested.
The C side replaces a script call one subcommand at a time, while
libopennds.sh still provides the rest. Each phase handles IPv4 and
IPv6 together.

0. **Groundwork.** Add src/lib, spawn.c, the library links and the two
   package variants (mbedtls and openssl), and a CLI skeleton (item 12)
   with `ndsctl` kept. No behaviour change.
1. **Pure functions and crypto.** codec, crypto in both variants
   (SHA-256, HMAC, random keys), pad_string, log location, tmpfs,
   clean, debuglevel and syslog. Add the FAS key method and
   `opennds faskey`. This fixes the hash_str shell injection.
2. **Config.** get_option_from_config, get_list_from_config and the
   faskey storage, all through libuci. ndsctl.c stops calling the
   script.
3. **Read-only network queries.** gatewaymac, gatewayid, gatewayip,
   clientaddress, get_interface_by_ip, dhcpcheck, resolve_fqdn and the
   status half of gatewayroute. The client zone comes from apmond or
   the gatewayinterface, and get_client_interface.sh is dropped.
4. **Session and logs.** cid write, parse and rmcid, ndsinfo,
   write_log, get_quotas_by_mac, preemptivemac, the pre-emptive queue,
   auth_restore, and the heartbeat and mhdcheck as an in-process
   watchdog. Per-client quotas on restore (parked from v11) are fixed
   here. Cid files are still written for the legacy helper.
5. **BinAuth built in.** binauth_log and check_reauth_interval, the
   custom hook, and send_to_fas_deauthed.
6. **DNS.** dnsconfig.sh and nftset move to dns.c, with paired IPv4
   and IPv6 sets. The ipset fallback and generic-Linux paths are
   dropped. Without dnsmasq-full, a warning is logged.
7. **Pages and languages.** The built-in themespecs (modes 1 and 2),
   the CPI and 511 pages, and the templates, using Webby's approved
   design kit, with the language strings files (items 3, 4, 11 and 15).
   The legacy helper takes over custom themespecs and custom statuspath
   scripts.
8. **FAS.** authmon becomes a daemon thread, with wget_request,
   send_to_fas_custom and fetch.c on libuclient. The FAS side uses the
   derived per-gateway key. post-request.php and php-cli are removed
   (items 7 and 10).
9. **Firewall.** pre_setup, rulesets, client rules, flowtables,
   users_to_router and delete_chains move to fw.c, using item 9's own
   table. The periodic marker check re-adds users_to_router and the
   full ruleset, then client rules from the client list. fw_include.sh
   and restart.sh are removed. This is the highest lockout risk, so it
   comes last and gets the most router testing.
10. **Cleanup.** Remove the libopennds.sh dispatcher and install the
    legacy helper in its place. Add the ndscfg shim and the ndsctl
    wrapper, make the documentation changes below, and test migration
    from v11.

## Status

- **Phase 0 (groundwork): done** (Nov 29 2026, not yet router-tested).
  - src/lib is built as libnds.a and linked into opennds and ndsctl.
    Library headers are included as `lib/name.h` with only `-Isrc`, so
    src/lib/spawn.h cannot hide the system `<spawn.h>`.
  - src/lib/spawn.c: spawn_run, spawn_capture and spawn_pipe (stdin, for
    `nft -f -`), argv only through posix_spawnp, with timeouts and exit
    status. Host tests: `make test`.
  - src/lib/crypto.h with crypto_mbedtls.c and crypto_openssl.c, following
    apmond's one-file-per-backend layout rather than a single crypto.c.
    Phase 0 only has crypto_backend() and crypto_init(). SHA-256, HMAC
    and random keys are phase 1.
  - opennds links libuci, libubox, libubus, libblobmsg-json, libuclient
    and libmbedcrypto or libcrypto. The OpenWrt package has the opennds
    (mbedTLS, default) and opennds-openssl variants; opennds-openssl
    provides opennds, so apk installs only one.
  - src/cli.c holds the client side of the ndsctl socket protocol, moved
    from ndsctl.c. `opennds <command>` (status, json, stop, auth, deauth,
    trust, untrust, debuglevel, b64encode, b64decode, help, version) and
    `ndsctl <command>` run the same code with the same replies and exit
    codes. A first argument that is not an option is a command and never
    starts the daemon. ndsctl is `cli_main("ndsctl", ...)` until the
    phase 10 wrapper. The CLI asks libopennds.sh for the tmpfs and socket
    name through spawn_capture instead of popen.
  - The daemon itself is unchanged.
- **Phase 1 (pure functions and crypto): done** (Nov 29 2026, not yet
  router-tested).
  - Crypto in both backends: SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256,
    HKDF-SHA256 (RFC 5869) and getrandom() keys. crypto_init() runs at
    daemon start, and the sha256sum check is now a SHA-256 self test
    that exits on failure.
  - src/lib/codec.c: the legacy urlencode, urldecode, htmlentityencode
    and htmlentitydecode, byte for byte as libopennds.sh gives them under
    OpenWrt busybox (gawk and mawk differ for `$`), plus RFC 3986, base64
    and pad_string. ndsctl b64encode/b64decode use it.
  - src/lib/log.c: tmpfs mountpoint, log location, clean, the debug
    level for externals (`<tmpfs>/ndsdebuglevel`) and syslog. The daemon
    no longer runs libopennds.sh for debuglevel or clean, and the CLI no
    longer asks it for the tmpfs.
  - hash_str is C (crypto_sha256_hex). The shell command it built from
    its input is gone, and it no longer logs its input (rhid input holds
    the faskey). The authmon gatewayname digest uses it too.
  - The authentication mark is padded in C.
  - src/lib/faskey.c and `opennds faskey show|export|rotate|derive`
    (decision 2). The key is 32 getrandom() bytes as 64 lowercase hex,
    the v11 format. The daemon generates a missing key in C. It is never
    logged: the faskey option is masked at debuglevel 2 and 3, the SSL
    provider messages no longer print it, and the FAS level 2 php call
    gets it on stdin as base64 through spawn_pipe instead of a logged
    popen shell line.
  - FAS signing stays v11-compatible. The test vectors are generated
    from PHP hash_hmac (the FAS examples' check), the v11 hmac_sha256
    under bash and busybox ash, and Python; they all agree except for an
    empty payload, where the v11 shell drops the trailing newline and
    never matched PHP. The C code follows PHP.
  - The derived per-gateway key is PBKDF2 (salt "opennds/12 faskey
    pbkdf2", 50000 iterations) then HKDF (salt "opennds/12 faskey salt",
    info "opennds/12 fas " + gatewayhash). The FAS side starts using it
    in phase 8.
  - The key is stored through libuci (cfg_commit_option, decision 1
    on phase 1), committing only the faskey option. src/lib/cfg.c reads
    options through libuci. `show` works once per key, using
    /etc/opennds/faskey.shown; rotate removes it. rotate asks for
    confirmation (`--yes` for scripts).
  - New CLI commands for scripts: tmpfs, syslog, urlencode, urldecode,
    htmlentityencode and htmlentitydecode.
  - `make test` covers spawn, codec, log, crypto and faskey; with
    `TEST_UCI=1` (tests/run-sdk-tests.sh) also cfg through libuci.
  - libopennds.sh is unchanged. Its own subcommands (hash_str, tmpfs,
    clean, debuglevel, syslog, generate_key, set_key) still work for
    scripts until phase 10.

- **Phase 2 (config): done** (Nov 29 2026, not yet router-tested).
  - src/lib/cfg.c: cfg_legacy_option and cfg_legacy_list give what the
    libopennds.sh get_option_from_config and get_list_from_config
    subcommands give (urlencoded, lists space or newline separated),
    through libuci with pending changes read as `uci export` reads them.
    The test vectors come from the v11 shell functions run under busybox
    ash with the OpenWrt uci CLI.
  - The daemon reads every option and list through them, including the
    walled garden and block list reads, so it no longer starts a shell
    per option. An unset option or an unreadable config gives the
    default, as before; the read error is logged.
  - ndsctl reads ndsctlsocket through libuci and links libuci and
    libubox. The CLI no longer starts libopennds.sh at all.
  - `opennds get_option_from_config <option>` and `opennds
    get_list_from_config <list> [newline]` print what the v11 subcommands
    print (49 reads compared, all equal), for scripts and the phase 10
    ndscfg shim.
  - The faskey is stored with cfg_commit_option (done in phase 1, Rob's
    decision 1 on phase 1).
  - Not copied from v11, on purpose: options are read from the first
    `opennds` section only (v11 joined every section); a value with a
    single quote is not cut at the quote; an option name is no longer
    matched as a word inside another line (`grep -w`); a plain option
    read as a list still gives nothing, as in v11.
  - libopennds.sh keeps its get_option_from_config and
    get_list_from_config subcommands for scripts until phase 10.

- **Phase 3 (read-only network queries): done** (Nov 29 2026, not yet
  router-tested).
  - src/lib/net.c, through rtnetlink, sysfs, ioctl, getifaddrs and
    getaddrinfo, for IPv4 and IPv6: interface mac, up, NOARP, wireless
    and addresses; neighbours; route get; default routes (multipath and
    IPv6 source-specific too); DHCP leases; name lookup; and the
    upstream status that gatewayroute printed.
  - The daemon no longer runs libopennds.sh for gatewayip, gatewaymac,
    gatewayid, clientaddress, get_interface_by_ip, dhcpcheck,
    resolve_fqdn or the status half of gatewayroute. The replies are
    the same strings (the gateway mac still has no colons). iw is no
    longer used: a wireless gatewayinterface is seen in sysfs.
  - The upstream status covers IPv6 default routes, after the IPv4
    ones, and reads PPPoE (no gateway, NOARP) and multipath default
    routes correctly. ping is still run (argv only) when the neighbour
    table does not tell.
  - The flowtables stay in libopennds.sh until phase 9, as the
    update_flowtables function behind the new gatewayroute_flowtables
    subcommand, which gets the status from the daemon.
  - src/lib/clientif.c: the client zone (clientif) comes from apmond's
    ubus `clients` call when apmond runs on this node, otherwise it is
    the gatewayinterface. get_client_interface.sh is removed; `opennds
    clientif <mac>` replaces it for libopennds.sh, binauth_log.sh and
    `ndscfg get_client_interface`. Option fast_client_scan has no
    effect any more (documentation in phase 10).
  - Still IPv4 only on purpose, until the firewall handles IPv6 clients
    (phase 9): a client looked up by mac (pre-emptive auth) comes from
    the IPv4 neighbour table, and fasremotefqdn resolves to IPv4.
    (Later: the client record gained its IPv6 addresses in the IPv6
    rework; fasremotefqdn resolves to both families since phase 9.)
  - Tests: tests/test_net runs in new network and mount namespaces with
    a test network (`TEST_NET=1`, on in tests/run-sdk-tests.sh).

- **Phase 4 (session data and logs): done** (Nov 30 2026, not yet
  router-tested).
  - src/lib/log.c: log_write replaces the write_log function. It checks
    that the log location is a mountpoint before it creates anything,
    locks the file while it writes, keeps the newest max_log_entries
    lines and keeps the v11 free space rule. A log name with a `/` is
    refused. The daemon writes ndslog.log itself; `opennds write_log`
    is there for scripts, and the library's write_log function calls
    it.
  - The daemon's default log_mountpoint is now the tmpfs, as the
    scripts already had it (it was /tmp in the daemon).
  - src/lib/session.c: cid files and ndsinfo (write, parse, remove),
    the heartbeat, get_quotas_by_mac, the preemptivemac list, the
    pre-emptive queue (in memory), the saved session file, and the MHD
    and nftables checks of the watchdog.
  - Cid files and ndsinfo are written in C. Every value is in single
    quotes, so a value with `$()`, backticks, quotes or a newline stays
    plain text when a script sources the file. A cid file is removed
    when its client leaves the list.
  - Pre-emptive auth: the daemon reads the preemptivemac list every
    checkinterval and authenticates the clients itself, from an
    in-memory queue. The preemptive_auth directory of queue files is
    gone.
  - auth_restore (the v11 parked item): the daemon keeps
    `<log location>/sessions`, one line per authenticated client with
    its session end, its own rates, the quota it has left and its
    custom string. It is written when a client is authenticated or
    removed, every checkinterval, and at shutdown before the shutdown
    deauths. At start, each saved client gets back exactly the time,
    rates, quota left and custom string it had. A client with less
    than a minute left, or with a used-up quota, is not restored. If
    there is no sessions file (the first start after an upgrade), the
    v11 authlog is used, with the v11 global rates and quotas. Restore
    no longer depends on binauth_log.sh being the BinAuth script.
  - Watchdog: the client check thread writes the heartbeat, checks
    /mhdstatus (4 tries) and the nftables ruleset (4 tries) itself. A
    missing ruleset still restarts openNDS through
    /etc/init.d/opennds, in the background. `opennds check_heartbeat`
    replaces the library function, and the start-up check is in C.
    The heartbeat file is removed at a clean shutdown, so a restart
    no longer has to wait for it to go stale.
  - libopennds.sh: write_log calls the daemon; check_heartbeat calls
    `opennds check_heartbeat`; auth_restore and get_next_preemptive_auth
    do nothing; `preemptivemac <mac>` uses `ndsctl auth`. mhdcheck and
    get_quotas_by_mac are kept for scripts until phase 10.
  - Tests: tests/test_session (cid files sourced by sh, quotas,
    preemptivemac, queue, session file, authlog, MHD check against a
    test server, nft check with a test nft), and write_log in
    tests/test_log. A run of the daemon in test namespaces checked
    pre-emptive auth, ndsctl auth with own limits, the sessions file,
    restore after a restart with per-client values, the authlog
    fallback, a deauthed client not being saved, the watchdog and the
    library shims.

- **Phase 5 (BinAuth built in): done** (Nov 30 2026, not yet
  router-tested).
  - src/lib/binauth.c does what binauth_log.sh and
    check_reauth_interval.sh did: the same binauthlog and authlog lines,
    the client data and client_zone in the log line, the reauth_interval
    check (read from the config each time), and the five numbers for the
    client. binauth_log.sh and check_reauth_interval.sh are removed.
  - The custom hook (option custombinauth) is still a shell script, run
    with /bin/sh in a shell of its own. It gets the BinAuth arguments as
    $1 and on, the variables binauth_log.sh gave it (as environment
    variables) and the client data file's variables, and the functions
    write_to_syslog and write_log. What it prints is thrown away; the
    daemon reads exitlevel, the five numbers and loginfo after it ends.
    `exit 1` still refuses. It is stopped after 60 seconds and then
    ignored.
  - BinAuth auth_client is no longer run as a shell command line: its
    arguments are passed as they are.
  - send_to_fas_deauthed: the daemon runs it itself (libopennds.sh, in
    the background, argv only) for each deauth when fas_secure_enabled
    is 3. The sending itself moves to C with the FAS code in phase 8.
  - A BinAuth program set with the undocumented binauth_deprecated
    option is still run as before, with the same arguments.
  - Tests: tests/test_binauth (log lines byte for byte, authlog, client
    data, zone, reauth_interval, the hook: numbers, refusal, exit codes,
    timeout, a custom string that would run commands in a shell), and a
    run of the daemon with a client in its own network namespace: web
    login (auth_client, client_auth) with numbers set by the hook, a
    refusal by the hook, a refusal by reauth_interval, and the phase 4
    run again with the same results.
  - The three phase 4 choices waiting for Rob are each one line:
    SESSION_RESTORE_OWN_CUSTOM in src/lib/session.h,
    SAVE_SESSIONS_EACH_CHECK in src/auth.c, and set_value in
    src/lib/session.c for the quoting (the reader takes both forms).

- **Phase 6 (DNS): done** (Nov 30 2026, not yet router-tested).
  - src/lib/dns.c does what dnsconfig.sh and the nftset function of
    libopennds.sh did: the gateway FQDN address entry, DHCP option 114,
    reverting the dhcp config (not when mesh11sd is installed), and
    reloading or restarting dnsmasq (/etc/init.d/dnsmasq, argv only).
    dhcp changes are still pending changes in /tmp/.uci, never
    committed. dnsconfig.sh, `libopennds.sh nftset`, get_dnsmasq_section
    and ipset_to_nftset are removed, with the ipset and generic Linux
    paths.
  - The walled garden and the block list each have two sets: walledgarden
    and blocklist for IPv4 (names as v11), walledgarden6 and blocklist6
    for IPv6, 128 addresses each. The dhcp section nds_<name> names both
    sets, so dnsmasq-full adds A and AAAA answers. The sets and their
    rules go to nft as one batch (`nft -f -`).
  - Without dnsmasq-full nothing is set up for the lists. If either list
    is set, a warning is logged on the first check and then every 3
    checkintervals (DNS_WARN_EVERY_CHECKS in src/lib/dns.h). An empty
    list sets up nothing.
  - FQDNs may hold only letters, digits, '.', '-', '_' and '*'; ports
    must be a number from 1 to 65535 or a range. Other entries are
    ignored and logged.
  - Only option 114 entries are replaced; v11 removed every
    dhcp_option_force entry containing "114" (eg 3,192.168.114.1).
    The dnsmasq section's own ipset list is no longer cleared.
  - Fixed on the way: at shutdown the client check could authenticate
    the preemptivemac clients again after they had been deauthenticated
    (a second preemptive_auth line in binauthlog). It now skips them
    once a stop has been requested.
  - Tests: tests/test_dns (dnsmasq-full detection, section and zone
    lookup, gateway FQDN, option 114, revert, mesh11sd, the nft batch,
    the dhcp sections, bad entries, nft failure, the config file not
    changed), and runs of the daemon with and without dnsmasq-full
    (stub nft, dnsmasq and init script), plus the phase 4 and 5 runs
    again with the same results.

- **Phase 7 (pages and languages): done** (Nov 30 2026, not yet
  router-tested).
  - src/lib/pages.c is a C copy of the design kit's tools/render.py:
    strings files, escaping, the FSI/PDI marks, the terms markup, the
    language list and the language choice. tests/test_pages checks it
    against the kit's previews byte for byte (all 60 and the fallback
    terms page, with PAGES_PREVIEWS set to the kit's previews folder).
  - src/portal.c makes the pages: welcome (mode 1, and mode 0 without
    FAS), login (mode 2), terms of service, a wait page after login, an
    error page, the status page and the 511 page. themespec1 and
    themespec2 are gone; mode 3 still runs its themespec as before.
  - Languages: en de fr es it nl pt pl ar zh-Hans. A no-JS selector on
    every page; the choice is kept per client (t_client.lang) until the
    client record goes, eg at log out. Options language (default en)
    and list languages (default all installed). A configured language
    that is not offered falls back to en.
  - Terms of service: /etc/opennds/terms/<code>.txt first, then the
    shipped terms, then English with a notice. Options terms_operator,
    terms_email and terms_retention. The core package has en only; the
    other nine are in the new package opennds-terms-translations.
  - statuspath defaults to empty, meaning the built-in status and 511
    pages. The old /usr/lib/opennds/client_params.sh path also means
    built-in. Any other script runs as before. client_params.sh is not
    installed any more; it is in community/statuspath.
  - The fas value in a login link must decode to the asking client's
    hid, or the 511 page is shown. Logins go to BinAuth as ndsctl_auth,
    so the custom hook can refuse them (then the error page is shown).
  - Mode 2 log line: "user-email-login, user=..., email=...,
    status=authenticated|failed, mac, ip, client_type, ua" in ndslog.
    Mode 1: "click-to-continue, status=..., ...".
  - The kit's splash.css replaces the old one; the old one is kept as
    splash-v11.css and the legacy themespecs point at it. logo.png and
    favicon.png are new conffiles.
  - Kit changes: no password field on login.html; status.html shows
    "No limit" and hides the meter with no quota. Two new strings
    (status.data_total, status.no_limit) need a native speaker's check
    in the nine other languages.
  - Tests: tests/test_pages (unit tests and previews, clean under ASan),
    and a run of the daemon with a client in its own network namespace:
    mode 1 welcome, language choice, Arabic, terms, a made-up fas (511
    in the remembered language), Continue, wait page and its Refresh,
    status page, log out, 511 page and /login; mode 2 fields, a missing
    email, a refusal by the custom hook (error page), a login, the
    status page with no limits; a custom statuspath script for status
    and 511. The phase 4, 5 and 6 runs again with the same results.

- **Phase 8 (FAS): done** (Nov 30 2026, not yet router-tested).
  - No php-cli, authmon.sh or post-request.php on the router any more.
    The daemon encrypts the level 2/3 query itself (src/lib/fasapi.c,
    AES-256-CBC in src/lib/crypto*.c), with the same bytes as the v11
    php-cli call, so the PHP examples decrypt it unchanged.
  - src/fas.c is a thread that does what authmon.sh did at levels 3
    and 4: "clear" at start, then every nat_traversal_poll_interval
    (default 5, 1 to 59) "view" for the list, up to 4 logins through
    the ndsctl auth path, and the acknowledgement. Level 3 sends POST
    forms (as post-request.php), level 4 GET queries (as wget_request);
    fas-aes-https.php reads $_POST and fas-hid-https.php $_GET.
  - HTTP and HTTPS go through src/lib/fetch.c on libuclient, already a
    dependency (libustream-ssl and ca-bundle for https, as v11).
  - Deauth notices and "opennds send_to_fas_custom|send_to_fas_deauthed"
    are queued for the thread; on stop the queue is sent for up to about
    5 s. libopennds.sh send_to_fas_* call the opennds command.
    hmac_sha256, wget_request and send_post_data are gone.
  - Opt-in option faskey_derived uses the "opennds faskey derive
    <gateway hash>" key with the FAS; "opennds status" shows the hash.
  - New docs page fas_api.rst: the whole FAS exchange, language-neutral.
  - Tests: tests/test_fasapi (values made by PHP: encryption, the
    signed bodies, the client list) and tests/test_fetch (a local
    server: POST, GET, 404, long reply, reply ending at close, short
    reply, timeout, closed port), both crypto backends. A daemon run
    with the PHP examples on php -S (box only) and an https front with
    a test CA: levels 0 to 4 log a client in, the gateway hash, deauthed
    and custom notices (opennds and libopennds.sh), the derived key, a
    wrong FAS key (refused), a deauth at shutdown, and a FAS that is
    down (logged once). The phase 4 to 7 runs again with the same
    results.

- **Phase 9 (firewall): done** (Nov 30 2026, not yet router-tested).
  - src/lib/fw.c builds every rule in one table of openNDS's own,
    `inet opennds`, through `nft -f -` batches. There is no fw4 include
    or hook any more: fw_include.sh and restart.sh are gone, and so is
    the fwhook_enabled option. The only rule outside the table is
    users_to_router, at the top of the fw4 input chain of the gateway
    interface (comment "!opennds: users_to_router").
  - The table: an empty marker chain ndsMARK; base chains ndsPRE,
    ndsPOST, ndsNAT, ndsINP, ndsFWD, nds_allow_INP and nds_allow_FWD;
    regular chains ndsTRU, ndsOUT, ndsINC, ndsDLR, ndsULR, ndsRDR,
    ndsNET, ndsRTR, ndsAUT, nds_ft_INC and nds_ft_OUT; sets ndsftSKIP,
    ndsftSKIP6 and ndsAUTH6, the walled garden and block list sets; one
    flowtable, ndsft. The three rulesets are parsed in C; rules that are
    not valid are logged and left out.
  - Clients get their rules by address family, so IPv6 clients are
    counted, limited and offloaded too. fasremotefqdn is resolved to
    IPv4 and IPv6, and the FAS rules are made for both.
  - A thread checks every 5 seconds. If the table has gone (deleted, or
    the whole ruleset flushed), it builds it again, with the walled
    garden and block list sets and users_to_router, then puts back the
    rules of every authenticated client from the client list, with
    their counters and rate limits. If only users_to_router has gone
    (a fw4 reload), it puts that back. fw4 is never stopped, restarted
    or flushed. The watchdog no longer restarts openNDS for a missing
    ruleset.
  - fw4 flow offloading is switched off through libuci (only those two
    options committed); fw4 is reloaded only if it is running.
  - At start openNDS removes v11 leftovers: the nds_filter, nds_mangle
    and nds_nat tables, and the firewall include section `opennds` if
    it still points to restart.sh (only that section is committed).
  - New command `opennds fw_cleanup`, used by the init script after the
    daemon stops and by the package removal script.
  - libopennds.sh: create_client_ruleset, gatewayroute_flowtables,
    users_to_router, pre_setup, delete_chains, delete_client_rule and
    replace_client_rule are removed, with their functions. gatewayroute
    no longer touches the flowtables. The init script no longer calls
    libopennds.sh, and the ipv6_routing call is gone (decision 10).
  - Finding a client by mac is dual-stack (decision 2 on phase 3): IPv4
    first, then a global IPv6 entry that answers.
  - Docs: debug.rst (the firewall rules, the check, cleanup),
    config_access.rst, config.rst, libraries.rst and traffic.rst.
  - Tests: tests/test_fw (the nft text, and with the real nft in a
    network namespace: the whole ruleset, clients, counters, trust,
    users_to_router, v11 tables), test_cfg (deleting the include
    section), test_net (an IPv6-only client). A daemon run with the real
    nft, a stand-in fw4 and a client in its own namespace: the portal
    redirect, users_to_router, counters, the table deleted, fw4
    reloaded, the ruleset flushed (all put back, the client still
    logged in), deauth, stop, fw_cleanup, the v11 leftovers. The phase
    4 to 8 runs again with the same results. Flowtables cannot be
    loaded into the box kernel, so they are checked as nft text only.

- **Follow-ups to Rob's answers (Nov 30 2026), done:**
  - Welcome page after a built-in login (welcome.html), with a Continue
    link to the page first asked for.
  - "More details" summary on the status page.
  - Branding options brand_logo, brand_banner, brand_text, brand_link
    and brand_link_text. The terms_* and brand_* options are read as
    they are (they were url encoded before).
  - The language choice is remembered by MAC (last 256 devices, until
    a restart), so it lasts across a log out and a new login.
  - The v11 example themespec scripts moved to
    community/themespec/theme_v11_examples.
  - libuclient and Content-Length: not possible. libuclient
    (uclient-http.c, version 2026.06.07) always sends
    "Transfer-Encoding: chunked" for a request with a body and has no
    way to send Content-Length instead; adding a Content-Length header
    by hand would give both, which HTTP/1.1 forbids. POST bodies stay
    chunked (php -S, Apache and nginx accept them). It would need a
    change to libuclient itself.
  - wget_request: already removed in phase 8.
  - download_resources.sh ported to C: `opennds download [refresh]`
    (src/lib/remotes.c, fetch_to_file in src/lib/fetch.c).
  - fast_client_scan removed from the docs and the default config (the
    daemon never read it in v12).
  - The firewall check stays one constant (FW_CHECK_SECONDS in fw_iptables.c, 5 s).
  - IPv6: done after Rob's decision (t260u), see notes/v12-ipv6-plan.md.
    One client record per MAC with IPv4 and up to 8 IPv6 addresses,
    per client named counters and limits shared by both families, the
    portal on the gateway IPv6 address and the IPv6 redirect.

- **Phase 10 (cleanup): done** (Nov 30 2026, not yet router-tested).
  - The daemon runs libopennds.sh only for login_option 3; it must
    exist only then. is_nodog is a C check; the custom FAS list checks
    (echo | awk through popen) are codec_pair_ok(); startdaemon and
    stopdaemon are gone.
  - libopennds.sh is the legacy helper: the dropped subcommands (and
    set_key, which piped the key into a shell) fail with a message; the
    themespec functions are thin calls to the opennds command, and
    get_option_from_config/get_list_from_config no longer eval values.
  - ndscfg is the shim (get_client_interface -> opennds clientif, the
    rest through the helper); ndsctl was already the wrapper (cli.c).
  - Migration: runtime test p13 starts from a v11 style config (mode 3
    themespec, fast_client_scan, custom parameters) and logs a client
    in through the themespec, with busybox ash.
  - Left: the remaining internal subcommands of the helper (gatewayroute,
    clientaddress, dhcpcheck, mhdcheck and so on) still work as v11
    scripts and were not ported; the vector generators in tests/vectors
    read the v11 functions and need the v11 libopennds.sh to rerun.

## Interface kept for legacy themespecs and FAS

- **Legacy themespec helper.** It keeps the name
  /usr/lib/opennds/libopennds.sh. It is documented as deprecated, kept
  for legacy compatibility, and due to be removed in a later version.
  It is the one remaining shell piece. The daemon runs it with the same
  arguments as now (`'?fas=<b64>' <ua> <mode> <themespecpath>`). It
  sets the same variables (ndsparamlist, fasvarlist and the custom input
  fields) and provides the functions themespecs use: encode_custom,
  auth_log, write_log, configure_log_location, get_option_from_config,
  get_image_file, get_data_file, the url and html encode/decode
  functions, and default header and footer. Each one is a thin call to
  an `opennds` CLI command. It reads the ndsinfo and cid files the
  daemon still writes in legacy mode. It is used only for login_option
  3 with a user themespec, or a custom statuspath (v12 only).
- **ndscfg.** Kept as a shim. It maps the documented subcommands in
  libraries.rst onto `opennds` CLI commands. The dropped ones return an
  error that says so.
- **ndsctl.** A thin wrapper onto `opennds` (item 12), so existing
  scripts keep working.
- **BinAuth.** The argv contract stays the same: method, mac,
  incoming, outgoing, session start, session end, token and custom.
  Output is the five quota numbers, and the exit code means allow or
  deny. This holds for a custom binauth or custombinauth hook.
- **FAS level 3 (v11-compatible mode, item 10).** The same POST fields
  (auth_get, gatewayhash, payload, authmac), the same HMAC input, the
  same auth-list format and the same ack. The PHP examples then work
  unchanged.

## Documentation changes for v12

These go into the v12 documentation rewrite:

- **Dropped subcommands.** startdaemon, stopdaemon, daemon_auth,
  daemon_deauth, ipt_to_nft, is_nodog, get_meshnode_list and
  ipv6_routing are removed. The libraries.rst entries for startdaemon,
  stopdaemon and daemon_deauth go with them.
- **Dropped files.** get_client_interface.sh, post-request.php,
  fw_include.sh and restart.sh are removed. The ndscfg
  `get_client_interface` command stays and runs `opennds clientif`
  (decision 4 on phase 3).
- **libopennds.sh** is described as a deprecated legacy helper for
  custom themespecs and custom statuspath scripts.
- **statuspath.** Custom status-page scripts are supported for v12 only.
- **dnsmasq-full** is optional. It is needed only for automated
  walledgarden and blocklist FQDN lists.
- **ndsctl** becomes a wrapper for `opennds` commands, and
  `opennds faskey` is documented.

## Decisions (Rob, Nov 29 2026)

1. **Dependencies.** Keep them to a minimum. libubox, libubus, libuci
   and libblobmsg-json are fine; apmond 2.x and mesh11sd v8 use the
   same.
2. **Crypto and FAS key.** The mbedtls and openssl variants start in
   phase 1, for SHA-256, HMAC and random keys. openNDS generates a
   strong random FAS key and keeps it in UCI. The `opennds faskey`
   command shows it once, exports it to a file, and rotates it. The FAS
   side uses a per-gateway key derived from it (PBKDF2 then HKDF, as
   apmond does). The key is never sent unencrypted over the network and
   never logged.
3. **HTTP client.** Link libuclient. uclient-fetch is no longer
   spawned.
4. **Client zone.** It comes from apmond if installed (optional, not a
   dependency), otherwise the gatewayinterface. get_client_interface.sh
   and iw discovery are dropped. v11 calls the script on every authdir
   hit, status request and get_client_zone, with a 1 s retry sleep,
   which is slow.
5. **dnsmasq-full** is an optional extra, and the ipset fallback is
   dropped. Without dnsmasq-full, the walledgarden and blocklist FQDN
   lists are not automated, and a clear warning is logged every 3
   checkintervals. Walled garden and blocklist support IPv4 and IPv6
   (paired nft sets, A and AAAA records).
6. **users_to_router** is vital, because default fw4 otherwise breaks
   the portal redirect. The periodic marker check re-adds it, plus the
   full openNDS ruleset, if missing. Client rules are then re-added from
   the client list, because fw4 can clear the whole nft ruleset. There
   is still no fw4 include or hook.
7. **Legacy helper.** It keeps the name libopennds.sh. It is documented
   as deprecated, kept for legacy compatibility, and to be removed in a
   later version.
8. **Dropped subcommands.** The 8 redundant subcommands are dropped and
   listed under the documentation changes above, including those in
   libraries.rst.
9. **Custom statuspath** stays, via the legacy helper, for v12 only.
   Language support moves into the shared page design for all
   user-facing pages (requirement 15). There is one strings file per
   language (key=value), and the language is chosen by a UCI option
   (Accept-Language later). The C page generator fills the strings in,
   with UTF-8 and RTL support. Webby is designing it with the design
   kit Rob has approved.
10. **IPv6.** Full IPv4/IPv6 compatibility from the start.
    `ipv6_routing allow` is dropped now, with no migration step.

## Decisions on phase 1 (Rob, Nov 29 2026)

1. **FAS key storage.** The key is stored through libuci (set and
   commit), as v11 stored it with uci. Losing the config comments is
   accepted, because any uci change by the user removes them anyway.
   Other pending changes to the package are not committed with it.
2. **Key derivation.** 50000 PBKDF2 rounds and the fixed salts stay.
   About a second on a slow router goes unnoticed.
3. **`opennds faskey rotate`** asks y/N on a terminal and explains that
   any FAS using the old key stops working until it is updated. `--yes`
   is for scripts. Without a terminal and without `--yes` it refuses.
4. **ndsctl base64.** The two v11 bug fixes stay.
5. **Version.** The bump to 12.0.0 is left for the release step.

## Decisions on phase 2 (Rob, Nov 29 2026)

1. The daemon, the opennds CLI and ndsctl all read the socket name
   from `ndsctlsocket`, the documented option, relative to the tmpfs
   mountpoint. The daemon's undocumented `ndsctl_sock` is no longer
   read.
2. The v11 reading quirks are not copied: options come from the first
   `opennds` section only, values are not cut at a single quote, and an
   option name is not matched inside another line.
3. A list read one value per line returns values containing quotes as
   they are (the v11 shell aborted on them).
4. An unreadable config gives the defaults and a logged error.

## Decisions on phase 3 (Rob, Nov 30 2026)

1. clientif keeps the three-part form with apmond: the openNDS
   interface, the access point's mac and that access point's Wi-Fi
   interface (or bridge port for a wired client).
2. Finding a client by mac and resolving fasremotefqdn become
   dual-stack in phase 9, together with the firewall.
3. fast_client_scan is removed from the documentation and the default
   config in phase 10.
4. `ndscfg get_client_interface` is kept (it runs `opennds clientif`).
5. An IPv4 default route on the gateway interface still stops the
   daemon; IPv6 default routes there are ignored.

## Decisions on phases 4 to 9 (Rob, Nov 30 2026)

The questions on phases 4 to 9 below are kept for the record. Rob's
answers to questions 1 to 25 (phases 4 to 8), then 26 to 32 (the
firewall, numbered as Rob answered them). Where a phase 4 to 8
question is not mentioned, the proposal stands.

Logs and storage (phase 4)

- **log_mountpoint on flash.** openNDS checks that log_mountpoint is a
   mount point of its own: it must not have the same device (st_dev) as
   / or, where it exists, /overlay. A tmpfs or a USB stick passes. If
   the check fails, openNDS logs dire warnings (repeated every 3
   checkintervals) and uses /tmp instead. The sessions file is then
   never written to flash every checkinterval.
- **openNDS has its own log file**, as mesh11sd and apmond do:
   `<log_mountpoint>/opennds/opennds_log.log`. `max_log_entries`
   (default 500) limits it; the file is trimmed in place. A line is
   skipped when free space is low. Repeated lines are suppressed. Errors
   and notices go to syslog and the file; info and debug go to the file
   only. Commands: `opennds read_log [-f]`, `opennds write_log` and
   `opennds write_to_syslog`; the custom BinAuth script gets the last
   two.
- The other phase 4 proposals stand: a restored client keeps its own
   custom string, and cid files and ndsinfo use single quotes.

BinAuth (phase 5)

- The custom script keeps write_to_syslog and write_log (the new
   commands); that is enough.
- A custom script that runs for more than 60 seconds is stopped, and
   the client is **refused**.
- sessiontimeout from the custom script stays in minutes everywhere.
- Refused logins are not written to authlog.
- The undocumented binauth_deprecated option is removed.

DNS (phase 6)

- The walled garden and block list sets hold up to 1024 entries each.
- The dnsmasq-full warning is logged only when walledgarden_fqdn_list
  or blocklist_fqdn_list is set, and repeated every 3
  checkintervals.
- The IPv6 set names walledgarden6 and blocklist6 stay.

Pages (phase 7)

- The forms keep using GET. POST for forms is noted as future work.
- The welcome page after login comes back.
- The "advanced" details come back as a short, readable summary on
  the status page.
- Placeholder branding options for the built-in pages: a logo, a
  banner image, a line of text and a link.
- Remembering the visitor's language across a credential login is
  nice to have.
- The "email" field name stays.
- The old click-to-continue and email-login themespec scripts move
  to community.
- The two new translated strings wait for a native speaker's check.

FAS (phase 8)

- faskey_derived is removed altogether (see the enrolment decisions,
  E10).
- Level 3 keeps POST and level 4 keeps GET. All-POST is future work.
- If libuclient can send a Content-Length instead of chunks, it
  should.
- The %2B %2F %3D encoding in the redirect stays.
- wget_request is dropped.
- download_resources.sh is ported to C (fetch.c). send_to_fas_custom
  returning "Queued for the FAS." stays. fast_client_scan is removed.

Firewall (phase 9)

26. "from port" matching the destination port is accepted: the v11
    source port match was a bug.
27. "allow tcp" with no port allows only tcp.
28. openNDS adds the users_to_router rule for a local FAS (on the
    router, on another port) by itself.
    Later the same day Rob chose option A for apmond as well: when
    apmond is installed and enabled (/etc/init.d/apmond enabled and
    apmond.setup.enabled is not 0), openNDS allows tcp to
    apmond.setup.port (default 2468, 1 to 65535) on the router, IPv4
    and IPv6, before the reject. These automatic rules live in their
    own chain (ndsRTA) and are checked every checkinterval, so the rule
    is added or removed when apmond changes. ICMPv6 neighbour discovery
    (NS/NA, RS/RA, DAD) is always allowed for clients that are not
    logged in, and never redirected.
29. The firewall check thread stays at 5 seconds, separate from
    checkinterval (one small nft call each time). Rob asked whether the
    check is done every checkinterval; it is not, and keeping 5 seconds
    is recommended, so it stays one constant that is easy to change
    until Rob gives his final word.
30. Preauthenticated rules after the trusted and authenticated checks:
    OK.
31. nftables is added to DEPENDS. The docs warn that adding iptables
    rules alongside breaks things quickly.
32. Full IPv4/IPv6 operation now: the portal web server also listens on
    IPv6, IPv6 clients are redirected to the portal, and the router's
    IPv6 address on the gateway interface is used in the portal address
    for them. If a part of this turns out to be very hard, stop and
    report first.

## Decisions on FAS enrolment (Rob, Nov 30 2026)

E1 to E12, recorded in full in notes/v12-fas-enrolment-design.md
(section 0): the FAS makes the master key itself; the waiting page says
"Portal configuration pending. If this persists, please inform a
responsible person."; a hand-set faskey is ignored with fas_enrol on;
8-digit pairing code; disabling logs the router's clients out;
re-approval gives a fresh key (a generation counter on the FAS); a
refused router re-requests by itself after 1 hour; the disable notice
rides on the level 3/4 polls, with a light check every 15 minutes at
levels 1 and 2; emailed one-time code for the admin login;
`opennds faskey derive` and faskey_derived are removed; the gateway
hash is always added in clear to the redirect; the enrolment url
defaults to the FAS url.

## Questions on phase 4 (for Rob)

1. A restored client now gets back its own custom string. v11 gave it
   the custom string "auth_restore" (base64 YXV0aF9yZXN0b3Jl) instead,
   so a BinAuth script could see that it was a restore. Keep the
   client's own string (proposed), or go back to "auth_restore"?
2. The sessions file is rewritten every checkinterval while clients
   are authenticated. On the tmpfs (the default) that costs nothing.
   If log_mountpoint is a USB stick or flash, that is a write every
   checkinterval (15 seconds by default). Is that acceptable, or
   should it then only be written on auth, deauth and shutdown?
3. Cid files and ndsinfo now hold every value in single quotes
   (name='value'), not double quotes, so they are safe to source.
   Scripts that source them see the same values. Scripts that read
   them as text with their own parsing would see the new quotes. OK?

## Questions on phase 5 (for Rob)

1. The custom binauth script now runs in a shell of its own, not inside
   binauth_log.sh. It gets the same variables and arguments, and
   write_to_syslog and write_log, but not the other functions that were
   inside binauth_log.sh (get_client_zone, urlencode,
   configure_log_location). Is that enough?
2. A custom binauth script that runs for more than 60 seconds is
   stopped and ignored (the client is let in with the values it had).
   v11 waited for ever. Is 60 seconds right, and should a stopped script
   let the client in or refuse it?
3. With the built-in BinAuth, sessiontimeout set by the custom script at
   auth_client is taken as minutes, as everywhere else. v11 took that one
   value as seconds (a v11 bug that made a 30 minute session 30 seconds
   at web login). OK?
4. A refused login is no longer written to authlog. v11 wrote it, so a
   refused client could be let back in after a restart. OK?
5. Should the undocumented binauth_deprecated option (to run your own
   BinAuth program instead of the built-in one) be kept, or removed?

## Questions on phase 6 (for Rob)

1. Each set holds up to 128 addresses, as in v11 (now 128 for IPv4 and
   128 for IPv6). Big sites with many servers can fill a set, and then
   new addresses are not added. Keep 128, or make it bigger (eg 1024)?
   It is DNS_SET_SIZE in src/lib/dns.h.
2. The warning about dnsmasq-full is only logged when
   walledgarden_fqdn_list or blocklist_fqdn_list is set. OK?
3. The IPv6 sets are called walledgarden6 and blocklist6. OK?

## Questions on phase 7 (for Rob)

1. The login forms send their answers in the web address (GET), as
   v11 did, because the built-in web server only takes GET. Fine for
   now, or should POST be added later?
2. After a login, a short "please wait" page shows for 2 seconds and
   then moves to the status page. v11 showed a welcome/advert page
   instead. OK?
3. The v11 "advanced" details on the status page (zone, MAC, rates
   and so on) are gone. The built-in page shows time left, data used
   and the quota. OK?
4. Custom images and files (fas_custom_images_list and
   fas_custom_files_list) are not shown on the built-in pages; only a
   custom themespec or custom statuspath script shows them. OK?
5. The language choice ends when the visitor logs out (their record is
   removed, as in v11). Keep it like that?
6. The mode 2 field is called "email" in the form (v11 used
   "emailaddress"). BinAuth still gets "emailaddress=" in its custom
   value, so hooks are unaffected. OK?
7. The old click-to-continue and email-login themespec scripts are
   still installed as examples for mode 3 (about 31 kB before
   compression).
   Keep them, or move them to community?
8. Two new strings ("%1 used" and "No limit") were translated by me
   and need a native speaker's check.

## Questions on phase 8 (for Rob)

1. Should faskey_derived be on by default for new installs? It is off,
   so existing FAS scripts keep working.
2. Level 4 polls the FAS with GET and level 3 with POST, because that
   is what v11 really did and what the two https examples read. Keep
   that, or move both to POST later (the examples would then need to
   read both)?
3. openNDS sends POST bodies in chunks (no Content-Length), as
   libuclient does. php -S, Apache and nginx accept that. Fine?
4. In the level 2/3 redirect, + / = in the fas value are now written
   as %2B %2F %3D. v11 left them bare, which can break $_GET in PHP
   when + becomes a space. The examples work either way. OK?
5. The libopennds.sh wget_request subcommand is removed (only
   authmon.sh used it). OK?
6. send_to_fas_custom now returns as soon as the daemon has queued the
   string, and prints "Queued for the FAS." instead of the FAS reply.
   OK?
7. download_resources.sh (remote images for themespecs) still uses
   wget/uclient-fetch. Leave it for the cleanup phase?

## Questions on phase 9 (for Rob)

1. In a ruleset, "allow tcp port 2080" and "allow tcp from port 2080"
   now both match the port the traffic is going to. v11 matched the
   source port for "from", which was almost never useful. OK?
2. "allow tcp" with no port now allows only tcp. v11 ignored the
   protocol and allowed everything. OK?
3. A FAS on the router itself on another port (fasport) is reachable
   only through a users_to_router rule, as in v11, unless fasremotefqdn
   is the gateway's own name. Should openNDS open the FAS port on the
   router by itself when fasremoteip is the gateway address?
4. The firewall is checked every 5 seconds. After a fw4 restart the
   portal can be open, or clients cut off, for up to 5 seconds. Is 5
   seconds right? Each check is one small nft call.
5. Preauthenticated rules now come after the trusted and authenticated
   checks in ndsNET (v11 put them first), so a preauthenticated "block"
   rule cannot stop a logged-in client. OK?
6. nftables (the nft program) is still not in DEPENDS, as in v11; fw4
   brings it in on OpenWrt. Add +nftables to be safe?
7. The portal redirect is still IPv4 only (an IPv6 client's port 80 is
   not redirected), as in v11. Leave IPv6 redirect for later?
