/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file fw.c
    @brief The openNDS firewall: nftables rules in openNDS's own table
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This replaces the pre_setup, delete_chains, create_client_ruleset,
    delete_client_rule, replace_client_rule, update_flowtables and
    users_to_router functions of libopennds.sh, and the nft text parsing
    with popen and fscanf that firewall.c did.

    Every value put in a batch is checked first (addresses, MACs,
    interface names, numbers), so nothing read from the config or from a
    client can add a command of its own to a batch.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <arpa/inet.h>
#include <netinet/in.h>

#include "lib/fw.h"
#include "lib/spawn.h"
#include "lib/codec.h"
#include "lib/cfg.h"

#define FW_NFT_TIMEOUT_MS 10000
#define FW_RELOAD_TIMEOUT_MS 60000
#define FW_LIST_START 65536
#define FW_LIST_MAX (16 * 1024 * 1024)
#define FW_RULE_MAX 512
#define FW_WORD_MAX 128

void fw_buf_init(struct fw_buf *buf)
{
	buf->data = NULL;
	buf->len = 0;
	buf->size = 0;
	buf->failed = 0;
}

void fw_buf_free(struct fw_buf *buf)
{
	free(buf->data);
	fw_buf_init(buf);
}

void fw_buf_add(struct fw_buf *buf, const char *format, ...)
{
	va_list args;
	int needed;
	size_t new_size;
	char *grown;

	if (buf->failed) {
		return;
	}

	va_start(args, format);
	needed = vsnprintf(NULL, 0, format, args);
	va_end(args);

	if (needed < 0) {
		buf->failed = 1;
		return;
	}

	if (buf->len + (size_t)needed + 1 > buf->size) {
		new_size = buf->size;

		if (new_size == 0) {
			new_size = 4096;
		}

		while (buf->len + (size_t)needed + 1 > new_size) {
			new_size *= 2;
		}

		grown = realloc(buf->data, new_size);

		if (grown == NULL) {
			buf->failed = 1;
			return;
		}

		buf->data = grown;
		buf->size = new_size;
	}

	va_start(args, format);
	vsnprintf(buf->data + buf->len, buf->size - buf->len, format, args);
	va_end(args);
	buf->len += (size_t)needed;
}

int fw_nft_batch(const char *batch)
{
	char *argv[] = {"nft", "-f", "-", NULL};

	return spawn_pipe(argv, batch, NULL, 0, NULL, FW_NFT_TIMEOUT_MS);
}

int fw_buf_run(struct fw_buf *buf)
{
	if (buf->failed) {
		return -1;
	}

	if (buf->len == 0) {
		return 0;
	}

	return fw_nft_batch(buf->data);
}

/* Run nft with argv and return what it printed, or NULL if it failed.
 * The buffer grows until the whole listing fits.
 */
static char *nft_output(char *const argv[])
{
	size_t size = FW_LIST_START;
	size_t len = 0;
	char *out;
	int rc;

	while (1) {
		out = malloc(size);

		if (out == NULL) {
			return NULL;
		}

		rc = spawn_capture(argv, out, size, &len, FW_NFT_TIMEOUT_MS);

		if (rc != 0) {
			free(out);
			return NULL;
		}

		if (len + 1 < size || size >= FW_LIST_MAX) {
			return out;
		}

		free(out);
		size *= 2;
	}
}

/* Split "inet opennds" into its family and name, for argv */
static int split_table(const char *table, char *family, size_t family_size, char *name, size_t name_size)
{
	const char *space = strchr(table, ' ');
	size_t len;

	if (space == NULL) {
		return -1;
	}

	len = (size_t)(space - table);

	if (len + 1 > family_size || strlen(space + 1) + 1 > name_size) {
		return -1;
	}

	memcpy(family, table, len);
	family[len] = '\0';
	snprintf(name, name_size, "%s", space + 1);
	return 0;
}

char *fw_list_chain(const char *table, const char *chain)
{
	char family[16];
	char name[64];
	char *argv[8];

	if (split_table(table, family, sizeof(family), name, sizeof(name)) != 0) {
		return NULL;
	}

	argv[0] = "nft";
	argv[1] = "-a";
	argv[2] = "list";
	argv[3] = "chain";
	argv[4] = family;
	argv[5] = name;
	argv[6] = (char *)chain;
	argv[7] = NULL;

	return nft_output(argv);
}

char *fw_list_table(const char *table)
{
	char family[16];
	char name[64];
	char *argv[8];

	if (split_table(table, family, sizeof(family), name, sizeof(name)) != 0) {
		return NULL;
	}

	argv[0] = "nft";
	argv[1] = "-a";
	argv[2] = "-t";
	argv[3] = "list";
	argv[4] = "table";
	argv[5] = family;
	argv[6] = name;
	argv[7] = NULL;

	return nft_output(argv);
}

int fw_addr_family(const char *addr)
{
	char copy[INET6_ADDRSTRLEN + 8];
	unsigned char bin[sizeof(struct in6_addr)];
	char *slash;
	char *end;
	long prefix;
	int family;
	long max;

	if (addr == NULL || strlen(addr) >= sizeof(copy)) {
		return 0;
	}

	snprintf(copy, sizeof(copy), "%s", addr);
	slash = strchr(copy, '/');

	if (slash != NULL) {
		*slash = '\0';
	}

	if (inet_pton(AF_INET, copy, bin) == 1) {
		family = 4;
		max = 32;
	} else if (inet_pton(AF_INET6, copy, bin) == 1) {
		family = 6;
		max = 128;
	} else {
		return 0;
	}

	if (slash != NULL) {
		if (!isdigit((unsigned char)slash[1])) {
			return 0;
		}

		prefix = strtol(slash + 1, &end, 10);

		if (*end != '\0' || prefix < 0 || prefix > max) {
			return 0;
		}
	}

	return family;
}

const char *fw_family_word(int family)
{
	if (family == 6) {
		return "ip6";
	}

	return "ip";
}

int fw_addr_same(const char *a, const char *b)
{
	unsigned char bin_a[sizeof(struct in6_addr)];
	unsigned char bin_b[sizeof(struct in6_addr)];

	if (inet_pton(AF_INET, a, bin_a) == 1) {
		if (inet_pton(AF_INET, b, bin_b) == 1 && memcmp(bin_a, bin_b, 4) == 0) {
			return 1;
		}

		return 0;
	}

	if (inet_pton(AF_INET6, a, bin_a) == 1) {
		if (inet_pton(AF_INET6, b, bin_b) == 1 && memcmp(bin_a, bin_b, 16) == 0) {
			return 1;
		}

		return 0;
	}

	return 0;
}

int fw_mac_valid(const char *mac)
{
	int i;

	if (mac == NULL || strlen(mac) != 17) {
		return 0;
	}

	for (i = 0; i < 17; i++) {
		if (i % 3 == 2) {
			if (mac[i] != ':') {
				return 0;
			}
		} else if (!isxdigit((unsigned char)mac[i])) {
			return 0;
		}
	}

	return 1;
}

