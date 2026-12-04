/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file cfg.c
    @brief UCI config through libuci
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <uci.h>

#include "lib/cfg.h"
#include "lib/codec.h"

/* NULL means the libuci defaults, /etc/config and /tmp/.uci */
static const char *cfg_confdir = NULL;
static const char *cfg_savedir = NULL;

void cfg_set_dirs(const char *confdir, const char *savedir)
{
	cfg_confdir = confdir;
	cfg_savedir = savedir;
}

/* A libuci context using the configured directories. savedir, if not NULL, overrides cfg_savedir. */
static struct uci_context *open_context(const char *savedir)
{
	struct uci_context *ctx;

	ctx = uci_alloc_context();

	if (ctx == NULL) {
		return NULL;
	}

	if (cfg_confdir != NULL) {
		if (uci_set_confdir(ctx, cfg_confdir) != UCI_OK) {
			uci_free_context(ctx);
			return NULL;
		}
	}

	if (savedir == NULL) {
		savedir = cfg_savedir;
	}

	if (savedir != NULL) {
		if (uci_set_savedir(ctx, savedir) != UCI_OK) {
			uci_free_context(ctx);
			return NULL;
		}
	}

	return ctx;
}

static struct uci_section *first_section(struct uci_package *pkg, const char *type)
{
	struct uci_element *e;
	struct uci_section *s;

	uci_foreach_element(&pkg->sections, e) {
		s = uci_to_section(e);

		if (strcmp(s->type, type) == 0) {
			return s;
		}
	}

	return NULL;
}

static int copy_value(const char *value, char *out, size_t out_size)
{
	size_t len = strlen(value);

	if (len + 1 > out_size) {
		out[0] = '\0';
		return -1;
	}

	memcpy(out, value, len + 1);
	return 0;
}

int cfg_get_option(const char *package, const char *type, const char *option, char *out, size_t out_size)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_section *s;
	struct uci_option *o;
	int rc = 1;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	ctx = open_context(NULL);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	s = first_section(pkg, type);

	if (s != NULL) {
		o = uci_lookup_option(ctx, s, option);

		if (o != NULL && o->type == UCI_TYPE_STRING) {
			rc = copy_value(o->v.string, out, out_size);
		}
	}

	uci_unload(ctx, pkg);
	uci_free_context(ctx);
	return rc;
}

/* Append sep (unless first) and value to out */
static int append_value(char *out, size_t out_size, size_t *used, const char *sep, const char *value, int first)
{
	size_t sep_len = 0;
	size_t len = strlen(value);

	if (!first) {
		sep_len = strlen(sep);
	}

	if (*used + sep_len + len + 1 > out_size) {
		return -1;
	}

	if (sep_len > 0) {
		memcpy(out + *used, sep, sep_len);
		*used += sep_len;
	}

	memcpy(out + *used, value, len);
	*used += len;
	out[*used] = '\0';
	return 0;
}

int cfg_get_list(const char *package, const char *type, const char *list, const char *sep, char *out, size_t out_size)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_section *s;
	struct uci_option *o;
	struct uci_element *e;
	size_t used = 0;
	int count = 0;
	int rc = 0;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	ctx = open_context(NULL);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	s = first_section(pkg, type);
	o = NULL;

	if (s != NULL) {
		o = uci_lookup_option(ctx, s, list);
	}

	if (o != NULL && o->type == UCI_TYPE_LIST) {
		uci_foreach_element(&o->v.list, e) {
			if (append_value(out, out_size, &used, sep, e->name, count == 0) != 0) {
				rc = -1;
				break;
			}

			count++;
		}
	}

	uci_unload(ctx, pkg);
	uci_free_context(ctx);

	if (rc != 0) {
		out[0] = '\0';
		return -1;
	}

	if (count == 0) {
		return 1;
	}

	return 0;
}

/* A section by name, or NULL */
static struct uci_section *named_section(struct uci_context *ctx, struct uci_package *pkg, const char *name)
{
	if (name == NULL || name[0] == '\0') {
		return NULL;
	}

