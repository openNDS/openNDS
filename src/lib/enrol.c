/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file enrol.c
    @brief FAS enrolment: the record, the requests, the replies and the key unwrap
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "codec.h"
#include "crypto.h"
#include "enrol.h"
#include "faskey.h"

/* The labels mixed into the hashes, as the FAS uses them */
#define PAIRING_LABEL "opennds/12 pairing\n"
#define WRAP_SALT "opennds/12 enrol salt"
#define WRAP_INFO_LABEL "opennds/12 enrol wrap\n"
#define WRAP_AAD_LABEL "opennds/12 enrol\n"

/* The wrapped key is the router key as 64 hex characters */
#define WRAPPED_LEN 64

#define BACKOFF_FIRST 10
#define BACKOFF_MAX 600

int enrol_is_hex(const char *s, size_t len)
{
	size_t i;

	if (s == NULL || strlen(s) != len) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) {
			return 0;
		}
	}

	return 1;
}

/* Copy src into a field of the record, refusing anything that does not fit */
static int copy_field(char *dest, size_t dest_size, const char *src)
{
	if (strlen(src) >= dest_size) {
		return -1;
	}

	strcpy(dest, src);

	return 0;
}

/* One name='value' line of the record */
static int record_line(struct enrol_record *rec, char *line)
{
	char *eq;
	char *value;
	char *end;
	size_t len;

	len = strlen(line);

	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
		line[len - 1] = '\0';
		len--;
	}

	if (line[0] == '\0' || line[0] == '#') {
		return 0;
	}

	eq = strchr(line, '=');

	if (eq == NULL || eq[1] != '\'' || len < 3 || line[len - 1] != '\'') {
		return -1;
	}

	*eq = '\0';
	value = eq + 2;
	line[len - 1] = '\0';

	if (strcmp(line, "state") == 0) {
		return copy_field(rec->state, sizeof(rec->state), value);
	}

	if (strcmp(line, "gatewayhash") == 0) {
		return copy_field(rec->gatewayhash, sizeof(rec->gatewayhash), value);
	}

	if (strcmp(line, "request_id") == 0) {
		return copy_field(rec->request_id, sizeof(rec->request_id), value);
	}

	if (strcmp(line, "pubkey") == 0) {
		return copy_field(rec->pubkey, sizeof(rec->pubkey), value);
	}

	if (strcmp(line, "fas_nonce") == 0) {
		return copy_field(rec->fas_nonce, sizeof(rec->fas_nonce), value);
	}

	if (strcmp(line, "code") == 0) {
		return copy_field(rec->code, sizeof(rec->code), value);
	}

	if (strcmp(line, "changed") == 0) {
		rec->changed = strtol(value, &end, 10);
		return 0;
	}

	if (strcmp(line, "confirmed") == 0) {
		rec->confirmed = (strcmp(value, "1") == 0);
		return 0;
	}

	// Names from a later version are skipped
	return 0;
}

int enrol_record_read(const char *path, struct enrol_record *rec)
{
	FILE *fp;
	char line[256];
	int rc = 0;

	memset(rec, 0, sizeof(*rec));
	strcpy(rec->state, ENROL_STATE_NONE);
	fp = fopen(path, "r");

	if (fp == NULL) {
		if (errno == ENOENT) {
			return 0;
		}

		return -1;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (record_line(rec, line) != 0) {
			rc = -1;
		}
	}

	fclose(fp);

	if (rc != 0) {
		memset(rec, 0, sizeof(*rec));
		strcpy(rec->state, ENROL_STATE_NONE);
	}

	return rc;
}

/* Write text to path through path.tmp, mode 0600, so a power cut leaves the old file or the new one */
static int write_private(const char *path, const char *text)
{
	char tmp[512];
	size_t len;
	ssize_t written;
	int fd;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
		return -1;
	}

	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);

	if (fd < 0) {
		return -1;
	}

	len = strlen(text);
	written = write(fd, text, len);

	if (written != (ssize_t)len || fsync(fd) != 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}

	if (close(fd) != 0 || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}

	return 0;
}

