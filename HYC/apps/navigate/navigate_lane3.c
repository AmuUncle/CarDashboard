// 导航 HUD 样式 2「透视车道页」（PLAN-034）：顶部距离 + 大转向箭头、中部透视车道带、
// 左上角 #G 红绿灯角标、右上角电子眼限速、底部全程进度与外圈进度环。
// 与 navigate.c 的 MotoNav 大箭头页（style 0）、navigate_minimal.c（style 1）并存，
// 由 fig__guidance_style() 分发调用；本文件只负责绘制与圆环状态，不定义 fig_screen_t / fig_app_t，
// 也不碰按键与生命周期。
//
// 分层与 style 1 一致：静止层 .draw（底圈、外圈、大箭头、透视车道带）只在收到新帧或状态翻转时变化；
// 动态层 .draw_moving（距离、两角标、进度条）各带独立脏矩形 .moving_boxes；
// .step 仅按 fig_guidance_version() 更新圆环目标值，不逐帧插值，命中 retained 小框路径。
//
// 数据源仍只有 fig_guidance 与 fig_cruise 两块 RAM 快照；RGB565 不透明预混平涂、无半透明全屏叠层、
// 无动态内存分配、无任务或阻塞。配色是本页独立色板，逐行以 figos-lint: allow 显式豁免 AGENTS.md 规则 1。
#include "navigate_lane3.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ----- 本页独立色板（R/B = 8n+4，G = 4m+2 的 RGB565 平涂电平） -----
#define NL_HEX(h)   { (((h) >> 16) & 255) / 255.0f, (((h) >> 8) & 255) / 255.0f, ((h) & 255) / 255.0f }
static const fig_color_t NL_INK        = NL_HEX(0x000000);   // figos-lint: allow (本页独立配色，不读主题)
static const fig_color_t NL_WHITE      = NL_HEX(0xffffff);   // figos-lint: allow (本页独立配色，不读主题)
static const fig_color_t NL_AMBER      = NL_HEX(0xfcba3c);   // figos-lint: allow (近距/倒计时环/黄灯)
static const fig_color_t NL_RED        = NL_HEX(0xf4222c);   // figos-lint: allow (限速/超速/红灯)
static const fig_color_t NL_GREEN      = NL_HEX(0x39d97e);   // figos-lint: allow (绿灯)
static const fig_color_t NL_TRACK      = NL_HEX(0x2c2e2c);   // figos-lint: allow (外圈底轨)
static const fig_color_t NL_OUTLINE    = NL_HEX(0xa4a2a4);   // figos-lint: allow (进度圆点外圈 / 空态图标与文字)
static const fig_color_t NL_CAPSULE    = NL_HEX(0x0c1214);   // figos-lint: allow (左角标胶囊暗底)
static const fig_color_t NL_CORNER     = NL_HEX(0x3c464c);   // figos-lint: allow (左角标胶囊细边框)
static const fig_color_t NL_ROAD       = NL_HEX(0x1c222c);   // figos-lint: allow (透视路面深灰)
static const fig_color_t NL_LANE_GREEN = NL_HEX(0x149e64);   // figos-lint: allow (推荐车道绿底)
static const fig_color_t NL_LANE_ARROW = NL_HEX(0x3ceea4);   // figos-lint: allow (推荐车道绿箭头)
static const fig_color_t NL_LANE_DIM   = NL_HEX(0x9ca2ac);   // figos-lint: allow (非推荐车道灰箭头 / 空态主转向箭头)
static const fig_color_t NL_BLOCK      = NL_HEX(0xff6b74);   // figos-lint: allow (不可走车道禁行叉红)
static const fig_color_t NL_EMPTY_EDGE = NL_HEX(0x7c8284);   // figos-lint: allow (无车道时空态路面外实线)
static const fig_color_t NL_SEP        = NL_HEX(0xe4eaf4);   // figos-lint: allow (车道虚线)
static const fig_color_t NL_EDGE       = NL_HEX(0xd4dae4);   // figos-lint: allow (车道外实线与底线)
static const fig_color_t NL_PROG_TODO  = NL_HEX(0x0cca6c);   // figos-lint: allow (进度线未走完底色)
static const fig_color_t NL_PROG_DONE  = NL_HEX(0x9cb6cc);   // figos-lint: allow (进度线已走完底色)
static const fig_color_t NL_PROG_BORDER= NL_HEX(0xd4d6e4);   // figos-lint: allow (进度线边框)
static const fig_color_t NL_PROG_MARK  = NL_HEX(0x2462cc);   // figos-lint: allow (进度线当前位置三角)
static const fig_color_t NL_JAM_HARD   = NL_HEX(0x941e1c);   // figos-lint: allow (进度线路况：严重拥堵深红；缓行/拥堵复用 NL_AMBER/NL_RED)

// ----- 版式常量（466 参考像素，与 docs/mockups/nav_lane3_ui.html 一致） -----
#define NL_CX         233.0f
#define NL_RING_R     222.0f
#define NL_OVER_R     230.5f
#define NL_RED_R      227.0f
#define NL_FAR_M      500
#define NL_NEAR_M     100
#define NL_DIST_Y     68.0f    // 顶部距离数字垂直中心
#define NL_LANE_TOP   256.0f
#define NL_LANE_BOT   346.0f
#define NL_LANE_XT0   141.0f
#define NL_LANE_XT1   325.0f
#define NL_LANE_XB0   65.0f
#define NL_LANE_XB1   401.0f
#define NL_GLYPH_CY   305.0f   // 车道箭头中心纵深
#define NL_GLYPH_DEPTH 0.14f   // 透视纵深压缩比（远小近大）
#define NL_PROG_Y     400.0f
#define NL_PROG_W     160.0f
#define NL_PROG_H       6.0f
#define NL_PROG_R       4.0f     // 进度线（及底轨）圆角半径

static float nl_clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------- 基础矢量工具 ----------
// 所有直接落到底层 fig_gfx_* 的调用都要先经 FIG_X/FIG_Y 与 f->k 变换，并保留 figos-lint: allow 标记。

