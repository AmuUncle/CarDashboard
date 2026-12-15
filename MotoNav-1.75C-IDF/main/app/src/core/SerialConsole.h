#pragma once
// 串口命令行：'$' 前缀本地调试命令，与 BLE 的 '#' 命令互不干扰。
// 双口设计：本项目 Serial=USJ 裸驱动（业务日志），UART0=主 console（ESP_LOG 启动日志），
// 两个物理端口谁都可能被 monitor 接着——所以输入和响应在两口同时生效：
//   USJ 输入：Serial.available()/read()
//   UART0 输入：uart_driver_install 接管 RX（IDF 默认不装驱动、RX 字节没人读）
//   响应输出：Serial.println（USJ 可见）+ ESP_LOGI（UART0 可见）
// 由 MotoNav.ino 在 Shutdown.h 之后包含（用到 idlePowerOffShutdown 与蓝牙状态）；
// serialConsoleTick() 在 FunctionDeclarations.h 声明，setup() 开机循环与 loop() 都可调用。
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include "driver/uart.h"
#include "esp_heap_caps.h"      // $MEM 用 heap_caps_print_heap_info / largest / minEver
#include "../voice/sr_engine.h"  // $VOICE 语音引擎状态
#include "../voice/audio_hw.h"   // $VOICE 麦克风实时电平

#define CONSOLE_MAX 64
char consoleBuf[CONSOLE_MAX];
uint8_t consoleLen = 0;

struct SpeedTestState {
  bool active;
  uint32_t startedAt, durationMs;
  int targetKmh;
  int realSpeedKmh;
  uint32_t realSpeedAt;
};
SpeedTestState speedTest = {};
static void consoleOut(const char *line);
static void consoleOutf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Real #v samples are held aside while the synthetic ramp owns speedKmh.
void speedTestSetRealSpeed(int speed, uint32_t at) {
  if (speedTest.active) {
    speedTest.realSpeedKmh = speed;
    speedTest.realSpeedAt = at;
  } else {
    speedKmh = speed;
    speedAt = at;
  }
}

static void speedTestStart(uint32_t durationMs, int targetKmh) {
  if (!speedTest.active) {
    speedTest.realSpeedKmh = speedKmh;
    speedTest.realSpeedAt = speedAt;
  }
  speedTest.active = true;
  speedTest.startedAt = millis();
  speedTest.durationMs = durationMs;
  speedTest.targetKmh = targetKmh;
  speedKmh = 0;
  speedAt = speedTest.startedAt;
  navDirty = true;
  consoleOutf("SPEEDTEST ramp 0->%d km/h in %lu s; target holds until $SPEEP,STOP",
              targetKmh, (unsigned long)(durationMs / 1000));
}

static void speedTestStop() {
  if (!speedTest.active) { consoleOut("SPEEDTEST not active"); return; }
  const uint32_t now = millis();
  speedTest.active = false;
  if (speedTest.realSpeedKmh >= 0 && (uint32_t)(now - speedTest.realSpeedAt) < 5000) {
    speedKmh = speedTest.realSpeedKmh;
    speedAt = speedTest.realSpeedAt;
  } else {
    speedKmh = -1;
    speedAt = 0;
  }
  navDirty = true;
  consoleOutf("SPEEDTEST stopped; restored real speed=%d", speedKmh);
}

static void speedTestTick() {
  if (!speedTest.active) return;
  const uint32_t now = millis();
  const uint32_t elapsed = now - speedTest.startedAt;
  const float progress = elapsed >= speedTest.durationMs
      ? 1.0f : elapsed / (float)speedTest.durationMs;
  const int simulated = (int)(speedTest.targetKmh * progress + 0.5f);
  if (simulated != speedKmh) navDirty = true;
  speedKmh = simulated;
  speedAt = now; // Keeps the held target valid until the explicit STOP command.
}

static bool consoleIsSpeedTestCommand(const char *cmd) {
  return !strncmp(cmd, "$SPEEP,", 7) || !strncmp(cmd, "$SPEED,", 7);
}

