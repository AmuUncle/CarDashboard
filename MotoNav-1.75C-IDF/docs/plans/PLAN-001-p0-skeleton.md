# PLAN-001 · P0 工程骨架落地（实施计划）

- **状态**：**P0 已完成 / P1~P4 待续**（老大 2026-11-30 授权「落地方案」；P0 骨架已由 AI 自行编译零错误）
- **日期**：2026-11-30
- **上游**：`PLAN-000-feasibility.md`（已确认，§9 七项决策全部生效）
- **目标**：`MotoNav-1.75C-IDF/` 成为可 `idf.py build` 的标准 ESP-IDF v5.5.6 工程；P0 编译零错误、串口出启动日志。
- **源工程**：`../New-MotoNav-1.75C/firmware/boards/175/MotoNav/` —— **只读，不改一个字节**

---

## 1. 本轮新增的工作约定（老大 2026-11-30 指令）

| 项 | 约定 |
|---|---|
| **不猜测** | 所有引脚、UUID、协议字节、Kconfig 符号、初始化序列、API 用法，**一律从已真机跑通的项目里照抄**；本机/工作区找不到的原件，不臆造数值，改用同类先例并在本文记录出处与差异。 |
| **参照优先级** | ① `CircleBase/firmware/`（同板同 IDF 5.5.6、已跑通、App 可用）→ ② `HaloWatch-IDF/`（Arduino→IDF 成功先例）→ ③ `HaloWatch-main/`（Arduino 原版分区/构建口径）→ ④ `New-MotoNav-1.75C/`（本次移植源，业务代码与库）。 |
| **工具链** | `D:\esp556`：`v5.5.6/esp-idf`、`tools/`、`dist/`、`python_env/`。`IDF_TOOLS_PATH=D:\esp556`，Python 3.11.15（随附 `tools/python`）。 |
| **分工变更** | **AI 自行编译固件**（`idf.py set-target` / `build`，编译报错自行修到零错误）；老大负责烧录 / 真机验收。**iOS / Android App 不编译、不改动**。 |
| 沿用规矩 | 每个阶段先落 PLAN → 实施；每阶段结束更新 PLAN 状态、追加工作日志。 |

## 2. 环境初始化实录（本轮已完成，非推测）

`D:\esp556` 的 IDF 源码与工具齐全，但 **Python 虚拟环境缺失**，`export.ps1` 直接报
`python_env\idf5.5_py3.15_env not found`（PATH 里系统 Python 是 3.15 rc1）。处理：

