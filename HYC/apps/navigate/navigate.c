// 导航 HUD（PLAN-025 阶段 B）：1:1 移植 MotoNav 的「大箭头页」，即手机端没有地图投屏时显示的导航视图
// （对应参考固件 NavigationPage.drawNavFrame）。
//
// 数据来源：手机是导航引擎，本页只读取两块纯 RAM 快照，不发起任何网络请求：
//   1) fig_guidance：转向方向与路口夹角、车道线、提示横幅（重新规划/更快路线/弱 GPS）、全程行程进度；
//   2) fig_cruise：与巡航页共用的车速、电子眼限速、道路名（由同一批 #v/#k/#CN 帧填充）。
//
// 坐标系与配色：布局、箭头几何、圆环尺寸全部沿用参考固件的常量；其 466×466 参考空间正好是
// figOS 的参考空间，因此数值可直接照搬。颜色一律取自主题角色（AGENTS.md 规则 1），只保留语义：
// 白色文字 → onSurface；近距橙色与远距灰色 → warning / 调暗的 onSurface；电子眼红 → error；
// 全程绿 → success；圆环底轨 → track。
//
// 分层绘制（关键性能设计）：
//   - 静止层 .draw：圆环、转向箭头、车道、提示横幅、GPS 标记，只在收到新帧或状态翻转时变化；
//   - 动态层 .draw_moving：约每秒变化一次的车速块、距离、道路名、行程行，各自带独立脏矩形
//     （.moving_boxes），画面静止时只刷新这几个小方框，避免整屏 SPI 传输；
//   - 圆环 .step：OS 每帧在绘制前调用一次，仅依据 fig_guidance_version() 在新包到达时更新圆环/
//     进度值，绝不阻塞；静止层不逐帧插值，避免帧哈希每帧变化而击不中 retained 小框路径。
//
// 无地图、无 PSRAM 常驻图形缓冲、无动态内存分配、无独立任务。
#include "navigate.h"
#include "navigate_minimal.h"    // 样式 1 的极简版（独立文件，本文件只做分发）
#include "navigate_lane3.h"      // 样式 2 的透视车道页（PLAN-034，独立文件，本文件只做分发）
#include "fig_console.h"         // navstyle 0|1|2 运行时切换命令

#include <math.h>
#include <stdio.h>
#include <string.h>

// 导航样式保存在 fig_guidance 里（0 = MotoNav 大箭头页，1 = 极简新版默认，2 = 透视车道页 PLAN-034），
// 以便 `guidance demo 0|1|2` / `guidance style 0|1|2` 与 `navstyle 0|1|2` 共用同一个开关；
// 用户切换（点击 / navstyle / guidance style）由 fig__guidance_set_style 落 settings（键 nav.style），开机读回；
// 每次样式变化时由 main_step 重置三套动画状态。
static bool s_console_added;
static int s_last_style = -1;

static void nav_motonav_reset(void);   // 前向声明：动画状态变量在文件中部定义

/// console 命令 `navstyle 0|1|2`：样式开关的别名（主入口为 `guidance style` / `guidance demo`）。
static void cmd_navstyle(const char *a, const char *rest)
{
    (void)rest;
    if (!a || (strcmp(a, "0") && strcmp(a, "1") && strcmp(a, "2"))) { printf("@ERR navstyle 0|1|2\n"); return; }   // figos-lint: allow (console 命令回显，与 guidance 命令一致)
    fig__guidance_set_style(a[0] - '0');
    nav_motonav_reset();
    nav_minimal_reset();
    nav_lane3_reset();
    printf("@OK navstyle %d\n", fig__guidance_style());   // figos-lint: allow (console 命令回显，与 guidance 命令一致)
}

// ----- 大箭头页的布局常量（来源：MotoNav DeviceContext.h，单位 466 参考像素） -----
#define NAV_CX           233.0f    // 参考屏中心（= FIG_REF_C），与参考固件同名
#define NAV_RING_R       222.0f    // 外圈圆环的中心线半径
#define NAV_RING_W       10.0f     // 倒计时底轨/进度条宽度（MotoNav RING_R ± 5）
#define NAV_RING_W_NEAR  14.0f     // 进入近距阶段后，进度条略加粗以提醒
#define NAV_TRIP_H       2.0f      // 全程环的半宽（总宽 4 px 的细环）
#define NAV_OVER_R       230.5f    // 超速警示带的半径（覆盖 228…233）
#define NAV_OVER_W       5.0f
#define NAV_RED_R        227.0f    // 数据中断红环的半径（覆盖 222…232）
#define NAV_RED_W        10.0f
#define NAV_SPEED_Y      50.0f     // 车速数字的顶边 y
#define NAV_ICON_CY      188.0f    // 无车道时中心箭头的参考中心 y（拟合时还会在区域内重新居中）
#define NAV_ICON_CY_LANE 172.0f    // 有车道时箭头上移，给车道行让位
#define NAV_ICON_TOP     120.0f    // 箭头绘制区顶边（位于 "km/h" 之下）
#define NAV_ICON_MAX_W   250.0f    // 箭头最大宽度
#define NAV_LANES_Y      238.0f    // 车道行的顶边 y
#define NAV_LANES_H      32.0f
#define NAV_LANES_MAXW   300.0f    // 车道行总宽度上限
#define NAV_DIST_Y       270.0f    // 无车道时，转向距离的顶边 y
#define NAV_DIST_Y_LANE  278.0f    // 有车道时，转向距离下移
#define NAV_ROAD_Y       334.0f    // 道路名的顶边 y
#define NAV_BOTTOM_Y     372.0f    // 行程信息行的顶边 y
#define NAV_TURNLIGHTS_Y 408.0f    // 到转向前经过的红绿灯数（#G）的顶边 y
#define NAV_BANNER_Y     128.0f    // 提示横幅文字的顶边 y
#define NAV_TEXT_R       200.0f    // 文字允许分布的半径约束（当前主要用于说明语义）
#define NAV_SIGN_X       298.0f    // 右上角电子眼限速牌的圆心 x
#define NAV_SIGN_Y       76.0f     // 电子眼限速牌的圆心 y
#define NAV_FAR_M        500       // 距离大于该值：只显示远距预览箭头，不启动倒计时环
#define NAV_NEAR_M       100       // 距离小于等于该值：箭头与倒计时环切换为橙色警示

static const fig_screen_t MAIN;

// ---------- 通用小工具 ----------

/// 返回字符串 s 中下标 i 处 UTF-8 字符的下一个字节下标（用于按「整字符」截断，避免切碎汉字）。
static int utf8_next(const char *s, int i)
{
    unsigned char c = (unsigned char)s[i];
    if (!c) return i;
    if (c < 0x80) return i + 1;      // ASCII：1 字节
    if ((c & 0xE0) == 0xC0) return i + 2;  // 2 字节序列
    if ((c & 0xF0) == 0xE0) return i + 3;  // 3 字节序列（常见汉字）
    return i + 4;                    // 4 字节序列（emoji 等）
}

/// 求 s 的宽度不超过 max_w 时，最长「完整字符」前缀占用的字节数（超宽时用于加省略号）。
static int prefix_bytes(const fig_text_style_t *st, const char *s, float max_w)
{
    int i = 0;
    if (max_w <= 0) return 0;
    while (s[i]) {
        int j = utf8_next(s, i);
        if (fig_text_width_n(st, s, j) > max_w) break;  // 再放一个字符就超宽，停止
        i = j;
    }
    return i;
}

/// 圆形玻璃在参考坐标 y 处的半弦长：sqrt(R² - (y - C)²)。
/// 居中的长文本用它限制最大宽度，保证在圆屏边缘不被裁掉。
static float chord_half(float y)
{
    float dy = y - FIG_REF_C, v = FIG_REF_C * FIG_REF_C - dy * dy;
    return v < 0 ? 0 : sqrtf(v);
}

