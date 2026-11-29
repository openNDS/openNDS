/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file faskey.h
    @brief The FAS key: generate, store, show once, export, rotate, derive and sign
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    openNDS generates a strong random FAS key and keeps it in the opennds
    UCI config as option faskey, as v11 does. The key is never logged.

    v11-compatible FAS (fas_secure_enabled 3 and the PHP examples) uses the
    key itself: rhid = sha256(hid + faskey), and requests are signed with
    HMAC-SHA256(faskey, action "\n" gatewayhash "\n" payload).

    A FAS that only serves one gateway can be given a key derived for that
    gateway instead, so the root key never leaves the router:
    PBKDF2-HMAC-SHA256 of the root key, then HKDF-SHA256 bound to the
    gateway hash (the scheme apmond uses).
*/

#ifndef _NDS_FASKEY_H_
#define _NDS_FASKEY_H_

#include <stddef.h>

/* A generated key is 32 random bytes as 64 lowercase hex characters, the v11 format */
#define FASKEY_BYTES 32
#define FASKEY_HEX_SIZE 65

/* Where the key is kept, and the marker that it has been shown once */
#ifndef FASKEY_CONFIG_FILE
#define FASKEY_CONFIG_FILE "/etc/config/opennds"
#endif

#ifndef FASKEY_SHOWN_MARKER
#define FASKEY_SHOWN_MARKER "/etc/opennds/faskey.shown"
#endif

/* The longest key faskey_store accepts */
#define FASKEY_MAX_LEN 128

/* Key derivation constants. Changing any of them changes every derived key. */
#define FASKEY_PBKDF2_SALT "opennds/12 faskey pbkdf2"
#define FASKEY_PBKDF2_ITERATIONS 50000
#define FASKEY_HKDF_SALT "opennds/12 faskey salt"
#define FASKEY_HKDF_INFO "opennds/12 fas "

/** @brief Generate a new key: 32 bytes from getrandom() as lowercase hex. Returns 0 or -1. */
int faskey_generate(char out[FASKEY_HEX_SIZE]);

/** @brief Is key acceptable for storing: 1 to FASKEY_MAX_LEN letters and digits? */
int faskey_valid(const char *key);

/** @brief Store key as option faskey of the opennds section in the UCI file at path
 *
 * The file is edited in place so that its comments are kept (uci commit
 * would drop them): the first faskey option of the first opennds section is
 * replaced and any later ones removed, or the option is added after the
 * section line. The new file is written next to the old one and renamed
 * over it. Returns 0, or -1 (errno set) on failure.
 */
int faskey_store(const char *path, const char *key);

/** @brief Write key and a newline to a new file, mode 0600. An existing file is not overwritten.
 *
 * Returns 0, or -1 (errno set) on failure.
 */
int faskey_export(const char *path, const char *key);

/** @brief Record that the key has been shown, by creating the marker file
 *
 * Returns 0 if this call created the marker (so the key may be shown now),
 * 1 if it was already shown, or -1 on failure.
 */
int faskey_mark_shown(const char *marker);

/** @brief Remove the marker, so a new key can be shown once. Returns 0 or -1. */
int faskey_clear_shown(const char *marker);

/** @brief Is gatewayhash 64 lowercase hex characters? */
int faskey_valid_gatewayhash(const char *gatewayhash);

/** @brief The key for one gateway's FAS, as lowercase hex. Returns 0 or -1.
 *
 * ikm = PBKDF2-HMAC-SHA256(root, FASKEY_PBKDF2_SALT, FASKEY_PBKDF2_ITERATIONS, 32)
 * prk = HKDF-Extract(FASKEY_HKDF_SALT, ikm)
 * key = HKDF-Expand(prk, FASKEY_HKDF_INFO gatewayhash, 32)
 */
int faskey_derive(const char *root, const char *gatewayhash, char out[FASKEY_HEX_SIZE]);

/** @brief The v11 FAS request signature, as the PHP FAS examples check it
 *
 * HMAC-SHA256(key, action "\n" gatewayhash "\n" payload_b64) as lowercase
 * hex. payload_b64 is the base64 payload as sent. Returns 0 or -1.
 */
int faskey_sign_v11(const char *key, const char *action, const char *gatewayhash, const char *payload_b64,
	char out[FASKEY_HEX_SIZE]);

#endif /* _NDS_FASKEY_H_ */