1. 固定 `IDF_TOOLS_PATH=D:\esp556`，把随附 `D:\esp556\tools\python`（**3.11.15**）置于 PATH 首位；
2. `install.ps1` 建出 `D:\esp556\python_env\idf5.5_py3.11_env`；
3. `dl.espressif.com` 的 constraints 文件被代理 502 挡住 → 直接用本机现成的
   `D:\esp556\tools\espidf.constraints.v5.5.txt` 副本放到 `D:\esp556\`，**不猜版本**；
4. pip 走清华镜像补齐 `requirements.core.txt`（`PIP_EXIT=0`）；
5. `export.ps1` → `idf.py --version` = **v1.0.3**，环境可用。

> 复现脚本固化在 `scripts/idf-env.ps1`，后续每次编译都先加载它。

## 3. 取材清单（每一项都有出处，禁止凭空写）

| 工程文件 | 照抄来源 | 说明 |
|---|---|---|
| `CMakeLists.txt` | `CircleBase/firmware/CMakeLists.txt` / `HaloWatch-IDF/CMakeLists.txt` | `include($ENV{IDF_PATH}/tools/cmake/project.cmake)` + `project(motonav_175c)` |
| `main/CMakeLists.txt` | `HaloWatch-IDF/main/CMakeLists.txt` + `CircleBase/firmware/main/CMakeLists.txt` | 单编译单元 `SRCS app_main.cpp` + `INCLUDE_DIRS` + `REQUIRES` |
| `sdkconfig.defaults` | `CircleBase/firmware/sdkconfig.defaults`（目标/Flash/PSRAM/FreeRTOS/NimBLE/内存）＋ `HaloWatch-IDF/sdkconfig.defaults`（console/HZ/主任务栈/libc） | 见 §4，**删掉 LVGL / WiFi / NTP / heaptrace / mbedTLS**（原工程没有），**加** `BT_NIMBLE_ROLE_CENTRAL=y`（AMS Client） |
| `partitions_motonav.csv` | **`HaloWatch-IDF/partitions_halowatch.csv` 原样复制** | 见 §5：「分区表 A」的落法 |
| `main/app/` 全部 `.h` | `New-MotoNav-1.75C/.../MotoNav/` 下 86 个源文件 + `libraries/` 三库 | 原样复制，**保持 `.ino` 的 include 顺序**（§6） |
| `main/app_main.cpp` | `MotoNav.ino` + `HaloWatch-IDF/main/app_main.cpp` | `app_main()` = `nvs_flash_init()` + `app_setup()` + `for(;;) app_loop()` |
| `main/compat/` | `HaloWatch-IDF/components/halo/src/halo_core.cpp`（`hc_*` USJ 裸驱动）、`README.md §相比原版的改造点` | `Serial`→USJ 直写、NVS、GPIO LL、`FREERTOS_HZ=1000` |
| `main/hw/` | `CircleBase/firmware/main/port/port_esp.c` | CO5300 初始化、0x51 亮度、QSPI 命令编码、`bsp_i2c_get_handle()` |
| `main/ble/` | `CircleBase/firmware/main/comm/ble_server.c` | GATT/PASSKEY/bond/线程纪律；UUID 与帧格式**以 MotoNav 源工程为准** |
| `scripts/idf-env.ps1` | 本轮 §2 实录 | 固定工具链路径与环境 |

## 4. sdkconfig.defaults 差异表（相对 CircleBase 基线）

| 分类 | 取值 | 依据 |
|---|---|---|
| 目标/Flash | `IDF_TARGET="esp32s3"`、`FLASHMODE_QIO`、`FLASHFREQ_80M`、`FLASHSIZE_32MB` | CircleBase / HaloWatch-IDF 一致 |
| 分区 | `PARTITION_TABLE_CUSTOM=y` + `CUSTOM_FILENAME="partitions_motonav.csv"` | HaloWatch-IDF 写法（它还多一条 `PARTITION_TABLE_FILENAME`，同为已跑通配置，照抄） |
| PSRAM | `SPIRAM=y` / `MODE_OCT` / `SPEED_80M` / `MALLOC_ALWAYSINTERNAL=1024` / `RESERVE_INTERNAL=49152` / `FETCH_INSTRUCTIONS` / `RODATA` / `XIP_FROM_PSRAM` / `IDF_EXPERIMENTAL_FEATURES=y` / cache 三项 / CPU 240MHz | CircleBase 全部照抄（同板实测） |
| FreeRTOS | `FREERTOS_HZ=1000`、`ESP_MAIN_TASK_STACK_SIZE=8192` | HaloWatch-IDF 真机教训（100Hz 会 IDLE0 饿死） |
| console | `ESP_CONSOLE_UART_DEFAULT=y`、`ESP_CONSOLE_SECONDARY_NONE=y`、`LIBC_STDOUT_LINE_ENDING_LF=y` | HaloWatch-IDF：**USJ 归应用裸驱动**，副 console 必须 NONE，二进制调试流不能被 VFS 抢 RX（对应 §9 第 7 项） |
| NimBLE | `BT_ENABLED=y`、`NIMBLE_ENABLED=y`、`ROLE_PERIPHERAL=y`、`ROLE_BROADCASTER=y`、**`ROLE_CENTRAL=y`**、`ROLE_OBSERVER=n`、`MAX_CONNECTIONS=1`、`ATT_PREFERRED_MTU=517`、`SM_LEGACY=n`、`SM_SC=y`、`GAP_SERVICE=y`、`NVS_PERSIST=y`、`MEM_ALLOC_MODE_EXTERNAL=y` | CircleBase 基线 + 方案 §5.5（双角色）；**全部符号已在 `D:\esp556\v5.5.6\esp-idf\components\bt\host\nimble\Kconfig.in` 逐条核实存在**（`ROLE_CENTRAL`:78、`MTU`:430、`NVS_PERSIST`:185、`MAX_CONNECTIONS`:340、`MEM_ALLOC_MODE_EXTERNAL`:18），避免「死配置静默丢弃」 |
| 不开 | WiFi / LVGL / SNTP / mbedTLS / heaptrace / coredump-to-flash | 原工程无这些功能；方案 §5.7 |
| 优化 | `COMPILER_OPTIMIZATION_PERF=y`（源码自带 `#pragma GCC optimize("O3","fast-math")` 原样保留） | CircleBase / 方案 §5.6 |

