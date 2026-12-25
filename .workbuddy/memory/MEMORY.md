# CarDashboard 项目长期记忆

## 硬约束（铁律，用户明令）
- **助手不编译/不烧录/不提交**：fullclean/build/flash/环境激活一律不碰，只静态检查+文档；改完留工作区，用户自己编译（`idf.py -p COM3 flash monitor`）、提交；报错贴日志。HYC/iOS 均适用。
- 项目：ESP32-S3 + IDF 5.5.6 + Arduino 兼容层，466×466 圆形 AMOLED；单编译单元（app_main.cpp include MotoNav.ino，**头文件顺序敏感**）；已从摩托改汽车仪表，开机图 res/mzd_red.png。
- 颜色一律 RGB565（24 位色编译错）；**每帧全清重绘** 60fps，禁局部擦除（历史黑块根因）。
- 新函数进 `src/core/FunctionDeclarations.h`；跨文件量 `extern`；临时诊断代码用完全网搜索删除。
- **诊断日志**：app 阶段 ESP_LOGI 不显示，只有项目 LOGI=Serial.printf（`[I][xxx]`）可见；打点用 `Serial.printf`/`esp_rom_printf`（`esp_rom_sys.h`，重启前必刷出），**别用 ESP_LOGI**。HYC 例外：HYC 里 ESP_LOGI 可见。
- 校时链路：连接→配对认证→发 `U,1`（sendPendingAck 0.3/1.5/4s）→App verified→`#TIME`→`homeClock.synced()`。阻塞绘制循环必须调 sendPendingAck()+pumpRx()+配对显示。开机：BLE 先初始化；最短 5s、等校时、最长 30s；CarBootLogo 326×326 + 旋转弧。
- **触摸坐标**：绝对坐标命中（按钮/热区）必须 `antiBurnTouchCompensate(x,y)` + `dx=x-CX,dy=y-CX; touchVectorToCanvas(dx,dy); x=CX+dx;y=CX+dy`（照抄 musicButtonAt）；只有位移量判定可用原始坐标。TOUCH_FLIP_X/Y=1 时原始 y≈171 而按钮画在 y≈267 永远命不中。
- **字体（死规矩）**：所有屏幕文字一律 cn24（`cnText`/`cnTextCentered`/`cnTextVisualCenter`/`cnTextWindow`），禁止另起字体/点阵/系统字体/ASCII 6×8；仅当用户在当轮明确要求别的例外。缺字改 `tools/cn.conf` 补字重跑 `cn_assets.py`，不许换字体绕过。
- **应用中心手势（定稿）**：主页(page0)上滑→应用中心(page4)；page4 下滑→主页（右滑出口已移除）；点图标→对应 app 页；app 页(page5~8)统一右滑→page4；第5~9格占位无响应。实现在 `FixedPageLayout::move`：垂直 `page0&&sign<0→4`、`page4&&sign>0→0`（放 `#endif` 后）；水平 `(page5||6||7||8)&&sign>0→4`。新增不得破坏。
- **App 文档**：`MotoNav-1.75C-IDF/docs/APPS-应用功能清单.md` 是权威清单，新增/修改 app 功能/交互/文案/数据源必须同步。流程：讨论→方案文档→用户确认→实施→验收→标记完成；状态记 TASKS.md；A/B 级写 docs/plans/PLAN-NNN；每会话流水日志+LOG+蒸馏记忆。

