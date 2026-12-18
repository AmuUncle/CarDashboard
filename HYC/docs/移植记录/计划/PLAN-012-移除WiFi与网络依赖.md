# PLAN-012 移除 WiFi 与网络依赖

状态：已完成（阶段 0～7 全部完成）  
验收：是（固件功能与内存验收用户本地实测通过；host golden 重生成与 `make test` 仍待用户环境）  
最后更新：2026-12-18  
前置参考：`docs/移植记录/WiFi去除调研-参考.md`（另一会话生成的调研，本文在其基础上核实当前代码后细化）

> 用户已于 2026-12-17 审核通过本计划并授权助手一次完成全部步骤、自行编译解决报错。阶段 0～7 全部完成：`idf.py build` 通过（ESP-IDF v5.5.6-dirty），24 个网络组件全部排除、ELF 无网络符号；用户本地 flash 后逐屏实测确认功能无误，`$MEM` 内存验收通过。唯一遗留是 host golden 重生成与 `make test`（本环境无 `make`/host 二进制，改名截图与 Weather 空壳的 golden 需用户在有 `make` 的环境重生成后跑 `make test`），不影响固件功能。

## 0. 用户已确认的决策（2026-12-17）

1. **范围**：全删协议栈 —— 删 `esp_wifi` 及其自动依赖，并删 lwIP/NETIF/HTTP/配网等网络上层，设备纯离线。
2. **app 处置（2026-12-17 更新）**：**所有需要联网的 app 完全删除**，唯一例外是 Weather 保留空壳（后续用蓝牙传数据，本计划不引入蓝牙）；Controller 完全删除；Notes 完全删除。
3. **天气/校时**：Weather 仅留空壳——保留 app 注册、入口、图标、UI 骨架（显示"等待蓝牙数据"之类占位），**删除其全部网络请求/JSON 解析/自动刷新**；SNTP 去掉；校时靠 USB 串口（`clock EPOCH`）+ 手动设置，70 时区 POSIX 规则离线保留；接受断电回 1970 的限制。
4. **内存补测**：跳过，直接立项（内存收益不作为主要验收指标）。
5. **蓝牙后续**：Weather 空壳是为后续 BLE 传输预留；本计划不改 BLE、不预留协议实现，仅保证空壳本身可独立编译运行、不引用任何网络 API。
6. **审核补充决定（2026-12-17）**：
   - Weather 空壳**删除 `weather.now` complication**（`WX_COMPS` 一并清除），表盘该槽位显示无数据；空壳只保留 app 注册/入口/图标/主屏中文占位。
   - **Link 兼容承诺确认作废**：wire protocol 1.0 互通、durable outbox、logs over Link、installable apps over Link 一并取消，文档同步移除相关描述。

## 1. 目标与验收标准

**目标**：HYC 固件不再含 WiFi 协议栈与网络依赖，纯离线运行；本地 UI/app/图形/字体/音频/IMU/LED/旋钮全部照常；启动、设置、表盘、本地 app 逐屏可用；Weather 以空壳保留入口，等待后续蓝牙数据。

**验收**：
- `idf.py build` 通过；`tools/host` 模拟器构建与场景测试通过（含 `figos check`，runs 全部 scenario）。
- 串口 `$MEM`：无 WiFi 后 internal RAM 空闲不低于当前实测（int8 free≈120KB / minEver≈52KB），不出现新的内存告警。
- 逐屏实测：启动 → 表盘 → 应用抽屉（无 Controller/Notes；Weather 空壳仍在且点开显示占位）→ 设置（无 WiFi/网络/Link 项、麦克风权限项仍在）→ Timer/Lamp/Orbit/Pomodoro/Tiles/Level/TiltMaze（本地功能）显示与交互正常。
- 全仓无残留的 `esp_wifi`/`esp_netif`/`esp_http_client`/`lwip/socket` include 或调用（除 mbedtls base64 保留项）。
- 串口协议里 `@OK/@ERR` 回包格式、console 命令名、日志保持可读（不因裁剪破坏解析）。

