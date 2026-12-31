# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=airoha-pon-daemons
PKG_VERSION:=0.3.0
PKG_RELEASE:=12
PKG_URL:=https://github.com/pbs05/openwrt-pon-userspace/tree/main/airoha-pon-daemons

PKG_LICENSE:=GPL-2.0-only
PKG_LICENSE_FILES:=LICENSE
PKG_BUILD_PARALLEL:=1

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/rust-package.mk

# Cargo builds offline. The crates of src/Cargo.lock, as name:version:checksum.
POND_CRATES:= \
	aes:0.8.4:b169f7a6d4742236a0a00c541b845991d0ac43e546831af1249753ab4c3aa3a0 \
	block-buffer:0.10.4:3078c7629b62d3f0439517fa394996acacc5cbc91c5a20d8c658e77abd503a71 \
	cfg-if:1.0.4:9330f8b2ff13f34540b44e946ef35111825727b38d33286ef986142615121801 \
	cipher:0.4.4:773f3b9af64447d2ce9850330c473515014aa235e6a783b02db81ff39e4a3dad \
	cmac:0.7.2:8543454e3c3f5126effff9cd44d562af4e31fb8ce1cc0d3dcd8f084515dbc1aa \
	cpufeatures:0.2.17:59ed5838eebb26a2bb2e58f6d5b5316989ae9d08bab10e0e6d103e656d1b0280 \
	crypto-common:0.1.7:78c8292055d1c1df0cce5d180393dc8cce0abec0a7102adb6c7b1eef6016d60a \
	dbl:0.3.2:bd2735a791158376708f9347fe8faba9667589d82427ef3aed6794a8981de3d9 \
	digest:0.10.7:9ed9a281f7bc9b7576e61468ba615a66a5c8cfdff42420a70aa82701a3b1e292 \
	generic-array:0.14.7:85649ca51fd72272d7821adaf274ad91c288277713d9c18820d8499a7ff69e9a \
	inout:0.1.4:879f10e63c20629ecabbb64a8010319738c66a5cd0c29b02d63d272b03751d01 \
	libc:0.2.189:3eaf3ede3fee6db1a4c2ee091bf8a8b4dccdc6d17f656fb07896ee72867612f2 \
	subtle:2.6.1:13c2bddecc57b384dee18652358fb23172facb8a2c51ccc10d74c157bdea3292 \
	typenum:1.20.1:b6f5e870be6c3b371b77fe0ee0bafb859fa4964b4404c27de1d380043c4dda20 \
	version_check:0.9.5:0b928f33d975fc6ad9f86c8f283853ad26bdd5b10b7f1542aa2fa15e2289105a

crate_name=$(word 1,$(subst :, ,$(1)))
crate_version=$(word 2,$(subst :, ,$(1)))
crate_hash=$(word 3,$(subst :, ,$(1)))
crate_dir=$(crate_name)-$(crate_version)

define PondCrate
define Download/crate-$(crate_name)
  URL:=https://static.crates.io/crates/$(crate_name)
  FILE:=$(crate_dir).crate
  HASH:=$(crate_hash)
endef
$$(eval $$(call Download,crate-$(crate_name)))
endef
$(foreach c,$(POND_CRATES),$(eval $(call PondCrate,$(c))))

PondVendor=gzip -dc $(DL_DIR)/$(crate_dir).crate | $(HOST_TAR) -C $(PKG_BUILD_DIR)/vendor -xf - && \
	echo '{"files":{},"package":"$(crate_hash)"}' > $(PKG_BUILD_DIR)/vendor/$(crate_dir)/.cargo-checksum.json &&

define Package/airoha-pond
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=PON
  TITLE:=Airoha OMCI and OAM agent
  DEPENDS:=$(RUST_PKG_DEPENDS) +kmod-airoha-xpon +ip-full
endef

define Package/airoha-pond/description
 OMCI and OAM protocol agent for Airoha PON interfaces.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/Cargo.toml ./src/Cargo.lock ./src/LICENSE $(PKG_BUILD_DIR)/
	$(CP) ./src/src $(PKG_BUILD_DIR)/
	mkdir -p $(PKG_BUILD_DIR)/vendor $(PKG_BUILD_DIR)/.cargo
	$(foreach c,$(POND_CRATES),$(call PondVendor,$(c))) true
	printf '[source.crates-io]\nreplace-with = "vendored"\n[source.vendored]\ndirectory = "vendor"\n' \
		> $(PKG_BUILD_DIR)/.cargo/config.toml
endef

define Package/airoha-pond/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/bin/airoha-pond $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/usr/bin
	$(LN) /usr/sbin/airoha-pond $(1)/usr/bin/pondctl
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/airoha-pond.init $(1)/etc/init.d/airoha-pond
endef

$(eval $(call RustBinPackage,airoha-pond))
$(eval $(call BuildPackage,airoha-pond))
