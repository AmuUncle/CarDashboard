# PLAN-024：远程日志同步到 App（BLE 按需推送 + App 滚动显示/一键复制）

状态：方案已定，实施中（待用户本地编译 + 实机验收）
最后更新：2026-12-22

## 0. 背景与目标

固件已有完善的日志环 `components/figos/core/logring.c`：`LOGRING_SIZE = 64 KB`（PSRAM），hook `esp_log_set_vprintf` 捕获全部 `ESP_LOG*`，**入环前已脱敏**（密钥/口令/长 base64/hex → `[redacted]`），并保留上次重启前最后 1.5 KB 到 RTC 内存；提供按字节游标读取的 `logring_read(from, out, cap, &next, &total)`。

目标：在不新增日志采集、不增加 BLE 服务/UUID、不改分区的前提下，让用户从手机 App 一键开启设备日志，实时滚动查看，并可一键复制到剪贴板，便于现场排障（尤其重启/崩溃前日志）。

## 1. 关键决策（用户 2026-12-22 确认）

| 项 | 决策 |
|---|---|
| App 入口 | 「圆屏」Tab 设置列表新增 **「远程日志」** 分组，与显示/按键/开机/音乐/仪表/语音/连接管理并列 |
| 开启时历史 | **补发最近约 200 行**，打开即有上下文，分帧发送不阻塞 BLE |
| 推送时机 | **仅 App 显式开启时推送**（默认关闭，零日常开销） |
| 日志范围 | 复用 `logring` 的**全量脱敏日志**（含上次重启前 RTC tail）；USB 串口仍输出原始行，互不影响 |
| 安全 | 沿用现有 NUS RX 的 `WRITE_ENC/WRITE_AUTHEN`：未配对认证手机无法下发开启命令；TX 只推脱敏内容 |

## 2. BLE 协议

沿用现有唯一 NUS 服务与 UUID（MTU 请求 517，单包有效载荷 ≤ 512 字节）：

| 方向 | 格式 | 说明 | ACK |
|---|---|---|---|
| App → 固件 | `#LOG,1` | 开启实时日志推送 + 补发最近约 200 行历史；已开启时重复发只回 ACK，不重发历史 | `LOG,1` |
| App → 固件 | `#LOG,0` | 关闭实时日志推送 | `LOG,0` |
| 固件 → App | `#LG,<文本块>` | 脱敏后的日志文本块，含 1~N 个**完整行**，每行以 `\n` 结尾；单包 ≤ 480 字节 | 无 |

细则：

1. **绝不跨包劈行**：从环读取最多 476 字节后截到最后一个 `\n`；若遇到单行 > 476 字节（日志行上限 511），截断为 476 字节 + `\n` 发出。App 无需重组，收到即按 `\n` 切行追加。
2. **游标语义**：开启时按 `cmd_logs` 同样的回扫算法定位最近 200 行起点作为 `s_ble_cursor`，随后跟随 `head` 实时追加。若环被新日志覆盖导致 `s_ble_cursor < oldest`，clamp 到 `oldest`（会丢最旧部分，符合环形语义，不影响新日志）。
3. **节流**：在 `fig_bt_pump()`（主 loop 帧循环）末尾调用 `logring_ble_pump()`，**每帧最多 1 包且间隔 ≥ 20 ms**（≤ 50 包/秒 ≈ 23 KB/s）；`fig_bt_notify()` 返回非 0 时不推进游标，下一帧重试。
4. **生命周期**：断线、关闭、或 `logring_wipe()` 时停推并清状态；App 重连认证后若用户开关仍开，自动重发 `#LOG,1`。
5. **并发**：`logring.c` 的写入由 `busy` 原子旗保护；`logring_ble_pump()` 持旗拷贝出栈缓冲后立刻放旗，再调用 BLE 发送，绝不在持旗期间进入协议栈。
6. **输入诊断联动（2026-12-24）**：`logring_ble_enable()` 同时置 `fig_input_log = true`（等价于 `inputlog on`），`logring_ble_disable()`（含 BLE 断线、`#LOG,0`）置回 false；`@K` 与 `@I` 诊断行改走 `logring_diag()`，常开串口输出，仅在远程日志开启时同时写入 ring 经 `#LG,` 推给 App。`logring_diag()` 受 `s_ble_pumping` 闸门与 notify trace 过滤保护，且行内不含 BLE 发送栈日志，不会重启自激闭环。

## 3. 固件改动清单

