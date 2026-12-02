#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runtime checks for opennds/ndsctl status, status table, clients and json.
# Usage: tests/test_cli_status.sh [path-to-build-dir]
# The build dir must contain $OPENNDS, $NDSCTL and a prepared run/ tree
# (as made by opennds-sdk-quick.sh). Starts the daemon, checks each form,
# and stops it. Never prints secrets.

set -u

B=${1:-/tmp/nds-quick-mbedtls}
R="$B/run"
fail=0

ok() {
	if [ "$1" = "$2" ]; then
		echo "ok   $3"
	else
		echo "FAIL $3 (got [$1], want [$2])"
		fail=1
	fi
}

ok_not() {
	if [ "$1" != "$2" ]; then
		echo "ok   $3"
	else
		echo "FAIL $3 (got unexpected [$1])"
		fail=1
	fi
}

need_file() {
	if [ ! -x "$1" ]; then
		echo "FAIL missing executable $1"
		exit 1
	fi
}

need_file "$B/opennds"
need_file "$B/ndsctl"
cd "$B" || exit 1

NDSCTL="$R ./ndsctl"
OPENNDS="$R ./opennds"

start() {
	$OPENNDS -f > /dev/null 2>&1 &
	pid=$!
	# Wait for the control socket rather than a fixed sleep
	i=0
	while [ "$i" -lt 30 ]; do
		if $NDSCTL status > /tmp/opennds-cli-status.json 2>/dev/null; then
			return 0
		fi
		i=$((i + 1))
		sleep 1
	done
	echo "FAIL daemon did not become ready"
	kill "$pid" 2>/dev/null
	wait "$pid" 2>/dev/null
	exit 1
}

stop() {
	# Ask the daemon to stop through the CLI; never pkill
	$NDSCTL stop > /dev/null 2>&1 || true
	wait "$pid" 2>/dev/null || true
}

json_ok() {
	if python3 -c 'import json,sys; json.load(sys.stdin)' < "$1"; then
		echo "ok   $2 is valid JSON"
	else
		echo "FAIL $2 is not valid JSON"
		fail=1
	fi
}

start

# status: JSON with a gateway object, no Warning key
if ! python3 - "$B" << 'PY'
import json, sys
path = "/tmp/opennds-cli-status.json"
with open(path) as f:
    data = json.load(f)
ok = True
def fail(msg):
    global ok
    print("FAIL", msg)
    ok = False
if not isinstance(data, dict):
    fail("status is not an object")
    sys.exit(1)
if "Warning" in data:
    fail("status JSON must not have a Warning key")
if "gateway" not in data or not isinstance(data["gateway"], dict):
    fail("status is missing a gateway object")
else:
    for key in ("version", "uptime", "gatewayname", "debuglevel", "gatewayinterface"):
        if key not in data["gateway"]:
            fail("gateway is missing " + key)
if "totals" not in data or not isinstance(data["totals"], dict):
    fail("status is missing a totals object")
if "client_list_length" not in data:
    fail("status is missing client_list_length")
if "clients" not in data or not isinstance(data["clients"], dict):
    fail("status is missing a clients object")
if "trusted" not in data or not isinstance(data["trusted"], list):
    fail("status is missing a trusted array")
if ok:
    print("ok   status JSON has gateway, totals, clients and trusted")
    sys.exit(0)
sys.exit(1)
PY
then
	fail=1
fi
json_ok /tmp/opennds-cli-status.json "status"

# status table: human text, not JSON
$NDSCTL status table > /tmp/opennds-cli-status-table.txt
if python3 -c 'import json,sys; json.load(sys.stdin)' < /tmp/opennds-cli-status-table.txt 2>/dev/null; then
	echo "FAIL status table parsed as JSON (should be a table)"
	fail=1
else
	echo "ok   status table is not JSON"
fi
if grep -q "openNDS Status" /tmp/opennds-cli-status-table.txt \
	&& grep -q "Version:" /tmp/opennds-cli-status-table.txt \
	&& grep -q "Clients:" /tmp/opennds-cli-status-table.txt; then
	echo "ok   status table has aligned status headings"
else
	echo "FAIL status table is missing expected headings"
	fail=1
fi

# unknown option
got=$($NDSCTL status wiggly 2>/dev/null)
ok "$got" "Unknown status option. Use 'status' or 'status table'." "status with an unknown option is refused"

