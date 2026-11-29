# openNDS v12 requirements

Working list for the 12.0.0beta branch. The 11.2.1beta branch remains
for bugfixes until v12 is released. Items will be added as work
proceeds.

## Goals/scope

Rewrite the shell helpers in C, make openNDS fully IPv4/IPv6 agnostic,
add built-in TLS and certificate provisioning for local splash pages
and the CPD redirect, replace php-cli for external FAS encryption, and
manage the firewall directly with nft in openNDS's own table.

v12 should comply with RFC 8910 and RFC 8908. Generic (non-OpenWrt)
Linux support is dropped in v12; see below.

## Requirements

1. **Rewrite libopennds.sh in C.** Incorporate the other helper
   scripts, but exclude Themespec scripts (see 3 and 4).

2. **Fully IPv4/IPv6 agnostic.** Include the IPv6 initial redirect that
   was deferred from 11.2.0.

3. **Themespec support in the C library.** Themespec scripts are a
   special, local case of FAS, with everything served by libmicrohttpd.
   Support them with the new C library. If necessary, support older
   legacy themespec scripts with a helper.

4. **New themespec format.** Provide an easier format for users to
   write their own local splash page sequence.

5. **Built-in TLS.** Needed for locally generated splash pages and the
   CPD redirect. Serve HTTPS only where it is required.

6. **Built-in, globally valid TLS certificate provisioning.** This is a
   core requirement and must be solved in a built-in way, not left as
   an option.

7. **Built-in encryption for external FAS communication.** Replace the
   php-cli mechanism used in v11.

8. **RFC 8910 and RFC 8908 compliance.** Serve the Captive Portal API
   over HTTPS. Current Apple and Android clients already follow that
   route even without HTTPS, but v12 should comply with the RFCs.

9. **Manage the firewall directly with nft.** openNDS should own its
   own nft table. No fw4 include and no fw4 hook.

10. **Documented external FAS API.** Define the FAS interface as a
    documented, language-neutral protocol (redirect parameters, encrypted
    query format, auth callback), so a FAS can be hosted any way the user
    chooses, at their own risk, with only API support provided. PHP stays
    the reference example language. Existing v11 PHP FAS examples should
    remain usable, ideally through a v11-compatible mode in the API, or
    otherwise a helper, in the same way as legacy themespec scripts.
11. **New look and feel.** A clean, simple, modern design for the
    generated HTML, covering the FAS examples, the themespec examples and
    the RFC 8910 status (CPI) page. No external assets or required
    JavaScript, small enough for router flash, works in captive-portal
    mini-browsers and old phones, and stays easy to brand through
    splash.css and splash.jpg. Webby is doing the design as a static kit
    (splash.css plus HTML mockups), which is then built into the generator
    and examples.
12. **CLI in the main opennds binary.** Commands such as `opennds status`
    and `opennds auth <mac>` are handled by the main binary, as apmond
    and mesh11sd do, instead of by a separate ndsctl utility. For v12,
    ndsctl stays as a thin compatibility wrapper so existing scripts
    keep working. See notes/v12-libopennds-port-plan.md for the
    libopennds.sh porting plan (item 1).
13. **Compatibility with mesh11sd and apmond.** UCI handling must stay
    compatible with mesh11sd and apmond, as already considered for v11.
14. **Optional apmond integration.** When apmond is installed, use it
    for extra information such as client location on the network and
    additional statistics. This is not a dependency; openNDS works
    fully without it.
15. **Language support for all user-facing pages.** Part of the shared
    page design (items 3, 4 and 11), covering the CPI, splash, login,
    error and themespec pages. One strings file per language
    (key=value), the language chosen by a UCI option (Accept-Language
    later), filled in by the C page generator, with UTF-8 and RTL
    support. Webby is designing it with the approved design kit.
16. **More to be added** as work proceeds.

## Parked from v11

- **Per-client rates and quotas on restore.** auth_restore currently
  brings clients back with the global rates and quotas, so quotas reset
  after a restart. The authlog needs to record each client's own values
  and remaining quota.

- **Single-option UCI commit.** After dropping the fw4 hook, revisit
  committing single UCI options using `uci changes` instead of the
  private-copy method.

- **Offloaded flows after deauth.** Ensure a deauthenticated client's
  existing offloaded or conntrack flows are torn down, not left to run
  on.

- **Migration from v11.** An upgrade must carry the config across
  without locking anyone out, in the same spirit as auto_run.

The nds_nftset typo and stray blank lines in the feed Makefile are v11
bugfix items and belong on the 11.2.1beta branch, which remains for
bugfixes until v12 is released.

## Design notes

**TLS (items 5 and 7).** Do the TLS inside openNDS with OpenWrt's
libustream-ssl. Accept HTTPS on port 443, complete the handshake with
ustream-ssl, and pass the decrypted stream to libmicrohttpd over a
local socketpair using `MHD_add_connection()`. MHD stays on
libmicrohttpd-no-ssl and never sees TLS, so the splash and themespec
code is unchanged for HTTP and HTTPS. This avoids libgnutls, which
libmicrohttpd-ssl depends on.

Provide two package variants, as apmond does: mbedtls (default) and
openssl. The same crypto library also serves item 7.

To verify: whether libustream-mbedtls is already in the default 25.12
images.

**FAS encryption (item 7).** apmond 2.x uses application-level
AES-256-GCM over plain HTTP, with PBKDF2 then HKDF key derivation from
a shared passphrase, plus a replay cache (openNDS/apmond `src/lib`,
`docs/PROTOCOL.md`). That is a candidate model for replacing php-cli.

**Certificate (item 6).** A self-signed certificate causes a browser
warning, so HTTPS only pays off with built-in globally valid
provisioning or a user-supplied certificate. A globally valid
certificate needs a public DNS name. Behind NAT this is likely to mean
the ACME DNS-01 challenge rather than HTTP-01. The method should be
decided early, as it shapes the design.

**nft firewall (item 9).** Own table (for example `inet opennds`) with
its own base chains at fixed priorities, driven by running the `nft`
CLI. Each main loop does an idempotent check and re-adds anything
missing, because a fw4 restart or stop flushes the whole ruleset,
including other tables. Destroy the table at daemon start and delete it
on service stop.

Use a cheap marker-chain test more often than every 10 seconds, so the
portal is not left open after a flush. An accept in our table does not
override a drop in fw4, so authenticated traffic still relies on fw4's
normal zone forwarding; document this. Keep fw4 offload off and let
openNDS own its own flowtable, offloading only clients that have no
rate or quota limits.

**Library boundary (items 1, 3 and 4).** The boundary between the C
library, ndsctl and the legacy themespec helper should be designed
together so these items share one design.

## Open decisions

- **Generic (non-OpenWrt) Linux support: DECIDED, dropped in v12**
  (Rob, Nov 29 2026). v11 is the last version with generic Linux
  support. The C code is free to use OpenWrt's libuci and libubox
  directly, along with the rest of the OpenWrt stack (libustream-ssl,
  nft, procd).

- **Certificate method.** ACME DNS-01 versus other approaches. This
  needs an early decision.