> 其余 console/PSRAM/libc 符号亦已核实：`esp_system/Kconfig:281/306`、`esp_psram/Kconfig.spiram.common:117`、`newlib/Kconfig:74`、`esp_system/Kconfig:225`。

## 5. 分区表 A 的落法（疑问按「参照之前项目」处理）

`PLAN-000 §5.7` 选 A = 复刻 Arduino `app5M_fat24M_32MB`。**本机没有安装 Arduino core 3.3.12 的
`tools/partitions/app5M_fat24M_32MB.csv` 原件**（工作区、AppData、D 盘均无；官方 core 3.3.12 仓库的
`tools/partitions/` 目录里也没有该文件名，说明它是发布方自定义方案），**不臆造偏移**。

按老大「有问题全部参照之前的项目」：**`HaloWatch-main` 用的是同一个
`PartitionScheme=app5M_fat24M_32MB`（README.md:160 / README.ru.md:162），其移植计划
`PLAN-001-esp-idf-port.md:23` 明确写「32MB 分区表（app5M_fat24M_32MB 等价）—— 复刻」、
`:88` 写 `partitions_halowatch.csv # 复刻 app5M + ffat24M（32MB flash）`，而
`HaloWatch-IDF/partitions_halowatch.csv` 是**已真机跑通**的成品**。故 A 直接原样复制该 csv
（改名 `partitions_motonav.csv`），偏移一个数字都不改：

```
nvs       0x9000    0x5000     (20 KB)
factory   0x10000   0x900000   (9 MB, 单槽)
ffat      0x910000  0x16E0000
coredump  0x1FF0000 0x10000
```

> **如实记录的差异**：`PLAN-000 §5.7` 对 A 的描述是「双 app 槽 + 24MB FAT」，而先例实际是
> **单 factory app 9MB**（HaloWatch-IDF README:47 说明「原版是 app 4.5M×2 的 OTA 双槽，
> 因代码不用任何 OTA API，已合并为 9M 单槽」）。MotoNav 源工程同样不用 OTA API、
> `build.py:17/22/28` 只校验 `app @0x10000`、不烧 otadata/app1，故按先例单槽落地。
> §9 第 5 项已确认「不要求继承 NVS/绑定」，因此双槽→单槽不影响本次验收。
> 若老大要求严格双槽，需提供 Arduino 原版 `app5M_fat24M_32MB.csv` 原件再改。

## 6. P0 任务分解与验收

