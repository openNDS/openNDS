Configuration Options - General
###############################

Configuration is split into topic pages: this page (general and gateway settings), :doc:`config_clients`, :doc:`traffic`, :doc:`config_fas`, :doc:`config_access` and :doc:`customparams`.

.. _enable-opennds:

enabled - Enable openNDS
************************

Set to 0 to disable opennds

``option enabled 1``

.. _set-auto-run:

auto_run - Run on the Gateway Interface
***************************************

Default: 0

Set to 1 to let openNDS run on the configured gatewayinterface.

While auto_run is not 1, openNDS is dormant. The daemon starts but sets up no firewall rules, no portal and no dnsmasq changes, so a new install cannot cut off access to the router.

While dormant, openNDS logs a message every few minutes. It lists the candidate gateway interfaces (bridges that have an IPv4 address), for example:

``auto_run is 0 - openNDS is dormant - candidate gateway interfaces: br-lan 192.168.1.1, br-guest 192.168.2.1 - set gatewayinterface, then set auto_run 1``

It also reports missing optional packages, such as dnsmasq-full.

Set gatewayinterface, then set auto_run to 1. openNDS checks again every 15 seconds and starts without a restart. Alternatively, restart it with ``service opennds restart``.

For an installer, the same change can be made from the command line, with a confirmation prompt (only the exact answer ``yes`` proceeds):

* ``opennds auto_run test`` runs openNDS for this boot only, as if auto_run were 1. It does not change ``/etc/config/opennds``. A reboot or power cycle loses the test flag (``<tmpfs>/opennds/auto_run_test``, usually ``/tmp/opennds/auto_run_test``) and openNDS is dormant again. If auto_run is already 1, the command says so and does nothing.
* ``opennds auto_run enable`` sets auto_run to 1 in the config (only that option is committed) and starts openNDS if it is not already running. It then starts on every boot.
* ``opennds auto_run disable`` sets auto_run to 0. If the portal is running, openNDS is restarted so it becomes dormant now. A reboot also leaves it dormant.

None of these commands set auto_run to 1 by themselves except ``enable``, after confirmation.

``option auto_run '1'``

.. _use-deprecated-generic-configuration-file:

config - Deprecated generic configuration file
**********************************************

Use of this setting is no longer supported and if present is ignored.

``option config '/etc/opennds/opennds.conf'``

.. _enable-debug-output-0-3:

debuglevel - Debug output (0-3)
*******************************

Default: 3

Level0
======
Silent (only initial startup, LOG_ERR and LOG_EMERG messages will be seen, otherwise there will be no logging.)

Level 1
=======
LOG_ERR, LOG_EMERG, LOG_WARNING and LOG_NOTICE

Level 2
=======
debuglevel 1  + LOG_INFO

Level 3
=======
debuglevel 2 + LOG_DEBUG (this is the default level).

``option debuglevel '3'``

.. _firewall-restart-hook:

fwhook_enabled - Firewall Restart hook (removed)
************************************************

This option has gone. openNDS no longer needs to be told when the system
firewall restarts: it checks its own rules every few seconds and puts back
anything that has gone. See :doc:`debug`.

.. _ndsctl-socket-access:

ndsctlsocket - Ndsctl Socket Access
***********************************

Set the socket name to use for control socket access by the ``opennds`` command (and the deprecated ``ndsctl`` wrapper), relative to the tmpfs mountpoint. The option keeps its v11 name.

Any directory/folder specified must exist.
Default: ndsctl.sock (Do not add a leading "/")

Full default socket path would be /tmp/ndsctl.sock in OpenWrt
In the following example, the socket path would be /tmp/sockets/ndsctl.sock

Example:

``option ndsctlsocket 'sockets/ndsctl.sock'``

.. _local-log-mountpoint:

log_mountpoint - Local Log Mountpoint
*************************************

Default: router's volatile tmpfs storage eg on OpenWrt '/tmp'

Local logging can be directed to any storage accessible to the router eg USB drive, SSD etc

The openNDS log (see :ref:`opennds-log`), the BinAuth logs, the client log ndslog.log and the saved sessions all go to this place.

The router's built in flash storage cannot be used, as writing logs there would wear it out and in a live system would quite quickly make the router useless. openNDS checks this at startup: the log_mountpoint must be a mountpoint, and must not be on the same storage device as / or /overlay. If it fails the check, openNDS logs a warning at startup and every three checkintervals, and logs go to the tmpfs instead (lost at reboot). A tmpfs or a USB storage device passes the check.

