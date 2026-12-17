#pragma once
// 导航状态重置、文字命令和总消息入口。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
void resetNavState() {
  cancelPendingRaster();
  rasterReleaseBuffers();
  mapReleaseResources();
  resourceMarkStage(0, "map-released");
  trafficLightFrame.clear();trafficLightLab.clear();
  if (idlePowerOffNavigationActive(true, inNav, cruiseOn, navDir == "A"))
    idlePowerOffReset(&idlePowerOffTimer, millis());
  inNav = false;
  tripOn = false; lightDist = -1;                       // v3.1
  mapCamN = 0;                                          // v3.5
  ghostN = 0;                                           // v4.4
  cruiseOn = false;                                     // v4.8
  trafN = 0; rerouteAt = 0; fasterAt = 0; gpsWeak = false;   // v5.0
  speedTestSetRealSpeed(-1, 0);
  gpsValid = false; gpsAt = 0; gpsCourse = -1; gpsAcc = -1;   // v7.13 断开/清屏：位置一并失效
  hasCam = false;
  laneN = 0;
  ringActive = false; ringDir = "";
  cruiseExitConfirm = false;                             // PLAN-070/T-093：导航重置时清确认弹层（App 发 C 与板端确认两条路径共用）
  for (int i = 0; i < 3; i++) { imgs[i].showW = 0; imgs[i].showH = 0; imgs[i].recvId = -1; }   // v5.3 天气栏 3、4 留着
}

// T-138 扩展点：开启巡航时，当前页是否允许自动跳回主页（page 0）显示巡航界面。
// 默认所有页面都跳回。将来若某个应用打开后不希望被巡航自动打断（需要留在前台），
// 只需在此增加一个 case 返回 false，无需改动 cruiseStart() 本身。
bool cruiseAutoHomeAllowed(int p) {
  switch (p) {
    // case 7: return false;   // 示例：驾驶动态页若需保持前台，放开此行
    default: return true;
  }
}

// T-127 巡航开启公共入口：把原 #z,1 的内联逻辑原样搬出，供 BLE 与语音「开启巡航」共用。
// 注意 cruiseOn=true 必须由本函数设置（原路径在 #z 分支先赋值再判断，抽取后不能丢）。
void cruiseStart() {
  cruiseOn = true;
  dialDogRelease();
  inNav = true; navDir = "S"; navDist = 0; ringActive = false; tripOn = false; laneN = 0;
  cruiseDistM = 0; cruiseDurS = 0; cruiseRoadTxt[0] = 0; cruiseWarnTxt[0] = 0;  // PLAN-034 新一段巡航清空精简仪表文本
  navDirty = true;

  // T-138：从应用页/其他非主页开启巡航时，按扩展点决定是否自动跳回主页。
  // 只置状态标志，由主循环下一帧统一整帧重画巡航仪表（不在命令回调里直接绘制，
  // 避免开机循环 pumpRx 阶段画布未就绪时误画）。
  if (page != 0 && cruiseAutoHomeAllowed(page)) {
    if (dragging || sliding) dragAbort();        // 清残留滑动，释放画布锁/输出块
    AppCenter::resetOnLeave();                    // 清应用中心选中/缩小态
    page = 0;
    onWaitScreen = false;                         // 巡航页非待机首页
    navDirty = true;
    needFlush = true;
  }
}

// T-135：语音「开启巡航」不再板端自动进巡航，改为发 T,CS 请求 App 启动高德巡航引擎。
// App startCruise() 成功后会回 #z,1 → cruiseStart() 板子才真正进巡航页，从而保证路名/预警/里程数据齐备。
// 与关闭对称（关闭是 cruiseExit 发 T,CE）；BLE 未连/未认证时 sendPendingAck 自然不发。
void cruiseStartRequest() {
  pendingEvt = "T,CS";
}

// PLAN-069/T-092：板端主动退出巡航。走与 App 发 "C" 等价的完整清理，不能只用 "#z,0"
// （后者不清 inNav、不回首页，会让板子卡在半巡航态）。与 "C" 路径的唯一差别是额外发 T,CE 通知 App。
void cruiseExit() {
  if (!cruiseOn && !inNav) return;
  stopArriveFx(); progReset();
  resetNavState();                                       // 清 inNav/cruiseOn + 释放地图/栅格资源 + 重置导航计时（含清确认弹层）
  cruiseRoadResetScroll();                               // 复位巡航路名滚动（幂等）
  pendingEvt = "T,CE";                                   // 通知 App 结束本次巡航会话（BLE 未连时 sendPendingAck 自然不发）
  drawWaiting(bleConnected && bleAuthed ? WAIT_READY : WAIT_NOLINK);
  needFlush = true;
}

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return 0xF;
}

