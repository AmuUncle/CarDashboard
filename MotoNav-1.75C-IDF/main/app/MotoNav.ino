// MotoNav 1.75：程序入口与运行调度。
// v7.12.9-junction.10：保留独立卡片框架；缺少右转数据改为灰色箭头和灰色实心圆。
// 文件职责、依赖和验证结果见工程目录的“源码结构说明.txt”。
// 实现头文件只由此入口包含，保持原编译顺序和内联优化。
#include "src/core/FirmwareConfig.h"
#include <Arduino.h>
// PLAN-080-diag：全局提供 esp_rom_printf（同步直写串口、重启前必刷出），供 5 处 ESP.restart() 打标定位静默重启源
#include "esp_rom_sys.h"
#include "src/core/DeviceContext.h"
#include "src/core/Log.h"
#include "src/core/CpuMonitor.h"   // 资源监控：idle hook CPU 占用采样（注册回调，零 runtime-stats 开销）
#include "src/diagnostics/ResourceDiagnostics.h"
#include "src/core/FunctionDeclarations.h"
#include "src/connectivity/Bluetooth.h"
#include "src/display/DisplayPipeline.h"
#include "src/graphics/VectorDrawing.h"
#include "src/graphics/ProgressRings.h"
#include "src/power/Battery.h"
// PLAN-034：全量中文点阵字库（T-027 曾摘除，本任务恢复）。只挂字库与绘制头，
// 不恢复 FontGallery 展示页 / ui 三件套。CnText.h 的 gfx 依赖由上面的 DeviceContext.h 满足。
#include "resources/cn_assets.h"
#include "src/core/CnText.h"
// PLAN-077/T-103：离线语音 UI 层（队列消费 + 顶部胶囊；引擎在独立 TU，回调经队列回主循环）
#include "src/voice/voice_ui.h"
// PLAN-035：巡航仪表背景图（纯声明，无 gfx 依赖）。
#include "resources/cruise_bg.h"
// PLAN-045：多套巡航背景索引层（第0套静态 / 第1套 bg4-2 静态 / 第2套用户上传）
#include "resources/cruise_bg_sets.h"
// PLAN-048 / T-068：用户上传巡航背景（分区 + PSRAM 缓冲；依赖上面的索引层与 Log/DeviceContext）
#include "src/core/UserBackground.h"
// PLAN-044：超速红环运行时叠加（资源声明 + 依赖 gfx->getFramebuffer()，由 DeviceContext.h 满足）。
#include "resources/cruise_glow.h"
#include "src/core/CruiseGlow.h"
#include "src/graphics/StatusWidgets.h"
#include "src/graphics/LaneDrawing.h"
#include "src/graphics/TextBitmaps.h"
#include "src/protocol/TextBitmapReceiver.h"
#include "src/pages/HomePage.h"
#include "src/pages/PairingPage.h"
#include "src/pages/ArrivalAnimation.h"
#include "src/pages/IncomingCall.h"
#include "src/pages/NotificationBanner.h"   // PLAN-054：ANCS 通知消费 + 顶部横幅（依赖 IncomingCall 的 callOn/callNum）
#include "src/pages/WeatherPage.h"
#include "src/pages/PageNavigation.h"
#include "src/pages/AppCenter.h"   // 应用中心：依赖 PageNavigation 的 touchVectorToCanvas；实现 draw/tap/选中缩放
                                   //   AppCenter.h 间接包含 TripComputer.h(page6)/DrivingDynamics.h(page7)
#include "src/power/ScreenSaver.h"  // PLAN-066/T-089：闲时屏保（依赖上面的页面状态变量，故放在 PageNavigation.h 之后）
#include "src/map/MapState.h"
#include "src/map/VectorMapReceiver.h"
#include "src/map/RasterDecoder.h"
#include "src/display/RowWorker.h"
#include "src/map/RasterRenderer.h"
#include "src/map/RouteRenderer.h"
#include "src/map/RasterWorkQueue.h"
#include "src/protocol/BulkReceiver.h"
#include "src/power/BatteryPolling.h"
#include "src/power/DeviceControlRuntime.h"
#include "src/connectivity/Notifications.h"
#include "src/map/MapPrimitives.h"
#include "src/map/MapHud.h"
#include "src/map/CameraOverlay.h"
#include "src/map/NavigationMarkers.h"
#include "src/map/RadarEffects.h"
#include "src/map/MapFrame.h"
#include "src/pages/NavigationPage.h"
#include "DeviceInstruments.h"
#include "src/protocol/CommandReceiver.h"
#include "src/connectivity/DeviceName.h"
#include "src/diagnostics/RenderBenchmarks.h"

// 取出蓝牙接收队列里的消息逐条处理（最多 30 条，避免卡住画面）。
// 主循环和开机动画循环共用：开机期间手机连上后发来的校时等命令立即生效。
void pumpRx() {
  static RxMsg local;
  for (int i = 0; i < 30; i++) {
    bool got = false;
    portENTER_CRITICAL(&mux);
    if (rxTail != rxHead) {
      local.len = rxq[rxTail].len;
      local.receivedAt=rxq[rxTail].receivedAt;local.epoch=rxq[rxTail].epoch;local.authenticated=rxq[rxTail].authenticated;
      memcpy(local.data, rxq[rxTail].data, local.len);
      rxTail = (rxTail + 1) % RXQ_SLOTS;
      got = true;
    }
    portEXIT_CRITICAL(&mux);
    if (!got) break;
    if(local.len>=4&&!memcmp(local.data,"#GM,",4)) {
      if(local.len==5) {
        char command[6];memcpy(command,local.data,5);command[5]=0;
        gMotion.receiveQueued(command,local.receivedAt,local.authenticated,local.epoch,
          millis(),bleConnected&&bleAuthed,mediaConnectionEpoch);
      }
      continue;
    }
    handleMessage(local.data, local.len);
  }
}