static float clampf_(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/// MotoNav 的 distText：把米数格式化为 "1.2km"（≥1000m）或 "850m"。
static void dist_text(int m, char *out, size_t n)
{
    if (m < 0) m = 0;
    if (m >= 1000) snprintf(out, n, "%.1fkm", m / 1000.0);
    else snprintf(out, n, "%dm", m);
}

// ---------- 中心箭头：先录制图元，再整体缩放拟合后输出（MotoNav iconBegin/iconFitAt/iconEnd） ----------
// 粗线：平头起点 + 圆头末端（MotoNav thickLine）；箭头头部：填充三角形；到达标记与预览圆环：实心圆。
// 所有图元先按 466 参考空间围绕 (NAV_CX, cy) 记录下来，再计算整体包围盒，
// 等比「只缩小、不放大」地居中放入 [top, bottom] × maxW 区域，最后经变换 f 批量绘制。

enum { P_LINE = 0, P_FILL, P_DISC };  // 图元种类：折线描边 / 多边形填充 / 实心圆
typedef struct {
    float pt[36];        // 最多 18 个顶点，拟合前的参考坐标（x,y 交替存放）
    int n;               // 实际顶点数
    float w;             // P_LINE 为线宽，P_DISC 为圆半径，P_FILL 不用
    fig_color_t c;
    float alpha;
    uint8_t kind;
} nav_prim_t;

#define NAV_PRIM_MAX 40  // 单次录制上限，静态数组避免动态分配
static nav_prim_t s_pr[NAV_PRIM_MAX];
static int s_pn;
static float s_bx0, s_by0, s_bx1, s_by1;      // 录制图元的包围盒（已计入半线宽/半径）

/// 把一个点及其「外扩量」（半线宽或圆半径）并入包围盒。
static void p_track(float x, float y, float pad)
{
    if (x - pad < s_bx0) s_bx0 = x - pad;
    if (x + pad > s_bx1) s_bx1 = x + pad;
    if (y - pad < s_by0) s_by0 = y - pad;
    if (y + pad > s_by1) s_by1 = y + pad;
}

/// 开始一次图元录制：清空计数并重置包围盒。
static void p_begin(void)
{
    s_pn = 0;
    s_bx0 = s_by0 = 1e9f; s_bx1 = s_by1 = -1e9f;
}

/// 录制一条折线（圆角连接由 fig_gfx_polyline 提供），最多 18 点。
static void p_path(const float *xy, int n, float w, fig_color_t c, float alpha)
{
    if (s_pn >= NAV_PRIM_MAX || n < 2 || n > 18) return;
    nav_prim_t *p = &s_pr[s_pn++];
    p->kind = P_LINE; p->n = n; p->w = w; p->c = c; p->alpha = alpha;
    memcpy(p->pt, xy, sizeof(float) * 2 * (size_t)n);
    for (int i = 0; i < n; i++) p_track(p->pt[2 * i], p->pt[2 * i + 1], w / 2.0f);
}

/// 录制一条两点直线段。
static void p_line(float x0, float y0, float x1, float y1, float w, fig_color_t c, float alpha)
{
    float xy[4] = { x0, y0, x1, y1 };
    p_path(xy, 2, w, c, alpha);
}

/// 录制一个实心三角形（用于箭头头部）。
static void p_tri(float ax, float ay, float bx, float by, float cx, float cy, fig_color_t c, float alpha)
{
    if (s_pn >= NAV_PRIM_MAX) return;
    nav_prim_t *p = &s_pr[s_pn++];
    p->kind = P_FILL; p->n = 3; p->w = 0; p->c = c; p->alpha = alpha;
    p->pt[0] = ax; p->pt[1] = ay; p->pt[2] = bx; p->pt[3] = by; p->pt[4] = cx; p->pt[5] = cy;
    p_track(ax, ay, 0); p_track(bx, by, 0); p_track(cx, cy, 0);
}

/// 录制一个实心圆（用于到达靶环、预览环与圆点）。
static void p_disc(float cx, float cy, float r, fig_color_t c, float alpha)
{
    if (s_pn >= NAV_PRIM_MAX) return;
    nav_prim_t *p = &s_pr[s_pn++];
    p->kind = P_DISC; p->n = 1; p->w = r; p->c = c; p->alpha = alpha;
    p->pt[0] = cx; p->pt[1] = cy;
    p_track(cx, cy, r);
}

/// MotoNav arrowHead：在 (x, y) 处画一个朝向 deg 的三角形箭头。
/// 角度约定：0 = 向上，-90 = 向左，90 = 向右，180 = 向下；s 为箭头长度。
static void p_head(float x, float y, float deg, float s, fig_color_t c, float alpha)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar), px = cosf(ar), py = sinf(ar);  // 前方向量 / 右垂直向量
    p_tri(x + dx * s, y + dy * s, x + px * s * 0.8f, y + py * s * 0.8f, x - px * s * 0.8f, y - py * s * 0.8f, c, alpha);
}

/// 把录制好的图元等比缩小并居中到给定区域，然后通过 f（屏幕变换）真正画出来。
/// 参数 a 为全局透明度，top/bottom 为垂直区间，maxW 为最大宽度；只缩小不放大。
static void p_flush(const fig_xf_t *f, float a, float top, float bottom, float maxW)
{
    if (!s_pn || s_bx1 <= s_bx0 || s_by1 <= s_by0) return;
    float w = s_bx1 - s_bx0, h = s_by1 - s_by0;
    float sc = fminf(1.0f, fminf((bottom - top) / h, maxW / w));  // 取高度/宽度约束中更紧的一个
    float ox = NAV_CX - (s_bx0 + s_bx1) / 2.0f * sc;              // 包围盒中心对齐 NAV_CX
    float oy = (top + bottom) / 2.0f - (s_by0 + s_by1) / 2.0f * sc;  // 垂直居中于 [top, bottom]
    for (int i = 0; i < s_pn; i++) {
        const nav_prim_t *p = &s_pr[i];
        float aa = a * p->alpha;
        if (aa <= 0.004f) continue;                              // 几乎透明的图元直接跳过
        if (p->kind == P_DISC) {
            fig_circle(f, ox + p->pt[0] * sc, oy + p->pt[1] * sc, p->w * sc, p->c, aa);
            continue;
        }
        float q[36];
        for (int j = 0; j < p->n; j++) {
            q[2 * j] = FIG_X(f, ox + p->pt[2 * j] * sc);            // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k 完成变换)
            q[2 * j + 1] = FIG_Y(f, oy + p->pt[2 * j + 1] * sc);    // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k 完成变换)
        }
        if (p->kind == P_FILL) fig_gfx_fill_poly(q, p->n, p->c, aa);                         // figos-lint: allow (顶点已经 FIG_X/FIG_Y 变换)
        else fig_gfx_polyline(q, p->n, p->w * sc * f->k, p->c, aa);                          // figos-lint: allow (线宽乘 f->k 随屏幕缩放)
    }
    s_pn = 0;
}

// ---------- 矢量箭头图形（MotoNav VectorDrawing.h） ----------

