#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Build and run the host tests for both crypto backends with an OpenWrt
# x86_64 SDK, whose musl binaries run on an x86_64 build host through the
# SDK's own musl loader. No router is needed.
# Usage: tests/run-sdk-tests.sh <path to openwrt-sdk-*-x86-64_*>

set -e

if [ -z "$1" ]; then
	echo "Usage: $0 <x86_64 OpenWrt SDK directory>"
	exit 1
fi

sdk=$(cd "$1" && pwd)
toolchain=$(ls -d "$sdk"/staging_dir/toolchain-x86_64_*)
target=$(ls -d "$sdk"/staging_dir/target-x86_64_*)
loader="$toolchain/lib/ld-musl-x86_64.so.1"

STAGING_DIR="$target"
export STAGING_DIR

cd "$(dirname "$0")/.."

# The firewall test also loads its rules into the kernel when the build host has nft
test_nft=0

if unshare -rn env PATH="$PATH:/usr/sbin:/sbin" nft list ruleset > /dev/null 2>&1; then
	test_nft=1
else
	echo "nft cannot be run in a new network namespace: the firewall test only checks the nft text"
fi

for backend in mbedtls openssl; do
	echo "=== crypto backend: $backend"
	make clean > /dev/null
	make test \
		CC="$toolchain/bin/x86_64-openwrt-linux-musl-gcc" \
		CFLAGS="-O2 -Wall -Wextra -Isrc -I$target/usr/include" \
		LDFLAGS="-L$target/usr/lib" \
		CRYPTO_BACKEND="$backend" \
		TEST_UCI=1 \
		TEST_NET=1 \
		TEST_NFT="$test_nft" \
		TEST_RUN="$loader --library-path $toolchain/lib:$target/usr/lib"
done

make clean > /dev/null
