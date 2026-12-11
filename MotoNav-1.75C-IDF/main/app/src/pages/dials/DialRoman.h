#pragma once
// 款式 4：罗马数字怀表盘（奶油盘 + 6 点位小秒针副表盘），源自 face_roman。
namespace DialRoman {
static const char *const NUM[12] = {"XII", "I", "II", "III", "IIII", "V",
                                    "VI", "VII", "VIII", "IX", "X", "XI"};
// 奶油盘 0xF4EBD3 / 副盘 0xEADFC2 / 墨色 0x2A2016 / 黄铜 0x9C2A1E
// 表壳 0xB5883A / 壳边 0x7A5A22 / 时分针 0x2A2016 / 秒针 0xC62828
static const DialPocket::Style STYLE = {
  NUM, 3, 72, true, false, false,
  0xF75A, 0xEEF8, 0x2902, 0x9943, 0xB447, 0x7AC4, 0x2902, 0xC145,
  0.52f, 0.80f, 0.f, 12.f, 8.f, 2.f,
  150, 3                        // 速度窗：副秒盘（中心 321、半径 46）下沿之下，字号 2
};
inline void draw(bool valid, int hour, int minute, float second) {
  DialPocket::draw(STYLE, valid, hour, minute, second);
}
inline void mini(int cx, int cy, float r) { DialPocket::mini(STYLE, cx, cy, r); }
}
