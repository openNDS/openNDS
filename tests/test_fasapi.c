/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_fasapi.c
    @brief Host tests for src/lib/fasapi.c, run for both crypto backends (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The expected values come from PHP, as the FAS examples use it:
    openssl_encrypt(), hash_hmac() and http_build_query().
*/

#include <stdio.h>
#include <string.h>

#include "lib/crypto.h"
#include "lib/fasapi.h"
#include "test_common.h"

static const char *faskey = "c775e7b757ede630cd0aa1113bd102661ab38829ca52a6422ab782862f268646";
static const char *gatewayhash = "6507a0bd4856e2a766f7885dbfe55635837df525f7f2d460aebd514a6ab570f7";

static void test_aes_key(void)
{
	unsigned char key[32];
	unsigned char expect[32];

	fasapi_aes_key(faskey, key);
	check(memcmp(key, faskey, 32) == 0, "the AES key is the first 32 characters of faskey");

	memset(expect, 0, sizeof(expect));
	memcpy(expect, "short", 5);
	fasapi_aes_key("short", key);
	check(memcmp(key, expect, 32) == 0, "a short key is padded with zero bytes, as PHP does");
}

static void test_encrypt_query(void)
{
	char out[1024];
	char random_iv[1024];
	const char *query = "hid=abc, clientip=192.168.1.2, gatewayname=Cafe%20Test, ";
	const char *php = "?fas=RmRpbmJlc1lYOGZyWUlKTjZXa0J6QUJUaFdmdHFKeWM4VzRvMVA1emZ6OWNSbGw0aFFuYmdGQnRhWmtNR3NRWTUreEJsR1hPS2RMZ1M0RjhETXFCaXc9PQ%3D%3D&iv=0123456789abcdef";
	char *iv;

	check(fasapi_encrypt_query(faskey, query, "0123456789abcdef", out, sizeof(out)) == 0, "the query is encrypted");
	check(strcmp(out, php) == 0, "the encrypted query matches PHP openssl_encrypt, base64 again, + / = encoded");

	check(fasapi_encrypt_query(faskey, query, "short", out, sizeof(out)) != 0, "an iv that is not 16 characters is refused");
	check(fasapi_encrypt_query(faskey, query, "0123456789abcdef", out, 64) != 0, "a short output buffer is refused");

	check(fasapi_encrypt_query(faskey, query, NULL, random_iv, sizeof(random_iv)) == 0, "a random iv works");
	iv = strstr(random_iv, "&iv=");
	check(iv != NULL && strlen(iv + 4) == 16, "the random iv is 16 characters");
	check(iv != NULL && strspn(iv + 4, "0123456789abcdef") == 16, "the random iv is lowercase hex");
	check(strcmp(random_iv, out) != 0, "a random iv gives a different query");
}

static void test_request_body(void)
{
	char out[1024];

	check(fasapi_request_body(faskey, "view", gatewayhash, "none", out, sizeof(out)) == 0, "view none is built");
	check(strcmp(out, "auth_get=view&gatewayhash=6507a0bd4856e2a766f7885dbfe55635837df525f7f2d460aebd514a6ab570f7"
		"&payload=bm9uZQ%3D%3D&authmac=2c8776b710a6e5d08ce6f688d9b9c98bacccb149e3459d56d0ee49fc393ddf65") == 0,
		"view none matches PHP http_build_query and hash_hmac");

	check(fasapi_request_body(faskey, "deauthed", gatewayhash, "method=client_deauth, clientmac=aa:bb, custom=x+y/z", out, sizeof(out)) == 0, "deauthed is built");
	check(strcmp(out, "auth_get=deauthed&gatewayhash=6507a0bd4856e2a766f7885dbfe55635837df525f7f2d460aebd514a6ab570f7"
		"&payload=bWV0aG9kPWNsaWVudF9kZWF1dGgsIGNsaWVudG1hYz1hYTpiYiwgY3VzdG9tPXgreS96"
		"&authmac=3d7f5bb5963d4dc976e558f1d61373786b23af86c0efa6f9566b9fbd6ed8e7ef") == 0,
		"deauthed matches PHP");

	check(fasapi_request_body(faskey, "view", gatewayhash,
		"* aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", out, sizeof(out)) == 0, "an acknowledgement is built");
	check(strcmp(out, "auth_get=view&gatewayhash=6507a0bd4856e2a766f7885dbfe55635837df525f7f2d460aebd514a6ab570f7"
		"&payload=KiBhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFh"
		"&authmac=ac1d6be41d65b71f57c798da52a13957473634273211b0b63aeee8859e10d51c") == 0,
		"the acknowledgement matches PHP");

	check(fasapi_request_body(faskey, "view", "not-a-hash", "none", out, sizeof(out)) != 0, "a bad gateway hash is refused");
	check(fasapi_request_body(faskey, "view", gatewayhash, "none", out, 32) != 0, "a short output buffer is refused");
}

static void test_authlist(void)
{
	const char *rhid1 = "1111111111111111111111111111111111111111111111111111111111111111";
	char reply[2048];
	char entry[FASAPI_AUTH_ARG_SIZE];
	char arg[FASAPI_AUTH_ARG_SIZE];
	char rhid[65];
	const char *cursor;
	char expect[256];
	int count;

	check(fasapi_is_authlist("*"), "a lone * is an (empty) auth list");
	check(fasapi_is_authlist("* abc"), "* and entries is an auth list");
	check(!fasapi_is_authlist("ERROR: something"), "an error is not an auth list");
	check(!fasapi_is_authlist(""), "nothing is not an auth list");

	/* As the FAS examples write it: rawurlencode("rhid 0 0 0 0 0 custom") */
	snprintf(reply, sizeof(reply), "* %s%%2060%%20100%%20200%%20300%%20400%%20Zm9vPWJhcg%%3D%%3D %s%%200%%200%%200%%200%%200",
		rhid1, "2222222222222222222222222222222222222222222222222222222222222222");

	cursor = reply;
	count = 0;

	while (fasapi_next_entry(&cursor, entry, sizeof(entry))) {
		count++;

		if (count == 1) {
			check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) == 0, "the first entry is valid");
			snprintf(expect, sizeof(expect), "%s,60,100,200,300,400,Zm9vPWJhcg==", rhid1);
			check(strcmp(arg, expect) == 0, "the first entry becomes the ndsctl auth argument");
			check(strcmp(rhid, rhid1) == 0, "the rhid is kept for the acknowledgement");
		}

		if (count == 2) {
			check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) == 0, "an entry with no custom string is valid");
			check(strcmp(arg, "2222222222222222222222222222222222222222222222222222222222222222,0,0,0,0,0") == 0, "missing custom is left out");
		}
	}

	check(count == 2, "two entries are found");

	/* The idle timeout is the last field, after custom */
	snprintf(entry, sizeof(entry), "%s%%2060%%20100%%20200%%20300%%20400%%20Zm9vPWJhcg%%3D%%3D%%2030", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) == 0, "an entry with an idle timeout is valid");
	snprintf(expect, sizeof(expect), "%s,60,100,200,300,400,Zm9vPWJhcg==,30", rhid1);
	check(strcmp(arg, expect) == 0, "the idle timeout is the last ndsctl auth argument");
	snprintf(entry, sizeof(entry), "%s%%200%%200%%200%%200%%200%%20-%%2045", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) == 0, "- stands for no custom string when an idle timeout follows");
	snprintf(expect, sizeof(expect), "%s,0,0,0,0,0,,45", rhid1);
	check(strcmp(arg, expect) == 0, "- becomes an empty custom string");
	snprintf(entry, sizeof(entry), "%s%%200%%200%%200%%200%%200%%20Zg%%3D%%3D%%200", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) == 0, "an idle timeout of 0 is valid");

	cursor = "*";
	check(fasapi_next_entry(&cursor, entry, sizeof(entry)) == 0, "an empty list has no entries");

	check(fasapi_auth_arg("abc%200%200", arg, sizeof(arg), rhid) != 0, "a short rhid is refused");
	snprintf(entry, sizeof(entry), "%s%%20x", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0, "a number that is not digits is refused");
	snprintf(entry, sizeof(entry), "%s%%200%%200%%200%%200%%200%%20a;b", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0, "a custom string that is not base64 is refused");
	snprintf(entry, sizeof(entry), "%s%%2C0", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0, "a comma cannot add fields");
	snprintf(entry, sizeof(entry), "%s%%200%%200%%200%%200%%200%%20Zg%%3D%%3D%%20extra", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0, "an idle timeout that is not digits is refused");
	snprintf(entry, sizeof(entry), "%s%%200%%200%%200%%200%%200%%20Zg%%3D%%3D%%2030%%20extra", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0, "more than eight fields are refused");
	snprintf(entry, sizeof(entry), "%s%%200%%200%%200%%200%%200%%20Zg%%3D%%3D%%20-5", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) != 0, "a negative idle timeout is refused");
	check(fasapi_auth_arg("", arg, sizeof(arg), rhid) != 0, "an empty entry is refused");
	snprintf(entry, sizeof(entry), "%s", rhid1);
	check(fasapi_auth_arg(entry, arg, sizeof(arg), rhid) == 0, "an rhid alone is valid (global settings)");
	check(strcmp(arg, rhid1) == 0, "an rhid alone gives just the rhid");
}

