/* SPDX-License-Identifier: GPL-2.0-or-later */

/* Tests for src/lib/enrol.c, against the vectors made by the FAS PHP code */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test_common.h"
#include "lib/codec.h"
#include "lib/crypto.h"
#include "lib/enrol.h"
#include "vectors/enrol_vectors.h"

static void test_router_keys(void)
{
	const struct enrol_routerkey_vector *v;
	unsigned char ikm[32];
	unsigned char prk[32];
	unsigned char key[32];
	char hex[65];
	char info[128];
	char what[96];
	int i = 0;

	/* The router never derives keys; this shows that the FAS derivation is the one in the design note */
	for (v = routerkey_vectors; v->master != NULL; v++) {
		i++;
		crypto_pbkdf2_sha256(v->master, strlen(v->master), "opennds/12 faskey pbkdf2", 24, 50000, ikm, sizeof(ikm));
		crypto_hex(ikm, sizeof(ikm), hex);
		snprintf(what, sizeof(what), "router key vector %d: ikm", i);
		check(strcmp(hex, v->ikm) == 0, what);

		snprintf(info, sizeof(info), "opennds/12 fas %s:%d", v->gatewayhash, v->generation);
		crypto_hkdf_extract("opennds/12 faskey salt", 22, ikm, sizeof(ikm), prk);
		crypto_hkdf_expand(prk, info, strlen(info), key, sizeof(key));
		crypto_hex(key, sizeof(key), hex);
		snprintf(what, sizeof(what), "router key vector %d: key with generation %d", i, v->generation);
		check(strcmp(hex, v->key) == 0, what);
	}
}

static void test_wrap(void)
{
	const struct enrol_wrap_vector *v;
	struct enrol_reply reply;
	unsigned char sk[32];
	unsigned char pk[32];
	char hex[65];
	char gwhash[65];
	char key[ENROL_HASH_SIZE];
	char changed[512];
	char what[96];
	int i = 0;

	for (v = wrap_vectors; v->gatewayname != NULL; v++) {
		i++;
		crypto_sha256_hex(v->gatewayname, gwhash);
		snprintf(what, sizeof(what), "wrap vector %d: gateway hash of the gateway name", i);
		check(strcmp(gwhash, v->gatewayhash) == 0, what);

		crypto_unhex(v->router_sk, sk, sizeof(sk));
		memset(pk, 0, sizeof(pk));
		pk[0] = 9;
		crypto_x25519(sk, pk, pk);
		crypto_hex(pk, sizeof(pk), hex);
		snprintf(what, sizeof(what), "wrap vector %d: router public key", i);
		check(strcmp(hex, v->router_pk) == 0, what);

		enrol_parse_reply(v->reply, &reply);
		snprintf(what, sizeof(what), "wrap vector %d: the reply is approved", i);
		check(reply.kind == ENROL_REPLY_APPROVED, what);

		snprintf(what, sizeof(what), "wrap vector %d: unwraps to the router key", i);
		check(enrol_unwrap(sk, v->router_pk, &reply, v->gatewayhash, v->request_id, key) == 0
			&& strcmp(key, v->router_key) == 0, what);

		/* Anything changed must be refused */
		snprintf(what, sizeof(what), "wrap vector %d: another request id is refused", i);
		check(enrol_unwrap(sk, v->router_pk, &reply, v->gatewayhash, "00000000000000000000000000000000", key) != 0
			&& key[0] == '\0', what);

		snprintf(changed, sizeof(changed), "%s", v->reply);
		changed[strlen(changed) - 1] = (changed[strlen(changed) - 1] == '0') ? '1' : '0';
		enrol_parse_reply(changed, &reply);
		snprintf(what, sizeof(what), "wrap vector %d: a changed tag is refused", i);
		check(enrol_unwrap(sk, v->router_pk, &reply, v->gatewayhash, v->request_id, key) != 0, what);

		enrol_parse_reply(v->reply, &reply);
		sk[5] ^= 0x40;
		snprintf(what, sizeof(what), "wrap vector %d: another secret key is refused", i);
		check(enrol_unwrap(sk, v->router_pk, &reply, v->gatewayhash, v->request_id, key) != 0, what);
		crypto_wipe(sk, sizeof(sk));
	}
}

