/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_mailnet.c
    @brief Loopback tests for src/lib/mailnet.c with SMTP and IMAP: real TLS through libustream-ssl,
    against a small test server (OpenSSL) in a child process, with certificates made at run time
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Needs the OpenWrt SDK (tests/run-sdk-tests.sh): libuclient, libubox, libustream-ssl and OpenSSL.
*/

#define _GNU_SOURCE

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "lib/imap.h"
#include "lib/mailio.h"
#include "lib/mailnet.h"
#include "lib/smtp.h"
#include "test_common.h"

#define SERVER_SMTP 1
#define SERVER_IMAP 2

struct cert {
	EVP_PKEY *key;
	X509 *x509;
};

static struct cert ca;
static struct cert server;
static struct cert other_ca;
static struct cert other_server;
static char dir[64];

/* ---- certificates ---- */

static void add_ext(X509 *cert, X509 *issuer, int nid, const char *value)
{
	X509V3_CTX ctx;
	X509_EXTENSION *ext;

	X509V3_set_ctx_nodb(&ctx);
	X509V3_set_ctx(&ctx, issuer, cert, NULL, NULL, 0);
	ext = X509V3_EXT_conf_nid(NULL, &ctx, nid, value);

	if (ext == NULL) {
		fprintf(stderr, "extension %d failed\n", nid);
		exit(2);
	}

	X509_add_ext(cert, ext, -1);
	X509_EXTENSION_free(ext);
}

/* A certificate for cn, signed by issuer (or by itself if issuer is NULL) */
static void make_cert(struct cert *out, const char *cn, const struct cert *issuer, int is_ca, long serial)
{
	X509_NAME *name;

	out->key = EVP_EC_gen("P-256");
	out->x509 = X509_new();

	if (out->key == NULL || out->x509 == NULL) {
		fprintf(stderr, "cannot make a key\n");
		exit(2);
	}

	X509_set_version(out->x509, 2);
	ASN1_INTEGER_set(X509_get_serialNumber(out->x509), serial);
	X509_gmtime_adj(X509_getm_notBefore(out->x509), -3600);
	X509_gmtime_adj(X509_getm_notAfter(out->x509), 3600L * 24 * 30);
	X509_set_pubkey(out->x509, out->key);
	name = X509_get_subject_name(out->x509);
	X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1, 0);

	if (issuer == NULL) {
		X509_set_issuer_name(out->x509, name);
	} else {
		X509_set_issuer_name(out->x509, X509_get_subject_name(issuer->x509));
	}

	if (is_ca) {
		add_ext(out->x509, issuer != NULL ? issuer->x509 : out->x509, NID_basic_constraints, "critical,CA:TRUE");
		add_ext(out->x509, issuer != NULL ? issuer->x509 : out->x509, NID_key_usage, "critical,keyCertSign,cRLSign");
	} else {
		char san[128];

		snprintf(san, sizeof(san), "DNS:%s", cn);
		add_ext(out->x509, issuer->x509, NID_basic_constraints, "CA:FALSE");
		add_ext(out->x509, issuer->x509, NID_subject_alt_name, san);
		add_ext(out->x509, issuer->x509, NID_ext_key_usage, "serverAuth");
	}

	if (X509_sign(out->x509, issuer != NULL ? issuer->key : out->key, EVP_sha256()) == 0) {
		fprintf(stderr, "cannot sign\n");
		exit(2);
	}
}

static void write_ca(const char *path, X509 *x509)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	PEM_write_X509(fp, x509);
	fclose(fp);
}

/* ---- the test server, in a child process ---- */

struct conn {
	int fd;
	SSL *ssl;
};

static int conn_read_line(struct conn *c, char *buf, size_t size)
{
	size_t n = 0;
	char ch;
	int rc;

	for (;;) {
		if (c->ssl != NULL) {
			rc = SSL_read(c->ssl, &ch, 1);
		} else {
			rc = (int)recv(c->fd, &ch, 1, 0);
		}

		if (rc <= 0) {
			return -1;
		}

		if (ch == '\n') {
			break;
		}

		if (ch != '\r' && n + 1 < size) {
			buf[n] = ch;
			n++;
		}
	}

	buf[n] = '\0';
	return 0;
}

static void conn_send(struct conn *c, const char *text)
{
	size_t len = strlen(text);

	if (c->ssl != NULL) {
		SSL_write(c->ssl, text, (int)len);
	} else {
		if (send(c->fd, text, len, MSG_NOSIGNAL) < 0) {
			return;
		}
	}
}

