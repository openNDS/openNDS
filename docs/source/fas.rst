Forwarding Authentication Service (FAS)
#######################################

Overview
********
openNDS (NDS) has the ability to forward requests to a third party authentication service (FAS). This is enabled via simple configuration options.

These options are:
 1. **fasport**. This enables Forwarding Authentication Service (FAS). Redirection is changed from the default ThemeSpec to a separate FAS. The value is the IP port number of the FAS.
 2. **fasremoteip**. Set only for a remote FAS that is reached by its ip address and has no domain name. If neither fasremoteip nor fasremotefqdn is set, the FAS is on the NDS gateway.
 3. **fasremotefqdn** Set for a remote FAS with a domain name (a fully qualified domain name, FQDN). It is needed for https (level 3), so that the certificate matches the name. Do not set fasremoteip as well.
 4. **faspath**. This is the path from the FAS Web Root (not the file system root) to the FAS login page.
 5. **fas_secure_enabled**. The security level. A remote FAS always uses level 3 (https). A FAS on the openNDS router can use level 1 or 2 (http), or level 3. See `Security Levels`_ below.
 6. **faskey** The key shared with the FAS, used at every level to make the hashed id and, at levels 2 and 3, to encrypt the data sent to the FAS.

.. note::
 FAS (and ThemeSpec/FAS) enables **pre-authentication processing to validate client credentials**.

 NDS **authentication is the process that openNDS uses to allow a client device to access the Internet** through the Firewall.

In contrast, Forward Authentication is a process of "Credential Verification", after which FAS, if the verification process is successful, passes a request to NDS for access to the Internet to be granted for that client.

Using FAS
*********

**Note**:
All addresses (with the exception of fasremoteip) are relative to the *client* device, even if the FAS is located remotely.

When FAS is enabled, openNDS automatically configures firewall access to the FAS service.

The FAS service must serve a splash page of its own to replace the openNDS served output of the default ThemeSpec script. A remote FAS always uses https (level 3). A FAS on the openNDS router uses http at levels 1 and 2, and https at level 3.

Typically, the FAS service will be written in PHP or any other language that can provide dynamic web content.

FAS can then generate an html "action form" for the client, typically requesting login, or self account creation for login.

The FAS can be on the same device as openNDS, on the same local area network as NDS, or on an Internet hosted web server.

Security Levels
***************

The client authentication token is kept secret at every level. The faskey is used to generate a hashed id value (hid) and this is sent by openNDS to the FAS. The FAS must then in turn generate a new return hash id (rhid) to return to openNDS in its authentication request.

From openNDS v12 there is **one level for a remote FAS, level 3**. Levels 1 and 2 are for a FAS on the openNDS router itself. A FAS is on the router when fasremoteip is the gateway address (or neither fasremoteip nor fasremotefqdn is set), or fasremotefqdn is the gateway FQDN. Any other FAS is a remote FAS.

   **Level 3** (fas_secure_enabled 3, for a remote FAS) The FAS is enforced by openNDS to use **https** protocol.

   clientip, clientmac, gatewayname, client_hid, gatewayaddress, authdir, originurl, clientif and any custom parameters are encrypted using faskey and passed to the FAS in the query string, with a randomly generated initialisation vector for the FAS to decrypt them. The cipher used is "AES-256-CBC". openNDS does the encryption itself. No other package is needed on the router.

   In addition, openNDS asks the FAS every few seconds for clients to let in. This lets an Internet FAS log clients in even when it cannot reach the router, for example behind a firewall or address translation, and without browser security warnings.

   A remote FAS set to level 1, 2 or 4 is run at level 3, and openNDS logs a notice saying so. Level 3 can also be used for a FAS on the router, if the router serves the FAS by https on fasport.

   **Level 1** (fas_secure_enabled 1, a FAS on the router) The FAS is enforced by openNDS to use **http** protocol.

   A base64 encoded query string containing the hid is sent to the FAS, along with the clientip, clientmac, gatewayname, client_hid, gatewayaddress, authdir, originurl, clientif and custom parameters and variables. This is also what the built-in login pages use internally.

   **Level 2** (fas_secure_enabled 2, a FAS on the router) The FAS is enforced by openNDS to use **http** protocol.

   The same values as level 3 are encrypted with faskey (AES-256-CBC) and passed to the FAS in the query string, with the initialisation vector.

   **Removed in openNDS v12**

   * **Level 0** (the client token sent in clear) has been removed. A configuration that still says 0 is run at level 3 for a remote FAS and at level 1 for a FAS on the router. Level 0 does not mean "no FAS": the built-in login is chosen with login_option_enabled.
   * **Level 4** (the level 1 query by https, with polls) has been removed as a mode of its own. A configuration that still says 4 is run at level 3, so the FAS must decrypt the level 3 query. The name/email FAS in forward_authentication_service/fas-name-email works at level 3.
   * http levels for a remote FAS: a remote FAS set to level 1 or 2 is run at level 3, so it must be served by https.

   **Option faskey has a default value.** It is recommended that this is set to some secret value in the config file and the FAS script set to use a matching value, ie faskey must be pre-shared with FAS.


