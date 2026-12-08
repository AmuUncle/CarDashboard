#pragma once
// 进度环动画和导航页面。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
#include "../../TurnRingMotion.h"
TurnRingMotion turnRingMotion;
uint32_t ringAnimationDrawAt = 0;
void updateRingTarget() {
  bool hasRing = (navDir != "S") && navDist <= STAGE_FAR_M;
  float target = hasRing ? (float)(STAGE_FAR_M - navDist) / STAGE_FAR_M : 0;
  const uint32_t now = millis();
  turnRingMotion.update(ringShown, target, navDir != ringDir || !ringActive || !hasRing, now);
  ringShown = turnRingMotion.value(now);
  ringTarget = target;
  ringActive = hasRing;
  ringDir = navDir;
}

void animateRing() {
  if (!inNav || !ringActive || staleShown || rerouteAt) return;
  const uint32_t now = millis();
  if (now - ringAnimationDrawAt < 33) return;
  ringAnimationDrawAt = now;
  const float next = turnRingMotion.value(now);
  if (next == ringShown) return;
  ringShown = next;
  navDirty = true;
}

// PLAN-037/040 DEMO 模拟数据源：用 millis() 生成巡航数据。
// PLAN-040 起两种宏值都参与编译，由 cruiseDemoOn 运行期决定是否套用；
// 每帧先存真实全局量、画完还原，BLE 收到的真实值不会被 DEMO 覆盖。
struct CruiseDemoSnapshot {
  int speed, camLimit, camDist, distM, durS;
  bool hasCam;
  char road[CRUISE_ROAD_MAX], warn[64];
};
static uint32_t cruiseDemoStart = 0;
// T-047：预警/路名共用胶囊，绘制层记录当前显示源；源切换时复位滚动，避免沿用上一条的 offset/loopW。
static bool cruiseShownWarn = false;

static void cruiseDemoSaveLive(CruiseDemoSnapshot &s) {
  s.speed = speedKmh; s.hasCam = hasCam; s.camLimit = camLimit; s.camDist = camDist;
  s.distM = cruiseDistM; s.durS = cruiseDurS;
  memcpy(s.road, cruiseRoadTxt, sizeof(s.road));
  memcpy(s.warn, cruiseWarnTxt, sizeof(s.warn));
}
static void cruiseDemoRestoreLive(const CruiseDemoSnapshot &s) {
  speedKmh = s.speed; hasCam = s.hasCam; camLimit = s.camLimit; camDist = s.camDist;
  cruiseDistM = s.distM; cruiseDurS = s.durS;
  memcpy(cruiseRoadTxt, s.road, sizeof(cruiseRoadTxt));
  memcpy(cruiseWarnTxt, s.warn, sizeof(cruiseWarnTxt));
}

// PLAN-041：新路名到达后从头显示并停留；滚动状态由绘制层按实际像素宽决定。
void cruiseRoadResetScroll() {
  cruiseRoadOffset = 0;
  cruiseRoadScrolling = false;
  cruiseRoadHoldUntil = millis() + 1000;
  cruiseRoadScrollAt = 0;
}
void cruiseRoadTick() {
  if (!cruiseOn || page != 0 || deviceControls.asleep || !cruiseRoadScrolling) return;
  const uint32_t now = millis();
  if (now < cruiseRoadHoldUntil || now - cruiseRoadScrollAt < 100) return;
  cruiseRoadScrollAt = now;
  cruiseRoadOffset += 2;                                  // 20px/s
  navDirty = true;
}

