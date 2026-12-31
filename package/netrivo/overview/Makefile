# SPDX-License-Identifier: Apache-2.0
# Derived from luci-app-naoki66-overview by naoki66. See NOTICE.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-overview
# The directory name differs from the package name, luci.mk needs to be told
LUCI_NAME:=luci-app-overview
PKG_VERSION:=2.0.0
PKG_RELEASE:=22
PKG_LICENSE:=Apache-2.0
PKG_MAINTAINER:=netrivo

LUCI_TITLE:=System, NPU offload, Ethernet and Wi-Fi status monitor for Airoha
LUCI_DEPENDS:=+kmod-br-netfilter +luci-base +ucode-mod-fs +ucode-mod-uloop
LUCI_PKGARCH:=all

define Package/luci-app-overview/conffiles
/etc/config/netrivo-overview
endef

define Package/luci-app-overview/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0

# --- Upgrade path from the pre-rename package (luci-app-airoha-npu) ---------
# The rename changed the ubus object, init script, UCI config, view path and
# the menu/ACL file names. The old package is a *different* package name, so
# nothing of it is removed automatically; drop the leftovers here or the stale
# ubus object and view keep shadowing the ones this package installs.
/etc/init.d/airoha-npu stop 2>/dev/null
/etc/init.d/airoha-npu disable 2>/dev/null
rm -f /etc/init.d/airoha-npu /etc/rc.d/S89airoha-npu
rm -f /usr/libexec/rpcd/luci.airoha_npu
rm -f /usr/share/luci/menu.d/luci-app-airoha-npu.json
rm -f /usr/share/rpcd/acl.d/luci-app-airoha-npu.json
rm -rf /www/luci-static/resources/view/airoha_npu
rm -f /usr/lib/lua/luci/i18n/luci-app-airoha-npu.zh-cn.lmo
rm -f /var/run/airoha-npu-cpu.json /tmp/luci-airoha-npu.*

# Migrate the old config name. The template only carries the jitter target and
# both files have the same shape, so a plain move is lossless here.
[ -f /etc/config/npu-monitor ] && mv -f /etc/config/npu-monitor /etc/config/netrivo-overview

# --- Register the renamed backend ------------------------------------------
# rpcd only re-scans /usr/libexec/rpcd on (re)start; reload re-registers it.
/etc/init.d/rpcd reload 2>/dev/null

# Remove obsolete bridge acceleration defaults. Network mode manages AP
# acceleration; firewall hardware flow offload has its own default.
rm -f /etc/sysctl.d/10-bridge-offload.conf /etc/sysctl.d/99-bridge-offload.conf

# Enable and start the npu-jitter service
/etc/init.d/npu-jitter enable 2>/dev/null
/etc/init.d/npu-jitter start 2>/dev/null

# Self-heal: an image built from a checkout that lost the exec bit ships
# /etc/init.d/netrivo-overview as 0664, and rc.common then fails with rc 126 without
# logging anything. Re-assert both the bit and the rc.d link here.
sed -i 's/\r$$//' /etc/init.d/netrivo-overview 2>/dev/null
chmod 0755 /etc/init.d/netrivo-overview 2>/dev/null
chmod 0755 /etc/init.d/npu-jitter 2>/dev/null
chmod 0755 /usr/libexec/rpcd/luci.netrivo_overview 2>/dev/null

# Enable CPU history at boot and start it immediately on a running system.
/etc/init.d/netrivo-overview enable 2>/dev/null
/etc/init.d/netrivo-overview restart

# Clear LuCI cache so the new menu entries are picked up
rm -f /tmp/luci-indexcache.*
rm -rf /tmp/luci-modulecache/

exit 0
endef

define Package/luci-app-overview/prerm
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0

# Stop and disable the npu-jitter service
/etc/init.d/npu-jitter stop 2>/dev/null
/etc/init.d/npu-jitter disable 2>/dev/null

# Stop and disable the CPU history sampler
/etc/init.d/netrivo-overview stop 2>/dev/null
/etc/init.d/netrivo-overview disable 2>/dev/null
rm -f /var/run/netrivo-overview-cpu.json

# Reload rpcd to unregister the backends
/etc/init.d/rpcd reload 2>/dev/null

exit 0
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