static bool consoleParseSpeedTest(const char *cmd, uint32_t &durationMs, int &targetKmh) {
  const char *comma = strchr(cmd, ',');
  if (!comma) return false;
  const char *secondsText = comma + 1;
  char *end = nullptr;
  const long seconds = strtol(secondsText, &end, 10);
  if (end == secondsText || *end != ',') return false;
  const char *targetText = end + 1;
  const long target = strtol(targetText, &end, 10);
  if (end == targetText || *end != '\0' || seconds < 1 || seconds > 120 || target < 0 || target > 999) return false;
  durationMs = (uint32_t)seconds * 1000UL;
  targetKmh = (int)target;
  return true;
}

static bool consoleUart0Ready = false;      // UART0 RX 驱动只装一次
// 临时诊断：每条输入路径首次收到字节时打一行（定位 monitor 该接哪个口后删除）
static bool consoleRxSeenUsj = false, consoleRxSeenUart0 = false;

// 双口输出一行：USJ 直出，UART0 走 ESP_LOGI（与启动日志同格式，monitor 里可见）
static void consoleOut(const char *line) {
  Serial.println(line);
  if (consoleUart0Ready) ESP_LOGI("console", "%s", line);
}
static void consoleOutf(const char *fmt, ...) {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  consoleOut(line);
}

void serialConsolePrintHelp() {
  consoleOut("$LOG,n   set level 0=err 1=warn 2=info 3=debug");
  consoleOut("$LOG?    show level");
  consoleOut("$QSPI,n  set display QSPI clock 40/60/80 MHz (restarts)");
  consoleOut("$QSPI?   show active display QSPI clock");
  consoleOut("$TRANS,n set page transition 0=layered 1=desktop (saved)");
  consoleOut("$TRANS?  show active page transition");
  consoleOut("$REBOOT  restart");
  consoleOut("$OFF     power off");
  consoleOut("$BT      bluetooth status");
  consoleOut("$ANCS,n   iOS notifications 0=off 1=on (saved)");
  consoleOut("$ANCS     show ANCS status");
  consoleOut("$LAYOUT,n set cruise layout 0=classic 1=new (saved)");
  consoleOut("$BG,n     set cruise background set 0=static 1=anim (saved)");
  consoleOut("$STAT    heap/uptime/flush stats");
  consoleOut("$MEM     heap detail: free/largest/minEver + per-bin + DMA/IRAM/RTC");
  consoleOut("$MEMDUMP internal heap block-by-block (UART0 console only)");
  consoleOut("$VOICE   voice service health: engine/tasks/mic/wake/cmd (run twice 5s apart)");
  consoleOut("$VP,n     inject voice id (0=wake; 8/9/10=cruise ON/OFF/dial NEXT, drive real business)");
  consoleOut("$VPSET    show current voice sensitivity (wake/cmd threshold, mic gain)");
  consoleOut("$VPSET,wake,0.55  wake threshold 0.40..0.9999 (lower=more sensitive)");
  consoleOut("$VPSET,cmd,20     cmd threshold 1..99 percent (lower=more sensitive)");
  consoleOut("$VPSET,gain,30    mic gain 0..48 dB (higher=more sensitive; RAM only)");
  consoleOut("$SPEEP,10,150  ramp speed 0->150 km/h in 10s (also $SPEED)");
  consoleOut("$SPEEP,STOP    stop simulation and restore live speed");
  consoleOut("$HELP    this list");
}

