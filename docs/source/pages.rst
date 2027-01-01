The Built-in Portal Pages
#########################

openNDS v12 makes its own portal pages. No script is run for them.

The pages are:

* **Welcome** (login_option_enabled 1): an Accept Terms of Service button and, under it, a Read Terms of Service button. The template is templates/splash.html.
* **Login** (login_option_enabled 2): asks for a name and an email address (or the fields set with ``list login_fields``, see :ref:`set-login-fields`), a required checkbox agreeing to the terms of service, and a Read Terms of Service button (not a form submit) between the checkbox and Sign in.
* **Terms of Service**: the venue's terms, with a button back to the welcome or login page, or to the status page if the visitor is already logged in.
* **Wait**: shown for two seconds after a successful login. It then moves on to the online page by itself, without JavaScript.
* **Online**: shown once, after the wait page. It tells the visitor they are online. It has one Continue button, which always opens the status page. It does not send the visitor on to the web page they first asked for, because that is usually the connectivity check address of the device. The template is templates/welcome.html.
* **Error**: shown if a login is refused, for example by a custom binauth script.
* **Status**: shows the time left, the data downloaded and uploaded (a bar in the row when that direction has a quota; otherwise the amount, in KB when it is under 1 MB), a Log out button and, under it, a Read Terms of Service button. Visitors can open it at any time at http://status.client (or the gatewayfqdn you set). A "More details" section, closed until tapped, shows the device's MAC address, its IPv4 address and its IPv6 address (one address: a global unicast address if the neighbour table has one for that MAC on the gateway interface, otherwise a ULA, otherwise a link-local address; FAILED and INCOMPLETE entries are left out; the IPv4 or IPv6 row is omitted when that address is missing), when it logged in, when the session ends, the speed limits, the current speed and the data allowance for download and upload. It needs no JavaScript.
* **511 (please log in)**: shown to a visitor who is not logged in and asks for the status page or an old login link. Its Continue button starts the login again.
* **Portal configuration pending**: only with FAS enrolment (:doc:`enrol`), shown to visitors while the router waits for the FAS to approve it, with the pairing code that staff on site read from a phone. HTTP 503. The template is templates/pending.html.

Mode 0 without FAS uses the welcome page, as mode 1 does.

Languages
*********

The pages come in thirty languages. The picker lists the left to right languages in alphabetical order by language code: Czech (cs), Welsh (cy), Danish (da), German (de), Greek (el), English (en), Spanish (es), Finnish (fi), French (fr), Irish (ga), Scottish Gaelic (gd), Hindi (hi), Hungarian (hu), Indonesian (id), Italian (it), Japanese (ja), Korean (ko), Norwegian Bokmål (nb), Dutch (nl), Polish (pl), Portuguese (pt), Romanian (ro), Russian (ru), Swedish (sv), Turkish (tr), Ukrainian (uk), Vietnamese (vi), Simplified Chinese (zh-Hans) and Traditional Chinese (zh-Hant), followed by the right to left languages, also in alphabetical order by code: Arabic (ar). English is the default. The twenty languages added after the original ten (Japanese, Korean, Traditional Chinese, Russian, Ukrainian, Turkish, Hindi, Indonesian, Vietnamese, Swedish, Norwegian Bokmål, Danish, Finnish, Greek, Czech, Romanian, Hungarian, Welsh, Scottish Gaelic and Irish) are initial translations: native speakers are welcome to correct them.

* ``option language`` sets the language a visitor sees first. The default is en.
* ``list languages`` sets which languages are offered. The default is every installed language.
* A visitor can pick another language from the list at the bottom of each page. This works without JavaScript. The choice is kept for the device (by its MAC address), so it is still used after the visitor logs out or their session ends and they log in again. openNDS remembers the choice of the last 256 devices until it restarts.
* If the visitor has not picked a language yet, the page uses the browser's Accept-Language header when it matches an offered language. For example zh-TW and zh-HK select Traditional Chinese (zh-Hant), zh and zh-CN select Simplified Chinese (zh-Hans), and no (Norwegian) selects Bokmål (nb).
* If the language you set is not offered, English is used.