static int conn_tls(struct conn *c, SSL_CTX *ctx)
{
	c->ssl = SSL_new(ctx);
	SSL_set_fd(c->ssl, c->fd);

	if (SSL_accept(c->ssl) != 1) {
		return -1;
	}

	return 0;
}

/* Exit status: 0 if the client did what was expected */
static int serve_smtp(struct conn *c, SSL_CTX *ctx, int offer_starttls)
{
	char line[1100];
	int auth_seen = 0;
	int auth_in_clear = 0;
	int message_ok = 0;
	int in_data = 0;
	int header_seen = 0;

	conn_send(c, "220 localhost ESMTP test\r\n");

	while (conn_read_line(c, line, sizeof(line)) == 0) {
		if (in_data) {
			if (strcmp(line, ".") == 0) {
				in_data = 0;
				message_ok = header_seen;
				conn_send(c, "250 2.0.0 queued\r\n");
			} else if (strcmp(line, "Subject: loopback test") == 0) {
				header_seen = 1;
			}

			continue;
		}

		if (strncmp(line, "EHLO ", 5) == 0) {
			if (c->ssl == NULL && offer_starttls) {
				conn_send(c, "250-localhost\r\n250-STARTTLS\r\n250 AUTH PLAIN LOGIN\r\n");
			} else if (c->ssl == NULL) {
				conn_send(c, "250-localhost\r\n250 AUTH PLAIN LOGIN\r\n");
			} else {
				conn_send(c, "250-localhost\r\n250-8BITMIME\r\n250 AUTH PLAIN LOGIN\r\n");
			}
		} else if (strcmp(line, "STARTTLS") == 0) {
			conn_send(c, "220 2.0.0 go ahead\r\n");

			if (conn_tls(c, ctx) != 0) {
				return 3;
			}
		} else if (strncmp(line, "AUTH ", 5) == 0) {
			auth_seen = 1;

			if (c->ssl == NULL) {
				auth_in_clear = 1;
			}

			conn_send(c, "235 2.7.0 accepted\r\n");
		} else if (strncmp(line, "MAIL FROM:", 10) == 0 || strncmp(line, "RCPT TO:", 8) == 0) {
			conn_send(c, "250 2.1.0 ok\r\n");
		} else if (strcmp(line, "DATA") == 0) {
			in_data = 1;
			conn_send(c, "354 go ahead\r\n");
		} else if (strcmp(line, "QUIT") == 0) {
			conn_send(c, "221 bye\r\n");
			break;
		} else {
			conn_send(c, "500 5.5.1 what\r\n");
		}
	}

	if (auth_in_clear) {
		return 4;
	}

	if (offer_starttls == 0 && c->ssl == NULL) {
		// The client must have stopped without a password
		return auth_seen ? 5 : 0;
	}

	if (!auth_seen || !message_ok) {
		return 6;
	}

	return 0;
}

static int serve_imap(struct conn *c)
{
	char line[1100];
	char tag[32];
	char out[512];
	int logged_in = 0;
	int searched = 0;

	conn_send(c, "* OK [CAPABILITY IMAP4rev1 AUTH=PLAIN] test ready\r\n");

	while (conn_read_line(c, line, sizeof(line)) == 0) {
		char *cmd = strchr(line, ' ');

		if (cmd == NULL) {
			continue;
		}

		*cmd = '\0';
		cmd++;
		snprintf(tag, sizeof(tag), "%.31s", line);

		if (strcmp(cmd, "CAPABILITY") == 0) {
			snprintf(out, sizeof(out), "* CAPABILITY IMAP4rev1 AUTH=PLAIN UIDPLUS\r\n%s OK done\r\n", tag);
		} else if (strncmp(cmd, "LOGIN ", 6) == 0) {
			logged_in = strcmp(cmd, "LOGIN \"user@example.com\" \"pa\\\"ss\"") == 0;
			snprintf(out, sizeof(out), "%s %s\r\n", tag, logged_in ? "OK logged in" : "NO bad login");
		} else if (strncmp(cmd, "SELECT ", 7) == 0) {
			snprintf(out, sizeof(out), "* 3 EXISTS\r\n%s OK [READ-WRITE] selected\r\n", tag);
		} else if (strncmp(cmd, "UID SEARCH ", 11) == 0) {
			searched = 1;
			snprintf(out, sizeof(out), "* SEARCH 4 7\r\n%s OK done\r\n", tag);
		} else if (strcmp(cmd, "LOGOUT") == 0) {
			snprintf(out, sizeof(out), "* BYE\r\n%s OK bye\r\n", tag);
			conn_send(c, out);
			break;
		} else {
			snprintf(out, sizeof(out), "%s BAD what\r\n", tag);
		}

		conn_send(c, out);
	}

	if (logged_in && searched) {
		return 0;
	}

	return 7;
}

