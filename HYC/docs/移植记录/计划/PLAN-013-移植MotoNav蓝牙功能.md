# PLAN-013 移植 MotoNav 蓝牙功能

状态：已完成（阶段 0～8 全部实施；用户本地 build/flash 实测配对连接与校时通过）  
验收：是（固件功能与内存验收用户本地实测通过；HOST golden 与 `figos check` 仍待用户环境）  
最后更新：2026-12-18  
前置参考：
- `docs/移植记录/蓝牙移植调研-参考.md`（MotoNav 蓝牙功能梳理）
- `MotoNav-1.75C-IDF/docs/BLE-固件与iOS-App通信协议.md`（**固件侧 BLE 通信权威协议**，UUID/命令/通知/_pairing 以此为准）
- `ios/MotoNav/BleLink.swift`、`PhoneClockSync.swift`、`BleHandshakeClock.swift`（手机端实际行为，适配依据）
前置依赖：PLAN-012（已验收）——设备已全离线，WiFi/lwIP/HTTP/Link 已移除；本计划在其上**新增 BLE**，不恢复任何 WiFi/网络依赖。

> 用户于 2026-12-18 审核并授权实施（"好的 开始实施吧"）。本计划按阶段推进；用户随后明确本轮**只需修改代码，不要编译**，并强调实现要多参考原 MotoNav 项目的配置与代码。烧录与 git 提交仍未授权。

## 0. 用户已确认的需求（2026-12-18，逐轮提问锁定）

| # | 决策 | 结论 |
|---|---|---|
| 1 | 功能边界 | **仅链路 + 校时**：扫描/连接/Passkey 配对/绑定/NUS 收发 + 心跳 `P` + 手机下发 `#TIME`。其余业务命令不接。 |
| 2 | 手机端 | **不改 MotoNav iOS APP**，HYC 固件**完全适配** `ios/MotoNav/BleLink.swift`。 |
| 3 | 校时语义 | **完全照 MotoNav**：本地时间 = `#TIME` 的 UTC秒 + 固定偏移秒，**不走 HYC 70 时区规则表**。 |
| 4 | 连接生命周期 | **照 MotoNav 全套**：2 分钟配对窗口（或无绑定设备时无限）、60 秒认证超时、断线异步重广播、NVS 最多 3 绑定、清 stale bond、`#UNPAIR`。 |
| 5 | 未实现命令 | **静默丢弃**（手机普通命令走 withoutResponse 写，不回包不卡住）。 |
| 6 | 认证门槛 | 设备认证后**只发 `U,1`，发三次（0.3/1.5/4 秒）**，不发任何 `CAP,*`（避免触发 `#AMS?`/音乐同步/G 功能等范围外流程）；另在收到 App 链路就绪首包 `#VER,<tag>` 时补发一次 `U,1`，覆盖 App 强退后重启固件、iOS bond 仍在但三次通告已错过的情况。 |
| 7 | 时段页 | 改成**宏日期时间配置页**：不允许手动设时间，完全靠 BLE 校时。 |
| 8 | 功能开关 | 新增**全局宏头文件 + sdkconfig 联动**（基础设施，后续功能可复用）。 |
| 9 | 宏的使用范围 | **本次只用宏屏蔽时间设置界面（保留其代码）**。其余代码删或留按实际情况判断，**不强制用宏**——用户并非要求"一律不删代码"，只在明确要求处才保留代码。 |

## 1. 目标与验收标准

**目标**：HYC 具备 BLE Peripheral 能力，手机（不改的 MotoNav iOS APP）可扫描 `HYC-XXXX`、连接、Passkey 配对与绑定、经 NUS 收发心跳与校时；设备认证后发 `U,1` 触发手机校时；断线可重连、重启后绑定仍在；引入 BLE 后内部 DMA/PSRAM 占用可接受、系统其余功能不退化。设备仍保持"无 WiFi/网络栈"。

