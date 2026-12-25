// Robot: the ported MIT robot_face expression dial, moved out of the face picker into its own app (PLAN-016/022).
// Black backing, white 128×64 dot-matrix face at 3×, with 4× supersampled coverage when PSRAM allows. The expression
// state machine matches MotoNav: neutral for 10–60 s, one of 22 shuffled non-neutral emotions for 8 s, then neutral.
// Tapping the face shows the next emotion at once; the screen stays on while the app is in front.
// After 5 minutes of idle on the watch face the OS opens this app in one-shot screensaver mode: a random emotion for
// 8 seconds, then back to the face.
#include "robot.h"
#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"

/* robot_face.h defines face_t; this app doesn't need that name. */
#define face_t robot_face_t
#include "robot_face.h"
#undef face_t

#define X0 41.0f
#define Y0 137.0f
#define SC 3
#define FW (FACE_W * SC)
#define FH (FACE_H * SC)
#define TICK_S (1.0f / 15.0f)       // 15 Hz animation: smooth enough for 1bpp dot art, light on the panel
#define SAVER_S 8.0                 // 屏保模式:随机表情显示 8 秒后自动回表盘

extern bool fig__screensaver_take(void);
extern void fig__screensaver_done(void);

static const fig_screen_t MAIN;

static robot_face_t s_robot;
static bool s_ready, s_inserting;
static uint32_t s_rng = 0x13579bdfu;
static uint8_t s_order[FACE_EMO_COUNT - 1], s_pos;
static double s_next;
static uint8_t *s_rcov;      // per-source-pixel coverage (FACE_W * FACE_H, PSRAM)
static uint8_t *s_img;       // 3× RGB888 face (FW * FH * 3, PSRAM)
static uint8_t *s_prev;      // the last face sent, for the dirty box (same size, PSRAM)
static int s_box[4];         // dirty box in 466 reference pixels
static int s_ver;            // content version: fig_image_draw_rgb888 hashes its token, not the pixels
static float tickAcc;
static bool saver;           // 表盘静置 5 分钟后由 OS 唤起的一次性屏保
static double saverAt;

static void release(void)
{
    if (s_rcov) { heap_caps_free(s_rcov); s_rcov = NULL; }
    if (s_img) { heap_caps_free(s_img); s_img = NULL; }
    if (s_prev) { heap_caps_free(s_prev); s_prev = NULL; }
    face_cov_release();
}

static uint32_t rnd(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return s_rng;
}

static void shuffle(void)
{
    for (int i = 0; i < FACE_EMO_COUNT - 1; i++) s_order[i] = (uint8_t)(i + 1);
    for (int i = FACE_EMO_COUNT - 2; i > 0; i--) {
        int j = (int)(rnd() % (uint32_t)(i + 1));
        uint8_t t = s_order[i]; s_order[i] = s_order[j]; s_order[j] = t;
    }
    s_pos = 0;
}