/* Start a server for one connection. Returns its pid; port gets the port. */
static pid_t server_start(int kind, int implicit_tls, int offer_starttls, const struct cert *cert, int *port)
{
	struct sockaddr_in sa;
	socklen_t len = sizeof(sa);
	int lfd;
	int one = 1;
	pid_t pid;

	lfd = socket(AF_INET, SOCK_STREAM, 0);
	setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 1) != 0) {
		perror("bind");
		exit(2);
	}

	getsockname(lfd, (struct sockaddr *)&sa, &len);
	*port = ntohs(sa.sin_port);
	fflush(stdout);
	pid = fork();

	if (pid == 0) {
		SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
		struct conn c;
		int rc;

		alarm(20);
		SSL_CTX_use_certificate(ctx, cert->x509);
		SSL_CTX_use_PrivateKey(ctx, cert->key);
		memset(&c, 0, sizeof(c));
		c.fd = accept(lfd, NULL, NULL);

		if (c.fd < 0) {
			_exit(2);
		}

		if (implicit_tls && conn_tls(&c, ctx) != 0) {
			// The client refused the certificate
			_exit(8);
		}

		if (kind == SERVER_SMTP) {
			rc = serve_smtp(&c, ctx, offer_starttls);
		} else {
			rc = serve_imap(&c);
		}

		if (c.ssl != NULL) {
			SSL_shutdown(c.ssl);
		}

		close(c.fd);
		_exit(rc);
	}

	close(lfd);
	return pid;
}

static int server_end(pid_t pid)
{
	int status = 0;

	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
		return -1;
	}

	return WEXITSTATUS(status);
}

/* ---- the client side ---- */

static int send_test_message(const char *host, int port, int implicit_tls, char *err, size_t err_size)
{
	struct smtp_message msg;
	struct smtp_params params;
	struct mailnet *net;
	struct mailio io;
	char message[4096];
	int rc;

	memset(&msg, 0, sizeof(msg));
	memset(&params, 0, sizeof(params));
	msg.from = "portal@example.com";
	msg.to[0] = "visitor@example.org";
	msg.to_count = 1;
	msg.subject = "loopback test";
	msg.body = "Hello.\n.A line with a dot\n";
	msg.message_id = "<1.2@localhost>";
	msg.date = time(NULL);

	if (smtp_build_message(&msg, message, sizeof(message)) < 0) {
		snprintf(err, err_size, "build");
		return -1;
	}

	params.starttls = !implicit_tls;
	params.user = "portal@example.com";
	params.password = "secret";
	params.from = msg.from;
	params.to[0] = msg.to[0];
	params.to_count = 1;
	net = mailnet_connect(host, port, implicit_tls, err, err_size);

	if (net == NULL) {
		return -1;
	}

	mailnet_io(net, &io);
	rc = smtp_send(&io, &params, message, err, err_size);
	mailnet_close(net);
	return rc;
}

static void trace_print(const char *direction, const char *line)
{
	printf("     %s %s\n", direction, line);
}