/* Interface, chain and set names: letters, digits and . _ - @ : only */
static int name_valid(const char *name)
{
	size_t i;

	if (name == NULL || name[0] == '\0' || strlen(name) > 64) {
		return 0;
	}

	for (i = 0; name[i] != '\0'; i++) {
		unsigned char c = (unsigned char)name[i];

		if (!isalnum(c) && c != '.' && c != '_' && c != '-' && c != '@' && c != ':') {
			return 0;
		}
	}

	return 1;
}

/* A port, or a range N-M, with each number 1 to 65535 */
static int port_valid(const char *port)
{
	char copy[16];
	char *dash;
	char *end;
	long first;
	long last;

	if (port == NULL || port[0] == '\0' || strlen(port) >= sizeof(copy)) {
		return 0;
	}

	snprintf(copy, sizeof(copy), "%s", port);
	dash = strchr(copy, '-');

	if (dash != NULL) {
		*dash = '\0';
	}

	if (!isdigit((unsigned char)copy[0])) {
		return 0;
	}

	first = strtol(copy, &end, 10);

	if (*end != '\0' || first < 1 || first > 65535) {
		return 0;
	}

	if (dash == NULL) {
		return 1;
	}

	if (!isdigit((unsigned char)dash[1])) {
		return 0;
	}

	last = strtol(dash + 1, &end, 10);

	if (*end != '\0' || last < first || last > 65535) {
		return 0;
	}

	return 1;
}

int fw_rule_to_nft(const char *rule, char *out, size_t out_size)
{
	char copy[FW_RULE_MAX];
	char *word;
	char *save = NULL;
	const char *verdict = "drop";
	const char *proto = "";
	const char *port = "";
	const char *addr = "";
	const char *direction = "daddr";
	char addr_part[FW_RULE_MAX];
	char proto_part[64];
	int family = 0;
	int n;

	if (rule == NULL || strlen(rule) >= sizeof(copy) || out_size == 0) {
		return -1;
	}

	out[0] = '\0';
	snprintf(copy, sizeof(copy), "%s", rule);
	word = strtok_r(copy, " \t", &save);

	if (word == NULL) {
		return -1;
	}

	if (strcmp(word, "allow") == 0 || strcmp(word, "passthrough") == 0) {
		verdict = "accept";
	}

	word = strtok_r(NULL, " \t", &save);

	while (word != NULL) {
		if (strcmp(word, "all") == 0) {
			proto = "";
		} else if (strcmp(word, "tcp") == 0 || strcmp(word, "udp") == 0) {
			proto = word;
		} else if (strcmp(word, "port") == 0) {
			word = strtok_r(NULL, " \t", &save);

			if (!port_valid(word)) {
				return -1;
			}

			port = word;
		} else if (strcmp(word, "to") == 0 || strcmp(word, "from") == 0) {
			if (strcmp(word, "from") == 0) {
				direction = "saddr";
			} else {
				direction = "daddr";
			}

			word = strtok_r(NULL, " \t", &save);
			family = fw_addr_family(word);

			if (family == 0) {
				return -1;
			}

			addr = word;
		} else {
			return -1;
		}

		word = strtok_r(NULL, " \t", &save);
	}

	addr_part[0] = '\0';

	if (addr[0] != '\0') {
		snprintf(addr_part, sizeof(addr_part), "%s %s %s ", fw_family_word(family), direction, addr);
	}

	// As in v11, a port counts only with tcp or udp
	proto_part[0] = '\0';

	if (proto[0] != '\0' && port[0] != '\0') {
		snprintf(proto_part, sizeof(proto_part), "%s dport %s ", proto, port);
	} else if (proto[0] != '\0') {
		snprintf(proto_part, sizeof(proto_part), "meta l4proto %s ", proto);
	}

	n = snprintf(out, out_size, "%s%scounter %s", addr_part, proto_part, verdict);

	if (n < 0 || (size_t)n >= out_size) {
		out[0] = '\0';
		return -1;
	}

	return 0;
}

int fw_ruleset_add(struct fw_buf *buf, const char *chain, const char *list)
{
	char *copy;
	char *word;
	char *save = NULL;
	char decoded[FW_RULE_MAX];
	char nft[FW_RULE_MAX];
	int bad = 0;

	if (list == NULL || list[0] == '\0') {
		return 0;
	}

	copy = strdup(list);

	if (copy == NULL) {
		buf->failed = 1;
		return 0;
	}

	word = strtok_r(copy, " ", &save);

	while (word != NULL) {
		if (codec_legacy_urldecode(word, decoded, sizeof(decoded)) != 0 || fw_rule_to_nft(decoded, nft, sizeof(nft)) != 0) {
			bad++;
		} else {
			fw_buf_add(buf, "add rule %s %s %s\n", FW_TABLE, chain, nft);
		}

		word = strtok_r(NULL, " ", &save);
	}

	free(copy);
	return bad;
}

int fw_ruleset_ends_with_accept(const char *list)
{
	const char *last;
	char word[FW_RULE_MAX];
	char decoded[FW_RULE_MAX];
	char nft[FW_RULE_MAX];
	size_t len;

	if (list == NULL) {
		return 0;
	}

	len = strlen(list);

	// Trailing spaces are not a rule
	while (len > 0 && list[len - 1] == ' ') {
		len--;
	}

	if (len == 0) {
		return 0;
	}

	last = list + len;

	while (last > list && last[-1] != ' ') {
		last--;
	}

	if ((size_t)(list + len - last) >= sizeof(word)) {
		return 0;
	}

	memcpy(word, last, list + len - last);
	word[list + len - last] = '\0';

	if (codec_legacy_urldecode(word, decoded, sizeof(decoded)) != 0) {
		return 0;
	}

	if (fw_rule_to_nft(decoded, nft, sizeof(nft)) != 0) {
		return 0;
	}

	if (strcmp(nft, "counter accept") == 0) {
		return 1;
	}

	return 0;
}

/* The users_to_router ruleset: the essentials first, then the configured
 * rules that are not one of them (as v11 create_client_ruleset did).
 */
static char *u2r_list(const char *configured)
{
	struct fw_buf list;
	char *copy;
	char *word;
	char *save = NULL;
	char essentials[] = FW_U2R_ESSENTIALS;
	char padded[sizeof(essentials) + 2];
	char needle[FW_RULE_MAX + 2];

	fw_buf_init(&list);
	fw_buf_add(&list, "%s", essentials);
	snprintf(padded, sizeof(padded), " %s ", essentials);

	if (configured != NULL) {
		copy = strdup(configured);

		if (copy == NULL) {
			fw_buf_free(&list);
			return NULL;
		}

		word = strtok_r(copy, " ", &save);

		while (word != NULL) {
			snprintf(needle, sizeof(needle), " %s ", word);

			if (strstr(padded, needle) == NULL) {
				fw_buf_add(&list, " %s", word);
			}

			word = strtok_r(NULL, " ", &save);
		}

		free(copy);
	}

	if (list.failed) {
		fw_buf_free(&list);
		return NULL;
	}

	return list.data;
}

