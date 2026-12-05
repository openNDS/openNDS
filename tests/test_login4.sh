#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runtime checks for login_option_enabled 4 (trusted only): the portal shows an
# access denied page and never authenticates a client from the portal or from a
# saved session. trustedmac and a UCI preemptivemac that is active on the
# gateway interface are honoured. ndsctl auth of a listed client works; an
# unknown MAC is not added unless it is a UCI preemptivemac and is active.
# Usage: tests/test_login4.sh [path-to-build-dir]
# Run inside the test network (unshare -rnm sh tests/net-setup.sh ...), with a
# config that has login_option_enabled '4' and allow_preemptive_authentication '1'
# (see test_cli_status.sh for the build dir). Starts the daemon, makes one test
# client, checks each way a client could be logged in, and stops the daemon.

set -u

B=${1:-/tmp/nds-quick-mbedtls}
R="$B/run"
G=http://192.168.50.1:2050
MAC=02:00:00:00:00:20
fail=0

cd "$B" || exit 1
NDSCTL="$R ./ndsctl"
OPENNDS="$R ./opennds"
O=/tmp/opennds-login4-out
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

# One test client in its own network namespace, on the gateway bridge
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

echo "=== the access denied page"
$C -D $O/h1 -o $O/denied.html "$url"
has $O/h1 "200 OK" "denied page is 200"
has $O/denied.html "<h1 class=\"title\">Access Denied</h1>" "title Access Denied"
has $O/denied.html "You are not authorised to access the Internet on this network" "body text"
has $O/denied.html "<html lang=\"en\" dir=\"ltr\">" "English by default"
hasnt $O/denied.html "class=\"langform" "no language picker"
hasnt $O/denied.html "name=\"lang\"" "no language field"
has $O/denied.html "Wi-Fi access provided by" "English footer"
hasnt $O/denied.html "continue" "no continue field"
hasnt $O/denied.html "clicked" "no clicked value"
hasnt $O/denied.html "class=\"btn\"" "no button"
hasnt $O/denied.html "name=\"username\"" "no sign in fields"
hasnt $O/denied.html "{{" "no placeholders left"
ok "$(client_state)" "Preauthenticated" "the client is not logged in by the page"

echo "=== a crafted lang= query still shows the English denied page and does not log in"
$C -o $O/de.html "$G/opennds_preauth/?fas=$fas&lang=de"
has $O/de.html "<html lang=\"en\" dir=\"ltr\">" "a lang= query is still English (lang=en dir=ltr)"
has $O/de.html "Access Denied" "the English title"
has $O/de.html "You are not authorised to access the Internet on this network" "the English body"
has $O/de.html "Wi-Fi access provided by" "the English footer"
hasnt $O/de.html "class=\"langform" "still no language picker"
ok "$(client_state)" "Preauthenticated" "a lang= query did not log in"

echo "=== crafted requests do not log in"
$C -o $O/c1.html "$G/opennds_preauth/?fas=$fas&continue=clicked"
has $O/c1.html "Access Denied" "continue=clicked gives the denied page"
ok "$(client_state)" "Preauthenticated" "continue=clicked did not log in"

$C -o $O/c2.html "$G/opennds_preauth/?fas=$fas&continue=clicked&username=a&email=a@example.com&terms=yes"
has $O/c2.html "Access Denied" "a login form post gives the denied page"
ok "$(client_state)" "Preauthenticated" "a form post did not log in"

$C -o $O/c2b.html "$G/opennds_preauth/?fas=$fas&continue=clicked&username=a&email=a@example.com&terms=yes&show_terms=yes"
has $O/c2b.html "Access Denied" "show_terms=yes gives the denied page"
ok "$(client_state)" "Preauthenticated" "show_terms=yes did not log in"

$C -o $O/c3.html "$G/opennds_preauth/?continue=clicked"
has $O/c3.html "Access Denied" "no fas value gives the denied page"