/// bentStroke：竖直主干从 (ox, oy + stem) 向上走到 (ox, oy)，经圆角转弯后延伸出长为 arm、朝向 deg 的横臂。
/// 圆角用二次贝塞尔曲线（控制点就是拐点 ox,oy）近似，12 段折线；返回横臂末端 (ex, ey)。
/// stemC / armC 可以不同：远距预览里主干是白色、转弯臂是灰色。
static void v_bent(float ox, float oy, float stem, float arm, float deg, float fillet, float w,
                   fig_color_t stemC, fig_color_t armC, float maxT, float alpha, float *ex, float *ey)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar);
    float t = fillet * tanf(fabsf(ar) / 2.0f);  // 由圆角半径与转角推算主干/横臂上的切点距离
    if (fabsf(deg) > 3.0f) {
        float minT = fminf(fillet * 0.55f, maxT);      // v1.8.1：小角度转弯也要看得出圆角，不能变成硬折角
        if (t < minT) t = minT;
    }
    t = fminf(t, maxT); t = fminf(t, arm * 0.7f); t = fminf(t, stem * 0.7f);  // 防止切点超出线段
    float p1x = ox, p1y = oy + t, p2x = ox + dx * t, p2y = oy + dy * t;
    *ex = ox + dx * arm; *ey = oy + dy * arm;
    if (t < 0.5f && fabsf(deg) < 1.0f && stemC.r == armC.r && stemC.g == armC.g && stemC.b == armC.b) {
        p_line(ox, oy + stem, *ex, *ey, w, stemC, alpha);          // 完全直行且同色：一条整线，避免接缝
        return;
    }
    float xy[36];
    int n = 0;
    xy[n++] = p1x; xy[n++] = p1y;
    for (int i = 1; i <= 12; i++) {                                 // 二次贝塞尔圆角：从 p1 经拐点 (ox,oy) 到 p2
        float u = (float)i / 12.0f, v = 1.0f - u;
        xy[n++] = v * v * p1x + 2.0f * v * u * ox + u * u * p2x;
        xy[n++] = v * v * p1y + 2.0f * v * u * oy + u * u * p2y;
    }
    xy[n++] = *ex; xy[n++] = *ey;
    p_path(xy, n / 2, w, armC, alpha);
    p_line(ox, oy + stem, p1x, p1y, w, stemC, alpha);
}

/// drawTurn：中/近距阶段的转向箭头，按路口夹角 deg 变形（k 为整体缩放系数）。
/// 夹角越大（急弯）主干越长、线宽略细，以保持箭头在圆屏内的辨识度。
static void v_turn(float deg, fig_color_t c, float cy, float k, float alpha)
{
    float sv = clampf_((fabsf(deg) - 90.0f) / 60.0f, 0.0f, 1.0f);   // 急弯程度 0…1（90° 起算，150° 饱和）
    float W = (42.0f - 6.0f * sv) * k, STEM = (86.0f + 40.0f * sv) * k, ARM = (78.0f + 30.0f * sv) * k,
         HEAD = (62.0f - 6.0f * sv) * k;
    // 拟合前先让箭头中心落在 (NAV_CX, cy)；参考固件是先居中整个包围盒再拟合。
    float ox = NAV_CX, oy = cy;
    float hx, hy;
    v_bent(ox, oy, STEM, ARM, deg, 40.0f * k, W, c, c, (40.0f - 28.0f * sv) * k, alpha, &hx, &hy);
    p_head(hx, hy, deg, HEAD, c, alpha);
}

/// drawUturn：掉头箭头——右侧腿向上、顶部 16 段半圆弧、左侧腿向下，最后加向下的箭头头部。
static void v_uturn(fig_color_t c, float cy, float k, float alpha)
{
    float W = 42.0f * k, R = 54.0f * k, LEG = 130.0f * k, DOWN = 44.0f * k, HEAD = 50.0f * k;
    float ox = NAV_CX, oy = cy;
    p_line(ox + R, oy + LEG, ox + R, oy, W, c, alpha);
    float xy[36];
    int n = 0;
    xy[n++] = ox + R; xy[n++] = oy;
    for (int i = 1; i <= 16; i++) {
        float t = FIG_PI * (float)i / 16.0f;
        xy[n++] = ox + R * cosf(t); xy[n++] = oy - R * sinf(t);
    }
    p_path(xy, 17, W, c, alpha);
    p_line(ox - R, oy, ox - R, oy + DOWN, W, c, alpha);
    p_head(ox - R, oy + DOWN, 180.0f, HEAD, c, alpha);
}

/// drawArrive：到达目的地靶标——外圈实心圆 + 用页面底色挖空的中间环 + 中心小圆点。
static void v_arrive(fig_color_t c, float cy, float k, float alpha)
{
    p_disc(NAV_CX, cy, 88.0f * k, c, alpha);
    p_disc(NAV_CX, cy, 43.0f * k, fig_color_dim(c, 0.0f), alpha);   // 挖空：使用页面底色（纯黑）
    p_disc(NAV_CX, cy, 20.0f * k, c, alpha);
}

/// dirAngle：把方向码转成实际转角。
/// 手机发来的路口角度只有与方向码左右一致时才采信（左转为负、右转为正），并限幅 ±150°；
/// 否则退回方向码对应的默认角度：L=-90°, R=90°, SL=-45°, SR=45°；其余码返回 false。
static bool dir_angle(const fig_guidance_t *g, float *deg)
{
    const char *d = g->dir;
    bool left = !strcmp(d, "L") || !strcmp(d, "SL");
    bool right = !strcmp(d, "R") || !strcmp(d, "SR");
    if (!isnan(g->angle) && (left || right)) {
        if ((left && g->angle < 0) || (right && g->angle > 0)) { *deg = clampf_((float)g->angle, -150.0f, 150.0f); return true; }
    }
    if (!strcmp(d, "L"))  { *deg = -90.0f; return true; }
    if (!strcmp(d, "R"))  { *deg = 90.0f;  return true; }
    if (!strcmp(d, "SL")) { *deg = -45.0f; return true; }
    if (!strcmp(d, "SR")) { *deg = 45.0f;  return true; }
    return false;
}

/// drawBigIcon：中/近距阶段按方向码绘制主箭头，并拟合进 [top, bottom] 区域。
/// U：掉头；A：到达（白色墨迹时改用成功色绿）；L/R/SL/SR：按角度转向；其他（S）：直行。
static void draw_big_icon(const fig_xf_t *f, float a, const fig_guidance_t *g, fig_color_t c,
                          float cy, float laneK, float top, float bottom)
{
    const fig_theme_t *th = fig_theme();
    float deg;
    p_begin();
    if (!strcmp(g->dir, "U")) v_uturn(c, cy, 0.70f * laneK, a);
    else if (!strcmp(g->dir, "A")) v_arrive(c.r > 0.9f && c.g > 0.9f && c.b > 0.9f ? th->success : c, cy, 0.78f * laneK, a);
    else if (dir_angle(g, &deg)) v_turn(deg, c, cy, 0.78f * laneK, a);
    else v_turn(0.0f, c, cy, 0.62f * laneK, a);            // 直行：更细的箭头
    p_flush(f, a, top, bottom, NAV_ICON_MAX_W);
}

/// drawPreview：远距（>500m）提示图形——白色竖直主干配灰色的「下一个动作」。
/// 对应 MotoNav 的 drawPreviewTurn / drawPreviewUturn / drawPreviewArrive；直行时只有白色直杆。
static void draw_preview(const fig_xf_t *f, float a, const fig_guidance_t *g,
                         fig_color_t white, fig_color_t dim, float cy, float k, float top, float bottom)
{
    const char *dir = g->dir;
    float deg;
    p_begin();
    if (!strcmp(dir, "U")) {                                    // drawPreviewUturn：白色主干 + 灰色半圆掉头
        float W = 30.0f * k, STEM = 175.0f * k, R = 30.0f * k, DOWN = 26.0f * k, HEAD = 42.0f * k;
        float ox = NAV_CX, oy = cy;
        float xy[36]; int n = 0; xy[n++] = ox; xy[n++] = oy;
        for (int i = 1; i <= 12; i++) {
            float t = FIG_PI * (float)i / 12.0f;
            xy[n++] = ox - R + R * cosf(t); xy[n++] = oy - R * sinf(t);
        }
        p_path(xy, 13, W, dim, a);
        p_line(ox - 2 * R, oy, ox - 2 * R, oy + DOWN, W, dim, a);
        p_head(ox - 2 * R, oy + DOWN, 180.0f, HEAD * 0.8f, dim, a);
        p_line(ox, oy + STEM, ox, oy, W, white, a);
    } else if (!strcmp(dir, "A")) {                             // drawPreviewArrive：白色主干 + 灰色靶环
        float W = 30.0f * k, STEM = 175.0f * k, TR = 32.0f * k;
        float oy = cy, ty = oy - TR - 8.0f * k;
        p_line(NAV_CX, oy + STEM, NAV_CX, oy, W, white, a);
        p_disc(NAV_CX, ty, TR, dim, a);
        p_disc(NAV_CX, ty, TR / 2.0f, fig_color_dim(white, 0.0f), a);
        p_disc(NAV_CX, ty, TR / 5.0f, dim, a);
    } else if (dir_angle(g, &deg)) {                            // drawPreviewTurn：白色主干 + 灰色转向臂
        float sv = clampf_((fabsf(deg) - 90.0f) / 60.0f, 0.0f, 1.0f);
        float W = 30.0f * k, STEM = 175.0f * k, ARM = (52.0f + 25.0f * sv) * k, HEAD = 42.0f * k;
        float ox = NAV_CX, oy = cy;
        float hx, hy;
        v_bent(ox, oy, STEM, ARM, deg, 26.0f * k, W, white, dim, (26.0f - 16.0f * sv) * k, a, &hx, &hy);
        p_head(hx, hy, deg, HEAD, dim, a);
    } else {                                                    // 远距直行：只画白色主干
        float W = 30.0f * k, STEM = 175.0f * k;
        p_line(NAV_CX, cy + STEM / 2.0f, NAV_CX, cy - STEM / 2.0f, W, white, a);
    }
    p_flush(f, a, top, bottom, NAV_ICON_MAX_W);
}