/* An accept rule for each FAS address on the FAS port */
static void fas_rules(struct fw_buf *buf, const char *chain, const struct fw_setup *setup)
{
	if (setup->fas_port <= 0 || setup->fas_port > 65535) {
		return;
	}

	if (setup->fas_ip4 != NULL && fw_addr_family(setup->fas_ip4) == 4) {
		fw_buf_add(buf, "add rule %s %s ip daddr %s tcp dport %d counter accept\n", FW_TABLE, chain, setup->fas_ip4, setup->fas_port);
	}

	if (setup->fas_ip6 != NULL && fw_addr_family(setup->fas_ip6) == 6) {
		fw_buf_add(buf, "add rule %s %s ip6 daddr %s tcp dport %d counter accept\n", FW_TABLE, chain, setup->fas_ip6, setup->fas_port);
	}
}

/* devices separated by spaces, as "eth0", "br-lan" for nft. Returns -1 if a name is not valid. */
static int device_list(const char *devices, char *out, size_t out_size)
{
	char copy[1024];
	char *word;
	char *save = NULL;
	size_t used = 0;
	int n;

	out[0] = '\0';

	if (devices == NULL || strlen(devices) >= sizeof(copy)) {
		return -1;
	}

	snprintf(copy, sizeof(copy), "%s", devices);
	word = strtok_r(copy, " ,", &save);

	while (word != NULL) {
		if (!name_valid(word)) {
			return -1;
		}

		if (used == 0) {
			n = snprintf(out + used, out_size - used, "\"%s\"", word);
		} else {
			n = snprintf(out + used, out_size - used, ", \"%s\"", word);
		}

		if (n < 0 || (size_t)n >= out_size - used) {
			return -1;
		}

		used += (size_t)n;
		word = strtok_r(NULL, " ,", &save);
	}

	if (used == 0) {
		return -1;
	}

	return 0;
}

void fw_flowtable_batch(struct fw_buf *buf, const char *devices, int replace)
{
	char list[1100];
	int have_devices;

	have_devices = (devices != NULL && device_list(devices, list, sizeof(list)) == 0);

	/* The chains are always emptied and rebuilt, so the flow add rules come
	 * before the final return whatever was in them before (the setup batch
	 * may already have ended them with a return). A flowtable cannot be
	 * deleted while a rule uses it, so this comes first too.
	 */
	fw_buf_add(buf, "flush chain %s %s\n", FW_TABLE, FW_CHAIN_FT_INC);
	fw_buf_add(buf, "flush chain %s %s\n", FW_TABLE, FW_CHAIN_FT_OUT);

	if (replace) {
		fw_buf_add(buf, "delete flowtable %s %s\n", FW_TABLE, FW_FLOWTABLE);
	}

	if (have_devices) {
		/* counter: the kernel adds the bytes and packets of offloaded flows to their
		 * conntrack entries, which would otherwise stop counting once a flow is offloaded
		 */
		fw_buf_add(buf, "add flowtable %s %s { hook ingress priority -100; devices = { %s }; counter; }\n", FW_TABLE, FW_FLOWTABLE, list);
		fw_buf_add(buf, "add rule %s %s meta l4proto { tcp, udp } flow add @%s counter\n", FW_TABLE, FW_CHAIN_FT_INC, FW_FLOWTABLE);
		fw_buf_add(buf, "add rule %s %s meta l4proto { tcp, udp } flow add @%s counter\n", FW_TABLE, FW_CHAIN_FT_OUT, FW_FLOWTABLE);
	}

	fw_buf_add(buf, "add rule %s %s counter return\n", FW_TABLE, FW_CHAIN_FT_INC);
	fw_buf_add(buf, "add rule %s %s counter return\n", FW_TABLE, FW_CHAIN_FT_OUT);
}

void fw_rate_hooks_batch(struct fw_buf *buf, const char *devices, int replace)
{
	const char *T = FW_RATE_TABLE;
	char list[1100];

	/* A base chain is deleted and added again with the new devices: the per-client
	 * rules are in the regular chains it jumps to, so they are not touched
	 */
	if (replace) {
		fw_buf_add(buf, "flush chain %s %s\n", T, FW_CHAIN_DOWNLOAD_HOOK);
		fw_buf_add(buf, "delete chain %s %s\n", T, FW_CHAIN_DOWNLOAD_HOOK);
		fw_buf_add(buf, "flush chain %s %s\n", T, FW_CHAIN_UPLOAD_HOOK);
		fw_buf_add(buf, "delete chain %s %s\n", T, FW_CHAIN_UPLOAD_HOOK);
	}

	if (devices == NULL || device_list(devices, list, sizeof(list)) != 0) {
		return;
	}

	fw_buf_add(buf, "add chain %s %s { type filter hook egress devices = { %s } priority -500; }\n", T, FW_CHAIN_DOWNLOAD_HOOK, list);
	fw_buf_add(buf, "add rule %s %s jump %s\n", T, FW_CHAIN_DOWNLOAD_HOOK, FW_CHAIN_DOWNLOAD_RATE);
	fw_buf_add(buf, "add chain %s %s { type filter hook ingress devices = { %s } priority -500; }\n", T, FW_CHAIN_UPLOAD_HOOK, list);
	fw_buf_add(buf, "add rule %s %s jump %s\n", T, FW_CHAIN_UPLOAD_HOOK, FW_CHAIN_UPLOAD_RATE);
}

/* The portal redirect chain: the gateway FQDN, the FAS and the redirect of
 * port 80 to the portal, for IPv4 and (at the gateway IPv6 address) IPv6
 */
static void redirect_rules(struct fw_buf *buf, const struct fw_setup *setup, int gw_family)
{
	const char *T = FW_TABLE;
	const char *gw_ip6 = NULL;

	if (gw_family == 4 && setup->gw_ip6 != NULL && fw_addr_family(setup->gw_ip6) == 6 && strchr(setup->gw_ip6, '/') == NULL) {
		gw_ip6 = setup->gw_ip6;
	}

	if (setup->redirect_gw_fqdn) {
		fw_buf_add(buf, "add rule %s %s %s daddr %s tcp dport 80 counter redirect to :%d\n",
			T, FW_CHAIN_REDIRECT, fw_family_word(gw_family), setup->gw_ip, setup->gw_port);

		if (gw_ip6 != NULL) {
			fw_buf_add(buf, "add rule %s %s ip6 daddr %s tcp dport 80 counter redirect to :%d\n",
				T, FW_CHAIN_REDIRECT, gw_ip6, setup->gw_port);
		}
	}

	fw_buf_add(buf, "add rule %s %s meta mark & 0x%x == 0x%x counter return\n", T, FW_CHAIN_REDIRECT, setup->mark_mask, setup->mark_trusted);
	fw_buf_add(buf, "add rule %s %s meta mark & 0x%x == 0x%x counter return\n", T, FW_CHAIN_REDIRECT, setup->mark_mask, setup->mark_authenticated);
	fas_rules(buf, FW_CHAIN_REDIRECT, setup);

	if (gw_family == 4) {
		fw_buf_add(buf, "add rule %s %s tcp dport 80 counter dnat ip to %s:%d\n", T, FW_CHAIN_REDIRECT, setup->gw_ip, setup->gw_port);

		// IPv6 clients go to the portal at the gateway's IPv6 address
		if (gw_ip6 != NULL) {
			fw_buf_add(buf, "add rule %s %s meta nfproto ipv6 tcp dport 80 counter dnat ip6 to [%s]:%d\n", T, FW_CHAIN_REDIRECT, gw_ip6, setup->gw_port);
		}
	} else {
		fw_buf_add(buf, "add rule %s %s tcp dport 80 counter dnat ip6 to [%s]:%d\n", T, FW_CHAIN_REDIRECT, setup->gw_ip, setup->gw_port);
	}

	fw_buf_add(buf, "add rule %s %s counter accept\n", T, FW_CHAIN_REDIRECT);
}

