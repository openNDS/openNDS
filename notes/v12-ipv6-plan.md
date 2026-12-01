# openNDS v12: IPv6 plan

Rob's decision (t260u): the full IPv6 rework is in v12. This note is
the plan; the work follows in reviewable commits, each with tests.
Line numbers are not given; names refer to 12.0.0beta after the FAS
enrolment commits.

## Status (Nov 30 2026)

Done, in these commits on 12.0.0beta:

- 6f87d6f http: find the client MAC with netlink, and accept
  [addr]:port in Host
- 03e6e89 fw: per client counters, limits and IPv6 set, for both
  families
- 5575af6 clients: one record per MAC with IPv4 and up to 8 IPv6
  addresses
- 6380b85 portal: serve and redirect IPv6 clients at the gateway IPv6
  address

Differences from the plan below: the gateway IPv6 address is chosen
at startup and again at every checkinterval (src/gateway.c): a global
address, then the router's own ULA (no prefix route, as netifd adds it,
and inside network.globals.ula_prefix), then another ULA. A change
rebuilds the ndsRDR chain, changes the dnsmasq answer for gatewayfqdn
and starts the IPv6 web server if needed, without a restart (the IPv6
web server listens at every IPv6 address, so it is not started again).
The FAS query gatewayaddress and gatewayurl follow the family the
client used.
The runtime test p12 is in the v12 test environment, not in the tree.
The section below describes the tree before this work.

## Where 12.0.0beta was before

- A client record has one address, `ip`, and is found by MAC and IP
  together (`client_list_find(mac, ip)`). A device that comes over
  IPv6 after IPv4 is a second record.
- Per client rules are keyed on that one address: an upload rule in
  ndsOUT (`ip saddr A ether saddr M`), a download rule in ndsINC
  (`ip daddr A`), and a return/drop pair in ndsULR and ndsDLR, each
  with its own counter and `limit`.
- IPv6 of authenticated clients with no limit or quota is let through
  by MAC with the ndsAUTH6 set (11.2.0). Clients with a limit are IPv4
  only. Their IPv6 is not counted.
- The web server listens on the IPv4 gateway address only. The
  redirect is IPv4 only. IPv6 HTTP from a client that is not logged in
  is rejected.
- `get_client_mac()` in http_microhttpd.c runs `popen("ip neigh show")`
  for every request. net.c already has a netlink neighbour lookup
  (`net_neigh_find`) that the rest of the daemon uses.
- The Host check accepts `gw_ip:port`, `gw_ip` on port 80 and the
  gateway FQDN. It does not know `[addr]:port`.
- ICMPv6 neighbour discovery, router solicitation/advertisement, MLD
  and DHCPv6 from clients to the router are accepted (11.2.0).

## What v12 does

### Client record: one per MAC

- `t_client` keeps `ip` (the IPv4 address, or the first IPv6 address
  while the client has not used IPv4, so FAS, binauth and logs always
  have an address) and gets `ip6[CLIENT_IP6_MAX]` with `ip6_count`
  (CLIENT_IP6_MAX 8), the global or ULA IPv6 addresses seen for this
  MAC. Link-local addresses are not stored: they are never forwarded.
- `client_list_find_by_mac()` is the lookup for a request. A request
  from a new IPv4 address of a known MAC updates `ip` (and the rules,
  if the client is logged in). A request from a new IPv6 address adds
  it to `ip6`. When `ip6` is full, the oldest address is replaced
  (privacy addresses come and go).
- The DHCP lease check stays for IPv4. IPv6 addresses (SLAAC or
  DHCPv6) are accepted when the neighbour table on the gateway
  interface has them for that MAC.
- The `ip6` list is refreshed from one netlink neighbour dump each
  checkinterval (no spawn), so the status output shows addresses that
  have not made a portal request.
- Sessions saved over a restart keep MAC and IPv4 as now. IPv6
  addresses are learned again.

### Firewall: one set of rules per client, both families

The nft features this uses (named counters, named limits, dynamic sets
with timeouts, `ether saddr` in the prerouting and forward hooks) were
checked on the box with nft 1.1.3 in a network namespace. They are in
the kernel's nf_tables core (nft_objref, nft_dynset) on OpenWrt 25.12;
no new package is needed. To check again on a router before release.

Per client, with N the client id:

- `counter ndsUP_N` and `counter ndsDN_N`: named counters, shared by
  the rules of both families, so the totals, rates and quotas are for
  the client, not for one address. Restored with
  `add counter ... { packets P bytes B }` as the rule counters are now.
- `limit ndsUL_N` and `limit ndsDL_N` (when the client has a rate
  limit): named limits shared by both families, so a client cannot get
  twice its rate by using IPv4 and IPv6 at once. A rate change
  (throttling) adds a limit with the next generation suffix, replaces
  the rule (`replace rule ... handle H`) and deletes the old limit, so
  the rule order stays the same.
