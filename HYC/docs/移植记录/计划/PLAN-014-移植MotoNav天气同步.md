# PLAN-014 移植 MotoNav 天气同步

状态：已完成（阶段 1～6 全部完成；用户本地实测天气正常显示）  
验收：是  
最后更新：2026-12-18  
前置依赖：PLAN-012（移除 WiFi/网络依赖，Weather 保留空壳）、PLAN-013（NimBLE 链路 + `#TIME` 校时已验收）  
前置参考：
- `MotoNav-1.75C-IDF/docs/plans/PLAN-074-app-push-weather.md`：天气改为 App 侧主动推送的定稿方案。
- `ios/MotoNav/Weather.swift`、`ios/MotoNav/QWeatherForecast.swift`、`ios/MotoNav/BleLink.swift`：手机实际发出的报文与推送时机。
- `MotoNav-1.75C-IDF/main/app/src/protocol/CommandReceiver.h`、`MotoNav-1.75C-IDF/main/app/src/pages/WeatherPage.h`：固件侧命令路由与解析。
- `HYC/apps/weather/weather.c`、`HYC/components/figos/bt/fig_bt_gatt.c`、`HYC/components/figos/sys/fig_clock.h`：HYC 空壳 UI、BLE 命令入口、系统状态模块范式。

> 用户已确认 §0 全部建议（2026-12-18），授权按确认边界实施。阶段 1～5 代码已写入并通过静态检查（`git diff --check`）；用户本地 build/flash 后用 MotoNav APP 实测，天气正常显示，验收通过。未由助手提交。

## 0. 待用户确认的决策

| # | 决策点 | 建议结论 | 说明 |
|---|---|---|---|
| 1 | 是否改 MotoNav iOS APP | **不改** | 沿用 PLAN-013 约束：固件适配现有 APP 发出的 `#W`/`#WX`。APP 侧已具备认证后推送、30 分钟定时、失败 30 秒重试。 |
| 2 | 是否照搬 MotoNav 的文字图片槽 | **不照搬** | MotoNav 用 `B` 图片槽 3/4/7/8/9/10/11 传中文字符串（固件无中文字库）；HYC 已有中文字体（PLAN-003/011），应直接按结构化字段用 `FIG_TYPE_CN_*` 绘制。 |
| 3 | v1 展示范围 | **实况 + 逐小时** | 页面显示天气图标、温度、更新时间、6 条逐小时；磁贴显示图标 + 温度。AQI/预警/分钟降水作为 `#WX` 扩展放阶段 2 或后续计划。 |
| 4 | 天气数据是否持久化 | **不持久化（RAM only）** | 与 MotoNav 一致：APP 重启/设备重启后等下一次推送；避免展示过期天气。若用户要求重启即显示，可后续加 NVS 快照并标注“上次同步”。 |
| 5 | 是否恢复表盘 `weather.now` complication | **不恢复** | PLAN-012 已明确删除 `WX_COMPS`；本计划只适配现有 Weather app 主屏与磁贴。 |
| 6 | 是否新增 `weather` console 命令 | **新增只读命令** | 与 `ble`/`time` 同级，输出当前天气状态与更新时间，便于实机验收；不改现有 `@OK/@ERR` 和命令名语义。 |
| 7 | 固件是否主动发 `T,W` 请求即时刷新 | **v1 不发** | MotoNav 固件保留天气页 `T,W` 即时请求，但 iOS 当前代码未找到明确处理分支；先只接收 APP 主动推送。若需“打开页面即刷新”，需单独确认协议可行性。 |
| 8 | `#WX` 扩展是否纳入本计划 | **纳入阶段 2，但 UI 可先只做精简** | 解析 AQI/预警等级/分钟降水条数等字段，页面先以文字摘要展示；不引入图片槽协议。 |

以上任一决策用户可改；确认后阶段 1 冻结数据模型与 UI 范围。

## 1. 目标与验收标准

**目标**：HYC 在不改 iOS APP、不恢复 WiFi/lwIP/HTTP/JSON 网络栈的前提下，通过 PLAN-013 的 BLE NUS 链路接收 MotoNav 现有天气推送，解析 `#W`/`#WX`，把现有 Weather 空壳改造成可显示实况与逐小时的天气页，磁贴同步显示图标与温度。