int fw_redirect_batch(struct fw_buf *buf, const struct fw_setup *setup)
{
	int gw_family;

	gw_family = fw_addr_family(setup->gw_ip);

	if (gw_family == 0 || setup->gw_port <= 0 || setup->gw_port > 65535) {
		buf->failed = 1;
		return -1;
	}

	fw_buf_add(buf, "flush chain %s %s\n", FW_TABLE, FW_CHAIN_REDIRECT);
	redirect_rules(buf, setup, gw_family);
	return 0;
}

int fw_setup_batch(struct fw_buf *buf, const struct fw_setup *setup)
{
	const char *gw = setup->gw_interface;
	const char *T = FW_TABLE;
	int gw_family;
	int bad = 0;
	char *u2r;

	gw_family = fw_addr_family(setup->gw_ip);

	if (!name_valid(gw) || gw_family == 0 || setup->gw_port <= 0 || setup->gw_port > 65535) {
		buf->failed = 1;
		return 0;
	}

	// Remove any table left by an earlier run, then build it all again
	fw_buf_add(buf, "add table %s\n", T);
	fw_buf_add(buf, "delete table %s\n", T);
	fw_buf_add(buf, "add table %s\n", T);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_MARKER);

	// The rate limit table, the same way
	fw_buf_add(buf, "add table %s\n", FW_RATE_TABLE);
	fw_buf_add(buf, "delete table %s\n", FW_RATE_TABLE);
	fw_buf_add(buf, "add table %s\n", FW_RATE_TABLE);
	fw_buf_add(buf, "add chain %s %s\n", FW_RATE_TABLE, FW_CHAIN_DOWNLOAD_RATE);
	fw_buf_add(buf, "add chain %s %s\n", FW_RATE_TABLE, FW_CHAIN_UPLOAD_RATE);
	fw_rate_hooks_batch(buf, setup->rate_devices, 0);

	fw_buf_add(buf, "add chain %s %s { type filter hook prerouting priority -150; }\n", T, FW_CHAIN_MANGLE_PRE);
	fw_buf_add(buf, "add chain %s %s { type filter hook forward priority -150; }\n", T, FW_CHAIN_MANGLE_FWD);
	fw_buf_add(buf, "add chain %s %s { type nat hook prerouting priority -100; }\n", T, FW_CHAIN_NAT);
	fw_buf_add(buf, "add chain %s %s { type filter hook input priority -100; }\n", T, FW_CHAIN_INPUT);
	fw_buf_add(buf, "add chain %s %s { type filter hook forward priority -100; }\n", T, FW_CHAIN_FORWARD);
	fw_buf_add(buf, "add chain %s %s { type filter hook input priority 100; }\n", T, FW_CHAIN_INPUT_ALLOW);
	fw_buf_add(buf, "add chain %s %s { type filter hook forward priority 100; }\n", T, FW_CHAIN_FORWARD_ALLOW);

	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_TRUSTED);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_OUTGOING);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_INCOMING);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_REDIRECT);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_TO_INTERNET);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_TO_ROUTER);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_AUTO_TO_ROUTER);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_AUTHENTICATED);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_FT_INC);
	fw_buf_add(buf, "add chain %s %s\n", T, FW_CHAIN_FT_OUT);

	// Marking: trusted MACs, then authenticated clients (both families)
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter jump %s\n", T, FW_CHAIN_MANGLE_PRE, gw, FW_CHAIN_TRUSTED);
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter jump %s\n", T, FW_CHAIN_MANGLE_PRE, gw, FW_CHAIN_OUTGOING);

	// Download: counted and marked per client in ndsINC, then offload
	fw_buf_add(buf, "add rule %s %s oifname \"%s\" counter jump %s\n", T, FW_CHAIN_MANGLE_FWD, gw, FW_CHAIN_INCOMING);
	fw_buf_add(buf, "add rule %s %s oifname \"%s\" counter jump %s\n", T, FW_CHAIN_INCOMING, gw, FW_CHAIN_FT_INC);

	// The portal redirect
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter jump %s\n", T, FW_CHAIN_NAT, gw, FW_CHAIN_REDIRECT);

	redirect_rules(buf, setup, gw_family);

	// Users to the router
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter jump %s\n", T, FW_CHAIN_INPUT, gw, FW_CHAIN_TO_ROUTER);
	fw_buf_add(buf, "add rule %s %s ct state invalid counter drop\n", T, FW_CHAIN_TO_ROUTER);
	fw_buf_add(buf, "add rule %s %s tcp dport %d counter accept\n", T, FW_CHAIN_TO_ROUTER, setup->gw_port);

	// IPv6 neighbour discovery (including duplicate address detection), router solicitation
	// and advertisement, and DHCPv6 are needed on the client link, by clients and by other
	// access points on it, whether they are logged in or not
	fw_buf_add(buf, "add rule %s %s icmpv6 type { nd-neighbor-solicit, nd-neighbor-advert, nd-router-solicit, nd-router-advert, mld-listener-report, mld2-listener-report } counter accept\n", T, FW_CHAIN_TO_ROUTER);

	// The automatic rules, such as a FAS on this router
	fw_buf_add(buf, "add rule %s %s counter jump %s\n", T, FW_CHAIN_TO_ROUTER, FW_CHAIN_AUTO_TO_ROUTER);
	fw_auto_ports_batch(buf, setup->auto_ports, setup->auto_count);

	fw_buf_add(buf, "add rule %s %s udp dport 547 counter accept\n", T, FW_CHAIN_TO_ROUTER);
	fw_buf_add(buf, "add rule %s %s icmp type echo-request limit rate 4/second counter accept\n", T, FW_CHAIN_TO_ROUTER);
	fw_buf_add(buf, "add rule %s %s icmp type echo-request counter drop\n", T, FW_CHAIN_TO_ROUTER);

	u2r = u2r_list(setup->users_to_router);

	if (u2r == NULL) {
		buf->failed = 1;
		return 0;
	}

	bad += fw_ruleset_add(buf, FW_CHAIN_TO_ROUTER, u2r);
	free(u2r);
	fw_buf_add(buf, "add rule %s %s counter reject\n", T, FW_CHAIN_TO_ROUTER);

	// Users to the Internet
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter jump %s\n", T, FW_CHAIN_FORWARD, gw, FW_CHAIN_TO_INTERNET);
	fw_buf_add(buf, "add rule %s %s ct state invalid counter drop\n", T, FW_CHAIN_TO_INTERNET);
	fw_buf_add(buf, "add rule %s %s meta mark & 0x%x == 0x%x counter accept\n", T, FW_CHAIN_TO_INTERNET, setup->mark_mask, setup->mark_trusted);
	fw_buf_add(buf, "add rule %s %s meta mark & 0x%x == 0x%x counter goto %s\n", T, FW_CHAIN_TO_INTERNET, setup->mark_mask, setup->mark_authenticated, FW_CHAIN_AUTHENTICATED);
	fas_rules(buf, FW_CHAIN_TO_INTERNET, setup);
	bad += fw_ruleset_add(buf, FW_CHAIN_TO_INTERNET, setup->preauthenticated_users);
	fw_buf_add(buf, "add rule %s %s counter reject\n", T, FW_CHAIN_TO_INTERNET);

	fw_buf_add(buf, "add rule %s %s counter jump %s\n", T, FW_CHAIN_AUTHENTICATED, FW_CHAIN_FT_OUT);
	bad += fw_ruleset_add(buf, FW_CHAIN_AUTHENTICATED, setup->authenticated_users);

	// What the ruleset does not match is accepted, unless it already ends with allow all
	if (!fw_ruleset_ends_with_accept(setup->authenticated_users)) {
		fw_buf_add(buf, "add rule %s %s counter accept\n", T, FW_CHAIN_AUTHENTICATED);
	}

	// Flow offload
	if (setup->flow_devices != NULL && setup->flow_devices[0] != '\0') {
		fw_flowtable_batch(buf, setup->flow_devices, 0);
	} else {
		fw_flowtable_batch(buf, NULL, 0);
	}

	// Accept, after the system firewall's own rules, what the openNDS rules let through
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter accept comment \"!opennds: allow input\"\n", T, FW_CHAIN_INPUT_ALLOW, gw);
	fw_buf_add(buf, "add rule %s %s iifname \"%s\" counter accept comment \"!opennds: allow forward\"\n", T, FW_CHAIN_FORWARD_ALLOW, gw);

	return bad;
}