Example:

``option log_mountpoint '/logs'``

.. _maximum-number-of-local-log-entries:

max_log_entries - Maximum number of Local Log Entries
*****************************************************

Set the maximum number of local log entries to be kept, in each log file.
Default 500

Minimum value 0 (no limit)

Maximum value - limited only by free storage space on the logging mountpoint

If set to '0' there is no limit

This is the maximum number of local log entries allowed before log rotation begins

Both ThemeSpec and BinAuth log locally if they are enabled

**WARNING** - local logging is by default written to the tmpfs volatile storage

If this option were to be set too high the router could run out of tmpfs storage and/or free RAM

Non-volatile storage, such as a USB storage device may be defined using the log_mountpoint option

Example:

``option max_log_entries '1000'``

.. _opennds-log:

The openNDS Log
***************

openNDS keeps its own log file, <log_mountpoint>/opennds/opennds_log.log (on OpenWrt by default /tmp/opennds/opennds_log.log), in the same way as mesh11sd and apmond:

 * The log starts at /tmp as soon as the daemon starts, before the configuration is read, so the startup messages are in it, starting at ``[1]``. It moves only if ``log_mountpoint`` names another valid mount; the lines already written stay in /tmp and are not copied. A ``log_mountpoint`` on the router's flash, or that is not a mount, is refused and the log stays in /tmp.

 * Messages of type err and notice go to the system log and to the openNDS log.
 * Messages of type info and debug go to the openNDS log only, so a high debuglevel does not flood the system log.
 * The same message twice in a row is logged once.
 * The file is cut, in place, to the last max_log_entries lines.
 * If free space on the log mountpoint is low, lines are skipped and an error goes to the system log.
 * Each line is prefixed with a message count in square brackets, immediately after ``opennds[<pid>]:``, for example ``opennds[1234]: [1] ...``. The count starts at 1 when the daemon starts, is shared with ``opennds write_to_syslog``, and wraps to 1 if it would overflow.

To read it:

``opennds read_log``

To read it and then keep printing new lines as they are written (Ctrl-C to stop):

``opennds read_log -f``

The email features (:doc:`email`) have their own log in the same folder, kept the same way and with the same ``max_log_entries``: ``opennds read_email_log``.

Scripts, including the custom binauth script, can write to it with ``opennds write_to_syslog "<message>" [emerg|err|warn|notice|info|debug]``.

.. _login-option:

login_option_enabled - Login Option
***********************************

Default: 1

Integer value sent to PreAuth script as login mode

openNDS comes preconfigured for three basic modes of operation

Mode 0
======
If FAS is not enabled, then this functions as mode 1

If FAS is configured, FAS is used.

Mode 1
======
Click to Continue (built in)

A welcome page with a Continue button and a link to the terms of service.

Each Continue is recorded in the log file /[tmpfs_dir]/ndslog/ndslog.log

Mode 2
======
Name and email login (built in)

A page asking for a name and an email address, and agreement to the terms of service. The fields can be changed with ``list login_fields`` (see :ref:`set-login-fields`).

Each login is recorded in the log file /[tmpfs_dir]/ndslog/ndslog.log

Modes 1 and 2 are made by openNDS itself, in the visitor's language. See :doc:`pages`.

Mode 3
======
Use Theme defined in ThemeSpec path (option themespec_path)

The themespec script is run by the legacy helper /usr/lib/opennds/libopennds.sh. This is deprecated.

``option login_option_enabled '3'``

Mode 4
======
Trusted only: a built-in access denied page. Only trusted devices get through.

Mode 5
======
Use a theme folder (option theme_path): your own templates, strings, terms of service and pictures, and a plain text fields file. Nothing in a theme is run. See :doc:`themes`.

``option login_option_enabled '5'``

Mode 6
======
DHCP clients only (built in)