// ---------- 车道线（MotoNav LaneDrawing.h） ----------

/// 高德车道方向码 → 方向位掩码：1 直行，2 左转，4 右转，8 左掉头，16 右掉头。
/// 一个车道可同时包含多个方向（位或组合），例如直行+左转 = 3。
static uint8_t lane_flags(uint8_t code)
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
        case 13: return 1;                                       // 直行 + 左侧道路变宽
        case 14: return 2 | 8;                                   // 左转 + 左掉头 + 左侧变宽
        case 16: return 1 | 2 | 8;
        case 17: return 4 | 8;
        case 18: return 2 | 4 | 8;
        case 19: return 1 | 4 | 8;
        case 20: return 2 | 16;
        default: return 1;                                       // 未知码 / 特殊车道按直行处理
    }
}

/// 画一段圆弧（4 段折线近似，5 个点）；角度约定 0 = 向右，90 = 向下（屏幕坐标）。
static void lane_arc(const fig_xf_t *f, float a, float ox, float oy, float r, float a0, float a1, float w, fig_color_t c)
{
    float xy[10]; int n = 0;                       // 4 segments (5 points), angles in degrees (0 right, 90 down)
    for (int i = 0; i <= 4; i++) {
        float ang = (a0 + (a1 - a0) * (float)i / 4.0f) * (FIG_PI / 180.0f);
        xy[n++] = FIG_X(f, ox + r * cosf(ang)); xy[n++] = FIG_Y(f, oy + r * sinf(ang));   // figos-lint: allow (通过 FIG_X/FIG_Y)
    }
    fig_gfx_polyline(xy, 5, w * f->k, c, a);        // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
}

/// 车道小箭头：在 (x, y) 画朝向 deg、长度 s 的实心三角形。
static void lane_head(const fig_xf_t *f, float a, float x, float y, float deg, float s, fig_color_t c)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar), px = cosf(ar), py = sinf(ar);
    float tri[6] = {
        FIG_X(f, x + dx * s),      FIG_Y(f, y + dy * s),
        FIG_X(f, x + px * s * 0.8f), FIG_Y(f, y + py * s * 0.8f),   // figos-lint: allow (通过 FIG_X/FIG_Y)
        FIG_X(f, x - px * s * 0.8f), FIG_Y(f, y - py * s * 0.8f),   // figos-lint: allow (通过 FIG_X/FIG_Y)
    };
    fig_gfx_fill_poly(tri, 3, c, a);                // figos-lint: allow (通过 FIG_X/FIG_Y)
}

/// drawLaneGlyph：画单个车道槽内的方向箭头组合（k = h/32，随车道高度等比缩放）。
/// 按位分别叠加：直行（上）、左/右转（主干+圆角+横臂+箭头）、掉头（主干+半圆+向下箭头）。
static void lane_glyph(const fig_xf_t *f, float a, float cx, float y0, float h, uint8_t flags, fig_color_t col)
{
    float k = h / 32.0f, w = 4.6f * k, hs = 6.8f * k;
    float base = y0 + h, top = y0 + 3.0f * k;
#define LX(v) FIG_X(f, v)
#define LY(v) FIG_Y(f, v)
    if (flags & 1) {                                            // 直行：竖杆 + 向上三角
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(top + hs), w * f->k, col, a);          // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
        lane_head(f, a, cx, top + hs, 0.0f, hs, col);
    }
    if (flags & (2 | 4)) {                                      // 左转 / 右转：竖杆 → 圆角 → 横臂 → 横向箭头
        float rr = 4.5f * k, arm = 9.0f * k;
        float cy = y0 + h * ((flags & 1) ? 0.6f : 0.42f);
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(cy + rr), w * f->k, col, a);            // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
        if (flags & 4) {
            lane_arc(f, a, cx + rr, cy + rr, rr, 180.0f, 270.0f, w, col);
            fig_gfx_line(LX(cx + rr), LY(cy), LX(cx + arm), LY(cy), w * f->k, col, a);    // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
            lane_head(f, a, cx + arm, cy, 90.0f, hs, col);
        }
        if (flags & 2) {
            lane_arc(f, a, cx - rr, cy + rr, rr, 0.0f, -90.0f, w, col);
            fig_gfx_line(LX(cx - rr), LY(cy), LX(cx - arm), LY(cy), w * f->k, col, a);    // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
            lane_head(f, a, cx - arm, cy, -90.0f, hs, col);
        }
    }
    if (flags & (8 | 16)) {                                     // 左/右掉头：竖杆 → 半圆弧 → 向下的短腿 → 向下箭头
        float u = 4.2f * k, ut = top + 6.0f * k + u, down = y0 + h * 0.62f;
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(ut), w * f->k, col, a);                 // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
        if (flags & 8) {
            lane_arc(f, a, cx - u, ut, u, 0.0f, -180.0f, w, col);
            fig_gfx_line(LX(cx - 2 * u), LY(ut), LX(cx - 2 * u), LY(down - hs), w * f->k, col, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
            lane_head(f, a, cx - 2 * u, down - hs, 180.0f, hs, col);
        }
        if (flags & 16) {
            lane_arc(f, a, cx + u, ut, u, 180.0f, 360.0f, w, col);
            fig_gfx_line(LX(cx + 2 * u), LY(ut), LX(cx + 2 * u), LY(down - hs), w * f->k, col, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
            lane_head(f, a, cx + 2 * u, down - hs, 180.0f, hs, col);
        }
    }
    if (!(flags & (1 | 2 | 4 | 8 | 16))) {                      // 没有任何方向位：兜底画直行
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(top + hs), w * f->k, col, a);           // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
        lane_head(f, a, cx, top + hs, 0.0f, hs, col);
    }
#undef LX
#undef LY
}

/// drawLanes：逐车道绘制「可行驶方向（灰色底）」与「推荐方向（白色前景）」，
/// 并用短虚线分隔相邻车道。g->lane_fr[i] == 0xF 表示该车道不推荐，只画灰色底。
static void draw_lanes(const fig_xf_t *f, float a, const fig_guidance_t *g, fig_color_t dim, fig_color_t sep,
                       fig_color_t white, float y0)
{
    int n = g->lane_n;
    if (n <= 0) return;
    float lw = fminf(36.0f * NAV_LANES_H / 32.0f, NAV_LANES_MAXW / n);  // 单车道宽，受总宽上限约束
    float x0 = NAV_CX - lw * n / 2.0f;                                   // 左对齐起点，整体水平居中
    for (int i = 0; i < n; i++) {
        float cx = x0 + lw * (i + 0.5f);
        bool rec = g->lane_fr[i] != 0xF;
        lane_glyph(f, a, cx, y0, NAV_LANES_H, lane_flags(g->lane_bg[i]), rec ? sep : dim);
        if (rec) lane_glyph(f, a, cx, y0, NAV_LANES_H, lane_flags(g->lane_fr[i]), white);
    }
    for (int i = 1; i < n; i++)                                  // 车道之间的虚线（画 4 px、空 4 px）
        for (float y = y0; y < y0 + NAV_LANES_H; y += 8.0f)
            fig_gfx_line(FIG_X(f, x0 + lw * i), FIG_Y(f, y), FIG_X(f, x0 + lw * i), FIG_Y(f, y + 4.0f),   // figos-lint: allow (通过 FIG_X/FIG_Y)
                         f->k, sep, a);
}

