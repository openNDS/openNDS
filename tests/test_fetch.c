/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_fetch.c
    @brief Host test for src/lib/fetch.c against a small HTTP server on 127.0.0.1
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    A child process answers ten connections in turn: a normal reply that
    echoes the POST body, a 404, a reply larger than the buffer, a reply
    with no length that ends when the server closes (as php -S does), a
    reply cut short, a GET, two downloads to a file (one over the limit),
    a 404 download, and one that never answers (for the timeout). HTTPS is tested by the daemon run
    in the test network (see notes/v12-libopennds-port-plan.md, phase 8).
*/

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lib/fetch.h"
#include "test_common.h"

/* Read the request: headers, then a chunked body. Returns the body length. */
static int read_request(int fd, char *headers, size_t headers_size, char *body, size_t body_size)
{
	size_t used = 0;
	size_t body_used = 0;
	char line[64];
	size_t line_used;
	long chunk;
	char c;

	headers[0] = '\0';

	while (used + 1 < headers_size) {
		if (read(fd, &c, 1) != 1) {
			return -1;
		}

		headers[used] = c;
		used++;
		headers[used] = '\0';

		if (used >= 4 && strcmp(headers + used - 4, "\r\n\r\n") == 0) {
			break;
		}
	}

	if (strstr(headers, "Transfer-Encoding: chunked") == NULL) {
		body[0] = '\0';
		return 0;
	}

	while (1) {
		line_used = 0;

		while (line_used + 1 < sizeof(line)) {
			if (read(fd, &c, 1) != 1) {
				return -1;
			}

			if (c == '\n') {
				break;
			}

			if (c != '\r') {
				line[line_used] = c;
				line_used++;
			}
		}

		line[line_used] = '\0';
		chunk = strtol(line, NULL, 16);

		if (chunk == 0) {
			/* The empty line that ends the body: read it, or close() would reset the connection */
			if (read(fd, line, 2) != 2) {
				return -1;
			}

			break;
		}

		while (chunk > 0) {
			if (read(fd, &c, 1) != 1) {
				return -1;
			}

			if (body_used + 1 < body_size) {
				body[body_used] = c;
				body_used++;
			}

			chunk--;
		}

		/* The CRLF after the chunk */
		if (read(fd, line, 2) != 2) {
			return -1;
		}
	}

	body[body_used] = '\0';

	return (int)body_used;
}

static void reply(int fd, const char *status, const char *text)
{
	char head[256];
	int len;

	len = snprintf(head, sizeof(head), "HTTP/1.1 %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", status, strlen(text));

	if (write(fd, head, (size_t)len) < 0 || write(fd, text, strlen(text)) < 0) {
		return;
	}
}

/* No Content-Length: the reply ends when the connection closes */
static void reply_until_close(int fd, const char *text)
{
	const char *head = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n";

	if (write(fd, head, strlen(head)) < 0 || write(fd, text, strlen(text)) < 0) {
		return;
	}
}

static void serve(int listener)
{
	char headers[2048];
	char body[2048];
	char text[4096];
	int fd;
	int i;

	for (i = 0; i < 10; i++) {
		fd = accept(listener, NULL, NULL);

		if (fd < 0) {
			_exit(1);
		}

		read_request(fd, headers, sizeof(headers), body, sizeof(body));

		if (i == 0) {
			snprintf(text, sizeof(text), "%s|%s|%s",
				strstr(headers, "POST /fas/fas.php HTTP/1.1") ? "post" : "no-post",
				strstr(headers, "User-Agent: test-agent") ? "agent" : "no-agent",
				body);
			reply(fd, "200 OK", text);
		} else if (i == 1) {
			reply(fd, "404 Not Found", "nope");
		} else if (i == 2) {
			memset(text, 'x', 3000);
			text[3000] = '\0';
			reply(fd, "200 OK", text);
		} else if (i == 3) {
			reply_until_close(fd, "no length");
		} else if (i == 4) {
			snprintf(text, sizeof(text), "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort");

			if (write(fd, text, strlen(text)) < 0) {
				_exit(1);
			}
		} else if (i == 5) {
			snprintf(text, sizeof(text), "%s|%s",
				strstr(headers, "GET /fas/fas.php?auth_get=view&payload=bm9uZQ%3D%3D HTTP/1.1") ? "get" : "no-get",
				strstr(headers, "Content-Type") ? "content-type" : "no-content-type");
			reply(fd, "200 OK", text);
		} else if (i == 6 || i == 7) {
			/* A file to download, and the same one for a download with a smaller limit */
			memset(text, 'y', 3000);
			text[3000] = '\0';
			reply(fd, "200 OK", text);
		} else if (i == 8) {
			reply(fd, "404 Not Found", "gone");
		} else {
			/* Never answer, so the client times out */
			sleep(5);
		}

		close(fd);
	}

	_exit(0);
}

static long file_size(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0) {
		return -1;
	}

	return (long)st.st_size;
}

