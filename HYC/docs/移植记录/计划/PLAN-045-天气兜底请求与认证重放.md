# PLAN-045 天气兜底请求（T,WR）与认证后缓存重放

状态：代码完成待用户本地编译 / 真机验收
验收：否
最后更新：2026-12-31
关联任务：T-176
级别：B（iOS 2 文件 + 固件 1 文件 + 文档登记）
前置参考：
- `MotoNav-1.75C-IDF/docs/plans/PLAN-074-app-push-weather.md`：天气由 App 侧主动推送的定稿方案。
- `HYC/docs/移植记录/计划/PLAN-014-移植MotoNav天气同步.md`：HYC 接收 `#W`/`#WX`，RAM-only 快照，不做持久化。
- `ios/MotoNav/Weather.swift`、`ios/MotoNav/MotoNavApp.swift`、`ios/MotoNav/BleLink.swift`：手机侧推送时机与 `T,*` 分发。
- `HYC/components/figos/bt/fig_bt.c`、`HYC/components/figos/sys/fig_weather.c`：固件周期 tick 与天气快照。

> 用户 2026-12-31 确认三项决策后实施：① 缓存过期走 API 刷新；② `T,WR` 重放只发 `#W`/`#WX` 不带 B 帧文字图；③ 直接写 PLAN 并实施。按铁律助手未编译、未烧录、未提交。

## 0. 背景与问题

真机现象：**手机锁屏 → 板子重启 → 自动连上手机 → 校时成功，但天气不更新；打开一下 App 才更新**。

静态梳理出的现状（`Weather.swift`、`BleLink.swift`、`SearchService.swift`、`TelemetryReporter.swift`）：

- 校时 `syncPhoneClock` 要求 `isReady && verified`（`BleLink.swift:384`），所以「校时成功」意味着认证回复 `U,1` 已收到、`pushOnAuthenticated()` 一定被调用过，问题不在认证。
- 那次 `request(force:true)` 可能被 `busy`（5 个串行 `URLSession` 请求未回）、`retryAt`（30s 冷却）或定位新鲜度 `<120s` 守卫挡掉；`request` 的定位失败分支**不设 `retryPending`、不写 `lastAutoPushAt`**，随后 `onLocationFix` 只在 30min 到期或失败重试时补推，锁屏回调稀疏时直接静默。
- 首个接口失败还会 `clearScreen()` → `BleLink.clearWeather()` 把 `lastState["#W"]`/`#WX` 与 `stateOrder` 删掉（`BleLink.swift:509-519`），重连补发这条兜底也无货可补。
- 固件侧 `fig__weather_set_now()` 只写 RAM 快照（PLAN-014 决策 4 不持久化），板子重启即空；`fig__face_step()` 每 5s / 分钟变化只重问 provider，不会向手机要数据。

即：板子侧完全没有「我缺天气」的表达能力，只能被动等 App 的三个触发源（认证 / 定位回调 30min / `T,W` / 手动刷新）。

## 1. 用户目标与决策（2026-12-31）

**目标**：在方案 1（认证成功后先重放缓存帧）基础上，固件侧若没有天气信息，每隔 10s 主动向 App 请求一次；App 有缓存直接给缓存，没有则用 API 请求。

| # | 决策点 | 用户选择 |
|---|---|---|
| 1 | App 缓存超过 `cacheLifetime`(600s) 时 `T,WR` 怎么处理 | **走 API 刷新**（沿用 `request()` 非 force 现有语义，避免显示过期天气；靠 `busy`/`retryAt` 自然节流） |
| 2 | `T,WR` 触发重发时是否带 7 张 `B` 帧文字图片 | **只发 `#W`/`#WX`**（HYC 不解析 B 帧；不动 `T,W` 给 MotoNav 主固件的图片补发语义） |
| 3 | 10s 请求的守卫范围 | **连接 + 认证 + TX 订阅 + `fig_bt_app_online()`**（锁屏空闲省电断开后 App 挂起，发请求无意义） |
| 4 | 实施节奏 | **写 PLAN 并直接实施**，静态检查后由用户自行编译 / 烧录 / 真机验收 |

## 2. 关键事实（已核实）

### 2.1 协议现成，无需新增 App 请求链路

