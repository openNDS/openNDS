/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_mailstate.c
    @brief Tests for src/lib/mailstate.c: the cache (insert, expiry, limit of 512, hash), the rate
    limits, the queue (full, order), the welcome repeat rule, the blacklist count rule, the login
    decision, the pause after failures and the operator digest
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lib/crypto.h"
#include "lib/mailjob.h"
#include "lib/mailstate.h"
#include "test_common.h"

#define T0 1797000000

static struct mailstate st;

static void test_hash(void)
{
	unsigned char a[32];
	unsigned char b[32];
	unsigned char c[32];
	unsigned char want[32];

	mailstate_key(0, "Rob@Blue-Wave.net", a);
	mailstate_key(0, "rob@blue-wave.net", b);
	mailstate_key(1, "rob@blue-wave.net", c);
	crypto_sha256("a:rob@blue-wave.net", strlen("a:rob@blue-wave.net"), want);
	check(memcmp(a, b, 32) == 0, "hash: not case sensitive");
	check(memcmp(a, want, 32) == 0, "hash: SHA-256 of a: and the address in lower case");
	check(memcmp(b, c, 32) != 0, "hash: an address and a MAC never share a key");
}

static void test_login_and_blacklist(void)
{
	int left = -1;
	int addresses;
	int pending;
	int bounced;
	int macs;
	int blacklisted;
	int i;

	mailstate_init(&st);
	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:01", "rob@blue-wave.net", T0) == MAILSTATE_LOGIN_OK, "login: nothing known");

	// email_blacklist_after 0: counted, never blacklisted
	for (i = 0; i < 10; i++) {
		check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:01", "test@example.com", 0, T0, &left) == 0 && left == 0, "blacklist_after 0: never blacklisted");
	}

	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:01", "rob@blue-wave.net", T0) == MAILSTATE_LOGIN_OK, "blacklist_after 0: still logs in");

	// email_blacklist_after 5: the old portal's value
	check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:02", "test@example.com", 5, T0, &left) == 0 && left == 4, "1st blocked attempt: 4 left");
	check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:02", "test@example.com", 5, T0, &left) == 0 && left == 3, "2nd: 3 left");
	check(mailstate_blocked(&st, "AA:BB:CC:DD:EE:02", "x1@example.com", 5, T0, &left) == 0 && left == 2, "3rd (MAC in capitals is the same MAC): 2 left");
	check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:02", "test@example.com", 5, T0, &left) == 0 && left == 1, "4th: 1 left");
	check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:02", "test@example.com", 5, T0, &left) == 1 && left == 0, "5th: blacklisted now");
	check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:02", "test@example.com", 5, T0, &left) == 0 && left == 0, "6th: already blacklisted, not again");
	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:02", "rob@blue-wave.net", T0) == MAILSTATE_LOGIN_BLACKLISTED, "a blacklisted MAC cannot log in with a good address");
	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:02", "", T0) == MAILSTATE_LOGIN_BLACKLISTED, "a blacklisted MAC is found with no address (blocked page check)");
	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:77", "", T0) == MAILSTATE_LOGIN_OK, "an unknown MAC with no address is not blacklisted");

	mailstate_counts(&st, &addresses, &pending, &bounced, &macs, &blacklisted);
	check(macs == 2 && blacklisted == 1 && addresses == 2, "counts");

	// opennds blacklist: the learned MAC is listed in clear, in lower case
	i = mailstate_listed_next(&st, 1, 0);
	check(i >= 0 && st.cache[i].shown != NULL && strcmp(st.cache[i].shown, "aa:bb:cc:dd:ee:02") == 0, "blacklist: listed in clear");
	check(i >= 0 && mailstate_listed_next(&st, 1, i + 1) == -1, "blacklist: only the blacklisted MAC is listed");
	check(mailstate_listed_next(&st, 0, 0) == -1, "blocklist: no bounced address yet");
	check(mailstate_lookup(&st, 1, "AA:BB:CC:DD:EE:02") != NULL && mailstate_lookup(&st, 1, "AA:BB:CC:DD:EE:02")->blocked == 6, "lookup a MAC: 6 blocked attempts");
	check(mailstate_lookup(&st, 1, "aa:bb:cc:dd:ee:98") == NULL, "lookup an unknown MAC");

	check(mailstate_forget(&st, 1, "aa:bb:cc:dd:ee:02") == 1, "forget a MAC");
	check(mailstate_listed_next(&st, 1, 0) == -1, "blacklist: empty after forget");
	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:02", "rob@blue-wave.net", T0) == MAILSTATE_LOGIN_OK, "a forgotten MAC can log in again");
	check(mailstate_forget(&st, 1, "aa:bb:cc:dd:ee:99") == 0, "forget something not known");

	// The mailbox records: the larger count wins
	check(mailstate_mailbox_count_due(&st, "aa:bb:cc:dd:ee:03", T0) == 1, "mailbox count due for a new MAC");
	check(mailstate_mailbox_count(&st, "aa:bb:cc:dd:ee:03", 7, 5, T0) == 1, "7 records in the mailbox: blacklisted");
	check(mailstate_mailbox_count_due(&st, "aa:bb:cc:dd:ee:03", T0 + 599) == 0, "mailbox count not due within 10 minutes");
	check(mailstate_mailbox_count_due(&st, "aa:bb:cc:dd:ee:03", T0 + 600) == 1, "mailbox count due after 10 minutes");
	check(mailstate_mailbox_count(&st, "aa:bb:cc:dd:ee:04", 2, 5, T0) == 0, "2 records: not blacklisted");
	check(mailstate_blocked(&st, "aa:bb:cc:dd:ee:04", "z9@example.com", 5, T0, &left) == 0 && left == 2, "2 from the mailbox plus 1: 2 left");

	// 90 days on: the blacklist ages out
	mailstate_tick(&st, T0 + MAILSTATE_KEEP_SECONDS);
	check(mailstate_check_login(&st, "aa:bb:cc:dd:ee:03", "rob@blue-wave.net", T0 + MAILSTATE_KEEP_SECONDS) == MAILSTATE_LOGIN_OK, "a learned blacklist is gone after 90 days");
	check(mailstate_listed_next(&st, 1, 0) == -1, "blacklist: nothing listed after 90 days");
	mailstate_free(&st);
}

