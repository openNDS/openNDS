Email: Block List, Welcome Emails, Bounces and Notifications
############################################################

openNDS checks every email address typed on its login page, and can, if you turn it on, send email itself: a welcome email to a visitor, and a digest of events to you. It needs no extra package beyond a TLS library and the certificate authorities, and no scripts.

Email is built into the opennds program. All the mail server work is done by a helper (``opennds email_job``) that openNDS starts in the background, one job at a time, so a login never waits for a mail server, even one that is switched off.

The email address check (always on)
***********************************

When a visitor logs in with an email address (``login_option_enabled 2``, or an ``email`` field of a theme, ``login_option_enabled 5``), the address is checked:

1. **Its form**: letters, digits and ``. _ % + -`` before the @, no two dots in a row, a domain with a dot; at most 128 bytes, 64 before the @.
2. **Minimum lengths**, as in the original BlueWave portal: at least 2 characters before the @ and in the first part of the domain, and at least 6 before the @ for the big free providers (first part of the domain gmail, googlemail, google, yahoo, aol, hotmail, live, mail, email, mac or me).
3. **The block lists**:

   * ``/usr/lib/opennds/email_blocklist.default``, shipped with openNDS and replaced when the package is upgraded. It has the made-up and rude names before the @ (``user:`` entries, such as ``user:test`` and ``user:noone``) and the misspelt and throw-away providers (``provider:`` entries, such as ``provider:gnail`` and ``provider:mailinator``) of the original portal.
   * ``/etc/opennds/email_blocklist``, your own list. It is kept when the package is upgraded. The comments in it explain the entry forms:

.. code-block:: text

   user:<local part>    this part before the @, at any domain
   provider:<label>     this first label of the domain (gnail matches gnail.com)
   domain:<domain>      this whole domain
   domain:*.<domain>    the subdomains of this domain
   <address>            this exact address
   allow:<entry>        allow an entry of the shipped list, e.g. allow:user:info

Entries are not case sensitive. Both lists are read when openNDS starts, and again when a file changes (checked at each login). At most 5000 entries and 256 KB for both files together.

An address that fails the form check gets the usual "Some details are missing or not valid" message. An address that is too short, or is listed, gets "This email address cannot be used. Please enter a different email address." (string ``login.email_blocked``). The typed values are kept, so the visitor only changes the address. Each refusal is a line in the log file, for example::

   email-blocked, reason=list user:test, mac=aa:bb:cc:dd:ee:ff

To check what the lists hold: ``opennds email_status``.

Logins from a FAS
*****************

A FAS, local or remote, can ask for an email address on its own pages. When the custom string it sends with a login holds the address as the built-in login writes it, openNDS checks the address on the router too, exactly as one typed on its own login page: the form and the block lists always, and with ``email_enable 1`` also known bounces, blocked attempt counting and the device blacklist. With ``email_enable 1`` a login that is let in also gets the welcome email and the login event for the digest.

The custom string (before base64) is name=value pairs separated by spaces, with a space, =, & and % in a value written as %20, %3D, %26 and %25::

   username=Rob%20White emailaddress=rob@example.com lang=en

Only ``emailaddress`` is needed for the checks. A login whose custom string has no ``emailaddress`` is not checked, so a FAS that does not ask for an email address works as before. The name/email FAS in forward_authentication_service/fas-name-email sends this string.

The welcome email is in the ``lang`` language when the router offers it (option ``languages``). A missing or unknown ``lang`` uses the language the device chose on the router's pages, if any, then the ``language`` option.

The address is checked once for each login, before BinAuth, so a refused address is one blocked attempt:

