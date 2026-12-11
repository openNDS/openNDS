
CC?=gcc
CFLAGS?=-O2 -g -Wall
# Only -Isrc: library headers are included as "lib/name.h", so src/lib/spawn.h
# never hides the system <spawn.h>
CFLAGS+=-Isrc
#CFLAGS+=-Wall -Wwrite-strings -pedantic -std=gnu99
LDFLAGS+=-pthread

# Crypto backend, chosen at build time: mbedtls (default) or openssl.
# The OpenWrt package builds one variant of each: opennds and opennds-openssl.
CRYPTO_BACKEND?=mbedtls

ifeq ($(CRYPTO_BACKEND),mbedtls)
CRYPTO_OBJ=src/lib/crypto_mbedtls.o
CRYPTO_LIBS=-lmbedcrypto
else ifeq ($(CRYPTO_BACKEND),openssl)
CRYPTO_OBJ=src/lib/crypto_openssl.o
CRYPTO_LIBS=-lcrypto
else
$(error CRYPTO_BACKEND must be mbedtls or openssl, not $(CRYPTO_BACKEND))
endif

# OpenWrt libraries used directly by the C library (generic Linux is dropped in v12)
OPENWRT_LIBS=-luci -lubox -lubus -lblobmsg_json -luclient

LDLIBS=-lmicrohttpd $(OPENWRT_LIBS) $(CRYPTO_LIBS) -lm

STRIP=yes

# The package version (for example 12.0.0~7283-r1) and the short git commit shown by "opennds status".
# Both are optional and a build never fails for want of them: without them the status shows the
# version for the package version, and nothing for the commit. The OpenWrt package sets the package version.
# The commit is, in this order: OPENNDS_BUILD_COMMIT if set, the first 7 characters of the file
# .build_commit (put there when a source archive is made, as git is not needed), the short commit of a
# git checkout in this directory.
OPENNDS_PACKAGE_VERSION?=
ifeq ($(origin OPENNDS_BUILD_COMMIT),undefined)
OPENNDS_BUILD_COMMIT:=$(shell head -n 1 .build_commit 2>/dev/null | tr -cd '0-9A-Za-z' | cut -c1-7)
endif
ifeq ($(OPENNDS_BUILD_COMMIT),)
OPENNDS_BUILD_COMMIT:=$(shell test -e .git && git rev-parse --short=7 HEAD 2>/dev/null)
endif

NDS_DEFS=
ifneq ($(OPENNDS_PACKAGE_VERSION),)
NDS_DEFS+=-DOPENNDS_PACKAGE_VERSION=\"$(OPENNDS_PACKAGE_VERSION)\"
endif
ifneq ($(OPENNDS_BUILD_COMMIT),)
NDS_DEFS+=-DOPENNDS_BUILD_COMMIT=\"$(OPENNDS_BUILD_COMMIT)\"
endif

NDS_OBJS=src/auth.o src/cli.o src/client_list.o src/commandline.o src/conf.o \
	src/debug.o src/firewall.o src/main.o src/http_microhttpd.o src/http_microhttpd_utils.o \
	src/ndsctl_thread.o src/gateway.o src/portal.o src/fas.o src/enrol.o src/safe.o src/util.o \
	src/email.o src/emailjob.o

# The openNDS C library (src/lib), linked into opennds and ndsctl
NDS_LIB_OBJS=src/lib/spawn.o src/lib/codec.o src/lib/log.o src/lib/cfg.o src/lib/faskey.o src/lib/autorun.o \
	src/lib/net.o src/lib/clientif.o src/lib/session.o src/lib/binauth.o src/lib/dns.o src/lib/pages.o src/lib/fasapi.o src/lib/enrol.o src/lib/fetch.o src/lib/remotes.o src/lib/fw.o src/lib/ct.o src/lib/ctacct.o src/lib/ratelimit.o src/lib/labelmac.o src/lib/ident.o src/lib/imgcheck.o src/lib/brand.o src/lib/loginfields.o src/lib/theme.o \
	src/lib/emailcheck.o src/lib/mailstate.o src/lib/mailjob.o src/lib/smtp.o src/lib/imap.o src/lib/mailnet.o src/lib/mailcfg.o \
	src/lib/crypto.o $(CRYPTO_OBJ)
NDS_LIB=src/lib/libnds.a

.PHONY: all clean install test

all: opennds ndsctl

%.o : %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(NDS_DEFS) -c $< -o $@

$(NDS_LIB): $(NDS_LIB_OBJS)
	rm -f $@
	$(AR) rcs $@ $+

opennds: $(NDS_OBJS) $(LIBHTTPD_OBJS) $(NDS_LIB)
	$(CC) $(LDFLAGS) -o opennds $+ $(LDLIBS)

# ndsctl reads the config through libuci, but needs none of the other libraries the daemon links
ndsctl: src/ndsctl.o src/cli.o $(NDS_LIB)
	$(CC) $(LDFLAGS) -o ndsctl $+ -luci -lubox