**验收**：
- `idf.py build` 通过（ESP-IDF v5.5.6-dirty）；BLE 之外的本地功能逐屏正常。
- 手机按 NUS service UUID 扫到 `HYC-XXXX`、连接、屏显 6 位码完成配对；认证后设备发 `U,1`（三次），手机端 `verified=true` 并 `syncPhoneClock(force:true)`。
- 手机发心跳 `P`（设备静默刷新）、校时 `#TIME,<UTC秒>,<偏移秒>`（设备设时，本地时间=UTC+固定偏移）；时段页只读显示、无手动设置入口。
- 手机 `pushAll()` 补发的其余命令被静默丢弃，不崩、不弹错、不误动作。
- 断线异步重广播、可重连；重启后已配对手机免重复配对；未认证连接不收发业务数据、RX 写被 GATT 拒绝。
- `$MEM` 对比 PLAN-012 基线：内部 DMA 峰值落在 ~37 KB 量级、无内存告警；无"HCI 0x07 内存不足"广播降级。
- 串口 `@OK/@ERR`、现有 console 命令名与语义不变；新增 BLE console 命令仅在启用时注册。
- 全仓无 WiFi/lwIP/HTTP 依赖被重新引入；时间设置界面代码保留但被宏屏蔽（不可手动设时间）。

## 2. 关键事实（已核实：权威协议文档 + iOS 源码 + HYC 现状）

### 2.1 协议硬约束（来自权威协议文档）

| 项 | 值 / 行为 | 来源 |
|---|---|---|
| 角色 | 设备 Peripheral/GATT Server，手机 Central；NUS 风格双向 | 协议 §1 |
| Service UUID | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` | 协议 §2 / BleLink.swift:15 |
| RX UUID（手机→设备） | `6e400002-…`，WRITE/WRITE_NR/**WRITE_ENC|WRITE_AUTHEN**（配对后才可写） | 协议 §2 / BleLink.swift:16 |
| TX UUID（设备→手机） | `6e400003-…`，NOTIFY + CCCD 0x2902 | 协议 §2 / BleLink.swift:17 |
| 广播 | Service UUID + `0x1812`(HID) + Appearance GENERIC_HID + ScanRsp；设备名 `HYC-XXXX`（MAC 末两字节） | 协议 §2 |
| 链路参数 | MTU 517（请求值）、1M+2M PHY、数据长度 251 B | 协议 §2 |
| 接收架构 | BLE 回调线程只把字节压入 `rxq`（48 槽×512 B），主循环 `pumpRx()` 消费；`#f,`/`#q,` 例外在回调直接处理（本计划静默丢弃，无需例外） | 协议 §1 |
| 配对 | 主动 `ble_gap_security_initiate()`，IO_CAP_OUT(DISPLAY_ONLY)、6 位随机码每次重生成、MITM+SC、bonding | 协议 §2/§3.2 |
| 配对窗口 | 开机 2 分钟内**或当前无任何绑定设备时**；窗口外即便显示 passkey 也 `pairLocked=true` | 协议 §2/§3.2 |
| 认证门槛 | `encrypted && authenticated` 才置 `bleAuthed`；所有 TX/RX 要求 `bleConnected && bleAuthed` | 协议 §3.2/§7 |
| 认证后通告 | 固件原版发 `U,1` + 一组 `CAP,*`（0.3/1.5/4 秒三次）；**本计划按 §0-6 只发 `U,1`（三次）** | 协议 §3.3 / BleHandshakeClock.swift:7 |
| 断线 | `onDisconnect` 清状态 + **异步** `startAdvertisingAsync()`（同步调用会崩溃 T-121） | 协议 §3.4/§7 |
| `#UNPAIR` | 只删"其他"手机，保留当前连接 | 协议 §3.4/§7 |
| 心跳 `P` | 仅刷新 `lastRxMs`，不改状态；手机 oneShot 无应答 | 协议 §4.4 / BleLink.swift:367 |
| 电量上报 `V`（设备→手机） | `V,<pct>,<chg>,<usb>,<mv>`；已认证且 TX 已订阅时每 5 s 轮询，`pct/chg/usb` 变化立即发、否则 60 s 保活；`pct=-1`（连续 3 次读不到电池）让 App 清空电量。AXP2101 偶发单次失败沿用上次有效值，连续 3 次才判无电池 | MotoNav `BatteryPolling.h:35` / `BleLink.swift:881-885` |
| 校时 `#TIME` | `#TIME,<epochSeconds>,<tzOffsetSeconds>`；UTC 秒 `[1577836800,4102444800)`、offset `|x|≤14×3600`，越界整条丢弃 | 协议 §4.5 / PhoneClockSync.swift:10、HomeClock.h:21 |

