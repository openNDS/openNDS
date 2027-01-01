/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailstate.h
    @brief What the email features remember, in RAM only: the local cache of addresses and MAC
    addresses, the job queue, the rate limits and the operator digest
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Nothing here is written to flash. Addresses and MAC addresses are kept as SHA-256 hashes. The
    one exception is an address that is waiting for a possible bounce (pending): the mailbox must be
    searched for it, so it is kept in RAM, in this process only, until it is settled (at most 48 hours).
    A bounced address and a blacklisted MAC are also kept in clear, in RAM only, so the operator can
    list them (opennds blocklist and opennds blacklist); they are in the email log too.

    All functions take the time as an argument, so they can be tested, and do no locking: the
    caller holds its own lock.
*/

#ifndef _NDS_MAILSTATE_H_
#define _NDS_MAILSTATE_H_

#include <stddef.h>
#include <time.h>

#include "emailcheck.h"

/* Constants (section 16.12 of the design) */
#define MAILSTATE_CACHE_MAX 512
#define MAILSTATE_QUEUE_MAX 20
#define MAILSTATE_PENDING_SECONDS (48 * 3600)
#define MAILSTATE_OK_SECONDS (24 * 3600)
#define MAILSTATE_WELCOME_REPEAT_SECONDS (24 * 3600)
#define MAILSTATE_MAC_WELCOMES_PER_HOUR 3
#define MAILSTATE_FAILS_BEFORE_PAUSE 3
#define MAILSTATE_PAUSE_SECONDS 600
#define MAILSTATE_KEEP_SECONDS (90 * 24 * 3600)
#define MAILSTATE_MAILBOX_COUNT_SECONDS 600
#define MAILSTATE_DIGEST_EVENTS 20
#define MAILSTATE_DIGEST_SECONDS (24 * 3600)
#define MAILSTATE_EVENTS_MAX 100
#define MAILSTATE_EVENT_TEXT_MAX 1024
#define MAILSTATE_POLL_ADDRESSES 5
#define MAILSTATE_POLL_COOLDOWN_SECONDS 300	/* at least this long between two mailbox searches for bounces */
#define MAILSTATE_POLL_DELAY_SECONDS 60		/* after an email is sent, wait this long before the search: the bounce takes time to arrive */
#define MAILSTATE_POLL_MIN_SECONDS 300		/* the periodic search is never more often than this */

/* The state of an address */
#define MAILSTATE_NONE 0
#define MAILSTATE_PENDING 1
#define MAILSTATE_GOOD 2
#define MAILSTATE_BOUNCED 3

/* Job types */
#define MAILJOB_WELCOME 1
#define MAILJOB_WELCOME_BACK 2
#define MAILJOB_DIGEST 3
#define MAILJOB_RECORD 4
#define MAILJOB_BOUNCE_POLL 5
#define MAILJOB_MAC_COUNT 6
#define MAILJOB_FORGET 7

/* The login decision of section 16.7 A (after the syntax check and the block lists) */
#define MAILSTATE_LOGIN_OK 0
#define MAILSTATE_LOGIN_BLACKLISTED 1
#define MAILSTATE_LOGIN_BOUNCED 2

#define MAILSTATE_MAC_MAX 18
#define MAILSTATE_LANG_MAX 16

struct mailstate_entry {
	unsigned char key[32];		/**< SHA-256 of "a:" and the address, or "m:" and the MAC, in lower case */
	int in_use;
	int is_mac;
	int state;			/**< an address: MAILSTATE_NONE, PENDING, GOOD or BOUNCED */
	int confirmed;			/**< a bounce had the delivery-status header */
	time_t state_time;
	time_t welcome_time;		/**< the last welcome email to the address */
	int welcomes;
	int blocked;			/**< blocked attempts */
	time_t blocked_time;
	int blacklisted;		/**< a MAC: learned blacklist */
	time_t mailbox_count_time;	/**< a MAC: when the mailbox records were last counted */
	time_t welcome_times[MAILSTATE_MAC_WELCOMES_PER_HOUR];	/**< a MAC: its last welcome emails */
	time_t polled;			/**< a pending address: when the mailbox was last searched for it */
	time_t touched;
	char *address;			/**< a pending address, in clear, until it is settled */
	char *shown;			/**< a bounced address or a blacklisted MAC, in clear, for opennds blocklist and blacklist */
};