static void test_pairing(void)
{
	const struct enrol_pairing_vector *v;
	char code[ENROL_CODE_SIZE];
	char what[96];
	int i = 0;

	for (v = pairing_vectors; v->gatewayhash != NULL; v++) {
		i++;
		snprintf(what, sizeof(what), "pairing vector %d: %s", i, v->code);
		check(enrol_pairing_code(v->gatewayhash, v->request_id, v->pubkey, v->fas_nonce, code) == 0
			&& strcmp(code, v->code) == 0, what);
	}

	check(enrol_pairing_code("xyz", "00000000000000000000000000000000",
		"0000000000000000000000000000000000000000000000000000000000000000",
		"00000000000000000000000000000000", code) != 0, "pairing code refuses a bad gateway hash");
}

static void test_authmac(void)
{
	const struct enrol_authmac_vector *v;
	unsigned char payload[512];
	size_t payload_len;
	char text[513];
	char body[2048];
	char expect[2048];
	char b64_enc[512];
	char what[96];
	int i = 0;

	for (v = authmac_vectors; v->key != NULL; v++) {
		i++;
		codec_b64decode(v->payload, payload, sizeof(payload) - 1, &payload_len);
		memcpy(text, payload, payload_len);
		text[payload_len] = '\0';
		codec_url_encode(v->payload, b64_enc, sizeof(b64_enc));
		snprintf(expect, sizeof(expect), "enrol=%s&gatewayhash=%s&payload=%s&authmac=%s", v->action, v->gatewayhash, b64_enc, v->mac);

		snprintf(what, sizeof(what), "authmac vector %d (%s): the signed body matches", i, v->action);
		check(enrol_body(v->action, v->gatewayhash, text, v->key, body, sizeof(body)) == 0 && strcmp(body, expect) == 0, what);
	}

	check(enrol_body("poll", authmac_vectors[0].gatewayhash, "request_id=23b1f79cdeac96106f66cad18d9c3f10, ", NULL, body, sizeof(body)) == 0
		&& strcmp(body, "enrol=poll&gatewayhash=5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490"
			"&payload=cmVxdWVzdF9pZD0yM2IxZjc5Y2RlYWM5NjEwNmY2NmNhZDE4ZDljM2YxMCwg") == 0,
		"an unsigned poll body has no authmac");
	check(enrol_body("poll", "abc", "x", NULL, body, sizeof(body)) != 0, "a body refuses a bad gateway hash");
	check(enrol_body("poll", authmac_vectors[0].gatewayhash, "request_id=x, ", NULL, body, 20) != 0, "a body refuses a short buffer");
}

static void test_status(void)
{
	const struct enrol_status_vector *sv;
	const struct enrol_disabled_vector *dv;
	struct enrol_reply reply;
	char line[160];
	char what[96];
	int i = 0;

	for (sv = status_vectors; sv->key != NULL; sv++) {
		i++;
		snprintf(line, sizeof(line), "%s %s\n", sv->word, sv->sig);
		enrol_parse_reply(line, &reply);

		snprintf(what, sizeof(what), "status vector %d (%s): parsed", i, sv->word);

		if (strcmp(sv->word, "ok") == 0) {
			check(reply.kind == ENROL_REPLY_OK, what);
		} else if (strcmp(sv->word, "disabled") == 0) {
			check(reply.kind == ENROL_REPLY_DISABLED, what);
		} else {
			check(reply.kind == ENROL_REPLY_UNKNOWN && reply.sig[0] != '\0', what);
		}

		snprintf(what, sizeof(what), "status vector %d (%s): the sig is right", i, sv->word);
		check(enrol_status_sig_ok(sv->key, sv->word, sv->gatewayhash, sv->nonce, reply.sig), what);

		snprintf(what, sizeof(what), "status vector %d (%s): another nonce is refused", i, sv->word);
		check(!enrol_status_sig_ok(sv->key, sv->word, sv->gatewayhash, "00000000000000000000000000000000", reply.sig), what);

		snprintf(what, sizeof(what), "status vector %d (%s): another word is refused", i, sv->word);
		check(!enrol_status_sig_ok(sv->key, strcmp(sv->word, "ok") == 0 ? "disabled" : "ok", sv->gatewayhash, sv->nonce, reply.sig), what);
	}

	i = 0;

	for (dv = disabled_vectors; dv->key != NULL; dv++) {
		i++;
		snprintf(line, sizeof(line), "disabled %s", dv->sig);
		snprintf(what, sizeof(what), "disabled vector %d: the poll reply is a signed disabled", i);
		check(enrol_poll_disabled(line, dv->key, dv->gatewayhash), what);

		snprintf(line, sizeof(line), "disabled %s\r\n", dv->sig);
		snprintf(what, sizeof(what), "disabled vector %d: with a line end", i);
		check(enrol_poll_disabled(line, dv->key, dv->gatewayhash), what);

		snprintf(what, sizeof(what), "disabled vector %d: another key is refused", i);
		check(!enrol_poll_disabled(line, disabled_vectors[(i % 3)].key, dv->gatewayhash), what);
	}

	check(!enrol_poll_disabled("* 1234", disabled_vectors[0].key, disabled_vectors[0].gatewayhash), "an auth list is not disabled");
	check(!enrol_poll_disabled("disabled", disabled_vectors[0].key, disabled_vectors[0].gatewayhash), "disabled without a sig is refused");
}

