# CarDashboard 项目长期记忆

## 本质与硬约束
ESP32-S3 + IDF 5.5.6 + Arduino 兼容层，466×466 圆形 AMOLED；单编译单元（app_main.cpp include MotoNav.ino，**头文件顺序敏感**）；已从摩托车仪表改汽车仪表，开机图 res/mzd_red.png。
- 助手**不编译/不烧录**（用户明令）：fullclean/build/flash/环境激活一律不碰，只静态检查+文档；用户本地 `idf.py -p COM3 flash monitor`，报错贴日志。
- 助手**不再自动 git 提交**（2026-12-15 用户明令）：改完代码只留工作区改动，由用户自行决定何时提交；不要再主动 `git add`/`git commit`。
- 颜色一律 RGB565（24 位色编译错）；**每帧全清重绘**（60fps），禁"先擦后画"局部擦除（历史黑块根因）。
- 新函数进 `src/core/FunctionDeclarations.h`；跨文件量 `extern`；临时诊断代码用完全网搜索删除。
- **诊断日志铁律**：本项目 app 阶段 `ESP_LOGI(TAG,...)`（esp-sr 组件等）**不显示**，只有项目自己的 `LOGI`=Serial.printf（`[I][xxx]`）可见；bootloader 的 `I (xxx) boot:` 能显示是另一 logger 上下文。加诊断打点一律用 `Serial.printf` 或 `esp_rom_printf`（`esp_rom_sys.h`，ROM 同步直写、重启前必刷出），**不要用 ESP_LOGI**，否则等于没打。
- 校时链路：连接→配对认证→圆屏发 `U,1`（sendPendingAck 0.3/1.5/4s）→App verified→`#TIME`→`homeClock.synced()`。阻塞绘制循环必须调 sendPendingAck()+pumpRx()+配对显示。
- 开机：BLE 先初始化；最短 5s、等校时、最长 30s；CarBootLogo 326×326 + 旋转弧。
- **触摸坐标铁律**：绝对坐标命中（按钮/热区）必须 `antiBurnTouchCompensate(x,y)` + `dx=x-CX,dy=y-CX; touchVectorToCanvas(dx,dy); x=CX+dx;y=CX+dy`（照抄 musicButtonAt）；只有位移量判定（滑动阈值、长按 abs 差）可用原始坐标。TOUCH_FLIP_X/Y=1 会导致原始 y≈171 而按钮画在 y≈267 永远命不中。
- 流程：讨论→方案文档→用户确认→实施→用户验收→标记完成，状态记根目录 TASKS.md；A/B 级写 docs/plans/PLAN-NNN。每会话流水日志+LOG+蒸馏记忆。
- **字体铁律（2026-12-17 用户明令，"死规矩"）**：后续所有屏幕文字一律用 `cn24`（`cnText` / `cnTextCentered` / `cnTextVisualCenter` / `cnTextWindow`），**禁止**另起字体、点阵、系统字体或 ASCII 6×8 默认字体（如 `printCentered()`）；只有用户在当轮**明确要求**用别的（例如已指定的 spd80 七段车速数字、纯图形/图标）才例外。缺字一律改 `tools/cn.conf` 补字后重跑 `cn_assets.py`，不许靠换字体绕过。
- **应用中心导航手势铁律（2026-12-17 用户定稿）**：主页(page0)**上滑**→应用中心(page4)；应用中心**下滑**→主页（右滑出口已移除，page4 右滑无响应）；点按图标→对应 app 页；app 页（page5 资源监控 / page6 行车电脑 / page7 驾驶动态 / page8 答案之书）统一**右滑**→应用中心；第 5~9 格占位点击无响应（未实现）。实现在 `FixedPageLayout::move`：垂直分支 `page0&&sign<0→4`、`page4&&sign>0→0`（放 `#endif` 后与 G 页开关无关）；水平分支 `(page5||page6||page7||page8)&&sign>0→4`。新增页面/手势不得破坏这套方向约定。
- **App 文档维护铁律（2026-12-17 用户明令）**：`MotoNav-1.75C-IDF/docs/APPS-应用功能清单.md` 是应用功能权威清单。后续每新增一个 app、或修改任一 app 的功能/交互/文案/数据源，必须同步更新该文档（总览表 + 逐项说明 + 变更记录），不得遗漏；涉及导航方向还要同步上面这条铁律。

