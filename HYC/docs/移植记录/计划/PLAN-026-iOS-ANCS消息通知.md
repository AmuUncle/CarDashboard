# PLAN-026：iOS ANCS 消息通知接入（HYC 固件）

> 文档类型：**实施计划草案**，待用户审核后实施。分支：`ios-ancs`。
> 目标：让 iPhone 的系统通知（微信/短信/邮件等）通过 ANCS 推送到 HYC 圆屏，显示为**顶部横幅 + 通知列表**（复用现有 `fig_notify`），不做来电整屏页。
> 范围：仅 HYC 固件 BLE 层；iOS App 核心功能无需改动。

## 1. 架构与前提

- 链路：设备同时是 **GATT Server（NUS，Peripheral）** 与 **GATT Client（ANCS，读 iPhone 的系统服务）**，共用同一条已加密认证的连接；`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1` 已满足，无需增加连接数。
- SDK：`sdkconfig` 已开 `CONFIG_BT_NIMBLE_GATT_CLIENT=y`、`CONFIG_BT_NIMBLE_ROLE_CENTRAL=y`、`CONFIG_BT_NIMBLE_SM_SC=y`。
- 配对：HYC 现有 `sm_mitm=1` + `BLE_HS_IO_DISPLAY_ONLY`（屏显 6 位 Passkey，authenticated pairing）满足 ANCS 对认证链路的要求；**先保留主动 `ble_gap_security_initiate()` 做 A/B**，若 iPhone 仍不发布 ANCS 再切被动配对。
- 关键前提：广播 AD 包必须包含 **ANCS Service Solicitation（AD Type `0x15`，18 B，UUID `7905F431-B5CE-4E99-A40F-4B1E122D00D0`）** 与 HID `0x1812`，否则 iPhone 不显示「显示通知」开关、不发布 ANCS 服务。

## 2. 修改清单

### 2.1 `components/figos/bt/fig_bt_adv.c`｜广播重构
- AD（≤31 B）：`flags(3) + HID 0x1812(4) + sol_uuids128(18) = 25 B`（可加 Battery `0x180F` 到 29 B；**去掉 appearance**，因为加上会到 30–34 B 且 iOS 识别通知配件靠 HID + Solicitation）。
  - `fields.sol_uuids128 = &APPLE_NC_UUID; fields.sol_num_uuids128 = 1;`
- ScanRsp（≤31 B）：`NUS 128-bit UUID(18) + 设备名 "HYC-XXXX"(9) = 27 B`（可加 TX power 3 B = 30 B）。
- 删除「fields full 静默降级」逻辑：若 `ble_gap_adv_set_fields` 失败，直接报错并停止启动，避免丢掉 Solicitation 后仍正常广播导致误判。
- iOS `BleLink.swift` 按 NUS UUID `6e400001` 扫描，CoreBluetooth 会读 AD + ScanRsp，NUS 移到 ScanRsp 后仍可被发现（需真机验证）。

### 2.2 新增 `components/figos/bt/fig_bt_ancs.c`｜NimBLE GATT Client
参考 IDF `examples/bluetooth/nimble/ble_ancs`（工作区副本 `ancs-nimble-verify/main/ble_ancs.c`、`main.c`），按 HYC「回调只入队、帧循环处理」模型重写：
- 认证完成（`BLE_GAP_EVENT_ENC_CHANGE` 且加密+认证成功）后，由 `fig_bt_ancs_start(conn_handle)` 发起 `ble_gattc_disc_svc_by_uuid(APPLE_NC_UUID)`。
- 服务发现 → `ble_gattc_disc_all_chrs` 找到三特征：
  - Notification Source `9FBF120D-6301-42D9-8C58-25E699A21DBD`（N）
  - Control Point `69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9`（W）
  - Data Source `22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB`（N）