Example, a venue in Germany offering German and English::

    option language 'de'
    list languages 'de'
    list languages 'en'

The text of each language is in /usr/lib/opennds/pages/lang/<language>.txt. A line missing from a language file is shown in English.

Adding a language
=================

Your own language files go in /etc/opennds/lang/. openNDS reads them as well as the shipped ones in /usr/lib/opennds/pages/lang/, and a package upgrade does not touch them. (A firmware upgrade keeps only the files OpenWrt is told to keep: add /etc/opennds/lang/ and /etc/opennds/terms/, and /etc/opennds/themes/ if you use a theme, to /etc/sysupgrade.conf.)

1. Copy the English file, naming the new one with the language code, for example Catalan (ca)::

    mkdir -p /etc/opennds/lang
    cp /usr/lib/opennds/pages/lang/en.txt /etc/opennds/lang/ca.txt

   The code is the file name without .txt. It is made of letters, digits, - and _ (for example ca, pt-BR or zh-Hans). It is what ``option language``, ``list languages`` and the picker use.

2. Set the three lines at the top of the file:

   * ``lang=ca`` is the language tag put in the page (``<html lang="ca">``), for browsers and screen readers. If it is missing, the code is used if it starts with two lower case letters, otherwise en.
   * ``dir=ltr``, or ``dir=rtl`` for a language written right to left, such as Arabic or Hebrew. It sets ``<html dir>`` and the picker entry; anything else is ltr. openNDS keeps names, addresses and numbers filled into the text in one piece on a right to left page. There is nothing else to set: the style sheet follows the page direction.
   * ``name=Català`` is the name shown for the language in the picker at the bottom of each page. Write it in the language itself. If it is missing, the code is shown.

3. Translate the other lines: keep each key (the part before the first =) and change only the text after it. %1, %2 are filled in by openNDS (keep them, in any order the sentence needs). The comments in en.txt explain the format. A line you leave out is shown in English, so you can start with a few lines.

4. Optionally, add the terms of service in the language as /etc/opennds/terms/ca.txt, starting from a copy of /usr/lib/opennds/pages/terms/en.txt (see below). Without it, the English terms are shown with a short note saying so. With it, a note says the translation is informational and the English version prevails (not for English and German, whose terms are not translations).

5. Offer it. With no ``list languages``, every installed language is offered, so the new one is offered at once. If you set ``list languages``, add it there, and set ``option language`` if it should be the first one visitors see::

    uci add_list opennds.@opennds[0].languages='ca'
    uci commit opennds
    service opennds restart

   New languages are listed in the picker together with the shipped ones: left to right languages (dir=ltr) in alphabetical order by language code, then right to left languages (dir=rtl) in alphabetical order by language code. A file you add or change is read for each page, so a change to the text shows without a restart.

A file in /etc/opennds/lang/ with the code of a shipped language changes that language: its lines are read after the shipped file, so you only need the lines you want to change. For example /etc/opennds/lang/en.txt with ``splash.continue=Get online`` changes the English Accept Terms of Service button, and every other language that has no translation of that line.

Terms of Service
****************

The terms of service page fills in three details from the config:

* ``option terms_operator`` - who runs the service. Default: the gateway name.
* ``option terms_email`` - where visitors can ask about their data. Default: "the network operator".
* ``option terms_retention`` - how long login details are kept, shown in the visitor's language. A duration such as ``30 days``, ``1 day``, ``24 hours``, ``2 weeks``, ``3 months`` or ``1 year`` (a bare number is days). Default: 90 days. A phrase that is not a duration is shown as written.

Example::

    option terms_operator 'Example Cafe'
    option terms_email 'wifi@example.com'
    option terms_retention '30 days'

