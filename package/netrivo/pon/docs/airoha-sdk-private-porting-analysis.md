# Airoha SDK `private/` 移植价值分析报告

- **分析对象**：`D:/GitData/airoha_sdk/private/`（共 **38** 个子目录）
- **移植目标**：本仓库 `openwrt-pon-drivers-enhanced` —— Airoha AN7581/AN7583 的开源 OpenWrt PON 驱动（`airoha-xpon` MAC 驱动 + `airoha-pon-frontends` 光前端，约 12.5k 行）
- **分析日期**：2026-10-13 / 2026-10-14
- **方法**：先做全量结构与规模测绘，再对与 PON 相关的目录精读源码；所有结论均附 `文件:行号` 证据，无法确证的一律标注「待真机验证」。
- **修订说明**：分析过程中有 4 处初判被交叉核验推翻并已更正，均已实测确认并就地标注：
  1. `smuxctl` 不是 SerDes 复用控制器（§3.4）；
  2. `private/hsgmii_lan/serdes.c` **确有** SerDes 通道控制源码，但属 HSGMII LAN 侧而非 PON 光路 PMA（§5.11）；
  3. `HW_NAT_QOS_TRTCM_RATE (0x0f)` 是空实现陷阱，且 PPE 与 QDMA 是**两个不相通的 QoS 平面**（§5.1.1）；
  4. PON 上行整形点在 **WAN QDMA `EGRESS_TRTCM` per channel**，而非 `INGRESS_TRTCM`（§5.1.2）。

---

## 0. 结论摘要

### 0.1 一句话结论

`private/` 中**没有任何一个目录可以被整体移植**（全部绑定 BSP 头、`ecnt_hook`、厂商闭源库或芯片专属条件编译）。真正的价值在于**三件事**：

1. **行为规范（差距清单）**——厂商在 MAC/PHY 层做了、而本工程尚未实现的功能（在线判定时序、GPON 整形、EPON 逐 LLID FEC、省电、光模块 DDM、rogue ONU 处置等）。
2. **寄存器与校准数据表**——如 `xgpon_mac_reg_c_header.h`（7690 行）、`en7581_reg.h`（3201 行）、`en7583_reg.h`（975 行）、`en7572.h`（224 行）、`xsi_reg_7581/7583.h`。
3. **用户态↔内核 ABI 定义**——`install_bsp/global_inc_install/xpon/public/*.h`（合计 10978 行）。

### 0.2 优先级总表

| 优先级 | 目录 | 移植形态 | 一句话理由 |
|---|---|---|---|
| **P0** | `xpon_10g` | 行为参考 + 寄存器表 | OMCI 在线判定时序、GEM 恢复、GPON 整形、rogue ONU 处置，全部是本工程缺口 |
| **P0** | `install_bsp` / `install_bsp_exclusive` | 头文件 ABI 参考 | 用户态 ioctl 号与结构体的唯一权威定义 |
| **P0** | `hsgmii_lan` / `ae_wan` | 寄存器表 + SerDes 语义 | SerDes 通道/速率/SFP 在位判定（HSGMII LAN 侧） |
| **P1** | `xpon_phy_10g` | 初始化序列 + BIST/FIR 参考 | 校验本工程所用主线 PCS 的分支与寄存器语义 |
| **P1** | `lddla` | 寄存器表 + 校准流程 | EN7572 光前端的权威寄存器/校准参考；**固件版本存疑** |
| **P1** | `qdma` | 寄存器定义 | GPON TRTCM / EPON DBA 的实际落点（不在 XPON MAC 内） |
| **P1** | `xpon_igmp` / `gpon_igmp` | 行为参考 | 本工程已暴露配置项但未实现行为（限速/动态 ACL/组播 VLAN） |
| **P1** | `legacy_api` | 行为参考 | 运营商级 LED 模型（本工程仅 174 行） |
| **P2** | `xpon_1g`、`xpon_map`、`pon_vlan`、`pon_mac_filter`、`vlantag`、`hw_nat`、`fe`、`compileoption_lib`、`npu`、`airoha_network`、`tcci` | 选择性参考 | 局部机制或工具 |
| **不考虑** | `hwnat_7510`、`ecnt_wl_e2p_chk`、`ifc`、`service_manager`、`tcphy`、`tc3162l2hp2h`、`ether`、`lro`、`tso`、`tr471_open` 等 | ✗ | 老芯片、闭源二进制、或与 PON 无耦合 |

### 0.3 分级统计

| 评级 | 含义 | 目录数 |
|---|---|---|
| ★★★ | 高价值，可直接挖数据/行为 | 5 |
| ★★ | 中价值，需适配或仅局部参考 | 13 |
| ★ | 低价值，边缘参考 | 13 |
| ✗ | 不可移植 | 7 |

> ★★★ 五个：`xpon_10g`、`xpon_phy_10g`、`lddla`、`install_bsp`、`pon_mac_filter`（另 `install_bsp_exclusive/inc/hwnat_ioctl.h` 为 ★★★ 级单项）。

---

## 1. 评级判据

| 维度 | 说明 |
|---|---|
| **层次归属** | 属 MAC/PHY 硬件层（可进内核驱动）还是应用/OMCI 层（应由用户态承载） |
| **闭源依赖** | 是否依赖 `libapi_*`、`ecnt_hook_*`、`.o`/`.bin` 二进制；依赖越重越不可移植 |
| **芯片相关性** | 是否面向 AN7581/AN7583；EN7521/EN7523/MT7520/TC3162 等老芯片的实现无直接价值 |
| **证据强度** | 结论是否有 `文件:行号` 支撑 |

评级：**★★★** 可直接借鉴（数据/行为/寄存器）｜**★★** 需适配或局部参考｜**★** 边缘参考｜**✗** 不可移植。

---

## 2. A 组 · PON 核心驱动

### 2.1 `xpon_10g` — 10G XPON MAC/PLOAM 驱动 ★★★

**规模**：90 文件 / 3.3 MB，`src` + `inc` + `customer/fh`，主体约 36.4k 行（不含头文件寄存器表）。

**构成**：`gpon/`（`gpon_dev.c` 3986、`gpon_proc.c` 1744、`gpon_dvt.c` 1820、`gpon_ploam.c` 1520）、`epon/`（`epon_debug.c` 2110、`epon_mpcp.c` 1434）、`xmcs/`（`xmcs_if.c` 2656、`xmcs_gpon.c` 1415、`xmcs_phy.c` 604）、`pwan/`、`ic/AN7581.c`（2132）、`ic/EN7580.c`（1630）。

**不可整体移植的原因**（硬证据）：

- `xpon_10g/Makefile:5-13` —— 构建依赖 `$(OPENWRT_BUILD_ROOT)/BSP/xpon_bsp/xpon_dir.mak`，头文件路径含 `XPON_BSP_ECNT_HOOK_DIR`。
- `omci_oam_monitor.c:240` 调用 `ra_sw_nat_hook_clean_table()`（`hw_nat` 的函数指针 hook）。
- `gpon_qos.c`（含于 `xpon_1g`）与 `epon_ioctl.c` 大量调用 `QDMA_API_*`。
- 巨量 `TCSUPPORT_CPU_*` 条件编译：`grep -rl "TCSUPPORT_CPU_EN7581\|TCSUPPORT_CPU_AN7581"` 命中 **95 个文件**。

**值得移植的具体点**（按价值排序）：

| # | 移植点 | 位置 | 本工程现状 | 价值 |
|---|---|---|---|---|
| 1 | **OMCI/OAM 流量监视 → 在线判定与 offload 时序** | `src/omci_oam_monitor.c:60,139-159,201-265,286-344` | `airoha-xpon-omci.c` 仅 252 行，纯 OMCI PDU 收发通道，**无在线判定** | ★★★ 解决「注册成功但无流量」的经典故障 |
| 2 | **GEM 端口恢复（OMCI 删除后重建）** | `src/gpon/gpon_recovery.c:73,95,122,139,166,193,251,281`（`gpon_exec_gem_recover`） | 本工程仅有 `no_ready_recovery_count`（PMA 重试），**概念不同** | ★★★ |
| 3 | **Rogue ONU 处置** | `src/xpondrv.c:605-657`（`xpon_phy_start_rogue_handle` / `xpon_phy_rongue_onu_handle`） | `grep -rin rogue` 全工程 **0 命中** | ★★★ |
| 4 | **GPON 上游 TRTCM 整形 / DBA 上报** | 见 `xpon_1g/src/gpon/gpon_qos.c:122-180`（`gpon_qos_init` → `qdma_set_gpon_trtcm_params`） | 本工程 T-CONT 寄存器已定义（`airoha-xpon-regs.h:335-345`）但**无 TRTCM** | ★★★ |
| 5 | **逐 LLID TX FEC + 三重搅动 + DPoE** | `src/ic/AN7581.c:495,542,695,807,924,952` | `grep -rin "churn\|dpoe"` 全工程 **0 命中**；`airoha-xpon-epon.c` 无逐 LLID FEC | ★★★ EPON/DVoE 运营场景 |
| 6 | **光模块与 FEC 管理** | `src/xmcs/xmcs_phy.c:81,111,143,175,215,275,351,385,448,499,527` | 前端有 DDM（`airoha-en7572.c`），MAC 层无 FEC 计数器/收发器配置 | ★★ |
| 7 | **EPON 省电 + ToD/1PPS** | `src/epon/epon_isr.c:429,464,488,511,280,303,326`；编译开关 `Makefile:35 -D TCSUPPORT_EPON_POWERSAVING` | `grep power_sav` 全工程 **0 命中** | ★★ |
| 8 | **AES 密钥轮换状态机（TK1–TK5）** | `src/gpon/gpon_security.c:381,420,448,482,511,539,568` | `airoha-xpon-crypto.c` 已有 CMAC/ECB 与密钥加载（414 行），缺完整轮换定时器 | ★★ |
| 9 | **诊断/统计 proc 接口** | `src/gpon/gpon_proc.c`（1744 行）、`src/epon/epon_debug.c`（2110 行） | 本工程走 netlink + `diagnostics.c`（702 行） | ★ |
| 10 | **寄存器表** | `inc/gpon/xgpon_mac_reg_c_header.h`（**7690 行**）、`inc/epon/xepon_mac_c_header_en7581.h`（**10957 行**） | `airoha-xpon-regs.h` 仅 326 个 `#define` | ★★★ 参考源 |