// 初始化：硬件、画布、持久化设置及蓝牙服务。
void setup() {
  makeBleName();                                       // v7.0 先算好蓝牙名（首页要显示）
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);   // 没打开串口监视器时打印不等待（v1.2 的修复）
  LOGI("Reset reason=%d, sleep wake=%d", (int)esp_reset_reason(),
                (int)esp_sleep_get_wakeup_cause());
  CpuMonitor::init();                                      // 资源监控：注册每核 idle hook（与 WDT 共存）
  resourceMemProbe("setup.baseline");                      // T-120 内部 RAM 时间线起点

  // T-122：快速刷屏 DMA 缓冲（2×4KB）提前到内存最充裕处预留。
  // 根因：BLE(40KB)+语音(60KB)+显示(8KB) 三家抢 131KB internal；旧顺序在 initDoubleBuffer
  // （语音/BLE/gfx 之后）才分配 fastBuf，此时 largest=7680<8192 → 失败 → panel 同步绘制卡顿拖影。
  // 这里 baseline 时 largest=57344，2×4KB 轻松拿到并锁定，之后谁都挤不走。
  // 只做 heap 分配，不依赖 SPI2/panel（那些要 gfx->begin 之后才有），故可安全前置。
  displayFastBufReserve();
  resourceMemProbe("after.dmaReserve");                    // T-122 DMA 缓冲预留后水位

  Wire.begin(IIC_SDA, IIC_SCL);

  // T-121：BLE 初始化前置到所有内存大客户之前。
  // 根因（12-15 抓日志坐实）：BLE controller 的 ACL/RX/HCI 缓冲必须从 internal DMA 分配，
  // 且只在 nimble_port_init() 时一次性拿满。旧顺序「语音→显示→BLE」使 BLE 初始化时
  // intDMA 仅剩 37991B/最大块 0 → controller 拿不到完整缓冲 → 所有广播字段下发
  // HCI 0x07 MEM_CAPACITY(rc=519) → 广播包无 NUS UUID/设备名 → App 扫不到设备。
  // 前置后 BLE 在 baseline 的 126KB intDMA 里拿满 ~37KB，后续广播写的是已分配缓冲，
  // 即使 intDMA 后来见底也不再影响广播数据下发（写内存 ≠ 重新分配）。
  // 依赖核对：init 只用 NVS(nvs_flash_init 内部自调)+Serial，不碰 Wire/显示/语音；
  // on_sync 由 host task 异步跑、s_adv_requested 初值 false 故不会抢跑广播；
  // GATT 服务(ble_gatts_add_svcs)在 init 内完成，业务 createServer 仍在原位。
  BLEDevice::init(bleName);
  resourceMemProbe("after.bleInit");                       // T-120/T-121 BLE controller 分配后水位

  pinMode(0,INPUT_PULLUP);
  deviceControls.bootBegin(digitalRead(0)==LOW,millis());
  touchInit();                                         // v5.2 触摸屏
  batInit();                                           // v6.8 电源芯片（电量）

  // T-137 方案2：屏幕先行点亮，消除语音初始化期间的开机黑屏。
  // 语音初始化（audio_hw_selftest + sr_engine_init 模型加载）是同步阻塞的，
  // 旧顺序把它排在 gfx->begin() 之前，屏幕迟迟不初始化 → 长时间黑屏。
  // 这里只提前"最小点亮集"：canvas framebuffer（约 434KB PSRAM）+ panel + 一帧 logo。
  // iconBuf / imgs / initDoubleBuffer 这些更大的 PSRAM 客户仍留在语音之后（T-117），
  // 避免重演当年"PSRAM 被显示缓冲吃光 → 模型加载 assert"的问题。
  {
    Preferences bootPr;
    bootPr.begin("motonav", true);
    const int earlyQspi = bootPr.getInt("qspi", 40);
    bootBrand = BootAnimation::valid(bootPr.getInt("bootbrand", 0));
    bootPr.end();
    const int useQspi = (earlyQspi == 40 || earlyQspi == 60 || earlyQspi == 80)
                        ? earlyQspi : 40;
    if (!gfx->begin(useQspi * 1000000)) LOGE("early gfx->begin() failed!");
    panel->setBrightness(200);
    initRotSpan();
    uint16_t *earlyFb = gfx->getFramebuffer();
    if (earlyFb) {
      BootAnimation::render(earlyFb, 0, bootBrand);
      gfx->flush();
    }
    LOGI("early display on: qspi=%d bootBrand=%d", useQspi, bootBrand);
  }

  // T-117（方案 B'）：语音初始化提到所有 PSRAM 大客户之前。
  // 当前 setup 顺序里 gfx->begin / iconBuf / imgs[i].show+recv / initDoubleBuffer
  // 会先吃掉数 MB PSRAM，等 mn7_cn 的 model_create 再把权重搬进 PSRAM 时只剩 ~3 MB，
  // 极可能在 dl_matrixq*_copy_to_psram_* 里拿到 NULL 后触发库内部 assert。
  // VoiceProbe 没有这些显示缓冲，PSRAM 余量大得多，所以同一份库/模型不挂。
  // 这里只依赖已经初始化的 Wire（ES7210 走 I2C0）和 Serial，故可安全前置。
  voiceUiInit();
  resourceMemProbe("after.voiceUiInit");                   // T-120 语音 mn7_cn 常驻后的内部 RAM

  // v2.3 读取保存的屏幕数据线速度（默认 40MHz，和官方示例一样）
  {
    Preferences pr;
    pr.begin("motonav", true);
    qspiMHz = pr.getInt("qspi", 40);
    ancsEnabled = pr.getInt("ancson", 1) != 0;                     // PLAN-054：ANCS 开关，默认开
    screenRot = pr.getInt("rot", 0) & 3;                            // v6.2 圆屏方向
    setScreenDeg(pr.getInt("rotd", screenRot * 90), false);         // v6.4 任意角度
    bootBrand = BootAnimation::valid(pr.getInt("bootbrand", 0));
    const int savedDialStyle = pr.getInt("dialstyle", DIAL_CLASSIC);
    const int savedDialRevision = pr.getInt("dialrev", 0);
    // PLAN-065：dialrev=2 编号填平（表情 11→10、删 id=10 别名）。旧 rev<2 需迁移：
    //   旧 11（原表情盘）→ 10；旧 10（原 legacy 别名=渐变速度）→ 8；旧 0~9 原样。
    const bool migrateDialStyle = savedDialRevision < 2;
    if (migrateDialStyle) {
      if (savedDialStyle == 11) dialStyle = DIAL_ROBO_FACE;
      else if (savedDialStyle == 10) dialStyle = DIAL_GRADIENT_SPEED;
      else if (savedDialStyle >= DIAL_CLASSIC && savedDialStyle <= DIAL_DOG)
        dialStyle = savedDialStyle;
      else dialStyle = DIAL_CLASSIC;
    } else {
      dialStyle = (savedDialStyle >= 0 && savedDialStyle < DIAL_COUNT)
          ? savedDialStyle : DIAL_CLASSIC;
    }
    // PLAN-042 巡航布局：默认 1（新示意图布局），越界回落 1
    cruiseLayout = pr.getInt("cruiselayout", 1);
    if (cruiseLayout < 0 || cruiseLayout >= CRUISE_LAYOUT_MAX) cruiseLayout = 1;
    // PLAN-045 巡航背景套系：默认 0（静态背景），越界回落 0
    cruiseBgStyle = pr.getInt("cruisebg", 0);
    if (cruiseBgStyle < 0 || cruiseBgStyle >= CruiseBgSets::COUNT) cruiseBgStyle = 0;
    pageTransitionStyle = pr.getInt("pagetrans", 0);
    if (pageTransitionStyle < 0 || pageTransitionStyle > 1) pageTransitionStyle = 0;
    // PLAN-068：自动关机默认永不；非法 NVS 值一并回落 0
    const uint32_t savedAutoPowerOff = pr.getUInt("autopoweroff", 0);
    autoPowerOffSec = autoPowerOffValid(savedAutoPowerOff) ? savedAutoPowerOff : 0;
    // PLAN-075：屏保默认开启、闲时 60s；非法 NVS 档位回落 60
    ssEnabled = pr.getBool("ssenable", true);
    const uint32_t savedSsIdle = pr.getUInt("ssidle", 60);
    ssIdleSec = ssIdleValid(savedSsIdle) ? savedSsIdle : 60;
    hidMusicMode = pr.getBool("mediahid", false);
    fastFlushOn = pr.getBool("fastf", true);
    logLevelLoad(pr);                                  // 日志级别持久化（默认 warn）
    uint32_t powerSettings=pr.getUInt("powersave",(600UL<<16)|120);
    deviceControls.setPower(powerSettings>>16,powerSettings&0xffff);
    pr.end();
    if (migrateDialStyle) {
      Preferences writePr;
      if (writePr.begin("motonav", false)) {
        writePr.putInt("dialstyle", dialStyle);
        writePr.putInt("dialrev", 2);   // PLAN-065：写回新编号版本，避免下次开机重复迁移
        writePr.end();
      }
    }
    if (qspiMHz != 40 && qspiMHz != 60 && qspiMHz != 80) qspiMHz = 40;
  }
  gInstrumentBegin();
  // T-137 方案2：屏幕已在前面"最小点亮集"处 begin 过，这里不再重复初始化
  // （二次 begin 会重置 panel 并清掉已画好的开机 logo）。仅当早期 begin 失败时兜底。
  if (!gfx->getFramebuffer()) {
    if (!gfx->begin(qspiMHz * 1000000)) LOGE("gfx->begin() failed!");
    panel->setBrightness(200);
  }

  iconBuf = (uint16_t *)ps_malloc(ICON_BUF_W * ICON_BUF_H * 2);   // v1.8.1 图标缓存
  if (!iconBuf) resourceLogAllocFailure("icon-cache", ICON_BUF_W * ICON_BUF_H * 2, MALLOC_CAP_SPIRAM);
  buildRingLut();                                                   // v1.8.3 抗锯齿圆环查找表
  // 地图接收、索引和路线工作区在首批地图数据到达时再申请，避免空闲仪表常驻占用 PSRAM。
  for (int i = 0; i < IMG_SLOTS; i++) {
    imgs[i].show = (uint8_t *)ps_malloc(IMG_MAX);
    imgs[i].recv = (uint8_t *)ps_malloc(IMG_MAX);
    if (!imgs[i].show) resourceLogAllocFailure("text-image-show", IMG_MAX, MALLOC_CAP_SPIRAM);
    if (!imgs[i].recv) resourceLogAllocFailure("text-image-recv", IMG_MAX, MALLOC_CAP_SPIRAM);
    if (!imgs[i].show || !imgs[i].recv) {
      free(imgs[i].show); imgs[i].show = nullptr;
      free(imgs[i].recv); imgs[i].recv = nullptr;
    }
    imgs[i].showW = 0; imgs[i].showH = 0; imgs[i].recvId = -1;
  }

  // Begin with black instead of briefly displaying the waiting page before the intro.
  gfx->fillScreen(0);
  gfx->flush();
  initRotSpan();                                                    // v6.4 任意角度用
  initDoubleBuffer();                                               // v2.2 双缓冲 + 核心 0 刷屏
  resourceMemProbe("after.displayInit");                   // T-120 显示缓冲/iconBuf/imgs 之后
  resourceMarkStage(RESOURCE_STAGE_READY, "ready");

  helperInit();                                                     // v5.7 另一个核心帮忙画底图

  const bool animateBoot=bootBrand != BootAnimation::Off && gfx->getFramebuffer();

  // BLE 先于开机画面启动：蓝牙栈在独立任务里运行，开机动画期间手机就能连接、
  // 配对并发送校时等命令（开机循环里的 pumpRx 消化命令队列），不再串行等待。
  // T-121：BLEDevice::init() 已前置到 setup 开头（见上），此处只做服务注册与广播启动。
  BLEDevice::setMTU(517);     // 允许手机协商大数据包，用来传文字图片
