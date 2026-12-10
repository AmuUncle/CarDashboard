# CarDashboard 项目长期记忆

## 项目本质
ESP32-S3 + IDF 5.5.6 + Arduino 兼容层，466×466 圆形 AMOLED，单编译单元（app_main.cpp include MotoNav.ino，头文件顺序敏感）。已从摩托车仪表改造为汽车仪表：十款可切表盘（NVS `dialstyle` 持久化 + BLE `#DIAL` 0~9）、汽车开机图（res/mzd_red.png）。

表盘清单（`src/pages/dials/`）：0 经典 DialClassic、1/2/3 原有款、4 罗马 DialRoman、5 阿拉伯 DialArabic、6 黑盘 DialBlack（4/5/6 共用参数化模板 `DialPocket.h`，Style 结构体 = 数字表/字号/内缩/副秒盘/分钟数字/表壳环/RGB565 调色板/针长针宽/速度窗），7 极简 DialMinimal、8 橙扇 DialBigOrange、9 绿字 DialBigGreen（各自独立源码）。**加新款 = 写一个表盘头 + HomePage switch 一个 case**（设置页已删除，无需注册缩略图）；绘制顺序铁律：盘面→表壳环→刻度→分钟数字→主数字→副秒盘（含秒针，压在时分针之下）→时分针→中心毂。

## 分区与 Flash（T-017 后，PLAN-019）
32MB QIO 80MHz flash，`partitions_motonav.csv` 由 sdkconfig `PARTITION_TABLE_CUSTOM_FILENAME` 指向。**T-017 改为单 app 无 OTA 无 FAT**：`nvs 0x9000/20K`（**永不移动**，保住 Preferences/BLE 绑定/dialstyle/日志等级）+ `app0 app,factory,0x10000,0x1FE0000`（32640K = **31.875 MiB**）+ `coredump 0x1FF0000/64K`。原表是 arduino-esp32 官方 `large_fat_32MB.csv` 逐字复刻（otadata 8K + app0/app1 各 4.5M + ffat 22.9M），ffat 全工程零调用、app1 空槽，已全部并入 app0。**删 otadata 后 subtype 必须 `factory`**（bootloader 无条件启动；`ota_data_initial.bin @0xe000` 自动不再生成）；**改 CSV 后必须 `idf.py fullclean`**（CMake configure 缓存分区信息，否则残留旧 partition-table.bin/flasher_args.json）。sdkconfig 与业务源码均未改（代码零 OTA/FAT 依赖）。16MB XIP 边界：官方只限制 >16MB 区域做 cache/XIP 映射需开 experimental 的 `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`（未开、别贸然开），当前固件 2.19 MiB 的 XIP 段在 0x10000~0x240000 远在边界内，**分区 size 只是容器上限，声明 31.875 MiB 不影响启动**；真要涨到 >16MB 镜像再评估。资源预算：464×464 RGB565 单张 420.5 KiB 可编进 app0；388×331 动画 24 帧 RGB565 裸存 5.88 MiB、源码形式不可行（39 MB 文本），**已用 256 色 RLE 压到 1.38 MiB 编进 app0（T-018），ffat 已删也不再需要**；镜像 2.19+1.38 = 3.57 MiB，XIP 余量 12.4 MiB。

## 页面系统（T-018 后）
竖向循环 0 主页 → 3 G仪表 → 4 字体展示 → 5 绘制测试1 → 6 绘制测试2 → 7 拟真时钟 → 8 招财犬 → 0 双向闭环（`FixedPageLayout.h` 槽位复用）；**右侧七纵点**（sel 映射 0/3/4/5/6/7/8，`(i-3)*10` 居中）。page7=`src/ui/pages/ClassicWatchPage.h`（PLAN-018，T-016）：黑底拟真腕表（60 刻度+1~12 GFX size5+银白锥形时分针+红扫秒针+cn24 星期/日白底窗），不显示健康数据；时间走 `homeClock.read(ctx.now)`，星期用蔡勒公式（Reading 无 weekday）。page8=`src/ui/pages/DogPage.h`（PLAN-020，T-018）：招财犬 24 帧动画，12fps 循环 + tap 暂停。**动态页必须自行驱动重绘**：主循环静态页只在 `controlWakeFrame` 唤醒帧画，G 仪表靠 `gInstrumentPageTick()`(100ms)、时钟页靠 `classicWatchPageTick()`(16ms)、动画页靠 `dogPageTick()`(83ms) 走 uiPages.draw。**`PageRegistry::MAX_PAGES` 已扩到 10**（T-018 加 page8 时从 8 扩）。横向 2 音乐 ← 0 主页 → 1 天气不变。page4 字体页已 Page 化（T-014），page5/6 为绘制 API 测试页（T-015），page7/8 为独立新增页，全部继承 `ui::Page` + Painter 绘制、setup() 注册、renderPage 的 p==4/5/6/7/8 合并走 `uiPages.draw()`。page5=文字+线条 11 API，page6=图形+图片 17 API（每项带 size1 标注）；**ringBand 的 fillRingBand LUT 半径固定 212~232**，测试用 216~228，别用小区间会画空白。**表盘设置页 `DialSettings.h` 已删除**，切表盘入口 = 主页**原地长按 650ms**（位移<12px）弹选择器 + 左右滑 ≥44px 切换 + 松开轻点确认，或 BLE `#DIAL,n`；原来的"首页轻点 `dialCycle()`"已移除，不要加回设置页依赖。选择器实现要点（PLAN-061，T-084）：缩略图 260×260 不透明黑底缓存 PSRAM，`DIAL_PICKER_PITCH=270`（必须 >266 圆环描边直径，否则双卡同帧动画恒重叠 30px 造成"遮挡残影"）；动画 220ms ease-out 双卡同帧绘制、只改 x 不垂直错位，卡片 y=88~348 在局部刷新带 y=64~426 内。

