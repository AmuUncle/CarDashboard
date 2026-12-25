# PLAN-027：ANCS 协议层对齐参考实现（保 iOS App 蓝牙零回归）

> 状态：**代码已落地，待用户本地编译/烧录验收**（未编译、未烧录、未提交）。
> 分支：`ios-ancs`。父计划：PLAN-026。参考工程：`ANCS-ESP32-main`（用户真机 iPhoneH 验证通过）。
> 用户决策（2026-12-25）：① 先保 MITM 配对、只修协议层；② 协议全量增强、只读通知（不做 PerformAction）；③ **不能影响原有 iOS App 蓝牙功能**。

## 1. 背景与真机证据

用户本地运行 `ANCS-ESP32-main` 的真机日志（iPhoneH，04:bc:6d:b1:cd:18）证明整条 ANCS 链路可用：

- 服务发现 / CCCD 订阅 / Control Point 属性请求 / Data Source 分包重组全部正常；
- `GetAppAttributes` 拿到真实中文应用名（海马爸比、中国联通、信息、微信、电话）；
- `Date`、`Subtitle`（来电归属地）、`Actions`（`[接听]/[拒绝]`、`[] / [清除]`）全部拿到；
- 电量订阅生效（83% → 84%）；
- 订阅 NS 后 iOS 重放历史通知（uid 71~76 带 `PreExisting|Silent`），随后才是实时通知；
- 几乎每条通知带 `NegativeAction`，来电/未接带 `PositiveAction`；
- 串口逐条打印完整 ANCS 块时出现 `Writing to serial is timing out`，故 HYC 侧日志必须精简。

结论：PLAN-026 的「CP 请求缩至最小属性集做 A/B」可以结束，协议层可一次做到完整属性与显示名缓存。

## 2. 兼容性红线（硬约束，改动前后逐项核对）

| 项 | 要求 | 核对结果 |
|---|---|---|
| 广播 AD/ScanRsp | `fig_bt_adv.c` 一字不改（AD=HID 0x1812 + ANCS Solicitation 0x15；RSP=NUS 128-bit + `HYC-XXXX`） | 未改动 |
| NUS GATT Server | `fig_bt_gatt.c` 不改，BLE 命令解析/上行节流/`logring` 推流不变 | 未改动 |
| 配对参数 | `fig_bt.c` 的 `BLE_HS_IO_DISPLAY_ONLY`、`sm_mitm=1`、主动 `ble_gap_security_initiate()`、6 位 Passkey 显示/确认流程不变 | 未改动 |
| sdkconfig | `sdkconfig.defaults` 不改（`MAX_CONNECTIONS=1`、`GATT_MAX_PROCS=4`、`ATT_PREFERRED_MTU=517`） | 未改动 |
| 帧循环 | `fig_bt_pump()` 只在原位置调用 `fig_bt_ancs_pump()`，每帧有界（≤6 包）非阻塞 | 未改动 |
| 控制台 | `ancs` 命令保留，仅扩展状态字段 | 仅扩展输出 |

## 3. 对照参考实现的逐项修订

| 点 | PLAN-026 原实现 | 本次修订（对齐 `ancs_client.cc`） |
|---|---|---|
| GATT 发现 | `chr_cb` 内对 NS/DS 各直接 `disc_all_dscs`，并发过程；`svc_cb` 未区分 EDONE 结束回调 | 严格串行状态机 `ST_DISC_SVC → ST_DISC_CHRS → ST_DISC_DSC_DS → ST_SUB_DS → ST_DISC_DSC_NS → ST_SUB_NS → ST_READY`；每阶段收到 `BLE_HS_EDONE` 后才启动下一过程；描述符结束句柄用 `chr_end_handle()`（下一个 def_handle−1） |
| 订阅顺序 | NS 在前、DS 在后 | **先 DS、后 NS**（订阅 NS 会触发 iOS 重放已有通知） |
| 服务发现失败 | 认证成功时只试一次 | `ble_npl_callout` 每 5 s 重试，最多 12 次（60 s），并打印「打开共享系统通知」提示 |
| CP 请求 | `request_attrs()` 在帧循环直接 `ble_gattc_write_flat`，无队列/无超时 | 8 槽 CP 队列 + 单条 in-flight + 5 s 超时；`ble_gattc_*` 全部留在 NimBLE host task，由 NPL event 驱动（带 `s_cp_ev_queued` 防重复入队） |
| 属性请求 | 仅 AppIdentifier(0)+Title(1,max40)，正文恒空 | AppIdentifier(0)、Title(1,64)、Subtitle(2,64)、Message(3,128)、MessageSize(4)、Date(5)，并按 `EventFlags` 动态附加 PositiveActionLabel(6)/NegativeActionLabel(7) |
| App 显示名 | 硬编码英文匹配 5 个 Bundle ID | `GetAppAttributes` 查询 + 16 槽 PSRAM 缓存（跨重连保留），回退链：缓存 → 硬编码映射 → Title → 分类中文名；不阻塞首条上屏（首条先回退名，异步预热缓存） |
| DS 分片重组 | 768 B PSRAM，按 `s_ds_len==0` 判断完成（跨包会误判） | 1024 B PSRAM，按**属性计数**判断完成（6+Pos+Neg），不完整尾部保留等下一包；`CommandID=1` 的 App 属性响应单独解析 |
| 队列包长 | 8×256 B | 6×512 B（适配 `ATT_PREFERRED_MTU=517`，DS 单包可能 >256 B） |
| 去重 | 仅过滤 `PREEXIST`/`SILENT` 标志 | 追加 64 个已上报 UID 的环形去重 |
| 文本截断 | CP 侧 `utf8_copy`，`notify.c` 仍 `snprintf` 直接截 | `fig_bt_ancs.c` 与 `notify.c` 均 UTF-8 边界安全，正文按「Title：Message」拼接，Message 被截断时补「…」 |
| 日志 | 每条 NS/DS/CP 均 `ESP_LOGI` | 仅状态变化/错误/每通知一行 `notify uid=... title=...`；`ancs` 命令输出 `state/available/subscribed/events/ds_packets/notifies/last_uid/retries` |