int main(void)
{
	struct sockaddr_in addr;
	struct addrinfo hints;
	struct addrinfo *found = NULL;
	socklen_t addr_len = sizeof(addr);
	char url[128];
	char get_url[256];
	char out[256];
	char small[16];
	char err[128];
	char path[128];
	char part[160];
	int listener;
	pid_t child;
	int rc;

	listener = socket(AF_INET, SOCK_STREAM, 0);
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	check(bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0, "the test server binds");
	check(listen(listener, 10) == 0, "the test server listens");
	getsockname(listener, (struct sockaddr *)&addr, &addr_len);
	snprintf(url, sizeof(url), "http://127.0.0.1:%d/fas/fas.php", ntohs(addr.sin_port));

	child = fork();

	if (child == 0) {
		serve(listener);
	}

	close(listener);
	check(fetch_init() == 0, "uloop is set up");

	rc = fetch_post(url, "test-agent", "application/x-www-form-urlencoded", "auth_get=view&payload=bm9uZQ%3D%3D",
		out, sizeof(out), 5000, err, sizeof(err));
	check(rc == 0, "a POST gets a reply");

	if (rc != 0) {
		printf("     reason: %s\n", err);
	}
	check(strcmp(out, "post|agent|auth_get=view&payload=bm9uZQ%3D%3D") == 0, "the server got the POST, the user agent and the body");

	rc = fetch_post(url, "test-agent", "text/plain", "x", out, sizeof(out), 5000, err, sizeof(err));
	check(rc != 0, "a 404 is a failure");
	check(strcmp(err, "HTTP 404") == 0, "the reason says HTTP 404");

	rc = fetch_post(url, "test-agent", "text/plain", "x", small, sizeof(small), 5000, err, sizeof(err));
	check(rc == 0, "a long reply still works");
	check(strlen(small) == sizeof(small) - 1, "a long reply is cut to the buffer");

	rc = fetch_post(url, "test-agent", "text/plain", "x", out, sizeof(out), 5000, err, sizeof(err));
	check(rc == 0, "a reply with no length ends when the server closes");
	check(strcmp(out, "no length") == 0, "the reply with no length is read in full");

	rc = fetch_post(url, "test-agent", "text/plain", "x", out, sizeof(out), 5000, err, sizeof(err));
	check(rc != 0, "a reply shorter than its Content-Length is a failure");
	check(strcmp(err, "the connection closed early") == 0, "the reason says the connection closed early");

	snprintf(get_url, sizeof(get_url), "%s?auth_get=view&payload=bm9uZQ%%3D%%3D", url);
	rc = fetch_get(get_url, "test-agent", out, sizeof(out), 5000, err, sizeof(err));
	check(rc == 0, "a GET gets a reply");
	check(strcmp(out, "get|no-content-type") == 0, "the server got a GET with the query and no body");

	snprintf(path, sizeof(path), "/tmp/test_fetch_%d.bin", (int)getpid());
	rc = fetch_to_file(url, "test-agent", path, 4096, 5000, err, sizeof(err));
	check(rc == 0 && file_size(path) == 3000, "a download is written to the file");
	rc = fetch_to_file(url, "test-agent", path, 1000, 5000, err, sizeof(err));
	check(rc != 0 && strcmp(err, "the file is too big") == 0, "a download over the limit fails");
	check(file_size(path) == 3000, "a failed download keeps the old file");
	rc = fetch_to_file(url, "test-agent", path, 4096, 5000, err, sizeof(err));
	check(rc != 0 && strcmp(err, "HTTP 404") == 0 && file_size(path) == 3000, "a 404 download keeps the old file");
	snprintf(part, sizeof(part), "%s.part", path);
	check(access(part, F_OK) != 0, "no part file is left");
	unlink(path);

	rc = fetch_post(url, "test-agent", "text/plain", "x", out, sizeof(out), 1000, err, sizeof(err));
	check(rc != 0, "a server that does not answer times out");

	kill(child, SIGKILL);
	waitpid(child, NULL, 0);

	rc = fetch_post(url, "test-agent", "text/plain", "x", out, sizeof(out), 2000, err, sizeof(err));
	check(rc != 0, "a closed port fails");

	// Some build hosts answer every name, so this is checked only where a name really fails to resolve
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;

	if (getaddrinfo("nonexistent-name.invalid", NULL, &hints, &found) != 0) {
		rc = fetch_get("http://nonexistent-name.invalid/x.png", "test-agent", out, sizeof(out), 3000, err, sizeof(err));
		check(rc != 0 && strncmp(err, "name lookup failed for nonexistent-name.invalid", 47) == 0, "a name that does not resolve is reported as a failed name lookup");
	} else {
		freeaddrinfo(found);
		printf("skip a name that does not resolve (this host resolves every name)\n");
	}

	rc = fetch_get("http://0.0.0.0:9/x.png", "test-agent", out, sizeof(out), 3000, err, sizeof(err));
	check(rc != 0 && strncmp(err, "name lookup for 0.0.0.0 gave only 0.0.0.0 or ::", 47) == 0, "an address that is only 0.0.0.0 is reported, not a certificate or connection failure");

	rc = fetch_get("https://[::]:9/x.png", "test-agent", out, sizeof(out), 3000, err, sizeof(err));
	check(rc != 0 && strncmp(err, "name lookup for :: gave only 0.0.0.0 or ::", 42) == 0, "an address that is only :: is reported the same way");

	rc = fetch_post("not a url", "test-agent", "text/plain", "x", out, sizeof(out), 2000, err, sizeof(err));
	check(rc != 0, "a bad url fails");

	return finish("fetch");
}
