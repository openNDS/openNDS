/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_emailcheck.c
    @brief Tests for src/lib/emailcheck.c: address syntax, the old minimum lengths and the block lists
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lib/emailcheck.h"
#include "test_common.h"

static int warnings;

static void count_warning(const char *text)
{
	(void)text;
	warnings++;
}

static void test_syntax(void)
{
	char long_local[80];
	char long_addr[160];

	check(emailcheck_syntax_ok("rob@blue-wave.net"), "a plain address is fine");
	check(emailcheck_syntax_ok("First.Last+tag_1%x-y@Mail.Example.co.uk"), "letters, digits and . _ % + - before the @");
	check(emailcheck_syntax_ok("a@xn--bcher-kva.example"), "a punycode domain is fine");
	check(!emailcheck_syntax_ok(""), "empty: refused");
	check(!emailcheck_syntax_ok(NULL), "NULL: refused");
	check(!emailcheck_syntax_ok("rob.blue-wave.net"), "no @: refused");
	check(!emailcheck_syntax_ok("rob@@blue-wave.net"), "two @: refused");
	check(!emailcheck_syntax_ok("a@b@blue-wave.net"), "two @ apart: refused");
	check(!emailcheck_syntax_ok("@blue-wave.net"), "nothing before the @: refused");
	check(!emailcheck_syntax_ok("rob@"), "nothing after the @: refused");
	check(!emailcheck_syntax_ok("rob@localhost"), "a domain with no dot: refused");
	check(!emailcheck_syntax_ok("rob@blue..net"), "an empty label: refused");
	check(!emailcheck_syntax_ok("rob@.blue.net"), "a domain starting with a dot: refused");
	check(!emailcheck_syntax_ok("rob@blue.net."), "a domain ending with a dot: refused");
	check(!emailcheck_syntax_ok("rob@-blue.net"), "a label starting with -: refused");
	check(!emailcheck_syntax_ok("rob@blue-.net"), "a label ending with -: refused");
	check(!emailcheck_syntax_ok("rob@blue_wave.net"), "_ in the domain: refused");
	check(!emailcheck_syntax_ok("r..ob@blue.net"), "two dots in a row: refused");
	check(!emailcheck_syntax_ok(".rob@blue.net"), "a dot first: refused");
	check(!emailcheck_syntax_ok("rob.@blue.net"), "a dot before the @: refused");
	check(!emailcheck_syntax_ok("ro b@blue.net"), "a space: refused");
	check(!emailcheck_syntax_ok("\"rob\"@blue.net"), "quotes: refused");
	check(!emailcheck_syntax_ok("<rob>@blue.net"), "angle brackets: refused");
	check(!emailcheck_syntax_ok("rob@blue.net\r\nRCPT TO:<x@y.z>"), "CR LF: refused");
	check(!emailcheck_syntax_ok("rob\\@blue.net"), "a backslash: refused");
	check(!emailcheck_syntax_ok("r\xc3\xb6\x62@blue.net"), "non-ASCII before the @: refused");

	memset(long_local, 'a', 64);
	long_local[64] = '\0';
	snprintf(long_addr, sizeof(long_addr), "%s@example.com", long_local);
	check(emailcheck_syntax_ok(long_addr), "64 characters before the @: fine");

	memset(long_local, 'a', 65);
	long_local[65] = '\0';
	snprintf(long_addr, sizeof(long_addr), "%s@example.com", long_local);
	check(!emailcheck_syntax_ok(long_addr), "65 characters before the @: refused");

	memset(long_addr, 0, sizeof(long_addr));
	memset(long_addr, 'b', 60);
	strcat(long_addr, "@");
	memset(long_addr + 61, 'c', 63);
	strcat(long_addr, ".example.com");
	check(strlen(long_addr) == 136 && !emailcheck_syntax_ok(long_addr), "more than 128 in total: refused");
}