static void test_replies(void)
{
	struct enrol_reply r;

	enrol_parse_reply("received 0123456789abcdef0123456789abcdef", &r);
	check(r.kind == ENROL_REPLY_RECEIVED && strcmp(r.fas_nonce, "0123456789abcdef0123456789abcdef") == 0, "received with a nonce");
	enrol_parse_reply("received 0123", &r);
	check(r.kind == ENROL_REPLY_BAD, "received with a short nonce is bad");
	enrol_parse_reply("pending\n", &r);
	check(r.kind == ENROL_REPLY_PENDING, "pending");
	enrol_parse_reply("rejected", &r);
	check(r.kind == ENROL_REPLY_REJECTED, "rejected");
	enrol_parse_reply("unknown", &r);
	check(r.kind == ENROL_REPLY_UNKNOWN && r.sig[0] == '\0', "unknown, unsigned");
	enrol_parse_reply("ack", &r);
	check(r.kind == ENROL_REPLY_ACK, "ack");
	enrol_parse_reply("invalid", &r);
	check(r.kind == ENROL_REPLY_INVALID, "invalid");
	enrol_parse_reply("busy 30", &r);
	check(r.kind == ENROL_REPLY_BUSY && r.busy_seconds == 30, "busy 30");
	enrol_parse_reply("busy 99999", &r);
	check(r.kind == ENROL_REPLY_BUSY && r.busy_seconds == ENROL_BUSY_MAX, "busy is at most an hour");
	enrol_parse_reply("busy x", &r);
	check(r.kind == ENROL_REPLY_BAD, "busy without a number is bad");
	enrol_parse_reply("busy -5", &r);
	check(r.kind == ENROL_REPLY_BAD, "a negative busy is bad");
	enrol_parse_reply("ok", &r);
	check(r.kind == ENROL_REPLY_BAD, "ok without a sig is bad");
	enrol_parse_reply("pending  ", &r);
	check(r.kind == ENROL_REPLY_BAD, "extra spaces are bad");
	enrol_parse_reply("pending\nack", &r);
	check(r.kind == ENROL_REPLY_BAD, "two lines are bad");
	enrol_parse_reply("<html>error</html>", &r);
	check(r.kind == ENROL_REPLY_BAD, "a web page is bad");
	enrol_parse_reply("", &r);
	check(r.kind == ENROL_REPLY_BAD, "an empty reply is bad");
	enrol_parse_reply("approved 00 11 22 33", &r);
	check(r.kind == ENROL_REPLY_BAD, "approved with short values is bad");
}

static void test_payload(void)
{
	struct enrol_request_info info;
	char out[1024];

	memset(&info, 0, sizeof(info));
	info.request_id = "8f1c0000000000000000000000000e0a2";
	info.pubkey = "3b6a00000000000000000000000000000000000000000000000000000000091fe";
	info.gatewayname = "Cafe%20Test%20Node%3a020000005001%20";
	info.gatewaymac = "02:00:00:00:50:01";
	info.gatewayaddress = "192.168.50.1:2050";
	info.hostname = "OpenWrt";
	info.model = "GL.iNet GL-MT3000";
	info.version = "12.0.0";
	info.time = 1796008045;
	check(enrol_request_payload(&info, out, sizeof(out)) != 0, "a payload refuses a bad request id");

	info.request_id = "8f1c00000000000000000000000e0a20";
	info.pubkey = "3b6a000000000000000000000000000000000000000000000000000000091fe0";
	check(enrol_request_payload(&info, out, sizeof(out)) == 0, "a request payload is made");
	check(strcmp(out, "request_id=8f1c00000000000000000000000e0a20, "
		"pubkey=3b6a000000000000000000000000000000000000000000000000000000091fe0, "
		"gatewayname=Cafe%20Test%20Node%3a020000005001%20, gatewaymac=020000005001, "
		"gatewayaddress=192.168.50.1:2050, hostname=OpenWrt, model=GL.iNet%20GL-MT3000, "
		"version=12.0.0, time=1796008045, ") == 0, "the request payload is as the design note shows");

	info.model = NULL;
	check(enrol_request_payload(&info, out, sizeof(out)) == 0 && strstr(out, "model=, ") != NULL, "no model gives an empty value");
	info.gatewaymac = "02:00:00:00:50";
	check(enrol_request_payload(&info, out, sizeof(out)) != 0, "a payload refuses a short MAC");
	info.gatewaymac = "02:00:00:00:50:01";
	check(enrol_request_payload(&info, out, 50) != 0, "a payload refuses a short buffer");
}

