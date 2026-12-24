# SPDX-License-Identifier: MPL-2.0

include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-web
PKG_VERSION:=1
PKG_RELEASE:=4
PKG_LICENSE:=MPL-2.0 Zlib
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk
include $(TOPDIR)/package/deneb/interactive.mk

# config.seed selects lighttpd explicitly. Selecting it again with
# +lighttpd creates a recursive Kconfig dependency via LIGHTTPD_SSL
# and the TLS module selection in the pinned OpenWrt feed.
define Package/deneb-web
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Deneb web UI, API and discovery
  DEPENDS:=+libzmq-nc +libpthread $(DENEB_ADMIN_DEPS) \
    $(if $(DENEB_FULL_ADMIN),+libuci +@BUSYBOX_DEFAULT_UNZIP +@BUSYBOX_DEFAULT_FEATURE_UNZIP_CDF) \
    lighttpd +lighttpd-mod-proxy +lighttpd-mod-mbedtls +px5g-mbedtls
endef

CMAKE_SOURCE_SUBDIR:=web
CMAKE_BINARY_SUBDIR:=build
CMAKE_OPTIONS += \
	$(DENEB_RELEASE_OPTION) \
	-DCMAKE_BUILD_TYPE=MinSizeRel \
	-DDENEB_IMAGE_STORAGE=ON \
	-DDENEB_IMAGE_ADMIN=$(DENEB_IMAGE_ADMIN) \
	-DDENEB_RAM_PREVIEW=$(DENEB_RAM_PREVIEW) \
	-DGIT_VERSION=$(shell cat $(TOPDIR)/deneb-src/version)

define Build/Prepare
	$(CP) $(TOPDIR)/deneb-src/web $(TOPDIR)/deneb-src/common $(PKG_BUILD_DIR)/
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/printsvc
	$(CP) $(TOPDIR)/deneb-src/printsvc/src $(PKG_BUILD_DIR)/printsvc/
endef

define Package/deneb-web/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d $(1)/etc/deneb $(1)/www $(1)/usr/share/deneb/www $(1)/usr/share/deneb/empty
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-api $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-mdns $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/web/init/deneb-api.init $(1)/etc/init.d/deneb-api
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/web/init/deneb-mdns.init $(1)/etc/init.d/deneb-mdns
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_BIN) ./files/deneb-web-certificate $(1)/usr/libexec/
	$(INSTALL_BIN) ./files/deneb-web.init $(1)/etc/init.d/deneb-web
	$(INSTALL_DATA) ./files/$(if $(filter ON,$(DENEB_RAM_PREVIEW)),preview.conf,lighttpd.conf) $(1)/etc/deneb/lighttpd.conf
	$(CP) $(PKG_INSTALL_DIR)/usr/share/deneb/www/* $(PKG_BUILD_DIR)/web/www/locales $(1)/usr/share/deneb/www/
	ln -s ../../doc/deneb $(1)/usr/share/deneb/www/legal
	ln -s ../usr/share/deneb/www $(1)/www/deneb
endef

$(eval $(call BuildPackage,deneb-web))
