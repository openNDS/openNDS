/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file mailstate.c
    @brief What the email features remember, in RAM only
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto.h"
#include "mailstate.h"

void mailstate_init(struct mailstate *st)
{
	memset(st, 0, sizeof(*st));
}

static void entry_clear(struct mailstate_entry *e)
{
	free(e->address);
	free(e->shown);
	memset(e, 0, sizeof(*e));
}

void mailstate_free(struct mailstate *st)
{
	int i;

	for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
		entry_clear(&st->cache[i]);
	}

	for (i = 0; i < st->event_count; i++) {
		free(st->events[i].text);
	}

	mailstate_init(st);
}

void mailstate_key(int is_mac, const char *text, unsigned char key[32])
{
	char lower[EMAILCHECK_ADDR_MAX + 4];
	size_t i;
	size_t len;

	lower[0] = is_mac ? 'm' : 'a';
	lower[1] = ':';
	len = 2;

	for (i = 0; text[i] != '\0' && len + 1 < sizeof(lower); i++) {
		lower[len] = (char)tolower((unsigned char)text[i]);
		len++;
	}

	lower[len] = '\0';
	crypto_sha256(lower, len, key);
}

static int find_index(const struct mailstate *st, int is_mac, const char *text)
{
	unsigned char key[32];
	int i;

	mailstate_key(is_mac, text, key);

	for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
		if (st->cache[i].in_use && memcmp(st->cache[i].key, key, sizeof(key)) == 0) {
			return i;
		}
	}

	return -1;
}

static struct mailstate_entry *find(struct mailstate *st, int is_mac, const char *text)
{
	int i = find_index(st, is_mac, text);

	if (i < 0) {
		return NULL;
	}

	return &st->cache[i];
}

const struct mailstate_entry *mailstate_lookup(const struct mailstate *st, int is_mac, const char *text)
{
	int i = find_index(st, is_mac, text);

	if (i < 0) {
		return NULL;
	}

	return &st->cache[i];
}

int mailstate_listed_next(const struct mailstate *st, int is_mac, int from)
{
	int i;

	if (from < 0) {
		from = 0;
	}

	for (i = from; i < MAILSTATE_CACHE_MAX; i++) {
		const struct mailstate_entry *e = &st->cache[i];

		if (!e->in_use || e->is_mac != is_mac || e->shown == NULL) {
			continue;
		}

		if (is_mac && e->blacklisted) {
			return i;
		}

		if (!is_mac && e->state == MAILSTATE_BOUNCED) {
			return i;
		}
	}

	return -1;
}

/* Keep the text in clear, in lower case, for opennds blacklist and blocklist */
static void show_text(struct mailstate_entry *e, const char *text)
{
	size_t i;

	free(e->shown);
	e->shown = strdup(text);

	if (e->shown == NULL) {
		return;
	}

	for (i = 0; e->shown[i] != '\0'; i++) {
		e->shown[i] = (char)tolower((unsigned char)e->shown[i]);
	}
}

/* Find the entry, or make one. When the cache is full, the entry touched longest ago (but never keep) is forgotten. */
static struct mailstate_entry *find_or_add_keep(struct mailstate *st, int is_mac, const char *text, time_t now, const struct mailstate_entry *keep)
{
	struct mailstate_entry *e = find(st, is_mac, text);
	struct mailstate_entry *oldest = NULL;
	int i;

	if (e != NULL) {
		e->touched = now;
		return e;
	}

	for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
		if (!st->cache[i].in_use) {
			e = &st->cache[i];
			break;
		}

		if (&st->cache[i] == keep) {
			continue;
		}

		if (oldest == NULL || st->cache[i].touched < oldest->touched) {
			oldest = &st->cache[i];
		}
	}

	if (e == NULL) {
		e = oldest;
	}

	entry_clear(e);
	e->in_use = 1;
	e->is_mac = is_mac;
	mailstate_key(is_mac, text, e->key);
	e->touched = now;
	return e;
}

