The Built-in Portal Pages
#########################

openNDS v12 makes its own portal pages. No script is run for them.

The pages are:

* **Welcome** (login_option_enabled 1): a Continue button and, under it, a link to the terms of service. The template is templates/splash.html.
* **Login** (login_option_enabled 2): asks for a name and an email address, and for agreement to the terms of service.
* **Terms of Service**: the venue's terms, with a button back to the welcome or login page.
* **Wait**: shown for two seconds after a successful login. It then moves on to the online page by itself, without JavaScript.
* **Online**: shown once, after the wait page. It tells the visitor they are online. A Continue button takes them to the web page they first asked for (shown only when that was a plain http or https address), and a second button opens the status page. The template is templates/welcome.html.
* **Error**: shown if a login is refused, for example by a custom binauth script.
* **Status**: shows the time and data left, the data used, and a Log out button. Visitors can open it at any time at http://status.client (or the gatewayfqdn you set). A "More details" section, closed until tapped, shows the device's address and MAC, when it logged in, when the session ends, the speed limits, the current speed and the data allowance for download and upload. It needs no JavaScript.
* **511 (please log in)**: shown to a visitor who is not logged in and asks for the status page or an old login link. Its Continue button starts the login again.
* **Portal configuration pending**: only with FAS enrolment (:doc:`enrol`), shown to visitors while the router waits for the FAS to approve it, with the pairing code that staff on site read from a phone. HTTP 503. The template is templates/pending.html.

Mode 0 without FAS uses the welcome page, as mode 1 does.

Languages
*********

The pages come in ten languages: English (en), German (de), French (fr), Spanish (es), Italian (it), Dutch (nl), Portuguese (pt), Polish (pl), Arabic (ar) and Simplified Chinese (zh-Hans).

* ``option language`` sets the language a visitor sees first. The default is en.
* ``list languages`` sets which languages are offered. The default is every installed language.
* A visitor can pick another language from the list at the bottom of each page. This works without JavaScript. The choice is kept for the device (by its MAC address), so it is still used after the visitor logs out or their session ends and they log in again. openNDS remembers the choice of the last 256 devices until it restarts.
* If the language you set is not offered, English is used.

Example, a venue in Germany offering German and English::

    option language 'de'
    list languages 'de'
    list languages 'en'

The text of each language is in /usr/lib/opennds/pages/lang/<language>.txt. A line missing from a language file is shown in English.

Terms of Service
****************

The terms of service page fills in three details from the config:

* ``option terms_operator`` - who runs the service. Default: the gateway name.
* ``option terms_email`` - where visitors can ask about their data. Default: "the network operator".
* ``option terms_retention`` - how long login details are kept. Default: "90 days".

Example::

    option terms_operator 'Example Cafe'
    option terms_email 'wifi@example.com'
    option terms_retention '30 days'

.. warning::
 The shipped terms are a starting point only. They are not legal advice. Check them against the rules where your venue is.

To use your own terms, write them in /etc/opennds/terms/<language>.txt, for example /etc/opennds/terms/en.txt. Start from a copy of /usr/lib/opennds/pages/terms/en.txt. Your files are used before the shipped ones and are not touched by an upgrade.

The main package has the English terms only. The terms in the other nine languages are in the package **opennds-terms-translations**. If there are no terms in the visitor's language, the English terms are shown with a short note saying so.

The format of a terms file is simple text:

* A line starting with ``#`` is a note and is not shown.
* A line starting with ``## `` is a heading.
* A line starting with ``- `` is a bullet point. ``1. ``, ``2. ``... are numbered points.
* An empty line starts a new paragraph.
* ``{{v:operator_name}}``, ``{{v:contact_email}}`` and ``{{v:data_retention}}`` are replaced by the three options above.

Look and pictures
*****************

The pages use /etc/opennds/htdocs/splash.css, and the pictures images/logo.png, images/splash.jpg and images/favicon.png in the same folder. Replace them with your own; an upgrade keeps them.

Branding
--------

These options change the built-in pages without editing any file:

* ``option brand_logo`` - the logo. A file under the web root (/etc/opennds/htdocs), for example ``images/cafe-logo.png``, or an http or https address. Default: images/logo.png.
* ``option brand_banner`` - the big picture on the welcome, login and online pages, given in the same way. Default: images/splash.jpg.
* ``option brand_text`` - one line of text under the header of every page.
* ``option brand_link`` - an http or https link shown in the footer of every page, and ``option brand_link_text`` - its text (default: the address itself).

A picture or link on another server only works before login if that server is in the walled garden (see :doc:`config_access`). A value that is not a plain file name or an http(s) address is not used, and a warning is logged.

Example::

    option brand_logo 'images/cafe-logo.png'
    option brand_text 'Free Wi-Fi for our customers'
    option brand_link 'https://cafe.example.com/'
    option brand_link_text 'Our menu'

The page templates are in /usr/lib/opennds/pages/templates. To use changed templates, copy the whole pages folder somewhere else, change your copy and set ``option pagesdir`` to it. An upgrade does not change your copy, so check it against the new templates after an upgrade.

What is logged
**************

Each Continue (mode 1) or login (mode 2) is written to the log file /[tmpfs_dir]/ndslog/ndslog.log, with the name and email address for mode 2, and whether it worked. For example::

    user-email-login, user=Ann Smith, email=ann@example.com, status=authenticated, mac=..., ip=..., client_type=cpd_can, ua=...

The login is also given to BinAuth as method ``ndsctl_auth``, as in v11, so a custom binauth script can still set limits or refuse the login. In mode 2 the custom value holds ``username=... emailaddress=...`` (base64 encoded, as before).

Custom pages
************

For pages of your own, you can still use:

* a custom themespec script (login_option_enabled 3, see :doc:`themespec`), or
* a custom status page script (``option statuspath``, see :doc:`clientstatus`), or
* FAS (see :doc:`fas`).

Custom themespec and status page scripts are run by the legacy helper /usr/lib/opennds/libopennds.sh. They are supported in v12, but are deprecated. The v11 style sheet is kept as splash-v11.css for them.
