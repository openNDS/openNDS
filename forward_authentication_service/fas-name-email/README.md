# openNDS v12 remote name/email FAS

A Forward Authentication Service (FAS) for a remote HTTPS web server. It
asks the visitor for a name and an email address and asks them to accept
the terms of service. The pages, languages and terms are the same as the
openNDS built-in login (login_option_enabled 2).

It uses fas_secure_enabled 3, the one level for a remote FAS from openNDS v12
(a remote FAS set to another level is run at level 3):

- the router redirects the visitor to this FAS with the client details
  encrypted (AES-256-CBC with the FAS key),
- the visitor signs in here,
- the router polls this FAS with signed HTTP POST requests and lets the
  client in.

The router needs no access to the FAS beyond those polls, so the FAS can be
on any HTTPS host, including shared hosting with PHP and its openssl module.
Nothing else is needed: no database and no extra PHP modules.

## What goes back to openNDS

When the visitor signs in, the FAS puts the client in its auth list.
The details are the custom field of that auth list entry, base64 encoded.
openNDS reads the entry when it polls, and BinAuth receives that field.
The field names are those of the built-in login:

    username=<name> emailaddress=<email> lang=<language code>

In a value, a space, =, & and % are written as %20, %3D, %26 and %25.
lang is the language the visitor saw the pages in.

## Email checks on the router

openNDS reads the email address from that custom field and checks it as it
checks an address typed on its own login page: its form and the email block
lists always, and with email_enable 1 also known bounces and the blacklist
of devices with too many blocked attempts. With email_enable 1 it also sends
the welcome email, in the lang language if the router offers it. See the
Email page of the openNDS documentation.

When openNDS refuses a login, it tells this FAS why with a custom notice

    refused rhid=<rhid> reason=<invalid|email_blocked|blacklisted|binauth> attempts_left=<n>

and then removes the entry from the auth list. The wait page shows the login
page again with the reason (and the attempts left, as the built-in login
does), or for a blacklisted device the blocked page. A refused entry is not
offered again, so one sign-in counts as one blocked attempt.

reason=binauth means the address passed the email checks but BinAuth (a
custom BinAuth script on the router) refused the login. The wait page then
shows the error page at once ("could not authorise this device", with Try
again), as the built-in login does, instead of waiting for $wait_seconds.

## Languages

The language is chosen as the built-in pages choose it:

1. the language the visitor picked in the language list,
2. otherwise the browser's Accept-Language,
3. otherwise $language in config.php (as the openNDS option language),
4. otherwise English.

$languages in config.php limits the languages offered, as the openNDS
option languages does.

## Installing on the FAS server

The FAS needs a web server with PHP 7.0 or newer and the PHP openssl and
zlib modules, over HTTPS. Shared hosting with a file manager is enough: no
shell, database or extra PHP modules are needed.

The FAS is installed with one file, opennds-fas-install.php. It holds the
FAS and every file it uses (the page templates, all the language files, all
the terms of service files, splash.css and the images), compressed inside
it.

The pre-made installer is in the openNDS source, at
forward_authentication_service/fas-name-email/opennds-fas-install.php, and
is added to the GitHub release assets. An operator who uses the default FAS
does not need to generate it, and does not need PHP on a command line.

1. Upload opennds-fas-install.php, with the file manager of your hosting
   (or FTP in binary mode), to the folder for the FAS, eg public_html/fas/.
2. Open it in a browser straight away, eg
   https://fas.example.com/fas/opennds-fas-install.php
3. Fill in the form:
   - FAS key: faskey of the routers (see faskey in /etc/config/opennds).
     Not used with enrolment (see Enrolment below).
   - FAS server name: as fasremotefqdn on the routers. Plain HTTP
     requests are sent to HTTPS at this name.
   - Data folder: where the FAS keeps the logins waiting for the routers
     and its logs. It must be writable by the web server and should be
     outside the web root. The installer suggests a folder next to the
     outermost web root it finds. This is the document root of this
     site, or a folder above it with a usual web root name
     (public_html, www, wwwroot, htdocs, httpdocs, httpsdocs, html,
     public or web), so that an addon domain whose folder is inside the
     main site's public_html does not get a suggestion inside
     public_html. Below that it suggests a folder named after this
     site's domain, with dashes instead of dots, eg
     /home/you/onboard-wifi-net/opennds-fas-data for onboard-wifi.net.
     The folder is per domain, so that two FASes for different domains
     on one hosting account do not share their logins and logs. It
     makes the folder, and any missing folders above it.
   - Enable Enrolment: a checkbox, not ticked at first. Enrolment is
     used only when it is ticked; otherwise the enrolment private
     folder is ignored and the FAS key is used.
   - Enrolment private folder: left empty at first. The suggested path,
     opennds-fas-private in that folder for this domain, next to the
     outermost web root, is shown under the field. This folder is also
     per domain, so that two FASes for different domains on one
     hosting account do not share their enrolled routers and admins.
     When Enable Enrolment is ticked, the field is
     filled with that path if it is empty: by the page when the box is
     ticked, or by the installer when the form is sent, so it also
     works without JavaScript. This is the private folder of the FAS
     admin pages (fas/admin), where routers are approved. If they are
     not there yet (no lib/fas_bridge.php), the installer installs them;
     if they are, an admin must log in first (see Enrolment below). The
     installer makes the folder if needed and checks that the web
     server can write to it.
   - FAS admin pages (only with Enable Enrolment, and only used when
     the installer installs them): the first admin's user name (2 to 32
     characters: a-z, 0-9, dot, dash and underscore), email address
     (every admin login needs a code emailed to it), password (at least
     12 characters, typed twice) and the sender address of the sign-in
     code emails.
   - Default language and languages offered (as the openNDS options
     language and languages).
   - Terms of service: operator name, contact email and data retention
     (as the openNDS options terms_operator, terms_email and
     terms_retention).
