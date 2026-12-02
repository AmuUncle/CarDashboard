# 会话记录：汽车化改造与开机优化（2026-12-02）

> 本文档沉淀一次完整改造会话的全部修改、排查结论、踩坑与约束，供后续维护和新会话快速接续。
> 配套流水日志见 `.workbuddy/memory/2026-12-01.md` 与 `2026-12-02.md`。

## 一、改造总览

项目从摩托车圆屏（MotoNav 1.75C，ESP32-S3 + ESP-IDF 5.5.6 + Arduino 兼容层）改造为汽车风格：

| 模块 | 改造内容 |
|---|---|
| 开机画面 | 摩托动画 → 汽车 logo（`res/mzd_red.png`，326×326 居中黑底）+ 旋转等待弧，5s 起、等校时、最长 30s |
| 待机表盘 | 原数字钟 → 四款可切换表盘（经典指针 / 数字 / 运动 / 车速表）+ 设置页 |
| 指针 | 抗锯齿（覆盖率混合 + aaNeedle/aaDisc），扫秒 ~60fps |
| 状态栏 | 去电量；连接状态合并到顶部（已连接不显示，断开显示红圈斜杠） |
| 蓝牙链路 | BLE 初始化提前到开机动画之前，开机期间可连接/配对/校时 |
| 铭牌 | `res/logo.png`（Mazda 车标）放原 EXPLORER 位置（CX-30, y=118） |

## 二、关键修改清单（按文件）

### 开机相关

- `main/app/BootAnimation.h`
  - `Duration = 5000`（注意：开机循环已不用它，仅协议 `#BOOT` 兼容保留）
  - `render()`：黑底 + `CarBootLogo`（按 W/H 动态居中）+ logo 正下方 (233,424) 旋转等待弧（暗灰底环 + 青色 120° 亮弧，~1.3s/圈，Painter::arc 抗锯齿）
- `main/app/resources/CarBootLogo.h`
  - 由 `scripts/gen_boot_logo.py` 生成（RLE RGB565）。原图 `res/mzd_red.png` 为 466×466 RGBA 真彩，需先用 Pillow 转 256 色索引（MEDIANCUT + FloydSteinberg）再喂给脚本
  - 326×326 是圆屏（半径 233）内最大正方形（对角 ≈230.6 < 233）
- `main/app/MotoNav.ino` — `setup()` 重组（见第四节）
- `main/app/scripts/idf-env.ps1` — IDF 路径回退到 `D:\Espressif` 的 5.5.6

### 表盘相关

- `main/app/src/pages/dials/`：`DialCommon.h`（baseRings/arcBand/arcSpan/point）、`DialClassic.h`、`DialDigital.h`、`DialSport.h`、`DialSpeed.h`（270° 车速表，复用 `#v`，无车速回退时钟）、`DialSettings.h`（第 5 页缩略图点选）
- `main/app/src/pages/HomePage.h`：`drawHomeClock()` 60fps 分发器；`dialStyleSave/Set/Cycle`；`drawDialSettings`/`dialSettingsTap`（带 `touchVectorToCanvas` 旋转校正）
- `main/app/src/core/DeviceContext.h`：`enum DialStyleId {DIAL_CLASSIC=0..DIAL_COUNT=4}` + `dialStyle`
- `main/app/MotoNav.ino`：NVS 加载 `dialStyle = constrain(pr.getInt("dialstyle", DIAL_CLASSIC), 0, DIAL_COUNT-1)`（越界自动回落，清理测试款后存过 4 也安全）
- BLE：`CommandReceiver.h` `#DIAL,n`、`Notifications.h` ACK
- 白底诊断表盘 `DialWhiteTest.h` 已整体删除（含 HomePage 的 include、switch 分支、两档切换）

### 状态栏与黑块修复（重要排查结论）

黑块问题三层根因，全部是"局部重绘时代"的擦除矩形遗产，全帧重绘架构下必须清除：

1. `src/graphics/StatusWidgets.h` `drawStatus()`：
   - 原有 `fillRect(CX-12,20,24,22,C_BLACK)` 每帧擦除 → 挖掉车速表顶部弧带
   - 现在**函数体完全清空**（调用点保留）：任何状态都不显示。以后要加断开提醒，用"状态变化瞬间闪现 1~2s"方案，不要常驻
2. `src/power/DeviceControlRuntime.h` `controlDrawLock()`：
   - 原来每帧无条件 `TouchLockBadge::erase(CX)`（顶部偏左 CX-53、y=14~35 的 19×22 黑矩形）
   - 改为状态机：锁定时每帧 `draw(CX)`（页面全清会冲掉徽标，必须跟画）；解锁时仅在锁定→解锁切换帧 `erase` 一次
3. `src/pages/dials/DialCommon.h` `arcSpan()`：两端补 `aaDisc` 圆头端帽，消除数字/运动表盘顶部 8° 缺口的径向平切"方形断口"

