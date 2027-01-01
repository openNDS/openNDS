/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file log.c
    @brief tmpfs and log locations, the debug level for externals, and syslog for scripts
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <dirent.h>
#include <ftw.h>
#include <unistd.h>
#include <syslog.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "lib/log.h"

/* The directories libopennds.sh configure_log_location checks, in order */
static const char *const tmpfs_candidates[] = {
	"/tmp",
	"/run",
	"/var",
	NULL
};

/* The directories libopennds.sh clean removes */
static const char *const clean_dirs[] = {
	"ndsremote",
	"ndsdata",
	"ndscids",
	NULL
};

#define DAEMON_PATH "/usr/bin/opennds"

static int copy_string(const char *src, char *out, size_t out_size)
{
	size_t len = strlen(src);

	if (len + 1 > out_size) {
		if (out_size > 0) {
			out[0] = '\0';
		}

		return -1;
	}

	memcpy(out, src, len + 1);
	return 0;
}

/* Is dir mounted from a source called "tmpfs"? The shell used
 * df | awk '$1=="tmpfs" && $6==dir', which is the same test.
 */
static int is_tmpfs_mount(const char *mounts, const char *dir)
{
	FILE *fp;
	char line[1024];
	char source[256];
	char target[512];
	int found = 0;

	fp = fopen(mounts, "r");

	if (fp == NULL) {
		return 0;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (sscanf(line, "%255s %511s", source, target) != 2) {
			continue;
		}

		if (strcmp(source, "tmpfs") == 0 && strcmp(target, dir) == 0) {
			found = 1;
			break;
		}
	}

	fclose(fp);
	return found;
}

int log_tmpfs_mountpoint(const char *mounts, char *out, size_t out_size)
{
	int i;

	for (i = 0; tmpfs_candidates[i] != NULL; i++) {
		if (is_tmpfs_mount(mounts, tmpfs_candidates[i])) {
			return copy_string(tmpfs_candidates[i], out, out_size);
		}
	}

	return copy_string("/tmp", out, out_size);
}

int log_logdir(const char *tmpfs, const char *log_mountpoint, char *out, size_t out_size)
{
	const char *base = tmpfs;
	int n;

	if (log_mountpoint != NULL && log_mountpoint[0] != '\0') {
		base = log_mountpoint;
	}

	n = snprintf(out, out_size, "%s/ndslog/", base);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

static int remove_entry(const char *path, const struct stat *sb, int typeflag, struct FTW *ftwbuf)
{
	(void)sb;
	(void)ftwbuf;

	if (typeflag == FTW_DP) {
		return rmdir(path);
	}

	return unlink(path);
}

int log_clean(const char *tmpfs)
{
	char path[512];
	struct stat st;
	int i;
	int n;
	int rc = 0;

	for (i = 0; clean_dirs[i] != NULL; i++) {
		n = snprintf(path, sizeof(path), "%s/%s", tmpfs, clean_dirs[i]);

		if (n < 0 || (size_t)n >= sizeof(path)) {
			rc = -1;
			continue;
		}

		// Like [ -d ], this follows a symlink, but nftw then removes only the link
		if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
			continue;
		}

		if (nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS) != 0) {
			rc = -1;
		}
	}

	return rc;
}

