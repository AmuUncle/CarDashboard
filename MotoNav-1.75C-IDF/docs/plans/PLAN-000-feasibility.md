# PLAN-000 · New-MotoNav-1.75C 移植到 ESP-IDF v5.5.6 可行性方案

- **状态**：**已确认 / 实施中**（§9 七项于 2026-11-30 逐项拍板；`PLAN-001` 的 P0 骨架已落地并由 AI 自行编译零错误，P1~P4 待续）
- **日期**：2026-11-30
- **源工程**：`../New-MotoNav-1.75C/firmware/boards/175/MotoNav/`（**只读参照，不改一个字节**）
- **目标工程**：`MotoNav-1.75C-IDF/`（已确认，与 `HaloWatch-IDF` 命名对齐）
- **参照工程**：`../CircleBase/firmware/`（同板、同 IDF 版本、已跑通）、`../HaloWatch-IDF/`（Arduino→IDF 成功先例）
- **分工**：AI 改代码并自测到「可编译」；老大负责 `idf.py build` / 烧录 / 真机验收，编译报错贴回由 AI 修（沿用既定规矩）

---

## 0. 结论先行

**可行，但属于「大工程等价移植」，不是改几个 `#include` 就能完事。**

三条有利证据：

1. **原工程底层已经是半个 IDF**：`spi_device_*`（QSPI 推屏）、`driver/i2s_std.h`（ES8311 开机音）、`host/ble_gatt.h` / `host/ble_att.h`（AMS 客户端）、`freertos/FreeRTOS.h` + `xTaskCreatePinnedToCore`（双核绘制）、`portENTER_CRITICAL`、`heap_caps_*`、`esp_reset_reason()` 全是 IDF 原生 API，Arduino core 本来就是 IDF 的封装层，这些代码**原样可编**。
2. **同板同版本有现成工程**：CircleBase 就是这块 1.75C 上的 ESP-IDF 5.5.6 工程，32MB Flash / 8MB OPI PSRAM / NimBLE / CO5300 / USB-SJ console / NVS / 分区表全部现成（见 §4.5 复用地图）。
3. **同工作区有完整移植先例**：`HaloWatch-IDF` 已把另一个 Arduino 工程去 Arduino 化并真机跑通，其 README 的「原 Arduino API → IDF 替代」映射表和 `PLAN-001-esp-idf-port.md` 可直接当施工手册。

四个硬骨头（详见 §7 风险表）：

- **86 个源文件 / 20,175 行，且是单编译单元**：`.ino` 按依赖顺序 `#include` 全部 `.h`，头文件里全是全局变量与隐式依赖，强行拆组件极易出错 → 建议**保留单编译单元**（§5.2）。
- **BLE 是复合双角色**：不只是 NUS 三特征，还带 HID over GATT 媒体键服务 + 主动连手机 AMS 的 GATT Client（`BLEDevice::setCustomGapHandler`）。CircleBase 只有单服务 peripheral，没有现成模板 → 最大风险点。
- **四套 Arduino 垫片**：`String`(71 处)、`gfx->`(153 处)、`Serial.*`(53 处)、`Wire.*`(33 处) / `Preferences`(14 处) / `ps_malloc`(40 处)，其中 `String` 语义一致性最容易被低估。
- **QSPI 总线所有权**：原工程自己起 `fastDev` SPI 设备、自己拉 CS 推像素，与 BSP/LVGL 的显示句柄会抢同一条 SPI2_HOST → 不能用「照搬 CircleBase 显示栈」的思路。

**一句话路线**：保留全部绘制算法与协议字节流，只替换「Arduino 壳」和「底层驱动入口」；从 CircleBase 取工程骨架 / 硬件初始化参考 / BLE 模板 / 内存配置经验，**但不引入 LVGL、不换 UUID、不改绘制管线**。

---

## 1. 「功能完全不变」的定义（硬约束）

| # | 约束 | 验收方式 |
|---|---|---|
| 1 | **BLE 协议字节级不变**：服务/特征 UUID 保持 `6e400001/2/3`，`6e40` 广播、MTU 517、2M PHY、配对安全模型（DisplayOnly 6 位码 / 绑定 / 防中间人 / 60s 未认证踢连）、`'B'` 文字位图帧、`'M'` 地图大块帧、`K/N` 去重 ACK、全部 `#` 文本指令 | 现有 **iOS / Android 客户端一行不改**，直连即可用 |
| 2 | **画面逐像素等价**：双缓冲、任意角度旋转、双核脏行并行绘制、圆环 LUT、所有页面 / 动画 / 字库 / 开机动画原样 | `FPS BENCH` / `shot` 输出与原工程逐字节比对 |
| 3 | **设置项不变**：NVS namespace `motonav` 及 19 个 key（`qspi`/`rot`/`rotd`/`bootbrand`/`mediahid`/`fastf`/`powersave`/`sound`/`soundvol`/`soundcfg`/`gmount2` …） | 读写行为对齐、断电重启仍在；本次已确认允许全新烧录重设，**不要求**带过 Arduino 版旧值（见 §9 第 5 项） |
| 4 | **串口调试链不变**：`FPS BENCH`、`G` 仪表流、`#GD` 诊断等自定义文本/二进制协议 | 原 Python 工具能解析 |
| 5 | **外设行为不变**：触控、AXP2101 电源/自动关机、QMI8658 仪表、ES8311 开机音、PWR/BOOT 按键、亮度 | 真机逐项走 |
| 6 | **版本号以源码为准**：`FirmwareConfig.h` 是 `v7.12.10-pages.175c.9`（比 README 写的 `pages.5` 更新） | 不改 `FW_VERSION` |

