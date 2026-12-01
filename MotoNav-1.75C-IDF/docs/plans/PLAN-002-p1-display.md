# PLAN-002 · P1 点亮屏（GFX 库接入 + CO5300 初始化）

- **状态**：**P1 编译侧完成 / 真机验收待老大**（`idf.py build` EXIT=0；烧录看屏见 §4）
- **日期**：2026-11-30
- **上游**：`PLAN-001-p0-skeleton.md`（P0 已完成零错误；§9.3 列出 P1 首个差距 = `SPI.h` 缺失）
- **目标**：GFX 库 8 个核心 `.cpp` 以独立编译单元接入 IDF 工程，`app_main()` 按
  `MotoNav.ino:60-92` 的屏幕初始化子序列点亮屏，**编译零错误**，烧录后屏出画面。
- **源工程**：`main/app/`（P0 已原样复制，**不改一个字节**）——GFX 库是
  `libraries/GFX_Library_for_Arduino`（官方锁 1.6.4，`build.py --libraries` 指定）。

---

## 1. 不猜测原则的取证结论（本轮全部 grep/读源实测）

| # | 事实 | 出处 |
|---|---|---|
| 1 | 业务代码引用 GFX 的入口只有一处：`DeviceContext.h:3 #include "Arduino_GFX_Library.h"`；实际实例化的类仅 4 个：`Arduino_ESP32QSPI`（7 参构造，共享总线 `true`）、`Arduino_CO5300`（9 参）、`Arduino_Canvas`（业务派生 `SwapCanvas`）、基类 `Arduino_GFX` | `grep -r Arduino_ app/src/core/DeviceContext.h:44-55` |
| 2 | `Arduino_GFX_Library.h`（库版 337 行）**无条件 include 38 个 databus 头 + 55 个 display 头**，覆盖 AVR/SWD/RPi/STM32/RTL/mbed 全平台；其中 `Arduino_HWSPI.h` 引 `<SPI.h>`、`Arduino_mbedSPI.h` 等在纯 IDF 下不存在 → 这就是 P1 取证轮报错的根因 | `GFX.../src/Arduino_GFX_Library.h:4-41` |
| 3 | 库内 8 个核心 `.cpp`（DataBus/G/GFX/TFT/OLED/QSPI/CO5300/Canvas）**只 include 自己的头**，不引用聚合头、不引用 `SPI.h`；库内相对路径互引（`../Arduino_GFX.h` 等）不受 -I 顺序影响 | 逐文件 `grep '^#include'` |
| 4 | `<U8g2lib.h>` 被 `#if __has_include(<U8g2lib.h>)` 守卫；**源工程 libraries 只有 GFX/Sensor/IpcStackGuard 三库、无 U8g2** → 原构建里 `U8G2_FONT_SUPPORT` 本来就没开，照抄（compat 不提供 U8g2，`__has_include` 自动跳过） | `Arduino_GFX.h:20-30` + `ls firmware/libraries` + `build.py:46 --libraries` |
| 5 | `Arduino_GFX.h:10 #include <Print.h>` 无条件 → compat 必须提供 Print 基类（`class Arduino_GFX : public Print`）；业务只用 `gfx->print(String)` 2 处、不用 `F()`/`__FlashStringHelper`（0 命中） | `Arduino_GFX.h:273` + grep 业务 |
| 6 | **雷 1**：`Arduino_DataBus.h:147-148 #if (!defined(ESP_ARDUINO_VERSION_MAJOR)) || (<3)` 会误入 `soc/dport_reg.h`（ESP32 经典款专用，S3 无此头）→ 必须在 compat 定义 core 版本宏。口径 = `build.py` manifest 的 **3.3.12**（PLAN-000 §9 第 6 项已拍板） | `Arduino_DataBus.h:147-158` |
| 7 | **雷 2**：`Arduino_ESP32QSPI.cpp:23-38` 直用 `digitalPinToBitMask()` / `PORTreg_t` / `GPIO_OUT_W1TS_REG` / `GPIO_OUT1_W1TS_REG`。`PORTreg_t` 库内已自定义（`Arduino_DataBus.h:86`）；寄存器宏 IDF 5.5.6 S3 有原件：`soc/esp32s3/register/soc/gpio_reg.h:61/69/85/93`；`digitalPinToBitMask(P) (1ULL << (P))` 照抄 core esp32-hal-gpio.h 语义 | 逐条在 `D:/esp556/v5.5.6` 核实 |
| 8 | **雷 3**：`spi_bus_config_t.isr_cpu_id = ESP_INTR_CPU_AFFINITY_AUTO`（core≥3 分支）。字段在 `esp_driver_spi/include/driver/spi_common.h:123`，宏在 `esp_hw_support/include/esp_intr_types.h`——均经 `driver/spi_master.h` 传递可见 | 逐条核实 |
| 9 | **雷 4**：`Arduino_GFX.cpp:15`（ESP32 分支）`#include <pgmspace.h>`——IDF 无此顶层头 → compat 提供转发头（`PROGMEM` 空 + `pgm_read_*` 兜底已在 `Arduino_GFX.h:185-197` 有 `#ifndef` 保护） | `Arduino_GFX.cpp:14-16` |
| 10 | **雷 5**：`Arduino_Canvas.cpp`（6 处）与 `Arduino_ESP32QSPI.cpp`（1 处）用 `log_e/log_w`（core esp32-hal-log 宏）→ compat 提供宏转发 `ESP_LOGx` | grep 实测 |
| 11 | Canvas framebuffer 434KB（466×466×2）走 `malloc`/`aligned_alloc`；`sdkconfig` 已实测 `SPIRAM_USE_MALLOC=y` + `ALWAYSINTERNAL=1024`（照抄 CircleBase 已跑通基线）→ 分配落 PSRAM，与原 Arduino 行为一致 | `Arduino_Canvas.cpp:24-41` + P0 sdkconfig 核对 |
| 12 | 原版初始化序列（本次照抄对象）：`.ino:64` 读 NVS `qspi`（默认 40）→ `:76 gfx->begin(qspiMHz*1000000)` → `:77 panel->setBrightness(200)` → `:89 fillScreen(0)` → `:90 flush()` | `MotoNav.ino` 原文 |

