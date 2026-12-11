/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file emailcheck.h
    @brief The check on an email address typed on the login page: syntax, the old minimum
    lengths, and the email block lists
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Used for every field of type email (login option 2 and the fields of a login option 5 theme).

    Two block lists are read, and an entry in either blocks:

      /usr/lib/opennds/email_blocklist.default   shipped, replaced on upgrade
      /etc/opennds/email_blocklist               the operator's own (a conffile)

    One entry per line, # starts a comment, entries are not case sensitive:

      user:<local part>     this part before the @, at any domain
      provider:<label>      this first label of the domain (gnail matches gnail.com and gnail.co.uk)
      domain:<domain>       this whole domain
      domain:*.<domain>     the subdomains of this domain (the only wildcard)
      <address>             this exact address
      allow:<entry>         operator list only: allow this entry of the shipped list

    There are no regular expressions. The lists are kept sorted, so a check is a few binary searches.
*/

#ifndef _NDS_EMAILCHECK_H_
#define _NDS_EMAILCHECK_H_

#include <stddef.h>
#include <time.h>

#define EMAILCHECK_DEFAULT_LIST "/usr/lib/opennds/email_blocklist.default"
#define EMAILCHECK_OPERATOR_LIST "/etc/opennds/email_blocklist"

/** @brief The longest address, and the longest part before the @ */
#define EMAILCHECK_ADDR_MAX 128
#define EMAILCHECK_LOCAL_MAX 64

/** @brief At most this many entries, and this many bytes, for both list files together */
#define EMAILCHECK_ENTRIES_MAX 5000
#define EMAILCHECK_BYTES_MAX (256 * 1024)

/** @brief The longest entry, including its prefix */
#define EMAILCHECK_ENTRY_MAX 160

/* Results of emailcheck_address */
#define EMAILCHECK_OK 0
/** @brief The address is not a valid address (the login page says "not valid") */
#define EMAILCHECK_SYNTAX 1
/** @brief Too short, by the old portal's rules (refused as blocked) */
#define EMAILCHECK_SHORT 2
/** @brief In a block list (refused as blocked) */
#define EMAILCHECK_LISTED 3

/** @brief A sorted list of entries */
struct emailcheck_list {
	char **entry;
	int count;
	int size;
};

/** @brief The shipped list, the operator's block entries, and the operator's allow: entries */
struct emailcheck_lists {
	struct emailcheck_list shipped;
	struct emailcheck_list blocked;
	struct emailcheck_list allowed;
	int total;		/**< entries kept, all lists together */
	size_t bytes;		/**< bytes read, both files together */
	time_t shipped_mtime;	/**< modification times when read (0: no file) */
	time_t operator_mtime;
};

/**
 * @brief Check the form of an address
 *
 * Exactly one @ with something on both sides; the part before the @ at most 64 bytes, of letters,
 * digits and . _ % + -, not starting or ending with a dot and with no two dots in a row; the domain
 * has at least one dot, and each label is letters, digits and -, not empty, not starting or ending
 * with -, at most 63 bytes; at most 128 bytes in total.
 * Returns 1 if the address is fine, 0 if not.
 */
int emailcheck_syntax_ok(const char *addr);

/**
 * @brief Split a checked address into lower case parts
 *
 * local gets the part before the @, domain the part after it, provider the first label of the
 * domain. Each buffer must be at least EMAILCHECK_ADDR_MAX + 1 bytes. Returns 0, or -1.
 */
int emailcheck_split(const char *addr, char *local, char *domain, char *provider);

/**
 * @brief The old portal's minimum lengths
 *
 * Part before the @ shorter than 2, or first label of the domain shorter than 2: refused. For the
 * big providers (first label gmail, googlemail, google, yahoo, aol, hotmail, live, mail, email,
 * mac, me) the part before the @ must be at least 6 long. Returns 1 if the address is long enough.
 */
int emailcheck_length_ok(const char *local, const char *provider);

void emailcheck_lists_init(struct emailcheck_lists *lists);
void emailcheck_lists_free(struct emailcheck_lists *lists);

/**
 * @brief Add the entries of a list file's text
 *
 * is_operator is 1 for /etc/opennds/email_blocklist: its entries go to blocked, and its allow:
 * entries to allowed. For the shipped list (0) entries go to shipped and allow: lines are ignored.
 * An entry that is not good, or over the limits, is left out and warn (if not NULL) is called.
 * Call emailcheck_lists_sort when all the text has been added. Returns the number of entries added.
 */
int emailcheck_lists_add_text(struct emailcheck_lists *lists, const char *text, int is_operator, void (*warn)(const char *text));

/** @brief Sort the lists and drop repeated entries, so they can be searched */
void emailcheck_lists_sort(struct emailcheck_lists *lists);

/**
 * @brief Read both list files (a missing file is an empty list) into lists, which are freed first
 *
 * Returns 0, or -1 if neither file could be read.
 */
int emailcheck_lists_load(struct emailcheck_lists *lists, const char *shipped_path, const char *operator_path, void (*warn)(const char *text));

/**
 * @brief Is this checked address blocked by a list?
 *
 * The keys looked up are: the address, user:<local part>, provider:<first label>, domain:<domain>
 * and domain:*.<parent> for each parent of the domain. A shipped entry is ignored if the operator
 * list allows it. If blocked, entry (if not NULL) gets the entry that matched.
 * Returns 1 if blocked, 0 if not.
 */
int emailcheck_listed(const struct emailcheck_lists *lists, const char *addr, char *entry, size_t entry_size);

/**
 * @brief The whole check: syntax, minimum lengths, then the lists (which may be NULL)
 *
 * reason (if not NULL) gets a short text for the log, such as "list user:test" or "short".
 * Returns EMAILCHECK_OK, EMAILCHECK_SYNTAX, EMAILCHECK_SHORT or EMAILCHECK_LISTED.
 */
int emailcheck_address(const struct emailcheck_lists *lists, const char *addr, char *reason, size_t reason_size);

#endif /* _NDS_EMAILCHECK_H_ */