void serialConsoleExec(const char *cmd) {
  if (cmd[0] != '$') { consoleOut("ERR: commands start with $ ($HELP for list)"); return; }
  if (!strncmp(cmd, "$LOG,", 5)) {
    const char *p = cmd + 5;
    if (*p >= '0' && *p <= '3' && !p[1]) {
      logLevel = (uint8_t)(*p - '0');
      logLevelSave(logLevel);
      consoleOutf("LOG level=%u (%s) saved, active after reboot", logLevel,
                  logLevel == LOG_ERROR ? "error" : logLevel == LOG_WARN ? "warn" : logLevel == LOG_INFO ? "info" : "debug");
    } else consoleOut("ERR: use $LOG,0..3");
    return;
  }
  if (!strcmp(cmd, "$LOG?")) {
    consoleOutf("LOG level=%u (%s)", logLevel,
                logLevel == LOG_ERROR ? "error" : logLevel == LOG_WARN ? "warn" : logLevel == LOG_INFO ? "info" : "debug");
    return;
  }
  if (!strncmp(cmd, "$TRANS,", 7)) {
    char *end = nullptr;
    const long id = strtol(cmd + 7, &end, 10);
    if (end == cmd + 7 || *end != '\0' || id < 0 || id > 1) {
      consoleOut("ERR: use $TRANS,0 or $TRANS,1");
    } else {
      pageTransitionStyle = (int)id;
      Preferences pr;
      bool saved = pr.begin("motonav", false);
      if (saved) { saved = pr.putInt("pagetrans", (int)id) == sizeof(int32_t); pr.end(); }
      consoleOutf("TRANS=%d (%s), %s", pageTransitionStyle,
                  pageTransitionStyle == 0 ? "layered" : "desktop",
                  saved ? "saved" : "save failed");
    }
    return;
  }
  if (!strcmp(cmd, "$TRANS?")) {
    consoleOutf("TRANS=%d (%s)", pageTransitionStyle,
                pageTransitionStyle == 0 ? "layered" : "desktop");
    return;
  }
  if (!strncmp(cmd, "$QSPI,", 6)) {
    char *end = nullptr;
    const long mhz = strtol(cmd + 6, &end, 10);
    if (end == cmd + 6 || *end != '\0' || (mhz != 40 && mhz != 60 && mhz != 80)) {
      consoleOut("ERR: use $QSPI,40 or $QSPI,60 or $QSPI,80");
    } else if (mhz == qspiMHz) {
      consoleOutf("QSPI already %ld MHz", mhz);
    } else {
      consoleOutf("QSPI %d -> %ld MHz; saving and restarting", qspiMHz, mhz);
      saveAndRestart("qspi", (int)mhz, false);
    }
    return;
  }
  if (!strcmp(cmd, "$QSPI?")) {
    consoleOutf("QSPI active=%d MHz", qspiMHz);
    return;
  }
  if (!strcmp(cmd, "$REBOOT")) { LOGI("reboot requested via serial"); delay(100); esp_rom_printf("[RST] SerialConsole.h:199 $REBOOT\r\n"); ESP.restart(); return; }
  if (!strcmp(cmd, "$OFF")) { LOGI("power off requested via serial"); idlePowerOffShutdown(); return; }
  if (!strcmp(cmd, "$BT")) {
    consoleOutf("BT connected=%d authed=%d name=%s handle=%u connAt=%lu uptimeMs=%lu mediaEpoch=%u",
                (int)bleConnected, (int)bleAuthed, bleName.c_str(),
                (unsigned)bleConnHandle, (unsigned long)bleConnAt,
                (unsigned long)(bleConnected ? millis() - bleConnAt : 0), (unsigned)mediaConnectionEpoch);
    return;
  }
  // PLAN-054：iOS ANCS 开关（NVS 持久化，默认开）；$ANCS 查询链路状态便于不开 iPhone 设置也能排障。
  if (!strncmp(cmd, "$ANCS,", 6)) {
    char *end = nullptr;
    const long id = strtol(cmd + 6, &end, 10);
    if (end != cmd + 6 && *end == '\0' && (id == 0 || id == 1)) {
      ancsEnabled = (id != 0);
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putInt("ancson", (int)id); pr.end(); }
      if (!ancsEnabled) appleAncs.invalidate(millis());
      consoleOutf("ANCS=%d saved (effective next tick)", (int)id);
    } else consoleOut("ERR: use $ANCS,0 or $ANCS,1");
    return;
  }
  if (!strcmp(cmd, "$ANCS")) {
    consoleOutf("ANCS enabled=%d available=%d gen=%u pending/svc: iPhone needs 'Show Notifications' ON in Bluetooth settings",
                (int)ancsEnabled, (int)appleAncs.available, (unsigned)appleAncs.generation);
    return;
  }
  // 巡航布局切换（与 BLE 的 #LAYOUT,n 同语义）：0=经典 1=新布局，写 NVS 持久化。
  if (!strncmp(cmd, "$LAYOUT,", 8)) {
    char *end = nullptr;
    const long id = strtol(cmd + 8, &end, 10);
    if (end != cmd + 8 && *end == '\0' && id >= 0 && id < CRUISE_LAYOUT_MAX) {
      cruiseLayout = (int)id;
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putInt("cruiselayout", (int)id); pr.end(); }
      cruiseRoadResetScroll();
      navDirty = true;
      consoleOutf("LAYOUT=%d saved", (int)id);
    } else {
      consoleOutf("ERR: use $LAYOUT,0..%d (now %d)", CRUISE_LAYOUT_MAX - 1, cruiseLayout);
    }
    return;
  }
  // 巡航背景套系切换（与 BLE 的 #BG,n 同语义）：0=静态 1=四帧动图，写 NVS 持久化。
  if (!strncmp(cmd, "$BG,", 4)) {
    char *end = nullptr;
    const long id = strtol(cmd + 4, &end, 10);
    if (end != cmd + 4 && *end == '\0' && id >= 0 && id < CruiseBgSets::COUNT) {
      cruiseBgStyle = (int)id;
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putInt("cruisebg", (int)id); pr.end(); }
      navDirty = true;
      consoleOutf("BG=%d saved", (int)id);
    } else {
      consoleOutf("ERR: use $BG,0..%d (now %d)", CruiseBgSets::COUNT - 1, cruiseBgStyle);
    }
    return;
  }
  if (!strcmp(cmd, "$VOICE")) {
    // T-123：语音服务五环节体检，一条命令定位"喊了没反应"卡在哪一环。
    // 频率建议：间隔 5 秒跑两次，看 feed/fetch 帧数与 RMS 是否在动（它们是累计/滑动值）。
    vp_sr_status_t st;
    sr_engine_get_status(&st);
    double rms[4] = {0, 0, 0, 0};
    audio_hw_last_rms(rms);
    consoleOutf("VOICE engine init=%d listen=%d ch=%d chunks feed=%d fetch=%d mn=%d",
                st.init_done, st.listening, st.channels,
                st.feed_chunk, st.fetch_chunk, st.mn_chunk);
    consoleOutf("VOICE tasks  feed=%s fetch=%s feedFrames=%u fetchFrames=%u",
                st.feed_alive ? "alive" : "DEAD", st.fetch_alive ? "alive" : "DEAD",
                (unsigned)st.feed_frames, (unsigned)st.fetch_frames);
    consoleOutf("VOICE mic    rmsCh0=%.1f rmsCh1=%.1f (speak now; value updates ~1s)",
                rms[0], rms[1]);
    consoleOutf("VOICE events wake=%u cmd=%u timeout=%u",
                (unsigned)st.wake_cnt, (unsigned)st.cmd_cnt, (unsigned)st.timeout_cnt);
    // T-124: UI 链路三级计数，定位"识别到了但屏幕没弹胶囊"的断点。
    {
        uint32_t enq=0, drop=0, deq=0, draw=0, shownAt=0;
        int rid = -2;
        voiceUiProbe(&enq, &drop, &deq, &draw, &rid, &shownAt);
        const uint32_t ageMs = (rid >= 0 && shownAt) ? (millis() - shownAt) : 0;
        consoleOutf("VOICE ui     cbEnq=%u cbDrop=%u uiDeq=%u draw=%u act=%u resultId=%d ageMs=%lu",
                    (unsigned)enq, (unsigned)drop, (unsigned)deq, (unsigned)draw,
                    (unsigned)voiceUiActionCount(), rid, (unsigned long)ageMs);
        if (st.wake_cnt + st.cmd_cnt > 0 && enq == 0) {
            consoleOut("VOICE => UI BREAK at callback: events fired but none enqueued");
        } else if (enq > 0 && deq == 0) {
            consoleOut("VOICE => UI BREAK at loop: queue not consumed (voiceUiTick?)");
        } else if (deq > 0 && draw == 0) {
            consoleOut("VOICE => UI BREAK at draw: result consumed but capsule not painted");
        } else if (draw > 0 && rid < 0) {
            consoleOut("VOICE => capsule was drawn (expired by now); check screen visually");
        }
    }
    // 直接给出下一步建议，避免用户对着数字猜。
    if (!st.init_done) {
      consoleOut("VOICE => engine NOT ready: check [SRINIT] stage logs");
    } else if (!st.feed_alive || !st.fetch_alive) {
      consoleOut("VOICE => task dead: SR tasks stopped, check reboot/PANIC logs");
    } else if (st.feed_frames == 0 || st.fetch_frames == 0) {
      consoleOut("VOICE => no frames: mic FIFO not feeding, check ES7210/I2S [RMS] logs");
    } else if (rms[0] < 5.0 && rms[1] < 5.0) {
      consoleOut("VOICE => mic quiet: speak closer/louder; if still 0 check mic gain/wiring");
    } else {
      consoleOut("VOICE => pipeline healthy: say 'ni hao xiao xin', expect wake>=1 then [CMD]");
    }
    return;
  }
  if (!strcmp(cmd, "$STAT")) {
    // 本项目 ESPClass 未暴露 heap 方法，直接用 IDF heap_caps API（与 RadarEffects/RenderSelfTest 一致）
    // psramLargest = 最大连续空闲块：判断"还能不能分配"看这个，free 总量会被碎片骗。
    consoleOutf("STAT heap=%u/%u psram=%u/%u uptime=%lu flushFrames=%lu flushAvgMs=%lu psramLargest=%u",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
                (unsigned long)millis(), (unsigned long)flushCnt,
                (unsigned long)(flushCnt ? flushMsAcc / flushCnt : 0),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    return;
  }
  if (!strcmp(cmd, "$MEM")) {
    // 内存体检：free 是"还剩多少"，largest 是"一次最多能给多少"，minEver 是开机以来最低水位。
    // 三个一起看才能区分「真的没内存」和「总量够但碎成小块」。
    consoleOutf("MEM stage=%s seen=0x%02X", resourceLatestStage, resourceStagesSeen);
    consoleOutf("MEM display=%s mapStorage=%s mapInitFailed=%d",
                displayPipelineModeName(), mapResourcesReady ? "ready" : "lazy/unavailable", (int)mapInitFailed);
    consoleOutf("MEM psram free=%u total=%u largest=%u minEver=%u",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    consoleOutf("MEM int8  free=%u total=%u largest=%u minEver=%u",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
    // T-120 内部 RAM 归属细分：DMA/IRAM/RTC 分列，定位 BLE controller 缓冲到底吃掉哪一类。
    consoleOutf("MEM intDMA free=%u total=%u largest=%u minEver=%u",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA));
    consoleOutf("MEM int32 free=%u total=%u largest=%u (IRAM+DRAM)",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_32BIT),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_32BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_32BIT));
    consoleOutf("MEM rtc   free=%u total=%u",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_RTCRAM),
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_RTCRAM));
    // 分档明细：每个 size class 的空闲量与最大块。只有 UART0(monitor) 可见（printf 直出）。
    heap_caps_print_heap_info(MALLOC_CAP_SPIRAM);
    heap_caps_print_heap_info(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    return;
  }
  if (!strcmp(cmd, "$MEMDUMP")) {
    // T-120 逐块内部 RAM 明细：输出每个 heap block 的地址/大小/占用态，定位大块占用者。
    // heap_caps_dump 走 stdout(UART0 console)，只在接 UART0 的 monitor 上可见。
    consoleOut("MEMDUMP internal|8BIT blocks follow (UART0):");
    heap_caps_dump(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    return;
  }
  if (!strncmp(cmd, "$VP,", 4)) {
    // T-124: 手动注入语音事件到 UI 队列，绕过麦克风/识别，直接验证胶囊显示链路。
    // T-127: 8/9/10 现在会真正驱动业务（开/关巡航、切表盘），不再只是弹胶囊。
    char *end = nullptr;
    const long id = strtol(cmd + 4, &end, 10);
    if (end == cmd + 4 || *end != '\0' || id < 0 || id >= VP_WORD_COUNT) {
      consoleOutf("ERR: use $VP,0..%d (8=cruise ON, 9=OFF, 10=dial NEXT)", VP_WORD_COUNT - 1);
    } else {
      int rc = voiceUiInject((int)id);
      consoleOutf("VP inject id=%ld rc=%d; capsule 3s%s", id, rc,
                  (id == 8 || id == 9 || id == 10) ? " + REAL business applied" : "");
    }
    return;
  }
  if (!strcmp(cmd, "$VPSET") || !strncmp(cmd, "$VPSET,", 7)) {
    // T-125: 运行时灵敏度调节。三个参数底层都是运行时 API，改动只写 RAM，重启恢复默认。
    float wake_th = 0.0f;
    int   cmd_pct = 0;
    sr_engine_get_thresholds(&wake_th, &cmd_pct);
    if (!strcmp(cmd, "$VPSET")) {
      consoleOutf("VPSET wake=%s cmd=%d%% micGain=%.1fdB (RAM only, reboot restores defaults)",
                  wake_th > 0.0f ? "custom" : "model-default", cmd_pct,
                  (double)audio_hw_get_gain());
      return;
    }
    const char *arg = cmd + 7;  // 跳过 "$VPSET,"
    if (!strncmp(arg, "wake,", 5)) {
      char *end = nullptr;
      float v = strtof(arg + 5, &end);
      if (end == arg + 5 || *end != '\0') {
        consoleOut("ERR: use $VPSET,wake,0.40..0.9999");
      } else {
        int rc = sr_engine_set_wake_threshold(v);
        consoleOutf("VPSET wake %.4f rc=%d", (double)v, rc);
      }
    } else if (!strncmp(arg, "cmd,", 4)) {
      char *end = nullptr;
      long v = strtol(arg + 4, &end, 10);
      if (end == arg + 4 || *end != '\0') {
        consoleOut("ERR: use $VPSET,cmd,1..99");
      } else {
        int rc = sr_engine_set_cmd_threshold((int)v);
        consoleOutf("VPSET cmd %ld%% rc=%d", v, rc);
      }
    } else if (!strncmp(arg, "gain,", 5)) {
      char *end = nullptr;
      float v = strtof(arg + 5, &end);
      if (end == arg + 5 || *end != '\0') {
        consoleOut("ERR: use $VPSET,gain,0..48");
      } else {
        int rc = (int)audio_hw_set_gain(v);
        consoleOutf("VPSET gain %.1fdB rc=%d", (double)v, rc);
      }
    } else {
      consoleOut("ERR: use $VPSET[,wake,x][,cmd,x][,gain,x]");
    }
    return;
  }
  if (!strcmp(cmd, "$HELP")) { serialConsolePrintHelp(); return; }
  if (consoleIsSpeedTestCommand(cmd)) {
    const char *args = strchr(cmd, ',') + 1;
    if (!strcmp(args, "STOP")) { speedTestStop(); return; }
    uint32_t durationMs = 0;
    int targetKmh = 0;
    if (!consoleParseSpeedTest(cmd, durationMs, targetKmh)) {
      consoleOut("ERR: use $SPEEP,<seconds 1..120>,<km/h 0..999> or $SPEEP,STOP");
      return;
    }
    speedTestStart(durationMs, targetKmh);
    return;
  }
  consoleOut("ERR unknown command, $HELP for list");
}