## 2. P1 范围界定（一处务实调整，如实记录）

`PLAN-000 §6` P1 原文含「`DisplayPipeline.h` 接入 / `drawWaiting()` 能显示」。实测
`DisplayPipeline.h` 依赖业务全局树（`deviceControls` / `saveAndRestart` /
`QuarterTurnBlit` / `fastFlushOn`…），单独接入等于拖进半个业务树，而树根
`DeviceContext.h` 又必经 BLE 头（P2 范围）。**调整**：

- P1 交付「GFX 库接入 + CO5300 初始化 + 屏亮（色块循环 + flush 帧率打印）」；
- `DisplayPipeline.h` / `drawWaiting()` / `FPS BENCH` 推迟到 P2（整树接入时自然带进来，
  业务代码零改动）；P4 等价验收基准（§8）不变；
- P1 的 app_main 显示自检代码放在 `#if !MOTONAV_INCLUDE_APP` 分支内，P2 打开宏时
  自动让位给业务代码，**不留双份定义冲突**。

## 3. 实施清单

| # | 文件 | 动作 | 依据 |
|---|---|---|---|
| 1 | `main/compat/ArduinoCompat.h` | 增补：`ESP32` 宏、`ESP_ARDUINO_VERSION_MAJOR/MINOR/PATCH`（3.3.12）+ `ESP_ARDUINO_VERSION_VAL`、`digitalPinToBitMask`、include `soc/gpio_reg.h`、`log_e/log_w/log_i` 转发 | §1 雷 1/2/5 |
| 2 | `main/compat/Print.h` | 新建：`__FlashStringHelper` 前置声明 + `Print` 基类（write 纯虚 + print/println 家族，覆盖业务 2 处 `print(String)` 与库内 `printCenterText` 三个重载） | §1 #5 |
| 3 | `main/compat/pgmspace.h` | 新建转发头：`PROGMEM` 空定义 | §1 雷 4 |
| 4 | `main/compat/Arduino_GFX_Library.h` | 新建**裁剪版同名头**（include 顺序 compat 在 GFX src 之前，优先命中）：DataBus → QSPI → GFX → Canvas → OLED/TFT → CO5300 | §1 #1/#2 |
| 5 | `main/CMakeLists.txt` | SRCS 增 8 个库 `.cpp`（独立编译单元，与 Arduino 构建一致；单编译单元原则只约束业务 `.h`） | §1 #3 |
| 6 | `main/app_main.cpp` | `#if !MOTONAV_INCLUDE_APP` 分支：照抄 `DeviceContext.h:44-55` 的 bus/panel/SwapCanvas/gfx 构造 + `.ino:60-90` 初始化子序列 + 色块循环自检 | §1 #12 |

