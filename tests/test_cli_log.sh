#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Runtime checks that opennds log lines carry a message count [N]
# in both opennds read_log and syslog.
# Usage: tests/test_cli_log.sh [path-to-build-dir]
# Run inside the unshare test network (as p7 / test_cli_status.sh).

set -u

B=${1:-/tmp/nds-quick-mbedtls}
R="$B/run"
fail=0
MARKER="entrynum-runtime-check"

ok() {
	if [ "$1" = "$2" ]; then
		echo "ok   $3"
	else
		echo "FAIL $3 (got [$1], want [$2])"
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
	i=0
	while [ "$i" -lt 30 ]; do
		if $NDSCTL status > /dev/null 2>/dev/null; then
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
	$NDSCTL stop > /dev/null 2>&1 || true
	wait "$pid" 2>/dev/null || true
}

# Start from no log, so the first lines are this run's. The daemon resets the counter itself.
LOGFILE=/tmp/opennds/opennds_log.log
rm -f "$LOGFILE"

start

# The daemon's own log starts at /tmp at daemon start: the first line is the startup notice, as [1]
early=$(grep -E 'opennds\[[0-9]+\]: ' "$LOGFILE" | head -n 1)
case "$early" in
*"opennds["*"]: [1] openNDS Version "*" is in startup")
	echo "ok   read_log starts with [1] openNDS Version ... is in startup"
	;;
*)
	echo "FAIL first log line is not the [1] startup notice: $early"
	fail=1
	;;
esac

if grep -qE 'opennds\[[0-9]+\]: \[[0-9]+\] The name of this gateway is ' "$LOGFILE"; then
	echo "ok   the gateway name notice is in the log with a count"
else
	echo "FAIL the gateway name notice is missing from the log or has no count"
	fail=1
fi

# Numbering does not restart when the config is read: counts only go up, one at a time
seq=$(sed -n 's/.*opennds\[[0-9]*\]: \[\([0-9]*\)\] .*/\1/p' "$LOGFILE")
bad=$(printf '%s\n' "$seq" | awk 'NR==1 && $1!=1 {bad=1} NR>1 && $1!=p+1 {bad=1} {p=$1} END {print bad+0}')
count=$(printf '%s\n' "$seq" | grep -c .)
ones=$(printf '%s\n' "$seq" | grep -cx 1)
if [ "$bad" = "0" ] && [ "$count" -gt 5 ] && [ "$ones" = "1" ]; then
	echo "ok   numbering runs 1..$count with no restart when the config is read"
else
	echo "FAIL numbering is not one sequence from 1 (bad=$bad count=$count ones=$ones)"
	fail=1
fi

# Both startup notices reached syslog with a count too
for what in "is in startup" "The name of this gateway is"; do
	if grep -qE "opennds\\[[0-9]+\\]: \\[[0-9]+\\] .*$what" /tmp/nds-syslog.txt; then
		echo "ok   syslog has '$what' with a count"
	else
		echo "FAIL syslog lacks '$what' with a count"
		fail=1
	fi
done

$OPENNDS write_to_syslog "${MARKER}-one" notice > /dev/null
$OPENNDS write_to_syslog "${MARKER}-two" notice > /dev/null

log=$($OPENNDS read_log 2>/dev/null || true)
one=$(printf '%s\n' "$log" | sed -n "s/.*opennds\\[[0-9]*\\]: \\[\\([0-9]*\\)\\] ${MARKER}-one.*/\\1/p" | tail -n 1)
two=$(printf '%s\n' "$log" | sed -n "s/.*opennds\\[[0-9]*\\]: \\[\\([0-9]*\\)\\] ${MARKER}-two.*/\\1/p" | tail -n 1)

if [ -n "$one" ] && [ -n "$two" ]; then
	echo "ok   read_log lines carry [N] ($one, $two)"
else
	echo "FAIL read_log is missing [N] for the test messages"
	fail=1
fi

if [ -n "$one" ] && [ -n "$two" ] && [ "$two" -eq $((one + 1)) ]; then
	echo "ok   write_to_syslog counts are consecutive"
else
	echo "FAIL write_to_syslog counts are not consecutive (got $one then $two)"
	fail=1
fi

# The first opennds[pid]: line after a fresh start should be [1] if this
# is a new daemon (the counter is reset at start). The file may still have
# older lines; check any [1] exists after "New log file created" is optional.
# A daemon log line in general must have the prefix.
first=$(printf '%s\n' "$log" | grep -E 'opennds\[[0-9]+\]: ' | tail -n 20 | grep -cE 'opennds\[[0-9]+\]: \[[0-9]+\] ' || true)
if [ "$first" -ge 1 ]; then
	echo "ok   recent read_log daemon lines carry [N]"
else
	echo "FAIL recent read_log daemon lines lack [N]"
	fail=1
fi

if [ -f /tmp/nds-syslog.txt ]; then
	sys=$({ grep -E "${MARKER}-one|${MARKER}-two" /tmp/nds-syslog.txt || true; })
	sone=$(printf '%s\n' "$sys" | sed -n "s/.*opennds\\[[0-9]*\\]: \\[\\([0-9]*\\)\\] ${MARKER}-one.*/\\1/p" | tail -n 1)
	stwo=$(printf '%s\n' "$sys" | sed -n "s/.*opennds\\[[0-9]*\\]: \\[\\([0-9]*\\)\\] ${MARKER}-two.*/\\1/p" | tail -n 1)
	if [ -n "$sone" ] && [ -n "$stwo" ]; then
		echo "ok   syslog lines carry [N] ($sone, $stwo)"
	else
		echo "FAIL syslog is missing [N] for the test messages"
		fail=1
	fi
	if [ -n "$sone" ] && [ -n "$one" ]; then
		ok "$sone" "$one" "syslog and read_log use the same number for the same message"
	fi
else
	echo "FAIL /tmp/nds-syslog.txt is missing, cannot check syslog"
	fail=1
fi

stop

if [ "$fail" -ne 0 ]; then
	echo "test_cli_log: FAILED"
	exit 1
fi
echo "test_cli_log: passed"
exit 0
