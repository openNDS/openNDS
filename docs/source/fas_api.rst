The FAS API: What openNDS Sends and Expects
###########################################

This page describes, in plain terms, everything that passes between openNDS and a Forward Authentication Service (FAS). It does not depend on any programming language. The name/email FAS (forward_authentication_service/fas-name-email) and the pre-v12 PHP scripts for a FAS on the router (community/legacy/fas) follow it, and a FAS written in any other language can follow it too.

openNDS needs no extra packages on the router for any FAS level. It does the encryption itself. For https it uses the libustream-mbedtls (or libustream-openssl) and ca-bundle packages, which are part of standard OpenWrt images.

From openNDS v12 a remote FAS always uses level 3 (https, the encrypted query and polls). Levels 1 and 2 (http) are for a FAS on the router itself. Level 0 has been removed (a configuration that says 0 runs at level 3 for a remote FAS, level 1 for a FAS on the router), and level 4 has been removed (a configuration that says 4 runs at level 3).

The shared key
**************

The router and the FAS share a secret, ``option faskey``. On the FAS it is usually called ``$key``.

The option faskey_derived and the command ``opennds faskey derive`` have been removed. A FAS that wants its own key for each router can give each router its key with FAS enrolment (``option fas_enrol``, see :doc:`enrol` and the section below).

The gateway hash
****************

The gateway hash identifies a gateway to the FAS. It is the SHA-256, in lowercase hex, of the gateway name as it appears, url-encoded, in the query sent to the FAS (for example ``Cafe%20Test%20Node%3a020000005001%20``). ``opennds status table full`` shows it as "FAS gateway hash", and ``opennds status`` has it as ``gateway.fas.gateway_hash``.

Step 1: the client is sent to the FAS
*************************************

When a client that is not logged in opens a web page, openNDS redirects it to the FAS url (``fasremotefqdn`` or ``fasremoteip``, ``fasport`` and ``faspath``). The FAS level, ``option fas_secure_enabled``, decides what the url carries.

Level 1 (a FAS on the router)
=============================

http. The url ends in ``?fas=<value>``. The value is base64 of a list of ``name=value`` pairs, each followed by a comma and a space, for example::

    hid=4c33...0f4b, clientip=192.168.50.20, clientmac=02:00:00:00:00:20, client_type=cpd_can, cpi_query=, gatewayname=Cafe%20Test, gatewayurl=http%3a%2f%2f192.168.50.1, version=12.0.0, gatewayaddress=192.168.50.1:2050, gatewaymac=020000005001, originurl=http%3a%2f%2fexample.com%2f, clientif=br-test, themespec=, 

``hid`` is a hash of the client's token. The client token itself is never sent.

``gatewayaddress`` is the router address for the client's address family, even when the client came by the gatewayfqdn name: ``192.168.50.1:2050`` for a client that came over IPv4, or ``[2001:db8:50::1]:2050`` for one that came over IPv6. ``gatewayurl`` is ``http://<gatewayfqdn>`` (``http://status.client`` by default) for a client that came by the name, or the address without the port for a client that used an address of the gateway or when gatewayfqdn is disabled. A FAS that serves both families can therefore see two addresses for one router. ``gatewayhash`` and ``gatewaymac`` are the same for both, so use one of them to identify the router. ``clientip`` is the address the client used, IPv4 or IPv6.

At every level the url also ends in ``&gatewayhash=<gateway hash>``, in clear, so a FAS that serves several routers, each with its own key, can find the right key before it reads or decrypts anything. A FAS with one key for every router can ignore it.

Levels 2 and 3
==============

Level 2 (a FAS on the router) uses http and level 3 (a remote FAS) uses https. The same list of pairs is encrypted, and the url ends in ``?fas=<value>&iv=<iv>&gatewayhash=<gateway hash>``:

* iv is 16 random characters, 0-9 and a-f. The FAS uses these 16 characters, as they are, as the AES initialisation vector.
* The cipher is AES-256-CBC with PKCS#7 padding. The AES key is the first 32 characters of the shared key (padded with zero bytes if it is shorter).
* The encrypted bytes are base64 encoded, and the result is base64 encoded again. In the url, ``+``, ``/`` and ``=`` are written as ``%2B``, ``%2F`` and ``%3D``.

