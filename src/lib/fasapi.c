/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fasapi.c
    @brief The FAS protocol: the encrypted query and the signed authmon requests
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec.h"
#include "crypto.h"
#include "fasapi.h"
#include "faskey.h"

/* The number of fields in an auth list entry */
#define AUTH_FIELDS 8

void fasapi_aes_key(const char *faskey, unsigned char key[32])
{
	size_t len = strlen(faskey);

	memset(key, 0, 32);

	if (len > 32) {
		len = 32;
	}

	memcpy(key, faskey, len);
}

/* Percent-encode the three base64 characters that a query string changes */
static int encode_b64_for_query(const char *src, char *out, size_t out_size)
{
	size_t used = 0;
	const char *add;
	char one[2];

	for (; *src != '\0'; src++) {
		if (*src == '+') {
			add = "%2B";
		} else if (*src == '/') {
			add = "%2F";
		} else if (*src == '=') {
			add = "%3D";
		} else {
			one[0] = *src;
			one[1] = '\0';
			add = one;
		}

		if (used + strlen(add) + 1 > out_size) {
			return -1;
		}

		memcpy(out + used, add, strlen(add));
		used += strlen(add);
	}

	out[used] = '\0';

	return 0;
}

int fasapi_encrypt_query(const char *faskey, const char *query, const char *iv, char *out, size_t out_size)
{
	unsigned char key[32];
	unsigned char random_bytes[FASAPI_IV_LEN / 2];
	char iv_text[FASAPI_IV_LEN + 1];
	unsigned char *cipher = NULL;
	char *inner = NULL;
	char *outer = NULL;
	char *encoded = NULL;
	size_t query_len = strlen(query);
	size_t cipher_size;
	size_t cipher_len;
	size_t inner_size;
	size_t outer_size;
	size_t encoded_size;
	size_t needed;
	int rc = -1;

	out[0] = '\0';

	if (iv != NULL) {
		if (strlen(iv) != FASAPI_IV_LEN) {
			return -1;
		}

		memcpy(iv_text, iv, sizeof(iv_text));
	} else {
		/* v11 used the first 16 hex characters of a hash of random bytes */
		if (crypto_random(random_bytes, sizeof(random_bytes)) != 0) {
			return -1;
		}

		crypto_hex(random_bytes, sizeof(random_bytes), iv_text);
	}

	cipher_size = query_len + CRYPTO_AES_BLOCK_LEN;
	inner_size = (cipher_size + 2) / 3 * 4 + 1;
	outer_size = (inner_size + 2) / 3 * 4 + 1;
	encoded_size = outer_size * 3;

	cipher = malloc(cipher_size);
	inner = malloc(inner_size);
	outer = malloc(outer_size);
	encoded = malloc(encoded_size);

	if (cipher == NULL || inner == NULL || outer == NULL || encoded == NULL) {
		goto done;
	}

	fasapi_aes_key(faskey, key);

	if (crypto_aes256_cbc_encrypt(key, (const unsigned char *)iv_text, query, query_len, cipher, cipher_size, &cipher_len) != 0) {
		goto done;
	}

	/* openssl_encrypt() with options 0 gives base64, and v11 then encoded that again */
	if (codec_b64encode(cipher, cipher_len, inner, inner_size) != 0) {
		goto done;
	}

	if (codec_b64encode((const unsigned char *)inner, strlen(inner), outer, outer_size) != 0) {
		goto done;
	}

	if (encode_b64_for_query(outer, encoded, encoded_size) != 0) {
		goto done;
	}

	needed = strlen("?fas=") + strlen(encoded) + strlen("&iv=") + FASAPI_IV_LEN + 1;

	if (needed > out_size) {
		goto done;
	}

	strcpy(out, "?fas=");
	strcat(out, encoded);
	strcat(out, "&iv=");
	strcat(out, iv_text);
	rc = 0;

done:
	crypto_wipe(key, sizeof(key));
	free(cipher);
	free(inner);
	free(outer);
	free(encoded);

	return rc;
}

/* Form encoding as PHP http_build_query() does it (urlencode: a space is '+') */
static int form_encode(const char *src, char *out, size_t out_size)
{
	const char digits[] = "0123456789ABCDEF";
	const unsigned char *in;
	size_t used = 0;
	unsigned char c;

	for (in = (const unsigned char *)src; *in != '\0'; in++) {
		c = *in;

		if (used + 4 > out_size) {
			return -1;
		}

		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
				|| c == '-' || c == '.' || c == '_') {
			out[used] = (char)c;
			used++;
		} else if (c == ' ') {
			out[used] = '+';
			used++;
		} else {
			out[used] = '%';
			out[used + 1] = digits[c >> 4];
			out[used + 2] = digits[c & 0x0f];
			used += 3;
		}
	}

	out[used] = '\0';

	return 0;
}

