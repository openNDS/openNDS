Data Quotas and Traffic Shaping
###############################

Data volume and Rate Quotas
***************************

openNDS (NDS) has built in *Data Volume* and *Data Rate* quota support.

Data volume and data rate quotas can be set globally in the config file.

The global values can be overridden on a client by client basis as required.

Global Data Volume Quota
========================
If a client exceeds the global data volume quota, or the individual client quota, that client will be deauthenticated or rate limited as defined by the Fair Usage Policy throttle rate.

Configuring Data Volume Quotas
------------------------------
Global volume quotas are configured in the config file.

**Example UCI configuration options:**

Values are in kB.

If set to 0, there is no limit.

Integer values only.

``option uploadquota '0'``

``option downloadquota '0'``

Note: upload means to the Internet, download means from the Internet

**Quotas for individual clients** will override configured global values and are set either by BinAuth or by a FAS at levels 3 and 4 - see example BinAuth script (binauth_log.sh) and example FAS script (fas-aes-https.php).

Fair Usage Policy Throttle Rate
-------------------------------

If Volume quota is set, an upload/download throttle rate can be configured

Defaults 0

Integer values only

Values are in kb/s

If set to 0, the client will be deauthenticated when the volume quota is exceeded

``option fup_upload_throttle_rate '0'``

``option fup_download_throttle_rate '0'``

Data Rate Quota Threshold
-------------------------

Both upload and download data rate quotas are a threshold above which traffic is rate limited using a dynamic bucket filter.

There are no additional packages required or further dependencies.

The client data rate is calculated using a moving average.

If the client's average rate exceeds the set quota, packets will be queued using a dynamic bucket filter. This allows clients to burst at a rate exceeding the set quota for a short interval thus improving the user experience compared with a fixed ceiling rate limit.

Upload and download rate limiting is provided independently for upload and download traffic.

The configured rate quotas can be overridden on a client by client basis according to criteria determined by the FAS.

The moving average window size is equal to ratecheckwindow times checkinterval (seconds).

The default value of ratecheckwindow is 2 and is a good working setting. Increasing the value allows a longer period of bursting. Setting to 0 disables all Data Rate Quotas.

Data Rate Quotas are ideal for allowing opening of web pages and emails etc in the fastest way possible, yet preventing an individual client from monopolizing all the available bandwidth by streaming or transferring large files.

Configuring Data Rate Quotas
----------------------------
Data Rate quota thresholds are configured in the config file along with  options that allow tuning of the bursting intervals and bucket filter sizes to suit a wide range of venue requirements.

The configuration options and their defaults are as follows:

* ratecheckwindow (Default 2)
* download_bucket_ratio (Default 10)
* upload_bucket_ratio (Default 10)
* max_download_bucket_size (Default 250)
* max_upload_bucket_size (Default 250)
* download_unrestricted_bursting (Default 0, disabled)
* upload_unrestricted_bursting (Default 0, disabled)
* downloadrate (Default 0, unlimited)
* uploadrate (Default 0, unlimited)

See the Configuration Options section for details.


Note: upload means to the Internet, download means from the Internet

Data Rate Quotas for Individual Clients
=======================================
**Data Rate Quotas for individual clients** will override configured global values and are set by ThemeSpec, BinAuth or a FAS at levels 3 and 4.

FAS Levels 3 and 4
------------------
At FAS levels 3 and 4 the FAS can set quota values for each client in its list of clients to let in. The example scripts fas-hid-https.php and fas-aes-https.php show how to implement this.

FAS level 0, 1 and 2
--------------------
These levels can either use BinAuth to set quota values determined by the FAS, or if local to the router can use ndsctl authentication with quota values passed as arguments.

If using BinAuth, the FAS would utilise the BinAuth custom variable to send quota values to a BinAuth script configured to interpret the data passed to it in the variable. There is no set method for doing this, it is left to individual installers to develop their own method.

Flow Offloading
***************

openNDS can offload the flows of authenticated clients to an nftables flowtable. Packets of an offloaded flow bypass the nftables chains, which reduces the load on the router CPU.