static void test_welcome_and_bounce(void)
{
	char poll[MAILSTATE_POLL_ADDRESSES][EMAILCHECK_ADDR_MAX + 1];
	char address[64];
	int i;
	int n;

	mailstate_init(&st);
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:01", "rob@blue-wave.net", T0) == MAILJOB_WELCOME, "first welcome");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:02", "rob@blue-wave.net", T0 + 100) == 0, "the same address within 24 hours: none");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:01", "Rob@blue-wave.net", T0 + MAILSTATE_WELCOME_REPEAT_SECONDS) == MAILJOB_WELCOME_BACK, "after 24 hours: welcome back");

	// 3 per MAC an hour
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:09", "a1@example.com", T0) == MAILJOB_WELCOME, "MAC: 1st");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:09", "a2@example.com", T0 + 10) == MAILJOB_WELCOME, "MAC: 2nd");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:09", "a3@example.com", T0 + 20) == MAILJOB_WELCOME, "MAC: 3rd");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:09", "a4@example.com", T0 + 30) == 0, "MAC: 4th in the hour: none");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:09", "a4@example.com", T0 + 3600) == MAILJOB_WELCOME, "MAC: an hour after the 1st: one more");
	check(mailstate_take_welcome(&st, "aa:00:00:00:00:09", "a5@example.com", T0 + 3605) == 0, "MAC: but not two");

	// Pending, the bounce search and the result
	check(!mailstate_any_pending(&st), "nothing pending");

	for (i = 0; i < 7; i++) {
		snprintf(address, sizeof(address), "p%d@example.com", i);
		mailstate_set_pending(&st, address, T0 + i);
	}

	check(mailstate_any_pending(&st), "pending");
	n = mailstate_pending_for_poll(&st, T0 + 10, poll, MAILSTATE_POLL_ADDRESSES);
	check(n == 5, "at most 5 addresses per session");
	n = mailstate_pending_for_poll(&st, T0 + 20, poll, MAILSTATE_POLL_ADDRESSES);
	check(n == 5 && (strcmp(poll[0], "p5@example.com") == 0 || strcmp(poll[0], "p6@example.com") == 0), "the next session starts with those not searched yet");
	check(mailstate_bounce_result(&st, "p1@example.com", 1, 1, T0 + 30) == 1, "a bounce is learned");
	check(mailstate_check_login(&st, "aa:00:00:00:00:05", "P1@example.com", T0 + 31) == MAILSTATE_LOGIN_BOUNCED, "a bounced address cannot log in");
	check(mailstate_bounce_result(&st, "p1@example.com", 1, 1, T0 + 32) == 0, "not learned twice");
	n = mailstate_listed_next(&st, 0, 0);
	check(n >= 0 && strcmp(st.cache[n].shown, "p1@example.com") == 0 && st.cache[n].confirmed == 1, "blocklist: the bounced address is listed in clear");
	check(n >= 0 && mailstate_listed_next(&st, 0, n + 1) == -1, "blocklist: only the bounced address is listed");
	check(mailstate_bounce_result(&st, "nobody@example.com", 1, 0, T0 + 32) == 0, "a bounce for an address that is not pending is ignored");
	mailstate_set_pending(&st, "p1@example.com", T0 + 40);
	check(mailstate_check_login(&st, "aa:00:00:00:00:05", "p1@example.com", T0 + 41) == MAILSTATE_LOGIN_BOUNCED, "a bounced address does not go back to pending");

	// 48 hours: pending becomes good, the address is no longer kept in clear
	mailstate_tick(&st, T0 + 7 + MAILSTATE_PENDING_SECONDS);
	check(!mailstate_any_pending(&st), "after 48 hours nothing is pending");
	check(mailstate_check_login(&st, "aa:00:00:00:00:05", "p2@example.com", T0 + 7 + MAILSTATE_PENDING_SECONDS) == MAILSTATE_LOGIN_OK, "a good address logs in");
	check(mailstate_listed_next(&st, 0, 0) >= 0, "blocklist: a bounced address is still listed after 48 hours");
	check(mailstate_forget(&st, 0, "p1@example.com") == 1, "forget a bounced address");
	check(mailstate_listed_next(&st, 0, 0) == -1, "blocklist: empty after forget");
	check(mailstate_check_login(&st, "aa:00:00:00:00:05", "p1@example.com", T0 + 50) == MAILSTATE_LOGIN_OK, "a forgotten address logs in");
	mailstate_free(&st);
}