// PLAN-068：严格解析 "#AUTOFF,n"；拒绝空串、非数字、尾字符与非法档位。
static bool parseAutoPowerOff(const String &m, uint32_t &sec) {
  if (!m.startsWith("#AUTOFF,")) return false;
  const String tail = m.substring(8);
  if (!tail.length() || tail.length() > 5) return false;
  uint32_t value = 0;
  for (unsigned i = 0; i < tail.length(); i++) {
    const char c = tail.charAt(i);
    if (c < '0' || c > '9') return false;
    value = value * 10 + (uint32_t)(c - '0');
    if (value > 10800) return false;
  }
  if (!autoPowerOffValid(value)) return false;
  sec = value;
  return true;
}

// PLAN-075：严格解析 "#SS,<0|1>,<sec>"；拒绝空串、非数字、尾字符与非法档位。
static bool parseScreenSaver(const String &m, bool &enabled, uint32_t &sec) {
  if (!m.startsWith("#SS,")) return false;
  const String tail = m.substring(4);
  const int comma = tail.indexOf(',');
  if (comma < 1) return false;
  const String enStr = tail.substring(0, comma), secStr = tail.substring(comma + 1);
  if (enStr.length() != 1 || (enStr.charAt(0) != '0' && enStr.charAt(0) != '1')) return false;
  if (!secStr.length() || secStr.length() > 3) return false;
  uint32_t value = 0;
  for (unsigned i = 0; i < secStr.length(); i++) {
    const char c = secStr.charAt(i);
    if (c < '0' || c > '9') return false;
    value = value * 10 + (uint32_t)(c - '0');
  }
  if (!ssIdleValid(value)) return false;
  enabled = (enStr.charAt(0) == '1');
  sec = value;
  return true;
}

