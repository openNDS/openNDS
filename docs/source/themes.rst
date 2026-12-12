Themes (login option 5)
#######################

A theme is a folder of your own page templates, strings, terms of service and pictures. openNDS builds the pages from it with the same page engine as the built-in pages, so every built-in feature keeps working: the thirty languages and your own language files, the terms of service, the language picker, IPv6, the status page, BinAuth and the log.

Nothing in a theme is run. openNDS only reads its files. There is no shell script and no JavaScript is needed.

Turning it on
*************

.. code-block:: sh

   opennds theme_copy cafe
   uci set opennds.@opennds[0].login_option_enabled='5'
   uci set opennds.@opennds[0].theme_path='/etc/opennds/themes/cafe'
   uci commit opennds
   service opennds restart

``opennds theme_copy <name>`` makes a new theme in /etc/opennds/themes/<name>, with a copy of the built-in templates, a starter fields file, lang/en.txt and assets/theme.css. It never changes a folder that already exists. The name is lower case letters, digits, ``_`` and ``-``.

option theme_path is the theme folder. It must be an absolute path without ``.`` or ``..`` parts. It is only used with login_option_enabled 5. If it is not set or is not a folder, the built-in pages are used (the login page with ``list login_fields`` if that is set, otherwise the welcome page with its Accept button), and a warning is logged, so visitors can always log in.

A firmware upgrade keeps only the files OpenWrt is told to keep: add /etc/opennds/themes/ to /etc/sysupgrade.conf. A package upgrade does not touch the folder.

The theme folder
****************

::

   /etc/opennds/themes/<name>/
     templates/   before.html splash.html login.html terms.html wait.html welcome.html status.html error.html
     lang/        en.txt and other <code>.txt files: theme strings
     terms/       <code>.txt: the theme's own terms of service
     fields       settings and form fields
     assets/      pictures, theme.css and fonts

Every file is optional. For each page, the first of these that exists is used:

1. <theme_path>/templates/<page>.html
2. <pagesdir>/templates/<page>.html
3. /usr/lib/opennds/pages/templates/<page>.html

So a theme only needs the pages it changes. A template is read for each page, so an edited template shows at once, without a restart. A template larger than 64 KB, or a symbolic link that leads out of the theme folder, is not used, and a warning is logged.

The 511 page, the FAS enrolment page, the access denied page of login option 4 and the blocked device page (blacklisted.html) are always the built-in ones.

The fields file
***************

The fields file holds settings and the form fields. A line with ``=`` and no ``|`` is a setting; a line with ``|`` is a field. Lines starting with ``#`` are comments.

::

   login = form            # or: login = continue
   before_login = yes      # or: no (the default)

   # name | type | required | label | max length
   room  | text     | required | Room number  | 16
   email | email    | required | login.email  | 128
   news  | checkbox | optional | Send me news

* ``login = continue``: the first login page is splash.html, with the Accept Terms of Service button.
* ``login = form``: the first login page is login.html, with the fields and the required terms tick.
* Without a ``login`` line, the first login page is the form if there are fields, otherwise continue. A form with no fields has only the terms tick.
* ``before_login = yes``: the page before login (below).

The field lines are the same as ``list login_fields`` entries (see :ref:`set-login-fields`), with the same types (text, email, tel, number and checkbox), checks, labels, reserved names and limits (8 fields at most). The fields appear where login.html has ``{{v:theme_fields_html}}`` (``{{v:login_fields_html}}`` works too). A template may write its own ``<input name="room">`` instead.

The fields file is read again when it changes, so a change shows at the next page. If the new file has a line that is not good, the last good file is still used, and a warning is logged with the reason.

The page before login
*********************

With ``before_login = yes``, templates/before.html is shown first, once, to a visitor who is not logged in. It is the place for venue information or advertising: the captive portal browser of a phone is still open then, while it often closes as soon as the visitor is logged in.

Its ``{{v:before_continue_html}}`` is a Continue button that goes on to the first login page. The page is never taken from the pages folder: if the theme has no before.html, it is skipped and a warning is logged. ``opennds theme_copy`` puts a starting before.html in the theme, with its text in the theme string theme.before.lede.

Strings and terms
*****************