# Host tests for the library. Not part of the package build.
# make test CRYPTO_BACKEND=openssl runs them on a build host with OpenSSL headers.
# tests/run-sdk-tests.sh runs them for both backends with an OpenWrt x86_64 SDK.
# TEST_RUN is put in front of each test, eg the musl loader for SDK binaries.
# TEST_UCI=1 adds the libuci test (tests/run-sdk-tests.sh sets it).
TEST_RUN?=
TEST_UCI?=0
TESTS=tests/test_spawn tests/test_codec tests/test_log tests/test_debuglevel tests/test_json_fmt tests/test_crypto tests/test_faskey tests/test_autorun \
	tests/test_session tests/test_binauth tests/test_pages tests/test_fasapi tests/test_enrol tests/test_remotes tests/test_labelmac tests/test_ident tests/test_ct tests/test_ctacct tests/test_ratelimit tests/test_brand tests/test_loginfields tests/test_theme \
	tests/test_emailcheck tests/test_mail tests/test_mailstate

ifeq ($(TEST_UCI),1)
TESTS+=tests/test_cfg tests/test_dns tests/test_fetch tests/test_fw tests/test_mailcfg tests/test_mailnet
endif

# TEST_NET=1 adds the network test, run in new network and mount namespaces (unshare -rnm)
# with a test network built by tests/net-setup.sh. Needs iproute2 on the build host.
TEST_NET?=0

# TEST_NFT=1 runs test_fw again in a new network namespace with the real nft of the build host,
# which loads the rules into the kernel. Needs nft (nftables) on the build host.
TEST_NFT?=0
# make would hand TEST_NFT=1 from its command line to every test; only the run below should see it.
unexport TEST_NFT

tests/test_spawn: tests/test_spawn.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_codec: tests/test_codec.c src/lib/codec.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_autorun: tests/test_autorun.c src/lib/autorun.c src/lib/log.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_log: tests/test_log.c src/lib/log.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_debuglevel: tests/test_debuglevel.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_json_fmt: tests/test_json_fmt.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_session: tests/test_session.c src/lib/session.c src/lib/codec.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -lpthread

tests/test_binauth: tests/test_binauth.c src/lib/binauth.c src/lib/session.c src/lib/log.c src/lib/codec.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -lpthread

tests/test_pages: tests/test_pages.c src/lib/pages.c src/lib/brand.c src/lib/imgcheck.c src/lib/loginfields.c src/lib/theme.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -lpthread -lm

tests/test_brand: tests/test_brand.c src/lib/brand.c src/lib/imgcheck.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -lpthread -lm

tests/test_loginfields: tests/test_loginfields.c src/lib/loginfields.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_theme: tests/test_theme.c src/lib/theme.c src/lib/loginfields.c src/lib/pages.c src/lib/brand.c src/lib/imgcheck.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -lpthread -lm

tests/test_remotes: tests/test_remotes.c src/lib/remotes.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_labelmac: tests/test_labelmac.c src/lib/labelmac.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_ct: tests/test_ct.c src/lib/ct.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_ctacct: tests/test_ctacct.c src/lib/ctacct.c src/lib/ct.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_ratelimit: tests/test_ratelimit.c src/lib/ratelimit.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_ident: tests/test_ident.c src/lib/ident.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_crypto: tests/test_crypto.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_faskey: tests/test_faskey.c src/lib/faskey.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_fasapi: tests/test_fasapi.c src/lib/fasapi.c src/lib/faskey.c src/lib/codec.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_enrol: tests/test_enrol.c src/lib/enrol.c src/lib/faskey.c src/lib/codec.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_emailcheck: tests/test_emailcheck.c src/lib/emailcheck.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS)

tests/test_mail: tests/test_mail.c src/lib/smtp.c src/lib/imap.c src/lib/emailcheck.c src/lib/codec.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_mailstate: tests/test_mailstate.c src/lib/mailstate.c src/lib/mailjob.c src/lib/emailcheck.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) $(CRYPTO_LIBS)

tests/test_mailcfg: tests/test_mailcfg.c src/lib/mailcfg.c src/lib/emailcheck.c src/lib/cfg.c src/lib/codec.c src/lib/spawn.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -luci -lubox $(CRYPTO_LIBS)

tests/test_mailnet: tests/test_mailnet.c src/lib/mailnet.c src/lib/smtp.c src/lib/imap.c src/lib/emailcheck.c src/lib/codec.c src/lib/crypto.c $(CRYPTO_OBJ:.o=.c)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -luclient -lubox $(CRYPTO_LIBS) -lssl -lcrypto

tests/test_fetch: tests/test_fetch.c src/lib/fetch.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -luclient -lubox

tests/test_cfg: tests/test_cfg.c src/lib/cfg.c src/lib/codec.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -luci -lubox

