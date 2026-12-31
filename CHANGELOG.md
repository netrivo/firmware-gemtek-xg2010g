# 更新日志

## 20261231 第二版

- 页面适配从小屏手机到 4K 的各种屏幕。放不下的表格自动改为卡片，第三方应用的页面同样适用。
- 简洁菜单增加“应用商店”，“系统概览”改名为“硬件状态”，“ONU 状态”改名为“光猫状态”。
- 没有无线的设备不再显示空的“本机无线”卡片。
- 精简“未设置密码”提示和在线升级页面，删除主题中没有用到的文件。

## 20261231 第一版

第一个正式版本。

- 新增应用商店（基于 iStore）。EasyTier、HomeProxy、Lucky、PushBot 改为从商店安装。
- 升级固件时保留已安装的应用和数据，不用重装。取代只支持 honk 和 OpenClash 的“升级保留”。
- 在线升级默认保留设置和应用，只有发布说明明确要求重置时才清空。升级被中止时，页面会显示原因。
- OTA、系统概览、主题和 PON 相关软件包随固件源码维护，更新地址改为本仓库。
- 移除 honk、OpenClash 等不再使用的应用，只保留 XG2010G 的构建配置。
- 仓库自有软件包集中到 `package/netrivo/`，构建配置移到 `configs/xg2010g.config`。

此前的改动见 [naoki66/ImmortalWrt-for-Gemtek-brightspeed](https://github.com/naoki66/ImmortalWrt-for-Gemtek-brightspeed)。
