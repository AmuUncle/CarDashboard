# PLAN-005 — MotoNav-Halo：基于 MotoNav-1.75C-IDF 换装 halo UI 框架（可行性验证版）

状态：**待用户确认**（确认后才动代码）
日期：2026-12-01
目标工程（新建）：`Y:/workbench/esp32/S3/MotoNav-Halo-IDF`
基线工程：`Y:/workbench/esp32/S3/MotoNav-1.75C-IDF`（真机验证通过，只读参照）

---

## 1. 目标与范围

**核心目标**：新建独立项目，把 UI 框架从 MotoNav 的 Arduino_GFX 自绘管线换成 HaloWatch-IDF 的 `halo` 框架（参照 `Validation/HaloCore` 的最小接入方式），**验证功能可行性**。

**极简 UI 范围（只做两个页面）**：
| 页面 | 内容 | 数据源 |
|---|---|---|
| 时钟首页（FACE） | 大号 `HH:MM`（halo_roll 滚动数字）+ 日期 + 连接状态点 | BLE `#TIME,<UTC秒>,<偏移>` → `HomeClock` |
| 导航页（NAV） | 大转向箭头（`S/L/R/SL/SR/U/A`）+ 距离文字 + 进度环 | BLE 裸文本帧 `navDir,navDist,navAngle`；可选 `#v` 车速 |

**明确不做（本阶段）**：天气页、音乐页、G 仪表、来电页、配对码圆屏弹窗（保留 BLE 配对逻辑但 UI 极简显示）、矢量/栅格地图绘制（`M` 帧仍接收并回 ACK，不画）、滑动换页动画、到达特效、红绿灯叠加、开机音、IMU、音频。

**不变的硬约束**：
- BLE 协议字节级等价，iOS/Android App 一行不改；
- 同一块板（微雪 ESP32-S3-Touch-AMOLED-1.75C），ESP-IDF 5.5.6，工具链 `D:\esp556`，AI 自行编译；
- 业务收发逻辑（`CommandReceiver` / `BulkReceiver` / `TextBitmapReceiver` / `HomeClock` / `Bluetooth.h`）从 MotoNav-1.75C-IDF 原样搬运。

---

## 2. 三方取证结论

### 2.1 halo 框架是什么（HaloWatch-IDF/components/halo，13 文件）

- **全自研 UI 引擎，零第三方依赖**：不用 LVGL、不用 Arduino_GFX、不用 esp_lcd。自己实现 CO5300 QSPI 驱动（`spi_ll`/`gdma_ll` 寄存器直写 + DMA 行带推屏 + TE 同步）、CST9217 触摸驱动（自建 `i2c_master` 总线）、AXP2101 电源读取、软件光栅化（`halo_draw.cpp` 51KB）。
- **API**：唯一公开头 `Halo.h`。接入三件套：
  - `halo_begin(update, draw, cfg)`：起 frame_task（核1）+ helper_task（核0）+ touch 任务，内部等 TE 刷帧；
  - 页面栈 `HaloScreen{enter, update, layout, draw, opaque, home}` + `halo_nav_begin/face/open/back`；
  - 主循环只调 `halo_loop()`（串口命令 REPL，不负责刷屏）。
- **绘制 API**：`halo_rect/rrect/circle/ring/arc/text/mask/image`、`halo_roll_*`（数字滚动，专为时钟）、`halo_damage_all()` 触发重绘。
- **CMake REQUIRES**：`driver esp_timer esp_system esp_hw_support esp_psram esp_partition esp_driver_usb_serial_jtag esp_driver_tsens nvs_flash freertos newlib log esp_pm`——全部是 IDF 内置组件。
- **字库/图片资源**：`HaloFont/HaloImage` 的实际位图由 `halo_assets.py` 从 TTF/PNG 生成 `halo_assets.cpp/.h`（HaloWatch 的全量资产 9.1MB rodata；本项目只生成极简子集，预计 <300KB）。
- `Validation/HaloCore` 与 HaloWatch 的 halo 组件唯一差异是 `halo_frame.cpp` 任务栈裁剪（6144→4096 / 4096→2048）；**本项目拷贝 HaloWatch-IDF 原版**（栈大更安全），HaloCore 的 `main/app_main.cpp`（60 行）作为接入样板。

### 2.2 MotoNav-1.75C-IDF 的 UI 现状（将被替换的部分）