	return uci_lookup_section(ctx, pkg, name);
}

/* Is value the string option, or one of the values of the list option? */
static int option_has_value(struct uci_option *o, const char *value)
{
	struct uci_element *e;

	if (o == NULL) {
		return 0;
	}

	if (o->type == UCI_TYPE_STRING) {
		return strcmp(o->v.string, value) == 0;
	}

	uci_foreach_element(&o->v.list, e) {
		if (strcmp(e->name, value) == 0) {
			return 1;
		}
	}

	return 0;
}

int cfg_find_section(const char *package, const char *type, const char *option, const char *value, char *out, size_t out_size)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_section *s;
	struct uci_element *e;
	int rc = 1;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	ctx = open_context(NULL);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	uci_foreach_element(&pkg->sections, e) {
		s = uci_to_section(e);

		if (type != NULL && strcmp(s->type, type) != 0) {
			continue;
		}

		if (option != NULL && !option_has_value(uci_lookup_option(ctx, s, option), value)) {
			continue;
		}

		rc = copy_value(s->e.name, out, out_size);
		break;
	}

	uci_unload(ctx, pkg);
	uci_free_context(ctx);
	return rc;
}

int cfg_get_section_option(const char *package, const char *section, const char *option, char *out, size_t out_size)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_section *s;
	struct uci_option *o;
	int rc = 1;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	ctx = open_context(NULL);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	s = named_section(ctx, pkg, section);

	if (s != NULL) {
		o = uci_lookup_option(ctx, s, option);

		if (o != NULL && o->type == UCI_TYPE_STRING) {
			rc = copy_value(o->v.string, out, out_size);
		}
	}

	uci_unload(ctx, pkg);
	uci_free_context(ctx);
	return rc;
}

int cfg_get_section_list(const char *package, const char *section, const char *list, const char *sep, char *out, size_t out_size)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_section *s;
	struct uci_option *o = NULL;
	struct uci_element *e;
	size_t used = 0;
	int count = 0;
	int rc = 0;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	ctx = open_context(NULL);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	s = named_section(ctx, pkg, section);

	if (s != NULL) {
		o = uci_lookup_option(ctx, s, list);
	}

	if (o != NULL && o->type == UCI_TYPE_LIST) {
		uci_foreach_element(&o->v.list, e) {
			if (append_value(out, out_size, &used, sep, e->name, count == 0) != 0) {
				rc = -1;
				break;
			}

			count++;
		}
	}

	uci_unload(ctx, pkg);
	uci_free_context(ctx);

	if (rc != 0) {
		out[0] = '\0';
		return -1;
	}

	if (count == 0) {
		return 1;
	}

	return 0;
}

enum pending_op {
	PENDING_SET,
	PENDING_ADD_LIST,
	PENDING_DEL_LIST,
	PENDING_DELETE
};

/* Make one change and save it to the delta directory, as the uci command does without "uci commit".
 * tuple is "package.section[.option][=value]".
 * Returns 0, 1 if there was nothing to delete, or -1.
 */