.. warning::
 The shipped terms are a starting point only. They are not legal advice. Check them against the rules where your venue is.

To use your own terms, write them in /etc/opennds/terms/<language>.txt, for example /etc/opennds/terms/en.txt. Start from a copy of /usr/lib/opennds/pages/terms/en.txt. Your files are used before the shipped ones and are not touched by an upgrade.

The main package has the English terms only. The terms in the other twenty-nine languages are in the package **opennds-terms-translations**. If there are no terms in the visitor's language, the English terms are shown with a short note saying so. Like the added language files, the added terms translations are initial ones: native speakers are welcome to correct them.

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

Colours, background and footer
------------------------------

* ``option brand_colour`` - the colour of the buttons and links, ``#rgb`` or ``#rrggbb``. The text on the buttons is black or white, whichever reads better on that colour. In dark mode, and on a dark page background, links keep the colour of the theme so they stay readable.
* ``option brand_background_colour`` - the colour of the page background, ``#rgb`` or ``#rrggbb``. Only the background changes: on a wide screen the text stays on its card in the usual colours; on a phone, where the text sits on the background, the light or dark colours are chosen to suit it.
* ``option brand_background_image`` - a picture for the page background, given as ``brand_logo``. It covers the page.
* ``option brand_footer_text`` - one line of text in the footer of every page, at most 200 characters.

These are added to the pages as a small style block after splash.css, only for the options that are set.

Example::

    option brand_colour '#ffcc00'
    option brand_background_colour '#102030'
    option brand_footer_text 'Example Cafe, 1 High Street'

Brand pictures
--------------

``brand_logo``, ``brand_banner`` and ``brand_background_image`` are checked before they are used:

* PNG, JPEG, GIF or WebP, found from the file itself, not its name. SVG and anything else are not allowed.
* 1 MB or less.
* 16 to 4096 pixels a side, at most 8 megapixels, and no wider or taller than 6 to 1.
* At most 100 animation frames.
* No script or markup (``<script``, ``<svg``, ``<iframe``, ``<html`` or ``javascript:``) in the text a picture carries.

A picture that fails is not used (the default is used instead, and no picture for the background), and a warning saying why is written to the log. Files are served with ``X-Content-Type-Options: nosniff``.

With ``option prefetch_resources '1'``, a picture given as an http(s) address is downloaded by the router into RAM and served from there, so its server does not need to be in the walled garden. With ``0`` (the default), the visitor's browser fetches it. See :doc:`config`.

The page templates are in /usr/lib/opennds/pages/templates. To use changed templates, copy the whole pages folder somewhere else, change your copy and set ``option pagesdir`` to it. An upgrade does not change your copy, so check it against the new templates after an upgrade.

What is logged
**************

Each Continue (mode 1) or login (mode 2) is written to the log file /[tmpfs_dir]/ndslog/ndslog.log, with the name and email address for mode 2, and whether it worked. For example::

    user-email-login, user=Ann Smith, email=ann@example.com, status=authenticated, mac=..., ip=..., client_type=cpd_can, ua=...

The login is also given to BinAuth as method ``ndsctl_auth``, as in v11, so a custom binauth script can still set limits or refuse the login. In mode 2 the custom value holds ``username=... emailaddress=...`` (base64 encoded, as before).

Custom pages
************

For pages of your own, you can still use:

* a theme folder of your own templates, strings and pictures (login_option_enabled 5, see :doc:`themes`), or
* a custom themespec script (login_option_enabled 3, see :doc:`themespec`), or
* a custom status page script (``option statuspath``, see :doc:`clientstatus`), or
* FAS (see :doc:`fas`).

Custom themespec and status page scripts are run by the legacy helper /usr/lib/opennds/libopennds.sh. They are supported in v12, but are deprecated. The v11 style sheet is kept as splash-v11.css for them.