> **不做**：不改原仓库、不新增功能、不改动画参数、不改 UI 布局、不重做字库、不做 OTA（原版未用）、**不引入 LVGL**。

---

## 2. 范围界定

**做**：新建独立 IDF 工程骨架 → 建 Arduino 适配层 → 接回显示管线 → 接回 BLE 三服务 → 接回外设/NVS/串口 → 编译修错 → 等价验收。
**不做**：iOS / Android 客户端（不改）、`boards/185b`（1.85B 板型，本次只做 175）、Arduino 构建链（`build.py` / 一键烧录包，仅作对照，不迁移）、LVGL / WiFi / SPIFFS。

---

## 3. 板级事实（出处：`esp32-s3-board-ref/references/pinout.md` + 原工程 `pin_config.h`）

| 外设 | 引脚 / 参数 | 备注 |
|---|---|---|
| CO5300 AMOLED | QSPI：SDIO0~3 = **4/5/6/7**，SCLK = **38**，CS = **12**，RESET = **1**，466×466 RGB565 | 官方 Arduino 示例 `02_GFX_AsciiTable` |
| CST9217 触控 | I2C `0x5A`，SDA = **15**，SCL = **14**，INT = **11**，RST = **2** | 与 PMU / IMU / Codec 共用总线 |
| AXP2101 PMU | I2C，宏 `XPOWERS_CHIP_AXP2101` | 误关输出会整板掉电，调试时务必接 USB 或电池 |
| QMI8658 IMU | I2C（同总线） | G 仪表 / 姿态 |
| ES8311 / ES7210 | I2S：BCLK **9**、LRCK **45**、DIN **10**、MCLK **16**、DOUT **8**、PA **46** | 官方示例 `07_ES8311` / `06_ES7210` |
| 主控 | ESP32-S3R8，双核 240MHz，8MB OPI PSRAM，32MB Flash | `CONFIG_SPIRAM_MODE_OCT=y` |

> ⚠️ **原 `pin_config.h` 里 I2S 引脚宏有两套且命名互相冲突**（`I2S_MCK_IO 16` vs `MCLKPIN 42`；`I2S_DI_IO 10` vs `DOPIN 10` / `DIPIN 8`）。移植时**按原工程实际引用的宏原样保留**，不要按官方表「顺手改正」——改了就不是等价移植。42 脚还涉及 JTAG/strapping，需核对原理图后再动。

---

## 4. 可行性取证（已核实，非推测）

### 4.1 版本基线

| 项 | 事实 | 出处 |
|---|---|---|
| 源工程框架 | Arduino-ESP32 core，FQBN `esp32:esp32:esp32s3:FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,PSRAM=opi,CDCOnBoot=cdc` | `firmware/build.py:9` |
| core 版本口径 | `build.py` manifest 写 `3.3.12`；`firmware/README.md` 写 `3.3.10`；`HaloWatch-IDF/README.md` 记 `3.3.11 基于 IDF 5.5.5` | **已确认以 `build.py` 的 3.3.12 为准**，README 的 3.3.10 记为旧记录（见 §9 第 6 项） |
| 目标 IDF | v5.5.6（本机 `D:/Espressif/esp/v5.5.6/esp-idf`） | 项目长期笔记 |
| 结论 | 同属 5.5.x，patch 级差异；`HaloWatch-IDF` 已实测只遇到 3 处 API 差异（GPIO LL / FreeRTOS Kconfig / `esp_random` 头） | `HaloWatch-IDF/README.md §IDF 5.5.6 版本差异` |

> 跨 bugfix 升级后先 `idf.py fullclean`；私有头（`hal/gpio_ll.h`、`hal/spi_ll.h`、`soc/*`）不承诺跨版本稳定，编译报错逐项适配。

### 4.2 源工程量化

| 指标 | 数值 |
|---|---|
| 源文件 | **86** 个（`.h` / `.ino`），共 **20,175 行** |
| 结构 | `MotoNav.ino`（409 行）+ 根目录 34 个 `.h` + `src/` 下 40+ 个 `.h`，**按 `#include` 顺序表达依赖**，每个头文件注明「由 MotoNav.ino 按依赖顺序包含，仅编译一次」 |
| 入口 | `setup()` 48–163 行（硬件/画布/NVS/BLE/HID/AMS/广播），`loop()` 169–409 行（收包 30 条/轮、页面调度、动画、推屏、电源） |
| 文本指令 | `CommandReceiver.h` 至少 30 种 `#` 前缀（`#TIME` / `#TL*` / `#LY` / `#ML` / `#BC` / `#WX` / `#AMS?` / `#UNPAIR` …），另有 `'B'` 位图、`'M'` 地图大块 |
| 文件系统 | `FFat` / `SPIFFS` / `LittleFS` / `File` **0 命中** → 24MB FAT 分区原版就没用上 |
| 三方库 | `libraries/`：`GFX_Library_for_Arduino`（官方锁 **1.6.4**）、`SensorLib`（**0.3.3**）、`MotoNavIpcStackGuard`（`-Wl,--wrap=xTaskCreatePinnedToCore` 栈监控） |

