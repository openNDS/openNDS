BinAuth Option
=================

Overview
********

**BinAuth provides a method of running a post authentication script** or extension program. BinAuth is ALWAYS local to NDS and as such will have access to all the resources of the local system.

**BinAuth cannot be disabled.**

  BinAuth is built into openNDS. It writes the binauthlog and authlog logs in the log directory, checks reauth_interval, and runs the custom binauth script. The scripts binauth_log.sh and check_reauth_interval.sh are no longer used, and the old option binauth_deprecated, which set another BinAuth program, is ignored.

  Only logins that are allowed are written to authlog. Refused logins are written to binauthlog only.

  openNDS itself saves each authenticated client's session in the file "sessions" in the log directory: the time the session ends, the client's own upload and download rates, the upload and download quota it has left, and its custom string.

  After openNDS has restarted, clients that have remaining session time (at least a minute) are re-authenticated with what they had left, not with the global values.

  The file is written when a client logs in or out, every checkinterval, and when openNDS stops. If the log directory is on a USB stick or other flash (option log_mountpoint), it is written there as often.

  When fas_secure_enabled is 3, each deauthentication is also sent to the FAS.

Custom Binauth Script
*********************

  The custom binauth script is disabled by default and is never run unless ``option custombinauth_enable '1'`` is set. If you already use your own script, set it, or that script will no longer be run (v12 breaking change). See :doc:`config_fas`.

  When it is enabled, the script set by ``option custombinauth`` (default **/usr/lib/opennds/custombinauth.sh**) is run by BinAuth each time it is called, unless the client has already been refused (for example by reauth_interval).

  A package upgrade replaces files under /usr/lib/opennds, so copy the script to a path outside /usr/lib/opennds, edit the copy and set ``option custombinauth`` to that copy. See :doc:`config_fas`.

  The script is run with /bin/sh in a shell of its own. It gets the BinAuth arguments as $1 and the following arguments, and the variables listed in the template, including those of the client's data file if it has one.

  It can change these variables, and openNDS uses what they hold when the script ends:

   * exitlevel: 0 allows the client, 1 refuses it. "exit 1" also refuses. "exit 0" allows and keeps the values as they were.
   * sessiontimeout: the session length in minutes, 0 for the default.
   * upload_rate and download_rate: in kb/s, 0 for the default.
   * upload_quota and download_quota: in kB, 0 for the default.
   * idletimeout: how many minutes this client may be idle before it is deauthenticated, 0 for the global authidletimeout option. It is shown by ``opennds clients`` and kept in saved sessions.
   * loginfo: the line written to binauthlog.

  Anything the script prints is ignored. It may run for up to 60 seconds. If it has not finished by then, it is stopped and the client is refused (an error goes to the log).

  When the script refuses a client let in by a remote FAS (level 3), openNDS tells the FAS with the custom notice ``refused rhid=<rhid> reason=binauth attempts_left=0`` and removes the entry from the FAS list, so the FAS can tell the visitor at once (see :doc:`fas_api`). With a FAS on the router (levels 1 and 2) the client is sent back to the FAS login page, as before.

  The functions write_to_syslog and write_log can be used in the script.

The Custom Binauth Variable
***************************

**A custom variable is forwarded to BinAuth**
  This can contain an embedded payload of custom data defined by the FAS. As FAS is typically remote from the NDS router, this provides a link to the local system.

Binauth Functionality
*********************

**1. BinAuth provides a means to override session timeout, data rate, data volume quotas and idle timeout** on a client by client basis.

**2. BinAuth is called by openNDS at the following times:**

 * After the client CPD browser makes an authentication request to openNDS
 * After the client device is granted Internet access by openNDS
 * After the client is deauthenticated by request
 * After the client idle timeout interval has expired
 * After the client session timeout interval has expired
 * After a data upload or download quota has been exceeded
 * After the client is authenticated by ndsctl command
 * After the client is deauthenticated by ndsctl command
 * After NDS has received a shutdown command

**3. Binauth provides the openNDS logging mechanism** for both local logs and remote FAS logs.

BinAuth Command Line Arguments
******************************

When OpenNDS calls the configured BinAuth script, it sends a set of command line arguments depending on the reason for the call.

BinAuth Command Methods
-----------------------

The first argument, arg[1], is always the "method".

The method will be set to one of the following values:
 * "**auth_client**" This is a request for authentication by the client.
 * "**client_auth**" This is an acknowledgement of successful authentication by NDS.
 * "**client_deauth**" This is an acknowledgement that the client has been deauthenticated by NDS.
 * "**idle_deauth**" - NDS has deauthenticated the client because the idle timeout duration has been exceeded.
 * "**timeout_deauth**" - NDS has deauthenticated the client because the session length duration has been exceeded.
 * "**downquota_deauth**" - NDS has deauthenticated the client because the client's download quota has been exceeded
 * "**upquota_deauth**" - NDS has deauthenticated the client because the client's upload quota has been exceeded
 * "**ndsctl_auth**" - NDS has authorised the client because of an ndsctl command (for example, a client let in by a FAS at level 3).
 * "**ndsctl_deauth**" - NDS has deauthenticated the client because of an ndsctl command.
 * "**shutdown_deauth**" - NDS has deauthenticated the client because it received a shutdown command.
 * "**fas_disabled_deauth**" - NDS has deauthenticated the client because the FAS disabled this router (FAS enrolment, see :doc:`enrol`).

Additional arguments depend on the method type:

Method auth_client
------------------
The first argument is auth_client and the following arguments are set to:

 * arg[2] = client_mac
 * arg[3] = url-escaped redir variable (the URL originally requested by the client)
 * arg[4] = url-escaped client user agent string
 * arg[5] = client_ip
 * arg[6] = client_token
 * arg[7] = url-escaped custom variable string

Method ndsctl_auth
------------------
The first argument is ndsctl_auth and the following arguments are set to:

 * arg[2] = client_mac
 * arg[3] = bytes_incoming (set to 0, reserved for future use)
 * arg[4] = bytes_outgoing (set to 0, reserved for future use)
 * arg[5] = session_start - the session start time
 * arg[6] = session_end - the session end time
 * arg[7] = client_token
 * arg[8] = url-escaped custom variable string

All Other Methods
-----------------
When the first argument is other than auth_client or ndsctl_auth, the following arguments are set to:

 * arg[2] = client_mac
 * arg[3] = bytes_incoming (total incoming bytes for client)
 * arg[4] = bytes_outgoing (total incoming bytes for client)
 * arg[5] = session_start - the session start time
 * arg[6] = session_end - the session end time
 * arg[7] = client_token
 * arg[8] = custom variable string, as given at authentication

Using the Custom Variable string
--------------------------------
Method auth_client - arg[7] and the other methods - arg[8], contain the url-escaped custom variable string. openNDS extracts this variable from the query string of the http auth_client call from a FAS or ThemeSpec page.

It is provided for general unspecified use and is url-escaped.
A typical example of its use is for a FAS to communicate special values for individual clients, or groups of clients.