static struct mailstate_entry *find_or_add(struct mailstate *st, int is_mac, const char *text, time_t now)
{
	return find_or_add_keep(st, is_mac, text, now, NULL);
}

void mailstate_counts(const struct mailstate *st, int *addresses, int *pending, int *bounced, int *macs, int *blacklisted)
{
	int i;

	*addresses = 0;
	*pending = 0;
	*bounced = 0;
	*macs = 0;
	*blacklisted = 0;

	for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
		const struct mailstate_entry *e = &st->cache[i];

		if (!e->in_use) {
			continue;
		}

		if (e->is_mac) {
			(*macs)++;

			if (e->blacklisted) {
				(*blacklisted)++;
			}

			continue;
		}

		(*addresses)++;

		if (e->state == MAILSTATE_PENDING) {
			(*pending)++;
		}

		if (e->state == MAILSTATE_BOUNCED) {
			(*bounced)++;
		}
	}
}

int mailstate_check_login(struct mailstate *st, const char *mac, const char *address, time_t now)
{
	struct mailstate_entry *e;

	e = find(st, 1, mac);

	if (e != NULL && e->blacklisted) {
		e->touched = now;
		return MAILSTATE_LOGIN_BLACKLISTED;
	}

	e = find(st, 0, address);

	if (e != NULL && e->state == MAILSTATE_BOUNCED) {
		e->touched = now;
		return MAILSTATE_LOGIN_BOUNCED;
	}

	return MAILSTATE_LOGIN_OK;
}

static int blacklist_if_over(struct mailstate_entry *m, const char *mac, int blacklist_after)
{
	if (blacklist_after > 0 && !m->blacklisted && m->blocked >= blacklist_after) {
		m->blacklisted = 1;
		show_text(m, mac);
		return 1;
	}

	return 0;
}

int mailstate_blocked(struct mailstate *st, const char *mac, const char *address, int blacklist_after, time_t now, int *attempts_left)
{
	struct mailstate_entry *m;
	struct mailstate_entry *a = NULL;
	int newly;

	if (address != NULL && address[0] != '\0') {
		a = find_or_add(st, 0, address, now);
		a->blocked++;
		a->blocked_time = now;
	}

	m = find_or_add_keep(st, 1, mac, now, a);
	m->blocked++;
	m->blocked_time = now;
	newly = blacklist_if_over(m, mac, blacklist_after);

	if (attempts_left != NULL) {
		*attempts_left = 0;

		if (blacklist_after > 0 && m->blocked < blacklist_after) {
			*attempts_left = blacklist_after - m->blocked;
		}
	}

	return newly;
}

int mailstate_mailbox_count(struct mailstate *st, const char *mac, int count, int blacklist_after, time_t now)
{
	struct mailstate_entry *m = find_or_add(st, 1, mac, now);

	m->mailbox_count_time = now;

	if (count > m->blocked) {
		m->blocked = count;
		m->blocked_time = now;
	}

	return blacklist_if_over(m, mac, blacklist_after);
}

int mailstate_mailbox_count_due(struct mailstate *st, const char *mac, time_t now)
{
	struct mailstate_entry *m = find(st, 1, mac);

	if (m == NULL || m->mailbox_count_time == 0) {
		return 1;
	}

	return now - m->mailbox_count_time >= MAILSTATE_MAILBOX_COUNT_SECONDS;
}