**验收**：
- `idf.py build` 通过（ESP-IDF v5.5.6-dirty）；BLE 配对连接与 `#TIME` 校时无回归。
- 未修改的 MotoNav APP 认证后推送天气，设备能收到 `#W` 并在 Weather 主屏显示：天气图标、温度、更新时间、逐小时条目；磁贴显示图标与温度。
- `#WX` 推送后，设备能解析 AQI/预警/分钟降水摘要并按确认的 UI 范围展示或安全忽略；不崩、不误动作。
- 无数据/未连接/未认证时，Weather 页继续显示“等待蓝牙数据”或等价占位，不使用伪造数据。
- 非法帧、超长帧、字段越界整帧丢弃，不部分更新；未实现命令继续静默丢弃。
- 不引入 `esp_wifi`/`esp_netif`/`lwip`/`httpc`/固件侧 JSON 解析；天气数据只来自 BLE。
- `$MEM` 对比 PLAN-013 基线无显著变化（天气状态预计 < 1 KB RAM，不新开 PSRAM 常驻区）。
- 串口 `@OK/@ERR` 与现有命令名不变；新增 `weather` 只读命令可查看状态。
- HOST 构建、`bin/figos check` 与场景测试在有 `make` 的环境通过；Weather 场景 golden 按预期更新。

## 2. 关键事实（已核实）

### 2.1 MotoNav 天气同步是 App 主动推送

- PLAN-074 定稿目标：认证后推一次、每 30 分钟推一次、失败 30 秒重试，固件不再主导节奏（`MotoNav-1.75C-IDF/docs/plans/PLAN-074-app-push-weather.md:22`）。
- iOS 认证成功分支调用 `Weather.shared.pushOnAuthenticated()`（`ios/MotoNav/BleLink.swift:794`）。
- 定位回调驱动 30 分钟/失败重试（`ios/MotoNav/Weather.swift:73-86`）；成功后清 `retryAt` 并记 `lastAutoPushAt`（`:170`）。
- 固件侧仍保留 `#WXRESET`/`#WX`/`#W` 路由，解析链路不依赖页面轮询（`MotoNav-1.75C-IDF/main/app/src/protocol/CommandReceiver.h:582-584`）。

### 2.2 报文格式

**`#W`：实况 + 逐小时**

```text
#W,<icon>,<tempC>,<HH:mm>,H,<count>,<hour>,<icon>,<temp>,<pop> ...
```

证据：
- 生成：`ios/MotoNav/Weather.swift:151-152`。
- 每行格式：`ios/MotoNav/QWeatherForecast.swift:7-10`（`hour,icon,temp,probability`）。
- 固件解析：`MotoNav-1.75C-IDF/main/app/src/pages/WeatherPage.h:210-230`。
- 字段：`icon` 0~11；`tempC` 整数摄氏度；`HH:mm` 更新时间；`H` 逐小时（固件也兼容旧 `D` 按天，当前 APP 实际发 `H`）；逐小时 `count` 固件最多取 6，一天模式最多取 4。

**天气图标映射（固件语义）**：

| id | 语义 |
|---:|---|
| 0 | 晴 |
| 1 | 多云 |
| 2 | 阴 |
| 3 | 雨 |
| 4 | 大雨 |
| 5 | 雷雨 |
| 6 | 雪 |
| 7 | 雾霾 |
| 8 | 雨夹雪 |
| 9 | 沙尘 |
| 10 | 夜晴 |
| 11 | 夜多云 |

证据：`MotoNav-1.75C-IDF/main/app/src/pages/WeatherPage.h:4`；iOS 生成侧映射见 `ios/MotoNav/Weather.swift:176-187`。

**`#WX`：AQI / 预警 / 分钟降水扩展**

```text
#WX,<aqi>,<alertCount| -1>,<level>,<rainN>,<hash>,<rain0> ... <rainN-1>
```

证据：
- 生成：`ios/MotoNav/Weather.swift:151`。
- 固件解析：`MotoNav-1.75C-IDF/main/app/src/pages/WeatherPage.h:106-117`。
- `rainN` 合法范围 0~24；`alertCount=-1` 表示预警信息未确认；`hash` 是标题的 Java 兼容 hash，固件用于判断预警是否变化。
- `#WXRESET` 清空扩展状态（`CommandReceiver.h:582`）。

### 2.3 HYC 落点