In PHP this is ``openssl_decrypt(base64_decode($_GET['fas']), "aes-256-cbc", $key, 0, $_GET['iv'])``.

Step 2: the client is let in
****************************

Levels 1 and 2: through the gateway
===================================

The FAS sends the client back to the gateway's authdir, usually ``http://<gatewayaddress>/opennds_auth/``, with:

* ``tok``: the SHA-256, in lowercase hex, of hid followed by the shared key (``rhid``).
* ``redir`` (optional): where the client goes next.
* ``custom`` (optional): a base64 string passed on to BinAuth.

Level 3: openNDS asks the FAS
=============================

At level 3 the FAS often cannot reach the router, for example behind address translation. So openNDS asks the FAS, every ``nat_traversal_poll_interval`` seconds (default 5, allowed 1 to 59), for clients it should let in.

Each request has four fields:

* ``auth_get``: the action, one of ``clear``, ``view``, ``deauthed`` or ``custom``.
* ``gatewayhash``: the gateway hash above.
* ``payload``: base64 of the action's text.
* ``authmac``: HMAC-SHA256, in lowercase hex, with the shared key, of the action, a newline, the gateway hash, a newline and the base64 payload. The FAS must check it and ignore a request where it does not match.

They are sent as an HTTP POST form (``application/x-www-form-urlencoded``), as openNDS 11 did at level 3. (openNDS 11 level 4 sent them in the query string of an HTTP GET; level 4 has been removed.) The user agent is ``openNDS(authmon;NDS:<version>;)``.

The actions:

``clear``
    Sent once when openNDS starts, with payload ``none``. The FAS forgets the clients waiting for this gateway, as they are out of date.

``view`` with payload ``none``
    The FAS replies ``*`` followed by the clients waiting to be let in, each after a space. An entry is the url-encoded (rawurlencode) form of::

        rhid sessionlength uploadrate downloadrate uploadquota downloadquota custom idletimeout

    rhid is as in step 2. sessionlength is in minutes, the rates in kbit/s and the quotas in kbytes, with 0 meaning the gateway's own setting. custom is optional base64 for BinAuth. idletimeout is optional, in minutes: how long this client may be idle before it is deauthenticated, with 0 meaning the gateway's authidletimeout option. Fields may be left off from the end. idletimeout follows custom, so an entry that has no custom string but has an idletimeout uses ``-`` for custom. openNDS lets in up to 4 clients per request and ignores entries that do not fit this form.

``view`` with payload ``* rhid rhid ...``
    Sent after each list, even when nobody was let in (payload ``*``). These are the clients that were let in. The FAS removes them from its list and replies ``ack``.

``deauthed``
    Sent when a client's session ends. The payload is, for example::

        method="timeout_deauth", clientmac="02:00:00:00:00:20", timestamp=1796008046, bytes_incoming=0, bytes_outgoing=0, session_start=1796008045, session_end=1796008046, token=ca0cef3d, custom="..."

    The FAS replies ``ack``.

``custom``
    A string sent with ``opennds send_to_fas_custom "text"``. Its meaning is up to you. The FAS replies ``ack``.

    openNDS also sends one when it refuses a login from the list, because its email checks (see :doc:`email`, Logins from a FAS) or BinAuth (see :doc:`binauth`) refused it::

        refused rhid=<rhid> reason=<invalid|email_blocked|blacklisted|binauth> attempts_left=<n>

    ``invalid``: the address is not a valid address. ``email_blocked``: the address is on a block list, too short or known to bounce. ``blacklisted``: the device is blacklisted. ``binauth``: BinAuth (a custom BinAuth script) refused the login; the name/email FAS then shows its error page ("could not authorise this device"), as the built-in login does. attempts_left is the number of blocked attempts the device has left before it is blacklisted, or 0 (always 0 for ``binauth``, which is not a blocked attempt). This notice is sent at once, not queued, and then the rhid is in the next acknowledgement (``view`` with ``* rhid ...``), so the FAS removes the entry. A FAS that shows a wait page should check for a refusal before it treats a removed entry as a login that was let in. If the notice cannot be sent, the entry is not acknowledged; when the FAS offers it again, openNDS sends the same refusal again without checking it again, so a login is counted once and BinAuth is run once.

