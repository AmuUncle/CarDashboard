# PLAN-060：新建 NimBLE ANCS 验证工程（绕开 Bluedroid 配对死结）

状态：已实施（用户 2026-12-10 14:25 确认「按方案建工程，位置 OK」），待用户编译烧录验收

## 1. 背景与结论

T-082 阶段1/2 在官方 **Bluedroid** `ble_ancs` demo 上反复失败：
- 初次 Just Works（`SC_BOND`+`IO_CAP_NONE`）：iOS 在 BOND_PENDING 拒 bond，`auth_mode=0x0`，30s 后 `0x13/0x66` 断链。
- PLAN-059 改 MITM+NC 数字比对：NC 协商成功（`sec_level=4 AUTHENTICATED`）、DHKey/加密/LTK 全过，iOS **仍在 BOND_PENDING 发 `PAIRING_FAILED_EVT`**，`fail reason=0x66`。

同目录 `ios-ble-ancs-main`（iHIDCore，NimBLE-Arduino 2.5.1，声称 iPhone 17 Pro/iOS 27 真机跑通）的配置给出关键反证：它用 **`setSecurityAuth(bond=true, mitm=false, sc=true)` + `IO_CAP_NONE`（Just Works）** 就能配对收通知——与我们失败路线认证级别几乎相同。**结论：配对失败的根因不在认证参数/MITM，而在 Bluedroid 协议栈与 iOS 的交互，或广播缺 ANCS Service Solicitation（`0x15`）。**

IDF 5.5.6 自带 NimBLE host（`components/bt/host/nimble`）及**纯 C 的完整 ANCS 示例** `examples/bluetooth/nimble/ble_ancs`（1016 行，已实现服务发现/CCCD 订阅/NS+DS 通知接收/分片重组）。可绕开 Arduino 环境，直接建独立 IDF 工程验证。

## 2. 目标与范围（B 级）

- **目标**：做一个干净独立的 IDF+NimBLE 工程，验证「ANCS 收通知链路」能否在 iOS 上跑通（配对→发现→订阅→收通知），从而坐实根因、为后续接入 CarDashboard 选路线。
- **范围内**：ANCS client（服务发现、订阅、NS/DS 接收、分片重组、属性请求）、ANCS Solicitation 广播、被动配对。
- **范围外**：BLE HID Unicode `0x10` 共存（.ino 的 HID 部分不做）、不接入 CarDashboard 主工程、不改 MotoNav 业务代码。
- **能力边界**：助手只建工程 + 静态自检；**编译/烧录/iPhone 真机测试由用户本地执行**（项目铁律）。

## 3. 底子与工程位置

- **底子**：复制 `D:/Espressif/v5.5.6/esp-idf/examples/bluetooth/nimble/ble_ancs` 全部文件。
- **新工程位置**：`F:/develop/workbench/esp32/S3/CarDashboard/ancs-nimble-verify/`（独立 IDF 工程，不嵌套进 MotoNav-1.75C-IDF，避免 CMake 干扰）。
- target：esp32s3（用户板子）、flash 参数沿用测试板实际（日志显示检测到 32MB，但 image header 2MB；用默认 2MB 分区即可，ANCS 固件很小）。

## 4. 具体改动点（均在复制后的新工程内）

| # | 文件 | 改动 | 对应 .ino 逻辑 |
|---|---|---|---|
| 1 | `main/main.c` 广播配置 `ble_ancs_advertise()` | `fields.uuids16` 从 `{0x1811}` 改为 `{0x1812}`(HID) + `{0x180F}`(电池)，新增 `fields.sol_uuids128` = `&APPLE_NC_UUID`（AD type 0x15，让 iOS 认出通知消费者并弹「允许通知」）; name 设 `iHIDCore-ANCS` | README 三大坑之 #2 |
| 2 | `main/main.c` `BLE_GAP_EVENT_CONNECT` | 移除 `ble_gap_security_initiate()` 主动配对（Apple 23.10 禁止连接即配对） | 被动配对 |
| 3 | `main/main.c` `app_main` 安全配置 | `sm_sc=0` → `1`（Secure Connections）；`sm_io_cap=BLE_HS_IO_NO_INPUT_OUTPUT`、`sm_mitm=0`、`sm_bonding=1`、key dist 加 IRK（`BLE_SM_PAIR_KEY_DIST_ID`），与 .ino `setSecurityAuth(true,false,true)` 对齐 | 认证参数 |
| 4 | `main/main.c` `BLE_GAP_EVENT_ENC_CHANGE` | 保持现状：加密成功后 `ble_gattc_disc_svc_by_uuid(APPLE_NC_UUID)` 触发服务发现（被动配对下由 iOS 发起配对后进入此处） | 事件驱动 |
| 5 | `main/ble_ancs.c` 属性请求 | 按 EventFlags `0x08`/`0x10` 动态请求 `0x06`(PositiveActionLabel)/`0x07`(NegativeActionLabel)，避免 iOS 静默拒绝整条 GetNotificationAttributes | README 三大坑之 #3 |
| 6 | 固件标记 | `app_main` 加一条独特启动打印 `ANCS NIMBLE VERIFY BUILD 20261210`，用于确认烧的是新工程 | 诊断辅助 |

