// 由 tools/gen_cruise_bg_sets.py 生成 — 手改无效，加套后重跑脚本覆盖。
#pragma once
#include <stdint.h>

namespace CruiseBgSets {
static const int COUNT = 2;   // 内置背景套数（第0套/第1套均静态；加套时手改此处与下面三个 switch）
int frameCount(int set);
int fps(int set);
const uint16_t *frame(int set, int sub);
}  // namespace CruiseBgSets
