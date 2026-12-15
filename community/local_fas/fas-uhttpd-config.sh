#!/bin/sh
# Copyright (C) The openNDS Contributors 2004-2022
# Copyright (C) BlueWave Projects and Services 2015-2024
# SPDX-License-Identifier: GPL-2.0-or-later

###############################################################
# This script configures and installs a working local fas-aes,
# using the OpenWrt default uhttpd web server
#
# Community legacy helper. Run it on the router.
#
# From openNDS v12 the package no longer installs fas-aes.php.
# Copy community/legacy/fas/fas-aes.php from the openNDS source
# to the router, next to this script, before running it, eg:
#   scp community/local_fas/fas-uhttpd-config.sh #       community/legacy/fas/fas-aes.php root@192.168.1.1:/tmp/
#   ssh root@192.168.1.1 sh /tmp/fas-uhttpd-config.sh
###############################################################

here=$(cd "$(dirname "$0")" && pwd)
fas_script=""

# Next to this script, in the legacy folder of a source tree, or installed by an older openNDS
for candidate in "$here/fas-aes.php" "$here/../legacy/fas/fas-aes.php" /etc/opennds/fas-aes.php; do
	if [ -f "$candidate" ]; then
		fas_script="$candidate"
		break
	fi
done

if [ -z "$fas_script" ]; then
	echo "fas-aes.php not found. Copy community/legacy/fas/fas-aes.php next to this script." >&2
	exit 1
fi

###############################################################
# uhttpd config:
###############################################################

# Disable uhttpd from listening on port 80 (both ipv4 and ipv6)
uci del_list uhttpd.main.listen_http='0.0.0.0:80'
uci del_list uhttpd.main.listen_http='[::]:80'

# Enable uhttpd listening on port 2080
uci add_list uhttpd.main.listen_http='0.0.0.0:2080'

# Add support for php-cgi
uci add_list uhttpd.main.interpreter='.php=/usr/bin/php-cgi'

# Commit the changes
uci commit uhttpd

###############################################################
# opennds config:
###############################################################

# Disable themespec
uci set opennds.@opennds[0].login_option_enabled='0'

# Enable FAS level
uci set opennds.@opennds[0].fas_secure_enabled='2'

# Enable fas on port 2080
uci set opennds.@opennds[0].fasport='2080'

# Path to the fas script
uci set opennds.@opennds[0].faspath='/fas/fas-aes.php'

# Commit the changes
uci commit opennds

# Copy the fas script to the uhttpd webroot
# In this example we are using the legacy fas-aes.php script.
# If you have a custom script file, copy that instead of fas-aes.php
mkdir -p /www/fas
cp "$fas_script" /www/fas/fas-aes.php

# Install dependencies
apk update
apk add php8-cgi php8-mod-openssl


# Restart uhttpd
service uhttpd restart

# Restart openNDS
service opennds restart



