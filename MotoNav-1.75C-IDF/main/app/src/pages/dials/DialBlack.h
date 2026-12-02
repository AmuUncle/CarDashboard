#pragma once
// 款式 6：黑盘银壳（奶油大数字 + 外圈 5..60 分钟数字 + 银色细针），源自 face_black。
namespace DialBlack {
static const char *const NUM[12] = {"12", "1", "2", "3", "4", "5",
                                    "6", "7", "8", "9", "10", "11"};
// 表壳 0xCDD1D6 / 壳边 0x7E848B / 盘面 0x050505 / 数字 0xF2EEDF
// 分钟数字 0x9A9A9A / 银针 0xD9DCE0
static const DialPocket::Style STYLE = {
  NUM, 5, 92, false, true, true,
  0x0020, 0x1082, 0xF77B, 0x9CD3, 0xCE9A, 0x7C31, 0xDEFC, 0xDEFC,
  0.48f, 0.74f, 0.82f, 6.f, 4.f, 2.f,
  330, 3                        // 速度窗：6 点数字（y=374）上方，字号 3
};
inline void draw(bool valid, int hour, int minute, float second) {
  DialPocket::draw(STYLE, valid, hour, minute, second);
}
inline void mini(int cx, int cy, float r) { DialPocket::mini(STYLE, cx, cy, r); }
}
