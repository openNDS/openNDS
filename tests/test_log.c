/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_log.c
    @brief Host tests for src/lib/log.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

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
	check(log_syslog(dir, "", "err") == -1, "syslog refuses an empty message");
	log_set_debuglevel(dir, 1);
	check(log_syslog(dir, "test_log: not logged", "info") == 0, "syslog skips info at debuglevel 1");
	check(log_syslog(dir, "test_log: not logged", "debug") == 0, "syslog skips debug at debuglevel 1");
	log_set_debuglevel(dir, 0);
	check(log_syslog(dir, "test_log: not logged", "bogus") == 0, "an unknown type is notice, skipped at debuglevel 0");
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

	rm_argv[2] = dir;

	if (spawn_run(rm_argv, 10000) != 0) {
		printf("could not remove %s\n", dir);
	}

	return finish("log");
}