static void test_refusals(void)
{
	struct fasapi_refusals r;
	const struct fasapi_refusal *found;
	char rhid[65];
	char rhid2[65];
	char arg[FASAPI_AUTH_ARG_SIZE];
	char arg2[FASAPI_AUTH_ARG_SIZE];
	char notice[FASAPI_REFUSAL_NOTICE_SIZE];
	char small[40];
	int i;

	memset(rhid, 'a', 64);
	rhid[64] = '\0';
	memset(rhid2, 'b', 64);
	rhid2[64] = '\0';

	check(fasapi_refusal_notice(rhid, FASAPI_REFUSED_EMAIL_BLOCKED, 2, notice, sizeof(notice)) == 0, "refusal notice: built");
	check(strncmp(notice, "refused rhid=aaaa", 17) == 0 && strstr(notice, " reason=email_blocked attempts_left=2") != NULL, "refusal notice: format");
	check(fasapi_refusal_notice(rhid, FASAPI_REFUSED_BLACKLISTED, -1, notice, sizeof(notice)) == 0 && strstr(notice, "reason=blacklisted attempts_left=0") != NULL, "refusal notice: blacklisted, no negative count");
	check(fasapi_refusal_notice(rhid, FASAPI_REFUSED_INVALID, 0, notice, sizeof(notice)) == 0 && strstr(notice, "reason=invalid") != NULL, "refusal notice: invalid");
	check(fasapi_refusal_notice(rhid, FASAPI_REFUSED_BINAUTH, 0, notice, sizeof(notice)) == 0 && strstr(notice, "reason=binauth attempts_left=0") != NULL, "refusal notice: binauth");
	check(fasapi_refusal_notice(rhid, 9, 0, notice, sizeof(notice)) != 0, "refusal notice: unknown reason refused");
	check(fasapi_refusal_notice("abc", FASAPI_REFUSED_INVALID, 0, notice, sizeof(notice)) != 0, "refusal notice: bad rhid refused");
	check(fasapi_refusal_notice(rhid, FASAPI_REFUSED_INVALID, 0, small, sizeof(small)) != 0 && small[0] == '\0', "refusal notice: too small");

	memset(&r, 0, sizeof(r));
	snprintf(arg, sizeof(arg), "%s,0,0,0,0,0,dXNlcm5hbWU9YQ==", rhid);
	snprintf(arg2, sizeof(arg2), "%s,0,0,0,0,0,dXNlcm5hbWU9Yg==", rhid);

	check(fasapi_refusal_find(&r, arg, 1000) == NULL, "refusals: empty");
	fasapi_refusal_add(&r, arg, rhid, FASAPI_REFUSED_EMAIL_BLOCKED, 2, 1000);
	found = fasapi_refusal_find(&r, arg, 1100);
	check(found != NULL && found->reason == FASAPI_REFUSED_EMAIL_BLOCKED && found->attempts_left == 2, "refusals: the same entry is found");
	check(fasapi_refusal_find(&r, arg2, 1100) == NULL, "refusals: a changed entry (new address) is a new login");
	check(fasapi_refusal_find(&r, arg, 1000 + FASAPI_REFUSAL_KEEP_SECONDS + 1) == NULL, "refusals: too old");

	fasapi_refusal_add(&r, arg2, rhid, FASAPI_REFUSED_BLACKLISTED, 0, 1200);
	check(fasapi_refusal_find(&r, arg, 1200) == NULL, "refusals: the new entry of a client replaces the old one");
	found = fasapi_refusal_find(&r, arg2, 1200);
	check(found != NULL && found->reason == FASAPI_REFUSED_BLACKLISTED, "refusals: the new entry is found");

	fasapi_refusal_forget(&r, rhid2);
	check(fasapi_refusal_find(&r, arg2, 1200) != NULL, "refusals: forgetting another rhid keeps it");
	fasapi_refusal_forget(&r, rhid);
	check(fasapi_refusal_find(&r, arg2, 1200) == NULL, "refusals: forgotten once acknowledged");

	// Full: the oldest goes
	for (i = 0; i < FASAPI_REFUSALS_MAX + 1; i++) {
		char h[65];
		char a[FASAPI_AUTH_ARG_SIZE];

		snprintf(h, sizeof(h), "%064d", i);
		snprintf(a, sizeof(a), "%s,0", h);
		fasapi_refusal_add(&r, a, h, FASAPI_REFUSED_INVALID, 0, 2000 + i);
	}

	snprintf(arg, sizeof(arg), "%064d,0", 0);
	check(fasapi_refusal_find(&r, arg, 2100) == NULL, "refusals: when full, the oldest is dropped");
	snprintf(arg, sizeof(arg), "%064d,0", FASAPI_REFUSALS_MAX);
	check(fasapi_refusal_find(&r, arg, 2100) != NULL, "refusals: when full, the newest is kept");
}

int main(void)
{
	check(crypto_init() == 0, "crypto initialises");
	test_aes_key();
	test_encrypt_query();
	test_request_body();
	test_authlist();
	test_refusals();

	return finish("fasapi");
}