## 表盘（编号以 DeviceContext.h:enum DialStyleId 为准）
0~13 共14款 DIAL_COUNT=14（0经典/1数字/2运动/3速度/4罗马/5阿拉伯/6黑盘/7极简/8渐变速度/9招财犬/10 robot-face/11 halo/12 summer/13 驾驶员）。旧 id=10 别名废：`#DIAL,10`=表情盘、`#DIAL,11`=Halo；NVS `dialrev=2` 迁移（旧11→10、旧10→8）。切盘入口=主页长按 650ms 弹选择器（左右滑≥44px+轻点确认）或 BLE `#DIAL,n`；不要恢复设置页/`dialCycle()`。4/5/6 共用 `DialPocket.h` 模板；加新款=一个表盘头+HomePage 一个 case。
- Halo（验收通过）：底板 PC 烘焙 `resources/halo_plate.cpp`（848KiB rodata 独立 TU），`DialHalo.h` 固定相机 retained 逐行合成、运行时零3D。**坑**：自驱分支提前 return 必须自己调 `homeClock.format()` 并用 `homeClock.minuteKey()` 作脏判断，否则底部时间卡 `--:--`；未校时 format 写 `--:--` 非空串，占位用 strcmp 而非 `[0]!=0`。
- 选择器（PLAN-061）：260×260 缩略图缓存 PSRAM，`DIAL_PICKER_PITCH=270`（必须>266 否则重叠残影）；220ms ease-out 只改 x；卡片 y=88~348 在刷新带内。

## robot-face / 屏保 / 自动关机
- 表情盘 `main/app/libraries/robot_face/`（MIT v0.3.1，23 情绪），核心在 `HomePage.h`。**fb 是 SSD1306 页格式** `fb[(y>>3)*128+x]` bit(y&7)，解包只画亮点→fillRect(3×3)，x0=41/y0=137，色 0xF7FF，30fps。NEUTRAL 常驻→随机10~60s→插播表情8s→回 neutral；缩略图固定 HAPPY。
- 闲时屏保 `src/power/ScreenSaver.h`（PLAN-066）：复用 `idlePowerOffTimer.since` 作最后活动基准；闲60~90s 弹随机表情10~30s，人为即退；退出用 redrawPending 强重画。**坑：必须 include 在 PageNavigation.h 之后**；另用 `screenSaverLastExitAt`，不碰 idlePowerOffTimer.since。
- 自动关机（PLAN-068）：`autoPowerOffSec`（NVS `autopoweroff`，0/300/900/1800/3600/10800s，默认0），BLE `#AUTOFF,n`/`#AUTOFF?`、ACK `AUTOFF,n`；认证连接期间永不关机，仅电池供电可能关机，外接直供不休眠但屏保照常。