static void test_files(void)
{
	char dir[] = "/tmp/test_enrol.XXXXXX";
	char path[128];
	char keypath[128];
	struct enrol_record rec;
	struct enrol_record back;
	struct stat st;
	unsigned char sk[32];
	unsigned char sk2[32];
	FILE *fp;

	check(mkdtemp(dir) != NULL, "temporary folder");
	snprintf(path, sizeof(path), "%s/enrol", dir);
	snprintf(keypath, sizeof(keypath), "%s/enrol.key", dir);

	check(enrol_record_read(path, &rec) == 0 && strcmp(rec.state, ENROL_STATE_NONE) == 0, "no record is state none");

	memset(&rec, 0, sizeof(rec));
	strcpy(rec.state, ENROL_STATE_WAITING);
	strcpy(rec.gatewayhash, "5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490");
	strcpy(rec.request_id, "23b1f79cdeac96106f66cad18d9c3f10");
	strcpy(rec.pubkey, "842841ed0383dfc174d6816236492b73103d7f1dd45e16e2b3c4a5fe68f7d254");
	strcpy(rec.fas_nonce, "0123456789abcdef0123456789abcdef");
	strcpy(rec.code, "1234 5678");
	rec.changed = 1796008045;
	rec.confirmed = 1;
	check(enrol_record_write(path, &rec) == 0, "the record is written");
	check(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600, "the record is mode 0600");
	check(enrol_record_read(path, &back) == 0 && memcmp(&rec, &back, sizeof(rec)) == 0, "the record reads back the same");

	fp = fopen(path, "a");
	fputs("future='x'\n", fp);
	fclose(fp);
	check(enrol_record_read(path, &back) == 0 && strcmp(back.state, ENROL_STATE_WAITING) == 0, "unknown names are skipped");

	fp = fopen(path, "a");
	fputs("state=waiting\n", fp);
	fclose(fp);
	check(enrol_record_read(path, &back) != 0 && strcmp(back.state, ENROL_STATE_NONE) == 0, "a bad line gives state none");

	crypto_random(sk, sizeof(sk));
	check(enrol_key_write(keypath, sk) == 0, "the key is written");
	check(stat(keypath, &st) == 0 && (st.st_mode & 0777) == 0600, "the key file is mode 0600");
	check(enrol_key_read(keypath, sk2) == 0 && memcmp(sk, sk2, sizeof(sk)) == 0, "the key reads back the same");

	unlink(path);
	unlink(keypath);
	check(enrol_key_read(keypath, sk2) != 0, "no key file is an error");
	rmdir(dir);
}

static void test_backoff(void)
{
	check(enrol_backoff(1, 0) == 10, "first retry after 10 s");
	check(enrol_backoff(2, 0) == 20, "then 20 s");
	check(enrol_backoff(3, 0) == 40, "then 40 s");
	check(enrol_backoff(7, 0) == 600, "at most 600 s");
	check(enrol_backoff(50, 0) == 600, "still 600 s after many failures");
	check(enrol_backoff(1, 65535) == 11, "up to 20 % more (10 s)");
	check(enrol_backoff(9, 65535) == 719, "up to 20 % more (600 s)");
}

int main(void)
{
	check(crypto_init() == 0, "crypto_init");

	test_router_keys();
	test_wrap();
	test_pairing();
	test_authmac();
	test_status();
	test_replies();
	test_payload();
	test_files();
	test_backoff();

	return finish("enrol");
}