Theme strings are in <theme_path>/lang/<code>.txt, in the language file format (key=value). The files are read in this order, each on top of the ones before:

1. the shipped English, then your /etc/opennds/lang/en.txt, then the theme's lang/en.txt;
2. the shipped language, then your /etc/opennds/lang/<code>.txt, then the theme's lang/<code>.txt.

So a theme can change any built-in text for itself, and add its own keys such as ``theme.welcome``, used in a template as ``{{t:theme.welcome}}``. A key the theme has only in English is shown in English in every language.

Terms of service: <theme_path>/terms/<code>.txt is used first, then /etc/opennds/terms and the shipped terms. If those have only English, the theme's terms/en.txt is used instead of the shipped English.

The languages offered are still set by option language and list languages.

Pictures, style sheet and fonts
*******************************

Files in <theme_path>/assets/ are served at ``{{v:asset_prefix}}theme/<file>``, for example::

   <img src="{{v:asset_prefix}}theme/logo.png" alt="">

Only files directly in assets/, with a name of letters, digits, ``.``, ``_`` and ``-`` and one of the extensions png, jpg, jpeg, gif, webp, svg, ico, css and woff2. A file may be at most 512 KB, and the assets folder at most 2 MB in total. Anything else is not found (404). They are sent with ``X-Content-Type-Options: nosniff`` and a Content-Security-Policy that stops a picture running a script.

assets/theme.css is loaded after splash.css and the branding colours (``{{v:theme_css_html}}``, which every built-in template has), so a rule in it wins. The colours of splash.css are CSS variables, so a theme can change them in a few lines::

   :root {
     --sea: #0a6b4f;
     --accent: #b8432f;
   }

The branding options (brand_logo, brand_banner, brand_text, brand_link, brand_colour and the others) still apply in a theme template that keeps their placeholders.

Placeholders
************

A theme template uses the placeholders of the built-in templates (``{{t:key}}``, ``{{v:name}}``, see resources/pages in the source), plus:

* ``{{v:theme_fields_html}}``: the form fields of the fields file;
* ``{{v:theme_css_html}}``: the link to assets/theme.css (empty if there is none);
* ``{{v:field:<name>}}``: what the visitor typed in a field, to show it again after a refused login, and on the online (welcome.html) and status pages after login;
* ``{{v:before_continue_html}}``: the Continue button of the page before login.

Every value and string is HTML-escaped.

Forms in a theme template should keep the ``<!-- openNDS: ... -->`` comment of the built-in templates: openNDS puts the hidden fields there. If a form has none, the hidden fields are put straight after its ``<form ...>`` tag, and a warning is logged. If a theme's status page has no Log out form, the built-in one is added, and a warning is logged, so a visitor can always log out.

The log, BinAuth and status
***************************

Each login with the form is written to ndslog.log as, for example::

   theme-login, room=12, email=ann@example.com, news=yes, status=authenticated, mac=..., ip=..., client_type=..., ua=...

BinAuth gets the fields in the custom string, as name=value pairs separated by spaces, in the order of the fields file (``username=`` and ``emailaddress=`` for the fields called username and email; a space, ``=``, ``&`` or ``%`` in a value is written as ``%20``, ``%3D``, ``%26`` or ``%25``). The custom string is also in ``opennds clients`` (base64) and is kept with a saved session.

``opennds status`` shows ``Login option: 5`` and a ``Theme:`` line, for example ``/etc/opennds/themes/cafe (ok, login form, before_login yes)``, or why the built-in pages are used. The JSON status has ``theme`` and ``theme_status``.

A custom status page script (option statuspath) is not used with login option 5: the status page is the theme's, or the built-in one.

Moving from a v11 ThemeSpec
***************************

* HTML made by shell echo lines: write it in the templates.
* fas_custom_parameters_list: a theme string, or text in the template.
* fas_custom_variables_list: the fields file.
* fas_custom_images_list and fas_custom_files_list: files in assets/.
* binauth_custom: the custom string from the fields.
* Quotas, rates and session length set by the script: use the global options, BinAuth or FAS.
* A thank you page before login: the page before login.
* A voucher theme needs logic, so it stays a ThemeSpec (login option 3) or BinAuth.
