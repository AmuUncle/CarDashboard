# CarDashboard 项目长期记忆

## 硬约束（铁律，用户明令）
- **助手不编译/不烧录/不提交**：fullclean/build/flash/环境激活一律不碰，只静态检查+文档；改完代码只留工作区，用户自己编译（`idf.py -p COM3 flash monitor`）、提交；报错贴日志。
- 项目：ESP32-S3 + IDF 5.5.6 + Arduino 兼容层，466×466 圆形 AMOLED；单编译单元（app_main.cpp include MotoNav.ino，**头文件顺序敏感**）；已从摩托改汽车仪表，开机图 res/mzd_red.png。
- 颜色一律 RGB565（24 位色编译错）；**每帧全清重绘** 60fps，禁局部擦除（历史黑块根因）。
- 新函数进 `src/core/FunctionDeclarations.h`；跨文件量 `extern`；临时诊断代码用完全网搜索删除。
- **诊断日志**：app 阶段 ESP_LOGI 不显示，只有项目 LOGI=Serial.printf（`[I][xxx]`）可见（bootloader `I (x) boot:` 是另一上下文）。打点用 `Serial.printf`/`esp_rom_printf`（`esp_rom_sys.h`，重启前必刷出），**别用 ESP_LOGI**。HYC 例外：HYC 里 ESP_LOGI 可见（voice.c 在用）。
- 校时链路：连接→配对认证→发 `U,1`（sendPendingAck 0.3/1.5/4s）→App verified→`#TIME`→`homeClock.synced()`。阻塞绘制循环必须调 sendPendingAck()+pumpRx()+配对显示。
- 开机：BLE 先初始化；最短 5s、等校时、最长 30s；CarBootLogo 326×326 + 旋转弧。
- **触摸坐标**：绝对坐标命中（按钮/热区）必须 `antiBurnTouchCompensate(x,y)` + `dx=x-CX,dy=y-CX; touchVectorToCanvas(dx,dy); x=CX+dx;y=CX+dy`（照抄 musicButtonAt）；只有位移量判定（滑动阈值、长按 abs 差）可用原始坐标。TOUCH_FLIP_X/Y=1 时原始 y≈171 而按钮画在 y≈267 永远命不中。
- **字体（死规矩）**：所有屏幕文字一律 cn24（`cnText`/`cnTextCentered`/`cnTextVisualCenter`/`cnTextWindow`），禁止另起字体/点阵/系统字体/ASCII 6×8（如 printCentered()）；仅当用户在当轮明确要求别的（已指定 spd80 车速数字、纯图形）例外。缺字改 `tools/cn.conf` 补字重跑 `cn_assets.py`，不许换字体绕过。
- **应用中心手势（定稿）**：主页(page0)上滑→应用中心(page4)；page4 下滑→主页（右滑出口已移除）；点图标→对应 app 页；app 页(page5~8)统一右滑→page4；第5~9格占位无响应。实现在 `FixedPageLayout::move`：垂直 `page0&&sign<0→4`、`page4&&sign>0→0`（放 `#endif` 后）；水平 `(page5||6||7||8)&&sign>0→4`。新增不得破坏。
- **App 文档**：`MotoNav-1.75C-IDF/docs/APPS-应用功能清单.md` 是权威清单，每新增/修改 app 功能/交互/文案/数据源必须同步（总览表+逐项说明+变更记录）。
- 流程：讨论→方案文档→用户确认→实施→验收→标记完成；状态记根目录 TASKS.md；A/B 级写 docs/plans/PLAN-NNN。每会话流水日志+LOG+蒸馏记忆。

