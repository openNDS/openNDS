/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file enrol.h
    @brief FAS enrolment: the record, the requests, the replies and the key unwrap
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    With fas_enrol, the router asks the FAS to join, an operator approves
    it on the FAS admin page, and the router picks up its FAS key, wrapped
    for an X25519 key pair it made for the request. The exchange is
    described in docs/source/fas_api.rst and notes/v12-fas-enrolment-design.md.

    These functions do no networking and keep no state, so they can be
    tested on the build host. The enrolment steps run in the FAS thread
    (src/enrol.c), because only one thread may make HTTP requests.
*/

#ifndef _NDS_ENROL_H_
#define _NDS_ENROL_H_

#include <stddef.h>

/* The record and the request's private key, in /etc so they survive a reboot */
#ifndef ENROL_DIR
#define ENROL_DIR "/etc/opennds"
#endif

#ifndef ENROL_RECORD_PATH
#define ENROL_RECORD_PATH "/etc/opennds/enrol"
#endif

#ifndef ENROL_KEY_PATH
#define ENROL_KEY_PATH "/etc/opennds/enrol.key"
#endif

/* Sizes of the hex values, with the terminating zero */
#define ENROL_HASH_SIZE 65
#define ENROL_ID_SIZE 33
#define ENROL_IV_SIZE 25
#define ENROL_CT_SIZE 129
#define ENROL_TAG_SIZE 33

/* A pairing code, shown as "1234 5678" */
#define ENROL_CODE_SIZE 10

/* The longest payload the FAS accepts, before base64 */
#define ENROL_PAYLOAD_MAX 4096

/* The longest busy wait honoured, in seconds */
#define ENROL_BUSY_MAX 3600

/* The states kept in the record */
#define ENROL_STATE_NONE "none"
#define ENROL_STATE_WAITING "waiting"
#define ENROL_STATE_WORKING "working"
#define ENROL_STATE_DISABLED "disabled"
#define ENROL_STATE_REJECTED "rejected"

/** @brief The enrolment record, /etc/opennds/enrol. No secrets are kept in it. */
struct enrol_record {
	char state[16];
	char gatewayhash[ENROL_HASH_SIZE];
	char request_id[ENROL_ID_SIZE];
	char pubkey[ENROL_HASH_SIZE];
	char fas_nonce[ENROL_ID_SIZE];
	char code[ENROL_CODE_SIZE];
	long changed;
	int confirmed;
};

/** @brief What a reply from the FAS said */
enum enrol_reply_kind {
	ENROL_REPLY_BAD = 0,
	ENROL_REPLY_RECEIVED,
	ENROL_REPLY_PENDING,
	ENROL_REPLY_APPROVED,
	ENROL_REPLY_REJECTED,
	ENROL_REPLY_UNKNOWN,
	ENROL_REPLY_BUSY,
	ENROL_REPLY_ACK,
	ENROL_REPLY_INVALID,
	ENROL_REPLY_OK,
	ENROL_REPLY_DISABLED
};

/** @brief A reply split into its parts. Which parts are set depends on the kind. */
struct enrol_reply {
	enum enrol_reply_kind kind;
	char fas_nonce[ENROL_ID_SIZE];
	long busy_seconds;
	char eph_pub[ENROL_HASH_SIZE];
	char iv[ENROL_IV_SIZE];
	char ciphertext[ENROL_CT_SIZE];
	char tag[ENROL_TAG_SIZE];
	char sig[ENROL_HASH_SIZE];
};

/** @brief What the router sends in its join request */
struct enrol_request_info {
	const char *request_id;
	const char *pubkey;
	const char *gatewayname;	/* already url-encoded, as in the FAS query */
	const char *gatewaymac;		/* with or without colons */
	const char *gatewayaddress;
	const char *hostname;
	const char *model;
	const char *version;
	long time;
};

/** @brief Is s exactly len lowercase hex characters? */
int enrol_is_hex(const char *s, size_t len);

/** @brief Read the record. A missing file gives state "none" and returns 0. Returns -1 on a bad file. */
int enrol_record_read(const char *path, struct enrol_record *rec);

/** @brief Write the record, mode 0600, through a temporary file. Returns 0 or -1. */
int enrol_record_write(const char *path, const struct enrol_record *rec);

/** @brief Save the request's X25519 secret key as hex, mode 0600. Returns 0 or -1. */
int enrol_key_write(const char *path, const unsigned char secret[32]);

/** @brief Read the request's X25519 secret key. Returns 0 or -1. */
int enrol_key_read(const char *path, unsigned char secret[32]);

/** @brief The pairing code, "1234 5678" (design note 7.2). Returns 0 or -1. */
int enrol_pairing_code(const char *gatewayhash, const char *request_id, const char *pubkey, const char *fas_nonce,
	char out[ENROL_CODE_SIZE]);

/** @brief The payload text of a join request. Returns 0 or -1. */
int enrol_request_payload(const struct enrol_request_info *info, char *out, size_t out_size);

/**
 * @brief The POST body of an enrolment request
 *
 * enrol=<action>&gatewayhash=<hash>&payload=<base64 of payload>, and
 * &authmac=<HMAC-SHA256> when key is not NULL (confirm and status).
 * Returns 0 or -1.
 */
int enrol_body(const char *action, const char *gatewayhash, const char *payload, const char *key,
	char *out, size_t out_size);

/** @brief Split a reply into its parts. Unknown or badly formed replies give ENROL_REPLY_BAD. */
void enrol_parse_reply(const char *text, struct enrol_reply *reply);

/**
 * @brief Unwrap the router key from an approved reply (design note 7.4)
 *
 * key_out gets the 64 lowercase hex characters of the router key. Returns
 * 0, or -1 if anything does not check out (the tag, or the key's form).
 */
int enrol_unwrap(const unsigned char secret[32], const char *pubkey, const struct enrol_reply *reply,
	const char *gatewayhash, const char *request_id, char key_out[ENROL_HASH_SIZE]);

/** @brief Is the sig of a status reply right? sig = HMAC-SHA256(key, word "\n" gatewayhash "\n" nonce) */
int enrol_status_sig_ok(const char *key, const char *word, const char *gatewayhash, const char *nonce, const char *sig);

/** @brief Is a level 3/4 poll reply "disabled <sig>" with the right sig? */
int enrol_poll_disabled(const char *reply, const char *key, const char *gatewayhash);

/**
 * @brief Seconds to wait after the given number of failures in a row
 *
 * 10 s, 20 s, 40 s and so on up to 600 s, plus up to 20 % of that from
 * random (0 to 65535), so routers that start together spread out.
 */
long enrol_backoff(int failures, unsigned int random);

#endif /* _NDS_ENROL_H_ */
