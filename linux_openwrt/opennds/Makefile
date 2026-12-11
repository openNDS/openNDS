# SPDX-License-Identifier: GPL-2.0-or-later
#
# Copyright (C) 2022 - 2026 BlueWave Projects and Services  <licence@blue-wave.net>
#


include $(TOPDIR)/rules.mk

PKG_NAME:=opennds
PKG_VERSION:=12.0.0
PKG_RELEASE:=1

PKG_SOURCE:=$(PKG_NAME)-$(PKG_VERSION).tar.gz
PKG_SOURCE_URL:=https://codeload.github.com/openNDS/openNDS/tar.gz/v$(PKG_VERSION)?
PKG_HASH:=#shasum -a 256 of tar.gz of source files goes here
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(BUILD_VARIANT)/openNDS-$(PKG_VERSION)

PKG_MAINTAINER:=Rob White <rob@blue-wave.net>
PKG_LICENSE:=GPL-2.0-or-later
PKG_LICENSE_FILES:=COPYING
PKG_CPE_ID:=cpe:/a:opennds:captive_portal

# libuclient loads libustream-ssl at run time for https and for email (TLS only); it is needed only when building.
# No runtime dependency: email needs libustream-mbedtls (or -openssl or -wolfssl) and ca-bundle, and says so if missing
PKG_BUILD_DEPENDS:=ustream-ssl

PKG_FIXUP:=autoreconf
PKG_BUILD_PARALLEL:=1

include $(INCLUDE_DIR)/package.mk

define Package/opennds/default
  SUBMENU:=Captive Portals
  SECTION:=net
  CATEGORY:=Network
  DEPENDS:=+nftables +kmod-nft-netdev +kmod-nf-conntrack-netlink +libmicrohttpd-no-ssl +libubox +libubus +libuci +libblobmsg-json +libuclient
  TITLE:=open Network Demarcation Service
  URL:=https://github.com/openNDS/openNDS
  # apk (25.12 onwards, including snapshot) ignores CONFLICTS. The version constraint is required.
  EXTRA_DEPENDS:=$(if $(CONFIG_USE_APK),!nodogsplash (>=0))
endef

# Two variants of one package, differing only in the crypto library.
# opennds (mbedTLS) is the default: "apk add opennds" gets it unless
# opennds-openssl is already installed. opennds-openssl provides opennds,
# so apk never installs both.
define Package/opennds
  $(Package/opennds/default)
  TITLE+= (mbedTLS)
  DEPENDS+= +libmbedtls
  VARIANT:=mbedtls
  DEFAULT_VARIANT:=1
  CONFLICTS:=nodogsplash opennds-openssl
endef

define Package/opennds-openssl
  $(Package/opennds/default)
  TITLE+= (OpenSSL)
  DEPENDS+= +libopenssl
  VARIANT:=openssl
  PROVIDES:=opennds
  CONFLICTS:=nodogsplash
endef

# The terms of service in the other languages. The main package has English
# only; without this package, visitors see the English terms with a short
# notice in their own language. Built with the mbedtls variant (files only).
define Package/opennds-terms-translations
  SUBMENU:=Captive Portals
  SECTION:=net
  CATEGORY:=Network
  TITLE:=openNDS terms of service in more languages
  URL:=https://github.com/openNDS/openNDS
  PKGARCH:=all
  VARIANT:=mbedtls
  # Either variant: opennds-openssl provides opennds with its version
  EXTRA_DEPENDS:=opennds (>=0)
endef

define Package/opennds-terms-translations/description
  The openNDS terms of service page in the languages other than English
  (twenty-nine in total, including the original nine and twenty added
  initial translations).
endef

define Package/opennds/default/description
  OpenNDS (open Network Demarcation Service).
  A high performance border control gateway.
  Operates between a public local area network and the Internet.
  User interaction is via a Captive Portal splash page sequence.
  Fair usage policies can be enforced globally or at user level.
  Operates stand alone or with multiple portal entry points.
  Traditional client driven Captive Portal Detection (CPD)
  and gateway driven Captive Portal Identification (CPI)
  (RFC 8910 and RFC 8908) are supported.
endef

define Package/opennds/description
  $(Package/opennds/default/description)
  This variant uses mbedTLS.
