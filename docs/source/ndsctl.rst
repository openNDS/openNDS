Using ndsctl
############

In openNDS v12 the command is ``opennds``, and ``ndsctl`` is deprecated. It is kept as a compatibility wrapper for it, so existing scripts keep working, and is planned to be removed in a later version: ``ndsctl <command>`` runs the same code as ``opennds <command>``. ``opennds help`` (or ``ndsctl help``) lists every command, including the newer ones such as ``opennds faskey`` (see :doc:`fas_api`) and ``opennds enrol`` (see :doc:`enrol`). Some command line options:

* To print to stdout the status of the openNDS daemon as JSON (gateway details, totals, clients, trusted MAC addresses and preemptive MAC addresses; the gateway fields are in a ``gateway`` object):

    ``/usr/bin/ndsctl status``

    The same command is ``opennds status``. The ``gateway`` object starts with these fields, in this order. Every value is a quoted string, and a value that is not known is an empty string (never ``null``):

    * ``version``: the openNDS version, such as ``12.0.0beta``.
    * ``package_version``: the version of the package that was installed, such as ``12.0.0~7283-r1`` (the OpenWrt package version and release). If the build did not set it, it is the same as ``version``.
    * ``build_commit``: the short (7 character) git commit the binary was built from, or ``""`` if that was not known when it was built.
    * ``pid``: the process id of the running daemon.
    * ``crypto``: the crypto library the daemon uses (mbedtls or openssl) and its version.
    * ``running_sha256``: the SHA-256 of the daemon binary that is running. It is taken once, when the daemon starts.
    * ``installed_sha256``: the SHA-256 of ``/usr/bin/opennds`` as it is now. It is taken again only when the size or modification time of that file changes, and is ``""`` if the file cannot be read.
    * ``restart_needed``: ``"1"`` only if both hashes are known and they differ, so a new openNDS binary has been installed and the running daemon should be restarted. Otherwise ``"0"``. It looks at the daemon binary only, not at scripts, pages or the configuration.
    * ``enabled`` and ``auto_run``: ``"1"`` or ``"0"``, as the options are set in ``/etc/config/opennds`` now (they are read again each time, so a change shows before openNDS is restarted; ``enabled`` is only acted on when openNDS starts, and ``auto_run`` only while openNDS waits to be started). The defaults are ``enabled`` 1 and ``auto_run`` 0.
    * ``portal_type``: how clients are given their login page. ``local``: the built-in pages or a ThemeSpec on this router (``login_option_enabled`` 1 or more, including the default click to continue page, and also when ``login_option_enabled`` replaces a configured FAS). ``local_fas``: a FAS (forwarding authentication service) that runs on this router. ``external``: a FAS on another host.
    * ``login_option``: the value of option ``login_option_enabled``, as a decimal string (``"0"`` to ``"6"``).
    * ``label_mac``: the MAC address printed on the label of the device, in lowercase ``xx:xx:xx:xx:xx:xx``, or ``""`` if it cannot be found. It is not the current MAC address of the gateway interface. See below.

    ``ip_range`` is no longer in the status. The option ``gateway_iprange`` is still accepted in an old configuration, but it has no effect on the firewall.

    The ``fas`` object (Secure Level, URL, gateway hash and enrolment) is shown only when a FAS is really in use: ``login_option_enabled`` is 0 and a FAS port is set. Otherwise ``fas`` is the string ``"Disabled"``. When ``login_option_enabled`` is more than 0, a configured FAS port of 443 is overridden by the daemon to the gateway port, but clients are given the local pages, so the status does not show a FAS.

    The label MAC address is looked for in this order, and the first valid address that is not all zero is used: the device tree (the node named by ``aliases/label-mac-device`` under ``/sys/firmware/devicetree/base``, then ``/proc/device-tree``; its ``mac-address``, else its ``local-mac-address``); ``label_macaddr`` in the ``system`` section of ``/etc/board.json``; option ``label_macaddr`` in the first ``system`` section of ``/etc/config/system``; the permanent MAC address of the WAN device (``network.wan.device``); the permanent MAC address of the first of ``eth1``, ``eth0``, ``lan0`` and ``lan1`` that has a universally administered address; and last the permanent MAC address of the first Ethernet interface. A permanent address is the one the hardware reports, or the sysfs address when the kernel did not assign it at run time. It is read directly: no shell and no ``ip`` command are used.

    Besides the IPv4 web server, the ``gateway`` object has the address IPv6 clients are sent to (``gatewayaddress6``) and its kind (``gatewayaddress6_kind``: global, router ULA, other ULA or none). See :doc:`traffic`.

    After the clients object, the status has the configured trusted MAC addresses (``trusted_list_length`` and ``trusted``) and the configured UCI ``preemptivemac`` list (``preemptive_list_length`` and ``preemptive``). Each length is a quoted decimal string. Each array is a list of MAC address strings in lowercase ``xx:xx:xx:xx:xx:xx``. The lists show the configured addresses, not whether a client is currently authenticated.

