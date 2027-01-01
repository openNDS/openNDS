/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file dns.c
    @brief dnsmasq settings: gateway FQDN, DHCP option 114, and the walled garden and block list sets
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This replaces dnsconfig.sh and the nftset function of libopennds.sh.
    The legacy ipset fallback and the generic Linux paths are gone:
    dnsmasq is configured through the OpenWrt dhcp config only.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>

#include "lib/dns.h"
#include "lib/cfg.h"
#include "lib/spawn.h"

#define DNS_LIST_BUF 8192
#define DNS_NAME_MAX 64
#define DNS_SECTION_MAX 128
#define DNS_VERSION_TIMEOUT_MS 5000
#define DNS_NFT_TIMEOUT_MS 10000

/* Is word in text, with white space (or the start or end) on both sides? */
static int has_word(const char *text, const char *word)
{
	size_t len = strlen(word);
	const char *at = strstr(text, word);

	while (at != NULL) {
		int starts = (at == text) || isspace((unsigned char)at[-1]);
		int ends = (at[len] == '\0') || isspace((unsigned char)at[len]);

		if (starts && ends) {
			return 1;
		}

		at = strstr(at + 1, word);
	}

	return 0;
}

int dns_dnsmasq_has_nftset(void)
{
	char *argv[] = {"dnsmasq", "--version", NULL};
	char out[4096];
	size_t len = 0;

	if (spawn_capture(argv, out, sizeof(out), &len, DNS_VERSION_TIMEOUT_MS) != 0) {
		return 0;
	}

	return has_word(out, "nftset");
}

int dns_fqdn_lists_configured(void)
{
	char *buf;
	int found = 0;

	buf = malloc(DNS_LIST_BUF);

	if (buf == NULL) {
		return 0;
	}

	// 0 means the list has values; -1 (too long to read) also means it is set
	if (cfg_get_list("opennds", "opennds", "walledgarden_fqdn_list", " ", buf, DNS_LIST_BUF) != 1) {
		found = 1;
	} else if (cfg_get_list("opennds", "opennds", "blocklist_fqdn_list", " ", buf, DNS_LIST_BUF) != 1) {
		found = 1;
	}

	free(buf);
	return found;
}

int dns_dnsmasq(const char *action)
{
	char *argv[] = {DNS_DNSMASQ_INIT, (char *)action, NULL};

	if (strcmp(action, "reload") != 0 && strcmp(action, "restart") != 0) {
		return -1;
	}

	if (spawn_run(argv, DNS_DNSMASQ_TIMEOUT_MS) != 0) {
		return -1;
	}

	return 0;
}

/* Is there an executable called name in PATH? (as the shell "type name") */
static int program_in_path(const char *name)
{
	const char *path = getenv("PATH");
	char *copy;
	char *dir;
	char *save = NULL;
	char full[512];
	int found = 0;

	if (path == NULL || path[0] == '\0') {
		path = "/usr/sbin:/usr/bin:/sbin:/bin";
	}

	copy = strdup(path);

	if (copy == NULL) {
		return 0;
	}

	for (dir = strtok_r(copy, ":", &save); dir != NULL; dir = strtok_r(NULL, ":", &save)) {
		snprintf(full, sizeof(full), "%s/%s", dir, name);

		if (access(full, X_OK) == 0) {
			found = 1;
			break;
		}
	}

	free(copy);
	return found;
}

int dns_revert(void)
{
	if (program_in_path("mesh11sd")) {
		return 1;
	}

	if (cfg_pending_revert("dhcp") != 0) {
		return -1;
	}

	return 0;
}

int dns_dnsmasq_section(const char *gw_if, char *section, size_t section_size, char *zone, size_t zone_size)
{
	char found_zone[DNS_SECTION_MAX] = "";
	int rc;

	if (gw_if != NULL && gw_if[0] != '\0') {
		if (cfg_find_section("network", NULL, "device", gw_if, found_zone, sizeof(found_zone)) != 0) {
			found_zone[0] = '\0';
		}
	}

	if (zone != NULL && zone_size > 0) {
		snprintf(zone, zone_size, "%s", found_zone);
	}

	rc = 1;

	if (found_zone[0] != '\0') {
		rc = cfg_find_section("dhcp", "dnsmasq", "interface", found_zone, section, section_size);
	}

	if (rc != 0) {
		rc = cfg_find_section("dhcp", "dnsmasq", NULL, NULL, section, section_size);
	}

	if (rc != 0) {
		return -1;
	}

	return 0;
}