Example FAS Query strings
*************************

  **Level 1** (fas_secure_enabled = 1, a FAS on the router)

   NDS sends a query string containing a base64 encoded string containing required parameters and variables, plus any FAS variables generated in the client dialogue, such as username and email address. The client token is never exposed.

   Example Level 1 query string:

    `http://gatewayaddress:fasport/faspath?fas=[b64encodedstring]&username=[client_username]&emailaddr=[client_email]`


   The b64encoded string will contain a comma space separated list of parameters.

   The decoded string received by FAS will be of the form:

   `[varname1]=[var1], [varname2]=[var2], ..... etc` (the separator being comma-space).

  For example:

   `clientip=[clientipaddress], clientmac=[clientmacaddress], gatewayname=[gatewayname], client token, gatewayaddress, authdir, originurl`

  The FAS must return the hash of the concatenated hid value and the value of faskey identified in the query string as "tok". NDS will automatically detect this.

  **Levels 2 and 3** (fas_secure_enabled = 2 for a FAS on the router, fas_secure_enabled = 3 for a remote FAS), openNDS sends encrypted information to FAS.

  `http://gatewayaddress:fasport/faspath?fas=[aes-256-cbc data]&iv=[random initialisation vector]` (level 2)

  `https://fasremotefqdn:fasport/faspath?fas=[aes-256-cbc data]&iv=[random initialisation vector]` (level 3)

   It is the responsibility of FAS to decrypt the aes-256-cbc data it receives, using the pre shared faskey and the random initialisation vector.

  The decrypted string received by FAS will be of the form:
  [varname1]=[var1], [varname2]=[var2], ..... etc. (the separator being comma-space).

  For example:

    `clientip=[clientipaddress], clientmac=[clientmacaddress], gatewayname=[gatewayname], client token, gatewayaddress, authdir, originurl`

  It is the responsibility of FAS to parse the decrypted string for the variables it requires.

Example scripts
---------------

Full details of how to use FAS query strings can be seen in :doc:`fas_api`, in the name/email FAS (forward_authentication_service/fas-name-email, level 3) and in the pre-v12 scripts for a FAS on the router (community/legacy/fas/fas-hid.php, level 1, and fas-aes.php, level 2).

Custom Parameters
*****************

Custom Parameters are primarily intended to be used by remote configuration tools and are generally useful for passing static information to a remote FAS.

A list of Custom Parameters can be defined in the configuration file.
Once a custom parameter is defined in the configuration, its value will be fixed.

Parameters must be of the form param_name=param_value and may not contain white space or single quote characters.

Custom parameters are added to the base64 encoded query string at FAS level 1 (and with the built-in login, which uses level 1 internally).

Custom parameters are added to the encrypted query string at FAS levels 2 and 3.

The fas_custom_parameters_list option in the configuration file is used to set custom parameters. This is detailed in the default configuration file.

It is the responsibility of FAS to parse the query string for the custom parameters it requires.

Network Zones - Determining the Interface the Client is Connected To
********************************************************************

The Network coverage of a Captive Portal can take many forms, from a single SSID through to an extensive mesh network.

Using FAS, it is quite simple to dynamically adapt the Client Login page depending on the Network Zone a client is connected to.
NDS can determine the local interface or 802.11s mesh network node a client is using. A simple lookup table can then be included in a custom FAS, relating interfaces or mesh nodes to sensibly named coverage zones.

A very simple example would be a captive portal set up with a wireless network for "Staff", another for "Guests" and office machines connected via ethernet.

 * Ethernet connected office machines would gain access by simply clicking "Continue".
 * Staff mobiles connect to the Staff WiFi using a standard access code then clicking "Continue".
 * Guests connect to the open Guest Wifi and are required to enter details such as Name, email address etc.

