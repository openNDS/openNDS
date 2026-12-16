Configuration Options - BinAuth and FAS
#######################################

.. _enable-binauth-support:

binauth - Enable BinAuth Support
********************************

Default: Enabled

BinAuth enables POST AUTHENTICATION PROCESSING and and is useful in particular when a FAS is configured remotely.

The default binauth script is used to generate a client authentication database that is used for pre-emptive re-authentication.

The BinAuth program or script is triggered by several possible methods and is called with several arguments on both authentication and deauthentication.

Possible methods
================

Authentication:

	"auth_client": Request for authentication received from the captive portal splash page.

	"client_auth": Acknowledgement that Client was authenticated via this script.

	"ndsctl_auth": Client was authenticated by ndsctl auth command.

Deauthentication:

	"client_deauth": Client deauthenticated by the client via captive portal splash page.

	"idle_deauth": Client was deauthenticated because of inactivity.

	"timeout_deauth": Client was deauthenticated because the session timed out.

	"ndsctl_deauth": Client was deauthenticated by ndsctl deauth command.

	"uprate_deauth": Client was deauthenticated because its average upload rate exceeded the allowed value.

	"downrate_deauth": Client was deauthenticated because its average download rate exceeded the allowed value.

	"upquota_deauth": Client was deauthenticated because its upload quota exceeded the allowed value.

	"downquota_deauth": Client was deauthenticated because its download quota exceeded the allowed value.

	"shutdown_deauth": Client was deauthenticated by openNDS terminating.

	"fas_disabled_deauth": Client was deauthenticated because the FAS disabled this router (FAS enrolment).

BinAuth is built into openNDS and is always on. It writes the binauthlog and authlog logs and checks reauth_interval. It runs the custom binauth script only if custombinauth_enable is 1.

.. _set-custombinauth-enable:

custombinauth_enable - Enable the Custom BinAuth Script
*******************************************************

Default: 0 (disabled)

The custom binauth script is never run unless this is set to 1. With 0, the shell is not started at all, on any BinAuth action. BinAuth itself is not affected: it still writes the binauthlog and authlog logs and checks reauth_interval.

.. warning::
 From v12 the custom script is disabled by default. If you already set ``option custombinauth`` to your own script, also set ``option custombinauth_enable '1'``, or that script will no longer be run.

Example:

``option custombinauth_enable '1'``

.. _set-custombinauth:

custombinauth - Custom BinAuth
******************************

Default: /usr/lib/opennds/custombinauth.sh

When custombinauth_enable is 1, BinAuth runs this custom script so that you can add your own local policy. It can refuse a client or set its session length, rates and quotas. See :doc:`binauth`.

.. warning::
 A package upgrade replaces files under /usr/lib/opennds. Do not edit /usr/lib/opennds/custombinauth.sh in place. Copy it to a path outside /usr/lib/opennds, edit the copy and set custombinauth to that copy.

Example:

``option custombinauth '/mycustomscripts/custombinauth.sh'``

.. _set-reauth-interval:

reauth_interval - Reauthentication Interval
*******************************************

Set the interval in seconds after which a deauthed client can log back in again.

Default: Not set, meaning a deauthed client can log back in immediately.

If set to 0, this is the equivalent of not set.

Example, disallow re-authentication for 10 minutes (600 seconds):

``option reauth_interval '600'``

.. _set-fasport:

fasport - FAS Port
******************

Default: Not set.

This is the Forwarding Authentication Service (FAS) port number.

Redirection is changed to the IP port of a FAS (provided by the system administrator).

.. note::
 If FAS is running locally (ie fasremoteip is NOT set), port 80 cannot be used.

Typical Remote Shared Hosting Example:

``option fasport '80'``

Typical Locally Hosted example (ie fasremoteip not set):

``option fasport '2090'``

.. _set-fasremotefqdn:

fasremotefqdn - FAS Remote FQDN
*******************************

Default: Not set.

If set, this is the remote fully qualified domain name (FQDN) of the FAS.

