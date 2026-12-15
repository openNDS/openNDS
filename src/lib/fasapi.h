/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fasapi.h
    @brief The FAS protocol: the encrypted query and the signed authmon requests
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    These functions build and read exactly what openNDS v11 sent and read,
    so the v11 PHP FAS examples work unchanged:

    - fas_secure_enabled 2 and 3: the client's details are encrypted with
      AES-256-CBC, as the v11 php-cli call did, and sent in the redirect as
      fas=<base64 of the base64 cipher text>&iv=<16 hex characters>.
    - fas_secure_enabled 3: openNDS asks the FAS for its list of
      clients to let in, and tells it about deauthentications, with POST
      requests signed with HMAC-SHA256, as post-request.php did.
      (v11 level 4, the same requests as GET, has been removed.)

    The protocol is described for FAS writers in docs/source/fas_api.rst.
*/

#ifndef _NDS_FASAPI_H_
#define _NDS_FASAPI_H_

#include <stddef.h>
#include <time.h>

/** @brief Length of the initialisation vector in the redirect: 16 hex characters */
#define FASAPI_IV_LEN 16

/** @brief The most clients authenticated from one auth list, as v11 authmon did */
#define FASAPI_AUTH_PER_POLL 4

/** @brief Buffer size for the ndsctl auth argument made from one auth list entry */
#define FASAPI_AUTH_ARG_SIZE 512

/** @brief The AES key the FAS uses: the first 32 bytes of the key string.
 *
 * PHP openssl_encrypt() uses the key string as it is, cut to 32 bytes or
 * padded with zero bytes, so this does the same.
 */
void fasapi_aes_key(const char *faskey, unsigned char key[32]);

/** @brief Encrypt a query string as the v11 php-cli call did
 *
 * Writes "?fas=<value>&iv=<iv>" into out. The value is base64 of the base64
 * cipher text, with '+', '/' and '=' percent-encoded so it survives the
 * redirect. iv is 16 characters used as the 16 IV bytes; NULL picks 16
 * random lowercase hex characters, as v11 did. Returns 0, or -1 if out is
 * too small or the crypto fails.
 */
int fasapi_encrypt_query(const char *faskey, const char *query, const char *iv, char *out, size_t out_size);

/** @brief The POST body of an authmon request, as post-request.php built it
 *
 * auth_get=<action>&gatewayhash=<gatewayhash>&payload=<base64 payload>&authmac=<hmac>,
 * form encoded. The payload is base64 encoded here. authmac is
 * HMAC-SHA256(faskey, action "\n" gatewayhash "\n" base64 payload) in hex.
 * Level 4 sends the same string as the query of a GET, as v11 wget_request
 * did: base64 needs only + / = encoded, and both encode them the same way.
 * Returns 0 or -1.
 */
int fasapi_request_body(const char *faskey, const char *action, const char *gatewayhash, const char *payload,
	char *out, size_t out_size);

/** @brief Is this reply an auth list? It is if it starts with '*'. */
int fasapi_is_authlist(const char *reply);

/** @brief The next entry of an auth list
 *
 * *cursor starts at the reply and is moved on. The entry (still percent
 * encoded) is copied into entry. Returns 1 if an entry was found, 0 at the
 * end of the list.
 */
int fasapi_next_entry(const char **cursor, char *entry, size_t entry_size);

/** @brief Turn one auth list entry into the argument of ndsctl auth
 *
 * An entry is the percent encoded text
 * "rhid sessiontimeout uploadrate downloadrate uploadquota downloadquota custom idletimeout",
 * as the FAS examples write it. rhid must be 64 hex characters, the numbers
 * digits only and custom base64. Missing fields at the end are left out,
 * so the global settings apply, as with v11 authmon. idletimeout is the
 * client's own idle timeout in minutes (0 or left off for the authidletimeout
 * option). It follows custom, so an entry with no custom string but an
 * idle timeout has "-" for custom. arg gets the fields separated by commas
 * ("-" is an empty custom string). rhid gets
 * the rhid for the acknowledgement. Returns 0, or -1 if the entry is not
 * valid.
 */
int fasapi_auth_arg(const char *entry, char *arg, size_t arg_size, char rhid[65]);

/** @brief Why openNDS refused a remote FAS login (1 to 3 are the same numbers as the PAGES_LOGIN_ values) */
#define FASAPI_REFUSED_INVALID 1
#define FASAPI_REFUSED_EMAIL_BLOCKED 2
#define FASAPI_REFUSED_BLACKLISTED 3
/** @brief BinAuth refused the login (the email checks, if any, let it through) */
#define FASAPI_REFUSED_BINAUTH 4

/** @brief How many refused auth list entries are remembered, and for how long */
#define FASAPI_REFUSALS_MAX 8
#define FASAPI_REFUSAL_KEEP_SECONDS 600

/** @brief Room for a refusal notice */
#define FASAPI_REFUSAL_NOTICE_SIZE 160

/** @brief An auth list entry that was refused, kept until the FAS has removed it */
struct fasapi_refusal {
	char arg[FASAPI_AUTH_ARG_SIZE];	/**< the entry as fasapi_auth_arg() wrote it, "" for a free slot */
	char rhid[65];
	int reason;			/**< FASAPI_REFUSED_ */
	int attempts_left;
	time_t when;
};

struct fasapi_refusals {
	struct fasapi_refusal entry[FASAPI_REFUSALS_MAX];
};

/** @brief The custom notice that tells the FAS a login was refused
 *
 * "refused rhid=<rhid> reason=<invalid|email_blocked|blacklisted|binauth> attempts_left=<n>". openNDS sends
 * it (action custom) before the acknowledgement that removes the entry from the FAS list, so the
 * FAS can say why on its wait page. Returns 0, or -1 if the reason or rhid is not valid or out is
 * too small.
 */
int fasapi_refusal_notice(const char *rhid, int reason, int attempts_left, char *out, size_t out_size);

/** @brief The remembered refusal of exactly this entry, or NULL (one older than
 * FASAPI_REFUSAL_KEEP_SECONDS is not used). An entry that is offered again is refused again
 * without a new check, so one login is counted once.
 */
const struct fasapi_refusal *fasapi_refusal_find(const struct fasapi_refusals *refusals, const char *arg, time_t now);

/** @brief Remember a refused entry, in place of one with the same rhid, a free or old slot, or the oldest */
void fasapi_refusal_add(struct fasapi_refusals *refusals, const char *arg, const char *rhid, int reason, int attempts_left, time_t now);

/** @brief Forget the refusal of an rhid: the FAS has acknowledged it, so a new entry is a new login */
void fasapi_refusal_forget(struct fasapi_refusals *refusals, const char *rhid);

#endif /* _NDS_FASAPI_H_ */
