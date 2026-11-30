# v11 example ThemeSpec scripts

These four ThemeSpec scripts were installed with openNDS up to v11. In
v12 the click to continue page (login_option_enabled 1) and the name
and email login page (login_option_enabled 2) are built into openNDS
(see the "Built-in Portal Pages" chapter of the documentation), so the
scripts are no longer installed. They are kept here as examples for a
custom ThemeSpec (login_option_enabled 3).

- theme_click-to-continue-basic.sh: click to continue.
- theme_user-email-login-basic.sh: name and email login.
- theme_click-to-continue-custom-placeholders.sh and
  theme_user-email-login-custom-placeholders.sh: the same, with the
  custom parameters, variables, images and files shown in the default
  config file.

ThemeSpec scripts are run by the legacy helper libopennds.sh. They are
supported in v12, but are deprecated.

# Installation (OpenWrt)

Copy the script you want to the router, for example with scp:

    scp theme_click-to-continue-basic.sh root@192.168.1.1:/usr/lib/opennds/

Then, on the router:

    chmod 755 /usr/lib/opennds/theme_click-to-continue-basic.sh
    uci set opennds.@opennds[0].login_option_enabled='3'
    uci set opennds.@opennds[0].themespec_path='/usr/lib/opennds/theme_click-to-continue-basic.sh'
    uci commit opennds
    service opennds restart