## 表盘
编号以 `DeviceContext.h:enum DialStyleId` 为准：**0~13 共 14 款**，DIAL_COUNT=14（0经典/1数字/2运动/3速度/4罗马/5阿拉伯/6黑盘/7极简/8渐变速度/9招财犬/10 robot-face/11 halo 光环速度盘/12 summer/13 驾驶员表盘）。旧 id=10 别名已废：`#DIAL,10`=表情盘；`#DIAL,11` 现为 Halo（早期"失效"结论已作废）；NVS `dialrev=2` 一次性迁移（旧11→10、旧10→8）。
- **Halo 表盘（T-128/PLAN-081，2026-12-15 用户烧录验收通过，commit 42a80a1）**：只保留车速数字+km/h+光环+指针+红弧+底部校时时间；姿态/挡位/电量/续航/双核不进固件。底板 PC 离线烘焙成 `resources/halo_plate.cpp`（848KiB rodata，独立 TU，tools/halo_bake 重烘焙用 ziglang），`DialHalo.h` 固定相机 retained 逐行合成、运行时零 3D。光带颜色随车速变（40橙/120粉紫/240橙红），源 `hues[]` 在 `halo_tables.inc`。**坑**：Halo 自驱分支若提前 return，必须自己调 `homeClock.format()` 并用 `homeClock.minuteKey()` 作脏判断，否则底部时间永远卡 `--:--`（切盘才好的根因）；未校时 format 写字面量 `--:--` 非空串，占位判断用 strcmp 而非 `[0]!=0`。
- 切表盘入口 = 主页原地长按 650ms（位移<12px）弹选择器 + 左右滑≥44px + 轻点确认，或 BLE `#DIAL,n`；不要恢复设置页/`dialCycle()` 依赖。
- 4/5/6 共用 `DialPocket.h` 参数化模板（Style 结构体）；加新款 = 一个表盘头 + HomePage 一个 case。绘制序：盘面→表壳环→刻度→分钟数字→主数字→副秒盘→时分针→中心毂。
- 选择器（PLAN-061/T-084）：260×260 不透明黑底缩略图缓存 PSRAM，`DIAL_PICKER_PITCH=270`（必须>266 描边直径否则重叠残影）；220ms ease-out 只改 x；卡片 y=88~348 在刷新带 y=64~426 内。

## robot-face 表情盘与屏保（待验收）
- 表情盘 `main/app/libraries/robot_face/`（MIT v0.3.1，23 情绪），每帧 `face_render()` 实时画，22 个 1bpp 精灵共 1.5KB；7 个 .c 独立 TU 编进 CMake，不用 ssd1306 适配器。核心在 `HomePage.h`：`roboFaceShuffle/randomWait/Enter/Blit3x/Tick`，静态 face_t×2+1024B fb，无 PSRAM。**fb 是 SSD1306 页格式** `fb[(y>>3)*128+x]` bit(y&7)，自己解包只画亮点→fillRect(3×3)，x0=41/y0=137，色 0xF7FF，30fps。逻辑：NEUTRAL 常驻→随机 10~60s→插播非 neutral 表情 8s→回 neutral；缩略图独立 face 固定 HAPPY。
- 闲时屏保 `src/power/ScreenSaver.h`（PLAN-066/T-089）：复用 `idlePowerOffTimer.since` 作最后人为活动基准（心跳 `P`/遥测不重置；app 改表盘靠 `dialStyleSet` 调 `screenSaverKick()`）；闲 60~90s 弹黑底随机表情 10~30s，人为即退；退出用 redrawPending 强重画。**坑：ScreenSaver.h 必须 include 在 PageNavigation.h 之后**（引用的 pairOn/callOn/fxOn/dragging 在 :34~39 才定义）。基准另用 `screenSaverLastExitAt`（取退出与人为活动较晚者），不碰 idlePowerOffTimer.since。
- 自动关机（PLAN-068/T-091）：`idlePowerOffDue(...,limitMs)`，0=永不且不重置 since；`autoPowerOffSec`（NVS `autopoweroff`，0/300/900/1800/3600/10800s，默认0），BLE `#AUTOFF,n`/`#AUTOFF?`、ACK `AUTOFF,n`；认证连接期间永不关机，仅电池供电才可能关机，外接直供不自动休眠但屏保照常。

