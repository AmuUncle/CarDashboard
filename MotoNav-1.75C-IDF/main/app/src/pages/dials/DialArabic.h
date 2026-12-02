#pragma once
// 款式 5：阿拉伯数字奶油盘（红色中央扫秒针），源自 face_arabic。
namespace DialArabic {
static const char *const NUM[12] = {"12", "1", "2", "3", "4", "5",
                                    "6", "7", "8", "9", "10", "11"};
static const DialPocket::Style STYLE = {
  NUM, 4, 74, false, false, false,
  0xF75A, 0xEEF8, 0x2902, 0x9943, 0xB447, 0x7AC4, 0x2902, 0xC145,
  0.52f, 0.80f, 0.86f, 12.f, 8.f, 2.5f,
  330, 3                        // 速度窗：6 点数字（y=392）上方，字号 3
};
inline void draw(bool valid, int hour, int minute, float second) {
  DialPocket::draw(STYLE, valid, hour, minute, second);
}
inline void mini(int cx, int cy, float r) { DialPocket::mini(STYLE, cx, cy, r); }
}