int fw_table_destroy(void)
{
	char batch[192];

	snprintf(batch, sizeof(batch), "add table %s\ndelete table %s\nadd table %s\ndelete table %s\n", FW_TABLE, FW_TABLE, FW_RATE_TABLE, FW_RATE_TABLE);
	return fw_nft_batch(batch);
}

int fw_v11_tables_destroy(void)
{
	return fw_nft_batch(
		"add table inet nds_filter\n"
		"delete table inet nds_filter\n"
		"add table inet nds_mangle\n"
		"delete table inet nds_mangle\n"
		"add table inet nds_nat\n"
		"delete table inet nds_nat\n");
}

int fw_table_present(void)
{
	char *argv[] = {"nft", "list", "chain", "inet", "opennds", FW_CHAIN_MARKER, NULL};
	char out[512];
	size_t len = 0;

	if (spawn_capture(argv, out, sizeof(out), &len, FW_NFT_TIMEOUT_MS) == 0) {
		return 1;
	}

	return 0;
}

/* The client's IPv6 addresses for its set: the known ones, and ip if it is IPv6 */
static int client_ip6_elements(const struct fw_client *client, char *out, size_t out_size)
{
	size_t used = 0;
	int count = 0;
	int i;
	int n;

	out[0] = '\0';

	if (client->ip != NULL && fw_addr_family(client->ip) == 6 && strchr(client->ip, '/') == NULL) {
		n = snprintf(out, out_size, "%s", client->ip);

		if (n < 0 || (size_t)n >= out_size) {
			return -1;
		}

		used = n;
		count++;
	}

	for (i = 0; i < client->ip6_count && i < FW_CLIENT_IP6_MAX; i++) {
		if (client->ip6[i] == NULL || fw_addr_family(client->ip6[i]) != 6 || strchr(client->ip6[i], '/') != NULL) {
			continue;
		}

		if (client->ip != NULL && fw_addr_same(client->ip, client->ip6[i])) {
			continue;
		}

		if (count > 0) {
			n = snprintf(out + used, out_size - used, ", %s", client->ip6[i]);
		} else {
			n = snprintf(out + used, out_size - used, "%s", client->ip6[i]);
		}

		if (n < 0 || (size_t)n >= out_size - used) {
			return -1;
		}

		used += n;
		count++;
	}

	return count;
}

/* The IPv4 address of the client, or NULL if it has none */
static const char *client_ip4(const struct fw_client *client)
{
	if (client->ip == NULL || client->ip[0] == '\0') {
		return NULL;
	}

	if (fw_addr_family(client->ip) != 4 || strchr(client->ip, '/') != NULL) {
		return NULL;
	}

	return client->ip;
}

unsigned long long fw_rate_bytes(unsigned long long kbit)
{
	// kbit/s is 1000 bits a second, so 125 bytes
	return kbit * 125;
}

unsigned long long fw_rate_burst(unsigned long long bytes_per_second)
{
	unsigned long long burst = bytes_per_second / 4;

	if (burst < FW_RATE_BURST_MIN) {
		burst = FW_RATE_BURST_MIN;
	}

	return burst;
}

/* The upload (ndsULR) or download (ndsDLR) rate rules of a client over its threshold,
 * and its limit object, in the rate limit table. The client's packets are known by
 * its MAC there, for both families. With no limit there are no rules.
 */
static void client_rate_rules(struct fw_buf *buf, const struct fw_client *client, int upload)
{
	const char *T = FW_RATE_TABLE;
	unsigned long long limit;
	unsigned long long burst;
	unsigned int id = client->id;

	if (upload) {
		limit = client->up_limit;
		burst = client->up_burst;
	} else {
		limit = client->down_limit;
		burst = client->down_burst;
	}

	if (limit == 0) {
		return;
	}

	if (burst == 0) {
		burst = fw_rate_burst(limit);
	}

	if (upload) {
		fw_buf_add(buf, "add limit %s ndsUL_%u { rate %llu bytes/second burst %llu bytes }\n", T, id, limit, burst);
		fw_buf_add(buf, "add rule %s %s ether saddr %s limit name \"ndsUL_%u\" return comment \"ndsc%u\"\n", T, FW_CHAIN_UPLOAD_RATE, client->mac, id, id);
		fw_buf_add(buf, "add rule %s %s ether saddr %s counter drop comment \"ndsc%u\"\n", T, FW_CHAIN_UPLOAD_RATE, client->mac, id);
		return;
	}

	fw_buf_add(buf, "add limit %s ndsDL_%u { rate %llu bytes/second burst %llu bytes }\n", T, id, limit, burst);
	fw_buf_add(buf, "add rule %s %s ether daddr %s limit name \"ndsDL_%u\" return comment \"ndsc%u\"\n", T, FW_CHAIN_DOWNLOAD_RATE, client->mac, id, id);
	fw_buf_add(buf, "add rule %s %s ether daddr %s counter drop comment \"ndsc%u\"\n", T, FW_CHAIN_DOWNLOAD_RATE, client->mac, id);
}