int mailstate_take_welcome(struct mailstate *st, const char *mac, const char *address, time_t now)
{
	struct mailstate_entry *a;
	struct mailstate_entry *m;
	int recent = 0;
	int oldest = 0;
	int i;
	int kind;

	a = find(st, 0, address);

	if (a != NULL && a->welcome_time != 0 && now - a->welcome_time < MAILSTATE_WELCOME_REPEAT_SECONDS) {
		return 0;
	}

	m = find(st, 1, mac);

	if (m != NULL) {
		for (i = 0; i < MAILSTATE_MAC_WELCOMES_PER_HOUR; i++) {
			if (m->welcome_times[i] != 0 && now - m->welcome_times[i] < 3600) {
				recent++;
			}
		}

		if (recent >= MAILSTATE_MAC_WELCOMES_PER_HOUR) {
			return 0;
		}
	}

	a = find_or_add(st, 0, address, now);
	m = find_or_add_keep(st, 1, mac, now, a);

	if (a->welcomes == 0) {
		kind = MAILJOB_WELCOME;
	} else {
		kind = MAILJOB_WELCOME_BACK;
	}

	a->welcomes++;
	a->welcome_time = now;

	for (i = 1; i < MAILSTATE_MAC_WELCOMES_PER_HOUR; i++) {
		if (m->welcome_times[i] < m->welcome_times[oldest]) {
			oldest = i;
		}
	}

	m->welcome_times[oldest] = now;
	return kind;
}

void mailstate_set_pending(struct mailstate *st, const char *address, time_t now)
{
	struct mailstate_entry *a = find_or_add(st, 0, address, now);

	if (a->state == MAILSTATE_BOUNCED) {
		return;
	}

	if (a->address == NULL) {
		a->address = strdup(address);

		if (a->address == NULL) {
			return;
		}
	}

	a->state = MAILSTATE_PENDING;
	a->state_time = now;
}

int mailstate_poll_period(long sessiontimeout_minutes)
{
	long seconds;

	if (sessiontimeout_minutes <= 0 || sessiontimeout_minutes > 24L * 60 * 365) {
		return MAILSTATE_POLL_MIN_SECONDS;
	}

	seconds = sessiontimeout_minutes * 60;

	if (seconds < MAILSTATE_POLL_MIN_SECONDS) {
		return MAILSTATE_POLL_MIN_SECONDS;
	}

	return (int)seconds;
}

void mailstate_poll_wanted(struct mailstate *st, time_t now)
{
	// Only the first email of a burst sets the time, so a burst does not postpone the search again and again
	if (!st->poll_wanted) {
		st->poll_not_before = now + MAILSTATE_POLL_DELAY_SECONDS;
	}

	st->poll_wanted = 1;
}

int mailstate_poll_due(const struct mailstate *st, time_t now, int period)
{
	if (!mailstate_any_pending(st)) {
		return 0;
	}

	if (st->last_poll != 0 && now - st->last_poll < MAILSTATE_POLL_COOLDOWN_SECONDS) {
		return 0;
	}

	// An email was just sent: its bounce has not arrived yet, not even for the slow periodic search
	if (st->poll_wanted && now < st->poll_not_before) {
		return 0;
	}

	if (st->poll_wanted) {
		return 1;
	}

	if (st->last_poll == 0 || now - st->last_poll >= period) {
		return 1;
	}

	return 0;
}

void mailstate_poll_started(struct mailstate *st, time_t now)
{
	st->last_poll = now;
	st->poll_wanted = 0;
	st->poll_not_before = 0;
}

int mailstate_any_pending(const struct mailstate *st)
{
	int i;

	for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
		if (st->cache[i].in_use && st->cache[i].state == MAILSTATE_PENDING && st->cache[i].address != NULL) {
			return 1;
		}
	}

	return 0;
}

int mailstate_pending_for_poll(struct mailstate *st, time_t now, char out[][EMAILCHECK_ADDR_MAX + 1], int max)
{
	int taken[MAILSTATE_POLL_ADDRESSES];
	int n = 0;

	if (max > MAILSTATE_POLL_ADDRESSES) {
		max = MAILSTATE_POLL_ADDRESSES;
	}

	while (n < max) {
		int best = -1;
		int i;
		int j;

		for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
			const struct mailstate_entry *e = &st->cache[i];
			int already = 0;

			if (!e->in_use || e->state != MAILSTATE_PENDING || e->address == NULL) {
				continue;
			}

			for (j = 0; j < n; j++) {
				if (taken[j] == i) {
					already = 1;
				}
			}

			if (already) {
				continue;
			}

			if (best < 0 || e->polled < st->cache[best].polled) {
				best = i;
			}
		}

		if (best < 0) {
			break;
		}

		taken[n] = best;
		snprintf(out[n], EMAILCHECK_ADDR_MAX + 1, "%s", st->cache[best].address);
		st->cache[best].polled = now;
		n++;
	}

	return n;
}