**结论**：作为**行为规范与位域字典**使用，不引入其代码。

---

### 2.2 `xpon_1g` — 1G XPON MAC/PLOAM 驱动 ★★

**规模**：87 文件 / 2.2 MB，约 36.0k 行。`gpon_dev.c` 3616、`xpondrv.c` 4523、`epon_main.c` 2942、`xmcs_if.c` 2536。

**有价值的（对 AN7581 的 GPON/EPON-1G 路径仍有参考意义）**：

| 移植点 | 位置 | 说明 |
|---|---|---|
| GPON `Sleep_Allow` 省电消息 | `src/gpon/gpon_ploam.c:1226`（`ploam_recv_Sleep_Allow`）、`:295`（`ploam_send_sleep_request_msg`） | 省电模式下行控制消息，本工程 GPON 路径未覆盖 |
| 光纤插拔 uevent | `src/gpon/gpon_hotplug.c:37-131` | 通过 netlink 广播 `SUBSYSTEM=fiber ACTION=insert/pull`，与前端 link 上报可互补 |
| 电源管理（sleep_count 寄存器） | `src/gpon/gpon_power_management.c:190-220` | `SLEEP_CNT` / `SLEEP_GLB_CFG` 寄存器操作 |
| QDMA TRTCM 整形 | `src/gpon/gpon_qos.c:122-246` | P0 项 #4 的实现细节 |
| 用户态 OMCI 样例 | `src/sample/omci.c`（360 行） | `AF_PACKET` 收发 OMCI 的最小示例，可作文档 |
| 1G GPON PLOAM 全集 | `src/gpon/gpon_ploam.c`（1306 行，含 PEE/PST/CPL/REI/BER/Popup/Ranging adjust） | 本工程 GPON 缺保护倒换与 BER 监控 |

**缺价值的部分**：`inc/epon/epon_mac_reg_c_header_en7521.h`、`..._mt7520.h`、`src/gpon/gpon_omcis.c`（**仅 7 行空文件**）、`src/xmcs/xmcs_amd.c`（**仅 7 行**）——老芯片或空壳。

---

## 3. B 组 · PON PHY / 光模块 / SerDes

### 3.1 `xpon_phy_10g` — 10G PON PMA/SerDes 驱动 ★★★

**规模**：32 文件 / 2.6 MB，**约 58.0k 行**。芯片实现：`en7580.c` 9076、`en7581.c` 8838、`en7583.c` 7727、`a60972.c` 9428；公共层：`phy.c` 2460、`i2c.c` 2908、`phy_init.c` 1244、`phy_tx.c` 333。

**与目标工程的关系（已核实）**：本工程**不直接使用**该驱动。`airoha-xpon-private.h:11` 引入 `#include <linux/pcs/pcs-airoha.h>`，PHY 访问统一走 `airoha_pon_phy_read()/write()`，由内核主线式 PCS 驱动（`D:/GitData/immortalwrt_pon/target/linux/airoha/patches-6.18/608-net-pcs-airoha-add-AN7581-PON-line-modes.patch`）承载。因此本目录是**权威对照源**，而非移植对象。

**具体价值**：

| 移植点 | 位置 | 价值 |
|---|---|---|
| AN7583 双模式 PHY 初始化序列 | `src/en7583.c:93-109`（`an7583_gepon_phy_dev_init` / `an7583_xgpon_phy_dev_init`） | ★★★ 校验本工程 AN7583 分支的依据 |
| 寄存器表 | `inc/en7581_reg.h`（3201）、`inc/en7583_reg.h`（975）、`inc/en7580_reg.h`（1843） | ★★★ 位域字典 |
| PMA FIR 调优 | `src/en7583.c:83-84`（`set_pma_fir`/`get_pma_fir`） | ★★ 主线未提供 |
| RX/TX BIST 自检 | `src/en7583.c:71-74`、`src/en7581.c:78-81`（`t2r_rx_bist_check`、`normal_rx_bist_check`、`xpon_rx_bist_recheck_result`） | ★★ 产测/排障能力，主线缺失 |
| PHY 事件轮询与 ISR | `src/en7583.c:99-101`（`*_phy_isr` / `_phy_event_poll` / `_phy_dbg`） | ★★ |
| I2C 子层 + 结构体 | `src/i2c.c`（2908）、`inc/i2c.h`（584）、`inc/phy_types.h` | ★★★ 纯 I2C 与数据结构，可参考 |

**⚠️ 重要提示（两处已实测）**：

1. **本驱动在 AN7583 上未参与编译**：`xpon_phy_10g/Makefile` 中 AN7583 无 PMA 源文件命中，即 `en7583.c` / `en7581_pma.c` 不在编译列表内。**阅读 `en7583.c` 时必须记住它未被实际编译**（唯一可靠的 AN7583 PMA 线索是 `src/en7583.c:93-109` 的函数签名）。
2. **AN7583/EN7581 的 PON PMA 实际源码在 `private/` 之外**：
   - AN7583 → `linux/arch/arm64/mach-econet/bbu_sgmii/an7583/air_xpon_xsgmii.c`（4030 行，`bbu_sgmii/Makefile:2` 确认编译）
   - EN7581 → `linux/arch/arm64/mach-econet/sgmii/air_xpon_xsgmii.c`（5053 行，`sgmii/Makefile:2` 确认编译）
   - 模拟 PMA 偏移表 → `linux/arch/.../sgmii/sgmii_reg_pon.h`（详见 R7–R9）

**结论**：本目录应作为「**校验源**」使用——用来验证本工程所依赖的主线 PCS 驱动的分支覆盖与寄存器语义是否与厂商一致，**不要**尝试用它替换主线 PCS。

**固件**：本目录另含 `A60993` 光前端固件副本（与 `lddla` 同）。见 §3.2。

---

### 3.2 `lddla` — EN7572 光前端 I2C 驱动 + MD32 固件 ★★★

**规模**：`en7572_cmd.c` 2072、`en7572_init.c` 590、`en7572.h` 224、`en7572_i2c.c` 60、`i2c.h` 21、`lddla_types.h` 95；固件 `lddla/A60993.elf.dm`（56 B）、`A60993.elf.pm`（15800 B）。

**与本工程的关系**：本工程 `airoha-pon-frontends/src/airoha-en7572.c`（1047 行）是 GPL 重写的等价物，职责相同（加载 BOB 表 + MD32 固件、AW 阈值、TX DDMI、诊断、下发 link config、TX enable）。因此本目录是**最直接的对照源**。

**值得移植/核对**：

| 项 | 位置 | 说明 |
|---|---|---|
| EN7572 寄存器定义 | `en7572.h`（224 行） | 与本工程 `airoha-en7572.c:128-140` 的 `en7572_bob_u8/u16` 逐项核对 |
| 校准数据与 LUT | `en7572_cmd.c:798,811,833,852,891,933`（`showCalData`/`showA0A2Table`/`showApcErcLut`/`bob_info`/`bosa_info`/`TRX_cal_info`） | ★★★ 生产校准流程参考；本工程 BOB 表来自 nvmem |
| DDMI 换算 | `en7572_cmd.c:350,364,378,389,265,326`（`ddmi_tx/ddmi_rx/intlog2/intlog10`） | ★★ 数值换算helper |
| Flash 校准数据读取 | `en7572_init.c:186`（`Read_Data_From_Flash`）、`:132`（`Write_Vend_data`） | ★★ 校准数据布局 |
| **自适应 PON 模式** | `en7572_init.c:35`（`adaptive_pon_mode_handler`，`work_struct`） | ★★ 由光模块反推 PON 模式，本工程 mode 判定可参考 |
| MD32 固件下发 | `en7572_init.c:52`（`Write_data_MD32`） | ★★ |

**⚠️ 固件版本不一致（实测，待真机核对）**：

| 文件 | SDK `private/lddla/lddla/` | 本工程 `airoha-pon-frontends/firmware/` | MD5（SDK / 本工程） |
|---|---|---|---|
| `A60993.elf.dm` | 56 B | 60 B | `52cc13a4…` / `345d4076…` |
| `A60993.elf.pm` | 15800 B | 14808 B（**少 992 B**） | `6f2b4566…` / `16df76ed…` |

两处同名固件并非同一次构建产物。**需真机确认哪一版与 EN7572 硅片匹配**，不可盲目替换（更换固件可能改变激光器保护与 DDM 标定行为）。

