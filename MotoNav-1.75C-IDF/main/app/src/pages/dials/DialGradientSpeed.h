#pragma once
// 款式 10：纯速度表盘，连续环形扇区；按车速分蓝/橙/红三档。
namespace DialGradientSpeed {
static const float MAX_SPEED_KMH = 180.0f;
static const float ARC_START_DEG = 225.0f;
static const float ARC_SWEEP_DEG = 270.0f;
static const float FAN_R_IN = 101.0f;
static const float FAN_R_OUT = 212.0f;
static const uint16_t SPEED_BLUE = 0x05FF;  // 明亮蓝色

// arcBand 要求跨度小于 180°。按大块连续绘制，并让相邻块轻微重叠；
// 不调用 arcSpan，避免它自动加上的两端圆头。
inline void drawSector(float startDeg, float sweepDeg, uint16_t color) {
  if (sweepDeg <= 0.0f) return;
  const float overlap = 0.6f;
  float offset = 0.0f;
  while (offset < sweepDeg) {
    const float span = fminf(90.0f, sweepDeg - offset);
    const float a0 = startDeg + offset - (offset > 0.0f ? overlap : 0.0f);
    const float a1 = startDeg + offset + span + (offset + span < sweepDeg ? overlap : 0.0f);
    arcBand(a0, a1, FAN_R_IN, FAN_R_OUT, color);
    offset += span;
  }
}

inline uint16_t speedColor(int speed) {
  if (speed <= 80) return SPEED_BLUE;
  if (speed <= 120) return C_ORANGE;
  return C_RED;
}

inline void draw() {
  gfx->fillScreen(C_BLACK);
  const bool hasSpeed = speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000;
  const int shownSpeed = hasSpeed ? speedKmh : 0;
  const float progress = hasSpeed
      ? fminf((float)shownSpeed / MAX_SPEED_KMH, 1.0f) : 0.0f;

  // 暗色底轨与当前进度都绘制成连续扇环，不使用小角度色片或端点圆点。
  drawSector(0, 360, 0x0842);
  if (progress > 0.0f) {
    const float activeSweep = ARC_SWEEP_DEG * progress;
    drawSector(ARC_START_DEG, activeSweep, speedColor(shownSpeed));

    // 只保留进度末端的径向切边；不画起点/终点圆形端帽。
    const float endRad = (ARC_START_DEG + activeSweep) * DialCommon::DPI / 180.0f;
    gfx->drawLine(lroundf(CX + sinf(endRad) * FAN_R_IN),
                  lroundf(CY - cosf(endRad) * FAN_R_IN),
                  lroundf(CX + sinf(endRad) * FAN_R_OUT),
                  lroundf(CY - cosf(endRad) * FAN_R_OUT), speedColor(shownSpeed));
  }

  gfx->drawCircle(CX, CY, 219, 0x1083);
  gfx->drawCircle(CX, CY, FAN_R_IN, 0x18E4);

  char value[8];
  if (hasSpeed) snprintf(value, sizeof(value), "%d", speedKmh);
  else snprintf(value, sizeof(value), "0");
  printCentered(value, CX, CY - 38, 9, C_WHITE);
  printCentered("KM/H", CX, CY + 45, 2, 0xAD55);
}
}