* **fas_secure_enabled 3** (every remote FAS): openNDS reads the login from the FAS list at its poll. A refused login is not let in, and BinAuth is not run. openNDS tells the FAS why with a custom notice (``refused rhid=<rhid> reason=<invalid|email_blocked|blacklisted|binauth> attempts_left=<n>``, see :doc:`fas_api`) and then acknowledges the entry, so the FAS removes it from its list. The name/email FAS then shows its login page again with the reason and the attempts left, or the blocked page for a blacklisted device. If the FAS offers the same entry again, for example because the notice could not be sent, openNDS refuses it again without counting it again. A login that passes the email checks but that BinAuth refuses is reported the same way with reason ``binauth`` (not a blocked attempt), and no welcome email is sent.
* **fas_secure_enabled 1 and 2** (a FAS on the router, http): the client comes back to the router with the custom string in its query. A refused login is sent back to the FAS, as when BinAuth refuses it, and BinAuth is not run. The reason is not passed to the FAS at these levels.

The refusals are in the log and the email log as for the built-in login.

Turning email on
****************

Email is off by default. Everything else on this page needs::

   uci set opennds.@opennds[0].email_enable='1'

and a mail account for the router.

What the router needs
=====================

* A TLS library for libustream: ``libustream-mbedtls`` (or ``libustream-openssl`` or ``libustream-wolfssl``) and the certificate authorities, ``ca-bundle``. Most OpenWrt images have them already. If they are missing, openNDS says so in the log and in ``opennds email_status``, and sends nothing.
* A mail account: an SMTP server to send, and for bounce learning and blocked attempt records, an IMAP mailbox to read. Use an account for the router only, not your own mailbox.

Mail is always sent over TLS, and the server certificate is always checked against the installed certificate authorities. There is no setting for plain text and no way to turn the check off, because the password is sent to the server. A server with a certificate from a private CA cannot be used.

OAuth is not supported: for providers that need it (for example some Gmail and Microsoft 365 accounts) use an app password, or another mail account.

The mail server settings: /etc/config/opennds_email
===================================================

The server names and passwords are in their own file, ``/etc/config/opennds_email``, readable by root only (mode 600), never in ``/etc/config/opennds``, which is readable by everyone and often pasted into support questions. If other users can read the file, openNDS logs a warning (without its contents) and still uses it. The file is installed with placeholder defaults so it can be configured directly with ``uci set``:

.. code-block:: text

   config smtp 'smtp'
   	option host 'smtp.example.org'
   	option port '465'
   	option tls 'implicit'          # implicit (465, the default) or starttls (587)
   	option user 'portal@example.org'
   	option password 'change-me'
   	option from 'portal@example.org'

   config imap 'imap'
   	option host 'imap.example.org'    # if missing, the smtp host is used
   	option port '993'
   	option tls 'implicit'          # implicit (993, the default) or starttls (143)
   	# user and password: if missing, the smtp values are used
   	option folder 'INBOX'

* ``port``: if missing, the usual port for the ``tls`` setting.
* ``from``: if missing, ``user`` is used if it is an address.
* imap ``host``, ``user`` and ``password``: if missing, the smtp values are used (a server that does both needs only the smtp section and an ``imap`` section with no host). Without an ``imap`` section there is no bounce learning and no mailbox records, and ``opennds email_test`` says ``There is no imap section``.
* ``host`` is a host name, or an IPv4 address (the certificate must then be for that address).

**Backups:** a config backup (``sysupgrade -b``, or the LuCI backup) contains this file, passwords and all, and so do ``/etc/opennds/email_blocklist`` and ``/etc/opennds/mac_blacklist``. Keep backups safe. A sysupgrade keeps the files.

Test the settings
=================

::

   opennds email_test you@example.org

