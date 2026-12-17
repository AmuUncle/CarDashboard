# HYC 去除 WiFi（协议栈为主）调研参考

> 文档类型：**调研参考**，供用户审核，非实施计划。本文不修改任何代码。
> 调研对象：`HYC`（基于 figOS，ESP32-S3 / IDF 5.5.6，当前 WiFi 启用）
> 调研日期：2026-12-17
> 说明：本文只梳理「HYC 的 WiFi 有什么、去掉会怎样、哪些能去/要留」，不划定实施阶段、不授权实施。是否立项、如何拆分，待用户确认后按协作流程另出计划草案。

---

## 0. 一句话结论

HYC 的 WiFi **不是一个可独立关掉的开关**：它既是 esp_wifi/lwIP/ESP-NETIF/mbedTLS 的协议栈底座，又是 figOS Link、天气、SNTP 校时、Improv/SoftAP 配网的共同前提。彻底去除需要「改 `CMakeLists.txt` 的 `REQUIRES` + 裁剪/守卫一批 `.c` 源文件 + 清理 sdkconfig」，并非单一配置开关。核心启动与本地 UI 有 `minimal` 无网络路径可证，**去掉 WiFi 后系统仍能启动并显示 UI**，但 Link/Controller/天气等会连带失效，时间退化为仅 USB/手动，替代通信通道只剩 USB 串口（BLE 目前不存在）。

---

## 1. 现有 WiFi 协议栈（要去掉的主体）

### 1.1 组件构成与依赖来源

| 组件 | 来源 | 性质 |
|---|---|---|
| `esp_wifi` | `components/figos/CMakeLists.txt:21` 显式 `REQUIRES` | **纯 WiFi**，去掉后其自动依赖 `esp_phy`/`wpa_supplicant`/`esp_coex` 一并消失 |
| `esp_netif` | `figos/CMakeLists.txt:22` 显式 | 共用（HTTP/Link/热点都需要） |
| `esp_event` | `figos/CMakeLists.txt:22` 显式 | 共用 |
| `lwip` | esp_wifi / esp_netif / esp_http_client / wamr 自动带入（`build/project_description.json`） | 共用，保留 |
| `mbedtls` | `figos/CMakeLists.txt:22` 显式 | 共用（HTTPS + SHA256/base64 + coredump） |
| `esp_http_client` / `esp-tls` / `tcp_transport` | `figos/CMakeLists.txt:22` 显式 + HTTPS 自动带入 | 共用（天气 HTTPS） |
| `esp_https_ota` | 构建内有，但**源码无调用**（OTA 未实现） | 可按规划决定 |
| `mdns`（IDF 组件） | **不存在**。设备 mDNS 是手写 `link/lk_mdns.c`（lwIP socket），sdkconfig 只有 `LWIP_DNS_SUPPORT_MDNS_QUERIES=y` | 非 IDF 组件 |

证据：`components/figos/CMakeLists.txt:21-22`、`main/CMakeLists.txt:3`、`components/wamr/CMakeLists.txt:40`、`build/project_description.json:91-104,871-893,1051-1064`。

### 1.2 关键配置（sdkconfig / sdkconfig.defaults）

- `sdkconfig:1408 CONFIG_ESP_WIFI_ENABLED=y`；WiFi 主段 `:1405-1471`（静态 RX=8 / 动态 RX=24、TX=16、NVS 使能 `:1423`、绑核 0、WPA3-SAE、 enterprise `:1468`、A-MPDU 关闭 `:1420-1422`）。另有旧兼容镜像段 `:3201-3231 CONFIG_ESP32_WIFI_*`（非独立生效）。
- `sdkconfig:1704 CONFIG_LWIP_ENABLE=y`（`:1704-1887`）、`sdkconfig:1174 CONFIG_ESP_NETIF_TCPIP_LWIP=y`、`sdkconfig:1002 CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS=y`。
- mbedTLS：`:1894 EXTERNAL_MEM_ALLOC=y`、`:1897 ASYMMETRIC_CONTENT_LEN`、`:1918 CERTIFICATE_BUNDLE=y`。
- `sdkconfig.defaults`（内存策略，`:32-53`）：注释「**Wi-Fi 与 TLS 主要在 PSRAM，内部 RAM 留给面板 DMA 带和应用渲染条**」；`SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`(:36)、`MBEDTLS_EXTERNAL_MEM_ALLOC=y`(:37)；TCP 窗口加大到 32KB(:42-43)；`:45-52` 板测记录：关 A-MPDU 后 24KB 上传 18/18 成功；`:76-78` **关 WiFi TX IRAM opt 省回 >10KB**（TLS 握手时内部 RAM 最低 30-31KB，逼近 32KB 门槛）。
- `sdkconfig:1839-1843` SNTP 每小时校准；`sdkconfig:1261 SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`。