int fw_client_batch(struct fw_buf *buf, const struct fw_client *client)
{
	const char *T = FW_TABLE;
	const char *ip4;
	char elements[FW_CLIENT_IP6_MAX * 48 + 64];
	unsigned int id = client->id;
	int count;

	if (id == 0 || client->mac == NULL || !fw_mac_valid(client->mac)) {
		return -1;
	}

	if (client->ip != NULL && client->ip[0] != '\0') {
		if (fw_addr_family(client->ip) == 0 || strchr(client->ip, '/') != NULL) {
			return -1;
		}
	}

	ip4 = client_ip4(client);
	count = client_ip6_elements(client, elements, sizeof(elements));

	if (count < 0) {
		return -1;
	}

	// The counters, shared by both families, and the IPv6 address set
	fw_buf_add(buf, "add counter %s ndsUP_%u { packets %llu bytes %llu }\n", T, id, client->out_packets, client->out_bytes);
	fw_buf_add(buf, "add counter %s ndsDN_%u { packets %llu bytes %llu }\n", T, id, client->in_packets, client->in_bytes);
	fw_buf_add(buf, "add set %s ndsC6_%u { type ipv6_addr; flags dynamic,timeout; timeout 1d; }\n", T, id);

	if (count > 0) {
		fw_buf_add(buf, "add element %s ndsC6_%u { %s }\n", T, id, elements);
	}

	// Upload: marked and counted. A new IPv6 source address joins the set (not link-local).
	if (ip4 != NULL) {
		fw_buf_add(buf, "insert rule %s %s ether saddr %s ip saddr %s counter name \"ndsUP_%u\" meta mark set meta mark or 0x%x comment \"ndsc%u\"\n",
			T, FW_CHAIN_OUTGOING, client->mac, ip4, id, client->mark, id);
	}

	fw_buf_add(buf, "insert rule %s %s ether saddr %s ip6 saddr != fe80::/10 update @ndsC6_%u { ip6 saddr } counter name \"ndsUP_%u\" meta mark set meta mark or 0x%x comment \"ndsc%u\"\n",
		T, FW_CHAIN_OUTGOING, client->mac, id, id, client->mark, id);

	// Download: the same, by address
	if (ip4 != NULL) {
		fw_buf_add(buf, "insert rule %s %s ip daddr %s counter name \"ndsDN_%u\" meta mark set meta mark or 0x%x comment \"ndsc%u\"\n",
			T, FW_CHAIN_INCOMING, ip4, id, client->mark, id);
	}

	fw_buf_add(buf, "insert rule %s %s ip6 daddr @ndsC6_%u counter name \"ndsDN_%u\" meta mark set meta mark or 0x%x comment \"ndsc%u\"\n",
		T, FW_CHAIN_INCOMING, id, id, client->mark, id);

	// Rate limits, in the rate limit table (a drop when over the limit)
	client_rate_rules(buf, client, 1);
	client_rate_rules(buf, client, 0);

	return 0;
}

/* One rule of a listing, split into words */
struct rule_line {
	char *words[64];
	int count;
	long handle;
};

/* Split one line of "nft -a list" output. Returns 1 for a rule (it ends "# handle N"), 0 for anything else. */
static int parse_line(char *line, struct rule_line *rule)
{
	char *save = NULL;
	char *word;
	char *end;

	rule->count = 0;
	rule->handle = -1;
	word = strtok_r(line, " \t", &save);

	while (word != NULL && rule->count < 64) {
		rule->words[rule->count] = word;
		rule->count++;
		word = strtok_r(NULL, " \t", &save);
	}

	if (rule->count < 4) {
		return 0;
	}

	if (strcmp(rule->words[rule->count - 3], "#") != 0 || strcmp(rule->words[rule->count - 2], "handle") != 0) {
		return 0;
	}

	// A chain or set heading also ends in a handle
	if (strcmp(rule->words[rule->count - 4], "{") == 0) {
		return 0;
	}

	rule->handle = strtol(rule->words[rule->count - 1], &end, 10);

	if (*end != '\0' || rule->handle < 0) {
		return 0;
	}

	rule->count -= 3;
	return 1;
}

/* The address after "ip|ip6 saddr|daddr", or NULL */
static const char *rule_addr(const struct rule_line *rule)
{
	int i;

	for (i = 0; i + 2 < rule->count; i++) {
		if (strcmp(rule->words[i], "ip") != 0 && strcmp(rule->words[i], "ip6") != 0) {
			continue;
		}

		if (strcmp(rule->words[i + 1], "saddr") == 0 || strcmp(rule->words[i + 1], "daddr") == 0) {
			return rule->words[i + 2];
		}
	}

	return NULL;
}

/* The MAC after "ether saddr", or NULL */
static const char *rule_mac(const struct rule_line *rule)
{
	int i;

	for (i = 0; i + 2 < rule->count; i++) {
		if (strcmp(rule->words[i], "ether") == 0 && strcmp(rule->words[i + 1], "saddr") == 0) {
			return rule->words[i + 2];
		}
	}

	return NULL;
}

/* The packets and bytes of the rule's counter. Returns 0, or -1 if it has none. */
static int rule_counter(const struct rule_line *rule, unsigned long long *packets, unsigned long long *bytes)
{
	int i;

	for (i = 0; i + 4 < rule->count; i++) {
		if (strcmp(rule->words[i], "counter") == 0
			&& strcmp(rule->words[i + 1], "packets") == 0
			&& strcmp(rule->words[i + 3], "bytes") == 0) {
			*packets = strtoull(rule->words[i + 2], NULL, 10);
			*bytes = strtoull(rule->words[i + 4], NULL, 10);
			return 0;
		}
	}

	return -1;
}

/* Does the rule match this address, or this MAC? */
static int rule_matches(const struct rule_line *rule, const char *addr)
{
	const char *found;

	if (fw_mac_valid(addr)) {
		found = rule_mac(rule);

		if (found != NULL && strcasecmp(found, addr) == 0) {
			return 1;
		}

		return 0;
	}

	found = rule_addr(rule);

	if (found != NULL && fw_addr_same(found, addr)) {
		return 1;
	}

	return 0;
}

int fw_delete_matching(const char *chain, const char *addr)
{
	struct fw_buf batch;
	struct rule_line rule;
	char *listing;
	char *line;
	char *save = NULL;
	int deleted = 0;

	if (!name_valid(chain) || (fw_addr_family(addr) == 0 && !fw_mac_valid(addr))) {
		return -1;
	}

	listing = fw_list_chain(FW_TABLE, chain);

	if (listing == NULL) {
		return -1;
	}

	fw_buf_init(&batch);
	line = strtok_r(listing, "\n", &save);

	while (line != NULL) {
		if (parse_line(line, &rule) && rule_matches(&rule, addr)) {
			fw_buf_add(&batch, "delete rule %s %s handle %ld\n", FW_TABLE, chain, rule.handle);
			deleted++;
		}

		line = strtok_r(NULL, "\n", &save);
	}

	free(listing);

	if (deleted > 0 && fw_buf_run(&batch) != 0) {
		deleted = -1;
	}

	fw_buf_free(&batch);
	return deleted;
}

