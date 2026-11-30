#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# End-to-end interop with the openNDS router library.
#   tests/interop/run-interop.sh <openNDS git dir> [commit, default 229f83c]
# Builds tests/interop/enrol_cli.c against src/lib/enrol.c of that commit
# (git archive into a temp folder: the openNDS working tree is not
# touched), runs its own test_enrol with our tests/vectors/enrol_vectors.h,
# then drives this FAS under php -S with it. Needs gcc and OpenSSL
# headers (CRYPTO_BACKEND=openssl), or set CRYPTO_BACKEND=mbedtls.
set -eu
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
GIT=${1:?openNDS git dir}
COMMIT=${2:-229f83c2a393ef73d1b56245cbecce2f2a2aebf1}
BACKEND=${CRYPTO_BACKEND:-openssl}
PHP=${PHP:-php}
T=$(mktemp -d)
mkdir -p "$T/src"
git -C "$GIT" archive "$COMMIT" | tar -x -C "$T/src"
echo "== openNDS $COMMIT: test_enrol with our enrol_vectors.h ($BACKEND)"
cp tests/vectors/enrol_vectors.h "$T/src/tests/vectors/enrol_vectors.h"
make -s -C "$T/src" tests/test_enrol CRYPTO_BACKEND=$BACKEND >/dev/null
"$T/src/tests/test_enrol" | tail -1
if [ "$BACKEND" = mbedtls ]; then CO=crypto_mbedtls; LIBS=-lmbedcrypto; else CO=crypto_openssl; LIBS=-lcrypto; fi
(cd "$T/src" && cc -O2 -Wall -Isrc/lib -Isrc -o "$T/enrol_cli" "$ROOT/tests/interop/enrol_cli.c" \
	src/lib/enrol.c src/lib/faskey.c src/lib/codec.c src/lib/crypto.c src/lib/$CO.c $LIBS)

mkdir -p "$T/www" "$T/router"
cp -r public "$T/www/fas"
cp -r private "$T/private"
cp tests/fas-poll-stub.php "$T/www/fas/"
echo "<?php return '$T/private';" > "$T/www/fas/config.php"
cat > "$T/private/config.php" <<CFG
<?php return ['site_name' => 'Interop FAS', 'data_dir' => '$T/private/data', 'key_dir' => '$T/private/keys',
	'storage' => 'files', 'mail_from' => 'fas@fas.test', 'mail_envelope_from' => 'fas@fas.test',
	'mail_transport' => 'file', 'dev_allow_http' => true];
CFG
PHP_CLI_SERVER_WORKERS=4 $PHP -S 127.0.0.1:18761 -t "$T/www" >"$T/server.log" 2>&1 &
pid=$!
sleep 1
echo "== interop (router library $COMMIT vs this FAS)"
RC=0
$PHP tests/interop/run-interop.php http://127.0.0.1:18761/fas "$T/private" "$T/enrol_cli" "$T/router" || RC=1
kill $pid 2>/dev/null || true
wait $pid 2>/dev/null || true
if grep -E "PHP (Fatal|Warning|Notice|Deprecated)" "$T/server.log"; then RC=1; fi
rm -rf "$T"
exit $RC