## 4. 线程模型与内存预算

- **NimBLE host task**：GATT 发现/订阅状态机、CP 队列出队与 `ble_gattc_write_flat`、重试 callout、写回调；`s_q` 与 `s_cp_q` 由 `portMUX_TYPE` 保护。
- **帧循环（core0 UI 任务）**：`fig_bt_ancs_pump()` 每帧最多消费 6 个 NS/DS 包，做 DS 重组、属性解析、`fig_notify()`；CP 入队只写内存 + `ble_npl_eventq_put` 投递事件，不直接调 `ble_gattc_*`。
- **内存增量**（PLAN-020 目标：Internal 剩余 ≥80K / 最低 ≥40K；PSRAM 剩余 ≥1536K / 最低 ≥1024K）：
  - Internal DRAM 静态 ≈ 4.3 KiB（`s_q` 3.1K + `s_cp_q`/`s_cp_active` 0.5K + `s_note` 0.28K + UID 去重 0.25K + 句柄/事件/标量 ≈0.2K），比原版约 +2.0 KiB；
  - PSRAM 按需 ≈ 2.2 KiB（`s_ds_buf` 1K + 16 槽 `s_app_cache` 1.15K），比原版约 +1.4 KiB；断链释放 `s_ds_buf`，保留 `s_app_cache`。

## 5. 改动文件

- `HYC/components/figos/bt/fig_bt_ancs.c`：协议层重写（串行状态机、CP 队列、完整属性、App 显示名缓存、DS 计数解析、UID 去重、UTF-8 安全、精简日志）。
- `HYC/components/figos/sys/notify.c`：`keep()` 与 `fig_notify_with()` 的 `snprintf` 改为 UTF-8 边界安全 `utf8_copy()`（履行 PLAN-026 §2.4）。

## 6. 验收标准（用户本地执行）

1. **原有 iOS App 蓝牙零回归（优先）**：`ble` 显示 `connected=1 authenticated=1 subscribed=1 bonds=1`；`#TIME` 校时成功；App 扫描发现/连接/配对/导航/巡航/天气/远程日志全部正常；无新增配对弹窗或重配要求。
2. **ANCS 状态**：iPhone 打开「显示通知/共享系统通知」后，`ancs` 显示 `state=7 available=1 subscribed=2`；未打开时每 5 s 重试并有明确日志提示。
3. **通知内容**：微信/短信/来电弹出顶部横幅，标题为中文 App 名（首条后缓存生效），正文为「标题：内容」；无半个汉字、无空正文、无重复通知；历史 `PreExisting` 不刷屏；来电 `Important` 与普通通知均可正常显示。
4. **稳定性与内存**：连续通知、断链重连、锁屏/解锁后 ANCS 自动恢复；`$MEM` / `heap` 与 PLAN-020 基线对比无恶化（预期 internal +2 KiB、PSRAM +1.4 KiB）。

## 7. 真机验收反馈与显示修复（2026-12-25）

- **协议层结果**：用户真机编译烧录后反馈「可以显示了」——ANCS 通知已能上屏，顶部横幅中文正常。
- **发现问题**：右滑进入通知中心列表（`FIG_PAGE_NOTES`）后，通知卡片的标题与正文中文全部显示为方块（`.notdef`）。
- **根因**：`components/figos/sys/home.c` 的 `card_height()` 与 `note_item()` 把 `n->title` / `n->text` 交给拉丁字体角色 `FIG_TYPE_TITLE_MEDIUM` / `FIG_TYPE_BODY_MEDIUM`（Google Sans Flex 子集，无中文字形）；同页的「通知」表头、App 名、时间、页脚、空状态以及顶部横幅 `notify.c` 均已使用 `FIG_TYPE_CN_*`，所以只有卡片标题/正文变方块。
- **字库核对**：`tools/fonts/3500+symbols.txt`（3733 字）对用户真机日志中的 164 个不同汉字覆盖率 100%（缺失 0），无需重建字库或补字。
- **修复**：`home.c` 四处字体角色改为 `FIG_TYPE_CN_TITLE_MEDIUM` / `FIG_TYPE_CN_BODY_MEDIUM`，`card_height()` 与 `note_item()` 保持同一角色以免行高不一致导致裁切。仅改 4 行，不触碰 BLE/广播/配对/CMake/分区。
- **复验**：重新编译烧录后右滑通知中心，确认卡片标题与正文中文正常、无裁切；若个别生僻字仍为方块，再按 `tools/cn.conf` 思路补字重建 `HarmonyOSSansSC-24.ttf`（不改字体角色）。