void applyCruiseDemo() {
  const uint32_t now = millis();
  if (cruiseDemoStart == 0) cruiseDemoStart = now;
  const int sec = (int)((now - cruiseDemoStart) / 1000);

  speedKmh = (int)((now - cruiseDemoStart) / 100) % 180;

  // 限速牌：固定 80，距离 900→0 每 30s 循环
  hasCam = true;
  camLimit = 80;
  camDist = 900 - (sec % 30) * 30;

  snprintf(cruiseWarnTxt, sizeof(cruiseWarnTxt), "%s", "前方急弯前方急弯前方急弯200米");
  if (speedKmh > camLimit)
  {
    cruiseWarnTxt[0] = 0;
  }

  // 道路名：每 10s 轮换（PLAN-041：换名时复位跑马灯）
  static const char *roads[] = {"深南大道深南大道深南大道深南大道", "人民路", "建设路"};
  static int lastDemoRoad = -1;
  const int roadIdx = (sec / 10) % 3;
  if (roadIdx != lastDemoRoad) { lastDemoRoad = roadIdx; cruiseRoadResetScroll(); }
  snprintf(cruiseRoadTxt, sizeof(cruiseRoadTxt), "%s", roads[roadIdx]);

  // 巡航里程 / 时长：按运行时长累加
  cruiseDurS = sec;
  cruiseDistM = sec * 18;
}

// PLAN-040：只有正显示巡航仪表、且未被配对/来电/特效/滑屏/休眠接管时，短按才切数据源。
bool cruiseDemoShortPressArmed() {
  return inNav && cruiseOn && page == 0 &&
         !pairOn && !callOn && !fxOn && !sliding && !deviceControls.asleep;
}
void cruiseDemoToggle() {
  cruiseDemoOn = !cruiseDemoOn;
  cruiseDemoStart = 0;                       // 切回 DEMO 时从第 0 秒重新播
  staleShown = false;                        // 清掉真实模式可能留下的“数据中断”标记
  cruiseRoadResetScroll();                   // PLAN-041：切模式后路名从头显示
  navDirty = true;                           // 立即重画巡航页
  controlFeedbackUntil = millis() + 1000;
  cruiseModeFeedback = true;
  LOGI("Cruise source: %s", cruiseDemoOn ? "DEMO" : "REAL");
}

// PLAN-042 共用：在指定胶囊内画一行文本（固定 0.72 字号，超宽则胶囊内跑马灯）。
// x/y/w/h 为胶囊矩形；avail 为内区可用宽；clip 内区自动按胶囊内缩 6px/4px 计算。
// 两布局共用同一个滚动状态（同一时刻只画一个布局，不冲突）；text 应已 cnTextCap 截取。
static void drawCruisePillText(const char *text, uint16_t color, uint16_t fill,
                               int pillX, int pillY, int pillW, int pillH) {
  gfx->fillRoundRect(pillX, pillY, pillW, pillH, 12, fill);
  gfx->drawRoundRect(pillX, pillY, pillW, pillH, 12, 0x1470);
  if (!text[0]) return;
  const int avail = pillW - 20;                        // 左右各留 10px
  const float scale = 0.72f;                           // T-049：固定字号，不随宽度缩小
  const int rawW = cnTextWidth(cn24, text);
  const int tw = (int)(rawW * scale + 0.5f);
  const int lineH = (int)(cn24.line * scale + 0.5f);
  const int ty = pillY + (pillH - lineH) / 2 + 1;      // 纵向居中
  if (tw <= avail) {
    cruiseRoadScrolling = false;
    cnText(cn24, text, pillX + pillW / 2, ty, color, 1, scale);
  } else {
    cruiseRoadScrolling = true;
    const int clipX0 = pillX + 6, clipX1 = pillX + pillW - 6;   // 胶囊内区，避开圆角
    const int clipY0 = pillY + 4, clipY1 = pillY + pillH - 4;
    const int loopW = tw + 16;                         // 尾部留白，避免首尾粘在一起
    if (cruiseRoadOffset > loopW) {
      cruiseRoadOffset = 0;
      cruiseRoadHoldUntil = millis() + 600;
    }
    const int drawX = clipX0 - cruiseRoadOffset;
    // T-050：必须显式传 align=0 / scale=0.72，否则走 cnTextWindow 默认 scale=1.0，字放大且偏下。
    cnTextWindow(cn24, text, drawX, ty, color, clipX0, clipY0, clipX1, clipY1, 0, scale);
    cnTextWindow(cn24, text, drawX + loopW, ty, color, clipX0, clipY0, clipX1, clipY1, 0, scale);
  }
}

