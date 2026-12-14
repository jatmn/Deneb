# SPDX-License-Identifier: MPL-2.0

include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-printsvc
PKG_VERSION:=1
PKG_RELEASE:=4
PKG_LICENSE:=MPL-2.0 Zlib
PKG_BUILD_FLAGS:=no-mips16
CMAKE_SOURCE_SUBDIR:=printsvc
CMAKE_BINARY_SUBDIR:=build

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk
include $(TOPDIR)/package/deneb/interactive.mk

ifeq ($(DENEB_INSTALLED),ON)
  ifneq ($(DENEB_RAM_PREVIEW),OFF)
    $(error Installed print service cannot be used in a RAM preview)
  endif
  DENEB_PRINT_INIT:=deneb-printsvc-installed.init
else
  DENEB_PRINT_INIT:=deneb-printsvc.init
endif

define Package/deneb-printsvc
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Deneb print service
  DEPENDS:=+libzmq-nc +libpthread $(if $(filter ON,$(DENEB_INSTALLED)),+deneb-controller-firmware) \
    $(if $(filter ON,$(DENEB_INSTALLED) $(DENEB_RAM_PREVIEW)),+kmod-fs-ext4 +kmod-fs-vfat +kmod-usb-storage)
endef

define Build/Prepare
	$(CP) $(TOPDIR)/deneb-src/printsvc $(TOPDIR)/deneb-src/common $(PKG_BUILD_DIR)/
endef

CMAKE_OPTIONS += \
	-DCMAKE_BUILD_TYPE=MinSizeRel \
	-DDENEB_IMAGE_STORAGE=ON \
	-DDENEB_STORAGE_SESSION=$(DENEB_RAM_PREVIEW) \
	-DGIT_VERSION=$(shell cat $(TOPDIR)/deneb-src/version) \
	-DDENEB_PRINTSVC_STATUS_ONLY=$(if $(filter ON,$(DENEB_INSTALLED)),OFF,ON)

define Package/deneb-printsvc/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/etc/init.d
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-printsvc $(1)/usr/bin/
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-storage-status $(1)/usr/bin/
	$(if $(filter ON,$(DENEB_RAM_PREVIEW)),$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-storage-session $(1)/usr/bin/)
	$(INSTALL_BIN) ./files/$(DENEB_PRINT_INIT) $(1)/etc/init.d/deneb-printsvc
	$(if $(filter ON,$(DENEB_INSTALLED)),$(INSTALL_DIR) $(1)/etc/deneb/marlindriver/gcode)
	$(if $(filter ON,$(DENEB_INSTALLED)),$(INSTALL_DATA) $(PKG_BUILD_DIR)/printsvc/macros/*.gcode $(1)/etc/deneb/marlindriver/gcode/)
endef

$(eval $(call BuildPackage,deneb-printsvc))