// 唯一的串口输入消费者（loop 不再调用 gInstrumentSerialTick，否则字符会被它先吃掉）。
// 交互行为对齐 HaloCore hc_loop（退格/控制字符过滤/回显/提示符）。
static void consoleWrite2(const char *s) {
  Serial.write(s);                                   // s 为 \0 结尾字符串
  if (consoleUart0Ready) uart_write_bytes(UART_NUM_0, s, strlen(s));
}
static void consolePrompt() { consoleWrite2("> "); }

static void consoleFeedChar(char c) {
  if (c == '\n' || c == '\r') {                      // HaloCore：\n 与 \r 都视为 Enter
    consoleBuf[consoleLen] = 0;
    consoleWrite2("\r\n");
    if (consoleLen == 3 && !memcmp(consoleBuf, "#GD", 3)) {
      gDiagnosticUntil = millis() + 15000; gDiagnostic(true);   // 旧 G 仪表诊断开关，行为与原 gInstrumentSerialTick 一致
    } else if (consoleLen) {
      serialConsoleExec(consoleBuf);
    }
    consoleLen = 0;
    consolePrompt();
    return;
  }
  if (c == 0x08 || c == 0x7f) {                      // Backspace / DEL：删一格并回显擦除
    if (consoleLen) { consoleLen--; consoleWrite2("\b \b"); }
    return;
  }
  if ((uint8_t)c < 0x20) return;                     // 其余控制字符（方向键、Ctrl-*）忽略
  Serial.write((uint8_t)c);                                          // USJ 回显（单字节，显式长度）
  if (consoleUart0Ready) uart_write_bytes(UART_NUM_0, &c, 1);        // UART0 回显
  if (consoleLen < CONSOLE_MAX - 1) consoleBuf[consoleLen++] = c;
  else { consoleLen = 0; consoleOut("ERR: line too long"); consolePrompt(); }
}

