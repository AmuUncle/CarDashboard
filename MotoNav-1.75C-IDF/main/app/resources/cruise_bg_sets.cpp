// 由 tools/gen_cruise_bg_sets.py 生成 — 手改无效。
#include "cruise_bg_sets.h"
#include "cruise_bg.h"
#include "cruise_bg2.h"

namespace CruiseBgSets {

int frameCount(int set) {
  switch (set) {
    case 0: return 1;
    case 1: return 1;
    default: return 1;
  }
}

int fps(int set) {
  (void)set;
  return 0;   // 两套均静态，不换帧
}

const uint16_t *frame(int set, int sub) {
  (void)sub;
  switch (set) {
    case 0: return CruiseBg::pixels;
    case 1: return CruiseBg2::pixels;
    default: return CruiseBg::pixels;
  }
}

}  // namespace CruiseBgSets