// 处理文字类消息
void handleText(const String &m) {
  if(controlCommand(m))return;
  String instrumentReply=bootSoundCommand(m);
  if(!instrumentReply.length())instrumentReply=gInstrumentCommand(m);
  if(instrumentReply.length()){pendingInstrumentStatus=instrumentReply;return;}
  if(m=="#BC,1" || m=="#BC,0") {setRasterBuildingCarry(m=="#BC,1");return;}
  if(m.startsWith("#TIME,")) {
    if(homeClock.receive(m.c_str(),millis())) {
      drawHomeClock();
      LOGI("CLOCK sync time=%s date=%s",homeClockTime,homeClockDate);
    }
    return;
  }
  if(m.startsWith("#TLA,")) {
    const int previous=trafficLightFrame.key;
    const bool accepted=trafficLightFrame.receive(m.c_str(),millis());
    if(!accepted || !trafficLightFrame.valid(millis()) || previous!=trafficLightFrame.key)trafficLightLab.clear();
    return;
  }
  if(m=="#TLP,1") {
    trafficLightPreviewUntil=millis()+5000;
    LOGD("TL LAYOUT PREVIEW placeholders-only duration=5000");
    return;
  }
  if (m.startsWith("#TL,") || m.startsWith("#TLS,")) {
    LOGD("TL WIRE at=%lu %s",millis(),m.c_str());
    bool accepted=trafficLightLab.receive(m.c_str(), millis());
    LOGD("TL JUNCTION RX accepted=%d source=%d count=%u left=%d straight=%d right=%d other=%d",
      accepted,trafficLightLab.source,trafficLightLab.count(millis()),trafficLightLab.phases[0].valid(millis()),
      trafficLightLab.phases[1].valid(millis()),trafficLightLab.phases[2].valid(millis()),trafficLightLab.phases[3].valid(millis()));
    return;
  }
#if MUSIC_CONTROL_ENABLED
  if (m.startsWith("#LY,")) {
    unsigned long gen = 0; unsigned title = 0, artist = 0;
    if (sscanf(m.c_str(), "#LY,%lu,%u,%u", &gen, &title, &artist) == 3 && gen == appleMedia.generation &&
        title == appleMedia.values[0].revision && artist == appleMedia.values[1].revision) {
      lyricImageGeneration = gen; lyricImageTitleRevision = title; lyricImageArtistRevision = artist;
    } else { lyricImageGeneration = 0; imgs[12].showW = 0; imgs[12].showH = 0; imgs[12].recvId = -1; }
    return;
  }
  if (m == "#ML,0" || m == "#ML,1") {
    bool wasEnabled = musicLyrics;
    musicLyrics = m == "#ML,1";
    if (!musicLyrics) {
      lyricImageGeneration = 0; imgs[12].showW = 0; imgs[12].showH = 0; imgs[12].recvId = -1; imgs[12].recvMask = 0; imgs[12].recvParts = 0;
      // Older companion renderers may have put lyrics in the artist bitmap.
      // Ask for a fresh title/artist once per connection or on an actual OFF transition.
      static uint32_t refreshedEpoch = 0xffffffff;
      if (wasEnabled || refreshedEpoch != mediaConnectionEpoch) {
        refreshedEpoch = mediaConnectionEpoch;
        imgs[6].showW = 0; imgs[6].showH = 0; imgs[6].recvId = -1; pendingEvt = "T,M,Q";
      }
    }
    pendingLyricsStatus = String("ML,") + (musicLyrics ? 1 : 0);
    LOGI("MEDIA LYRICS enabled=%d", musicLyrics);
    musicDirty = true; return;
  }
  if (m == "#HM,0" || m == "#HM,1") {
    bool enabled = m == "#HM,1";
    if (enabled != hidMusicMode) {
      hidMusicMode = enabled; hidPulses.cancelQueued();
      Preferences pr; pr.begin("motonav", false); pr.putBool("mediahid", enabled); pr.end();
    }
    if (!hidMusicMode) { musicLyrics = false; imgs[12].showW = 0; imgs[12].showH = 0; imgs[12].recvId = -1; }
    musicAck = 0; musicAckUntil = 0; musicDirty = true;
    pendingHidStatus = String("HID,") + (hidMusicMode ? 1 : 0) + "," + (hidMediaReady() ? 1 : 0);
    return;
  }
#endif // MUSIC_CONTROL_ENABLED
  // A dedicated command: no navigation state or screen invalidation.
  if (m.startsWith("#BOOT,")) {
    int id = BootAnimation::parse(m.c_str() + 6);
    if (id < 0) return;
    bool saved = true;
    if (id != bootBrand) {
      Preferences pr;
      saved = pr.begin("motonav", false);
      if (saved) {
        saved = pr.putInt("bootbrand", id) == sizeof(int32_t);
        pr.end();
      }
      if (saved) bootBrand = id;
    }
    pendingBootAck = "BOOT," + String(saved ? bootBrand : -1);
    return;
  }
  // 表盘样式切换：#DIAL,0..13（8 渐变纯速度、9 小财犬、10 robot-face、11 Halo、12 Summer、13 驾驶员）。PLAN-065 已去除旧 id=10 别名。
  // 回 ACK "DIAL,n"（失败时回当前值）。
  if (m.startsWith("#DIAL,")) {
    const int id = m.substring(6).toInt();
    if (id >= 0 && id < DIAL_COUNT) dialStyleSet(id);
    pendingDialAck = "DIAL," + String(dialStyle);
    return;
  }
  // PLAN-068 自动关机档位：0=永不，300/900/1800/3600/10800 秒。
  // 回 ACK "AUTOFF,n"（非法值不改状态，仍回当前生效值）。
  if (m.startsWith("#AUTOFF,")) {
    uint32_t sec = 0;
    if (parseAutoPowerOff(m, sec) && sec != autoPowerOffSec) {
      autoPowerOffSec = sec;
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putUInt("autopoweroff", sec); pr.end(); }
      idlePowerOffReset(&idlePowerOffTimer, millis());   // 改档位不因历史闲置立刻关机
      LOGI("AUTOFF sec=%u", (unsigned)sec);
    }
    pendingAutoPowerAck = "AUTOFF," + String((unsigned long)autoPowerOffSec);
    return;
  }
  if (m == "#AUTOFF?") {
    pendingAutoPowerAck = "AUTOFF," + String((unsigned long)autoPowerOffSec);
    return;
  }
  // PLAN-075 屏保配置：#SS,<0|1>,<sec> / #SS?；回 ACK "SS,en,sec"（非法值不改状态，仍回当前生效值）。
  if (m.startsWith("#SS,")) {
    bool en = ssEnabled; uint32_t sec = ssIdleSec;
    if (parseScreenSaver(m, en, sec) && (en != ssEnabled || sec != ssIdleSec)) {
      ssEnabled = en; ssIdleSec = sec;
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putBool("ssenable", en); pr.putUInt("ssidle", sec); pr.end(); }
      screenSaverKick();                                  // 改配置算人为操作：立即退出当前屏保并重抽闲时
      LOGI("SS en=%d idle=%u", en ? 1 : 0, (unsigned)sec);
    }
    pendingSsAck = "SS," + String(ssEnabled ? 1 : 0) + "," + String((unsigned long)ssIdleSec);
    return;
  }
  if (m == "#SS?") {
    pendingSsAck = "SS," + String(ssEnabled ? 1 : 0) + "," + String((unsigned long)ssIdleSec);
    return;
  }
  // PLAN-042 巡航仪表布局切换：#LAYOUT,0..1；回 ACK "LAYOUT,n"（失败回当前值）。
  if (m.startsWith("#LAYOUT,")) {
    const int id = m.substring(8).toInt();
    if (id >= 0 && id < CRUISE_LAYOUT_MAX) {
      cruiseLayout = id;
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putInt("cruiselayout", id); pr.end(); }
      cruiseRoadResetScroll();                            // 换布局后路名从头显示
      navDirty = true;
    }
    pendingLayoutAck = "LAYOUT," + String(cruiseLayout);
    return;
  }
  // 页面切换效果：0=原叠层，1=iOS 桌面式平移。NVS 保存，ACK 回报当前生效值。
  if (m.startsWith("#TRANS,")) {
    const int id = m.substring(7).toInt();
    if (id >= 0 && id <= 1 && id != pageTransitionStyle) {
      pageTransitionStyle = id;
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putInt("pagetrans", id); pr.end(); }
    }
    pendingTransitionAck = "TRANS," + String(pageTransitionStyle);
    return;
  }
  if (m == "#TRANS?") {
    pendingTransitionAck = "TRANS," + String(pageTransitionStyle);
    return;
  }
  // PLAN-045 巡航背景套系切换：#BG,0..COUNT-1；回 ACK "BG,n"（失败回当前值）。
  if (m.startsWith("#BG,")) {
    const int id = m.substring(4).toInt();
    if (id >= 0 && id < CruiseBgSets::COUNT) {
      cruiseBgStyle = id;
      if (id == 2) UserBackground::ensureBuffer();   // PLAN-048：切到用户套时挂载 Flash 图
      Preferences pr;
      if (pr.begin("motonav", false)) { pr.putInt("cruisebg", id); pr.end(); }
      navDirty = true;
    }
    pendingBgAck = "BG," + String(cruiseBgStyle);
    return;
  }
  // PLAN-046 查询巡航显示状态：#BG? 回 "BG,n,count"（当前套系 + 套数），#LAYOUT? 回 "LAYOUT,n"。
  // App 用它拿到固件权威值（含串口改过的情况）与动态套数上界，复用现有 pending ACK 变量发送。
  if (m == "#BG?") {
    pendingBgAck = "BG," + String(cruiseBgStyle) + "," + String(CruiseBgSets::COUNT);
    return;
  }
  if (m == "#LAYOUT?") {
    pendingLayoutAck = "LAYOUT," + String(cruiseLayout);
    return;
  }
  // T-126 语音灵敏度（iOS App 设置页）：#VP? 查询；#VP,wake,0.55 / cmd,20 / gain,30 设置。
  // 设置走 sr_engine/audio_hw 的运行时 API（立即生效）+ NVS 持久化（重启仍在），回 ACK 当前生效值。
  // T-136 恢复默认：单命令避免 BLE 同 key(#VP) 连发被合并；清 NVS + 运行时恢复模型/编译默认。
  if (m == "#VP,RST") {
    Preferences pr;
    const bool opened = pr.begin("motonav", false);
    if (opened) {
      pr.remove("vpwake");
      pr.remove("vpcmd");
      pr.remove("vpgain");
      pr.end();
    }
    // T-136 修正：MultiNet 运行阈值有下限（实测 36% 及以下返回 -1、37% 及以上可设，
    // 41→37 可降、40→20 被拒），无法在运行时降回默认 30%。清 NVS 后必须重启，
    // 由 sr_engine_init 用 CONFIG_VP_MN_THRESHOLD / 模型默认阈值重建，才是可靠的恢复默认。
    // 先尽力恢复一次（wake/gain 可降则降），再回“重启后将生效的默认值”，最后重启。
    sr_engine_reset_thresholds();
    audio_hw_reset_gain();
    // 回重启后将生效的默认值；30/24.0 与 sdkconfig 的 CONFIG_VP_MN_THRESHOLD、
    // VP_ADC_GAIN_DB 一致。不直接引用宏，避免本编译单元未引入 sdkconfig.h 而编译失败。
    pendingVoiceAck = "VP,wake,0,cmd,30,gain,24.0";
    LOGI("voice reset: NVS cleared, rebooting to apply defaults");
    delay(300);           // 留出时间让主循环把上面的 ACK notify 出去
    ESP.restart();
    return;
  }
  if (m == "#VP?" || m.startsWith("#VP,")) {
    if (m != "#VP?") {
      Preferences pr;
      const bool opened = pr.begin("motonav", false);
      if (m.startsWith("#VP,wake,")) {
        float v = m.substring(9).toFloat();
        if (v >= 0.40f && v <= 0.9999f && sr_engine_set_wake_threshold(v) == ESP_OK)
          if (opened) pr.putFloat("vpwake", v);
      } else if (m.startsWith("#VP,cmd,")) {
        int v = m.substring(8).toInt();
        if (v >= 1 && v <= 99 && sr_engine_set_cmd_threshold(v) == ESP_OK)
          if (opened) pr.putInt("vpcmd", v);
      } else if (m.startsWith("#VP,gain,")) {
        float v = m.substring(9).toFloat();
        if (v >= 0.0f && v <= 48.0f && audio_hw_set_gain(v) == ESP_OK)
          if (opened) pr.putFloat("vpgain", v);
      }
      if (opened) pr.end();
    }
    voiceSettingsAck();   // 无论设置成功与否都回当前权威值，App 据此刷新滑块
    return;
  }
