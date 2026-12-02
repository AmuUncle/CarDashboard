#pragma once
// 表盘设置页：十款缩略图单列列表，点按即选中并立即生效（静默，无提示文字）。
// 10 行版式：行高压缩到 38、缩略图半径 16、名字字号 1（7→10 款时重排）。
void dialStyleSet(int id);   // 由 HomePage.h 实现
namespace DialSettings {
static const int ROW_TOP = 56;
static const int ROW_H = 38;
static const int MINI_X = 118;
static const float MINI_R = 16.f;
static const char *NAMES[DIAL_COUNT] = {"CLASSIC", "DIGITAL", "SPORT", "SPEED",
                                        "ROMAN", "CREAM", "BLACK",
                                        "SIMPLE", "ORANGE", "GREEN"};

inline void drawMini(int id, int cx, int cy) {
  switch (id) {
    case DIAL_CLASSIC: DialClassic::mini(cx, cy, MINI_R); break;
    case DIAL_DIGITAL: DialDigital::mini(cx, cy, MINI_R); break;
    case DIAL_SPORT:   DialSport::mini(cx, cy, MINI_R); break;
    case DIAL_SPEED:   DialSpeed::mini(cx, cy, MINI_R); break;
    case DIAL_ROMAN:   DialRoman::mini(cx, cy, MINI_R); break;
    case DIAL_ARABIC:  DialArabic::mini(cx, cy, MINI_R); break;
    case DIAL_BLACK:   DialBlack::mini(cx, cy, MINI_R); break;
    case DIAL_MINIMAL: DialMinimal::mini(cx, cy, MINI_R); break;
    case DIAL_BIGORANGE: DialBigOrange::mini(cx, cy, MINI_R); break;
    case DIAL_BIGGREEN:  DialBigGreen::mini(cx, cy, MINI_R); break;
  }
}

inline void draw() {
  gfx->fillScreen(C_BLACK);
  printCentered("DIAL STYLE", CX, 30, 2, C_WHITE);
  for (int i = 0; i < DIAL_COUNT; ++i) {
    const int top = ROW_TOP + i * ROW_H;
    const int cy = top + ROW_H / 2;
    const bool selected = (i == dialStyle);
    if (selected) {
      gfx->drawRect(82, top + 1, 272, ROW_H - 4, C_WHITE);
      gfx->drawRect(83, top + 2, 270, ROW_H - 6, 0x2187);
    }
    drawMini(i, MINI_X, cy);
    printCentered(NAMES[i], 240, cy - 5, 1, selected ? C_WHITE : 0x9536);
    gfx->drawFastHLine(92, top + ROW_H - 3, 250, 0x10C4);
  }
  printCentered("TAP TO SELECT", CX, 446, 1, C_GREY);   // 10 行到 y=436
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
