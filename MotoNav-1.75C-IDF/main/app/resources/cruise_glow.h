// 由 tools/gen_cruise_glow.py 生成 — 手改无效，换红环素材后重跑脚本覆盖。
#pragma once
#include <stdint.h>

namespace CruiseGlow {
static const int W = 466;
static const int H = 466;
static const int SEGMENTS = 34105;
// 顺序 RLE: 每段 [run-1][alpha]，run 取值为 stored+1，展开共 W*H 像素。
extern const uint8_t rle[SEGMENTS * 2];
}  // namespace CruiseGlow
