# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=app-layer
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=netrivo

include $(INCLUDE_DIR)/package.mk

define Package/app-layer
  SECTION:=base
  CATEGORY:=Base system
  TITLE:=Keep installed apps across firmware upgrades
  DEPENDS:=+ubi-utils
  PKGARCH:=all
endef

define Package/app-layer/description
  Installed apps are kept in an UBI volume of their own and are mounted as a
  layer between the firmware and the settings. Must be part of the image.
endef

define Build/Compile
endef

define Package/app-layer/install
	$(INSTALL_DIR) $(1)/apps $(1)/lib/preinit $(1)/lib/upgrade $(1)/usr/sbin $(1)/etc/init.d
	$(INSTALL_DATA) ./files/lib/preinit/79_app_layer_volume ./files/lib/preinit/81_app_layer $(1)/lib/preinit/
	$(INSTALL_DATA) ./files/lib/upgrade/app-layer.sh $(1)/lib/upgrade/
	$(INSTALL_BIN) ./files/usr/sbin/app-layer $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/etc/init.d/app-layer $(1)/etc/init.d/
endef

$(eval $(call BuildPackage,app-layer))