## 表盘（编号以 DeviceContext.h:enum DialStyleId 为准）
0~13 共14款 DIAL_COUNT=14（0经典/1数字/2运动/3速度/4罗马/5阿拉伯/6黑盘/7极简/8渐变速度/9招财犬/10 robot-face/11 halo/12 summer/13 驾驶员）。旧 id=10 别名废：`#DIAL,10`=表情盘、`#DIAL,11`=Halo；NVS `dialrev=2` 迁移（旧11→10、旧10→8）。
- Halo（验收通过）：底板 PC 烘焙 `resources/halo_plate.cpp`（848KiB rodata 独立 TU），`DialHalo.h` 固定相机 retained 逐行合成、运行时零3D；光带随车速变。**坑**：自驱分支提前 return 必须自己调 `homeClock.format()` 并用 `homeClock.minuteKey()` 作脏判断，否则底部时间卡 `--:--`；未校时 format 写 `--:--` 非空串，占位用 strcmp 而非 `[0]!=0`。
- 切盘入口 = 主页长按 650ms（位移<12px）弹选择器 + 左右滑≥44px + 轻点确认，或 BLE `#DIAL,n`；不要恢复设置页/`dialCycle()`。
- 4/5/6 共用 `DialPocket.h` 参数化模板；加新款=一个表盘头+HomePage 一个 case。绘制序：盘面→表壳环→刻度→分钟数字→主数字→副秒盘→时分针→中心毂。
- 选择器（PLAN-061）：260×260 黑底缩略图缓存 PSRAM，`DIAL_PICKER_PITCH=270`（必须>266 否则重叠残影）；220ms ease-out 只改 x；卡片 y=88~348 在刷新带内。

## robot-face 表情盘与屏保（待验收）
- 表情盘 `main/app/libraries/robot_face/`（MIT v0.3.1，23 情绪），每帧 `face_render()` 实时画，22 个 1bpp 精灵共1.5KB；核心在 `HomePage.h`：`roboFaceShuffle/randomWait/Enter/Blit3x/Tick`。**fb 是 SSD1306 页格式** `fb[(y>>3)*128+x]` bit(y&7)，解包只画亮点→fillRect(3×3)，x0=41/y0=137，色 0xF7FF，30fps。NEUTRAL 常驻→随机10~60s→插播表情8s→回 neutral；缩略图固定 HAPPY。
- 闲时屏保 `src/power/ScreenSaver.h`（PLAN-066）：复用 `idlePowerOffTimer.since` 作最后活动基准（心跳/遥测不重置；app 改表盘靠 `dialStyleSet` 调 `screenSaverKick()`）；闲60~90s 弹随机表情10~30s，人为即退；退出用 redrawPending 强重画。**坑：必须 include 在 PageNavigation.h 之后**（pairOn/callOn/fxOn/dragging 在 :34~39 才定义）。另用 `screenSaverLastExitAt`，不碰 idlePowerOffTimer.since。
- 自动关机（PLAN-068）：`idlePowerOffDue(...,limitMs)` 0=永不且不重置 since；`autoPowerOffSec`（NVS `autopoweroff`，0/300/900/1800/3600/10800s，默认0），BLE `#AUTOFF,n`/`#AUTOFF?`、ACK `AUTOFF,n`；认证连接期间永不关机，仅电池供电可能关机，外接直供不休眠但屏保照常。

## 分区与 Flash（T-017/PLAN-019）
32MB QIO 80MHz；`partitions_motonav.csv` 由 sdkconfig 指向。单 app 无 OTA：**nvs 0x9000/20K 永不移动**，app0 factory，coredump。**改 CSV 必 fullclean**。资源：464×464 RGB565 单张 420.5KiB；招财犬 24 帧 RLE 1.38MiB；镜像 3.57MiB。
- 语音集成后：app0 `0x10000,0xBF0000`，model `0xC00000,0x380000`（尾 `0xF80000`），userbg/coredump/dogres 显式 `0x1E70000/0x1F70000/0x1F80000`；`0xF80000~0x1E70000` 留空。换模型必全量 `flash`（不能 app-flash）。
- **24 位 mmap 铁律**：`CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` 未开时，需 `esp_partition_mmap` 的分区必须整体 <`0x1000000`（16MB）——`flash_mmap.c:268-271` 超界返回 `ESP_ERR_INVALID_ARG`，esp-sr `srmodel_mmap_init` 用 `ESP_ERROR_CHECK` 直接 abort。**两符号别混**：`FLASH_32BIT_ADDR`（芯片能力）≠ `CACHE_32BIT_ADDR_QUAD_FLASH`（cache mmap 开关）。MotoNav 靠 model 放 12MB 规避。

## 页面系统（T-018 后）
竖向循环 0主页→3 G仪表→4字体→5/6绘制测试→7拟真时钟→8招财犬→0；横向 2音乐←0→1天气。`FixedPageLayout.h` 右侧七纵点。动态页自驱重绘：`gInstrumentPageTick()`(100ms)/`classicWatchPageTick()`(16ms)/`dogPageTick()`(83ms)，静态页只在 controlWakeFrame 画。`PageRegistry::MAX_PAGES=10`。Page 迁移：一页一文件 `src/ui/pages/`，继承 `ui::Page`+Painter，draw 先 `p.clear()`，页号读 ctx 不读全局，setup() 注册；Page 内禁写全局。UI 骨架 `Painter.h`/`Page.h`/`PageRegistry.h`；include 在 HomePage.h 后、PageNavigation.h 前。