// ---------- 边缘圆环（MotoNav ProgressRings.h） ----------

// fig_gfx_arc 的角度约定：0 = 3 点钟方向，屏幕上顺时针递增；MotoNav 从 12 点起算。
// 因此进度比例 p 映射为 a0 = -π/2，a1 = -π/2 + p·2π；圆头端帽对应参考固件的端点圆盘。
static void ring_arc(const fig_xf_t *f, float a, float frac, float r, float w, fig_color_t c)
{
    float a0 = -FIG_PI / 2.0f, a1 = a0 + frac * 2.0f * FIG_PI;
    fig_gfx_arc(FIG_X(f, NAV_CX), FIG_Y(f, NAV_CX), r * f->k, w * f->k, a0, a1, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
}

static void ring_full(const fig_xf_t *f, float a, float r, float w, fig_color_t c)
{
    fig_gfx_arc(FIG_X(f, NAV_CX), FIG_Y(f, NAV_CX), r * f->k, w * f->k, 0.0f, 2.0f * FIG_PI, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
}

/// ring_arc_seg：画一段任意起止的弧（全程比例 f0→f1，0 = 12 点顺时针），PLAN-038 全程环路况着色用。
static void ring_arc_seg(const fig_xf_t *f, float a, float f0, float f1, float r, float w, fig_color_t c)
{
    float a0 = -FIG_PI / 2.0f + f0 * 2.0f * FIG_PI, a1 = -FIG_PI / 2.0f + f1 * 2.0f * FIG_PI;
    fig_gfx_arc(FIG_X(f, NAV_CX), FIG_Y(f, NAV_CX), r * f->k, w * f->k, a0, a1, c, a);   // figos-lint: allow (通过 FIG_X/FIG_Y 及 f->k)
}

/// drawTripRing：用最外圈表达全程进度——绿色全程底环、灰色已行驶弧段、以及当前位置的双色圆点。
/// PLAN-038：底环上按 #U 路况桶叠加前方缓行（黄）/ 拥堵（红）/ 严重拥堵（深红 = 错误红压暗）弧段，
/// 已行驶部分不画路况（随后由灰色已行驶弧覆盖）；无路况数据时与原先完全一致。
static void draw_trip_ring(const fig_xf_t *f, float a, float p, fig_color_t green, fig_color_t grey,
                           fig_color_t dotInk, fig_color_t dotWhite)
{
    ring_full(f, a, NAV_RING_R, NAV_TRIP_H * 2.0f, green);
    const fig_guidance_t *g = fig_guidance_now();
    if (g && g->jam_n) {
        const fig_theme_t *th = fig_theme();
        int n = g->jam_n;
        for (int i = 0; i < n; ) {
            int st = g->jam[i], j = i + 1;
            while (j < n && g->jam[j] == st) j++;                      // 合并相邻同状态桶成一段
            if (st > 0) {
                float f0 = (float)i / (float)n, f1 = (float)j / (float)n;
                if (f0 < p) f0 = p;                                    // 已行驶部分保持灰弧（见下）
                if (f1 > f0 + 0.0005f) {
                    fig_color_t c = st == 1 ? th->warning : (st == 2 ? th->error : fig_color_dim(th->error, 0.62f));
                    ring_arc_seg(f, a, f0, f1, NAV_RING_R, NAV_TRIP_H * 2.0f, c);
                }
            }
            i = j;
        }
    }
    if (p > 0.002f) ring_arc(f, a, p, NAV_RING_R, NAV_TRIP_H * 2.0f, grey);
    if (p > 0.002f && p < 0.998f) {
        float ang = p * 2.0f * FIG_PI;
        float x = NAV_CX + NAV_RING_R * sinf(ang), y = NAV_CX - NAV_RING_R * cosf(ang);  // 从 12 点顺时针算位置
        fig_circle(f, x, y, 5.0f, dotInk, a);
        fig_circle(f, x, y, 3.5f, dotWhite, a);
    }
}

// ---------- 车速块、电子眼限速牌、提示横幅 ----------

/// draw_speed_block：车速数字 + "km/h"；若前方有测速电子眼，则在右上角绘制限速牌与到相机距离。
/// 有电子眼时车速整体左移到 x=200，避免与限速牌重叠；超速时数字和 "km/h" 变红。
static void draw_speed_block(const fig_xf_t *f, float a, const fig_cruise_now_t *n, bool over, fig_color_t white,
                             fig_color_t red, fig_color_t grey, fig_color_t signRed)
{
    if (!n || n->speed < 0) return;
    float sx = n->has_cam ? 200.0f : NAV_CX;
    char buf[16];
    snprintf(buf, sizeof buf, "%d", (int)n->speed);
    // MotoNav PLAN-039：七段数码车速字缩放到 0.5（约 40 px 高），以便给中央箭头留足空间。
    fig_text_style_t spd = fig_text_scaled(&FIG_TYPE_SPD80, 0.5f);
    fig_text_mid(&spd, buf, f, sx, NAV_SPEED_Y + fig_text_cap_height(&spd) / 2.0f, over ? red : white, a);
    fig_text_style_t kmh = fig_text_scaled(&FIG_TYPE_LABEL_LARGE, 0.5f);
    fig_text_mid(&kmh, "km/h", f, sx, NAV_SPEED_Y + 46.0f + fig_text_cap_height(&kmh) / 2.0f,
                 over ? red : grey, a);
    if (n->has_cam) {
        fig_circle(f, NAV_SIGN_X, NAV_SIGN_Y, 28.0f, signRed, a);            // 限速牌红圈
        fig_circle(f, NAV_SIGN_X, NAV_SIGN_Y, 21.0f, white, a);             // 白色牌面
        char lim[8];
        snprintf(lim, sizeof lim, "%d", (int)n->cam_limit);
        float lk = strlen(lim) >= 3 ? 0.4f : 0.62f;                          // 三位数时限速数字再缩小
        fig_text_style_t ls = fig_text_scaled(&FIG_TYPE_NUMERAL_LARGE, lk);
        fig_text_mid(&ls, lim, f, NAV_SIGN_X, NAV_SIGN_Y, fig_color_dim(white, 0.0f), a);   // 黑色限速数值
        char cd[16];
        dist_text(n->cam_dist, cd, sizeof cd);
        fig_text_style_t cs = fig_text_scaled(&FIG_TYPE_LABEL_MEDIUM, 0.5f);
        fig_text_mid(&cs, cd, f, NAV_SIGN_X, NAV_SIGN_Y + 34.0f + fig_text_cap_height(&cs) / 2.0f, over ? red : grey, a);
    }
}

/// drawBanner：半透明胶囊底 + 居中文字（对应 MotoNav drawBanner 的 dimRect + printCentered）。
static void draw_banner(const fig_xf_t *f, float a, const char *s, float y, fig_color_t col)
{
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_LABEL_LARGE, 0.6f);
    float tw = fig_text_width(&st, s), w = tw + 24.0f;                       // 文字宽 + 左右各 12 px 内边距
    fig_rrect(f, NAV_CX - w / 2.0f, y - 6.0f, w, 28.0f, FIG_RADIUS_FULL(28.0f), fig_color_dim(col, 0.14f), a * 0.9f);   // figos-lint: allow (胶囊形状通过 FIG_RADIUS_FULL)
    fig_text_mid(&st, s, f, NAV_CX, y + fig_text_cap_height(&st) / 2.0f, col, a);
}

/// drawNavHints：事件提示横幅与弱 GPS 标记。
///   - 重新规划：事件后 20 s 内显示 "REROUTING..."（省略号按 0.4 s 周期在 1~3 个点间循环）；
///   - 更快路线：事件后 30 s 内显示 "FASTER ROUTE  -Xmin"；两者不同时出现（重新规划优先）；
///   - 弱 GPS：左上方画圆形 "GPS" 徽标并叠两条红色斜线。
static void draw_hints(const fig_xf_t *f, float a, const fig_guidance_t *g, float y,
                       fig_color_t orange, fig_color_t green, fig_color_t red, fig_color_t ink, fig_color_t white)
{
    double now = fig_now();
    bool reroute = g->rerouting && g->reroute_at > 0 && now - g->reroute_at <= 20.0;
    bool faster = g->faster_at > 0 && now - g->faster_at <= 30.0;
    if (reroute) {
        int dots = 1 + (int)(now / 0.4) % 3;                 // 与 MotoNav 一致的省略号循环动画
        char b[32];
        snprintf(b, sizeof b, "REROUTING%.*s", dots, "...");
        draw_banner(f, a, b, y, orange);
    } else if (faster) {
        char b[40];
        snprintf(b, sizeof b, "FASTER ROUTE  -%dmin", g->faster_min);
        draw_banner(f, a, b, y, green);
    }
    if (g->gps_weak) {
        float gx = NAV_CX - 128.0f, gy = 150.0f;
        fig_circle(f, gx, gy, 19.0f, ink, a);
        fig_circle(f, gx, gy, 17.0f, fig_color_dim(ink, 0.35f), a);
        fig_text_style_t st = fig_text_scaled(&FIG_TYPE_LABEL_LARGE, 0.42f);
        fig_text_mid(&st, "GPS", f, gx, gy + fig_text_cap_height(&st) / 2.0f, orange, a);
        fig_gfx_line(FIG_X(f, gx - 11.0f), FIG_Y(f, gy + 9.0f), FIG_X(f, gx + 11.0f), FIG_Y(f, gy - 9.0f),   // figos-lint: allow (通过 FIG_X/FIG_Y)
                     2.0f * f->k, red, a);                                        // figos-lint: allow (通过 f->k)
        fig_gfx_line(FIG_X(f, gx - 11.0f), FIG_Y(f, gy + 10.0f), FIG_X(f, gx + 11.0f), FIG_Y(f, gy - 8.0f),   // figos-lint: allow (通过 FIG_X/FIG_Y)
                     2.0f * f->k, red, a);                                        // figos-lint: allow (通过 f->k)
        (void)white;
    }
}

// ---------- 静止层：圆环、箭头、车道、横幅 ----------

// 下面这些变量由 nav_anim_update（见下方 .step 一节）按导航包更新，draw_still 只读取结果，
// 保证 .draw 与 .draw_moving 两次绘制看到完全一致的数值。圆环在静止层，逐帧插值会让帧哈希
// 每帧必变、击不中 OS 的 retained 小框路径，因此只在收到新包时更新。
static uint32_t s_anim_ver;                 // 上次已处理的 fig_guidance_version()
static float   s_ring_shown, s_trip_shown = -1.0f;   // 当前显示的进度（trip: -1 表示不画全程环）
static bool    s_ring_active;
static bool    s_text_held;              // 本页曾触发文字光栅化扩容，离栈时需要归还其 PSRAM

/// 重置现有 MotoNav 版的圆环状态；切换样式或打开页面时调用。
static void nav_motonav_reset(void)
{
    s_anim_ver = 0; s_ring_shown = 0; s_trip_shown = -1.0f;
}

/// 绘制静止层：把主题角色映射到参考配色，再按状态组装圆环、主箭头、车道与提示。
static void draw_still(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_guidance_t *g = fig_guidance_now();
    fig_color_t white = th->onSurface;
    // 挖空/底圈：平时纯黑；天气背景爆发时改用场景底色，黑块不会浮在渐变背景上（PLAN-029）。
    fig_color_t ink = fig_weather_fx_burst_on() ? fig_weather_fx_floor() : fig_color_dim(white, 0.0f);
    fig_color_t orange = th->warning;
    fig_color_t yellow = th->warning;
    fig_color_t red = th->error;
    fig_color_t green = th->success;
    fig_color_t grey = fig_color_dim(white, 0.42f);     // 次要/不可行驶车道/远距转弯
    fig_color_t sep = fig_color_dim(white, 0.20f);      // 车道分隔虚线与推荐车道底纹

    bool isS = !strcmp(g->dir, "S");                    // 直行：不显示倒计时环
    bool far = !isS && g->dist > NAV_FAR_M;             // 远距：显示预览箭头
    bool near = !isS && g->dist <= NAV_NEAR_M;          // 近距：箭头与进度条转橙
    bool lanes = g->lane_n > 0;
    const fig_cruise_now_t *n = fig_cruise_now();
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;  // 超速判定
    float laneK = lanes ? 0.85f : 1.0f;                 // 有车道行时主箭头略微缩小
    float iconCy = lanes ? NAV_ICON_CY_LANE : NAV_ICON_CY;

    // 外圈优先级：倒计时环（含底轨） > 全程行程环 > 非直行时的空底轨；超速时最外侧再叠红色警示带
    if (s_ring_active) {
        ring_full(f, a, NAV_RING_R, NAV_RING_W, th->track);
        ring_arc(f, a, s_ring_shown, NAV_RING_R, near ? NAV_RING_W_NEAR : NAV_RING_W, near ? orange : yellow);
    } else if (s_trip_shown >= 0) {
        draw_trip_ring(f, a, s_trip_shown, green, th->outline, ink, white);
    } else if (!isS) {
        ring_full(f, a, NAV_RING_R, NAV_RING_W, th->track);
    }
    if (over) ring_full(f, a, NAV_OVER_R, NAV_OVER_W, red);

    // 中央箭头：远距用「白杆+灰转」预览；直行恒白；转向按远/近距着色
    float iconTop = NAV_ICON_TOP, iconBot = (lanes ? NAV_LANES_Y : NAV_DIST_Y) - 8.0f;
    if (far) draw_preview(f, a, g, white, grey, iconCy, 0.66f * laneK, iconTop, iconBot);
    else if (isS) draw_big_icon(f, a, g, white, iconCy, laneK, iconTop, iconBot);
    else draw_big_icon(f, a, g, near ? orange : white, iconCy, laneK, iconTop, iconBot);

    if (lanes) draw_lanes(f, a, g, grey, sep, white, NAV_LANES_Y);

    draw_hints(f, a, g, NAV_BANNER_Y, orange, green, red, ink, white);
}

/// 到达后的结束提示浮层（三套 HUD 样式共用）：居中深色胶囊卡片，第一行「导航结束」，第二行「N 秒后退出」。
/// 仅在 fig_guidance_arrived() 为真（收到到达 "A" 后、倒计时尚未结束/未被取消）时绘制；
/// 静止层与动态层末尾各调一次，保证压在样式自己的内容之上；N 每秒变化一次，由静止层帧哈希触发整帧重绘。
static void nav_arrive_overlay(const fig_xf_t *f, float a)
{
    if (!fig_guidance_arrived()) return;
    int left = fig_guidance_arrive_left();
    if (left < 1) left = 1;                               // 到点那一帧仍显示 1，下一帧页面即被关闭
    const fig_theme_t *th = fig_theme();
    fig_text_style_t ts = fig_text_scaled(&FIG_TYPE_CN_TITLE_SMALL, 1.0f);
    fig_text_style_t ss = fig_text_scaled(&FIG_TYPE_CN_BODY_SMALL, 1.0f);
    const char *title = "导航结束";
    char sub[32];
    snprintf(sub, sizeof sub, "%d 秒后退出", left);
    float tw = fig_text_width(&ts, title), sw = fig_text_width(&ss, sub);
    float tcap = fig_text_cap_height(&ts), scap = fig_text_cap_height(&ss);
    const float gap = 12.0f, padx = 28.0f, pady = 16.0f;
    float w = (tw > sw ? tw : sw) + padx * 2.0f;
    float h = tcap + gap + scap + pady * 2.0f;
    float cy = FIG_REF_C;                                 // 屏幕正中
    fig_color_t card = fig_color_dim(th->onSurface, 0.10f);
    fig_color_t subc = fig_color_dim(th->onSurface, 0.64f);
    fig_rrect(f, NAV_CX - w / 2.0f, cy - h / 2.0f, w, h, FIG_RADIUS_FULL(26.0f), card, a * 0.94f);   // figos-lint: allow (胶囊形状通过 FIG_RADIUS_FULL)
    fig_text_mid(&ts, title, f, NAV_CX, cy - (gap + scap) / 2.0f, th->onSurface, a);
    fig_text_mid(&ss, sub, f, NAV_CX, cy + (gap + tcap) / 2.0f, subc, a);
}

/// 静止层入口：按导航会话状态分三种画面——无会话占位 / 数据中断 / 正常绘制。
static void main_draw(const fig_xf_t *f, float a)
{
    int style = fig__guidance_style();
    if (style == 1) {
        nav_minimal_draw(f, a);
    } else if (style == 2) {
        nav_lane3_draw(f, a);
    } else if (!fig_guidance_ready()) {                   // 尚未收到任何导航帧：安静的占位画面
        const fig_theme_t *th = fig_theme();
        fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, fig_color_dim(th->onSurface, 0.05f), a);   // 深色圆形底
        fig_icon(f, FIG_ICON_LOCATION, FIG_REF_C, 150, FIG_ICON_SIZE_XL, th->onSurfaceVariant, a * 0.5f);
        fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待导航", f, FIG_REF_C, 250, th->onSurfaceVariant, a * 0.7f);
    } else {
        fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, fig_color_dim(fig_theme()->onSurface, 0.0f), a);   // 页面纯黑底
        fig_weather_fx_burst_draw(f, a);                  // PLAN-029：天气背景叠在黑底上（爆发时由淡入淡出控制）
        if (fig_guidance_stale()) {                       // 导航数据与链路都超时：保留上一帧内容，叠红环与 NO DATA
            const fig_theme_t *th = fig_theme();
            ring_full(f, a, NAV_RED_R, NAV_RED_W, th->error);
            fig_text_style_t st = fig_text_scaled(&FIG_TYPE_DISPLAY_MEDIUM, 0.85f);
            fig_text_mid(&st, "NO DATA", f, NAV_CX, 300, th->error, a);
        } else {
            draw_still(f, a);
        }
    }
    nav_arrive_overlay(f, a);                             // 到达后的「导航结束」提示盖在三套样式之上
}

