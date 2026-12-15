# PLAN-081 — TeslaDial Halo 光环速度表盘（精简版移植）

| | |
|---|---|
| **文档编号** | PLAN-081 |
| **关联任务** | T-128 |
| **级别** | A（新增表盘 + 新渲染模块 + 新资源） |
| **状态** | 已验收（用户烧录验证通过，2026-12-15） |
| **日期** | 2026-12-15 |
| **参考来源** | `F:/develop/workbench/esp32/S3/TeslaDial-175C-main/render/halo_a3d/`（Apache-2.0） |

---

## 一、需求边界（用户已确认）

从 TeslaDial 的 Halo 表盘移植**视觉核心**，裁剪掉一切与"车辆数据展示"相关的部分。

**保留（4 项）：**

| 元素 | 来源 | 说明 |
|---|---|---|
| 车速数字 | `Ink::speedText()` | 0–240 km/h，距离场笔画字形，倾斜无关 |
| 单位标签 km/h | `gfx->print()`（GFX 5x7 位图字体） | 数字正下方 y=258，字号 2，浅灰白 0xC618；字模表无 h/// 字形故走位图字体，写同一 framebuffer（实施补充） |
| 校时时间 | `gfx->print(homeClockTime)` | 底部缺口中央 y=385，字号 2，0xC618；未校时显示更暗的 `--:--`（0x6B4D）；直接读 HomePage.h 全局，无新状态（实施补充） |
| 光环 | `preparePlate()` 烘焙底板 + `retained()` 极坐标扇形上色 | 3D 碗/刻度/导光条的静态质感 + 随车速伸长发光 |
| 指针 | `Ink::needle()` | 随车速角度旋转 |
| 红弧 | `Ink::arc(rim, ...)` | rim 上固定红色警戒弧 |

**明确不要：**

- 姿态倾斜（`tiltX`/`tiltY`/`level` 恒为 0）——这是本方案成立的前提
- 挡位、电量弧、续航文字、电量点击热区（`Ink::readings()` 整段不移植）
- `alert`/`over`/`footer` 提示态；HUD 镜像；安装旋转
- 双核 band worker、A3D 后端、浏览器模拟器

**结论：** 因为姿态恒 0，`Renderer::paint()` 的快分支条件 `!level && !tiltX && !tiltY`（`halo.cpp:918`）恒成立，运行时**永远走 `retained()` 快路径**，不做任何 3D 计算。完整 3D 光栅化只在烘焙底板时发生一次。

---

## 二、技术路线

### 2.1 相机是常数，这是最大简化点

`Lens::set(0, 0)` 时（`lens.hpp`）：`yaw=pitch=0, sy=sp=0, cy=cp=1, ox=oy=0`，`k`、`ax/ay/az` 全为固定浮点常量。也就是说：

- 底板（cold/guide 两张 466×466 图）与相机完全无关，可**离线一次性烘焙**；
- `retained()` 里的 `cam.local()` / `cam.point()` / `cam.inverse()` 可替换为一组常量运算，甚至直接内联；
- 不需要把 `lens.hpp` 的运行时三角函数带进固件。

### 2.2 两条实现路径（推荐 A）

| | 路径 A：PC 离线烘焙底板（推荐） | 路径 B：运行时首次烘焙 |
|---|---|---|
| 做法 | 在 PC 上用 C++17 编译 `halo.cpp` 跑一次 `preparePlate()`，把 `cold`/`guide`/`color`/`arc` 导出成 C 数组，像 `cruise_bg.cpp` 那样独立 TU 编进镜像 | 进入表盘时调一次 `preparePlate()`，在 PSRAM 里烘焙 |
| 固件代码 | 只编 `retained()` 精简版 + `Ink` 文字/指针/红弧 + 固定相机常量（约 400–500 行） | 要编完整 3D 渲染器（mesh/scanline/light/palette/material，约 1750 行） |
| Flash 增量 | 底板 2×434 KB = **868 KB**（放 rodata 或独立分区） | 几乎为零（只多 ~100 KB text） |
| PSRAM 运行时 | color LUT 4 KB + arc 1 KB；底板若放 rodata 不占堆 | 底板 868 KB 常驻 + 烘焙临时工作区 ~50–100 KB |
| 首次进入延迟 | 无 | 几十毫秒（可接受） |
| 前置条件 | 需要一台有 C++17 编译器的 PC（MinGW-w64 / Linux / WSL）；当前 Git Bash 环境未检测到 g++ | 无 |

**推荐路径 A**：固件最干净、无首次延迟、内存可预测；代价是 Flash 多 868 KB 且需要一次性 PC 烘焙工具。若用户本地不方便装 C++ 编译器，可退回路径 B。