## 分区与 mmap（T-017/PLAN-019）
32MB QIO 80MHz；`partitions_motonav.csv` 由 sdkconfig 指向。单 app 无 OTA：**nvs 0x9000/20K 永不移动**，app0 factory，coredump。**改 CSV 必 fullclean**。语音集成后：app0 `0x10000,0xBF0000`，model `0xC00000,0x380000`（尾 `0xF80000`），userbg/coredump/dogres 显式 `0x1E70000/0x1F70000/0x1F80000`；`0xF80000~0x1E70000` 留空。换模型必全量 `flash`。
- **24 位 mmap 铁律**：`CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开时，需 `esp_partition_mmap` 的分区必须整体 <`0x1000000`（16MB），否则 `flash_mmap.c:268-271` 返回 `ESP_ERR_INVALID_ARG`，esp-sr `srmodel_mmap_init` 用 `ESP_ERROR_CHECK` 直接 abort。**两符号别混**：`FLASH_32BIT_ADDR`（芯片能力）≠ `CACHE_32BIT_ADDR_QUAD_FLASH`（cache mmap 开关）。

## 页面系统（T-018 后）
竖向循环 0主页→3 G仪表→4字体→5/6绘制测试→7拟真时钟→8招财犬→0；横向 2音乐←0→1天气。`FixedPageLayout.h` 右侧七纵点。动态页自驱重绘：`gInstrumentPageTick()`(100ms)/`classicWatchPageTick()`(16ms)/`dogPageTick()`(83ms)，静态页只在 controlWakeFrame 画。`PageRegistry::MAX_PAGES=10`。Page 迁移：一页一文件 `src/ui/pages/`，继承 `ui::Page`+Painter，draw 先 `p.clear()`，页号读 ctx 不读全局，setup() 注册；Page 内禁写全局。UI 骨架 `Painter.h`/`Page.h`/`PageRegistry.h`；include 在 HomePage.h 后、PageNavigation.h 前。

## 巡航
- `CRUISE_DEMO` 只决定开机初始态，两模式都编译；巡航页短按 BOOT 切 `cruiseDemoOn`；DEMO 数据每帧快照→覆写→还原，BLE 真值不污染；DEMO(黄)/REAL(青) 胶囊常驻左上。
- 主动退出（PLAN-070）：巡航页短按 BOOT 弹确认框；`onCruise=cruiseOn&&page==0&&!asleep&&!locked`；确认命中在 IncomingCall 松手分支，须按触摸坐标铁律转画布坐标；`cruiseExit()`/`resetNavState()`+`T,CE`→App `cruiseEndedByDevice()`。

## 离线语音（MotoNav，PLAN-077，实施待验收）
vendor VoiceProbe WakeNet9+MultiNet7 到 `MotoNav-1.75C-IDF/components/`（**保留 `espressif__` 前缀**，CMake 按注册名找库；`idf_component.yml`→`.yml.vendored` 防联网覆盖）。IDF 原生入口**无 Arduino loopTask**，UI/flush/NimBLE 全 core0；feed/fetch 钉 core1（`SR_CORE=1`/`afe_perferred_core=1`/prio5），跨核只经 xQueue→core0 帧首出队，不直接写业务全局量。用户三决策：AEC 关（`"MN"`）；命令**不驱动业务**，胶囊显示3s；掉帧闸门同意。新增 `main/app/src/voice/`；Kconfig VP_* 四符号。字库补「鑫」3732→3733。

## 字体 / GPS / iOS BLE
- `tools/cn_assets.py`（cn.conf + 3500+symbols.txt + HarmonyOS Sans SC）→ `resources/cn_assets.{h,cpp}`（cn24，3733字，4bit掩码，≈1.14MB）；cn_assets.cpp 只准 include CnFontDefs.h。
- GPS（固件 v7.13/App v0.15）：`#v,kmh`（-1 无效）、`#GPS,lat,lon,course,acc` 定点1e6；iOS TelemetryReporter 1Hz，变化即发+3s 心跳，锁屏/后台靠 `didUpdateLocations` 推送。
- iOS 长按车速模拟（PLAN-063 待验收）：SpeedSimulator idle/accel/coast，0.05s tick，按住3s→200km/h、松手8s→0；`NaviBridge.speedSimActive` 闸门切真实遥测。SwiftUI 持续按住用 UIKit `UILongPressGestureRecognizer`+`SpeedSimGestureHost: UIViewRepresentable`。
- **iOS BLE 发送队列铁律**：`BleLink.send()` 的 `keyOf()` 按逗号前前缀去重（`C`→`RESET`，`#z,0`/`#z,1`→`#z`）；`send("C")` 会 `queue.removeAll` 清掉所有 navigation 类（含 `#z`）且过滤 `lastState`，`pump()` 受 `writePacer`（20ms 6 条）与 `canSendWriteWithoutResponse` 限制可延迟发送。故「结束巡航」必须先 `send("C")` 再 `endCruiseQuietly()` 发 `#z,0`，否则 `#z,0` 会被吞、固件永不退出巡航（固件忽略 `"C"`）。
- **iOS 新增 Swift 文件铁律**：必须同步在 `ios/MotoNav.xcodeproj/project.pbxproj` 注册四处（PBXFileReference、PBXBuildFile、MotoNav PBXGroup children、MotoNav PBXSourcesBuildPhase files），否则 CI `cannot find 'X' in scope`（本地 Xcode 可能自动收编）。

