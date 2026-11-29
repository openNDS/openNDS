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

- (a) C library: 7. These are dnsconfig, get_client_interface,
  client_params, download_resources, authmon, binauth_log and
  check_reauth_interval.
- (c) legacy helper: 2. These are custombinauth and ndscfg.
- (d) drop: 3. These are post-request.php, fw_include.sh and restart.sh.
- The procd init script stays as shell and calls the new CLI.
- The 8 themespec scripts are out of scope. They run under the legacy
  helper.

Generic Linux support is dropped in v12, so the C code uses libuci,
libubox and ubus directly. That removes every `uci export | grep | awk`,
every `systemctl` branch and every `/etc/dnsmasq.conf` branch.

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
| gatewayip (2741) | Waits for the interface, rejects wireless or aliased interfaces, gets the IPv4 address | util.c:797 | ip, iw | a |
| gatewayroute (2762) | Checks upstream online/offline and maintains the flowtables | util.c:303; Doc | ip route/neigh/link, ping, nft | a |
| clientaddress (2995) | Finds a client's IP and MAC from the neighbour table | auth.c:178, ndsctl_thread.c:550; Doc | ip neigh | a |
| rmcid (3023) | Deletes a client cid file | util.c:563 via client_list.c:479, http_microhttpd.c:1580,1588; Doc | rm | a |
| write (3038) | Appends a line to a cid/ndsinfo file | util.c:211-275, 563 via http_microhttpd.c:1591-1628; Doc | sh | a |
| parse (3059) | Turns a parameter list into shell assignments in a cid file | util.c:563 via http_microhttpd.c:1633-1648; Doc | sh | a |
| download (3083) | Downloads custom images and files. Sources the themespec for its download_* functions | util.c:525 (posix_spawn); client_params.sh:354; Doc | uclient-fetch/wget, cp | a (themespec download_* via c) |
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
| users_to_router (3465) | Inserts or removes the opennds accept in fw4's input chain | conf.c:222, main.c:1043; init.d stop_service; restart.sh; Doc | nft, fw4 | a (design with item 9) |
| pre_setup (3483) | Creates the nds tables, chains and sets, and disables fw4 offload | conf.c:475; Doc | nft, uci, fw_include.sh | a |
| delete_chains (3491) | Deletes the nds tables and pre-10.x jump rules | fw_iptables.c:561; init.d service_stopped; Doc | nft | a |
| delete_client_rule (3498) | Deletes a client's rules by handle | fw_iptables.c:258 (untrust), 808-811; Doc | nft | a |
| replace_client_rule (3523) | Replaces a client's rate or counter rule by handle | fw_iptables.c:636, 658, 730, 750 | nft | a |
| ipt_to_nft (3549) | Old iptables-to-nft translation logger | none | iptables-translate | d |
| nftset (3572) | Walled garden or blocklist nft set plus dnsmasq nftset/ipset config | main.c:239, 244, 955-975 | nft, uci, dnsmasq, ipset | a |
| pad_string (3615) | Pads a string left or right | main.c:359 | printf | a (snprintf) |
| write_to_syslog (3633) | Syslog for scripts | get_client_interface.sh, binauth_log.sh, check_reauth_interval.sh | logger | c |
| check_heartbeat (3648) | Checks that mhdcheck's heartbeat is fresh | util.c:591 | date | a |
| auth_restore (3656) | After a restart, queues pre-emptive auths from authlog | main.c:1047 | ndsctl b64, grep, awk | a |
| configure_log_location (3663) | Works out the tmpfs and log directories | themespecs, binauth_log.sh | df, pgrep | a (+c shim) |
| is_nodog (3671) | Detects nodogsplash | conf.c:290 | | d (the package CONFLICTS and apk `!nodogsplash` already cover this) |
| generate_key (3685) | Generates a faskey from date and urandom digits | conf.c:514 | sha256sum, tr | a |
| set_key (3693) | Appends the faskey to /etc/config/opennds through a shell | conf.c:525 | sh | a (libuci) |
| hash_str (3707) | SHA-256 of a string | main.c:819 | sha256sum | a |
| wget_request (3718) | Signed FAS request (HMAC-SHA256) for authmon | authmon.sh (remoterequest) | uclient-fetch/wget, sha256sum | a |
| preemptivemac (3735) | Queues pre-emptive auths for configured MACs that have a DHCP lease | auth.c:1063 | grep, awk | a |
| resolve_fqdn (3750) | Resolves the FAS FQDN, falling back to the gateway IP | fw_iptables.c:405 | nslookup | a (getaddrinfo) |
| config_input_fields (3756) | Builds the themespec custom input and hidden fields | themespec entry only | awk | a (items 3/4) |
| get_meshnode_list (3763) | Lists mesh peers | none | mesh11sd | d |
| get_next_preemptive_auth (3769) | Pops one queued pre-emptive auth file | auth.c:1073, 1077 | cat, rm | a (in-memory queue) |
| ipv6_routing (3784) | Saves or restores wan6.proto | init.d stop_service (allow only). "block" was removed in v11 | uci, service | d (keep the init.d restore for one release as migration) |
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
  normalise_devices and wait_for_interface. (a)
