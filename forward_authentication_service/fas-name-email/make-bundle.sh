#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# openNDS v12 remote name/email FAS: make the folder to copy to the FAS server.
#
# Usage: make-bundle.sh <output-folder>
#
# Copies this FAS and the openNDS page files it uses (templates, language
# files, terms of service, splash.css and images) from the openNDS source
# into <output-folder>. An existing config.php there is kept.
#
# Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

set -e

if [ -z "$1" ]; then
	echo "Usage: $0 <output-folder>" >&2
	exit 1
fi

here=$(cd "$(dirname "$0")" && pwd)
top="$here/../.."
pages="$top/resources/pages"
htdocs="$top/resources/htdocs"
out="$1"

if [ ! -d "$pages/lang" ] || [ ! -f "$htdocs/splash.css" ]; then
	echo "$0: the openNDS page files are not at $top/resources" >&2
	exit 1
fi

mkdir -p "$out/lib" "$out/pages/templates" "$out/pages/lang" "$out/pages/terms" "$out/images"

cp "$here/fas-name-email.php" "$out/"
cp "$here/lib/pages.php" "$here/lib/fas.php" "$out/lib/"

if [ ! -e "$out/config.php" ]; then
	cp "$here/config.php" "$out/"
	chmod 600 "$out/config.php"
else
	echo "Kept the existing $out/config.php"
fi

for page in login terms wait welcome error blacklisted; do
	cp "$pages/templates/$page.html" "$out/pages/templates/"
done

cp "$pages"/lang/*.txt "$out/pages/lang/"
cp "$pages"/terms/*.txt "$out/pages/terms/"
cp "$htdocs/splash.css" "$out/"
cp "$htdocs/images/logo.png" "$htdocs/images/favicon.png" "$htdocs/images/splash.jpg" "$out/images/"

echo "The name/email FAS is in $out"