NDS is aware of the interface or mesh node a client is using.

Working examples can be found in the included scripts:

 * community/legacy/fas/fas-aes.php
 * ThemeSpec
 * and others

After Successful Verification by FAS
************************************

If the client is successfully verified by the FAS, FAS will send the return hash id (rhid) to openNDS to finally allow the client access to the Internet.

Post FAS processing
*******************

Once the client has been authenticated by the FAS, NDS must then be informed to allow the client to have access to the Internet.

The method of achieving this depends upon the fas_secure_enabled level.

Authentication Method for fas_secure_enabled levels 1 and 2 (a FAS on the router)
---------------------------------------------------------------------------------

 Once FAS has verified the client credentials, authentication is achieved by accessing NDS at a special virtual URL.

 This virtual URL is of the form:

 `http://[nds_ip]:[nds_port]/[authdir]/?tok=[token]&redir=[landing_page_url]&custom=`

 This is most commonly achieved using an html form of method GET.
 The parameter redir can be the client's originally requested URL sent by NDS, or more usefully, the URL of a suitable landing page.

The "login_option/Themespec" special case
+++++++++++++++++++++++++++++++++++++++++

A ThemeSpec (login_option 3), run by the legacy helper libopennds.sh, is a local script so has access to the opennds auth method of authentication without needing the FAS polling so uses this rather than the authdir GET method detailed above. This means Themespec can directly set client quotas without requiring BinAuth. It can also set the client's idle timeout, in minutes, with the ``idletimeout`` variable (0 or not set is the global authidletimeout).

At levels 1 and 2 the FAS returns the client with only a token, so session length, rates, quotas and idle timeout are set by BinAuth (see :doc:`binauth`).

Authentication Method for fas_secure_enabled level 3
----------------------------------------------------

 At level 3 (https protocol), openNDS asks the FAS every nat_traversal_poll_interval seconds for clients to let in. (In openNDS 11 a separate script, authmon, did this. It is now part of openNDS.)

 This lets a remote https FAS log clients in even when it cannot reach the router.

 The FAS keeps a list of clients to let in, with these values for each client:

 * rhid: The return hashed ID of the client to be authenticated
 * sessionlength: length of session - minutes
 * uploadrate: maximum allowed upload data rate - kbits/sec
 * downloadrate: maximum allowed download data rate - kbits/sec
 * uploadquota: allowed upload data quota - kBytes
 * downloadquota: allowed download data quota - kBytes
 * custom: A custom data string that will be sent to BinAuth
 * idletimeout: optional, the last field: how long this client may be idle - minutes. 0 or left off is the global authidletimeout. If an entry has no custom string but has an idletimeout, write ``-`` for custom

 If openNDS refuses a client from the list, because its email checks or BinAuth refused the login, it tells the FAS why with a custom notice and then removes the entry from the list, so the FAS can tell the visitor at once (see :doc:`fas_api`).

 Details can be found in the name/email FAS (forward_authentication_service/fas-name-email) and in :doc:`fas_api`, which describes every request and reply.

Be aware that many client CPD processes will **automatically close** the landing page as soon as Internet access is detected.

BinAuth Post FAS Processing
***************************

From v10.1.0 onwards, BinAuth is enabled at all times. Additional BinAuth functionality can be added with a custom script, run only if ``option custombinauth_enable '1'`` is set (default 0), set by ``option custombinauth`` (default /usr/lib/opennds/custombinauth.sh). A package upgrade replaces files under /usr/lib/opennds, so edit a copy kept outside /usr/lib/opennds and point ``option custombinauth`` at it. See :doc:`config_fas`.

BinAuth is built into openNDS. It logs details of each client authentication locally, including the token, ip address and mac address, and the custom data string sent from the FAS.

If option fas_secure_enabled is set to 3, BinAuth sends a deauthentication log to the remote https FAS whenever a client is deauthenticated.

openNDS keeps a file of authenticated clients ("sessions" in the log directory) that it uses on startup to re-authenticate any clients that still have a valid session.

By default this database does not survive a reboot. (see ``option log_mountpoint``)


Manual Access of NDS Virtual URL
********************************

If the user of an already authenticated client device manually accesses the NDS Virtual URL, they will be redirected back to FAS with the "status" query string.

 This will be of the form:

 `http://fasremoteip:fasport/faspath?clientip=[clientip]&gatewayname=[gatewayname]&status=authenticated`

