#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runtime checks for opennds/ndsctl status, status table, status table full, clients and json.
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
import json, re, sys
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
    gateway = data["gateway"]
    for key in ("version", "uptime", "gatewayname", "debuglevel", "gatewayinterface"):
        if key not in gateway:
            fail("gateway is missing " + key)
    # The identity values come first, in this order
    first = ["version", "package_version", "build_commit", "pid", "crypto", "running_sha256",
             "installed_sha256", "restart_needed", "enabled", "auto_run", "portal_type", "login_option", "label_mac", "uptime"]
    if list(gateway.keys())[:len(first)] != first:
        fail("gateway keys do not start with " + ", ".join(first))
    if "ip_range" in gateway:
        fail("gateway must not have ip_range")
    # Every value is a quoted string, except the fas object, which holds strings
    for key, value in gateway.items():
        if key == "fas" and isinstance(value, dict):
            for fkey, fvalue in value.items():
                if not isinstance(fvalue, str):
                    fail("gateway fas " + fkey + " is not a string")
        elif not isinstance(value, str):
            fail("gateway " + key + " is not a string")
    if not gateway.get("pid", "").isdigit():
        fail("gateway pid is not a number in a string")
    if gateway.get("portal_type") not in ("local", "local_fas", "external"):
        fail("gateway portal_type is not local, local_fas or external")
    if gateway.get("login_option") not in ("0", "1", "2", "3", "4", "5", "6"):
        fail("gateway login_option is not 0, 1, 2, 3, 4, 5 or 6")
    if gateway.get("login_option") != "0":
        if gateway.get("fas") != "Disabled":
            fail("gateway fas is shown when login_option is not 0")
    elif not (gateway.get("fas") == "Disabled" or isinstance(gateway.get("fas"), dict)):
        fail("gateway fas is neither Disabled nor an object")
    for key in ("restart_needed", "enabled", "auto_run"):
        if gateway.get(key) not in ("0", "1"):
            fail("gateway " + key + " is not 0 or 1")
    for key in ("running_sha256", "installed_sha256"):
        value = gateway.get(key, "x")
        if value != "" and not re.fullmatch("[0-9a-f]{64}", value):
            fail("gateway " + key + " is not empty or a SHA-256")
    if not re.fullmatch("([0-9a-f]{2}:){5}[0-9a-f]{2}|", gateway.get("label_mac", "x")):
        fail("gateway label_mac is not empty or a lowercase MAC address")
    if gateway.get("restart_needed") == "1" and (gateway.get("running_sha256") == "" or gateway.get("installed_sha256") == ""):
        fail("restart_needed is 1 with an unknown hash")
if "totals" not in data or not isinstance(data["totals"], dict):
    fail("status is missing a totals object")
if "client_list_length" not in data:
    fail("status is missing client_list_length")
if "clients" not in data or not isinstance(data["clients"], dict):
    fail("status is missing a clients object")
if "trusted" not in data or not isinstance(data["trusted"], list):
    fail("status is missing a trusted array")
if "trusted_list_length" not in data or not isinstance(data["trusted_list_length"], str) or not data["trusted_list_length"].isdigit():
    fail("trusted_list_length is not a quoted decimal string")
if "preemptive" not in data or not isinstance(data["preemptive"], list):
    fail("status is missing a preemptive array")
if "preemptive_list_length" not in data or not isinstance(data["preemptive_list_length"], str) or not data["preemptive_list_length"].isdigit():
    fail("preemptive_list_length is not a quoted decimal string")
if data.get("preemptive_list_length") != str(len(data.get("preemptive", []))):
    fail("preemptive_list_length does not match the preemptive array")
for mac in data.get("preemptive", []):
    if not isinstance(mac, str) or not re.fullmatch("([0-9a-f]{2}:){5}[0-9a-f]{2}", mac):
        fail("preemptive list entry is not a lowercase MAC address string")
if ok:
    print("ok   status JSON has gateway, totals, clients, trusted and preemptive")
    sys.exit(0)
sys.exit(1)
PY
then
	fail=1
fi
json_ok /tmp/opennds-cli-status.json "status"

# status table: the short summary, not JSON
$NDSCTL status table > /tmp/opennds-cli-status-table.txt
if python3 -c 'import json,sys; json.load(sys.stdin)' < /tmp/opennds-cli-status-table.txt 2>/dev/null; then
	echo "FAIL status table parsed as JSON (should be a table)"
	fail=1
else
	echo "ok   status table is not JSON"
fi

if [ "$(head -n 1 /tmp/opennds-cli-status-table.txt)" = "Short status. Full table: opennds status table full   JSON: opennds status" ]; then
	echo "ok   status table starts with the usage hint"
else
	echo "FAIL status table does not start with the usage hint"
	fail=1
fi

for heading in "Version:" "Uptime:" "Gateway Name:" "Managed interface:" "Upstream online:" "Portal type:" "Login option:"; do
	if grep -q "^$heading" /tmp/opennds-cli-status-table.txt; then
		echo "ok   status table has $heading"
	else
		echo "FAIL status table is missing $heading"
		fail=1
	fi
done

if grep -q "^Clients: [0-9][0-9]* (authenticated [0-9][0-9]*, preauthenticated [0-9][0-9]*)$" /tmp/opennds-cli-status-table.txt; then
	echo "ok   status table has the client counts"
else
	echo "FAIL status table is missing the client counts"
	fail=1
