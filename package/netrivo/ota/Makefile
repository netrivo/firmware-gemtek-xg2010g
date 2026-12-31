# SPDX-License-Identifier: Apache-2.0
# Derived from luci-app-naoki66-ota by naoki66. See NOTICE.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-ota
# The directory name differs from the package name, luci.mk needs to be told
LUCI_NAME:=luci-app-ota
PKG_VERSION:=1.0.0
PKG_RELEASE:=8
PKG_LICENSE:=Apache-2.0
PKG_MAINTAINER:=netrivo

LUCI_TITLE:=LuCI online firmware upgrade for netrivo releases
LUCI_DEPENDS:=+ca-bundle +flock +fwtool +luci-base +rpcd +ubi-utils +uclient-fetch +ucode +ucode-mod-fs +ucode-mod-uci +usign
LUCI_PKGARCH:=all

define Package/luci-app-ota/conffiles
/etc/config/netrivo-ota
/etc/netrivo-ota-config-epoch
endef

define Package/luci-app-ota/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0

# Register the luci.netrivo_ota ubus object
/etc/init.d/rpcd reload 2>/dev/null

# Repair the exec bit if the checkout lost it (core.filemode=false)
chmod 0755 /usr/libexec/rpcd/luci.netrivo_ota 2>/dev/null
chmod 0755 /usr/libexec/rpcd/luci.netrivo_proxy_preserve 2>/dev/null
chmod 0755 /usr/libexec/netrivo-ota-fetch 2>/dev/null
chmod 0755 /usr/libexec/netrivo-ota-mirror 2>/dev/null
chmod 0755 /usr/libexec/netrivo-ota-flash-bootloader 2>/dev/null

# Drop cached menu and check results from an older build
rm -f /tmp/luci-indexcache.* /var/run/netrivo-ota-check.json /etc/netrivo-ota-last-check.json
rm -rf /tmp/luci-modulecache/

exit 0
endef

define Package/luci-app-ota/prerm
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0
rm -f /var/run/netrivo-ota-check.json /var/run/netrivo-ota-download.json
rm -rf /tmp/netrivo-ota /tmp/netrivo-ota-bootloader
exit 0
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