FAS should then serve a suitable error page informing the client user that they are already logged in.

Running FAS on your openNDS router
**************************************

FAS has been tested using uhttpd, lighttpd, ngnix, apache and libmicrohttpd.

**Running on OpenWrt with uhttpd/PHP**:

 A FAS service may run quite well on uhttpd (the web server that serves Luci) on an OpenWrt supported device with 8MB flash and 32MB ram but shortage of ram will be an issue if more than two or three clients log in at the same time.

 For this reason a device with a **minimum** of 8MB flash and 64MB ram is recommended.

A device with 16MB flash or greater and 128MB ram or greater is recommended as a target for serious development.

 *Although port 80 is the default for uhttpd, it is reserved for Captive Portal Detection so cannot be used for FAS. uhttpd can however be configured to operate on more than one port.*

 We will use port 2080 in this example.

 Install the module php8-cgi. Further modules may be required depending on your requirements.

 To enable FAS with php in uhttpd you must add the lines:

  ``list listen_http	0.0.0.0:2080``

  ``list interpreter ".php=/usr/bin/php-cgi"``

 to the /etc/config/uhttpd file in the config uhttpd 'main' or first section.

 The two important NDS options to set will be:

 1. fasport. We will use port 2080 for uhttpd

 2. faspath. Set to, for example, /myfas/fas.php,
    your FAS files being placed in /www/myfas/

 A FAS on the router uses http at fas_secure_enabled 1 or 2. The package does not install a FAS script; see `Example FAS Scripts`_.

Using a Shared Hosting Server for a Remote FAS
**********************************************

 A typical Internet hosted **shared** server will be set up to serve multiple domain names.

 To access yours, set one option:

  fasremotefqdn = the **Fully Qualified Domain name** of the remote server

 Only if the FAS is reached by its ip address and has no domain name, set fasremoteip = the **ip address** of the remote server instead. Do not set both.

Using a CDN (Content Delivery Network) Hosted Server for a Remote FAS
*********************************************************************

 This is essentially the same as using a Shared Hosting Server with the additional requirement of *also* adding fasremotefqdn to the Walled Garden configuration.

 Set fasremotefqdn to the domain name of your CDN service, and do not set fasremoteip.


Example FAS Scripts
*******************

From openNDS v12 the package installs no FAS scripts. The scripts are in the openNDS source code.

The name/email FAS (remote, level 3)
------------------------------------
**forward_authentication_service/fas-name-email** is a remote FAS for an https web server with PHP. It asks for a name and an email address with the same pages, languages and terms as the built-in login, and works at fas_secure_enabled 3. It has an installer; see its README.md.

On the openNDS router, for example:

    ``option fasport '443'`` (or the actual port in use if different)

    ``option faspath '/fas/fas-name-email.php'``

    ``option fas_secure_enabled '3'``

    ``option fasremotefqdn 'blue-wave.net'`` (change this to the actual FQDN of the remote server)

and the faskey shared with the FAS (or FAS enrolment, see :doc:`enrol`). Then restart openNDS using the command ``service opennds restart``.

Scripts for a FAS on the router (levels 1 and 2)
------------------------------------------------
The pre-v12 example scripts are kept in **community/legacy/fas**:

 * fas-hid.php: fas_secure_enabled 1, http. It needs no encryption on either side, so it suits a router with few resources.
 * fas-aes.php: fas_secure_enabled 2, http. It needs php8-cgi and php8-mod-openssl on the router.

Copy one to the web server on the router (see `Running FAS on your openNDS router`_), for example /www/fas/. community/local_fas/fas-uhttpd-config.sh does this for fas-aes.php with uhttpd. A minimum of 64MB of ram may be sufficient, but 128MB or more is recommended.

For example, for fas-aes.php served by uhttpd on port 2080:

    ``option fasport '2080'``

    ``option faspath '/fas/fas-aes.php'``

    ``option fas_secure_enabled '2'``

Then restart openNDS using the command ``service opennds restart``.

New-style versions of the scripts for a FAS on the router are planned.

The old remote examples
-----------------------
community/legacy/fas also keeps the old remote examples, for reference: fas-aes-https.php (level 3) and fas-hid-https.php (level 4). Level 4 has been removed, so fas-hid-https.php no longer works. Use the name/email FAS for a remote FAS.


Changing faskey
***************

The value of option faskey should of course be changed, but must also be pre-shared with FAS by editing the example or your own script to match the value set or changed in the openNDS config.


