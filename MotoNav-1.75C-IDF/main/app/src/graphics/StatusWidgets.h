#pragma once
// 电池、连接状态、车速和限速牌。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
void drawBattery(int x0, int y0, bool backing = false) {
  if (batPct < 0) return;                                  // 没接电池不画
  if (backing) {                                           // v7.2 小地图上垫一块黑底
    int tw = String(batPct).length() * 6;
    gfx->fillRoundRect(x0 - 4, y0 - 3, 24 + 2 + 5 + tw + 7, 12 + 6, 6, C_BLACK);
  }
  uint16_t c = batChg ? C_CYAN : batPct > 50 ? C_GREEN : batPct >= 20 ? 0xFE60 : C_RED;
  if (!batChg && batPct < 10 && (millis() / 600) % 2) c = 0x4208;   // 快没电：闪
  const int W = 24, H = 12;
  gfx->drawRoundRect(x0, y0, W, H, 3, c);
  gfx->drawRoundRect(x0 + 1, y0 + 1, W - 2, H - 2, 2, c);
  gfx->fillRect(x0 + W, y0 + 3, 2, H - 6, c);
  int fw = (W - 6) * constrain(batPct, 0, 100) / 100;
  if (fw > 0) gfx->fillRect(x0 + 3, y0 + 3, fw, H - 6, c);
  if (batChg) {                                            // 小闪电
    int bx = x0 + W / 2, by = y0 + H / 2;
    gfx->fillTriangle(bx + 1, by - 5, bx - 3, by + 1, bx, by + 1, C_BLACK);
    gfx->fillTriangle(bx - 1, by + 5, bx + 3, by - 1, bx, by - 1, C_BLACK);
  }
  gfx->setTextSize(1);
  gfx->setTextColor(c);
  gfx->setCursor(x0 + W + 5, y0 + 2);
  gfx->print(String(batPct));
}

// 顶部连接指示：已完全移除（原断开图标 + 底垫会在表盘顶部留下黑色块）。
// 保留空函数，调用点不用改。
void drawStatus() {
}

// ================= 车速和限速牌 =================

void drawSpeedBlock(bool over) {
  if (speedKmh < 0) return;
  int sx = hasCam ? 200 : CX;
  // PLAN-039 七段数码管车速：导航页图标区从 ICON_TOP=120 起，用 scale=0.5（字高≈40px）匹配原点阵尺寸，不挤压图标。
  char spdBuf[8]; snprintf(spdBuf, sizeof(spdBuf), "%d", speedKmh);
  cnNumber(spd80, spdBuf, sx, SPEED_Y, over ? C_RED : C_WHITE, 0.5f);
  printCentered("km/h", sx, SPEED_Y + 46, 2, over ? 0xFC10 : C_GREY);
  if (hasCam) {
    const int bx = 298, by = 76;
    aaDisc(bx, by, 28, C_SIGNRED);
    aaDisc(bx, by, 21, C_WHITE);
    String lim = String(camLimit);
    int sz = lim.length() >= 3 ? 2 : 3;
    printCentered(lim, bx, by - 4 * sz, sz, C_BLACK);
    printCentered(distText(camDist), bx, by + 34, 2, over ? 0xFC10 : C_GREY);
  }
}

// PLAN-042：只画车速大数字（两布局共用，位置固定 CX/150），限速牌由各布局自行指定位置。
void drawCruiseSpeedNumber(bool over) {
  if (speedKmh < 0) return;
  const int sx = CX, sy = 150;
  // PLAN-039 巡航页：spd80 原尺寸 80px 显示（七段数码管），字高约 81px，150~231 区间无其它元素。
  // T-047：背景是杂乱树林实拍图，改用描边+投影数字，白字/红字都能读清。
  char spdBuf[8]; snprintf(spdBuf, sizeof(spdBuf), "%d", speedKmh);
  cnNumberOutlined(spd80, spdBuf, sx, sy, over ? C_RED : C_WHITE, 1.0f);
}

// PLAN-042：限速牌 + 距离胶囊，位置由 bx/by 指定。
// layout0 传 (CX,60) 顶部居中；layout1 传 (370,96) 右上圆形边缘。
void drawCruiseCamSign(bool over, int bx, int by) {
  if (!hasCam) return;
  aaDisc(bx, by, 28, C_SIGNRED);
  aaDisc(bx, by, 21, C_WHITE);
  String lim = String(camLimit);
  int sz = lim.length() >= 3 ? 2 : 3;
  printCentered(lim, bx, by - 4 * sz, sz, C_BLACK);
  // PLAN-045：距离文字垫深色胶囊底，避免巡航背景图把灰字/橙红字吃掉。
  gfx->fillRoundRect(bx - 42 - 7, by + 30, 70, 22, 6, over ? RGB565(233, 66, 66) : RGB565(255, 200, 48));
  gfx->drawRoundRect(bx - 42 - 7, by + 30, 70, 22, 6, 0x1470);
  printCentered(distText(camDist), bx, by + 31, 2, over ? RGB565(255, 255, 255) : RGB565(0, 0, 0));
}

// 现有布局（layout 0）：车速 + 顶部居中的限速牌；保持原行为不变。
void drawSpeedBlockCruiseDashboard(bool over) {
  drawCruiseSpeedNumber(over);
  drawCruiseCamSign(over, CX, 60);
}

