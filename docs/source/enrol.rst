FAS Enrolment: Routers Get Their Key From the FAS
#################################################

With a FAS that serves many routers, copying each router's ``faskey`` into the FAS by hand is slow and easy to get wrong. With FAS enrolment the FAS gives each router its key, and an operator approves each router on the FAS admin page.

The FAS side (the enrolment script and the admin page) is a separate project. The exchange between router and FAS is described in :doc:`fas_api` (section "FAS enrolment").

How it works
************

1. The router starts with ``option fas_enrol '1'``. It has no key yet, so it asks the FAS to join, over HTTPS, and gets back a number from the FAS. From that number and its own request, router and FAS both work out the same **pairing code**, eight digits shown as two groups of four, eg ``1234 5678``.

2. While the router waits, every client that is not logged in gets a short page in its language, instead of being sent to the FAS::

     Portal configuration pending.
     If this persists, please inform a responsible person.
     Pairing code: 1234 5678

   So someone on site joins the network with a phone, opens any web page and reads the pairing code. The code is also shown by ``opennds status table``, in the JSON from ``opennds status``, and by ``opennds enrol status``, and written to the log.

3. The operator finds the router's request on the FAS admin page, types in the pairing code (with or without the space) and approves it. The code only confirms that the request on the admin page is the one from this router; it is not a secret.

4. The router picks up its key, wrapped so that only this router can open it, saves it as ``option faskey`` and starts working at once, with no restart. It then confirms to the FAS that it has the key.

5. If the operator disables the router on the admin page, the router logs out its clients, drops the key and asks to join again (back to step 1).

What the router does while it waits
***********************************

* The firewall works as normal: the router stays reachable, and trusted MACs, users_to_router and the walled garden work.
* Clients that are not logged in see the waiting page (HTTP 503). Clients asking with RFC 8908 (captive portal API) are told that the network is captive, with no portal url yet.
* The router asks the FAS every ``fas_enrol_poll_interval`` seconds (default 60) whether it has been approved.
* If the FAS turns the request down, the router waits an hour before asking again (or asks at once with ``opennds enrol request``). The waiting page then has no pairing code.

When it applies
***************

Enrolment only applies with a remote FAS: ``fas_secure_enabled`` 1 to 4, and a FAS that is not on the router. With the built-in pages, a themespec, a FAS on the router itself, or level 0, ``fas_enrol`` is ignored with a log line, and the router keeps its own random ``faskey`` as before.

It also needs ``enable_serial_number_suffix`` (on by default), so that routers with the same gatewayname still have different gateway hashes and get different keys.

The router always talks to the FAS over HTTPS with the certificate checked, whatever the FAS level:

* Levels 3 and 4: the enrolment url is the FAS url, unless ``fas_enrol_url`` is set.
* Levels 1 and 2: the FAS url is http, so ``fas_enrol_url`` must be set to an https url.
* A FAS with a certificate from its own (private) certificate authority: set ``fas_enrol_ca`` to that CA's certificate file on the router.

While enrolment is on, a ``faskey`` typed in by hand is not used: only a key that came from the FAS for this router's current gateway hash. To use a key of your own, turn enrolment off.

If the gatewayname or the MAC address changes, the gateway hash changes, so the router asks to join again.

Options
*******

See :ref:`fas_enrol <set-fas-enrol>`. In short::

	option fas_enrol '1'
	# Only needed at levels 1 and 2, or for an enrolment script at another url
	#option fas_enrol_url 'https://fas.example.com/enrol.php'
	# Only needed for a FAS with its own certificate authority
	#option fas_enrol_ca '/etc/opennds/fas-ca.crt'
	#option fas_enrol_poll_interval '60'
	#option fas_enrol_check_interval '900'

Commands
********

``opennds enrol status``
	The state (waiting for approval, working, rejected, disabled), the pairing code while waiting, the gateway hash, the enrolment url, when the FAS last answered and the last error.

``opennds enrol request [--yes]``
	Drop the key (if any) and send a new join request, with a new pairing code. It asks for confirmation first (``--yes`` for scripts), because clients wait until the new request is approved.

``opennds status table`` shows the same state in its FAS section, and ``opennds status`` has it in the ``gateway.fas`` object.

Checks while working
********************

* At each start the router asks the FAS, with a signed request, whether it is still approved.
* At levels 1 and 2 it asks again every ``fas_enrol_check_interval`` seconds (default 900).
* At levels 3 and 4 the FAS tells it on the normal polls. A "disabled" reply on a poll is checked with the FAS before the router acts on it.
* Only a reply signed with the router's key can make it drop the key. Connection failures and server errors are retried, starting after 10 seconds and doubling up to 10 minutes.
* If the FAS refuses the router's signed requests for an hour (for example because its master key was changed), the router asks to join again by itself.

Files
*****

* ``/etc/opennds/enrol``: the state, the gateway hash, the request id, the router's public key, the pairing code and when it last changed. No secrets.
* ``/etc/opennds/enrol.key``: the private key of the current request, mode 0600. It is kept across reboots, because approval may take days, and deleted once the key has been picked up.

Both are in /etc, so they survive a reboot and are kept by a sysupgrade.

Logging out on disable
**********************

Clients logged out because the FAS disabled the router are logged with the reason ``fas_disabled_deauth`` (BinAuth gets the same method).