### 1.3 分区与内存影响

- `partitions.csv:5 nvs@0x9000/0x6000`：存设置、WiFi 凭据、Link 身份与授权（`design/os/foundation.md:29`）；`sdkconfig:1423` 驱动写 `nvs.net80211`。
- `partitions.csv:7 phy_init@0x11000/0x1000`：WiFi PHY 校准数据。
- `nvs_keys@0x12000`：NVS 加密密钥（量产出货用）。
- **内部 RAM 是头号约束**：`design/os/wifi-setup.md:120-131` 记 WiFi+lwIP 与面板 DMA 共享内部 RAM，WiFi 连着时仅剩 25-28KB（最低 26KB），`FIG_INTERNAL_FLOOR=30KB` 已是告警线；`design/os/power.md:44-45` 记关 WiFi IRAM opt 省回 >10KB。
- **口径提示**：`docs/内存记录.md:13-22`（2026-12-17 实测）显示 internal free≈120KB / minEver≈52KB，远高于文档里的 30KB。该记录**未标注采样时 WiFi 是否开启**，不能直接当作「WiFi 占用」证据。

---

## 2. 依赖 WiFi 的上层功能（去掉的连带面）

| 功能 | 依赖性质 | 关键证据 |
|---|---|---|
| **figOS Link**（App↔Mac/主机：身份、Noise 握手、授权、notes/files/outbox、日志导出、截图规划） | **强依赖** | `link.c:180-194`（首次身份必须 `net_up()`）、`link.c:385 FIG_LINK_ST_NO_WIFI`、`link_net.c:398/557`、`link/lk_mdns.c`；`README.md:99-110`、`getting-started.md:189-193` |
| **Controller app** | **强依赖 Link** | `apps/controller/controller.c:208,251,314,347`（`fig_link_request` 取 deck/set/act）、`:419` 状态机 |
| **Notes app** | 同步/听写强依赖，本地缓存可离线 | `apps/notes/notes.c:281,333,719,845`、`:1320`；`design/round-shell/notes.md:128-143` |
| **Weather app** | **强依赖 HTTPS** | `apps/weather/weather.c:1-5,166-177,189-192`；无网显示「无 Wi-Fi」/`--°` |
| **SNTP 校时** | 强依赖 WiFi，但有替代 | `core/net.c:201-209`（pool.ntp.org / time.apple.com）、`sys/clock.c:343,361`；替代见 §4 |
| **Improv over USB / SoftAP 热点配网** | 目的就是拿 WiFi | `core/improv.c:1-4,76-127`、`core/portal.c:105-147,321-465`、`sys/wifi_ui.c:351-478` |
| **HTTPS 客户端** | 走 lwIP/mbedTLS，无网即 `FIG_ERR_OFFLINE` | `core/http.c:14,80-108,226` |
| **mDNS / DNS-SD**（手写） | 依赖 lwIP socket + 网络接口 | `link/lk_mdns.c:1-5,20-21` |
| **OTA 升级** | **不存在**（文档标 not built yet） | 无 `esp_https_ota_*` 调用；`known-issues.md:84`；分区 `ota_0/1` 仅预留 |
| SmartConfig | 不存在 | 全仓无命中 |

### 不受 WiFi 影响（可保留）

图形/字体/主题/动画（`gfx.c`/`text*.c`/`ui/*`）、本地 app（Timer/Lamp/Orbit/Pomodoro/Tiles/Level/TiltMaze/Playground 除 Link 演示屏）、文件系统/设置/恢复机制、音频/IMU/LED/旋钮、日志环。系统本就有安全模式无网络路径：`sys/os.c:964,989,1018-1024`（`minimal` 时跳过 `net_start()` 与 `fig__link_init()`，仍启动 UI）。