endef

define Package/opennds-openssl/description
  $(Package/opennds/default/description)
  This variant uses OpenSSL (libcrypto), for images that already
  carry OpenSSL.
endef

MAKE_FLAGS += CRYPTO_BACKEND=$(BUILD_VARIANT)

# The package version, such as 12.0.0~7283-r1, is shown by "opennds status".
MAKE_FLAGS += OPENNDS_PACKAGE_VERSION=$(PKG_VERSION)-r$(PKG_RELEASE)

# The short git commit shown by "opennds status" is the first 7 characters of the file .build_commit
# in the source archive, which the top level Makefile reads. To give it another way, set
# OPENNDS_BUILD_COMMIT in the environment or on the make command line. If it is not known, the build goes on without it.
ifneq ($(OPENNDS_BUILD_COMMIT),)
MAKE_FLAGS += OPENNDS_BUILD_COMMIT=$(OPENNDS_BUILD_COMMIT)
endif

define Package/opennds/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_DIR) $(1)/etc/opennds/htdocs/images
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_DIR) $(1)/usr/lib/opennds
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/linux_openwrt/opennds/files/etc/config/opennds $(1)/etc/config/
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/resources/email/opennds_email $(1)/etc/config/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/opennds $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/ndsctl $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/libs/ndscfg $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/linux_openwrt/opennds/files/etc/init.d/opennds $(1)/etc/init.d/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/binauth/custombinauth.sh $(1)/usr/lib/opennds/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/libs/libopennds.sh $(1)/usr/lib/opennds/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/fas-aes/fas-aes.php $(1)/etc/opennds/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/fas-hid/fas-hid.php $(1)/etc/opennds/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/fas-hid/fas-hid-https.php $(1)/etc/opennds/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/forward_authentication_service/fas-aes/fas-aes-https.php $(1)/etc/opennds/
	$(INSTALL_DIR) $(1)/usr/lib/opennds/pages/templates
	$(INSTALL_DIR) $(1)/usr/lib/opennds/pages/lang
	$(INSTALL_DIR) $(1)/usr/lib/opennds/pages/terms
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/pages/templates/*.html $(1)/usr/lib/opennds/pages/templates/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/pages/lang/*.txt $(1)/usr/lib/opennds/pages/lang/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/pages/terms/en.txt $(1)/usr/lib/opennds/pages/terms/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/htdocs/splash.css $(1)/etc/opennds/htdocs/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/htdocs/splash-v11.css $(1)/etc/opennds/htdocs/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/htdocs/images/splash.jpg $(1)/etc/opennds/htdocs/images/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/htdocs/images/logo.png $(1)/etc/opennds/htdocs/images/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/htdocs/images/favicon.png $(1)/etc/opennds/htdocs/images/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/email/email_blocklist.default $(1)/usr/lib/opennds/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/email/email_blocklist $(1)/etc/opennds/

endef

define Package/opennds/prerm
#!/bin/sh
# Remove the openNDS firewall rules, in case the daemon could not.
if [ -z "$${IPKG_INSTROOT}" ]; then
	/usr/bin/opennds fw_cleanup >/dev/null 2>&1
fi
exit 0
endef

define Package/opennds/conffiles
/etc/config/opennds
/etc/config/opennds_email
/etc/opennds/email_blocklist
/etc/opennds/htdocs/splash.css
/etc/opennds/htdocs/images/splash.jpg
/etc/opennds/htdocs/images/logo.png
/etc/opennds/htdocs/images/favicon.png
endef

define Package/opennds-terms-translations/install
	$(INSTALL_DIR) $(1)/usr/lib/opennds/pages/terms
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/resources/pages/terms/*.txt $(1)/usr/lib/opennds/pages/terms/
	rm -f $(1)/usr/lib/opennds/pages/terms/en.txt
endef

Package/opennds-openssl/install = $(Package/opennds/install)
Package/opennds-openssl/prerm = $(Package/opennds/prerm)
Package/opennds-openssl/conffiles = $(Package/opennds/conffiles)

$(eval $(call BuildPackage,opennds))
$(eval $(call BuildPackage,opennds-openssl))
$(eval $(call BuildPackage,opennds-terms-translations))
