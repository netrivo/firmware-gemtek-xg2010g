# WIP Airoha PON kernel drivers

PON MAC and optical frontend drivers for Airoha AN7581/AN7583.

Airoha AN7581/AN7583 的 PON MAC 与光前端驱动。



## Optical frontends / 光前端

| Device / 器件 | Driver / 驱动 |
| --- | --- |
| EN7572 | `airoha-en7572` |
| GN28L95 | `airoha-paged-bosa` |
| UX3363 | `airoha-paged-bosa` |

## Protocols / 协议

| Mode / 模式 | Status / 状态 |
| --- | --- |
| XG-PON | ✅️ |
| XGS-PON | ✅️ |
| 10G-EPON 10G/1G | ✅️ |
| 10G-EPON 10G/10G | ✅️ |
| IGMP/MLD snooping | ❓ |

- ✅ tested / 已测试
- ❓ untested / 未测试
- ❌ not yet implemented due to the lack of compatible devices / 我没有找到兼容设备，暂未实现
- ⬜ not implemented / 未实现（无参考设备限制，属功能缺口）
- removed / 已移除 = the mode is not part of this branch: GPON 2.5G/1.25G and
  EPON 1G/1G / 本分支不含 GPON 2.5G/1.25G 与 EPON 1G/1G

IGMP/MLD snooping 已完成初步移植（`airoha-xpon-igmp.c`）：IGMPv1/v2/v3 +
MLDv1/v2 报文解析、RCU 转发表、leave/aging 定时器、白名单 ACL 框架、
netfilter PRE_ROUTING 钩子、genl 配置面。硬件卸载通过 AN7581 PPE 的
`airoha_ppe_mc_update` API（`airoha_ppe_compat.h`），preview/rate-limit/MVLAN VLAN 翻译等
SDK 高级功能尚未移植。

Notes / 备注:

- Removed 1G line modes / 已移除的 1G 档模式: GPON 2.5G/1.25G (`gpon`) and
  EPON 1G/1G (`epon-1g`) are **not** part of this branch — no mode table entry,
  no `airoha-xpon-gpon.c`, no 1G branches in `airoha-xpon-epon.c` and no GEPON
  register block. The netlink mode numbers keep slots 1 and 4 reserved so the
  userspace ABI does not shift; selecting either now fails with `-EINVAL`.
  The full line-mode set, including the G.984 implementation, is archived on
  the `keep-gpon-epon` branch.
  本分支**不含** GPON 2.5G/1.25G（`gpon`）与 EPON 1G/1G（`epon-1g`）：模式表、
  `airoha-xpon-gpon.c`、`airoha-xpon-epon.c` 的 1G 分支、GEPON 寄存器段全部移除。
  netlink 模式号仍保留 1 与 4 两个占位，用户态 ABI 不变；选这两个模式返回
  `-EINVAL`。完整模式集（含 G.984 实现）存档在 `keep-gpon-epon` 分支。
- XGS-PON: verified on hardware — the ONU reaches O5, completes
  Request_Registration, and maps data paths against an XGS-PON OLT.
  Activation previously stalled in O3 because several G.987.3-layer timing
  constants that the vendor selects by `sysPonMode` were still at their
  XG-PON values: the XGTC response time (`0x551` vs `0x1600`), the
  equalization delay (XGS-PON needs `EqD << 2` because EqD counts upstream
  bit periods), and a driver-invented cap that rejected profile overhead
  fields above eight even though both wire fields are four bits wide.
  The mode is selected by `airoha,default-line-mode` / netlink
  (`active_mode`); the U-Boot `onu_type` bootarg is not used.
  XGS-PON 已真机验证：对接 XGS-PON OLT 可达 O5、完成 Request_Registration
  并建立数据通道。此前卡在 O3，原因是厂商按 `sysPonMode` 分叉的若干
  G.987.3 层时序常量仍停留在 XG-PON 取值——XGTC 响应时间（`0x551` 对
  `0x1600`）、均衡时延（EqD 以上行比特周期计数，XGS-PON 需 `<< 2`），
  以及一处拒绝长度大于 8 的 profile 开销字段的自造上限（该字段本身是
  4 bits、值域 0–15）。模式由 `airoha,default-line-mode` / netlink 的
  `active_mode` 决定，不使用 U-Boot `onu_type` bootarg。