// PLAN-042 layout 0：现有布局，行为保持不变。
// 车速 + 顶部居中的限速牌；底部胶囊 warn 优先、否则路名。
static void drawCruiseLayout0(bool over) {
  drawSpeedBlockCruiseDashboard(over);
  char roadFit[CRUISE_ROAD_MAX] = {0};
  const bool showWarn = cruiseWarnTxt[0] != 0;
  const uint16_t colorText = showWarn ? RGB565(0, 0, 0) : C_WHITE;
  if (showWarn != cruiseShownWarn) { cruiseShownWarn = showWarn; cruiseRoadResetScroll(); }
  if (showWarn) cnTextCap(cn24, cruiseWarnTxt, roadFit, sizeof(roadFit));
  else if (cruiseRoadTxt[0]) cnTextCap(cn24, cruiseRoadTxt, roadFit, sizeof(roadFit));
  const uint16_t fill = showWarn ? RGB565(232, 192, 24) : RGB565(36, 78, 153);
  drawCruisePillText(roadFit, colorText, fill, CX - 85, 390, 170, 34);
}

// PLAN-042 layout 1：示意图布局。
// 路名顶部居中；车速原位；限速右上圆形边缘；底部里程；前方提示在顶部弹出、盖住路名。
static void drawCruiseLayout1(bool over) {
  drawCruiseSpeedNumber(over);                         // 车速原位 CX/150
  drawCruiseCamSign(over, 370, 96);                    // 限速移到右上圆形边缘

  // 底部巡航里程 · 时长（纯 ASCII 数字 + cnText 中文标签）
  if (cruiseDistM > 0 || cruiseDurS > 0) {
    char buf[48];
    const int km = cruiseDistM / 1000, mins = cruiseDurS / 60;
    snprintf(buf, sizeof(buf), "巡航 %d.%dkm · %dmin", km, (cruiseDistM % 1000) / 100, mins);
    gfx->fillRoundRect(CX - 130, 384, 260, 36, 12, RGB565(36, 78, 153));
    gfx->drawRoundRect(CX - 130, 384, 260, 36, 12, 0x1470);
    const int lineH = (int)(cn24.line * 0.58f + 0.5f);
    cnText(cn24, buf, CX, 384 + (36 - lineH) / 2 + 1, 0x9BB0, 1, 0.58f);
  }

  char roadFit[CRUISE_ROAD_MAX] = {0};
  if (cruiseRoadTxt[0]) {
    cnTextCap(cn24, cruiseRoadTxt, roadFit, sizeof(roadFit));
    drawCruisePillText(roadFit, C_WHITE, RGB565(36, 78, 153), CX - 95, 46, 190, 38);  // 顶部路名
  }

  // 前方设施预警：非空时在顶部弹出黄底横幅，盖住下方路名；清空后靠全清重绘自动恢复。
  const bool showWarn = cruiseWarnTxt[0] != 0;
  if (showWarn != cruiseShownWarn) { cruiseShownWarn = showWarn; cruiseRoadResetScroll(); }
  if (showWarn) {
    char warnFit[CRUISE_ROAD_MAX] = {0};
    cnTextCap(cn24, cruiseWarnTxt, warnFit, sizeof(warnFit));
    drawCruisePillText(warnFit, RGB565(0, 0, 0), RGB565(232, 192, 24), CX - 100, 42, 200, 44);
  }
}