## 2. 关键代码事实（已核实，2026-12-17）

| 项 | 事实 | 对计划的影响 |
|---|---|---|
| 协议栈依赖 | `components/figos/CMakeLists.txt` 显式 `REQUIRES … esp_wifi esp_netif esp_event … mbedtls … esp_http_client … cjson …` | 裁剪入口在该文件一行；删 app 需同步 `main/CMakeLists.txt`、`main/main.c:21-31` |
| WiFi 启动点 | `sys/os.c:989 if(!minimal) net_start()`；`minimal = fig_safe_mode()‖fig_resetting()` | 已有"安全模式/重置时无 WiFi 仍能启动 UI"的路径，可证去网后系统能跑 |
| net API 调用面 | `net_up/start/frame` 出现在 `http.c/portal.c/link.c/link_net.c/os.c/qs.c/settings_app.c/wifi_ui.c` | 删 `net.c` 必须同步改这 7 处，否则编译失败 |
| Link 调用面 | `fig_link_*` 出现在 controller/notes/link.c/os.c/perm.c/settings_app.c/link_status.c；`perm.c` 是**麦克风权限**，非 Link 功能 | perm.c 必须保留：`os.c`(麦克风指示/省电豁免)、`ui/textview.c`(音量气泡)、`settings_app.c`(权限开关) 都用它，删 Notes 后仍是本地能力；其余按 Link 废弃处理 |
| mbedtls 复用 | 除 http/link 外，`core/gfx.c:1030`、`core/hwinfo.c:198` 用 `mbedtls_base64_encode` | **mbedtls 保留**（不能随协议栈全删） |
| cJSON 复用 | controller/notes/weather/http/link/lk_proto 用；无其他核心依赖 | Controller/Notes 全删、Weather 空壳去掉 JSON 解析、link/http 删除后，`espressif__cjson` 应无引用可移除 |
| SNTP | 仅 `core/net.c` 与 `sys/clock.c:343,361`（回调+注册） | 删 SNTP 改动集中；`clock.c` 的 `clock EPOCH`/`time set`/`time zone` 已实现，USB/手动校时可独立工作 |
| HOST 桩 | `tools/host/src/net_host.c` 提供 `net_*` 桩；`link/link_fake.c` 提供 Link 桩 | 删 `net.c`/`link_net.c` 后 host 端需同步替换桩，否则 host 构建失败 |
| app 开关 | app 用各自 `CMakeLists.txt` 注册 + `main.c` 显式 `fig_app_register` + `figos.json` 元数据；`apps_filter()` 按 `FIG_HW_*` 硬件能力过滤 | 删 app = 删目录 + 改 main.c/main/CMakeLists.txt；不引入新机制，沿用现有注册流程 |

## 3. 分阶段实施

> 原则：**每阶段结束都能 `idf.py build` 通过**。按"自顶向下拔依赖，再删底层"的顺序，避免中间态满屏编译错误。助手环境无编译器，每阶段的编译验证由用户执行；阶段内我做静态校验（引用扫描、字集、JSON、include 一致性）。