int enrol_record_write(const char *path, const struct enrol_record *rec)
{
	char text[512];
	int len;

	len = snprintf(text, sizeof(text),
		"state='%s'\n"
		"gatewayhash='%s'\n"
		"request_id='%s'\n"
		"pubkey='%s'\n"
		"fas_nonce='%s'\n"
		"code='%s'\n"
		"changed='%ld'\n"
		"confirmed='%d'\n",
		rec->state, rec->gatewayhash, rec->request_id, rec->pubkey,
		rec->fas_nonce, rec->code, rec->changed, rec->confirmed);

	if (len < 0 || len >= (int)sizeof(text)) {
		return -1;
	}

	// None of the values may break the name='value' form
	if (strchr(rec->state, '\'') != NULL || strchr(rec->code, '\'') != NULL) {
		return -1;
	}

	return write_private(path, text);
}

int enrol_key_write(const char *path, const unsigned char secret[32])
{
	char text[66];
	int rc;

	crypto_hex(secret, 32, text);
	strcat(text, "\n");
	rc = write_private(path, text);
	crypto_wipe(text, sizeof(text));

	return rc;
}

int enrol_key_read(const char *path, unsigned char secret[32])
{
	FILE *fp;
	char text[80];
	size_t len;
	int rc = -1;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	if (fgets(text, sizeof(text), fp) != NULL) {
		len = strlen(text);

		if (len > 0 && text[len - 1] == '\n') {
			text[len - 1] = '\0';
		}

		if (enrol_is_hex(text, 64) && crypto_unhex(text, secret, 32) == 0) {
			rc = 0;
		}
	}

	fclose(fp);
	crypto_wipe(text, sizeof(text));

	return rc;
}

int enrol_pairing_code(const char *gatewayhash, const char *request_id, const char *pubkey, const char *fas_nonce,
	char out[ENROL_CODE_SIZE])
{
	char text[256];
	unsigned char d[CRYPTO_SHA256_LEN];
	unsigned long n;
	int len;

	out[0] = '\0';

	if (!enrol_is_hex(gatewayhash, 64) || !enrol_is_hex(request_id, 32) || !enrol_is_hex(pubkey, 64)
		|| !enrol_is_hex(fas_nonce, 32)) {
		return -1;
	}

	len = snprintf(text, sizeof(text), "%s%s\n%s\n%s\n%s", PAIRING_LABEL, gatewayhash, request_id, pubkey, fas_nonce);

	if (len < 0 || len >= (int)sizeof(text)) {
		return -1;
	}

	if (crypto_sha256(text, (size_t)len, d) != 0) {
		return -1;
	}

	// The first 4 bytes, most significant first, modulo 100000000
	n = ((unsigned long)d[0] << 24) | ((unsigned long)d[1] << 16) | ((unsigned long)d[2] << 8) | (unsigned long)d[3];
	n = n % 100000000UL;
	snprintf(out, ENROL_CODE_SIZE, "%04lu %04lu", n / 10000, n % 10000);

	return 0;
}

/* Append "name=value, " to out, url-encoding the value when encode is set */
static int add_pair(char *out, size_t out_size, const char *name, const char *value, int encode)
{
	char enc[1024];
	size_t used;
	int len;

	if (value == NULL) {
		value = "";
	}

	if (encode) {
		if (codec_url_encode(value, enc, sizeof(enc)) != 0) {
			return -1;
		}

		value = enc;
	}

	used = strlen(out);
	len = snprintf(out + used, out_size - used, "%s=%s, ", name, value);

	if (len < 0 || (size_t)len >= out_size - used) {
		return -1;
	}

	return 0;
}

/* The MAC without colons, lowercase */
static int plain_mac(const char *mac, char out[13])
{
	size_t i;
	size_t n = 0;

	for (i = 0; mac[i] != '\0'; i++) {
		if (mac[i] == ':') {
			continue;
		}

		if (n >= 12) {
			return -1;
		}

		if (mac[i] >= 'A' && mac[i] <= 'F') {
			out[n] = (char)(mac[i] - 'A' + 'a');
		} else {
			out[n] = mac[i];
		}

		n++;
	}

	out[n] = '\0';

	if (!enrol_is_hex(out, 12)) {
		return -1;
	}

	return 0;
}