**I2C 适配层**：`en7572_i2c.c:26,44`（`lddla_I2C_read/write`）为薄封装，实际调用外部 `SIF_X_Read/Write`（`en7572_i2c.c:19-21`，来自 `xpon_phy_10g`）——移植时需替换为本工程 I2C 客户端。

---

### 3.3 `wan_detect` — WAN 链路状态检测 ★★

**规模**：`air_en8811h_api.c` 1187、`wan_detect_main.c` 392、`air_en8811h.h` 186、`air_en8811h_api.h` 183。

**职责**：轮询/监控 **WAN 口链路状态**并通过 netlink 上报用户态。

**关键证据**：
- `wan_detect_main.c:171`（`ewanLinkSt_monitor`）、`:207`（`ponLinkSt_monitor`）——双通道监控（以太 WAN / PON）。
- `wan_detect_main.c:128`（`send_to_user`）、`:150`（`init_netlink`）——上报机制。
- `wan_detect_main.c:166` 声明 `set_serdes(...)`，即链路监控会触发 SerDes 切换。
- `air_en8811h.h:7-9`：`EN8811H_PHY_ID = 0x03a2a411`，**EN8811H 是 Airoha 的 2.5G 以太网 PHY**（`EN8811H_MD32_DM "EthMD32.dm.bin"`），**不是 PON 光模块驱动**。

**结论**：`wan_detect_main.c` 的「PON 链路状态轮询 + netlink 上报」模型与本工程 link 事件上报可互为参照（★★）；`air_en8811h_api.c` 仅在需要 **2.5G 电口 WAN** 时才相关，对 PON 光路无价值。

---

### 3.4 `smuxctl` — SerDes/多 WAN 复用用户态工具 ★

**规模**：单文件 `smuxctl.c`（418 行）。

**职责**：命令行工具，通过 `ioctl(fd, SIOCSIFSMUX = 0x89C0, &ifr)`（`smuxctl.c:27`、`:407`）向内核下发「PPP/IPOE/bridge + PVC + VLAN 模式 + VID/PBIT」绑定；`:139-162` 为 Usage 文本（含 `addmvlan`/`setdscpdown` 等）。

**结论**：**本身不含寄存器编程**，只是 ABI 的调用方。仅作「多 WAN 接入命名与 VLAN 绑定语义」的参考（★）。真正的 SerDes 复用控制见 §3.5 与 §6.3。

---

### 3.5 `tcphy` — 以太网 PHY / 交换芯片库 ★

**规模**：34 文件 / 7.1 MB，**约 190.9k 行**（`tcetherphy.c` 21433、`tcetherphy_7581.c` 13771、`tcetherphy_7523*.c` 各约 11.8k、`mtkswitch_api_krl.c` 7262）。

**职责**：`ether/en7512/en7512` 的**电口 PHY** 与 Realtek 交换芯片（RTL8372N/8373）驱动，按芯片代次分文件（7512/7516/7523/7528/7552/7580/7581，含 0R/5R、discrete/tradition TXMR 变体）+ `tcswitch.c` 交换控制 + `tcconsole.c` 调试台。

**与本工程的关系**：面向**铜缆 LAN 侧电口**，与 PON 光路无耦合。`tcetherphy_7581.c:544-556`（`ePhyInit`、`tcPhyReadReg/WriteReg/ReadLReg` 等）提供 7581 电口 PHY 的寄存器访问原语，仅在本工程需要调试 LAN 电口时才有边缘价值。

**⚠️ 与 `ethcmd` 的重叠（交叉核验）**：`tcphy/mtkswitch_api.h` 与 `tcphy/tcswitch.c`，以及 `ethcmd/mtkswitch_api.c`、`ethcmd/ether.c`，在本 SDK 内**共享同一套 `mtkswitch_api` / `tcswitch` 接口**。二者应合并视为「以太网交换/PHY 调试层」，不必分别评估。

**结论**：★（边缘参考）；绝大部分内容（尤其 RTL837x DAL 与 7523/7528/7516 的板级 TXMR 标定表）与本工程无关。

---

## 4. C 组 · PON 业务与转发

> **本组共同特征（已核实）**：7 个目录中**无一条直接 MAC 寄存器操作**（`writel/readl` 命中 0），硬件加速全部通过函数指针 hook / `ecnt_hook` 派发到外部模块。因此它们的价值是**业务行为的规范**，而非可直接搬进内核的代码。

### 4.1 `xpon_igmp` — PON 侧 IGMP/MLD 代理（10G 版）★★

**规模**：`xpon_igmp_core.c` **5128**、`xpon_igmp_itf.c` **4203**、`xpon_igmp_hw.c` 1898、`xpon_igmp_core.h` 663 —— 合计约 12.0k 行。

**与本工程的差距（这是本组最高价值点）**：
本工程 `airoha-xpon-igmp.c`（1230 行）已实现 IGMPv2/v3 + MLDv1/v2 状态机、硬件端口掩码下发、白名单。但：

| 能力 | 厂商实现 | 本工程现状（已核实） |
|---|---|---|
| 组播带宽限速 | `itf.c:2225,2246,2249,2253`（`GET_MAXRATE`/`GET_MAXBANDWIDTH`/`GET_BWENFORCEMENT`/`GET_COUNTER_CURRENT_MCAST_BW`） | 仅**声明**结构体字段：`airoha-xpon-igmp.h:117`（`max_bw`）、`:137`（`curr_mcast_bw`）、`:139`（`bw_exceeded_cnt`）—— `.c` 中**无任何实现/引用** |
| 动态 ACL 白名单 | `core.c:62,1463,1503,1554,1593`（`dynamic_acl_ctr`、`upstream_dynamic_acl_ctr_igmpv2/v3/mldv1/v2`） | 有 `igmp_whitelist_allows()`（`igmp.c:961`），但无动态 ACL 语义 |
| Preview（预览） | `core.c:1358,1371,1401`、`xPON_DynPreview_t` | 有 `preview_timer`/`preview_time`/`preview_repeat`（`igmp.h:101-104`）但计数逻辑未接限速 |
| 组播 VLAN 1-to-N 翻译 | 见 4.4 `pon_vlan` 与 `itf.c` 的 UP/DOWN TCI 配置 | 有 `mvlan[16]` 结构（`igmp.h:144-175`）与 netlink 读写（`igmp.c:1011,1023`），但**无翻译行为** |
| 快速离开 / 上行 TCI | `itf.c:2207,2210,2213,2216` | 需核对 |

**结论**：★★★ 作为**行为规格书**——本工程 README 已把这些列为缺口，此目录可提供精确的语义（限速单位、ACL 匹配顺序、preview 计数与重放间隔）。

### 4.2 `gpon_igmp` — PON 侧 IGMP/MLD 代理（GPON 版）★★

**规模**：`xpon_igmp_core.c` 5133、`xpon_igmp_itf.c` 4418、`xpon_igmp_core.h` 576。

与 4.1 高度同源，差异集中在 GEM port / ANI 标识的处理。**需与 `xpon_igmp` 二选一精读**（建议先读本目录的 `gpon` 版，因为本工程 GPON 路径的 GEM 语义更接近）。

### 4.3 `xpon_map` — GEM/LLID ↔ 通道/接口映射 ★★

**规模**：`mapping.c` **2835**、`xpon_mapping.c` **2073**、`mapping.h` 414、`xpon_mapping.h` 87。

**机制（已核实）**：维护「GEM port / LLID → 用户端口 → 队列」的多级映射规则表，并在收包路径上按 `skb->gem_port` 反查规则：

- `xpon_mapping.c:646,700` —— 构造 `pktInfo.gemPort = skb->gem_port`。
- `xpon_mapping.c:842-843` —— 打标 `skb->gem_port = gemport_rule_p->gemPort;` 后 `findQueueMappingRule(...)`。

**结论**：★★ 属应用/OMCI 层映射逻辑。对本工程的价值在于**映射表的字段与失效重学语义**（GEM 重建时如何同步更新映射），可支撑 P0 项 #2（GEM 恢复）。

### 4.4 `pon_vlan` — PON VLAN 与 ANI map ★★

**规模**：`pon_vlan.c` **7235**、`pon_vlan_filter.c` 1082、`pon_vlan_ani_map.c` 424、`pon_vlan.h` 316。

**机制**：ANI map（Access Network Interface ↔ 用户侧端口映射）+ VLAN 过滤/翻译（含组播 VLAN 1-to-N）。对外接口由闭源头 `install_bsp/.../xpon/public/lib_pon_vlan.h`（**1605 行**）定义。

**结论**：★★ 本工程把 VLAN 交给 OpenWrt 用户态，故代码层面无需移植；但 **`lib_pon_vlan.h` + `xpon_pon_vlan_public.h`（351 行）** 是理解运营商 VLAN 语义的最佳文档（组播 VLAN、ANI 映射规则）。

### 4.5 `pon_mac_filter` — PON MAC 地址过滤 ★★

**规模**：`pon_mac_filter.c` 1073、`pon_mac_filter.h` 71（本组最「纯」的实现）。

**结论**：★★★（本组内最高）——不依赖闭源、逻辑自包含，可作为「PON 口 MAC 白名单/黑名单过滤」的移植蓝本。

### 4.6 `vlantag` — VLAN tag 控制 ★★

**规模**：`vlan_tag_ct.c` 1393、`vlan_tag_ct.h` 57。

