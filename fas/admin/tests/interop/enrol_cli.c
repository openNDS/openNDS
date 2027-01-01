/* SPDX-License-Identifier: GPL-2.0-or-later
 * Interop harness: the router side of FAS enrolment, made only of the
 * openNDS router library (src/lib/enrol.c, commit 229f83c), driven from
 * run-interop.php against this FAS under php -S. It does what the
 * router's FAS thread does, one step per call, keeping its state in a
 * folder (the record and the X25519 key, as on the router).
 *
 *   enrol_cli <dir> new <gatewayname_enc> <mac> <address> <hostname> <model> <version>
 *   enrol_cli <dir> body <action>        request | poll | confirm | status (status also writes nonce)
 *   enrol_cli <dir> reply <action> <text> handle a reply; prints what the router would do
 *   enrol_cli <dir> code                 the pairing code, as on the waiting page
 *   enrol_cli <dir> pollcheck <text>     a level 3/4 poll reply: "disabled ok" if signed right
 *   enrol_cli <dir> key                  the router key (as option faskey)
 *
 * Build: see run-interop.sh (needs an openNDS source tree at 229f83c or later).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "crypto.h"
#include "enrol.h"

static char rec_path[512], key_path[512], faskey_path[512], nonce_path[512];

static int read_line(const char *path, char *out, size_t size)
{
	FILE *fp = fopen(path, "r");
	if (fp == NULL || fgets(out, (int)size, fp) == NULL) {
		if (fp) fclose(fp);
		return -1;
	}
	fclose(fp);
	out[strcspn(out, "\r\n")] = '\0';
	return 0;
}

static int write_line(const char *path, const char *s)
{
	FILE *fp = fopen(path, "w");
	if (fp == NULL) return -1;
	fprintf(fp, "%s\n", s);
	return fclose(fp);
}

int main(int argc, char **argv)
{
	struct enrol_record rec;
	struct enrol_reply rp;
	char body[16384], payload[ENROL_PAYLOAD_MAX + 1], key[ENROL_HASH_SIZE], nonce[ENROL_ID_SIZE];
	unsigned char sk[32], pk[32], rnd[16];

	if (argc < 3) return 2;
	snprintf(rec_path, sizeof rec_path, "%s/enrol", argv[1]);
	snprintf(key_path, sizeof key_path, "%s/enrol.key", argv[1]);
	snprintf(faskey_path, sizeof faskey_path, "%s/faskey", argv[1]);
	snprintf(nonce_path, sizeof nonce_path, "%s/nonce", argv[1]);
	if (crypto_init() != 0) return 3;
	memset(&rec, 0, sizeof rec);
	if (enrol_record_read(rec_path, &rec) != 0) { fprintf(stderr, "bad record\n"); return 3; }
	const char *cmd = argv[2];

	if (strcmp(cmd, "new") == 0 && argc == 9) {
		/* A new request: key pair, request id, gateway hash = sha256(name as sent) */
		if (crypto_x25519_keypair(sk, pk) != 0 || crypto_random(rnd, sizeof rnd) != 0) return 3;
		memset(&rec, 0, sizeof rec);
		strcpy(rec.state, ENROL_STATE_WAITING);
		crypto_sha256_hex(argv[3], rec.gatewayhash);
		crypto_hex(rnd, 16, rec.request_id);
		crypto_hex(pk, 32, rec.pubkey);
		rec.changed = (long)time(NULL);
		if (enrol_key_write(key_path, sk) != 0 || enrol_record_write(rec_path, &rec) != 0) return 3;
		struct enrol_request_info info = { rec.request_id, rec.pubkey, argv[3], argv[4], argv[5], argv[6], argv[7], argv[8], (long)time(NULL) };
		if (enrol_request_payload(&info, payload, sizeof payload) != 0) return 4;
		if (write_line(nonce_path, payload) != 0) return 3;   /* keep the request payload for "body request" */
		printf("%s\n", rec.gatewayhash);
		return 0;
	}
	if (strcmp(cmd, "body") == 0 && argc == 4) {
		const char *a = argv[3];
		const char *k = NULL;
		if (strcmp(a, "request") == 0) {
			if (read_line(nonce_path, payload, sizeof payload) != 0) return 3;
		} else if (strcmp(a, "poll") == 0) {
			snprintf(payload, sizeof payload, "request_id=%s, ", rec.request_id);
		} else if (strcmp(a, "confirm") == 0) {
			snprintf(payload, sizeof payload, "request_id=%s, time=%ld, ", rec.request_id, (long)time(NULL));
			if (read_line(faskey_path, key, sizeof key) != 0) return 3;
			k = key;
		} else if (strcmp(a, "status") == 0) {
			if (crypto_random(rnd, sizeof rnd) != 0) return 3;
			crypto_hex(rnd, 16, nonce);
			write_line(nonce_path, nonce);
			snprintf(payload, sizeof payload, "nonce=%s, time=%ld, version=12.0.0, ", nonce, (long)time(NULL));
			if (read_line(faskey_path, key, sizeof key) != 0) return 3;
			k = key;
		} else {
			return 2;
		}
		if (enrol_body(a, rec.gatewayhash, payload, k, body, sizeof body) != 0) return 4;
		printf("%s\n", body);
		return 0;
	}
	if (strcmp(cmd, "reply") == 0 && argc == 5) {
		enrol_parse_reply(argv[4], &rp);
		switch (rp.kind) {
		case ENROL_REPLY_RECEIVED:
			strcpy(rec.fas_nonce, rp.fas_nonce);
			if (enrol_pairing_code(rec.gatewayhash, rec.request_id, rec.pubkey, rec.fas_nonce, rec.code) != 0) return 4;
			enrol_record_write(rec_path, &rec);
			printf("received code=%s\n", rec.code);
			return 0;
		case ENROL_REPLY_PENDING: printf("pending\n"); return 0;
		case ENROL_REPLY_REJECTED: printf("rejected\n"); return 0;
		case ENROL_REPLY_BUSY: printf("busy %ld\n", rp.busy_seconds); return 0;
		case ENROL_REPLY_ACK: printf("ack\n"); return 0;
		case ENROL_REPLY_INVALID: printf("invalid\n"); return 0;
		case ENROL_REPLY_APPROVED:
			if (enrol_key_read(key_path, sk) != 0) return 3;
			if (enrol_unwrap(sk, rec.pubkey, &rp, rec.gatewayhash, rec.request_id, key) != 0) {
				printf("approved UNWRAP-FAILED\n");
				return 5;
			}
			crypto_wipe(sk, sizeof sk);
			write_line(faskey_path, key);
			strcpy(rec.state, ENROL_STATE_WORKING);
			enrol_record_write(rec_path, &rec);
			printf("approved key=%s\n", key);
			return 0;
		case ENROL_REPLY_OK:
		case ENROL_REPLY_DISABLED:
		case ENROL_REPLY_UNKNOWN: {
			const char *w = rp.kind == ENROL_REPLY_OK ? "ok" : rp.kind == ENROL_REPLY_DISABLED ? "disabled" : "unknown";
			if (rp.sig[0] == '\0') { printf("%s unsigned\n", w); return 0; }
			if (read_line(faskey_path, key, sizeof key) != 0 || read_line(nonce_path, nonce, sizeof nonce) != 0) return 3;
			printf("%s %s\n", w, enrol_status_sig_ok(key, w, rec.gatewayhash, nonce, rp.sig) ? "signed-ok" : "BAD-SIG");
			return 0;
		}
		default:
			printf("BAD-REPLY\n");
			return 5;
		}
	}
	if (strcmp(cmd, "code") == 0) {
		printf("Pairing code: %s\n", rec.code);
		return 0;
	}
	if (strcmp(cmd, "pollcheck") == 0 && argc == 4) {
		if (read_line(faskey_path, key, sizeof key) != 0) return 3;
		printf("%s\n", enrol_poll_disabled(argv[3], key, rec.gatewayhash) ? "disabled signed-ok" : "not-disabled");
		return 0;
	}
	if (strcmp(cmd, "key") == 0) {
		if (read_line(faskey_path, key, sizeof key) != 0) return 3;
		printf("%s\n", key);
		return 0;
	}
	return 2;
}