static int pending_change(const char *tuple, enum pending_op op)
{
	struct uci_context *ctx;
	struct uci_ptr ptr;
	char *str;
	int rc = -1;
	int done;

	str = strdup(tuple);

	if (str == NULL) {
		return -1;
	}

	ctx = open_context(NULL);

	if (ctx == NULL) {
		free(str);
		return -1;
	}

	memset(&ptr, 0, sizeof(ptr));

	if (uci_lookup_ptr(ctx, &ptr, str, true) != UCI_OK || ptr.p == NULL) {
		uci_free_context(ctx);
		free(str);
		return -1;
	}

	if (op == PENDING_DELETE && !(ptr.flags & UCI_LOOKUP_COMPLETE)) {
		rc = 1;
	} else if ((op == PENDING_ADD_LIST || op == PENDING_DEL_LIST) && ptr.s == NULL) {
		// A list in a section that does not exist: nothing to change
		rc = 1;
	} else if (op == PENDING_DEL_LIST && ptr.o == NULL) {
		// No such list: nothing to remove
		rc = 1;
	} else {
		if (op == PENDING_SET) {
			done = uci_set(ctx, &ptr);
		} else if (op == PENDING_ADD_LIST) {
			done = uci_add_list(ctx, &ptr);
		} else if (op == PENDING_DEL_LIST) {
			done = uci_del_list(ctx, &ptr);
		} else {
			done = uci_delete(ctx, &ptr);
		}

		if (done == UCI_OK && uci_save(ctx, ptr.p) == UCI_OK) {
			rc = 0;
		}
	}

	uci_free_context(ctx);
	free(str);
	return rc;
}

/* "package.section[.option][=value]" into a new string, or NULL */
static char *make_tuple(const char *package, const char *section, const char *option, const char *value)
{
	size_t len;
	char *tuple;

	if (package == NULL || section == NULL || package[0] == '\0' || section[0] == '\0') {
		return NULL;
	}

	len = strlen(package) + strlen(section) + 3;

	if (option != NULL) {
		len += strlen(option) + 1;
	}

	if (value != NULL) {
		len += strlen(value) + 1;
	}

	tuple = malloc(len);

	if (tuple == NULL) {
		return NULL;
	}

	snprintf(tuple, len, "%s.%s%s%s%s%s",
		package,
		section,
		option != NULL ? "." : "",
		option != NULL ? option : "",
		value != NULL ? "=" : "",
		value != NULL ? value : ""
	);

	return tuple;
}

static int pending(const char *package, const char *section, const char *option, const char *value, enum pending_op op)
{
	char *tuple;
	int rc;

	tuple = make_tuple(package, section, option, value);

	if (tuple == NULL) {
		return -1;
	}

	rc = pending_change(tuple, op);
	free(tuple);
	return rc;
}

int cfg_pending_section(const char *package, const char *section, const char *type)
{
	if (type == NULL || type[0] == '\0') {
		return -1;
	}

	return pending(package, section, NULL, type, PENDING_SET);
}

int cfg_pending_option(const char *package, const char *section, const char *option, const char *value)
{
	if (option == NULL || value == NULL || value[0] == '\0') {
		return -1;
	}

	return pending(package, section, option, value, PENDING_SET);
}

int cfg_pending_add_list(const char *package, const char *section, const char *list, const char *value)
{
	if (list == NULL || value == NULL || value[0] == '\0') {
		return -1;
	}

	return pending(package, section, list, value, PENDING_ADD_LIST);
}

int cfg_pending_del_list(const char *package, const char *section, const char *list, const char *value)
{
	if (list == NULL || value == NULL || value[0] == '\0') {
		return -1;
	}

	return pending(package, section, list, value, PENDING_DEL_LIST);
}

int cfg_pending_delete(const char *package, const char *section, const char *option)
{
	return pending(package, section, option, NULL, PENDING_DELETE);
}

int cfg_pending_revert(const char *package)
{
	struct uci_context *ctx;
	struct uci_ptr ptr;
	char *str;
	int rc = -1;

	if (package == NULL || package[0] == '\0') {
		return -1;
	}

	str = strdup(package);

	if (str == NULL) {
		return -1;
	}

	ctx = open_context(NULL);

	if (ctx == NULL) {
		free(str);
		return -1;
	}

	memset(&ptr, 0, sizeof(ptr));

	if (uci_lookup_ptr(ctx, &ptr, str, true) == UCI_OK) {
		if (uci_revert(ctx, &ptr) == UCI_OK) {
			rc = 0;
		}
	}

	uci_free_context(ctx);
	free(str);
	return rc;
}