| # | 任务 | 验收 |
|---|---|---|
| 1 | `scripts/idf-env.ps1` 固化环境 | 加载后 `idf.py --version` 正常 |
| 2 | 顶层 `CMakeLists.txt` / `sdkconfig.defaults` / `partitions_motonav.csv` | `idf.py reconfigure` 关键项生效（PSRAM Octal / Flash 32MB / HZ 1000 / NimBLE 双角色 / MTU 517） |
| 3 | `main/CMakeLists.txt` + `app_main.cpp` 空壳（NVS 初始化 + 启动日志 + 空循环） | `idf.py build` 零错误 |
| 4 | `main/compat/` 全套头文件骨架（ArduinoCompat / String / Wire / Prefs / Serial / Gfx） | 头文件可被 `app_main.cpp` 包含且编译通过 |
| 5 | `main/app/` 原样复制源工程 86 个 `.h` + `libraries/` 三库（**不改内容**） | 文件数与源工程一致，git/文本比对一致 |
| 6 | 编译产物自检 | `idf.py size` 与分区匹配；全仓 grep `Arduino.h` 命中仅 compat 层 |

**P0 完成判据**：`idf.py build` 零错误、串口启动日志可出。P1~P4 按 `PLAN-000 §6` 另起 PLAN 推进。

## 7. 风险与待办（延续 PLAN-000 §7，不新增臆测）

- 最大风险仍是 **BLE 复合双角色**（NUS + HID + AMS Client）：P2 先只做 NUS 验证现有 App 直连，再叠 HID/AMS。
- `String`(71) / `gfx->`(153) / `Serial.*`(53) / `Wire.*`(33) / `Preferences`(14) 垫片语义必须与 Arduino 对齐；优先**搬原库源码**（`libraries/` 与 Arduino `WString`）而非手写子集。
- `CONFIG_NIMBLE_ENABLED` 条件编译：源工程用它门控 2M PHY / DLE / WRITE_ENC；IDF 下需在 compat 层定义同名宏（照抄源工程语义，不改业务代码）。
- `--wrap=xTaskCreatePinnedToCore` 用 `target_link_options()` 加回（P0 验证生效）。
- I2S 引脚宏两套冲突：按源工程实际引用原样保留，不按官方表「顺手改」。

## 8. 修改记录

| 日期 | 改动 | 结论 |
|---|---|---|
| 2026-11-30 | 创建本实施计划 | 记录分工变更、工具链、不猜测原则、取材清单、分区表 A 的先例落法、P0 任务与验收；环境已初始化并验证 `idf.py` 可用 |
| 2026-11-30 | 完成 P0 并自行编译 | `idf.py build` EXIT=0；补 UNC 构建目录坑、String 垫片两处编译错误；接入业务代码的 P1 编译实测取证（§9） |

---

## 9. P0 执行结果与 P1 编译实测差距

### 9.1 P0 交付（`idf.py build` EXIT=0）

