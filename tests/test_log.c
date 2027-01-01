/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_log.c
    @brief Host tests for src/lib/log.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <syslog.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <time.h>

#include "lib/log.h"
#include "lib/spawn.h"
#include "test_common.h"

static void write_file(const char *path, const char *text, size_t len)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fwrite(text, 1, len, fp);
	fclose(fp);
}

static void write_text(const char *path, const char *text)
{
	write_file(path, text, strlen(text));
}

static int exists(const char *path)
{
	struct stat st;

	return lstat(path, &st) == 0;
}

static void make_proc_entry(const char *proc, const char *pid, const char *cmdline, size_t len)
{
	char path[512];

	snprintf(path, sizeof(path), "%s/%s", proc, pid);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/%s/cmdline", proc, pid);
	write_file(path, cmdline, len);
}

static char *read_text(const char *path)
{
	static char buf[8192];
	FILE *fp = fopen(path, "r");
	size_t len;

	buf[0] = '\0';

	if (fp == NULL) {
		return buf;
	}

	len = fread(buf, 1, sizeof(buf) - 1, fp);
	buf[len] = '\0';
	fclose(fp);
	return buf;
}

static int cmp_ulong(const void *a, const void *b)
{
	const unsigned long xa = *(const unsigned long *)a;
	const unsigned long xb = *(const unsigned long *)b;

	if (xa < xb) {
		return -1;
	}

	if (xa > xb) {
		return 1;
	}

	return 0;
}

static void test_entrynum(const char *dir)
{
	char path[512];
	char out[64];
	char buf[64];
	char childpath[512];
	unsigned long n;
	unsigned long nums[200];
	int i;
	int j;
	int status;
	int total;
	int unique;
	pid_t pid;
	FILE *fp;
	const int children = 4;
	const int each = 50;

	snprintf(path, sizeof(path), "%s/%s", dir, LOG_ENTRYNUM_FILE);
	unlink(path);

	check(log_entrynum_next(dir, &n) == 0 && n == 1, "a missing counter file starts at 1");
	check(log_entrynum_next(dir, &n) == 0 && n == 2, "the next line is 2");
	check(log_entrynum_reset(dir) == 0, "the counter can be reset");
	check(log_entrynum_next(dir, &n) == 0 && n == 1, "after a reset the next line is 1");

	check(log_entrynum_reset(dir) == 0, "reset before a prefix");
	check(log_entrynum_prefix(dir, "hello", out, sizeof(out)) == 0 && strcmp(out, "[1] hello") == 0,
		"the prefix is [N] and a space before the message");
	check(log_entrynum_prefix(dir, "world", out, sizeof(out)) == 0 && strcmp(out, "[2] world") == 0,
		"the prefix increments");

	snprintf(buf, sizeof(buf), "%ld\n", LONG_MAX);
	write_text(path, buf);
	check(log_entrynum_next(dir, &n) == 0 && n == 1, "the counter wraps to 1 when it would overflow a signed long");

	unlink(path);
	total = children * each;

	for (i = 0; i < children; i++) {
		pid = fork();

		if (pid < 0) {
			check(0, "fork for the counter test");
			return;
		}

		if (pid == 0) {
			snprintf(childpath, sizeof(childpath), "%s/entrynum-child-%d", dir, i);
			fp = fopen(childpath, "w");

			if (fp == NULL) {
				_exit(2);
			}

			for (j = 0; j < each; j++) {
				if (log_entrynum_next(dir, &n) != 0) {
					fclose(fp);
					_exit(3);
				}

				fprintf(fp, "%lu\n", n);
			}

			fclose(fp);
			_exit(0);
		}
	}

	for (i = 0; i < children; i++) {
		if (wait(&status) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			check(0, "a concurrent writer finished cleanly");
			return;
		}
	}

	j = 0;

	for (i = 0; i < children; i++) {
		snprintf(childpath, sizeof(childpath), "%s/entrynum-child-%d", dir, i);
		fp = fopen(childpath, "r");

		if (fp == NULL) {
			check(0, "a concurrent writer's results can be read");
			return;
		}

		while (j < total && fscanf(fp, "%lu", &nums[j]) == 1) {
			j++;
		}

		fclose(fp);
	}

	check(j == total, "every concurrent increment was recorded");
	qsort(nums, (size_t)j, sizeof(nums[0]), cmp_ulong);
	unique = 1;

	for (i = 0; i < j; i++) {
		if (nums[i] != (unsigned long)(i + 1)) {
			unique = 0;
			break;
		}
	}

	check(unique && j == total, "concurrent writers share one sequence with no gaps or duplicates");
}

