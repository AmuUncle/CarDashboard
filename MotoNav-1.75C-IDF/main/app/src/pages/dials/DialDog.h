#pragma once
// 款式 9：小财犬 24 帧动画表盘。动画素材为黑底预乘 RGB565，直接贴入现有 framebuffer。
namespace DialDog {
static uint32_t startedAt = 0;

inline void enter(uint32_t now) { startedAt = now; }

inline uint8_t frameAt(uint32_t now) {
  const uint8_t fps = DogAnim::fps();
  const uint8_t frames = DogAnim::frames();
  if (!fps || !frames) return 0;
  const uint32_t period = 1000u / fps;
  return (uint8_t)(((uint32_t)(now - startedAt) / period) % frames);
}

inline void drawUnavailable() {
  gfx->fillScreen(C_BLACK);
  printCentered("DOG DATA", CX, CY - 12, 3, C_ORANGE);
  printCentered("CHECK FLASH", CX, CY + 28, 1, C_GREY);
}

inline bool draw(uint32_t now) {
  if (!DogAnim::decodeFrame(frameAt(now))) return false;
  gfx->fillScreen(C_BLACK);

  homeClock.format(now, homeClockTime, homeClockDate);
  HomeClock::Reading reading;
  const bool clockValid = homeClock.read(now, reading);
  printCentered(clockValid ? homeClockTime : "--:--", CX, 67, 5, 0xFEA0);
  if (clockValid && homeClockDate[0]) printCentered(homeClockDate, CX, 110, 3, 0xCE79);

  const int x = (LCD_WIDTH - DogAnim::width()) / 2;
  const int y = 145;
  gfx->draw16bitRGBBitmap(x, y, DogAnim::pixels(), DogAnim::width(), DogAnim::height());

  const bool hasSpeed = speedKmh >= 0 && (uint32_t)(now - speedAt) < 5000;
  char speedText[8];
  if (hasSpeed) snprintf(speedText, sizeof(speedText), "%d", speedKmh);
  else snprintf(speedText, sizeof(speedText), "--");
  printCentered(speedText, CX, 366, 5, C_WHITE);
  printCentered("KM/H", CX, 401, 1, 0x9CF3);
  return true;
}
}