static void nl_line(const fig_xf_t *f, float a, float x0, float y0, float x1, float y1, float w, fig_color_t c)
{
    fig_gfx_line(FIG_X(f, x0), FIG_Y(f, y0), FIG_X(f, x1), FIG_Y(f, y1), w * f->k, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

static void nl_head(const fig_xf_t *f, float a, float x, float y, float deg, float s, fig_color_t c)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar), px = cosf(ar), py = sinf(ar);
    float q[6] = {
        FIG_X(f, x + dx * s),        FIG_Y(f, y + dy * s),
        FIG_X(f, x + px * s * 0.8f), FIG_Y(f, y + py * s * 0.8f),
        FIG_X(f, x - px * s * 0.8f), FIG_Y(f, y - py * s * 0.8f),
    };
    fig_gfx_fill_poly(q, 3, c, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
}

/// 填充参考坐标下的凸多边形（xy 为 x,y 交替，n ≤ 26），统一走栈缓冲，不使用堆。
static void nl_fill_poly(const fig_xf_t *f, float a, const float *xy, int n, fig_color_t c)
{
    if (n < 3 || n > 26) return;
    float q[52];
    for (int i = 0; i < n; i++) {
        q[2 * i]     = FIG_X(f, xy[2 * i]);
        q[2 * i + 1] = FIG_Y(f, xy[2 * i + 1]);
    }
    fig_gfx_fill_poly(q, n, c, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
}

static void nl_arc(const fig_xf_t *f, float a, float frac, float r, float w, fig_color_t c)
{
    float a0 = -FIG_PI / 2.0f, a1 = a0 + frac * 2.0f * FIG_PI;
    fig_gfx_arc(FIG_X(f, NL_CX), FIG_Y(f, NL_CX), r * f->k, w * f->k, a0, a1, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

static void nl_ring_full(const fig_xf_t *f, float a, float r, float w, fig_color_t c)
{
    fig_gfx_arc(FIG_X(f, NL_CX), FIG_Y(f, NL_CX), r * f->k, w * f->k, 0.0f, 2.0f * FIG_PI, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

// ----- 组合箭头字形（52 单位局部坐标，与 docs/mockups/amap_lane_types.html 逐点一致）-----
// 每个方向由若干「矩形条 + 三角头」组成；多方向共用同一根竖杆原位叠加成单个图标。
// part.dir：该图元所属的方向位；0 表示共用主干（有任意推荐方向即高亮）。
typedef struct {
    uint8_t n;
    uint8_t dir;
    float p[8];
} nl_part_t;

typedef struct {
    const nl_part_t *parts;
    float ext;
} nl_shape_t;

#define NL_END { 0, 0, { 0.0f } }
#define NL_RECT(x0, x1, y0, y1, d) { 4, (d), { (x0), (y0), (x1), (y0), (x1), (y1), (x0), (y1) } }
#define NL_TRI(x0, y0, x1, y1, x2, y2, d) { 3, (d), { (x0), (y0), (x1), (y1), (x2), (y2), 0.0f, 0.0f } }

static const nl_part_t NL_P_1[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(-11.0f, -12.0f, 11.0f, -12.0f, 0.0f, -26.0f, 1),
    NL_END
};
static const nl_shape_t NL_SH_1 = { NL_P_1, 11.0f };

static const nl_part_t NL_P_2[] = {
    NL_RECT(-3.3f, 3.3f, -6.0f, 26.0f, 0),
    NL_RECT(-14.0f, 3.3f, -9.0f, -3.0f, 2),
    NL_TRI(-14.0f, -16.0f, -14.0f, 4.0f, -28.0f, -6.0f, 2),
    NL_END
};
static const nl_shape_t NL_SH_2 = { NL_P_2, 28.0f };

static const nl_part_t NL_P_4[] = {
    NL_RECT(-3.3f, 3.3f, -6.0f, 26.0f, 0),
    NL_RECT(-3.3f, 14.0f, -9.0f, -3.0f, 4),
    NL_TRI(14.0f, -16.0f, 14.0f, 4.0f, 28.0f, -6.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_4 = { NL_P_4, 28.0f };

static const nl_part_t NL_P_8[] = {
    NL_RECT(-3.3f, 3.3f, -8.0f, 26.0f, 0),
    NL_RECT(-16.0f, 3.3f, -13.0f, -7.5f, 8),
    NL_RECT(-16.0f, -11.0f, -13.0f, 4.0f, 8),
    NL_TRI(-18.5f, 4.0f, -8.5f, 4.0f, -13.5f, 19.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_8 = { NL_P_8, 18.5f };

static const nl_part_t NL_P_16[] = {
    NL_RECT(-3.3f, 3.3f, -8.0f, 26.0f, 0),
    NL_RECT(-3.3f, 16.0f, -13.0f, -7.5f, 16),
    NL_RECT(11.0f, 16.0f, -13.0f, 4.0f, 16),
    NL_TRI(18.5f, 4.0f, 8.5f, 4.0f, 13.5f, 19.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_16 = { NL_P_16, 18.5f };

static const nl_part_t NL_P_3[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(-10.5f, -12.0f, 10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-13.0f, 3.3f, -7.0f, -1.0f, 2),
    NL_TRI(-13.0f, -13.0f, -13.0f, 5.0f, -26.0f, -4.0f, 2),
    NL_END
};
static const nl_shape_t NL_SH_3 = { NL_P_3, 26.0f };

static const nl_part_t NL_P_5[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(10.5f, -12.0f, -10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-3.3f, 13.0f, -7.0f, -1.0f, 4),
    NL_TRI(13.0f, -13.0f, 13.0f, 5.0f, 26.0f, -4.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_5 = { NL_P_5, 26.0f };

static const nl_part_t NL_P_6[] = {
    NL_RECT(-3.3f, 3.3f, -6.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -7.0f, -1.0f, 2),
    NL_TRI(-13.0f, -13.0f, -13.0f, 5.0f, -26.0f, -4.0f, 2),
    NL_RECT(-3.3f, 13.0f, -7.0f, -1.0f, 4),
    NL_TRI(13.0f, -13.0f, 13.0f, 5.0f, 26.0f, -4.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_6 = { NL_P_6, 26.0f };

static const nl_part_t NL_P_7[] = {
    NL_RECT(-3.3f, 3.3f, -14.0f, 26.0f, 0),
    NL_TRI(-9.5f, -14.0f, 9.5f, -14.0f, 0.0f, -26.0f, 1),
    NL_RECT(-13.0f, 3.3f, -9.0f, -3.0f, 2),
    NL_TRI(-13.0f, -15.0f, -13.0f, 3.0f, -26.0f, -6.0f, 2),
    NL_RECT(-3.3f, 13.0f, -9.0f, -3.0f, 4),
    NL_TRI(13.0f, -15.0f, 13.0f, 3.0f, 26.0f, -6.0f, 4),
    NL_END
};
static const nl_shape_t NL_SH_7 = { NL_P_7, 26.0f };

static const nl_part_t NL_P_9[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(-10.5f, -12.0f, 10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-16.0f, 3.3f, -8.0f, -2.5f, 8),
    NL_RECT(-16.0f, -11.0f, -8.0f, 8.0f, 8),
    NL_TRI(-18.5f, 8.0f, -8.5f, 8.0f, -13.5f, 22.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_9 = { NL_P_9, 18.5f };

static const nl_part_t NL_P_10[] = {
    NL_RECT(-3.3f, 3.3f, -16.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -16.0f, -10.0f, 2),
    NL_TRI(-13.0f, -22.0f, -13.0f, -4.0f, -26.0f, -13.0f, 2),
    NL_RECT(-16.0f, 3.3f, -3.0f, 2.5f, 8),
    NL_RECT(-16.0f, -11.0f, -3.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_10 = { NL_P_10, 26.0f };

static const nl_part_t NL_P_11[] = {
    NL_RECT(-3.3f, 3.3f, -14.0f, 26.0f, 0),
    NL_TRI(-9.0f, -16.0f, 9.0f, -16.0f, 0.0f, -26.0f, 1),
    NL_RECT(-13.0f, 3.3f, -14.0f, -8.0f, 2),
    NL_TRI(-13.0f, -20.0f, -13.0f, -2.0f, -26.0f, -11.0f, 2),
    NL_RECT(-16.0f, 3.3f, -1.0f, 4.5f, 8),
    NL_RECT(-16.0f, -11.0f, -1.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_11 = { NL_P_11, 26.0f };

static const nl_part_t NL_P_12[] = {
    NL_RECT(-3.3f, 3.3f, -13.0f, 26.0f, 0),
    NL_RECT(-3.3f, 13.0f, -13.0f, -7.0f, 4),
    NL_TRI(13.0f, -19.0f, 13.0f, -1.0f, 26.0f, -10.0f, 4),
    NL_RECT(-16.0f, 3.3f, -2.0f, 3.5f, 8),
    NL_RECT(-16.0f, -11.0f, -2.0f, 11.0f, 8),
    NL_TRI(-18.5f, 11.0f, -8.5f, 11.0f, -13.5f, 25.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_12 = { NL_P_12, 26.0f };

static const nl_part_t NL_P_13[] = {
    NL_RECT(-3.3f, 3.3f, -14.0f, 26.0f, 0),
    NL_TRI(-9.0f, -16.0f, 9.0f, -16.0f, 0.0f, -26.0f, 1),
    NL_RECT(-3.3f, 13.0f, -14.0f, -8.0f, 4),
    NL_TRI(13.0f, -20.0f, 13.0f, -2.0f, 26.0f, -11.0f, 4),
    NL_RECT(-16.0f, 3.3f, -1.0f, 4.5f, 8),
    NL_RECT(-16.0f, -11.0f, -1.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_13 = { NL_P_13, 26.0f };

static const nl_part_t NL_P_14[] = {
    NL_RECT(-3.3f, 3.3f, -11.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -17.0f, -11.0f, 2),
    NL_TRI(-13.0f, -23.0f, -13.0f, -5.0f, -26.0f, -14.0f, 2),
    NL_RECT(-3.3f, 13.0f, -17.0f, -11.0f, 4),
    NL_TRI(13.0f, -23.0f, 13.0f, -5.0f, 26.0f, -14.0f, 4),
    NL_RECT(-16.0f, 3.3f, -4.0f, 1.5f, 8),
    NL_RECT(-16.0f, -11.0f, -4.0f, 10.0f, 8),
    NL_TRI(-18.5f, 10.0f, -8.5f, 10.0f, -13.5f, 24.0f, 8),
    NL_END
};
static const nl_shape_t NL_SH_14 = { NL_P_14, 26.0f };

static const nl_part_t NL_P_17[] = {
    NL_RECT(-3.3f, 3.3f, -12.0f, 26.0f, 0),
    NL_TRI(10.5f, -12.0f, -10.5f, -12.0f, 0.0f, -26.0f, 1),
    NL_RECT(-3.3f, 16.0f, -8.0f, -2.5f, 16),
    NL_RECT(11.0f, 16.0f, -8.0f, 8.0f, 16),
    NL_TRI(18.5f, 8.0f, 8.5f, 8.0f, 13.5f, 22.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_17 = { NL_P_17, 18.5f };

static const nl_part_t NL_P_18[] = {
    NL_RECT(-3.3f, 3.3f, -13.0f, 26.0f, 0),
    NL_RECT(-13.0f, 3.3f, -13.0f, -7.0f, 2),
    NL_TRI(-13.0f, -19.0f, -13.0f, -1.0f, -26.0f, -10.0f, 2),
    NL_RECT(-3.3f, 16.0f, -2.0f, 3.5f, 16),
    NL_RECT(11.0f, 16.0f, -2.0f, 11.0f, 16),
    NL_TRI(18.5f, 11.0f, 8.5f, 11.0f, 13.5f, 25.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_18 = { NL_P_18, 26.0f };

static const nl_part_t NL_P_20[] = {
    NL_RECT(-3.3f, 3.3f, -16.0f, 26.0f, 0),
    NL_RECT(-3.3f, 13.0f, -16.0f, -10.0f, 4),
    NL_TRI(13.0f, -22.0f, 13.0f, -4.0f, 26.0f, -13.0f, 4),
    NL_RECT(-3.3f, 16.0f, -3.0f, 2.5f, 16),
    NL_RECT(11.0f, 16.0f, -3.0f, 10.0f, 16),
    NL_TRI(18.5f, 10.0f, 8.5f, 10.0f, 13.5f, 24.0f, 16),
    NL_END
};
static const nl_shape_t NL_SH_20 = { NL_P_20, 26.0f };

static const nl_shape_t *nl_shape_for(uint8_t flags)
{
    switch (flags) {
        case 1: return &NL_SH_1;
        case 2: return &NL_SH_2;
        case 3: return &NL_SH_3;
        case 4: return &NL_SH_4;
        case 5: return &NL_SH_5;
        case 6: return &NL_SH_6;
        case 7: return &NL_SH_7;
        case 8: return &NL_SH_8;
        case 9: return &NL_SH_9;
        case 10: return &NL_SH_10;
        case 11: return &NL_SH_11;
        case 12: return &NL_SH_12;
        case 13: return &NL_SH_13;
        case 14: return &NL_SH_14;
        case 16: return &NL_SH_16;
        case 17: return &NL_SH_17;
        case 18: return &NL_SH_18;
        case 20: return &NL_SH_20;
        default: return &NL_SH_1;                        // 未知组合兜底直行
    }
}

// ---------- 大转向箭头（直行/左转/右转/掉头用车道组合字形放大 2.2 倍；左前/右前是直行字形旋转 ±45°） ----------
// SL=左前方、SR=右前方 是「稍向左/右」的斜向箭头（与 style 0 的 dir_angle、style 1 的 SL=-45°/SR=+45° 一致），
// 不是「直行+左转」组合；旋转角为屏幕坐标顺时针为正，绕放大后字形中心 (NL_CX, 168)。

#define NL_BIG_S 2.2f

static void nl_big_shape(const fig_xf_t *f, float a, uint8_t flags, float offx, float deg, fig_color_t c)
{
    const nl_shape_t *sh = nl_shape_for(flags);
    float cr = 1.0f, sr = 0.0f;
    if (deg != 0.0f) { float r = deg * (FIG_PI / 180.0f); cr = cosf(r); sr = sinf(r); }
    for (const nl_part_t *p = sh->parts; p->n; p++) {
        float q[8];
        for (int i = 0; i < p->n; i++) {
            float lx = offx + p->p[2 * i], ly = p->p[2 * i + 1];
            float rx = lx * cr - ly * sr, ry = lx * sr + ly * cr;
            q[2 * i]     = FIG_X(f, NL_CX + rx * NL_BIG_S);
            q[2 * i + 1] = FIG_Y(f, 168.0f + ry * NL_BIG_S);
        }
        fig_gfx_fill_poly(q, p->n, c, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
    }
}

static void nl_big_arrow(const fig_xf_t *f, float a, const char *dir, fig_color_t c)
{
    if (!strcmp(dir, "A")) {                              // 到达目的地：同心靶标
        fig_circle(f, NL_CX, 168.0f, 42.0f, c, a);
        fig_circle(f, NL_CX, 168.0f, 21.0f, NL_INK, a);
        fig_circle(f, NL_CX, 168.0f, 10.0f, c, a);
        return;
    }
    if (!strcmp(dir, "L"))  { nl_big_shape(f, a, 2, 0.0f, 0.0f, c); return; }
    if (!strcmp(dir, "R"))  { nl_big_shape(f, a, 4, 0.0f, 0.0f, c); return; }
    if (!strcmp(dir, "U"))  { nl_big_shape(f, a, 8, 7.6f, 0.0f, c); return; }        // 掉头门形 bbox 居中
    if (!strcmp(dir, "SL")) { nl_big_shape(f, a, 1, 0.0f, -45.0f, c); return; }      // 左前方：直行箭头逆时针 45°（指向左上）
    if (!strcmp(dir, "SR")) { nl_big_shape(f, a, 1, 0.0f,  45.0f, c); return; }      // 右前方：直行箭头顺时针 45°（指向右上）
    nl_big_shape(f, a, 1, 0.0f, 0.0f, c);                 // 直行 / 未知方向兜底
}

// ---------- 透视车道带（与 amap_lane_types.html 共用消失点、纵深投影与组合箭头字形） ----------

typedef struct {
    float wTop;
    float wBot;
    float yv;
} nl_lane_geo_t;

static void nl_geo_init(nl_lane_geo_t *geo, int n)
{
    geo->wTop = (NL_LANE_XT1 - NL_LANE_XT0) / (float)n;
    geo->wBot = (NL_LANE_XB1 - NL_LANE_XB0) / (float)n;
    geo->yv   = NL_LANE_TOP - (NL_LANE_XT1 - NL_LANE_XT0) * (NL_LANE_BOT - NL_LANE_TOP)
                              / (NL_LANE_XB1 - NL_LANE_XB0);   // 消失点 y ≈ 147.05
}

/// 高德方向码 → 方向位掩码（与 navigate.c lane_flags 一致）：
/// 1 直行，2 左转，4 右转，8 左掉头，16 右掉头；一个车道可同时含多个方向。
static uint8_t nl_lane_flags(uint8_t code)
{
    switch (code) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 1 | 2;
        case 3: return 4;
        case 4: return 1 | 4;
        case 5: return 8;
        case 6: return 2 | 4;
        case 7: return 1 | 2 | 4;
        case 8: return 16;
        case 9: return 1 | 8;
        case 10: return 1 | 16;
        case 11: return 2 | 8;
        case 12: return 4 | 16;
        case 13: return 1;                              // 直行 + 左侧道路变宽
        case 14: return 2 | 8;                          // 左转 + 左掉头 + 左侧变宽
        case 16: return 1 | 2 | 8;                      // 直行 + 左转 + 左掉头
        case 17: return 4 | 8;                          // 右转 + 左掉头
        case 18: return 2 | 4 | 8;                      // 左转 + 右转 + 左掉头
        case 19: return 1 | 4 | 8;                      // 直行 + 右转 + 左掉头
        case 20: return 2 | 16;                         // 左转 + 右掉头
        default: return 1;                              // 未知码 / 特殊车道（21、23）按直行兜底
    }
}

/// 旧 #j 协议的 f（15）与新 #J 协议的 ff（255）都表示「无 / 不推荐」，统一归一成 0xFF。
static uint8_t nl_norm_code(uint8_t code) { return code == 0x0F ? 0xFF : code; }

/// 把一个图元（矩形条 / 三角头，52 单位局部坐标）逐点透视投影到该车道槽：
/// 沿消失点近大远小、随车道汇聚中心线倾斜；窄车道按字形半宽自动缩小避免越界。
static void nl_lane_part(const fig_xf_t *f, float a, const nl_lane_geo_t *geo, int lane,
                         const nl_part_t *p, const nl_shape_t *sh, float scale, float dx,
                         bool flipY, fig_color_t c)
{
    float q[8];
    for (int i = 0; i < p->n; i++) {
        float lx = p->p[2 * i];
        float ly = flipY ? -p->p[2 * i + 1] : p->p[2 * i + 1];
        float y = geo->yv + (NL_GLYPH_CY - geo->yv) / (1.0f - (ly / 26.0f) * NL_GLYPH_DEPTH);
        float t = (y - NL_LANE_TOP) / (NL_LANE_BOT - NL_LANE_TOP);
        float w = geo->wTop + (geo->wBot - geo->wTop) * t;
        float cx = NL_LANE_XT0 + (NL_LANE_XB0 - NL_LANE_XT0) * t + (lane + 0.5f) * w;
        float s = fminf((46.0f / 52.0f) * (w / geo->wBot), 0.44f * w / sh->ext) * scale;
        q[2 * i]     = FIG_X(f, cx + dx * w + lx * s);
        q[2 * i + 1] = FIG_Y(f, y);
    }
    fig_gfx_fill_poly(q, p->n, c, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
}

/// 按方向位掩码画一个组合字形：part.dir==0 为共用竖杆，有任意推荐方向即高亮 on；
/// 其余图元按自身方向位是否命中 hot 选 on / off。
static void nl_draw_shape(const fig_xf_t *f, float a, const nl_lane_geo_t *geo, int lane,
                          uint8_t flags, float scale, float dx, bool flipY,
                          fig_color_t on, fig_color_t off, uint8_t hot)
{
    const nl_shape_t *sh = nl_shape_for(flags);
    for (const nl_part_t *p = sh->parts; p->n; p++) {
        fig_color_t c = (p->dir == 0) ? (hot ? on : off)
                                      : ((p->dir & hot) ? on : off);
        nl_lane_part(f, a, geo, lane, p, sh, scale, dx, flipY, c);
    }
}

/// 车道相对坐标矩形投影（x 为车道宽比例 -0.5..0.5，ly 为 52 单位纵坐标），用于公交车 / 禁行叉标记。
static void nl_lane_rect(const fig_xf_t *f, float a, const nl_lane_geo_t *geo, int lane,
                         float xf0, float xf1, float ly0, float ly1, fig_color_t c)
{
    float q[8];
    const float lx[4] = { xf0, xf1, xf1, xf0 };
    const float ly[4] = { ly0, ly0, ly1, ly1 };
    for (int i = 0; i < 4; i++) {
        float y = geo->yv + (NL_GLYPH_CY - geo->yv) / (1.0f - (ly[i] / 26.0f) * NL_GLYPH_DEPTH);
        float t = (y - NL_LANE_TOP) / (NL_LANE_BOT - NL_LANE_TOP);
        float w = geo->wTop + (geo->wBot - geo->wTop) * t;
        float cx = NL_LANE_XT0 + (NL_LANE_XB0 - NL_LANE_XT0) * t + (lane + 0.5f) * w;
        q[2 * i]     = FIG_X(f, cx + lx[i] * w);
        q[2 * i + 1] = FIG_Y(f, y);
    }
    fig_gfx_fill_poly(q, 4, c, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
}

/// 高德码 21 公交车道 / 23 可变车道：车道内直接写两字标签（「公交」/「可变」）。
/// 居中于车道中心纵深处，按该处车道宽自动缩字（1 车道约 22px 字高，8 车道缩到约 12px 仍留边）。
/// 文字用 cn24（FIG_TYPE_CN_BODY_SMALL）：推荐车道白字叠绿底，非推荐灰字叠深灰路面。
static void nl_lane_label(const fig_xf_t *f, float a, const nl_lane_geo_t *geo, int lane,
                          const char *text, fig_color_t c)
{
    const fig_text_style_t *base = &FIG_TYPE_CN_BODY_SMALL;
    float t = (NL_GLYPH_CY - NL_LANE_TOP) / (NL_LANE_BOT - NL_LANE_TOP);
    float w = geo->wTop + (geo->wBot - geo->wTop) * t;
    float cx = NL_LANE_XT0 + (NL_LANE_XB0 - NL_LANE_XT0) * t + (lane + 0.5f) * w;
    float k = (w * 0.78f) / fig_text_width(base, text);
    if (k > 0.95f) k = 0.95f;                           // 字高上限约 23px（同车道箭头主体高度）
    fig_text_style_t st = fig_text_scaled(base, k);
    fig_text_mid(&st, text, f, cx, NL_GLYPH_CY, c, a);
}

/// 高德码 255 不可走：透视禁行叉（四角斜臂 + 中心块）。
static void nl_block_cross(const fig_xf_t *f, float a, const nl_lane_geo_t *geo, int lane)
{
    nl_lane_rect(f, a, geo, lane, -0.30f, -0.22f, -22.0f, -14.0f, NL_BLOCK);
    nl_lane_rect(f, a, geo, lane,  0.22f,  0.30f,  14.0f,  22.0f, NL_BLOCK);
    nl_lane_rect(f, a, geo, lane,  0.22f,  0.30f, -22.0f, -14.0f, NL_BLOCK);
    nl_lane_rect(f, a, geo, lane, -0.30f, -0.22f,  14.0f,  22.0f, NL_BLOCK);
    nl_lane_rect(f, a, geo, lane, -0.24f,  0.24f,  -4.0f,   4.0f, NL_BLOCK);
}

/// 沿透视边画虚线（9 实 6 空，参考坐标），用于可变车道边线。
static void nl_dash_line(const fig_xf_t *f, float a, float x0, float y0, float x1, float y1,
                         float w, fig_color_t c)
{
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    if (len <= 0.01f) return;
    for (float pos = 0.0f; pos < len; pos += 15.0f) {
        float e = pos + 9.0f;
        if (e > len) e = len;
        float t0 = pos / len, t1 = e / len;
        nl_line(f, a, x0 + dx * t0, y0 + dy * t0, x0 + dx * t1, y0 + dy * t1, w, c);
    }
}

/// 无 #j 车道信息时的主转向 → 方向位掩码（与效果图 mainFlag 一致；掉头取左掉头轮廓，与顶部大箭头同向）。
static uint8_t nl_dir_flags(const char *dir)
{
    if (!strcmp(dir, "L"))  return 2;
    if (!strcmp(dir, "R"))  return 4;
    if (!strcmp(dir, "SL")) return 1 | 2;
    if (!strcmp(dir, "SR")) return 1 | 4;
    if (!strcmp(dir, "U"))  return 8;
    return 1;
}

/// 空态（lane_n == 0）：保留透视路面骨架 + 居中主转向大箭头，避免中部整块纯黑；
/// 全在静止层 .draw，不透明平涂、不增加脏矩形。
static void nl_empty_road(const fig_xf_t *f, float a, const fig_guidance_t *g)
{
    const float road[8] = { NL_LANE_XT0, NL_LANE_TOP, NL_LANE_XT1, NL_LANE_TOP,
                            NL_LANE_XB1, NL_LANE_BOT, NL_LANE_XB0, NL_LANE_BOT };
    nl_fill_poly(f, a, road, 4, NL_ROAD);
    nl_lane_geo_t geo;
    nl_geo_init(&geo, 1);
    nl_draw_shape(f, a, &geo, 0, nl_dir_flags(g->dir), 1.30f, 0.0f, false,
                  NL_LANE_DIM, NL_LANE_DIM, 0);
    nl_line(f, a, NL_LANE_XT0, NL_LANE_TOP, NL_LANE_XB0, NL_LANE_BOT, 2.2f, NL_EMPTY_EDGE);
    nl_line(f, a, NL_LANE_XT1, NL_LANE_TOP, NL_LANE_XB1, NL_LANE_BOT, 2.2f, NL_EMPTY_EDGE);
    nl_line(f, a, NL_LANE_XB0 - 3.0f, NL_LANE_BOT, NL_LANE_XB1 + 3.0f, NL_LANE_BOT, 2.0f, NL_EMPTY_EDGE);
}

/// `#CN` 引导原句（已含「进入 XX」等，固件不再拼前缀），有/无车道信息都显示（T-156）：
/// 位于车道带底边 y346 与全程进度 y400 之间的 y368 槽位，UTF-8 安全截断 14 字符；
/// cn24 亮度用 `NL_SEP`（0xe4eaf4）、字号由 0.85 提到 1.0（超宽自动缩到 340px 内不越圆屏）；
/// 走查时该行让位给用例标注。静止层 .draw，随 `#CN` 变化触发静止层重绘。
static void nl_road_line(const fig_xf_t *f, float a, const fig_cruise_now_t *n)
{
    if (!n || !n->road[0] || fig__guidance_lanetest_name()) return;
    char name[64];
    int len = 0, chars = 0;
    const char *s = n->road;
    while (*s && chars < 14) {
        size_t rem = strlen(s);
        int step = ((*s & 0xE0) == 0xE0) ? (((*s & 0xF0) == 0xF0) ? 4 : 3)
                 : ((*s & 0x80) ? 2 : 1);
        if ((size_t)step > rem || len + step >= (int)sizeof(name) - 1) break;
        memcpy(name + len, s, step);
        len += step; s += step; chars++;
    }
    name[len] = '\0';
    float w = fig_text_width(&FIG_TYPE_CN_BODY_SMALL, name);
    float k = w > 340.0f ? 340.0f / w : 1.0f;       // 默认 1.0 倍（约 24px），长句自适应不越过 y368 处圆弦
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_CN_BODY_SMALL, k);
    fig_text_mid(&st, name, f, NL_CX, 368.0f, NL_SEP, a);
}

static void nl_lane_band(const fig_xf_t *f, float a, const fig_guidance_t *g, const fig_cruise_now_t *cruise)
{
    int n = g->lane_n;
    if (n <= 0) { nl_empty_road(f, a, g); return; }
    if (n > 8) n = 8;                                   // 车道协议上限
    nl_lane_geo_t geo;
    nl_geo_init(&geo, n);
    const float wTop = geo.wTop, wBot = geo.wBot;
    const float road[8] = { NL_LANE_XT0, NL_LANE_TOP, NL_LANE_XT1, NL_LANE_TOP,
                            NL_LANE_XB1, NL_LANE_BOT, NL_LANE_XB0, NL_LANE_BOT };
    nl_fill_poly(f, a, road, 4, NL_ROAD);

    bool var_lane[8] = { false };
    bool widen0 = false;
    float xbot_widen0 = NL_LANE_XB0;
    for (int i = 0; i < n; i++) {
        uint8_t bg = nl_norm_code(g->lane_bg[i]);
        uint8_t fr = nl_norm_code(g->lane_fr[i]);
        bool blocked = bg == 0xFF;
        bool rec = !blocked && fr != 0xFF;              // 0xFF：该车道不推荐
        bool widen = !blocked && (bg == 13 || bg == 14 || (rec && (fr == 13 || fr == 14)));
        bool bus = !blocked && bg == 21;
        bool var = !blocked && bg == 23;
        var_lane[i] = var;
        uint8_t all = blocked ? 0 : nl_lane_flags(bg);
        uint8_t hot = rec ? nl_lane_flags(fr) : 0;      // 推荐方向子集（可为 all 的一部分）
        fig_color_t roadFill = rec ? NL_LANE_GREEN : NL_ROAD;
        fig_color_t on = rec ? NL_LANE_ARROW : NL_LANE_DIM;
        fig_color_t off = NL_LANE_DIM;

        float xt0 = NL_LANE_XT0 + i * wTop, xt1 = xt0 + wTop;
        float xb0 = NL_LANE_XB0 + i * wBot, xb1 = xb0 + wBot;
        float xtn = xt0, xbn = xb0;
        if (widen) {                                    // 左侧楔形变宽：原左外缘改为虚线分隔，新外缘向左下张开
            float dxTop = 4.0f * (wTop / (NL_LANE_XT1 - NL_LANE_XT0));
            float dxBot = 54.0f * (wBot / (NL_LANE_XB1 - NL_LANE_XB0));
            xtn = xt0 - dxTop;
            xbn = xb0 - dxBot;
            float wedge[8] = { xtn, NL_LANE_TOP, xt0, NL_LANE_TOP, xb0, NL_LANE_BOT, xbn, NL_LANE_BOT };
            nl_fill_poly(f, a, wedge, 4, roadFill);
            if (i == 0) { widen0 = true; xbot_widen0 = xbn; }
        }
        if (rec || widen) {
            float lane[8] = { xt0, NL_LANE_TOP, xt1, NL_LANE_TOP, xb1, NL_LANE_BOT, xb0, NL_LANE_BOT };
            nl_fill_poly(f, a, lane, 4, roadFill);
        }
        if (blocked) {
            nl_block_cross(f, a, &geo, i);
        } else if (bus) {                               // 公交车道：车道内写「公交」
            nl_lane_label(f, a, &geo, i, "公交", rec ? NL_WHITE : NL_LANE_DIM);
        } else if (var) {                               // 可变车道：虚线边线 + 车道内写「可变」
            nl_lane_label(f, a, &geo, i, "可变", rec ? NL_WHITE : NL_LANE_DIM);
        } else {
            // 背景 bg 给出可行驶方向全集；前景 fr 给出本次推荐的方向子集：
            // 推荐车道绿底，命中的方向绿箭头、同车道其余方向灰箭头；非推荐车道整体灰。
            nl_draw_shape(f, a, &geo, i, all, 1.0f, 0.0f, false, on, off, rec ? hot : 0);
        }
        if (widen) {
            for (int k = 0; k < 5; k++) {
                float t0 = 0.04f + k * 0.19f, t1 = t0 + 0.11f;
                nl_line(f, a, xt0 + (xb0 - xt0) * t0, NL_LANE_TOP + (NL_LANE_BOT - NL_LANE_TOP) * t0,
                        xt0 + (xb0 - xt0) * t1, NL_LANE_TOP + (NL_LANE_BOT - NL_LANE_TOP) * t1, 2.0f, NL_SEP);
            }
            nl_line(f, a, xtn, NL_LANE_TOP, xbn, NL_LANE_BOT, 2.2f, NL_EDGE);
        }
    }
    // 车道分隔虚线（可变车道相邻边线改用 9/6 虚线）
    for (int i = 1; i < n; i++) {
        float xt = NL_LANE_XT0 + i * wTop, xb = NL_LANE_XB0 + i * wBot;
        if (var_lane[i - 1] || var_lane[i]) {
            nl_dash_line(f, a, xt, NL_LANE_TOP, xb, NL_LANE_BOT, 2.2f, NL_EDGE);
        } else {
            for (int k = 0; k < 5; k++) {
                float t0 = 0.04f + k * 0.19f, t1 = t0 + 0.11f;
                nl_line(f, a, xt + (xb - xt) * t0, NL_LANE_TOP + (NL_LANE_BOT - NL_LANE_TOP) * t0,
                        xt + (xb - xt) * t1, NL_LANE_TOP + (NL_LANE_BOT - NL_LANE_TOP) * t1, 2.0f, NL_SEP);
            }
        }
    }
    if (!widen0) {
        if (var_lane[0]) nl_dash_line(f, a, NL_LANE_XT0, NL_LANE_TOP, NL_LANE_XB0, NL_LANE_BOT, 2.2f, NL_EDGE);
        else             nl_line(f, a, NL_LANE_XT0, NL_LANE_TOP, NL_LANE_XB0, NL_LANE_BOT, 2.2f, NL_EDGE);
    }
    if (var_lane[n - 1]) nl_dash_line(f, a, NL_LANE_XT1, NL_LANE_TOP, NL_LANE_XB1, NL_LANE_BOT, 2.2f, NL_EDGE);
    else                 nl_line(f, a, NL_LANE_XT1, NL_LANE_TOP, NL_LANE_XB1, NL_LANE_BOT, 2.2f, NL_EDGE);
    nl_line(f, a, (widen0 ? xbot_widen0 : NL_LANE_XB0) - 3.0f, NL_LANE_BOT,
            NL_LANE_XB1 + 3.0f, NL_LANE_BOT, 2.0f, NL_EDGE);
}

/// 调试走查标注（`guidance lanetest`）：车道带下方居中一行「序号/总数 用例名」；正常导航时 getter 返回 NULL，
/// 本函数不落任何像素。与空态路名同一 y 槽位，走查期间空态路名已让位，不会重叠。
static void nl_lanetest_caption(const fig_xf_t *f, float a)
{
    const char *cap = fig__guidance_lanetest_name();
    if (!cap || !cap[0]) return;
    char text[56];
    int len = 0, chars = 0;
    for (const char *s = cap; *s && chars < 13; ) {      // UTF-8 安全截断到 13 字
        size_t rem = strlen(s);
        int step = ((*s & 0xE0) == 0xE0) ? (((*s & 0xF0) == 0xF0) ? 4 : 3)
                 : ((*s & 0x80) ? 2 : 1);
        if ((size_t)step > rem || len + step >= (int)sizeof(text) - 1) break;
        memcpy(text + len, s, step);
        len += step; s += step; chars++;
    }
    text[len] = '\0';
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_CN_BODY_SMALL, 0.78f);
    fig_text_mid(&st, text, f, NL_CX, 368.0f, NL_LANE_DIM, a);
}

// ---------- 左上角标、右上限速、底部进度 ----------

/// 左上角标：竖排三色灯 + #G 数字统一包进一个圆角胶囊（较最初左移 30px / 下移 40px），未知隐藏，不占中文字库。
static void nl_light_corner(const fig_xf_t *f, float a, int count, fig_color_t white)
{
    if (count < 0) return;
    char num[8];
    snprintf(num, sizeof num, "%d", count > 99 ? 99 : count);
    fig_rrect(f, 64.0f, 106.0f, 78.0f, 46.0f, 12.0f, NL_CORNER, a);     // figos-lint: allow (左角标胶囊边框圆角，非按钮容器)
    fig_rrect(f, 65.5f, 107.5f, 75.0f, 43.0f, 10.5f, NL_CAPSULE, a);     // figos-lint: allow (左角标胶囊背景圆角，非按钮容器)
    fig_circle(f, 76.0f, 114.0f, 4.5f, NL_RED, a);
    fig_circle(f, 76.0f, 127.0f, 4.5f, NL_AMBER, a);
    fig_circle(f, 76.0f, 140.0f, 4.5f, NL_GREEN, a);
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_CN_LABEL_MEDIUM, 0.90f);
    fig_text_mid(&st, num, f, 112.0f, 129.0f, white, a);
}

/// 右上限速：红圈黑底白字，仅电子眼限速存在时显示。
static void nl_limit_corner(const fig_xf_t *f, float a, int lim, fig_color_t white)
{
    if (lim <= 0) return;
    char num[8];
    snprintf(num, sizeof num, "%d", lim > 999 ? 999 : lim);
    fig_circle(f, 356.0f, 92.0f, 23.0f, NL_RED, a);
    fig_circle(f, 356.0f, 92.0f, 17.5f, NL_INK, a);
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_DISPLAY_SMALL, 0.46f);
    fig_text_mid(&st, num, f, 356.0f, 92.0f, white, a);
}

/// PLAN-038 进度条路况着色：把 #U 路况桶按里程比例叠在绿底上——缓行黄、拥堵红、严重拥堵深红。
/// 只画游标 px 右侧（已走段随后由灰蓝盖住），左右各让出圆角 NL_PROG_R 保持底轨圆角轮廓不变。
static void nl_jam_segs(const fig_xf_t *f, float a, float x0, float y0, float px)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!g || !g->jam_n) return;
    float lo = x0 + NL_PROG_R, hi = x0 + NL_PROG_W - NL_PROG_R;
    if (lo < px) lo = px;
    int n = g->jam_n;
    for (int i = 0; i < n; ) {
        int st = g->jam[i], j = i + 1;
        while (j < n && g->jam[j] == st) j++;              // 合并相邻同状态桶成一段
        if (st > 0) {
            float sx = x0 + (float)i / (float)n * NL_PROG_W, ex = x0 + (float)j / (float)n * NL_PROG_W;
            if (sx < lo) sx = lo;
            if (ex > hi) ex = hi;
            if (ex > sx + 0.25f) {
                fig_color_t c = st == 1 ? NL_AMBER : (st == 2 ? NL_RED : NL_JAM_HARD);
                fig_rrect(f, sx, y0, ex - sx, NL_PROG_H, 1.0f, c, a);   // figos-lint: allow (进度条路况段微圆角)
            }
        }
        i = j;
    }
}

/// 底部横向行程进度线：与极简新版 style 1 完全一致的版式；未走完绿底上按 #U 路况桶叠色（PLAN-038）。
static void nl_progress(const fig_xf_t *f, float a, float frac)
{
    float x0 = NL_CX - NL_PROG_W / 2.0f, y0 = NL_PROG_Y - NL_PROG_H / 2.0f;
    float b = 1.5f, r = NL_PROG_R;
    fig_rrect(f, x0 - b, y0 - b, NL_PROG_W + 2.0f * b, NL_PROG_H + 2.0f * b, r + b, NL_PROG_BORDER, a);   // figos-lint: allow (进度线边框圆角)
    fig_rrect(f, x0, y0, NL_PROG_W, NL_PROG_H, r, NL_PROG_TODO, a);   // figos-lint: allow (进度线未走完底色圆角)
    float px = x0 + nl_clamp(frac, 0.0f, 1.0f) * NL_PROG_W;
    nl_jam_segs(f, a, x0, y0, px);
    if (px > x0 + 0.5f)
        fig_rrect(f, x0, y0, px - x0, NL_PROG_H, r, NL_PROG_DONE, a);   // figos-lint: allow (进度线已走完底色圆角)
    fig_circle(f, px - 1.25f, NL_PROG_Y, 8.5f, NL_OUTLINE, a);
    fig_circle(f, px - 1.25f, NL_PROG_Y, 7.0f, NL_WHITE, a);
    nl_head(f, a, px - 3.0f, NL_PROG_Y, 90.0f, 6.0f, NL_PROG_MARK);
}

/// 外圈：仅倒计时环生效（非直行、未到达、距离 ≤500m）时画底轨 + 琥珀弧；其余时刻不画外圈（T-152）。
/// 超速红带始终独立叠加；与 style 1 一致，全程进度由底部横向进度条承担。
static void nl_rings(const fig_xf_t *f, float a, const fig_guidance_t *g, const fig_cruise_now_t *n,
                     float ringShown, bool ringActive)
{
    bool near = !strcmp(g->dir, "S") ? false : g->dist <= NL_NEAR_M;
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;
    if (ringActive) {
        nl_ring_full(f, a, NL_RING_R, 6.0f, NL_TRACK);
        nl_arc(f, a, ringShown, NL_RING_R, near ? 9.0f : 6.0f, NL_AMBER);
    }
    if (over) nl_ring_full(f, a, NL_OVER_R, 5.0f, NL_RED);
}

// ---------- 圆环状态（按导航包更新，.draw 只读取） ----------
// 与 style 1 相同：圆环画在静止层 .draw，只在收到新包时更新，避免逐帧改变帧哈希而击穿 retained 路径。

static uint32_t s_anim_ver;
static float   s_ring_shown, s_trip_shown = -1.0f;
static bool    s_ring_active;

void nav_lane3_reset(void)
{
    s_anim_ver = 0;
    s_ring_shown = 0; s_trip_shown = -1.0f; s_ring_active = false;
}

static void nl_anim_update(void)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!g || !fig_guidance_ready()) return;
    uint32_t v = fig_guidance_version();
    bool isS = !strcmp(g->dir, "S");
    bool ringActive = !isS && g->dist <= NL_FAR_M && !fig_guidance_arrived();   // 到达提示期间不画外圈
    s_ring_active = ringActive;
    if (v == s_anim_ver) return;
    s_anim_ver = v;
    s_ring_shown = ringActive ? (float)(NL_FAR_M - g->dist) / NL_FAR_M : 0.0f;
    s_trip_shown = fig_guidance_trip_frac();
}

void nav_lane3_step(float dt)
{
    (void)dt;
    if (!fig_guidance_ready() || fig_guidance_stale()) return;
    nl_anim_update();
}

// ---------- 静止层 ----------

void nav_lane3_draw(const fig_xf_t *f, float a)
{
    fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, NL_INK, a);  // 纯黑圆底
    fig_weather_fx_burst_draw(f, a);                            // PLAN-029：天气背景（爆发时替换纯黑底）

    if (!fig_guidance_ready()) {
        fig_icon(f, FIG_ICON_LOCATION, NL_CX, 150, FIG_ICON_SIZE_XL, NL_OUTLINE, a * 0.5f);
        fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待导航", f, NL_CX, 250, NL_OUTLINE, a * 0.7f);
        return;
    }
    const fig_guidance_t *g = fig_guidance_now();
    if (fig_guidance_stale()) {
        nl_ring_full(f, a, NL_RED_R, 10.0f, NL_RED);
        fig_text_style_t st = fig_text_scaled(&FIG_TYPE_DISPLAY_MEDIUM, 0.85f);
        fig_text_mid(&st, "NO DATA", f, NL_CX, 300, NL_RED, a);
        return;
    }
    const fig_cruise_now_t *n = fig_cruise_now();
    bool near = !strcmp(g->dir, "S") ? false : g->dist <= NL_NEAR_M;
    nl_rings(f, a, g, n, s_ring_shown, s_ring_active);
    nl_big_arrow(f, a, g->dir, near ? NL_AMBER : NL_WHITE);
    nl_lane_band(f, a, g, n);
    nl_road_line(f, a, n);   // T-156: 有/无车道都显示 #CN 引导原句（走查时让位给用例标注）
    nl_lanetest_caption(f, a);
}

// ---------- 动态层与脏矩形 ----------

void nav_lane3_draw_moving(const fig_xf_t *f, float a)
{
    if (!fig_guidance_ready() || fig_guidance_stale()) return;
    const fig_guidance_t *g = fig_guidance_now();
    if (!g) return;

    char dt[24];
    if (g->dist >= 1000) snprintf(dt, sizeof dt, "%.1f km", g->dist / 1000.0f);
    else snprintf(dt, sizeof dt, "%d m", g->dist);
    fig_text_style_t ds = fig_text_scaled(&FIG_TYPE_DISPLAY_LARGE, 0.55f);
    fig_text_mid(&ds, dt, f, NL_CX, NL_DIST_Y, NL_WHITE, a);

    nl_light_corner(f, a, g->lights_to_turn, NL_WHITE);

    const fig_cruise_now_t *n = fig_cruise_now();
    if (n && n->has_cam && n->cam_limit > 0) nl_limit_corner(f, a, (int)n->cam_limit, NL_WHITE);

    if (s_trip_shown >= 0.0f) nl_progress(f, a, s_trip_shown);
}

static int nl_add_box(int b[][4], int n, int max, float x0, float y0, float x1, float y1)
{
    if (n >= max) return n;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > FIG_REF_W) x1 = FIG_REF_W;
    if (y1 > FIG_REF_H) y1 = FIG_REF_H;
    if (x0 >= x1 || y0 >= y1) return n;
    b[n][0] = (int)x0; b[n][1] = (int)y0; b[n][2] = (int)x1; b[n][3] = (int)y1;
    return n + 1;
}

int nav_lane3_moving_boxes(int b[][4], int max)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!fig_guidance_ready() || !g || fig_guidance_stale()) return 0;
    int nb = 0;
    nb = nl_add_box(b, nb, max, 152.0f, 42.0f, 314.0f, 98.0f);          // 顶部距离
    if (g->lights_to_turn >= 0)
        nb = nl_add_box(b, nb, max, 60.0f, 102.0f, 146.0f, 156.0f);     // 左角标胶囊
    const fig_cruise_now_t *n = fig_cruise_now();
    if (n && n->has_cam && n->cam_limit > 0)
        nb = nl_add_box(b, nb, max, 328.0f, 64.0f, 384.0f, 120.0f);     // 右上限速
    if (s_trip_shown >= 0.0f)
        nb = nl_add_box(b, nb, max, NL_CX - NL_PROG_W / 2.0f - 14.0f, NL_PROG_Y - 14.0f,
                        NL_CX + NL_PROG_W / 2.0f + 14.0f, NL_PROG_Y + 14.0f);
    return nb;
}