int fasapi_request_body(const char *faskey, const char *action, const char *gatewayhash, const char *payload,
	char *out, size_t out_size)
{
	char authmac[FASKEY_HEX_SIZE];
	char *payload_b64 = NULL;
	char *payload_enc = NULL;
	char *action_enc = NULL;
	size_t b64_size;
	size_t enc_size;
	size_t needed;
	int rc = -1;

	out[0] = '\0';

	if (!faskey_valid_gatewayhash(gatewayhash)) {
		return -1;
	}

	b64_size = (strlen(payload) + 2) / 3 * 4 + 1;
	enc_size = b64_size * 3;
	payload_b64 = malloc(b64_size);
	payload_enc = malloc(enc_size);
	action_enc = malloc(strlen(action) * 3 + 1);

	if (payload_b64 == NULL || payload_enc == NULL || action_enc == NULL) {
		goto done;
	}

	if (codec_b64encode((const unsigned char *)payload, strlen(payload), payload_b64, b64_size) != 0) {
		goto done;
	}

	if (faskey_sign_v11(faskey, action, gatewayhash, payload_b64, authmac) != 0) {
		goto done;
	}

	if (form_encode(payload_b64, payload_enc, enc_size) != 0) {
		goto done;
	}

	if (form_encode(action, action_enc, strlen(action) * 3 + 1) != 0) {
		goto done;
	}

	needed = strlen("auth_get=") + strlen(action_enc)
		+ strlen("&gatewayhash=") + strlen(gatewayhash)
		+ strlen("&payload=") + strlen(payload_enc)
		+ strlen("&authmac=") + strlen(authmac) + 1;

	if (needed > out_size) {
		goto done;
	}

	strcpy(out, "auth_get=");
	strcat(out, action_enc);
	strcat(out, "&gatewayhash=");
	strcat(out, gatewayhash);
	strcat(out, "&payload=");
	strcat(out, payload_enc);
	strcat(out, "&authmac=");
	strcat(out, authmac);
	rc = 0;

done:
	free(payload_b64);
	free(payload_enc);
	free(action_enc);

	return rc;
}

int fasapi_is_authlist(const char *reply)
{
	return reply != NULL && reply[0] == '*';
}

int fasapi_next_entry(const char **cursor, char *entry, size_t entry_size)
{
	const char *p = *cursor;
	size_t len = 0;

	entry[0] = '\0';

	/* The list starts with '*', which is not an entry */
	if (*p == '*') {
		p++;
	}

	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
		p++;
	}

	if (*p == '\0') {
		*cursor = p;
		return 0;
	}

	while (p[len] != '\0' && p[len] != ' ' && p[len] != '\t' && p[len] != '\r' && p[len] != '\n') {
		len++;
	}

	*cursor = p + len;

	if (len + 1 > entry_size) {
		/* Too long to be valid: give an empty entry, which is refused */
		return 1;
	}

	memcpy(entry, p, len);
	entry[len] = '\0';

	return 1;
}

static int all_chars_in(const char *str, const char *allowed)
{
	return strspn(str, allowed) == strlen(str);
}

int fasapi_auth_arg(const char *entry, char *arg, size_t arg_size, char rhid[65])
{
	const char *hex = "0123456789abcdefABCDEF";
	const char *digits = "0123456789";
	const char *b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=";
	char decoded[FASAPI_AUTH_ARG_SIZE];
	char *fields[AUTH_FIELDS];
	char *cursor;
	char *field;
	size_t used;
	int count = 0;
	int i;

	arg[0] = '\0';
	rhid[0] = '\0';

	if (codec_url_decode(entry, decoded, sizeof(decoded)) != 0) {
		return -1;
	}

	cursor = decoded;

	while ((field = strsep(&cursor, " \t\r\n")) != NULL) {
		if (field[0] == '\0') {
			continue;
		}

		if (count == AUTH_FIELDS) {
			return -1;
		}

		fields[count] = field;
		count++;
	}

	if (count == 0) {
		return -1;
	}

	if (strlen(fields[0]) != 64 || !all_chars_in(fields[0], hex)) {
		return -1;
	}

	for (i = 1; i < count && i < 6; i++) {
		if (strlen(fields[i]) > 20 || !all_chars_in(fields[i], digits)) {
			return -1;
		}
	}

	// custom is base64, or "-" when there is none but the idle timeout follows it
	if (count >= 7 && strcmp(fields[6], "-") != 0 && !all_chars_in(fields[6], b64)) {
		return -1;
	}

	if (count == AUTH_FIELDS && (strlen(fields[7]) > 20 || !all_chars_in(fields[7], digits))) {
		return -1;
	}

	used = 0;

	for (i = 0; i < count; i++) {
		const char *value = fields[i];

		if (i == 6 && strcmp(value, "-") == 0) {
			value = "";
		}

		if (used + strlen(value) + 2 > arg_size) {
			arg[0] = '\0';
			return -1;
		}

		if (i > 0) {
			arg[used] = ',';
			used++;
		}

		memcpy(arg + used, value, strlen(value));
		used += strlen(value);
	}

	arg[used] = '\0';
	memcpy(rhid, fields[0], 64);
	rhid[64] = '\0';

	return 0;
}