tests/test_dns: tests/test_dns.c src/lib/dns.c src/lib/cfg.c src/lib/codec.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -luci -lubox

tests/test_fw: tests/test_fw.c src/lib/fw.c src/lib/cfg.c src/lib/codec.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -luci -lubox

tests/test_net: tests/test_net.c src/lib/net.c src/lib/clientif.c src/lib/spawn.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests -o $@ $^ $(LDFLAGS) -lubus -lblobmsg_json -ljson-c -lubox

ifeq ($(TEST_NET),1)
NET_TEST=tests/test_net
endif

test: $(TESTS) $(NET_TEST)
	for t in $(TESTS); do \
		$(TEST_RUN) ./$$t || exit 1; \
	done
ifeq ($(TEST_NET),1)
	unshare -rnm sh tests/net-setup.sh $(TEST_RUN) ./tests/test_net
endif
ifeq ($(TEST_NFT),1)
	unshare -rn env TEST_NFT=1 PATH="$$PATH:/usr/sbin:/sbin" $(TEST_RUN) ./tests/test_fw
endif

clean:
	rm -f opennds ndsctl src/*.o src/lib/*.o $(NDS_LIB) $(TESTS) tests/test_cfg tests/test_dns tests/test_fetch tests/test_fw tests/test_net tests/test_autorun \
		tests/test_mailcfg tests/test_mailnet
	rm -rf dist

install:
#ifeq(yes,$(STRIP))
	strip opennds
	strip ndsctl
#endif
	mkdir -p $(DESTDIR)/usr/bin/
	cp ndsctl $(DESTDIR)/usr/bin/
	cp opennds $(DESTDIR)/usr/bin/
	mkdir -p $(DESTDIR)/etc/opennds/htdocs/images
	mkdir -p $(DESTDIR)/etc/config
	if [ -e $(DESTDIR)/etc/config/opennds ]; then \
		cp linux_openwrt/opennds/files/etc/config/opennds $(DESTDIR)/etc/config/opennds.default; \
	else\
		cp linux_openwrt/opennds/files/etc/config/opennds $(DESTDIR)/etc/config/; \
	fi
	cp resources/htdocs/splash.css resources/htdocs/splash-v11.css $(DESTDIR)/etc/opennds/htdocs/
	cp resources/htdocs/images/splash.jpg resources/htdocs/images/logo.png resources/htdocs/images/favicon.png $(DESTDIR)/etc/opennds/htdocs/images/
	mkdir -p $(DESTDIR)/usr/lib/opennds/pages/templates $(DESTDIR)/usr/lib/opennds/pages/lang $(DESTDIR)/usr/lib/opennds/pages/terms
	cp resources/pages/templates/*.html $(DESTDIR)/usr/lib/opennds/pages/templates/
	cp resources/pages/lang/*.txt $(DESTDIR)/usr/lib/opennds/pages/lang/
	cp resources/pages/terms/*.txt $(DESTDIR)/usr/lib/opennds/pages/terms/
	mkdir -p $(DESTDIR)/etc/systemd/system
	cp resources/opennds.service $(DESTDIR)/etc/systemd/system/
	mkdir -p $(DESTDIR)/usr/lib/opennds
	cp resources/email/email_blocklist.default $(DESTDIR)/usr/lib/opennds/
	if [ ! -e $(DESTDIR)/etc/opennds/email_blocklist ]; then cp resources/email/email_blocklist $(DESTDIR)/etc/opennds/; fi
	if [ ! -e $(DESTDIR)/etc/config/opennds_email ]; then install -m 600 resources/email/opennds_email $(DESTDIR)/etc/config/opennds_email; fi
	cp forward_authentication_service/binauth/custombinauth.sh $(DESTDIR)/usr/lib/opennds/
	sed -i 's/#!\/bin\/sh/#!\/bin\/bash/' $(DESTDIR)/usr/lib/opennds/custombinauth.sh
	cp forward_authentication_service/libs/libopennds.sh $(DESTDIR)/usr/lib/opennds/
	sed -i '0,/#!\/bin\/sh/{s/#!\/bin\/sh/#!\/bin\/bash/}' $(DESTDIR)/usr/lib/opennds/libopennds.sh
	cp forward_authentication_service/libs/ndscfg $(DESTDIR)/usr/lib/opennds/
	sed -i 's/#!\/bin\/sh/#!\/bin\/bash/' $(DESTDIR)/usr/lib/opennds/ndscfg
	cp forward_authentication_service/fas-aes/fas-aes.php $(DESTDIR)/etc/opennds/
	cp forward_authentication_service/fas-hid/fas-hid.php $(DESTDIR)/etc/opennds/
	cp forward_authentication_service/fas-hid/fas-hid-https.php $(DESTDIR)/etc/opennds/
	cp forward_authentication_service/fas-aes/fas-aes-https.php $(DESTDIR)/etc/opennds/


