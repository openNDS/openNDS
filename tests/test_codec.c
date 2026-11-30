/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_codec.c
    @brief Host tests for src/lib/codec.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <string.h>

#include "lib/codec.h"
#include "test_common.h"
#include "vectors/codec_vectors.h"

typedef int (*codec_fn)(const char *src, char *out, size_t out_size);

static char out[4096];

static void run_vectors(const char *name, codec_fn fn, const struct codec_vector *v)
{
	char what[128];
	int i;

	for (i = 0; v[i].in != NULL; i++) {
		snprintf(what, sizeof(what), "%s vector %d matches libopennds.sh", name, i);
		check(fn(v[i].in, out, sizeof(out)) == 0 && strcmp(out, v[i].out) == 0, what);

		if (strcmp(out, v[i].out) != 0) {
			printf("     input    [%s]\n     expected [%s]\n     got      [%s]\n", v[i].in, v[i].out, out);
		}
	}
}

static void test_legacy(void)
{
	char small[4];

	run_vectors("urlencode", codec_legacy_urlencode, urlencode_vectors);
	run_vectors("urldecode", codec_legacy_urldecode, urldecode_vectors);
	run_vectors("htmlentityencode", codec_legacy_htmlentityencode, htmlentityencode_vectors);
	run_vectors("htmlentitydecode", codec_legacy_htmlentitydecode, htmlentitydecode_vectors);

	check(codec_legacy_urlencode("a b c", small, sizeof(small)) == -1, "urlencode reports a short buffer");
	check(small[0] == '\0', "short buffer is left empty");
}

static void test_rfc3986(void)
{
	check(codec_url_encode("a b&c=d/é~-._", out, sizeof(out)) == 0, "url_encode runs");
	check(strcmp(out, "a%20b%26c%3Dd%2F%C3%A9~-._") == 0, "url_encode is RFC 3986");
	check(codec_url_decode("a%20b%26c%3dd%2F%C3%A9~+%zz%4", out, sizeof(out)) == 0, "url_decode runs");
	check(strcmp(out, "a b&c=d/é~+%zz%4") == 0, "url_decode decodes both cases and keeps bad sequences");
}

static void test_b64(void)
{
	unsigned char in[512];
	unsigned char back[512];
	char what[128];
	size_t back_len;
	int len;
	int i;

	for (i = 0; b64_vectors[i].in_hex != NULL; i++) {
		len = unhex(b64_vectors[i].in_hex, in, sizeof(in));
		snprintf(what, sizeof(what), "b64encode vector %d matches coreutils base64", i);
		check(codec_b64encode(in, (size_t)len, out, sizeof(out)) == 0 && strcmp(out, b64_vectors[i].out) == 0, what);

		snprintf(what, sizeof(what), "b64decode vector %d round trips", i);
		check(codec_b64decode(b64_vectors[i].out, back, sizeof(back), &back_len) == 0
			&& back_len == (size_t)len && memcmp(back, in, (size_t)len) == 0, what);
	}

	check(codec_b64decode("dGVz\ndA==", back, sizeof(back), &back_len) == 0, "b64decode skips characters outside the alphabet");
	check(back_len == 4 && memcmp(back, "test", 4) == 0, "b64decode of dGVzdA== is test");
}

static void test_pad(void)
{
	char what[128];
	int i;

	for (i = 0; pad_vectors[i].hand != NULL; i++) {
		snprintf(what, sizeof(what), "pad_string vector %d matches libopennds.sh", i);
		check(codec_pad_string(pad_vectors[i].hand, pad_vectors[i].pad, pad_vectors[i].str, out, sizeof(out)) == 0
			&& strcmp(out, pad_vectors[i].out) == 0, what);
	}

	check(codec_pad_string("middle", "00", "1", out, sizeof(out)) == -1, "pad_string rejects an unknown hand");
}

static void test_pair(void)
{
	check(codec_pair_ok("name%3dvalue", "%3d") == 1, "pair: name=value is a pair");
	check(codec_pair_ok("name%3dvalue%3dmore", "%3d") == 1, "pair: a second separator after a value is accepted");
	check(codec_pair_ok("%3dvalue", "%3d") == 0, "pair: an empty name is not a pair");
	check(codec_pair_ok("name%3d", "%3d") == 0, "pair: an empty value is not a pair");
	check(codec_pair_ok("name%3d%3dvalue", "%3d") == 0, "pair: an empty value before a second separator is not a pair");
	check(codec_pair_ok("name", "%3d") == 0, "pair: no separator is not a pair");
	check(codec_pair_ok("a%22%3b%20reboot%3dx", "%3d") == 1, "pair: shell characters are just text");
}

int main(void)
{
	test_legacy();
	test_rfc3986();
	test_b64();
	test_pad();
	test_pair();

	return finish("codec");
}
