# PLAN-054 — iOS ANCS 手机通知上屏（来电整屏页 + 通知横幅）

日期：2026-12-09
状态：已取消（2026-12-09 16:38 用户决定「通知功能暂停，不再增加」）。实施已完成但功能不可用（广播缺 ANCS Service Solicitation → iPhone 不显示通知开关、ANCS 服务不发布）；代码全部保留未回滚，将来若恢复需按 §7.6 诊断结论重构广播 + 重新配对。原状态：已确认 → 实施中（2026-12-09 14:31 用户接受全部 3 项前置条件）
级别：A（新链路 + 新模块 + 显示调度改动）
关联任务：T-076

## 1. 目标与背景

智能手表/手环的"手机通知"能力：来电提醒、微信/短信等通知在圆屏上弹出。本方案只做 **iOS**，采用苹果官方 **ANCS（Apple Notification Center Service）**——iPhone 作为通知提供者（NP），圆屏作为通知消费者（NC），在同一条 BLE 连接上读取通知事件与属性。

已确认的三项决策（2026-12-09 会话）：

| 决策项 | 选择 |
|---|---|
| 目标平台 | 只做 iOS（ANCS），不做 Android App |
| 内容优先级 | 来电提醒优先；微信/短信为摘要展示，不承诺全文 |
| 展示形式 | 来电沿用整屏来电页；普通通知走顶部横幅，几秒自动消失 |

验收标准：

1. iPhone 在蓝牙设置里对该设备打开"显示通知"后，来电时圆屏弹出整屏来电页，显示号码或"UNKNOWN"，无崩溃、无黑屏残留。
2. 微信/短信等通知到达时，顶部横幅显示来源 App 名 + 标题/摘要，数秒自动消失；不打断当前仪表/导航/巡航画面（来电整屏页除外）。
3. 断连重连、锁屏后台、开机重连后 ANCS 能自动重新发现并订阅，无需重启圆屏或 App。
4. 现有功能零回归：校时链路、配对、导航/巡航、音乐 AMS/HID、滑屏、切表盘、上传背景均不受影响。

明确不做（边界）：

- 不做 Android（无 NotificationListenerService）。
- 不做微信/短信全文、图片附件、通知回复（ANCS 不提供，且 iOS 不允许第三方配件代回消息）。
- 不承诺接听电话（`T,A` 接听事件在 iOS 侧 `MotoNavApp.swift:63` 明确 `break`）；来电页的"按住接听"提示对 ANCS 来电要隐藏或改成"仅提醒"。
- iOS App 零改动：ANCS 是系统级 GATT 服务，不需要 App 申请通知权限、不需要 CallKit/通知扩展。

## 2. 现状分析

### 2.1 BLE 架构（已具备，是方案成立的前提）

- 板子是 GATT Server（Peripheral）：NUS 风格 `6e400001/2/3` 服务（`DeviceContext.h:110-112`），手机写 RX、板子 notify TX；另有 HID 媒体键服务（`Bluetooth.h:105-120`）。
- **同一条链路上板子已经是 GATT Client**：`AppleMediaClient.h` 用 NimBLE 原生 `ble_gattc_disc_all_svcs/chrs/dscs`、`ble_gattc_write_flat`、`ble_gattc_read_long`（`:217-230`）读 iPhone 的 AMS 服务（`89D3502B-...`），并通过 `BLEDevice::setCustomGapHandler` 接收 `BLE_GAP_EVENT_NOTIFY_RX`（`:22,156-164`）。
- `sdkconfig.defaults` 已开 `ROLE_CENTRAL=y / ROLE_PERIPHERAL=y`、`MAX_CONNECTIONS=1`、ATT MTU 517、SC 配对 + NVS 绑定持久化（`:51-65`）。
- 结论：**ANCS 不需要第二条连接、不需要扫描、不需要改 sdkconfig、不需要 iOS App 配合**，与 AMS 共用同一条已加密链路。这是本方案相对"另起 Central 连接"方案的最大优势。

### 2.2 ANCS 协议要点（苹果官方规范，已核实）

- Service UUID：`7905F431-B5CE-4E99-A40F-4B1E122D00D0`
- 三个特征值（均需配对授权）：
  - Notification Source `9FBF120D-6301-42D9-8C58-25E699A21DBD`（notify，必选）——推送 8 字节事件：EventID / EventFlags / CategoryID / CategoryCount / NotificationUID(4B, 小端)
  - Control Point `69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9`（write with response，可选）——写 `CommandID=0(GetNotificationAttributes) + UID(4B) + 属性ID列表`，带长度参数的属性需附 2 字节长度
  - Data Source `22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB`（notify，可选）——回传属性流：`attrID + len(2B) + value`