fi

for heading in "Package version:" "Build commit:" "Running SHA-256:" "Trusted MAC addresses" "Preemptive MAC addresses" "Walled garden" "Blocklist"; do
	if grep -q "^$heading" /tmp/opennds-cli-status-table.txt; then
		echo "FAIL short status table has $heading"
		fail=1
	else
		echo "ok   short status table has no $heading"
	fi
done

# The same through the opennds command
$OPENNDS status table > /tmp/opennds-cli-status-table-opennds.txt
if cmp -s /tmp/opennds-cli-status-table.txt /tmp/opennds-cli-status-table-opennds.txt; then
	echo "ok   opennds status table matches ndsctl status table"
else
	echo "FAIL opennds status table differs from ndsctl status table"
	fail=1
fi

# status table full: the full human text, not JSON
$NDSCTL status table full > /tmp/opennds-cli-status-table-full.txt
if python3 -c 'import json,sys; json.load(sys.stdin)' < /tmp/opennds-cli-status-table-full.txt 2>/dev/null; then
	echo "FAIL status table full parsed as JSON (should be a table)"
	fail=1
else
	echo "ok   status table full is not JSON"
fi
if grep -q "openNDS Status" /tmp/opennds-cli-status-table-full.txt \
	&& grep -q "Version:" /tmp/opennds-cli-status-table-full.txt \
	&& grep -q "Clients:" /tmp/opennds-cli-status-table-full.txt; then
	echo "ok   status table full has aligned status headings"
else
	echo "FAIL status table full is missing expected headings"
	fail=1
fi

if [ "$(head -n 1 /tmp/opennds-cli-status-table-full.txt)" = "Full status. Short table: opennds status table   JSON: opennds status" ]; then
	echo "ok   status table full starts with the usage hint"
else
	echo "FAIL status table full does not start with the usage hint"
	fail=1
fi

for heading in "Package version:" "Build commit:" "PID:" "Crypto:" "Running SHA-256:" "Installed SHA-256:" \
	"Restart needed:" "Enabled:" "Auto run:" "Portal type:" "Login option:" "Label MAC:"; do
	if grep -q "^$heading" /tmp/opennds-cli-status-table-full.txt; then
		echo "ok   status table full has $heading"
	else
		echo "FAIL status table full is missing $heading"
		fail=1
	fi
done

if grep -q "IP address range" /tmp/opennds-cli-status-table-full.txt; then
	echo "FAIL status table full still has IP address range"
	fail=1
else
	echo "ok   status table full has no IP address range"
fi

# This runtime config uses login_option_enabled 1, so FAS must not be shown even if fas_port was set
if grep -q "^Login option:.* 1" /tmp/opennds-cli-status-table-full.txt \
	&& grep -q "^FAS:.*Disabled" /tmp/opennds-cli-status-table-full.txt; then
	echo "ok   status table full shows FAS Disabled when login_option is 1"
else
	echo "FAIL status table full should show FAS Disabled when login_option is 1"
	fail=1
fi

if grep -q "Trusted MAC addresses" /tmp/opennds-cli-status-table-full.txt; then
	echo "ok   status table full has Trusted MAC addresses"
else
	echo "FAIL status table full is missing Trusted MAC addresses"
	fail=1
fi
if grep -q "Preemptive MAC addresses" /tmp/opennds-cli-status-table-full.txt; then
	echo "ok   status table full has Preemptive MAC addresses"
else
	echo "FAIL status table full is missing Preemptive MAC addresses"
	fail=1
fi

# The preemptive list is read from UCI each time, so a new entry shows without a restart
CFG=/etc/config/opennds
PM_STATUS=02:00:00:00:00:31
if [ -f "$CFG" ]; then
	printf "\tlist preemptivemac 'mac=%s;sessiontimeout=30;uploadrate=100'\n" "$PM_STATUS" >> "$CFG"
	$NDSCTL status > /tmp/opennds-cli-status-pm.json
	if python3 - "$PM_STATUS" << 'PMJSON'
import json, sys
mac = sys.argv[1]
with open("/tmp/opennds-cli-status-pm.json") as f:
    data = json.load(f)
if data.get("preemptive_list_length") != str(len(data.get("preemptive", []))):
    print("FAIL preemptive_list_length is not a quoted count of the preemptive array")
    sys.exit(1)
if mac not in data.get("preemptive", []):
    print("FAIL status JSON is missing the configured preemptivemac")
    sys.exit(1)
print("ok   status JSON lists the configured preemptivemac")
PMJSON
	then
		:
	else
		fail=1
	fi
	$NDSCTL status table full > /tmp/opennds-cli-status-table-full-pm.txt
	if grep -q "$PM_STATUS" /tmp/opennds-cli-status-table-full-pm.txt; then
		echo "ok   status table full lists the configured preemptivemac"
	else
		echo "FAIL status table full is missing the configured preemptivemac"
		fail=1
	fi
else
	echo "ok   no UCI config here; status still has an empty or existing preemptive list"
fi


# unknown option
got=$($NDSCTL status wiggly 2>/dev/null)
ok "$got" "Unknown status option. Use 'status', 'status table' or 'status table full'." "status with an unknown option is refused"

got=$($NDSCTL status table wiggly 2>/dev/null)
ok "$got" "Unknown status option. Use 'status', 'status table' or 'status table full'." "status table with an unknown option is refused"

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
