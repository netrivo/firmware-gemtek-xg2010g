# SPDX-License-Identifier: Apache-2.0 AND GPL-3.0-or-later
# Derived from luci-theme-naoki66 by naoki66. See NOTICE.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-theme-netrivo
# The directory name differs from the package name, luci.mk needs to be told
LUCI_NAME:=luci-theme-netrivo
PKG_VERSION:=0.2.0
PKG_RELEASE:=1
PKG_LICENSE:=Apache-2.0 GPL-3.0-or-later
PKG_MAINTAINER:=netrivo

LUCI_TITLE:=Carbon-based LuCI theme with network path, wireless and PON components
LUCI_DEPENDS:=+luci-base +rpcd-mod-file +rpcd-mod-iwinfo +rpcd-mod-ucode +ucode-mod-fs +ucode-mod-nl80211 +ucode-mod-rtnl +ucode-mod-ubus +ucode-mod-uci
LUCI_PKGARCH:=all

define Package/luci-theme-netrivo/conffiles
/etc/config/netrivo
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