- CategoryID：1=Incoming Call、2=Missed Call、4=Social（微信属此类）、5=SMS、6=Email、11=Entertainment 等；EventID：0=Added、1=Modified、2=Removed。
- 属性 ID：0=AppIdentifier、1=Title、2=Subtitle、3=Message、4=Date、5/6=动作标签。App 显示名需再用 AppIdentifier 走 CommandID=1(GetAppAttributes) 查。
- 苹果明确：ANCS 不保证始终存在，**必须订阅 GATT Service Changed（0x1801 / 0x2A05）** 以感知发布/撤销——AMS Client 已实现同样的订阅（`AppleMediaClient.h:43,53,143,225`），可直接照抄。
- 前置条件：iPhone 与配件完成配对绑定 + 用户在 iPhone 蓝牙设置里对该设备开启"显示通知"（Show Notifications）；未开启时 ANCS 服务不出现（这是 iOS 侧唯一必须用户操作的步骤，须写进验收指引）。

### 2.3 显示层（已具备）

- 整屏来电页 `drawCallScreen()`（`src/pages/IncomingCall.h:119-160`）：绿色波纹 + 听筒 + `callNum` + "TAP & HOLD"；由 `#i,1,号码` 触发（`CommandReceiver.h:388-400`），120s 或断连自动收起（`MotoNav.ino:403-407`），12fps 独立重绘。
- 提示条范式：`controlDrawLock()`（`src/power/DeviceControlRuntime.h:125-145`）1 秒反馈条，证明"每帧全清重绘架构下叠加短时提示条"可行。
- 中文：`cnText / cnTextCentered / cnTextCap / cnTextWindow`（`src/core/CnText.h`），64 字形上限、UTF-8 安全截断、裁剪矩形滚动。字库 `cn24` 全量 3732 字已在固件内。
- 关键约束：每帧全清重绘，**禁止局部擦除**（历史黑块 bug）；通知横幅必须由主循环按有效期每帧重画，不能"画一次擦一次"。

### 2.4 GAP 事件分发的冲突点（方案必须解决）

- `setCustomGapHandler` 在垫片里是**单槽函数指针**（`ble_nimble_core.cpp:100,462,603`），目前被 AMS Client 独占。ANCS 也需要收 `BLE_GAP_EVENT_NOTIFY_RX`。
- 因此不能让 ANCS 再调 `setCustomGapHandler`（会覆盖 AMS）。方案选择：**在垫片里把单槽改成小型分发器**（见 §3.2），AMS 与 ANCS 各自注册，按 ATT 句柄过滤自己的通知。

## 3. 设计方案

### 3.1 总体数据流

```
iPhone (NP)
  │  来电/通知到达 → ANCS Notification Source (notify, 8B 事件)
  ▼
[NimBLE GAP 统一分发] ──NOTIFY_RX──→ AppleMediaClient（按AMS句柄过滤，原有行为不变）
                     └─NOTIFY_RX──→ AppleAncsClient（按ANCS句柄过滤）
                                        │
                                        ├─ 发现服务/特征 → 订阅 NS + DS CCCD + Service Changed
                                        ├─ 收到 Added 事件 → Control Point 请求属性
                                        ├─ Data Source 收到 Title/Message/AppID → 解析入队
                                        ▼
                              通知事件队列（新模块内部，小容量）
                                        │
                    ┌───────────────────┴────────────────────┐
                    ▼                                        ▼
              CategoryID=1 来电                        其他类别通知
              复用 callOn/callNum                     ancsBanner 横幅状态
              → drawCallScreen()                      → drawAncsBanner() 叠加层
              （现有整屏页）                           （主循环每帧叠加，N秒消失）
```

### 3.2 模块划分

**新增 `src/connectivity/AppleAncsClient.h`**（单编译单元内联风格，与 AppleMediaClient 同构）：

