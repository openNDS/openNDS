/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file spawn.c
    @brief Run external programs from an argv array, never through a shell
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Every argument is passed to the program as it is. Nothing is parsed by a
    shell, so quotes, spaces, $() and ; in client data are just data.

    The program inherits no file descriptors from these calls: the pipes are
    opened close-on-exec, so a program started by another thread at the same
    time does not keep them open. Signals are reset to their defaults and
    unblocked in the child, as a shell would leave them.

    The SIGCHLD handler in the daemon only collects pids it has been given,
    so the waitpid() here always gets its own child.
*/

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "spawn.h"

extern char **environ;

/* How often a program with a timeout, but no pipes, is checked */
#define SPAWN_POLL_MS 20

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);

	return ((long long)ts.tv_sec * 1000) + (ts.tv_nsec / 1000000);
}

/* Milliseconds left before the deadline, -1 for no deadline, 0 when it has passed */
static int time_left(long long deadline)
{
	long long left;

	if (deadline == 0) {
		return -1;
	}

	left = deadline - now_ms();

	if (left < 0) {
		left = 0;
	}

	return (int)left;
}

static void close_fd(int *fd)
{
	if (*fd >= 0) {
		close(*fd);
		*fd = -1;
	}
}

/* Wait for the child. Kill it if the deadline passes first.
 * Returns 0 when it has exited, 1 when it was killed for the timeout, -1 on error.
 */
static int wait_child(pid_t pid, long long deadline, int *status)
{
	pid_t waited;

	while (1) {
		if (deadline == 0) {
			waited = waitpid(pid, status, 0);
		} else {
			waited = waitpid(pid, status, WNOHANG);
		}

		if (waited == pid) {
			return 0;
		}

		if (waited < 0) {
			if (errno == EINTR) {
				continue;
			}

			return -1;
		}

		if (time_left(deadline) == 0) {
			kill(pid, SIGKILL);

			do {
				waited = waitpid(pid, status, 0);
			} while (waited < 0 && errno == EINTR);

			return 1;
		}

		poll(NULL, 0, SPAWN_POLL_MS);
	}
}

/* Set up the child's stdin, stdout and stderr */
static int setup_actions(posix_spawn_file_actions_t *actions, int in_fd, int out_fd)
{
	int rc;

	if (in_fd >= 0) {
		rc = posix_spawn_file_actions_adddup2(actions, in_fd, STDIN_FILENO);
	} else {
		rc = posix_spawn_file_actions_addopen(actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
	}

	if (rc != 0) {
		return rc;
	}

	if (out_fd >= 0) {
		rc = posix_spawn_file_actions_adddup2(actions, out_fd, STDOUT_FILENO);
	} else {
		rc = posix_spawn_file_actions_addopen(actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
	}

	if (rc != 0) {
		return rc;
	}

	rc = posix_spawn_file_actions_addopen(actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

	return rc;
}

/* Unblock all signals in the child and reset the ones the daemon handles */
static int setup_attr(posix_spawnattr_t *attr)
{
	sigset_t mask;
	sigset_t defaults;
	int rc;

	sigemptyset(&mask);
	sigemptyset(&defaults);
	sigaddset(&defaults, SIGPIPE);
	sigaddset(&defaults, SIGCHLD);
	sigaddset(&defaults, SIGHUP);
	sigaddset(&defaults, SIGINT);
	sigaddset(&defaults, SIGQUIT);
	sigaddset(&defaults, SIGTERM);

	rc = posix_spawnattr_setsigmask(attr, &mask);

	if (rc != 0) {
		return rc;
	}

	rc = posix_spawnattr_setsigdefault(attr, &defaults);

	if (rc != 0) {
		return rc;
	}

	rc = posix_spawnattr_setflags(attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);

	return rc;
}

static pid_t start_child(char *const argv[], char *const envp[], int in_fd, int out_fd)
{
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	pid_t pid = -1;
	int rc;

	rc = posix_spawn_file_actions_init(&actions);

	if (rc != 0) {
		return -1;
	}

	rc = posix_spawnattr_init(&attr);

	if (rc != 0) {
		posix_spawn_file_actions_destroy(&actions);
		return -1;
	}

	rc = setup_actions(&actions, in_fd, out_fd);

	if (rc == 0) {
		rc = setup_attr(&attr);
	}

	if (rc == 0) {
		rc = posix_spawnp(&pid, argv[0], &actions, &attr, argv, envp);
	}

	posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&actions);

	if (rc != 0) {
		return -1;
	}

	return pid;
}

/* Write the next part of the input. Returns 1 while there is more to write, 0 when done. */
static int write_input(int fd, const char *input, size_t input_len, size_t *written)
{
	ssize_t n;

	if (*written >= input_len) {
		return 0;
	}

	/* A socket, not a pipe, so MSG_NOSIGNAL stops a SIGPIPE if the program exits early */
	n = send(fd, input + *written, input_len - *written, MSG_NOSIGNAL | MSG_DONTWAIT);

	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			return 1;
		}

		return 0;
	}

	*written += (size_t)n;

	if (*written >= input_len) {
		return 0;
	}

	return 1;
}

/* Read the next part of the output. Returns 1 while the pipe is open, 0 at end of file. */
static int read_output(int fd, char *out, size_t out_size, size_t *stored)
{
	char discard[512];
	ssize_t n;

	if (*stored + 1 < out_size) {
		n = read(fd, out + *stored, out_size - 1 - *stored);
	} else {
		/* out is full: keep reading so the program is not blocked */
		n = read(fd, discard, sizeof(discard));
	}

	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN) {
			return 1;
		}

		return 0;
	}

	if (n == 0) {
		return 0;
	}

	if (*stored + 1 < out_size) {
		*stored += (size_t)n;
		out[*stored] = '\0';
	}

	return 1;
}

