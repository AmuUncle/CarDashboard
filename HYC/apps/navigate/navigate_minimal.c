// 极简导航 HUD（PLAN-025 样式 1）：保留完整导航信息，但按极简圆形版式重新分配。
// 与 navigate.c 的 MotoNav 大箭头页并存，由 fig__guidance_style() 分发调用；
// 本文件只负责绘制与动画状态，不定义 fig_screen_t / fig_app_t，也不碰按键与生命周期。
//
// 版面（466×466 参考空间，自上而下）：
//   顶部左肩：七段车速 + km/h（超速转红）
//   顶部正中：红圈黑底白字限速牌 + 其下到电子眼的距离
//   顶部右肩：弱 GPS 徽标；限速牌下方细胶囊横幅（重新规划 / 更快路线）
//   车道行：主行上方的整条蓝色底带，推荐车道白色箭头、非推荐车道深蓝箭头
//   主行：左侧大号转向箭头（远距白杆灰转预览），右侧超大距离数字 + 单位
//   动作行：两行居中——第一行中文动作词（白），第二行「进入 道路名」（灰）
//   底部三栏：定位图标 + 剩余距离 / 时钟图标 + 剩余分钟 / 红绿灯图标 + 红灯数（由 NM_SHOW_STATS 控制）
//   最底部：横向行程进度线（未走完绿色 / 已走完浅蓝灰 / 浅色边框 + 蓝色三角当前位置标记）
//   外缘：底轨、倒计时环、全程环、超速红带、断流红环（全部沿用现有语义）
//
// 数据源仍只有 fig_guidance 与 fig_cruise 两块 RAM 快照；无地图、无 PSRAM 图形缓冲、无动态内存分配、无任务或阻塞。
// 配色是本页独立色板，不读 fig_theme()、不改 OS 主题；逐行以 figos-lint: allow 显式豁免 AGENTS.md 规则 1。
#include "navigate_minimal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ----- 本页独立色板（不碰 OS 主题） -----
// 颜色集中在下面 15 个常量里，全部按 RGB565 平涂电平选取（R/B = 8n+4，G = 4m+2），
// 使面板的有序抖动不会让平涂区域出现颗粒或偏色；交通红对应常见限速牌的饱和红。
#define NM_HEX(h)   { (((h) >> 16) & 255) / 255.0f, (((h) >> 8) & 255) / 255.0f, ((h) & 255) / 255.0f }
static const fig_color_t NM_WHITE   = NM_HEX(0xffffff);   // figos-lint: allow (本页独立配色，不读主题)
static const fig_color_t NM_INK     = NM_HEX(0x000000);   // figos-lint: allow (本页独立配色，不读主题)
static const fig_color_t NM_GREY    = NM_HEX(0x6c6e6c);   // figos-lint: allow (弱文字 / 远距灰转预览)
static const fig_color_t NM_CAPSULE = NM_HEX(0x141214);   // figos-lint: allow (车道胶囊与横幅暗底)
static const fig_color_t NM_TRACK   = NM_HEX(0x2c2e2c);   // figos-lint: allow (外圈底轨)
static const fig_color_t NM_OUTLINE = NM_HEX(0xa4a2a4);   // figos-lint: allow (细灰轨 / GPS 徽标外圈)
static const fig_color_t NM_AMBER   = NM_HEX(0xfcba3c);   // figos-lint: allow (近距提醒 / 倒计时环 / 横幅)
static const fig_color_t NM_GREEN   = NM_HEX(0x9cd694);   // figos-lint: allow (全程环 / 到达 / 绿灯)
static const fig_color_t NM_RED     = NM_HEX(0xf4222c);   // figos-lint: allow (限速牌 / 超速 / 断流 / 红灯)
static const fig_color_t NM_LANE_BG = NM_HEX(0x0c5efc);   // figos-lint: allow (车道信息蓝色底带，参照高德蓝底白箭头)
static const fig_color_t NM_LANE_DIM = NM_HEX(0x0c2a84);  // figos-lint: allow (非推荐车道深蓝箭头)
static const fig_color_t NM_PROG_TODO  = NM_HEX(0x0cca6c); // figos-lint: allow (进度线未走完底色 #0dcb6f)
static const fig_color_t NM_PROG_DONE  = NM_HEX(0x9cb6cc); // figos-lint: allow (进度线已走完底色 #9fb5cd)
static const fig_color_t NM_PROG_BORDER = NM_HEX(0xd4d6e4); // figos-lint: allow (进度线边框 #d2d7e7)
static const fig_color_t NM_PROG_MARK  = NM_HEX(0x2462cc); // figos-lint: allow (进度线当前位置三角 #2163cb)