int dns_gateway_fqdn(const char *gw_if, const char *gw_ip, const char *gw_fqdn)
{
	char section[DNS_SECTION_MAX];
	char first[DNS_SECTION_MAX];
	char entry[512];
	int n;

	if (gw_ip == NULL || gw_fqdn == NULL || gw_ip[0] == '\0' || gw_fqdn[0] == '\0') {
		return -1;
	}

	if (strchr(gw_fqdn, '/') != NULL || strchr(gw_ip, '/') != NULL) {
		return -1;
	}

	n = snprintf(entry, sizeof(entry), "/%s/%s", gw_fqdn, gw_ip);

	if (n < 0 || (size_t)n >= sizeof(entry)) {
		return -1;
	}

	if (dns_dnsmasq_section(gw_if, section, sizeof(section), NULL, 0) != 0) {
		return -1;
	}

	// Remove it first, so it is never in the list twice
	cfg_pending_del_list("dhcp", section, "address", entry);

	if (cfg_pending_add_list("dhcp", section, "address", entry) != 0) {
		return -1;
	}

	// Remove a leftover from earlier versions, which always wrote to the first dnsmasq section
	if (cfg_find_section("dhcp", "dnsmasq", NULL, NULL, first, sizeof(first)) == 0) {
		if (strcmp(first, section) != 0) {
			cfg_pending_del_list("dhcp", first, "address", entry);
		}
	}

	return 0;
}

int dns_gateway_fqdn_remove(const char *gw_if, const char *gw_ip, const char *gw_fqdn)
{
	char section[DNS_SECTION_MAX];
	char entry[512];
	int n;

	if (gw_ip == NULL || gw_fqdn == NULL || gw_ip[0] == '\0' || gw_fqdn[0] == '\0') {
		return -1;
	}

	n = snprintf(entry, sizeof(entry), "/%s/%s", gw_fqdn, gw_ip);

	if (n < 0 || (size_t)n >= sizeof(entry)) {
		return -1;
	}

	if (dns_dnsmasq_section(gw_if, section, sizeof(section), NULL, 0) != 0) {
		return -1;
	}

	cfg_pending_del_list("dhcp", section, "address", entry);
	return 0;
}

int dns_captive_portal_url(const char *gw_if, const char *name)
{
	char zone[DNS_SECTION_MAX] = "";
	char value[512];
	char *list;
	char *item;
	char *save = NULL;
	int n;
	int rc;

	if (name == NULL || name[0] == '\0') {
		return 0;
	}

	if (gw_if != NULL && gw_if[0] != '\0') {
		if (cfg_find_section("network", NULL, "device", gw_if, zone, sizeof(zone)) != 0) {
			zone[0] = '\0';
		}
	}

	if (zone[0] == '\0') {
		return 1;
	}

	n = snprintf(value, sizeof(value), "114,http://%s", name);

	if (n < 0 || (size_t)n >= sizeof(value)) {
		return -1;
	}

	// Remove earlier option 114 entries
	list = malloc(DNS_LIST_BUF);

	if (list == NULL) {
		return -1;
	}

	if (cfg_get_section_list("dhcp", zone, "dhcp_option_force", "\n", list, DNS_LIST_BUF) == 0) {
		for (item = strtok_r(list, "\n", &save); item != NULL; item = strtok_r(NULL, "\n", &save)) {
			if (strncmp(item, "114,", 4) == 0) {
				cfg_pending_del_list("dhcp", zone, "dhcp_option_force", item);
			}
		}
	}

	free(list);

	rc = cfg_pending_add_list("dhcp", zone, "dhcp_option_force", value);

	if (rc < 0) {
		return -1;
	}

	return rc;
}