## 巡航
- `CRUISE_DEMO` 只决定开机初始态，两模式都编译；巡航页短按 BOOT 切 `cruiseDemoOn`，`bootPoll` suppressTunnel 吞夜景切换；DEMO 数据每帧快照→覆写→还原，BLE 真值不污染；DEMO(黄)/REAL(青) 胶囊常驻左上。
- 主动退出（PLAN-070）：入口=巡航页短按 BOOT 弹确认框。`onCruise=cruiseOn&&page==0&&!asleep&&!locked`，toggle `cruiseExitConfirm`+记时；`bootPoll(allowTunnel)` 巡航页传 false。几何共用宏 `CE_CARD_*`/`CE_BTN_*`；一个大确认按钮，取消=再按 BOOT/10s 超时/点遮罩外。确认命中在 IncomingCall 松手分支，须按触摸坐标铁律转画布坐标；遮罩逐像素 `blend565(C_BLACK,px,96)`。`cruiseExit()`/`resetNavState()`+`T,CE`→App `cruiseEndedByDevice()`，iOS 零改动。

## 离线语音（MotoNav，PLAN-077，实施待验收）
vendor VoiceProbe WakeNet9+MultiNet7 到 `MotoNav-1.75C-IDF/components/`（**目录名保留 `espressif__` 前缀**，CMake 按注册名找库；`idf_component.yml`→`.yml.vendored` 防联网覆盖）。核真相：IDF 原生入口**无 Arduino loopTask**，UI/flush/NimBLE 全 core0，core1 空闲；feed/fetch 钉 core1（`SR_CORE=1`/`afe_perferred_core=1`/prio5），跨核只经 xQueue→core0 帧首出队，不直接写业务全局量。用户三决策：AEC 关（`"MN"`）；命令**不驱动业务**，胶囊显示3s；掉帧闸门同意。新增 `main/app/src/voice/`；MotoNav.ino setup 开机动画后 `voiceUiInit()`、loop 帧首 `voiceUiTick()`、drawSysMenu 前 `drawVoiceCapsule()`。Kconfig VP_* 四符号。字库补「鑫」3732→3733。

## 字体与 GPS / iOS
- `tools/cn_assets.py`（cn.conf + 3500+symbols.txt + HarmonyOS Sans SC）→ `resources/cn_assets.{h,cpp}`（cn24，3733字，4bit掩码，≈1.14MB）；cn_assets.cpp 只准 include CnFontDefs.h。
- GPS（固件 v7.13/App v0.15）：`#v,kmh`（-1 无效）、`#GPS,lat,lon,course,acc` 定点1e6；iOS TelemetryReporter 1Hz，变化即发+3s 心跳，锁屏/后台靠 `didUpdateLocations` 推送。
- iOS 长按车速模拟（PLAN-063 待验收）：SpeedSimulator idle/accel/coast，0.05s tick，按住3s→200km/h、松手8s→0；`NaviBridge.speedSimActive` 闸门切真实遥测。SwiftUI 持续按住用 UIKit `UILongPressGestureRecognizer`+`SpeedSimGestureHost: UIViewRepresentable`（minimumPressDuration=0.12、cancelsTouchesInView=false）。

