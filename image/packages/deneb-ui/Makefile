# SPDX-License-Identifier: MPL-2.0

include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-ui
PKG_VERSION:=1
PKG_RELEASE:=7
PKG_LICENSE:=MPL-2.0 MIT Zlib OFL-1.1
PKG_BUILD_FLAGS:=no-mips16

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/cmake.mk
include $(TOPDIR)/package/deneb/interactive.mk

define Package/deneb-ui
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Deneb touchscreen
  DEPENDS:=+libzmq-nc +libpthread +usign $(DENEB_ADMIN_DEPS) $(if $(DENEB_FULL_ADMIN),+libuci)
endef

define Package/deneb-ui/conffiles
/etc/config/deneb
endef

CMAKE_SOURCE_SUBDIR:=ui
CMAKE_BINARY_SUBDIR:=build
CMAKE_OPTIONS += \
	$(DENEB_RELEASE_OPTION) \
	-DCMAKE_BUILD_TYPE=MinSizeRel \
	-DDENEB_IMAGE_BOOT=ON \
	-DDENEB_IMAGE_STORAGE=ON \
	-DDENEB_IMAGE_ADMIN=$(DENEB_IMAGE_ADMIN) \
	-DGIT_VERSION=$(shell cat $(TOPDIR)/deneb-src/version) \
	-DDENEB_RAM_PREVIEW=$(DENEB_RAM_PREVIEW) \
	-DDENEB_STATUS_ONLY=$(if $(DENEB_FULL_ADMIN),OFF,ON)

define Build/Prepare
	$(CP) $(TOPDIR)/deneb-src/ui $(TOPDIR)/deneb-src/common $(PKG_BUILD_DIR)/
endef

define Package/deneb-ui/install
	$(INSTALL_DIR) $(1)/home/3D $(1)/usr/bin $(1)/etc/init.d $(1)/etc/deneb/locales $(1)/etc/config \
		$(1)/usr/share/deneb
	$(INSTALL_CONF) ./files/deneb.config $(1)/etc/config/deneb
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/usr/bin/deneb-ui $(1)/usr/bin/
	# Older panels treat unknown arguments as a normal startup. Advertise
	# the worker only when this installed binary contains both entry points.
	$(if $(DENEB_FULL_ADMIN),if grep -aFq -- '--web-usb-list' $(1)/usr/bin/deneb-ui && \
		grep -aFq -- '--web-usb-save' $(1)/usr/bin/deneb-ui; then touch $(1)/usr/share/deneb/usb-jobs; fi)
	$(INSTALL_BIN) ./files/deneb-ui.init $(1)/etc/init.d/deneb-ui
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/ui/locales/*.json $(1)/etc/deneb/locales/
	# The update scan checks Deneb files with usign and this trusted key.
	$(INSTALL_DATA) $(TOPDIR)/deneb-src/update-key.pub $(1)/usr/share/deneb/update-key.pub
	$(if $(DENEB_FULL_ADMIN),if grep -aFq -- '--web-usb-updates' $(1)/usr/bin/deneb-ui; \
		then touch $(1)/usr/share/deneb/usb-updates; fi)
	$(if $(DENEB_FULL_ADMIN),if grep -aFq -- '--web-usb-versions' $(1)/usr/bin/deneb-ui; \
		then touch $(1)/usr/share/deneb/usb-versions; fi)
	$(if $(filter ON,$(DENEB_INSTALLED)),$(INSTALL_DIR) $(1)/mnt/sda1)
endef

$(eval $(call BuildPackage,deneb-ui))