// ---------- 动态层：随手机数据变化的文本，以及各自的局部刷新框 ----------

/// 按圆形玻璃弦长限宽居中绘制文本；超宽时按 UTF-8 整字符截断并追加省略号 "…"。
static void draw_fitted(const fig_text_style_t *base, const char *s, const fig_xf_t *f, float cy,
                        fig_color_t c, float a, float max_w)
{
    if (!s[0]) return;
    if (fig_text_width(base, s) <= max_w) { fig_text_mid(base, s, f, NAV_CX, cy, c, a); return; }
    char buf[FIG_CRUISE_ROAD_MAX + 4];
    int n = prefix_bytes(base, s, max_w - fig_text_width(base, "…"));  // 给省略号预留宽度
    if (n <= 0) n = utf8_next(s, 0);                         // 至少保留一个完整字符
    int m = 0;
    for (int i = 0; i < n && s[i] && m < (int)sizeof buf - 4; i++) buf[m++] = s[i];
    buf[m++] = (char)0xE2; buf[m++] = (char)0x80; buf[m++] = (char)0xA6; buf[m] = 0;   // UTF-8 "…"
    fig_text_mid(base, buf, f, NAV_CX, cy, c, a);
}

/// 绘制约每秒变化一次的数值：车速块、到下一转向的距离、当前道路名、全程行程行。
static void main_draw_moving(const fig_xf_t *f, float a)
{
    int style = fig__guidance_style();
    if (style == 1) {
        nav_minimal_draw_moving(f, a);
    } else if (style == 2) {
        nav_lane3_draw_moving(f, a);
    } else {
        const fig_theme_t *th = fig_theme();
        const fig_guidance_t *g = fig_guidance_now();
        const fig_cruise_now_t *n = fig_cruise_now();
        if (g) {
            fig_color_t white = th->onSurface;
            fig_color_t ink = fig_color_dim(white, 0.0f);
            fig_color_t orange = th->warning;
            fig_color_t red = th->error;
            fig_color_t grey = fig_color_dim(white, 0.42f);

            bool lanes = g->lane_n > 0;
            bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;
            draw_speed_block(f, a, n, over, white, red, grey, red);

            char dt[16];
            dist_text(g->dist, dt, sizeof dt);
            fig_text_style_t ds = fig_text_scaled(lanes ? &FIG_TYPE_DISPLAY_SMALL : &FIG_TYPE_DISPLAY_MEDIUM, lanes ? 1.0f : 1.0f);
            fig_text_mid(&ds, dt, f, NAV_CX, (lanes ? NAV_DIST_Y_LANE : NAV_DIST_Y) + fig_text_cap_height(&ds) / 2.0f, white, a);

            if (n && n->road[0])
                draw_fitted(&FIG_TYPE_CN_BODY_MEDIUM, n->road, f, NAV_ROAD_Y + fig_text_cap_height(&FIG_TYPE_CN_BODY_MEDIUM) / 2.0f,
                            orange, a, chord_half(NAV_ROAD_Y) * 2 * 0.86f);

            if (g->remain_m > 0 || g->remain_s > 0) {
                char trip[64];
                char hm[8];
                if (fig_guidance_arrival(hm, sizeof hm))
                    snprintf(trip, sizeof trip, "剩%.1fkm · %s到达 · %d灯", g->remain_m / 1000.0, hm, g->lights);
                else
                    snprintf(trip, sizeof trip, "剩%.1fkm · %d分 · %d灯", g->remain_m / 1000.0, (int)(g->remain_s / 60), g->lights);
                draw_fitted(&FIG_TYPE_CN_BODY_SMALL, trip, f, NAV_BOTTOM_Y + fig_text_cap_height(&FIG_TYPE_CN_BODY_SMALL) / 2.0f,
                            grey, a, chord_half(NAV_BOTTOM_Y) * 2 * 0.9f);
            }
            if (g->lights_to_turn >= 0) {
                char tl[40];
                if (g->lights_to_turn == 0) snprintf(tl, sizeof tl, "前方路口直接转弯");
                else snprintf(tl, sizeof tl, "还差 %d 个红绿灯转弯", g->lights_to_turn);
                draw_fitted(&FIG_TYPE_CN_BODY_EXTRA_SMALL, tl, f,
                            NAV_TURNLIGHTS_Y + fig_text_cap_height(&FIG_TYPE_CN_BODY_EXTRA_SMALL) / 2.0f,
                            orange, a, chord_half(NAV_TURNLIGHTS_Y) * 2 * 0.9f);
            }
            (void)ink;
        }
    }
    nav_arrive_overlay(f, a);                             // 结束提示画在动态层之上，避免被数值文字盖住
}