## 巡航数据源切换（T-044，PLAN-040）
`CRUISE_DEMO` 宏只决定**开机初始状态**（1=进 DEMO 巡航，0=真实），两种模式代码都编译。巡航页（inNav+cruiseOn+page0，无配对/来电/特效/滑屏/休眠）短按 BOOT 切 `cruiseDemoOn`；`bootPoll` 的 `suppressTunnel` 参数吞掉原夜景切换，长按锁定/休眠唤醒/非巡航页短按原样。DEMO 数据每帧 `CruiseDemoSnapshot` 存真实全局量→覆写→画完还原，BLE 真实值不被污染；模式胶囊 DEMO(黄)/REAL(青) 常驻左上，1 秒提示条走 `cruiseModeFeedback`。10fps 置脏与 stale 检测均为运行期判断，新函数声明在 FunctionDeclarations.h。

## UI 框架骨架（T-013，PLAN-015，已验收）
`src/ui/` 三件套，**骨架阶段零行为变更**（只定义类型，无调用点）：
- `Painter.h` → `ui::Painter` 门面（与 `BootAnimation::Painter` namespace 隔离）；API：clear/pixel/text/textCentered/cnText/cnTextCentered/line/dashedLine/circle/disc/aaCircle/ellipse/ringBand/triangle/fillTriangle/rect/fillRect/roundRect/fillRoundRect/pie/pieCaps/polygon/image/bitmap1。T-016 新增 `needle()`/`aaNeedle()` 抗锯齿指针（移植 DialClassic 算法）。GFX 缺的虚线/扇形/多边形自补；AA 复用 aaDisc/fillRingBand，其余走 GFX 原生（选择性抗锯齿）。**坑：`getFramebuffer()` 是 `Arduino_Canvas` 成员，`Arduino_GFX*` 基类没有** —— Painter 内要用全局 `gfx->getFramebuffer()`。
- `Page.h` → `DrawContext{page,detail,preview,now}` + `ui::Page`（draw 纯虚；tick/tap/wantsRedraw/name 默认实现）。preview=true 表示滑屏预渲染、禁副作用，迁移后页面从 ctx.page 读页号而非全局 page。
- `PageRegistry.h` → `ui::PageRegistry` + 全局 `uiPages`（单编译单元内直接定义），add/draw/tap/tick，空槽静默跳过。
- ui 三件套 include 位置（T-014 起）：**HomePage.h 之后、PageNavigation.h 之前**（行 23-25）。此时 gfx(DeviceContext:7)/aaDisc+fillRingBand(ProgressRings:13)/CnFont+cnText(HomePage→FontGallery→CnText.h) 均已就位；CnText.h 靠 FontGallery.h 引入，顺序不能动。页面头 `src/ui/pages/FontGalleryPage.h` 紧跟三件套之后。
- **迁移分期**：批1 字体页（T-014，PLAN-016，已验收）✅样板范式已立→批2 G仪表+音乐→批3 首页+天气→收尾 renderPage/touchPoll 全改走 uiPages。页7 时钟页（T-016）为独立新增页，非主页表盘迁移。
- **Page 迁移范式（照抄字体页）**：一页一文件放 `src/ui/pages/`，class 继承 `ui::Page`，`draw(Painter&,ctx)` 内先 `p.clear()` 再用 Painter API 画，分页点/页号一律读 `ctx.page/ctx.detail`（不读全局 page），末尾定义全局实例；`setup()` 里 `uiPages.add(页号, &实例)` 挂载；`renderPage` 对应分支构造 `DrawContext{page=p,detail,preview=true,now=millis()}` + `ui::Painter`，调 `uiPages.draw()` 后由适配层置 `needFlush=true`（Page 内禁写全局）。迁移时删旧 draw 函数与声明，只留一份实现，不留回退（未注册整页空白易暴露缺陷）。