A client whose MAC address, and for IPv4 its IP address, is in the DHCP leases is logged in on its first request, with no page and no input. It is sent back to the page it asked for, so it sees nothing, or it is shown the status page if it asked the gateway itself (for example http://status.client/). Any other client, such as one with a static IP address, gets the access denied page. Session timeout, rates and quotas apply as for the other built-in logins. The DHCP leases file is set with ``dhcp_leases_file`` if it is not in the usual place. A device that never makes a web request is not logged in this way; use ``preemptivemac`` for it.

``option login_option_enabled '6'``

.. _theme-path:

theme_path - Theme Folder
*************************

Default: not set

The theme folder for login_option_enabled 5, for example /etc/opennds/themes/cafe. ``opennds theme_copy <name>`` makes a new one. If it is not set or is not a folder, the built-in pages are used and a warning is logged. See :doc:`themes`.

``option theme_path '/etc/opennds/themes/cafe'``

.. _set-login-fields:

login_fields - Fields of the Login Page
***************************************

Default: not set (a username and an email address, both required)

The fields that the built-in login page (login_option_enabled 2) asks for. One ``list login_fields`` entry per field, in the order shown on the page:

``name|type|required|label|max length``

* ``name`` - the name of the form field, also its name in the custom string and the log. A lower case letter, then lower case letters, digits and ``_``, at most 32 characters. The names fas, continue, terms, show_terms, lang, agreed, welcome and before are used by the portal and cannot be used.
* ``type`` - ``text``, ``email`` (must contain an @), ``tel`` (digits, spaces and + - ( )), ``number`` (digits only) or ``checkbox``.
* ``required`` - ``required`` or ``optional``. A required checkbox must be ticked.
* ``label`` - the text shown by the field. If it is the key of a string in the language files (for example ``login.email``), the visitor sees the string in their language. Otherwise it is shown as it is, in every language. If it is left out, the name is used.
* ``max length`` - the longest value, in bytes, from 1 to 128. The default is 64. A checkbox ignores it.

At most 8 fields are used, and all the values together can be at most 512 bytes. A control character in a value is refused. An entry that is not good (a bad name, type or length, a name used twice, or a ninth field) is left out and a warning is logged. If no entry is good, the username and email fields are used. If a visitor sends a value that is not accepted, the login page is shown again with a message, and the values that can be shown again are kept. The terms of service box is always asked for.

``list login_fields 'username|text|required|login.username|64'``

``list login_fields 'email|email|required|login.email|128'``

``list login_fields 'room|text|optional|Room number|16'``

``list login_fields 'news|checkbox|optional|Send me news by email'``

When the option is set, every login is passed to BinAuth in the custom string as the name=value pairs of the fields, in the order of the list, separated by spaces. The ``username`` field is written as ``username=`` and the field called ``email`` as ``emailaddress=``, as the v11 login ThemeSpec did, and a checkbox is ``yes`` or ``no``. A space, ``=``, ``&`` or ``%`` in a value is written as ``%20``, ``%3D``, ``%26`` or ``%25``. For the list above, the custom string is, for example:

``username=Ann%20Lee emailaddress=ann@example.com room=12 news=yes``

The custom string is sent to the binauth script base64 encoded, as before. If the custom string would be longer than 760 bytes (before base64) the login is refused and the error page is shown. Without the option, the custom string is as it was before, ``username=<name> emailaddress=<email>``, with the values as typed.

The log line for the login has the same pairs, ``user=`` for the username field, for example ``user-email-login, user=Ann Lee, email=ann@example.com, room=12, news=yes, status=authenticated, mac=...``. See :doc:`pages`.

.. _set-language:

language - Language
*******************

Default: en

The language a visitor sees first on the portal pages, if they have not already chosen one and their browser's Accept-Language header does not match an offered language. Thirty languages are installed (see :doc:`pages`), and any you add in /etc/opennds/lang (see Adding a language on the Built-in Portal Pages page).

A visitor can choose another language at the bottom of each page.

``option language 'de'``

.. _set-languages:

languages - Languages Offered
*****************************

Default: all installed languages

The languages offered at the bottom of each page. With only one, no choice is shown.

``list languages 'de'``

``list languages 'en'``

.. _set-terms:

terms_operator, terms_email, terms_retention - Terms of Service Details
***********************************************************************

Defaults: the gateway name, "the network operator" and 90 days (in the visitor's language)

Filled in on the terms of service page. ``terms_retention`` is a duration such as ``30 days`` or ``24 hours``, and is shown in the visitor's language. See :doc:`pages`.

``option terms_operator 'Example Cafe'``

``option terms_email 'wifi@example.com'``

``option terms_retention '30 days'``

.. _set-brand:

brand_logo, brand_banner, brand_text, brand_link, brand_link_text - Branding
****************************************************************************

Defaults: images/logo.png, images/splash.jpg, no text and no link

The logo, banner picture, a line of text and a footer link of the built-in pages. See :doc:`pages`.

``option brand_logo 'images/cafe-logo.png'``

``option brand_banner 'images/cafe-banner.jpg'``

``option brand_text 'Free Wi-Fi for our customers'``

``option brand_link 'https://cafe.example.com/'``

``option brand_link_text 'Our menu'``

.. _set-brand-extended:

brand_colour, brand_background_colour, brand_background_image, brand_footer_text - Extended branding
***************************************************************************************************

Defaults: none (the colours and pictures of splash.css)

* ``brand_colour`` - the colour of the buttons and links, ``#rgb`` or ``#rrggbb``. The text on the buttons is black or white, whichever reads better on that colour.
* ``brand_background_colour`` - the colour of the page background (only the background), ``#rgb`` or ``#rrggbb``.
* ``brand_background_image`` - a picture for the page background: a file under webroot or an http(s) address, as ``brand_logo``.
* ``brand_footer_text`` - a line of text in the footer, at most 200 characters.

A colour that is not ``#rgb`` or ``#rrggbb`` is not used, and a warning is logged. See :doc:`pages`.

``option brand_colour '#1b4f86'``

``option brand_background_colour '#e8eef5'``

``option brand_background_image 'images/cafe-background.jpg'``

``option brand_footer_text 'Example Cafe, 1 High Street'``

.. _set-prefetch-resources:

prefetch_resources - Prefetch Resources
***************************************

Default: 0

``1``: the brand pictures (``brand_logo``, ``brand_banner`` and ``brand_background_image``) given as http(s) addresses are downloaded by the router into RAM, [tmpfs_dir]/ndsremote/brand, and served by openNDS, so their server does not need to be in the walled garden. The server's certificate is always checked (install ca-bundle); a download whose certificate cannot be checked fails. They are downloaded when openNDS starts, again every ``remotes_refresh_interval`` minutes if that is set, and a missing picture is tried again after 1, 2 and 5 minutes, then every 15 minutes. If a download fails, the last good copy is kept; if there is none, the default picture is used (no picture for the background). A download that works is logged at notice level (for example ``brand_logo: downloaded [url] to [file] (211x71)``). A download that fails is logged as an error with the cause: the name lookup failed, the connection failed, the server certificate failed the check (with the reason, such as an expired certificate), a bad HTTP status, a timeout, or a picture that is too large or fails the picture checks.

``0``: the visitor's browser fetches the pictures from their server, which must be in the walled garden.

``option prefetch_resources '1'``

.. _set-pagesdir:

pagesdir - Pages Folder
***********************

Default: /usr/lib/opennds/pages

The folder with the page templates, the language files and the terms of service. Set it only to use your own copy of the pages.

``option pagesdir '/etc/mypages'``

.. _allow-preemptive-authentication:

allow_preemptive_authentication - Allow Preemptive Authentication
*****************************************************************

Default: 1 - Enabled

Disable by setting to 0

This allows the opennds command to preemptively authorise **connected** clients that have not entered the preauthenticated state.

This is useful for example with IoT devices that do not have CPD (captive portal detection)

or for a FAS to manage inter-captive-portal roaming by making use of a centralised database of client validations.

Example:

``option allow_preemptive_authentication '0'``

.. _themespec-path:

themespec_path - ThemeSpec Path
*******************************

Default: None

Required when when login_option_enabled is set to '3'

Note: login_option_enabled '1' and '2' are built in and need no themespec.

The v11 example ThemeSpec scripts (theme_click-to-continue-basic.sh, theme_user-email-login-basic.sh and the two custom-placeholders versions) are no longer installed. They are in the openNDS source, in community/themespec/theme_v11_examples, with instructions.

Sets the ThemeSpec file path to be used when login_option_enabled '3'

The ThemeSpec script makes use of lists of custom parameters, custom variables, custom image urls and custom files and is used to generate the dynamic splash page sequence.

The ThemeSpec file will normally reside in /usr/lib/opennds/ but can be anywhere accessible to openNDS.

The file must be flagged as executable and have the correct shebang for the default shell.

``option themespec_path '/usr/lib/opennds/<filename>'``

.. _dhcp-leases-file:

dhcp_leases_file - DHCP Leases File
***********************************

Default: Try /tmp/dhcp.leases, /var/lib/misc/dnsmasq.lease or /var/db/dnsmasq.leases

The file containing the list of active DHCP leases.

Example:

``option dhcp_leases_file '/tmp/dhcp.leases.special'``

.. _set-refresh-interval-for-downloads:

remotes_refresh_interval - Refresh interval for downloads
*********************************************************

Set refresh interval for downloaded remote files (in minutes)

Default 0

A setting of 0 (zero) means refresh is disabled.

This is useful for providing automated refreshing of informational or advertising content. Should the remote resources become unavailable, current versions will continue to be used.

The images in fas_custom_images_list and the files in fas_custom_files_list are downloaded by openNDS itself (``opennds download``), when a themespec or a custom status page script is in use. Images are saved in [tmpfs_dir]/ndsremote (reached by the pages as /ndsremote/<name>) and files in [tmpfs_dir]/ndsdata. An entry such as ``logo_png=https://example.com/logo.png`` is saved as logo.png. Addresses can be http, https (the server's certificate is always checked; install ca-bundle) or file:///<path on the router>. A file larger than 2 MB is not downloaded. Errors are written to the openNDS log.

``opennds download`` gets the missing files, ``opennds download 1`` gets them all again.

Example, set to twelve hours (720 minutes):

``option remotes_refresh_interval '720'``

.. _use-outdated-libmicrohttpd-mhd:

use_outdated_mhd - Use outdated libmicrohttpd (MHD)
***************************************************

Default 0 (Disabled)

**Warning**: enabling this *may* cause instability or in the worst case total failure - it would be better to upgrade MHD.

**Use at your own risk.**

Older versions of MHD use an older version of the MHD API and may not run correctly or fail.

Older versions of MHD convert & and + characters to spaces when present in form data. This can make a PreAuth or BinAuth impossible to use for a client if form data contains either of these characters eg. in username or password.

*There may well be other issues with older versions.*

MHD versions earlier than 0.9.71 are detected.

If this option is set to 0 (default), NDS will terminate if MHD is earlier than 0.9.71

If this option is set to 1, NDS will attempt to start and log an error.

``option use_outdated_mhd '1'``

.. _maximum-page-size-to-be-served-by-mhd:

max_page_size - Maximum Page Size to be served by MHD
*****************************************************

Default 10240 bytes

Minimum value 1024 bytes

Maximum - limited only by free RAM in the router

This sets the maximum number of bytes that will be served per page by the MHD web server.

Setting this option is useful:

	1. To reduce memory requirements on a resource constrained router
	2. To allow large pages to be served where memory usage is not a concern

Example:

``option max_page_size '4096'``

.. _set-the-mhd-webroot:

webroot - MHD WebRoot
*********************

Default: /etc/opennds/htdocs

The local path where the system css file, and other static page content resides.

ie. Serve the file splash.css from this directory

Example:

``option webroot '/etc/opennds/htdocs'``

.. _set-the-gatewayinterface:

gatewayinterface - Gateway Interface
************************************

Default: br-lan

Use this option to set the device opennds will bind to.

The value must be a bridge device name such as br-lan, and the bridge must have an IPv4 address.

If the interface does not exist, is not a bridge, or has no IPv4 address, openNDS stays dormant (see auto_run) and checks again every 15 seconds. An interface that gets its address later, for example by DHCP, is picked up without a restart.

In OpenWrt this is normally br-lan.

``option gatewayinterface 'br-lan'``

If gatewayinterface is set to a VLAN device such as br-lan.11, the dormant log says that it is a VLAN device rather than a bridge, and gives the bridge to create. See :ref:`dsa-vlan-filtering-bridge`.

.. _dsa-vlan-filtering-bridge:

Using openNDS with a DSA VLAN-filtering bridge
==============================================

openNDS manages a bridge, so gatewayinterface must be a bridge device. A VLAN device such as br-lan.11 is not a bridge, and openNDS stays dormant if gatewayinterface is set to it.

On OpenWrt routers with a DSA switch, LuCI normally puts the LAN ports in one VLAN-filtering bridge, br-lan, and a VLAN is then reached through a VLAN device such as br-lan.11. To the administrator that VLAN device is the guest network, but it is not a bridge. On DSA switches, adding the VLAN devices of the switch ports themselves, such as lan1.11, directly to a second bridge fails in the kernel driver while the port is in the VLAN-filtering br-lan, so wrapping the existing br-lan.11 in a bridge is the clean approach.

Keep the existing bridge-vlan 11 section and the br-lan.11 device, and add a bridge whose only port is br-lan.11. In ``/etc/config/network``:

.. code-block:: text

   config device
   	option name 'br-guests'
   	option type 'bridge'
   	list ports 'br-lan.11'

Then change the guests interface to use the new bridge:

.. code-block:: text

   config interface 'guests'
   	option device 'br-guests'

In ``/etc/config/opennds`` set gatewayinterface to the new bridge:

.. code-block:: text

   option gatewayinterface 'br-guests'

The firewall zone and DHCP settings of the guests interface stay unchanged, because the interface name, guests, does not change. After the change, ``service network reload`` applies it. When the log lists br-guests as a candidate gateway interface, set ``option auto_run '1'``.

The same change in LuCI:

#. Go to Network, then Interfaces, then the Devices tab, and click Add device configuration. Choose Bridge device, name it br-guests, and add br-lan.11 as a bridge port.
#. Edit the guests interface and set its Device to br-guests.
#. Save and apply, then set ``option gatewayinterface 'br-guests'`` in ``/etc/config/opennds``.

.. _set-the-gatewayport:

gatewayport - Gateway Port
**************************

Default: 2050

openNDS's own http server (MHD) uses the gateway address as its IP address.

This option sets the port it listens to.

Example:

``option gatewayport '2080'``

.. _set-the-gatewayname:

gatewayname - Gateway Name
**************************

Default: openNDS

gatewayname is used as an identifier for the instance of openNDS

It is displayed on the default splash page sequence for ThemeSpec and the example php scripts.

It is particularly useful in the case of a single remote FAS server that serves multiple openNDS sites, allowing the FAS to customise its response for each site.

Note: The single quote (or apostrophe) character ('), cannot be used in the gatewayname.

If it is required, use the htmlentity &#39; instead.

For example:

``option gatewayname 'Bill's WiFi'`` is invalid.

Instead use:

``option gatewayname 'Bill&#39;s WiFi'``

Example:

``option gatewayname 'OpenWrt openNDS'``

.. _serial-number-suffix-enable:

enable_serial_number_suffix - Serial Number Suffix Enable
*********************************************************

Appends a serial number suffix to the gatewayname string.

openNDS constructs a serial number based on the router mac address and adds it to the gatewayname

Default: 1 (enabled)

To disable, set to 0

Example:

``option enable_serial_number_suffix '0'``

.. _set-gatewayfqdn:

gatewayfqdn - Gateway FQDN
**************************

Default: status.client

This is the simulated FQDN used by a client to access the Client Status Page

If not set, the Status page can be accessed at: http://gatewayaddress:gatewayport/

Warning - if set, services on port 80 of the gateway will no longer be accessible (eg Luci AdminUI)

By default, the Error511/Status page will be found at http://status.client/ by a redirection of port 80 to http://gatewayaddress:gatewayport/

dnsmasq answers the name with the gateway IPv4 address, and with the gateway IPv6 address for IPv6 clients. The portal uses the name: the splash page redirect, the links and forms on the portal pages, and the DHCP option 114 (RFC 8910) captive portal URL. Links and forms on a page keep the host and port the client used, so a page reached at http://status.client:2050/ (the splash redirect) links to that origin, while a page opened at http://status.client/ (port 80) links without a port. A client that opens the portal by one of the gateway's addresses (for example http://192.168.1.1:2050/) is served as before and its links use that address. If the name is disabled, the links use the addresses.

Disable GatewayFQDN by setting the option to 'disable'

ie:

``option gatewayfqdn 'disable'``

Alternate Useful Example:

``option gatewayfqdn 'login.page'``

.. _set-statuspath:

statuspath - Status Path
************************

Default: none (the built-in status and 511 pages)

A custom script to make the client status page and the 511 (please log in) page. See :doc:`clientstatus`.

Custom status page scripts are supported in v12 but are deprecated. Setting statuspath to '/usr/lib/opennds/client_params.sh' (the v11 default) gives the built-in pages.

``option statuspath '/mycustomscripts/custom_client_params.sh'``

.. _set-maxclients:

maxclients - Max Clients
************************

Default 250

The maximum number of clients allowed to connect.

**This should be less than or equal to the number of allowed DHCP leases.** set for the router's dhcp server.

Example:

``option maxclients '500'``

Packet Marking Compatibility
****************************

openNDS uses specific HEXADECIMAL values to mark packets used by nftables as a bitwise mask.

This mask can conflict with the requirements of other packages.

However the defaults are fully compatible with the defaults used in mwan3 and sqm

Any values set here are interpreted as in hex format.

Option: fw_mark_authenticated
=============================

Default: 30000 (0011|0000|0000|0000|0000 binary)

Option: fw_mark_trusted
=======================

Default: 20000 (0010|0000|0000|0000|0000 binary)

Option: fw_mark_blocked (deprecated)
====================================

Default: 10000 (0001|0000|0000|0000|0000 binary)

Examples:

``option fw_mark_authenticated '30000'``

``option fw_mark_trusted '20000'``

``option fw_mark_blocked '10000'``