static void test_cache_limit(void)
{
	char address[64];
	int addresses;
	int pending;
	int bounced;
	int macs;
	int blacklisted;
	int i;

	mailstate_init(&st);

	for (i = 0; i < MAILSTATE_CACHE_MAX + 100; i++) {
		snprintf(address, sizeof(address), "c%d@example.com", i);
		mailstate_set_pending(&st, address, T0 + i);
	}

	mailstate_counts(&st, &addresses, &pending, &bounced, &macs, &blacklisted);
	check(addresses == MAILSTATE_CACHE_MAX && pending == MAILSTATE_CACHE_MAX, "at most 512 entries");
	check(mailstate_bounce_result(&st, "c0@example.com", 1, 0, T0 + 1000) == 0, "the oldest was forgotten");
	check(mailstate_bounce_result(&st, "c611@example.com", 1, 0, T0 + 1000) == 1, "the newest is there");
	mailstate_free(&st);
}

static void test_queue_and_limits(void)
{
	struct mailstate_job job;
	struct mailstate_job got;
	int warn = 0;
	int i;
	int ok = 1;

	mailstate_init(&st);
	memset(&job, 0, sizeof(job));

	for (i = 0; i < MAILSTATE_QUEUE_MAX; i++) {
		job.type = MAILJOB_WELCOME;
		snprintf(job.address, sizeof(job.address), "q%d@example.com", i);
		check(mailstate_queue_add(&st, &job) == 0, "queued");
	}

	job.type = MAILJOB_RECORD;
	check(mailstate_queue_add(&st, &job) == 0, "full: a record still goes in");
	check(st.queue_len == MAILSTATE_QUEUE_MAX && strcmp(st.queue[0].address, "q1@example.com") == 0, "full: the oldest welcome was dropped");
	job.type = MAILJOB_DIGEST;
	check(mailstate_queue_add(&st, &job) == 0, "a digest goes in");
	check(mailstate_queue_add(&st, &job) == 1, "a second digest is not added");
	job.type = MAILJOB_BOUNCE_POLL;
	check(mailstate_queue_add(&st, &job) == 0 && mailstate_queue_add(&st, &job) == 1, "one bounce search at a time");
	check(mailstate_queue_has(&st, MAILJOB_BOUNCE_POLL), "queue_has");

	check(mailstate_queue_next(&st, T0, &got) == 1 && got.type == MAILJOB_WELCOME, "first in, first out");

	// Pause after 3 failures in a row
	check(mailstate_job_done(&st, 0, T0) == 0, "1 failure");
	check(mailstate_job_done(&st, 1, T0) == 0, "a success resets the count");
	check(mailstate_job_done(&st, 0, T0) == 0 && mailstate_job_done(&st, 0, T0) == 0, "2 failures");
	check(mailstate_job_done(&st, 0, T0) == 1, "3rd failure in a row: paused");
	check(mailstate_paused(&st, T0 + 1) == MAILSTATE_PAUSE_SECONDS - 1, "paused for 10 minutes");
	check(mailstate_queue_next(&st, T0 + 1, &got) == 0, "nothing runs while paused");
	check(mailstate_queue_next(&st, T0 + MAILSTATE_PAUSE_SECONDS, &got) == 1, "runs again after the pause");

	// Whole queue of records and digests: a new job is dropped
	mailstate_free(&st);
	job.type = MAILJOB_RECORD;

	for (i = 0; i < MAILSTATE_QUEUE_MAX; i++) {
		mailstate_queue_add(&st, &job);
	}

	job.type = MAILJOB_WELCOME;
	check(mailstate_queue_add(&st, &job) == -1, "full of records: a welcome is dropped");

	// 2 x maxclients an hour (500 with the default 250)
	for (i = 0; i < 500; i++) {
		if (!mailstate_outgoing_allowed(&st, T0 + i, 500, &warn) || warn) {
			ok = 0;
		}
	}

	check(ok, "500 messages in the hour are fine");
	check(mailstate_outgoing_allowed(&st, T0 + 600, 500, &warn) == 0 && warn == 1, "the 501st is dropped, with a warning");
	check(mailstate_outgoing_allowed(&st, T0 + 601, 500, &warn) == 0 && warn == 0, "only one warning an hour");
	check(mailstate_outgoing_allowed(&st, T0 + 3600, 500, &warn) == 1, "the next hour starts again");
	check(mailstate_job_is_message(MAILJOB_DIGEST) && !mailstate_job_is_message(MAILJOB_BOUNCE_POLL), "IMAP jobs are not messages");
	mailstate_free(&st);
}