int fasapi_refusal_notice(const char *rhid, int reason, int attempts_left, char *out, size_t out_size)
{
	const char *hex = "0123456789abcdefABCDEF";
	const char *word;
	int len;

	if (out_size > 0) {
		out[0] = '\0';
	}

	if (rhid == NULL || strlen(rhid) != 64 || !all_chars_in(rhid, hex)) {
		return -1;
	}

	if (reason == FASAPI_REFUSED_INVALID) {
		word = "invalid";
	} else if (reason == FASAPI_REFUSED_EMAIL_BLOCKED) {
		word = "email_blocked";
	} else if (reason == FASAPI_REFUSED_BLACKLISTED) {
		word = "blacklisted";
	} else if (reason == FASAPI_REFUSED_BINAUTH) {
		word = "binauth";
	} else {
		return -1;
	}

	if (attempts_left < 0) {
		attempts_left = 0;
	}

	len = snprintf(out, out_size, "refused rhid=%s reason=%s attempts_left=%d", rhid, word, attempts_left);

	if (len < 0 || (size_t)len >= out_size) {
		if (out_size > 0) {
			out[0] = '\0';
		}

		return -1;
	}

	return 0;
}

const struct fasapi_refusal *fasapi_refusal_find(const struct fasapi_refusals *refusals, const char *arg, time_t now)
{
	int i;

	for (i = 0; i < FASAPI_REFUSALS_MAX; i++) {
		const struct fasapi_refusal *r = &refusals->entry[i];

		if (r->arg[0] == '\0' || strcmp(r->arg, arg) != 0) {
			continue;
		}

		if (now - r->when > FASAPI_REFUSAL_KEEP_SECONDS || now < r->when) {
			return NULL;
		}

		return r;
	}

	return NULL;
}

void fasapi_refusal_add(struct fasapi_refusals *refusals, const char *arg, const char *rhid, int reason, int attempts_left, time_t now)
{
	struct fasapi_refusal *slot = NULL;
	int i;

	// The same client: its new entry takes the place of the old one
	for (i = 0; i < FASAPI_REFUSALS_MAX && slot == NULL; i++) {
		if (refusals->entry[i].arg[0] != '\0' && strcmp(refusals->entry[i].rhid, rhid) == 0) {
			slot = &refusals->entry[i];
		}
	}

	// A free slot, or one that is too old to be used
	for (i = 0; i < FASAPI_REFUSALS_MAX && slot == NULL; i++) {
		if (refusals->entry[i].arg[0] == '\0' || now - refusals->entry[i].when > FASAPI_REFUSAL_KEEP_SECONDS) {
			slot = &refusals->entry[i];
		}
	}

	// Else the oldest
	if (slot == NULL) {
		slot = &refusals->entry[0];

		for (i = 1; i < FASAPI_REFUSALS_MAX; i++) {
			if (refusals->entry[i].when < slot->when) {
				slot = &refusals->entry[i];
			}
		}
	}

	memset(slot, 0, sizeof(*slot));
	snprintf(slot->arg, sizeof(slot->arg), "%s", arg);
	snprintf(slot->rhid, sizeof(slot->rhid), "%s", rhid);
	slot->reason = reason;
	slot->attempts_left = attempts_left;
	slot->when = now;
}

void fasapi_refusal_forget(struct fasapi_refusals *refusals, const char *rhid)
{
	int i;

	for (i = 0; i < FASAPI_REFUSALS_MAX; i++) {
		if (refusals->entry[i].arg[0] != '\0' && strcmp(refusals->entry[i].rhid, rhid) == 0) {
			memset(&refusals->entry[i], 0, sizeof(refusals->entry[i]));
		}
	}
}