## HYC 目录（figOS 移植固件）
HYC = MotoNav 表盘/巡航/BLE/天气移植到 figOS，32MB 波浪屏板；助手同样**不编译不烧录不提交**。表盘 18 项（4 原有 + mn0~mn13），mn3/mn8 隐藏占位；`docs/移植记录/计划/` 按 PLAN-NNN，状态记计划总表.md。细节查对应 PLAN。
- PLAN-017（六款盘 1:1）：只改 `components/figos/sys/face.c`；不新增点阵字体（现有 `FIG_TYPE_*`+tracking）。**坑**：`F_MN4=8` 不是 4；`MN_POCKET[3]` 紧凑索引，draw_mn_dial 显式传 0/1/2，绝不裸传 `fi`（曾致 -Werror=array-bounds）。数字盘秒弧量化 `floorf(sec*4+0.5)/4` 消慢帧。
- PLAN-018（表盘资源内嵌）：assets_0/1 分区已删，3.34MiB `dial_bank.bin` 由 `EMBED_FILES` 嵌进 app（CrowPanel 不嵌）；ota_0/1 各10MiB；`fig_dial_art.c` 从 `_binary_dial_bank_bin_start/end` 读。**坑**：CMake 定位资源用 `CMAKE_CURRENT_LIST_DIR`，不用 `CMAKE_CURRENT_SOURCE_DIR`。
- PLAN-019（语音移植，分支 `hyc-voice`）：vendor 三组件（保留 `espressif__` 前缀、yml 改 `.vendored`）；storage 尾部压 3.5MiB 出 `model 0x1a80000/0x380000`；`audio.c` 常开语音流；`sys/voice.c/h` 单 TU（词表9条、feed/fetch 钉 core1 prio5 跨核队列、胶囊3s）；`os.c` 四处接入；补「鑫」U+946B。HOST/CrowPanel 空实现。**坑**：`emit()` 引用 `s_cb`/`s_cb_ctx` 须先声明；`fig__lock_now` 私有符号补局部 extern；整 TU `#if` 必须配 `#endif`；实机 `esp_srmodel_init` abort（model 27.5MB 越16MB mmap）→用户选方案 A：sdkconfig 加 `IDF_EXPERIMENTAL_FEATURES=y`+`BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH=y`，异常删两行回退方案 B。
- 开机音量改 0：`settings_app.c:26` 7→0（volumeBefore 留 7）；`audio.c:62` 75→0。**NVS 覆盖**：`fig_device_apply()` 从 NVS 读 `vol` 覆盖默认→console `set vol 0` 或 `set vol`（删键）；`vol` 在 recovery.c SYSTEM_KEYS 内。
- **长跑崩溃（已修）**：≈35min 后 `stbtt__new_active` assert→abort。根因 IDF `ASSERTIONS_ENABLE=y` 把 stb 官方可降级 OOM 变成整机 abort；hheap chunk≈56KB > scratch 48KB→逐字形 PSRAM malloc/free→碎片化。**修复 `text.c`**：include stb 前 `#define STBTT_assert(x) ((void)0)`；`SCRATCH_BYTES` 48→96KB。未烧录待长跑验证（console `heap`、`$MEM`）。
- **内存三层溯源法**：①静态账本 map/ELF（零成本）②运行时水位 `$MEM`/`heap`（知多少不知谁）③分配溯源 heap trace/task tracking（知谁在何时分配）。HYC 无 `$STAT`（那是 MotoNav 的），推屏统计靠 `os.c` 每5s打印。**静态账本铁律**：GNU ld map 有 `Discarded input sections`（地址全 0x00000000），只统计 `Memory Configuration` 之后的链接区；工具 `HYC/tools/map_audit.py`，账本 `HYC/docs/静态内存账本.md`。段总量：DRAM静态93.9K/IRAM 106.6K/Flash ~9.0MiB；**无 .psram 段→PSRAM 全运行时 malloc**。**DRAM 可裁仅约29K**：`s_rxq`=fig_bt_gatt.c `fig_bt_rx_msg_t[48]`×528B=24.8K、`s_halo_lut`=6K、coredump 2.8K、playground 4.2K；IRAM 全 IDF 核心不可裁。**⚠️ 勘误**：此前"LVGL 64KB BSS 死依赖"是错的——liblvgl 全段在 Discarded 区、**没链进固件、零占用**。
- **内存健康目标（PLAN-020，用户 12-21 定）**：PSRAM 剩余≥1536K/历史最低≥1024K/最大块≥512K；Internal 剩余≥80K/历史最低≥40K/最大块≥32K；DMA 剩余≥64K/历史最低≥24K/最大块≥32K；任务栈最低余量≥25%。语音/WASM/BLE/图形全启动后测，分冷启动/唤醒/识别/WASM/切盘/24h 六场景记最低水位。方向：先实测归属再定裁剪（否定 malloc 封装统计——抓不到 AFE/BLE；用全局 free 差值打点，MEMPROBE 打点已在正式态删除）。
  - **实测达标（12-21，master 分支）**：1c audio 懒分配 + 2a MultiNet 按需加载（唤醒 create/窗结束 destroy）+ 1a s_rxq 48→16 + 1b halo_lut 迁 PSRAM 后，idle PSRAM free 4151K/largest 4096K、INT minEver 46.0K、DMA minEver 38.5K，§1.1 全指标带余量达标。提交 `b82787b 内存优化`、`e27ef3e 优化表盘`。静态账本工具 `HYC/tools/map_audit.py`、账本 `HYC/docs/静态内存账本.md`。
  - **⚠️ 2a 命令窗致命 bug → 已回退（12-22，方案 A）**：实机唤醒 OK、说命令即 Core1 StoreProhibited 重启。ELF SHA 匹配 backtrace：`fst_copy_fst`(fst.c:139)←`build_fsts`(multinet7_quantized.c:558)←`model_init`←`mn_acquire`(voice.c:235 `s_mn->create()`)；崩溃前 `Build fst from commands.`；PSRAM 3076K→84K。根因：2a 在运行中同步 create MultiNet，FST 编译要 ~2.9MB 而 PSRAM 已满，库内 malloc 失败未检查→写 NULL。**与具体命令无关**。`Build fst from commands` 只在预编译 `libmultinet.a`（本地无 fst.c），改不了库。**处置**：用户选方案 A，voice.c 恢复 MultiNet 开机常驻（create 放 AFE 之后，因 s_mn_cap 依赖 s_fetch_chunk），删 mn_acquire/mn_release，保留 1c/1a/1b。详见 PLAN-020 §10.5。
  - **回退后实测（12-22 第十一次采样，idle 340s）**：PSRAM free 1273K/largest 1152K/minEver 1265K（符合预测 1265K、无碎片、minEver 达标，但 free 差 1536 目标 263K）；**连带损失：int8/intDMA minEver 46/38.5K→7.6K/8B 打回危险区**——第九/十次 minEver 达标靠 2a"开机不 create MN"避开 mn7 模型 flash bounce，回退后开机 create 瞬态峰值回归，1a/1b 只改善稳态 total/free 救不了瞬态。当前 free 三项全达标、系统稳定；minEver 是历史最低非当前值、运行时未复发。**二选一本质**：2a（idle 4151K+minEver 达标）↔ 运行中 create 必崩；回退（命令可用+稳态健康）↔ idle 1273K+minEver 危险。要三项全达标须从开机 MN create 的 DMA 峰值入手（2c/2d），但重触 2a 风险。**待确认**：本次 idle 采样未含语音命令，"打开巡航"是否不崩仍须实机验证+命令窗内补采。未编译未烧录未提交。
  - **§10.6 后续勘误**：回退 2a 未根治；esp-sr 的 FST 不在 `esp_mn_commands_update()` 建，而延迟到首次 `detect()`，故崩溃转移为"运行中 detect 建 fst"；现靠 `sr_engine_init()` 末尾喂 8 帧静音主动跑 `detect()` 把 FST 建在开机内存充裕时。2c 用 `gfx_boot_park_bands()` + voiceInit 前移错峰解决开机 intDMA 谷底（第十七次采样 int8 minEver 44.5K/DMA 36.0K 达标）。详见 PLAN-020 §10.6/§10.8。