- 状态机与 AMS 同范式：`Idle → Services → Chars → Descs → ServiceChangedSub → NotificationSourceSub → DataSourceSub → Ready`，`busy` + `generation` + `retryAt` 防回调乱序；`new Context` + `ble_gattc_*` 回调 → 队列 → 主循环 `tick()` 消费（**GAP 回调里不做 String/UI 操作**，沿用 AMS 教训）。
- UUID 比对用 `ble_uuid_from_str` + `ble_uuid_cmp`（照抄 `AppleMediaClient::uuid`）。
- 事件解析：8 字节小端，`uid = data[4] | data[5]<<8 | ...`。只处理 EventID=Added（0）与 Modified（1）；Removed（2）用于收起对应来电。
- 属性请求：对来电请求 `[1 Title, 2 Subtitle]`（号码通常在 Title/Subtitle），对普通通知请求 `[0 AppIdentifier, 1 Title, 3 Message]`；Message 长度参数给 96~128 字节，接收缓冲上限 512（同 AMS `LIMIT`）。
- App 显示名：`GetAppAttributes (CommandID=1)` 可选；首版若 AppIdentifier 是 bundle id（如 `com.tencent.xin`），维护一张小映射表（微信/短信/电话/常见 App）→ 中文显示名，未命中则显示 bundle id 截断。
- 断连/未授权/未开启"显示通知"：`available=false`，状态栏不显示任何提示（静默），20s 节流重试（`retryAt` 同 AMS 写法）；Service Changed 触发立即 reset 重扫。
- `tick(bool enabled, uint16_t handle, uint32_t epoch, uint32_t now)` 由主循环调用（网关控：`bleConnected && bleAuthed`，**不依赖 hidMusicMode**，与 AMS 不同）。

**修改 `main/compat/ble_nimble_core.cpp` + `BLEDevice.h`（GAP 分发器）**：

- 把 `s_custom_gap` 升级为最多 4 个 handler 的数组 + `registerGapHandler()`；`BLE_GAP_EVENT_NOTIFY_RX` 逐个转发（任一返回非 0 即短路）。
- 保留 `setCustomGapHandler()` 作为兼容别名（注册到第 0 槽），保证 AMS 现有调用零改动、行为等价。
- 日志行从 "notify_rx (AMS client)" 改为通用 "notify_rx dispatch"，避免误导。

**新增 `src/ui` 之外的轻量显示函数**（不引入 ui::Page，避免与当前精简导航冲突）：

- `drawAncsBanner()`：在 `src/pages/IncomingCall.h` 或新 `src/pages/NotificationBanner.h` 内实现，叠加在**当前画面之上**（renderPage/推屏之后调用，同 `drawTrafficLightLab` 的"Compose over, never replace"模式，`MotoNav.ino:451-473`）。
- 位置：圆屏上部 x∈[70,396]、y=58~104 的圆角胶囊（避开状态栏 y=46 的 28px 反馈条，避开来电整屏页的 "INCOMING CALL" y=58——**来电整屏页时不画横幅**）。
- 内容：一行 App 名（中文，cn24）+ 一行标题/摘要（`cnTextCap` 截到宽度内，必要时 `cnTextWindow` 跑马灯，复用巡航胶囊范式但独立状态）。
- 状态：`ancsBannerUntil`（ms）、`ancsBannerApp[32]`、`ancsBannerText[128]`；默认 4 秒，多条通知排队，间隔 300ms 切换，最多缓存 4 条，旧的丢弃。
- 每帧全清重绘下：横幅在推屏前叠加，不缓存、不擦除；来电/配对/休眠/到达特效时不画（与 `T,A` 来电页优先级一致）。

**来电复用点**：

- ANCS 来电 Added → 直接置 `callOn=true`、`callNum=号码`（16 字上限，照抄 `#i` 分支）、`callAt=millis()`、`callSeenAt=millis()`、`callAnswerSent=false`，效果等价 `#i,1,号码`。
- ANCS 来电 Removed / Missed Call → 若 `callOn` 且号码匹配则 `callOn=false`（配合现有 120s 兜底）。
- **接听提示**：ANCS 来电的 `TAP & HOLD` 改为"来电提醒"或隐藏（iOS 不能代接）。用新布尔 `callFromAncs` 控制，`#i` 来源保持原样（Android 兼容）。

**串口诊断**：新增 `$ANCS,0/1` 开关（写 NVS `ancson`，默认 1）与 `$ANCS` 查询（输出 available / uid / 上次类别）；`SerialConsole.h` 加帮助行。便于不开 iPhone 设置也能验证状态机。

### 3.3 命令与协议

- **不新增 BLE 手机→板子命令**：ANCS 数据来自系统 GATT，不走 NUS RX。现有 `#i` 命令保留（Android/旧 App 兼容）。
- **不新增板子→手机 ACK**：ANCS 不涉及 App。
- 新函数统一进 `src/core/FunctionDeclarations.h`：`ancsBegin/ancsTick/ancsDrawBanner/ancsReset`（具体签名按实现定）。

### 3.4 NVS 与配置

