# firmware-gemtek-xg2010g

Gemtek XG2010G（XG(S)-PON 光猫路由一体机）专用的 ImmortalWrt 固件。

由 [netrivo](https://github.com/netrivo) 维护，基于 [naoki66/ImmortalWrt-for-Gemtek-brightspeed](https://github.com/naoki66/ImmortalWrt-for-Gemtek-brightspeed) 和 [ImmortalWrt](https://github.com/immortalwrt/immortalwrt)。`main` 是本项目的开发分支，`master` 保留原作者的代码。

> [!WARNING]
> 只适用于使用 OpenWrt U-Boot UBI 布局的 XG2010G，设备名为 `gemtek,xg2010g-ubi`。不能刷到 XR1710G 等其他设备，也不能直接从原厂分区布局升级。
>
> 查看设备名：`cat /tmp/sysinfo/board_name`

## 硬件

| 项目 | 规格 |
|------|------|
| SoC | Airoha AN7581 / EN7581 |
| 内存 | 1 GiB DDR4，自适应改装的 2 GiB |
| 闪存 | 512 MiB SPI-NAND |
| 以太网 | 2×10G + 1×2.5G + 1G 交换端口 |
| 光接入 | EN7572 xPON |
| 无线 | 无 |
| 引导 | [netrivo/uboot-an758x](https://github.com/netrivo/uboot-an758x) |

## 默认设置

管理地址 `http://192.168.1.1`，用户名 `root`，无密码。首次登录后请立即设置密码。

## 系统与应用

- **系统**：编进固件，随 OTA 更新。包括光猫配置、PON 状态、OTA、系统概览、防火墙、UPnP、网页终端和应用商店。
- **应用**：从应用商店安装，不编进固件。商店基于 [iStore](https://github.com/linkease/istore)，除 iStore 自己的应用外，还有 EasyTier、HomeProxy、Lucky 和 PushBot。改动和添加应用的方法见 [package/netrivo/store/NOTICE.netrivo.md](package/netrivo/store/NOTICE.netrivo.md)。

> [!WARNING]
> 目前升级固件后，从商店安装的应用需要重新安装。升级前请备份配置。

## 构建

需要 Debian 或 Ubuntu（AMD64）。依赖见 [OpenWrt 文档](https://openwrt.org/docs/guide-developer/build-system/install-buildsystem)。

```bash
git clone https://github.com/netrivo/firmware-gemtek-xg2010g.git
cd firmware-gemtek-xg2010g
./scripts/feeds update -a
./scripts/feeds install -a
bash scripts/fix-stale-golang-host.sh
bash scripts/prepare-firmware-config.sh configs/xg2010g.config .config
make defconfig
bash scripts/check-selected-packages.sh configs/xg2010g.config .config
bash scripts/set-build-version.sh .config
make -j$(nproc) world 2>&1 | tee build.log
```

也可以在 GitHub Actions 中运行 `Build Firmware`。 工具和编译器会缓存，源码或相关配置变化时自动重新编译；取消勾选 `use_cache` 可完全从头编译。

## 刷写

- 从同布局的系统升级：LuCI「系统 → 备份/升级」，选择 `*-gemtek_xg2010g-ubi-squashfs-sysupgrade.itb`。
- 首次刷写：先用串口确认启动状态，并备份原厂 NAND 的全部分区。

## 致谢与许可证

感谢 [naoki66](https://github.com/naoki66)、[pbs05](https://github.com/pbs05)、[ImmortalWrt](https://github.com/immortalwrt)、[OpenWrt](https://github.com/openwrt)、[linkease](https://github.com/linkease) 和 [sirpdboy](https://github.com/sirpdboy)。

[GPL-2.0-only](https://spdx.org/licenses/GPL-2.0-only.html)，继承自 ImmortalWrt。各软件包以自己的许可证为准。
