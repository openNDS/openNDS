#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runtime checks for login_option_enabled 2: Read Terms of Service keeps the
# typed name, email and terms tick, and does not log the client in.
# Usage: tests/test_login2_terms.sh [path-to-build-dir]
# Run inside the test network (unshare -rnm sh tests/net-setup.sh ...), with a
# config that has login_option_enabled '2' (see test_cli_status.sh for the
# build dir). Starts the daemon, makes one test client, and stops the daemon.

set -u

B=${1:-/tmp/nds-quick-mbedtls}
R="$B/run"
G=http://192.168.50.1:2050
MAC=02:00:00:00:00:20
fail=0

cd "$B" || exit 1
NDSCTL="$R ./ndsctl"
OPENNDS="$R ./opennds"
O=/tmp/opennds-login2-terms-out
rm -rf "$O"
mkdir -p "$O"

ok() {
	if [ "$1" = "$2" ]; then
		echo "ok   $3"
	else
		echo "FAIL $3 (got [$1], want [$2])"
		fail=1
	fi
}

has() {
	if grep -q -- "$2" "$1"; then
		echo "ok   $3"
	else
		echo "FAIL $3"
		fail=1
	fi
}

hasnt() {
	if grep -q -- "$2" "$1"; then
		echo "FAIL $3"
		fail=1
	else
		echo "ok   $3"
	fi
}

client_state() {
	$NDSCTL clients "$MAC" | sed -n 's/.*"state":"\([^"]*\)".*/\1/p'
}

# The first <form class="form"> on the page (not the language form)
main_form() {
	python3 - "$1" << 'PY'
import re, sys
html = open(sys.argv[1]).read()
m = re.search(r'<form class="form".*?</form>', html, re.S)
sys.stdout.write(m.group(0) if m else "")
PY
}

unshare -n sleep 300 &
clpid=$!
sleep 0.5
ip link add cl0 type veth peer name cl0p
ip link set cl0p master br-test
ip link set cl0p up
ip link set cl0 netns $clpid
nsenter -t $clpid -n ip link set lo up
nsenter -t $clpid -n ip link set cl0 address $MAC
nsenter -t $clpid -n ip link set cl0 up
nsenter -t $clpid -n ip addr add 192.168.50.20/24 dev cl0
C="nsenter -t $clpid -n curl -s -A TestAgent/1.0 --resolve status.client:2050:192.168.50.1 --resolve status.client:80:192.168.50.1"

$OPENNDS -f > /dev/null 2>&1 &
pid=$!
i=0
while [ "$i" -lt 30 ]; do
	if $NDSCTL status > /dev/null 2>&1; then
		break
	fi
	i=$((i + 1))
	sleep 1
done
sleep 3

stop() {
	$NDSCTL stop > /dev/null 2>&1 || true
	wait "$pid" 2>/dev/null || true
	kill "$clpid" 2>/dev/null || true
}

echo "=== CPD still redirects an untrusted client"
url=$($C -o /dev/null -w '%{redirect_url}' -H "Host: example.com" "$G/some/page")
case "$url" in
	*opennds_preauth*fas=*)
		echo "ok   a request for another host is redirected to the portal"
		;;
	*)
		echo "FAIL a request for another host is redirected to the portal (got [$url])"
		fail=1
		;;
esac
fas=$(echo "$url" | sed -n 's/.*[?&]fas=\([^&]*\).*/\1/p' | sed 's/%3[dD]/=/g')

echo "=== the login page uses a show_terms submit button"
$C -o $O/login.html "$url"
has $O/login.html "name=\"username\"" "login page has the name field"
has $O/login.html "name=\"email\"" "login page has the email field"
has $O/login.html "name=\"show_terms\" value=\"yes\" formnovalidate" "Read Terms is a show_terms submit button"
hasnt $O/login.html "<a class=\"btn\" href=" "Read Terms is not a plain link"
ok "$(client_state)" "Preauthenticated" "opening the login page does not log in"