static int debuglevel_path(const char *tmpfs, char *out, size_t out_size)
{
	int n = snprintf(out, out_size, "%s/%s", tmpfs, LOG_DEBUGLEVEL_FILE);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int log_get_debuglevel(const char *tmpfs)
{
	char path[512];
	char buf[32];
	FILE *fp;
	char *end;
	long level;

	if (debuglevel_path(tmpfs, path, sizeof(path)) != 0) {
		return 0;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		return 0;
	}

	if (fgets(buf, sizeof(buf), fp) == NULL) {
		fclose(fp);
		return 0;
	}

	fclose(fp);

	errno = 0;
	level = strtol(buf, &end, 10);

	if (errno != 0 || end == buf || level < 0 || level > 1000) {
		return 0;
	}

	return (int)level;
}

int log_set_debuglevel(const char *tmpfs, int level)
{
	char path[512];
	FILE *fp;

	if (level < 0) {
		return -1;
	}

	if (debuglevel_path(tmpfs, path, sizeof(path)) != 0) {
		return -1;
	}

	fp = fopen(path, "w");

	if (fp == NULL) {
		return -1;
	}

	fprintf(fp, "%d", level);

	if (fclose(fp) != 0) {
		return -1;
	}

	return log_get_debuglevel(tmpfs);
}

int log_type_level(const char *type)
{
	if (type == NULL) {
		return -1;
	}

	if (strcmp(type, "emerg") == 0 || strcmp(type, "err") == 0) {
		return 0;
	}

	if (strcmp(type, "notice") == 0 || strcmp(type, "warn") == 0) {
		return 1;
	}

	if (strcmp(type, "info") == 0) {
		return 2;
	}

	if (strcmp(type, "debug") == 0) {
		return 3;
	}

	return -1;
}

int log_type_priority(const char *type)
{
	if (strcmp(type, "emerg") == 0) {
		return LOG_EMERG;
	}

	if (strcmp(type, "err") == 0) {
		return LOG_ERR;
	}

	if (strcmp(type, "warn") == 0) {
		return LOG_WARNING;
	}

	if (strcmp(type, "info") == 0) {
		return LOG_INFO;
	}

	if (strcmp(type, "debug") == 0) {
		return LOG_DEBUG;
	}

	return LOG_NOTICE;
}

/* Is /proc/<pid>/cmdline the daemon: argv[0] is DAEMON_PATH and argv[1], if any, is an option? */
static int is_daemon(const char *proc, const char *pid)
{
	char path[512];
	char cmdline[512];
	FILE *fp;
	size_t len;
	size_t arg0_len;
	int n;

	n = snprintf(path, sizeof(path), "%s/%s/cmdline", proc, pid);

	if (n < 0 || (size_t)n >= sizeof(path)) {
		return 0;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		return 0;
	}

	len = fread(cmdline, 1, sizeof(cmdline) - 1, fp);
	fclose(fp);
	cmdline[len] = '\0';

	if (strcmp(cmdline, DAEMON_PATH) != 0) {
		return 0;
	}

	arg0_len = strlen(cmdline);

	// No arguments: the daemon with its defaults
	if (arg0_len + 1 >= len) {
		return 1;
	}

	if (cmdline[arg0_len + 1] == '-') {
		return 1;
	}

	return 0;
}

int log_daemon_pid(const char *proc)
{
	DIR *dir;
	struct dirent *entry;
	long pid;
	long found = 0;
	char *end;

	dir = opendir(proc);

	if (dir == NULL) {
		return 0;
	}

	while ((entry = readdir(dir)) != NULL) {
		if (!isdigit((unsigned char)entry->d_name[0])) {
			continue;
		}

		pid = strtol(entry->d_name, &end, 10);

		if (*end != '\0' || pid <= 0 || pid == (long)getpid()) {
			continue;
		}

		if (!is_daemon(proc, entry->d_name)) {
			continue;
		}

		// Take the lowest pid if there is more than one
		if (found == 0 || pid < found) {
			found = pid;
		}
	}

	closedir(dir);
	return (int)found;
}

static int pid_file_path(const char *tmpfs, char *out, size_t out_size)
{
	int n;

	if (tmpfs == NULL || tmpfs[0] == '\0') {
		return -1;
	}

	n = snprintf(out, out_size, "%s/%s", tmpfs, LOG_PID_FILE);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int log_pid_file_write(const char *tmpfs, int pid)
{
	char path[512];
	char tmp[520];
	FILE *fp;
	int n;

	if (pid <= 0 || pid_file_path(tmpfs, path, sizeof(path)) != 0) {
		return -1;
	}

	n = snprintf(tmp, sizeof(tmp), "%s.new", path);

	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		return -1;
	}

	fp = fopen(tmp, "w");

	if (fp == NULL) {
		return -1;
	}

	fprintf(fp, "%d\n", pid);

	if (fclose(fp) != 0) {
		unlink(tmp);
		return -1;
	}

	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}

	return 0;
}