sends a test message with the smtp section and logs in to the mailbox with the imap section, and prints each step and the reason if one fails (for example "the server certificate failed the check: certificate has expired", or the server's own reply to the login). It works whether or not openNDS is running. With ``debuglevel 3`` the whole conversation is also written to the log, with every password shown as ``***``.

The email options
=================

In ``/etc/config/opennds``:

.. list-table::
   :header-rows: 1

   * - Option
     - Default
     - Meaning
   * - ``email_enable``
     - 0
     - The main switch. 0: only the address check above runs, nothing else on this page.
   * - ``email_welcome``
     - 0
     - Send a welcome email to an address used to log in. Needs the smtp section.
   * - ``email_bounce_learn``
     - 0
     - Learn the addresses that bounce, and refuse them. Needs the smtp and imap sections.
   * - ``email_blacklist_after``
     - 0
     - 0: off. Above 0: count blocked login attempts, and block a device after this many. ``5`` is suggested (the value of the original portal): with fewer, some visitors are blocked before they have read the message.
   * - ``email_notify``
     - 0
     - Send the digest of events. Needs the smtp section and ``email_notify_to``.
   * - ``list email_notify_to``
     - (none)
     - Who gets the digest, at most 5 addresses.

Restart openNDS after changing them. ``/etc/config/opennds_email`` is read again when it changes.

Welcome emails
**************

With ``email_welcome 1``, a visitor who logs in with an address gets a welcome email, in the language they chose on the portal pages. A later login with the same address, a day or more later, gets a "welcome back" email. At most one email goes to an address in 24 hours, and at most 3 from one device in an hour, so the login page cannot be used to send mail to anyone.

The text is in the language files (section :doc:`pages`):

* ``mail.welcome.subject`` and ``mail.welcome.body``, ``mail.welcome_back.subject`` and ``mail.welcome_back.body``. ``%1`` is the gateway name and ``%2`` the visitor's address. These strings are translated in every shipped language.
* To use your own text for every language, write it in ``/etc/opennds/email_welcome.txt`` (and ``/etc/opennds/email_welcome_back.txt``), plain text, up to 2 KB, with ``%1`` and ``%2`` if you like. The subjects stay as in the language files. For your own text in one language, put the ``mail.*`` keys in ``/etc/opennds/lang/<code>.txt``.

Welcome emails are plain text, with no links and nothing that tracks the reader. They carry the headers that the original portal sent and that mail providers expect (``From``, ``Date``, ``To``, ``Message-ID``, ``Reply-To``, ``Content-Type: text/plain; charset=utf-8``, and ``Comments: UserDeclaredAddress``), and also ``MIME-Version``, ``Content-Transfer-Encoding``, ``Auto-Submitted: auto-generated`` and ``Precedence: bulk``, so automatic replies are not sent back.

Bounce learning
***************

With ``email_bounce_learn 1``, an address that a welcome email was sent to is **pending** for 48 hours. While any address is pending, the mailbox is searched for a bounce (a message from postmaster, mailer-daemon or "mail delivery" that names the address); at most 5 addresses in one session. A router with nothing pending never connects to the mailbox.

The search is started in the background, so a login never waits for it, and it is not made at a fixed short interval, so a busy venue does not make a login to the mailbox every few seconds:

* **After an email is sent** (a welcome email, say) and an address is pending, a search is started 60 seconds later, so a bounce has time to reach the mailbox, but never within 5 minutes of the last search. Emails sent in a burst, for a dozen logins, make one search: the 60 seconds are counted from the first of them.
* **Slowly in between:** while any address is pending, a search is also made every ``sessiontimeout`` (the option, in minutes, converted to seconds), but never more often than every 5 minutes, also if ``sessiontimeout`` is 0 or very small. With the default ``sessiontimeout`` of 1440 minutes that is once a day.

An address that bounced is refused at the next login, with the ``login.email_blocked`` message, and is logged::

   email-bounce, email=someone@example.com, delivery_status=confirmed

``confirmed`` means the bounce was also a standard delivery status report; ``unconfirmed`` means it only matched the looser search. Both block the address. An address with no bounce after 48 hours is good, and is forgotten after another day.

The first login with an address that does not work always gets in, because the bounce cannot exist yet; the next one is refused once the bounce has been seen (usually within minutes).

Only the pending addresses are searched for, so a bounce for an address that never logged in on this router does nothing. Someone who knows the mailbox address could still send a fake bounce naming a visitor's address; keep the mailbox address private, and use ``opennds blocklist <address> remove`` to clear a wrong block.

Blocked attempts and the device blacklist
*****************************************

With ``email_blacklist_after`` above 0, each refused login (a listed or too short address, or an address known to bounce) is counted for the device (MAC address) and the address. The login page then also says how many attempts are left ("3 attempt(s) left before this device is blocked", string ``login.attempts_left``). When a device reaches the number, it is blacklisted: it can still reach the portal, but it is only shown a blocked page (no login form and no button) with the message "This device has been blocked after repeated invalid login attempts. If you think this is a mistake, please contact the network operator." (string ``login.blacklisted``). The attempt that blacklists it already shows that page, and so does every later request from the device, before any address it types is checked, so nothing more is counted or recorded for it.

If the imap section is set up, each blocked attempt is also written to the mailbox, as a message from the router's address to itself with the subject "New Blocked Login" and the lines ``Email: <address>`` and ``MAC Address: <mac>``, the same format as the original portal. All routers that use the same mailbox count these records, so a device blocked at one entry point is counted at the others. Records and bounces older than 90 days are deleted from the mailbox once a day, so a blacklist ages out.

You can also block devices yourself: list MAC addresses in ``/etc/opennds/mac_blacklist``, one per line (``#`` starts a comment). The file is read again when it changes.

Phones and laptops now often use a private (random) MAC address, usually the same each time for one network, so counting by MAC normally works, but a visitor can change it. The device blacklist is a deterrent, not a barrier; the address checks are the stronger part.

Example: ``option email_blacklist_after '5'`` in ``/etc/config/opennds``.

Blacklisted devices are listed, checked and removed with ``opennds blacklist``::

   opennds blacklist                            # every blacklisted MAC: learned, and from /etc/opennds/mac_blacklist
   opennds blacklist aa:bb:cc:dd:ee:ff          # is this device blacklisted, and how many blocked attempts
   opennds blacklist aa:bb:cc:dd:ee:ff remove   # clear a learned blacklist, its count and its records in the mailbox

Bounced addresses are kept apart from devices, so a visitor who comes back with another (random) MAC address, at this or another entry point, still cannot use them. They are listed, checked and removed with ``opennds blocklist``::

   opennds blocklist                            # the learned (bounced) addresses, and the block list counts
   opennds blocklist someone@example.com        # is this address blocked: learned, or by a block list entry
   opennds blocklist someone@example.com remove # clear a learned bounce, its count and its records in the mailbox

``remove`` never writes to the router's flash: a MAC in ``/etc/opennds/mac_blacklist`` must be taken out of that file, and an address blocked by a block list entry needs an ``allow:<entry>`` line in ``/etc/opennds/email_blocklist`` (or the entry removed from that file); the command says so. The learned blacklist and bounces are in RAM, so a restart clears them; the mailbox records count again at the device's next blocked attempt.

Notifications to you
********************

With ``email_notify 1`` and ``email_notify_to``, openNDS sends a digest of events: logins with an email address, blocked attempts, blacklisted devices, learned bounces and openNDS starts. A digest is sent when 20 events are waiting, or 24 hours after the first one, whichever comes first, so a busy venue does not flood your mailbox. The subject is "openNDS: Event Digest for" and the gateway name, for example "openNDS: Event Digest for My Cafe". The message starts with "Event count since last digest" and the number of events in that digest. Each event is a short block of lines in English: the event, the date and time (UTC), the gateway name and the details from the log (fields typed, MAC and IP address, client type, browser, requested page). Events waiting are kept in RAM only, so a restart loses them; they are in the log as well.

The headings come from the English strings ``mail.admin.*``, which you can change in ``/etc/opennds/lang/en.txt``.

The email log
*************

Email events have their own log file, kept apart from the openNDS log so they are easy to find:

``<log_mountpoint>/opennds/email_log.log``

(``/tmp/opennds/email_log.log`` unless ``log_mountpoint`` is set; it is in the folder of the openNDS log, ``opennds_log.log``). It is kept in exactly the same way as the openNDS log: it is on ``log_mountpoint`` (never on the router's flash), it is cut, in place, to the last ``max_log_entries`` lines, and when free space is low lines are skipped. Read it with:

``opennds read_email_log``

and, to keep printing new lines as they are written (Ctrl-C to stop):

``opennds read_email_log -f``

Each line has the date and time, then ``email:`` and the event, for example::

   Fri Dec 11 12:30:01 UTC 2026 email: started, welcome=1, bounce_learn=1, blacklist_after=5, notify=1 (1 recipients), smtp=set up, imap=set up
   Fri Dec 11 12:31:10 UTC 2026 email: welcome done, email=someone@example.com, mac=aa:bb:cc:dd:ee:ff
   Fri Dec 11 12:36:12 UTC 2026 email: bounce_poll done, addresses=1
   Fri Dec 11 12:36:12 UTC 2026 email: bounce_poll result: bounced someone@example.com unconfirmed
   Fri Dec 11 12:36:12 UTC 2026 email: bounce learned, email=someone@example.com, delivery_status=unconfirmed, the address can no longer be used to log in
   Fri Dec 11 12:40:00 UTC 2026 email: login blocked, reason=list user:test, email=test@example.com, mac=aa:bb:cc:dd:ee:ff
   Fri Dec 11 12:41:00 UTC 2026 email: device blacklisted, mac=aa:bb:cc:dd:ee:ff, blocked attempts=5
   Fri Dec 11 12:45:00 UTC 2026 email: welcome failed, email=other@example.com, reason=the server certificate failed the check: certificate has expired

It records welcome and welcome-back emails (sent or failed, and why), the digest, bounce searches and what they found, mailbox records and housekeeping, blocked logins and blacklisted devices, ``opennds blacklist`` and ``opennds blocklist`` removals, pauses and dropped messages, warnings about the settings, and every ``opennds email_test``. Passwords are never in it. The log is not encrypted: it holds the email addresses and MAC addresses of visitors, so treat it as you treat the openNDS log. The mail conversation itself (with ``debuglevel 3``, passwords shown as ``***``) goes to the openNDS log, not to the email log.

Limits and failures
*******************

* A connection must open in 10 seconds, each server reply must come in 15 seconds, and a whole job must finish in 40 seconds.
* At most 20 jobs wait in a queue (the oldest welcome email is dropped first when it is full).
* All messages together (welcome, digest and records): at most 2 × ``maxclients`` an hour (500 with the default). Over that, messages are dropped and counted, with one warning an hour.
* After 3 failed jobs in a row, email pauses for 10 minutes.
* Failures are logged (never with a password) and never affect a login. ``opennds email_status`` shows the queue, the pause, the counts and the last error.

Privacy
*******

* The email log holds addresses and MAC addresses in clear (see above), on ``log_mountpoint`` and cut to ``max_log_entries`` lines.
* Email addresses and MAC addresses are kept in the daemon's RAM only, as hashes, except an address that is pending a bounce check, which is kept in RAM until the check is done (it is needed for the search). Nothing is written to the router's flash.
* The mailbox holds the records of blocked attempts and the bounces, for at most 90 days.
* The visitor's address is only ever in the ``To:`` and ``Comments:`` headers and the body of their own welcome email, after the form check, which allows no spaces, quotes, brackets or line breaks.
* Tell your visitors that the address they enter may be sent a welcome email, for example in your terms of service.

Status
******

``opennds email_status`` prints the state as text. ``opennds status`` has an ``email`` object::

   "email":{
     "blocklist_entries":"66",
     "enabled":"yes",
     "smtp":"set up",
     "imap":"set up",
     "queue":"0",
     "pending":"1",
     "bounced":"0",
     "blacklisted":"0",
     "sent":"12",
     "failed":"0",
     "last_error":""
   },

With email off it has only ``blocklist_entries`` and ``"enabled":"no"``.