## 分区与 Flash（T-017/PLAN-019）
32MB QIO 80MHz；`partitions_motonav.csv` 由 sdkconfig 指向。单 app 无 OTA：**nvs 0x9000/20K 永不移动**，app0 factory，coredump。**改 CSV 必 `idf.py fullclean`**。16MB XIP：镜像或需 mmap 的分区任一超 16MB 都要评估 experimental `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH`（当前未开，见下方 mmap 铁律）。资源：464×464 RGB565 单张 420.5KiB；招财犬 24 帧 RLE 1.38MiB；镜像 3.57MiB。
- 语音集成后（PLAN-077 原案 + PLAN-078 勘误）：app0 `0x10000,0xBF0000`，model 固定 `0xC00000,0x380000`（尾 `0xF80000`），userbg/coredump/dogres 显式 `0x1E70000/0x1F70000/0x1F80000`；`0xF80000~0x1E70000` 留空。nvs 与三个数据分区偏移均未变。换模型必全量 `flash`（不能 app-flash）。
- **24 位 mmap 铁律**：`CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开时，任何需 `esp_partition_mmap` 的分区必须整体 <`0x1000000`（16MB）——IDF `flash_mmap.c:268-271` 超界返回 `ESP_ERR_INVALID_ARG`，esp-sr `srmodel_mmap_init` 用 `ESP_ERROR_CHECK` 直接 abort。旧结论「只有镜像 >16MB 才需评估」是错的（T-104/PLAN-078）。

## 页面系统（T-018 后）
竖向循环 0主页→3 G仪表→4字体→5/6绘制测试→7拟真时钟→8招财犬→0；横向 2音乐←0→1天气。`FixedPageLayout.h` 右侧七纵点。动态页自驱重绘：`gInstrumentPageTick()`(100ms)/`classicWatchPageTick()`(16ms)/`dogPageTick()`(83ms)，静态页只在 controlWakeFrame 画。`PageRegistry::MAX_PAGES=10`。Page 迁移：一页一文件 `src/ui/pages/`，继承 `ui::Page`+Painter，draw 先 `p.clear()`，页号读 ctx 不读全局，setup() 注册；Page 内禁写全局。`ringBand` fillRingBand LUT 固定半径 212~232，测试用 216~228。
- **UI 骨架**（T-013/PLAN-015 已验收）：`Painter.h`/`Page.h`/`PageRegistry.h`；`getFramebuffer()` 是 Arduino_Canvas 成员，用全局 `gfx->getFramebuffer()`；include 在 HomePage.h 之后、PageNavigation.h 之前（CnText.h 靠 FontGallery.h 引入）。

## 巡航
- T-044：`CRUISE_DEMO` 只决定开机初始态，两模式都编译；巡航页短按 BOOT 切 `cruiseDemoOn`，`bootPoll` 的 suppressTunnel 吞夜景切换；DEMO 数据每帧快照→覆写→还原，BLE 真值不污染；DEMO(黄)/REAL(青) 胶囊常驻左上。
- 主动退出（T-093/PLAN-070 已实施待验收）：入口=巡航页短按 BOOT 弹确认框（长按方案已废）。`onCruise=cruiseOn&&page==0&&!asleep&&!locked`，toggle `cruiseExitConfirm`+记时；`bootPoll(allowTunnel)` 巡航页传 false。几何共用宏 `CE_CARD_*`/`CE_BTN_*`（绘制与命中同引用）；只有一个大确认按钮，取消=再按 BOOT/10s 超时/点遮罩外，`controlCancelGestures` 直接清。确认命中在 IncomingCall 松手分支，必须按上面的触摸坐标铁律转画布坐标；遮罩用逐像素 `blend565(C_BLACK,px,96)`（dimRect r=0 画不了实心）。`cruiseExit()`/`resetNavState()`+`T,CE`→App `cruiseEndedByDevice()` 幂等收尾，iOS 零改动。

## 离线语音（PLAN-077/T-103，已实施待验收）
vendor VoiceProbe 的 WakeNet9+MultiNet7 到 `MotoNav-1.75C-IDF/components/`（5 组件 45MB；esp-sr 272→39MB，只留 esp32s3 lib + `wn9_nihaoxiaoxin_tts`/`mn7_cn`/`fst`）。**目录名保留 `espressif__` 前缀**（CMake 按注册名找库），`idf_component.yml`→`.yml.vendored` 防联网覆盖。
- 核真相：主项目 IDF 原生入口**无 Arduino loopTask**，UI/flush/helper/NimBLE 全 core0，core1 空闲；语音 feed/fetch 钉 core1（`SR_CORE=1`/`afe_perferred_core=1`/prio5），跨核只经 `xQueueSend`→core0 帧首 `xQueueReceive`，不直接写业务全局量。
- 用户三决策：AEC 关闭接受（`"MN"`，放音乐唤醒率下降只摸底）；命令**不驱动业务**，顶部胶囊显示 3 秒；掉帧闸门同意（阶段一掉帧即停）。
- 新增 `main/app/src/voice/`：`sr_engine.c`（去 stats.h）、`audio_hw.c`（脱离 BSP，复用 `Wire.busHandle()` I2C0 + 自建 duplex I2S 直驱 ES7210 16k/24dB）、`voice_i2c_bridge.cpp/.h`、`voice_ui.h`（队列+voiceCmd+胶囊，24位色转RGB565）。MotoNav.ino：setup 开机动画后 `voiceUiInit()`、loop 帧首 `voiceUiTick()`、drawSysMenu 前 `drawVoiceCapsule()`（抑制屏保/锁屏/系统菜单）。无 BLE、App 零改动。Kconfig `main/Kconfig.projbuild` 的 VP_* 四符号。字库补「鑫」3732→3733。详见 PLAN-077 / LOG-2026-12-14-voice-integration.md。

## 字体与 GPS / iOS
- `tools/cn_assets.py`（cn.conf + 3500+symbols.txt + HarmonyOS Sans SC）→ `resources/cn_assets.{h,cpp}`（cn24，3733 字，4bit 掩码，≈1.14MB）+ `src/core/CnFontDefs.h` + `CnText.h`（cnText/cnTextCentered/cnTextWindow/cnTextCap）。cn_assets.cpp 只准 include CnFontDefs.h；加字改 cn.conf 重跑（临时 venv numpy+Pillow 用完删）。
- GPS（T-009，固件 v7.13/App v0.15）：`#v,kmh`（-1 无效）、`#GPS,lat,lon,course,acc` 定点1e6；iOS TelemetryReporter 1Hz，变化即发+3s 心跳，锁屏/后台靠定位回调 `didUpdateLocations` 推送。
- iOS 长按车速模拟（T-086/PLAN-063 待验收）：SpeedSimulator 状态机 idle/accel/coast，0.05s tick，按住 3s→200km/h、松手 8s→0；`NaviBridge.speedSimActive` 闸门切真实遥测。SwiftUI 持续按住必须用 UIKit `UILongPressGestureRecognizer` + `SpeedSimGestureHost: UIViewRepresentable`（minimumPressDuration=0.12、cancelsTouchesInView=false）。