int log_pid_file_remove(const char *tmpfs)
{
	char path[512];

	if (pid_file_path(tmpfs, path, sizeof(path)) != 0) {
		return -1;
	}

	if (unlink(path) != 0 && errno != ENOENT) {
		return -1;
	}

	return 0;
}

int log_daemon_pid_find(const char *proc, const char *tmpfs)
{
	char path[512];
	char text[32];
	char procdir[512];
	struct stat st;
	FILE *fp;
	long pid;
	char *end;
	int n;

	if (pid_file_path(tmpfs, path, sizeof(path)) == 0) {
		fp = fopen(path, "r");

		if (fp != NULL) {

			if (fgets(text, sizeof(text), fp) != NULL) {
				pid = strtol(text, &end, 10);

				if (pid > 0 && pid != (long)getpid() && (*end == '\n' || *end == '\0')) {
					n = snprintf(procdir, sizeof(procdir), "%s/%ld", proc, pid);

					if (n > 0 && (size_t)n < sizeof(procdir) && stat(procdir, &st) == 0) {
						fclose(fp);
						return (int)pid;
					}
				}
			}

			fclose(fp);
		}
	}

	return log_daemon_pid(proc);
}

void log_syslog_tag(int pid, char *tag, size_t tag_size, int *flags)
{
	if (pid > 0) {
		snprintf(tag, tag_size, "opennds[%d]", pid);
		return;
	}

	snprintf(tag, tag_size, "opennds");
	*flags |= LOG_PID;
}

/* Is dir a mountpoint in the mount table? The shell used df | grep -w dir. */
static int is_mountpoint(const char *mounts, const char *dir)
{
	FILE *fp;
	char line[1024];
	char source[256];
	char target[512];
	int found = 0;

	fp = fopen(mounts, "r");

	if (fp == NULL) {
		return 0;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (sscanf(line, "%255s %511s", source, target) != 2) {
			continue;
		}

		if (strcmp(target, dir) == 0) {
			found = 1;
			break;
		}
	}

	fclose(fp);
	return found;
}

/* The whole file in a malloc'd buffer, NUL terminated. Missing file: an empty buffer. */
static char *read_all(int fd, size_t *len)
{
	char *buf;
	char *bigger;
	size_t size = 4096;
	size_t used = 0;
	ssize_t n;

	buf = malloc(size);

	if (buf == NULL) {
		return NULL;
	}

	while (1) {
		if (used + 1 >= size) {
			size = size * 2;
			bigger = realloc(buf, size);

			if (bigger == NULL) {
				free(buf);
				return NULL;
			}

			buf = bigger;
		}

		n = read(fd, buf + used, size - 1 - used);

		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}

			free(buf);
			return NULL;
		}

		if (n == 0) {
			break;
		}

		used += (size_t)n;
	}

	buf[used] = '\0';
	*len = used;
	return buf;
}

static int write_all(int fd, const char *buf, size_t len)
{
	ssize_t n;

	while (len > 0) {
		n = write(fd, buf, len);

		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}

			return -1;
		}

		buf += n;
		len -= (size_t)n;
	}

	return 0;
}

static int entrynum_path(const char *tmpfs, char *out, size_t out_size)
{
	int n;

	if (tmpfs == NULL || tmpfs[0] == '\0') {
		return -1;
	}

	n = snprintf(out, out_size, "%s/%s", tmpfs, LOG_ENTRYNUM_FILE);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

static int entrynum_write(int fd, unsigned long value)
{
	char buf[32];
	int n;

	n = snprintf(buf, sizeof(buf), "%lu\n", value);

	if (n < 0 || (size_t)n >= sizeof(buf)) {
		return -1;
	}

	if (lseek(fd, 0, SEEK_SET) < 0) {
		return -1;
	}

	if (write_all(fd, buf, (size_t)n) != 0) {
		return -1;
	}

	if (ftruncate(fd, (off_t)n) != 0) {
		return -1;
	}

	return 0;
}

static unsigned long entrynum_read(int fd)
{
	char buf[32];
	ssize_t n;
	char *end;
	unsigned long value;

	if (lseek(fd, 0, SEEK_SET) < 0) {
		return 0;
	}

	n = read(fd, buf, sizeof(buf) - 1);

	if (n <= 0) {
		return 0;
	}

	buf[n] = '\0';
	errno = 0;
	value = strtoul(buf, &end, 10);

	if (errno != 0 || end == buf) {
		return 0;
	}

	return value;
}

int log_entrynum_reset(const char *tmpfs)
{
	char path[512];
	int fd;
	int rc;

	if (entrynum_path(tmpfs, path, sizeof(path)) != 0) {
		return -1;
	}

	fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);

	if (fd < 0) {
		return -1;
	}

	if (flock(fd, LOCK_EX) != 0) {
		close(fd);
		return -1;
	}

	rc = entrynum_write(fd, 0);
	close(fd);
	return rc;
}