### 4.3 已经是原生 IDF 的部分（原样保留）

| 模块 | 已用 IDF API |
|---|---|
| `DisplayPipeline.h` / `FpsBaseline.h` | `driver/spi_master.h`：`spi_bus_add_device` / `spi_device_acquire_bus` / `spi_transaction_ext_t` / `SPI_TRANS_MODE_QIO`，`heap_caps_aligned_alloc(..., MALLOC_CAP_DMA)` |
| `RowWorker.h` | `xTaskCreatePinnedToCore` / 二值信号量，双核 `parallelRows()` |
| `DeviceInstruments.h` | `driver/i2s_std.h`、`esp_timer`/`micros()`、QMI8658 寄存器直读 |
| `AppleMediaClient.h` | `host/ble_gatt.h`、`host/ble_att.h`、`host/ble_uuid.h`、`freertos/queue.h`（AMS GATT Client） |
| `Bluetooth.h` / `.ino` | `ble_gap_set_prefered_default_le_phy` / `ble_gap_write_sugg_def_data_len` / `ble_gap_terminate` |
| 全局 | `portENTER_CRITICAL`、`heap_caps_get_free_size`、`esp_reset_reason`、`esp_sleep_get_wakeup_cause`、`ps_malloc`(40 处) |

### 4.4 Arduino 依赖量化（机械替换，但量大）

| Arduino API | 处数 | 替换策略 |
|---|---:|---|
| `gfx->`（20 种绘图原语） | 153 | `getFramebuffer`(27) / `fillTriangle`(24) / `fillRect`(21) / `fillScreen`(12) / `fillCircle`(10) / `drawLine`(10) / `fillRoundRect`(8) / `drawFastHLine`(8) / `drawCircle`(7) / `setFramebuffer`(4) / `flush`(3) / `drawPixel`(3) / 文本 6 等 → **最小 GFX 兼容类**（直接对 `uint16_t* fb` 操作）或搬 `Arduino_GFX` 基类源码 |
| `String` | 71 | 搬 Arduino `WString` 实现或自写子集（`length`/`startsWith`/`substring`/`indexOf`/`toInt`/`+`/`+=`/`==`/`c_str`），**语义必须逐项对齐**，协议解析大量依赖 |
| `Serial.*` | 53 | 照搬 `HaloWatch-IDF` 的 `hc_puts/hc_printf/hc_write/hc_available/hc_read` + USJ 裸驱动（保住二进制调试流） |
| `Wire.*` | 33 | 兼容垫片 → `i2c_master`（新 API）或 `driver/i2c_master.h`；或复用 CircleBase `bsp_i2c_get_handle()` 共享总线 |
| `Preferences` | 14（19 个 key） | `nvs_open("motonav", ...)` 垫片，**namespace 与 key 不变** |
| `ps_malloc` | 40 | `heap_caps_malloc(n, MALLOC_CAP_SPIRAM)` |
| `millis()` / `delay()` / `micros()` |  pervasive | `esp_timer_get_time()/1000`、`vTaskDelay(pdMS_TO_TICKS())`；**`CONFIG_FREERTOS_HZ=1000` 必须**，否则 `delay(1)` 退化成不阻塞、帧节奏全乱（HaloWatch-IDF 已踩过） |
| `pinMode` / `digitalRead` / `digitalWrite` | 少量 | `gpio_config()` / `gpio_get_level()` / `gpio_ll_set_level()`（5.5.6 上 `GPIO_OUT_W1TS_REG` 宏不在 include path，用 LL API） |
| `setup()` / `loop()` | 2 | `app_main()` + 独立 loop 任务或加高 `CONFIG_ESP_MAIN_TASK_STACK_SIZE` |
| `BLEDevice` / `BLEServer` / `BLECharacteristic` / `BLEHIDDevice` / `BLE2902` / `BLESecurity` | 见 §5.5 | 换 IDF 原生 NimBLE，**最大改造面** |

### 4.5 复用地图（老大特别指出参考 CircleBase）

**从 `CircleBase/firmware/` 取**（同板、同 IDF 5.5.6、真机验证过）：