#if defined(CONFIG_NIMBLE_ENABLED)
  // v4.5 允许蓝牙 2M 模式（速度翻倍，手机请求时直接同意）和最长空中数据包（251 字节）
  ble_gap_set_prefered_default_le_phy(BLE_GAP_LE_PHY_1M_MASK | BLE_GAP_LE_PHY_2M_MASK,
                                      BLE_GAP_LE_PHY_1M_MASK | BLE_GAP_LE_PHY_2M_MASK);
  ble_gap_write_sugg_def_data_len(251, 2120);
#endif
  // v6.5 配对验证：圆屏显示 6 位随机配对码（每次配对都换），手机输入；要绑定 + 防中间人 + 安全连接
  {
    BLESecurity *sec = new BLESecurity();                 // 构造时设好“交换加密密钥和身份密钥”（手机换地址也认得出）
    sec->setCapability(ESP_IO_CAP_OUT);                   // 圆屏只能显示，不能输入
    sec->setAuthenticationMode(true, true, true);         // 绑定、防中间人、安全连接
    sec->setPassKey(false);                               // 随机配对码
    sec->regenPassKeyOnConnect(true);                     // 每次配对重新随机
    BLEDevice::setSecurityCallbacks(new SecCB());
  }
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  BLEService *svc = server->createService(SERVICE_UUID);
  BLECharacteristic *rx = svc->createCharacteristic(
    RX_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR
#if defined(CONFIG_NIMBLE_ENABLED)
             | BLECharacteristic::PROPERTY_WRITE_ENC | BLECharacteristic::PROPERTY_WRITE_AUTHEN   // v6.5 必须配对过才能写
#endif
  );
  rx->setCallbacks(new RxCB());
  txChar = svc->createCharacteristic(TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);   // v2.0
  txChar->addDescriptor(new BLE2902());
  svc->start();
  initMediaHid(server);                                // 保留 HID GATT 空壳服务，维持广播/GATT 结构不变