* To print a short human-readable summary of the status:

    ``/usr/bin/ndsctl status table``

    The summary shows the openNDS version, the uptime, the gateway name and managed interface, whether the upstream is online, the portal type and the login option, and the number of clients, with how many of them are authenticated and how many are preauthenticated. Then it has one line per client: its MAC address, IPv4 address, state, and the download and upload of this session in kB. The first line is a hint: ``Short status. Full table: opennds status table full   JSON: opennds status``.

* To print the same status as a full human-readable table (labels and values aligned; one compact line per client, with extra detail lines when needed):

    ``/usr/bin/ndsctl status table full``

    The first line is a hint: ``Full status. Short table: opennds status table   JSON: opennds status``. After it, the table starts with the same identity values as the JSON (``Version:``, ``Package version:``, ``Build commit:``, ``PID:``, ``Crypto:``, ``Running SHA-256:``, ``Installed SHA-256:``, ``Restart needed:``, ``Enabled:``, ``Auto run:``, ``Portal type:``, ``Login option:`` and ``Label MAC:``). The FAS lines are shown only when a FAS is really in use, as above; otherwise the table has ``FAS: Disabled``. IPv6 client addresses are shown on an ``IPv6:`` detail line, one address per line, with the later addresses lined up under the first; a client with no IPv6 address has no ``IPv6:`` line. After the client table, ``Trusted MAC addresses`` and ``Preemptive MAC addresses`` each list the configured addresses, or ``none``.

* To print to stdout the list of clients and trusted devices in json format:

    ``/usr/bin/ndsctl clients``

* To print to stdout the details of a particular client in json format (This is particularly useful if called from a FAS or Binauth script.):

    ``/usr/bin/ndsctl clients [mac|ip|token|hid]``

    ``"idle_timeout"`` is the idle timeout of the client in minutes, or ``"null"`` if there is none. For an authenticated client it is the client's own value, or ``authidletimeout``; for a preauthenticated client it is ``preauthidletimeout``. ``"idle_timeout_source"`` is ``"client"`` if the client has its own idle timeout, or ``"global"`` if the option applies. ``opennds status table full`` shows the same as ``Idle timeout``.

    A client is one device (one MAC address). ``"ip"`` is its IPv4 address, or its first IPv6 address if it has not used IPv4. ``"ip6"`` lists its IPv6 addresses (global and ULA, at most 8, oldest first), learned from its requests and from the neighbour table. Any of its addresses finds it. Its IPv6 addresses are printed one per line, and an empty list is printed as ``[]``.

    Each client also has ``"gatewayaddress6"``, the address and port IPv6 clients are sent to (``""`` if none), and ``"gatewayaddress6_kind"``: ``global``, ``router ULA``, ``other ULA`` or ``none``.

    *Note: clients that are not in the preauthenticated state (ie CPD has not triggered redirection) will not be authenticated unless the configuration option "allow_preemptive_authentication" is enabled.*