- Firewall: fw4_flow_offloading_disable, delete_rule and
  get_dnsmasq_section. (a). The pre-10.x part of delete_rule is dropped.
- Session: check_mhd, nft_get_status, mhd_get_status,
  get_key_from_config and pad_str. (a)
- Crypto and FAS: hmac_sha256 and send_post_data. (a)
- convert_to_la and convert_from_la. (d), since nothing calls them.

## Inventory: other helper scripts

| Script | What it does | Callers | Tools used | Dest |
|---|---|---|---|---|
| libs/dnsconfig.sh | dnsmasq: hostconf (gateway FQDN), cpidconf (DHCP option 114), revert, reload/restart, get_dnsmasq_section, ipset_to_nftset | main.c:227, 249, 372, 509, 550, 568, 582, 983; auth.c:672, 678; fw_iptables.c:527; libopennds.sh:1560 | uci batch (no commit), service dnsmasq, ipset, nft | a. Generic-Linux branches and ipset_to_nftset: d |
| libs/get_client_interface.sh | Client's local interface, and its mesh peer if there is one | util.c:649 (from http_microhttpd.c:861, 1521, 1671; util.c:1440); libopennds, binauth_log, ndscfg | ip neigh, iw, mesh11sd (optional) | a |
| libs/client_params.sh | Default statuspath: the CPI status page and the 511 page | http_microhttpd.c:979, 2087 (config->status_path) | ndsctl json/b64decode | a (built-in page, item 11). A custom statuspath runs via c |
| libs/download_resources.sh | Download list for the status page | client_params.sh:354 | libopennds download | a |
| libs/authmon.sh | Level 3 FAS poll loop: clear, view, auth list, ack | main.c:835 (start), 217, 808 (kill) | ndsctl, libopennds wget_request or php | a (thread in the daemon, items 7/10) |
| libs/post-request.php | php-cli alternative to wget_request | authmon.sh | php-cli | d (php-cli removed, item 7) |
| libs/ndscfg | /usr/bin wrapper that passes arguments to libopennds.sh | binauth_log.sh, check_reauth_interval.sh; Doc | sh | c (shim onto the `opennds` CLI) |
| binauth/binauth_log.sh | Default BinAuth: binauthlog, authlog, deauth notice to the FAS, quotas to cid | auth.c:361 (argv), http_microhttpd.c:213 (shell string) | ndsctl, libopennds, sed | a (built in) |
| binauth/check_reauth_interval.sh | Enforces reauth_interval (sourced) | binauth_log.sh:286 | grep, awk | a |
| binauth/custombinauth.sh | User hook template (sourced) | binauth_log.sh:303 | | c (kept as an external hook with documented args and output) |
| openwrt/.../fw_include.sh | Adds or removes the fw4 include. offload_off | init.d start, package prerm, libopennds pre_setup | uci (private copy) | d (item 9). The offload_off logic moves to a |
| openwrt/.../restart.sh | fw4 include target: re-adds users_to_router | fw4 on reload | nft, uci | d (replaced by the marker-chain check, item 9) |
| openwrt/.../init.d/opennds | procd service | procd | libopennds users_to_router, ipv6_routing, delete_chains | Stays shell and calls `opennds` CLI commands |
| PreAuth/theme_*.sh (6), community/themespec (2) | Themespec splash sequences | libopennds `?fas=` | libopennds functions | Out of scope. Run by c |