Flow offloading is disabled by default. It mainly benefits slow legacy devices. It makes little difference on modern devices.

When flow offloading is enabled:

* Clients with no rate limit and no quota are offloaded. The packets of their offloaded flows are not counted, so their counters stop updating. opennds status, opennds status table, opennds clients (and the deprecated opennds json) and the RFC 8910 login/status page then report stale data usage and data rates for these clients.
* Clients with a rate limit or a quota are never offloaded, so their traffic is counted and their limits always work.
* When a client is logged out (by logout, session or idle timeout, quota, ``opennds deauth`` or any other way), or is given a rate limit or a quota, its conntrack entries are deleted. A flow that was offloaded then leaves the flowtable at once, so it is blocked or limited from its next packet and is not offloaded again.
* The flowtable has the ``counter`` flag, so the conntrack entries of offloaded flows keep counting their bytes and packets in each direction.

Flow offloading needs Linux kernel 6.18.45 or later. See :ref:`flow-offloading-enable`.

fw4 Flow Offloading
===================

The OpenWrt system firewall (fw4) has its own flow offloading, set by the ``flow_offloading`` and ``flow_offloading_hw`` options in the defaults section of ``/etc/config/firewall``.

fw4 flow offloading bypasses openNDS client accounting, rate limits and quotas for all clients, so it is a security risk on a captive portal.

If either option is set to 1 when openNDS starts, openNDS sets it to 0 in ``/etc/config/firewall`` and logs a warning. If fw4 is running, it is reloaded so the change takes effect. Only these two options are written: other firewall changes that have not been committed stay as they are, except an uncommitted change to these two options, which is dropped.

IPv6
****

openNDS forwards IPv6 for every authenticated client, with the same rate limits and quotas as IPv4.

A client is one device (one MAC address). Its IPv4 address and all its IPv6 addresses, including the privacy addresses a device makes and changes by itself, share one upload counter, one download counter and one rate limit for each direction. Its data volume, rates and quotas count both families together, and using both at once does not give it twice its rate. A new IPv6 address is counted and limited from its first packet.

IPv6 from preauthenticated clients is rejected, except what the rulesets allow.

The splash page redirect works over IPv6 too, so a client with IPv6 only can log in. openNDS chooses one IPv6 address of the gateway interface, the gateway IPv6 address, and runs a second portal web server for IPv6 clients on the same gatewayport. An http request on port 80 from a preauthenticated IPv6 client is sent to the gateway IPv6 address. If gatewayfqdn is set (it is ``status.client`` by default, and not ``disable``), dnsmasq answers the name with the gateway IPv6 address (AAAA) as well as the IPv4 one, and clients are sent to the portal by that name over both. Otherwise, or for a client that used an address of the gateway, a client that asks over IPv6 is sent to ``http://[<IPv6 address>]:<gatewayport>/``, and one that asks over IPv4 to the IPv4 address.

The address is chosen in this order:

