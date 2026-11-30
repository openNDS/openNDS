#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# openNDS v12 FAS admin: all tests.
#   1. php -l on every PHP file
#   2. unit tests (C test vectors, wrap/unwrap with sodium and openssl,
#      stored ikm, tests/vectors/enrol_vectors.h is up to date), then an
#      independent check of enrol_vectors.h in Python (if python3 has
#      the cryptography package)
#   3. smoke test against php -S, twice: flat files with the key folder
#      inside the web root, and SQLite (if available) with it outside.
# Usage: tests/run-tests.sh   (needs php-cli with sodium; no network)
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)
PHP=${PHP:-php}
FAIL=0

echo "== php -l"
for f in $(find public private tests -name '*.php' | sort); do
	if ! out=$($PHP -l "$f" 2>&1); then echo "$out"; FAIL=1; fi
done
[ $FAIL -eq 0 ] && echo "  all $(find public private tests -name '*.php' | wc -l) files OK"

echo "== unit"
$PHP tests/unit.php || FAIL=1

echo "== enrol_vectors.h, checked without the FAS code"
if python3 -c 'import cryptography' 2>/dev/null; then
	python3 tests/vectors/check_vectors.py || FAIL=1
else
	echo "  skipped (python3 cryptography not installed)"
fi

smoke() {
	storage=$1; where=$2; port=$3
	T=$(mktemp -d)
	mkdir -p "$T/www"
	cp -r public "$T/www/fas"
	cp -r private "$T/private"
	cp tests/fas-poll-stub.php tests/fas-login-stub.php "$T/www/fas/"
	echo "<?php return '$T/private';" > "$T/www/fas/config.php"
	if [ "$where" = inside ]; then keydir="$T/www/fas-keys"; else keydir="$T/private/keys"; fi
	cat > "$T/private/config.php" <<CFG
<?php return [
	'site_name' => 'Smoke Test FAS',
	'data_dir' => '$T/private/data',
	'key_dir' => '$keydir',
	'storage' => '$storage',
	'mail_from' => 'fas@fas.test',
	'mail_envelope_from' => 'fas@fas.test',
	'mail_transport' => 'file',
	'dev_allow_http' => true,
];
CFG
	# Several workers: the exposure check fetches from the same server
	PHP_CLI_SERVER_WORKERS=4 $PHP -S 127.0.0.1:$port -t "$T/www" >"$T/server.log" 2>&1 &
	pid=$!
	sleep 1
	echo "== smoke ($storage, key folder $where the web root)"
	$PHP tests/smoke.php "http://127.0.0.1:$port/fas" "$T/private" "$T/www" "$where" || FAIL=1
	kill $pid 2>/dev/null || true
	wait $pid 2>/dev/null || true
	if grep -E "PHP (Fatal|Warning|Notice|Deprecated)" "$T/server.log"; then echo "  FAIL PHP warnings in the server log"; FAIL=1; fi
	if [ -n "${KEEP:-}" ]; then echo "  kept $T"; else rm -rf "$T"; fi
}

smoke files inside 18741
if $PHP -r 'exit(in_array("sqlite", PDO::getAvailableDrivers()) ? 0 : 1);'; then
	smoke sqlite outside 18742
else
	echo "== smoke (sqlite): skipped, no pdo_sqlite"
fi

# Optional: end-to-end with the openNDS router library (OPENNDS_GIT=<openNDS git dir>)
if [ -n "${OPENNDS_GIT:-}" ]; then
	tests/interop/run-interop.sh "$OPENNDS_GIT" ${OPENNDS_COMMIT:-} || FAIL=1
else
	echo "== interop: skipped (set OPENNDS_GIT to an openNDS git dir)"
fi

[ $FAIL -eq 0 ] && echo "== ALL TESTS PASSED" || echo "== SOME TESTS FAILED"
exit $FAIL
