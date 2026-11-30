The FAS API: What openNDS Sends and Expects
###########################################

This page describes, in plain terms, everything that passes between openNDS and a Forward Authentication Service (FAS). It does not depend on any programming language. The PHP example scripts (fas-hid.php, fas-aes.php, fas-hid-https.php and fas-aes-https.php) follow it, and a FAS written in any other language can follow it too.

openNDS needs no extra packages on the router for any FAS level. It does the encryption itself. For https it uses the libustream-mbedtls (or libustream-openssl) and ca-bundle packages, which are part of standard OpenWrt images.

The shared key
**************

The router and the FAS share a secret, ``option faskey``. On the FAS it is usually called ``$key``.

The option faskey_derived and the command ``opennds faskey derive`` have been removed. A FAS that wants its own key for each router can give each router its key with FAS enrolment (``option fas_enrol``, see :doc:`fas`).

The gateway hash
****************

The gateway hash identifies a gateway to the FAS. It is the SHA-256, in lowercase hex, of the gateway name as it appears, url-encoded, in the query sent to the FAS (for example ``Cafe%20Test%20Node%3a020000005001%20``). ``opennds status`` shows it as "FAS gateway hash".

Step 1: the client is sent to the FAS
*************************************

When a client that is not logged in opens a web page, openNDS redirects it to the FAS url (``fasremotefqdn`` or ``fasremoteip``, ``fasport`` and ``faspath``). The FAS level, ``option fas_secure_enabled``, decides what the url carries.

Level 0
=======

http. The plain query: ``?authaction=http://<gateway>/opennds_auth/?clientip=...&gatewayname=...&tok=...&redir=...``. The token is readable by anyone, so this level is not recommended.

Levels 1 and 4
==============

Level 1 uses http and level 4 uses https. The url ends in ``?fas=<value>``. The value is base64 of a list of ``name=value`` pairs, each followed by a comma and a space, for example::

    hid=4c33...0f4b, clientip=192.168.50.20, clientmac=02:00:00:00:00:20, client_type=cpd_can, cpi_query=, gatewayname=Cafe%20Test, gatewayurl=http%3a%2f%2f192.168.50.1, version=12.0.0, gatewayaddress=192.168.50.1:2050, gatewaymac=020000005001, originurl=http%3a%2f%2fexample.com%2f, clientif=br-test, themespec=, 

``hid`` is a hash of the client's token. The client token itself is never sent.

At levels 1 to 4 the url also ends in ``&gatewayhash=<gateway hash>``, in clear, so a FAS that serves several routers, each with its own key, can find the right key before it reads or decrypts anything. A FAS with one key for every router can ignore it.

Levels 2 and 3
==============

Level 2 uses http and level 3 uses https. The same list of pairs is encrypted, and the url ends in ``?fas=<value>&iv=<iv>&gatewayhash=<gateway hash>``:

* iv is 16 random characters, 0-9 and a-f. The FAS uses these 16 characters, as they are, as the AES initialisation vector.
* The cipher is AES-256-CBC with PKCS#7 padding. The AES key is the first 32 characters of the shared key (padded with zero bytes if it is shorter).
* The encrypted bytes are base64 encoded, and the result is base64 encoded again. In the url, ``+``, ``/`` and ``=`` are written as ``%2B``, ``%2F`` and ``%3D``.

In PHP this is ``openssl_decrypt(base64_decode($_GET['fas']), "aes-256-cbc", $key, 0, $_GET['iv'])``.

Step 2: the client is let in
****************************

Levels 0, 1 and 2: through the gateway
======================================

The FAS sends the client back to the gateway's authdir, usually ``http://<gatewayaddress>/opennds_auth/``, with:

* ``tok``: at level 0 the token from the query. At levels 1 and 2 it is the SHA-256, in lowercase hex, of hid followed by the shared key (``rhid``).
* ``redir`` (optional): where the client goes next.
* ``custom`` (optional): a base64 string passed on to BinAuth.

Levels 3 and 4: openNDS asks the FAS
====================================

At levels 3 and 4 the FAS often cannot reach the router, for example behind address translation. So openNDS asks the FAS, every ``nat_traversal_poll_interval`` seconds (default 5, allowed 1 to 59), for clients it should let in.

Each request has four fields:

* ``auth_get``: the action, one of ``clear``, ``view``, ``deauthed`` or ``custom``.
* ``gatewayhash``: the gateway hash above.
* ``payload``: base64 of the action's text.
* ``authmac``: HMAC-SHA256, in lowercase hex, with the shared key, of the action, a newline, the gateway hash, a newline and the base64 payload. The FAS must check it and ignore a request where it does not match.

At level 3 they are sent as an HTTP POST form (``application/x-www-form-urlencoded``). At level 4 they are sent in the query string of an HTTP GET to the same url. This is what openNDS 11 did, so the examples read them that way: fas-aes-https.php reads ``$_POST`` and fas-hid-https.php reads ``$_GET``. A new FAS can accept both. The user agent is ``openNDS(authmon;NDS:<version>;)``.

The actions:

``clear``
    Sent once when openNDS starts, with payload ``none``. The FAS forgets the clients waiting for this gateway, as they are out of date.

``view`` with payload ``none``
    The FAS replies ``*`` followed by the clients waiting to be let in, each after a space. An entry is the url-encoded (rawurlencode) form of::

        rhid sessionlength uploadrate downloadrate uploadquota downloadquota custom

    rhid is as in step 2. sessionlength is in minutes, the rates in kbit/s and the quotas in kbytes, with 0 meaning the gateway's own setting. custom is optional base64 for BinAuth. Fields may be left off from the end. openNDS lets in up to 4 clients per request and ignores entries that do not fit this form.

``view`` with payload ``* rhid rhid ...``
    Sent after each list, even when nobody was let in (payload ``*``). These are the clients that were let in. The FAS removes them from its list and replies ``ack``.

``deauthed``
    Sent when a client's session ends. The payload is, for example::

        method="timeout_deauth", clientmac="02:00:00:00:00:20", timestamp=1796008046, bytes_incoming=0, bytes_outgoing=0, session_start=1796008045, session_end=1796008046, token=ca0cef3d, custom="..."

    The FAS replies ``ack``.

``custom``
    A string sent with ``opennds send_to_fas_custom "text"``. Its meaning is up to you. The FAS replies ``ack``.

Any reply with an HTTP status other than 2xx counts as a failure. openNDS logs the first failure as an error and then stays quiet until the FAS answers again.

Deauthed and custom notices are queued and sent by the same background job as the polls, so they never hold up the gateway. When openNDS stops, it tries for up to about 5 seconds to send what is still queued.

Testing a FAS
*************

* ``opennds status`` shows the gateway hash and whether the derived key is used.
* ``opennds send_to_fas_custom "hello"`` sends a custom notice.
* With ``option debuglevel '3'`` every request and reply is in the system log, starting "FAS:".