- Weather 当前是离线空壳：`HYC/apps/weather/weather.c:1-3`；主屏占位 `:8-15`，磁贴占位 `:19-26`，app 注册 `:36-40`。
- PLAN-012 明确保留注册/入口/图标/TILE/中文占位，删除全部网络请求与 JSON 解析，并删除 `weather.now` complication（`HYC/docs/移植记录/计划/PLAN-012-移除WiFi与网络依赖.md:13-19`、`:68`、`:77`）。
- BLE 命令入口：`HYC/components/figos/bt/fig_bt_gatt.c:204-222`，已认证且已连接才处理；当前只认 `P`、`#UNPAIR`、`#TIME`，其余静默丢弃。
- RX 队列在主循环消费，按连接 `epoch` 丢弃陈旧消息（`fig_bt_gatt.c:158-174`）。
- 系统状态模块范式：`HYC/components/figos/sys/fig_clock.h:16-35`（`fig__clock_init/step/set_fixed/version`）；天气可照此提供 `fig__weather_*` 接口，由 `fig_bt_gatt.c` 写入、Weather app 读取。
- 新增命令不应对 HOST 构建产生 BLE 依赖：`bt/` 源文件不在 HOST `OS_SRCS`，BLE 调用位于 `#ifndef HOST`（沿用 PLAN-013 约定）。

### 2.4 设计取舍

- MotoNav 的中文摘要走图片槽（`Weather.swift:173`），固件只画位图；HYC 有中文字库，应直绘文字，不移植 `B` 图片槽与 `K` 收齐协议。
- MotoNav 无天气持久化；HYC v1 建议一致，避免重启后显示过期数据。
- 天气页面本身不主动索要数据；APP 认证推送 + 30 分钟定时已经覆盖典型场景。

## 3. 分阶段实施

| 阶段 | 内容 | 主要文件 | 状态 |
|---|---|---|---|
| 0 | 用户审核本计划并确认 §0 决策 | 本文 | 完成（用户确认全部建议） |
| 1 | **冻结数据模型与 UI 范围**：按 §0 决策定义 `fig_weather` 结构体（实况 icon/temp/time/hourly，扩展 AQI/alerts/rain）、图标映射、字段范围、占位语义 | `PLAN-014`、`fig_weather.h` | 完成 |
| 2 | **天气状态模块 + BLE 命令解析**：新增系统状态模块 `components/figos/sys/fig_weather.c/h`，在 `fig_bt_handle_message()` 增加 `#W`/`#WX`/`#WXRESET` 分支；严格校验，整帧丢弃非法数据；保留其他命令静默丢弃 | `components/figos/sys/fig_weather.{c,h}`、`components/figos/bt/fig_bt_gatt.c` | 完成（代码写入，未编译） |
| 3 | **适配 Weather 主屏与磁贴**：用结构化字段替换占位；主屏画图标/温度/更新时间/逐小时，磁贴画图标 + 温度；无数据时保留中文占位 | `apps/weather/weather.c` | 完成（代码写入，未编译） |
| 4 | **`#WX` 扩展与稳定性**：解析 AQI/预警/分钟降水，v1 安全忽略其 UI 展示（数据仍解析、由 `weather` 命令可读）；处理超长帧、负温度、跨连接 stale 帧、`#WXRESET`；不动配对/校时逻辑 | `fig_weather.c`、`fig_bt_gatt.c` | 完成（代码写入，未编译） |
| 5 | **console / HOST / 文档**：新增只读 `weather` 命令；HOST 侧把 `fig_weather.c` 纳入 `OS_SRCS`、BLE 入口不引入依赖；更新计划状态 | `components/figos/sys/fig_weather.c`、`tools/host/Makefile`、本文 | 完成（代码写入；HOST golden 待用户环境验证） |
| 6 | **整体验收**：用户本地 build + flash + 手机推送实测 + `$MEM` + 逐屏回归 | — | 完成（用户实测天气正常显示，验收通过） |

## 4. 保留清单 / 明确不做

- 不改 MotoNav iOS APP；不改 NUS service/RX/TX UUID、配对、Passkey、绑定、心跳 `P`、`#TIME` 语义。
- 不恢复 WiFi、lwIP、HTTP、mbedTLS JSON 解析、SNTP、Link；固件只做 BLE 文本帧解析。
- 不移植 `B` 图片槽、`K` 图片收齐、DIS/BAS/HID/AMS/ANCS/地图/音乐/导航等范围外协议。
- 不恢复 `weather.now` complication 或 `WX_COMPS`（PLAN-012 已明确删除）。
- 不做固件主动联网取天气；不做固件主动 `T,W` 请求（除非用户在 §0-7 另行确认）。
- 不改 `@OK/@ERR` 格式与现有 console 命令名；新增 `weather` 是增量。