echo "=== show_terms=yes shows the terms and does not log in"
$C -o $O/terms.html "$G/opennds_preauth/?fas=$fas&continue=clicked&username=Ann%20Smith&email=ann%40example.com&terms=yes&show_terms=yes"
has $O/terms.html "<h1 class=\"title\">Terms of service</h1>" "terms page title"
has $O/terms.html "<button class=\"btn\" type=\"submit\">Back</button>" "terms page has a Back button"
hasnt $O/terms.html "name=\"show_terms\"" "terms Back is not show_terms"
hasnt $O/terms.html "meter--wait" "not the wait page"
hasnt $O/terms.html "id=\"username\"" "the terms page has no visible name field"
main_form $O/terms.html > $O/terms-back.html
has $O/terms-back.html "name=\"username\" value=\"Ann Smith\"" "Back form carries the name"
has $O/terms-back.html "name=\"email\" value=\"ann@example.com\"" "Back form carries the email"
has $O/terms-back.html "name=\"agreed\" value=\"yes\"" "Back form carries the terms tick"
hasnt $O/terms-back.html "name=\"terms\"" "Back form does not send terms=yes"
hasnt $O/terms-back.html "name=\"continue\"" "Back form does not send continue=clicked"
hasnt $O/terms-back.html "name=\"show_terms\"" "Back form does not send show_terms"
has $O/terms.html "name=\"terms\" value=\"yes\"" "language form stays on the terms page"
has $O/terms.html "name=\"username\" value=\"Ann Smith\"" "language form carries the name"
has $O/terms.html "name=\"agreed\" value=\"yes\"" "language form carries the terms tick"
ok "$(client_state)" "Preauthenticated" "show_terms=yes did not log in"

echo "=== Back returns the login page with the fields filled in"
$C -o $O/back.html "$G/opennds_preauth/?fas=$fas&username=Ann%20Smith&email=ann%40example.com&agreed=yes"
has $O/back.html "name=\"username\"" "Back shows the login page"
has $O/back.html "value=\"Ann Smith\"" "the name is filled in"
has $O/back.html "value=\"ann@example.com\"" "the email is filled in"
has $O/back.html "name=\"terms\" value=\"yes\" required checked>" "the terms box is still ticked"
has $O/back.html "name=\"show_terms\" value=\"yes\" formnovalidate" "Read Terms is still a submit button"
ok "$(client_state)" "Preauthenticated" "Back did not log in"

echo "=== a language change on the terms page keeps the values"
$C -o $O/terms-de.html "$G/opennds_preauth/?fas=$fas&terms=yes&lang=de&username=Ann%20Smith&email=ann%40example.com&agreed=yes"
has $O/terms-de.html "<html lang=\"de\"" "terms page in German"
main_form $O/terms-de.html > $O/terms-de-back.html
has $O/terms-de-back.html "name=\"username\" value=\"Ann Smith\"" "German terms Back form keeps the name"
has $O/terms-de-back.html "name=\"email\" value=\"ann@example.com\"" "German terms Back form keeps the email"
has $O/terms-de-back.html "name=\"agreed\" value=\"yes\"" "German terms Back form keeps the tick"
ok "$(client_state)" "Preauthenticated" "a language change on the terms page did not log in"

echo "=== a language change on the login page keeps values already in the query"
$C -o $O/login-de.html "$G/opennds_preauth/?fas=$fas&lang=de&username=Ann%20Smith&email=ann%40example.com&agreed=yes"
has $O/login-de.html "<html lang=\"de\"" "login page in German"
has $O/login-de.html "value=\"Ann Smith\"" "language change keeps the name"
has $O/login-de.html "value=\"ann@example.com\"" "language change keeps the email"
has $O/login-de.html "name=\"terms\" value=\"yes\" required checked>" "language change keeps the tick"
ok "$(client_state)" "Preauthenticated" "a language change on the login page did not log in"

echo "=== a crafted name is escaped and does not inject markup"
$C -o $O/xss-terms.html "$G/opennds_preauth/?fas=$fas&continue=clicked&username=Ann%20%3Cb%3E%26%22%27&email=ann%40example.com&show_terms=yes"
main_form $O/xss-terms.html > $O/xss-back.html
has $O/xss-back.html "name=\"username\" value=\"Ann &lt;b&gt;&amp;&quot;&#x27;\"" "crafted name is HTML-escaped on the terms page"
hasnt $O/xss-back.html "<b>" "no raw markup in the Back form"
$C -o $O/xss-login.html "$G/opennds_preauth/?fas=$fas&username=Ann%20%3Cb%3E%26%22%27&email=ann%40example.com"
has $O/xss-login.html "value=\"Ann &lt;b&gt;&amp;&quot;&#x27;\" required" "crafted name is HTML-escaped on the login page"
hasnt $O/xss-login.html "<b>" "no raw markup on the login page"

echo "=== the old terms=yes link still shows the terms and does not log in"
$C -o $O/old-terms.html "$G/opennds_preauth/?fas=$fas&terms=yes"
has $O/old-terms.html "type=\"submit\"" "terms=yes still shows the terms page"
hasnt $O/old-terms.html "name=\"username\"" "a bare terms=yes link has no name field"
ok "$(client_state)" "Preauthenticated" "terms=yes did not log in"

stop

if [ "$fail" -ne 0 ]; then
	echo "test_login2_terms: FAILED"
	exit 1
fi

echo "test_login2_terms: all checks passed"
