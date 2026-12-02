Debugging openNDS
#####################

Logging
*******

openNDS supports four levels of debugging.

  * debuglevel 0 : Silent (only LOG_ERR and LOG_EMERG messages will be seen, otherwise there will be no logging.)
  * debuglevel 1 : LOG_ERR, LOG_EMERG, LOG_WARNING and LOG_NOTICE
  * debuglevel 2 : debuglevel 1 + LOG_INFO
  * debuglevel 3 : debuglevel 2 + LOG_DEBUG (this is the default level).

  All other levels are undefined and will result in debug level 3 being set.

 To see maximally verbose debugging output from openNDS, set log level to 3.

 On OpenWrt, you can use the following commands:

 .. code::

  uci set opennds.@opennds[0].debuglevel='3'
  uci commit opennds
  service opennds restart

 Messages of type err and notice go to syslog, where you can view them with the logread command, and to the openNDS log. Messages of type info and debug go to the openNDS log only. Each line is prefixed with a message count after ``opennds[<pid>]:``, as in ``[1]``. Read the openNDS log with ``opennds read_log``, or ``opennds read_log -f`` to keep watching it (see :ref:`opennds-log`).

 The default level of logging is 3.

 Logging level can also be set with ``opennds debuglevel n`` or ``ndsctl debuglevel n`` (0 to 3). With no argument, the same command prints the current level. A value other than 0 to 3 is refused.

The openNDS Firewall Rules
**************************

 openNDS keeps all its firewall rules in one nftables table of its own, ``inet opennds``. It does not change the system firewall's own tables, apart from one rule on OpenWrt: the users_to_router rule in the fw4 input chain of the openNDS interface (see :doc:`config_access`).

 Every 5 seconds openNDS checks that its table is still there, and that the users_to_router rule is still in fw4. If another program has deleted the table, or emptied the whole firewall (as a fw4 restart can do), openNDS builds the table again, then puts back the rules of every client that is logged in, with the data they have used so far and their rate limits. If only the users_to_router rule has gone (a fw4 reload), it puts that back. openNDS never stops, restarts or empties the system firewall itself.

 When stopped, openNDS deletes its table and the users_to_router rule, leaving the firewall as it was. If openNDS crashes instead of stopping cleanly, the init script removes them, and so does removing the package. They can also be removed by hand, once openNDS has stopped, with:

    ``opennds fw_cleanup``

 When it starts, openNDS also removes anything left by openNDS v11: the tables inet nds_filter, inet nds_mangle and inet nds_nat, and the old firewall include that ran restart.sh.

Packet Marking
**************

 openNDS operates by marking packets. Many packages, such as mwan3 and SQM scripts, also mark packets.

 By default, openNDS marks its packets in such a way that conflicts are unlikely to occur but the masks used by openNDS can be changed if necessary in the configuration file.

Firewall (nftables) Conflicts
*****************************

 Potential conflicts may be investigated by looking at your overall nftables setup. To list all the rules in all the tables, run

    ``nft list ruleset``

 The openNDS tables can be listed individually, for example:

    ``nft list table inet opennds``

 The names of the chains, sets, counters and limits in that table are listed in :doc:`nft`.

.. note::
 The following tutorial covers the older iptables firewall. openNDS now uses nftables, but the general concepts may still be useful:

 For extensive suggestions on debugging iptables, see for example, Oskar Andreasson's tutorial at:

 https://www.frozentux.net/iptables-tutorial/iptables-tutorial.html

