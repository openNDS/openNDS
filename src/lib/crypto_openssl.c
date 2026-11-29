/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto_openssl.c
    @brief openNDS crypto backend: OpenSSL (the opennds-openssl package)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>

#include <openssl/crypto.h>

#include "crypto.h"

const char *crypto_backend(void)
{
	static char name[64];

	snprintf(name, sizeof(name), "OpenSSL %s", OpenSSL_version(OPENSSL_VERSION_STRING));

	return name;
}

int crypto_init(void)
{
	if (OPENSSL_init_crypto(0, NULL) != 1) {
		return -1;
	}

	return 0;
}