int log_entrynum_next(const char *tmpfs, unsigned long *num)
{
	char path[512];
	int fd;
	unsigned long value;

	if (num == NULL) {
		return -1;
	}

	if (entrynum_path(tmpfs, path, sizeof(path)) != 0) {
		return -1;
	}

	fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);

	if (fd < 0) {
		return -1;
	}

	if (flock(fd, LOCK_EX) != 0) {
		close(fd);
		return -1;
	}

	value = entrynum_read(fd);
	value++;

	if ((long)value < 0) {
		value = 1;
	}

	if (entrynum_write(fd, value) != 0) {
		close(fd);
		return -1;
	}

	close(fd);
	*num = value;
	return 0;
}

int log_entrynum_prefix(const char *tmpfs, const char *text, char *out, size_t out_size)
{
	unsigned long value;
	int n;
	int rc;

	if (out == NULL || out_size == 0) {
		return -1;
	}

	if (text == NULL) {
		text = "";
	}

	value = 1;
	rc = log_entrynum_next(tmpfs, &value);

	if (rc != 0) {
		value = 1;
	}

	n = snprintf(out, out_size, "[%lu] %s", value, text);

	if (n < 0) {
		out[0] = '\0';
		return -1;
	}

	if ((size_t)n >= out_size) {
		return -1;
	}

	return rc;
}

/* Keep the last keep lines of the open log, as tail -n keep did.
 * The file is rewritten in place, so the lock on it stays good.
 */
static int cut_lines(int fd, long long keep)
{
	char *buf;
	char *start;
	size_t len = 0;
	size_t i;
	long long lines = 0;
	int rc;

	if (lseek(fd, 0, SEEK_SET) < 0) {
		return -1;
	}

	buf = read_all(fd, &len);

	if (buf == NULL) {
		return -1;
	}

	/* Walk back from the end. A last line without a newline still counts. */
	start = buf;
	i = len;

	if (i > 0 && buf[i - 1] == '\n') {
		i--;
	}

	while (i > 0) {
		if (buf[i - 1] == '\n') {
			lines++;

			if (lines >= keep) {
				start = buf + i;
				break;
			}
		}

		i--;
	}

	if (keep <= 0) {
		start = buf + len;
	}

	if (start == buf) {
		free(buf);
		return 0;
	}

	rc = 0;

	if (ftruncate(fd, 0) != 0 || lseek(fd, 0, SEEK_SET) < 0) {
		rc = -1;
	}

	if (rc == 0) {
		rc = write_all(fd, start, len - (size_t)(start - buf));
	}

	free(buf);
	return rc;
}

/* The date as busybox date prints it, then ", " */
static void date_prefix(time_t now, char *out, size_t out_size)
{
	struct tm tm;
	char date[64];

	localtime_r(&now, &tm);

	if (strftime(date, sizeof(date), "%a %b %e %H:%M:%S %Z %Y", &tm) == 0) {
		date[0] = '\0';
	}

	snprintf(out, out_size, "%s, ", date);
}

