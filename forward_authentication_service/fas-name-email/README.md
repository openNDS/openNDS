# openNDS v12 remote name/email FAS

A Forward Authentication Service (FAS) for a remote HTTPS web server. It
asks the visitor for a name and an email address and asks them to accept
the terms of service. The pages, languages and terms are the same as the
openNDS built-in login (login_option_enabled 2).

It uses fas_secure_enabled 3:

- the router redirects the visitor to this FAS with the client details
  encrypted (AES-256-CBC with the FAS key),
- the visitor signs in here,
- the router polls this FAS with signed HTTP POST requests and lets the
  client in.

The router needs no access to the FAS beyond those polls, so the FAS can be
on any HTTPS host, including shared hosting with PHP and its openssl module.
Nothing else is needed: no database and no extra PHP modules.

## What goes back to openNDS

When the visitor signs in, the FAS puts the client in its auth list with
this custom string, which BinAuth receives (base64 encoded) as with the
built-in login:

    username=<name> emailaddress=<email> lang=<language code>

The field names are those of the built-in login. In a value, a space, =, &
and % are written as %20, %3D, %26 and %25. lang is the language the
visitor saw the pages in.

## Languages

The language is chosen as the built-in pages choose it:

1. the language the visitor picked in the language list,
2. otherwise the browser's Accept-Language,
3. otherwise $language in config.php (as the openNDS option language),
4. otherwise English.

$languages in config.php limits the languages offered, as the openNDS
option languages does.

## Files

    fas-name-email.php   the FAS page (faspath points to it)
    config.php           settings: the key or enrolment, languages, terms, limits
    lib/pages.php        builds the pages as openNDS does (src/lib/pages.c)
    lib/fas.php          the FAS protocol: decryption, auth list, polls
    make-bundle.sh       makes the folder to copy to the FAS server

The templates, language files, terms, splash.css and images are not kept
twice in the source. make-bundle.sh copies them from resources/ in the
openNDS source:

    forward_authentication_service/fas-name-email/make-bundle.sh /tmp/fas

then copy /tmp/fas to the web server, eg as https://fas.example.com/fas/.
Run it again after an openNDS update to get new or changed translations;
an existing config.php in the output folder is kept.

## Setting up

On the FAS server, edit config.php:

- $key: the faskey of the router (see faskey in /etc/config/opennds), or
  leave it empty and set $enrol_private to use enrolment (below).
- $fasremotefqdn: the FAS server name, so plain HTTP requests are sent to
  HTTPS.
- $data_dir: a folder the web server can write to, outside the web root.
  The auth list and the logs are kept there. The default is a folder in
  the system temporary folder.

On the router:

    uci set opennds.@opennds[0].login_option_enabled='0'
    uci set opennds.@opennds[0].fas_secure_enabled='3'
    uci set opennds.@opennds[0].fasport='443'
    uci set opennds.@opennds[0].fasremotefqdn='fas.example.com'
    uci set opennds.@opennds[0].fasremoteip='<address of fas.example.com>'
    uci set opennds.@opennds[0].faspath='/fas/fas-name-email.php'
    uci commit opennds
    service opennds restart

## Enrolment

With fas_enrol 1 on the routers, each router has its own key. Install the
FAS admin pages (fas/admin in the openNDS source) on the same server, and
set $enrol_private in config.php to their private folder. This FAS then
uses fas/admin/private/lib/fas_bridge.php to find each router's key, and
answers enrolment requests sent to the FAS url. $key is not used.

## Not done yet

- openNDS does not yet run its email checks (block list, blacklist,
  welcome email) for a login from a remote FAS, and does not yet read
  lang from the custom string.
- A login refused by openNDS (eg by BinAuth) is not reported to the FAS:
  the wait page shows the error page when it times out ($wait_seconds).
- The login fields are the standard name and email; the openNDS option
  login_fields is not used.
- The branding options of the router (logo, colours, text) are not
  available to a remote FAS. Edit splash.css and the images in the bundle
  instead.