token=$($NDSCTL clients "$MAC" | sed -n 's/.*"token":"\([^"]*\)".*/\1/p')
$C -D $O/h4 -o $O/c4.html "$G/opennds_auth/?tok=$token&redir=http://example.com/"
has $O/c4.html "Access Denied" "a valid token on the auth directory gives the denied page"
ok "$(client_state)" "Preauthenticated" "the token did not log in"

$C -D $O/h5 -o $O/c5.html "$G/"
has $O/h5 "511" "the gateway address gives 511"
has $O/c5.html "Access Denied" "the 511 page is the denied page"
hasnt $O/c5.html "class=\"btn\"" "the 511 page has no button"

echo "=== the attempts are logged"
# The log is in the tmpfs mountpoint: /tmp, /run or /var, whichever the daemon chose
log=$(find /run /tmp /var -name ndslog.log 2>/dev/null | head -n 1)
if [ -n "$log" ] && grep -q "trusted-only, status=denied, mac=$MAC, ip=192.168.50.20, client_type=" "$log"; then
	echo "ok   the denied attempt is in ndslog with mac, ip and client_type"
else
	echo "FAIL the denied attempt is in ndslog"
	fail=1
fi

echo "=== status"
$NDSCTL status > $O/status.json
python3 - "$O/status.json" << 'PY'
import json, sys
g = json.load(open(sys.argv[1]))["gateway"]
bad = []
if g.get("login_option") != "4":
    bad.append("login_option is not 4")
if g.get("portal_type") != "local":
    bad.append("portal_type is not local")
if g.get("fas") != "Disabled":
    bad.append("fas is not Disabled")
print("ok   status shows login_option 4, portal_type local and fas Disabled" if not bad else "FAIL " + ", ".join(bad))
sys.exit(1 if bad else 0)
PY
if [ $? -ne 0 ]; then
	fail=1
fi

echo "=== ndsctl auth of an unknown MAC stays blocked"
$NDSCTL auth 02:00:00:00:00:99 > $O/pre.txt 2>&1
ok "$($NDSCTL clients 02:00:00:00:00:99 | tr -d ' \n')" "{}" "an unknown MAC is not added and authenticated"

echo "=== ndsctl auth still works for a client on the list"
$NDSCTL auth "$MAC" > /dev/null 2>&1
sleep 2
ok "$(client_state)" "Authenticated" "ndsctl auth authenticates the client"
$C -o $O/status.html "$G/opennds_preauth/?fas=$fas&lang=en"
hasnt $O/status.html "Access Denied" "an authenticated client is not shown the denied page"
has $O/status.html "You are online" "an authenticated client gets the status page"
$NDSCTL deauth "$MAC" > /dev/null 2>&1

echo "=== UCI preemptivemac: inactive, IPv4-active and IPv6-active"
CFG=/etc/config/opennds
PM_V4=02:00:00:00:00:21
PM_V6=02:00:00:00:00:23
PM_OFF=02:00:00:00:00:24
PM_SAVED=02:00:00:00:00:22
if [ -f "$CFG" ]; then
	cat >> "$CFG" << 'UCI'
	list preemptivemac 'mac=02:00:00:00:00:21;sessiontimeout=30;uploadrate=100;downloadrate=200;uploadquota=1000;downloadquota=2000'
	list preemptivemac 'mac=02:00:00:00:00:23;sessiontimeout=15;uploadrate=50;downloadrate=80;uploadquota=500;downloadquota=800'
	list preemptivemac 'mac=02:00:00:00:00:24;sessiontimeout=10;uploadrate=10;downloadrate=10;uploadquota=10;downloadquota=10'