### 2.2 手机端行为（来自 iOS 源码，适配依据）

- 认证判定：`BleAuthenticatedReply.accepts()` 接受 `U,1` 或任一 `CAP,*`（`BleHandshakeClock.swift:7`）→ **只发 `U,1` 即可让手机 `verified=true`**。
- 认证后手机触发 `syncPhoneClock(force:true)` + `pushAll()` + `Weather.shared.pushOnAuthenticated()`（`BleLink.swift:793-794`）→ 设备必须**先发 `U,1` 且已能收 `#TIME`**。
- 校时生成：`PhoneClockSync.swift:17` → `#TIME,<UTC秒>,<offset秒>`，offset 为手机当前固定时区偏移（秒，可负）。
- 普通命令走 `writeValue(withoutResponse)`（BleLink.swift:603），**无 ACK 等待** → 设备静默丢弃不会让手机卡住。
- `CAP,HID,1`→手机发 `#AMS?`、`CAP,LYR,1`→音乐同步、`CAP,GMOT/GLOG`→G 功能、`CAP,BLD,1`→建筑能力（BleLink.swift:796-813）→ **不发这些 CAP 是实现"仅链路+校时"的关键**。

### 2.3 HYC 现状（落点）

| 项 | 事实 | 影响 |
|---|---|---|
| 蓝牙栈 | NimBLE 未启用；PLAN-012 已把 `bt` 放进 `HYC/CMakeLists.txt` 的 `EXCLUDE_COMPONENTS`；NimBLE 不依赖 lwIP | 从 `EXCLUDE_COMPONENTS` **移除 `bt`**；保持 `CONFIG_LWIP_ENABLE=n`，BLE 与 WiFi 解耦 |
| 初始化时序 | `sys/os.c:958-963` 的 `pm_init()`/`audio_init()` 是显示/音频大客户 | `fig_bt_init()` 插在 `phase="boot: power and sound"`（:958）**之前**，即 core1 板级初始化后、pm/audio 前——controller 先拿内部 DMA ~37 KB |
| 配置落点 | `sdkconfig.defaults`（HYC 无独立 Kconfig 文件）；新增功能是"Kconfig→全局宏头→#if" | 新增 Kconfig 条目 + 全局宏头（见 §3 阶段 1）；本次仅用于屏蔽时间设置界面 |
| NVS | `nvs@0x9000,0x6000` 已就位（32M/16M 分区表均有） | 绑定/CCCD 存 NVS，分区无需改动；`nvs_flash` 已在 figos REQUIRES |
| 组件范式 | `components/hyc_diag/`（CMake + include/hyc_diag.h + 源文件 + 单一 init 入口） | 新组件 `components/figos/bt/` 沿用：`fig_bt_*` 前缀接口，`fig_bt_init()` 由 os.c 调用 |
| app 注册 | `main/main.c` 注册 9 个 app；`main/CMakeLists.txt` REQUIRES 列各 app | BLE 是系统服务、非 app，不进 main 注册；在 figos 内部初始化。Weather 空壳暂不改 |
| 时段页 | `sys/datetime_ui.c` 基于 70 时区表、有手动设置；`sys/clock.c` 有 `clock EPOCH`/`time set` | 宏屏蔽手动设置；新增固定偏移校时通道（见 §3 阶段 5） |
| 屏幕 UI | figOS 有 dialog/sheet、`FIG_TYPE_CN_*` 中文字体（PLAN-011/003） | 配对码用中文 dialog/sheet + CN 字体 |
| 空目录残留 | `components/figos/link/` 为空目录（PLAN-012 删空后遗留） | 顺手删除 |