**结论**：★★ 属接口/业务层，价值低于 4.4/4.5。

### 4.7 `ifc` — 智能流分类（InterFlow Classifier）✗

**规模**：`ifc_gen.c` 860（唯一源码）、`ifc_glb.h` 773、`ifc_tcam.h` 596、`ifc_dev.h` 484、`ifc_api.h` 81。

**关键证据**：`ifc/Makefile` 显示核心对象为闭源二进制 **`ifc_tcam.o` / `ifc_util.o` / `ifc_api.o` / `ifc_dev.o`**，仅有 `ifc_gen.c` 提供源码。

**结论**：✗ **不可移植**（TCAM 分类引擎的关键逻辑不开放）。`ifc_glb.h`/`ifc_tcam.h` 仅可作数据模型参考。

---

## 5. D 组 · 数据通路与 offload

### 5.0 本组总判（已核实）

**不存在「可直接移植的独立内核模块」**：PON 数据平面加速必须 `fe` + `hw_nat` + `qdma` + `ether` **整链**移植，且这四者中闭源/条件编译密度最高。本组价值集中在**寄存器定义与 skb 私有字段契约**——它们是理解「厂商 PON 转发如何工作」的钥匙。

### 5.1 `qdma` — 队列 DMA（PON 数据通路实际落点）★★

> **⚠️ 本节经交叉核验有两处重要修正（详见 §5.1.1）**：① QDMA 的 TRTCM/DBA **实现体不在本 SDK 内**（闭源），本目录只提供寄存器头文件；② `HW_NAT_QOS_TRTCM_RATE(0x0f)` 是**空实现陷阱**，不可按此号下发。

**规模**：71 文件 / 4.2 MB，**约 106.6k 行**（`qdma_lan/` 与 `qdma_wan/` 各一套，文件同名）。

**关键发现——GPON 整形与 EPON DBA 在此，不在 XPON MAC**：

- `qdma/qdma_wan/qdma_reg_7583.h:223-226,296-299,344,351-354`：
  - `QDMA_CSR_INGRESS_TRTCM_CFG(base) (base+0x0070)`
  - `QDMA_CSR_EGRESS_TRTCM_CFG(base) (base+0x1010)`
  - **`QDMA_CSR_EPON_DBA_MODE_CFG(base) (base+0x1120)`**
  - `QDMA_CSR_SLA_TRTCM_CFG(base) (base+0x1150)`
- `qdma/qdma_wan/qdma_reg_7583.h:954-964`：`TRTCM_CFG/PARAM_CFG/DATA_LO/DATA_HI`、`TRTCM_EN_SHIFT(31)`、`TRTCM_MODE_SHIFT(30)`。
- `qdma/qdma_wan/qdma_reg_7516.h:414-415`：`INT_STATUS_EPON_MAC (1<<17)`、`INT_STATUS_GPON_MAC (1<<16)`；`:555-556` 对应 `INT_MASK_*`。
- `qdma/qdma_wan/qdma_bmgr.h:305`：`unchar gponTrtcmScale;`
- `qdma/qdma_wan/qdma_dev_7581.h:1015,1033`：`uint gem_port_id:16`；`:1105,1123`：`uint32 sp_tag:16`；`:1243,1250`：`txMsg->pTxMsgW0->gem_port_id = gem&0xffff`；`:1447`：`*pValue = pRxMsg->rxMsgW0.raw.sp_tag`。

**ioctl 命令号（权威定义在 `install_bsp_exclusive/inc/hwnat_ioctl.h`，已核实）**：

| 宏 | 值 | 行 |
|---|---|---|
| `HW_NAT_QOS_TRTCM_RATE` | `0x0f` | `:30` |
| `HW_NAT_TRAFFIC_QOS_FLOW_RATE` | `0x12` | `:33` |
| `HW_NAT_WAN_RATELIMIT` | `0x15` | `:36` |
| `PPE_COMMAND_TRTCM` | `0x2a` | `:57` |

（另有 `PPE_COMMAND_METER 0x29`、`_ACCOUNT 0x2b`、`_TRTCM_GROUP 0x31`、`_TRTCM_FLOW 0x32` 等。）

#### 5.1.1 两处已实测的关键修正

**修正一：`0x0f` 是空实现，且必须区分「两个 QoS 平面」**

`install_bsp_exclusive/inc/hwnat_ioctl.h:30` 定义的 `HW_NAT_QOS_TRTCM_RATE (0x0f)` 在派发表中落在**空函数**上：

```c
/* private/hw_nat/hwnat_ioctl.c（派发表起点 :240 = 0x0） */
240:  ppe_null_ioctl,                                   /* 0x0  */
250:  ecnt_ppe_set_mtu_ioctl,                           /* 0xa  */
252:  ppe_null_ioctl,                                   /* 0xc  */
253:  ppe_null_ioctl,                                   /* 0xd  */
254:  ppe_unknow_mc_cnt_ioctl,                          /* 0xe  */
255:  ppe_null_ioctl,                                   /* 0xf  ← HW_NAT_QOS_TRTCM_RATE */
256:  ppe_wan_acnt_ioctl,                               /* 0x10 */
258:  PpeTrafficQosFlowRateIoctl,                       /* 0x12 ← HW_NAT_TRAFFIC_QOS_FLOW_RATE */
261:  ppe_wan_ratelimit_ioctl,                          /* 0x15 ← HW_NAT_WAN_RATELIMIT */
```

关键澄清——**这是两个互不相通的 QoS 平面**：

| 平面 | 命令 | 实现源码 | 适用 |
|---|---|---|---|
| **PPE meter/TRTCM** | `0x12`、`0x15`、`0x2a`、`0x31`、`0x32` | **有源码**（`hw_nat/hwnat_ioctl.c`） | 通用 PPE 限速/计量 |
| **QDMA TRTCM/DBA** | `qdmamgr_lib_*` | **闭源**（仅 `libapi_lib_qdmamgr.h`，1788 行） | **GPON T-CONT 整形 / EPON DBA** |

因此 `0x0f` 虽登记为 TRTCM 但既无动作、也不属于 QDMA 平面；照搬会**静默失效**。

**修正二：QDMA TRTCM 配置实现为闭源，仓库内仅存头文件**

全仓检索 `libapi_lib_qdmamgr*` / `libapi_lib_qosmgr*` 只命中 `install_bsp_exclusive/inc/` 下的**头文件**（`libapi_lib_qdmamgr.h` 1788 行、`libapi_lib_qosmgr.h` 172 行），**无对应 `.c` / `.a` / `.so`**。该头文件揭示 QDMA 侧 QoS 的真实模型：

- 实例选择：`ECNT_QDMAMGR_QDMA_SEL_LAN = 0`（QDMA1）/ `_WAN`（QDMA2）—— `libapi_lib_qdmamgr.h:64-66`
- 整形模块枚举（`:103-107`，实测）：`INGRESS_TRTCM = 0`、`SLA_TRTCM = 1`、`EGRESS_QUEUE_RATELIMIT = 2`、**`EGRESS_TRTCM = 3`**、**`GLOBAL = 4`**
- **`ECNT_QDMAMGR_DBA_REPORT`** —— `:408-414`，字段即 `{ u32 cir; u32 cbs; u32 pir; u32 pbs; }`
- PON 上行整形入口：**`qdmamgr_lib_set_dba_report(ECNT_QDMAMGR_QDMA_SEL qdma_sel, u8 channel, ECNT_QDMAMGR_DBA_REPORT *)`** —— `:1372`（另 `:1784` 提供 `#define ecnt_qdmamgr_set_dba_report qdmamgr_lib_set_dba_report`）
- 配置入口：`qdmamgr_lib_set_ratectl_cfg()` —— `:560`、`qdmamgr_lib_set_ratectl_ratelimit_mode_cfg()` —— `:584`

**该接口并不区分 GPON/EPON**（除 `DBA_REPORT` 外），说明厂商侧的 GPON 整形与 EPON DBA **共用同一套 QDMA 机制**。

⇒ §7 缺口 #4「GPON TRTCM / EPON DBA」**无法复用厂商实现**，只能依据 `qdma_reg_7583.h` 的寄存器定义自行编程。

**修正三：QDMA 的 bmgr 在 LAN 侧同样存在**

`qdma_bmgr.h`（含 `gponTrtcmScale`）在 `qdma_lan/` 与 `qdma_wan/` 下**各存一份且同名**，阅读时须确认所引用的是哪一侧，避免张冠李戴。

#### 5.1.2 PON 上行 QoS 的完整落点（已实测闭合）

厂商的 PON 上行整形**不是** `INGRESS_TRTCM`，而是 **WAN QDMA 的 `EGRESS_TRTCM`，按通道（= T-CONT / LLID 队列）逐一配置**。调用链已确认：

```c
/* qdma_lan/qdma_api.c:4045  设置 TX DBA report（CIR/CBS/PIR/PBS） */
int qdma_set_tx_dba_report(struct ECNT_QDMA_Data *qdma_data)
4052:  uint base = gpQdmaPriv->csrBaseAddr, maxPirValue = 0;
4060:  generalSetTrtcmMeterMode(  EGRESS_TRTCM, GENERAL_METER_ENABLE, TRTCM_COMMIT_MODE, txDbaReportPtr->channel)
4064:  generalSetTrtcmPktMode(    EGRESS_TRTCM, TRTCM_BYTE_MODE,     TRTCM_COMMIT_MODE, txDbaReportPtr->channel)
4068:  generalSetTrtcmTickSel(    EGRESS_TRTCM, TRTCM_FAST_TICK,     TRTCM_COMMIT_MODE, txDbaReportPtr->channel)
4072:  generalSetTrtcmTokenRate(  EGRESS_TRTCM, txDbaReportPtr->cirParamValue, ...)   /* CIR */
4076:  generalSetTrtcmBucketSize( EGRESS_TRTCM, txDbaReportPtr->cbsParamValue, ...)   /* CBS */
```