// ----- 版式常量（466 参考像素） -----
#define NM_CX         233.0f    // 屏幕中心（= FIG_REF_C）
#define NM_RING_R     222.0f    // 底轨 / 倒计时环 / 全程环的中心半径
#define NM_OVER_R     230.5f    // 超速红带半径（228…233）
#define NM_RED_R      227.0f    // 断流红环半径（222…232）
#define NM_FAR_M      500       // 大于此距离：远距预览，不启动倒计时环
#define NM_NEAR_M     100       // 小于等于此距离：箭头与进度条转橙
#define NM_SIGN_Y     60.0f     // 顶部正中限速牌圆心 y
#define NM_SIGN_R     27.0f     // 限速牌外半径
#define NM_SPEED_CX   134.0f    // 顶部左肩七段车速的水平中心（原 114，右移 20 px）
#define NM_ARROW_Y    150.0f    // 主行箭头区顶边（箭头 + 距离 + 动作 + 路名整组在屏幕上垂直居中）
#define NM_ARROW_K    1.10f
#define NM_ARROW_X0   84.0f     // 主行箭头区固定左边缘（与距离数字一起水平居中）
#define NM_DIST_X     194.0f    // 距离数字固定左边缘：紧挨箭头右侧（84 + 100×1.10）
#define NM_DIST_Y     194.0f    // 距离数字与单位的垂直中心（箭头区纵向中点）
#define NM_CAPTION_Y  266.0f    // 动作词行（第一行）的垂直中心
#define NM_ROAD_Y     304.0f    // 路名行（第二行）的垂直中心
#define NM_LANES_Y    80.0f    // 车道信息蓝带顶边（移到屏幕最顶部）
#define NM_LANES_H    40.0f     // 车道信息蓝带高度
#define NM_LANES_W    38.0f     // 单车道宽
#define NM_LANES_BG_PAD_X 6.0f  // 蓝色背景相对车道箭头组的左右内边距
#define NM_LANES_BG_PAD_Y 4.0f  // 蓝色背景相对车道箭头组的上下内边距
#define NM_STATS_Y    336.0f    // 底部三栏图标顶边（原 316，整体下移 20 px）
#define NM_STATS_VAL_Y (NM_STATS_Y + 44.0f)   // 三栏数值垂直中心（相对图标基准的偏移，随 NM_STATS_Y 一起移动）
#define NM_STATS_GAP  100.0f    // 三栏中心间距（整体收窄，原 133）
#define NM_STATS_X1   (NM_CX - NM_STATS_GAP)
#define NM_STATS_X2   NM_CX
#define NM_STATS_X3   (NM_CX + NM_STATS_GAP)
#define NM_DIV1       (NM_CX - NM_STATS_GAP / 2.0f)   // 三栏之间的两条竖分隔线
#define NM_DIV2       (NM_CX + NM_STATS_GAP / 2.0f)
#define NM_BANNER_Y   120.0f    // 细胶囊横幅的垂直中心
#define NM_GPS_X      360.0f    // 右上肩弱 GPS 徽标圆心
#define NM_GPS_Y      66.0f
#define NM_PROG_Y     400.0f    // 底部横向行程进度线的 y
#define NM_PROG_W     160.0f    // 进度线总宽（原 240，缩减 80 px）
#define NM_PROG_H      6.0f     // 进度线粗细

// ----- 显示开关（实机屏幕小，先隐藏车速与底部三栏；改为 1 即恢复，相关代码全部保留） -----
#define NM_SHOW_SPEED  0
#define NM_SHOW_STATS  0
#define NM_SHOW_LIMIT  0

static float nm_clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------- 基础矢量工具 ----------
// 所有直接落到底层 fig_gfx_* 的调用都要先经 FIG_X/FIG_Y 与 f->k 变换，
// 并在行尾保留 `figos-lint: allow` 标记（figos-lint 规则 2）。