### 2.3 底板存放的三个选项（按实测 PSRAM 余量选）

项目历史踩过 rodata 挤占 PSRAM 地址映射的坑（T-020/T-023/T-024：`.ext_ram.dummy` = flash text+rodata 体积，会压缩可用 PSRAM）。所以存放位置必须先测后定：

| 选项 | 做法 | 优点 | 代价 |
|---|---|---|---|
| A1 独立分区 | `0x1E????` 新增 `halores` 分区，`esp_partition_read` 整块读入 PSRAM | 不占 rodata 地址映射、不碰 NVS | **改分区 CSV 必须 fullclean**；运行时占 868 KB PSRAM 堆 |
| A2 rodata 数组 | 像 `cruise_bg.cpp` 编进 app0 | 不改分区、不占堆 | 868 KB rodata 吃掉 PSRAM 地址映射空间，需实测 `$MEM` |
| A3 分区 + 逐行读 | 底板放分区，retained 逐行 `esp_partition_read` 到 932 B 行缓冲 | 堆占用极低 | 每帧约 932 次 flash 读，帧率风险，仅作兜底 |

**前置门槛：** 用户在 setup baseline 后跑 `$MEM`，确认 free/largest 能容纳所选方案。若 PSRAM 紧张 → 选 A1（接受 fullclean）；若地址映射余量足够 → 选 A2（最省事）。

---

## 三、具体改动清单

### 3.1 新增文件（固件侧）

| 文件 | 内容 |
|---|---|
| `main/app/src/pages/dials/DialHalo.h` | 精简版 retained 绘制：整行 memcpy + 极坐标扇形上色 + `speedText`/`needle`/红弧；固定相机常量；对外暴露 `draw()` / `mini()` / `enter()` |
| `main/app/resources/halo_plate.{h,cpp}` | 预烘焙底板数据（cold/guide 各 217156 个 uint16_t、color[2048]、arc[466]），独立 TU（路径 A）；若走路径 B 则不生成 |
| `main/app/src/voice/` 无关 | 语音模块不动 |

### 3.2 新增文件（PC 工具侧，路径 A）

| 文件 | 内容 |
|---|---|
| `tools/halo_bake.py` 或 `tools/halo_bake.cpp` | 调用 TeslaDial `preparePlate()` 导出底板数组；输出 PC 预览 PNG 供烧录前看效果 |

### 3.3 修改文件

| 文件 | 改动 |
|---|---|
| `main/app/src/core/DeviceContext.h` | `enum DialStyleId` 加 `DIAL_HALO = 11`，`DIAL_COUNT = 12` |
| `main/app/src/pages/HomePage.h` | ① `dialStyleName()` 加 "Halo"；② `drawDialMini()` 加 case；③ `drawHomeClock()` 加 Halo 分支（自驱重绘 + `drawStatus()` + `needFlush`）；④ 缩略图 case |
| `main/app/src/core/FunctionDeclarations.h` | 新增 Halo 入口函数声明 |
| `main/app/CMakeLists.txt` | 加 `halo_plate.cpp` 独立 TU（路径 A 的 A1/A2）；或加 `halo.cpp` 并 `-O3`（路径 B） |
| `main/resources/` 或分区表 | 视 2.3 选择：rodata 数组 / 新分区（新分区要 fullclean） |
| iOS（待查） | 若 App 写死了表盘数量或 `#DIAL` 可选范围，同步到 12；当前固件侧已查 `CommandReceiver.h:183` 用 `DIAL_COUNT` 动态判断，无硬编码 |

### 3.4 不改动

BLE 协议、NVS 迁移（新增 id 11 无需迁移旧值）、页面系统其余部分、语音、巡航。

---

## 四、运行时行为设计

1. **触发**：`#DIAL,11` 或主页长按选择器滑到 Halo；NVS `dialstyle` 持久化沿用现有 `dialStyleSet()`。
2. **数据源**：`speedKmh`（-1 无效）与 `speedAt`（5 s 超时，与渐变速度盘一致）；无有效车速时按 0 显示，指针回起点。
3. **重绘节奏**：Halo 单独走自驱分支（类似 `DIAL_GRADIENT_SPEED`），车速变化时才重绘；fastFlush 走现有 `needFlush` 通路，不引入新刷新机制。
4. **全清重绘铁律**：`retained()` 从 cold 底板整行 memcpy 覆盖整帧，符合"每帧完整重建"，不引入局部擦除。之后照常 `drawStatus()` 叠状态栏。
5. **互斥**：来电整屏、ANCS 横幅、系统菜单、屏保、锁屏、滑屏、配对页依旧优先；Halo 分支只在主页 `page==0 && !asleep && !sliding && !inNav` 时执行。
6. **休眠/离开**：Halo 无动态分配时常驻；若走路径 B，`asleep` 或切走表盘时释放底板（照 `dialDogRelease()` 范式）。