/// 把一个参考坐标下的脏矩形裁剪到 466×466 屏幕范围内并追加到列表；非法/空框忽略。
static int add_box(int b[][4], int n, int max, float x0, float y0, float x1, float y1)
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

// 每个动态数值各占一个脏矩形。圆环、箭头、车道、横幅归属静止层（.draw）：
// 只有收到新转向（整帧重绘）或圆环正在扫动（整帧刷新本就是预期）时才会整体重画。
static int main_moving_boxes(int b[][4], int max)
{
    int style = fig__guidance_style();
    if (style == 1) return nav_minimal_moving_boxes(b, max);
    if (style == 2) return nav_lane3_moving_boxes(b, max);
    const fig_guidance_t *g = fig_guidance_now();
    if (!fig_guidance_ready() || !g || fig_guidance_stale()) return 0;
    const fig_cruise_now_t *n = fig_cruise_now();
    bool lanes = g->lane_n > 0;
    int nb = 0;
    // 车速块（有电子眼时另加右上角限速牌区域）
    if (n && n->speed >= 0) {
        float sx = n->has_cam ? 200.0f : NAV_CX;
        nb = add_box(b, nb, max, sx - 70, NAV_SPEED_Y - 6, sx + 70, NAV_SPEED_Y + 60);
        if (n->has_cam) nb = add_box(b, nb, max, NAV_SIGN_X - 34, NAV_SIGN_Y - 34, NAV_SIGN_X + 34, NAV_SIGN_Y + 48);
    }
    // 转向距离
    float dy = lanes ? NAV_DIST_Y_LANE : NAV_DIST_Y;
    nb = add_box(b, nb, max, NAV_CX - 120, dy - 6, NAV_CX + 120, dy + 60);
    // 道路名
    if (n && n->road[0])
        nb = add_box(b, nb, max, NAV_CX - chord_half(NAV_ROAD_Y), NAV_ROAD_Y - 6, NAV_CX + chord_half(NAV_ROAD_Y), NAV_ROAD_Y + 40);
    // 全程行程行
    if (g->remain_m > 0 || g->remain_s > 0)
        nb = add_box(b, nb, max, NAV_CX - chord_half(NAV_BOTTOM_Y), NAV_BOTTOM_Y - 6, NAV_CX + chord_half(NAV_BOTTOM_Y), NAV_BOTTOM_Y + 34);
    // 到转向前的红绿灯数
    if (g->lights_to_turn >= 0)
        nb = add_box(b, nb, max, NAV_CX - chord_half(NAV_TURNLIGHTS_Y), NAV_TURNLIGHTS_Y - 4,
                     NAV_CX + chord_half(NAV_TURNLIGHTS_Y), NAV_TURNLIGHTS_Y + 28);
    return nb;
}

