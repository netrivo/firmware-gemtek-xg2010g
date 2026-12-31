# MVLAN（组播 VLAN 隔离）使用说明

## 概念

`mvlan` 开关打开后，PON MAC 层的 IGMP snooping **只允许 MVLAN 表里列出的 VLAN** 建立组播转发项。
不在表里的 VLAN 上收到的 IGMP join 会被直接丢弃，PPE 不会下发 multicast flow。

**关键语义：空表 = 不过滤。** 打开 `--mvlan 1` 但一条条目都不配，行为和关闭一样。
必须先配 VLAN 条目，隔离才生效。

## 命令行

```sh
# 查看开关状态、统计与当前条目
airoha-ponctl igmp show          # mvlan=0/1,严格模式
airoha-ponctl igmp mvlan         # 快照：开关 + 计数 + 条目,等价于 igmp mvlan list

# 开启隔离
airoha-ponctl igmp set --mvlan 1

# 管理条目（VID 范围 0-4094）
airoha-ponctl igmp mvlan add 40
airoha-ponctl igmp mvlan add 43
airoha-ponctl igmp mvlan del 43

# 原子替换整张白名单（推荐：一次下发，无中间态）
airoha-ponctl igmp mvlan commit --enable 1 40 43
airoha-ponctl igmp mvlan commit --enable 0        # 关闭并清空

# 回读硬件 flow：某个组在 PPE 里到底有没有下发表项
airoha-ponctl igmp ppe 239.1.2.3
airoha-ponctl igmp ppe ff02::1
```

`igmp ppe` 输出示例：

```
proto=IGMP grp=239.1.2.3 ppe_state=present port_mask=0x3
proto=IGMP grp=239.1.2.4 ppe_state=absent port_mask=0x0
hint: no PPE flow; the group is not hardware-offloaded
```

三个状态：

| state | 含义 |
|---|---|
| `absent` | PPE 里没有这条组播 flow（join 没上来，或被 MVLAN 拒了） |
| `probed` | flow 已下发，但聚合的 LAN 口掩码为 0（没人真正订阅） |
| `present` | flow 已下发且至少聚合了一个 LAN 口 |

判定走 `airoha_ppe_mc_get_portmask()`，匹配键是**推导出的组播 MAC**（IPv4 是
`01:00:5e` + 低 23 位，IPv6 是 `33:33:` + 末 4 字节），**不含 VLAN**，
所以查某个组时不需要知道它是按哪个 VLAN 下发的。

这条命令可以直接当验收脚用：`absent` 说明 MVLAN/join 有问题，`present` 说明
已经真正落到硬件。**不要**退回到"机顶盒能不能收到"来判定。

> **前置条件**：PPE 提供者由 `CONFIG_AIROHA_PON_COMPAT` 门控
> （`920-xg2010g-pon-20-net-airoha-gate-pon-compatibility.patch`，为 XR1710G 隔离而设）。
> 它**不是**在子目标 config 里手写的，而是由 `airoha-xpon` 包自己声明
> （`KCONFIG:=CONFIG_AIROHA_PON_COMPAT=y`）：只有真正装了 xPON 的板子才会选中它，
> 非 PON 板不装这个包，符号自然保持关闭，隔离语义不变。
> 该配置关闭的板子上 `get_ppe` 返回 `-ENODEV`，CLI 会明确提示，而不是伪造一个 `absent`。
>
> 若换成别的构建方式（不走 `airoha-xpon` 包），需要自己在该板的内核 config 里
> 写上 `CONFIG_AIROHA_PON_COMPAT=y`，否则 `igmp ppe` 只会返回 ENODEV。

`igmp mvlan` 输出示例：

```
enabled=1
strict=0
allow_untagged=1
count=2
allow_cnt=184 deny_cnt=37 ll_exempt_cnt=6 commit_cnt=3
vid=40 port_mask=0x00
vid=43 port_mask=0x00
```

空表时按 strict 打印 `(no mvlan entries; table empty = no filter)` 或 `... = deny all`。

指定设备：所有命令都接受 `--device ponX`（多 PON 口时需要）。
`airoha-ponctl igmp set` 与 `igmp mvlan *` 需要 root（genl 命令带 `GENL_ADMIN_PERM`）。

## 原子下发（commit）为什么重要

