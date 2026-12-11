# CarDashboard 项目长期记忆

## 项目本质
ESP32-S3 + IDF 5.5.6 + Arduino 兼容层，466×466 圆形 AMOLED，单编译单元（app_main.cpp include MotoNav.ino，头文件顺序敏感）。已从摩托车仪表改为汽车仪表，开机图 res/mzd_red.png。

**表盘编号以 `DeviceContext.h` 的 `enum DialStyleId` 为准**：当前 **0~10 连续 11 款**，`DIAL_COUNT=11`——0经典/1数字/2运动/3速度/4罗马/5阿拉伯/6黑盘/7极简/8渐变速度/9招财犬/10 robot-face表情。旧版 id=10 占位洞（BLE `#DIAL,10`→渐变速度的别名）已由 PLAN-065/T-088 彻底去除，不再兼容：`#DIAL,10` 现在直接切表情盘，`#DIAL,11` 失效。NVS 用 `dialrev=2` 一次性迁移老值（旧 11→10 表情、旧 10→8 渐变速度），`dialStyleSave` 写回 rev=2。
- 旧 `DialSettings.h` 已删除。切表盘入口 = 主页**原地长按 650ms**（位移<12px）弹选择器 + 左右滑 ≥44px + 松开轻点确认，或 BLE `#DIAL,n`；不要再引入设置页/点按 `dialCycle()` 依赖。
- 4/5/6 共用参数化模板 `DialPocket.h`（Style 结构体：数字表/字号/内缩/副秒盘/分钟数字/表壳环/RGB565 调色板/针长针宽/速度窗）；**加新款 = 写一个表盘头 + HomePage switch 一个 case**。绘制顺序铁律：盘面→表壳环→刻度→分钟数字→主数字→副秒盘（含秒针，压在时分针之下）→时分针→中心毂。
- 选择器（PLAN-061/T-084）：缩略图 260×260 不透明黑底缓存 PSRAM，`DIAL_PICKER_PITCH=270`（必须 >266 圆环描边直径，否则双卡同帧动画恒重叠 30px 造成"遮挡残影"）；220ms ease-out 双卡同帧、只改 x 不垂直错位，卡片 y=88~348 在局部刷新带 y=64~426 内。

## robot-face 表情表盘（T-085/062 建，T-087/064 改逻辑，T-088/065 重编号，待验收）
vendored MIT 库 `main/app/libraries/robot_face/`（GitLab **v0.3.1**，23 情绪；registry 0.2.3 只 16 个）。**非预存帧**——`face_render()` 每帧 memset 1024B 页格式缓冲后实时几何画双眼+overlay+嘴，弹簧状态量推进动画；唯一位图是 22 个微型 1bpp 精灵(~1.5KB)。7 个 core .c 以独立 TU 编进 CMake（不取 ssd1306 适配器避免 esp_lcd 依赖）。核心在 `HomePage.h`（不在 dials/）：`roboFaceShuffle/randomWait/Enter/Blit3x/Tick`，静态 face_t×2 + 1024B fb + 22B 洗牌表，无 PSRAM。
- **关键**：库帧缓冲是 SSD1306 **页格式** `fb[(y>>3)*128+x]` bit(y&7)，与 GFX 横向位序正交，必须自己解包——只画亮像素→`fillRect(3×3)`，x0=41/y0=137（3×=384×192 居中），颜色 0xF7FF；30fps(33ms)限帧。
- **显示逻辑（PLAN-064）**：两态插播——`FACE_EMO_NEUTRAL` 常驻待机，随机等 10~60s（`roboFaceRandomWait()`）→ 插播一个非 neutral 表情（洗牌值 1..22 不重复、一轮重洗）固定 8s（`ROBO_INSERT_MS`）→ 回 neutral 重抽等待；标记 `roboFaceInserting`。原「23种每10s硬切」已废弃。`dialStyleSet` 切入时 `roboFaceReady=false` 触发重新 Enter。缩略图用独立 static face 固定 HAPPY，不污染主表情。未编译，待用户本地 flash 验收。