## HYC 目录（figOS 移植固件）
- HYC = 把 MotoNav 表盘/巡航/BLE/天气移植到 figOS 上，32MB 波浪屏板；助手同样**不编译不烧录不提交**，静态检查+文档为主。表盘为 18 项（4 原有 + mn0~mn13），mn3/mn8 隐藏占位；docs/移植记录/计划/ 下按 PLAN-NNN 管理，状态记计划总表.md。
- PLAN-017（2026-12-18 实施待验收）：mn1/mn2/mn4/mn5/mn6/mn7 六款按 MotoNav 1:1 重画，只改 `components/figos/sys/face.c`；不新增点阵字体（用现有 `FIG_TYPE_*` + tracking 补宽）；修 `mn_pocket` 传参 bug。
- PLAN-018（2026-12-19 实施待验收）：**assets_0/assets_1 分区已删**，3.34MiB `dial_bank.bin` 由 `EMBED_FILES` 嵌进 app（CrowPanel 16MB 板不嵌、保持占位）；`ota_0/ota_1` 各 10 MiB；`fig_dial_art.c` 非 HOST/非 CrowPanel 从 `_binary_dial_bank_bin_start/end` 读，HOST/CrowPanel 回退 `assets_1`；flashbench 停用。改分区表后用户必须 `idf.py fullclean`。用户背景上传仍编译掉，重启用需恢复 `assets_0`。
- PLAN-019（2026-12-21 已实施待验收，分支 `hyc-voice`）：把 MotoNav 离线语音（WakeNet9「你好小鑫」+MultiNet7）移植到 figOS。vendor 三组件（`espressif__esp-sr`/`esp-dsp`/`dl_fft`，保留前缀、yml 改 `.vendored`）；`storage` 尾部压 3.5MiB 出 `model 0x1a80000/0x380000`（其余分区零漂移）；`main/Kconfig.projbuild` 四 VP_* 符号；`audio.c` 加常开语音流（`audio__voice_stream/read/channels`，语音优先、录音拒绝）；`sys/voice.c/h` 单 TU（词表 9 条、feed/fetch 钉 core1 prio5 跨核队列、core0 帧首出队、胶囊 3s、OS 级业务驱动不碰 BLE）；`os.c` 四处接入；字体补「鑫」U+946B 重烘焙。**坑**：`voice.c` 的 `emit()` 曾引用尚未声明的 `s_cb`/`s_cb_ctx` 导致编译错，已把声明前移；静态回调封装函数要先声明后使用。HOST/CrowPanel 下 voice 整体空实现、板级 CMake 不加 esp-sr 依赖。编译由用户本地 `idf.py`（改过分区表，需 fullclean）。**编译/实机排错（2026-12-21）**：① `emit()` 引用未声明的 `s_cb`/`s_cb_ctx` → 声明前移；② `fig__lock_now` 隐式声明 → 补局部 `extern`（私有符号不进 figos.h，同 qs.c/power.c）；③ `voice.c` 开头 `#if` 缺 `#endif` → 末尾补；④ 实机首跑 `esp_srmodel_init` abort：`flash_mmap: 0x01a80000 out of range for 24bit`——**曾误判"HYC 已开 32 位地址天然免疫"，实则混淆 `FLASH_32BIT_ADDR`（芯片能力）≠ `CACHE_32BIT_ADDR_QUAD_FLASH`（cache mmap 开关，没开）**；MotoNav 也没开后者，靠 model 放 0xC00000（12MB）规避。用户选方案 A：sdkconfig.defaults + sdkconfig 加 `IDF_EXPERIMENTAL_FEATURES=y` + `BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH=y`（experimental，GD25Q256 在支持列表，异常则删两行回退方案 B 重排分区牺牲 OTA）。待用户全量 flash（非 app-flash，bootloader 变了）实机验证。**铁律**：32 位地址两个符号别混，esp-sr mmap >16MB 分区必须 `CACHE_32BIT_ADDR_QUAD_FLASH=y`。未烧录/未提交，文档 PLAN-019 §14 + 计划总表已同步。

## 动画素材与排查
`tools/dog_frames.py`→24 帧 PNG→alpha bbox 373×324→256 色 median cut→RLE→`resources/dog_frames.{h,cpp}` 1.38MiB；`src/core/DogAnim.h` PSRAM 236KiB 常驻，DogPage 12fps+tap 暂停。RLE 体积与量化粒度强相关，24 帧非重复周期勿截半。编译代价：dog_frames.cpp+cn_assets.cpp ≈10.1MB 源码、峰值内存 +200~400MB。
- 神秘色块排查：搜每帧无条件 fillRect/erase → 白底诊断表盘分档 → 全白画面排除烧屏。详见 LOG-2026-12-02-car-conversion.md。