static void test_digest(void)
{
	char out[16384];
	char small[100];
	char text[64];
	int i;

	mailstate_init(&st);
	check(!mailstate_digest_due(&st, T0), "no events: no digest");
	mailstate_event_add(&st, T0, "Event: start");
	check(!mailstate_digest_due(&st, T0 + 3600), "one event: not yet");
	check(mailstate_digest_due(&st, T0 + MAILSTATE_DIGEST_SECONDS), "24 hours after the first event: due");

	for (i = 1; i < MAILSTATE_DIGEST_EVENTS; i++) {
		snprintf(text, sizeof(text), "Event: login %d", i);
		mailstate_event_add(&st, T0 + i, text);
	}

	check(mailstate_digest_due(&st, T0 + 20), "20 events: due");
	check(mailstate_digest_take(&st, small, sizeof(small)) == 6 && st.event_count == 14, "what does not fit waits for the next digest");
	check(strncmp(small, "Event: start\n", 13) == 0, "events in order, each with a blank line after it");
	check(mailstate_digest_take(&st, out, sizeof(out)) == 14 && st.event_count == 0, "the rest");

	for (i = 0; i < MAILSTATE_EVENTS_MAX + 5; i++) {
		mailstate_event_add(&st, T0, "Event: blocked");
	}

	check(st.event_count == MAILSTATE_EVENTS_MAX && st.events_dropped == 5, "at most 100 events are held");
	mailstate_free(&st);
}