int mailstate_bounce_result(struct mailstate *st, const char *address, int bounced, int confirmed, time_t now)
{
	struct mailstate_entry *a = find(st, 0, address);

	if (a == NULL || a->state != MAILSTATE_PENDING) {
		return 0;
	}

	if (!bounced) {
		return 0;
	}

	a->state = MAILSTATE_BOUNCED;
	a->state_time = now;
	a->confirmed = confirmed;
	free(a->address);
	a->address = NULL;
	show_text(a, address);
	return 1;
}

int mailstate_forget(struct mailstate *st, int is_mac, const char *text)
{
	struct mailstate_entry *e = find(st, is_mac, text);

	if (e == NULL) {
		return 0;
	}

	entry_clear(e);
	return 1;
}

void mailstate_tick(struct mailstate *st, time_t now)
{
	int i;

	for (i = 0; i < MAILSTATE_CACHE_MAX; i++) {
		struct mailstate_entry *e = &st->cache[i];

		if (!e->in_use) {
			continue;
		}

		if (e->state == MAILSTATE_PENDING && now - e->state_time >= MAILSTATE_PENDING_SECONDS) {
			e->state = MAILSTATE_GOOD;
			e->state_time = now;
			free(e->address);
			e->address = NULL;
		}

		if (e->state == MAILSTATE_GOOD && now - e->state_time >= MAILSTATE_OK_SECONDS) {
			e->state = MAILSTATE_NONE;
		}

		if (e->state == MAILSTATE_BOUNCED && now - e->state_time >= MAILSTATE_KEEP_SECONDS) {
			e->state = MAILSTATE_NONE;
			free(e->shown);
			e->shown = NULL;
		}

		if (e->blocked > 0 && now - e->blocked_time >= MAILSTATE_KEEP_SECONDS) {
			e->blocked = 0;
			e->blacklisted = 0;

			if (e->is_mac) {
				free(e->shown);
				e->shown = NULL;
			}
		}

		// Nothing left to remember once the repeat and rate windows have passed
		if (e->state == MAILSTATE_NONE && e->blocked == 0 && !e->blacklisted
				&& now - e->welcome_time >= MAILSTATE_WELCOME_REPEAT_SECONDS
				&& now - e->touched >= MAILSTATE_WELCOME_REPEAT_SECONDS) {
			entry_clear(e);
		}
	}
}

int mailstate_job_is_message(int type)
{
	return type == MAILJOB_WELCOME || type == MAILJOB_WELCOME_BACK || type == MAILJOB_DIGEST || type == MAILJOB_RECORD;
}

int mailstate_queue_has(const struct mailstate *st, int type)
{
	int i;

	for (i = 0; i < st->queue_len; i++) {
		if (st->queue[i].type == type) {
			return 1;
		}
	}

	return 0;
}

static void queue_remove(struct mailstate *st, int index)
{
	int i;

	for (i = index; i + 1 < st->queue_len; i++) {
		st->queue[i] = st->queue[i + 1];
	}

	st->queue_len--;
}