---

## 3. 去掉 WiFi 的依赖链裁剪清单（非实施，仅列范围）

**必须同步处理，否则编译失败：**

1. **构建配置**：`components/figos/CMakeLists.txt:21-22` 移除 `esp_wifi`（及视情况 `esp_netif`/`esp_event`/`esp_http_client`）；`sdkconfig` 关 `CONFIG_ESP_WIFI_ENABLED`；清理 `sdkconfig.defaults:36-52,76-78` 的 WiFi 专属项（保留 `SPIRAM_TRY_ALLOCATE_WIFI_LWIP` 中与 lwIP 相关部分需评估）。
2. **源文件裁剪/守卫**（直接 include `esp_wifi.h`/`esp_netif.h`/`lwip/sockets.h` 或调用网络 API）：
   - `core/net.c`、`core/net_saved.c`（整个 WiFi 封装）
   - `core/portal.c`、`core/portal_http.c`（SoftAP 配网页）
   - `core/improv.c`（Improv 配网）
   - `core/pm.c:20,50`（`esp_wifi_set_ps()` 绑定屏幕省电）
   - `sys/wifi_ui.c`（WiFi 设置页 + 每帧 `net_frame()`）
   - `link/link_net.c`、`link/lk_mdns.c`（Link 网络与发现）
   - `core/http.c`（天气 HTTPS，去 WiFi 后可删或保留为纯离线占位）
3. **App 层**：`apps/weather`（永远离线）、`apps/controller`（无 Link 不可用）、`apps/notes`（同步失效、`playground` 的 Link 演示屏）需按产品决定裁剪或改造。
4. **UI 文案**：`FIG_LINK_ST_NO_WIFI`、`"No Wi-Fi"`、`"Time not set"`、Link 状态卡（`docs/patterns.md:202-207`、`components.md:556-587`）需重做。
5. **分区**：`phy_init` 可评估移除；`nvs`/`nvs_keys` 因存设置/Link 身份**保留**；`ota_0/1`（预留）不动。

### 可安全去除 vs 共用需保留

- **可安全去除**：`esp_wifi` 及其自动依赖 `esp_phy`/`wpa_supplicant`/`esp_coex`；`CONFIG_ESP_WIFI_*` 全段；`PHY` 校准分区。
- **共用需保留**：`lwip`、`esp_netif`（若保留 HTTP/Link）、`esp_event`、`mbedtls`（SHA256/base64/coredump）、`esp-tls`/`tcp_transport`（若保留 HTTPS）、`nvs_flash`（设置）、`esp_timer`（UI）、`SPIRAM_TRY_ALLOCATE_WIFI_LWIP`（lwIP 部分）。
- 注意：`bt` 的 Kconfig 依赖里含 `esp_wifi`（`project_description.json:98`），当前 BLE 未启用不受影响；但**若后续引入 BLE（见蓝牙调研），需评估此依赖**。

---

## 4. 去 WiFi 后的能力与替代通道

### 4.1 时间同步（无 RTC）

板载无 RTC（`design/os/time-setting.md:1-4`、`AGENTS.md:991`）。去 WiFi 后 SNTP 消失，剩两条已实现路径：

1. **USB 串口自动校时（推荐）**：`sys/clock.c:269-294` 的 `clock EPOCH [POSIX [IANA]]`；主机 `tools/board/serial.py:108-124` 在连接/重启/每 600s 自动发。
2. **手动设置**：Settings › Date & time；`clock.c:313-322` 的 `time set` / `time zone`（70 时区 POSIX 规则内置、离线可用）。

跨软复位靠 `RTC_NOINIT_ATTR` + `LIBC_TIME_SYSCALL_USE_RTC_HRT` 续走（`clock.c:1-5,108-114,352-355`），但**断电/EN 复位回 1970**，UI 显示 "Time not set"、表盘虚线（`time-setting.md:34-48`）。未发现 App 经 Link 校时的路径。

### 4.2 通信替代