- 显示后端：`DeviceContext.h` 全局 `Arduino_CO5300 + SwapCanvas`（Arduino_GFX QSPI 40MHz），`DisplayPipeline.h` 双缓冲 + `fastPush()` QIO 0x32 直推 + core0 flushTask。
- 页面：`pages/` 头文件内全局函数（`drawHomeClock` / `drawNavFrame` / `drawWaiting`…）+ `PageNavigation.h` 滑动换页（两块全屏快照 + 圆内逐行合成）。
- 自研 graphics 六件套（`VectorDrawing/ProgressRings/LaneDrawing/TextBitmaps/StatusWidgets/JunctionOverlay`）全部直接写 `gfx->getFramebuffer()`。
- 主循环：脏标志 + 全屏重画，导航地图模式 ~1ms、其他 10ms，`flushSync/flushAsync`。

### 2.3 业务数据接口（保留，与新 UI 的契约）

| 数据 | 来源 | 位置 |
|---|---|---|
| 时钟 | `#TIME,` 帧 → `homeClock.format(now,time,date)` | `app/HomeClock.h` |
| 导航 | 裸文本 `dir,dist[,angle]` → 全局 `navDir/navDist/navAngle/inNav` | `app/src/protocol/CommandReceiver.h:376-397` |
| 车速 | `#v,` → `speedKmh` | 同上 :131 |
| 连接状态 | `bleConnected && bleAuthed` | `app/src/connectivity/Bluetooth.h` |
| 大块帧 ACK | `M` 帧 → `K,<type>,<id>` 回 ACK（App 等它才发下一片，**必须保留**） | `app/src/protocol/BulkReceiver.h` |
| 文字位图 | `B` 帧 → `imgs[]` | `app/src/protocol/TextBitmapReceiver.h` |

---

## 3. 资源冲突与裁决（关键）

| 资源 | MotoNav 现状 | halo 现状 | 裁决 |
|---|---|---|---|
| **SPI2 QSPI 显示总线** | Arduino_GFX + fastPush 双缓冲 | halo_display 寄存器级直占（`spi_device_acquire_bus` 永久持有） | **halo 独占**。MotoNav 显示初始化/graphics 六件套/pages 绘制/DisplayPipeline 全部不进新工程 |
| **I2C 总线（SDA15/SCL14）** | WireCompat：touchInit（CST9217）、Battery.h（AXP2101 0x34）、ES8311、QMI8658 | halo_touch 自建 i2c_master 总线：CST9217 0x5A + AXP2101 0x34 同总线轮流访问 | **halo 独占**。touchInit/Wire/ES8311/QMI8658 不进新工程；电池数据改用 `halo_battery()` 读 halo 的 AXP 驱动 |
| **触摸事件** | MotoNav 自处理（翻页手势） | halo_touch 任务 → `halo_finger` | halo 提供；极简版页面切换用触摸左右滑（`halo_nav` 原生） |
| **任务模型** | loop() 手绘 + flush | frame_task TE 驱动自刷 | 业务循环拆成独立任务（见 §4） |
| **PSRAM** | 已启用 ~8MB | halo DMA 队列/缓冲走 PSRAM | 共用，无冲突 |

**App 侧无需任何改动**：BLE 广播名、服务、`U,1`/`CAP,*`、`#TIME`、导航帧、`M` 帧 ACK 全部保持字节级一致。

---

## 4. 新工程架构设计

```
MotoNav-Halo-IDF/
├── CMakeLists.txt              # 照抄 MotoNav-1.75C-IDF（--wrap 链接守卫保留）
├── partitions_motonav.csv      # 官方 large_fat_32MB.csv 同款
├── sdkconfig.defaults          # MotoNav 同款 + FREERTOS_HZ=1000（halo 必需，已满足）
├── components/
│   └── halo/                   # ← HaloWatch-IDF/components/halo 原样拷贝（13 文件）
├── main/
│   ├── CMakeLists.txt          # 业务子集 + halo 依赖
│   ├── app_main.cpp            # 入口：BLE 业务任务 + halo_begin + halo_nav
│   ├── business/               # 业务层（原样搬运 MotoNav 的文件）
│   │   ├── compat/*            # Arduino 垫片（String/Wire 若不需要则裁剪）
│   │   ├── ble_nimble_core.cpp # BLE 垫片内核（配对修复后的版本）
│   │   ├── Bluetooth.h         # SecCB/RxCB/HID（原样）
│   │   ├── CommandReceiver.h / BulkReceiver.h / TextBitmapReceiver.h
│   │   ├── HomeClock.h / DeviceContext.h（数据部分）
│   │   └── MotoNavBus.cpp      # 业务循环任务：消息泵/状态机（自 MotoNav.ino loop 裁剪绘制）
│   └── ui/
│       ├── halo_assets.h/.cpp  # halo_assets.py 生成的极简字库（数字/日期/方向符号）
│       ├── FaceClock.h         # 时钟页：halo_roll "HH:MM" + 日期 + 状态点
│       ├── NavPage.h           # 导航页：方向箭头 + 距离 + 进度环 + 车速
│       └── ui_main.h           # halo_begin / halo_nav_begin(FACE) / update/draw 聚合
```