int enrol_request_payload(const struct enrol_request_info *info, char *out, size_t out_size)
{
	char mac[13];
	char now[24];
	int rc = 0;

	if (out_size < 1) {
		return -1;
	}

	out[0] = '\0';

	if (!enrol_is_hex(info->request_id, 32) || !enrol_is_hex(info->pubkey, 64) || plain_mac(info->gatewaymac, mac) != 0) {
		return -1;
	}

	snprintf(now, sizeof(now), "%ld", info->time);

	rc |= add_pair(out, out_size, "request_id", info->request_id, 0);
	rc |= add_pair(out, out_size, "pubkey", info->pubkey, 0);
	rc |= add_pair(out, out_size, "gatewayname", info->gatewayname, 0);
	rc |= add_pair(out, out_size, "gatewaymac", mac, 0);
	rc |= add_pair(out, out_size, "gatewayaddress", info->gatewayaddress, 0);
	rc |= add_pair(out, out_size, "hostname", info->hostname, 1);
	rc |= add_pair(out, out_size, "model", info->model, 1);
	rc |= add_pair(out, out_size, "version", info->version, 1);
	rc |= add_pair(out, out_size, "time", now, 0);

	if (rc != 0 || strlen(out) > ENROL_PAYLOAD_MAX) {
		out[0] = '\0';
		return -1;
	}

	return 0;
}

int enrol_body(const char *action, const char *gatewayhash, const char *payload, const char *key,
	char *out, size_t out_size)
{
	char b64[((ENROL_PAYLOAD_MAX + 2) / 3) * 4 + 1];
	char b64_enc[sizeof(b64) * 3];
	char authmac[FASKEY_HEX_SIZE];
	int len;

	out[0] = '\0';

	if (!enrol_is_hex(gatewayhash, 64) || strlen(payload) > ENROL_PAYLOAD_MAX) {
		return -1;
	}

	if (codec_b64encode((const unsigned char *)payload, strlen(payload), b64, sizeof(b64)) != 0) {
		return -1;
	}

	if (codec_url_encode(b64, b64_enc, sizeof(b64_enc)) != 0) {
		return -1;
	}

	if (key == NULL) {
		len = snprintf(out, out_size, "enrol=%s&gatewayhash=%s&payload=%s", action, gatewayhash, b64_enc);
	} else {
		// The same signature as the v11 poll requests, over the base64 payload as sent
		if (faskey_sign_v11(key, action, gatewayhash, b64, authmac) != 0) {
			return -1;
		}

		len = snprintf(out, out_size, "enrol=%s&gatewayhash=%s&payload=%s&authmac=%s",
			action, gatewayhash, b64_enc, authmac);
	}

	if (len < 0 || (size_t)len >= out_size) {
		out[0] = '\0';
		return -1;
	}

	return 0;
}

/* Split text into words at single spaces. Returns the number of words, or -1 for too many. */
static int split_words(char *text, char *words[], int max)
{
	int n = 0;
	char *p = text;
	char *space;

	while (*p != '\0') {
		if (n >= max) {
			return -1;
		}

		words[n] = p;
		n++;
		space = strchr(p, ' ');

		if (space == NULL) {
			break;
		}

		*space = '\0';
		p = space + 1;
	}

	return n;
}