int dns_fqdn_valid(const char *fqdn)
{
	size_t len = strlen(fqdn);
	size_t i;

	if (len == 0 || len > 253) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)fqdn[i];

		if (!isalnum(c) && c != '.' && c != '-' && c != '_' && c != '*') {
			return 0;
		}
	}

	return 1;
}

/* A number from 1 to 65535, digits only */
static int port_number_valid(const char *start, size_t len)
{
	long value = 0;
	size_t i;

	if (len == 0 || len > 5) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if (!isdigit((unsigned char)start[i])) {
			return 0;
		}

		value = value * 10 + (start[i] - '0');
	}

	return value >= 1 && value <= 65535;
}

int dns_port_valid(const char *port)
{
	const char *dash = strchr(port, '-');

	if (dash == NULL) {
		return port_number_valid(port, strlen(port));
	}

	if (!port_number_valid(port, (size_t)(dash - port))) {
		return 0;
	}

	return port_number_valid(dash + 1, strlen(dash + 1));
}

/* Set names are used in nft commands and uci: lower case letters, digits and '_' */
static int set_name_valid(const char *name)
{
	size_t len = strlen(name);
	size_t i;

	if (len == 0 || len > 32) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if (!islower((unsigned char)name[i]) && !isdigit((unsigned char)name[i]) && name[i] != '_') {
			return 0;
		}
	}

	return 1;
}