**任务模型**：
- `halo_frames`（核1，TE 驱动）：UI 专属，读全局业务状态画页面；
- `motobus`（自建业务任务，核0）：自 MotoNav.ino 的 loop 主体裁剪——BLE 队列消费、`handleText`/大块帧、连接状态机、电量轮询（`halo_battery()`）、时钟 tick；去掉一切 gfx/flush 调用；
- 两者只通过 `DeviceContext` 全局变量交换数据（与 MotoNav 现状同构，无锁风险同现状——字符串赋值仍是竞态点，极简版沿用源工程语义）。

**页面切换**：`halo_nav_begin(FACE)`（表盘=时钟页），`halo_nav_open(NAV)`/手势左右滑切导航页；导航数据到达（`inNav==true`）自动 `halo_nav_open(NAV)`，导航结束回 FACE——具体交互在 P2 实现时按手感定。

**字库生成**：`tools/halo_assets.py` + `HarmonyOS_Sans_SC_Regular.ttf`，极简字符集：`0123456789:.-kmhm` + 日期 + `ready/no link/LINK LOST` + 方向字符（或用 halo_draw 画箭头矢量，不依赖字库）。

---

## 5. 分阶段计划

| 阶段 | 内容 | 验收 |
|---|---|---|
| **P0 骨架** | 建目录、拷 halo 组件、拷业务子集、裁剪 compat、CMake/sdkconfig/分区表，`idf.py build` 收敛到 EXIT=0 | 红屏/黑屏 HaloCore 式开机，编译零错误 |
| **P1 时钟页** | 业务任务跑通 BLE 广播+配对+`#TIME` 接收；FACE 页 halo_roll 显示 HH:MM + 日期 | 手机连上后时钟走时正确 |
| **P2 导航页** | navDir/navDist 状态入页面；大箭头 + 距离 + 进度环；`inNav` 自动切页 | App 发导航指令，圆屏箭头/距离实时变化 |
| **P3 收尾** | `M`/`B` 帧 ACK 回归（不绘制）、电量显示（halo_battery）、no link/ready 状态、验收清单 + 截图记录 | 完整真机走查 |

每阶段编译由 AI 完成（构建目录 `D:\esp556_build\motonav_halo`），真机烧录验收由用户做。

---

## 6. 风险表

| # | 风险 | 影响 | 对策 |
|---|---|---|---|
| R1 | 业务树 include 链单编译单元耦合，裁剪时牵一发动全身 | 编译收敛慢 | 不拷 pages/graphics/map 渲染层，只搬 protocol/connectivity/数据头；新写 `MotoNavBus.cpp` 替代 MotoNav.ino |
| R2 | halo frame_task 栈（6144B）跑我们的 update/draw 不够 | 栈溢出 | 极简页面绘制很浅；先跑 HaloCore 式验证，必要时恢复 helper 双核 |
| R3 | 业务任务与 UI 读全局 String（navDir）竞态 | 偶发花屏/乱码 | 沿用源工程现状语义（源工程同样无锁）；P3 如实测有问题再收紧 |
| R4 | halo 显示驱动引脚/初始化序列与板子匹配 | 黑屏 | 同一块板，HaloWatch-IDF 真机已验证过，直接拷贝即继承 |
| R5 | App 对 `M` 帧无 ACK 会阻塞重发 | 导航数据断流 | BulkReceiver 原样保留 ACK 路径，即使不绘制 |
| R6 | 字库生成脚本对新 conf 的产物格式踩坑 | 文字显示空白 | 先跑通最小数字字库再扩字符集；失败则改用 halo_draw 矢量画箭头+数字 |