int main(void)
{
	char pattern[128];
	char path[128];
	char err[512];
	pid_t pid;
	int port;
	int rc;

	signal(SIGPIPE, SIG_IGN);
	snprintf(dir, sizeof(dir), "/tmp/test_mailnet_XXXXXX");

	if (mkdtemp(dir) == NULL) {
		perror("mkdtemp");
		return 2;
	}

	make_cert(&ca, "openNDS test CA", NULL, 1, 1);
	make_cert(&server, "localhost", &ca, 0, 2);
	make_cert(&other_ca, "Some other CA", NULL, 1, 3);
	make_cert(&other_server, "localhost", &other_ca, 0, 4);
	snprintf(path, sizeof(path), "%s/test-ca.crt", dir);
	write_ca(path, ca.x509);
	snprintf(pattern, sizeof(pattern), "%s/*.crt", dir);
	mailnet_set_ca_glob(pattern);
	mailnet_set_trace(trace_print);

	if (!mailnet_tls_available()) {
		printf("FAIL libustream-ssl is not available (needs the SDK staging libraries)\n");
		return 1;
	}

	// 1. SMTP, TLS at once
	pid = server_start(SERVER_SMTP, 1, 0, &server, &port);
	rc = send_test_message("localhost", port, 1, err, sizeof(err));
	check(rc == 0, "smtp implicit TLS: message sent");

	if (rc != 0) {
		printf("     error: %s\n", err);
	}

	check(server_end(pid) == 0, "smtp implicit TLS: the server saw AUTH and the message over TLS");

	// 2. SMTP with STARTTLS
	pid = server_start(SERVER_SMTP, 0, 1, &server, &port);
	rc = send_test_message("localhost", port, 0, err, sizeof(err));
	check(rc == 0, "smtp STARTTLS: message sent");

	if (rc != 0) {
		printf("     error: %s\n", err);
	}

	check(server_end(pid) == 0, "smtp STARTTLS: AUTH only after TLS");

	// 3. A server that does not offer STARTTLS: stop, no password in clear
	pid = server_start(SERVER_SMTP, 0, 0, &server, &port);
	rc = send_test_message("localhost", port, 0, err, sizeof(err));
	check(rc != 0, "no STARTTLS offered: refused");
	printf("     error: %s\n", err);
	check(server_end(pid) == 0, "no STARTTLS offered: no AUTH was sent");

	// 4. The certificate is for localhost, not 127.0.0.1
	pid = server_start(SERVER_SMTP, 1, 0, &server, &port);
	rc = send_test_message("127.0.0.1", port, 1, err, sizeof(err));
	check(rc != 0, "wrong host name: refused");
	printf("     error: %s\n", err);
	check(server_end(pid) != 0, "wrong host name: no conversation");

	// 5. A certificate from a CA that is not installed
	pid = server_start(SERVER_SMTP, 1, 0, &other_server, &port);
	rc = send_test_message("localhost", port, 1, err, sizeof(err));
	check(rc != 0, "untrusted CA: refused");
	printf("     error: %s\n", err);
	check(server_end(pid) != 0, "untrusted CA: no conversation");

	// 6. STARTTLS with a certificate from a CA that is not installed
	pid = server_start(SERVER_SMTP, 0, 1, &other_server, &port);
	rc = send_test_message("localhost", port, 0, err, sizeof(err));
	check(rc != 0, "STARTTLS, untrusted CA: refused");
	printf("     error: %s\n", err);
	rc = server_end(pid);
	check(rc != 0 && rc != 4, "STARTTLS, untrusted CA: no password sent");

	// 7. IMAP, TLS at once: log in, select, search
	{
		struct imap_session session;
		struct mailnet *net;
		struct mailio io;
		unsigned long uids[8];
		int count = 0;

		pid = server_start(SERVER_IMAP, 1, 0, &server, &port);
		net = mailnet_connect("localhost", port, 1, err, sizeof(err));
		check(net != NULL, "imap implicit TLS: connected");

		if (net != NULL) {
			mailnet_io(net, &io);
			rc = imap_open(&session, &io, 0, "user@example.com", "pa\"ss", "INBOX", err, sizeof(err));
			check(rc == 0, "imap: logged in with a quoted password");

			if (rc == 0) {
				rc = imap_search(&session, "SUBJECT \"New Blocked Login\"", uids, 8, &count, err, sizeof(err));
				check(rc == 0 && count == 2 && uids[0] == 4 && uids[1] == 7, "imap: search found 4 and 7");
				imap_logout(&session);
			} else {
				printf("     error: %s\n", err);
			}

			mailnet_close(net);
		}

		check(server_end(pid) == 0, "imap: the server saw the login and the search");
	}

	// 8. Nobody listening
	{
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		struct sockaddr_in sa;
		socklen_t len = sizeof(sa);

		memset(&sa, 0, sizeof(sa));
		sa.sin_family = AF_INET;
		sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		bind(fd, (struct sockaddr *)&sa, sizeof(sa));
		getsockname(fd, (struct sockaddr *)&sa, &len);
		port = ntohs(sa.sin_port);
		close(fd);
		rc = send_test_message("localhost", port, 1, err, sizeof(err));
		check(rc != 0, "nobody listening: refused at once");
		printf("     error: %s\n", err);
	}

	// 9. The unspecified address is never used
	rc = send_test_message("0.0.0.0", 465, 1, err, sizeof(err));
	check(rc != 0, "0.0.0.0: refused");

	unlink(path);
	rmdir(dir);
	return finish("mailnet");
}