## HYC 目录（figOS 移植固件）
HYC = MotoNav 表盘/巡航/BLE/天气移植到 figOS，32MB 波浪屏板；助手同样**不编译不烧录不提交**。表盘 18 项（4 原有 + mn0~mn13），mn3/mn8 隐藏占位；`docs/移植记录/计划/` 按 PLAN-NNN，状态记计划总表.md，细节查对应 PLAN。
- PLAN-017（六款盘 1:1）：只改 `face.c`；不新增点阵字体。**坑**：`F_MN4=8` 不是 4；`MN_POCKET[3]` 紧凑索引，draw_mn_dial 显式传 0/1/2，绝不裸传 `fi`；数字盘秒弧量化 `floorf(sec*4+0.5)/4` 消慢帧。
- PLAN-018（表盘资源内嵌）：assets_0/1 已删，3.34MiB `dial_bank.bin` 由 `EMBED_FILES` 嵌进 app；ota_0/1 各10MiB；`fig_dial_art.c` 从 `_binary_dial_bank_bin_start/end` 读。**坑**：CMake 用 `CMAKE_CURRENT_LIST_DIR`，不用 `CMAKE_CURRENT_SOURCE_DIR`。
- PLAN-019（语音移植）：vendor 三组件（`espressif__` 前缀、yml 改 `.vendored`）；`model 0x1a80000/0x380000`；`audio.c` 常开语音流；`sys/voice.c/h` 单 TU（词表9条、feed/fetch 钉 core1 prio5 跨核队列、胶囊3s）；`os.c` 四处接入；补「鑫」U+946B；HOST/CrowPanel 空实现。实机 `esp_srmodel_init` abort→sdkconfig 加 `IDF_EXPERIMENTAL_FEATURES=y`+`BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH=y`。开机音量改 0（`settings_app.c:26`、`audio.c:62`），但 NVS `vol` 会覆盖默认→console `set vol 0` 或 `set vol` 删键。
- **长跑崩溃（已修）**：≈35min `stbtt__new_active` assert→abort。根因 IDF `ASSERTIONS_ENABLE=y` 把 stb 可降级 OOM 变成整机 abort；hheap chunk≈56KB > scratch 48KB→逐字形 PSRAM malloc/free→碎片化。**修复 `text.c`**：`#define STBTT_assert(x) ((void)0)`；`SCRATCH_BYTES` 48→96KB。
- **内存三层溯源法**：①静态账本 map/ELF ②运行时水位 `$MEM`/`heap` ③heap trace/task tracking。HYC 无 `$STAT`（那是 MotoNav 的），推屏统计靠 `os.c` 每5s打印。**静态账本铁律**：GNU ld map 有 `Discarded input sections`（地址全 0x00000000），只统计 `Memory Configuration` 之后的链接区；工具 `HYC/tools/map_audit.py`，账本 `HYC/docs/静态内存账本.md`。DRAM静态93.9K/IRAM 106.6K/Flash ~9.0MiB；**无 .psram 段→PSRAM 全运行时 malloc**。**⚠️ 勘误**：此前"LVGL 64KB BSS 死依赖"是错的——liblvgl 全段在 Discarded 区、**零占用**。
- **PLAN-020 内存健康目标（12-21 定）**：PSRAM 剩余≥1536K/历史最低≥1024K/最大块≥512K；Internal 剩余≥80K/历史最低≥40K/最大块≥32K；DMA 剩余≥64K/历史最低≥24K/最大块≥32K；任务栈最低余量≥25%。语音/WASM/BLE/图形全启动后测，分冷启动/唤醒/识别/WASM/切盘/24h 六场景记最低水位。方向：先实测归属再裁剪（否定 malloc 封装统计——抓不到 AFE/BLE；用全局 free 差值打点，MEMPROBE 已在正式态删除）。
  - **最终状态（12-22，§10.6/§10.8）**：MultiNet 开机常驻 + `sr_engine_init()` 末尾喂 8 帧静音主动跑 `detect()` 把 FST 编译（`Build fst from commands.`）逼到开机内存充裕时；2c 用 `gfx_boot_park_bands()` + `voiceInit()` 前移错峰解决开机 intDMA 谷底。第十七次采样 int8 minEver 44.5K/DMA 36.0K 达标，§1.1 全指标在语音常驻前提下达标，2d 无需再做。
  - **关键教训**：①2a MultiNet 懒加载（运行中 `create`）必崩——esp-sr 的 FST 不在 `esp_mn_commands_update()` 建，而延迟到首次 `detect()`；FST 编译要 ~2.9MB、运行中 PSRAM 不足时预编译 `libmultinet.a` 不检查 malloc NULL→`fst_copy_fst` 写 0 地址 StoreProhibited（ELF SHA 匹配 backtrace）。`Build fst from commands` 只在 `libmultinet.a`（本地无 fst.c），改不了库，只能保证建 FST 时内存充足。②2a 回退后 minEver 曾从 46/38.5K 打回 7.6K/8B（开机 MN create 瞬态峰值），由 2c 解决。详见 PLAN-020 §10.5~§10.8、`docs/内存记录.md`。