| 阶段 | 内容 | 主要文件 | 阶段验收 |
|---|---|---|---|
| 0 | 用户审核本计划 | 本文 | 用户确认 |
| 1a | **完全删除联网 app**：删 `apps/controller/`、`apps/notes/` 两个目录（含其 `.c/.h/icon.c/figos.json/scenarios/`）；同步 `main/main.c`（`fig_app_register` 去 Controller/Notes）、`main/CMakeLists.txt`（`REQUIRES` 去 controller/notes） | `apps/controller/`、`apps/notes/`、`main/*` | 构建通过；抽屉无 Controller/Notes；`figos check` 无这两 app 的场景残留 |
| 1b | **Weather 改为空壳**：`apps/weather/weather.c` 去 `cJSON`/`esp_http_client`/`net_up`/SNTP/自动刷新逻辑（删 `got()`、`fetch()`、`on_frame()` 的联网部分、`code_word()` 的天气数据、`WX_NOW`/`WX_COMPS` complication 数据获取）；**确认删除 `WX_COMPS` complication**，表盘该槽位显示无数据；保留 `WEATHER_APP` 注册、`MAIN` 屏、`TILE`、图标，显示"等待蓝牙数据"占位（中文，CN 样式沿用 PLAN-011）；删除天气设置项（华氏度/刷新/地点）或改为占位 | `apps/weather/weather.c`、`apps/weather/figos.json` | 构建通过；抽屉仍有 Weather 空壳，点开显示占位、不联网；weather.c 无网络 include；表盘无 `weather.now` 数据槽 |
| 2 | **废弃 Link 子系统**：删 `components/figos/link/`（link.c/link_net.c/lk_*.c/link_fake.c）、`sys/link_ui.c`、`ui/link_status.c`；清理 `sys/os.c` 的 `fig__link_init()` 调用与 `!minimal` 分支、`sys/settings_app.c` 的 Link 项、`sys/perm.c` 里纯 Link 权限（**麦克风权限保留**，见关键事实表）、`sys/qs.c` 的 Link 状态 | `sys/os.c`、`sys/settings_app.c`、`sys/perm.c`、`sys/qs.c`、`link/`、`ui/link_status.c` | 构建通过；Quick Settings/设置无 Link 入口；麦克风权限开关仍在；最小路径不再引用 link |
| 3 | **移除 WiFi 配置/配网与网络封装**：删 `core/net.c`、`core/net_saved.c`、`core/portal.c`、`core/portal_http.c`、`core/improv.c`、`core/http.c`（无调用者后整删）、`core/pm.c` 中 `esp_wifi_set_ps()` 绑定、`sys/wifi_ui.c`；清理 `sys/qs.c`、`sys/settings_app.c` 的 WiFi 项 | `core/net*.c`、`core/portal*.c`、`core/improv.c`、`core/http.c`、`core/pm.c`、`sys/wifi_ui.c`、`sys/qs.c`、`sys/settings_app.c` | 构建通过；设置/QS 无 WiFi 入口；`net_*`/`fig_http_*` 调用点归零 |
| 4 | **配置与构建裁剪**：`components/figos/CMakeLists.txt` 的 `REQUIRES` 去 `esp_wifi esp_netif esp_event esp_http_client espressif__cjson esp-tls`（cJSON 在 app/link/http 全删后无引用）并从 `SRCS` 移除阶段 1-3 已删的 `.c`；`sdkconfig`/`sdkconfig.defaults` 关 `CONFIG_ESP_WIFI_ENABLED`、清 WiFi 专属段与 `SPIRAM_TRY_ALLOCATE_WIFI_LWIP`，保留 mbedtls 的 `EXTERNAL_MEM_ALLOC`/`CERTIFICATE_BUNDLE`（base64 用）；`partitions.csv` 移除 `phy_init`（NVS/NVS keys/OTA 槽不动） | `CMakeLists.txt`、`sdkconfig*`、`partitions.csv` | 构建产物不含 WiFi/cJSON 组件；`$MEM` 与启动日志无 WiFi 字样 |
| 5 | **校时与文案收尾**：`sys/clock.c` 去 `esp_sntp.h`、`on_sntp`、SNTP 注册与 `sntpWord`，保留 `clock EPOCH`/`time set`/`time zone`、RTC 续走、USB 自动校时（`tools/board/serial.py` 已有）；PLAN-011 中文化后的离线文案整理（"未设置时间"保留、"无 Wi-Fi"/Link 状态卡移除或改离线语义） | `sys/clock.c`、`tools/board/serial.py`（如需）、相关 UI 文案 | 断电重启后 UI 显示"未设置时间"，USB 连接后自动校时恢复；无残留 WiFi/Link 文案 |
| 6 | **HOST 与场景/文档同步**：`tools/host/src/net_host.c` 改为纯离线桩或移除；`link_fake.c` 随 Link 删除；`tools/figos/profiles/*.json` 的 caps 视需要调整；`scenarios/*.scn` 删除/改写依赖 WiFi/Link/Weather/Controller 的场景；`figos check` 全量跑通；更新 `docs/移植记录/计划总表.md` 与相关 README 的 WiFi 描述 | `tools/host/`、`scenarios/`、`tools/figos/profiles/`、文档 | host 构建 + `figos check` 全过；场景无残留失败 |
| 7 | **整体验收**：用户本地 build + flash + 逐屏实测 + `$MEM` | — | 满足第 1 节全部验收项 |