## 3. 分阶段实施

> 原则：**每阶段结束都能 `idf.py build` 通过**。按"先宏机制与栈、再配网配对、最后命令与收尾"推进。用户本地编译/烧录/实测；助手做静态校验。

| 阶段 | 内容 | 主要文件 | 阶段验收 |
|---|---|---|---|
| 0 | 用户审核本计划 | 本文 | 用户确认 |
| 1 | **全局功能宏机制（新增基础设施）+ 宏屏蔽时间设置界面**：新建 Kconfig 条目（`CONFIG_FIG_MANUAL_TIME` 等，按实际需要增删）；新建全局宏头 `components/figos/include/fig_features.h` 把 `CONFIG_*` 映射为 `FIG_FEATURE_*`（默认值兜底），供后续功能复用；本次**仅用 `#if FIG_FEATURE_MANUAL_TIME` 屏蔽时间设置界面的手动设置代码**（代码保留、不可达），其余代码不套宏 | `Kconfig.projbuild`、`sdkconfig.defaults`、`components/figos/include/fig_features.h`、`sys/datetime_ui.c` | 构建通过；时间设置界面手动入口被宏屏蔽、代码仍在；宏机制可供后续功能复用 |
| 2 | **引入 NimBLE 栈与组件骨架**：`sdkconfig.defaults` 写 NimBLE 配置（总开关/NimBLE/controller、Bluedroid 关、单连接、MTU 517、双角色、SM SC+MITM、NVS persist、VHCI、TX power、host 缓冲走 PSRAM）；`HYC/CMakeLists.txt` 从 `EXCLUDE_COMPONENTS` 移除 `bt`；新建 `components/figos/bt/`（CMake + `include/fig_bt.h` + 空实现 + `fig_bt_init()`），figos `REQUIRES` 加 `bt`，在 `sys/os.c` 大客户之前调用 `fig_bt_init()` | `sdkconfig.defaults`、`CMakeLists.txt`、`components/figos/bt/`、`components/figos/CMakeLists.txt`、`sys/os.c` | 构建通过；无 WiFi/lwIP 被带回；BLE 组件初始化后系统正常启动 |
| 3 | **广播与 NUS GATT Server**：静态 GATT 表只留 NUS（RX `6e400002` Write/Enc+Authen、TX `6e400003` Notify+CCCD 0x2902）；广播 Flags + 128-bit NUS UUID + `0x1812` + Appearance GENERIC_HID，设备名 `HYC-XXXX`（MAC 末两字节）放 ScanRsp；实现 `rxq` 环形队列（48×512B，回调压队列、主循环消费）与断线异步重广播（`ble_npl_callout`/`startAdvertisingAsync`） | `components/figos/bt/`（gatt/advertise/rxq） | 手机按 NUS UUID 扫到 `HYC-XXXX` 并连接；未配对时 RX 写被 GATT 拒绝 |
| 4 | **配对与绑定**：主动 `ble_gap_security_initiate()`；IO=DISPLAY_ONLY、MITM+SC、bonding，6 位随机码每次重生成，屏显（figOS dialog/sheet + CN 字体）；配对窗口 2 分钟或无绑定设备时无限、窗口外 `pairLocked`；`ENC_CHANGE` 置 `bleAuthed`；认证超时 60 s 断连；NVS 绑定≤3、加密失败清 stale bond；`#UNPAIR` 只删其他设备 | `components/figos/bt/`（security/pairing）、`sys/`（配对 UI） | 手机输入正确码完成配对；重启免配对；未认证不收发；`#UNPAIR` 保留当前连接 |
| 5 | **NUS 数据通道 + 固定偏移校时**：TX 统一出口 `fig_bt_notify`（仅 connected && authed 发），认证后 0.3/1.5/4 秒**只发 `U,1` 三次**；RX 解析 ASCII `#` 命令——`P` 静默刷新心跳、`#TIME,<UTC>,<offset>` 经新增 `fig__clock_set_fixed(utc, offset)` 设本地时间=UTC+固定偏移、`#UNPAIR` 清绑定，其余静默丢弃；`sys/clock.c` 加固定偏移通道与 "bluetooth" 来源语义；`sys/datetime_ui.c` 在 `FIG_FEATURE_MANUAL_TIME=0` 下隐藏手动设置入口、只读显示 BLE 校时结果 | `components/figos/bt/`（nus/command）、`sys/clock.c`、`sys/datetime_ui.c`、`sys/fig_clock.h` | 手机认证后校时（本地时间=UTC+偏移）；`P` 不误动作；其余命令静默丢弃、手机 pushAll 不卡住；时段页无手动入口 |
| 6 | **内存时序与稳定性收尾**：核实 BLE 初始化顺序（内部 DMA 先拿）；评估 OTA 槽余量（A/B 各 6 MiB）；日志/console 可读性；删除 `components/figos/link/` 空目录；连接/认证/断连状态机加超时与喂狗 | `sys/os.c`、`components/figos/bt/`、`sdkconfig*` | 长时间连接稳定；无内存告警/HCI 0x07；`$MEM` 对比基线可接受 |
| 7 | **HOST 与文档同步**：HOST 侧用现有 `#ifdef HOST` 为 BLE 加空实现/桩（保证场景可构建，不需新增 feature 宏）；新增 BLE 场景/测试或按需跳过；更新 `docs/移植记录/计划总表.md`、README（"offline"→"BLE-only, no WiFi"） | `tools/host/`、场景/文档 | host 构建 + `figos check` 全过；场景无残留失败 |
| 8 | **整体验收**：用户本地 build + flash + 逐屏实测 + `$MEM` + 手机配对/校时实测 | — | 满足第 1 节全部验收项 |