/* Is there room for the log? */
static int has_room_on(const char *tmpfs, const char *mountpoint, int fd)
{
	struct statvfs vfs;
	struct stat st;
	unsigned long long available;
	unsigned long long filesize;

	if (statvfs(mountpoint, &vfs) != 0) {
		return 0;
	}

	// kB free for an ordinary user, as df shows
	available = ((unsigned long long)vfs.f_bavail * vfs.f_frsize) / 1024;

	if (strcmp(mountpoint, tmpfs) != 0) {
		return available > 10;
	}

	if (fstat(fd, &st) != 0) {
		return 0;
	}

	// kB used by the log, as ls -s shows
	filesize = (unsigned long long)st.st_blocks / 2;

	if (filesize == 0) {
		filesize = 1;
	}

	return available / filesize >= 10;
}

static int has_room(const struct log_place *place, const char *mountpoint, int fd)
{
	return has_room_on(place->tmpfs, mountpoint, fd);
}

int log_write(const struct log_place *place, const char *logname, const char *text, int date_inhibit, time_t now)
{
	const char *mountpoint;
	char logdir[512];
	char logfile[768];
	char prefix[96];
	struct stat st;
	int is_new;
	int fd;
	int rc;
	int n;

	if (text == NULL || text[0] == '\0') {
		return -1;
	}

	if (logname == NULL || logname[0] == '\0') {
		logname = LOG_DEFAULT_NAME;
	}

	if (strchr(logname, '/') != NULL || strcmp(logname, ".") == 0 || strcmp(logname, "..") == 0) {
		return -1;
	}

	mountpoint = place->tmpfs;

	if (place->log_mountpoint != NULL && place->log_mountpoint[0] != '\0') {
		mountpoint = place->log_mountpoint;
	}

	if (!is_mountpoint(place->mounts, mountpoint)) {
		return LOG_WRITE_NOT_MOUNTED;
	}

	if (log_logdir(place->tmpfs, mountpoint, logdir, sizeof(logdir)) != 0) {
		return -1;
	}

	if (mkdir(logdir, 0755) != 0 && errno != EEXIST) {
		return -1;
	}

	n = snprintf(logfile, sizeof(logfile), "%s%s", logdir, logname);

	if (n < 0 || (size_t)n >= sizeof(logfile)) {
		return -1;
	}

	prefix[0] = '\0';

	if (!date_inhibit) {
		date_prefix(now, prefix, sizeof(prefix));
	}

	is_new = (stat(logfile, &st) != 0);

	fd = open(logfile, O_RDWR | O_CREAT | O_CLOEXEC, 0644);

	if (fd < 0) {
		return -1;
	}

	// The daemon and scripts can write at the same time
	if (flock(fd, LOCK_EX) != 0) {
		close(fd);
		return -1;
	}

	rc = 0;

	if (is_new && !date_inhibit) {
		if (write_all(fd, prefix, strlen(prefix)) != 0 || write_all(fd, "New log file created\n", 21) != 0) {
			rc = -1;
		}
	}

	if (rc == 0 && place->max_entries > 0) {
		rc = cut_lines(fd, place->max_entries - 1);
	}

	if (rc == 0 && !has_room(place, mountpoint, fd)) {
		rc = LOG_WRITE_TOO_BIG;
	}

	if (rc == 0) {
		if (lseek(fd, 0, SEEK_END) < 0) {
			rc = -1;
		}
	}

	if (rc == 0) {
		if (write_all(fd, prefix, strlen(prefix)) != 0 || write_all(fd, text, strlen(text)) != 0 || write_all(fd, "\n", 1) != 0) {
			rc = -1;
		}
	}

	close(fd);
	return rc;
}