#if MUSIC_CONTROL_ENABLED
  if (m == "#AMS?") { appleMedia.resend(); return; }
#endif
  if (m == "#GB?") { pendingBuildingCapability=true; return; }
#if MUSIC_CONTROL_ENABLED
  if (m.startsWith("#ZACK,")) {
    if (hidMusicMode) return;
    musicAck = constrain(m.substring(6).toInt(), 0, 5);
    musicAckUntil = millis() + 2500; musicDirty = true; return;
  }
  if (m.startsWith("#Z,")) {
    int have = 0, play = 0, actions = 0;
    if (sscanf(m.c_str(), "#Z,%d,%d,%d", &have, &play, &actions) == 3) {
      if (!hidMusicMode) { musicHave = have != 0; musicPlaying = play != 0; musicActions = actions & 7; } musicDirty = true;
    }
    return;
  }
#endif // MUSIC_CONTROL_ENABLED
  if (m == "P") return;                                 // 心跳
  if (m == "C") { stopArriveFx(); progReset(); resetNavState(); drawWaiting(WAIT_READY); return; }

  if (m.startsWith("#v,")) {
    const int incomingSpeed = constrain(m.substring(3).toInt(), -1, 999);
    speedTestSetRealSpeed(incomingSpeed, incomingSpeed < 0 ? 0 : millis()); // -1 表示无有效速度
    navDirty = true;
    return;
  }
  // v7.13 GPS 遥测（App 非导航期 1Hz 推送）："#GPS,纬度e6,经度e6,航向,精度"
  // 板子只存内存不显示；任一字段越界或数量不符则整条丢弃，不做半更新。
  if (m.startsWith("#GPS,")) {
    long lat = 0, lon = 0;
    int course = -1, acc = -1;
    if (sscanf(m.c_str(), "#GPS,%ld,%ld,%d,%d", &lat, &lon, &course, &acc) == 4
        && lat >= -90000000L && lat <= 90000000L
        && lon >= -180000000L && lon <= 180000000L) {
      gpsLat = lat / 1000000.0f;
      gpsLon = lon / 1000000.0f;
      gpsCourse = (int16_t)constrain(course, -1, 359);
      gpsAcc = (int16_t)constrain(acc, -1, 999);
      gpsAt = millis();
      gpsValid = (lat != 0 || lon != 0);
      LOGD("GPS lat=%.6f lon=%.6f course=%d acc=%d", gpsLat, gpsLon, (int)gpsCourse, (int)gpsAcc);
    }
    return;
  }
  if (m.startsWith("#k")) {
    int c1 = m.indexOf(','), c2 = m.indexOf(',', c1 + 1);
    if (c1 > 0 && c2 > c1) {
      hasCam = true;
      camLimit = m.substring(c1 + 1, c2).toInt();
      camDist = m.substring(c2 + 1).toInt();
    } else {
      hasCam = false;
    }
    navDirty = true;
    return;
  }
  if (m.startsWith("#j")) {
    laneN = 0;
    if (m.length() > 3) {
      String s = m.substring(3);
      int n = s.length() / 2;
      if (n > 8) n = 8;
      for (int i = 0; i < n; i++) { laneBg[i] = hexVal(s[2 * i]); laneFr[i] = hexVal(s[2 * i + 1]); }
      laneN = n;
    }
    navDirty = true;
    return;
  }
  if (m.startsWith("#p,")) {                             // v2.0 位置
    int fr = 0, hd = 0, kmh = 0; long xd = 0, yd = 0;
    if (sscanf(m.c_str(), "#p,%d,%ld,%ld,%d,%d", &fr, &xd, &yd, &hd, &kmh) == 5) {
      // v2.6 记下“按旧数据推算的当前位置”和新位置的偏差，画面在 0.4 秒内平滑修正过去
      unsigned long nowMs = millis();
      // v6.7 转弯速度：和上一次定位的朝向差 / 时间（太慢、隔太久、变化太离谱就当没在转）
      float newRate = 0;
      if (fr == posFrame && posAt) {
        float fdt = (nowMs - posAt) / 1000.0f;
        float dhd = hd - posHdg;
        while (dhd > 180) dhd -= 360;
        while (dhd < -180) dhd += 360;
        if (fdt > 0.3f && fdt < 2.5f && kmh >= 6 && fabsf(dhd) < 120) newRate = constrain(dhd / fdt, -45.0f, 45.0f);
      }
      if (fr == posFrame && posAt) {
        float px, py, ph;
        predictPose(nowMs, 0, px, py, ph);              // v6.7 按旧数据（含转弯）推算的现在位置
        float ex = px - xd / 10.0f, ey = py - yd / 10.0f;
        float rem = corrAt ? fmaxf(0, 1 - (nowMs - corrAt) / 400.0f) : 0;   // 上一次还没修正完的部分
        ex += corrX * rem; ey += corrY * rem;
        if (ex * ex + ey * ey < 60 * 60) { corrX = ex; corrY = ey; corrAt = nowMs; }
        else { corrX = corrY = 0; corrAt = 0; }
      }
      posFrame = fr; posX = xd / 10.0f; posY = yd / 10.0f; posHdg = hd; posKmh = kmh; posAt = nowMs;
      hdgRate = hdgRate * 0.3f + newRate * 0.7f;          // v6.7 稍微平滑一下，GPS 朝向偶尔抖一下不至于乱转
      if (inNav) navDirty = true;
    }
    return;
  }
  if (m.startsWith("#q,")) {                             // v2.3 屏幕数据线速度：保存并重启
    int q = m.substring(3).toInt();
    if ((q == 40 || q == 60 || q == 80) && q != qspiMHz) {
      LOGI("cmd #q, qspi %d -> %d, restart", qspiMHz, q);
      Preferences pr;
      pr.begin("motonav", false);
      pr.putInt("qspi", q);
      pr.end();
      delay(100);
      esp_rom_printf("[RST] CommandReceiver.h:366 #q qspi\r\n");
      ESP.restart();
    }
    return;
  }
  if (m.startsWith("#f,")) {                             // v2.6 快速刷屏开关：保存并重启
    bool on = m.substring(3).toInt() != 0;
    if (on != fastFlushOn) {
      LOGI("cmd #f, fastFlush %d -> %d, restart", (int)fastFlushOn, (int)on);
      Preferences pr;
      pr.begin("motonav", false);
      pr.putBool("fastf", on);
      pr.end();
      delay(100);
      esp_rom_printf("[RST] CommandReceiver.h:379 #f fastflush\r\n");
      ESP.restart();
    }
    return;
  }
  if (m.startsWith("#t,")) {                             // v2.9 地图配色主题
    int t = m.substring(3).toInt();
    if (t >= 0 && t < THEME_N) {
      if(t!=themeIdx)cancelPendingRaster();
      // App 8.3.23 adds a third field: each style now owns its map data.
      // Old Android/iOS #t,t commands keep their legacy recoloring behavior.
      if (t != themeIdx && m.indexOf(',',3)>=0) {
        rasterValid=false; rasterBackValid=false; mapValid=false;
        for(int kind : {1,3}) {
          Bulk &b=bulks[kind];b.id=-1;b.total=0;b.got=0;b.done=false;
          memset(b.mask,0,sizeof(b.mask));
        }
      }
      themeIdx = t; navDirty = true;
    }   // v7.8.11 0~11
    return;
  }
  if (m.startsWith("#Q,")) { curveOn = m.substring(3).toInt() != 0; navDirty = true; return; }   // v6.2 弯道上色
  if (m.startsWith("#R,") || m.startsWith("#D")) {
    // iOS sends #R,nearestQuarter,exactDegrees; Android sends #R then #Ddegrees.
    // Preserve legacy #R,quarter while applying the exact angle when supplied.
    int d;
    if (ScreenRotationCommand::parse(m.c_str(), d) && d != screenDeg) {
      setScreenDeg(d, true); navDirty = true; needFlush = true;
    }
    return;
  }
  if (m.startsWith("#L")) {                              // v6.7 预判提前量："#L300"
    leadMs = constrain(m.substring(2).toInt(), 0, 800);
    return;
  }
  if (m == "#UNPAIR") {                                  // v6.5 忘掉配对过的手机；v6.6 只忘“别的”手机，正在用的这台保留
#if defined(CONFIG_NIMBLE_ENABLED)
    ble_addr_t keep;
    bool haveKeep = false;
    ble_gap_conn_desc d;
    if (bleConnHandle != 0xFFFF && ble_gap_conn_find(bleConnHandle, &d) == 0) { keep = d.peer_id_addr; haveKeep = true; }
    ble_addr_t peers[8];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, 8) == 0) {
      for (int i = 0; i < n; i++) {
        if (haveKeep && ble_addr_cmp(&peers[i], &keep) == 0) continue;
        ble_gap_unpair(&peers[i]);
      }
    }