- **PLAN-024 远程日志到 App（12-22 代码落地，待验收）**：复用 64KB 脱敏 `logring`（含上次重启前 RTC tail）；BLE 协议 `#LOG,1/0` 开关（回 ACK `LOG,n`）+ `#LG,<完整行块>` 上行（≤480B/包、每帧≤1包且≥20ms、不劈行、失败不推进游标、断线/wipe 停推）；固件改 `core/logring.c/.h`、`bt/fig_bt_gatt.c`、`bt/fig_bt.c`（`fig_bt_pump()` 尾调用），不改 CMake/分区、零堆分配。iOS App 在「圆屏 → 远程日志」新增 `RemoteLogView.swift`（开关/滚动/一键复制/清空，2000 行上限），`BleLink.swift` 收 `#LG,`/ACK 并重连自动恢复，`ScreenSettings.swift` 加 `.remoteLog` 分组，`ContentView.swift` 走独立全屏页。未编译未烧录未提交。

## 动画素材
`tools/dog_frames.py`→24帧 PNG→alpha bbox 373×324→256色 median cut→RLE→`resources/dog_frames.{h,cpp}` 1.38MiB；`src/core/DogAnim.h` PSRAM 236KiB 常驻，DogPage 12fps+tap 暂停。RLE 体积与量化粒度强相关，24帧非重复周期勿截半。神秘色块排查：搜每帧无条件 fillRect/erase→白底诊断表盘分档→全白画面排除烧屏。详见 LOG-2026-12-02-car-conversion.md。