`--mvlan 1` 和 `add <vid>` 是两次独立的 genl 往返。中间那段时间里
**开关已开但表还是空的**，而空表的语义是"不过滤"——于是所有 VLAN 的组播都能建立转发项。
控制面慢的时候这个窗口有几十毫秒，表现为一次直播黑屏或组播泄漏。

`igmp mvlan commit --enable 1 <vid...>` 把"填表"和"置位"合成一次调用，内核侧
持 `fwd_lock` 完成：备份旧表 → 清空 → 校验全部 vid → 逐个写入 → 全部成功后才置
`mvlan_enabled`。任一 vid 非法或表满则整体回滚，不会留下半张白名单。

LuCI 的 `apply_mvlan_entries()` 就是走这条路，不再用"先删后加"两趟往返。

## strict 模式

默认 `strict=0`，空表 = **不过滤**（fail-open）。这是历史语义，且是默认路径。

置 `strict=1` 后空表变成 **全拒**。这是**显式开关引入的行为分支**，默认路径不受影响：

```sh
airoha-ponctl igmp set --mvlan-strict 1
```

⚠️ 量产环境慎用：开启后任何一次清表（含模块初始化）都会让全部组播被拒，直到条目配好。
如果控制面启动晚于第一路组播流到达，表现为**持续**黑屏而非一次性黑屏。

## link-local 豁免

表非空后，224.0.0.0/24 段（IGMP Query `224.0.0.1`、VRRP `224.0.0.18`、
mDNS `224.0.0.251`、SSDP）以及 IPv6 的 ff01::/16、ff02::/16
（`ff02::1` all-nodes、`ff02::2` all-routers、`ff02::16` MLDv2 router alert）
**直接放行**，不受白名单约束。

理由：这类报文 TTL=1、纯粹是链路本地协议，不属于任何 IPTV 业务 VLAN。
不豁免的典型症状是"白名单生效了但 DLNA/AirPlay 掉线"。

豁免点在建表路径（`igmp_mvlan_allow_locked`），所以语义是"这类组的 join 照常建转发项"。
组播**数据帧**不经过本 hook（hook 只处理 IGMP/MLD 控制报文），因此没有别的需要豁免的地方。

`01:80:C2:00:00:0X` 链路本地帧无需处理：它们由 bridge 的 `br_handle_local_finish()`
在 `NF_BR_LOCAL_IN` 阶段消费，不进入 MDB 转发路径。

## vid 取值与 untagged 场景

过滤比较的是**帧上实际看到的 VLAN ID**，由 `igmp_parse_vlan()` 从 802.1Q/802.1AD
头解析（只取外层 tag）。这不一定等于光猫配置页上的"组播 VLAN 号"：

- **桥接透传 / 机顶盒直连**：组播 VLAN 号原样出现在 tag 里，按它填表即可
- **光猫全路由 + IGMP Proxy**：组播被代理后从 LAN 侧灌下来，到 PON 口时可能是
  **untagged**，此时 `vid = 0`

因此 `vid 0` 是**合法的、可过滤的值**，不是错误。`mvlan_allow_untagged` 默认 1
（接受 0）。上行并**不会**拒绝 0。

实测口径：

```sh
tcpdump -i <uplink> -e -nn -v 'vlan and ether[36:4] & 0xf0000000 = 0x22400000'
```

**填错值会导致全部误拒**，务必先实测。

### LuCI 里的默认值

`iptv.js` 的「Isolated multicast VLANs」列表在 **IGMP/MLD Proxy 打开时**把占位值
显示为 `0`，`iptv-apply` 在开关打开而列表为空时也会补一条 `0` 再下发。

依据就是上面这条：proxy 打开后组播是从 LAN 侧 untagged 灌下来的，`vid` 恒为 0；
此时如果表里写的是运营商 VLAN 号，被拒的恰好是 proxy 刚交付的那份流量。

反过来，桥接透传场景下不要填 0——那里帧是带 tag 的，0 匹配不到任何东西。

## 限制

- 表容量 16 条（`AIROHA_XPON_IGMP_MAX_MVLAN`），超了 commit/add 返回 `ENOSPC`
- 删除不存在的 VID 返回 `ENOENT`；添加已存在的 VID 幂等成功
- `port_mask` 恒为 0（尚未按 UNI 口绑定），过滤是按 VID 全局判断
- 转发项**建立时**检查 MVLAN；已建条目不会因后来加白名单而自动放行
- 每次成功的 add/del/commit 都会触发 `igmp_hw_schedule_flush()`，让 PPE 按新语义重扫
- `commit` 的 `vids` 数组上限 16 项，超了内核返回 `ENOSPC`（不会截断）

