# PLAN-082 — TeslaDial 夏日圆盘表盘（保留重力浮动 + 双核，精简版移植）

| | |
|---|---|
| **文档编号** | PLAN-082 |
| **关联任务** | T-130 |
| **级别** | A（新增表盘 + 新渲染模块 + 新资源） |
| **状态** | 已验收（用户烧录验证通过，2026-12-15；V1 虚拟重力 + 全部默认值） |
| **日期** | 2026-12-15 |
| **参考来源** | `F:/develop/workbench/esp32/S3/TeslaDial-175C-main/main/motion_face.hpp`、`round.inc`、`summer_material.inc`、`catalog.inc`（AGPL-3.0；仅移植算法思路与烘焙数据，不引入工程源码） |
| **编号口径** | 用户口径「第 12 款」= 新增 `id=12`。当前已有 `id=0..11`（`DIAL_COUNT=12`），实施后 `DIAL_SUMMER=12`、`DIAL_COUNT=13` |

---

## 一、需求边界（用户已锁定）

用户决策：**重力浮动保留**、**砍掉挡位/电量**、**双核保留**、先出方案。

| 元素 | 取舍 | 来源与说明 |
|---|---|---|
| 材质光环 / 表壳质感 | 保留 | `material[466²]` 索引图 + 256 色 `palette()`，随车速变色 |
| 刻度盘 | 保留 | `ticks()`（81 根刻度，`spoke()` 抗锯齿） |
| 指针 | 保留 | `hand()` + `spoke()`，随车速角度旋转 |
| 立体车速数字 | 保留 | `layout()` Q4 定点定位 + `outline` 轮廓扫描 + `Runs` 合成 + `faceInk()` 立体渐变 |
| 重力浮动 | **保留** | `amplitude=50`、`stagger=32`、`depth=100`、`digitsOnly=1`：数字上下 bob + 左右 sway + 深度视差阴影 |
| 随速变色 | 保留 | 10 个色标插值（`tint()`），`#AA55FF→#386AFF→…→#BA49FF` |
| 双核渲染 | **保留** | 复用 MotoNav 现成 `parallelRows()`：core 0 helper + 主任务双路逐行 |
| 挡位（P/R/'-'） | **砍掉** | `draw()` 末尾 gear 绘制段 + `parked` 逻辑全部不移植 |
| 电量 / 续航 / 充电标记 | **砍掉** | `charge()`、`EnergyArea`、`energySize`、`range`、`lightBadge` 全部不移植 |
| 过渡动画 / 点击热区 | 砍掉 | `fadeMs=0`（原 preset 本就为 0），`EnergyArea` 无消费方 |
| `FacePack` / `FaceShelf` / NVS 表盘包 | 砍掉 | 参数硬编码为 Summer R5 一组常量，不需要 692B pack + CRC + 10 glyph 位图体系 |
| 增量脏区（Trail / relight / patch） | **砍掉** | 依赖同地址连续两帧，与 MotoNav 双缓冲 + 整帧重画铁律冲突（见 §3.3） |
| 完整 3D / A3D / IMU 姿态解算 | 砍掉 | 夏日圆盘本身不走 A3D；姿态解算 `MotionFilter/MotionEffect` 不移植（见 §四） |

**结论**：保留夏日圆盘的三层视觉——**材质光环 + 立体浮动数字 + 指针**——用一组固定参数驱动，双核整帧重画。

---

## 二、原项目夏日圆盘逻辑梳理（精简）

### 2.1 一帧的构成（`motion_face.hpp:628-747`）

```
snapshot(speed, gear, battery)
   │
   ├─ tint(m, speed)              // 10 色标插值 → accent（随速变色）
   ├─ background()
   │    ├─ palette(table, accent) // 256 色表：0..63 黑底，64..255 按 emission 渐亮到 accent/白唇
   │    ├─ baseLayer()            // 逐行：material[y*466+x] → table → RGB565，双核分上下
   │    ├─ ticks()                // 81 根刻度（spoke 抗锯齿）
   │    └─ hand()                 // 指针
   ├─ reading()                   // 数字层（双核按 12 行带分）
   │    ├─ layout(speed, phase, bank)  // Q4 坐标：bob/sway/stagger/宽度自适应
   │    ├─ Runs::line()           // 每行求数字轮廓的水平覆盖段
   │    ├─ faceInk()              // 顶→珠光→底→accent 的立体渐变 + 反光
   │    └─ drawRuns()             // 背景色 + 数字色混合写入
   └─ gear / energy / range       // ★ 本次砍掉
```