* ``ndsctl json`` and ``opennds json`` (with or without a client id) still work as before, and are deprecated. Use ``clients`` instead. They print a deprecation warning on stderr, and the JSON object starts with ``"Warning":"deprecated - use opennds clients command"``.

* To authenticate client given their IP or MAC address:

    ``/usr/bin/ndsctl auth IP|MAC``

    The full form sets the values for this client. Every argument after the first is optional, and 0 or an empty string ("") means the global setting:

    ``/usr/bin/ndsctl auth IP|MAC|TOKEN sessiontimeout uploadrate downloadrate uploadquota downloadquota customstring idletimeout``

    sessiontimeout and idletimeout are in minutes, rates in kb/s and quotas in kB. idletimeout, the last argument, is how long this client may be idle before it is deauthenticated; 0, "" or no argument means the global ``authidletimeout`` option (see :ref:`authidletimeout`). It comes after customstring, so use "" for customstring if there is none. Scripts written before idletimeout was added work unchanged. Example, for 30 minutes of idle time:

    ``/usr/bin/ndsctl auth 10.13.1.138 1400 300 1500 500000 1000000 "" 30``

* To deauthenticate a currently authenticated client given their IP or MAC address:

    ``/usr/bin/ndsctl deauth IP|MAC``

* To b64encode a plain text string:

    ``/usr/bin/ndsctl b64encode "character string"``

* To b64decode a b64encoded string:

    ``/usr/bin/ndsctl b64decode "b64encodedstring"``

* To show the current verbosity of logged messages, or to set it to n (0 to 3):

    ``/usr/bin/ndsctl debuglevel``

    ``/usr/bin/ndsctl debuglevel n``

  * debuglevel 0 : Silent (only LOG_ERR and LOG_EMERG messages will be seen, otherwise there will be no logging.)
  * debuglevel 1 : LOG_ERR, LOG_EMERG, LOG_WARNING and LOG_NOTICE
  * debuglevel 2 : debuglevel 1 + LOG_INFO
  * debuglevel 3 : debuglevel 2 + LOG_DEBUG (this is the default level).

  With no argument, the current level is printed. A value other than 0 to 3 is refused.

* To test, enable or disable auto_run (an ``opennds`` command, not available as ``ndsctl``):

    ``opennds auto_run test``

    ``opennds auto_run enable``

    ``opennds auto_run disable``

    ``test`` starts openNDS for this boot only, without changing the config; a reboot or power cycle returns to the committed auto_run value. ``enable`` commits auto_run to 1 and starts openNDS if it is not already running. ``disable`` commits auto_run to 0, and if the portal is running it becomes dormant now. Each action asks ``Do you want to continue? [yes/no]``; only the exact answer ``yes`` proceeds. See :ref:`set-auto-run`.

* To see the state of email (the block lists, and with email on the options, queue, counts and the last error):

    ``opennds email_status``

* To list the blacklisted devices (MAC addresses, learned and from ``/etc/opennds/mac_blacklist``), check one, or remove a learned one (its blocked attempts too, and its records in the mailbox):

    ``opennds blacklist``

    ``opennds blacklist <mac>``

    ``opennds blacklist <mac> remove``

* To list the learned blocked (bounced) email addresses with the block list counts, check an address (against them and the block lists), or remove a learned one (and its bounces and records in the mailbox):

    ``opennds blocklist``

    ``opennds blocklist <address>``

    ``opennds blocklist <address> remove``

* To print the email log, ``<log_mountpoint>/opennds/email_log.log`` (an ``opennds`` command, not available as ``ndsctl``), or to keep printing new lines as they are written:

    ``opennds read_email_log``

    ``opennds read_email_log -f``

  See :doc:`email`.

* To send a test message and log in to the mailbox with the settings in ``/etc/config/opennds_email`` (an ``opennds`` command, not available as ``ndsctl``; it works without the daemon):

    ``opennds email_test <address>``

  See :doc:`email`.

For details, run ``opennds help``. (Note that the effect of ndsctl commands does not persist across openNDS restarts, except ``opennds auto_run enable`` and ``opennds auto_run disable``, which change the committed auto_run option.)