#if MUSIC_CONTROL_ENABLED
  appleMedia.begin();                                  // AMS GAP handler（槽 0）：屏蔽后槽 0 空，不影响 ANCS 槽 1
#endif
  appleAncs.begin();                                   // PLAN-054：ANCS GAP handler 注册到槽 1
  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->addServiceUUID(BLEUUID((uint16_t)0x1812));
  adv->setAppearance(GENERIC_HID);
  adv->setScanResponse(true);
  resourceMemProbe("before.advStart");                     // T-120 广播启动前（GATT/MTU/配对全建好）
  BLEDevice::startAdvertising();

  if (animateBoot) {
    bootSoundBegin();
    uint32_t bootAt = millis();
    // 最短 5 秒；之后继续停在开机画面直到手机校时完成（homeClock.synced()），
    // 最长 30 秒强制进入主界面（手机一直没连上时不至于卡死在开机画面）。
    const uint32_t bootMinMs = 5000, bootMaxMs = 30000;
    while (true) {
      const uint32_t up = millis() - bootAt;
      if (up >= bootMinMs && (homeClock.synced() || up >= bootMaxMs)) break;
      bootSoundTick();
      controlBootTick();
      serialConsoleTick();                               // 开机期间也可用串口命令
      sendPendingAck();                                  // 认证后 0.3/1.5/4s 发"U,1"→ App 收到才发 #TIME 校时
      pumpRx();                                          // 开机期间同步处理蓝牙命令（校时等）
      // 配对码优先：首次配对时 App 在"等待圆屏操作"输入 6 位码，
      // 开机动画必须让位显示配对页，否则手机永远等不到码 → 30s 超时。
      if (pairReq) { pairReq = false; pairOn = true; pairShowAt = millis(); }
      if (pairOn && (pairDone || millis() - pairShowAt > AUTH_TIMEOUT_MS || !bleConnected)) {
        pairOn = false; pairDone = false;
      }
      uint32_t frameAt = millis();
      if (pairOn) drawPairScreen();                      // 配对中显示 6 位码
      else BootAnimation::render(gfx->getFramebuffer(), frameAt - bootAt, bootBrand);
      flushSync();
      uint32_t spent = millis() - frameAt;
      delay(spent < 33 ? 33 - spent : 1);
    }
  }
  drawWaiting(WAIT_NOLINK);
  flushSync();
  needFlush = false;