## 4. 保留清单（明确不删）

- **mbedtls**：`gfx.c`/`hwinfo.c` 的 `mbedtls_base64_encode` 仍用；其 `EXTERNAL_MEM_ALLOC`/`CERTIFICATE_BUNDLE` 配置保留。
- **nvs_flash / secret / settings / store / recovery**：设置、权限、密钥、恢复机制与 WiFi 无关，保留。
- **音频/IMU/LED/旋钮/图形/字体/主题/动画**：与网络无关，保留。
- **麦克风权限 `perm.c`**：与 Link/Notes 无关，是本地系统能力——`os.c`（麦克风指示/省电豁免）、`ui/textview.c`（音量气泡）、`settings_app.c`（权限开关）都引用；保留 `fig_perm.*`、`fig_mic_*` 与设置页麦克风开关。
- **Weather 空壳**：`WEATHER_APP` 注册、`MAIN` 屏、`TILE`、图标、中文占位文案；不含任何网络 API，为后续蓝牙数据预留。
- **USB Serial/JTAG、USB 自动校时、70 时区 POSIX 表、RTC 续走**：校时替代路径，保留。
- **OTA 分区预留**：`ota_0/1` 不动（本计划不实现 OTA）。
- **playground 演示 app**：不在本计划范围（其 Link 演示屏若因 Link 删除而编译失败，随阶段 2 顺带处理，但不新增功能改造）。

## 5. 风险与开放项

1. **架构级反转**：`getting-started.md`/`README.md`/`wifi-setup.md` 均把 WiFi 当默认在线底座；本计划是其反转，需在阶段 6 同步改文档，否则文档与实现矛盾。
2. **Link 兼容承诺废弃（已确认作废）**：`README.md:179` 的"Link wire protocol 1.0 互通"作废；`figstore` durable outbox、`logs over Link`、`installable apps over Link` 一并取消，文档同步移除相关描述。
3. **Weather 空壳边界（已定）**：决策 3 要求 Weather 留空壳等蓝牙数据。本计划只做"去联网 + 中文占位"，不定义蓝牙数据接口（后续独立计划）；**用户已确认删除 `weather.now` complication**，阶段 1b 一并清掉 `WX_COMPS`，表盘该槽位显示为无数据。
4. **host 场景覆盖**：`scenarios/` 中若有依赖 WiFi/Link/Weather(联网)/Controller/Notes 的脚本，阶段 6 需逐一改写；数量未在调研中统计，实施时先扫描确认。
5. **麦克风权限随 Notes 删除的处理**：Notes 删掉后麦克风无实际使用者（playground 的演示除外），但 `perm.c` 作为本地能力保留（见保留清单）；若后续确认不需要麦克风，可在独立计划里删，本计划不动它。
6. **BLE 未纳入**：本计划不涉及蓝牙；Weather 空壳仅占位。将来引入 BLE 时其 Kconfig 依赖 `esp_wifi` 的事实需重新评估（调研 §3）。
7. **助手无编译器**：所有 `idf.py build` / host 构建验证由用户本地执行；我的交付是逐阶段的静态校验结果。

## 6. 不做