static void nm_line(const fig_xf_t *f, float a, float x0, float y0, float x1, float y1, float w, fig_color_t c)
{
    fig_gfx_line(FIG_X(f, x0), FIG_Y(f, y0), FIG_X(f, x1), FIG_Y(f, y1), w * f->k, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

static void nm_head(const fig_xf_t *f, float a, float x, float y, float deg, float s, fig_color_t c)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar), px = cosf(ar), py = sinf(ar);  // 前方向量 / 右垂直向量
    float q[6] = {
        FIG_X(f, x + dx * s),        FIG_Y(f, y + dy * s),
        FIG_X(f, x + px * s * 0.8f), FIG_Y(f, y + py * s * 0.8f),
        FIG_X(f, x - px * s * 0.8f), FIG_Y(f, y - py * s * 0.8f),
    };
    fig_gfx_fill_poly(q, 3, c, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
}

/// 从 12 点起顺时针画一段圆弧（fig_gfx_arc 的 0 在 3 点钟，故起点为 -π/2）。
static void nm_arc(const fig_xf_t *f, float a, float frac, float r, float w, fig_color_t c)
{
    float a0 = -FIG_PI / 2.0f, a1 = a0 + frac * 2.0f * FIG_PI;
    fig_gfx_arc(FIG_X(f, NM_CX), FIG_Y(f, NM_CX), r * f->k, w * f->k, a0, a1, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

static void nm_ring_full(const fig_xf_t *f, float a, float r, float w, fig_color_t c)
{
    fig_gfx_arc(FIG_X(f, NM_CX), FIG_Y(f, NM_CX), r * f->k, w * f->k, 0.0f, 2.0f * FIG_PI, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

/// 距离数值部分（单位另行绘制且字号更小）：≥1000m 输出 "1.2"，否则输出 "300"。
static void nm_dist_num(int m, char *out, size_t n)
{
    if (m < 0) m = 0;
    if (m >= 1000) snprintf(out, n, "%.1f", m / 1000.0);
    else snprintf(out, n, "%d", m);
}

/// 方向码 → 中文动作词（用于主行下方说明）。
static const char *nm_dir_label(const char *dir)
{
    if (!strcmp(dir, "L"))  return "左转";
    if (!strcmp(dir, "R"))  return "右转";
    if (!strcmp(dir, "SL")) return "稍向左转";
    if (!strcmp(dir, "SR")) return "稍向右转";
    if (!strcmp(dir, "U"))  return "掉头";
    if (!strcmp(dir, "A"))  return "到达目的地";
    return "直行";
}

/// 手机路口角度与方向码左右一致时采信，否则退回方向码默认角度。
static bool nm_dir_angle(const fig_guidance_t *g, float *deg)
{
    const char *d = g->dir;
    bool left = !strcmp(d, "L") || !strcmp(d, "SL");
    bool right = !strcmp(d, "R") || !strcmp(d, "SR");
    if (!isnan(g->angle) && (left || right)) {
        if ((left && g->angle < 0) || (right && g->angle > 0)) {
            *deg = nm_clamp((float)g->angle, -150.0f, 150.0f);
            return true;
        }
    }
    if (!strcmp(d, "L"))  { *deg = -90.0f; return true; }
    if (!strcmp(d, "R"))  { *deg =  90.0f; return true; }
    if (!strcmp(d, "SL")) { *deg = -45.0f; return true; }
    if (!strcmp(d, "SR")) { *deg =  45.0f; return true; }
    return false;
}

// ---------- 主行箭头 ----------
// 弯折箭头：竖直主干向上到拐点 (ox, oy)，经二次贝塞尔圆角转向 deg 度后伸出横臂并加三角箭头。
// stemC / armC 可不同：远距预览是「白色直杆 + 灰色转向臂」。

static void nm_bent(const fig_xf_t *f, float a, float ox, float oy, float stem, float arm,
                    float deg, float fillet, float w, fig_color_t stemC, fig_color_t armC,
                    float *hx, float *hy)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar);
    float t = fillet * tanf(fabsf(ar) / 2.0f);
    if (fabsf(deg) > 3.0f) {
        float minT = fminf(fillet * 0.55f, fillet);  // 小角度也要看得出圆角，不能变成硬折角
        if (t < minT) t = minT;
    }
    t = fminf(t, fillet); t = fminf(t, arm * 0.7f); t = fminf(t, stem * 0.7f);
    float p1x = ox, p1y = oy + t, p2x = ox + dx * t, p2y = oy + dy * t;
    *hx = ox + dx * arm; *hy = oy + dy * arm;
    if (t < 0.5f && stemC.r == armC.r && stemC.g == armC.g && stemC.b == armC.b) {
        nm_line(f, a, ox, oy + stem, *hx, *hy, w, stemC);   // 直行同色：一条整线，无接缝
        return;
    }
    float xy[28];
    int n = 0;
    xy[n++] = FIG_X(f, p1x); xy[n++] = FIG_Y(f, p1y);
    for (int i = 1; i <= 10; i++) {                         // 二次贝塞尔：从 p1 经拐点 (ox,oy) 到 p2
        float u = (float)i / 10.0f, v = 1.0f - u;
        xy[n++] = FIG_X(f, v * v * p1x + 2.0f * v * u * ox + u * u * p2x);
        xy[n++] = FIG_Y(f, v * v * p1y + 2.0f * v * u * oy + u * u * p2y);
    }
    xy[n++] = FIG_X(f, *hx); xy[n++] = FIG_Y(f, *hy);
    fig_gfx_polyline(xy, n / 2, w * f->k, armC, a);   // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
    nm_line(f, a, ox, oy + stem, p1x, p1y, w, stemC);
}

/// 在主行左侧绘制转向/掉头/到达/直行箭头；far 为真时改用「白杆 + 灰转」远距预览。
/// 所有方向共用同一套局部尺寸（100×80 局部盒 ×k）：统一线宽 W=16、箭头长 HEAD=24、
/// 垂直外切范围 y∈[0,80]（含线宽与箭头），水平居中于 [x0, x0+100k]，因此不会出现某个方向偏大或偏小。
static void nm_arrow(const fig_xf_t *f, float a, const fig_guidance_t *g, float x0,
                     fig_color_t col, fig_color_t dim, fig_color_t green, bool far)
{
    const float k = NM_ARROW_K, y0 = NM_ARROW_Y;
    const float W = 16.0f * k, HEAD = 24.0f * k;
    float cx = x0 + 50.0f * k;                              // 箭头区水平中心
    float deg;
    if (!strcmp(g->dir, "A")) {                             // 到达靶标：直径 80k，与其它箭头等高
        float cy = y0 + 40.0f * k;
        fig_color_t c = col.r > 0.9f && col.g > 0.9f && col.b > 0.9f ? green : col;
        float r = 40.0f * k;
        fig_circle(f, cx, cy, r, c, a);
        fig_circle(f, cx, cy, r / 2.0f, fig_color_dim(c, 0.0f), a);
        fig_circle(f, cx, cy, r / 4.0f, c, a);
    } else if (!strcmp(g->dir, "U")) {                      // 掉头：右腿上行 + 半圆 + 左腿下行，顶=0、底=80
        float R = 24.0f * k, oy = y0 + 32.0f * k;
        nm_line(f, a, cx + R, y0 + 72.0f * k, cx + R, oy, W, far ? dim : col);
        float xy[30]; int n = 0;
        for (int i = 0; i <= 12; i++) {
            float t = FIG_PI * (float)i / 12.0f;
            xy[n++] = FIG_X(f, cx + R * cosf(t)); xy[n++] = FIG_Y(f, oy - R * sinf(t));
        }
        fig_gfx_polyline(xy, n / 2, W * f->k, far ? dim : col, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
        nm_line(f, a, cx - R, oy, cx - R, y0 + 54.0f * k, W, far ? dim : col);
        nm_head(f, a, cx - R, y0 + 54.0f * k, 180.0f, HEAD, far ? dim : col);
        if (far) nm_line(f, a, x0 + 18.0f * k, y0 + 72.0f * k, x0 + 18.0f * k, oy, W, col);
    } else if (nm_dir_angle(g, &deg)) {                     // 左/右/稍左/稍右转：同线宽、同箭头、同高度
        bool left = deg < 0.0f;
        float ox = x0 + (left ? 82.0f : 18.0f) * k;
        float arm = 52.0f * k, fillet = 18.0f * k;
        // 按转角反推拐点 y，使箭头三角形最高点正好落在 y0（与直行/掉头/到达的外切矩形上边齐平）
        float ar = deg * (FIG_PI / 180.0f), ca = cosf(ar), sa = sinf(ar);
        float oy = y0 + (ca * arm + fmaxf(ca * HEAD, fabsf(sa) * 0.8f * HEAD));
        if (oy < y0 + W / 2.0f) oy = y0 + W / 2.0f;
        float stem = (y0 + 72.0f * k) - oy;
        if (stem < 18.0f * k) stem = 18.0f * k;
        float hx, hy;
        nm_bent(f, a, ox, oy, stem, arm, deg, fillet, W, col, far ? dim : col, &hx, &hy);
        nm_head(f, a, hx, hy, deg, HEAD, far ? dim : col);
    } else {                                                // 直行：同线宽、同箭头、同高度，居中于箭头区
        float sx = cx;
        nm_line(f, a, sx, y0 + 72.0f * k, sx, y0 + 24.0f * k, W, col);
        if (!far) nm_head(f, a, sx, y0 + 24.0f * k, 0.0f, HEAD, col);
    }
}

// ---------- 车道行（深色胶囊底 + 蓝色推荐箭头） ----------

/// 高德车道方向码 → 方向位掩码：1 直行，2 左转，4 右转，8 左掉头，16 右掉头。
static uint8_t nm_lane_flags(uint8_t code)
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
        default: return 1;
    }
}

static void nm_lane_arc(const fig_xf_t *f, float a, float ox, float oy, float r,
                        float a0, float a1, float w, fig_color_t c)
{
    float xy[10]; int n = 0;                       // 4 段折线近似圆弧（0° = 右，90° = 下）
    for (int i = 0; i <= 4; i++) {
        float ang = (a0 + (a1 - a0) * (float)i / 4.0f) * (FIG_PI / 180.0f);
        xy[n++] = FIG_X(f, ox + r * cosf(ang)); xy[n++] = FIG_Y(f, oy + r * sinf(ang));
    }
    fig_gfx_polyline(xy, 5, w * f->k, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 与 f->k)
}

/// 单个车道方向箭头：所有方向共用同一垂直外切盒 [top, base]，保证相邻车道上下对齐。
/// 顶边 top = y0 + 4k（直行尖端 / 横臂三角上沿 / 掉头半圆外沿都落在这里），底边 base = y0 + NM_LANES_H - 2k；
/// 横臂高度固定，不随「是否带直行」变化；加粗线宽与箭头，接近蓝底白箭头参考图的实心观感。
static void nm_lane_glyph(const fig_xf_t *f, float a, float cx, float y0, uint8_t flags, fig_color_t c)
{
    float k = NM_LANES_H / 32.0f, w = 6.0f * k, hs = 7.0f * k;
    float base = y0 + NM_LANES_H - 2.0f * k, top = y0 + 4.0f * k;
    float rr = 4.0f * k, arm = 7.5f * k;
    float turnY = top + 0.8f * hs;                 // 横臂箭头三角的上沿与 top 齐平
    float u = 3.6f * k, ut = top + u + w / 2.0f;   // 掉头半圆的外沿与 top 齐平
    float down = base - NM_LANES_H * 0.30f;        // 掉头向下箭头的尖端高度
    if (flags & 1) {                                            // 直行：尖端落在 top
        nm_line(f, a, cx, base, cx, top + hs, w, c);
        nm_head(f, a, cx, top + hs, 0.0f, hs, c);
    }
    if (flags & (2 | 4)) {                                      // 左/右转：统一横臂高度 turnY
        nm_line(f, a, cx, base, cx, turnY + rr, w, c);
        if (flags & 4) {
            nm_lane_arc(f, a, cx + rr, turnY + rr, rr, 180.0f, 270.0f, w, c);
            nm_line(f, a, cx + rr, turnY, cx + arm, turnY, w, c);
            nm_head(f, a, cx + arm, turnY, 90.0f, hs, c);
        }
        if (flags & 2) {
            nm_lane_arc(f, a, cx - rr, turnY + rr, rr, 0.0f, -90.0f, w, c);
            nm_line(f, a, cx - rr, turnY, cx - arm, turnY, w, c);
            nm_head(f, a, cx - arm, turnY, -90.0f, hs, c);
        }
    }
    if (flags & (8 | 16)) {                                     // 掉头：半圆顶与直行尖端同高
        nm_line(f, a, cx, base, cx, ut, w, c);
        if (flags & 8) {
            nm_lane_arc(f, a, cx - u, ut, u, 0.0f, -180.0f, w, c);
            nm_line(f, a, cx - 2 * u, ut, cx - 2 * u, down - hs, w, c);
            nm_head(f, a, cx - 2 * u, down - hs, 180.0f, hs, c);
        }
        if (flags & 16) {
            nm_lane_arc(f, a, cx + u, ut, u, 180.0f, 360.0f, w, c);
            nm_line(f, a, cx + 2 * u, ut, cx + 2 * u, down - hs, w, c);
            nm_head(f, a, cx + 2 * u, down - hs, 180.0f, hs, c);
        }
    }
    if (!(flags & (1 | 2 | 4 | 8 | 16))) {                      // 无效方向码兜底画直行
        nm_line(f, a, cx, base, cx, top + hs, w, c);
        nm_head(f, a, cx, top + hs, 0.0f, hs, c);
    }
}

/// 车道信息带：蓝色圆角矩形底带，每车道一个加粗箭头，车道之间以浅白色竖线分隔。
static void nm_lanes(const fig_xf_t *f, float a, const fig_guidance_t *g)
{
    int n = g->lane_n;
    if (n <= 0) return;
    float w = NM_LANES_W * n, x0 = NM_CX - w / 2.0f;
    fig_rrect(f, x0 - NM_LANES_BG_PAD_X, NM_LANES_Y - NM_LANES_BG_PAD_Y,
              w + 2.0f * NM_LANES_BG_PAD_X, NM_LANES_H + 2.0f * NM_LANES_BG_PAD_Y, 10.0f, NM_LANE_BG, a);   // figos-lint: allow (车道信息带的圆角，非按钮容器)
    for (int i = 1; i < n; i++) {
        float x = x0 + NM_LANES_W * i;
        nm_line(f, a * 0.35f, x, NM_LANES_Y + 6.0f, x, NM_LANES_Y + NM_LANES_H - 6.0f, 1.5f, NM_WHITE);
    }
    for (int i = 0; i < n; i++) {
        float cx = x0 + NM_LANES_W * (i + 0.5f);
        bool rec = g->lane_fr[i] != 0xF;                        // 0xF：该车道不推荐
        if (rec) nm_lane_glyph(f, a, cx, NM_LANES_Y, nm_lane_flags(g->lane_fr[i]), NM_WHITE);
        else     nm_lane_glyph(f, a, cx, NM_LANES_Y, nm_lane_flags(g->lane_bg[i]), NM_LANE_DIM);
    }
}

/// 底部横向行程进度线：未走完绿色底 + 已走完浅蓝灰 + 浅色边框 + 白底灰框圆形内的蓝色三角当前位置标记。
static void nm_progress(const fig_xf_t *f, float a, float frac)
{
    float x0 = NM_CX - NM_PROG_W / 2.0f, y0 = NM_PROG_Y - NM_PROG_H / 2.0f;
    float b = 1.5f, r = 4.0f;                                  // 边框宽度与圆角
    fig_rrect(f, x0 - b, y0 - b, NM_PROG_W + 2.0f * b, NM_PROG_H + 2.0f * b, r + b, NM_PROG_BORDER, a);   // figos-lint: allow (进度线边框圆角)
    fig_rrect(f, x0, y0, NM_PROG_W, NM_PROG_H, r, NM_PROG_TODO, a);   // figos-lint: allow (进度线未走完底色圆角)
    float px = x0 + nm_clamp(frac, 0.0f, 1.0f) * NM_PROG_W;
    if (px > x0 + 0.5f)
        fig_rrect(f, x0, y0, px - x0, NM_PROG_H, r, NM_PROG_DONE, a);   // figos-lint: allow (进度线已走完底色圆角)
    // 当前位置标记：灰色边框 + 白色圆底 + 居中的蓝色右向三角
    fig_circle(f, px - 1.25f, NM_PROG_Y, 8.5f, NM_GREY, a);
    fig_circle(f, px - 1.25f, NM_PROG_Y, 7.0f, NM_WHITE, a);
    nm_head(f, a, px - 3.0f, NM_PROG_Y, 90.0f, 6.0f, NM_PROG_MARK);
}

// ---------- 七段车速、限速牌、横幅、弱 GPS ----------

#if NM_SHOW_SPEED
/// 画一个七段数码管数字（a~g 七段，0 = 全亮），用于转速/车速的机械数字质感。
static void nm_seven_digit(const fig_xf_t *f, float a, float x, float y,
                           float w, float h, float t, char d, fig_color_t c)
{
    static const char *SEG[10] = { "abcdef", "bc", "abged", "abgcd", "fgbc",
                                   "afgcd", "afgecd", "abc", "abcdefg", "abfgcd" };
    if (d < '0' || d > '9') return;
    const char *on = SEG[d - '0'];
    float hm = h / 2.0f;
    for (int i = 0; on[i]; i++) {
        switch (on[i]) {
            case 'a': nm_line(f, a, x + t / 2, y,         x + w - t / 2, y,         t, c); break;
            case 'b': nm_line(f, a, x + w,     y + t / 2, x + w,         y + hm - t / 2, t, c); break;
            case 'c': nm_line(f, a, x + w,     y + hm + t / 2, x + w,     y + h - t / 2, t, c); break;
            case 'd': nm_line(f, a, x + t / 2, y + h,     x + w - t / 2, y + h,     t, c); break;
            case 'e': nm_line(f, a, x,         y + hm + t / 2, x,         y + h - t / 2, t, c); break;
            case 'f': nm_line(f, a, x,         y + t / 2, x,         y + hm - t / 2, t, c); break;
            case 'g': nm_line(f, a, x + t / 2, y + hm,    x + w - t / 2, y + hm,    t, c); break;
        }
    }
}

/// 顶部左肩：七段车速 + 小号 km/h（超速时一起转红）。
static void nm_speed_block(const fig_xf_t *f, float a, const fig_cruise_now_t *n,
                           bool over, fig_color_t white, fig_color_t red, fig_color_t grey)
{
    if (!n || n->speed < 0) return;
    char buf[8];
    int spd = (int)n->speed;
    if (spd > 999) spd = 999;
    snprintf(buf, sizeof buf, "%d", spd);
    float w = 12.75f, h = 22.5f, t = 2.7f, gap = 4.5f;
    float total = strlen(buf) * w + (strlen(buf) - 1) * gap;
    float x0 = NM_SPEED_CX - total / 2.0f;
    fig_color_t col = over ? red : white;
    for (int i = 0; buf[i]; i++) nm_seven_digit(f, a, x0 + i * (w + gap), 52.0f, w, h, t, buf[i], col);
    fig_text_style_t unit = fig_text_scaled(&FIG_TYPE_LABEL_SMALL, 0.40f);
    fig_text_mid(&unit, "km/h", f, NM_SPEED_CX, 88.0f, over ? red : grey, a);
}
#endif  // NM_SHOW_SPEED

#if NM_SHOW_LIMIT
/// 顶部正中：红圈黑底白字限速牌 + 其下到电子眼的距离。
static void nm_limit_sign(const fig_xf_t *f, float a, const fig_cruise_now_t *n,
                          fig_color_t white, fig_color_t red, fig_color_t grey, fig_color_t ink)
{
    if (!n || !n->has_cam || n->cam_limit <= 0) return;
    fig_circle(f, NM_CX, NM_SIGN_Y, NM_SIGN_R, red, a);                 // 红圈
    fig_circle(f, NM_CX, NM_SIGN_Y, NM_SIGN_R - 4.5f, ink, a);          // 黑底
    char lim[8];
    snprintf(lim, sizeof lim, "%d", (int)n->cam_limit);
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_DISPLAY_SMALL, 0.58f);
    fig_text_mid(&st, lim, f, NM_CX, NM_SIGN_Y, white, a);
    char cd[20];
    nm_dist_num(n->cam_dist, cd, sizeof cd);
    strncat(cd, n->cam_dist >= 1000 ? "km" : "m", sizeof cd - strlen(cd) - 1);
    fig_text_style_t cs = fig_text_scaled(&FIG_TYPE_LABEL_SMALL, 0.42f);
    fig_text_mid(&cs, cd, f, NM_CX, NM_SIGN_Y + 42.0f, grey, a);
}
#endif  // NM_SHOW_LIMIT

/// 细胶囊横幅（重新规划 / 更快路线），置于限速牌与主行之间。
static void nm_banner(const fig_xf_t *f, float a, const char *s, fig_color_t col)
{
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_CN_BODY_SMALL, 0.85f);
    float w = fig_text_width(&st, s) + 26.0f;
    // 胶囊底用本页中性暗灰（不掺横幅颜色），避免色彩检查把带色调的灰判为不合格
    fig_rrect(f, NM_CX - w / 2.0f, NM_BANNER_Y - 11.0f, w, 22.0f, FIG_RADIUS_FULL(22.0f),
              NM_CAPSULE, a * 0.9f);
    fig_text_mid(&st, s, f, NM_CX, NM_BANNER_Y, col, a);
}