### 2.2 两个关键数据结构

- **`material[466×466]`**（`summer_material.inc`，538 KB 文本 / 217156 B 二进制）：A3D 网格离线烘焙的**材质索引图**，每个字节 0..255 是色表下标。不是颜色图，运行时靠 `palette()` 上色，所以换车速只换 512 B 色表，不重算 217 KB 底色。
- **`outline[12×320][6]`**（`round.inc`，58 KB 文本 / 46080 B 二进制）：0–9（+P、%）的 Q4 定点轮廓扫描线，每行 3 对 `{x0,x1}` 端点。`reading()` 用 `outline[code*320 + local*20/h]` 取行，配合 Q4 `span()` 画亚像素边缘。本表盘只用 0–9。

### 2.3 Summer R5 固定参数（从 `catalog.inc` 解析）

```cpp
height=209  triple=159  stagger=32  depth=100  amplitude=50
ticks=81    needle=1    maxSpeed=200 glow=100  blackBase=1  digitsOnly=1
colors[10] = {0:#AA55FF, 20:#386AFF, 40:#05D6FF, 60:#1BEF91, 75:#A0F522,
              85:#FFDB17, 100:#FF8012, 120:#FF293D, 160:#FF3395, 200:#BA49FF}
```

`blackBase=1` → 色表 0..63 全黑，暗侧不外溢；`digitsOnly=1` → 数字不随 bank 做透视，只做平移/浮动，与「漂浮数字」观感一致。

---

## 三、技术路线

### 3.1 资源：PC 文本转独立 TU（沿用 Halo 的成熟做法）

新增 `main/app/resources/summer_tables.cpp/.h`，把两个 inc 转为两个 `const` 数组：

| 数组 | 类型 | 元素数 | 二进制大小 |
|---|---|---|---|
| `gSummerMaterial` | `const uint8_t[]` | 466×466 = 217156 | 212 KiB |
| `gSummerOutline` | `const uint16_t[]` | 12×320×6 = 23040 | 45 KiB |

合计 **≈257 KiB rodata**，比 Halo 底板（848 KiB）省约 590 KiB。独立 TU 编译，不碰业务全局符号（符合「单编译单元只约束业务 .h」的既有约定）。不新增分区、不需要 fullclean。

### 3.2 固定 spec 常量，不移植 FacePack

把 §2.3 的参数写成 `DialSummer.h` 内的 `constexpr` 结构与色表数组。`palette()` / `tint()` / `layout()` / `faceInk()` 只依赖这些常量，去掉 `FacePack::spec()`、`valid()`、CRC、NVS 包管理约 300 行机制代码。

### 3.3 双核：复用 `parallelRows()`，按行分半

MotoNav 已有 `main/app/src/display/RowWorker.h` 的 `parallelRows(fn, y0, y1)`：core 0 上的 helper 任务画下半，主任务（core 1）画上半，`fn(y0,y1,step)` 拿到各自区间。直接复用，**不移植** TeslaDial 的 `HaloWorker`（它钉 core 1、主任务 core 0，方向相反但等价）。

| 阶段 | 并行方式 | 共享约束 |
|---|---|---|
| `baseLayer` 逐行查表 | `parallelRows(fn, 0, 466)` | 只写 `fb[y*stride+x]`，每核行区间不重叠 |
| `ticks` / `hand` | 单核（行数少，约 81×2 条 4px 线） | 避免两核对同一像素混合 |
| `reading` | `parallelRows(fn, 84, 420)`，每核处理 12 行带 | 每核私栈 `Runs r[24]` + `scratch[466]`，不共享可变状态 |

**关键差异**：TeslaDial 用 `Trail`/`relight()`/`previousMask` 做增量局部更新（依赖「同一 dst 地址连帧」）；MotoNav 双缓冲每帧换地址，patch 不命中。本方案**直接砍掉全部增量路径**——每帧全量重画三层，既符合「整帧重建」铁律，又更简单、不会残影。