void enrol_parse_reply(const char *text, struct enrol_reply *reply)
{
	char line[512];
	char *words[6];
	char *end;
	size_t len;
	int n;

	memset(reply, 0, sizeof(*reply));
	reply->kind = ENROL_REPLY_BAD;

	if (text == NULL || strlen(text) >= sizeof(line)) {
		return;
	}

	strcpy(line, text);
	len = strlen(line);

	// One line: a trailing newline (or CR LF) is allowed
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
		line[len - 1] = '\0';
		len--;
	}

	if (strchr(line, '\n') != NULL || strchr(line, '\r') != NULL) {
		return;
	}

	n = split_words(line, words, 6);

	if (n <= 0) {
		return;
	}

	if (n == 1 && strcmp(words[0], "pending") == 0) {
		reply->kind = ENROL_REPLY_PENDING;
	} else if (n == 1 && strcmp(words[0], "rejected") == 0) {
		reply->kind = ENROL_REPLY_REJECTED;
	} else if (n == 1 && strcmp(words[0], "unknown") == 0) {
		reply->kind = ENROL_REPLY_UNKNOWN;
	} else if (n == 1 && strcmp(words[0], "ack") == 0) {
		reply->kind = ENROL_REPLY_ACK;
	} else if (n == 1 && strcmp(words[0], "invalid") == 0) {
		reply->kind = ENROL_REPLY_INVALID;
	} else if (n == 2 && strcmp(words[0], "received") == 0 && enrol_is_hex(words[1], 32)) {
		reply->kind = ENROL_REPLY_RECEIVED;
		strcpy(reply->fas_nonce, words[1]);
	} else if (n == 2 && strcmp(words[0], "busy") == 0) {
		reply->busy_seconds = strtol(words[1], &end, 10);

		if (end != words[1] && *end == '\0' && reply->busy_seconds >= 0) {
			reply->kind = ENROL_REPLY_BUSY;

			if (reply->busy_seconds > ENROL_BUSY_MAX) {
				reply->busy_seconds = ENROL_BUSY_MAX;
			}
		}
	} else if (n == 2 && enrol_is_hex(words[1], 64)
		&& (strcmp(words[0], "ok") == 0 || strcmp(words[0], "disabled") == 0 || strcmp(words[0], "unknown") == 0)) {
		// A signed status reply. "unknown" alone is the poll reply above.
		if (strcmp(words[0], "ok") == 0) {
			reply->kind = ENROL_REPLY_OK;
		} else if (strcmp(words[0], "disabled") == 0) {
			reply->kind = ENROL_REPLY_DISABLED;
		} else {
			reply->kind = ENROL_REPLY_UNKNOWN;
		}

		strcpy(reply->sig, words[1]);
	} else if (n == 5 && strcmp(words[0], "approved") == 0 && enrol_is_hex(words[1], 64) && enrol_is_hex(words[2], 24)
		&& enrol_is_hex(words[3], 128) && enrol_is_hex(words[4], 32)) {
		reply->kind = ENROL_REPLY_APPROVED;
		strcpy(reply->eph_pub, words[1]);
		strcpy(reply->iv, words[2]);
		strcpy(reply->ciphertext, words[3]);
		strcpy(reply->tag, words[4]);
	}
}

int enrol_unwrap(const unsigned char secret[32], const char *pubkey, const struct enrol_reply *reply,
	const char *gatewayhash, const char *request_id, char key_out[ENROL_HASH_SIZE])
{
	unsigned char eph_pub[CRYPTO_X25519_LEN];
	unsigned char shared[CRYPTO_X25519_LEN];
	unsigned char prk[CRYPTO_SHA256_LEN];
	unsigned char wrap_key[CRYPTO_AES256_KEY_LEN];
	unsigned char iv[12];
	unsigned char ct[WRAPPED_LEN];
	unsigned char tag[CRYPTO_GCM_TAG_LEN];
	unsigned char plain[WRAPPED_LEN + 1];
	char info[512];
	char aad[256];
	int info_len;
	int aad_len;
	int rc = -1;

	key_out[0] = '\0';

	if (reply->kind != ENROL_REPLY_APPROVED || !enrol_is_hex(pubkey, 64) || !enrol_is_hex(gatewayhash, 64)
		|| !enrol_is_hex(request_id, 32)) {
		return -1;
	}

	if (crypto_unhex(reply->eph_pub, eph_pub, sizeof(eph_pub)) != 0
		|| crypto_unhex(reply->iv, iv, sizeof(iv)) != 0
		|| crypto_unhex(reply->ciphertext, ct, sizeof(ct)) != 0
		|| crypto_unhex(reply->tag, tag, sizeof(tag)) != 0) {
		return -1;
	}

	info_len = snprintf(info, sizeof(info), "%s%s\n%s\n%s\n%s", WRAP_INFO_LABEL, gatewayhash, request_id, reply->eph_pub, pubkey);
	aad_len = snprintf(aad, sizeof(aad), "%s%s\n%s", WRAP_AAD_LABEL, gatewayhash, request_id);

	if (info_len < 0 || info_len >= (int)sizeof(info) || aad_len < 0 || aad_len >= (int)sizeof(aad)) {
		return -1;
	}

	if (crypto_x25519_shared(secret, eph_pub, shared) != 0) {
		goto done;
	}

	if (crypto_hkdf_extract(WRAP_SALT, strlen(WRAP_SALT), shared, sizeof(shared), prk) != 0) {
		goto done;
	}

	if (crypto_hkdf_expand(prk, info, (size_t)info_len, wrap_key, sizeof(wrap_key)) != 0) {
		goto done;
	}

	if (crypto_aes256_gcm_decrypt(wrap_key, iv, sizeof(iv), aad, (size_t)aad_len, ct, sizeof(ct), tag, plain) != 0) {
		goto done;
	}

	plain[WRAPPED_LEN] = '\0';

	if (!enrol_is_hex((const char *)plain, WRAPPED_LEN)) {
		goto done;
	}

	memcpy(key_out, plain, WRAPPED_LEN + 1);
	rc = 0;

done:
	crypto_wipe(shared, sizeof(shared));
	crypto_wipe(prk, sizeof(prk));
	crypto_wipe(wrap_key, sizeof(wrap_key));
	crypto_wipe(plain, sizeof(plain));

	return rc;
}