/// 提示横幅 + 右上肩弱 GPS 徽标（事件定时与 MotoNav 一致：20 s / 30 s）。
static void nm_hints(const fig_xf_t *f, float a, const fig_guidance_t *g,
                     fig_color_t orange, fig_color_t green, fig_color_t red,
                     fig_color_t ink, fig_color_t outline)
{
    double now = fig_now();
    bool reroute = g->rerouting && g->reroute_at > 0 && now - g->reroute_at <= 20.0;
    bool faster = g->faster_at > 0 && now - g->faster_at <= 30.0;
    if (reroute) {
        int dots = 1 + (int)(now / 0.4) % 3;
        char b[32];
        snprintf(b, sizeof b, "REROUTING%.*s", dots, "...");
        nm_banner(f, a, b, orange);
    } else if (faster) {
        char b[40];
        snprintf(b, sizeof b, "FASTER ROUTE  -%dmin", g->faster_min);
        nm_banner(f, a, b, green);
    }
    if (g->gps_weak) {
        fig_circle(f, NM_GPS_X, NM_GPS_Y, 15.0f, outline, a);
        fig_circle(f, NM_GPS_X, NM_GPS_Y, 13.5f, ink, a);
        fig_text_style_t st = fig_text_scaled(&FIG_TYPE_LABEL_SMALL, 0.32f);
        fig_text_mid(&st, "GPS", f, NM_GPS_X, NM_GPS_Y, orange, a);
        nm_line(f, a, NM_GPS_X - 9.0f, NM_GPS_Y + 7.0f, NM_GPS_X + 9.0f, NM_GPS_Y - 7.0f, 2.0f, red);
        nm_line(f, a, NM_GPS_X - 9.0f, NM_GPS_Y + 8.0f, NM_GPS_X + 9.0f, NM_GPS_Y - 6.0f, 2.0f, red);
    }
}

