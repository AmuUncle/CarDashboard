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

// PLAN-034 巡航精简仪表 + PLAN-035 背景图：只显示锁屏后稳定可得的信息，不进地图渲染路径。
// 背景为整幅 RGB565 实拍夜景（车身/车道已含在图中），叠加层只保留数据；不再画几何车模/车道/弧光带。
// 中文用 cnText(cn24) 直画（表外字静默跳过）；布局坐标落在圆内 TEXT_R 安全区。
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

  drawSpeedBlockCruiseDashboard(over);                            // 大车速 + 右上限速牌（现成）

  char roadFit[CRUISE_ROAD_MAX] = {0};                       // UTF-8 安全截取，最多 63 字形 + 省略号

  // 前方设施预警行：图上 y272 区域偏亮，加深色胶囊底提升青字对比（每帧随背景重绘，非局部擦除）
  // T-047：预警/路名共用一个胶囊，显示源切换时复位滚动，避免新文本沿用上一条的 offset 与 loopW。
  const bool showWarn = cruiseWarnTxt[0] != 0;
  uint16_t colorText = showWarn ? RGB565(0, 0, 0) : C_WHITE;
  if (showWarn != cruiseShownWarn) {
    cruiseShownWarn = showWarn;
    cruiseRoadResetScroll();
  }
  if (showWarn) {
    cnTextCap(cn24, cruiseWarnTxt, roadFit, sizeof(roadFit));

    gfx->fillRoundRect(CX - 85, 390, 170, 34, 12, RGB565(232, 192, 24));
    gfx->drawRoundRect(CX - 85, 390, 170, 34, 12, 0x1470);
  }
  else if (cruiseRoadTxt[0]) {
    cnTextCap(cn24, cruiseRoadTxt, roadFit, sizeof(roadFit));

    gfx->fillRoundRect(CX - 85, 390, 170, 34, 12, RGB565(36, 78, 153));
    gfx->drawRoundRect(CX - 85, 390, 170, 34, 12, 0x1470);
  }

  // 当前道路名牌：深色胶囊 + 固定字号（T-049：不再自适应缩放，超宽才滚动）
  if (roadFit[0]) {
    const int avail = 150;                               // 170px 胶囊左右各留 10px
    const float scale = 0.72f;                           // T-049：所有文本统一字号，不再随宽度缩小
    const int rawW = cnTextWidth(cn24, roadFit);
    const int tw = (int)(rawW * scale + 0.5f);
    const int lineH = (int)(cn24.line * scale + 0.5f);
    const int ty = 390 + (34 - lineH) / 2 + 1;           // 纵向居中，替代写死 398

    if (tw <= avail) {
      cruiseRoadScrolling = false;
      cnText(cn24, roadFit, CX, ty, colorText, 1, scale);
    } else {
      cruiseRoadScrolling = true;
      const int clipX0 = CX - 79, clipX1 = CX + 79;      // 胶囊内区，避开圆角
      const int clipY0 = 394, clipY1 = 420;
      const int loopW = tw + 16;                         // 尾部留白，避免首尾粘在一起
      if (cruiseRoadOffset > loopW) {
        cruiseRoadOffset = 0;
        cruiseRoadHoldUntil = millis() + 600;
      }
      const int drawX = clipX0 - cruiseRoadOffset;
      // T-050：必须显式传 align=0 / scale=0.72，否则走 cnTextWindow 默认 scale=1.0，
      // 字放大且 y 起点按 0.72 行高算导致下移、loopW 也按 0.72 算导致首尾重叠。
      cnTextWindow(cn24, roadFit, drawX, ty, colorText, clipX0, clipY0, clipX1, clipY1, 0, scale);
      cnTextWindow(cn24, roadFit, drawX + loopW, ty, colorText, clipX0, clipY0, clipX1, clipY1, 0, scale);
    }
  }

  // 底部巡航里程 · 时长（纯 ASCII 数字 + cnText 中文标签）
  // if (cruiseDistM > 0 || cruiseDurS > 0) {
  //   char buf[48];
  //   int km = cruiseDistM / 1000, mins = cruiseDurS / 60;
  //   snprintf(buf, sizeof(buf), "巡航 %d.%dkm · %dmin", km, (cruiseDistM % 1000) / 100, mins);
  //   cnText(cn24, buf, CX, 384, 0x9BB0, 1, 0.58f);
  // }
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
