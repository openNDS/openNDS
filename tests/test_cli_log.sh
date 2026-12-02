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

start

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