/* Remove a private delta directory and the files libuci left in it */
static void remove_savedir(const char *dir)
{
	DIR *d;
	struct dirent *entry;
	char path[512];

	d = opendir(dir);

	if (d != NULL) {
		while ((entry = readdir(d)) != NULL) {
			if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
				continue;
			}

			snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
			unlink(path);
		}

		closedir(d);
	}

	rmdir(dir);
}

/* Write the option, ignoring pending changes: they live in the normal
 * delta directory, and this context uses an empty private one.
 */
static int commit_one(const char *savedir, const char *package, const char *type, const char *option, const char *value)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_ptr ptr;
	int rc = -1;

	ctx = open_context(savedir);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	memset(&ptr, 0, sizeof(ptr));
	ptr.p = pkg;
	ptr.s = first_section(pkg, type);
	ptr.option = option;
	ptr.value = value;
	ptr.flags = UCI_LOOKUP_DONE;

	if (ptr.s != NULL) {
		if (uci_set(ctx, &ptr) == UCI_OK) {
			if (uci_commit(ctx, &pkg, false) == UCI_OK) {
				rc = 0;
			}
		}
	}

	if (pkg != NULL) {
		uci_unload(ctx, pkg);
	}

	uci_free_context(ctx);
	return rc;
}

/* Drop any pending change to the option, so the committed value is what uci reads */
static int revert_pending(const char *package, const char *type, const char *option)
{
	struct uci_context *ctx;
	struct uci_package *pkg = NULL;
	struct uci_ptr ptr;
	int rc = -1;

	ctx = open_context(NULL);

	if (ctx == NULL) {
		return -1;
	}

	if (uci_load(ctx, package, &pkg) != UCI_OK) {
		uci_free_context(ctx);
		return -1;
	}

	memset(&ptr, 0, sizeof(ptr));
	ptr.p = pkg;
	ptr.s = first_section(pkg, type);
	ptr.option = option;
	ptr.flags = UCI_LOOKUP_DONE;

	if (ptr.s != NULL) {
		if (uci_revert(ctx, &ptr) == UCI_OK) {
			rc = 0;
		}
	}

	// uci_revert reloads the package into ptr.p
	if (ptr.p != NULL) {
		uci_unload(ctx, ptr.p);
	}

	uci_free_context(ctx);
	return rc;
}

int cfg_commit_option(const char *package, const char *type, const char *option, const char *value)
{
	char savedir[] = "/tmp/.opennds-uci-XXXXXX";
	int rc;

	if (value == NULL || value[0] == '\0') {
		return -1;
	}

	if (mkdtemp(savedir) == NULL) {
		return -1;
	}

	rc = commit_one(savedir, package, type, option, value);
	remove_savedir(savedir);

	if (rc != 0) {
		return -1;
	}

	return revert_pending(package, type, option);
}

/* Delete the named section if its option has value. The private savedir
 * means pending changes are ignored and only the deletion is committed.
 * Returns 1 if deleted, 0 if there was nothing to delete, -1 on error.
 */
static int delete_one(const char *savedir, const char *package, const char *section, const char *option, const char *value)
{
	struct uci_context *ctx;
	struct uci_ptr ptr;
	const char *current;
	char name[128];
	int rc = -1;

	if (snprintf(name, sizeof(name), "%s.%s", package, section) >= (int)sizeof(name)) {
		return -1;
	}

	ctx = open_context(savedir);

	if (ctx == NULL) {
		return -1;
	}

	memset(&ptr, 0, sizeof(ptr));

	// This also loads the package
	if (uci_lookup_ptr(ctx, &ptr, name, true) == UCI_OK) {
		rc = 0;

		if (ptr.s != NULL) {
			current = uci_lookup_option_string(ctx, ptr.s, option);

			if (current != NULL && strcmp(current, value) == 0) {
				rc = -1;

				if (uci_delete(ctx, &ptr) == UCI_OK) {
					if (uci_commit(ctx, &ptr.p, false) == UCI_OK) {
						rc = 1;
					}
				}
			}
		}
	}

	if (ptr.p != NULL) {
		uci_unload(ctx, ptr.p);
	}

	uci_free_context(ctx);
	return rc;
}

