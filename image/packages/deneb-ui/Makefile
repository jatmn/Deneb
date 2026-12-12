# SPDX-License-Identifier: MPL-2.0

include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-ui
PKG_VERSION:=1
PKG_RELEASE:=2
PKG_LICENSE:=MPL-2.0 MIT Zlib
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/deneb-ui
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Deneb touchscreen
  DEPENDS:=+libzmq-nc +libpthread
endef

define Package/deneb-ui/conffiles
/etc/config/deneb
endef

CMAKE_SOURCE_SUBDIR:=ui
CMAKE_BINARY_SUBDIR:=build
CMAKE_OPTIONS += \
	-DCMAKE_BUILD_TYPE=MinSizeRel \
	-DDENEB_IMAGE_BOOT=ON \
	-DDENEB_IMAGE_STORAGE=ON \
	-DGIT_VERSION=$(shell cat $(TOPDIR)/deneb-src/version) \
	-DDENEB_STATUS_ONLY=ON

define Build/Prepare
	$(CP) $(TOPDIR)/deneb-src/ui $(TOPDIR)/deneb-src/common $(PKG_BUILD_DIR)/
endef

define Package/deneb-ui/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d $(1)/etc/deneb/locales $(1)/etc/config
	$(INSTALL_CONF) ./files/deneb.config $(1)/etc/config/deneb
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-ui $(1)/usr/bin/
	$(INSTALL_BIN) ./files/deneb-ui.init $(1)/etc/init.d/deneb-ui
	$(INSTALL_DIR) $(1)/lib/preinit $(1)/usr/libexec
	$(INSTALL_DATA) ./files/05_deneb_splash $(1)/lib/preinit/
	$(INSTALL_BIN) ./files/deneb-splash.init $(1)/etc/init.d/deneb-splash
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/libexec/deneb-boot-progress $(1)/usr/libexec/
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/ui/locales/*.json $(1)/etc/deneb/locales/
endef

$(eval $(call BuildPackage,deneb-ui))
