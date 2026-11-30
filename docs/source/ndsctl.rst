Using ndsctl
############

In openNDS v12 the command is ``opennds``, and ``ndsctl`` is kept as a compatibility wrapper for it, so existing scripts keep working: ``ndsctl <command>`` runs the same code as ``opennds <command>``. ``opennds help`` (or ``ndsctl help``) lists every command, including the newer ones such as ``opennds faskey`` (see :doc:`fas_api`) and ``opennds enrol`` (see :doc:`enrol`). Some command line options:

* To print to stdout the status of the openNDS daemon:

    ``/usr/bin/ndsctl status``

* To print to stdout the list of clients and trusted devices in json format:

    ``/usr/bin/ndsctl json``

* To print to stdout the details of a particular client in json format (This is particularly useful if called from a FAS or Binauth script.):

    ``/usr/bin/ndsctl json [mac|ip|token|hid]``

    A client is one device (one MAC address). ``"ip"`` is its IPv4 address, or its first IPv6 address if it has not used IPv4. ``"ip6"`` lists its IPv6 addresses (global and ULA, at most 8, oldest first), learned from its requests and from the neighbour table. Any of its addresses finds it. ``ndsctl status`` shows them on an ``IPv6:`` line.

    *Note: clients that are not in the preauthenticated state (ie CPD has not triggered redirection) will not be authenticated unless the configuration option "allow_preemptive_authentication" is enabled.*

* To authenticate client given their IP or MAC address:

    ``/usr/bin/ndsctl auth IP|MAC``

* To deauthenticate a currently authenticated client given their IP or MAC address:

    ``/usr/bin/ndsctl deauth IP|MAC``

* To b64encode a plain text string:

    ``/usr/bin/ndsctl b64encode "character string"``

* To b64decode a b64encoded string:

    ``/usr/bin/ndsctl b64decode "b64encodedstring"``

* To set the verbosity of logged messages to n:

    ``/usr/bin/ndsctl debuglevel n``

  * debuglevel 0 : Silent (only LOG_ERR and LOG_EMERG messages will be seen, otherwise there will be no logging.)
  * debuglevel 1 : LOG_ERR, LOG_EMERG, LOG_WARNING and LOG_NOTICE (this is the default level).
  * debuglevel 2 : debuglevel 1 + LOG_INFO
  * debuglevel 3 : debuglevel 2 + LOG_DEBUG

  All other levels are undefined and will result in debug level 3 being set.


For details, run ``opennds help``. (Note that the effect of ndsctl commands does not persist across openNDS restarts.)

