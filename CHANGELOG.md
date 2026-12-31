# 更新日志

## 20261231

第一个正式版本。

- 新增应用商店（基于 iStore）。EasyTier、HomeProxy、Lucky、PushBot 改为从商店安装。
- 升级固件时保留已安装的应用和数据，不用重装。取代只支持 honk 和 OpenClash 的“升级保留”。
- 在线升级默认保留设置和应用，只有发布说明明确要求重置时才清空。升级被中止时，页面会显示原因。
- OTA、系统概览、主题和 PON 相关软件包随固件源码维护，更新地址改为本仓库。
- 移除 honk、OpenClash 等不再使用的应用，只保留 XG2010G 的构建配置。
- 仓库自有软件包集中到 `package/netrivo/`，构建配置移到 `configs/xg2010g.config`。

此前的改动见 [naoki66/ImmortalWrt-for-Gemtek-brightspeed](https://github.com/naoki66/ImmortalWrt-for-Gemtek-brightspeed)。