// ---------- 底部三栏与外圈 ----------

#if NM_SHOW_STATS
/// 底部三栏的静态部分：定位/时钟/红绿灯图标 + 两条竖分隔线（数值见 draw_moving）。
static void nm_stats_icons(const fig_xf_t *f, float a, fig_color_t white, fig_color_t ink,
                           fig_color_t outline, fig_color_t red, fig_color_t yellow, fig_color_t green)
{
    float iy = NM_STATS_Y + 10.0f;
    nm_line(f, a, NM_DIV1, NM_STATS_Y, NM_DIV1, NM_STATS_Y + 64.0f, 1.2f, outline);
    nm_line(f, a, NM_DIV2, NM_STATS_Y, NM_DIV2, NM_STATS_Y + 64.0f, 1.2f, outline);
    fig_icon(f, FIG_ICON_LOCATION, NM_STATS_X1, iy, FIG_ICON_SIZE_S, white, a);
    fig_icon(f, FIG_ICON_SCHEDULE, NM_STATS_X2, iy, FIG_ICON_SIZE_S, white, a);
    // 没有红绿灯图标资源，用圆角矩形框 + 三色圆点矢量绘制（两层 fig_rrect 套叠出 2 px 描边）
    fig_rrect(f, NM_STATS_X3 - 10.5f, iy - 13.0f, 21.0f, 29.0f, 6.5f, outline, a);   // figos-lint: allow (红绿灯小图标的边框圆角，非按钮容器)
    fig_rrect(f, NM_STATS_X3 - 8.5f, iy - 11.0f, 17.0f, 25.0f, 4.5f, NM_CAPSULE, a);   // figos-lint: allow (红绿灯小图标的背景圆角，非按钮容器)
    fig_circle(f, NM_STATS_X3, iy - 5.0f, 2.8f, red, a);
    fig_circle(f, NM_STATS_X3, iy + 1.5f, 2.8f, yellow, a);
    fig_circle(f, NM_STATS_X3, iy + 8.0f, 2.8f, green, a);
    (void)ink;
}