---

## 7. 待确认项（请逐条拍板）

1. **新工程名**：`MotoNav-Halo-IDF`，可以吗？
2. **页面切换交互**：触摸左右滑 + 导航数据自动切页（方案默认）；还是只要自动切（极简验证不接手势）？
3. **电量显示**：本阶段要不要在时钟页显示（走 halo_battery()）？默认显示一个百分比小字。
4. **配对码 UI**：极简版配对时圆屏只显示六位数字文本（不做 PAIRING 动画页），可以吗？
5. **拷贝源**：halo 组件用 HaloWatch-IDF 原版（栈 4096/6144），HaloCore 仅作接入样板——同意吗？

确认后我按 P0 开工。

---

## 8. P0 完成记录（2026-12-01 ✅）

**编译收官**：`idf.py build` EXIT=0（第 8 轮），构建目录 `D:/esp556_build/motonav_halo`（IDF_CCACHE_ENABLE=0，避开 ccache 挂起问题）。

**产物**：
- `motonav_halo.bin` **849,072 B**（LVGL 版 MotoNav 为 1,285,120 B，−34%）；app 分区 0x480000，剩 82%。
- `merged_flash_motonav_halo.bin` **914,608 B**（@0x0 全量镜像，含 bootloader/partition/ota_data）。

**P0 过程中的 5 个关键冲突与裁决**（后续同类移植可直接复用）：
1. halo 组件 sdkconfig 依赖：`FREERTOS_USE_TRACE_FACILITY` / `GENERATE_RUN_TIME_STATS` / `VTASKLIST_INCLUDE_COREID` 三项必须开（halo_core.cpp 的 task 统计）。
2. millis()/delay() 冲突：Halo.h 自带 inline 版本。方案 = app_main.cpp 定义 `MOTONAV_USE_HALO_TIME` + compat 侧守卫；**`<Halo.h>` 必须放在所有业务头之前 include**（业务头依赖 millis）。
3. constrain 冲突：Halo.h 定义宏 `constrain`，compat 模板函数用 `#ifndef constrain` 守卫。
4. hc_* 串口函数：SerialCompat.cpp 从 MotoNav 拷来时自带一套实现，与 halo_core.cpp 重复定义 → compat 只保留 Serial 方法转发（hc_* 声明放 SerialCompat.h，不 include halo_internal.h，否则 Halo.h 的 millis 会打进所有 compat TU）。
5. DragonRadar.h 必须在 MapState.h 之前 include（源工程靠 ino include 顺序，新工程在 app_main.cpp 显式补上）。

**进入 P1**：待用户烧录验收开机画面 + 时钟页。

---

## 9. P1 真机反馈修复（2026-12-01 第二轮）

**用户验收现象**：① 首次开机时钟只剩中间冒号（数字区空白）；② 配对码串口有打印、屏幕无显示；③ 时间同步后滚动正常（f_time/roll 链路无问题）。

**根因与修复**：
1. 现象①：`HomeClock::format` 未同步时返回 `--:--`，但 f_time 字符集只有 `digits ":."` 无 `-` → 字形缺失整段空白。修复：halo.conf f_time 字符集补 `-`（重新生成资产，f_time 40.4KB）。
2. 现象②：极简 UI 没画配对码。修复：FaceClock 加配对覆盖层——`pairReq && !pairDone && pairCode` 时整页只显示 `PAIR CODE`（t20）+ 6 位码（n_dist 72px 居中），`pairDone` 后自动回到时钟页；码值变化自动刷新（pairHintItem/pairCodeItem.shown=false 强制重提交）。
3. 工具链注意：xtensa newlib 的 `uint32_t` 实为 `unsigned long`，printf 必须 `%lu`（`%u` 直接 -Werror）。

**重编译**：EXIT=0，bin 850,032 B；`dist/merged_flash_motonav_halo.bin` 915,568 B 已同步。待用户复烧验收。

**✅ P1 真机验收通过（2026-12-01 用户确认）**：开机时钟显示（含 --:-- 占位与同步后走时）、BLE 配对、屏上 6 位配对码显示、时间同步——全部正常。§9 修复闭环。下一步 P2：导航页验收。