## 4. 保留清单 / 明确不做

- **不恢复 WiFi/lwIP/HTTP/Link**：BLE（NimBLE）与 WiFi 无关；保持 `CONFIG_LWIP_ENABLE=n`、`EXCLUDE_COMPONENTS` 中除 `bt` 外所有网络组件仍排除。WiFi/Link 残留死代码按实际情况处理（可删可留），不强制用宏。
- **不做上层业务**：DIS/BAS/HID 媒体/AMS/ANCS、大块数据帧（`'M'`/`'B'`）、导航/音乐/天气/背景图/表盘合成、G 仪表/日志——留待后续计划；**不发任何 `CAP,*`**，只发 `U,1`（三次）。
- **不改 Weather 空壳**：Weather 显示仍为"等待蓝牙数据"；接 BLE 数据另立计划。
- **保留本地能力**：音频/IMU/LED/旋钮/图形/字体/主题/动画、麦克风权限、USB 自动校时、70 时区表数据（保留但不用于 BLE 固定偏移校时）、RTC 续走、`figstore`/OTA 分区均不动。
- **串口协议**：`@OK/@ERR` 格式、现有 console 命令名与日志语义不变；新增 BLE console 命令是增量。

## 5. 风险与开放项

1. **内部 DMA 一次性占用**：controller ~37 KB 内部 DMA 须在显示/语音前拿满；HYC 内部 RAM（PLAN-012 后 int8 free≈224 KB、largest≈148 KB）需实测 largest 足够，否则按广播降级策略处理。
2. **初始化时序耦合**：BLE 前置到 `pm_init()`/`audio_init()` 之前，改 `sys/os.c` 核心启动路径，需谨慎回归。
3. **宏屏蔽边界**：本次宏只屏蔽时间设置界面的手动设置代码，需确认屏蔽后 `#TIME` 固定偏移校时路径与时段页只读显示仍正常、无悬空引用；其余代码不受宏影响。
4. **NimBLE 与 WAMR compat 头**：PLAN-012 给 WAMR 加了 `compat/{arpa/inet.h,sys/socket.h}`；NimBLE 自带网络头、不依赖 lwIP，需确认不与 compat 头冲突（预期无冲突，作用域不同）。
5. **配对 UI 交互**：6 位码 dialog/sheet 呈现、超时/取消、错误重试需在 figOS UI 框架内设计，尚无现成配对界面。
6. **host 工具链**：本环境无 `make`/host 二进制，HOST 构建与 `figos check` 需用户环境验证；助手只做静态校验与固件 `idf.py build`。
7. **MTU 517 / 2M PHY**：权威协议要求链路参数对齐（MTU 517、2M PHY、251 B 数据长度）；最小通道数据帧小，但为"完全适配"应照设，需实测缓冲占用。
8. **授权边界**：本计划为草案，审核通过前不实施；实施阶段仍遵守不烧录/不自动 git 提交（除非当轮授权）。