#if FPS_SELFTEST
  runFpsSelfTest();
#endif
  const MotoNavIpcStackStatus ipc=motoNavIpcStackStatus();
  LOGI("IPC stacks bytes=%lu/%lu free-min=%lu/%lu",
      (unsigned long)ipc.bytes[0],(unsigned long)ipc.bytes[1],
      (unsigned long)ipc.freeMinimum[0],(unsigned long)ipc.freeMinimum[1]);
  idlePowerOffReset(&idlePowerOffTimer, millis());
  if(!animateBoot)bootSoundBegin();
  controlPowerKeyBegin();
  LOGI("MotoNav ready, firmware %s", FW_VERSION);
  // PLAN-077/T-103 已调整：voiceUiInit() 已搬到 setup() 靠前的位置（T-117）。
  // PLAN-052：开机停首页，连上手机后由 App 决定是否进巡航（不再有固件 DEMO 自启）。
}

#include "src/power/Shutdown.h"
#include "src/core/SerialConsole.h"
#include "src/graphics/JunctionOverlay.h"

// 主循环：接收消息、处理输入、调度页面、绘图和推屏。
void loop() {
  voiceUiTick();                                       // PLAN-077：帧首非阻塞消费语音队列（core1→core0）
  bootSoundTick();
  controlSessionTick();
  gStreamSessionTick();
  controlBootTick();
  controlApplyTheme();
  // Move the composed image by at most two pixels every ten awake, idle minutes.
  // This is limited to the normal 0-degree fast-push path and never runs during touch/drag.
  {
    static const int8_t offsets[][2] = {
      {0,0}, {2,0}, {2,2}, {0,2}, {-2,2}, {-2,0}, {-2,-2}, {0,-2}, {2,-2}
    };
    static uint32_t lastShiftAt = 0;
    static uint8_t shiftIndex = 0;
    const uint32_t now = millis();
    if (!lastShiftAt) lastShiftAt = now;
    const bool shiftSafe = fastDev && !deviceControls.asleep && !rotFree && screenRot == 0 &&
                           !touchDown && !dragging && !sliding;
    if (!shiftSafe) lastShiftAt = now;
    else if (uint32_t(now - lastShiftAt) >= 10UL * 60 * 1000) {
      if (flushDone) xSemaphoreTake(flushDone, portMAX_DELAY);
      shiftIndex = (shiftIndex + 1) % (sizeof(offsets) / sizeof(offsets[0]));
      antiBurnShiftX = offsets[shiftIndex][0];
      antiBurnShiftY = offsets[shiftIndex][1];
      if (flushDone) xSemaphoreGive(flushDone);
      lastShiftAt = now;
      needFlush = true;
      frameIsMap = false;
      LOGI("OLED shift x=%d y=%d", antiBurnShiftX, antiBurnShiftY);
    }
  }
  // New phone/connection must opt in again; old Android/iOS clients are unchanged.
  if(rasterBuildingCarryEpoch!=mediaConnectionEpoch) {
    cancelPendingRaster();
    rasterBuildingCarryOn=false;rasterBuildingCarryEpoch=mediaConnectionEpoch;
  }
  homeClock.tick(millis());
#if MUSIC_CONTROL_ENABLED
  hidMediaTick();                                      // press/release without blocking navigation
  static uint32_t lyricConnectionEpoch = 0;
  if (lyricConnectionEpoch != mediaConnectionEpoch) {
    lyricConnectionEpoch = mediaConnectionEpoch; musicLyrics = false; lyricImageGeneration = 0;
    imgs[12].showW = 0; imgs[12].showH = 0; imgs[12].recvId = -1; musicDirty = true;
  }
  appleMedia.tick(bleConnected && bleAuthed && hidMusicMode, bleConnHandle, mediaConnectionEpoch, millis());
#endif // MUSIC_CONTROL_ENABLED
  // PLAN-054：ANCS 与 AMS 共用同一条链路，enabled 不依赖音乐模式；开关由 $ANCS,0/1 控制。
  appleAncs.tick(ancsEnabled && bleConnected && bleAuthed, bleConnHandle, mediaConnectionEpoch, millis());
#if MUSIC_CONTROL_ENABLED
  static int lastControlMask = -1;
  int controlMask = appleMedia.controlMask();
  if (lastControlMask != controlMask) { lastControlMask = controlMask; pendingMediaStatus = String("AMC,") + controlMask; musicDirty = true; LOGI("MEDIA AMS controls=%d", controlMask); }
  if (appleMedia.controlAck) { musicAck = appleMedia.controlAck > 0 ? 9 : 10; appleMedia.controlAck = 0; musicAckUntil = millis() + 2500; musicDirty = true; }
  if (appleMedia.changed) {
    appleMedia.changed = false; musicDirty = true;
    static uint32_t lyricGeneration = 0; static uint16_t lyricTitleRevision = 0, lyricArtistRevision = 0;
    if (lyricGeneration != appleMedia.generation || lyricTitleRevision != appleMedia.values[0].revision || lyricArtistRevision != appleMedia.values[1].revision) {
      lyricImageGeneration = 0;
      lyricGeneration = appleMedia.generation; lyricTitleRevision = appleMedia.values[0].revision; lyricArtistRevision = appleMedia.values[1].revision;
      imgs[12].showW = 0; imgs[12].showH = 0; imgs[12].recvId = -1;
    }
    if (hidMusicMode) { musicHave = appleMedia.available && appleMedia.values[0].text.length(); musicPlaying = appleMedia.playback.known && appleMedia.playback.state == 1; }
  }
  static unsigned long mediaDrawAt = 0;
  if (hidMusicMode && appleMedia.available && millis() - mediaDrawAt >= 1000) { mediaDrawAt = millis(); musicDirty = true; }
#endif // MUSIC_CONTROL_ENABLED
  saveRotIfDue();                                      // v6.4
  // v6.5 连上 60 秒还没通过验证（不是自己的手机）：断开，让自己的手机能连
#if defined(CONFIG_NIMBLE_ENABLED)
  if (bleConnected && !bleAuthed && bleConnHandle != 0xFFFF && millis() - bleConnAt > AUTH_TIMEOUT_MS) {
    ble_gap_terminate(bleConnHandle, BLE_ERR_REM_USER_CONN_TERM);
    bleConnAt = millis();                              // 别每圈都断
  }
#endif
  // 1. 连接状态变化（先处理）；v6.5 通过验证才算连上
  bool conn = bleConnected && bleAuthed;
  if (conn != shownConn) {
    shownConn = conn;
    if (conn) {
      lastRxMs = millis();
      drawWaiting(WAIT_READY);
    } else {
      trafficLightFrame.clear();
      trafficLightLab.clear();
      bool wasNav = inNav;
      resetNavState();
      staleShown = false;
      // PLAN-068：断连瞬间重新计满关机倒计时（也同步刷新休眠/屏保闲时基准）
      idlePowerOffReset(&idlePowerOffTimer, millis());
      drawWaiting(wasNav ? WAIT_LOST : WAIT_NOLINK);   // 导航途中断开 → 红色 LINK LOST
    }
  }

  // 2. 取出队列里的所有消息逐条处理（pumpRx，开机动画期间也在用）
  pumpRx();
  serialConsoleTick();                                   // 串口命令行（$LOG/$REBOOT/$OFF/$BT/$STAT/$HELP）

  pollRasterWork();
  updateStats();
  if (pendingStat.length()) { pendingStat2 = pendingStat; pendingStat = ""; }
  sendPendingAck();                                    // v2.0 地图收齐的确认 / v2.2 帧率

  controlPowerKeyTick();
  touchPoll();
  dialPickerTick();
  slideAnimationTick();
  batPoll();
  idlePowerPollSupply();
  const bool navigating = idlePowerOffNavigationActive(
      bleConnected && bleAuthed, inNav, cruiseOn, navDir == "A");
  const bool interacting = pairOn || pairReq || callOn || touchDown || dragging || sliding || deviceControls.stableBoot;
  const bool knownPower = idlePowerSupply.sampled && idlePowerSupply.valid &&
      uint32_t(millis()-idlePowerSupply.checkedAt)<=1500;
  // PLAN-068：蓝牙认证连接期间永不自动关机；断连后按 App 设定档位计时
  const uint32_t powerOffLimitMs =
      (!conn && autoPowerOffSec) ? (uint32_t)autoPowerOffSec * 1000UL : 0;
  const bool hardOffDue=idlePowerOffDue(&idlePowerOffTimer,millis(),navigating,
      interacting || !knownPower, powerOffLimitMs);
  if(deviceControls.activityWake(navigating,pairOn || pairReq || callOn))controlWake();
  // PLAN-068：外接直供电时不自动屏幕休眠（手动电源键休眠不受影响）
  if(!deviceControls.asleep && knownPower && idlePowerSupply.batteryOnly &&
      deviceControls.sleepDue(millis(),idlePowerOffTimer.since,
      idlePowerSupply.batteryOnly,navigating || interacting))controlSleep();
  screenSaverStateTick(millis());  // PLAN-066：闲时检测（读 idlePowerOffTimer.since，须在 idlePowerOffDue 之后）
  // 驾驶动态 page7 需要 IMU 采样（G 值/轨迹）；答案之书 page8 需要 IMU 摇一摇检测。
  gInstrumentTick(!deviceControls.asleep && (inNav || cruiseOn || page==3 || page==7 || page==8));
  if(!deviceControls.asleep) {
  gInstrumentPageTick();
  // 两个驾驶向 app 的低频驱动（内部自行节流，仅对应页生效）。
  TripComputer::tick(millis());          // 行车电脑：速度梯形积分
  DrivingDynamics::tick(millis());       // 驾驶动态：G 事件去抖计数
  if(page==8) AnswerBook::shakeTick(millis());  // 答案之书：摇一摇检测（须在 IMU 采样后）
  AnswerBook::tick(millis());            // 答案之书：翻页动画状态机（内部判 page）
  Calendar::tick(millis());              // 万年历：每秒检测日期变化（内部判 page/节流）
  if(controlWakeFrame) {
    if(pairOn)drawPairScreen();
    else if(callOn)drawCallScreen();
    else renderPage(page,wxDetail);
  }
  // 资源监控（page 5）：静态页每秒重绘一次刷新 CPU/内存/蓝牙/语音数据。
  if(page == 5 && !sliding) {
    static uint32_t resDrawAt = 0;
    if(millis() - resDrawAt >= 1000) { resDrawAt = millis(); renderPage(5, 0); }
  }
  // PLAN-082：行车电脑（page 6）每秒重绘，跟进速度积分变化。
  if(page == 6 && !sliding) {
    static uint32_t tripDrawAt = 0;
    if(millis() - tripDrawAt >= 1000) { tripDrawAt = millis(); renderPage(6, 0); }
  }
  // PLAN-082：驾驶动态（page 7）每 100ms 重绘，跟进 G 轨迹/峰值/事件。
  if(page == 7 && !sliding) {
    static uint32_t dynDrawAt = 0;
    if(millis() - dynDrawAt >= 100) { dynDrawAt = millis(); renderPage(7, 0); }
  }
  // 3. 进度环动画；小地图模式下连续刷新（v2.2 不再限制帧间隔）
  animateRing();
  // 地图帧原本连续刷新；大箭头画面也按现有帧节奏推进行程环。
  static unsigned long tripDrawAt=0;
  static float tripDrawValue=-1;
  float tripValue=tripFrac();
  if(inNav && progOn && tripOn && !cruiseOn && !ringActive && !staleShown &&
     tripValue>=0 && tripValue!=tripDrawValue && millis()-tripDrawAt>=33) {
    tripDrawAt=millis();tripDrawValue=tripValue;navDirty=true;
  }
  if(tripValue<0)tripDrawValue=-1;
  static bool wasMap = false;
  bool mapNow = inNav && mapModeActive();
  if (mapNow != wasMap) { wasMap = mapNow; navDirty = true; }   // 进出地图模式时整帧重画
  if (mapNow) navDirty = true;

  // T-057：巡航页统一 33ms 置脏（约 30fps），全真数据下保持这一频率。
  // 40MHz QSPI 整屏推屏约 22ms，33ms 是留有余量的可行周期；改 80MHz 后可再加密。
  static uint32_t cruiseRefreshAt = 0;
  if (cruiseOn && inNav && page == 0 && !deviceControls.asleep &&
      millis() - cruiseRefreshAt >= 33) {
    cruiseRefreshAt = millis();
    navDirty = true;
  }
  // PLAN-041：路名超宽时按 100ms 推进跑马灯（函数内部自行判断）
  cruiseRoadTick();

  // 4. 需要时重画导航画面
  // v6.5 配对：整屏显示配对码，配好 / 失败 / 60 秒 / 断开后回到原来的画面
  if (pairReq) {
    pairReq = false;
    if (sliding) dragAbort();
    pairOn = true; pairShowAt = millis();
    drawPairScreen();
  }
  if (pairOn && (pairDone || millis() - pairShowAt > AUTH_TIMEOUT_MS || !bleConnected)) {
    pairOn = false; pairDone = false;
    if (page == 2) musicDirty = true;
    else if (page == 1) wxDirty = true;
    else if (inNav) navDirty = true;
    else drawWaiting(conn ? WAIT_READY : WAIT_NOLINK);
  }
  // PLAN-054：消费 ANCS 通知（来电 → callOn/callNum；其它 → 横幅队列），须在来电页判断之前
  ancsConsume(millis());

  // v5.1 来电：整屏显示（约 12 帧/秒的动画），结束后回到原来的画面
  static bool wasCall = false;
  if (callOn && (millis() - callSeenAt > 120000 || !conn)) callOn = false;      // 2 分钟没消息 / 断开：收起
  if (callOn && sliding) dragAbort();                  // v5.5 拖到一半来电：放弃换页
  if (callOn) {
    static unsigned long lastCallDraw = 0;
    if (millis() - lastCallDraw > 80) { lastCallDraw = millis(); drawCallScreen(); }
    wasCall = true;
  } else if (wasCall) {
    wasCall = false;
    if (page == 2) musicDirty = true;
    else if (page == 1) wxDirty = true;
    else if (inNav) navDirty = true;
    else drawWaiting(conn ? WAIT_READY : WAIT_NOLINK);
  }

  // v7.1 到达特效：来电、配对优先；放完 / 被点掉后回到原来的画面
  static bool wasFx = false;
  if (fxOn && (millis() - fxAt > fxDur || !conn)) fxOn = false;
  if (fxOn) {
    static unsigned long lastFxDraw = 0;
    if (!callOn && !pairOn && page == 0 && !sliding && millis() - lastFxDraw >= 33) {
      lastFxDraw = millis();
      drawArriveFx(millis() - fxAt);
    }
    wasFx = true;
  } else if (wasFx) {
    wasFx = false;
    if (!callOn && !pairOn) {
      if (page == 2) musicDirty = true;
      else if (page == 1) wxDirty = true;
      else if (inNav) navDirty = true;
      else drawWaiting(conn ? WAIT_READY : WAIT_NOLINK);
    }
  }

#if MUSIC_CONTROL_ENABLED
  musicTick();
#endif
  weatherTick();                                       // v5.3 天气页
  if (inNav && navDirty && !fxOn && !callOn && !pairOn && page == 0 && !sliding) {
    drawNavFrame();
    navDirty = false;
  }

  // 5. 导航中长时间收不到任何消息 → 数据中断提示
  // PLAN-052：全真数据——巡航同样依赖 BLE 心跳，超时无条件提示数据中断。
  if (inNav && conn && !fxOn && !callOn && !pairOn && page == 0 && !sliding && !staleShown && millis() - lastRxMs > STALE_MS) {
    staleShown = true;
    drawStaleOverlay();
  }

  // Compose over navigation, never replace the screen or alter route/arrival state.
  const uint32_t lightNow=millis();
  if (!conn || !trafficLightLab.valid(lightNow)) trafficLightLab.clear();
  const bool lightPreview=trafficLightPreviewUntil && (int32_t)(trafficLightPreviewUntil-lightNow)>0;
  if(!lightPreview)trafficLightPreviewUntil=0;
  const bool showLight=(trafficLightLab.valid(lightNow) || trafficLightFrame.valid(lightNow) || lightPreview) && conn && page==0 && !sliding && !pairOn && !callOn && !fxOn && !staleShown;
  static bool lightShown=false;
  static uint32_t lightDrawAt=0;
  // PLAN-066：屏保期间跳过常规表盘/猫动画；退出帧强制重画原表盘（防渐变速度盘去抖留黑）
  // PLAN-083/T-131：语音胶囊靠"下一帧整帧重画"覆盖擦除（drawVoiceCapsule 到期不落笔）。
  // PLAN-084/T-132：灵动岛弹窗全程动画（弹出/波形/收起），动画期 resultId 仍 >=0 即 voiceCapNow=true。
  // Halo / GradientSpeed 属静止表盘，车速与分钟不变时不重画；动画期强制重画才能让波形逐帧跳动，
  // 消失那一帧（voiceJustDismissed）再重画一次覆盖残留。持续重画的表盘收 force=true 无副作用。
  static bool lastVoiceCapShown = false;
  const bool voiceCapNow = voiceCmd.resultId >= 0 && voiceCmd.resultId < VP_WORD_COUNT &&
                           !screenSaverOn && !deviceControls.locked && !sysMenuOn;
  const bool voiceJustDismissed = lastVoiceCapShown && !voiceCapNow;
  if (screenSaverRedrawPending) { drawHomeClock(true); screenSaverRedrawPending = false; }
  else if (!screenSaverOn) { animateCat(); drawHomeClock(voiceJustDismissed || voiceCapNow); }
  lastVoiceCapShown = voiceCapNow;
  if(showLight) {
    if(!lightShown || needFlush || lightNow-lightDrawAt>=200) {
      drawTrafficLightLab(lightNow);lightDrawAt=lightNow;
    }
  } else if(lightShown && !pairOn && !callOn && !fxOn && !sliding) {
    if(page==2)musicDirty=true;
    else if(page==1)wxDirty=true;
    else if(inNav)navDirty=true;
    else drawWaiting(conn ? WAIT_READY : WAIT_NOLINK);
  }
  if(lightShown!=showLight)LOGI("TL OVERLAY visible=%d inNav=%d at=%lu valid=%d conn=%d page=%d sliding=%d pair=%d call=%d fx=%d stale=%d",
    showLight,inNav,lightNow,trafficLightLab.valid(lightNow),conn,page,sliding,pairOn,callOn,fxOn,staleShown);
  lightShown=showLight;

  controlDrawLock();
  drawAncsBanner();                                    // PLAN-054：ANCS 横幅叠加在推屏前（不替换当前页面）
  screenSaverDraw(millis());                           // PLAN-066：屏保最后落笔，覆盖横幅/状态栏，纯黑底+表情
  // PLAN-077：语音识别结果胶囊（3 秒自动消失）。屏保/锁屏/菜单期间不显示，系统菜单仍为最高优先级。
  if (!screenSaverOn && !deviceControls.locked && !sysMenuOn) drawVoiceCapsule();
  drawSysMenu();                                       // PLAN-076/T-099：系统菜单最高优先级，覆盖屏保/横幅/锁标
  // 6. 有变化才把画布推到屏幕（小地图帧异步推送，其他画面同步推送）
  if (needFlush && !sliding) {
    if (frameIsMap) flushAsync();
    else if (dialPickerActive && !dialPickerFullFlushPending && !rotFree && screenRot == 0 &&
             antiBurnShiftX == 0 && antiBurnShiftY == 0) {
      flushRegionSync(64, 362, fbBuf[fbCur]);
    } else flushSync();
    if (dialPickerActive) dialPickerFullFlushPending = false;
    needFlush = false;
    frameIsMap = false;
  }
  if(controlWakeFrame) {
    flushSync();needFlush=false;controlWakeFrame=false;controlFadeAt=millis()-100;
  }
  controlFadeTick();
  } // Screen asleep: transport, instruments and power timers still run.
  if(hardOffDue && knownPower && idlePowerSupply.batteryOnly && !gStream.holdsPower(millis(),bleConnected&&bleAuthed)) {
    bool queued;
    portENTER_CRITICAL(&mux);queued=rxTail!=rxHead;portEXIT_CRITICAL(&mux);
    if(!queued) {
      idlePowerPollSupply(true);
      if(idlePowerSupplyAllowsOff(&idlePowerSupply,millis()) &&
         idlePowerOffDue(&idlePowerOffTimer,millis(),navigating,interacting,
                         powerOffLimitMs))idlePowerOffShutdown();
    }
  }
  controlSendStatus();
  // T-057：巡航页与地图页一样用 1ms 轮询，配合 33ms 置脏跑到约 30fps；其余页面仍 10ms 省电。
  delay(!deviceControls.asleep && inNav && (mapModeActive() || cruiseOn) ? 1 : 10);
}