Out of scope: community/testing, community/local_fas,
resources/build_libmicrohttpd.sh and linux_generic (d with generic
Linux).

## Direct shell-outs already in C

These go in the same phases as the scripts they sit next to:

- `nft` through execute and popen in fw_iptables.c:159, 883, 884, 933,
  952, 990, 1036 and 1092.
- `ip neigh show` at http_microhttpd.c:331.
- `printf | sha256sum` in hash_str at util.c:669 and main.c:675.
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
| src/lib/cfg.c | libuci: options and lists, faskey generate and set, and edits to the dhcp and firewall packages. These edits are saved to the /tmp delta and not committed, keeping the current revert-on-reboot behaviour |
| src/lib/log.c | syslog, debug level, tmpfs and log locations, ndslog, binauthlog and authlog writing |
| src/lib/codec.c | URL and HTML-entity encode/decode (legacy-exact and RFC 3986), base64 |
| src/lib/crypto.c | SHA-256, HMAC-SHA256 and random keys. Built against mbedtls or openssl, matching the TLS variants (items 5/7) |
| src/lib/net.c | rtnetlink queries: neighbours, route get, default routes, interface address, MAC and up state. Lease lookup and getaddrinfo |
| src/lib/clientif.c | A client's interface or wireless zone (ubus hostapd or iw, see open questions) |
| src/lib/fw.c | nft: own table, chains, sets, flowtables, client rules, rulesets and counters (item 9 design) |
| src/lib/dns.c | dnsmasq: gateway FQDN, option 114, walled garden and blocklist nftsets, reload |
| src/lib/session.c | Client data store, pre-emptive auth queue, auth_restore, per-client quotas, heartbeat and watchdog |
| src/lib/binauth.c | Built-in BinAuth logging, reauth interval and the custom hook |
| src/lib/fasapi.c | authmon thread and signed FAS requests (items 7/10) |
| src/lib/fetch.c | HTTP(S) client for downloads and FAS requests |
| src/lib/pages.c | Page templates, the CPI and 511 pages, and the built-in themespecs (items 3/4/11) |
| src/cli.c | `opennds <command>` dispatch (item 12). It talks to the running daemon over the existing socket |

## Using OpenWrt libraries directly

- **libuci** replaces `uci export | grep | awk`, `uci batch` and
  `set_key`. It reads and writes typed options and lists. For the dhcp
  package it saves the change to the /tmp delta and does not commit,
  which is the current behaviour.
- **libubox** provides uloop, a safe runqueue for spawned helpers,
  blobmsg and json, avl lists and ustream. ustream is also the base for
  ustream-ssl (item 5).
- **libubus** handles service reloads (dnsmasq, firewall) through
  procd. It can also read hostapd client data in place of iw.
- **rtnetlink** comes from the kernel, so it needs no library. It
  replaces `ip neigh`, `ip route` and `ip addr`.
- **nft** stays a CLI, as in mesh11sd. Rules are applied with
  `nft -f -` batches through spawn.c, and counters are read with
  `nft -j` and parsed with libubox's blobmsg_json. No text scraping is
  needed.
- The `systemctl`, `/etc/dnsmasq.conf`, `/etc/hosts` and
  bash-versus-ash branches all go.

## Phased porting order

Each phase leaves the daemon fully working, so it can be router-tested.
The C side replaces a script call one subcommand at a time, while
libopennds.sh still provides the rest.

0. **Groundwork.** Add src/lib, spawn.c, the libuci/libubox link, and
   a CLI skeleton (item 12) with `ndsctl` kept. No behaviour change.
1. **Pure functions.** codec, crypto (hash_str, hmac, generate_key),
   pad_string, log location, tmpfs, clean, debuglevel and syslog. This
   fixes the hash_str shell injection.
2. **Config.** get_option_from_config, get_list_from_config, set_key
   and the faskey, all through libuci. ndsctl.c stops calling the
   script.
3. **Read-only network queries.** gatewaymac, gatewayid, gatewayip,
   clientaddress, get_interface_by_ip, dhcpcheck, resolve_fqdn,
   get_client_interface and the status half of gatewayroute.
