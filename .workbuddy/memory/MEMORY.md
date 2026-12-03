# CarDashboard 项目长期记忆

## 项目本质
ESP32-S3 + IDF 5.5.6 + Arduino 兼容层，466×466 圆形 AMOLED，单编译单元（app_main.cpp include MotoNav.ino，头文件顺序敏感）。已从摩托车仪表改造为汽车仪表：十款可切表盘（NVS `dialstyle` 持久化 + BLE `#DIAL` 0~9）、汽车开机图（res/mzd_red.png）。

表盘清单（`src/pages/dials/`）：0 经典 DialClassic、1/2/3 原有款、4 罗马 DialRoman、5 阿拉伯 DialArabic、6 黑盘 DialBlack（4/5/6 共用参数化模板 `DialPocket.h`，Style 结构体 = 数字表/字号/内缩/副秒盘/分钟数字/表壳环/RGB565 调色板/针长针宽/速度窗），7 极简 DialMinimal、8 橙扇 DialBigOrange、9 绿字 DialBigGreen（各自独立源码）。**加新款 = 写一个表盘头 + HomePage switch 一个 case**（设置页已删除，无需注册缩略图）；绘制顺序铁律：盘面→表壳环→刻度→分钟数字→主数字→副秒盘（含秒针，压在时分针之下）→时分针→中心毂。

## 页面系统（T-012 后）
竖向循环 0 主页 → 3 G仪表 → 4 字体展示 → 0（`FixedPageLayout.h` 槽位复用，右侧三纵点不变）。page4 = `src/pages/FontGallery.h`：cn24 中文 12/18/24/30/36px + GFX 内置英文 size 1/2/3/5/6/7，入口 `drawFontGallery()` 声明在 `FunctionDeclarations.h`。**表盘设置页 `DialSettings.h` 已删除**，切表盘只靠主页点按 `dialCycle()` + BLE `#DIAL,n`，不要再加设置页依赖。

## 硬约束
- 助手**不编译**，用户本地 `idf.py -p COM3 flash monitor`，报错贴日志修复。
- 颜色一律 RGB565；写 24 位色会编译错。
- 架构是**每帧全清重绘**（60fps）：禁止"先擦后画"的局部擦除矩形（历史黑块 bug 的根源，共修过 drawStatus 和 TouchLockBadge::erase 两处）。
- 新函数必须进 src/core/FunctionDeclarations.h；跨文件变量用 extern 前向声明（参考 dragging 案例）。
- 临时诊断代码用完彻底删除并全局搜索确认。

## 校时链路（关键契约）
连接 → 配对认证 → 圆屏发"U,1"（sendPendingAck，认证后 0.3/1.5/4s）→ App verified → App 发 #TIME → homeClock.synced()。
任何阻塞绘制循环（开机动画等）必须调用 sendPendingAck() + pumpRx() + 配对页显示（pairOn 时 drawPairScreen），否则校时/配对卡死。

## 开机流程
BLE 初始化在开机动画之前；开机最短 5s，等 homeClock.synced() 后退出，最长 30s 强制。开机画面 = CarBootLogo（326×326 动态居中）+ 旋转等待弧。Duration 常量仅协议兼容保留。

## GPS 遥测（T-009，固件 v7.13 / App v0.15）
速度走 `#v,kmh`（-1=无效，固件同时清 speedAt）；位置走 `#GPS,lat,lon,course,acc`（定点 1e6、WGS84，板子只存内存不显示）。iOS `TelemetryReporter` 1Hz：速度变化 ≥1km/h、位置 ≥5m 立即发，都每 **3s 心跳**（必须 < 固件 5s 超时，否则表盘掉 NO SPEED）；导航期用导航侧 `uiSpeed`/`speed` 同源值补心跳（不要引入第二套数字）。`LocationService` 默认百米精度下 speed 不可用，连屏幕时 `setTelemetryActive(true)` 提到 Best（`allowsBackgroundLocationUpdates` 也开），与 `setPrecise` 取最高精度互不覆盖。**锁屏/后台推送必须走定位回调**（`didUpdateLocations` → `handle(fix)`，后台 force 跳过阈值）；后台 Timer 会被系统挂起，不能只靠 Timer。

## 中文点阵字体工具链（T-011，PLAN-013）
PC `tools/cn_assets.py`（读 cn.conf + 3500+symbols.txt 全量 + HarmonyOS_Sans_SC_Regular.ttf）→ 生成 `main/app/resources/cn_assets.{h,cpp}`（cn24，3732 字，Flash≈1.14MB，纯 4bit 掩码无字节序问题）→ 板端 `src/core/CnFontDefs.h`（纯结构）+ `src/core/CnText.h`（cnText/cnTextCentered，cn 前缀，混合走自有 cnBlend 不复用 blend565 避免重定义）。**加字号** = cn.conf 加一行重跑脚本（每字号 +1.4MB 左右，app0 4.5MB 注意余量）；**改结构** = CnFontDefs.h 与脚本两端同步改。独立 TU 规矩：cn_assets.cpp 只准 include CnFontDefs.h，CnText.h 依赖全局 gfx 只能在单编译单元链用。缺字静默跳过；UTF-8 解码带截断保护。

## 排查方法论
神秘色块：搜每帧无条件执行的 fillRect/erase → 白底诊断表盘分档隔离 → 全白画面排除烧屏。详见 docs/LOG-2026-12-02-car-conversion.md。

## 流程规范（用户要求，所有会话必须遵守）
见工作区根目录 DEV-WORKFLOW.md + TASKS.md 台账。**任务生命周期最高原则（14:25 用户确认）**：每个任务都必须 讨论 → 方案文档落地 → 用户确认 → 实施 → 用户验收 → 标记完成，禁止跳步；状态与验收结论记录在工作区根目录 `TASKS.md`（台账：讨论中/方案确认/实施中/待验收/已完成/已取消），未验收停在"待验收"。A/B 级方案写 docs/plans/PLAN-NNN，C 级台账条目+流水日志一行。每步静态自检（RGB565、前向声明、禁局部擦除、通知链契约）；会话结束流水日志 + LOG 文档 + 蒸馏 MEMORY.md。方案先于代码，改完必记录。