- iOS `MotoNavApp.swift` 的 `onNotify` 已分发 `T,*` 通知，`case "W": Weather.shared.request()`（PLAN-074 保留的天气页即时请求）。
- `Weather.request()` 非 force 的第一行就是用户要的语义：`if !force && !messages.isEmpty && Date().timeIntervalSince(lastAt) < cacheLifetime { push(); return }`（`Weather.swift:46`）—— 有有效缓存直接重放，否则往下走 `busy`/`retryAt`/定位守卫与和风天气 5 接口。
- HYC 固件已在用同类 `T,*` 通知：`fig_cruise.c:140` 发 `"T,CE"`、`voice.c:347` 发 `"T,NE"`；`fig_bt_notify()` 内部已检查 `connected`/`authenticated`/`s_tx_subscribed`（`fig_bt_gatt.c:146`）。
- `fig_bt_tick()` 每帧由 `os.c:1447` 调用，`fig_weather_ready()`、`fig_bt_app_online()` 现成；`os.c:1445` 有 `#ifndef HOST` 保护，HOST 构建不含 `bt/fig_bt.c`，模拟器与 golden 不受影响。

**更正**：PLAN-014 决策 7 记「iOS 当前代码未找到 `T,W` 明确处理分支，v1 不发」，与当前 `MotoNavApp.swift` 不符。该判断只对应当时版本，本计划以实际代码为准。

### 2.2 为什么用新命令 `T,WR` 而不是复用 `T,W`

同一个 iOS App 同时服务 HYC 与 MotoNav-1.75C-IDF 主固件。`T,W` 是主固件滑到天气页的即时请求，`request()` 命中缓存会 `push()` 连带补发 7 张 `B<slot>:` 文字图片（主固件天气页的中文字符串靠这些图）。若把 `T,W` 改成「只发文本帧」，会让主固件天气页失去图片补发机会。故 HYC 用 `T,WR`（weather replay，纯文本天气请求），`T,W` 原样保留。

HYC 的 `fig_bt_gatt.c` 只处理 `M` bulk 与 `#` 命令，`B<slot>:` 帧走 fallthrough 静默丢弃，因此纯文本重放无兼容问题。

## 3. 方案设计

### 3.1 三层节奏

| 层 | 触发 | 职责 |
|---|---|---|
| 快路径（方案 1） | 认证 `U,1` | `pushOnAuthenticated()` 首行重放内存 `messages`（含文字图，主固件需要），板子一认证就有天气，不依赖定位 / 网络；随后 `request(force:true)` 拉最新覆盖 |
| **兜底（本计划新增）** | `!fig_weather_ready()` 且链路就绪，每 10s 发 `T,WR` | 覆盖「App 缓存被 `clearWeather()` 清掉 / 认证重放丢失 / App 进程重启」等剩余情况 |
| 常规刷新（不变） | 定位回调 30min / 失败 30s | PLAN-074 原节奏 |

`fig__weather_set_now()` 一收到 `#W`，`fig_weather_ready()` 为真，`T,WR` 立刻停 —— 不是常驻心跳，只是缺数据时的重试，正常情况只发 1 次。

### 3.2 固件侧

`fig_bt.c` 新增 `weather_ask_pump(now)`，在 `fig_bt_tick()` 的 `battery_report(now)` 之后调用：

```c
static uint32_t s_wx_ask_ms;
static void weather_ask_pump(uint32_t now)
{
    if (fig_weather_ready() || !fig_bt_connected || !fig_bt_authenticated ||
        !fig_bt_tx_subscribed() || !fig_bt_app_online()) {
        s_wx_ask_ms = 0;                    // 链路丢失 / 快照已到：下次机会立即发
        return;
    }
    if (s_wx_ask_ms && now - s_wx_ask_ms < 10000U) return;
    if (fig_bt_notify((const uint8_t *)"T,WR", 4) == 0) s_wx_ask_ms = now;   // 失败下一帧重试
}
```

要点：与 `battery_report` 同一套「守卫 + 成功才记锚点」写法；`fig_bt_notify` 内部已做认证 / 订阅检查；发在 NUS TX notify 上，不涉及 PLAN-027 的 ANCS 严格串行 GATT 发现流程。

### 3.3 iOS 侧