- `ble_gattc_disc_all_dscs` + `ble_gattc_write_flat` 写 CCCD `0x01,0x00` 订阅 NS / DS。
- `BLE_GAP_EVENT_NOTIFY_RX`：按 attr_handle 分发，只把原始字节帧入固定环形小队列（internal DRAM，复用 `fig_bt_rx_msg_t` 风格，约 8 槽 × 256 B = 2 KiB），不做 UI、不发 HCI。
- 帧循环 `fig_bt_ancs_pump()`（由 `fig_bt_pump()` 调用）：
  - NS 8 字节：`EventID(0 新增/1 修改/2 移除) | EventFlags | CategoryID | CategoryCount | NotificationUID(小端 4B)`。只处理 `EventIDNotificationAdded`，忽略 `EventFlagPreExisting`（避免连接瞬间刷历史通知）。
  - 按 `EventFlags` 动态组 `GetNotificationAttributes` 命令（CommandID `0x00` + UID 4B + 属性列表），请求 `AppIdentifier(0)`、`Title(1, maxlen)`、`Message(3, maxlen)`；仅当 `EventFlagPositiveAction/NegativeAction` 置位时请求 `0x06/0x07`（否则 iOS 会拒绝整包）。
  - DS 响应按 `CommandID(1B) + UID(4B) + [AttributeID(1B) + Len(2B 小端) + Value]` 解析，支持跨包分片重组（同 UID）。
  - 组装完成后调 `fig_notify(NULL, title, text, NULL, NULL)`：title 取 App 名/分类中文名，text 取 Title + Message（UTF-8 安全截断到 `title[48]` / `text[120]`）；`fig_notify` 自带 4 s 顶部横幅 + 最近 20 条通知列表。
  - 不执行 `PerformNotificationAction`（只读通知，不接听/不回复）。

### 2.3 `components/figos/bt/fig_bt.c`｜GAP 分发与诊断
- `fig_bt_gap_event()` 增加 `BLE_GAP_EVENT_NOTIFY_RX` 分发给 `fig_bt_ancs_notify_rx()`；`ENC_CHANGE` 成功分支调用 `fig_bt_ancs_start()`；`DISCONNECT` 调用 `fig_bt_ancs_reset()` 清订阅/重组/队列。
- `fig_bt_diag()` 扩展输出 ANCS 状态；新增 `ancs` 控制台命令打印真实状态（`enabled / available / step / subscribed / events / last_uid`），不写死提示文案。

### 2.4 构建与呈现层
- `components/figos/bt/CMakeLists.txt`、`components/figos/CMakeLists.txt`：加入 `bt/fig_bt_ancs.c`；`bt/include/fig_bt_internal.h` 声明接口。HOST 不编译 `bt/`，不受影响。
- `components/figos/sys/notify.c`：`title/text` 截断改为 UTF-8 边界安全（避免中文半字符）；`fig_notify` 其余逻辑不动。
- `os.c`：`fig_bt_pump()` 已每帧调用，仅在其内部接入 `fig_bt_ancs_pump()`，无需改帧循环。

### 2.5 iOS App
- **核心功能零改动**：ANCS 由 iOS 系统直接推送，不需要 App 代码或 `UNUserNotificationCenter` 授权；`Info.plist` 蓝牙权限与后台模式已具备。
- 可选（验收后按需）：`ScreenSettings.swift` 增加引导文案「iPhone 设置 → 蓝牙 → 圆屏 → 打开『显示通知』」。

## 3. 阶段与验收标准
1. **阶段 1｜广播**：烧录后 `ble` 控制台正常；iPhone 设置 → 蓝牙 → 圆屏详情页出现「显示通知」开关；iOS `BleLink` 仍能发现/连接/配对/收导航与巡航数据（零回归）。
2. **阶段 2｜GATT Client**：打开「显示通知」后，`ancs` 命令显示 `available=1 subscribed=1`；日志出现服务发现与 CCCD 订阅成功。
3. **阶段 3｜上屏**：iPhone 发微信/短信，圆屏 4 s 内弹出顶部横幅（App 名 + 内容摘要），右滑通知列表可查最近 20 条；静默通知（如已读同步、预存在）不刷屏。
4. **阶段 4｜稳定性**：断链重连、锁屏/解锁、多次配对后 ANCS 状态自动恢复；`heap` / `info` 检查 internal RAM 与 PSRAM 无恶化（PLAN-020 指标达标）。

## 4. 风险与资源影响
- **广播 31 B 硬上限**：`0x15` 必须在 AD；NUS UUID 移到 ScanRsp 后需真机确认 iOS App 扫描正常。
- **配对策略**：若 MITM Passkey 主动配对下 iOS 仍不发布 ANCS，切换为被动配对 A/B（等 iOS 看到 Solicitation 后发起认证）。
- **内存**：ANCS 队列固定 8×256 B ≈ 2 KiB internal DRAM；DS 重组缓冲放 PSRAM 小池（≤2 KiB），对 PLAN-020 指标影响可忽略。
- **无动态任务、无阻塞**：全部在 NimBLE host task 入队 + 帧循环消费。