The protocol must NOT be prepended to the FQDN (ie http:// or https://).

To prevent CPD or browser security errors NDS prepends the required http:// or https:// before redirection, depending upon the fas_secure_enabled option. A remote FAS always uses https (level 3).

Set fasremotefqdn for a remote FAS with a domain name. It is needed for https (level 3), so that the certificate matches the name. openNDS looks up the address itself. Do not set fasremoteip as well.

Remote Shared Hosting
=====================

Typical Remote Shared Hosting Example (replace this with your own FAS FQDN):

``option fasremotefqdn 'onboard-wifi.net'``

CDN (Content Delivery Network) hosted server
============================================

For a CDN (Content Delivery Network) hosted server, the configuration is the same as for Remote Shared Hosting but fasremotefqdn must also be added to the Walled Garden list of FQDNs

.. _set-the-fasremoteip:

fasremoteip - FAS Remote IP
***************************

Default: GatewayAddress (the IP of NDS)

Set fasremoteip only for a remote FAS that is reached by its ip address and has no domain name.

Do not set fasremoteip when fasremotefqdn is set. If fasremotefqdn is set, fasremoteip is not used.

Typical Remote Shared Hosting Example, reached by address only (replace this with your own remote FAS IP):

``option fasremoteip '46.32.240.41'``

.. _set-the-faspath:

faspath - FAS Path
******************

Default: /

This is the path from the FAS Web Root to the FAS login page (not the file system root).

In the following examples, replace with your own values for faspath:

	Typical Remote Shared Hosting Example, reached by address only (fasremoteip set, fasremotefqdn not set):

		``option faspath '/remote_host_fqdn/fas/fas-name-email.php'``

	Typical Remote Shared Hosting Example, with a domain name (fasremotefqdn set, fasremoteip not set):

		``option faspath '/fas/fas-name-email.php'``

	Typical Locally Hosted Example (ie fasremoteip not set, with a script from community/legacy/fas copied to /www/fas/):

		``option faspath '/fas/fas-hid.php'``

.. _set-the-faskey:

faskey - FAS Key
****************

Default: A system generated sha256 string

A key phrase for NDS to encrypt the query string sent to FAS.

Can be any text string with no white space.

Hint and Example: Choose a secret string and use sha256sum utility to generate a hash.

eg. Use the command - `echo "mysecretopenNDSfaskey" | sha256sum`

Option faskey must be pre-shared with FAS. (It is automatically pre-shared with Themespec files)

``option faskey '328411b33fe55127421fa394995711658526ed47d0affad3fe56a0b3930c8689'``

With FAS enrolment (``option fas_enrol '1'``) the FAS gives the router its key, and a faskey set by hand is not used. See :doc:`enrol`.

.. _set-fas-enrol:

fas_enrol - FAS Enrolment
*************************

Default: 0

Set to 1 for the router to get its faskey from the FAS, with an operator approving each router on the FAS admin page. Only applies with a remote FAS (which always uses fas_secure_enabled 3). See :doc:`enrol`.

``option fas_enrol '1'``

fas_enrol_url - Enrolment URL
=============================

Default: empty, meaning the FAS url

The https url of the FAS enrolment script, if it is not the FAS url.

``option fas_enrol_url 'https://fas.example.com/enrol.php'``

fas_enrol_ca - Enrolment CA
===========================

Default: empty

A CA certificate file (PEM) to trust for the enrolment url, as well as the ca-bundle package. For a FAS with its own certificate authority. The certificate is always checked; there is no option to switch the check off.

``option fas_enrol_ca '/etc/opennds/fas-ca.crt'``

fas_enrol_poll_interval - Enrolment Poll Interval
=================================================

Default: 60. Allowed: 10 to 3600

Seconds between asks while the router waits for approval.

``option fas_enrol_poll_interval '60'``

fas_enrol_check_interval - Enrolment Check Interval
===================================================

Default: 900. Allowed: 60 to 86400

Seconds between checks, once working, that the router has not been disabled, for a FAS that is not polled. From v12 a remote FAS is always at level 3, where the normal polls carry the notice, so this is kept only for compatibility.

``option fas_enrol_check_interval '900'``

.. _set-security-level-fas-secure-enabled:

fas_secure_enabled - Security Level
***********************************

Default: 1

From openNDS v12 there is one level for a remote FAS, level 3. Levels 1 and 2 (http) are for a FAS on the openNDS router itself, that is when fasremoteip is not set or is the gateway address, or fasremotefqdn is the gateway FQDN. See :doc:`fas`.

Level set to "3" (a remote FAS)
===============================
	* The FAS is enforced by NDS to use https protocol.

	* The parameters clientip, clientmac, gatewayname, hid (the hashed original token), gatewayaddress, authdir, originurl and clientif are encrypted using faskey (AES-256-CBC, done by openNDS itself) and passed to the FAS in the query string, with a randomly generated initialisation vector.

	* In addition, openNDS asks the FAS every nat_traversal_poll_interval seconds for clients to let in.

	* Level 3 allows the external FAS, after client verification, to effectively traverse inbound firewalls and address translation to achieve NDS authentication without generating browser security warnings or errors.

	* A remote FAS set to level 1, 2 or 4 is run at level 3.

The name/email FAS (forward_authentication_service/fas-name-email in the source code) is a level 3 FAS.

Level set to "1" (a FAS on the router)
======================================
	* The FAS is enforced by NDS to use http protocol.
	* The client token will be hashed and sent to the FAS along with other relevant information in a base 64 encoded string

	FAS must return the sha256sum of the concatenation of hid (the hashed original token), and faskey to be used by openNDS for client authentication.

Level set to "2" (a FAS on the router)
======================================
	* The FAS is enforced by NDS to use http protocol.

	* The same parameters as level 3 are encrypted using faskey and passed to FAS in the query string, with the initialisation vector.

	* The FAS must use the query string passed initialisation vector and the pre shared fas_key to decrypt the query string.

The pre-v12 scripts for a FAS on the router, fas-hid.php (level 1) and fas-aes.php (level 2), are kept in community/legacy/fas in the source code. The package no longer installs them.

Removed levels
==============
	* Level 0 (the client token in clear) has been removed. A configuration that still says 0 is run at level 3 for a remote FAS and at level 1 for a FAS on the router. The built-in login is chosen with login_option_enabled, not with level 0.

	* Level 4 has been removed as a mode of its own. A configuration that still says 4 is run at level 3.

Note: Option faskey must be pre shared with the FAS script in use (including any ThemeSpec local file).

Example:

``option fas_secure_enabled '3'``

.. _set-nat-traversal-poll-interval:

nat_traversal_poll_interval - NAT Traversal Poll Interval
*********************************************************

Sets the polling interval for NAT Traversal in seconds

Default 5 seconds

Allowed values between 1 and 59 seconds inclusive

Defaults to 5 seconds if set outside this range

Effective only when option fas_secure_enabled is set to 3

Example:

``option nat_traversal_poll_interval '5'``