/// 居中绘制「数字 + 小号单位」组合，避免两者重叠。
static void nm_value_unit(const fig_xf_t *f, float a, float cx, float cy,
                          const char *val, const char *unit, fig_color_t white, fig_color_t grey)
{
    fig_text_style_t vs = fig_text_scaled(&FIG_TYPE_DISPLAY_MEDIUM, 0.47f);
    fig_text_style_t us = fig_text_scaled(&FIG_TYPE_LABEL_MEDIUM, 0.43f);
    float vw = fig_text_width(&vs, val), uw = unit[0] ? fig_text_width(&us, unit) : 0.0f;
    float x0 = cx - (vw + (uw ? 3.0f + uw : 0.0f)) / 2.0f;
    fig_text_mid(&vs, val, f, x0 + vw / 2.0f, cy, white, a);
    if (uw) fig_text_mid(&us, unit, f, x0 + vw + 3.0f + uw / 2.0f, cy, grey, a);
}
#endif  // NM_SHOW_STATS

/// 外圈四态：底轨 + 倒计时环 / 全程环 + 超速红带 + 断流红环。
static void nm_rings(const fig_xf_t *f, float a, const fig_guidance_t *g, const fig_cruise_now_t *n,
                     float ringShown, float tripShown, bool ringActive,
                     fig_color_t yellow, fig_color_t orange, fig_color_t green,
                     fig_color_t track, fig_color_t outline, fig_color_t white,
                     fig_color_t ink, fig_color_t red)
{
    bool near = !strcmp(g->dir, "S") ? false : g->dist <= NM_NEAR_M;
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;
    if (ringActive) {
        nm_ring_full(f, a, NM_RING_R, 6.0f, track);
        nm_arc(f, a, ringShown, NM_RING_R, near ? 9.0f : 6.0f, near ? orange : yellow);
    } else if (tripShown >= 0.0f) {
        nm_ring_full(f, a, NM_RING_R, 3.5f, green);
        if (tripShown > 0.002f) nm_arc(f, a, tripShown, NM_RING_R, 3.5f, outline);
        if (tripShown > 0.002f && tripShown < 0.998f) {         // 当前位置双色圆点
            float ang = tripShown * 2.0f * FIG_PI;
            float x = NM_CX + NM_RING_R * sinf(ang), y = NM_CX - NM_RING_R * cosf(ang);
            fig_circle(f, x, y, 4.5f, ink, a);
            fig_circle(f, x, y, 3.0f, white, a);
        }
    } else {
        nm_ring_full(f, a, NM_RING_R, 2.5f, outline);           // 细灰底轨
    }
    if (over) nm_ring_full(f, a, NM_OVER_R, 5.0f, red);
}