---

## 五、内存预算与风险

| 项 | 大小 | 归属 |
|---|---|---|
| cold + guide 底板 | 868 KB | rodata / 独立分区 / PSRAM（见 2.3） |
| color LUT | 4 KB | 内部或 PSRAM |
| arc 弦表 | 1 KB | 内部 |
| 字形笔画表 `tables.inc` | <2 KB | rodata |
| 帧缓冲 | 复用现有 `gfx->getFramebuffer()` | 不新增 |

**风险 1：PSRAM 余量。** 当前 T-122 实测内部 largest 仅 8.7 KB（广播前），PSRAM 也长期紧张。必须先测 `$MEM`，按余量选底板存放方案；不要先写死 A2 再发现放不下。

**风险 2：全清重绘与 Halo 的 patch 优化冲突。** TeslaDial 的 `speedOnly` patch 路径依赖"同一个 dst 地址连续两帧"（`dst == b.last`），MotoNav 双缓冲会换地址，patch 不会命中——这是好事：每帧走完整 retained 覆盖，更不容易出残影。

**风险 3：色相随车速变化。** `retained()` 的 color LUT 按 `hues[]` 随车速重算（2048 次简单运算，可忽略）；若用户希望光环固定色，把 `fixedTint=true` 即可，代码更简单。

**风险 4：编译单元与 C++ 标准。** TeslaDial 用 C++17 `std::clamp`；IDF 5.5 默认 gnu++17/gnu++23 兼容。`halo.cpp` 独立 TU，不碰业务全局量，符合项目"单编译单元只约束业务 .h"的既有约定。需确认不引入异常/RTTI（当前 `CONFIG_COMPILER_CXX_EXCEPTIONS` 未开，TeslaDial 代码不用异常，兼容）。

---

## 六、验证计划

**静态自检（助手做，不编译不烧录）：**

- 底板数组元素数正确（217156 × 2）、无双逗号、首中末像素与源一致
- 新增函数已进 `FunctionDeclarations.h`；跨文件量已 extern
- 颜色全 RGB565；无"先擦后画"局部擦除
- `DIAL_COUNT` 所有引用点同步（names 数组、缩略图循环、BLE 边界判断）
- include 顺序不破坏现有依赖链（Halo 头放在 HomePage 合适位置）
- `git diff --check` 干净；临时诊断代码零残留

**实机验收（用户本地 `idf.py -p COM3 flash monitor`，助手不碰）：**

1. 编译通过；若改了分区 CSV 先 fullclean
2. `#DIAL,11` 或选择器切到 Halo，画面出现光环/指针/红弧/车速数字
3. 车速变化时导光条伸长、指针转动、数字更新；无有效车速显示 0
4. 来回切表盘 10 次无残影、无花屏、无黑块
5. 来电/通知/系统菜单/屏保覆盖后返回 Halo 正常
6. 休眠唤醒、锁屏、滑屏无异常
7. `$MEM` 记录 free/largest，确认未逼近底线
8. 若走路径 B：记录首次进入耗时、稳态帧间隔

---

## 七、待用户确认的决策点

1. **实现路径**：A（PC 离线烘焙，需本地 C++ 编译器，Flash +868 KB）还是 B（运行时烘焙，固件带完整 3D 代码，PSRAM +868 KB）？**推荐 A**。
2. **底板存放**（路径 A 下）：A1 独立分区（要 fullclean）还是 A2 rodata 数组（先测 PSRAM 地址映射余量）？**建议先 `$MEM` 再定**。
3. **光环色相**：随车速变色（TeslaDial 原行为）还是固定色？**建议保留随速变色**。
4. **App 同步**：是否需要同步 iOS 表盘数量到 12？（固件侧动态判断，App 若也动态则无需改）

---

## 八、验收标准

- 6 项视觉元素（车速数字及 km/h 单位标签/光环/指针/红弧/底部校时时间）在实机正确显示
- 无姿态、挡位、电量、续航残留元素
- 表盘切换、BLE 命令、NVS 持久化、页面互斥全部无回归
- 内存指标在安全范围，无黑块/花屏/残影

---

## 九、实施结论（2026-12-15）

**用户决策**：按方案推荐值实施——路径 A（PC 烘焙）、底板放 rodata、光环随速变色、iOS 表盘数无需改（固件侧动态判断）。

**实际落地**（助手只静态检查，未编译固件未烧录）：