int mailstate_queue_add(struct mailstate *st, const struct mailstate_job *job)
{
	int i;

	if ((job->type == MAILJOB_DIGEST || job->type == MAILJOB_BOUNCE_POLL) && mailstate_queue_has(st, job->type)) {
		return 1;
	}

	if (st->queue_len >= MAILSTATE_QUEUE_MAX) {
		int dropped = 0;

		for (i = 0; i < st->queue_len; i++) {
			if (st->queue[i].type == MAILJOB_WELCOME || st->queue[i].type == MAILJOB_WELCOME_BACK) {
				queue_remove(st, i);
				dropped = 1;
				break;
			}
		}

		st->queue_dropped++;

		if (!dropped) {
			return -1;
		}
	}

	st->queue[st->queue_len] = *job;
	st->queue_len++;
	return 0;
}

int mailstate_queue_next(struct mailstate *st, time_t now, struct mailstate_job *job)
{
	if (st->queue_len == 0 || mailstate_paused(st, now) > 0) {
		return 0;
	}

	*job = st->queue[0];
	queue_remove(st, 0);
	return 1;
}

int mailstate_outgoing_allowed(struct mailstate *st, time_t now, int ceiling, int *warn)
{
	*warn = 0;

	if (st->hour_start == 0 || now - st->hour_start >= 3600) {
		st->hour_start = now;
		st->hour_sent = 0;
		st->hour_dropped = 0;
		st->ceiling_warned = 0;
	}

	if (st->hour_sent >= ceiling) {
		st->hour_dropped++;

		if (!st->ceiling_warned) {
			st->ceiling_warned = 1;
			*warn = 1;
		}

		return 0;
	}

	st->hour_sent++;
	return 1;
}

int mailstate_job_done(struct mailstate *st, int ok, time_t now)
{
	if (ok) {
		st->fails_in_row = 0;
		return 0;
	}

	st->fails_in_row++;

	if (st->fails_in_row >= MAILSTATE_FAILS_BEFORE_PAUSE) {
		st->fails_in_row = 0;
		st->paused_until = now + MAILSTATE_PAUSE_SECONDS;
		return 1;
	}

	return 0;
}

int mailstate_paused(const struct mailstate *st, time_t now)
{
	if (st->paused_until > now) {
		return (int)(st->paused_until - now);
	}

	return 0;
}

void mailstate_event_add(struct mailstate *st, time_t now, const char *text)
{
	size_t len = strlen(text);
	char *copy;

	if (len > MAILSTATE_EVENT_TEXT_MAX) {
		len = MAILSTATE_EVENT_TEXT_MAX;
	}

	copy = malloc(len + 1);

	if (copy == NULL) {
		return;
	}

	memcpy(copy, text, len);
	copy[len] = '\0';

	// Full: the oldest event is dropped (it is in ndslog too)
	if (st->event_count >= MAILSTATE_EVENTS_MAX) {
		int i;

		free(st->events[0].text);

		for (i = 1; i < st->event_count; i++) {
			st->events[i - 1] = st->events[i];
		}

		st->event_count--;
		st->events_dropped++;
	}

	st->events[st->event_count].when = now;
	st->events[st->event_count].text = copy;
	st->event_count++;
}

int mailstate_digest_due(const struct mailstate *st, time_t now)
{
	if (st->event_count == 0) {
		return 0;
	}

	if (st->event_count >= MAILSTATE_DIGEST_EVENTS) {
		return 1;
	}

	return now - st->events[0].when >= MAILSTATE_DIGEST_SECONDS;
}

int mailstate_digest_take(struct mailstate *st, char *out, size_t out_size)
{
	size_t used = 0;
	int taken = 0;
	int i;

	if (out_size == 0) {
		return 0;
	}

	out[0] = '\0';

	while (taken < st->event_count) {
		size_t len = strlen(st->events[taken].text);

		if (used + len + 2 > out_size) {
			break;
		}

		memcpy(out + used, st->events[taken].text, len);
		used += len;
		out[used] = '\n';
		used++;
		out[used] = '\0';
		taken++;
	}

	for (i = 0; i < taken; i++) {
		free(st->events[i].text);
	}

	for (i = taken; i < st->event_count; i++) {
		st->events[i - taken] = st->events[i];
	}

	st->event_count -= taken;
	return taken;
}
