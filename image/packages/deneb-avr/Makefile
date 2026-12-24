# SPDX-License-Identifier: MPL-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-avr
PKG_VERSION:=1
PKG_RELEASE:=7
PKG_LICENSE:=MPL-2.0
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk
include $(TOPDIR)/package/deneb/interactive.mk

DENEB_AVR_MODE:=DENEB_AVR_INSPECT_ONLY
ifeq ($(DENEB_INSTALLED),ON)
  DENEB_AVR_MODE:=DENEB_AVR_VERIFY_INSTALLED
  DENEB_AVR_FLAGS:=-DDENEB_IMAGE_STORAGE
  ifeq ($(DENEB_CONTROLLER_REPAIR),ON)
    DENEB_AVR_FLAGS+=-DDENEB_CONTROLLER_REPAIR
    DENEB_AVR_NOTICE:=controller-update.rgb565
  endif
endif
ifneq ($(filter DENEB_AVR_PROGRAM_STOCK DENEB_AVR_VERIFY_INSTALLED,$(DENEB_AVR_MODE)),)
  DENEB_AVR_HASH:=$(TOPDIR)/deneb-src/common/print/sha256.c
endif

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
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) -D$(DENEB_AVR_MODE) $(DENEB_AVR_FLAGS) -I$(TOPDIR)/deneb-src/common/print $(TARGET_LDFLAGS) \
		-o $(PKG_BUILD_DIR)/deneb-motion-firmware-verify $(PKG_BUILD_DIR)/motion_firmware_verify.c $(DENEB_AVR_HASH)
endef

define Package/deneb-avr/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/deneb-motion-firmware-verify $(1)/usr/sbin/
	$(if $(filter ON,$(DENEB_INSTALLED)),$(INSTALL_DIR) $(1)/etc/init.d)
	$(if $(filter ON,$(DENEB_INSTALLED)),$(INSTALL_BIN) ./files/deneb-controller-receipt.init $(1)/etc/init.d/deneb-controller-receipt)
	$(if $(DENEB_AVR_NOTICE),$(INSTALL_DIR) $(1)/usr/share/deneb)
	$(if $(DENEB_AVR_NOTICE),$(INSTALL_DATA) ./files/$(DENEB_AVR_NOTICE) $(1)/usr/share/deneb/)
endef

$(eval $(call BuildPackage,deneb-avr))