| 文件 | 状态 |
|---|---|
| `tools/halo_bake/`（halo.cpp/hpp + lens/light/scanline.hpp + tables.inc + a3d 头 + bake.cpp） | 新增；加 `exportPlates()` 导出接口（仅 PC 副本） |
| `main/app/resources/halo_plate.{h,cpp}` | 新增；cold/guide 各 217156 项 uint16_t + arc 1864 项 int16_t；源码 2.99 MB，Flash 数据 848 KiB |
| `main/app/src/pages/dials/DialHalo.h` + `halo_tables.inc` | 新增；固定相机 retained 合成 + speedText/needle/红弧，约 240 行 |
| `DeviceContext.h` | `DIAL_HALO=11`、`DIAL_COUNT=12` |
| `HomePage.h` | include + 名称 + 缩略图 case + capture case + `drawHomeClock` 自驱分支 |
| `CMakeLists.txt` | 加 `halo_plate.cpp` 独立 TU |

**静态验证结果**：
- 本机无 g++/clang++，改用 `pip install ziglang` 提供的 `zig c++` 编译烘焙工具与固件模块 shim，均通过（rc=0）。
- 底板预览确认：cold 板刻度/数字/表壳完整，guide 板导光条位置正确。
- **端到端像素校验**：把 `DialHalo::draw()` 编成 host shim 渲染 40/120/240 km/h，与独立 Python 复现的 retained 算法逐像素对比——光带区域像素完全一致；差异仅限指针/数字/红弧抗锯齿（Python 侧未画这些层），属预期。
- **15:26 实施补充**：应用户要求，车速数字正下方新增 `km/h` 单位标签（`DialHalo::draw()` 末尾，y=258、字号 2、色 0xC618）。矢量字模表无 h/// 字形，改用 GFX `setTextSize/setTextColor/setCursor/print` 写同一 framebuffer（与 `printCentered` 同源）。host shim 内嵌 5x7 glcdfont 真实渲染验证：标签居中于数字下方、不遮挡指针/数字、清晰可读。重新烘焙底板不需要。
- **15:32 实施补充**：用户嫌底部空（242° 扫角正下方留约 118° 缺口，半圆仪表固有特征）。三方案对比后选「底部放时间」：`DialHalo::draw()` 末尾读全局 `homeClockTime`（HomePage.h 已定义，BLE 校时链路写入），y=385 缺口中央、字号 2、色 0xC618；未校时（空串）显示更暗的 `--:--`（0x6B4D）。无新状态/新依赖，不重新烘焙。host shim 分别填 "08:30"/空串渲染，PNG 确认时间/占位居中且不遮挡。
- **15:37 Bug 修复（时间一直 `--:--`，切盘才好）**：根因是 `homeClockTime` 只在通用路径的 `homeClock.format()`（HomePage.h:553）填充，而 Halo 分支在它之前就 `return`（:508-521），停在 Halo 时字符串永远停在初始空串；`#TIME` 回调虽调 `drawHomeClock()`（无 force），但同样被 Halo 分支提前 return 吃掉。修复两处：①`drawHomeClock()` 的 Halo 分支用 `homeClock.minuteKey(now)`（内含 `tick()`，是该表盘唯一时间推进来源）作脏判断，校时到达/跳分钟即触发重绘，并在分支内自行 `homeClock.format()` 刷新字符串；②`DialHalo::draw()` 占位判断由 `homeClockTime[0]!=0` 改为 `strcmp(homeClockTime,"--:--")!=0`（`format()` 未校时写的是字面量 `"--:--"` 而非空串）。host shim 复现完整时序（初始空串→未校时 `--:--`→`receive(#TIME)` 后 `14:30`），三态 PNG 验证正确。
- 数组计数、guide 索引 ≤2047、无双逗号、`git diff --check` 全通过。
- 色相随速验证：40→橙、120→粉紫、240→橙红，光带长度随速增长。

**重烘焙步骤**（如需换配色/改底板）：
1. 临时环境装编译器：`python -m venv .venv && .venv/Scripts/pip install ziglang pillow`
2. `cd tools/halo_bake && <python> -m ziglang c++ -std=c++17 -O2 -DHALO_FAST_LIGHT -I. -Ia3d bake.cpp halo.cpp -o bake.exe`
3. `./bake.exe ../../main/app/resources/halo_plate.cpp .` 生成数组 + 预览 PPM
4. `<python> preview_frames.py ../../main/app/resources/halo_plate.cpp .` 看多车速效果
5. 改色相需同步更新 `halo_tables.inc` 的 `hues[]`（固件侧）与 `tools/halo_bake/tables.inc`

**待用户本地验收**：`idf.py -p COM3 flash monitor`（无需 fullclean，未改分区），按 §六 8 项检查；重点看第 11 款表盘的 4 个视觉元素、切表盘无残影、`$MEM` 余量、编译耗时（halo_plate.cpp 2.99 MB 源码会明显拖慢编译）。