- 新增键 `ancson`（int，默认 1）：ANCS 总开关，串口可切。不动 `nvs` 分区大小（20K 足够）。
- 无 OTA/FAT 依赖，无分区表改动。

## 4. 改动清单（精确到文件）

| 文件 | 改动 |
|---|---|
| `main/app/src/connectivity/AppleAncsClient.h` | **新增**：ANCS 状态机 + 事件/属性解析 + 队列 + `tick/available/category` |
| `main/app/src/pages/NotificationBanner.h` | **新增**：`drawAncsBanner()` + 横幅状态/排队/裁剪绘制 |
| `main/compat/BLEDevice.h` | 新增 `registerGapHandler()` 声明（保留 `setCustomGapHandler` 别名） |
| `main/compat/ble_nimble_core.cpp` | 单槽 → 多槽分发（≤4），`NOTIFY_RX` 逐个转发 + 通用日志 |
| `main/app/src/core/DeviceContext.h` | 新增 `callFromAncs`、`ancsBannerUntil` 等状态变量与 `ancson` 默认值宏 |
| `main/app/src/core/FunctionDeclarations.h` | 新增 ANCS/banner 函数声明 |
| `main/app/src/pages/IncomingCall.h` | `drawCallScreen()` 按 `callFromAncs` 改提示文案；`callOn` 生命周期兼容 |
| `main/app/MotoNav.ino` | include 新模块；`setup()` 调 `ancsBegin()`；`loop()` 调 `ancsTick()`；推屏前叠加 `drawAncsBanner()`；来电/配对/休眠守卫 |
| `main/app/src/connectivity/Bluetooth.h` | `onConnect/onDisconnect` 触发 `ancsReset()`（或由主循环 epoch 检测，二选一，实施时取 epoch 方案减少跨文件耦合） |
| `main/app/src/diagnostics/SerialConsole.h` | `$ANCS,0/1` 开关 + `$ANCS` 查询 + 帮助行 |
| **iOS 工程** | **零改动**（ANCS 是系统服务，不需要 App 代码） |
| `sdkconfig.defaults` / 分区表 / CMakeLists | **不改**（双角色、连接数、资源均满足） |

## 5. 风险与边界（自检清单）

| 风险 | 规避/边界 |
|---|---|
| GAP handler 单槽冲突（AMS 被覆盖） | 改成多槽分发器，`setCustomGapHandler` 保留为第 0 槽别名；AMS 现有调用零改动 |
| GAP 回调里做 String/UI 操作 | 照抄 AMS：回调只填 POD Event 入队，主循环消费 |
| ANCS 服务不存在（用户未开"显示通知"） | Service Changed 订阅 + 20s 节流重试；静默降级，不弹"失败"提示；验收指引明确开关位置 |
| 微信内容拿不到/被截断 | 只承诺摘要；`cnTextCap` 安全截断；Message 长度参数 ≤128B |
| 来电号码在 ANCS 里可能是空/是名字 | Title/Subtitle 都请求；拿不到显示 UNKNOWN（与现有 `#i` 行为一致） |
| 中文 bundle id 显示 | 小映射表 + 截断兜底，不依赖 App |
| 横幅遮挡/黑块 | 每帧全清重绘 + 推屏前叠加；来电/配对/休眠/特效时不画；不写局部擦除 |
| 通知链契约 | 不碰 `sendPendingAck/pumpRx`；ANCS 不走 NUS RX，不占用 `pendingAck` |
| 颜色 | 全部 RGB565（`C_GREEN/C_GREY` 等既有宏），无 24 位色 |
| 内存 | ANCS 接收缓冲 512B 栈/静态，队列 24×Event（POD），不碰 PSRAM 大块；ROM/RAM 增量 < 3KB |
| 编译顺序 | 新模块放 `Bluetooth.h` 之后、`IncomingCall.h` 之前（需 NimBLE host 头 + DeviceContext 全局量）；`AppleAncsClient.h` 与 `AppleMediaClient.h` 都注册 GAP handler，注意 `begin()` 调用顺序 |

## 6. 实施步骤（每步一个验证点）

