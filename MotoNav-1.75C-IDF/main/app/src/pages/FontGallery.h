#pragma once
// 字体展示页资源与配色（page 4）：PLAN-016 迁移批 1 后，本文件只保留数据定义。
//   中文：cn24 点阵字库（T-011 生成产物），scale 0.5~1.5 → 12/18/24/30/36px，4bit 抗锯齿平滑。
//   英文：Arduino_GFX 内置 glcdfont（5×7 位图），size 1/2/3/5/6/7 → 字符 6s×8s。
//
// 绘制实现已迁至 src/ui/pages/FontGalleryPage.h（第一个 ui::Page 子类样板）；
// 旧 FontGallery::draw() / enText() 已删除，避免两份绘制代码并存产生不一致。
//
// include 位置：由 HomePage.h 在 DeviceContext.h（提供 gfx/CX/FixedPageLayout）之后包含。
//               其引入的 CnText.h 同时是 Painter.h 中文接口的依赖来源，顺序不能动。
#include "resources/cn_assets.h"   // cn24 字模数据（tools/cn_assets.py 生成，勿手改）
#include "core/CnText.h"           // cnText：UTF-8 解析 + 二分查表 + 4bit 掩码混合

namespace FontGallery {

// 颜色分层（RGB565）：标题青、中文白、英文中灰、分隔线暗灰。
static const uint16_t CLR_TITLE = 0x07FF;   // #00FFFF 青
static const uint16_t CLR_CN    = 0xFFFF;   // #FFFFFF 白
static const uint16_t CLR_EN    = 0xAD55;   // #AAAAAA 中灰（英文次级信息）
static const uint16_t CLR_LINE  = 0x10C4;   // #222222 暗灰（分隔线）

}  // namespace FontGallery
