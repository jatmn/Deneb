# SPDX-License-Identifier: MPL-2.0

include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-dfsvc
PKG_VERSION:=1
PKG_RELEASE:=3
PKG_LICENSE:=MPL-2.0 Zlib Apache-2.0
PKG_BUILD_FLAGS:=no-mips16

# The connector needs Mbed TLS 4. OpenWrt 25.12 uses 3.6 for its own
# services. Build the pinned 4.x sources privately and stage no headers.
MBEDTLS_VERSION:=4.3.0
PKG_SOURCE:=mbedtls-$(MBEDTLS_VERSION).tar.bz2
PKG_SOURCE_URL:=https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$(MBEDTLS_VERSION)
PKG_HASH:=1c87cba094cb40f097ebe0eba440a74939b71dab4e1d0d566bc90749ff381d18

CMAKE_SOURCE_SUBDIR:=dfsvc
CMAKE_BINARY_SUBDIR:=build

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk
include $(TOPDIR)/package/deneb/interactive.mk

define Package/deneb-dfsvc
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Deneb Digital Factory connector
  DEPENDS:=+libzmq-nc +libpthread +ca-bundle
endef

define Package/deneb-dfsvc/conffiles
/etc/config/ultimaker
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)/mbedtls
	$(HOST_TAR) -xjf $(DL_DIR)/$(PKG_SOURCE) --strip-components=1 -C $(PKG_BUILD_DIR)/mbedtls
	$(CP) $(TOPDIR)/deneb-src/dfsvc $(TOPDIR)/deneb-src/common $(PKG_BUILD_DIR)/
endef

CMAKE_OPTIONS += \
	$(DENEB_RELEASE_OPTION) \
	-DDENEB_IMAGE_STORAGE=ON \
	-DCMAKE_BUILD_TYPE=MinSizeRel \
	-DGIT_VERSION=$(shell cat $(TOPDIR)/deneb-src/version) \
	-DMBEDTLS_SOURCE_DIR=$(PKG_BUILD_DIR)/mbedtls \
	-DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF \
	-DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
	-DUSE_SHARED_TF_PSA_CRYPTO_LIBRARY=OFF -DUSE_STATIC_TF_PSA_CRYPTO_LIBRARY=ON

define Package/deneb-dfsvc/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_CONF) ./files/ultimaker.config $(1)/etc/config/ultimaker
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-dfsvc $(1)/usr/bin/
	$(INSTALL_BIN) ./files/deneb-dfsvc.init $(1)/etc/init.d/deneb-dfsvc
endef

$(eval $(call BuildPackage,deneb-dfsvc))