#endif
    return;
  }
  if (m.startsWith("#e")) {                              // v3.1 行程信息：剩余米,到达时间HHMM,红绿灯数
    int rm = 0, eta = 0, lt = 0;
    if (sscanf(m.c_str(), "#e,%d,%d,%d", &rm, &eta, &lt) == 3) {
      // v7.3 路程进度：剩余变少就算走掉了（一次少太多的当成重新规划，不算）
      unsigned long nowMs = millis();
      if (progLastRm >= 0) {
        long d = (long)progLastRm - rm;
        long cap = 200 + (long)((nowMs - progLastAt) / 1000) * 60;     // 最快按 60 米/秒算
        if (d > 0 && d <= cap) progDone += d;
      }
      progLastRm = rm; progLastAt = nowMs;
      tripRemainM = rm; tripEta = eta; tripLights = lt; tripOn = true;
      long total=progDone+tripRemainM;
      if(total>0)tripProgress.sample(progDone/(float)total,nowMs);
    }
    else tripOn = false;
    navDirty = true;
    return;
  }
  if (m.startsWith("#c")) {                              // v3.5 小地图上的电子眼位置；只有 #c 表示清空
    int oldN = mapCamN;
    int32_t oldX[MCAM_MAX], oldY[MCAM_MAX]; int oldT[MCAM_MAX]; int8_t oldP[MCAM_MAX], oldK[MCAM_MAX]; float oldH[MCAM_MAX], oldA[MCAM_MAX];
    for (int k = 0; k < oldN; k++) { oldX[k] = mapCamX[k]; oldY[k] = mapCamY[k]; oldT[k] = mapCamTyp[k]; oldP[k] = mapCamPref[k]; oldH[k] = mapCamLockH[k]; oldA[k] = mapCamPrefA[k]; oldK[k] = mapCamPrefK[k]; }
    mapCamN = 0;
    const char *q = m.c_str() + 2;
    if (*q == ',') {
      char *e;
      mapCamFrame = strtol(q + 1, &e, 10); q = e;
      while (*q == ',' && mapCamN < MCAM_MAX) {
        long v[4]; bool ok = true;
        for (int k = 0; k < 4; k++) {
          if (*q != ',') { ok = false; break; }
          v[k] = strtol(q + 1, &e, 10); q = e;
        }
        if (!ok) break;
        mapCamX[mapCamN] = v[0]; mapCamY[mapCamN] = v[1]; mapCamSpd[mapCamN] = v[2]; mapCamTyp[mapCamN] = v[3];
        // v3.8 同一个电子眼（坐标一样）沿用上次的图标位置和锁定朝向（v4.0）
        int8_t pref = -1;
        float lockH = 0, prefA = 0; int8_t prefK = 0;
        for (int k = 0; k < oldN; k++)
          if (oldX[k] == v[0] && oldY[k] == v[1] && oldT[k] == v[3]) { pref = oldP[k]; lockH = oldH[k]; prefA = oldA[k]; prefK = oldK[k]; break; }
        mapCamPref[mapCamN] = pref; mapCamLockH[mapCamN] = lockH; mapCamPrefA[mapCamN] = prefA; mapCamPrefK[mapCamN] = prefK;
        mapCamN++;
      }
    }
    navDirty = true;
    return;
  }
  if (m.startsWith("#g")) {                              // v3.1 前方红绿灯距离；只有 #g 表示隐藏
    int d = -1;
    lightDist = (sscanf(m.c_str(), "#g,%d", &d) == 1) ? d : -1;
    navDirty = true;
    return;
  }
  if (m.startsWith("#n,")) { if(!deviceControls.themeSession) {deviceControls.baseNight=m.substring(3).toInt()!=0;controlApplyTheme();} return; }   // v3.0 夜间配色
  if (m == "#o") { ghostN = 0; navDirty = true; return; }   // v4.4 不显示原路线
  if (m == "#WXRESET") { wxHave = false; wxExtra = false; wxDirty = true; return; }
  if (m.startsWith("#WX,")) { parseWeatherExtra(m); return; }
  if (m.startsWith("#W,")) { parseWeather(m); return; }   // v5.3 天气
  if (m.startsWith("#i,")) {                             // v5.1 来电："#i,1,号码" / "#i,0"
    bool on = m.charAt(3) == '1';
    callFromAncs = false;                                // PLAN-054：#i 来源允许接听（与 ANCS 来电区分）
    if (on) {
      if (!callOn) { callAt = millis(); callAnswerSent = false; touchHoldAt = millis(); touchHold = 0; }
      callSeenAt = millis();
      int c2 = m.indexOf(',', 4);
      callNum = c2 > 0 ? m.substring(c2 + 1) : "";
      if (callNum.length() > 16) callNum = callNum.substring(0, 16);
    }
    callOn = on;
    if (!on) navDirty = true;
    return;
  }
  if (m.startsWith("#y,")) {                             // v5.0 重新规划中
    rerouteAt = m.substring(3).toInt() ? max(1UL, millis()) : 0;
    if (rerouteAt) fasterAt = 0;
    navDirty = true; return;
  }
  if (m.startsWith("#h")) {                              // v5.0 更快路线：省几分钟；只有 #h 表示收起
    if (m.length() > 3) { fasterMin = m.substring(3).toInt(); fasterAt = max(1UL, millis()); } else fasterAt = 0;
    navDirty = true; return;
  }
  if (m.startsWith("#x,")) { gpsWeak = m.substring(3).toInt() != 0; navDirty = true; return; }   // v5.0 GPS 信号弱
  if (m.startsWith("#u")) {                              // v5.0 路况：起,止,状态,...；只有 #u 表示清空
    trafN = 0;
    const char *q = m.c_str() + 2;
    while (*q == ',' && trafN < TRAF_MAX) {
      char *e; long a = strtol(q + 1, &e, 10); q = e; if (*q != ',') break;
      long b = strtol(q + 1, &e, 10); q = e; if (*q != ',') break;
      long st = strtol(q + 1, &e, 10); q = e;
      trafA[trafN] = a; trafB[trafN] = b; trafS[trafN] = (uint8_t)st; trafN++;
    }
    navDirty = true; return;
  }
  if (m.startsWith("#w,")) { cleanOn = m.substring(3).toInt() != 0; navDirty = true; return; }   // v4.9 清爽模式
  if (m.startsWith("#z,")) {                             // v4.8 巡航模式开关（T-127 开启走公共函数，语音共用）
    if (m.substring(3).toInt() != 0) cruiseStart();      // 完整进入巡航（含 inNav/路名/计时重置）
    else { cruiseOn = false; navDirty = true; }          // 关闭仍走原路径：只置标志，不做完整清理
    return;
  }
  if (m.startsWith("#r,")) {                             // v3.0 走过的路线：1 变灰，2 擦除
    int r = m.substring(3).toInt();
    if (r == 1 || r == 2) { trailMode = r; navDirty = true; }
    return;
  }
  if (m.startsWith("#m,")) { mapOn = m.substring(3).toInt() != 0; navDirty = true; return; }
  if (m.startsWith("#b,")) {
    if(!deviceControls.themeSession)deviceControls.normal=constrain(m.substring(3).toInt(),5,255);
    return;
  }

  if (m.startsWith("#O")) {                              // v7.1 行程统计 "#O米/分钟/最高车速"
    long a = -1; int b = -1, c = -1;
    if (sscanf(m.c_str() + 2, "%ld/%d/%d", &a, &b, &c) >= 2) { tripM = a; tripMin = b; tripMaxKmh = c; tripAt = millis(); }
    return;
  }
  if (m == "#M1" || m == "#M0") { progOn = m[2] == '1'; navDirty = true; return; }   // v7.3 路程进度开关
  if (m == "#J") { if (page == 0) startArriveFx(true); return; }   // v7.1 到达途经点

  // PLAN-034 巡航精简仪表：三条文本命令必须在下面的 "#" 兜底之前解析。
  if (m.startsWith("#CN,")) {                           // 当前道路名（UTF-8，表外字 cnText 静默跳过）
    snprintf(cruiseRoadTxt, sizeof(cruiseRoadTxt), "%s", m.c_str() + 4);
    cruiseRoadResetScroll();                            // PLAN-041：新路名从头显示并停留
    navDirty = true; return;
  }
  if (m.startsWith("#CW,")) {                           // 前方设施预警文本（UTF-8）
    snprintf(cruiseWarnTxt, sizeof(cruiseWarnTxt), "%s", m.c_str() + 4);
    cruiseRoadResetScroll();                            // T-047：与 #CN 一致，新预警从头显示并停留
    navDirty = true; return;
  }
  if (m.startsWith("#JL,")) {                           // 巡航里程(米)/时长(秒)
    long d = 0, s = 0;
    sscanf(m.c_str() + 4, "%ld,%ld", &d, &s);
    cruiseDistM = (int)constrain(d, 0, 100000000L);
    cruiseDurS = (int)constrain(s, 0, 1000000L);
    navDirty = true; return;
  }
  if (m.startsWith("#")) return;                        // v6.7 不认识的 "#..." 指令：忽略（别当成导航方向）
  int comma = m.indexOf(',');                           // 导航：方向,距离
  if (comma > 0) {
    String prevDir = navDir;
    navDir = m.substring(0, comma);
    // v7.1 导航中 → 到达：放特效（重连补发的 "A,0"、圆屏刚开机收到的都不放）
    if (navDir == "A")cancelPendingRaster();
    if (navDir == "A" && prevDir.length() && prevDir != "A" && page == 0) startArriveFx(false);
    if (prevDir == "A" && navDir != "A") progReset();       // v7.3 到达后又开始新的导航：进度从头算
    else if (navDir != "A" && fxOn) stopArriveFx();
    int comma2 = m.indexOf(',', comma + 1);
    if (comma2 > 0) {
      navDist = m.substring(comma + 1, comma2).toInt();
      navAngle = m.substring(comma2 + 1).toFloat();
    } else {
      navDist = m.substring(comma + 1).toInt();
      navAngle = NAN;
    }
    dialDogRelease();
    inNav = true;
    if (navDir != "A") idlePowerOffReset(&idlePowerOffTimer, millis());
    updateRingTarget();
    navDirty = true;
  }
}

void handleMessage(const uint8_t *d, int n) {
  lastRxMs = millis();
  if (staleShown) { staleShown = false; navDirty = true; }   // 收到任何消息，清掉数据中断提示
  if (d[0] == 'B') { handleBitmap(d, n); return; }
  if (d[0] == 'M') { handleBulk(d, n); return; }     // v2.0 地图块 / 路线
  char buf[512];                                      // v4.8 64 → 512：电子眼列表长了会被截断
  int len = n < 511 ? n : 511;
  memcpy(buf, d, len);
  buf[len] = 0;
  String m = String(buf);
  m.trim();
#if DEBUG_SERIAL
  LOGD("recv: %s", m.c_str());
#endif
  handleText(m);
}