// Render the 128×64 face into the 3× RGB888 buffer and work out what changed since the last frame.
static void render_face(void)
{
    if (!s_img) s_img = heap_caps_malloc(FW * FH * 3, MALLOC_CAP_SPIRAM);
    if (!s_prev) s_prev = heap_caps_malloc(FW * FH * 3, MALLOC_CAP_SPIRAM);
    if (!s_img || !s_prev) return;
    memset(s_img, 2, FW * FH * 3);               // #020202 背景
    if (!s_rcov) s_rcov = heap_caps_malloc(FACE_W * FACE_H, MALLOC_CAP_SPIRAM);
    if (s_rcov && face_render_cov(&s_robot, s_rcov)) {
        for (int row = 0; row < FACE_H; row++) {
            const uint8_t *cr = s_rcov + row * FACE_W;
            for (int x = 0; x < FACE_W; x++) {
                int c = cr[x];
                if (!c) continue;
                uint8_t v = (uint8_t)(2 + 253 * c / FACE_COV_FULL);
                uint8_t *dst = s_img + ((row * SC) * FW + x * SC) * 3;
                for (int dy = 0; dy < SC; dy++) {
                    uint8_t *p = dst + dy * FW * 3;
                    for (int dx = 0; dx < SC; dx++) { p[dx * 3] = p[dx * 3 + 1] = p[dx * 3 + 2] = v; }
                }
            }
        }
    } else {
        uint8_t fb[FACE_FB_SIZE];
        face_render(&s_robot, fb);
        for (int row = 0; row < FACE_H; row++) {
            const uint8_t *page = fb + (row >> 3) * FACE_W;
            for (int x = 0; x < FACE_W; x++) {
                if (!(page[x] & (1u << (row & 7)))) continue;
                uint8_t *dst = s_img + ((row * SC) * FW + x * SC) * 3;
                for (int dy = 0; dy < SC; dy++) {
                    uint8_t *p = dst + dy * FW * 3;
                    for (int dx = 0; dx < SC; dx++) { p[dx * 3] = p[dx * 3 + 1] = p[dx * 3 + 2] = 255; }
                }
            }
        }
    }
    // dirty box: only the changed sub-rectangle of the face is drawn and sent
    int x0 = FW, y0 = FH, x1 = -1, y1 = -1;
    for (int y = 0; y < FH; y++) {
        const uint8_t *row = s_img + y * FW * 3;
        const uint8_t *old = s_prev + y * FW * 3;
        for (int x = 0; x < FW; x++) {
            if (row[x * 3] == old[x * 3]) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    }
    if (x1 < 0) { s_box[0] = s_box[1] = s_box[2] = s_box[3] = 0; return; }
    s_box[0] = (int)(X0 + x0) - 1;
    s_box[1] = (int)(Y0 + y0) - 1;
    s_box[2] = (int)(X0 + x1) + 2;
    s_box[3] = (int)(Y0 + y1) + 2;
    memcpy(s_prev, s_img, FW * FH * 3);
}

static void init(void)
{
    if (s_ready) return;
    face_init(&s_robot, rnd());
    face_set_emotion(&s_robot, FACE_EMO_NEUTRAL);
    shuffle();
    s_next = fig_now() + 10 + (rnd() % 50001) / 1000.0;
    s_ready = true;
    s_ver++;
    render_face();
}

static void next_emo(void)
{
    if (s_pos >= FACE_EMO_COUNT - 1) shuffle();
    face_set_emotion(&s_robot, (face_emotion_t)s_order[s_pos++]);
    s_inserting = true;
    s_next = fig_now() + 8;
    s_ver++;
}

static void step(float dt)
{
    init();
    // 固定步长推进:一帧只补最多 0.25 s,避免掉帧后把动画一次性快进;每次精确推进 1/15 s。
    tickAcc += dt;
    if (tickAcc > 0.25f) tickAcc = 0.25f;
    bool ticked = false;
    while (tickAcc >= TICK_S) {
        face_tick(&s_robot, TICK_S);
        tickAcc -= TICK_S;
        s_ver++;
        ticked = true;
    }
    if (ticked) render_face();
    if (saver) return;                              // 屏保期间锁死表情:一款随机表情完整显示 8 秒
    if (fig_now() < s_next) return;
    if (s_inserting) {
        face_set_emotion(&s_robot, FACE_EMO_NEUTRAL);
        s_inserting = false;
        s_next = fig_now() + 10 + (rnd() % 50001) / 1000.0;
        s_ver++;
        render_face();
    } else next_emo();
}

// 静止层:黑底。机器人盘沿用原味黑底白点阵,不用主题色:figos-lint: allow
static void draw_bg(const fig_xf_t *f, float a)
{
    fig_color_t bg = fig_hex(0x020202);   // figos-lint: allow
    int bx = (int)floorf(FIG_X(f, 0)), by = (int)floorf(FIG_Y(f, 0));
    int bw = (int)ceilf(FIG_W * f->k), bh = (int)ceilf(FIG_H * f->k);
    fig_gfx_fill_rect(bx, by, bw, bh, bg, a);   // figos-lint: allow
}

// 动态层:只把上次算出的脏矩形送出,面板保留其余像素。
static void draw_face(const fig_xf_t *f, float a)
{
    if (s_img) fig_image_draw_rgb888(f, s_img, FW, FH, X0, Y0, a, 7 + (s_ver & 0xffff));
}

static bool face_box(int b[4])
{
    if (s_box[2] <= s_box[0]) return false;
    for (int i = 0; i < 4; i++) b[i] = s_box[i];
    return true;
}

static void end_saver(void)
{
    saver = false;
    fig__screensaver_done();                       // 重置 5 分钟静置计时
    if (s_ready) {                                 // 恢复常规轮播:中性脸 + 新的随机间隔
        face_set_emotion(&s_robot, FACE_EMO_NEUTRAL);
        s_inserting = false;
        s_next = fig_now() + 10 + (rnd() % 50001) / 1000.0;
        s_ver++;
    }
}

static void tap(float x, float y)
{
    (void)x; (void)y;
    if (saver) {                                   // 屏保期间任意点击:回到表盘
        end_saver();
        fig_nav_jump(NULL);
        return;
    }
    init();
    next_emo();
    render_face();
    fig_sfx(FIG_SFX_CLICK);
}

static const fig_screen_t MAIN = { .name = "robot", .app = &ROBOT_APP, .step = step,
                                   .draw = draw_bg, .draw_moving = draw_face, .moving_box = face_box, .tap = tap };

static void on_open(void)
{
    saver = fig__screensaver_take();
    if (saver) {
        init();
        next_emo();                                // 直接随机一款非中性表情
        render_face();
        saverAt = 0;                               // 等 push 过渡结束再开始数 8 秒
        tickAcc = 0;                               // 不继承上次打开残留的累加时间
    }
    if (fig_nav_has(&MAIN)) fig_nav_jump(NULL);
    fig_nav_push(&MAIN, FIG_ENTER_PUSH);
}

static void on_frame(float dt)
{
    (void)dt;
    bool onStack = fig_nav_has(&MAIN);
    bool showing = fig_nav_showing(&MAIN);
    // 过渡期间 fig_nav_showing 返回 false,不能据此判定屏保退出;只有真的不在栈上才结束。
    if (saver && !onStack) {
        end_saver();
    } else if (saver && showing) {
        if (saverAt <= 0) saverAt = fig_now();
        if (fig_now() - saverAt >= SAVER_S) {
            end_saver();
            fig_nav_jump(NULL);                    // 8 秒到,自动跳回时钟主界面
        }
    }
    fig_screen_keep_on(&ROBOT_APP, onStack || saver);   // 前台常亮;息屏时释放表情缓冲
    if (!onStack && s_ready) release();
}

extern const fig_app_icon_t ROBOT_ICON;   // robot_icon.c (res/icons/robot.png)
const fig_app_t ROBOT_APP = { .icon_image = &ROBOT_ICON,
    .id = "robot", .name = "机器人", .icon = FIG_ICON_WATCH, .seed = 0x7CC7E6,
    .on_open = on_open, .on_frame = on_frame };