## 6. 资源 / 分区影响预估

- **Flash**：NimBLE host + controller 编入 app（VHCI，无独立固件分区）；BLE 代码使每个 OTA 槽余量减少，需实测两槽（各 6 MiB）是否仍够。
- **RAM**：controller 内部 DMA ~37 KB（一次性、早期）；NimBLE host 缓冲走 PSRAM（`CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL`）；`rxq` 48×512B=24 KB（内部或 PSRAM，需定）；NVS 绑定少量常驻。
- **分区**：无需改动——`nvs@0x9000,0x6000` 已就位；OTA A/B、figstore、storage 均不动。
- **依赖**：`bt` 从 `EXCLUDE_COMPONENTS` 移出并加入 figos `REQUIRES`；`nvs_flash` 已在；无第三方蓝牙组件；新增 Kconfig + 全局宏头。

## 7. 记录

- 2026-12-18：用户提出"移植 MotoNav 蓝牙功能"。助手逐轮提问（一次一个）锁定 9 项需求（§0）：功能边界/手机端不改/校时语义/生命周期/未实现命令/认证门槛/时段页/宏机制/宏使用范围。核对权威协议文档与 iOS 源码（BleLink/PhoneClockSync/BleHandshakeClock）锁定 UUID、#TIME 格式、U,1 三次、认证门槛、静默丢弃可行性。核实 HYC 现状（PLAN-012 全离线、bt 被排除、启动顺序、组件范式、NVS/分区、WAMR compat、空目录）。
- 2026-12-18：用户澄清宏的使用边界——并非一律不删代码，只有明确要求处才用宏保留代码；**本次仅用宏屏蔽时间设置界面**，全局宏头作为后续可复用的基础设施。据以修订 §0-9、§1、§2.3、§3 阶段 1、§4、§5。待审核。
- 2026-12-18：用户审核授权实施；阶段 1 完成（`Kconfig.projbuild` + `fig_features.h` + `datetime_ui.c` 宏屏蔽）。随后用户要求本轮只改代码、不编译，并要求多参考原 MotoNav 工程。
- 2026-12-18：阶段 2 代码完成：`sdkconfig.defaults` 按 MotoNav 的 NimBLE 配置写入（双角色/单连接/MTU 517/关闭 legacy/SC/NVS 持久化/外置内存/VHCI/+9 dBm）；`CMakeLists.txt` 仅从排除列表移除 `bt`；新增 `components/figos/bt/`（`fig_bt_init()` 按 MotoNav 原生内核顺序启动 host，不重复初始化控制器，不在 `on_sync` 抢跑广播）；`sys/os.c` 在 `pm_init()`/`audio_init()` 前调用（HOST 分支跳过）。未编译、未烧录、未提交。
- 2026-12-18：阶段 3 代码完成：NUS 静态 GATT（RX Write/WriteNR/Enc/Authen，TX Notify+CCCD）、广播 Flags+128-bit NUS+Appearance+ScanRsp（`HYC-XXXX`/0x1812）、1M+2M PHY 与 251B 数据长度；`rxq` 48×512B 在 BLE 回调压入、主循环 `fig_bt_pump()` 每帧最多消费 30 条；断连/连接失败只投递 host eventq callout 异步重广播（T-121），并保留广播字段三级降级。未编译、未烧录、未提交。
- 2026-12-18：阶段 4 代码完成：连接即 `ble_gap_security_initiate()`，Passkey 各 action 均 `ble_sm_inject_io()`，6 位码每次连接重生成并走 figOS 中文 alert（主循环显示）；2 分钟窗口或无绑定时无限、60 秒认证超时断连、加密失败/重复配对清 stale bond、NVS 最多 3 绑定、`#UNPAIR` 只删其他设备。未编译、未烧录、未提交。
- 2026-12-18：阶段 5 代码完成：`fig_bt_handle_message()` 只认 `P`、`#UNPAIR`、`#TIME`，其余静默丢弃；`parse_fixed_time()` 按 MotoNav `HomeClock.h` 校验 UTC 范围与固定偏移上限，整帧无效才丢弃；`fig__clock_set_fixed()` 以 UTC+偏移写入墙钟并使用 `UTC0`，不经过 HYC 70 时区规则表；`SRC_NAME[]` 增加 `bluetooth` 来源；认证后仅在 0.3/1.5/4 秒发三次 `U,1`，无 `CAP,*`。未编译、未烧录、未提交。
- 2026-12-18：阶段 6 代码完成：`fig_bt_init()` 仍在 `pm_init()`/`audio_init()` 前（BLE 控制器先取内部 DMA）；32 MiB/16 MiB 分区的 OTA 槽分别为 6 MiB/5.5 MiB，镜像余量待构建后实测；BLE 校时把 `tz.id`/`tz` 持久化为 `UTC`/`UTC0`，避免重启后重复叠加手机偏移；RX 队列按 `epoch` 丢弃跨连接陈旧消息，超长写静默丢弃；新增只读 `ble` console 命令；配对弹窗被用户关闭后状态复位；短超时改 32 位毫秒，避免跨任务撕裂读；删除 `components/figos/link/` 空目录。未编译、未烧录、未提交。
- 2026-12-18：阶段 7 HOST/文档同步完成：HOST 构建使用显式 `OS_SRCS`，`bt/` 不在其中，`sys/os.c` 的 BLE 调用均在 `#ifndef HOST` 下，因此无需新增 HOST 空桩；`tools/host/Makefile` 注释记录该约定；README 与 `docs/getting-started.md` 从 "fully offline" 改为 "BLE-only, no Wi-Fi"，说明 `HYC-XXXX` 配对、`#TIME` 固定偏移校时和 `ble`/`time` 命令；HOST 场景/golden 与 `figos check` 仍需在用户环境运行。未编译、未烧录、未提交。
- 2026-12-18：用户本地 build 报 `esp_mesh.h:77: lwip/ip_addr.h: No such file or directory`。根因：IDF 的 `bt` 组件硬 `REQUIRES esp_wifi`，依赖解析把 WiFi/NETIF/lwIP 重新拉回构建图，`esp_common` 的 `__has_include("esp_mesh.h")` 命中后需要 lwIP 类型。修复：`sdkconfig.defaults` 新增 `CONFIG_ESP_WIFI_ENABLED=n`（Wi‑Fi 仅存根）；`CMakeLists.txt` 不再排除 `bt` 必需的 CONFIG_ONLY 组件，并只对 `esp_common` 定义 `__ESP_MESH_H__`，跳过未使用的 mesh 错误名表；HTTP/配网等仍排除。待用户 `idf.py reconfigure` 后重建验证。未编译、未烧录、未提交。
- 2026-12-18：用户本地 `idf.py -p COM3 flash monitor` 实测：MotoNav APP 可扫到 `HYC-2E4A` 并完成连接/配对，`ble` 返回 `connected=1 authenticated=1 subscribed=1 bonds=1 last_rx_ms=263954`；手机下发 `#TIME` 后设备时间同步成功。`$MEM` 已归档到 `docs/内存记录.md`：内部 RAM 相比最初基线仍有约 +9 KiB 空闲，相比 PLAN-012 基线下降约 97 KiB（BLE 控制器与 NimBLE host 常驻），未见内存告警；固件功能与内存验收通过。HOST golden 重生成与 `figos check` 仍待用户环境。未提交。
