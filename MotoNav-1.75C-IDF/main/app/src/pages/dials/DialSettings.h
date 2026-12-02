#pragma once
// 表盘设置页：七款缩略图列表，点按即选中并立即生效（静默，无提示文字）。
void dialStyleSet(int id);   // 由 HomePage.h 实现
namespace DialSettings {
static const int ROW_TOP = 62;
static const int ROW_H = 52;
static const int MINI_X = 112;
static const float MINI_R = 22.f;
static const char *NAMES[DIAL_COUNT] = {"CLASSIC", "DIGITAL", "SPORT", "SPEED",
                                        "ROMAN", "CREAM", "BLACK"};

inline void drawMini(int id, int cx, int cy) {
  switch (id) {
    case DIAL_CLASSIC: DialClassic::mini(cx, cy, MINI_R); break;
    case DIAL_DIGITAL: DialDigital::mini(cx, cy, MINI_R); break;
    case DIAL_SPORT:   DialSport::mini(cx, cy, MINI_R); break;
    case DIAL_SPEED:   DialSpeed::mini(cx, cy, MINI_R); break;
    case DIAL_ROMAN:   DialRoman::mini(cx, cy, MINI_R); break;
    case DIAL_ARABIC:  DialArabic::mini(cx, cy, MINI_R); break;
    case DIAL_BLACK:   DialBlack::mini(cx, cy, MINI_R); break;
  }
}

inline void draw() {
  gfx->fillScreen(C_BLACK);
  printCentered("DIAL STYLE", CX, 38, 2, C_WHITE);
  for (int i = 0; i < DIAL_COUNT; ++i) {
    const int top = ROW_TOP + i * ROW_H;
    const int cy = top + ROW_H / 2;
    const bool selected = (i == dialStyle);
    if (selected) {
      gfx->drawRect(48, top + 3, 338, ROW_H - 8, C_WHITE);
      gfx->drawRect(49, top + 4, 336, ROW_H - 10, 0x2187);
    }
    drawMini(i, MINI_X, cy);
    printCentered(NAMES[i], 200, cy - 8, 2, selected ? C_WHITE : 0x9536);
    if (selected) printCentered("SELECTED", 200, cy + 12, 1, 0x1B6D);
    gfx->drawFastHLine(60, top + ROW_H - 5, 314, 0x10C4);
  }
  printCentered("TAP TO SELECT", CX, 440, 1, C_GREY);   // 7 行列表到 y=426，提示下移到 440
  FixedPageLayout::drawPageDots(page, wxDetail, inNav);   // 右侧竖向分页点，标出当前在设置页
  needFlush = true;
}

inline void tap(int x, int y) {
  if (x < 40 || x > 430) return;
  for (int i = 0; i < DIAL_COUNT; ++i) {
    const int top = ROW_TOP + i * ROW_H;
    if (y >= top && y < top + ROW_H) { dialStyleSet(i); return; }
  }
}
}
