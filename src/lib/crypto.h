/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto.h
    @brief openNDS crypto interface
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    One backend is compiled in, chosen at build time with CRYPTO_BACKEND:
    crypto_mbedtls.c (the default opennds package) or crypto_openssl.c (the
    opennds-openssl package). Only the backend files include mbedtls or
    OpenSSL headers, so the rest of openNDS is the same for both.

    Phase 0 of the v12 port only provides the skeleton. SHA-256, HMAC-SHA256,
    random keys, PBKDF2 and HKDF are added in phase 1, checked against the
    same test vectors for both backends.
*/

#ifndef _NDS_CRYPTO_H_
#define _NDS_CRYPTO_H_

/** @brief Name and version of the compiled-in backend, eg "mbedtls 3.6.7" */
const char *crypto_backend(void);

/** @brief Initialise the crypto library. Call once before any other crypto call.
 *
 * Returns 0 on success, -1 on failure.
 */
int crypto_init(void);

#endif /* _NDS_CRYPTO_H_ */
