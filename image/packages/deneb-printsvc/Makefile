# SPDX-License-Identifier: MPL-2.0

include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-printsvc
PKG_VERSION:=1
PKG_RELEASE:=1
PKG_LICENSE:=MPL-2.0 Zlib
PKG_BUILD_FLAGS:=no-mips16
CMAKE_SOURCE_SUBDIR:=printsvc
CMAKE_BINARY_SUBDIR:=build

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk

define Package/deneb-printsvc
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Deneb controller status service for RAM boot
  DEPENDS:=+libzmq-nc +libpthread
endef

define Build/Prepare
	$(CP) $(TOPDIR)/deneb-src/printsvc $(TOPDIR)/deneb-src/common $(PKG_BUILD_DIR)/
endef

CMAKE_OPTIONS += \
	-DCMAKE_BUILD_TYPE=MinSizeRel \
	-DDENEB_IMAGE_STORAGE=ON \
	-DGIT_VERSION=$(shell cat $(TOPDIR)/deneb-src/version) \
	-DDENEB_PRINTSVC_STATUS_ONLY=ON

define Package/deneb-printsvc/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-printsvc $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-storage-status $(1)/usr/bin/
	$(INSTALL_BIN) ./files/deneb-printsvc.init $(1)/etc/init.d/deneb-printsvc
endef

$(eval $(call BuildPackage,deneb-printsvc))