（`qdma_lan/` 与 `qdma_wan/` 为同名副本；`gpon_qos_init()` 调用的 `QDMA_API_SET_TX_DBA_REPORT(ECNT_QDMA_WAN, ...)` 在 `xpon_1g/src/gpon/gpon_qos.c:160` 即指向此处。）

**QDMA 寄存器基址（`qdma/qdma_wan/qdma_reg_7583.h:87,96`）**：
```c
#define CONFIG_QDMA_BASE_ADDR   (0x1FB54000)   /* :87  */
#define CONFIG_QDMA_BASE_ADDR   (0x1FB56000)   /* :96  —— 两个变体基址，须按具体封装确认 */
```

**TRTCM 字段布局（`qdma/qdma_wan/qdma_reg_7583.h:970-986`，已实测）**：

| 宏 | 值 |
|---|---|
| `TRTCM_METER_MODE` | `(1<<2)` |
| `TRTCM_PKT_MODE` | `(1<<1)` |
| `TRTCM_TICK_SEL` | `(1<<0)` |
| `TRTCM_TOKEN_RATE_INTEGER_SHIFT` | `6` |
| `TRTCM_TOKEN_RATE_INTEGER_MASK` | `0x3FFFF << 6` |
| `TRTCM_TOKEN_RATE_FRACTION_MASK` | `0x3F` |
| `TRTCM_BUCKET_SIZE_SHIFT_MASK` | `0x1F` |
| `TRTCM_BUCKET_COUNTER_FRACTION_MASK` | `0x3F`，`_INTEGER_SHIFT` `6` |
| `TRTCM_BUCKET_COUNTER_LO_MASK` | `0x3FFFFFF << 6` |
| `TRTCM_BUCKET_COUNTER_HI_MASK` | `0x7` |

> **令牌桶格式**：30 位整数 + 6 位小数（注释原文 "30-bit integer with 6-bit fraction"）。这是本工程自行实现 TRTCM 时必须遵守的数值格式。

**结论**：★★ 头文件 `qdma_reg_7583.h` / `qdma_dev_7583.h` / `libapi_lib_qdmamgr.h` 提供了补齐**本工程缺口的唯一途径**（GPON T-CONT TRTCM、EPON DBA），但**必须自行编程**，并须避开 `0x0f` 空实现陷阱、分清 PPE 与 QDMA 两个平面、认准 `EGRESS_TRTCM` 与 30+6 定点格式。寄存器访问依赖 QDMA 基址（`0x1FB54000` / `0x1FB56000`）与 PPE 共存关系——标注「待真机验证」。

### 5.2 `hw_nat` — 硬件 NAT / FOE 表 ★★

**规模**：36 文件 / 1.7 MB，**约 54.4k 行**（含各芯片 `foe_fdb_*.h`）。

**关键发现——FOE 条目带 PON 侧 offload 字段（已核实）**：

```c
/* hw_nat/foe_fdb_7583.h:269-291 */
struct offload_qdma_epon { … unsigned long int llid:4; };
struct offload_qdma_gpon { … unsigned long int gemid:12; unsigned long int tcon:4; };
struct offload_info{ union { struct offload_qdma_epon qepon;
                             struct offload_qdma_gpon qgpon;
                             unsigned long int word; }; };
```
另 `foe_fdb_7583.h:1319`：`uint32_t classify_index:5; /*TCSUPPORT_XPON_HAL_API_EXT*/`。

**与 PON 驱动的关系**：厂商驱动在 OMCI 就绪后才允许挂 offload —— `xpon_10g/src/omci_oam_monitor.c:240` 调用 `ra_sw_nat_hook_clean_table()` 清表。这正是 P0 项 #1 的配套环节。

**结论**：★★ 参考「FOE 条目如何携带 GEM/T-CONT/LLID」的字段契约；驱动本体为闭源 + BSP 强耦合。

### 5.3 `hwnat_7510` — 老芯片硬件 NAT ✗

4 文件 / 45 KB（`hwnat` 的 MT7510 版本）。**与 AN7581/AN7583 无关**，不可移植。

### 5.4 `fe` — Frame Engine / PPE 计量 ★★

**规模**：21 文件 / 1.2 MB，**约 33.5k 行**（`fe_api.c`、`fe_ppe_misc.c`、`fe_account_meter_{init,match,proc,api}.c`、`fe_resource_manage.c`）。

**与 PON 的耦合（已核实）**：计量路径按 `skb->pon_mark` 分流：

```c
/* fe/fe_account_meter_api.c:386,393 */
if (skb->pon_mark & QOS_TSE_MARK) { … }
if (skb->pon_mark & DS_TRTCM_ENABLE_MARK) { … }
/* fe/fe_resource_manage.c:3010,3017 同 */
```

**结论**：★★ `QOS_TSE_MARK` / `DS_TRTCM_ENABLE_MARK` / `skb->pon_mark` / `skb->gem_port` 构成厂商**PON QoS 打标契约**，是理解 5.1 TRTCM 如何被触发的关键。

### 5.5 `lro` — TCP 大接收卸载 ★

**规模**：22 文件 / 198 KB（`lro_lan/`、`lro_wan/` 各一套）。`lro_7581.h:56-68`：`LRO_RING_NUM 8`、`LRO_RING_START 0x17`、`LRO_MAX_AGG_CNT 30`、`LRO_MAX_AGG_SIZE 44000`、`LRO_REG_BASE(wan) (0xBFB50480|…)`。

**结论**：★ `grep -rn "PON" lro/` 无实质命中——通用 TCP 聚合，与 PON MAC 无耦合，本工程不需要。

### 5.6 `tso` — TCP 分段卸载 ★

**规模**：5 文件 / 121 KB（`tso.c` 含 `tso_pingpong_v4`）。与 PPE ping-pong 缓冲区交互，**与 PON 无耦合**。★（不需要）

### 5.7 `npu` — RV32 NPU 核管理 ★

**规模**：6 文件 / 94 KB（`host/npu_rv32.c`、`hostadpt/hostadpt.c`）。机制：启动 NPU 核（`boot_all_npu_cores`）、心跳轮询（`coreHeartBeat_poll_func`）、SRAM 固件拷贝（`fileCopyToSram`）、RX 描述符环（`hostadpt_rxdscp_init`）、`HOST_PKT_COUNTER`。

**结论**：★ 仅在需要启用 NPU offload 时相关；本工程当前不走 NPU。

### 5.8 `tr471_open` — NPU UDP 速率测试 ★

**规模**：15 文件 / 301 KB。`tr471_npu.c:98`（`tr471_set_send_rate`）、`:113`（`set_mac_addr`）、`:121/:134`（`set_udp_ip4/ip6`）、`:161/:170`（`start/stop_test`），配合 `udpst*.c`。

**结论**：★ **产测/验证工具**（借 NPU 打流测线速），非数据通路特性。

### 5.9 `ae_wan` — AE/XSI WAN MAC ★★

**规模**：12 文件 / 265 KB（`ae_wan_mac.c`、`ae_wan_api.c`、`xsi_reg.h`、`xsi_reg_7523.h`、**`xsi_reg_7581.h`**、**`xsi_reg_7583.h`**）。

**关键内容（已核实，`ae_wan/xsi_reg_7583.h:41-72`）**：
- XSI 基址：`XSI_AE_BASE 0xbfa08000`、`XSI_PCIE0_BASE 0xbfa04000`、`XSI_ETH_BASE 0xbfa09000`。
- GDM 选择：`PON_SEL_GDMA FE_GDM_SEL_GDMA2`、`ETH_SEL_GDMA FE_GDM_SEL_GDMA3`。
- **PON SerDes 模式选择宏**：`PON_XSGMII_VALID`（`:69`）依据 `get_serdes_interface_sel(ECNT_EVENT_SERDES_SEL_PON)` 是否等于 `ECNT_EVENT_SERDES_PON_XFI / _USXGMII / _HSGMII` 判定。

**结论**：★★ `xsi_reg_7581.h` / `xsi_reg_7583.h`（各约 22 KB）是本工程**核对 PON 侧 GDM/SerDes 通道选择**的权威对照表。

### 5.10 `multi_wan` — 多 WAN 上行 ★

**规模**：4 文件 / 150 KB（`tc_multiwan.c` 含 `tc_multiwan_ic_dis.h`）。业务层多上行管理。

**结论**：★ 本工程不需要。

### 5.11 `hsgmii_lan` — HSGMII/XSGMII LAN + SerDes 通道控制 ★★

**规模**：13 文件 / 305 KB，约 8.6k 行。`hsgmii_lan_mac.c`（**78 KB**）、`hsgmii_lan_api.c`、`hsgmii_lan_proc.c`、**`serdes.c`（697 行）**、**`serdes.h`（65 行）**、`xsi_reg_7581.h` / `xsi_reg_7583.h`（各约 22 KB，与 `ae_wan` 同内容）。