### 3.4 重力浮动的来源（唯一待确认点）

`layout()` 需要的输入只有 `phase`（时间相位）、`bank`/`lateral`（倾斜）、`longitudinal`（俯仰）。原工程由 QMI8658 + `MotionFilter` 提供真实姿态。**本工程当前没有姿态数据源**：

- 固件只广播 `CAP,IMU,1`（`Notifications.h:15,72`），未接 `SensorQMI8658` 驱动；
- iOS 的 `Settings.swift:392` 只记录能力位并回 `#GQ`（手势查询），**没有 CoreMotion 上报**。

三种方案：

| | 做法 | 改动量 | 效果 |
|---|---|---|---|
| **V1 虚拟重力（推荐）** | 用 `phase = now % 3000 * 2π/3000` 正弦驱动 bob/sway，`bank` 取 0 或小幅度周期扰动；`layout()` 原样保留 | 零硬件零协议，只改新表盘模块 | 数字周期 3 s 上下浮动 ±3.8 px、左右 ±1.75 px，视觉与真重力一致，但不随设备实际倾斜 |
| V2 BLE 上报姿态 | 新增 `#IMU,<tiltX>,<tiltY>` 命令，iOS CoreMotion 20 Hz 上报，固件存全局姿态再喂 `layout()` | 固件协议 + iOS + 新表盘，A 级 | 真重力跟随，代价大 |
| V3 板载 IMU | 接入 `SensorLib/SensorQMI8658.hpp`（头文件已在库内，I2C 未初始化） | 驱动 + 标定 + 新表盘，A 级 | 真重力、不依赖手机，但需硬件接线确认 |

**推荐 V1 先落地**：用户「保留重力浮动」的核心是数字漂浮观感，V1 已完整保留；V2/V3 可作为后续独立任务。若用户要求真重力，请在确认本方案时指定 V2 或 V3，方案将相应扩大到 iOS/驱动。

---

## 四、具体改动清单

### 4.1 新增文件

| 文件 | 内容 |
|---|---|
| `main/app/src/pages/dials/DialSummer.h` | `draw(speed)` / `mini()` / `enter()`：固定 spec + palette + baseLayer/ticks/hand + Q4 reading + 浮动相位；内部调 `parallelRows()` |
| `main/app/resources/summer_tables.{h,cpp}` | `gSummerMaterial[217156]` + `gSummerOutline[23040]`；由 `motion_face.hpp` 的 `palette/layout/Runs` 思路改写为独立函数，约 250–350 行 |
| `tools/summer_preview/`（可选） | host shim + Python 预览脚本，烧录前出 PNG 对比（沿用 `tools/halo_bake/` 的 zig c++ 路径） |

### 4.2 修改文件

| 文件 | 改动 |
|---|---|
| `main/app/src/core/DeviceContext.h` | `DIAL_SUMMER = 12, DIAL_COUNT = 13` |
| `main/app/src/pages/HomePage.h` | ① `#include "dials/DialSummer.h"`（在 DialHalo 之后）；② `dialStyleName()` names 数组加 `"Summer"`；③ `drawDialMini()` 加 case：暗底 + 彩色导光弧 + 立体白数字；④ `dialPickerCapture()` 加 case：`DialSummer::draw(120)` 固定 120 km/h；⑤ `drawHomeClock()` 加自驱分支（见 §5） |
| `main/app/CMakeLists.txt` | 加 `app/resources/summer_tables.cpp` 独立 TU |
| `main/app/src/core/FunctionDeclarations.h` | 仅当入口函数需在 include 链之外引用时补声明（当前表盘入口都在 HomePage.h 内可见，预计无需改） |
| `TASKS.md` | T-130 状态流转 |

### 4.3 不改动

BLE 协议（若走 V1）、NVS 迁移（新增 id=12 无需迁移）、iOS App、语音、巡航、页面系统其余部分。

---

## 五、运行时行为设计