void serialConsoleTick() {
  speedTestTick();
  if (!consoleUart0Ready) {
    // 接管 UART0 主 console 的 RX：IDF 默认不装 RX 驱动，monitor 敲进来的字节没人读。
    // TX 仍由 ESP_LOG 正常使用（走 FIFO 写），互不影响。懒加载一次即可。
    esp_err_t uerr = ESP_OK;
    if (!uart_is_driver_installed(UART_NUM_0)) {
      uerr = uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0);
      if (uerr == ESP_OK) uart_set_baudrate(UART_NUM_0, 115200);
    }
    consoleUart0Ready = true;
    // 自证横幅：带编译时间戳。烧录重启后若 monitor 里看不到这条 → 跑的还是旧固件；
    // 看得到但命令仍无响应 → 把这行内容发我（含 install 错误码）。
    consoleOutf("CONSOLE init uart0rx=%s built=%s %s",
                esp_err_to_name(uerr), __DATE__, __TIME__);
    consolePrompt();
  }
  while (Serial.available()) {
    if (!consoleRxSeenUsj) { consoleRxSeenUsj = true; consoleOutf("console: first RX via USJ(Serial) — commands work here"); }
    consoleFeedChar((char)Serial.read());                              // USJ 输入
  }
  if (consoleUart0Ready) {
    uint8_t tmp[32];
    int n = uart_read_bytes(UART_NUM_0, tmp, sizeof(tmp), 0);          // UART0 输入（非阻塞）
    if (n > 0 && !consoleRxSeenUart0) { consoleRxSeenUart0 = true; consoleOutf("console: first RX via UART0 — commands work here"); }
    for (int i = 0; i < n; i++) consoleFeedChar((char)tmp[i]);
  }
}