| 拿什么 | 具体文件 | 用途 |
|---|---|---|
| 工程骨架与组件注册 | `CMakeLists.txt`、`main/CMakeLists.txt`、`main/idf_component.yml` | `project()`、`idf_component_register()`、组件依赖写法 |
| sdkconfig 基线 | `sdkconfig.defaults`（v0.2~v0.9 全部注释） | 32MB Flash / 8MB OPI PSRAM 80MHz / 240MHz / `FREERTOS_HZ=1000` / `ESP_CONSOLE_USB_SERIAL_JTAG` / NimBLE NVS persist / `MEM_ALLOC_MODE_EXTERNAL` / DMA 保留池 48KB / `SPIRAM_MALLOC_ALWAYSINTERNAL=1024` |
| 显示初始化参考 | `main/port/port_esp.c` | `bsp_display_new()` 自持句柄、**0x51 亮度寄存器**、CO5300 QSPI 命令编码（`0x02` 前缀 / `0x32`+`0x003C00`）、偶数边界对齐、CST9217 出厂 `touch_flags` |
| 共享 I2C 总线参考 | `main/port/port_battery.c` / `port_imu.c` | `bsp_i2c_get_handle()`（SDA15/SCL14）、AXP2101 `IC_TYPE==0x4A` 探测、QMI8658 寄存器读写 |
| NimBLE GATT 模板 | `main/comm/ble_server.c` | `ble_gatts_count_cfg/add_svcs`、CCCD、`BLE_GAP_EVENT_PASSKEY_ACTION` + `ble_sm_inject_io`、`ble_store_config_init()`、**「回调只在 host 任务、重活交 worker、回执经事件队列回投」线程纪律** |
| 分区纪律 | `partitions.csv` 注释 | coredump 放最末、app 64KB 对齐、data 4KB 对齐 |
| 内存踩坑经验 | `docs/plans/PLAN-013` / `PLAN-021` | NimBLE 池走 PSRAM、大分配走 PSRAM、内部 DRAM 红线 |

**从 `HaloWatch-IDF/` 取**：

| 拿什么 | 具体文件 | 用途 |
|---|---|---|
| Arduino→IDF 映射表 | `README.md §相比原版的改造点` | `Serial`→`hc_*`、`Preferences`→NVS、`setup/loop`→`app_main`、`constrain`、`pinMode`、`min/max` |
| USB-SJ 二进制直写 | `components/halo/src/halo_core.cpp` | `shot`/`rec`/`trace` 类调试流**不能过 printf 层**；主 console 走 UART0、副 console NONE，否则 RX 被 VFS 抢走 |
| 运行时坑清单 | `README.md §IDF 5.5.6 版本差异` + `§运行时配置要点` | GPIO LL API、`FREERTOS_HZ=1000`、GPIO ISR 服务幂等、`esp_random` 显式 include |
| 方案文档模板 | `../HaloWatch-main/docs/plans/PLAN-001-esp-idf-port.md` | 本方案结构（取证→范围→技术→任务→风险→验收→流水） |

**明确不取**（否则破坏等价性）：

- ❌ LVGL 9.5 / `esp_lvgl_adapter` / `ui/` 页面 / SPIFFS 背景图 / WiFi 配网 —— 原工程是纯 framebuffer 自绘，引入 LVGL 必然改变绘制结果；
- ❌ CircleBase 的 `7f3axxx` UUID / CAP / A-B 类别 / `'F'` 帧 —— 原工程客户端认的是 `6e40xxxx` 与 `'B'`/`'M'`，**UUID 一改客户端就连不上**；
- ❌ `bsp_display_start()`（句柄藏在 BSP static 里）与 BSP 自带的 SPI 设备 —— 与原工程自建 `fastDev` 抢 SPI2_HOST 所有权。

**从原工程原样保留**：`graphics/` `map/` `pages/` `protocol/` 的全部绘制算法、全局变量、动画参数、指令表、`fastPush()` 的 QSPI 推屏逻辑。

---

## 5. 技术方案

### 5.1 工程骨架（建议）

```
MotoNav-1.75C-IDF/
├── CMakeLists.txt                    # project(motonav_175c)
├── sdkconfig.defaults                # 抄 CircleBase 基线，按 §5.7 改差异项
├── partitions_motonav.csv            # 见 §5.7
├── main/
│   ├── CMakeLists.txt                # 单 SRCS: app_main.cpp（见 §5.2）
│   ├── app_main.cpp                  # 原 .ino 改造：app_setup() + app_loop() + app_main()
│   ├── compat/                       # Arduino 适配层
│   │   ├── ArduinoCompat.h           # millis/delay/micros/constrain/min/max/LOW/HIGH/ps_malloc
│   │   ├── StringCompat.h/.cpp       # String 语义子集
│   │   ├── WireCompat.h/.cpp         # Wire → i2c_master
│   │   ├── PrefsCompat.h/.cpp        # Preferences → nvs("motonav")
│   │   ├── SerialCompat.h/.cpp       # Serial → USJ 裸驱动（抄 HaloWatch-IDF hc_*）
│   │   └── GfxCompat.h/.cpp          # gfx-> 20 种绘图原语 → framebuffer
│   ├── hw/                           # 硬件入口（唯一允许碰驱动处）
│   │   ├── co5300_init.cpp           # QSPI 初始化 + 亮度 + 窗口命令（参考 port_esp.c）
│   │   └── qspi_flush.cpp            # fastDev / fastPush 移植
│   ├── ble/                          # NimBLE（见 §5.5）
│   │   ├── ble_nus.cpp               # NUS 服务 + 安全 + bond
│   │   ├── ble_hid.cpp               # HID over GATT 媒体键
│   │   └── ble_ams.cpp               # AMS GATT Client（原 AppleMediaClient.h 迁入）
│   └── app/                          # 原工程全部 .h（保持 include 顺序）
└── docs/plans/                       # 本文件 + 后续 PLAN-001...
```