/* Feed stdin and collect stdout until both are finished.
 * Returns 0, or 1 if the deadline passed first.
 */
static int run_pipes(int *in_fd, const char *input, int *out_fd, char *out, size_t out_size, size_t *stored, long long deadline)
{
	struct pollfd fds[2];
	size_t input_len = 0;
	size_t written = 0;
	int nfds;
	int more;
	int rc;
	int i;

	if (input != NULL) {
		input_len = strlen(input);
	}

	while (*in_fd >= 0 || *out_fd >= 0) {
		nfds = 0;

		if (*in_fd >= 0) {
			fds[nfds].fd = *in_fd;
			fds[nfds].events = POLLOUT;
			fds[nfds].revents = 0;
			nfds++;
		}

		if (*out_fd >= 0) {
			fds[nfds].fd = *out_fd;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}

		if (deadline != 0 && time_left(deadline) == 0) {
			return 1;
		}

		rc = poll(fds, nfds, time_left(deadline));

		if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}

			return 0;
		}

		for (i = 0; i < nfds; i++) {
			if (fds[i].revents == 0) {
				continue;
			}

			if (fds[i].fd == *in_fd) {
				more = 0;

				if (fds[i].revents & POLLOUT) {
					more = write_input(*in_fd, input, input_len, &written);
				}

				if (more == 0) {
					/* Closing our end gives the program end of file */
					close_fd(in_fd);
				}
			} else if (fds[i].fd == *out_fd) {
				more = read_output(*out_fd, out, out_size, stored);

				if (more == 0) {
					close_fd(out_fd);
				}
			}
		}
	}

	return 0;
}

static int spawn_exec(char *const argv[], char *const envp[], const char *input, char *out, size_t out_size, size_t *out_len, int timeout_ms)
{
	int in_fds[2] = {-1, -1};
	int out_fds[2] = {-1, -1};
	long long deadline = 0;
	size_t stored = 0;
	int timed_out = 0;
	int status = 0;
	int rc;
	pid_t pid;

	if (out_len != NULL) {
		*out_len = 0;
	}

	if (out != NULL && out_size > 0) {
		out[0] = '\0';
	}

	if (out != NULL && out_size == 0) {
		out = NULL;
	}

	if (argv == NULL || argv[0] == NULL) {
		return SPAWN_ERR_START;
	}

	if (timeout_ms > 0) {
		deadline = now_ms() + timeout_ms;
	}

	if (input != NULL) {
		if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, in_fds) != 0) {
			return SPAWN_ERR_IO;
		}

		/* Only we write and only the child reads */
		shutdown(in_fds[0], SHUT_WR);
		shutdown(in_fds[1], SHUT_RD);
	}

	if (out != NULL) {
		if (pipe2(out_fds, O_CLOEXEC) != 0) {
			close_fd(&in_fds[0]);
			close_fd(&in_fds[1]);
			return SPAWN_ERR_IO;
		}
	}

	if (envp == NULL) {
		envp = environ;
	}

	pid = start_child(argv, envp, in_fds[0], out_fds[1]);

	/* The child has its own copies of these now */
	close_fd(&in_fds[0]);
	close_fd(&out_fds[1]);

	if (pid < 0) {
		close_fd(&in_fds[1]);
		close_fd(&out_fds[0]);
		return SPAWN_ERR_START;
	}

	timed_out = run_pipes(&in_fds[1], input, &out_fds[0], out, out_size, &stored, deadline);

	if (timed_out == 1) {
		kill(pid, SIGKILL);
	}

	close_fd(&in_fds[1]);
	close_fd(&out_fds[0]);

	rc = wait_child(pid, deadline, &status);

	if (out_len != NULL) {
		*out_len = stored;
	}

	if (rc < 0) {
		return SPAWN_ERR_IO;
	}

	if (rc == 1 || timed_out == 1) {
		return SPAWN_ERR_TIMEOUT;
	}

	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}

	return SPAWN_ERR_SIGNAL;
}

int spawn_run(char *const argv[], int timeout_ms)
{
	return spawn_exec(argv, NULL, NULL, NULL, 0, NULL, timeout_ms);
}

int spawn_capture(char *const argv[], char *out, size_t out_size, size_t *out_len, int timeout_ms)
{
	return spawn_exec(argv, NULL, NULL, out, out_size, out_len, timeout_ms);
}

int spawn_pipe(char *const argv[], const char *input, char *out, size_t out_size, size_t *out_len, int timeout_ms)
{
	if (input == NULL) {
		input = "";
	}

	return spawn_exec(argv, NULL, input, out, out_size, out_len, timeout_ms);
}

int spawn_capture_env(char *const argv[], char *const envp[], char *out, size_t out_size, size_t *out_len, int timeout_ms)
{
	return spawn_exec(argv, envp, NULL, out, out_size, out_len, timeout_ms);
}

const char *spawn_strerror(int rc)
{
	if (rc >= 0) {
		return "exited";
	}

	if (rc == SPAWN_ERR_START) {
		return "could not be started";
	}

	if (rc == SPAWN_ERR_TIMEOUT) {
		return "timed out and was killed";
	}

	if (rc == SPAWN_ERR_SIGNAL) {
		return "was ended by a signal";
	}

	return "pipe or wait error";
}