// PLAN-034 巡航精简仪表 + PLAN-035 背景图：只显示锁屏后稳定可得的信息，不进地图渲染路径。
// 背景为整幅 RGB565 实拍夜景（车身/车道已含在图中），叠加层只保留数据；不再画几何车模/车道/弧光带。
// PLAN-042：公共帧头（DEMO 快照/背景/状态栏）之后按 cruiseLayout 分流到两个布局。
void drawCruiseDashboard() {
  CruiseDemoSnapshot live;
  const bool demo = cruiseDemoOn;
  if (demo) { cruiseDemoSaveLive(live); applyCruiseDemo(); }  // 临时覆盖，画完还原
  bool over = hasCam && camLimit > 0 && speedKmh > camLimit;
  // PLAN-038：超速时贴预合成红环发光背景，否则贴正常背景；二者尺寸相同，一次贴图完成。
  // GFX 接口要 uint16_t*，Flash 常量只读，const_cast 安全。
  const uint16_t *bg = over ? CruiseBgOver::pixels : CruiseBg::pixels;
  gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(bg), CruiseBg::W, CruiseBg::H);
  drawStatus();

  if (cruiseLayout == 0) drawCruiseLayout0(over);
  else                   drawCruiseLayout1(over);

  needFlush = true;
  if (demo) cruiseDemoRestoreLive(live);              // 真实数据始终保留给 BLE 链路
}

// 按当前全部状态画一整帧导航画面
void drawNavFrame() {
  onWaitScreen = false;                                 // v3.6 离开首页，猫猫不再动
  if (inNav) resourceMarkStage(RESOURCE_STAGE_NAV, "navigation");

  // PLAN-034：巡航优先于地图判断，无论地图数据是否有效都走精简仪表，彻底不进 mapInit/drawMapFrame
  if (cruiseOn) { drawCruiseDashboard(); return; }

  if (inNav && !cruiseOn && !mapResourcesReady) {
    gfx->fillScreen(C_BLACK);
    drawStatus();
    drawSpeedBlock(hasCam && camLimit > 0 && speedKmh > camLimit);
    printCentered("MAP MEMORY LOW", CX, 285, 2, C_ORANGE);
    printCentered("STOP NAV TO RETRY", CX, 320, 1, C_GREY);
    needFlush = true;
    return;
  }
  if (mapModeActive()) { drawMapFrame(); return; }      // v2.0 小地图
  viewInit = false;
  gfx->fillScreen(C_BLACK);
  bool isS = (navDir == "S");
  bool isFar = !isS && navDist > STAGE_FAR_M;
  bool lanes = laneN > 0;                              // 与地图页一样，跟随 SDK 显示／隐藏
  bool over = hasCam && camLimit > 0 && speedKmh > camLimit;
  float laneK = lanes ? 0.85f : 1.0f;
  float iconCy = lanes ? ICON_CY_LANE : ICON_CY;

  // 边缘：进度环 / 超速红边
  float tp = ringActive ? -1 : tripFrac();              // v7.4 平时外圈是行程环，转弯倒计时时让位
  if (tp >= 0) drawTripRing(tp);
  else if (!isS) drawRingTrack();
  if (ringActive) {
    bool isNear = navDist <= STAGE_NEAR_M;
    drawRingProgress(ringShown, isNear ? 14 : 10, isNear ? C_ORANGE : C_YELLOW);
  }
  if (over) fillRingBand(0, 1, 228, 233, C_RED);

  drawStatus();
  drawSpeedBlock(over);

  // 中间图标
  // v1.8.2 图标可用区域：车速下方 ~ 车道（或距离数字）上方，各留 8 像素
  float iconTop = ICON_TOP, iconBot = (lanes ? LANES_Y : DIST_Y) - 8;
  if (isFar)     drawPreview(navDir, iconCy, 0.66f * laneK, iconTop, iconBot);
  else if (isS)  drawBigIcon("S", C_WHITE, iconCy, laneK, iconTop, iconBot);
  else           drawBigIcon(navDir, navDist <= STAGE_NEAR_M ? C_ORANGE : C_WHITE, iconCy, laneK, iconTop, iconBot);

  // 车道、距离、路名、底部信息
  if (lanes) drawLanes(LANES_Y);
  printCentered(distText(navDist), CX, lanes ? DIST_Y_LANE : DIST_Y, lanes ? 6 : 7, C_WHITE);
  drawTextImg(0, lanes ? ROAD_Y_LANE : ROAD_Y, 0xDD);
  drawTextImg(1, BOTTOM_Y, 0x99);                      // v1.7.3：常驻显示
  drawNavHints(128);                                    // v5.0
  needFlush = true;
}
