# firmware-gemtek-xg2010g

Gemtek XG2010G（XG(S)-PON 光猫路由一体机）专用的 ImmortalWrt 固件。

由 [netrivo](https://github.com/netrivo) 维护，基于 [naoki66/ImmortalWrt-for-Gemtek-brightspeed](https://github.com/naoki66/ImmortalWrt-for-Gemtek-brightspeed) 和 [ImmortalWrt](https://github.com/immortalwrt/immortalwrt)。所基于的上游版本记录在 [UPSTREAM](UPSTREAM)。

> [!NOTE]
> 项目处于早期阶段：升级功能已在虚拟机中测试，但固件尚未在真机上验证。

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

> [!NOTE]
> EasyTier、HomeProxy、Lucky 和 PushBot 的安装包尚未发布，暂时不能从商店安装。

升级固件时，已安装的应用和它们的数据会保留，不用重新安装，前提是升级时选择保留配置。原理和限制见 [package/netrivo/apps/README.md](package/netrivo/apps/README.md)。

> [!NOTE]
> 从没有这个功能的固件升级上来时，应用需要重新安装一次。

## 目录

| 路径 | 内容 |
|------|------|
| `configs/xg2010g.config` | 固件配置：编进哪些软件包 |
| `package/netrivo/` | 本项目的系统功能：光猫（`onu`、`pon`）、升级保留应用（`apps`）、`ota`、`overview`、`store`、`theme` |
| `feeds.conf.default` | 外部软件源，每个都固定到具体提交 |
| `patches/feeds/` | 对外部软件源的补丁，编译时自动应用 |
| `docs/releases/` | 每个版本的发布说明 |
| `UPSTREAM` | 所基于的上游版本 |

其余目录来自 ImmortalWrt。商店应用各有独立仓库：[EasyTier](https://github.com/netrivo/luci-app-easytier)、[HomeProxy](https://github.com/netrivo/luci-app-homeproxy)、[Lucky](https://github.com/netrivo/luci-app-lucky)、[PushBot](https://github.com/netrivo/luci-app-pushbot)。

## 构建

### GitHub Actions

在 Actions 页面运行 `Build Firmware`。默认只编译，不发布；固件在该次运行的 Artifacts 中，保留 30 天。

| 选项 | 作用 |
|------|------|
| `release_type` | `none` 只编译，`release` 发布正式版，`prerelease` 发布预览版 |
| `publish_apps` | 发布商店应用的安装包，需要先设置密钥 `APPS_SIGNING_KEY` |
| `use_cache` | 复用编译好的工具和编译器，相关源码或配置变化时自动重新编译。正式发布时建议取消勾选 |

从头编译约需 2.5 小时，使用缓存约 1.5 小时。

发布说明在 [docs/releases/](docs/releases/)，每个版本一个文件，文件名就是版本号，发布前先写好并提交。固件版本为 `v1.1.0.261231143000`（最后是编译时间，年份取后两位）。

发布时会自动在发布说明中写入 `ota: config-epoch=N`，表示哪些旧配置仍然可用。N 来自 `package/netrivo/ota/root/etc/netrivo-ota-config-epoch`，只有新固件无法使用旧配置时才增大它：在线升级会因此默认清空用户的设置和应用。

### 本地

需要 Debian 或 Ubuntu（AMD64），用普通用户编译，不要用 root。依赖见 [OpenWrt 文档](https://openwrt.org/docs/guide-developer/build-system/install-buildsystem)。

```bash
git clone https://github.com/netrivo/firmware-gemtek-xg2010g.git
cd firmware-gemtek-xg2010g
./scripts/feeds update -a
./scripts/feeds install -a
bash scripts/fix-stale-golang-host.sh
bash scripts/fetch-prebuilt-llvm.sh
bash scripts/prepare-firmware-config.sh configs/xg2010g.config .config
make defconfig
bash scripts/set-build-version.sh .config
bash scripts/check-selected-packages.sh configs/xg2010g.config .config
make -j$(nproc) world 2>&1 | tee build.log
```

固件生成在 `bin/targets/airoha/an7581/`。

## 刷写

- 从同布局的系统升级：LuCI「系统 → 备份/升级」，选择 `netrivo-xg2010g-*.itb`。
- 首次刷写：先用串口确认启动状态，并备份原厂 NAND 的全部分区。

## 致谢与许可证

感谢 [naoki66](https://github.com/naoki66)、[pbs05](https://github.com/pbs05)、[ImmortalWrt](https://github.com/immortalwrt)、[OpenWrt](https://github.com/openwrt)、[linkease](https://github.com/linkease) 和 [sirpdboy](https://github.com/sirpdboy)。

[GPL-2.0-only](https://spdx.org/licenses/GPL-2.0-only.html)，继承自 ImmortalWrt。各软件包以自己的许可证为准。