## Robot Face 闲时屏保（PLAN-066/T-089，已实施待验收）
非巡航/导航/无人为操作（含 app 改表盘）时，闲时 60~90s 随机弹出黑底+随机表情 10~30s，人为或到时立即回原界面。核心：**复用 `idlePowerOffTimer.since`（DeviceContext.h:166）作"最后人为活动"信号**——触摸/BOOT键/电源键/配对/来电/拖拽/滑动都维护它，BLE 心跳 `P`/遥测 `#v#GPS` 不重置；app 改表盘靠 `dialStyleSet` 加 `screenSaverKick()` 覆盖（板端+BLE 两条路径）。新增 `src/power/ScreenSaver.h`（独立 face_t+1024B fb 静态无 PSRAM，复用 roboFaceBlit3x），MotoNav.ino 四处接线，FunctionDeclarations.h 三声明。退出用 redrawPending 强制重画原表盘（防渐变速度盘去抖留黑）。**坑：ScreenSaver.h 必须 include 在 PageNavigation.h 之后（非 HomePage.h 之后）**——函数体引用的 pairOn/callOn/fxOn/dragging 都在 :34~39 才定义；screenSaverKick 靠 FunctionDeclarations.h(:10) 声明提前可见。状态机两态 IDLE/SHOW，闲时阈值/显示时长变量集中文件顶部便于将来 app 配。详见 docs/plans/PLAN-066。

## 自动关机与屏保闲时基准（PLAN-068/T-091、PLAN-067/T-090，待验收）
`IdlePowerOff.h` 已参数化：`idlePowerOffDue(...,limitMs)`，`0=永不`且**不重置 since**（保住屏保/休眠基准），固定 5min 宏已删。全局 `autoPowerOffSec`（NVS `autopoweroff`，档位 0/300/900/1800/3600/10800s，默认 0）经 BLE `#AUTOFF,n` / `#AUTOFF?`、ACK `AUTOFF,n` 控制，固件 NVS 权威；蓝牙认证连接期间永不关机，断连重置计时，仅电池供电才可能关机，外接直供不自动休眠但屏保照常。屏保另用 `screenSaverLastExitAt`（取上次退出与人为活动 since 较晚者）作闲时基准，退出后不再立刻重触发，**不碰 `idlePowerOffTimer.since`**。详见 PLAN-068/067 与 LOG-2026-12-11-auto-poweroff-and-screensaver.md。

## 分区与 Flash（T-017，PLAN-019）
32MB QIO 80MHz flash，`partitions_motonav.csv` 由 sdkconfig `PARTITION_TABLE_CUSTOM_FILENAME` 指向。单 app 无 OTA 无 FAT：`nvs 0x9000/20K`（**永不移动**，保住 Preferences/BLE 绑定/dialstyle/日志等级）+ `app0 app,factory,0x10000,0x1FE0000`（31.875 MiB）+ `coredump 0x1FF0000/64K`。删 otadata 后 subtype 必须 `factory`；**改 CSV 后必须 `idf.py fullclean`**（CMake 缓存分区信息）。16MB XIP 边界：分区 size 只是容器上限，声明 31.875 MiB 不影响启动；镜像涨到 >16MB 才需评估 experimental 的 `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`（未开、别贸然开）。资源：464×464 RGB565 单张 420.5 KiB；招财犬 24 帧 RLE 1.38 MiB（T-018）；镜像 3.57 MiB，XIP 余量 12.4 MiB。