> `libraries/` 处理方式：`GFX_Library_for_Arduino` 只取 `Arduino_GFX` 基类绘图部分进 `GfxCompat`；`SensorLib` / `MotoNavIpcStackGuard` 作为本地组件或链接选项接入（`--wrap` 见 §5.6）。

### 5.2 关键决策：保留「单编译单元」

原工程 86 个 `.h` 靠 `#include` 顺序共享全局变量，拆成多 `.cpp` 会立刻引爆重复定义 / 初始化顺序问题。**阶段 1~4 不拆**：`app_main.cpp` 按 `.ino` 原有顺序 `#include` 全部 `.h`，CMake 只注册这一个源文件。这样 20,175 行业务代码几乎零改动，风险全集中在适配层。跑通并验收后再评估是否拆分（等价移植其实不必拆）。

`app_main()` 只做初始化与建任务：原 `loop()` 放进独立任务（`xTaskCreatePinnedToCore`，栈 ≥8192，绑核，优先级对齐原 Arduino loop 任务），或把 `CONFIG_ESP_MAIN_TASK_STACK_SIZE` 提到 8192+ 后在 `app_main` 里跑循环（抄 `HaloWatch-IDF/main/app_main.cpp`）。

### 5.3 适配层要点

- **不写大而全的 Arduino 垫片**（沿用 `PLAN-001` 决策）：只覆盖 §4.4 实际用到的 API，全仓最终 grep `Arduino.h` / `Serial.` / `setup()` / `loop()` → 0 命中。
- `String` 是隐形大头：71 处集中在协议解析与状态文本，垫片需逐项单测（尤其 `startsWith` / `substring` / `toInt` / `String + int` 的隐式转换）。
- `CONFIG_FREERTOS_HZ=1000` + `delay()` 钳制至少 1 tick，**双保险**（HaloWatch-IDF 真机踩过 IDLE0 饿死 / task WDT）。
- GPIO ISR 服务全局单例：TE 与触摸 INT 都要装，抄 `hc_gpio_isr_service()` 幂等封装。

### 5.4 显示管线（三个替换点，**不引入 LVGL**）

原链路：`gfx->` 绘图原语 → 双缓冲 `fbBuf[2]`（PSRAM）→ `fastPush()` 按角度/旋转逐像素打包到 `fastBuf[2]`（DMA 内部 RAM）→ 自建 `fastDev` SPI 设备 QIO 推屏；`parallelRows()` 双核算行。

| 替换点 | 原写法 | IDF 写法 |
|---|---|---|
| ① 绘图原语 | `Arduino_GFX` 的 `fillRect/fillTriangle/...` | `GfxCompat`：同一签名，直接写 `uint16_t* framebuffer`；`getFramebuffer()` 返回 `fbBuf[fbCur]` |
| ② 面板命令 / 亮度 / 开窗 | `panel->startWrite/writeAddrWindow/endWrite`、`panel->setBrightness(200)` | `co5300_init.cpp`：参考 CircleBase `port_esp.c` 的 0x51 亮度寄存器与 QSPI 命令编码；**优先用同一个 `fastDev` 发命令**，避免两个 SPI device 争总线 |
| ③ 像素推送 | `spi_device_acquire_bus(fastDev,...)` + `digitalWrite(LCD_CS, LOW)` + `spi_transaction_ext_t{QIO, cmd 0x32, addr 0x003C00}` | `driver/spi_master.h` **原样保留**；CS 改 `gpio_ll_set_level()`；`heap_caps_aligned_alloc(16,...,MALLOC_CAP_DMA)` 原样保留 |

**总线所有权**：推荐**绕开 BSP 显示部分**，自己 `spi_bus_initialize(SPI2_HOST, ...)` + `spi_bus_add_device(fastDev)`，初始化序列与引脚按原工程 `pin_config.h` + CircleBase `port_esp.c` 参考。理由：原工程本来就直接操作 QSPI，改动最小；若改走 BSP，必须验证 BSP 的 panel io 与 `fastDev` 双设备共存的 `acquire_bus` 语义，平添风险。
I2C 侧则可以复用 `bsp_i2c_get_handle()` 共享总线（触摸/PMU/IMU/Codec），省掉自己建总线。

### 5.5 BLE（最大改造面，与 CircleBase 的差异）