- `set ndsC6_N { type ipv6_addr; flags dynamic,timeout; timeout 1d; }`:
  the client's IPv6 addresses. The upload rule adds the source address
  of each IPv6 packet from the MAC (`update @ndsC6_N { ip6 saddr }`,
  link-local left out), so a new privacy address is counted, limited
  and marked from its first packet, without the daemon. The daemon
  also adds the addresses it knows.

Rules:

- ndsOUT (upload, prerouting): `ether saddr M ip saddr A counter name
  ndsUP_N mark` for IPv4, and `ether saddr M ip6 saddr != fe80::/10
  update @ndsC6_N { ip6 saddr } counter name ndsUP_N mark` for IPv6.
- ndsINC (download, forward): `ip daddr A counter name ndsDN_N mark`
  and `ip6 daddr @ndsC6_N counter name ndsDN_N mark`.
- ndsULR: `ether saddr M limit name ndsUL_N return`, then
  `ether saddr M drop`: one pair for both families.
- ndsDLR: `ip daddr A limit name ndsDL_N return`, `ip6 daddr @ndsC6_N
  limit name ndsDL_N return`, then the two drops.
- Offload: ndsftSKIP (IPv4 addresses) stays; ndsftSKIP6 is replaced
  by a rule per limited client in nds_ft_INC (`ip6 daddr @ndsC6_N
  return`) and an ether address set ndsftSKIPMAC in nds_ft_OUT.
- ndsAUTH6 and the 11.2.0 "IPv6 only without limits" rule go: every
  authenticated client gets IPv6, with its limits and quotas.
- Counters are read with one `nft list counters table inet opennds`
  instead of parsing ndsOUT and ndsINC.
- Deauth deletes the client's rules by handle, then its counters,
  limits and set.

Why not conntrack marks: one ct mark rule per client would cover both
families without address sets, but ct mark is already used by mwan3,
qosify and others on OpenWrt, so openNDS would have to claim bits of
it. Address sets and named objects touch nothing outside the openNDS
table.

### Portal over IPv6

- Gateway IPv6 address: the first global or ULA address of the gateway
  interface (`net_iface_addrs(gw, AF_INET6)`), read at startup only
  (as built: the web server is bound to it, so a new address needs a
  restart). No new option. Without one, IPv6 clients are not
  redirected and their HTTP is rejected, as now, and a notice is
  logged.
- The web server gets a second MHD daemon on `[gw_ip6]:gw_port` with
  the same callbacks. TLS (when Phase 5 serves HTTPS) does the same.
- Redirect: `ip6 ... tcp dport 80 dnat ip6 to [gw_ip6]:gw_port` in
  ndsRDR for clients that are not logged in, beside the IPv4 rule.
- Portal address for an IPv6 client: the redirect and page links use
  `http://[gw_ip6]:port` when the client came over IPv6, or the
  gateway FQDN, which gets an AAAA entry in dnsmasq as well as the A
  entry, when gatewayfqdn is set.
- Host check: accepts `[gw_ip6]:port`, `[gw_ip6]` on port 80, and the
  IPv4 forms and the FQDN as now. Address comparison uses
  `fw_addr_same()`, so any spelling of the address matches.
- FAS: `clientip` is the address the request came from. The FAS
  addresses (fas_ip6) are already let through. As built,
  `gatewayaddress` (and `gatewayurl` when gatewayfqdn is not a name)
  are those of the family the client used, and a FAS on this router
  reached by address (preauth, or fasremoteip = the gateway address)
  gets a second URL with the IPv6 address for IPv6 clients.

### MAC lookup

- `get_client_mac()` uses `net_neigh_find()` (netlink, no spawn), and
  `ip neigh` is no longer run anywhere in the daemon.

### Status output

- `ndsctl status`, `ndsctl json` and `opennds status` show the IPv4
  address and the IPv6 addresses of each client (json: `"ip"` as now,
  and a new `"ip6": [ ... ]` array). The binauth and FAS values stay
  `clientip` (the address of the request) for compatibility.

### Kept as it is

- ICMPv6 ND, RS/RA, MLD and DHCPv6 to the router stay accepted for
  everyone; nothing here filters them.
- Trusted MACs (ndsTRU) are by MAC and already cover both families.
- The walled garden and block list already have IPv6 sets.

## Commits

1. notes: this plan.
2. http: MAC lookup with netlink instead of `ip neigh`; Host check for
   `[addr]:port`. Unit tests for the Host check.
3. clients: one record per MAC with IPv4 and up to 8 IPv6 addresses;
   neighbour refresh; status and json output. Unit tests.
4. fw: named counters and limits, per client IPv6 set, rules for both
   families, offload and counters read; ndsAUTH6 removed. Unit tests of
   the batch text.
5. portal: gateway IPv6 address, second MHD listener, IPv6 redirect,
   IPv6 portal links, AAAA for the gateway FQDN.
6. docs and a runtime test (p12) with a dual stack client in the test
   namespace: redirect and login over IPv6, counters and a shared rate
   limit over both families, a second (privacy) address picked up,
   deauth removing everything, ND still answered.