## 页面系统（T-018 后）
竖向循环 0 主页 → 3 G仪表 → 4 字体 → 5/6 绘制测试 → 7 拟真时钟 → 8 招财犬 → 0 闭环（`FixedPageLayout.h`），右侧七纵点。横向 2 音乐 ← 0 主页 → 1 天气。**动态页必须自行驱动重绘**：静态页只在 `controlWakeFrame` 画，G仪表 `gInstrumentPageTick()`(100ms)、时钟 `classicWatchPageTick()`(16ms)、动画 `dogPageTick()`(83ms)。`PageRegistry::MAX_PAGES=10`。page4 字体页已 Page 化（T-014），page5=文字+线条 11 API、page6=图形+图片 17 API；**ringBand 的 fillRingBand LUT 半径固定 212~232**，测试用 216~228，别用小区间会画空白。page7=`src/ui/pages/ClassicWatchPage.h`（黑底拟真腕表，蔡勒公式算星期，不显示健康数据）；page8=`src/ui/pages/DogPage.h`（24帧12fps+tap暂停）。全部继承 `ui::Page`+Painter、setup() 注册、renderPage 的 p==4/5/6/7/8 走 `uiPages.draw()`。

## 巡航数据源切换（T-044，PLAN-040）
`CRUISE_DEMO` 宏只决定**开机初始状态**，两种模式都编译。巡航页短按 BOOT 切 `cruiseDemoOn`；`bootPoll` 的 `suppressTunnel` 吞掉夜景切换。DEMO 数据每帧 `CruiseDemoSnapshot` 存真实量→覆写→画完还原，BLE 真实值不污染；模式胶囊 DEMO(黄)/REAL(青) 常驻左上。新函数声明在 FunctionDeclarations.h。

## 板端主动退出巡航（T-093 / PLAN-070，已实施待验收；替代 T-092/PLAN-069 长按方案）
巡航是双份状态（板子 `cruiseOn`/`inNav` + App `cruising`）；完整退出只能走 `resetNavState()`，`#z,0` 只清 cruiseOn 不清 inNav/不回首页会卡半巡航态。**当前入口 = 巡航页短按 BOOT 弹确认框**（长按 3s 方案已废弃删除）：`DeviceControlRuntime.controlBootTick` 用 `onCruise=cruiseOn&&page==0&&!asleep&&!locked` 判 event1→toggle `cruiseExitConfirm`+记 `cruiseExitConfirmAt`；`bootPoll` 加 `allowTunnel` 参数（巡航页传 false 跳过夜景翻转，其余页短按仍切夜景）。全局量 `cruiseExitConfirm/cruiseExitConfirmAt/CE_CONFIRM_TIMEOUT=10000`（DeviceContext）。**弹层几何抽成共用宏**（DeviceContext）：`CE_CARD_X0/Y0/W/H`、`CE_BTN_X0/Y0/W/H`——绘制(NavigationPage `drawCruiseExitDialog`)与命中(IncomingCall 松手分支)**引用同一组**，调位置只改宏一处，杜绝两处不同步；当前用户调位后按钮顶 CE_BTN_Y0=CY+54(底 CY+110)、卡片 CE_CARD_Y0=CY-96 高 232(底 CY+136)。弹层**只有一个大确认按钮**，取消三途径：再按 BOOT/10s 超时(drawCruiseDashboard 帧首检测)/点卡片外遮罩；`controlCancelGestures`(来电/锁屏/唤醒)直接清弹层。确认命中在 IncomingCall 松手分支（无取消按钮），`drawCruiseExitDialog`(NavigationPage) 画全屏 blend565 黑罩+卡片+大按钮，帧尾叠加。`cruiseExit()`/`resetNavState()`+发 `T,CE`→App `case "CE"`→`cruiseEndedByDevice()` 幂等收尾（iOS 零改动、不回发 C）。
**坑**：①`dimRect` 的 r=0 圆角算法画不了实心矩形→遮罩改全屏逐像素 `blend565(C_BLACK,px,96)`；②清弹层放 `resetNavState()` 内统一 App 发 C 与板端确认两条路径；③`onCruise` 排除 locked，锁屏态短按 BOOT 保留夜景语义；④按钮绘制坐标与命中坐标严格一致；⑤**烧录后反馈点确认没反应**：初版命中直接用原始 touchX0/Y0 比画布 CX±105/CY+34~90，屏幕 X/Y 双向翻转(`TOUCH_FLIP_X/Y=1`)导致原始 y≈171、按钮画在画布 y≈267~323 永远命不中→修复为命中前按 `antiBurnTouchCompensate`+`touchVectorToCanvas` 转画布坐标（同 musicButtonAt）。旧长按三符号（cruiseExitHold/cruiseExitFired/drawCruiseExitProgress）已全删。详见 PLAN-070 / LOG-2026-12-11-cruise-exit-from-device.md。