Any reply with an HTTP status other than 2xx counts as a failure. openNDS logs the first failure as an error and then stays quiet until the FAS answers again.

Deauthed and custom notices are queued and sent by the same background job as the polls, so they never hold up the gateway. When openNDS stops, it tries for up to about 5 seconds to send what is still queued.

FAS enrolment
*************

With ``option fas_enrol '1'`` the router gets its key from the FAS (see :doc:`enrol`). The full design, with PHP for every step, is notes/v12-fas-enrolment-design.md in the source. In short:

Every request is an HTTP POST form to the enrolment url, always https with the certificate checked, with the user agent ``openNDS(enrol;NDS:<version>;)`` and the fields:

* ``enrol``: ``request``, ``poll``, ``confirm`` or ``status``.
* ``gatewayhash``: the gateway hash.
* ``payload``: base64 of ``name=value`` pairs, each followed by a comma and a space.
* ``authmac``: for ``confirm`` and ``status`` only, HMAC-SHA256 with the router key of the action, a newline, the gateway hash, a newline and the base64 payload, as the poll requests above.

Replies are one line of text with HTTP 200. Any action may get ``busy <seconds>``: the router waits that long (at most an hour) and asks again.

``request``
	Payload: ``request_id`` (32 hex), ``pubkey`` (the router's X25519 public key, 64 hex), ``gatewayname`` (url-encoded, as in the FAS query), ``gatewaymac`` (no colons), ``gatewayaddress``, ``hostname``, ``model``, ``version``, ``time``. Reply: ``received <fas_nonce>`` (32 hex).

	Pairing code: the first 4 bytes of SHA-256("opennds/12 pairing\n" gatewayhash "\n" request_id "\n" pubkey "\n" fas_nonce), as an unsigned number (most significant byte first), modulo 100000000, as 8 digits shown "1234 5678". The router shows it on its waiting page, in ``opennds status table full``, in the JSON from ``opennds status``, and in the log; the operator types it into the admin page.

``poll``
	Payload: ``request_id``. Replies: ``pending``; ``approved <eph_pub> <iv> <ciphertext> <tag>``; ``rejected``; ``unknown`` (the router makes a new request).

	The key is wrapped with an X25519 key pair made for it: shared = X25519(ephemeral secret, router public key); wrapping key = HKDF-SHA256 of shared with salt ``opennds/12 enrol salt`` and info "opennds/12 enrol wrap\n" gatewayhash "\n" request_id "\n" eph_pub "\n" router pubkey; the router key, as its 64 hex characters, is encrypted with AES-256-GCM, a 12 byte iv, a 16 byte tag and the extra data "opennds/12 enrol\n" gatewayhash "\n" request_id.

``confirm``
	Signed. Payload: ``request_id``, ``time``. Reply: ``ack``. Repeated at each poll interval until acknowledged (up to a day).

``status``
	Signed. Payload: ``nonce`` (32 hex, new each time), ``time``, ``version``. Reply: ``<word> <sig>``, word ``ok``, ``disabled`` or ``unknown``, sig = HMAC-SHA256(router key, word "\n" gatewayhash "\n" nonce). A signed ``disabled`` or ``unknown`` makes the router drop its key and ask to join again. A request whose authmac is wrong gets ``invalid``, unsigned.

At level 3 the FAS answers every poll from a disabled router with ``disabled <sig>``, sig = HMAC-SHA256(router key, "disabled\n" gatewayhash), with HTTP 200. The router then checks with ``status`` before it acts. A poll for an unknown gateway hash or with a wrong authmac gets HTTP 403 and ``invalid``.

The router never drops its key because of an unsigned reply or an HTTP status other than 2xx. Failed requests are retried after 10 s, doubling up to 10 minutes, plus up to 20 % at random. If its signed requests are refused (HTTP 400 or 403, or ``invalid``) for an hour with no good answer, it asks to join again (E7 in the design note).

Testing a FAS
*************

* ``opennds status table full`` shows the gateway hash, and with FAS enrolment its state; ``opennds status`` has the same in JSON (``opennds enrol status`` shows only the enrolment state).
* ``opennds send_to_fas_custom "hello"`` sends a custom notice.
* With ``option debuglevel '3'`` every request and reply is in the system log, starting "FAS:".