**⚠️ 定位更正（重要）**：`private/` 内**确有** SerDes 通道控制代码（早期判读有误），即 `private/hsgmii_lan/serdes.c`；但它是 **HSGMII/XSGMII 的「通道/速率/自协商」控制层，非 PON 光路 PMA**（不是 XPON PMA 的初始化与校准）。PON 光路 PMA 源码在 `private/` 之外，见 §10 R7。

| 函数 | 行 | 说明 |
|---|---|---|
| `xsi_set_xsgmii_serdes_speed(hsgmii_index, speed, mod, an)` | `:156` | SerDes 速率/自协商设置 |
| `xsi_set_xsgmii_serdes_enable_interrupt` | `:218` | 中断使能 |
| `xsi_set_xsgmii_serdes_aeonsemi_phy_preset` | `:244` | Aeonsemi PHY 预置 |
| `xsi_get_xsgmii_serdes_linkstats` | `:282` | 链路统计 |
| `xsi_get_xsgmii_sfp_linkstatus` | `:386` | **SFP 在位状态** |
| `xsi_get_xsgmii_serdes_linkrate` | `:395` | 链路速率 |
| `serdes_init` / `serdes_phy_init` | `:516` / `:610` | 初始化 |
| `xsi_set_mdio` | `:376` | MDIO 设置 |

**结论**：★★ 对本工程仍有价值——**SerDes 通道选择 / 速率档位 / SFP 在位判定**是本工程在多模式（GPON/XG-PON/XGS-PON/EPON）切换时需要核对的语义，且 `xsi_reg_7581.h` / `xsi_reg_7583.h` 可直接用作位域字典。但须注意其**不是 PON 光路 PMA**（见 R7–R9）。

### 5.12 `ether` — EN7512 以太网 + 外部交换芯片 ✗/★

**规模**：196 文件 / 7.6 MB，约 58.3k 行。主体为 `ether/en7512/rtl8372n/`（**Realtek RTL8372N/8373 交换芯片 DAL，50+ 模块**：`acl/dos/dot1x/eee/igmp/l2/macsec/mib/mirror/qos/rate/rldp/storm/svlan/trunk/vlan` 等）。

**结论**：✗ 交换芯片驱动与 PON 无关；`eth_ptp.c`、`eth_led.c`、`soft_qdma.h` 有零星参考价值（★）。本工程若需管理 RTL8373 交换芯片应直接使用 Realtek 上游驱动而非此分支。

### 5.13 `ethcmd` — 以太网调试命令行 ★

**规模**：12 文件 / 472 KB（`ethcmd.c`、`ether.c`、`libcmd.c`、`libmii.c`、`mtkswitch_api.c`）。

**结论**：★ 调试工具，无 PON 相关性。

---

## 6. E 组 · BSP / 系统 / 工具

### 6.1 `install_bsp` — 全局头文件与库安装 ★★★

**规模**：103 文件 / 1.5 MB，分三部分：
- `global_inc_install/xpon/public/` —— **20 个头文件，合计 10978 行**
- `global_inc_install/uapi/` —— 通用 uAPI（`ecnt_chip_id.h`、`lan_port/`、`ecnt_event_global/`、`modules/` 等）
- `inc/`（BLAPI 系统/流量/分区）、`lib_install/`（10 个头文件的**复制品**）

**`xpon/public/` 头文件清单（行数，已核实）**：

| 文件 | 行数 | 价值 |
|---|---|---|
| `lib_xpon_igmp.h` | **2344** | ★★★ IGMP 用户态 ABI 与结构全集 |
| `libapi_ponmgr_v2.h` | **1731** | ★★★ PON 管理 API |
| `lib_pon_vlan.h` | **1605** | ★★★ PON VLAN/ANI 语义 |
| `xpon_ioctl_if.h` | **1034** | ★★★ ioctl 号定义 |
| `libepon.h` | 554 | ★★ |
| `gpon_flow_public.h` | 445 | ★★ |
| `blapi_xpon.h` | 407 | ★★ |
| `xpon_pon_vlan_public.h` | 351 | ★★ |
| `libeponmap.h` | 326 | ★★ |
| `xpon_public_const.h` | 303 | ★★ |
| `xpon_map_public.h` | 299 | ★★ |
| `libgponmap.h` | 283 | ★★ |
| `xpon_igmp_public.h` | 272 | ★★ |
| `lib_pon_mac_filter.h` | 213 | ★★ |
| `xpon_lib_internal.h` | 161 | ★ |
| `xpon_event_global.h` | 153 | ★★ |
| `xpon_mac_filter_public.h` | 135 | ★★ |
| `xpon_const.h` | 132 | ★★ |
| `libgpon_flow.h` | 123 | ★ |
| `lib_bbf247.h` | 107 | ★ BBF.247 规范接口 |

**结论**：★★★ **本组最高价值**。凡本工程要与既有 `OpenWrt_ONU_CONFIG` 用户态（`airoha-ponctl` / `airoha-pon-daemons` / `luci-app-onu`）保持 ABI 兼容，这些头文件是唯一权威定义。注意 `global_inc_install/uapi/lan_port/ponvlan_port_info.h` 亦有 PON 端口模型。

### 6.2 `install_bsp_exclusive` — 独占 BLAPI 头文件 ★★

**规模**：`inc/` 下 30 个头文件（620 KB）。

**关键补全**（`install_bsp` 缺失者）：
- **`hwnat_ioctl.h`** —— ★★★ **QDMA/PPE QoS 命令号的权威定义**（见 §5.1 表）。
- `libapi_lib_qdmamgr.h`、`libapi_lib_ppe.h`、`fe_type.h`、`libapi_lib_igmpmgr.h`、`libapi_lib_flowmgr.h`、`libapi_lib_qosmgr.h`、`libapi_lib_ifc.h`、`libapi_lib_xdslmgr.h`、`libapi_lib_meshmgr.h`、`libapi_lib_pcie.h`、`libapi_lib_portbind.h`、`libapi_lib_prolinecmd.h`、`libapi_lib_switchmgr.h`、`libapi_lib_qosrule.h`、`libapi_lib_wifimgr.h`、`libapi_lib_cputempmgr.h`、`libapi_lib_cpu_interrupt.h`、`libapi_lib_utility.h`、`blapi_xpon.h`、`tcversion.h`、`ecnt_mmc.h`、`ecnt_lib_dbg.h`、`inic_common.h`、`lib_pt.h`、`libecntevent.h`、`mtkswitch_api.h`、`wifi_comm.h`、`xpon_public_const.h`。

**结论**：★★ 与 6.1 配套使用；`hwnat_ioctl.h` 单独升为 ★★★。

### 6.3 `compileoption_lib` — 编译期选项运行时可查 ★★

**规模**：`libcompileoption.c`（含 `__KERNEL__` 分支与 MIPS/ARM 适配）、`libcompileoption.h`。

**职责**：把 `TCSUPPORT_*` 编译开关导出为 `/proc` 查询接口，供用户态/诊断确认当前 SDK 二进制的编译配置。

**结论**：★★ 对「搞清厂商二进制/头文件行为前提」有实质帮助——本报告多处依赖 `TCSUPPORT_*` 判定，此库正是该机制的官方实现。

### 6.4 `service_manager` — 主机↔iNIC 服务管理 ★

**规模**：18 文件 / 4.3 MB（体积主要来自 `iNIC_img/en7517/` 的 3 个闭源二进制 `ddr_cal.bin` / `iNIC.bin` / `tclinux.bin`）。源码：`client_service_manager.c`、`host_service_manager.c`、`host_bp1.c`、`host_bp2.c`、`mdio_api.c`、`host_print_service.c`、`pt/pt.c`。

**结论**：★ EN7517 iNIC 协处理器方案，**固件为闭源二进制且与 AN7581 PON 无关**。`pt/pt.c`（打包/测试小工具）可忽略。

### 6.5 `legacy_api` — LED / GPIO / SPI 内核 API ★★

**规模**：8 文件 / 79 KB。`ledctrl_kernel_api.c`、`ledctrl_orig.c`、`ecnt_gpio.c`、`gpioctrl.c`、`legacy_api.c`、`spi-exports.c`。

**LED API 面（已核实）**：`ledctrl_kernel_api.c:650`（`ledBlinkOn2`）、`:687`（`ledBlinkOn`，均 `EXPORT_SYMBOL`，`:733-734`）、`:745`（`ledTurnOff`）、`:783/:815`（`ledTurnOn`）、`:912/:941/:960`（`ledTurnOffRT/ledTurnOnRT`）、`:1002`（`ledGetMode`）、`:412`（`show_led_gpio_map_proc`）、`:465/:508/:589`（测试模式）。另有 `led_ctrl_set_wq`（`:374`）工作队列。

**与本工程的差距**：`airoha-xpon-leds.c` 仅 **174 行**。厂商提供的是**基于 `led_no` 编号 + GPIO 映射表 + 闪烁速度档位**的模型，能满足运营商 LED 规范（注册中/认证中/链路/告警/闪烁语义）。

**结论**：★★ 若不是走 OpenWrt LED class（DTS `trigger`），可借鉴其**GPIO 映射表与闪烁档位定义**；注意 `__IMEM` 与 MIPS 特性需去除（`:783`/`:941` 等）。

### 6.6 `airoha_network` — UCI 内核接口 ★★