- **PLAN-024 远程日志到 App（12-22 代码落地，待验收）**：复用 64KB 脱敏 `logring`（含重启前 RTC tail）；`#LOG,1/0`（ACK `LOG,n`）+ `#LG,<完整行块>`（≤480B/包、每帧≤1包且≥20ms、不劈行、失败不推进游标、断线/wipe 停推）；固件改 `core/logring.c/.h`、`bt/fig_bt_gatt.c`、`bt/fig_bt.c`，零堆分配、不改 CMake/分区。iOS 新增 `RemoteLogView.swift`（开关/滚动/一键复制/清空，2000 行上限），`BleLink.swift` 收 `#LG,`/ACK 并重连自动恢复，`ScreenSettings.swift` 加 `.remoteLog`，`ContentView.swift` 走独立全屏页。未编译未烧录未提交。
- **PLAN-026/027 iOS ANCS（12-25 协议层真机通过，显示修复待复验）**：用户硬约束「**不能影响原有 iOS App 蓝牙功能**」+ 保 MITM 主动配对、只读通知（不做 PerformAction）。`fig_bt_adv.c`/`fig_bt_gatt.c`/`fig_bt.c`/`sdkconfig.defaults` 一字不改；`fig_bt_ancs.c` 按真机验证过的 `ANCS-ESP32-main` 重写：严格串行 GATT 状态机（**坑：NimBLE 服务发现会在匹配 `svc` 回调后额外调一次 `svc==NULL/BLE_HS_EDONE`，特征发现必须放在 EDONE 分支**）、先 DS 后 NS 订阅、5s×12 重试、8 槽 CP 队列+5s 超时（`ble_gattc_*` 全留 host task，NPL event 驱动）、完整属性+`GetAppAttributes` 中文显示名 16 槽缓存、按属性计数解析 DS 分片、6×512B 队列、64 UID 去重；`sys/notify.c` 同步改 UTF-8 安全截断。静态增量 internal≈+2K/PSRAM≈+1.4K。详见 PLAN-027。
  - **中文字体铁律**：HYC 中文 3500+ 字子集 `HarmonyOSSansSC-24.ttf`，任何显示中文的 `fig_text_layer` 必须显式用 `FIG_TYPE_CN_*`（拉丁 `FIG_TYPE_*` 是 Google Sans Flex，无中文字形→全方块）。12-25 右滑通知中心方块即 `sys/home.c` 卡片标题/正文误用拉丁角色，已改 4 行为 `FIG_TYPE_CN_TITLE_MEDIUM`/`FIG_TYPE_CN_BODY_MEDIUM`（`card_height` 与 `note_item` 同步）；真机 ANCS 164 字 100% 覆盖，缺字才补 `tools/fonts/3500+symbols.txt` 重跑 `build-fonts.py --cn-only`。

## 动画素材
`tools/dog_frames.py`→24帧 PNG→alpha bbox 373×324→256色 median cut→RLE→`resources/dog_frames.{h,cpp}` 1.38MiB；`src/core/DogAnim.h` PSRAM 236KiB 常驻，DogPage 12fps+tap 暂停。RLE 体积与量化粒度强相关，24帧非重复周期勿截半。神秘色块排查：搜每帧无条件 fillRect/erase→白底诊断表盘分档→全白画面排除烧屏。详见 LOG-2026-12-02-car-conversion.md。