int log_remove_key(const struct log_place *place, const char *logname, const char *key)
{
	char logdir[512];
	char logfile[768];
	char *buf;
	char *line;
	char *next;
	char *kept;
	size_t len = 0;
	size_t kept_len = 0;
	size_t key_len;
	size_t line_len;
	int fd;
	int rc = 0;
	int n;

	if (logname == NULL || logname[0] == '\0' || key == NULL || key[0] == '\0') {
		return -1;
	}

	if (strchr(logname, '/') != NULL || strcmp(logname, ".") == 0 || strcmp(logname, "..") == 0) {
		return -1;
	}

	if (strchr(key, '\n') != NULL) {
		return -1;
	}

	if (log_logdir(place->tmpfs, place->log_mountpoint, logdir, sizeof(logdir)) != 0) {
		return -1;
	}

	n = snprintf(logfile, sizeof(logfile), "%s%s", logdir, logname);

	if (n < 0 || (size_t)n >= sizeof(logfile)) {
		return -1;
	}

	fd = open(logfile, O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		if (errno == ENOENT) {
			return 0;
		}

		return -1;
	}

	if (flock(fd, LOCK_EX) != 0) {
		close(fd);
		return -1;
	}

	buf = read_all(fd, &len);

	if (buf == NULL) {
		close(fd);
		return -1;
	}

	kept = malloc(len + 1);

	if (kept == NULL) {
		free(buf);
		close(fd);
		return -1;
	}

	key_len = strlen(key);
	line = buf;

	while (line < buf + len) {
		next = strchr(line, '\n');

		if (next == NULL) {
			line_len = strlen(line);
		} else {
			line_len = (size_t)(next - line) + 1;
		}

		if (!(strncmp(line, key, key_len) == 0 && line[key_len] == '=')) {
			memcpy(kept + kept_len, line, line_len);
			kept_len += line_len;
		}

		line += line_len;
	}

	if (kept_len != len) {
		if (ftruncate(fd, 0) != 0 || lseek(fd, 0, SEEK_SET) < 0) {
			rc = -1;
		}

		if (rc == 0) {
			rc = write_all(fd, kept, kept_len);
		}
	}

	free(kept);
	free(buf);
	close(fd);
	return rc;
}

int log_mountpoint_check(const char *mounts, const char *dir, const char *root, const char *overlay)
{
	struct stat st_dir;
	struct stat st_other;

	if (dir == NULL || dir[0] == '\0') {
		return LOG_MP_NOT_MOUNTED;
	}

	if (!is_mountpoint(mounts, dir)) {
		return LOG_MP_NOT_MOUNTED;
	}

	if (stat(dir, &st_dir) != 0) {
		return LOG_MP_NOT_MOUNTED;
	}

	if (stat(root, &st_other) == 0 && st_other.st_dev == st_dir.st_dev) {
		return LOG_MP_ON_FLASH;
	}

	if (overlay != NULL && stat(overlay, &st_other) == 0 && st_other.st_dev == st_dir.st_dev) {
		return LOG_MP_ON_FLASH;
	}

	if (access(dir, W_OK) != 0) {
		return LOG_MP_NOT_WRITABLE;
	}

	return LOG_MP_OK;
}

const char *log_mountpoint_problem(int result)
{
	if (result == LOG_MP_NOT_MOUNTED) {
		return "it is not a mountpoint, so logs could fill the file system it is on";
	}

	if (result == LOG_MP_ON_FLASH) {
		return "it is on the router's own flash storage, and writing logs there wears the flash out";
	}

	if (result == LOG_MP_NOT_WRITABLE) {
		return "it cannot be written to";
	}

	return "it is fine";
}

int log_mountpoint_resolve(const char *mounts, const char *tmpfs, const char *configured, char *out, size_t out_size)
{
	int result;

	if (configured == NULL || configured[0] == '\0') {
		if (copy_string(tmpfs, out, out_size) != 0) {
			return -1;
		}

		return LOG_MP_OK;
	}

	result = log_mountpoint_check(mounts, configured, "/", "/overlay");

	if (result == LOG_MP_OK) {
		if (copy_string(configured, out, out_size) != 0) {
			return -1;
		}
	} else {
		if (copy_string(tmpfs, out, out_size) != 0) {
			return -1;
		}
	}

	return result;
}