4. Press Install. The installer writes the files and config.php, then
   deletes itself and shows the settings for the routers.

The installer writes only the files packed in it, or made from the form.
It writes inside its own folder and the data folder and, with Enable
Enrolment, the enrolment private folder and an admin folder inside its own
folder. It does not show, store or log the key anywhere but config.php
(mode 600), and keeps the admin password only as its hash in
credentials.php (mode 600). If it cannot delete itself it writes opennds-fas-install.lock
and will not run while that file is there; delete the installer with the
file manager.

To update, eg for new or changed translations after an openNDS update,
upload the new opennds-fas-install.php to the same folder and open it.
It replaces the FAS, page and language files and keeps config.php as it
is. Changes made to splash.css or the images are replaced too, so keep a
copy of them. If an older install left opennds-fas-install.lock, delete it
first.

Settings can be changed later by editing config.php on the server.

### Making the installer

The pre-made opennds-fas-install.php is kept in this folder. Generate it
again only if the default FAS has been customised, or when anything packed
into it changes (the FAS, the page templates, the language files, the terms
files, splash.css, the images or the FAS admin pages in fas/admin). See notes/release_todos.

From the openNDS source, with PHP and its zlib module:

    php forward_authentication_service/fas-name-email/make-installer.php forward_authentication_service/fas-name-email/opennds-fas-install.php

For a server with a shell, make-bundle.sh copies the same files into a
folder instead (an existing config.php there is kept):

    forward_authentication_service/fas-name-email/make-bundle.sh /tmp/fas

## Files

    fas-name-email.php   the FAS page (faspath points to it)
    config.php           settings: the key or enrolment, languages, terms, limits
    lib/pages.php        builds the pages as openNDS does (src/lib/pages.c)
    lib/fas.php          the FAS protocol: decryption, auth list, polls
    installer.php.in     the installer, without its packed files
    make-installer.php   makes opennds-fas-install.php, with the FAS admin
                         pages from fas/admin packed in it (for developers)
    make-bundle.sh       copies the FAS into a folder (for developers)

The templates, language files, terms, splash.css and images are not kept
twice in the source. make-installer.php and make-bundle.sh take them from
resources/ in the openNDS source.

## Setting up the routers

The installer shows these settings with the right faspath:

    uci set opennds.@opennds[0].login_option_enabled='0'
    uci set opennds.@opennds[0].fas_secure_enabled='3'
    uci set opennds.@opennds[0].fasport='443'
    uci set opennds.@opennds[0].fasremotefqdn='fas.example.com'
    uci -q delete opennds.@opennds[0].fasremoteip
    uci set opennds.@opennds[0].faspath='/fas/fas-name-email.php'
    uci set opennds.@opennds[0].faskey='<the FAS key>'
    uci commit opennds
    service opennds restart

With enrolment, the installer shows fas_enrol='1' instead of faskey.

A remote FAS with a domain name is set with fasremotefqdn only.
fasremoteip is not set (uci -q delete removes an old setting, and does
nothing if there is none). Set fasremoteip only for a FAS reached by its
address, with no domain name. Do not set both.

## Enrolment

With fas_enrol 1 on the routers, each router has its own key, which an
admin approves on the FAS admin pages (fas/admin in the openNDS source).
Tick Enable Enrolment in the installer and give it the private folder of
the admin pages (or set $enrol_private in config.php). This FAS then uses
lib/fas_bridge.php in that folder to find each router's key, and answers
enrolment requests sent to the FAS url. $key is not used.

The installer also takes care of the admin pages:

- If the private folder has no lib/fas_bridge.php, it installs the admin
  pages. The private files go in the private folder, with config.php
  (from config.sample.php, with the sender address for the sign-in codes)
  and credentials.php for the first admin, with the password already
  hashed. The public files (admin.php, enrol.php, assets and a
  config.php that names the private folder) go in admin/ in the FAS
  folder, eg https://fas.example.com/fas/admin/admin.php. They are in
  their own folder because the FAS has its own config.php. The master
  key is made at the first admin login, as usual. An existing file is
  never replaced, and a private folder that has credentials.php or
  config.php but no lib/fas_bridge.php (an unfinished install) is
  refused.
- If the admin pages are already there, it changes none of their files.
  Before this FAS may use them, an admin logs in from the installer, as
  on the admin page: user name and password, then the 8-digit code
  emailed to that admin, with the same throttling. This works only over
  HTTPS (or with dev_allow_http in their config.php, for development).
  If they have no admin who can log in yet (eg no credentials.php), the
  installer says that setup is incomplete and stops; it does not make
  admins for admin pages that are already installed.

## Not done yet

- The login fields are the standard name and email; the openNDS option
  login_fields is not used.
- The branding options of the router (logo, colours, text) are not
  available to a remote FAS. Edit splash.css and the images in the bundle
  instead.
