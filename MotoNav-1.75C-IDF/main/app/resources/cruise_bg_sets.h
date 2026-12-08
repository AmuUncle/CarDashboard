// 由 tools/gen_cruise_bg_sets.py 生成 — 手改无效，加套后重跑脚本覆盖。
#pragma once
#include <stdint.h>

namespace CruiseBgSets {
static const int COUNT = 3;   // 第0/1套内置静态 + 第2套用户上传（PLAN-048）
int frameCount(int set);
int fps(int set);
const uint16_t *frame(int set, int sub);
// 用户背景像素（PSRAM），由 UserBackground 在 mount/commit 后赋值；nullptr 时 frame(2) 回退内置。
extern const uint16_t *userPixels;
}  // namespace CruiseBgSets
