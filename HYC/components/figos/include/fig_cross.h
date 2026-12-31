// PLAN-040: 导航路口放大图（高德 cross image）。手机（iOS 高德回调）把图片压成 300×192、16 色 4bpp 调色板 +
// PackBits RLE，经 BLE bulk（'M' 帧，type=8）下发；固件解码到 PSRAM（RGB565，不写 flash），只在导航 HUD
// style 2「透视车道页」（apps/navigate/navigate_lane3.c）里显示：顶替大箭头 + 透视车道带（方案 A，见
// docs/mockups/nav_cross_image_ui.html）。style 0 / style 1 不受影响。
//
// 载荷布局（小端）：
//   0..1  宽（必须 300） | 2..3 高（必须 192） | 4 位深（4） | 5 版本（1） | 6..7 保留
//   8..39 16 个 RGB565 调色板项
//   40..  PackBits 压缩的 4bpp 打包字节流（高半字节在前），展开后 300×192/2 = 28800 字节
//        控制字节 c：0x00..0x7F → 后跟 c+1 个字面字节；0x80..0xFF → 后跟 1 字节，重复 (c-0x80+2) 次
// 解码时四角按圆角 26 px 刷黑（页面底色纯黑，等价于圆角裁切），所以固件只画一张矩形位图，不需要额外遮罩。
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIG_CROSS_BULK_TYPE 8
#define FIG_CROSS_W 300
#define FIG_CROSS_H 192
/// 编码载荷上限（= 原始 4bpp 28800 字节 + 头 40 + PackBits 最坏字面开销，留余量）。收包暂存按此分配。
#define FIG_CROSS_MAX_WIRE 32768

/// 接收一帧 bulk（'M'，type=8）。返回 true 表示本帧属于路口放大图（已处理）；false 交给其它 bulk 接收器。
/// 整包收齐后解码、替换当前图并把图版本号加一，完成后回 "K,8,<id>"；失败回 "XERR,<原因>" + "K,8,<id>"。
bool fig__cross_feed(const uint8_t *data, uint16_t len);
/// 当前解码后的 RGB565 位图（小端，FIG_CROSS_W×FIG_CROSS_H），无图或已清除时 NULL。
const uint8_t *fig_cross_pixels(void);
/// 每次成功换图 / 清除都自增；作为位图绘制的帧哈希 token，换图即触发 HUD 静止层重画。
uint32_t fig_cross_version(void);
/// 清除当前图（手机 #XH / 导航复位 / 断连 / 退出导航）：释放位图并作废未收完的传输。
void fig__cross_clear(void);