// ---------- 圆环：按导航包更新（无任务、无延时） ----------

/// 根据 fig_guidance_version() 检测新导航包，直接更新倒计时环与全程环。
/// 倒计时环目标 = (NAV_FAR_M - dist) / NAV_FAR_M：离转向越近，环越接近画满。
static void nav_anim_update(void)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!g || !fig_guidance_ready()) return;
    uint32_t v = fig_guidance_version();

    bool isS = !strcmp(g->dir, "S");
    bool ringActive = !isS && g->dist <= NAV_FAR_M;
    s_ring_active = ringActive;
    if (v == s_anim_ver) return;
    s_anim_ver = v;
    s_ring_shown = ringActive ? (float)(NAV_FAR_M - g->dist) / NAV_FAR_M : 0.0f;
    s_trip_shown = fig_guidance_trip_frac();     // -1：行程不足/无数据，不画全程环
}

/// OS 每帧在绘制前调用：仅在会话有效且未断流时推进动画状态。
static void main_step(float dt)
{
    // 到达后的「导航结束」提示倒计时到点：请求关闭本页（下一帧由系统从栈顶退出；离开后 on_frame 复位快照）。
    // 期间若来了新导航（fig__guidance_set_maneuver 非 A）或用户主动退出（页面离开栈），arrived 已被清除，不再触发。
    if (fig_guidance_arrived() && fig_guidance_arrive_left() <= 0) fig__app_request_close("navigate");
    // PLAN-029：页面在栈顶且导航数据有效未断流时推进天气背景爆发（等待导航 / NO DATA 不播；息屏时爆发照常走完不重播）。
    fig_weather_fx_burst_step(dt, fig_nav_top() == &MAIN && fig_guidance_ready() && !fig_guidance_stale());
    int style = fig__guidance_style();
    if (style != s_last_style) {                             // 样式刚切换：三套圆环插值状态都归零
        s_last_style = style;
        nav_motonav_reset();
        nav_minimal_reset();
        nav_lane3_reset();
    }
    if (style == 1) { nav_minimal_step(dt); return; }
    if (style == 2) { nav_lane3_step(dt); return; }
    (void)dt;
    if (!fig_guidance_ready() || fig_guidance_stale()) return;
    nav_anim_update();
}

// ---------- 屏幕与应用生命周期 ----------

/// 顶部按键：退出 HUD 回到表盘；手机端的导航会话不结束，数据仍在后台更新。
/// 到达后的结束提示期间按顶键同样立即退出，并取消 10 s 倒计时（on_frame 检测离栈后复位）。
static bool main_top_press(void)
{
    fig_nav_back();                                          // leave the HUD; the phone still owns the nav session
    return true;
}

/// 点击导航页任意处循环切换布局：0 → 1 → 2 → 0。
/// 选择由 fig__guidance_set_style 写 settings/NVS（键 `nav.style`），重启后沿用上次布局。
/// fig_nav 仅在手指移动未超过 slop、且未命中边缘/顶栏时才派发 .tap，滑动返回不会误触。
static void main_tap(float x, float y)
{
    (void)x; (void)y;
    int next = (fig__guidance_style() + 1) % 3;
    if (!fig__guidance_set_style(next)) return;
    // 三套圆环状态的重置统一由 main_step 在下一帧检测 style 变化时完成，避免两处逻辑重复。
    fig_sfx(FIG_SFX_CLICK);
}

static const fig_screen_t MAIN = {
    .name = "navigate", .app = &NAVIGATE_APP, .time = false,
    .step = main_step,                                       // 每帧推进圆环动画（非阻塞）
    .draw = main_draw, .draw_moving = main_draw_moving, .moving_boxes = main_moving_boxes,  // 静止层 + 动态层脏矩形
    .tap = main_tap, .top_press = main_top_press,
};

/// 从启动器/蓝牙打开：重置圆环动画状态，无图标放大动画地直接跳到 HUD。
static void on_open(void)
{
    if (!s_console_added) { s_console_added = true; fig_console_add("navstyle", cmd_navstyle); }
    nav_motonav_reset();                                    // 从头开始倒计时环
    nav_minimal_reset();                                    // 三套样式都重置，切换时不会残留旧进度
    nav_lane3_reset();
    s_text_held = true;                                     // 本页会扩容共享文字光栅化器，离栈时负责归还
    fig_nav_open_from(0, 0, 0);                              // 不做图标生长动画，HUD 原地出现
    fig_nav_jump(&MAIN);
}

// 该 HUD 是「重文字」页面（大号数字、七段车速、道路名与行程行）：首次显示会让共享文字光栅化器
// 多占用几百 KB PSRAM，而离开后其他页面都用不到。on_frame 无论显示什么页面每帧都会执行，
// 因此在这里监视本页何时离开导航栈（返回、顶键、返回手势、锁屏等所有出口），并在帧循环的
// 绘制间隙归还这块内存（遵循 fig_text_release 的调用契约）；之后任意页面再用文字时会重新初始化。
// s_text_held 防止误释放并非由本页扩容的光栅化器。
static void on_frame(float dt)
{
    (void)dt;
    // 到达提示期间一旦离开导航页（用户主动退出：顶键/返回手势/回表盘，或倒计时到点被系统关闭），
    // 取消结束提示并复位快照（手机到达后 4 s 的清屏 C 在提示期间被忽略，由这里补做收尾）。
    // 正常导航中离开本页不复位：手机仍是导航会话的所有者，数据继续在后台更新。
    if (fig_guidance_arrived() && !fig_nav_on_stack(&MAIN)) fig__guidance_reset();
    if (!s_text_held) return;
    if (!fig_nav_on_stack(&MAIN)) { s_text_held = false; fig_text_release(); }
}

const fig_app_t NAVIGATE_APP = {
    .id = "navigate", .name = "导航", .icon = FIG_ICON_LOCATION, .icon_image = &NAVIGATE_ICON,
    .seed = 0x2F6BD9,
    .on_open = on_open, .on_frame = on_frame,
};