**规模**：3 文件 / 33 KB（`airoha_network.c`、**`uci.c`**、`airoha_network.h`）。

**结论**：★★ 在**内核态读写 UCI 配置**——对本工程（OpenWrt）的配置下发链路有直接参考意义。

### 6.7 `ecnt_wan` — WAN 模式选择 ★

**规模**：单文件 `ecnt_wan.c`（470 行）。业务层 WAN 模式判定。

**结论**：★ 与 `wan_detect` 功能重叠，参考价值低。

### 6.8 `econet_bob` — 就绪/BOB 状态上报 ★

**规模**：单文件 `ecnt_ready_bob.c`（140 行）。

**结论**：★ 体量过小，价值有限。

### 6.9 `ecnt_wl_e2p_chk` — WiFi EEPROM 校验 ✗

**规模**：单文件 `ecnt_wl_e2p_chk.c`（334 行）。WiFi EEPROM 合法性校验。

**结论**：✗ 与 PON 无关。

### 6.10 `tcci` — 芯片测试/自检框架 ★★

**规模**：10 文件 / 672 KB，**约 20.9k 行**。`tccimain.c`、`tcsyscmd.c`、`tcadslcmd.c`、**`cpu_bus_test.c`**（+ `.h`）、**`ramTest.c`**、`version.c`。

**结论**：★★ 产测/老化/自检工具。`cpu_bus_test.c`（CPU 总线访问测试）与 `ramTest.c`（内存测试）的**算法**对本工程做板级自检或故障复现（如 PON 不可用时区分是 SoC 问题还是光路问题）有实际参考价值；其余为命令行外壳。

### 6.11 `tc3162l2hp2h` — TC3162 ADSL/VDSL 老平台 ★

**规模**：30 文件 / 651 KB，**约 22.0k 行**。`sar_tc3162l2.c`、`mac_tc3162l2.c`、`autoPVC.c`、`dummy_mac.c`、`ledctrl.c`、`ledchain.c`、`ledtrig-dev.c`、`tcethercmd.c`，另有 `openwrt/` 子目录（`ledchain.c`/`ledctrl.c`/`ledtrig-dev.c` + `xpon_public_const.h`）。

**结论**：★ 面向 **TC3162（ADSL）** 老平台，与 AN7581/AN7583 无关。唯二有参考价值者：`xpon_public_const.h`（PON 公共常量）与 `openwrt/led*`（OpenWrt LED trigger 实现，可对照 6.5）。

---

## 7. 缺口 → 移植映射表（核心交付）

下表把「本工程缺口」（左列，均有 grep 证据）与「SDK 中的对应物」一一映射，供排期使用。

| # | 本工程缺口 | 证据（本工程） | SDK 对应物 | 建议动作 | 优先级 |
|---|---|---|---|---|---|
| 1 | OMCI 在线判定 + offload 时序 | `airoha-xpon-omci.c` 仅 252 行，无监视逻辑 | `xpon_10g/src/omci_oam_monitor.c:60-344` | 重写为内核 timer + `skb` 计数，O5 后判定 | **P0** |
| 2 | GEM 端口恢复 | `grep gem_recover` = 0 | `xpon_10g/src/gpon/gpon_recovery.c:281` | 移植恢复流程（OMCI 删除后重建） | **P0** |
| 3 | Rogue ONU 处置 | `grep -i rogue` = 0 | `xpon_10g/src/xpondrv.c:605-657` | 新增 TX disable + 事件上报 | **P0** |
| 4 | GPON 上游 TRTCM / EPON DBA | 无 `TRTCM`（仅 T-CONT 寄存器） | `xpon_1g/src/gpon/gpon_qos.c:122-246` + `qdma_lan/qdma_api.c:4045-4098`（`qdma_set_tx_dba_report`）+ `qdma_wan/qdma_reg_7583.h:296-299,970-986` + `install_bsp_exclusive/inc/libapi_lib_qdmamgr.h:106,1372,408-414` | **自行编程：WAN QDMA `EGRESS_TRTCM` per channel，令牌速率/bucket 为 30 位整数+6 位小数**（厂商实现闭源；避开 `0x0f` 空实现；勿用 `INGRESS_TRTCM`） | **P0** |
| 5 | EPON 逐 LLID FEC | `airoha-xpon-epon.c` 无 FEC 配置 | `xpon_10g/src/ic/AN7581.c:495,542` | 按 LLID 配置 TX FEC | P1 |
| 6 | EPON 三重搅动 / DPoE | `grep -i "churn\|dpoe"` = 0 | `xpon_10g/src/ic/AN7581.c:695,807,924,952` | 按需（DVoE/电信场景） | P1 |
| 7 | EPON/GPON 省电 | `grep power_sav` = 0 | `xpon_10g/src/epon/epon_isr.c:429-534`；`xpon_1g/src/gpon/gpon_ploam.c:295,1226` | sleep/wake 中断处理 | P1 |
| 8 | 光模块 DDM/FEC 计数器（MAC 层） | 前端有 DDM，MAC 层无 | `xpon_10g/src/xmcs/xmcs_phy.c:81-215,275,351,527` | 补 FEC 状态/计数读取 | P1 |
| 9 | 组播带宽限速 | `igmp.h:117,137,139` 仅声明 | `xpon_igmp/xpon_igmp_itf.c:2225-2259` | 实现限速与超限计数 | P1 |
| 10 | 动态 ACL / preview | `igmp.c:961` 仅有静态白名单 | `xpon_igmp/xpon_igmp_core.c:1463-1593`、`:1371` | 实现动态 ACL 与预览计数 | P1 |
| 11 | 组播 VLAN 1-to-N | `igmp.h:144-175` 结构存在，无行为 | `install_bsp/.../lib_pon_vlan.h`（1605 行） | 按需 | P2 |
| 12 | 运营商级 LED | `airoha-xpon-leds.c` 174 行 | `legacy_api/ledctrl_kernel_api.c:650-1002` | 映射表 + 闪烁档位 | P2 |
| 13 | 光纤插拔事件 | 有 link 上报，无独立 fiber uevent | `xpon_1g/src/gpon/gpon_hotplug.c:37-131` | 可选 | P2 |
| 14 | GPON 保护倒换 / BER 监控 | GPON 路径无 PST/PEE/CPL/REI/BER | `xpon_1g/src/gpon/gpon_ploam.c`（多种消息） | 按电信需求 | P2 |
| 15 | AES 密钥轮换定时器 | `crypto.c` 有编解码，缺 TK1–TK5 | `xpon_10g/src/gpon/gpon_security.c:511,539` | 补轮换状态机 | P2 |
| 16 | AN7583 PMA 初始化校验 | 依赖主线 PCS | `xpon_phy_10g/src/en7583.c:93-109` | **校验**（勿替换主线 PCS） | P1 |
| 17 | SerDes 通道/速率核对 | `airoha_pon_phy_*`（主线 PCS） | `hsgmii_lan/serdes.c:156-610`、`xsi_reg_7583.h:41-72` | 核对 GDM/SerDes 选择与 SFP 在位判定 | P1 |
| 18 | **PON 光路 PMA 源码**（`private/` 之外） | 同上 | `linux/arch/arm64/mach-econet/bbu_sgmii/an7583/air_xpon_xsgmii.c`（4030 行，**AN7583 实际编译**）、`.../sgmii/air_xpon_xsgmii.c`（5053 行，**EN7581 实际编译**）、`.../sgmii/sgmii_reg_pon.h`（模拟 PMA 表）、`.../combo_phy/an7583/ecnt_serdes_common_phy.c` | **比对基址/初始化序列**（见 R7–R9） | **P1** |

---

## 8. 不可移植清单（闭源二进制 / 老芯片）

| 目录 | 原因 | 证据 |
|---|---|---|
| `ifc` | 核心为 `.o`：`ifc_tcam.o`/`ifc_util.o`/`ifc_api.o`/`ifc_dev.o` | `ifc/Makefile` |
| `service_manager` | `iNIC_img/en7517/`：`ddr_cal.bin`、`iNIC.bin`、`tclinux.bin` | 目录内容 |
| `hwnat_7510` | MT7510 老芯片 | 目录命名与内容 |
| `ecnt_wl_e2p_chk` | WiFi EEPROM 校验，与 PON 无关 | 单文件 334 行 |
| `tc3162l2hp2h` | TC3162 ADSL 平台 | 22k 行 ADSL SAR/MAC |
| `tcphy` | EN7512/RTL837x 电口/交换芯片库 | 190k 行，板级 TXMR 标定表 |
| `ether` | EN7512 + Realtek RTL8372N/8373 DAL | 50+ 交换芯片模块 |
| `lddla/lddla/A60993.elf.dm/pm`、`xpon_phy_10g/...` 固件 | 闭源固件二进制 | 见 §3.2 版本差异警告 |

---

## 9. 建议的移植路线（分三批）

**第一批（P0，功能正确性）**
1. **OMCI 在线判定 + offload 时序**（缺口 #1）+ `hw_nat` 表清理语义 → 直接用内核 timer + 计数器实现，不引入厂商代码。
2. **GEM 端口恢复**（#2）——参照 `gpon_recovery.c` 重写。
3. **Rogue ONU 处置**（#3）——小改动，收益大。
4. **GPON TRTCM / EPON DBA**（#4）——按 `qdma_reg_7583.h` 寄存器定义实现，须真机验证。

