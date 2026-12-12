# SPDX-License-Identifier: MPL-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-avr
PKG_VERSION:=1
PKG_RELEASE:=2
PKG_LICENSE:=MPL-2.0
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk

define Package/deneb-avr
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Deneb ATmega2560 application verifier
  DEPENDS:=+deneb-controller-firmware
endef

define Build/Prepare
	$(INSTALL_DIR) $(PKG_BUILD_DIR)
	$(CP) $(TOPDIR)/deneb-src/printsvc/src/config.h $(TOPDIR)/deneb-src/printsvc/src/motion_firmware_verify.c $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) -DDENEB_AVR_INSPECT_ONLY $(TARGET_LDFLAGS) \
		-o $(PKG_BUILD_DIR)/deneb-motion-firmware-verify $(PKG_BUILD_DIR)/motion_firmware_verify.c
endef

define Package/deneb-avr/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/deneb-motion-firmware-verify $(1)/usr/sbin/
endef

$(eval $(call BuildPackage,deneb-avr))