| 文件 | 改动 |
|---|---|
| `components/figos/core/logring.h` | 声明 `logring_ble_enable()` / `logring_ble_disable()` / `logring_ble_pump()` / `logring_diag()` |
| `components/figos/core/logring.c` | 新增静态游标状态与三个函数（`#ifndef HOST` 下实现，HOST 空实现）；`logring_wipe()` 顺带停推；`enable()/disable()` 联动 `fig_input_log`；`logring_diag()` 串口常开、remote log 开启时同步入环 |
| `components/figos/bt/fig_bt_gatt.c` | `fig_bt_handle_message()` 解析 `#LOG,1` / `#LOG,0`，回 `LOG,n` ACK 并调用 enable/disable |
| `components/figos/bt/fig_bt.c` | `fig_bt_pump()` 末尾调 `logring_ble_pump()`；`BLE_GAP_EVENT_DISCONNECT` 处调 `logring_ble_disable()` |

- 不改 CMake（无新 TU）、不改分区表、不改 sdkconfig、不新增 PSRAM/堆分配（仅 512 B 栈缓冲）。
- `logring_ble_pump()` 只调用公共 `fig_bt_notify()`（内部已检查 connected/authenticated/subscribed），不依赖 BLE 内部符号。

## 4. iOS App 改动清单

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/BleLink.swift` | `@Published` 增加 `remoteLogWanted`（用户开关）/ `remoteLogEnabled`（链路实际状态）/ `remoteLogLines` / `remoteLogBytes`；`didUpdateValueFor` 识别 `#LG,` 追加日志（上限 2000 行）、识别 `LOG,1`/`LOG,0` 同步状态；认证成功后若 `remoteLogWanted` 则重发 `#LOG,1`；断线清 `remoteLogEnabled`；提供 `setRemoteLog(_:)` / `clearRemoteLog()` |
| `ios/MotoNav/ScreenSettings.swift` | `ScreenSettingGroup` 新增 `.remoteLog`（「远程日志」，副标题「设备日志 · 复制」，图标 `doc.text.magnifyingglass`） |
| `ios/MotoNav/RemoteLogView.swift` | 新建页面：开关 + 连接/推送状态 + 行数字节数统计；`ScrollViewReader` 自动滚到底（用户上滑查看历史时暂停自动滚，提供「回到底部」）；一键复制（`UIPasteboard.general.string`，带已复制提示）；清空显示 |
| `ios/MotoNav/ContentView.swift` | `screenGroupPage` 新增 `case .remoteLog: RemoteLogView()` |

App 侧内存上限 2000 行（约 500 KB 文本），断开连接不清除已显示内容，便于离线查看刚抓到的日志。

## 5. 验收场景

1. 未连接时进入页面 → 提示未连接，开关不可用或开启后显示待连接；连接认证后自动生效。
2. 开启 → 立即滚动显示最近约 200 行历史（含上次重启前 RTC tail 分隔标记）。
3. 触发切盘 / 语音命令 / 蓝牙收包 → 新日志持续追加，自动滚到底；手动上滑查看时不跳回，点「回到底部」恢复。
4. 点「一键复制」→ 剪贴板内容与屏幕完全一致（含换行）。
5. 关闭 → 停止追加；再次开启 → 从当前游标继续，无重复历史。
6. 断线重连 → 自动恢复推送，无需重新打开开关。
7. 推送期间现有 BLE 功能（配对校时、巡航遥测、ACK、大块背景上传）无丢包/变慢。
8. `$MEM` / `heap` 复测：PSRAM 与 intDMA 与基线一致（固件侧零堆分配）。

## 6. 风险与对策

| 风险 | 对策 |
|---|---|
| 日志推送淹没 TX 通道、挤掉 ACK/收据 | 默认关闭；每帧 ≤1 包 + ≥20ms 间隔；ACK 由高优先级路径先发 |
| 脱敏遗漏 | 完全复用 `logring` 已脱敏内容，不绕过 `logring_add` 直读原始串口 |
| 环覆盖导致读取撕裂 | 持 `busy` 原子旗拷贝，且仅在完整行边界发包 |
| App 长时间开启内存膨胀 | 2000 行滚动上限 |
| HOST 模拟器链接缺 BLE 符号 | `logring.c` 的 BLE 函数在 `#ifndef HOST` 内，HOST 下空实现 |

## 7. 状态

- 代码实施：固件端 + App 端（见 §3/§4）。
- 未编译、未烧录、未提交；按项目规矩由用户本地 build / Xcode 编译验收。
