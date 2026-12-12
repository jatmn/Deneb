# SPDX-License-Identifier: MPL-2.0
include $(TOPDIR)/rules.mk

PKG_NAME:=deneb-controller-firmware
PKG_VERSION:=20220404
PKG_RELEASE:=1
PKG_LICENSE:=GPL-3.0-or-later

include $(INCLUDE_DIR)/package.mk

define Package/deneb-controller-firmware
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=UltiMaker 2+ Connect motion controller firmware and notices
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Compile
endef

define Package/deneb-controller-firmware/install
	$(INSTALL_DIR) $(1)/usr/share/deneb/motion-controller/stock $(1)/usr/share/deneb/LICENSES
	$(INSTALL_DATA) $(TOPDIR)/deneb-src/motion-controller/stock/cygnus-marlin.hex $(TOPDIR)/deneb-src/motion-controller/stock/README.md $(1)/usr/share/deneb/motion-controller/stock/
	$(INSTALL_DATA) $(TOPDIR)/deneb-src/LICENSES/GPL-3.0-or-later.txt $(1)/usr/share/deneb/LICENSES/
endef

$(eval $(call BuildPackage,deneb-controller-firmware))
