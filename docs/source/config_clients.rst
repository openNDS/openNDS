Configuration Options - Clients and Timeouts
############################################

Client timeouts in minutes
**************************

.. _preauthidletimeout:

preauthidletimeout - Preauthenticated Idle Timeout
==================================================

Default 30

This is the time in minutes after which a client is disconnected if not authenticated.

ie the client has not attempted to authenticate for this period.

Example:

``option preauthidletimeout '60'``

.. _authidletimeout:

authidletimeout - Authenticated Idle Timeout
============================================

Default 120

This is the time in minutes after which an idle client is disconnected
ie the client has not used the network access for this period

Example:

``option authidletimeout '60'``

A single client can have its own idle timeout instead, set to a number of minutes when the client is authenticated: by BinAuth (the ``idletimeout`` variable), by a FAS (the idletimeout field of a level 3 auth list entry, or BinAuth for levels 0 to 2), by the optional last argument of ``opennds auth`` (or ``ndsctl auth``, see :doc:`ndsctl`), by a ThemeSpec (the ``idletimeout`` variable), or by ``idletimeout`` in a ``preemptivemac`` entry. A client idle timeout of 0, or none, means this global authidletimeout value applies. The idle timeout of each client is shown by ``opennds status`` and ``opennds clients``. When the client's idle timeout is reached the client is deauthenticated with the same ``idle_deauth`` reason and BinAuth event as for authidletimeout.

If BinAuth gives a non-zero idle timeout, it replaces the one given by the other routes, as it does for rates and quotas.

The idle timeout is a policy for the operator to explain in the terms. It is not shown on the visitor's status page, which does not show the global authidletimeout either.

.. _session-timeout:

sessiontimeout - Session Timeout
================================

Default 1440 minutes (24 hours).

This is the interval after which clients are forced out (a value of 0 means never).

Clients will be deauthenticated at the end of this period.

Example: Set to 20 hours (1200 minutes).

``option sessiontimeout '1200'``

.. _set-the-checkinterval:

checkinterval - Check Interval
******************************

The interval in seconds at which openNDS checks client timeouts, quota usage and runs watchdog checks.

Default: 15 seconds (one quarter of a minute).

Example: Set to 30 seconds.

``option checkinterval '30'``

.. _trusted-clients:

trustedmac - Trusted Clients
****************************

A list of the MAC addresses of trusted client devices.

Trusted clients are granted immediate and unconditional access and do not require authentication.

Trusted client data usage is not recorded and no quotas or timeouts are applied.

See "Pre-emptive Clients" for conditional access for "trusted" clients.

.. note::
 Be aware that most mobile devices randomise their mac address for each wireless network encountered.

Example:

``list trustedmac '00:00:C0:01:D0:0D'``

``list trustedmac '00:00:C0:01:D0:1D'``

.. _pre-emptive-clients:

preemptivemac - Pre-emptive Clients
***********************************

A list of the MAC addresses and access conditions of pre-emptively authenticated client devices.

Unlike Trusted Clients, Pre-emptive clients have their data usage monitored. Quotas and timeouts are applied.

Pre-emptive clients are logged both locally and in remote fas servers in the same way as normal validated clients.

Pre-emptive Authentication must be enabled (default). See "allow_preemptive_authentication".

  Default: Not Set

.. note::
 Be aware that most mobile devices randomise their mac address for each wireless network encountered.

List parameters will be mac, sessiontimeout, uploadrate, downloadrate, uploadquota, downloadquota, idletimeout (minutes, see :ref:`authidletimeout`) and custom. The ";" character is used as a parameter separator.

List parameters set to "0" or omitted are set to the global or default value.

Pre-emptive clients are logged both locally and in remote fas servers in the same way as normal validated clients.

Examples:

``list preemptivemac 'mac=00:00:C0:01:D0:01;sessiontimeout=1200;uploadrate=200;downloadrate=0;uploadquota=0;downloadquota=0;custom=custom string for preemptivemac1'``

``list preemptivemac 'mac=00:00:D0:01:D0:02;sessiontimeout=1000;uploadrate=200;downloadrate=800;uploadquota=0;downloadquota=0;custom=custom string for preemptivemac2'``

``list preemptivemac 'mac=00:00:E0:01:D0:03;sessiontimeout=4200;uploadrate=100;downloadrate=0;uploadquota=0;downloadquota=0;custom=custom_string_for_preemptivemac3'``

An entry with its own idle timeout of 30 minutes:

``list preemptivemac 'mac=00:00:F0:01:D0:04;sessiontimeout=0;idletimeout=30'``


.. _dhcp-option-114-enable-rfc8910:

dhcp_default_url_enable - Dhcp option 114 Enable - RFC8910
**********************************************************

Sends "default_url" (dhcp option 114) with all replies to dhcp requests

Required for RFC8910 Captive Portal Identification

Default 1 (enabled)

To disable, set to 0

Example:

``option dhcp_default_url_enable '0'``