struct mailstate_job {
	int type;
	char address[EMAILCHECK_ADDR_MAX + 1];
	char mac[MAILSTATE_MAC_MAX + 1];
	char lang[MAILSTATE_LANG_MAX];
	time_t queued;
};

struct mailstate_event {
	time_t when;
	char *text;
};

struct mailstate {
	struct mailstate_entry cache[MAILSTATE_CACHE_MAX];
	struct mailstate_job queue[MAILSTATE_QUEUE_MAX];
	int queue_len;
	int queue_dropped;
	time_t hour_start;
	int hour_sent;
	int hour_dropped;
	int ceiling_warned;
	int fails_in_row;
	time_t paused_until;
	struct mailstate_event events[MAILSTATE_EVENTS_MAX];
	time_t last_poll;		/* when the last bounce search was started */
	int poll_wanted;		/* an email was sent: search again as soon as the cooldown allows */
	time_t poll_not_before;		/* the wanted search waits until then (set by the first email since the last search) */
	int event_count;
	int events_dropped;
};

/** @brief Start empty */
void mailstate_init(struct mailstate *st);

/** @brief Free the pending addresses and the events */
void mailstate_free(struct mailstate *st);

/** @brief The cache key of an address (is_mac 0) or a MAC address (1) */
void mailstate_key(int is_mac, const char *text, unsigned char key[32]);

/** @brief Counts for the status: entries of each kind */
void mailstate_counts(const struct mailstate *st, int *addresses, int *pending, int *bounced, int *macs, int *blacklisted);

/**
 * @brief Section 16.7 A, steps 1 and 2: is the MAC blacklisted (learned), or the address known to bounce?
 *
 * Returns MAILSTATE_LOGIN_OK, MAILSTATE_LOGIN_BLACKLISTED or MAILSTATE_LOGIN_BOUNCED.
 */
int mailstate_check_login(struct mailstate *st, const char *mac, const char *address, time_t now);

/**
 * @brief Count a blocked attempt for the MAC and the address
 *
 * With blacklist_after above 0, attempts_left gets how many more blocked attempts the MAC has
 * before it is blacklisted (0 once blacklisted). Returns 1 if the MAC has just been blacklisted, else 0.
 */
int mailstate_blocked(struct mailstate *st, const char *mac, const char *address, int blacklist_after, time_t now, int *attempts_left);

/**
 * @brief The blocked-attempt records counted in the mailbox for a MAC: the count becomes the larger
 * of that and the local one. Returns 1 if the MAC has just been blacklisted, else 0.
 */
int mailstate_mailbox_count(struct mailstate *st, const char *mac, int count, int blacklist_after, time_t now);

/** @brief Should the mailbox records of this MAC be counted (none counted in the last 10 minutes)? Returns 1 or 0. */
int mailstate_mailbox_count_due(struct mailstate *st, const char *mac, time_t now);

/**
 * @brief May a welcome email go to this address from this MAC now?
 *
 * At most one per address per 24 hours, and 3 per MAC per hour. If it may, it is counted, and
 * MAILJOB_WELCOME (the first to the address) or MAILJOB_WELCOME_BACK is returned; else 0.
 */
int mailstate_take_welcome(struct mailstate *st, const char *mac, const char *address, time_t now);

/** @brief The address is waiting for a possible bounce (it stays pending for 48 hours, unless found) */
void mailstate_set_pending(struct mailstate *st, const char *address, time_t now);

/**
 * @brief The seconds between periodic bounce searches: the sessiontimeout option (minutes) as seconds,
 * but never less than MAILSTATE_POLL_MIN_SECONDS (also if sessiontimeout is 0 or negative).
 */
int mailstate_poll_period(long sessiontimeout_minutes);

/**
 * @brief An email has been sent: a bounce search is wanted (it starts when mailstate_poll_due says so)
 *
 * The search waits MAILSTATE_POLL_DELAY_SECONDS from the first email since the last search, so the
 * bounce has time to reach the mailbox. Later emails of a burst do not postpone it.
 */
void mailstate_poll_wanted(struct mailstate *st, time_t now);