UCI
	# IPv4 neighbour on the gateway interface (no DHCP lease)
	ip neigh replace 192.168.50.21 lladdr $PM_V4 dev br-test nud permanent
	# IPv6 only: no IPv4 neighbour, so the lookup uses the global IPv6 entry
	ip -6 neigh replace 2001:db8:50::23 lladdr $PM_V6 dev br-test nud reachable
	# PM_OFF is in the list but has no neighbour entry
	# Wait for the watchdog (default checkinterval is 15 seconds)
	i=0
	while [ "$i" -lt 40 ]; do
		if $NDSCTL clients "$PM_V4" 2>/dev/null | grep -q '"state":"Authenticated"'; then
			break
		fi
		i=$((i + 1))
		sleep 1
	done
	ok "$( $NDSCTL clients "$PM_OFF" | tr -d ' \n')" "{}" "a UCI preemptivemac with no neighbour is not authenticated"
	ok "$( $NDSCTL clients "$PM_V4" | sed -n 's/.*"state":"\([^"]*\)".*/\1/p')" "Authenticated" "an IPv4-active UCI preemptivemac is authenticated"
	$NDSCTL clients "$PM_V4" > $O/pm4.json
	has $O/pm4.json '"upload_rate_limit_threshold":"100"' "IPv4 preemptivemac upload rate 100"
	has $O/pm4.json '"download_rate_limit_threshold":"200"' "IPv4 preemptivemac download rate 200"
	has $O/pm4.json '"upload_quota":"1000"' "IPv4 preemptivemac upload quota 1000"
	has $O/pm4.json '"download_quota":"2000"' "IPv4 preemptivemac download quota 2000"
	ok "$( $NDSCTL clients "$PM_V6" | sed -n 's/.*"state":"\([^"]*\)".*/\1/p')" "Authenticated" "an IPv6-active UCI preemptivemac is authenticated"
	$NDSCTL clients "$PM_V6" > $O/pm6.json
	has $O/pm6.json '"upload_rate_limit_threshold":"50"' "IPv6 preemptivemac upload rate 50"
	has $O/pm6.json '"download_rate_limit_threshold":"80"' "IPv6 preemptivemac download rate 80"
	log=$(find /run /tmp /var -name ndslog.log 2>/dev/null | head -n 1)
	if [ -n "$log" ] && grep -q "mac=$PM_V4, ip=192.168.50.21, client_type=preemptive" "$log"; then
		echo "ok   the IPv4 preemptive auth is in ndslog"
	else
		echo "FAIL the IPv4 preemptive auth is in ndslog"
		fail=1
	fi
else
	echo "FAIL /etc/config/opennds is not available, so the UCI preemptivemac checks were not run"
	fail=1
fi

echo "=== a saved session is still ignored in mode 4"
# The client is active, so other modes would restore it (and would retry
# each checkinterval if it were not). Mode 4 must not restore it at all.
ip neigh replace 192.168.50.22 lladdr $PM_SAVED dev br-test nud permanent
log=$(find /run /tmp /var -name ndslog.log 2>/dev/null | head -n 1)
if [ -n "$log" ]; then
	logdir=$(dirname "$log")
	end=$(($(date +%s) + 86400))
	echo "$PM_SAVED $end 111 222 333 444 -" > "$logdir/sessions"
	$NDSCTL stop > /dev/null 2>&1 || true
	wait "$pid" 2>/dev/null || true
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
	sleep 8
	ok "$( $NDSCTL clients "$PM_SAVED" | tr -d ' \n')" "{}" "a saved session is not restored in mode 4, even if the client is active"
	# The IPv4 preemptivemac should be honoured again after the restart
	i=0
	while [ "$i" -lt 40 ]; do
		if $NDSCTL clients "$PM_V4" 2>/dev/null | grep -q '"state":"Authenticated"'; then
			break
		fi
		i=$((i + 1))
		sleep 1
	done
	ok "$( $NDSCTL clients "$PM_V4" | sed -n 's/.*"state":"\([^"]*\)".*/\1/p')" "Authenticated" "the IPv4 UCI preemptivemac is honoured again after a restart"
else
	echo "FAIL could not find ndslog.log, so the saved-session check was not run"
	fail=1
fi

stop

if [ "$fail" -ne 0 ]; then
	echo "test_login4: FAILED"
	exit 1
fi

echo "test_login4: all checks passed"