int main(void)
{
	char dir_template[] = "/tmp/opennds-test-log-XXXXXX";
	char *dir;
	char path[512];
	char mounts[512];
	char proc[512];
	char out[64];
	char tiny[3];
	char *rm_argv[] = {"rm", "-r", NULL, NULL};

	dir = mkdtemp(dir_template);

	if (dir == NULL) {
		perror("mkdtemp");
		return 2;
	}

	// tmpfs mountpoint
	snprintf(mounts, sizeof(mounts), "%s/mounts", dir);
	write_text(mounts, "/dev/root / squashfs ro 0 0\ntmpfs /tmp tmpfs rw 0 0\ntmpfs /dev tmpfs rw 0 0\n");
	check(log_tmpfs_mountpoint(mounts, out, sizeof(out)) == 0 && strcmp(out, "/tmp") == 0, "tmpfs is /tmp when /tmp is tmpfs");

	write_text(mounts, "/dev/sda1 / ext4 rw 0 0\ntmpfs /run tmpfs rw 0 0\ntmpfs /var tmpfs rw 0 0\n");
	check(log_tmpfs_mountpoint(mounts, out, sizeof(out)) == 0 && strcmp(out, "/run") == 0, "tmpfs is the first of /tmp /run /var");

	write_text(mounts, "/dev/sda1 / ext4 rw 0 0\nnone /run tmpfs rw 0 0\n");
	check(log_tmpfs_mountpoint(mounts, out, sizeof(out)) == 0 && strcmp(out, "/tmp") == 0, "a source other than tmpfs does not count, as with df");

	check(log_tmpfs_mountpoint("/nonexistent/mounts", out, sizeof(out)) == 0 && strcmp(out, "/tmp") == 0, "tmpfs defaults to /tmp");
	check(log_tmpfs_mountpoint(mounts, tiny, sizeof(tiny)) == -1, "tmpfs reports a short buffer");

	// log directory
	check(log_logdir("/tmp", NULL, out, sizeof(out)) == 0 && strcmp(out, "/tmp/ndslog/") == 0, "logdir defaults to the tmpfs");
	check(log_logdir("/tmp", "", out, sizeof(out)) == 0 && strcmp(out, "/tmp/ndslog/") == 0, "an empty log_mountpoint uses the tmpfs");
	check(log_logdir("/tmp", "/mnt/usb", out, sizeof(out)) == 0 && strcmp(out, "/mnt/usb/ndslog/") == 0, "log_mountpoint overrides the tmpfs");

	// clean
	snprintf(path, sizeof(path), "%s/ndsdata", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/ndsdata/sub", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/ndsdata/sub/file", dir);
	write_text(path, "x");
	snprintf(path, sizeof(path), "%s/ndscids", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/ndscids/abc", dir);
	write_text(path, "y");
	snprintf(path, sizeof(path), "%s/ndslog", dir);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/ndsremote", dir);
	write_text(path, "not a directory");

	check(log_clean(dir) == 0, "clean succeeds");
	snprintf(path, sizeof(path), "%s/ndsdata", dir);
	check(!exists(path), "clean removes ndsdata and its contents");
	snprintf(path, sizeof(path), "%s/ndscids", dir);
	check(!exists(path), "clean removes ndscids");
	snprintf(path, sizeof(path), "%s/ndslog", dir);
	check(exists(path), "clean keeps ndslog");
	snprintf(path, sizeof(path), "%s/ndsremote", dir);
	check(exists(path), "clean keeps an ndsremote that is not a directory, as [ -d ] does");
	unlink(path);
	snprintf(path, sizeof(path), "%s/ndslog", dir);
	rmdir(path);

	// debug level
	check(log_get_debuglevel(dir) == 0, "debuglevel is 0 when never set");
	check(log_set_debuglevel(dir, 3) == 3, "set debuglevel reads back the level");
	check(log_get_debuglevel(dir) == 3, "get debuglevel");
	snprintf(path, sizeof(path), "%s/ndsdebuglevel", dir);
	check(exists(path), "the level is in ndsdebuglevel");
	check(log_set_debuglevel(dir, -1) == -1, "a negative level is refused");
	check(log_set_debuglevel("/nonexistent", 1) == -1, "set debuglevel reports a write failure");

	// syslog
	check(log_type_level("emerg") == 0 && log_type_level("err") == 0, "emerg and err are level 0");
	check(log_type_level("notice") == 1 && log_type_level("warn") == 1, "notice and warn are level 1");
	check(log_type_level("info") == 2 && log_type_level("debug") == 3, "info is 2 and debug is 3");
	check(log_type_level("bogus") == -1 && log_type_level(NULL) == -1, "an unknown type is -1");
	check(log_type_to_syslog("err") && log_type_to_syslog("notice") && log_type_to_syslog("warn"), "err, warn and notice go to syslog");
	check(!log_type_to_syslog("info") && !log_type_to_syslog("debug"), "info and debug go to the log file only");
	check(strcmp(log_priority_type(LOG_ERR), "err") == 0 && strcmp(log_priority_type(LOG_DEBUG), "debug") == 0, "a priority has its type word");
	check(log_type_priority("warn") == LOG_WARNING && log_type_priority("bogus") == LOG_NOTICE, "a type has its priority");
	unlink(path);

	// daemon pid
	snprintf(proc, sizeof(proc), "%s/proc", dir);
	mkdir(proc, 0755);
	check(log_daemon_pid(proc) == 0, "no daemon in an empty proc");
	make_proc_entry(proc, "300", "/usr/bin/opennds\0faskey\0show\0", 29);
	make_proc_entry(proc, "301", "/bin/sh\0/usr/bin/opennds\0", 25);
	make_proc_entry(proc, "302", "/usr/bin/opennds-other\0-f\0", 26);
	check(log_daemon_pid(proc) == 0, "commands, scripts and other programs are not the daemon");
	make_proc_entry(proc, "500", "/usr/bin/opennds\0-f\0", 20);
	check(log_daemon_pid(proc) == 500, "the daemon started with -f is found");
	make_proc_entry(proc, "450", "/usr/bin/opennds\0", 17);
	check(log_daemon_pid(proc) == 450, "the lowest daemon pid is taken");

	// pid file: the daemon's own record wins, if that process exists
	{
		char tag[32];
		int flags = 0;

		check(log_pid_file_write(dir, 777) == 0, "the pid file is written");
		check(log_daemon_pid_find(proc, dir) == 450, "a pid file for a process that is gone is ignored");
		make_proc_entry(proc, "777", "/lib/ld-musl-x86_64.so.1\0/tmp/opennds\0-f\0", 41);
		check(log_daemon_pid_find(proc, dir) == 777, "the pid file names the daemon, however it was started");
		check(log_pid_file_remove(dir) == 0, "the pid file is removed");
		check(log_pid_file_remove(dir) == 0, "removing it again is fine");
		check(log_daemon_pid_find(proc, dir) == 450, "without the pid file the daemon is found in proc");
		log_syslog_tag(777, tag, sizeof(tag), &flags);
		check(strcmp(tag, "opennds[777]") == 0 && flags == 0, "the tag has the daemon pid");
		log_syslog_tag(0, tag, sizeof(tag), &flags);
		check(strcmp(tag, "opennds") == 0 && (flags & LOG_PID), "with no daemon the tag is opennds with LOG_PID, never opennds[]");
	}

	// write_log
	{
		struct log_place place;
		char logdir[512];
		char line[600];
		char logfile[600];
		time_t when = 1764460800;
		int i;

		snprintf(logdir, sizeof(logdir), "%s/logs", dir);
		mkdir(logdir, 0755);
		snprintf(line, sizeof(line), "tmpfs %s tmpfs rw 0 0\n", dir);
		write_text(mounts, line);

		place.mounts = mounts;
		place.tmpfs = dir;
		place.log_mountpoint = logdir;
		place.max_entries = 100;
		check(log_write(&place, NULL, "x", 0, when) == LOG_WRITE_NOT_MOUNTED, "write_log refuses a log mountpoint that is not mounted");
		snprintf(logfile, sizeof(logfile), "%s/ndslog", logdir);
		check(!exists(logfile), "nothing is created when the log mountpoint is not mounted");

		place.log_mountpoint = "";
		setenv("TZ", "UTC", 1);
		tzset();
		check(log_write(&place, NULL, "first", 0, when) == LOG_WRITE_DONE, "write_log writes to the tmpfs");
		snprintf(logfile, sizeof(logfile), "%s/ndslog/ndslog.log", dir);
		check(strcmp(read_text(logfile), "Sun Nov 30 00:00:00 UTC 2025, New log file created\nSun Nov 30 00:00:00 UTC 2025, first\n") == 0, "a new log starts with the date and New log file created");
		check(log_write(&place, "authlog.log", "b64=0", 1, when) == LOG_WRITE_DONE, "write_log without the date");
		snprintf(logfile, sizeof(logfile), "%s/ndslog/authlog.log", dir);
		check(strcmp(read_text(logfile), "b64=0\n") == 0, "no date and no header with date_inhibit");
		check(log_write(&place, "../x", "y", 0, when) == -1 && log_write(&place, "..", "y", 0, when) == -1, "write_log refuses a log name with a path");
		check(log_write(&place, NULL, "", 0, when) == -1, "write_log refuses an empty text");

		place.max_entries = 3;

		for (i = 0; i < 5; i++) {
			snprintf(line, sizeof(line), "line %d", i);
			log_write(&place, "cut.log", line, 1, when);
		}

		snprintf(logfile, sizeof(logfile), "%s/ndslog/cut.log", dir);
		check(strcmp(read_text(logfile), "line 2\nline 3\nline 4\n") == 0, "max_log_entries keeps the last lines, the new one included");
		place.max_entries = 1;
		log_write(&place, "cut.log", "only", 1, when);
		check(strcmp(read_text(logfile), "only\n") == 0, "max_log_entries 1 keeps only the new line");
		place.max_entries = 0;
		log_write(&place, "cut.log", "more", 1, when);
		check(strcmp(read_text(logfile), "only\nmore\n") == 0, "max_log_entries 0 keeps everything");

		// another mountpoint
		snprintf(line, sizeof(line), "tmpfs %s tmpfs rw 0 0\n/dev/sda1 %s ext4 rw 0 0\n", dir, logdir);
		write_text(mounts, line);
		place.log_mountpoint = logdir;
		check(log_write(&place, NULL, "usb", 1, when) == LOG_WRITE_DONE, "write_log writes to a mounted log_mountpoint");
		snprintf(logfile, sizeof(logfile), "%s/ndslog/ndslog.log", logdir);
		check(strcmp(read_text(logfile), "usb\n") == 0, "the log is in <log_mountpoint>/ndslog/");

		// the flash check
		check(log_mountpoint_check(mounts, logdir, "/nonexistent", NULL) == LOG_MP_OK, "a mounted log_mountpoint on another device passes");
		check(log_mountpoint_check(mounts, logdir, dir, NULL) == LOG_MP_ON_FLASH, "a log_mountpoint on the same device as / is on flash");
		check(log_mountpoint_check(mounts, logdir, "/nonexistent", dir) == LOG_MP_ON_FLASH, "a log_mountpoint on the same device as /overlay is on flash");
		snprintf(line, sizeof(line), "tmpfs %s tmpfs rw 0 0\n", dir);
		write_text(mounts, line);
		check(log_mountpoint_check(mounts, logdir, "/nonexistent", NULL) == LOG_MP_NOT_MOUNTED, "a folder that is not a mountpoint fails");
		check(log_mountpoint_resolve(mounts, dir, "", logfile, sizeof(logfile)) == LOG_MP_OK && strcmp(logfile, dir) == 0, "no log_mountpoint means the tmpfs");
		check(log_mountpoint_resolve(mounts, dir, logdir, logfile, sizeof(logfile)) == LOG_MP_NOT_MOUNTED && strcmp(logfile, dir) == 0, "a refused log_mountpoint falls back to the tmpfs");

		// openNDS's own log
		check(log_main_write(dir, dir, 3, 1, "notice", 42, "one", when) == LOG_WRITE_DONE, "the openNDS log is written");
		snprintf(logfile, sizeof(logfile), "%s/opennds/opennds_log.log", dir);
		check(strcmp(read_text(logfile), "Sun Nov 30 00:00:00 UTC 2025 New log file created\nSun Nov 30 00:00:00 UTC 2025 daemon.notice opennds[42]: one\n") == 0, "its lines have the date, the type and the pid");
		log_main_write(dir, dir, 3, 0, "info", 42, "two", when);
		log_main_write(dir, dir, 3, 0, "info", 42, "three", when);
		log_main_write(dir, dir, 3, 1, "debug", 42, "four", when);
		check(strcmp(read_text(logfile), "Sun Nov 30 00:00:00 UTC 2025 daemon.info opennds[42]: two\nSun Nov 30 00:00:00 UTC 2025 daemon.info opennds[42]: three\nSun Nov 30 00:00:00 UTC 2025 daemon.debug opennds[42]: four\n") == 0, "a trim keeps max_log_entries lines, the new one included");
		check(log_main_write(dir, dir, 3, 1, "info", 42, "", when) == -1, "an empty line is refused");

		// The email log: beside openNDS's own log, kept the same way
		check(log_email_path(dir, logfile, sizeof(logfile)) == 0 && strstr(logfile, "/opennds/email_log.log") != NULL, "the email log is in the folder of the openNDS log");
		check(log_email_write(dir, dir, 3, "welcome sent, email=a@example.com", when) == LOG_WRITE_DONE, "the email log is written");
		check(strcmp(read_text(logfile), "Sun Nov 30 00:00:00 UTC 2025 New log file created\nSun Nov 30 00:00:00 UTC 2025 email: welcome sent, email=a@example.com\n") == 0, "its lines have the date and email:");
		log_email_write(dir, dir, 3, "two", when);
		log_email_write(dir, dir, 3, "three\nwith a break", when);
		log_email_write(dir, dir, 3, "four", when);
		check(strcmp(read_text(logfile), "Sun Nov 30 00:00:00 UTC 2025 email: two\nSun Nov 30 00:00:00 UTC 2025 email: three with a break\nSun Nov 30 00:00:00 UTC 2025 email: four\n") == 0, "the email log keeps max_log_entries lines, and a line break becomes a space");
		check(log_email_write(dir, dir, 3, "", when) == -1, "an empty email log line is refused");
		log_email_write(dir, dir, 0, "five", when);
		check(strstr(read_text(logfile), "email: five\n") != NULL && strstr(read_text(logfile), "email: two\n") != NULL, "max_log_entries 0 keeps every line");
		snprintf(line, sizeof(line), "%s/opennds/opennds_log.log", dir);
		check(strstr(read_text(line), "email:") == NULL, "email lines are not in the openNDS log");
	}

	test_entrynum(dir);

	rm_argv[2] = dir;

	if (spawn_run(rm_argv, 10000) != 0) {
		printf("could not remove %s\n", dir);
	}

	return finish("log");
}