- `Weather.pushOnAuthenticated()`：`if !messages.isEmpty { push() }` 后再 `request(force:true)`。不写 `lastAutoPushAt`（保持 PLAN-074 既有约定，锚点仍由 `build()` 成功处记）。
- `Weather.onDeviceWeatherAsk()`：`messages` 非空且未过 `cacheLifetime` → 只 `BleLink.shared.send()` 两条消息；否则 `request(force:false)` 由现有守卫决定是否调 API（用户决策 1）。
- `MotoNavApp.swift` 的 `T,*` 分支增 `case "WR": Weather.shared.onDeviceWeatherAsk()`。

`send()` 把 `#W`/`#WX` 记入 `lastState`（同 key 覆盖），重连补发表不会重复堆积；`T,WR` 重放与 `onLinkReady()` 的 `stateOrder` 补发是同一套机制。

## 4. 文件清单

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/Weather.swift` | `pushOnAuthenticated()` 加缓存重放；新增 `onDeviceWeatherAsk()` |
| `ios/MotoNav/MotoNavApp.swift` | `T,*` 分支增 `case "WR"` |
| `HYC/components/figos/bt/fig_bt.c` | include `fig_weather.h`；新增 `weather_ask_pump()`；`fig_bt_tick()` 调用 |
| `HYC/docs/移植记录/计划/PLAN-045-天气兜底请求与认证重放.md` | 本文件 |
| `TASKS.md` | T-176 |
| `HYC/docs/移植记录/计划总表.md` | 第 51 条 |

不改 `fig_bt_gatt.c` 的命令路由（`T,WR` 是固件→手机的通知，不进 `fig_bt_handle_message`）、不改协议报文格式、不改 NVS / 分区、不改表盘与 complication。

## 5. 边界与风险

1. **缓存 >600s 时 `T,WR` 会触发 API 请求**（用户决策 1）。`busy`（5 个串行请求）+ `retryAt`(30s) 自然节流，最坏约每 30s 一次和风天气调用，配额可接受；若 API 失败，`fetch` 首个接口失败分支会 `clearScreen()` 清掉 `lastState`，但 `T,WR` 10s 后仍会再问。
2. **`push()`（认证快路径）仍带 7 张 `B` 文字图**，因为 iOS App 共用，MotoNav 主固件天气页需要；只有 `T,WR` 的纯缓存重放按用户决策 2 省掉图片。HYC 静默丢弃 `B` 帧，带宽开销仅在认证瞬间一次。
3. **`fig_bt_app_online()` 依赖 40s 内有手机 write**（`fig_bt.c:370`），锁屏慢心跳 25s 仍在线；空闲省电 3min 断开后停发。
4. **PLAN-074 硬边界 1 未消除**：App 进程被系统杀掉且锁屏定位停摆时，仍可能拉不到天气。本方案把触发源从 4 个增至 5 个并让板子主动表达需求，但除非改 PLAN-014 决策 4 做持久化，否则无法 100% 保证。
5. `T,WR` 是新增固件→手机命令，MotoNav 主固件不认识也不使用；老版本 iOS App 收到 `T,WR` 会走 `onNotify` 的 default 静默忽略，无副作用。

## 6. 验收步骤（用户本地）

1. 编译烧录 HYC 固件 + 编译安装 iOS App（两端都要新版本）。
2. 正常场景：认证完成后天气立即出现（快路径）；等 30min 或手动刷新仍按原节奏更新。
3. **复现场景**：手机锁屏 → 板子重启 → 不改手机状态，观察 10s 内天气是否自动恢复（可用 `#LOG,1` 远程日志或串口看 `BT RX ... #W` 与 `T,WR` 通知）。
4. 边界：断开蓝牙 / 关掉 App 后台定位时不应刷屏；收到 `#W` 后 `T,WR` 应停止；`weather` console 只读命令看 `s_have_now` / 版本递增。
5. 回归：校时、配对、`T,W` 天气页即时刷新（MotoNav 主固件若有）、7 张文字图片槽不空白。

## 7. 静态检查

- `git diff --check`；C / Swift 文件 LF 核对；`fig_bt.c` 括号配平与定义顺序（`weather_ask_pump` 在 `fig_bt_tick` 之前）；include 顺序不改头文件依赖。
- `bin/figos lint` 全量维持 3E/28W baseline（本计划未触碰参与 HOST 编译的 sys/ 源文件，理论上零影响）。
- 按铁律：助手未编译、未烧录、未提交，真机效果由用户验收。