* a global address (one the router's network configuration added first, then any other)
* the router's own ULA: on OpenWrt, netifd adds it with no prefix route (the kernel flag IFA_F_NOPREFIXROUTE, shown as ``noprefixroute`` by ``ip -6 addr``), in the router's ULA prefix (``network.globals.ula_prefix``)
* any other ULA, for example one another program added, those inside the router's ULA prefix first

Link-local addresses are not used, nor addresses still being checked for duplicates. A temporary or deprecated address is used only if there is no other of its kind. ``opennds status table`` (and ``ndsctl status table``) shows the address and its kind (global, router ULA, other ULA, or none). ``opennds status`` has them in the ``gateway`` object as ``gatewayaddress6`` and ``gatewayaddress6_kind``, and ``opennds clients`` (and the deprecated ``opennds json``) has them on each client as ``gatewayaddress6`` and ``gatewayaddress6_kind``.

openNDS chooses again at every checkinterval, keeping the address in use while it is as good as any other. If the choice changes, for example when a delegated prefix brings a global address, when the address in use is removed, or when the interface gets its first IPv6 address, openNDS logs the change (at notice level) and, without a restart, changes the IPv6 portal redirect in its firewall table and the dnsmasq answer for gatewayfqdn (then reloads dnsmasq), and starts the IPv6 web server if it was not running. The IPv6 web server listens at every IPv6 address of the router, so it does not need to be started again. If the interface has no global or ULA IPv6 address, IPv6 clients are not redirected and a client needs IPv4 to log in, until an address is added.

The gateway IPv4 address is not changed while openNDS runs. If it goes from the gateway interface, openNDS logs a warning once (naming the address the interface has now, if any), and a notice when it is back. Restart openNDS to use a new IPv4 address.

Clients get IPv6 addresses only if the router advertises an IPv6 prefix on the gateway interface. openNDS always allows IPv6 neighbour discovery, router solicitation and DHCPv6 from clients to the router.

Traffic Shaping
***************

If a fixed ceiling data rate is required, third party traffic shaping packages can be used in place of the built in openNDS Rate Quota Thresholds.

Configuration Reference - Rate and Volume Quotas
************************************************

.. _set-rate-quotas:

Rate Quotas
===========

Defaults 0

Integer values only.

.. note::
 Upload means *to* the Internet, download means *from* the Internet.

If the client average data rate exceeds the value set here, the client will be rate limited.

Values are in kb/s.

If set to 0, there is no limit.

Quotas and rates can also be set by a FAS at levels 3 and 4, ThemeSpec scripts, BinAuth, and ndsctl auth. Values set by these methods, will override values set in the config file.

Rates:

``option uploadrate '200'``

``option downloadrate '800'``

.. _set-bucket-ratio:

Bucket Ratio
============

Default 10

Upload and Download bucket ratios can be defined.

Allows fine control of upload rate limit threshold overrun per client.

Used in conjunction with MaxDownloadBucketSize and MaxUploadBucketSize.

Facilitates calculation of a dynamic "bucket size" or "queue length" (in packets) to be used for buffering upload and download traffic to achieve rate restrictions defined in this config file or by FAS for individual clients.

If a bucket becomes full, packets will overflow and be dropped to maintain the rate limit.

To minimise the number of dropped packets the bucket ratio can be increased whilst still maintaining the configured rate restriction.

***CAUTION*** Large values may consume large amounts of memory per client.

If the client's average rate does not exceed its configured value within the ratecheck window interval (See RateCheckWindow option), no memory is consumed.

If the rate is set to 0, the Bucket Ratio setting has no meaning and no memory is consumed.

Examples:

	`option upload_bucket_ratio '1'`

	`option download_bucket_ratio '5'`


.. _maxdownloadbucketsize:

max_download_bucket_size - Max Download Bucket Size
===================================================

Default: 250

Allows control over download rate limiting packet loss at the expense of increased latency.

***CAUTION*** Large values may consume large amounts of memory per client.

Allowed Range 5 to 10000

Example:

`option max_download_bucket_size '100'`

.. _maxuploadbucketsize:

max_upload_bucket_size - Max Upload Bucket Size
===============================================

Default 250

Allows control over upload rate limiting packet loss at the expense of increased latency.

***CAUTION*** Large values may consume large amounts of memory per client.

Allowed Range 5 to 10000

Example:

`option max_upload_bucket_size '100'`

.. _downloadunrestrictedbursting:

download_unrestricted_bursting - Download Unrestricted Bursting
===============================================================

Default: 0

Enables / disables unrestricted bursting

Setting to 0 disables

Setting to 1 enables

If enabled, a client is allowed unrestricted bursting until its average download rate exceeds the set download rate threshold.

Unrestricted bursting minimises memory consumption at the expense of potential short term bandwidth hogging.

If disabled, a client is not allowed unrestricted bursting.

Example:

`option download_unrestricted_bursting '1'`

.. _uploadunrestrictedbursting:

upload_unrestricted_bursting - Upload Unrestricted Bursting
===========================================================

Default: 0

Enables / disables unrestricted bursting

Setting to 0 disables

Setting to 1 enables

If enabled, a client is allowed unrestricted bursting until its average upload rate exceeds the set upload rate threshold.

Unrestricted bursting minimises memory consumption at the expense of potential short term bandwidth hogging.

If disabled, a client is not allowed unrestricted bursting.

Example:

`option upload_unrestricted_bursting '1'`

.. _set-ratecheckwindow:

ratecheckwindow - Rate Check Window
===================================

Default: 2

The client data rate is calculated using a moving average.

This allows clients to burst at maximum possible rate, only rate limiting if the moving average exceeds the specified upload or download rate.

The moving average window size is equal to ratecheckwindow times checkinterval (seconds).

Example: Set to 3 checkinterval periods:

``option ratecheckwindow '3'``

Disable Rate Quotas
-------------------

All rate limits can be globally disabled by setting this option to 0 (zero).

Example: Disable all rate quotas for all clients, overriding settings made by a FAS at levels 3 and 4, ThemeSpec scripts, BinAuth, and ndsctl auth:

``option ratecheckwindow '0'``

.. _set-volume-quotas:

Volume Quotas
=============

If the client data quota exceeds the value set here, the client will be deauthenticated or rate limited as defined by the Fair Usage Policy throttle rate.

The client by default may re-authenticate. It is the responsibility of the FAS (whether Themespec, other local or remote) to restrict further authentication of the client if so desired.

Defaults 0

Integer values only

Values are in kB

If set to 0, there is no limit

``option uploadquota '0'``

``option downloadquota '0'``

.. _set-fair-usage-policy-throttle-rate:

Fair Usage Policy Throttle Rate
===============================

If Volume quota is set, a download throttle rate can be configured.

Defaults 0

Integer values only

Values are in kb/s

If set to 0, the client will be deauthenticated when the volume quota is exceeded

``option fup_upload_throttle_rate '0'``

``option fup_download_throttle_rate '0'``

.. _flow-offloading-enable:

flow_offloading_enable - Flow Offloading
========================================

Default 0 (disabled)

If set to 1, the flows of authenticated clients that have no rate limit and no quota are offloaded to an nftables flowtable.

This mainly benefits slow legacy devices. It makes little difference on modern devices.

The packets of offloaded flows are not counted, so the counters of those clients stop updating. opennds status, opennds status table, opennds clients (and the deprecated opennds json) and the RFC 8910 login/status page then report stale data usage and data rates for them.

Clients with a rate limit or a quota are never offloaded.

The flowtable uses the member ports of the gateway bridge, and of the upstream device when that is a bridge (for example br-wan in CPE mode), not the bridges themselves. Ports that are down are left out, and ports that are added or removed later, such as wireless access points and mesh interfaces, are picked up at the next routing check.

The flowtable has the ``counter`` flag, so conntrack keeps counting the bytes and packets of offloaded flows (the original direction is the client's upload, the reply direction its download).

When a client is logged out in any way, or is given a rate limit or a quota while logged in, openNDS deletes the client's conntrack entries for its IPv4 address and all its IPv6 addresses, through conntrack netlink (no conntrack-tools are needed). A flow that was offloaded leaves the flowtable with its entry. The client's rules are changed first (removed on logout, or the client put in the offload skip sets), so the next packet of such a flow is blocked or limited, and is not offloaded again. If the kernel has no conntrack netlink, openNDS logs a warning once and offloaded flows go on until they end.

Flow offloading needs Linux kernel 6.18.45 or later. Older kernels, such as the 6.12 kernel of OpenWrt 25.12, send offloaded packets with neigh_xmit(), which skips the netdev egress hook, so the download of an offloaded client can not be counted. On those kernels flow_offloading_enable 1 is refused: openNDS logs a warning at startup, creates no flowtable, and opennds status shows flow_offloading as ``Disabled by kernel``. The kernel release is read from uname (for example 6.18.66, or 6.12.80-1-generic, where anything after the patch level is left out).

If set to 0, openNDS creates no flowtables and no flows are offloaded.

``option flow_offloading_enable '1'``
