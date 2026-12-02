Using ndsctl
############

In openNDS v12 the command is ``opennds``, and ``ndsctl`` is kept as a compatibility wrapper for it, so existing scripts keep working: ``ndsctl <command>`` runs the same code as ``opennds <command>``. ``opennds help`` (or ``ndsctl help``) lists every command, including the newer ones such as ``opennds faskey`` (see :doc:`fas_api`) and ``opennds enrol`` (see :doc:`enrol`). Some command line options:

* To print to stdout the status of the openNDS daemon as JSON (gateway details, totals, clients and trusted MAC addresses; the gateway fields are in a ``gateway`` object):

    ``/usr/bin/ndsctl status``

    The same command is ``opennds status``. Besides the IPv4 web server, the ``gateway`` object has the address IPv6 clients are sent to (``gatewayaddress6``) and its kind (``gatewayaddress6_kind``: global, router ULA, other ULA or none). See :doc:`traffic`.

* To print the same status as a human-readable table (labels and values aligned; one compact line per client, with extra detail lines when needed):

    ``/usr/bin/ndsctl status table``

    IPv6 client addresses are shown on an ``IPv6:`` detail line.

* To print to stdout the list of clients and trusted devices in json format:

    ``/usr/bin/ndsctl clients``

* To print to stdout the details of a particular client in json format (This is particularly useful if called from a FAS or Binauth script.):

    ``/usr/bin/ndsctl clients [mac|ip|token|hid]``

    A client is one device (one MAC address). ``"ip"`` is its IPv4 address, or its first IPv6 address if it has not used IPv4. ``"ip6"`` lists its IPv6 addresses (global and ULA, at most 8, oldest first), learned from its requests and from the neighbour table. Any of its addresses finds it.

    Each client also has ``"gatewayaddress6"``, the address and port IPv6 clients are sent to (``""`` if none), and ``"gatewayaddress6_kind"``: ``global``, ``router ULA``, ``other ULA`` or ``none``.

    *Note: clients that are not in the preauthenticated state (ie CPD has not triggered redirection) will not be authenticated unless the configuration option "allow_preemptive_authentication" is enabled.*

* ``ndsctl json`` and ``opennds json`` (with or without a client id) still work as before, and are deprecated. Use ``clients`` instead. They print a deprecation warning on stderr, and the JSON object starts with ``"Warning":"deprecated - use opennds clients command"``.

* To authenticate client given their IP or MAC address:

    ``/usr/bin/ndsctl auth IP|MAC``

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


For details, run ``opennds help``. (Note that the effect of ndsctl commands does not persist across openNDS restarts.)