**排查方法论**（下次遇到"神秘色块"直接复用）：
- 先全局搜 `fillRect`/`erase` 类调用，重点看每帧无条件执行的擦除
- 白底诊断表盘（fillScreen 白 + 分档绘制）是定位利器；纯色档可隔离推屏链路
- 排除完代码后用全白画面排除 AMOLED 烧屏；本项目屏幕无烧屏

### 蓝牙并行与等校时开机（重要链路）

校时链路：`手机连接 → 配对认证 → 圆屏发"U,1" → App verified=true → App 发 #TIME → homeClock.synced()`

三个环节都曾断在开机期间，全部修复：

1. **BLE 初始化提前**：`BLEDevice::init` 到 `startAdvertising` 整块从开机循环之后挪到之前。蓝牙栈独立任务运行，开机动画期间即可连接
2. **消息泵提取**：`loop()` 内联的 rx 队列消化逻辑提取为 `pumpRx()`（含 `#GM` 特殊分支），开机循环与主循环共用 → 开机期间收到的命令立即生效
3. **`sendPendingAck()` 加入开机循环**：认证后 0.3/1.5/4s 发 `U,1`；App 端（`BleLink.swift:759`）收到才 `verified=true` 并立刻发 `#TIME`。不发 `U,1` 校时永远不来
4. **配对码优先**：首次配对时 6 位码要显示在圆屏上（App 提示"等待圆屏上操作"），开机动画必须让位。开机循环内：`pairReq` → `pairOn` → `drawPairScreen()`；完成/超时/断开回到开机动画
5. **动态退出条件**：
   ```cpp
   const uint32_t bootMinMs = 5000, bootMaxMs = 30000;
   if (up >= bootMinMs && (homeClock.synced() || up >= bootMaxMs)) break;
   ```
   最短 5s；等校时完成再进主界面（表盘直接是准时间）；手机没连则 30s 强制进入

### 编译错误修复记录（用户本地报错 → 修复方式）

| 错误 | 修复 |
|---|---|
| `'CY' was not declared` | `HomePage.h` 加 `static const int CY = 233;`（CCY 已存在但 CY 没有） |
| 24 位 RGB 传入 RGB565 参数（多处） | 手工换算，如 `0x24303C→0x2187`、`0x4A1010→0x4882`；新代码一律直接写 RGB565 |
| `const uint16_t*` 传非 const API | `draw16bitRGBBitmap` 库签名缺 const 但实现只读 → `const_cast<uint16_t*>`，数据留在 Flash |
| `'dragging' was not declared`（IncomingCall.h） | `dragging` 定义在 `PageNavigation.h`，但包含顺序在其后 → `extern bool dragging;` 前向声明 |
| `-Wmisleading-indentation`（DeviceInstruments.h:128） | `if(...)...;p.end();` 拆行 |

**新符号检查惯例**：在单编译单元（`app_main.cpp` include `MotoNav.ino`）中，新增函数必须先进 `src/core/FunctionDeclarations.h`（第 8 行就包含），新增变量注意被引用文件的包含顺序。

## 三、当前固件行为（验证通过）

- 开机：黑底车图 + 等待弧 ≥5s；已配对手机直连 → `U,1` → `#TIME` → 满 5s 进表盘且时间正确；首次配对显示配对码页；手机不在 30s 超时进入
- 表盘：四款，首页点按循环 / 设置页点选 / BLE `#DIAL,n`，NVS 持久化（重启保留）
- 顶部：正常连接纯黑无线条；未连接红圈断开图标；无电量显示
- 指针抗锯齿、60fps 扫秒，车速表 270° 弧带完整

## 四、约束与惯例（必须遵守）

1. **助手不执行编译**（用户明确要求）。只做静态检查/预览验证；用户本地 `idf.py -p COM3 flash monitor`，报错贴日志
2. **单编译单元**：`main/app/MotoNav.ino` 被顺序包含，头文件顺序敏感；新增跨文件符号先声明（`FunctionDeclarations.h` / `extern`）
3. **颜色一律 RGB565**（如 `0xF800` 红、`0x07E0` 绿、`0x38E6C1`→需换算）；24 位色直接写会编译错或显示错
4. **每帧全清重绘**是当前架构：不要引入"先擦后画"的局部矩形；常驻图标要跟帧重画
5. **通知链契约**：App `verified` 依赖固件 `U,1`；`sendPendingAck()`/`pumpRx()` 必须在任何阻塞绘制循环（开机、未来可能的启动页）中被调用
6. 临时诊断代码（白底表盘、全白检查段）用完必须彻底删除并全局搜索确认零残留
7. 会话结束把结论追加到 `.workbuddy/memory/YYYY-MM-DD.md`（流水）并定期蒸馏到 `MEMORY.md`

## 五、遗留 / 后续可选

- 断开连接提醒：当前完全不显示；如需要建议"状态变化瞬间闪现"而非常驻
- `BootAnimation::duration()` 已不被开机循环使用，协议侧若废弃 `#BOOT` 可一并清理
- `bootBrand` / 摩托动画代码仍在（`drawBadge` 默认分支），未来可精简
- iOS App 侧无需改动（`BleLink.swift` 的 `verified`/`#TIME` 逻辑本就依赖固件通知）
