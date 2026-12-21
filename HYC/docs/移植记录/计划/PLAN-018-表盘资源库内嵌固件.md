# PLAN-018 — 表盘资源库内嵌固件、取消 assets 分区

状态：代码完成，待用户本地编译+烧录验收
验收：否
最后更新：2026-12-19

## 1. 背景与决策

PLAN-016 把 mn9/mn11/mn12/mn13 四款重美术盘的资源打成 `dial_bank.bin`（3,498,180 B，15 项），用 `esptool.py` 单独烧进 `assets_1`（0x1020000）。用户提出：不要 assets 分区，直接放进一个固件，分区大小可改。

2026-12-19 用户逐项确认：

1. **按方案执行**：删掉 `assets_0`/`assets_1`，`dial_bank.bin` 用 `EMBED_FILES` 嵌进固件，`ota_0`/`ota_1` 各扩到 10 MiB；CrowPanel 16MB 板不嵌（保持占位现状）。
2. **flashbench 停用**：不再保留 256 KiB scratch 分区，命令直接打印 `@ERR flashbench: disabled ...` 返回。

## 2. 资源与容量

| 项 | 值 |
|---|---|
| 当前 `build/HYC.bin` | 5,589,376 B（5.33 MiB） |
| `dial_bank.bin` | 3,498,180 B（3.34 MiB） |
| 嵌入后 app 预计 | 9,087,556 B（8.67 MiB） |
| 新 `ota_0` / `ota_1` | `0x20000,0xA00000` / `0xA20000,0xA00000`（各 10 MiB，余约 1.33 MiB） |
| `coredump` 起 | `0x1420000`，新 `ota_1` 结束正好接上；`storage`/`figstore`/nvs/otadata/updmeta/sysrec 偏移不变 |

不生成 C 数组：3.5 MiB 二进制生成 `const uint8_t[]` 会膨胀到约 20 MiB 源码；`EMBED_FILES` 是链接期追加，与项目现有的 `cruise_bg0/1.bin`、字体做法一致。

## 3. 改动清单

| 文件 | 改动 |
|---|---|
| `partitions.csv` | 删 `assets_0`/`assets_1`；两个 app 槽 6+6 → 10+10 MiB |
| `components/figos/CMakeLists.txt` | 非 CrowPanel 时 `EMBED_FILES` 加 `assets/dials/dial_bank.bin`，缺文件时 CMake 直接报错提示先跑 `tools/gen_dial_assets.py` |
| `components/figos/sys/fig_dial_art.c` | 非 HOST、非 CrowPanel 时 `bank_read()` 从 `_binary_dial_bank_bin_start/end` memcpy（带边界检查）；HOST/CrowPanel 仍走 `part_open("assets_1")` |
| `components/figos/include/fig_dial_art.h` | 注释更新为"内嵌固件；HOST/CrowPanel 回退分区" |
| `components/figos/core/hwinfo.c` | `flashbench` 命令停用并打印 `@ERR`；删掉原 scratch 全部基准代码 |
| `components/figos/core/part.c` | HOST `SIZES` 删 `assets_0`，保留 `assets_1` 作为 HOST golden 测试的模拟分区 |
| `bin/figos-board` | layout 2 必需分区检查去掉 `assets_0` |
| `tools/build_full_flash_bin.ps1` | 合并镜像不再追加 `0x1020000` 的 bank；app 合并偏移修正为 `0x20000`（与 `ota_0` 一致）；仍保留生成 bank 的步骤（EMBED 需要） |

资源生成、`fig_dial_art` 的按盘加载/CRC32/PSRAM 缓存/切盘释放逻辑、四款盘的绘制代码均不变。

## 4. 影响与验收

- 固件变大 3.34 MiB，串口烧录变慢；但 `idf.py flash` 一次完成，不再需要单独烧 bank。
- 运行时 PSRAM 占用不变（仍按盘把条目读进 PSRAM）；bank 的 rodata 在 flash，由 cache 映射读取，不占内部 RAM。
- `CONFIG_FIG_USER_BG=n`：用户背景上传仍编译掉；`assets_0` 删除后若以后要启用，需重新加回分区。
- CrowPanel 16MB 板无 `assets_1` 且 app 槽 5.5 MiB，不嵌 bank，四款美术盘仍是占位文字（与改造前一致，无退化）。
- 分区表改动后必须 `idf.py fullclean` 再 build；nvs/otadata 偏移未动。

用户本地验收步骤：

1. `python tools/gen_dial_assets.py`（若 bank 已存在可跳过，但改过源素材必须重跑）。
2. `idf.py fullclean && idf.py -p COM3 build flash monitor`。
3. 逐盘切到 mn9/mn11/mn12/mn13，确认不再是 `ASSETS_1` 占位、能正常加载与切盘释放；`$MEM` 与改造前对比无告警。
4. 输入 `flashbench` 应打印 `@ERR flashbench: disabled ...`。
5. 若 HOST golden 受影响：`make update-goldens && make test`。

## 5. 记录

- 2026-12-19：用户问四款重美术盘的资源存放方式，确认可以把 bank 放进固件并改分区大小；逐项确认"按方案执行"与"flashbench 停用"后实施。未编译、未烧录、未提交。
- 2026-12-21：用户本地首次编译报 `CMakeLists.txt:18 dial bank is missing`。根因是该文件用 `${CMAKE_CURRENT_SOURCE_DIR}` 拼 bank 路径——IDF 的需求收集阶段（`component_get_requirements.cmake:107`）用 `include()` 载入本文件，此时 `CMAKE_CURRENT_SOURCE_DIR` 指向调用方 build 目录而非组件目录，路径解析错误触发 FATAL_ERROR（文件本身存在且已 git 跟踪）。已改为 `${CMAKE_CURRENT_LIST_DIR}`（始终指向本 CMakeLists.txt 所在目录，与第 2 行 fonts.cmake 的引入写法一致）。日志中 `dubious ownership`（esp-idf 属主）与 `build_properties.temp.cmake:8` 的 `IDF_VER="v5.5.6"` 引号 dev warning 均为 IDF 自身噪音，不影响编译。未编译、未烧录、未提交。