| 项 | CircleBase（模板） | 本工程（必须做到） |
|---|---|---|
| 角色 | 纯 Peripheral，`ROLE_CENTRAL=n` | **双角色**：Peripheral（NUS + HID）+ GATT Client（AMS）→ `CONFIG_BT_NIMBLE_ROLE_CENTRAL=y` |
| 服务 | 1 个自定义服务 / 3 特征 | `6e400001` NUS + `0x1812` HID（Report Map `0x2A4B` / Input Report `0x2A4D` / HID Info `0x2A4A` / Control Point `0x2A4C` / Protocol Mode `0x2A4E` / Battery `0x2A19`）+ AMS Client |
| 安全 | DisplayOnly 6 位码 / LE SC / Bond / 60s 踢连 / 配对窗口 | **完全相同**，照抄 `ble_server.c` 的 `PASSKEY_ACTION` + `ble_sm_inject_io` + `ble_store_config_init()` |
| 事件分发 | 单 `gap_event` | 统一 `gap_event` 里分发：GAP 连接/加密/订阅给 NUS+HID；GATT 发现/通知/写响应给 AMS Client（替代 `BLEDevice::setCustomGapHandler`） |
| 线程纪律 | host 任务回调只入队；回执经 ack ring 回投 | **照抄**：原工程 `RxCB::onWrite` 已有 `rxq` + `portENTER_CRITICAL`，`loop()` 每轮取 30 条，语义不变 |
| MTU / PHY | 517 / 2M / 251B | 完全相同（`BLEDevice::setMTU(517)` → `CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=517`；`ble_gap_set_prefered_default_le_phy` / `ble_gap_write_sugg_def_data_len(251,2120)` 原样保留） |

`AppleMediaClient.h` 已经直接用 `host/ble_gatt.h` 写 GATT Client，**逻辑基本可搬**，只需把事件入口从 Arduino 的 custom GAP handler 换成统一 `gap_event` 分发，并确认 NimBLE 开启了 GATT Client 相关 Kconfig。
`BLEHIDDevice` 无 IDF 现成封装，两条路：① 把 Arduino core 的 HID 实现（本身基于 NimBLE host）搬进 `ble_hid.cpp`；② 用 `ble_gatts_*` 按 HID over GATT 规范手工定义。**建议 ①**，行为最贴近原版。

### 5.6 其余基础设施

| 项 | 做法 |
|---|---|
| NVS | `PrefsCompat` = `nvs_open("motonav", ...)`；`getInt/getBool/getUInt/getBytes/putInt/...` 映射；**namespace / key 全不变** |
| I2C | `WireCompat` → `i2c_master` 新 API；或复用 `bsp_i2c_get_handle()`；ES8311 / AXP2101 / QMI8658 / CST9217 全在同一总线，注意地址与速率 |
| 串口 | 抄 `HaloWatch-IDF` `hc_*` + `usb_serial_jtag_read_bytes/write_bytes`；主 console 走 UART0、副 console NONE；`CDCOnBoot=cdc` 行为用 USJ 还原 |
| 音频 | `driver/i2s_std.h` 原样；官方示例 `07_ES8311` 可对照 |
| 栈监控 | `MotoNavIpcStackGuard` 的 `-Wl,--wrap=xTaskCreatePinnedToCore` 在 IDF CMake 里用 `target_link_options()` 加回，属低风险待验证 |
| 编译优化 | 保留源码里的 `#pragma GCC optimize("O3","fast-math")` 与 `fastPush` 的 `__attribute__((optimize("O3")))`；`CONFIG_COMPILER_OPTIMIZATION_PERF=y` |
| 链接期 wrap | 同上；另注意 `xTaskCreatePinnedToCore` 在 IDF 5.5.6 仍可用 |

### 5.7 sdkconfig 与分区表

`sdkconfig.defaults` 以 CircleBase 为基线，差异项：