4. **Session and logs.** cid write, parse and rmcid, ndsinfo,
   write_log, get_quotas_by_mac, preemptivemac, the pre-emptive queue,
   auth_restore, and the heartbeat and mhdcheck as an in-process
   watchdog. Per-client quotas on restore (parked from v11) are fixed
   here. Cid files are still written for the legacy helper.
5. **BinAuth built in.** binauth_log and check_reauth_interval, the
   custom hook, and send_to_fas_deauthed.
6. **DNS.** dnsconfig.sh and nftset move to dns.c. The ipset and
   generic-Linux paths are dropped.
7. **Pages.** The built-in themespecs (modes 1 and 2), the CPI and 511
   pages, and the templates, using Webby's design kit (items 3, 4 and
   11). The legacy helper takes over custom themespecs and custom
   statuspath scripts.
8. **FAS.** authmon becomes a daemon thread, with wget_request,
   send_to_fas_custom and fetch.c. post-request.php and php-cli are
   removed (items 7 and 10).
9. **Firewall.** pre_setup, rulesets, client rules, flowtables,
   users_to_router and delete_chains move to fw.c with item 9's own
   table and marker-chain check. fw_include.sh and restart.sh are
   removed. This is the highest lockout risk, so it comes last and gets
   the most router testing.
10. **Cleanup.** Remove the libopennds.sh dispatcher. Install the legacy
    helper, the ndscfg shim and the ndsctl wrapper. Update
    libraries.rst and themespec.rst, and test migration from v11.

## Interface kept for legacy themespecs and FAS

- **Legacy themespec helper.** This is a small shell library and the one
  remaining shell piece. The daemon runs it with the same arguments as
  now (`'?fas=<b64>' <ua> <mode> <themespecpath>`). It sets the same
  variables (ndsparamlist, fasvarlist and the custom input fields) and
  provides the functions themespecs use: encode_custom, auth_log,
  write_log, configure_log_location, get_option_from_config,
  get_image_file, get_data_file, the url and html encode/decode
  functions, and default header and footer. Each one is a thin call to
  an `opennds` CLI command. It reads the ndsinfo and cid files the
  daemon still writes in legacy mode. It is used only for login_option
  3 with a user themespec, or a custom statuspath.
- **ndscfg.** Kept as a shim. It maps the documented subcommands in
  libraries.rst onto `opennds` CLI commands. The dropped ones return
  an error that says so.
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

## Open questions for Rob

1. **Dependencies.** May DEPENDS gain +libuci, +libubox, +libubus and
   +libblobmsg-json? They are in every default image (uci, ubus and
   procd use them), so they add no install size, but they are new
   DEPENDS lines.
2. **Crypto before TLS.** Should the mbedtls and openssl variants
   (items 5/7) start in phase 1, for SHA-256, HMAC and random keys? Or
   should sha256sum stay until TLS lands?
3. **HTTP client.** Link libuclient, which uclient-fetch uses and which
   is in default images? Or spawn uclient-fetch with argv only?
4. **Wireless client zone.** ubus hostapd (no iw needed) or keep the iw
   CLI? libnl-tiny would be an extra dependency.
5. **dnsmasq without nftset.** Drop the ipset fallback and require
   dnsmasq-full for FQDN walled garden and blocklist, with a warning?
6. **users_to_router.** It inserts an accept into fw4's input chain.
   Item 9 rules out fw4 hooks. Should it be re-added by the marker
   check, or become a UCI firewall rule as mesh11sd does?
7. **Legacy helper name and life.** Keep it at
   /usr/lib/opennds/libopennds.sh so old docs and themespecs still
   match, or give it a new name? Keep it for v12 only?
8. **Dropped subcommands.** Is it OK to drop startdaemon, stopdaemon,
   daemon_auth, daemon_deauth, ipt_to_nft, is_nodog, get_meshnode_list
   and ipv6_routing? Some are listed in libraries.rst.
9. **Custom statuspath.** Keep supporting user status-page scripts via
   the legacy helper, or offer only the built-in CPI page?
10. **ipv6_routing allow** in init.d. Keep it for one release as a
    migration step, or remove it now?