/* Drop any pending change to the named section */
static void revert_section(const char *package, const char *section)
{
	struct uci_context *ctx;
	struct uci_ptr ptr;
	char name[128];

	if (snprintf(name, sizeof(name), "%s.%s", package, section) >= (int)sizeof(name)) {
		return;
	}

	ctx = open_context(NULL);

	if (ctx == NULL) {
		return;
	}

	memset(&ptr, 0, sizeof(ptr));

	if (uci_lookup_ptr(ctx, &ptr, name, true) == UCI_OK) {
		uci_revert(ctx, &ptr);
	}

	uci_free_context(ctx);
}

int cfg_commit_delete_section(const char *package, const char *section, const char *option, const char *value)
{
	char savedir[] = "/tmp/.opennds-uci-XXXXXX";
	int rc;

	if (package == NULL || section == NULL || option == NULL || value == NULL) {
		return -1;
	}

	if (mkdtemp(savedir) == NULL) {
		return -1;
	}

	rc = delete_one(savedir, package, section, option, value);
	remove_savedir(savedir);

	if (rc == 1) {
		revert_section(package, section);
	}

	return rc;
}

/* Remove trailing white space, or only trailing newlines */
static void trim_right(char *str, int newlines_only)
{
	size_t len = strlen(str);

	while (len > 0) {
		if (newlines_only && str[len - 1] != '\n') {
			break;
		}

		if (!newlines_only && !isspace((unsigned char)str[len - 1])) {
			break;
		}

		len--;
		str[len] = '\0';
	}
}

static void replace_char(char *str, char from, char to)
{
	while (*str != '\0') {
		if (*str == from) {
			*str = to;
		}

		str++;
	}
}

int cfg_legacy_option(const char *option, char *out, size_t out_size)
{
	char *raw;
	int rc;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	raw = calloc(1, out_size);

	if (raw == NULL) {
		return -1;
	}

	rc = cfg_get_option("opennds", "opennds", option, raw, out_size);

	if (rc < 0) {
		free(raw);
		return -1;
	}

	// The shell removed trailing white space, then urlencoded the value
	trim_right(raw, 0);
	rc = codec_legacy_urlencode(raw, out, out_size);
	free(raw);
	return rc;
}

int cfg_legacy_list(const char *list, int newlines, char *out, size_t out_size)
{
	char *joined;
	char *encoded;
	size_t encoded_size;
	size_t len;
	int rc;

	if (out_size < 2) {
		return -1;
	}

	out[0] = '\0';
	encoded_size = out_size * 4;
	joined = calloc(1, out_size);
	encoded = calloc(1, encoded_size);

	if (joined == NULL || encoded == NULL) {
		free(joined);
		free(encoded);
		return -1;
	}

	// The shell joined the values as "a*b*", then urlencoded the whole string
	rc = cfg_get_list("opennds", "opennds", list, "*", joined, out_size - 1);

	if (rc < 0) {
		free(joined);
		free(encoded);
		return -1;
	}

	if (rc == 0) {
		len = strlen(joined);
		joined[len] = '*';
		joined[len + 1] = '\0';
	}

	rc = codec_legacy_urlencode(joined, encoded, encoded_size);

	if (rc == 0 && !newlines) {
		// Spaces between the values, trailing white space removed
		replace_char(encoded, '*', ' ');
		trim_right(encoded, 0);
		rc = copy_value(encoded, out, out_size);
	} else if (rc == 0) {
		// Decoded again, newlines between the values, trailing newlines removed
		rc = codec_legacy_urldecode(encoded, out, out_size);

		if (rc == 0) {
			replace_char(out, '*', '\n');
			trim_right(out, 1);
		}
	}

	free(joined);
	free(encoded);

	if (rc != 0) {
		out[0] = '\0';
		return -1;
	}

	return 0;
}