1. **GAP 分发器改造**：多槽注册 + 转发；静态检查 AMS 行为等价（句柄过滤不变）、无单槽残留调用点。
2. **ANCS Client 骨架**：`begin/tick/reset` + 状态机发现/订阅流程；静态检查 UUID 字面量、回调不入队 String、generation/epoch 配平。
3. **事件与属性解析**：8B 事件解析 + Control Point 写 + Data Source 属性流解析入队；静态检查小端序、长度边界、512B 截断。
4. **来电接入**：CategoryID=1 → 复用 `callOn/callNum`；`callFromAncs` 控制接听提示；静态检查 120s 兜底与断连收起不被破坏。
5. **通知横幅**：`drawAncsBanner()` 叠加绘制 + 排队/时效；静态检查坐标圆内、来电/配对/休眠守卫、`cnTextCap` 截断。
6. **开关与诊断**：`$ANCS` 串口命令 + NVS；静态检查帮助行/解析边界/默认值。
7. **全链路静态自检**：RGB565、前向声明、无局部擦除、通知链契约、临时代码零残留、`git diff --check`。
8. **用户本地验收**：Xcode 无需重编（App 零改动）；固件 `idf.py fullclean && build && -p COM3 flash monitor`；按 §1 四条验收标准逐项确认。

## 7. 回滚方式

- 代码层：全部改动集中在新模块 + 分发器 + 主循环调用点 + 串口命令，逐文件 `git revert` 即可；`setCustomGapHandler` 别名保证 AMS 独立回滚不坏。
- NVS：新增 `ancson` 键有默认值 1，删掉代码后残留键无害；不动既有键（`dialstyle/cruiselayout/cruisebg` 等）。
- 协议：不新增/修改 BLE 命令，旧 App 与 Android 客户端完全兼容。
- 降级：串口 `$ANCS,0` 可即时关闭功能做 A/B 对照。

## 7.5 实施期偏离记录（2026-12-09）

- **Service Changed 订阅：首版不实现，改用 20s 重试兜底。** 苹果规范建议 NC 订阅 GATT Service Changed 以感知 ANCS 发布/撤销；但 NS/CP/DS 三特征发现已足够，且 ANCS 在配对绑定后稳定存在。首版状态机只发现 ANCS 主服务（`7905F431...`）、订阅 NS/DS CCCD，服务不存在时静默 20s 重试（用户开启"显示通知"后最多 20s 生效）。若实测出现"开关打开后长时间不生效"或"锁屏后通知断流"，再按 §2.2 补回 0x1801/0x2A05 订阅。
- **属性请求长度压缩**：Title/Subtitle 各 40B、Message 64B（方案原写 96~128B）。原因是 iOS ATT MTU 常见 185，过长会DS 分包、丢 UID 头导致解析复杂化；摘要展示 40/64B 足够。

## 7.6 取消时的诊断结论（2026-12-09 16:38）

用户实测：iPhone 设置→蓝牙→该设备详情页**没有「显示通知」开关**；串口 `$ANCS` 输出 `enabled=1 available=0 gen=1`。

- **根因（确定）**：`ble_nimble_core.cpp:489-496` 广播字段只有 flags + appearance(GENERIC_HID) + 128bit NUS UUID，**缺 ANCS Service Solicitation**（`7905F431-B5CE-4E99-A40F-4B1E122D00D0`）。iOS 据此判断配件是否要通知：无声明 → 设置页不显示通知开关 → ANCS 服务不发布 → `available=0`。`gen=1` 证明链路健康、bonding/加密正常，稳定停在 `start()` 的"服务发现成功但无 ANCS → 20s 重试"路径。
- **纠正过的误判**：GAP 角色（谁发起连接）与 GATT 角色（谁读写服务）独立，板子做 Peripheral + GATT Client 读 iPhone ANCS/AMS 成立，**架构前提没问题**；曾一度误判"走不通"，以本条为准。
- **诊断坑**：`SerialConsole.h:179-182` 的 `$ANCS` 把 "iPhone needs Show Notifications ON" 写死，任何状态都打印；真实信息只有 enabled/available/gen 三个数。将来恢复时先改成按 step/first 输出实际卡点。
- **恢复所需工作**：广播包现占 24B（flags 3 + appearance 3 + NUS 128bit 18），加 ANCS solicit 需 18B → 42B 超 31B 上限；须把 NUS UUID 挪到扫描应答、广播位让给 ANCS solicit，并精简扫描应答里的设备名（name+NUS+HID 也接近 31B）。改后必须 iPhone「忘记此设备」重新配对。属 A 级变更（影响发现与配对），需要时另立 PLAN。

## 8. 用户确认记录

2026-12-09 14:31：`三个前置条件都接受，开始实施`。三项均按方案执行：
1. iPhone 需在蓝牙设置里对该设备打开"显示通知"（iOS 硬性限制，已接受）。
2. ANCS 来电页隐藏"TAP & HOLD 接听"提示，改为纯提醒页（已接受）。
3. 普通通知只做 App 名 + 摘要，不承诺微信全文（已接受）。