// ---------- 圆环插值状态（由 .step 推进，.draw 只读取） ----------

static uint32_t s_anim_ver;
static double  s_last_packet;
static float   s_cadence = 1.0f;
static double  s_ring_start; static float s_ring_from, s_ring_to, s_ring_dur;
static double  s_trip_start; static float s_trip_from, s_trip_to, s_trip_dur;
static float   s_ring_shown, s_trip_shown = -1.0f;
static char    s_ring_dir[4];
static bool    s_ring_active;

void nav_minimal_reset(void)
{
    s_anim_ver = 0; s_last_packet = 0; s_cadence = 1.0f;
    s_ring_start = 0; s_ring_from = s_ring_to = s_ring_dur = 0;
    s_trip_start = 0; s_trip_from = s_trip_to = s_trip_dur = 0;
    s_ring_shown = 0; s_trip_shown = -1.0f; s_ring_dir[0] = 0; s_ring_active = false;
}

/// 每帧推进一次：按导航包节奏插值倒计时环与全程环，绝不阻塞。
static void nm_anim_update(void)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!g || !fig_guidance_ready()) return;
    double now = fig_now();
    uint32_t v = fig_guidance_version();
    bool isS = !strcmp(g->dir, "S");
    bool ringActive = !isS && g->dist <= NM_FAR_M;
    float rtarget = ringActive ? (float)(NM_FAR_M - g->dist) / NM_FAR_M : 0.0f;

    if (v != s_anim_ver) {
        s_anim_ver = v;
        float gap = (float)(now - s_last_packet);
        if (s_last_packet > 0 && gap >= 0.15f && gap <= 3.0f) s_cadence = nm_clamp(gap, 0.2f, 2.0f);
        s_last_packet = now;

        bool reset = !ringActive || strcmp(g->dir, s_ring_dir) != 0 || s_ring_shown > rtarget + 0.04f;
        snprintf(s_ring_dir, sizeof s_ring_dir, "%s", g->dir);
        if (reset) { s_ring_from = s_ring_to = rtarget; s_ring_dur = 0.0f; }
        else { s_ring_from = s_ring_shown; s_ring_to = rtarget; s_ring_start = now; s_ring_dur = s_cadence; }

        float tf = fig_guidance_trip_frac();
        if (tf < 0) { s_trip_shown = -1.0f; }
        else if (s_trip_shown < 0) { s_trip_from = s_trip_to = tf; s_trip_dur = 0.0f; s_trip_shown = tf; }
        else {
            // 进度来自手机侧高德 routeLength / routeRemainDistance，直接跟随权威值插值
            if (tf != s_trip_to) { s_trip_from = s_trip_shown; s_trip_to = tf; s_trip_start = now; s_trip_dur = s_cadence; }
        }
    }
    s_ring_active = ringActive;
    s_ring_shown = s_ring_dur <= 0 ? s_ring_to
                 : nm_clamp(s_ring_from + (s_ring_to - s_ring_from) * (float)((now - s_ring_start) / s_ring_dur), 0.0f, 1.0f);
    if (s_trip_shown >= 0)
        s_trip_shown = s_trip_dur <= 0 ? s_trip_to
                       : nm_clamp(s_trip_from + (s_trip_to - s_trip_from) * (float)((now - s_trip_start) / s_trip_dur), 0.0f, 1.0f);
}

void nav_minimal_step(float dt)
{
    (void)dt;
    if (!fig_guidance_ready() || fig_guidance_stale()) return;
    nm_anim_update();
}

// ---------- 静止层 ----------

/// 静止层：无会话占位 / 断流 NO DATA / 正常画面（外圈、箭头、动作行、车道、横幅、图标）。
void nav_minimal_draw(const fig_xf_t *f, float a)
{
    fig_color_t white = NM_WHITE;
    fig_color_t ink = NM_INK;
    fig_color_t grey = NM_GREY;
    fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, ink, a);     // 纯黑圆底

    if (!fig_guidance_ready()) {
        fig_icon(f, FIG_ICON_LOCATION, NM_CX, 150, FIG_ICON_SIZE_XL, grey, a * 0.5f);
        fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待导航", f, NM_CX, 250, grey, a * 0.7f);
        return;
    }
    const fig_guidance_t *g = fig_guidance_now();
    if (fig_guidance_stale()) {
        nm_ring_full(f, a, NM_RED_R, 10.0f, NM_RED);
        fig_text_style_t st = fig_text_scaled(&FIG_TYPE_DISPLAY_MEDIUM, 0.85f);
        fig_text_mid(&st, "NO DATA", f, NM_CX, 300, NM_RED, a);
        return;
    }
    const fig_cruise_now_t *n = fig_cruise_now();
    bool isS = !strcmp(g->dir, "S");
    bool far = !isS && g->dist > NM_FAR_M;
    bool near = !isS && g->dist <= NM_NEAR_M;
    bool lanes = g->lane_n > 0;

    nm_rings(f, a, g, n, s_ring_shown, s_trip_shown, s_ring_active,
             NM_AMBER, NM_AMBER, NM_GREEN, NM_TRACK, NM_OUTLINE, white, ink, NM_RED);
#if NM_SHOW_LIMIT
    nm_limit_sign(f, a, n, white, NM_RED, grey, ink);