int dns_set_nft_batch(const char *name, const char *ports, const char *verdict, char *out, size_t out_size)
{
	char dport[1024] = "";
	int n;

	if (!set_name_valid(name)) {
		return -1;
	}

	if (strcmp(verdict, "accept") != 0 && strcmp(verdict, "drop") != 0 && strcmp(verdict, "reject") != 0) {
		return -1;
	}

	if (ports != NULL && ports[0] != '\0') {
		n = snprintf(dport, sizeof(dport), " tcp dport { %s }", ports);

		if (n < 0 || (size_t)n >= sizeof(dport)) {
			return -1;
		}
	}

	n = snprintf(out, out_size,
		"add set inet opennds %s { type ipv4_addr; size %d; }\n"
		"add set inet opennds %s6 { type ipv6_addr; size %d; }\n"
		"insert rule inet opennds ndsNET counter ip daddr @%s%s %s\n"
		"insert rule inet opennds ndsNET counter ip6 daddr @%s6%s %s\n",
		name, DNS_SET_SIZE,
		name, DNS_SET_SIZE,
		name, dport, verdict,
		name, dport, verdict
	);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

/* Add word to a space separated list, quietly stopping when it is full */
static void note_invalid(struct dns_set_result *result, const char *word)
{
	size_t used = strlen(result->invalid);
	size_t len = strlen(word);

	if (used + len + 2 > sizeof(result->invalid)) {
		return;
	}

	if (used > 0) {
		result->invalid[used] = ' ';
		used++;
	}

	memcpy(result->invalid + used, word, len + 1);
}

/* Remove quote characters, as v11 did for the port list */
static void strip_quotes(char *str)
{
	char *from = str;
	char *to = str;

	while (*from != '\0') {
		if (*from != '\'' && *from != '"') {
			*to = *from;
			to++;
		}

		from++;
	}

	*to = '\0';
}

/* The valid ports of <name>_port_list, joined with ", " */
static int read_ports(const char *name, char *ports, size_t ports_size, struct dns_set_result *result)
{
	char option[DNS_NAME_MAX];
	char *list;
	char *word;
	char *save = NULL;
	size_t used = 0;
	size_t len;

	ports[0] = '\0';
	snprintf(option, sizeof(option), "%s_port_list", name);
	list = malloc(DNS_LIST_BUF);

	if (list == NULL) {
		return -1;
	}

	if (cfg_get_list("opennds", "opennds", option, " ", list, DNS_LIST_BUF) < 0) {
		free(list);
		return -1;
	}

	for (word = strtok_r(list, " \t\n", &save); word != NULL; word = strtok_r(NULL, " \t\n", &save)) {
		strip_quotes(word);

		if (word[0] == '\0') {
			continue;
		}

		if (!dns_port_valid(word)) {
			note_invalid(result, word);
			continue;
		}

		len = strlen(word);

		if (used + len + 3 > ports_size) {
			free(list);
			return -1;
		}

		if (used > 0) {
			memcpy(ports + used, ", ", 2);
			used += 2;
		}

		memcpy(ports + used, word, len + 1);
		used += len;
	}

	free(list);
	return 0;
}

/* The valid FQDNs of list into kept (same size), space separated; the others are noted as invalid */
static void keep_valid_fqdns(char *list, char *kept, struct dns_set_result *result)
{
	char *word;
	char *save = NULL;
	size_t used = 0;
	size_t len;

	kept[0] = '\0';

	for (word = strtok_r(list, " \t\n", &save); word != NULL; word = strtok_r(NULL, " \t\n", &save)) {
		if (!dns_fqdn_valid(word)) {
			note_invalid(result, word);
			continue;
		}

		len = strlen(word);

		if (used > 0) {
			kept[used] = ' ';
			used++;
		}

		memcpy(kept + used, word, len + 1);
		used += len;
		result->fqdns++;
	}
}

int dns_set_setup(const char *name, const char *verdict, struct dns_set_result *result)
{
	char option[DNS_NAME_MAX];
	char section[DNS_NAME_MAX];
	char set6[DNS_NAME_MAX];
	char ports[1024];
	char batch[2048];
	char nft_out[1024];
	char *nft_argv[] = {"nft", "-f", "-", NULL};
	char *list;
	char *kept;
	char *word;
	char *save = NULL;
	size_t nft_len = 0;
	int rc = 0;

	memset(result, 0, sizeof(*result));

	if (!set_name_valid(name)) {
		return -1;
	}

	snprintf(option, sizeof(option), "%s_fqdn_list", name);
	snprintf(section, sizeof(section), "nds_%s", name);
	snprintf(set6, sizeof(set6), "%s6", name);

	list = malloc(DNS_LIST_BUF);

	if (list == NULL) {
		return -1;
	}

	if (cfg_get_list("opennds", "opennds", option, " ", list, DNS_LIST_BUF) < 0) {
		free(list);
		return -1;
	}

	kept = malloc(DNS_LIST_BUF);

	if (kept == NULL) {
		free(list);
		return -1;
	}

	keep_valid_fqdns(list, kept, result);
	free(list);
	list = kept;

	if (result->fqdns == 0) {
		free(list);
		return 0;
	}

	if (read_ports(name, ports, sizeof(ports), result) != 0) {
		free(list);
		return -1;
	}

	if (dns_set_nft_batch(name, ports, verdict, batch, sizeof(batch)) != 0) {
		free(list);
		return -1;
	}

	if (spawn_pipe(nft_argv, batch, nft_out, sizeof(nft_out), &nft_len, DNS_NFT_TIMEOUT_MS) != 0) {
		free(list);
		return -1;
	}

	// The dnsmasq start script turns this into --nftset=/<fqdns>/4#inet#opennds#<name>,6#inet#opennds#<name>6
	cfg_pending_delete("dhcp", section, NULL);

	if (cfg_pending_section("dhcp", section, "ipset") != 0) {
		rc = -1;
	}

	if (rc == 0 && cfg_pending_add_list("dhcp", section, "name", name) != 0) {
		rc = -1;
	}

	if (rc == 0 && cfg_pending_add_list("dhcp", section, "name", set6) != 0) {
		rc = -1;
	}

	if (rc == 0 && cfg_pending_option("dhcp", section, "table", "opennds") != 0) {
		rc = -1;
	}

	if (rc == 0 && cfg_pending_option("dhcp", section, "table_family", "inet") != 0) {
		rc = -1;
	}

	for (word = strtok_r(list, " ", &save); rc == 0 && word != NULL; word = strtok_r(NULL, " ", &save)) {
		if (cfg_pending_add_list("dhcp", section, "domain", word) != 0) {
			rc = -1;
		}
	}

	free(list);
	return rc;
}

int dns_set_remove(const char *name)
{
	char section[DNS_NAME_MAX];

	if (!set_name_valid(name)) {
		return -1;
	}

	snprintf(section, sizeof(section), "nds_%s", name);
	return cfg_pending_delete("dhcp", section, NULL);
}