**第二批（P1，运营特性）**
5. 光模块 FEC/DDM（#8）、组播限速与动态 ACL（#9、#10）、省电（#7）、AN7583 PMA 校验（#16）、SerDes 通道核对（#17）。

**第三批（P2，按客户需求）**
6. 组播 VLAN 1-to-N（#11）、LED 规范（#12）、EPON FEC/搅动（#5、#6）、GPON 保护倒换（#14）、密钥轮换（#15）。

**贯穿性工作**：从 `install_bsp/global_inc_install/xpon/public/` 抽取 ABI 对照表，固化到本工程文档，确保与 `OpenWrt_ONU_CONFIG` 用户态不漂移。

---

## 10. 风险与待真机验证项

| # | 风险 | 说明 |
|---|---|---|
| R1 | **A60993 固件版本不一致** | SDK（`.pm` 15800 B）vs 本工程（14808 B），MD5 均不同。**禁止盲目替换**，须真机核对 |
| R2 | **AN7583 PMA 源未编译** | SDK 的 AN7583 构建不含 PMA 源文件；`en7583.c` 仅作阅读参考 |
| R3 | **QDMA 寄存器访问前提未验证 / 厂商实现闭源** | TRTCM/DBA 寄存器需确认基址与 PPE 共存关系；且 `qdmamgr_lib_*` **无源码**，本工程须自行编程（「待真机验证」） |
| R4 | **本机无法编译内核模块** | 无 C 编译器/交叉工具链，所有改动只能静态校验 + 真机整包构建 |
| R5 | **SerDes ABI 陷阱** | `serdesCfgIoctl_t.name[]` 长度随 `TCSUPPORT_BOARD_SELECT` 在 128/2048 间变化（`ecnt_event_serdes.h:81,83,325`，实测两处定义），用户态/内核混用会结构体错位 |
| R6 | **bootargs 依赖** | SDK 的 SerDes 选择发生在 `early_param` 阶段（而非 ioctl）。本工程应走 DTS/驱动内选路，不能照搬 bootargs 方案 |
| R7 | **PON 光路 PMA 与 SerDes 源码在 `private/` 之外** | 已实测确认**真实编译源**（由 Makefile 分派，非 `antml/antml64` 副本）：`linux/arch/arm64/mach-econet/Makefile:1-5` 按 `TCSUPPORT_CPU_AN7583` 二选一 → ① AN7583：`bbu_sgmii/an7583/air_xpon_xsgmii.c`（4030 行，`bbu_sgmii/Makefile:2` 确认参与编译）；② EN7581：`sgmii/air_xpon_xsgmii.c`（5053 行，`sgmii/Makefile:2` 确认参与编译）。根目录 `bbu_sgmii/air_xpon_xsgmii.c`（4273 行）**未参与编译**（陈旧文件）。另有 `combo_phy/an7583/ecnt_serdes_common_phy.c` 与主机侧 `linux/drivers/char/arht_serdes.c` + `arht_serdes_cfg.c`。**本次范围仅 `private/`，但上述资产是 PON PMA 的一手来源，建议单独立项评估** |
| R8 | **PMA 基址一致（有利证据）** | SDK `linux/arch/.../sgmii/sgmii_reg_pon.h:27` 定义 `PON_CSR_PMA_BASE 0x1faf0000`，与本工程 `airoha-xpon-regs.h:200-201` 注释「Digital PON PHY offsets within the 0x1faf0000 window」**完全一致** ⇒ 本工程 PHY 寄存器窗口确认落在厂商 PON PMA 窗口内，可直接用 SDK 头文件交叉校验偏移 |
| R9 | **本工程仅覆盖 PMA 数字段，模拟段未覆盖** | 本工程偏移落在数字段（`airoha-xpon-regs.h:201` 起 `0x0a04`…）；而 SDK 的**模拟段**（`sgmii_reg_pon.h:28-70`：`PHYSET1..11` `0x100-0x128`、`XPON_SETTING 0x138`、`ANASET1..15` `0x160-0x198`、`ANATXREG1..4` `0x1A0-0x1AC`、`ANARXREG1..2` `0x1B0-0x1B4`、`ANAPLLREG1 0x1B8`）在 `airoha-xpon-regs.h` 中**无对应定义**。另实测 `sgmii/sgmii_reg_pon.h` 与 `bbu_sgmii/sgmii_reg_pon.h` **字节完全相同**（EN7581/AN7583 共用同一张模拟 PMA 表）。该段是否已由主线 PCS 驱动覆盖，**待真机验证** |

---

## 附录 A · 全部 38 个目录一览

| # | 目录 | 规模 | 评级 | 一句话 |
|---|---|---|---|---|
| 1 | `ae_wan` | 12 f / 7.1k 行 | ★★ | XSI WAN MAC + 7581/7583 SerDes 选择宏 |
| 2 | `airoha_network` | 4 f / 33 KB | ★★ | 内核态 UCI 读写 |
| 3 | `compileoption_lib` | 3 f / 2.1k 行 | ★★ | TCSUPPORT_* 运行时可查 |
| 4 | `ecnt_wan` | 2 f / 470 行 | ★ | WAN 模式选择 |
| 5 | `ecnt_wl_e2p_chk` | 2 f / 334 行 | ✗ | WiFi EEPROM 校验 |
| 6 | `econet_bob` | 2 f / 140 行 | ★ | 就绪/BOB 上报 |
| 7 | `ethcmd` | 12 f / 16.5k 行 | ★ | 以太网调试 CLI |
| 8 | `ether` | 196 f / 58.3k 行 | ✗/★ | EN7512 + RTL837x DAL |
| 9 | `fe` | 21 f / 33.5k 行 | ★★ | Frame Engine + PPE 计量（`skb->pon_mark`） |
| 10 | `gpon_igmp` | 4 f / 10.1k 行 | ★★ | GPON 版 IGMP 代理 |
| 11 | `hsgmii_lan` | 13 f / 8.6k 行 | ★★ | SerDes 通道/速率/SFP 在位控制（HSGMII LAN 侧） |
| 12 | `hw_nat` | 36 f / 54.4k 行 | ★★ | FOE 表（含 GEM/T-CONT/LLID offload） |
| 13 | `hwnat_7510` | 4 f / 45 KB | ✗ | MT7510 老芯片 |
| 14 | `ifc` | 8 f / 79 KB | ✗ | TCAM 分类（闭源 .o） |
| 15 | `install_bsp` | 103 f / 1.5 MB | ★★★ | PON 公开 ABI 头文件（11k 行） |
| 16 | `install_bsp_exclusive` | 30 f / 620 KB | ★★（含 ★★★ `hwnat_ioctl.h`） | 独占 BLAPI 头 |
| 17 | `lddla` | 9 f / 3.1k 行 | ★★★ | EN7572 前前端 + 固件（版本存疑） |
| 18 | `legacy_api` | 8 f / 2.5k 行 | ★★ | LED/GPIO 内核 API |
| 19 | `lro` | 22 f / 5.0k 行 | ★ | TCP LRO（与 PON 无关） |
| 20 | `multi_wan` | 4 f / 5.3k 行 | ★ | 多 WAN 上行 |
| 21 | `npu` | 6 f / 2.5k 行 | ★ | RV32 NPU 核管理 |
| 22 | `pon_mac_filter` | 3 f / 1.1k 行 | ★★★ | 纯 MAC 过滤逻辑，易移植 |
| 23 | `pon_vlan` | 7 f / 9.1k 行 | ★★ | PON VLAN / ANI map |
| 24 | `qdma` | 71 f / 106.6k 行 | ★★ | **TRTCM/DBA 寄存器落点** |
| 25 | `service_manager` | 18 f / 4.3 MB | ✗ | iNIC 闭源固件 |
| 26 | `smuxctl` | 2 f / 13 KB | ★ | 用户态 ioctl 工具 |
| 27 | `tc3162l2hp2h` | 30 f / 22.0k 行 | ★ | TC3162 ADSL 平台 |
| 28 | `tcci` | 10 f / 20.9k 行 | ★★ | 芯片自检（CPU bus / RAM test） |
| 29 | `tcphy` | 34 f / 190.9k 行 | ★ | 电口 PHY/交换芯片库 |
| 30 | `tr471_open` | 15 f / 7.7k 行 | ★ | NPU UDP 速率测试 |
| 31 | `tso` | 5 f / 3.8k 行 | ★ | TSO（与 PON 无关） |
| 32 | `vlantag` | 3 f / 1.5k 行 | ★★ | VLAN tag 控制 |
| 33 | `wan_detect` | 5 f / 2.0k 行 | ★★ | WAN/PON 链路轮询上报 |
| 34 | `xpon_10g` | 90 f / 3.3 MB | ★★★ | 10G XPON MAC（核心行为源） |
| 35 | `xpon_1g` | 87 f / 2.2 MB | ★★ | 1G XPON MAC（GPON 1G 参考） |
| 36 | `xpon_igmp` | 5 f / 313 KB | ★★ | 10G 版 IGMP 代理（12k 行） |
| 37 | `xpon_map` | 5 f / 153 KB | ★★ | GEM/LLID ↔ 接口映射 |
| 38 | `xpon_phy_10g` | 32 f / 2.6 MB | ★★★ | 10G PMA/SerDes（58k 行，校验源） |

---

*报告完毕。所有 `文件:行号` 均基于本机源码实测；标注「待真机验证」者因本机无交叉工具链、无法编译或运行内核模块。*