## 硬约束
- 助手**不编译**（12-03 16:57 用户再次明确「不需要你编译」）：`fullclean`/`build`/`flash`/环境激活一律不碰，只做静态检查与文档；用户本地 `idf.py -p COM3 flash monitor`，报错贴日志修复。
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
PC `tools/cn_assets.py`（读 cn.conf + 3500+symbols.txt 全量 + HarmonyOS_Sans_SC_Regular.ttf）→ 生成 `main/app/resources/cn_assets.{h,cpp}`（cn24，3732 字，Flash≈1.14MB，纯 4bit 掩码无字节序问题）→ 板端 `src/core/CnFontDefs.h`（纯结构）+ `src/core/CnText.h`（cnText/cnTextCentered，cn 前缀，混合走自有 cnBlend 不复用 blend565 避免重定义）。**加字号** = cn.conf 加一行重跑脚本（每字号 +1.4MB 左右；T-017 后 app0 已扩到 31.875 MiB，余量充裕）；**改结构** = CnFontDefs.h 与脚本两端同步改。独立 TU 规矩：cn_assets.cpp 只准 include CnFontDefs.h，CnText.h 依赖全局 gfx 只能在单编译单元链用。缺字静默跳过；UTF-8 解码带截断保护。T-046 起 `CnText.h` 另有 `cnTextWindow()`（带裁剪矩形，供巡航路名胶囊内滚动；`cnText()` 仍按屏幕裁剪、旧行为不变）和 `cnTextCap()`（按完整 UTF-8 码点截到 63 字形 + `…`，避开 64 字形上限与半个字符）。

## 动画素材（T-018，PLAN-020）
PC `tools/dog_frames.py`（读 `解包资源/小财犬/images/img_arr_0000_*.png` 24 帧）→ 合并 alpha bbox 裁切 **373×324** → **alpha 预乘黑底**（rgb×a/255，解码时无需透明判断）→ 24 帧联合 **256 色 median cut**（跨帧调色板一致，防闪烁）→ **RLE（[cnt-1][idx]）** → `resources/dog_frames.{h,cpp}`（1,447,044 B = **1.38 MiB**，cpp 源码 5.45 MB）。板端 `src/core/DogAnim.h`：`ensureBuf()` 惰性 `ps_malloc(373*324*2 = 236 KiB)` 常驻 PSRAM + `decodeFrame()` 含越界钳制；`src/ui/pages/DogPage.h` 12fps（83ms）播放、首次绘制对齐 t0 从第 0 帧起播、tap 暂停并显示 PAUSED、PSRAM 失败降级 NO PSRAM。**RLE 体积与量化粒度强相关**（量化越粗 run 越长）：3-3-2 粗量化 0.85 MiB 但有金色色带；256 色 median cut 1.38 MiB、PSNR 39.16 dB 视觉无损；`--colors` 可回退。**编译代价**：dog_frames.cpp 5.45 MB + cn_assets.cpp 4.67 MB ≈ 10.1 MB 初始化列表，编译变慢、峰值内存 +200~400 MB。素材 24 帧**不是重复周期**（i vs i+12 平均差异 28.1%），别截半。

## 排查方法论
神秘色块：搜每帧无条件执行的 fillRect/erase → 白底诊断表盘分档隔离 → 全白画面排除烧屏。详见 docs/LOG-2026-12-02-car-conversion.md。

## 流程规范（用户要求，所有会话必须遵守）
见工作区根目录 DEV-WORKFLOW.md + TASKS.md 台账。**任务生命周期最高原则（14:25 用户确认）**：每个任务都必须 讨论 → 方案文档落地 → 用户确认 → 实施 → 用户验收 → 标记完成，禁止跳步；状态与验收结论记录在工作区根目录 `TASKS.md`（台账：讨论中/方案确认/实施中/待验收/已完成/已取消），未验收停在"待验收"。A/B 级方案写 docs/plans/PLAN-NNN，C 级台账条目+流水日志一行。每步静态自检（RGB565、前向声明、禁局部擦除、通知链契约）；会话结束流水日志 + LOG 文档 + 蒸馏 MEMORY.md。方案先于代码，改完必记录。