- **BLE：当前不存在**。`CONFIG_BT_ENABLED` 未启用、无 `bt` 依赖；`docs/移植记录/蓝牙移植调研-参考.md` 是「引入 BLE」的独立未立项调研，非现状替代。
- **USB Serial/JTAG：唯一现成不依赖 WiFi 的主机通道**（`sdkconfig.defaults:19`、`os.c:953`），已承载 Improv、校时、日志、`figos-board flash/coredump/shot`。但数据传输协议需重写，手机侧无现成 USB 通道。
- **Link over LAN 本质就是 WiFi**，不是替代。

---

## 5. 与既有方向的冲突与已知约束（需在立项时处理）

1. **这是一次架构级反转，无文档依据**：`getting-started.md:191`「Wi-Fi is needed for the time, Weather and figOS Link」、`README.md:99`「Connect device apps over Wi-Fi」、`wifi-setup.md:24`「Wi-Fi always starts at boot」均把 WiFi 当默认在线底座。全仓无「去 WiFi/纯离线/裁剪协议栈」的既定记录。蓝牙调研是独立提案，不能解读为「以 BLE 换 WiFi」已批准。
2. **Link 兼容承诺**：`README.md:179`「Link wire protocol 1.0，任何设备与主机互通」，改动需评估版本影响；`figstore` 2MB durable outbox（`foundation.md:39,79`）、`sys/logs over Link`、`installable apps over Link`（`installable-apps.md:165,209`）连带。
3. **内存收益需实测**：文档称 WiFi 占内部 RAM 25-30KB + IRAM >10KB + PSRAM 缓冲，但 `内存记录.md` 实测口径与文档不符且未标注 WiFi 状态。建议先补测「WiFi 开/关」两态 `$MEM`（`wifi-setup.md:115-118` 提供 `wifi ram`/`wifi sim`/`p11-wifi.scn` 手段），再评估收益。
4. **去 WiFi 与后续引入 BLE 的 flash/内存增量应合并评估**（OTA 槽各 6MiB 余量，见蓝牙调研 `:50`）。

---

## 6. 关键源码/文档索引（HYC）

| 文件 | 作用 |
|---|---|
| `components/figos/CMakeLists.txt:21-22` | 协议栈 REQUIRES 清单（裁剪入口） |
| `components/figos/core/net.c` / `net_saved.c` | WiFi 驱动封装、SNTP、连接管理 |
| `components/figos/core/portal.c` / `portal_http.c` / `improv.c` | SoftAP/Improv 配网 |
| `components/figos/core/pm.c:20,50` | WiFi 省电与屏幕绑定 |
| `components/figos/core/http.c` | HTTPS 客户端（天气） |
| `components/figos/link/link_net.c` / `lk_mdns.c` / `link.c` | Link 网络、发现、身份 |
| `components/figos/sys/os.c:964,989,1000,1018-1024` | 启动流程（`minimal` 无网络路径） |
| `components/figos/sys/wifi_ui.c` / `clock.c` | WiFi 设置页 / 校时 |
| `sdkconfig:1405-1471,1704-1887,1174,1002` / `sdkconfig.defaults:32-53,76-78` | 配置主体 |
| `partitions.csv:5,7-9` | nvs / phy_init / nvs_keys |
| `design/os/wifi-setup.md`、`time-setting.md`、`foundation.md`、`power.md` | 设计决策与内存/约束记录 |
| `docs/移植记录/蓝牙移植调研-参考.md` | 相邻的 BLE 引入调研（未立项） |

---

## 7. 待用户确认（本调研未决）

1. **目标形态**：完全去除 WiFi，还是保留 lwIP/HTTPS 仅禁用 WiFi STA/AP？
2. **Link 处置**：废弃，还是改造为 USB 串口承载（工作量大）？Controller/Notes 是否一并裁剪？
3. **天气/校时**：天气是否接受永久离线？校时是否接受「仅 USB/手动、断电回 1970」？
4. **验证前置**：是否先补测「WiFi 开/关」两态 `$MEM`，再决定裁剪收益？
5. **是否立项**：确认后按协作流程另出可执行计划草案（阶段/产出/验收/风险/资源影响），审核通过才实施。

> 本参考文档不修改任何代码、不编译、不烧录、不提交 git。