> 注 #2：NimBLE 示例把「服务发现」挂在 `ENC_CHANGE` 上。移除主动配对后，若 iOS 因 Solicitation 主动发起配对→链路加密→`ENC_CHANGE`→服务发现，链路完整；若 iOS 不主动配对，则不会进 `ENC_CHANGE`（需实测观察）。这是本次验证的核心假设。

## 5. 验证方法（用户执行）

1. 新工程下 `idf.py set-target esp32s3` → `idf.py -p COM3 flash monitor`
2. 启动看到 `ANCS NIMBLE VERIFY BUILD 20261210` 证明固件正确
3. iPhone 设置→蓝牙→搜 `iHIDCore-ANCS`→配对（Just Works，无密码）
4. 观察串口关键行：
   - `connection established` + `encryption change event; status=0`
   - `Find Apple ...` / 服务发现成功（示例用 `ble_ancs_print_conn_desc`）
   - NS 通知：`NOTIFY_RX: ... notification_source`
   - 手机发微信/短信，串口打出通知属性
5. 成功判据：**iOS 出现 ⓘ /「共享系统通知」开关且不 30s 断链 + 串口收到通知**。

## 6. 风险与预案

- **风险 A：iOS 不主动配对**（被动配对无 `ENC_CHANGE`）→ 链路不加密、服务发现不触发。预案：恢复一个**可编译宏开关** `ACTIVE_PAIR_FALLBACK`，打开时在 CONNECT 里延迟 500ms 主动 `ble_gap_security_initiate()`——NimBLE 主动配对行为可能与 Bluedroid 不同，值得对比。（方案阶段先把开关位留好，默认关闭。）
- **风险 B：iOS 对纯 ANCS client（无 HID Server）不弹「允许通知」**。.ino 是 HID+ANCS 共存，配对触发可能有 HID 因素。若 B 成立，需退回「完整复刻 ANCS+HID」范围（用户已选不做，届时再议）。
- **风险 C：NimBLE 示例的安全参数与 Solicitation 组合在 iOS 27 上仍需 bond 认证**。实测为准，日志定位。

## 7. 用户确认记录

- 2026-12-10 14:17：用户在「只验证 ANCS 收通知 / 完整复刻 ANCS+HID」中选**前者**。
- 2026-12-10 14:25：用户确认「按方案建工程，位置 OK」。

## 7.5 实施记录（14:26~14:29）

- 工程复制：`ancs-nimble-verify/`（复制自 IDF 自带 `examples/bluetooth/nimble/ble_ancs`，9 个文件）。
- **实际只改 2 个文件**（`main/main.c`、`main/Kconfig.projbuild`），与方案 6 处改动对应；`ble_ancs.c`/`ble_ancs.h`/CMakeLists/sdkconfig.defaults 与原始示例逐字一致（diff 确认）。
- main.c 改动：
  1. 顶部加 `ACTIVE_PAIR_FALLBACK` 宏（基于 `CONFIG_EXAMPLE_ACTIVE_PAIR_FALLBACK`，默认 0）
  2. 广播 `uuids16` 从 `{0x1811}` → `{0x1812, 0x180F}`；新增 `sol_uuids128=&APPLE_NC_UUID` + `sol_num_uuids128=1`（AD type 0x15）
  3. CONNECT 事件：默认走被动分支（只打日志不发起 security），fallback 分支保留主动 `ble_gap_security_initiate()`
  4. ENC_CHANGE：服务发现前加 `PLAN-060: link encrypted` 日志
  5. NS 回调：按 `om_data[1]` flags 动态构造 `dyn_attr[8]`（基础 6 个 + 条件动作标签），`num_attr` 传给 `ble_get_notification_attributes`
  6. app_main：`sm_bonding=1/sm_mitm=0/sm_io_cap=BLE_HS_IO_NO_INPUT_OUTPUT/KEY_DIST ENC|ID/sm_sc=1`、设备名 `iHIDCore-ANCS`、启动标记 `ANCS NIMBLE VERIFY BUILD 20261210`
- Kconfig.projbuild：新增 `EXAMPLE_ACTIVE_PAIR_FALLBACK` bool 选项（默认 n）。
- 静态自检：所有用到的枚举/字段（`sol_uuids128`/`BLE_HS_ADV_TYPE_SOL_UUIDS128=0x15`/`sm_sc`/`sm_io_cap`/`BLE_HS_IO_NO_INPUT_OUTPUT=0x03`/`BLE_SM_PAIR_KEY_DIST_ID=0x02`/`EventFlagPositiveAction`/`attr_date_index`）在 IDF 5.5.6 头文件确认；括号平衡（main.c {}()[] 全 0）；宏开关 `#if defined &&` 写法兼容 Kconfig y/n 两态；dyn_attr[8] 容量=6 基础+2 动作标签无溢出；未编译（铁律）。

## 8. 台账联动

- 新建 T-083 条目跟踪本验证工程（与 T-082 关联）；本方案实施后 T-083 转「待验收」，跑通结论回写 T-082。