/**
 * @brief Should a bounce search be started now? Returns 1 or 0.
 *
 * Never with no pending address, and never within MAILSTATE_POLL_COOLDOWN_SECONDS of the last search
 * (a burst of logins makes one search, not many). After the cooldown: yes if an email was sent since
 * the last search (mailstate_poll_wanted) and MAILSTATE_POLL_DELAY_SECONDS have passed since it, or if period seconds have passed since it (the slow
 * periodic search, from mailstate_poll_period).
 */
int mailstate_poll_due(const struct mailstate *st, time_t now, int period);

/** @brief A bounce search has been started: the cooldown and the period run from now, and the wish is met */
void mailstate_poll_started(struct mailstate *st, time_t now);

/** @brief Is any address pending? Returns 1 or 0. */
int mailstate_any_pending(const struct mailstate *st);

/**
 * @brief The pending addresses to search for in the next mailbox session: at most
 * MAILSTATE_POLL_ADDRESSES, those searched longest ago first. Returns how many were put in out.
 */
int mailstate_pending_for_poll(struct mailstate *st, time_t now, char out[][EMAILCHECK_ADDR_MAX + 1], int max);

/** @brief The result of a bounce search for a pending address. Returns 1 if it is newly known to bounce. */
int mailstate_bounce_result(struct mailstate *st, const char *address, int bounced, int confirmed, time_t now);

/**
 * @brief Forget an address or a MAC (opennds blocklist|blacklist <x> remove): its counts, state and
 * learned blacklist. Returns 1 if there was something to forget.
 */
int mailstate_forget(struct mailstate *st, int is_mac, const char *text);

/** @brief The entry of an address (is_mac 0) or a MAC (1), or NULL if it is not known */
const struct mailstate_entry *mailstate_lookup(const struct mailstate *st, int is_mac, const char *text);

/**
 * @brief The next listed entry from index from on: a blacklisted MAC (is_mac 1) or a bounced
 * address (is_mac 0), with its text in clear. Returns its index in st->cache, or -1 if there is none.
 */
int mailstate_listed_next(const struct mailstate *st, int is_mac, int from);

/** @brief Housekeeping: pending to good after 48 hours, good forgotten after 24 hours, the rest after 90 days */
void mailstate_tick(struct mailstate *st, time_t now);

/**
 * @brief Add a job to the queue
 *
 * When the queue is full, the oldest welcome email is dropped to make room; if there is none,
 * the new job is dropped. A digest or a bounce search already in the queue is not added twice.
 * Returns 0 if queued, 1 if it was already there, -1 if dropped.
 */
int mailstate_queue_add(struct mailstate *st, const struct mailstate_job *job);

/** @brief Is a job of this type in the queue? Returns 1 or 0. */
int mailstate_queue_has(const struct mailstate *st, int type);

/** @brief Take the next job, unless email is paused. Returns 1 with job filled in, or 0. */
int mailstate_queue_next(struct mailstate *st, time_t now, struct mailstate_job *job);

/** @brief Is this job type a message (welcome, digest, record), counted by the router-wide limit? */
int mailstate_job_is_message(int type);

/**
 * @brief The router-wide limit on messages: ceiling an hour (2 x maxclients)
 *
 * Returns 1 and counts the message if it may be sent, or 0 if it is dropped. warn is set to 1 the
 * first time in an hour a message is dropped.
 */
int mailstate_outgoing_allowed(struct mailstate *st, time_t now, int ceiling, int *warn);

/** @brief A job has ended. After 3 failures in a row email is paused for 10 minutes. Returns 1 if it has just paused. */
int mailstate_job_done(struct mailstate *st, int ok, time_t now);

/** @brief Is email paused? Returns the seconds left, or 0. */
int mailstate_paused(const struct mailstate *st, time_t now);

/** @brief Add an event for the operator digest (the text is copied, cut at MAILSTATE_EVENT_TEXT_MAX) */
void mailstate_event_add(struct mailstate *st, time_t now, const char *text);

/** @brief Is a digest due: 20 events, or 24 hours since the first? Returns 1 or 0. */
int mailstate_digest_due(const struct mailstate *st, time_t now);

/**
 * @brief Take the oldest events that fit in out (each followed by a blank line), and remove them.
 * Returns the number taken (at least 1 if there are events and out is big enough for one).
 */
int mailstate_digest_take(struct mailstate *st, char *out, size_t out_size);

#endif /* _NDS_MAILSTATE_H_ */
