/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file cfg.c
    @brief Reading UCI config through libuci
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <string.h>
#include <uci.h>

#include "lib/cfg.h"

int cfg_get_option(const char *confdir, const char *package, const char *type, const char *option,
	char *out, size_t out_size)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_element *e;
	struct uci_section *s;
	struct uci_option *o;
	size_t len;
	int rc = 1;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	ctx = uci_alloc_context();

	if (ctx == NULL) {
		return -1;
	}

	if (confdir != NULL) {
		if (uci_set_confdir(ctx, confdir) != UCI_OK) {
			uci_free_context(ctx);
			return -1;
		}
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	uci_foreach_element(&pkg->sections, e) {
		s = uci_to_section(e);

		if (strcmp(s->type, type) != 0) {
			continue;
		}

		o = uci_lookup_option(ctx, s, option);

		if (o != NULL && o->type == UCI_TYPE_STRING) {
			len = strlen(o->v.string);

			if (len + 1 > out_size) {
				rc = -1;
			} else {
				memcpy(out, o->v.string, len + 1);
				rc = 0;
			}
		}

		// Only the first section of the type
		break;
	}

	uci_unload(ctx, pkg);
	uci_free_context(ctx);
	return rc;
}