/* Is this rule one of client id's (comment "ndscN")? */
static int rule_is_client(const struct rule_line *rule, unsigned int id)
{
	char want[32];
	int i;

	snprintf(want, sizeof(want), "\"ndsc%u\"", id);

	for (i = 0; i + 1 < rule->count; i++) {
		if (strcmp(rule->words[i], "comment") == 0 && strcmp(rule->words[i + 1], want) == 0) {
			return 1;
		}
	}

	return 0;
}

/* Add "delete rule" lines for client id's rules in a chain of table. Returns the number, or -1 if the chain could not be read. */
static int client_rules_delete(struct fw_buf *buf, const char *table, const char *chain, unsigned int id)
{
	struct rule_line rule;
	char *listing;
	char *line;
	char *save = NULL;
	int deleted = 0;

	listing = fw_list_chain(table, chain);

	if (listing == NULL) {
		return -1;
	}

	line = strtok_r(listing, "\n", &save);

	while (line != NULL) {
		if (parse_line(line, &rule) && rule_is_client(&rule, id)) {
			fw_buf_add(buf, "delete rule %s %s handle %ld\n", table, chain, rule.handle);
			deleted++;
		}

		line = strtok_r(NULL, "\n", &save);
	}

	free(listing);
	return deleted;
}

int fw_client_delete(unsigned int id)
{
	const char *chains[] = {FW_CHAIN_OUTGOING, FW_CHAIN_INCOMING};
	const char *rate_chains[] = {FW_CHAIN_UPLOAD_RATE, FW_CHAIN_DOWNLOAD_RATE};
	struct fw_buf batch;
	int deleted = 0;
	int n;
	int rc;
	size_t i;

	if (id == 0) {
		return -1;
	}

	fw_buf_init(&batch);

	for (i = 0; i < sizeof(chains) / sizeof(chains[0]); i++) {
		n = client_rules_delete(&batch, FW_TABLE, chains[i], id);

		if (n < 0) {
			fw_buf_free(&batch);
			return -1;
		}

		deleted += n;
	}

	// A rate limit table that has gone has no rules of the client either
	for (i = 0; i < sizeof(rate_chains) / sizeof(rate_chains[0]); i++) {
		n = client_rules_delete(&batch, FW_RATE_TABLE, rate_chains[i], id);

		if (n > 0) {
			deleted += n;
		}
	}

	// The objects go once nothing uses them; destroy does not fail if one is not there
	fw_buf_add(&batch, "destroy counter %s ndsUP_%u\n", FW_TABLE, id);
	fw_buf_add(&batch, "destroy counter %s ndsDN_%u\n", FW_TABLE, id);
	fw_buf_add(&batch, "destroy set %s ndsC6_%u\n", FW_TABLE, id);
	fw_buf_add(&batch, "destroy limit %s ndsUL_%u\n", FW_RATE_TABLE, id);
	fw_buf_add(&batch, "destroy limit %s ndsDL_%u\n", FW_RATE_TABLE, id);
	rc = fw_buf_run(&batch);
	fw_buf_free(&batch);

	if (rc != 0) {
		return -1;
	}

	return deleted;
}

int fw_client_rate_replace(const struct fw_client *client, int upload)
{
	struct fw_buf batch;
	const char *chain = FW_CHAIN_DOWNLOAD_RATE;
	int n;
	int rc;

	if (client->id == 0 || client->mac == NULL || !fw_mac_valid(client->mac)) {
		return -1;
	}

	if (upload) {
		chain = FW_CHAIN_UPLOAD_RATE;
	}

	fw_buf_init(&batch);
	n = client_rules_delete(&batch, FW_RATE_TABLE, chain, client->id);

	if (n < 0) {
		// The rate limit table has gone
		fw_buf_free(&batch);
		return -1;
	}

	if (upload) {
		fw_buf_add(&batch, "destroy limit %s ndsUL_%u\n", FW_RATE_TABLE, client->id);
	} else {
		fw_buf_add(&batch, "destroy limit %s ndsDL_%u\n", FW_RATE_TABLE, client->id);
	}

	client_rate_rules(&batch, client, upload);
	rc = fw_buf_run(&batch);
	fw_buf_free(&batch);

	if (rc != 0) {
		return -1;
	}

	return 0;
}

int fw_client_add_ip6(unsigned int id, const char *ip6)
{
	char batch[192];

	if (id == 0 || ip6 == NULL || fw_addr_family(ip6) != 6 || strchr(ip6, '/') != NULL) {
		return -1;
	}

	snprintf(batch, sizeof(batch), "add element %s ndsC6_%u { %s }\n", FW_TABLE, id, ip6);
	return fw_nft_batch(batch);
}

int fw_counters_parse(char *listing, fw_counter_cb cb, void *ctx)
{
	char *line;
	char *save = NULL;
	unsigned int id = 0;
	int upload = 0;
	int have = 0;
	int count = 0;
	unsigned long long packets;
	unsigned long long bytes;
	char kind[3];

	line = strtok_r(listing, "\n", &save);

	while (line != NULL) {
		while (*line == ' ' || *line == '\t') {
			line++;
		}

		if (sscanf(line, "counter nds%2[A-Z]_%u {", kind, &id) == 2) {
			have = 0;

			if (strcmp(kind, "UP") == 0) {
				upload = 1;
				have = 1;
			}

			if (strcmp(kind, "DN") == 0) {
				upload = 0;
				have = 1;
			}
		} else if (have && sscanf(line, "packets %llu bytes %llu", &packets, &bytes) == 2) {
			cb(id, upload, packets, bytes, ctx);
			count++;
			have = 0;
		}

		line = strtok_r(NULL, "\n", &save);
	}

	return count;
}

int fw_counters_read(fw_counter_cb cb, void *ctx)
{
	char *argv[] = {"nft", "list", "counters", "table", "inet", "opennds", NULL};
	char *listing;
	int count;

	listing = nft_output(argv);

	if (listing == NULL) {
		return -1;
	}

	count = fw_counters_parse(listing, cb, ctx);
	free(listing);
	return count;
}

int fw_jump_counter(const char *chain, const char *target, unsigned long long *packets, unsigned long long *bytes)
{
	struct rule_line rule;
	char *listing;
	char *line;
	char *save = NULL;
	int rc = -1;
	int i;

	listing = fw_list_chain(FW_TABLE, chain);

	if (listing == NULL) {
		return -1;
	}

	line = strtok_r(listing, "\n", &save);

	while (line != NULL && rc != 0) {
		if (parse_line(line, &rule)) {
			for (i = 0; i + 1 < rule.count; i++) {
				if (strcmp(rule.words[i], "jump") == 0 && strcmp(rule.words[i + 1], target) == 0) {
					rc = rule_counter(&rule, packets, bytes);
					break;
				}
			}
		}

		line = strtok_r(NULL, "\n", &save);
	}

	free(listing);
	return rc;
}

int fw_set_element(int add, const char *set, const char *element)
{
	char batch[256];

	if (!name_valid(set) || (fw_addr_family(element) == 0 && !fw_mac_valid(element))) {
		return -1;
	}

	if (add) {
		snprintf(batch, sizeof(batch), "add element %s %s { %s }\n", FW_TABLE, set, element);
	} else {
		snprintf(batch, sizeof(batch), "delete element %s %s { %s }\n", FW_TABLE, set, element);
	}

	return fw_nft_batch(batch);
}