- `CONFIG_BT_NIMBLE_ROLE_CENTRAL=y`（AMS Client 必需）、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS` 按实际评估（AMS 通常复用同一条连接，≥1）；
- **不开** `CONFIG_ESP_WIFI_ENABLED`（原工程无 WiFi，省 DRAM）；
- **不开** LVGL 相关全部项；
- `CONFIG_FREERTOS_HZ=1000`、`CONFIG_ESP_MAIN_TASK_STACK_SIZE` ≥8192；
- `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL` 保持 48KB 级（QSPI DMA + NimBLE 控制器都要内部 DMA 池）；
- 主 console 按 §5.6 的 USJ/UART0 分工设置（与 CircleBase 的 `ESP_CONSOLE_USB_SERIAL_JTAG=y` **不同**，需按 HaloWatch-IDF 结论定）。

分区表两个选项，**已确认选 A（复刻 Arduino `app5M_fat24M_32MB`）**：

| 选项 | 内容 | 取舍 |
|---|---|---|
| **A（推荐）复刻 Arduino** | 直接照 `app5M_fat24M_32MB` 布局，保留 `nvs @0x9000 / 20KB`、双 app 槽、24MB FAT | NVS 偏移与 namespace 不变 → **旧设置/绑定最大概率保留**；一键烧录包镜像格式可对照回退；代价是留着用不上的 FAT 与 app1 空槽 |
| B 单 app 大分区 | 参考 `HaloWatch-IDF` / `CircleBase`：`nvs @0x9000` + 单 factory app（~9–10MB）+ coredump 最末 | 布局干净、省空间；但 app 偏移变化，从 Arduino 版「应用升级」路径过来的分区数据不能直接用；**nvs 起点仍须保持 0x9000** |

> Arduino `app5M_fat24M_32MB.csv` 的精确偏移需从本机 Arduino core 的分区表文件核对，本方案不臆造数字。改分区表后必须 `idf.py fullclean` 重建。
> 无论 A/B：整片擦除烧录都会清 NVS，蓝牙绑定与设置会丢，属于已知行为（CircleBase 协议文档也写明）。
> **本次已确认不要求从 Arduino 版继承 NVS / 绑定**：允许整片擦除后重新配对与重设；选 A 的收益是保留 `nvs @0x9000` 布局与一键烧录镜像可对照回退（见 §9 第 2、5 项）。

---

## 6. 分阶段实施（每阶段都要能编译、能对照）

| 阶段 | 交付物 | 完成判据 |
|---|---|---|
| **P0 骨架** | `CMakeLists` / `sdkconfig.defaults` / `partitions` / `app_main.cpp` 空壳 + 全套 compat 头文件 | `idf.py build` 通过，串口出启动日志 |
| **P1 点亮屏** | `co5300_init` + `qspi_flush` + `GfxCompat` + `DisplayPipeline.h` 接入 | 原版 `drawWaiting()` / 开机动画能显示；`FPS BENCH` 数字与原版同量级 |
| **P2 BLE 链路** | NUS + 安全 + bond + `rxq` + `handleMessage` 全指令 + `'B'`/`'M'` 接收 | **现有 iOS App 直连成功**、配对码正常、导航/天气/来电/音乐指令全通 |
| **P3 服务与外设** | HID 媒体键 + AMS Client + 触控 + PMU/关机 + IMU 仪表 + ES8311 开机音 + NVS + 串口调试链 | 全部业务头文件接入，`grep Arduino` 0 命中，串口 `FPS`/`G` 诊断可解析 |
| **P4 等价验收** | 全量编译修错 + 逐像素/逐协议对照 | §8 清单全过 |

> 每阶段结束由老大编译、烧录、贴日志；AI 只改代码修错。P2 是「能不能连上原 App」的分水岭，建议 P2 一通过就先做一轮真机回归再往后推。

---

## 7. 风险表

| # | 风险 | 等级 | 对策 |
|---|---|---|---|
| 1 | **BLE HID + AMS 双角色**无现成先例，CircleBase/HaloWatch-IDF 都没做过 | **高** | 优先搬 Arduino core 的 HID 实现（基于 NimBLE host）；统一 `gap_event` 分发；先做 P2 只 NUS 验证连得上，再叠 HID/AMS；sdkconfig 逐条在 `components/bt/host/nimble/Kconfig.in` 核实符号存活（吸取「死配置静默丢弃」教训） |
| 2 | `String` 71 处语义偏差 → 协议解析静默错乱 | **高** | 直接搬 `WString` 实现而非手写；对 `startsWith/substring/toInt/+` 写 host 单测；P2 用原 App 全指令回归 |
| 3 | 单编译单元 20,175 行拆组件 → 重复定义 / 初始化顺序错 | **高** | §5.2 保留单编译单元，不拆；`app_main` 栈调大 |
| 4 | QSPI 总线所有权冲突（BSP panel io vs 自建 `fastDev`） | 中 | §5.4 绕开 BSP 显示部分，自建 SPI2_HOST 设备；若必须走 BSP 先做双 device `acquire_bus` 验证 |
| 5 | `CONFIG_FREERTOS_HZ` 非 1000 → `delay(1)` 失效、帧节奏崩、IDLE0 饿死 | 中 | 直接抄 HaloWatch-IDF 结论，1000Hz + `delay()` 钳 1 tick |
| 6 | IDF 5.5.6 私有 API 差异（`GPIO_OUT_W1TS_REG`、FreeRTOS Kconfig、`esp_random` 头） | 中 | 按 `HaloWatch-IDF/README.md §IDF 5.5.6 版本差异` 逐项套用；编译报错贴回修 |
| 7 | USB-SJ 二进制调试流被 console/VFS 改写或抢 RX | 中 | 抄 `hc_write` 直写 FIFO；主 console UART0 + 副 console NONE |
| 8 | I2S 引脚宏两套冲突，按官方表「顺手改」导致功能变 | 中 | 按原工程实际引用原样保留；动引脚前核对原理图 |
| 9 | 分区/NVS 不兼容导致设置与绑定丢失 | 低（用户已接受） | 选项 A；nvs 保持 `@0x9000` + namespace `motonav`；§9 第 5 项已确认允许整片擦除、不要求继承，首次重配属已知行为 |
| 10 | `--wrap=xTaskCreatePinnedToCore` 在 IDF CMake 下链路选项写法 | 低 | `target_link_options()`，P0 验证生效 |
| 11 | 版本口径不一致（core 3.3.10 / 3.3.11 / 3.3.12，FW_VERSION pages.5 / 175c.9） | 低（已消解） | §9 第 6 项已确认以 `build.py` 的 3.3.12 为准、`FW_VERSION` 以源码 `v7.12.10-pages.175c.9` 为准；私有 API 差异按编译报错逐项适配，不再预先核对 release notes |

---

## 8. 验收清单

**编译层（AI 自测）**
1. `idf.py set-target esp32s3` / `idf.py build` 零错误；`idf.py size` 与分区匹配 32MB Flash；
2. 全仓 grep `Arduino.h` / `#include <Arduino` / `Serial.` / `setup()` / `loop()` / `Preferences` / `Wire.` / `gfx->` → **0 命中**（或仅命中 compat 实现文件）；
3. `sdkconfig` 关键项逐条 `idf.py reconfigure` 验证生效（PSRAM Octal / Flash 32MB / HZ 1000 / NimBLE 双角色 / MTU 517）。

