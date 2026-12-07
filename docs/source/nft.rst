The openNDS nftables table
##########################

openNDS keeps all its firewall rules in one nftables table of its own, ``inet opennds``. It does not add rules to the system firewall (fw4), apart from one users_to_router rule on OpenWrt (see :doc:`config_access` and the note at the end of this page).

The names below are those you will see in an nft listing. N in a per-client name is the client's id, a number from 1 upwards.

How to look at them
*******************

List the whole table::

    nft list table inet opennds

List one chain, set, the counters or the limits, for example::

    nft list chain inet opennds ndsRDR
    nft list set inet opennds ndsC6_1
    nft list counters table inet opennds
    nft list limits table inet opennds

``nft list ruleset`` lists every table on the router, including this one.

See also :doc:`debug` for how openNDS checks the table is still there, and puts it back if it has gone.

Base chains
***********

These are attached to a netfilter hook, at a fixed priority. All of them only handle traffic of the gateway interface.

``ndsPRE``
  Filter, prerouting, priority -150. Marks packets arriving on the gateway interface: first from trusted MACs (``ndsTRU``), then from logged-in clients (``ndsOUT``).

``ndsPOST``
  Filter, forward, priority -150. Despite the name, this is not postrouting. It sees packets leaving towards clients, so download can be counted and marked (``ndsINC``).

``ndsNAT``
  NAT, prerouting, priority -100. Jumps to ``ndsRDR`` for the portal redirect.

``ndsINP``
  Filter, input, priority -100. Jumps to ``ndsRTR`` for packets from clients to the router.

``ndsFWD``
  Filter, forward, priority -100. Jumps to ``ndsNET`` for packets from clients to the Internet.

``nds_allow_INP``
  Filter, input, priority 100. Accepts, after the system firewall's own input rules, what the openNDS rules have already let through to the router. The rule comment is ``!opennds: allow input``.

``nds_allow_FWD``
  Filter, forward, priority 100. The same, for packets forwarded to the Internet. The rule comment is ``!opennds: allow forward``.

Regular chains
**************

These have no hook of their own. A base chain jumps to them.

``ndsMARK``
  Empty. It is only there to be looked for: if it has gone, the table has gone, and openNDS builds the table again.

``ndsTRU``
  Marks packets from trusted MAC addresses.

``ndsOUT``
  One upload rule per logged-in client: counts the packets, marks them, and (for IPv6) records the source address in that client's set.

``ndsINC``
  One download rule per logged-in client: counts and marks the packets, then jumps to the download rate limits and to download flow offload.

``ndsDLR``
  The download rate limit, two rules per client that has a limit: those within the limit return, the rest are dropped.

``ndsULR``
  The upload rate limit, in the same way, matching the client's MAC.

``ndsRDR``
  The portal redirect: http on port 80 to the gateway is sent to the openNDS web server. Logged-in and trusted clients are not redirected.

``ndsNET``
  Packets from the gateway interface towards the Internet. Trusted clients are accepted, logged-in clients go to ``ndsAUT``, and the walled garden, the block list and the preauthenticated_users ruleset are applied here. Anything else is rejected.

``ndsRTR``
  Packets from the gateway interface to the router itself: the portal port, IPv6 neighbour discovery, the automatic users_to_router rules, DHCPv6, a limited ping, then the configured users_to_router ruleset. Anything else is rejected.

``ndsRTA``
  The automatic users_to_router rules, for example a FAS or apmond on this router. Rewritten when they change. See :doc:`config_access`.

``ndsAUT``
  Packets of logged-in clients towards the Internet: the upload rate limit, upload flow offload, then the authenticated_users ruleset.

``nds_ft_INC``
  Flow offload of download packets, for clients that have no rate limit or quota.

``nds_ft_OUT``
  Flow offload of upload packets, in the same way.

Per-client objects
******************

Each logged-in client has objects named with its id N. Every rule of that client has the comment ``ndscN``.

``ndsUP_N``
  The upload counter (to the Internet). IPv4 and IPv6 of the same client share it.

``ndsDN_N``
  The download counter (to the client), shared in the same way.

``ndsUL_N``
  The upload rate limit (packets a minute, with a burst). Present only when the client has an upload rate limit.

``ndsDL_N``
  The download rate limit, in the same way.

``ndsC6_N``
  A set of the client's IPv6 addresses. Addresses already known are added when the rules are built. The upload rule also adds the source of each IPv6 packet from that MAC (link-local addresses are left out). Entries that came from traffic time out after a day if they are not seen again.

Other sets and the flowtable
****************************

These belong to the table as a whole, not to one client.

``ndsftSKIPMAC``
  MAC addresses of clients that have a rate limit or a quota. Their flows are not offloaded, so their traffic is still counted and their limits still work.

``ndsftSKIP``
  IPv4 addresses those clients have uploaded from. Dynamic, with a timeout of a day.

``ndsftSKIP6``
  The same for IPv6 addresses.

``ndsft``
  The flowtable used to offload flows of clients that have no rate limit or quota. It is only created when flow offloading is enabled. Ingress, priority -100.
  Its devices are the upstream devices and the gateway interface. A bridge is replaced by its member ports that are up (from ``/sys/class/net/<bridge>/brif/``), because the kernel offloads a bridged flow only when the ports are in the flowtable. The ports are checked again at each routing check, and the flowtable is replaced only when the set of devices changes, so wireless and mesh interfaces that come and go are followed. ``nds_ft_INC`` and ``nds_ft_OUT`` are rebuilt with the flowtable, with the ``flow add`` rules in front of the final ``return``. The flowtable has the ``counter`` flag, so the conntrack entries of offloaded flows go on counting bytes and packets.
  When a client is logged out, or is given a rate limit or quota, openNDS first changes its rules (removes them, or puts its MAC in ``ndsftSKIPMAC`` and its addresses in ``ndsftSKIP`` and ``ndsftSKIP6``), then deletes its conntrack entries through conntrack netlink, which takes its offloaded flows out of the flowtable. The next packets of those flows pass the chains again, so they are blocked or limited and not offloaded again.
  The flowtable is only made on Linux kernel 6.18.45 or later; see :ref:`flow-offloading-enable`.

When a walled garden or a block list is configured, four more sets are added, and rules for them are inserted in ``ndsNET``. dnsmasq fills them with the addresses it looks up. Each holds up to 1024 addresses. See :doc:`config_access`.

``walledgarden`` and ``walledgarden6``
  IPv4 and IPv6 addresses of the walled garden. Preauthenticated clients may reach them (accept).

``blocklist`` and ``blocklist6``
  IPv4 and IPv6 addresses of the block list. They are rejected.

The users_to_router rule in fw4
*******************************

On OpenWrt, openNDS adds one rule to the fw4 input chain of the gateway interface, with the comment ``!opennds: users_to_router``. It is not part of ``inet opennds``. You can see it with ``nft list chain inet fw4 input_lan`` (the chain name depends on the interface). See :doc:`config_access`.

Names left by openNDS v11
*************************

v12 does not use the tables ``inet nds_filter``, ``inet nds_mangle`` or ``inet nds_nat``. If a v11 left them behind, they are removed when v12 starts, and ``opennds fw_cleanup`` removes them as well.