## 4. P1 验收

| # | 项 | 验收 |
|---|---|---|
| 1 | `idf.py build` 零错误（AI 自行完成） | ✅ EXIT=0（2026-11-30，两轮修错后达成） |
| 2 | 烧录后串口日志 | ⬜ 待真机：`gfx->begin()` 不打 failed；PSRAM free 正常 |
| 3 | **屏亮**（老大真机验收） | ⬜ 待真机：黑屏 1s → 亮度 200 → 红/绿/蓝/白/黑循环色块，每秒一换，画面稳定无花屏 |
| 4 | flush 帧率打印 | ⬜ 待真机：串口每 5s 打一次帧率（预期 20+ fps @40MHz QSPI） |

> 烧录命令（构建日志已生成）：`idf.py -B D:\esp556_build\motonav_175c -p PORT flash`，
> 或 esptool 直烧 `bootloader.bin @0x0 / partition-table.bin @0x8000 / motonav_175c.bin @0x10000`。

## 5. 编译实录（两轮，真实报错非预判）

| 轮次 | 报错 | 根因与修复 |
|---|---|---|
| 1 | ① `Arduino_OLED.h:8 expected class-name before '{'` + CO5300 七个 `override does not override`；② `Arduino_ESP32QSPI.h:15 SPI_MODE0 was not declared`；③ `P1SwapCanvas` 构造无匹配（级联） | ① 裁剪版 include 顺序：`Arduino_OLED.h` 只 include DataBus/GFX 但类继承 `Arduino_TFT`，库版聚合头靠 `display/Arduino_CO5300.h` 自带的 `../Arduino_TFT.h` 先行引入——裁剪版改为 **TFT → OLED → CO5300** 顺序；② `SPI_MODE0` 是 Arduino SPI 库宏，IDF 无此符号（全 components 搜实锤），compat 照抄 `cores/esp32/SPI.h` 定义 `SPI_MODE0..3 = 0x0..0x3`；③ 随 ① 消失 |
| 2 | （无） | **EXIT=0**，产物见 §6 |

## 6. P1 交付产物

| 项 | 值 |
|---|---|
| `motonav_175c.bin` | **323,616 B**（0x4f020；app 分区 9MB 剩 97%） |
| `motonav_175c.elf` | 6,863,416 B |
| 工程内新增/修改 | `compat/ArduinoCompat.h`（版本宏 3.3.12 + ESP32 + 寄存器宏 + log_e 转发 + SPI_MODE*）、`compat/Print.h`（新建）、`compat/pgmspace.h`（新建）、`compat/Arduino_GFX_Library.h`（新建裁剪版）、`main/CMakeLists.txt`（+8 个 GFX cpp、+soc 组件）、`main/app_main.cpp`（P1 点屏自检分支） |
| 源工程 `main/app/` | **零改动**（750 文件原样） |
| sdkconfig 复核 | `SPIRAM_USE_MALLOC=y`（Canvas 434KB malloc 落 PSRAM）、`SPIRAM_RODATA=y`、`FREERTOS_HZ=1000`、`ROLE_CENTRAL=y`；`FLASHMODE_QIO=y` + esptool 串值 "dio"——与 CircleBase / HaloWatch-IDF 两个已跑通工程**逐字节同值**（IDF 5.x S3 统一行为，非偏差） |

## 7. 修改记录

| 日期 | 改动 | 结论 |
|---|---|---|
| 2026-11-30 | 创建本计划 | 完成 P1 全部依赖取证（§1 十二项实测）；记录范围调整（§2） |
| 2026-11-30 | 实施 P1 并编译通过 | 两轮编译实录（§5）；产物与配置复核（§6）；真机验收项（§4 第 2~4 项）待老大烧录 |

---

> **下一步**：老大烧录验收 P1（§4）→ 通过后另起 `PLAN-003` 推 **P2 BLE 链路**（NUS + 安全 + bond + rxq + `'B'`/`'M'`，现有 App 直连是分水岭）。
