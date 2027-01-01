Installing openNDS
##################

Prerequisites
*************

openNDS is designed to run on a device configured as an IPv4 router and will have at least two network interfaces:

 **A WAN interface** (Wide Area Network). This interface must be connected to an Internet feed:

 * Either an ISP CPE (Internet Service Provider Customer Premises Equipment)
 * Or another router, such as the venue ADSL router.
 * It must be configured as a DHCP client, obtaining its IPv4 address and DNS server from the connected network.

 **A LAN interface** (Local Area Network). This interface MUST be configured to:

 * Provide the Default IPv4 gateway in a private IPv4 subnet that is different to any private subnets between it and the ISP CPE
 * Provide DHCP services to connected clients
 * Provide DNS services to connected clients
 * Provide Network Address Translation (NAT) for all outgoing traffic directed to the WAN interface.

If an improper routing configuration is detected, openNDS will shut down.

Installing on OpenWrt
*********************

* Have a router working with OpenWrt. At the time of writing, the current version of openNDS has been tested with OpenWrt 22.03.x, 23.05.x and Master Snapshot.

* openNDS v10.0.0 or higher, will not work on versions of OpenWrt less than 22.03.x

* openNDS uses nftables only, and the package installs nftables if it is not there. Do not use iptables rules (iptables, iptables-legacy or iptables-nft, or packages that add them) on the same router: mixing iptables and nftables rules for the same traffic breaks openNDS in ways that are hard to find. The standard OpenWrt firewall (fw4) uses nftables and works with openNDS.

* Make sure your router is working correctly before you try to install  openNDS. In particular, make sure your DHCP daemon is serving addresses on the interface that openNDS will manage.

  The default interface is br-lan but can be changed to any LAN interface by editing the /etc/config/opennds file.

* To install openNDS on 23.3.x or higher, you may use the OpenWrt Luci web interface or alternatively, ssh to your router and run the command:

    ``opkg update``

  followed by

    ``opkg install opennds``

* After install, openNDS is dormant until auto_run is set. It sets up no firewall rules, so it cannot cut off access to the router. The system log lists the candidate gateway interfaces.

* Edit /etc/config/opennds and set the gatewayinterface option to the bridge that you want openNDS to manage (the default is br-lan), then set ``option auto_run '1'``.

* Alternatively, after setting gatewayinterface, an installer can run ``opennds auto_run test`` to start openNDS for this boot only (a reboot returns to the dormant state), then ``opennds auto_run enable`` to commit auto_run to 1. ``opennds auto_run disable`` commits auto_run to 0. Each command asks for confirmation; only the exact answer ``yes`` proceeds. See :ref:`set-auto-run`.

* openNDS will then start within about 15 seconds, and automatically on reboot. It can also be started and stopped manually.

* To start openNDS, run the following, or just reboot the router:

    ``service opennds start``

* To test the installation, connect a client device to the interface on your router that is managed by openNDS (for example, connect to the router's wireless lan).

 Most client device operating systems and browsers support Captive Portal Detection (CPD) and the operating system or browser on that device will attempt to contact a pre defined port 80 web page.

 CPD will trigger openNDS to serve the default splash page where you can click or tap Continue to access the Internet.

 See the Authentication section for details of setting up a proper authentication process.

 If your client device does not display the splash page it most likely does not support CPD.

 You should then manually trigger openNDS by trying to access a port 80 web site (for example, http://gnome.org is a good choice).

* To stop openNDS:

    ``service opennds stop``

* To uninstall openNDS:

    ``opkg remove opennds``

Upgrading from v11 to v12
*************************

Installing the v12 package (for example ``apk add`` on OpenWrt 25.12) replaces the v11 files while the v11 daemon is still running. Until the new daemon starts, a few seconds later, the old one may log messages like these. They are expected and can be ignored:

* ``libopennds - [The openNDS nftables ruleset is missing or has been removed by another process.]`` (at emerg level), followed by ``libopennds - [Restarting....]``
* ``sh: /usr/lib/opennds/dnsconfig.sh: not found`` and ``Dnsmasq restart failed!``
* ``BinAuth posix_spawn failed: No such file or directory``

The old daemon then deauthenticates its clients and exits. When v12 starts, it logs them in again from the authlog with the time left in their sessions (``[n] client(s) queued from the authlog``), so they do not have to log in again.

If /etc/config/opennds had been edited, the package keeps it and puts the new default config beside it as ``/etc/config/opennds.apk-new`` (``opennds-opkg`` with opkg). openNDS does not use that file. Compare it with your config to see the new options, then delete it. v12 runs with a v11 config: options that have gone are ignored (see :doc:`whatsnew`).

The style sheet and images in /etc/opennds/htdocs are replaced by the v12 ones if they had not been edited. The v11 style sheet is kept as ``splash-v11.css``.

Upgrading to v11.2.0 or later
*****************************

openNDS v11.2.0 adds the option flow_offloading_enable, with a default of 0, so flow offloading is now disabled by default. To enable it, add ``option flow_offloading_enable '1'`` to /etc/config/opennds, then restart openNDS. See :ref:`flow-offloading-enable`.

fw4 flow offloading bypasses openNDS client accounting, rate limits and quotas. If it is enabled, openNDS disables it at startup, reloads the firewall and logs a warning.

Upgrading to v11.1.0 or later
*****************************

openNDS v11.1.0 adds the option auto_run, with a default of 0. After an upgrade from an earlier version, an existing configuration that does not set it leaves openNDS dormant.

To run as before, add ``option auto_run '1'`` to /etc/config/opennds, then restart openNDS or wait about 15 seconds.

Generic Linux
*************

openNDS and libmicrohttps-ssl can be compiled in place for most distributions of Linux.

To compile libmicrohttpd and openNDS, see the chapter "How to Compile and install openNDS".
