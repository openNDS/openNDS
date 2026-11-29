/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto_mbedtls.c
    @brief openNDS crypto backend: mbedtls (the default opennds package)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <mbedtls/version.h>
#include <psa/crypto.h>

#include "crypto.h"

const char *crypto_backend(void)
{
	return "mbedtls " MBEDTLS_VERSION_STRING;
}

int crypto_init(void)
{
	psa_status_t status;

	/* mbedtls 3.x runs its hashes and MACs through PSA, which must be initialised first */
	status = psa_crypto_init();

	if (status != PSA_SUCCESS) {
		return -1;
	}

	return 0;
}