**协议层（现有 App 不改）**
4. iOS 与 Android 原版 App 均能扫描到 `6e40xxxx` 服务、弹出配对框、板显 6 位码、绑定成功；
5. `#TIME` / `#WX` / `#TL*` / `#LY` / `#ML` / `#BC` / `#AMS?` / `#UNPAIR` 等指令逐条回归；
6. `'B'` 文字位图、`'M'` 地图大块（type 1~4）收齐回 `K`、失败回 `N`、重复尾片补 `K` 行为一致；
7. HID 媒体键 + AMS 播放信息/歌词与控制回执一致。

**画面层**
8. 同一输入下 `shot` / `FPS BENCH` 输出与原工程**逐字节一致**（含任意角度旋转、圆环、地图栅格）；
9. 帧率体感一致，无撕裂 / 无丢帧（证明双核 `parallelRows` + QSPI 双缓冲等价）。

**真机层（老大验收）**
10. 触控换页、PWR/BOOT 按键、亮度、自动关机 / 插电保护；
11. AXP2101 电量、QMI8658 G 仪表、ES8311 开机音；
12. 串口 `FPS` / `G` / `#GD` 诊断与原 Python 工具链兼容；
13. 断电重启后设置（旋转角 / 亮度 / 开机动画 / 省电参数）仍在。

---

## 9. 已确认决策（2026-11-30 逐项拍板，确认后才动代码）

| # | 决策项 | 结论 | 对方案的落地影响 |
|---|---|---|---|
| 1 | 项目目录名 | **`MotoNav-1.75C-IDF`** | 目录不迁移，方案文档留原处 |
| 2 | 分区表 | **A 复刻 Arduino `app5M_fat24M_32MB`** | `nvs @0x9000/20KB`、双 app 槽、24MB FAT；§5.7 按 A 落地，`idf.py fullclean` 后重建 |
| 3 | 板型范围 | **只做 175** | `boards/185b` 不移植；§2 范围不变，验收基准单套 |
| 4 | 客户端 | **完全不动** | §1 第 1 条字节级等价保持硬约束：`6e400001/2/3`、`'B'`/`'M'`、`K/N`、全部 `#` 指令；现有 iOS / Android App 直连即验收 |
| 5 | NVS / 绑定继承 | **不要求，允许全新烧录** | 不禁止整片擦除；首次重新配对与重设属已知行为；§8 第 13 条仍验证「重设后断电重启设置仍在」；§7 风险 9 降级为用户已接受 |
| 6 | core 版本口径 | **以 `build.py` 的 3.3.12 为准** | §4.1 已改；README 的 3.3.10 记为旧记录；私有 API 差异按编译报错逐项适配 |
| 7 | 串口调试链 | **完整保留** | 走 HaloWatch-IDF USJ 裸驱动（主 console UART0 / 副 console NONE），不走 CircleBase `esp_console` REPL；`shot` / `FPS BENCH` / `G` / `#GD` 与原 Python 工具链兼容，§8 第 8 条逐字节比对基准不变 |

> 第 2 项与第 5 项组合说明：选 A 保留 `nvs @0x9000` 布局，但本次**不承诺**带过旧设置/绑定；A 的主要收益是布局与烧录镜像可对照回退。
> 全部 7 项均由老大逐项确认，无 AI 代选。

---

## 10. 修改记录

| 日期 | 改动 | 结论 |
|---|---|---|
| 2026-11-30 | 创建本可行性方案 | 只写文档，未动代码；完成源工程量化、板级事实核对、CircleBase / HaloWatch-IDF 复用地图、风险与分阶段计划 |
| 2026-11-30 | §9 七项待确认逐项拍板并写回 | 目录名 / 分区 A / 只做 175 / 客户端不动 / 不要求 NVS 继承 / core 3.3.12 / 调试链完整保留；同步更新状态、§1 第 3 条、§4.1、§5.7、§7 风险 9；**仍未动一行代码** |
| 2026-11-30 | 老大授权落地，分工改为「AI 自行编译固件」 | 工具链 `D:\esp556`；App 不编译。实施计划见 `PLAN-001-p0-skeleton.md`：P0 骨架已落地、`idf.py build` 零错误，源工程 750 个文件原样复制；P1 起按编译实测逐层接入 |

---

> **下一步**：§9 已全部确认 → 另起 `PLAN-001-p0-skeleton.md` 细化 P0 骨架任务 → 老大点头后按 §6 的 P0 开始落代码（本文件状态届时转「进行中」）。
> 分工不变：AI 改代码，老大编译 / 烧录 / 真机验收，编译报错贴回由 AI 修。