1. **触发**：`#DIAL,12` 或主页长按选择器滑到 Summer；沿用现有 `dialStyleSet()` 持久化（无硬编码表盘数，`CommandReceiver.h:183` 用 `DIAL_COUNT` 动态判断）。
2. **数据源**：`speedKmh`（-1 无效）与 `speedAt`（5 s 超时），与 Halo/渐变盘一致；无有效车速按 0 显示，指针回起点。
3. **重绘节奏（自驱分支）**：与 Halo 相同的提前返回分支，但增加浮动相位驱动：
   - 限帧 ~30 fps（33 ms）；
   - 车速变化 **或** `phase` 跨过 1/30 周期 **或** `force` 时重画；
   - 校时时间复用 `homeClock.minuteKey(now)` 作脏判断（吸取 Halo `--:--` bug 教训：分支内先 `homeClock.format()` 再画）；
   - 若用户选择不放时间，则不需要校时链路，只需相位驱动。
4. **全清重绘铁律**：每帧 `baseLayer()` 整帧查表覆盖（黑底 + 光环），再画刻度/指针/数字；不做局部擦除。双缓冲不改变可见结果。
5. **互斥**：来电整屏、ANCS 横幅、系统菜单、屏保、锁屏、滑屏、配对页依旧优先；分支只在 `page==0 && !asleep && !sliding && !inNav` 执行。
6. **缩略图**：`dialPickerCapture()` 里 `DialSummer::draw(120)` 会触发并行渲染；缩略图抓取发生在 UI 任务内，`parallelRows()` 可正常工作（与地图双核渲染同上下文）。若担心抓取期 helper 被占用，可给 `draw()` 加 `bool parallel` 参数，缩略图传 `false` 走单核。

---

## 六、内存预算与风险

| 项 | 大小 | 归属 |
|---|---|---|
| material 索引图 | 212 KiB | rodata（独立 TU） |
| outline 轮廓表 | 45 KiB | rodata（独立 TU） |
| palette 色表 | 512 B | 栈上临时 |
| 每核 scratch | 466×2 = 932 B ×2 | 栈上临时 |
| 帧缓冲 | 复用 `gfx->getFramebuffer()` | 不新增 |
| PSRAM 常驻 | 0 | 不新增 |

**风险 1：整帧性能。** 每帧 217 k 像素查表 + 4 字节打包写入，双核各约 108 k；30 fps 下约 6.5 M 像素/秒。ESP32-S3 240 MHz 应可达，但 QSPI 屏刷新的 `needFlush` 链路也在同一任务，需实机测帧间隔。缓解：限帧 30 fps、并行度已在 baseLayer 上做满；若仍吃紧，可把 material 预烘焙成 RGB565 图（Flash 从 212 KiB 涨到 424 KiB）换掉查表开销——作为兜底，不默认启用。

**风险 2：双核 helper 可用性。** `helperTask` 创建失败时 `parallelRows()` 自动退化为单核（`RowWorker.h:37`），画面正确但帧率减半，可接受。

**风险 3：数字轮廓表边界。** `outline[code*320 + local*20/h]`，`local < h*16` → 索引 ≤319，`code` 只用 0..9；需静态断言防止越界。

**风险 4：固定色相 vs 自定义色。** 本方案锁 Summer R5 色标，不接 App 主题色。若用户要自定义色，可后续把色标改为全局数组（小改动）。

**风险 5：V1 不是真重力。** 见 §3.4，必须在验收时明确「浮动是时间相位驱动，不随设备倾斜」。

---

## 七、验证计划

**静态自检（助手做，不编译不烧录）：**

- 两个数组元素数正确（217156 / 23040）、无双逗号、首尾像素与源 inc 一致
- `DIAL_COUNT` 全部引用点同步（names 数组、缩略图循环、`CommandReceiver` 边界）
- 双核闭包无共享可变状态；`git diff --check` 干净
- host shim（zig c++）渲染 0/60/120/200 km/h 多帧 PNG，确认数字浮动、随速变色、无残影

**实机验收（用户本地 `idf.py -p COM3 flash monitor`）：**

1. 编译通过（无需 fullclean）
2. `#DIAL,12` 或选择器切到 Summer：材质光环 + 立体数字 + 刻度 + 指针正确显示
3. 车速变化：数字更新、颜色沿色标变化、指针转动
4. 静置观察 3 s：数字上下浮动 + 轻微摇摆（V1 虚拟重力）
5. 来回切表盘 10 次无残影、无花屏
6. 来电/通知/系统菜单/屏保覆盖后返回正常
7. 休眠唤醒、锁屏、滑屏无异常
8. `$MEM` 记录 free/largest；`$IPC` 记录两个核心栈余量