#endif
    nm_hints(f, a, g, NM_AMBER, NM_GREEN, NM_RED, ink, NM_OUTLINE);

    // 车道信息带移到主行上方（横幅与主行箭头之间），蓝底白箭头样式
    if (lanes) nm_lanes(f, a, g);

    // 主行左侧箭头：固定在 NM_ARROW_X0，不随距离数字宽度左右漂移；距离数字在 NM_DIST_X 紧挨其右侧。
    // far 时走「白杆 + 灰转」预览。距离数字本身在 draw_moving 中绘制。
    nm_arrow(f, a, g, NM_ARROW_X0, near ? NM_AMBER : white, grey, NM_GREEN, far);

    // 动作 + 路名分两行居中：第一行动作词（白），第二行「进入 道路名」（灰）
    // 到达目的地说「到达目的地」，不再拼「进入 + 路名」
    fig_text_style_t act = fig_text_scaled(&FIG_TYPE_CN_TITLE_MEDIUM, 1.05f);
    fig_text_style_t rest = fig_text_scaled(&FIG_TYPE_CN_BODY_MEDIUM, 1.10f);
    const char *action = nm_dir_label(g->dir);
    // 最坏拼接长度：6（"进入" UTF-8）+ 2（两空格）+ (FIG_CRUISE_ROAD_MAX - 1) + 1（NUL）= 204，留足余量避免 -Wformat-truncation
    char road[FIG_CRUISE_ROAD_MAX + 16];
    const char *suffix = "";
    if (strcmp(g->dir, "A") && n && n->road[0]) {
        snprintf(road, sizeof road, "进入  %s", n->road);
        suffix = road;
    }
    fig_text_mid(&act, action, f, NM_CX, NM_CAPTION_Y, white, a);
    if (suffix[0]) fig_text_mid(&rest, suffix, f, NM_CX, NM_ROAD_Y, grey, a);

#if NM_SHOW_STATS
    nm_stats_icons(f, a, white, ink, NM_OUTLINE, NM_RED, NM_AMBER, NM_GREEN);
#endif
}

// ---------- 动态层与脏矩形 ----------

/// 动态层：主距离；车速与三栏数值由 NM_SHOW_SPEED / NM_SHOW_STATS 控制。
void nav_minimal_draw_moving(const fig_xf_t *f, float a)
{
    if (!fig_guidance_ready() || fig_guidance_stale()) return;
    const fig_guidance_t *g = fig_guidance_now();
    if (!g) return;
    fig_color_t white = NM_WHITE;
#if NM_SHOW_SPEED || NM_SHOW_STATS
    fig_color_t grey = NM_GREY;
#endif
#if NM_SHOW_SPEED
    const fig_cruise_now_t *n = fig_cruise_now();
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;
    nm_speed_block(f, a, n, over, white, NM_RED, grey);
#endif

    char dt[16];
    nm_dist_num(g->dist, dt, sizeof dt);
    fig_text_style_t ds = fig_text_scaled(&FIG_TYPE_DISPLAY_LARGE, 1.15f);
    fig_text_style_t us = fig_text_scaled(&FIG_TYPE_DISPLAY_SMALL, 0.85f);
    const char *unit = g->dist >= 1000 ? "km" : "m";
    float dw = fig_text_width(&ds, dt), uw = fig_text_width(&us, unit);
    // 距离大数字与单位固定从 NM_DIST_X 起笔，紧挨箭头右侧；放在动态层独立方框，每秒刷新即可
    fig_text_mid(&ds, dt, f, NM_DIST_X + dw / 2.0f, NM_DIST_Y, white, a);
    fig_text_mid(&us, unit, f, NM_DIST_X + dw + 4.0f + uw / 2.0f, NM_DIST_Y, white, a);

    if (s_trip_shown >= 0.0f) nm_progress(f, a, s_trip_shown);

#if NM_SHOW_STATS
    char rem[16], mins[16], lights[8];
    snprintf(rem, sizeof rem, "%.1f", g->remain_m / 1000.0);
    snprintf(mins, sizeof mins, "%d", (int)(g->remain_s / 60));
    snprintf(lights, sizeof lights, "%d", g->lights);
    float ny = NM_STATS_VAL_Y;
    nm_value_unit(f, a, NM_STATS_X1, ny, rem, "km", white, grey);
    nm_value_unit(f, a, NM_STATS_X2, ny, mins, "min", white, grey);
    nm_value_unit(f, a, NM_STATS_X3, ny, lights, "", white, grey);
#endif
}

static int nm_add_box(int b[][4], int n, int max, float x0, float y0, float x1, float y1)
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

/// 各动态数值的独立脏矩形：车速块、主距离、底部三栏数值（随显示开关同步）。
int nav_minimal_moving_boxes(int b[][4], int max)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!fig_guidance_ready() || !g || fig_guidance_stale()) return 0;
    int nb = 0;
#if NM_SHOW_SPEED
    const fig_cruise_now_t *n = fig_cruise_now();
    if (n && n->speed >= 0) nb = nm_add_box(b, nb, max, NM_SPEED_CX - 44.0f, 44.0f, NM_SPEED_CX + 44.0f, 108.0f);
#endif
    nb = nm_add_box(b, nb, max, NM_DIST_X - 6.0f, NM_ARROW_Y - 6.0f, FIG_REF_W - 18.0f, NM_ARROW_Y + 94.0f);
    if (s_trip_shown >= 0.0f)
        nb = nm_add_box(b, nb, max, NM_CX - NM_PROG_W / 2.0f - 14.0f, NM_PROG_Y - 14.0f,
                        NM_CX + NM_PROG_W / 2.0f + 14.0f, NM_PROG_Y + 14.0f);
#if NM_SHOW_STATS
    float ny = NM_STATS_VAL_Y;
    nb = nm_add_box(b, nb, max, NM_STATS_X1 - 42.0f, ny - 22.0f, NM_STATS_X1 + 42.0f, ny + 20.0f);
    nb = nm_add_box(b, nb, max, NM_STATS_X2 - 42.0f, ny - 22.0f, NM_STATS_X2 + 42.0f, ny + 20.0f);
    nb = nm_add_box(b, nb, max, NM_STATS_X3 - 28.0f, ny - 22.0f, NM_STATS_X3 + 28.0f, ny + 20.0f);
#endif
    return nb;
}