## 5. 风险与开放项

1. **APP 推送时机不可由固件控制**：认证推送依赖手机定位就绪；定位未就绪时首屏可能继续占位，直到 30 分钟定时或用户手动刷新 APP。
2. **字段语义与 HYC 字体/icon 不完全一致**：MotoNav 0~11 图标需映射到 HYC 现有 `FIG_ICON_*`，缺失项需确认是新增图标还是复用近似图标。
3. **`D` 按天分支**：当前 iOS 只发 `H`；固件兼容 `D` 会增加复杂度，建议 v1 只解析 `H`，`D` 安全丢弃。
4. **`#WX` 中文摘要缺失**：MotoNav 用图片槽传中文摘要，本计划不移植图片槽；AQI/预警只能展示结构化数值/等级，或由后续单独计划处理。
5. **HOST golden**：Weather 页面从占位变成真实数据展示，场景截图必然变化，需要用户环境 `make update-goldens` 后复跑 `make test`。
6. **无持久化取舍**：设备重启后天气为空是预期；若用户认为不可接受，需要加入 NVS 快照与“上次同步”语义。
7. **内存影响**：预计 < 1 KB RAM；但仍以实机 `$MEM` 为准，不新开 PSRAM 常驻区。

## 6. 资源 / 分区影响预估

- Flash：只增加解析与绘制代码，无新资源分区；不打包图片素材。
- RAM：天气状态约数百字节（6 条逐小时 + 24 条降水 + 少量字符串）；复用现有 BLE rxq，不新增大缓冲。
- NVS：v1 不新增持久化键；如后续开启持久化，再单独评估。
- 依赖：复用 PLAN-013 已验收的 NimBLE/NUS；不新增第三方组件。

## 7. 记录

- 2026-12-18：用户完成 PLAN-013 实机验收（BLE 配对连接、`#TIME` 校时、`$MEM`）后提出下一个任务：移植天气功能，参考 MotoNav 天气同步接口，适配 HYC 现有天气界面。
- 2026-12-18：基于 MotoNav PLAN-074、`ios/MotoNav/Weather.swift`、`MotoNav .../WeatherPage.h` 与 HYC `apps/weather/weather.c`、`fig_bt_gatt.c` 形成草案；确认协议为 App 主动推送 `#W/#WX`，HYC 现有 BLE 命令入口可承接，Weather 空壳为落点。
- 2026-12-18：草案待用户审核，§0 八项决策未确认，不进入实施。
- 2026-12-18：用户确认 §0 全部建议，授权实施。阶段 1～5 代码写入：
  - 新增 `fig_weather.h/.c`：RAM-only 快照（实况 `#W` + 扩展 `#WX`），12 项 wxIcon→`FIG_ICON_*` 映射，只读 `weather` 命令；注册进 `figos.h`、`CMakeLists.txt`、HOST `Makefile`，`os.c` 启动期调用 `fig__weather_init()`。
  - `fig_bt_gatt.c`：`fig_bt_handle_message()` 增加 `#W`/`#WX`/`#WXRESET` 分支，`bt_parse_int()` 严格整帧校验（非法帧整帧丢弃并静默返回），字段范围与 iOS 生成侧逐一对齐（icon 0~11、temp −100~70、hourly ≤6、rain ≤24、hash≤0x7fffffff）；未动配对/绑定/`#TIME`/心跳语义。
  - `weather.c`：主屏画图标 + 温度（拉丁 NUMERAL 字体含 `°`）+ 更新时间 + 6 条逐小时（时/图标/温度）；磁贴画图标 + 温度 + 更新时间；无数据保留“等待蓝牙数据”中文占位。`#WX` 数据已解析但 v1 安全忽略 UI 展示（中文字库缺 `°`/`霾`，圆形屏无空间）。
  - 静态检查：`git diff --check` 通过。未编译、未烧录、未提交。待用户本地 `idf.py reconfigure`/`idf.py build` 与手机推送实测。
  - 待办（用户环境）：HOST golden 重生成与 `figos check`（Weather 场景由占位变真实数据，截图必然变化）；实机 `$MEM` 对比 PLAN-013 基线。
- 2026-12-18：用户本地 build/flash 后用 MotoNav APP 实测，**天气正常显示，验收通过**。未由助手提交。遗留（不影响固件验收）：HOST golden 重生成与 `figos check`、实机 `$MEM` 对比 PLAN-013 基线仍待用户在有 `make` 的环境验证。