/* The job file and the result file (src/lib/mailjob.c) */
static void test_job_files(void)
{
	struct mailjob_file *in = calloc(1, sizeof(*in));
	struct mailjob_file *out = calloc(1, sizeof(*out));
	char path[] = "/tmp/test_mailjob_XXXXXX";
	char file[128];
	char result[128];
	char text[256];
	struct stat st;
	FILE *fp;
	int fd = mkstemp(path);

	if (in == NULL || out == NULL || fd < 0) {
		check(0, "job files: set up");
		return;
	}

	close(fd);
	unlink(path);
	snprintf(file, sizeof(file), "%s.job", path);
	in->type = MAILJOB_DIGEST;
	snprintf(in->lang, sizeof(in->lang), "de");
	snprintf(in->pages, sizeof(in->pages), "/usr/lib/opennds/pages");
	snprintf(in->venue, sizeof(in->venue), "Cafe\r\nBcc: x@example.com");
	snprintf(in->mac, sizeof(in->mac), "aa:bb:cc:dd:ee:ff");
	in->housekeeping = 1;
	in->to_count = 2;
	snprintf(in->to[0], sizeof(in->to[0]), "a@example.com");
	snprintf(in->to[1], sizeof(in->to[1]), "b@example.org");
	snprintf(in->subject, sizeof(in->subject), "openNDS: 2 events at Cafe");
	snprintf(in->body, sizeof(in->body), "line one\n\nbody=not a key\nlast line without a break");
	check(mailjob_write(file, in) == 0, "job file written");
	check(stat(file, &st) == 0 && (st.st_mode & 0777) == 0600, "job file mode 600");
	check(mailjob_read(file, out) == 0, "job file read");
	check(out->type == MAILJOB_DIGEST, "job file: type");
	check(strcmp(out->lang, "de") == 0 && strcmp(out->mac, "aa:bb:cc:dd:ee:ff") == 0, "job file: lang and mac");
	check(strcmp(out->venue, "Cafe  Bcc: x@example.com") == 0, "job file: line breaks in a value become spaces");
	check(out->housekeeping == 1, "job file: housekeeping");
	check(out->to_count == 2 && strcmp(out->to[1], "b@example.org") == 0, "job file: recipients");
	check(strcmp(out->subject, "openNDS: 2 events at Cafe") == 0, "job file: subject");
	check(strcmp(out->body, "line one\n\nbody=not a key\nlast line without a break\n") == 0, "job file: body lines");

	fp = fopen(file, "w");

	if (fp != NULL) {
		fputs("type=nonsense\nto=a@example.com\n", fp);
		fclose(fp);
	}

	check(mailjob_read(file, out) == -1, "job file: unknown type refused");
	check(mailjob_read("/nonexistent/job", out) == -1, "job file: missing file");
	in->type = 99;
	check(mailjob_write(file, in) == -1, "job file: unknown type not written");
	unlink(file);

	check(mailjob_type_from_name("welcome_back") == MAILJOB_WELCOME_BACK, "type names: welcome_back");
	check(strcmp(mailjob_type_name(MAILJOB_BOUNCE_POLL), "bounce_poll") == 0, "type names: bounce_poll");
	check(mailjob_type_name(0) == NULL, "type names: 0 has none");

	snprintf(result, sizeof(result), "%s.result", path);
	check(mailjob_write_result(result, "ok\nbounced a@example.com confirmed\n") == 0, "result written");
	check(stat(result, &st) == 0 && (st.st_mode & 0777) == 0600, "result mode 600");
	fp = fopen(result, "r");
	text[0] = '\0';

	if (fp != NULL) {
		size_t n = fread(text, 1, sizeof(text) - 1, fp);

		text[n] = '\0';
		fclose(fp);
	}

	check(strcmp(text, "ok\nbounced a@example.com confirmed\n") == 0, "result text");
	unlink(result);
	free(in);
	free(out);
}