**通用铁律（触摸坐标）**：板端任何**绝对坐标点击命中**（按钮/图标/热区）都不能直接拿 `touchX0/touchY0` 原始触摸坐标比画布坐标（CX/CY），必须先 `antiBurnTouchCompensate(x,y)` + `float dx=x-CX,dy=y-CX; touchVectorToCanvas(dx,dy); x=CX+dx;y=CX+dy;` 转成画布坐标（照抄 musicButtonAt/gInstrumentTap）；只有**位移量判定**（滑动阈值、长按 still 的 abs 差）可用原始坐标绝对值（翻转不影响 abs）。此前长按方案无坐标判定故没暴露，确认框引入坐标命中才踩坑。

## UI 框架骨架（T-013/PLAN-015，已验收）
`src/ui/` 三件套，骨架零行为变更：`Painter.h`（`ui::Painter` 门面，与 `BootAnimation::Painter` 隔离；API 含 clear/text/cnText/line/circle/ringBand/polygon/image/bitmap1 等，T-016 加 `needle()/aaNeedle()`）；`Page.h`（`DrawContext{page,detail,preview,now}` + `ui::Page`，preview=true 禁副作用）；`PageRegistry.h`（`uiPages`，add/draw/tap/tick）。**坑：`getFramebuffer()` 是 `Arduino_Canvas` 成员，`Arduino_GFX*` 基类没有**——用全局 `gfx->getFramebuffer()`。include 位置：HomePage.h 之后、PageNavigation.h 之前（CnText.h 靠 FontGallery.h 引入，顺序不能动）。**Page 迁移范式**：一页一文件放 `src/ui/pages/`，继承 `ui::Page`，draw 内先 `p.clear()`，页号读 ctx 不读全局 page，setup() 里 `uiPages.add()`，renderPage 分支构造 DrawContext 调 draw 后由适配层置 needFlush（Page 内禁写全局）；迁移时删旧函数不留回退。分页点从 cp5 字体页样板照抄。

## 硬约束
- 助手**不编译**（用户多次明确）：`fullclean`/`build`/`flash`/环境激活一律不碰，只静态检查与文档；用户本地 `idf.py -p COM3 flash monitor`，报错贴日志修复。
- 颜色一律 RGB565（写 24 位色编译错）。
- **每帧全清重绘**（60fps）：禁止"先擦后画"局部擦除矩形（历史黑块 bug 根源，修过 drawStatus 和 TouchLockBadge::erase）。
- 新函数必须进 `src/core/FunctionDeclarations.h`；跨文件变量用 extern 前向声明。临时诊断代码用完彻底删除并全局搜索确认。

## 校时链路（关键契约）
连接 → 配对认证 → 圆屏发"U,1"（sendPendingAck，认证后 0.3/1.5/4s）→ App verified → App 发 #TIME → homeClock.synced()。任何阻塞绘制循环（开机动画等）必须调用 sendPendingAck()+pumpRx()+配对页显示，否则校时/配对卡死。

## 开机流程
BLE 初始化在开机动画前；开机最短 5s，等 homeClock.synced() 后退出，最长 30s 强制。开机画面 = CarBootLogo（326×326 动态居中）+ 旋转等待弧。Duration 常量仅协议兼容保留。

## GPS 遥测（T-009，固件 v7.13 / App v0.15）
速度 `#v,kmh`（-1=无效，固件清 speedAt）；位置 `#GPS,lat,lon,course,acc`（定点 1e6、WGS84，只存内存不显示）。iOS `TelemetryReporter` 1Hz：速度变≥1km/h、位置≥5m 立即发，都每 **3s 心跳**（<固件 5s 超时）；导航期用导航侧 `uiSpeed` 同源补心跳。`LocationService` 连屏时 `setTelemetryActive(true)` 提 Best 精度（与 setPrecise 互不覆盖）。**锁屏/后台推送必须走定位回调**（`didUpdateLocations`→`handle(fix)`，后台 force 跳阈值）；后台 Timer 会被挂起不能只靠 Timer。