static void test_lengths(void)
{
	char local[EMAILCHECK_ADDR_MAX + 1];
	char domain[EMAILCHECK_ADDR_MAX + 1];
	char provider[EMAILCHECK_ADDR_MAX + 1];

	check(emailcheck_split("M.Mouse@Mail.Disney.CO.UK", local, domain, provider) == 0, "split works");
	check(strcmp(local, "m.mouse") == 0, "the part before the @ in lower case");
	check(strcmp(domain, "mail.disney.co.uk") == 0, "the domain in lower case");
	check(strcmp(provider, "mail") == 0, "the provider is the first label only, as the old portal did");

	check(emailcheck_length_ok("ab", "example"), "2 before the @ at another provider: fine");
	check(!emailcheck_length_ok("a", "example"), "1 before the @: refused");
	check(!emailcheck_length_ok("rob", "x"), "a one letter provider: refused");
	check(!emailcheck_length_ok("abcde", "gmail"), "5 before the @ at gmail: refused");
	check(emailcheck_length_ok("abcdef", "gmail"), "6 before the @ at gmail: fine");
	check(!emailcheck_length_ok("abcde", "me"), "5 before the @ at me: refused");
	check(!emailcheck_length_ok("abcde", "googlemail"), "googlemail is a big provider");
	check(emailcheck_length_ok("abcde", "gmailx"), "only exact provider names count");
}

static void test_lists(void)
{
	struct emailcheck_lists lists;
	char entry[EMAILCHECK_ENTRY_MAX + 1];
	char reason[200];
	const char *shipped =
		"# shipped\n"
		"user:test\n"
		"user:info\n"
		"user:m.mouse   # a comment after an entry\n"
		"provider:gnail\n"
		"provider:mailinator\n"
		"  domain:spam.example  \r\n"
		"domain:*.junk.example\n"
		"Fred@Example.ORG\n"
		"allow:user:test\n"
		"\n";
	const char *operator_list =
		"# operator\n"
		"allow:user:info\n"
		"allow:user:nothing\n"
		"user:boss\n"
		"bad entry with spaces\n"
		"provider:has.dot\n"
		"domain:\n"
		"user:\n"
		"provider:gnail\n";

	emailcheck_lists_init(&lists);
	warnings = 0;
	check(emailcheck_lists_add_text(&lists, shipped, 0, count_warning) == 8, "8 shipped entries (allow: in the shipped list is ignored)");
	check(emailcheck_lists_add_text(&lists, operator_list, 1, count_warning) == 4, "4 operator entries: 2 allow and 2 block");
	check(warnings == 4, "4 bad operator entries warned about");
	emailcheck_lists_sort(&lists);
	check(lists.blocked.count == 2 && lists.allowed.count == 2 && lists.shipped.count == 8, "the lists hold what was added");

	check(emailcheck_listed(&lists, "test@example.com", entry, sizeof(entry)), "user:test blocks test@ at any domain");
	check(strcmp(entry, "user:test") == 0, "the entry that matched is given");
	check(emailcheck_listed(&lists, "TEST@Example.com", NULL, 0), "matching is not case sensitive");
	check(!emailcheck_listed(&lists, "info@example.com", NULL, 0), "allow:user:info in the operator list allows a shipped entry");
	check(emailcheck_listed(&lists, "m.mouse@disney.com", NULL, 0), "m.mouse@disney.com is blocked by the part before the @, as the old portal did");
	check(emailcheck_listed(&lists, "someone1@gnail.com", NULL, 0), "provider:gnail blocks gnail.com");
	check(emailcheck_listed(&lists, "someone1@gnail.co.uk", NULL, 0), "provider:gnail blocks gnail.co.uk");
	check(!emailcheck_listed(&lists, "someone1@mail.gnail.com", NULL, 0), "provider: is the first label only");
	check(emailcheck_listed(&lists, "a1@spam.example", NULL, 0), "domain: blocks the whole domain");
	check(!emailcheck_listed(&lists, "a1@sub.spam.example", NULL, 0), "domain: does not block a subdomain");
	check(emailcheck_listed(&lists, "a1@x.junk.example", NULL, 0), "domain:*. blocks a subdomain");
	check(emailcheck_listed(&lists, "a1@y.x.junk.example", NULL, 0), "domain:*. blocks a deeper subdomain");
	check(!emailcheck_listed(&lists, "a1@junk.example", NULL, 0), "domain:*. does not block the domain itself");
	check(emailcheck_listed(&lists, "fred@example.org", NULL, 0), "a full address entry");
	check(!emailcheck_listed(&lists, "fredx@example.org", NULL, 0), "no regular expressions: only the exact address");
	check(!emailcheck_listed(&lists, "fred@examplexorg.org", NULL, 0), "a dot is not a wildcard");
	check(emailcheck_listed(&lists, "boss@example.com", NULL, 0), "an operator block entry");
	check(!emailcheck_listed(&lists, "rob@blue-wave.net", NULL, 0), "an address in no list");
	check(!emailcheck_listed(NULL, "test@example.com", NULL, 0), "no lists: nothing is blocked");

	check(emailcheck_address(&lists, "rob@blue-wave.net", reason, sizeof(reason)) == EMAILCHECK_OK, "the whole check: fine");
	check(emailcheck_address(&lists, "rob@blue wave.net", reason, sizeof(reason)) == EMAILCHECK_SYNTAX && strcmp(reason, "syntax") == 0, "the whole check: syntax");
	check(emailcheck_address(&lists, "abc@gmail.com", reason, sizeof(reason)) == EMAILCHECK_SHORT && strcmp(reason, "short") == 0, "the whole check: short");
	check(emailcheck_address(&lists, "test@blue-wave.net", reason, sizeof(reason)) == EMAILCHECK_LISTED && strcmp(reason, "list user:test") == 0, "the whole check: listed, with the entry");

	emailcheck_lists_free(&lists);
	check(lists.total == 0 && lists.shipped.entry == NULL, "freed");
}