## 实现位置

| 层 | 文件 |
|---|---|
| 判定核心 | `airoha-xpon-igmp.c: igmp_mvlan_lookup_locked()` 三态返回 |
| 过滤入口 | `airoha-xpon-igmp.c: igmp_mvlan_allow_locked()`（计数 + 豁免 + 限速日志） |
| 调用点 | `airoha-xpon-igmp.c: igmp_fwd_add_locked()` 开头 |
| 原子下发 | `airoha-xpon-igmp.c: igmp_mvlan_commit()`（校验 → 写入 → 置位，失败回滚） |
| 表管理 | `airoha-xpon-igmp.c: igmp_mvlan_add/del/clear()` |
| netlink 收发 | `airoha-xpon-netlink.c: genl_set/get_igmp_mvlan()`；`airoha-xpon-igmp.c: airoha_xpon_igmp_set/get_mvlan()` |
| PPE 回读 | `airoha-xpon-netlink.c: airoha_xpon_genl_get_igmp_ppe()` → `airoha-xpon-igmp.c: airoha_xpon_igmp_get_ppe()` → `airoha_ppe_mc_get_portmask()` |
| ABI 定义 | `airoha-xpon-netlink.h: AIROHA_XPON_CMD_{SET,GET}_IGMP_MVLAN`(7/8)、`AIROHA_XPON_CMD_GET_IGMP_PPE`(9)、`XPON_IGMP_MVLAN_*`、`XPON_IGMP_FWD_PPE_*` |
| 用户态 | `airoha-ponctl/src/netlink.rs`、`src/main.rs` |
| LuCI | `luci-app-onu/htdocs/.../onu/iptv.js`、`root/usr/libexec/iptv-apply` |

PPE 兼容层（只读参考，不在本仓库）：`target/linux/airoha/patches-6.18/920-xg2010g-pon-18-net-airoha-add-native-multicast-compat-provider.patch`。

## 同步与并发

`mvlan[]` 与 `fwd_table` 共用 `fwd_lock`（`spin_lock_bh`）。

- RX 路径（netfilter hook，软中断上下文）：只做持锁线性扫描 16 项 + `atomic64_inc`，
  不睡眠、不分配内存、不取阻塞锁
- 控制面（genl handler，进程上下文）：持同一把锁做增删，保证与判定互斥
- 统计用 `atomic64_t` 而非 `u64_stats_sync`：单个原子自增在 ARM64 上是单条
  `ldadd`，比 per-CPU + seqcount 更省，且无 per-CPU 内存开销
- 不使用 RCU：表只有 16 项静态数组，改 RCU 要把数组变成堆指针 + `kfree_rcu`，
  为 16 项引入堆分配是负收益

## 排障

三种"表看起来对但过滤没生效"的情况，按这个顺序排除：

1. **`igmp show` 里 `mvlan=1` 吗？** 开关在 `XPON_IGMP_CFG_MVLAN`，与条目分开设置
2. **`count` 是 0 吗？** 空表 = 不过滤（除非 strict=1）
3. **`deny_cnt` 在涨吗？** 涨说明判定确实在跑；不涨但现象是"该拒的没拒"，
   说明 `vid` 与填的值不是同一个（回到上面实测 tcpdump）
4. **`ll_exempt_cnt` 在涨吗？** 涨说明拒绝的其实是 link-local 组，属于预期豁免

再加一步硬件确认：`airoha-ponctl igmp ppe <组播组>`。

- `ppe_state=absent`：flow 根本没下发 → join 没收到，或被 MVLAN 拒了（回到第 1-3 步）
- `ppe_state=probed`：flow 下发了但聚合口为 0 → 一般是在某个 UNI 口上没有真实的订阅者
- `ppe_state=present`：已经落到硬件，问题不在 snooping 平面

内核日志（限速）：`igmp: mvlan deny vid=%u enabled=%u strict=%u entries=%u`。

**快慢路径注意**：过滤只作用在"是否创建 forwarding entry → PPE 下发 multicast flow"
这条快路径上。未 offload 的帧仍走 CPU 慢路径，照样能通。所以判据必须同时看
PPE flow 表（`airoha_ppe_mc_get_portmask()`），不能只看"STA 能不能收到组播包"。

组播 MAC 换算：`01:00:5E` + IP 低 23 位，例如 `239.1.1.1 → 01:00:5E:01:01:01`。