int fw_trust_batch(struct fw_buf *buf, const char *mac, unsigned int mark)
{
	if (!fw_mac_valid(mac)) {
		return -1;
	}

	fw_buf_add(buf, "add rule %s %s ether saddr %s counter meta mark set meta mark or 0x%x\n", FW_TABLE, FW_CHAIN_TRUSTED, mac, mark);
	return 0;
}

int fw_u2r_chain(const char *gw_interface, char *chain, size_t chain_size)
{
	char *listing;
	char *line;
	char *save = NULL;
	char quoted[80];
	char *jump;
	size_t len;
	int rc = 1;

	if (chain_size > 0) {
		chain[0] = '\0';
	}

	if (!name_valid(gw_interface)) {
		return 1;
	}

	listing = fw_list_chain("inet fw4", "input");

	if (listing == NULL) {
		return -1;
	}

	snprintf(quoted, sizeof(quoted), "\"%s\"", gw_interface);
	line = strtok_r(listing, "\n", &save);

	while (line != NULL && rc != 0) {
		jump = strstr(line, "jump input_");

		if (strstr(line, "iifname") != NULL && strstr(line, quoted) != NULL && jump != NULL) {
			jump += strlen("jump ");
			len = strcspn(jump, " \t");

			if (len > 0 && len < chain_size) {
				memcpy(chain, jump, len);
				chain[len] = '\0';
				rc = 0;
			}
		}

		line = strtok_r(NULL, "\n", &save);
	}

	free(listing);
	return rc;
}

int fw_u2r_present(const char *chain)
{
	char *listing;
	int found = 0;

	if (!name_valid(chain)) {
		return -1;
	}

	listing = fw_list_chain("inet fw4", chain);

	if (listing == NULL) {
		return -1;
	}

	if (strstr(listing, FW_U2R_COMMENT) != NULL) {
		found = 1;
	}

	free(listing);
	return found;
}

int fw_u2r_add(const char *chain)
{
	char batch[256];

	if (!name_valid(chain)) {
		return -1;
	}

	snprintf(batch, sizeof(batch), "insert rule inet fw4 %s counter accept comment \"%s\"\n", chain, FW_U2R_COMMENT);
	return fw_nft_batch(batch);
}

int fw_u2r_remove(void)
{
	struct fw_buf batch;
	struct rule_line rule;
	char *listing;
	char *line;
	char *save = NULL;
	char chain[80] = "";
	int deleted = 0;
	int rc;

	listing = fw_list_table("inet fw4");

	if (listing == NULL) {
		return -1;
	}

	fw_buf_init(&batch);
	line = strtok_r(listing, "\n", &save);

	while (line != NULL) {
		char *trimmed = line;

		while (*trimmed == ' ' || *trimmed == '\t') {
			trimmed++;
		}

		if (strncmp(trimmed, "chain ", 6) == 0) {
			size_t len = strcspn(trimmed + 6, " {");

			if (len < sizeof(chain)) {
				memcpy(chain, trimmed + 6, len);
				chain[len] = '\0';
			}
		} else if (strstr(line, FW_U2R_COMMENT) != NULL && parse_line(line, &rule) && name_valid(chain)) {
			fw_buf_add(&batch, "delete rule inet fw4 %s handle %ld\n", chain, rule.handle);
			deleted++;
		}

		line = strtok_r(NULL, "\n", &save);
	}

	free(listing);
	rc = 0;

	if (deleted > 0) {
		rc = fw_buf_run(&batch);
	}

	fw_buf_free(&batch);

	if (rc != 0) {
		return -1;
	}

	return deleted;
}

int fw_fw4_offload_off(void)
{
	char *fw4_argv[] = {"nft", "list", "chain", "inet", "fw4", "input", NULL};
	char *reload_argv[] = {"/etc/init.d/firewall", "reload", NULL};
	char value[16];
	char out[256];
	size_t len = 0;
	int changed = 0;
	int rc = 0;

	if (cfg_get_option("firewall", "defaults", "flow_offloading", value, sizeof(value)) == 0 && strcmp(value, "1") == 0) {
		if (cfg_commit_option("firewall", "defaults", "flow_offloading", "0") != 0) {
			rc = -1;
		} else {
			changed = 1;
		}
	}

	if (cfg_get_option("firewall", "defaults", "flow_offloading_hw", value, sizeof(value)) == 0 && strcmp(value, "1") == 0) {
		if (cfg_commit_option("firewall", "defaults", "flow_offloading_hw", "0") != 0) {
			rc = -1;
		} else {
			changed = 1;
		}
	}

	if (rc != 0) {
		return -1;
	}

	if (changed == 0) {
		return 0;
	}

	// fw4 reads the new setting when it next starts. Reload it now only if it is running.
	if (spawn_capture(fw4_argv, out, sizeof(out), &len, FW_NFT_TIMEOUT_MS) == 0) {
		spawn_run(reload_argv, FW_RELOAD_TIMEOUT_MS);
	}

	return 1;
}

int fw_auto_port_add(struct fw_auto_port *ports, int count, int port, const char *why)
{
	int i;

	if (port < 1 || port > 65535 || count >= FW_AUTO_PORTS_MAX) {
		return count;
	}

	for (i = 0; i < count; i++) {
		if (ports[i].port == port) {
			return count;
		}
	}

	ports[count].port = port;
	snprintf(ports[count].why, sizeof(ports[count].why), "%s", why);
	return count + 1;
}

int fw_auto_ports_same(const struct fw_auto_port *a, int a_count, const struct fw_auto_port *b, int b_count)
{
	int i;

	if (a_count != b_count) {
		return 0;
	}

	for (i = 0; i < a_count; i++) {
		if (a[i].port != b[i].port || strcmp(a[i].why, b[i].why) != 0) {
			return 0;
		}
	}

	return 1;
}

void fw_auto_ports_batch(struct fw_buf *buf, const struct fw_auto_port *ports, int count)
{
	int i;

	fw_buf_add(buf, "flush chain %s %s\n", FW_TABLE, FW_CHAIN_AUTO_TO_ROUTER);

	for (i = 0; i < count; i++) {
		fw_buf_add(buf, "add rule %s %s tcp dport %d counter accept comment \"%s\"\n",
			FW_TABLE, FW_CHAIN_AUTO_TO_ROUTER, ports[i].port, ports[i].why);
	}
}

int fw_apmond_port(const char *enabled, const char *port, int init_enabled)
{
	long value;
	char *end;

	if (!init_enabled) {
		return 0;
	}

	if (enabled != NULL && strcmp(enabled, "0") == 0) {
		return 0;
	}

	if (port == NULL || port[0] == '\0') {
		return FW_APMOND_DEFAULT_PORT;
	}

	value = strtol(port, &end, 10);

	if (*end != '\0' || value < 1 || value > 65535) {
		return FW_APMOND_DEFAULT_PORT;
	}

	return (int)value;
}