# clients: same shape as the old json (no Warning)
$NDSCTL clients > /tmp/opennds-cli-clients.json
json_ok /tmp/opennds-cli-clients.json "clients"
if python3 -c 'import json,sys; d=json.load(open("/tmp/opennds-cli-clients.json")); sys.exit(0 if "client_list_length" in d and "clients" in d and "Warning" not in d else 1)'; then
	echo "ok   clients JSON lists clients and has no Warning key"
else
	echo "FAIL clients JSON shape"
	fail=1
fi

# clients with an unknown id: empty object, no Warning
$NDSCTL clients 00:11:22:33:44:55 > /tmp/opennds-cli-clients-one.json
json_ok /tmp/opennds-cli-clients-one.json "clients <mac>"
got=$(python3 -c 'import json; print(json.load(open("/tmp/opennds-cli-clients-one.json")))')
ok "$got" "{}" "clients for an unknown MAC is an empty object"

# json: stderr warning and Warning key, still valid JSON
$NDSCTL json > /tmp/opennds-cli-json.json 2>/tmp/opennds-cli-json.err
json_ok /tmp/opennds-cli-json.json "json"
if grep -q "deprecated" /tmp/opennds-cli-json.err; then
	echo "ok   json prints a deprecation warning on stderr"
else
	echo "FAIL json did not print a deprecation warning on stderr"
	fail=1
fi
if python3 - << 'PY'
import json
d = json.load(open("/tmp/opennds-cli-json.json"))
# Warning must be the first key
keys = list(d.keys())
ok = keys and keys[0] == "Warning" and d["Warning"] == "deprecated - use opennds clients command" and "client_list_length" in d
print("ok   json Warning is the first key" if ok else "FAIL json Warning key")
raise SystemExit(0 if ok else 1)
PY
then
	:
else
	fail=1
fi

# json one unknown client still has Warning and is valid
$NDSCTL json 00:11:22:33:44:55 > /tmp/opennds-cli-json-one.json 2>/tmp/opennds-cli-json-one.err
json_ok /tmp/opennds-cli-json-one.json "json <mac>"
if python3 - << 'PY'
import json
d = json.load(open("/tmp/opennds-cli-json-one.json"))
ok = list(d.keys()) == ["Warning"] and d["Warning"] == "deprecated - use opennds clients command"
print("ok   json for an unknown MAC is a Warning-only object" if ok else "FAIL json one-client unknown shape: %s" % d)
raise SystemExit(0 if ok else 1)
PY
then
	:
else
	fail=1
fi

# client_params.sh style parse of json (stdout only; grep a param; Warning is harmless)
# Simulate parse_parameters: grep '"gatewayname":' and awk field 4
param=gatewayname
ndsctlout=$(cat /tmp/opennds-cli-json.json)
got=$(printf '%s\n' "$ndsctlout" | grep -F "\"$param\":" | awk -F'"' '{print $4}')
if [ -n "$got" ]; then
	echo "ok   client_params-style grep of json still reads $param"
else
	echo "FAIL client_params-style grep of json missed $param"
	fail=1
fi
# word-split looking for "locked" must not trip on the Warning value
locked=0
for word in $ndsctlout; do
	if [ "$word" = "locked" ]; then
		locked=1
	fi
done
ok "$locked" "0" "Warning value does not look like locked to client_params"

# opennds wrapper forms
$OPENNDS status > /tmp/opennds-cli-opennds-status.json 2>/dev/null
json_ok /tmp/opennds-cli-opennds-status.json "opennds status"
$OPENNDS clients > /tmp/opennds-cli-opennds-clients.json 2>/dev/null
json_ok /tmp/opennds-cli-opennds-clients.json "opennds clients"
$OPENNDS json > /tmp/opennds-cli-opennds-json.json 2>/tmp/opennds-cli-opennds-json.err
json_ok /tmp/opennds-cli-opennds-json.json "opennds json"
if grep -q "deprecated" /tmp/opennds-cli-opennds-json.err && grep -q "clients" /tmp/opennds-cli-opennds-json.err; then
	echo "ok   opennds json names clients in the stderr warning"
else
	echo "FAIL opennds json stderr warning"
	fail=1
fi

stop

if [ "$fail" -ne 0 ]; then
	echo "test_cli_status: FAILED"
	exit 1
fi
echo "test_cli_status: passed"
exit 0