## iOS 长按车速模拟（T-086/PLAN-063，待验收）
巡航页长按模拟按钮，与 T-074「开始模拟巡航」互斥。`SpeedSimulator.swift` 单例状态机 idle/accel/coast，0.05s tick，按住约 3s 加速到 200km/h、松手 8s 回 0，只发去重 `#v`；闸门 `NaviBridge.speedSimActive` 在 `TelemetryReporter.evaluate/sendInvalid` 切断真实遥测，归零后 `finishSpeedSim()` 开闸门+`lastSpeedMsg=""`+`forceTick()`；进后台自动收尾（强持有 `bgObserver`）。**SwiftUI 坑**：持续按住不能用 `onLongPressGesture`（按够触发一次，perform 后 pressing 即 false）；正解 UIKit `UILongPressGestureRecognizer` 经 `SpeedSimGestureHost: UIViewRepresentable` 挂 overlay，minimumPressDuration=0.12 + cancelsTouchesInView=false + 允许共存。新增 .swift 手动登记 pbxproj 四处。

## 中文点阵字体工具链（T-011/PLAN-013）
`tools/cn_assets.py`（读 cn.conf + 3500+symbols.txt + HarmonyOS_Sans_SC_Regular.ttf）→ `resources/cn_assets.{h,cpp}`（cn24，3732 字，Flash≈1.14MB，4bit 掩码）→ 板端 `src/core/CnFontDefs.h`（纯结构）+ `src/core/CnText.h`（cnText/cnTextCentered，自有 cnBlend）。加字号 = cn.conf 加行重跑（每字号 +1.4MB）；改结构 = 两端同步改。cn_assets.cpp 只准 include CnFontDefs.h。T-046 起另有 `cnTextWindow()`（带裁剪，供巡航路名滚动）和 `cnTextCap()`（截到 63 码点+`…`，避开 64 上限）。

## 动画素材（T-018/PLAN-020）
`tools/dog_frames.py`（24 帧 PNG）→ alpha bbox 裁切 373×324 → alpha 预乘黑底 → 24 帧联合 256 色 median cut → RLE → `resources/dog_frames.{h,cpp}`（1.38 MiB，cpp 源码 5.45 MB）。`src/core/DogAnim.h` 惰性 `ps_malloc(236 KiB)` 常驻 PSRAM + decodeFrame 钳制；DogPage 12fps + tap 暂停。**RLE 体积与量化粒度强相关**（粗量化 0.85 MiB 有色带；256 色 1.38 MiB PSNR 39.16dB 无损）。编译代价：dog_frames.cpp+cn_assets.cpp ≈10.1 MB，峰值内存 +200~400MB。24 帧非重复周期（i vs i+12 差 28.1%），别截半。

## 排查方法论
神秘色块：搜每帧无条件执行的 fillRect/erase → 白底诊断表盘分档隔离 → 全白画面排除烧屏。详见 docs/LOG-2026-12-02-car-conversion.md。

## 流程规范（用户要求，所有会话必须遵守）
见工作区根目录 DEV-WORKFLOW.md + TASKS.md 台账。**任务生命周期最高原则**：每个任务 讨论 → 方案文档落地 → 用户确认 → 实施 → 用户验收 → 标记完成，禁止跳步；状态记在根目录 `TASKS.md`（讨论中/方案确认/实施中/待验收/已完成/已取消），未验收停在"待验收"。A/B 级方案写 docs/plans/PLAN-NNN，C 级台账条目+流水日志一行。每步静态自检（RGB565、前向声明、禁局部擦除、通知链契约）；会话结束流水日志 + LOG 文档 + 蒸馏 MEMORY.md。方案先于代码，改完必记录。
