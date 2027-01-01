#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Render the admin pages with a demo state and screenshot them with headless Chrome.
set -eu
cd "$(dirname "$0")/.."
T=$(mktemp -d)
cp -r private "$T/private"
mkdir -p "$T/www/assets"
cp public/assets/* "$T/www/assets/"
cat > "$T/private/config.php" <<CFG
<?php return ['site_name' => 'Harbour Wi-Fi', 'data_dir' => '$T/private/data', 'key_dir' => '$T/private/keys',
	'mail_from' => 'fas@harbour-wifi.example', 'mail_transport' => 'file', 'storage' => 'files'];
CFG
php tests/screenshots.php "$T/www" "$T/private"
CHROME=${CHROME:-google-chrome}
shot() { # name width height
	$CHROME --headless=new --no-sandbox --disable-gpu --hide-scrollbars --force-device-scale-factor=${5:-1} \
		--window-size="$2,$3" --screenshot="screenshots/$1" "file://$T/www/$4" >/dev/null 2>&1
	echo "screenshots/$1"
}
mkdir -p screenshots
shot 01-login.png 1100 760 login.html
shot 02-sign-in-code.png 1100 820 otp.html
shot 03-requests.png 1280 2300 requests.html
shot 04-requests-phone.png 390 1500 requests.html 2
shot 05-routers.png 1280 2000 routers.html
shot 06-master-key.png 1280 1250 key.html
shot 07-audit-log.png 1280 1500 audit.html
shot 08-self-check.png 1280 1550 check.html
shot 09-setup.png 1100 1400 setup.html
shot 10-setup-warning.png 1100 1250 setup-warning.html
rm -rf "$T"
