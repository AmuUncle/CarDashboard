#pragma once
// PLAN-044：巡航超速红环运行时叠加。
// 素材 red_edge_glow_466_20pct_w30.png 颜色恒定纯红 (255,0,0)，只有 alpha 在变，
// 故资源只存 alpha 遮罩（RLE 66.6 KiB），颜色在此硬编码，省去预合成超速图 424 KiB。
// 开销：仅 alpha>0 的 40748 px 逐像素混合，移位近似约 1.4ms @240MHz，
// 且只在超速且奇数秒（隔秒闪烁）调用，绝大多数帧零开销。
//
// 依赖：gfx->getFramebuffer()（由 DeviceContext.h 提供的全局 gfx）。
// include 位置必须在 NavigationPage.h 之前。

#include "resources/cruise_glow.h"

namespace CruiseGlow {

// 红环纯红的 RGB565 分量：R=31（5bit 满），G=0，B=0
static inline void overlay() {
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) return;  // 单缓冲降级路径：静默跳过，不影响数据层

  const uint8_t *src = rle;
  int p = 0;  // 扁平像素游标 0..W*H-1，直接映射 fb[p]，无需 x/y 除法
  for (int seg = 0; seg < SEGMENTS; ++seg) {
    const int run = (int)src[seg * 2] + 1;      // run-1 存在 uint8
    const int a = (int)src[seg * 2 + 1];        // alpha 0..51
    if (a) {
      // 移位近似混合：c' = c*(1-a/255) + red*(a/255)，用 a>>8 代替 /255。
      // a≤51 时误差 <1 色阶，视觉无差；a=0 分支已排除。
      for (int n = 0; n < run; ++n, ++p) {
        const uint16_t c = fb[p];
        const int r = (c >> 11) & 0x1F;
        const int g = (c >> 5) & 0x3F;
        const int b = c & 0x1F;
        const int nr = r + ((31 - r) * a >> 8);
        const int ng = g - (g * a >> 8);
        const int nb = b - (b * a >> 8);
        fb[p] = (uint16_t)((nr << 11) | (ng << 5) | nb);
      }
    } else {
      p += run;  // 透明段：只推进游标，不写 fb
    }
  }
  // p 必须恰好走完 W*H；RLE 由生成脚本校验，此处不再断言（运行期零开销优先）。
}

}  // namespace CruiseGlow