| 产物 | 位置 / 大小 |
|---|---|
| `motonav_175c.elf` | `D:\esp556_build\motonav_175c\` / 5,195,324 B |
| `motonav_175c.bin` | 同上 / **234,032 B**（app 分区 9MB，剩余 98%） |
| `partition-table.bin` | 同上 / 3,072 B（按 `partitions_motonav.csv` 生成） |
| `bootloader.bin` | 同上 / 21,904 B |

工程内落地文件：`CMakeLists.txt`、`sdkconfig.defaults`、`partitions_motonav.csv`、
`main/CMakeLists.txt`、`main/app_main.cpp`、`main/app_includes.h`、
`main/compat/`（ArduinoCompat / StringCompat / SerialCompat+.cpp / WireCompat+.cpp /
PrefsCompat+.cpp / GfxCompat + 转发头 `Arduino.h` `Wire.h` `Preferences.h`）、
`scripts/idf-env.ps1`、`scripts/build.ps1`。
`main/app/` 从源工程**原样复制 750 个文件**（86 个业务 `.h/.ino` + `libraries/` 三库），未改内容。

**sdkconfig 关键项已逐条在生成的 `sdkconfig` 中核对生效**（非"写了就算"）：
`IDF_TARGET=esp32s3` / `FLASHSIZE_32MB` / `PARTITION_TABLE_CUSTOM_FILENAME="partitions_motonav.csv"` /
`COMPILER_OPTIMIZATION_PERF` / `SPIRAM` + `MODE_OCT` + `SPEED_80M` /
`ESP_MAIN_TASK_STACK_SIZE=8192` / `FREERTOS_HZ=1000` /
`ESP_CONSOLE_UART_DEFAULT` + `SECONDARY_NONE` /
`BT_NIMBLE_ENABLED` + **`ROLE_CENTRAL=y`** + `ROLE_PERIPHERAL` + `ATT_PREFERRED_MTU=517` +
`NVS_PERSIST` + `MEM_ALLOC_MODE_EXTERNAL`。

### 9.2 环境与构建坑（已固化进 `scripts/`）

1. `D:\esp556` 的 Python venv 原本缺失 → `install.ps1` 用随附 Python 3.11 建
   `python_env\idf5.5_py3.11_env`；`dl.espressif.com` 被代理 502 → 用本机
   `tools/espidf.constraints.v5.5.txt` 副本；pip 走清华镜像补齐 core requirements。
2. **Y: 是 UNC 网络盘**：CMake 编译器自检走 `cmd.exe /C "cd . && ..."`，CMD 不支持
   UNC 当前目录 → 编译必须 `-B D:\esp556_build\motonav_175c`。工程内首次失败留下的
   `build/` 目录残留（安全策略不允许删除），**不要用它**，统一走 `scripts/build.ps1`。
3. `StringCompat.h` 首轮两处编译错误已修：`numToStr` 在 32 位 `long` 下重载歧义 → 显式转
   `(unsigned) long long`；`strlen` 未声明 → 补 `<cstring>`。修复后 EXIT=0。
4. `CONFIG_ESP32S3_SPIRAM_SUPPORT` 被 IDF 5.5.6 自动 rename 为 `CONFIG_SPIRAM`（构建日志有提示），
   非死配置；两条都保留（照抄 HaloWatch-IDF 已跑通基线）。

### 9.3 P1 编译实测差距（`MOTONAV_INCLUDE_APP=1` 临时取证，已恢复 `0`）

| 轮次 | 编译实测报错 | 处置 |
|---|---|---|
| 1 | `Arduino.h: No such file or directory`（`app_includes.h:6`） | **已补** `main/compat/Arduino.h` 转发头；同批补 `Wire.h` / `Preferences.h` 转发头，业务代码 include 语句零改动 |
| 2 | `SPI.h: No such file or directory`（`GFX_Library_for_Arduino/src/databus/Arduino_HWSPI.h:8`） | **P1 待办**：该库 `Arduino_GFX_Library.h` 无条件 include 全部平台 databus 头。按源工程实际用到的类，在 `main/compat/` 放**裁剪版同名头**（只留 `Arduino_DataBus` / `Arduino_G` / `Arduino_GFX` / `Arduino_ESP32QSPI` / `Arduino_CO5300` / `Arduino_Canvas`），不引入 AVR/mbed/RPi 平台头 |

后续按源工程 `.h` 里**明确写出的 include 语句**还需接（以编译实测为准，不预先猜实现）：
`BLEDevice.h` / `BLEServer.h` / `BLEUtils.h` / `BLE2902.h` / `BLEHIDDevice.h` / `BLESecurity.h`
（P2：按 `CircleBase/main/comm/ble_server.c` 的原生 NimBLE 用法实现同名接口，UUID 与帧格式保持
`6e40xxxx` / `'B'` / `'M'`）、`TouchDrvCSTXXX.hpp`（SensorLib 已复制，需把库路径纳入 include）、
`miniz.h`、`MotoNavIpcStackGuard.h`（已复制，含 `-Wl,--wrap=xTaskCreatePinnedToCore` 链接选项）。

> 取证原则：每一轮只在 `MOTONAV_INCLUDE_APP=0` 的可编译基线上临时打开宏编译一次，
> 拿到真实报错后立即恢复，保证 P0 交付始终是零错误、可烧录的状态。