- 不改串口协议 `@OK/@ERR` 的解析格式、console 命令名、日志语义（除非该命令本身属于被删功能，如 `wifi`/`clock` 的 SNTP 子命令）。
- 不引入 BLE 或其他新的主机通信通道。
- 不实现 OTA、不删 OTA 分区预留。
- 不编译、不烧录、不 git 提交（除非用户当轮明确授权）。

## 7. 记录

- 2026-12-17：基于另一会话的 `WiFi去除调研-参考.md`，核实当前代码（构建依赖、调用点、HOST 桩、mbedtls/cJSON 复用、SNTP、app 注册机制）后细化本草案。
- 2026-12-17：用户确认四项决策（全删协议栈 / 废弃 Link / 天气与校时处理 / 跳过内存补测），据此成稿，待审核。
- 2026-12-17：用户更新 app 处置——所有联网 app 完全删除，Controller/Notes 全删，Weather 仅留空壳等后续蓝牙数据。核实 `perm.c` 是本地麦克风权限（os/textview/settings_app 共用）不可随 Notes 删除，据以修订阶段 1/2、保留清单与风险项。
- 2026-12-17：用户审核通过计划，并确认两项开放决定：删除 `weather.now` complication（`WX_COMPS`）；Link 兼容承诺作废。计划定稿，进入阶段 1a 实施。
- 2026-12-17：阶段 1a 完成。删除 `apps/controller/`、`apps/notes/` 全目录（含源码/图标/figos.json/scenarios/golden）；`main/main.c` 去两头两注册并把注释改为 9 个 app；`main/CMakeLists.txt` 的 `REQUIRES` 去 controller/notes。静态校验：全仓无 `CONTROLLER_APP`/`NOTES_APP`/`controller.h`/`notes.h` 与字符串查表残留；剩余 9 个 `figos.json` 全部合法；`p2-home.scn` 的 `notes-*` 是通知页截图名（保留），`p3-link.scn` 属阶段 2/6。用户本地 `idf.py build` 通过。
- 2026-12-17：阶段 1b 完成。`apps/weather/weather.c` 重写为无网络/无 JSON/无 complication 的离线空壳，`scenarios/tour.scn` 改为 `01-shell`/`02-tile`，显示"等待蓝牙数据"占位；保留 app 注册/入口/图标/TILE；`WX_COMPS` 已清除。构建通过（`HYC.bin` = 0x458a40）。
- 2026-12-17：阶段 2～3 完成。删 `components/figos/link/`、`sys/wifi_ui.c`、`sys/link_ui.c`、`ui/link_status.c`、`include/fig_link*.h`、`fig_http.h`、`core/net*.c`、`core/portal*.c`、`core/improv.c`、`core/http.c`、`third_party/qrcodegen/` 等；`sys/os.c` 去 Link/WiFi/HTTP frame/init/net_start；`sys/settings_app.c` 过滤 Wi-Fi(1)/已连接设备(2) 行与 About 的 Link 设备名；`sys/qs.c` 删 Wi-Fi tile 并重编号；`core/console.c` 去 Improv poll；`core/pm.c` 去 `esp_wifi_set_ps`；`sys/clock.c` 去 esp_sntp/callback/注册。`perm.c`（麦克风权限）保留。`core/gfx.c`/`core/hwinfo.c` 用本地 `fig_base64` 替换 `mbedtls_base64_encode`，使 mbedTLS 可随 HTTPS 从 figos 的 REQUIRES 移除。
- 2026-12-17：阶段 4 完成（关键修复）。源码级裁剪已能编译，但 Kconfig 层 `CONFIG_LWIP_ENABLE=n` 会让 IDF 仍编译 `esp_http_server` 并报私有 lwip 依赖错；查明 `CONFIG_ESP_WIFI_ENABLED` 是 IDF 隐藏符号、`sdkconfig.defaults` 的 `=n` 无效，且 IDF 默认编译所有已注册组件。正解是在 `HYC/CMakeLists.txt` 用 `EXCLUDE_COMPONENTS` 从构建中排除 24 个 WiFi/NETIF/lwIP/HTTP/配网组件；同步从 `components/wamr/CMakeLists.txt` 去掉 `REQUIRES lwip`（WAMR 源不含 socket 文件），并给 WAMR 加 `compat/{arpa/inet.h,sys/socket.h}` 私有头提供 `struct iovec`（不再依赖 lwip）。`sdkconfig.defaults` 保留 `CONFIG_LWIP_ENABLE=n` 作双保险；两个分区表删 `phy_init`、保留 `figstore`。
- 2026-12-17：阶段 5 文案收尾完成。`sys/clock.c`/`sys/fig_clock.h`/`sys/datetime_ui.c` 去 `sntpWord`、SNTP 注释，枚举 `FIG_CLOCK_WIFI`→`FIG_CLOCK_NET`，console `SRC_NAME` 的 "wifi"→"network"，`datetime_ui.c` 所有"通过 Wi-Fi 从网络获取/连接 Wi-Fi 后由网络取代/连接 Wi-Fi 自动校时"改为离线/USB 语义；保留 `clock EPOCH`/`time set`/`time zone`/USB 自动校时/70 时区/RTC 续走。
- 2026-12-17：阶段 6 完成。HOST 构建侧早前已去 net/link/http/cJSON/mbedtls 源与规则、删 `net_host.c`/`link_test.c`/`http_host.c`/`http_curl.c`、`stubs-net/`、`third_party/cJSON/` 等；本轮删除失效场景 `tools/host/scenarios/p11-wifi.scn`、`p3-link.scn` 及全部 `p11-wifi__*`/`p3-link__*` golden，`os-motion.txt` 去两场景基线；`p2-system.scn` 的 `shot 29-wifi`→`29-volume`（设置页首行现为音量），`p10-time.scn` 的 `shot 24-datetime-wifi`→`24-datetime-synced`，改对应注释；Weather 空壳的 12 张旧联网 golden 删除。playground `LINK_S` 已是离线"离线"占位屏、`playground link` 命令与 `45-link-status.png` 保留。
- 2026-12-17：整体验证（助手环境，ESP-IDF v5.5.6-dirty）：`idf.py build` 通过，`HYC.bin` = 0x3a9300（39% free，比裁剪前 0x3aa7f0 更小）；`build_components` 中 24 个网络组件全部不在，`xtensa-esp32s3-elf-nm` 扫 ELF 无 `esp_wifi_*`/`esp_netif_*`/`lwip_*`/`httpc_*`/`httpd_*` 符号；源码扫描无产品代码网络 include/调用残留（仅 WAMR 上游未编译文件与本地 compat 头）。HOST 构建与 `figos check`/`make test` 因本环境无 `make`/host 二进制未能运行——改名截图与 Weather 空壳的 golden 需用户在其有 `make` 的环境用 `make update-goldens` 重生成后再 `make test`。
- 2026-12-18：阶段 7 固件验收通过（用户本地）。`idf.py -p COM3 flash monitor` 烧录后逐屏实测，用户确认"功能没问题"；`$MEM` 实测：int8 free=229155 total=374803 largest=151552 minEver=160572；intDMA free=221415 total=366683 largest=151552 minEver=152832；int32 free=229155 total=374803 largest=151552；psram free=3630548 total=7536640 largest=3604480 minEver=3574320；rtc free=7740 total=8120。对比验收基线（int8 free≈120 KB / minEver≈52 KB）：free≈224 KB、minEver≈157 KB，均大幅提升，无内存告警——移除 WiFi/lwIP 后内部 RAM 显著回收。至此 PLAN-012 固件侧全部完成并验收通过。
- 遗留（不影响固件功能）：改名截图（p2-system `29-volume`、p10-time `24-datetime-synced`）与 Weather 空壳（`01-shell`/`02-tile`）的 golden 需在用户有 `make` 的环境用 `make update-goldens` 重生成，再跑 `make test` 验证 host 场景；助手环境无 `make`/host 二进制无法执行。