/* Compare two strings without stopping at the first difference */
static int same_text(const char *a, const char *b)
{
	size_t len;
	size_t i;
	unsigned char diff = 0;

	len = strlen(a);

	if (len != strlen(b)) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		diff |= (unsigned char)(a[i] ^ b[i]);
	}

	return diff == 0;
}

int enrol_status_sig_ok(const char *key, const char *word, const char *gatewayhash, const char *nonce, const char *sig)
{
	char text[256];
	char mac[CRYPTO_SHA256_HEX_SIZE];
	int len;
	int ok;

	if (key == NULL || !enrol_is_hex(sig, 64)) {
		return 0;
	}

	len = snprintf(text, sizeof(text), "%s\n%s\n%s", word, gatewayhash, nonce);

	if (len < 0 || len >= (int)sizeof(text)) {
		return 0;
	}

	if (crypto_hmac_sha256_hex(key, text, mac) != 0) {
		return 0;
	}

	ok = same_text(mac, sig);
	crypto_wipe(mac, sizeof(mac));

	return ok;
}

int enrol_poll_disabled(const char *reply, const char *key, const char *gatewayhash)
{
	char text[128];
	char sig[ENROL_HASH_SIZE];
	char mac[CRYPTO_SHA256_HEX_SIZE];
	size_t len;
	int ok;

	if (reply == NULL || key == NULL || strncmp(reply, "disabled ", 9) != 0) {
		return 0;
	}

	len = strlen(reply + 9);

	// The sig, maybe with a newline after it
	if (len < 64 || len > 66) {
		return 0;
	}

	memcpy(sig, reply + 9, 64);
	sig[64] = '\0';

	if (!enrol_is_hex(sig, 64) || strspn(reply + 9 + 64, "\r\n") != len - 64) {
		return 0;
	}

	snprintf(text, sizeof(text), "disabled\n%s", gatewayhash);

	if (crypto_hmac_sha256_hex(key, text, mac) != 0) {
		return 0;
	}

	ok = same_text(mac, sig);
	crypto_wipe(mac, sizeof(mac));

	return ok;
}

long enrol_backoff(int failures, unsigned int random)
{
	long seconds = BACKOFF_FIRST;
	int i;

	for (i = 1; i < failures && seconds < BACKOFF_MAX; i++) {
		seconds = seconds * 2;
	}

	if (seconds > BACKOFF_MAX) {
		seconds = BACKOFF_MAX;
	}

	// Up to 20 % more, from the random number
	seconds = seconds + (seconds * (long)(random % 65536)) / (65536L * 5);

	return seconds;
}