---

## 八、验收标准

- 材质光环、立体车速数字、刻度、指针、重力浮动、随速变色 6 项在实机正确显示
- 无挡位、电量、续航、充电标记残留
- 双核生效（`$IPC` 可见 helper 栈使用）；切盘、BLE、NVS、页面互斥无回归
- 无花屏/残影；内存与双核栈在安全范围

---

## 九、待用户确认的决策点

1. **重力数据源**：V1 虚拟重力（推荐，零硬件零协议）vs V2 App CoreMotion 上报 vs V3 板载 IMU。用户上一轮只说「保留重力浮动」，未指定来源；**若选 V1，本方案即为最终版，可直接进入实施**。
2. **底部时间**：Halo 加了底部校时时间；夏日圆盘砍掉电量后顶部/底部会留空。是否同样放校时时间？（默认：不加，保持原版构图；若要加，与 Halo 同样 `homeClockTime` + `minuteKey` 机制）
3. **色相**：固定 Summer R5 色标（默认）vs 接 App 主题色（后续任务）。

---

## 十、实施结论（2026-12-15）

**用户决策**：V1 虚拟重力 + 全部默认值（不加底部时间、固定 Summer R5 色相），直接实施。

**实际落地**（助手只静态验证，未编译固件未烧录）：

| 文件 | 状态 |
|---|---|
| `tools/summer_tables.py` | 新增；从 TeslaDial `summer_material.inc` / `round.inc` 转独立 TU。注意 `round.inc` 是 3840 行变长端点（每行 0..3 对，空行 `{}`），按行补齐到 6 值匹配 `outline[12*320][6]`；`summer_material.inc` 首行注释含数字 "A3D"，解析需跳过 `//` 行 |
| `main/app/resources/summer_tables.{h,cpp}` | 新增；material 217156×uint8 + outline 23040×uint16（3840 行），源码 686 KB，比 Halo 的 2.99 MB 小 |
| `main/app/src/pages/dials/DialSummer.h` | 新增约 280 行：固定 spec、palette/tint、baseRows、ticks/hand、Q4 立体数字（layout/span/Runs/faceInk）、V1 正弦浮动、双核整帧重画 |
| `main/app/src/core/DeviceContext.h` | `DIAL_SUMMER=12`、`DIAL_COUNT=13` |
| `main/app/src/pages/HomePage.h` | include + 名称 "Summer" + mini case + capture case + `drawHomeClock` 自驱分支（~30fps 持续动画） |
| `main/CMakeLists.txt` | 加 `summer_tables.cpp` 独立 TU |
| `tools/summer_preview/` | 新增 host shim + 预览脚本产物（speed/phase 拼图）；不参与固件构建 |

**静态验证结果**：

- 数组计数精确匹配（material 217156 / outline 3840 行×6=23040）；`git diff --check` 干净。
- 本机无 g++/clang++，用 `pip install ziglang` 的 `zig c++` 编译 host shim + 资源 TU，零错误（修掉 2 处 mini 缩略图 RGB888→565 隐式转换警告）。
- host shim 渲染 4 车速×5 相位 = 20 帧 PNG：`sheet_speed.png` 确认 0/40/120/200 km/h 光带依次紫→青→红→紫、立体数字与阴影、81 刻度、指针方向正确；`sheet_phase.png` 确认 3 s 周期内数字 bob/sway 浮动可见、无残影。
- 关键实现核对：`blackBase=1` 时 baseRows 对 y<233 走 memset 纯黑（与原版 `background()` 一致）；`parallelRows` 用项目现成双核 helper（前向声明兼容 include 顺序）；双核闭包只写各自 y 行带、不共享可变状态。
- 材质图上半球确有数据（0..95 暗阶）但原版黑底变体故意跳过，非 bug。

**实机验收**：用户本地 `idf.py -p COM3 flash monitor` 烧录验证通过（2026-12-15），第 12 款夏日圆盘的视觉元素、3 s 浮动、随速变色、切盘无残影均正常。