/* When a bounce search starts: after an email is sent, with a cooldown, and slowly in between */
static void test_poll_cadence(void)
{
	struct mailstate *st = calloc(1, sizeof(*st));
	time_t t = 1000000;
	int period;

	mailstate_init(st);

	// The period is sessiontimeout in seconds, at least 5 minutes
	check(mailstate_poll_period(1440) == 86400, "poll period: sessiontimeout 1440 minutes is a day");
	check(mailstate_poll_period(30) == 1800, "poll period: 30 minutes");
	check(mailstate_poll_period(5) == 300, "poll period: 5 minutes");
	check(mailstate_poll_period(2) == 300, "poll period: a tiny sessiontimeout is raised to 300 s");
	check(mailstate_poll_period(0) == 300, "poll period: sessiontimeout 0 gives 300 s");
	check(mailstate_poll_period(-4) == 300, "poll period: a negative one gives 300 s");
	check(mailstate_poll_period(99999999L) == 300, "poll period: an absurd one gives 300 s");
	period = mailstate_poll_period(30);

	// Nothing pending: never, whatever is wanted
	mailstate_poll_wanted(st, t);
	check(!mailstate_poll_due(st, t + 100, period), "no pending address: no search");

	// An email was sent to a new address: the search waits for the bounce to arrive (60 s)
	mailstate_set_pending(st, "a@example.com", t);
	check(!mailstate_poll_due(st, t, period), "just sent: not due, even for the first search");
	check(!mailstate_poll_due(st, t + MAILSTATE_POLL_DELAY_SECONDS - 1, period), "one second before the delay ends: not due");
	check(mailstate_poll_due(st, t + MAILSTATE_POLL_DELAY_SECONDS, period), "pending and wanted, delay passed: due");
	mailstate_poll_started(st, t + 60);
	check(st->poll_not_before == 0, "a started search clears the delay");
	check(!mailstate_poll_due(st, t + 61, period), "just searched: not due");

	// A burst: more emails, more wishes, but one search per cooldown
	mailstate_set_pending(st, "b@example.com", t + 70);
	mailstate_poll_wanted(st, t + 70);
	check(!mailstate_poll_due(st, t + 200, period), "wanted again within the cooldown: not due");
	check(!mailstate_poll_due(st, t + 359, period), "299 s after the search: still in the cooldown");
	check(mailstate_poll_due(st, t + 360, period), "300 s after the search: the wanted search is due");
	mailstate_poll_started(st, t + 360);
	check(!mailstate_poll_due(st, t + 361, period), "the wish was met: not due");
	check(!mailstate_poll_due(st, t + 360 + 1000, period), "no email sent, before the period: not due");
	check(!mailstate_poll_due(st, t + 360 + period - 1, period), "one second before the period: not due");
	check(mailstate_poll_due(st, t + 360 + period, period), "the period has passed with an address pending: the periodic search is due");
	mailstate_poll_started(st, t + 360 + period);
	check(!mailstate_poll_due(st, t + 360 + period + 5, period), "after the periodic search: not due");

	// The periodic search stops when nothing is pending any more
	check(mailstate_bounce_result(st, "a@example.com", 1, 0, t + 400 + period) == 1, "a bounce is found");
	check(mailstate_bounce_result(st, "b@example.com", 1, 1, t + 400 + period) == 1, "another bounce is found");
	check(!mailstate_poll_due(st, t + 3 * period, period), "nothing pending: no periodic search");

	// A burst of emails does not keep postponing the search: the first one sets the time
	mailstate_free(st);
	mailstate_set_pending(st, "c@example.com", t);
	mailstate_poll_wanted(st, t);
	mailstate_poll_wanted(st, t + 30);
	mailstate_poll_wanted(st, t + 59);
	check(!mailstate_poll_due(st, t + 59, period), "burst: not due before 60 s from the first email");
	check(mailstate_poll_due(st, t + 60, period), "burst: due 60 s after the first email, the later ones did not postpone it");
	mailstate_poll_started(st, t + 60);

	// After the cooldown, a new email starts a new 60 s delay
	mailstate_poll_wanted(st, t + 1000);
	check(!mailstate_poll_due(st, t + 1059, period), "a later email: not due before 60 s");
	check(mailstate_poll_due(st, t + 1060, period), "a later email: due after 60 s");

	free(st);
}

int main(void)
{
	test_hash();
	test_login_and_blacklist();
	test_welcome_and_bounce();
	test_cache_limit();
	test_queue_and_limits();
	test_digest();
	test_job_files();
	test_poll_cadence();
	return finish("mailstate");
}