static void test_files(void)
{
	struct emailcheck_lists lists;
	char shipped_path[] = "/tmp/test_emailcheck_shipped_XXXXXX";
	char operator_path[] = "/tmp/test_emailcheck_operator_XXXXXX";
	int fd;
	FILE *fp;
	int i;
	int ok = 1;

	emailcheck_lists_init(&lists);
	check(emailcheck_lists_load(&lists, "/nonexistent/a", "/nonexistent/b", NULL) == -1, "no files: -1");

	// The shipped list as installed
	check(emailcheck_lists_load(&lists, "resources/email/email_blocklist.default", "resources/email/email_blocklist", count_warning) == 0, "the shipped files load");
	check(lists.shipped.count == 66, "the shipped list has the 35 user and 31 provider entries of the old portal");
	check(lists.blocked.count == 0 && lists.allowed.count == 0, "the operator list as installed has only comments");
	check(emailcheck_listed(&lists, "noone@example.com", NULL, 0), "shipped: noone@");
	check(emailcheck_listed(&lists, "someone1@yopmail.com", NULL, 0), "shipped: provider:yopmail");
	check(emailcheck_listed(&lists, "someone1@mailinator.net", NULL, 0), "shipped: provider:mailinator");
	check(!emailcheck_listed(&lists, "robwhite@gmail.com", NULL, 0), "shipped: a normal gmail address is fine");

	fd = mkstemp(shipped_path);
	check(fd >= 0, "temporary file");
	fp = fdopen(fd, "w");
	fprintf(fp, "user:test\n");
	fclose(fp);

	fd = mkstemp(operator_path);
	check(fd >= 0, "temporary file");
	fp = fdopen(fd, "w");

	// More than 5000 entries in all: the rest are ignored
	for (i = 0; i < 5005; i++) {
		fprintf(fp, "user:u%d\n", i);
	}

	fclose(fp);
	warnings = 0;
	check(emailcheck_lists_load(&lists, shipped_path, operator_path, count_warning) == 0, "large list loads");
	check(lists.total == 5000, "at most 5000 entries");
	check(warnings == 6, "a warning for each entry over the limit");
	check(lists.shipped_mtime != 0 && lists.operator_mtime != 0, "modification times are kept");

	for (i = 0; i < 4999; i += 97) {
		char addr[64];

		snprintf(addr, sizeof(addr), "u%d@example.com", i);

		if (!emailcheck_listed(&lists, addr, NULL, 0)) {
			ok = 0;
		}
	}

	check(ok, "entries of a big list are found");
	emailcheck_lists_free(&lists);
	unlink(shipped_path);
	unlink(operator_path);
}

int main(void)
{
	test_syntax();
	test_lengths();
	test_lists();
	test_files();
	return finish("emailcheck");
}