int log_main_path(const char *mountpoint, char *out, size_t out_size)
{
	int n;

	n = snprintf(out, out_size, "%s/%s/%s", mountpoint, LOG_MAIN_DIR, LOG_MAIN_NAME);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int log_type_to_syslog(const char *type)
{
	if (type == NULL) {
		return 1;
	}

	if (strcmp(type, "info") == 0) {
		return 0;
	}

	if (strcmp(type, "debug") == 0) {
		return 0;
	}

	return 1;
}

const char *log_priority_type(int priority)
{
	switch (priority) {
		case LOG_EMERG:
		case LOG_ALERT:
			return "emerg";
		case LOG_CRIT:
			return "crit";
		case LOG_ERR:
			return "err";
		case LOG_WARNING:
			return "warn";
		case LOG_INFO:
			return "info";
		case LOG_DEBUG:
			return "debug";
		default:
			return "notice";
	}
}

/* Append one line to <mountpoint>/opennds/<name>, as log_main_write does */
static int log_file_write(const char *mountpoint, const char *tmpfs, long long max_entries, int trim,
	const char *name, const char *head, const char *text, time_t now)
{
	char logdir[512];
	char logfile[768];
	char prefix[96];
	char line_head[256];
	struct stat st;
	int is_new;
	int fd;
	int rc;
	int n;

	if (mountpoint == NULL || mountpoint[0] == '\0' || text == NULL || text[0] == '\0') {
		return -1;
	}

	n = snprintf(logdir, sizeof(logdir), "%s/%s", mountpoint, LOG_MAIN_DIR);

	if (n < 0 || (size_t)n >= sizeof(logdir)) {
		return -1;
	}

	if (mkdir(logdir, 0755) != 0 && errno != EEXIST) {
		return -1;
	}

	n = snprintf(logfile, sizeof(logfile), "%s/%s", logdir, name);

	if (n < 0 || (size_t)n >= sizeof(logfile)) {
		return -1;
	}

	date_prefix(now, prefix, sizeof(prefix));

	// "date, " becomes "date "
	n = (int)strlen(prefix);

	if (n >= 2) {
		prefix[n - 2] = ' ';
		prefix[n - 1] = '\0';
	}

	snprintf(line_head, sizeof(line_head), "%s%s", prefix, head);

	is_new = (stat(logfile, &st) != 0);

	fd = open(logfile, O_RDWR | O_CREAT | O_CLOEXEC, 0644);

	if (fd < 0) {
		return -1;
	}

	// The daemon and the opennds command can write at the same time
	if (flock(fd, LOCK_EX) != 0) {
		close(fd);
		return -1;
	}

	rc = 0;

	if (is_new) {
		if (write_all(fd, prefix, strlen(prefix)) != 0 || write_all(fd, "New log file created\n", 21) != 0) {
			rc = -1;
		}
	}

	if (rc == 0 && trim && max_entries > 0) {
		rc = cut_lines(fd, max_entries - 1);
	}

	if (rc == 0 && !has_room_on(tmpfs, mountpoint, fd)) {
		rc = LOG_WRITE_TOO_BIG;
	}

	if (rc == 0 && lseek(fd, 0, SEEK_END) < 0) {
		rc = -1;
	}

	if (rc == 0) {
		if (write_all(fd, line_head, strlen(line_head)) != 0 || write_all(fd, text, strlen(text)) != 0 || write_all(fd, "\n", 1) != 0) {
			rc = -1;
		}
	}

	close(fd);
	return rc;
}

int log_main_write(const char *mountpoint, const char *tmpfs, long long max_entries, int trim,
	const char *type, int pid, const char *text, time_t now)
{
	char head[160];

	snprintf(head, sizeof(head), "daemon.%s opennds[%d]: ", type, pid);
	return log_file_write(mountpoint, tmpfs, max_entries, trim, LOG_MAIN_NAME, head, text, now);
}

int log_email_path(const char *mountpoint, char *out, size_t out_size)
{
	int n;

	n = snprintf(out, out_size, "%s/%s/%s", mountpoint, LOG_MAIN_DIR, LOG_EMAIL_NAME);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int log_email_write(const char *mountpoint, const char *tmpfs, long long max_entries, const char *text, time_t now)
{
	char line[1024];
	size_t i;

	if (text == NULL) {
		return -1;
	}

	// One line: a control character (a line break in a reply from a mail server, say) becomes a space
	snprintf(line, sizeof(line), "%s", text);

	for (i = 0; line[i] != '\0'; i++) {
		if ((unsigned char)line[i] < 0x20 || line[i] == 0x7f) {
			line[i] = ' ';
		}
	}

	return log_file_write(mountpoint, tmpfs, max_entries, 1, LOG_EMAIL_NAME, "email: ", line, now);
}
