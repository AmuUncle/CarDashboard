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

// PLAN-034 巡航精简仪表：深蓝科技风，只显示锁屏后稳定可得的信息，不进地图渲染路径。
// 全部中文用 cnText(cn24) 直画（表外字静默跳过）；布局坐标落在圆内 TEXT_R 安全区。
void drawCruiseDashboard() {
  gfx->fillScreen(C_BLACK);
  bool over = hasCam && camLimit > 0 && speedKmh > camLimit;

  // 左右蓝色弧光带（RING_R 内侧，各约 100°，带渐变亮度）
  const uint16_t arcC = 0x04BF;  // 科技蓝
  arcBand(218, 322, 206, 214, arcC, 150);   // 左下弧
  arcBand(38, 142, 206, 214, arcC, 150);    // 右下弧
  if (over) fillRingBand(0, 1, 228, 233, C_RED);

  drawStatus();
  drawSpeedBlock(over);                      // 大车速 + 右上限速牌（现成）

  // 中部静态透视车道装饰（纯几何，不随数据变化）
  const int vh = 214;                         // 消失点 y
  const int baseY = 262, halfTop = 26, halfBot = 96;
  for (int i = -2; i <= 2; i++) {             // 5 条透视分隔线
    int xt = CX + i * halfTop / 2, xb = CX + i * halfBot / 2;
    gfx->drawLine(xt, vh, xb, baseY, 0x1038);
  }
  for (int i = 1; i <= 3; i++) {              // 3 条横向透视刻度
    int y = vh + (baseY - vh) * i / 3;
    int hw = halfTop + (halfBot - halfTop) * i / 3;
    gfx->drawLine(CX - hw, y, CX + hw, y, 0x1038);
  }
  // 车模：中心简化几何体（梯形车身 + 车顶）
  gfx->fillTriangle(CX, baseY - 26, CX - 14, baseY, CX + 14, baseY, arcC);
  gfx->fillRoundRect(CX - 12, baseY - 18, 24, 16, 4, 0x0C58);

  // 前方设施预警行（cnText，居中，青色）
  if (cruiseWarnTxt[0])
    cnText(cn24, cruiseWarnTxt, CX, 272, C_CYAN, 1, 0.62f);

  // 当前道路名牌：深色胶囊 + cnText 居中
  if (cruiseRoadTxt[0]) {
    gfx->fillRoundRect(CX - 105, 330, 210, 34, 12, 0x0A22);
    gfx->drawRoundRect(CX - 105, 330, 210, 34, 12, 0x1470);
    cnText(cn24, cruiseRoadTxt, CX, 334, C_WHITE, 1, 0.72f);
  }

  // 底部巡航里程 · 时长（纯 ASCII 数字 + cnText 中文标签）
  if (cruiseDistM > 0 || cruiseDurS > 0) {
    char buf[48];
    int km = cruiseDistM / 1000, mins = cruiseDurS / 60;
    snprintf(buf, sizeof(buf), "巡航 %d.%dkm · %dmin", km, (cruiseDistM % 1000) / 100, mins);
    cnText(cn24, buf, CX, 384, 0x9BB0, 1, 0.58f);
  }
  needFlush = true;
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
