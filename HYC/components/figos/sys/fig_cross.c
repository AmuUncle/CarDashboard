// PLAN-040: 导航路口放大图接收与解码。见 include/fig_cross.h 的载荷布局说明。
// 只在帧循环（BLE 文本/bulk 分发处）里调用，不做 IRQ 工作；解码在整包收齐后一次完成（约 1~3 ms），
// 结果放进 PSRAM 的 RGB565 位图（115200 B），旧图在新图解码成功后才释放，失败保留旧图。
// 两段式：type=9 粗图（100×64）解码后 3× 最近邻放大成 300×192 先显示；type=8 全图（300×192）随后替换。
#include "fig_cross.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HOST
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fig_bt.h"
#define CROSS_LOG(fmt, ...) ESP_LOGI("cross", fmt, ##__VA_ARGS__)
#else
int fig_bt_notify(const uint8_t *data, uint16_t len);   // HOST stub in fig_cruise.c
#define CROSS_LOG(fmt, ...) do { (void)0; } while (0)
#endif

#define CROSS_OFF_PAL   8                                  // 8 字节头之后是调色板
#define CROSS_OFF_RLE   40                                 // 8 + 16×2
#define CROSS_PIX_BYTES (FIG_CROSS_W * FIG_CROSS_H * 2)    // 115200 字节 RGB565（输出位图）
#define CROSS_COARSE_PIX_BYTES (FIG_CROSS_COARSE_W * FIG_CROSS_COARSE_H * 2)   // 12800 字节粗图暂存
#define CROSS_CORNER_R  26                                 // 与效果图卡片圆角一致

static uint8_t *s_wire;                                    // PSRAM 收包暂存（FIG_CROSS_MAX_WIRE）
static uint8_t *s_pixels;                                  // PSRAM 解码位图（RGB565）；无图时 NULL
static uint8_t  s_mask[512];                               // 分片位图，parts ≤ 4096
static uint8_t  s_id;
static uint32_t s_total, s_parts;
static uint16_t s_got;
static uint32_t s_version;
static bool     s_ready;

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t *psram_alloc(size_t n)
{
#ifdef HOST
    return (uint8_t *)malloc(n);
#else
    return (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
}

static void send_text(const char *s)
{
    fig_bt_notify((const uint8_t *)s, (uint16_t)strlen(s));
}

static void ack_frame(int type, int id)
{
    char b[16];
    snprintf(b, sizeof b, "K,%d,%d", type, id);
    send_text(b);
}

static void fail(int type, int id, const char *reason)
{
    CROSS_LOG("fail type=%d id=%d reason=%s", type, id, reason);
    char b[24];
    snprintf(b, sizeof b, "XERR,%s", reason);
    send_text(b);
    ack_frame(type, id);
}

// ---- PackBits 流式解码：不额外开展开缓冲，按需吐字节 ----

typedef struct {
    const uint8_t *p, *end;
    int      lit;       // 剩余字面字节
    int      rep;       // 剩余重复字节（不含已经返回的那一个）
    uint8_t  val;
} rle_t;

/// 下一个展开字节；-1 数据耗尽，-2 数据截断。
static int rle_next(rle_t *r)
{
    if (r->rep > 0) { r->rep--; return r->val; }
    if (r->lit > 0) {
        if (r->p >= r->end) return -2;
        r->lit--;
        return *r->p++;
    }
    if (r->p >= r->end) return -1;
    uint8_t c = *r->p++;
    if (c < 0x80) {                                     // 字面：c+1 个字节
        r->lit = c + 1;
        if (r->p >= r->end) return -2;
        r->lit--;
        return *r->p++;
    }
    if (r->p >= r->end) return -2;                      // 重复：1 字节重复 (c-0x80+2) 次
    r->val = *r->p++;
    r->rep = (int)(c - 0x80) + 1;
    return r->val;
}

/// 解码时把四角按半径 CROSS_CORNER_R 刷黑（0x0000），页面底色黑 → 视觉上是圆角卡片。
static void mask_corners(uint8_t *px)
{
    const int R = CROSS_CORNER_R;
    for (int y = 0; y < FIG_CROSS_H; y++) {
        int dy;
        if (y < R) dy = R - 1 - y;
        else if (y >= FIG_CROSS_H - R) dy = y - (FIG_CROSS_H - R);
        else continue;
        float d = (float)dy + 0.5f;                     // 像素中心到圆角圆心行的垂距
        float v = (float)R * (float)R - d * d;
        int inset = R - (int)sqrtf(v > 0.0f ? v : 0.0f);
        if (inset <= 0) continue;
        if (inset > FIG_CROSS_W / 2) inset = FIG_CROSS_W / 2;
        uint8_t *row = px + (size_t)y * FIG_CROSS_W * 2;
        for (int x = 0; x < inset; x++) {
            row[x * 2] = 0; row[x * 2 + 1] = 0;
            int rx = FIG_CROSS_W - 1 - x;
            row[rx * 2] = 0; row[rx * 2 + 1] = 0;
        }
    }
}

/// 把 w×h 的 4bpp+RLE 载荷解成 RGB565 位图（小端，行优先）。不刷圆角（由调用方决定）。
static bool decode_into(uint8_t *dst, const uint8_t *wire, uint32_t total, int w, int h)
{
    if (total < CROSS_OFF_RLE + 2) return false;
    if (rd16(wire) != (uint16_t)w || rd16(wire + 2) != (uint16_t)h) return false;
    if (wire[4] != 4 || wire[5] != 1) return false;
    uint16_t pal[16];
    for (int i = 0; i < 16; i++) pal[i] = rd16(wire + CROSS_OFF_PAL + (size_t)i * 2);
    rle_t r = { wire + CROSS_OFF_RLE, wire + total, 0, 0, 0 };
    uint8_t *out = dst;
    const int packed = w * h / 2;
    for (int i = 0; i < packed; i++) {
        int b = rle_next(&r);
        if (b < 0) return false;
        uint16_t p0 = pal[(b >> 4) & 0x0F];
        uint16_t p1 = pal[b & 0x0F];
        out[0] = (uint8_t)(p0 & 0xFF); out[1] = (uint8_t)(p0 >> 8);
        out[2] = (uint8_t)(p1 & 0xFF); out[3] = (uint8_t)(p1 >> 8);
        out += 4;
    }
    return true;
}

/// 粗图 100×64 → 300×192 最近邻放大（3×3）。约 0.5~1 ms。
static void upscale_coarse(const uint8_t *src, uint8_t *dst)
{
    const int s = FIG_CROSS_COARSE_SCALE;
    for (int y = 0; y < FIG_CROSS_H; y++) {
        const uint8_t *srow = src + (size_t)(y / s) * FIG_CROSS_COARSE_W * 2;
        uint8_t *drow = dst + (size_t)y * FIG_CROSS_W * 2;
        for (int sx = 0; sx < FIG_CROSS_COARSE_W; sx++) {
            const uint8_t *sp = srow + (size_t)sx * 2;
            uint8_t lo = sp[0], hi = sp[1];
            uint8_t *dp = drow + (size_t)sx * s * 2;
            for (int k = 0; k < s; k++) {
                dp[0] = lo; dp[1] = hi;
                dp += 2;
            }
        }
    }
}

/// 用新解码的位图替换当前图（旧图此时才释放），版本号加一。
static void adopt(uint8_t *dst)
{
    if (s_pixels) free(s_pixels);
    s_pixels = dst;
    s_ready = true;
    s_version++;
}

bool fig__cross_feed(const uint8_t *data, uint16_t len)
{
    if (!data || len < 15 || data[0] != 'M') return false;
    const int type = data[1];
    const bool coarse = (type == FIG_CROSS_BULK_COARSE_TYPE);
    if (type != FIG_CROSS_BULK_TYPE && !coarse) return false;
    const uint32_t max_wire = coarse ? FIG_CROSS_COARSE_MAX_WIRE : FIG_CROSS_MAX_WIRE;
    int id = data[2];
    uint16_t parts = rd16(data + 3), seq = rd16(data + 5);
    uint32_t total = rd32(data + 7), off = rd32(data + 11);
    uint16_t chunk = (uint16_t)(len - 15);
    if (total < CROSS_OFF_RLE + 2 || total > max_wire || parts == 0 || parts > 4096 || seq >= parts) {
        fail(type, id, "size");
        return true;
    }
    if (off > total || chunk > total - off) { fail(type, id, "size"); return true; }
    if (!s_wire) {
        s_wire = psram_alloc(FIG_CROSS_MAX_WIRE);
        if (!s_wire) { fail(type, id, "alloc"); return true; }
    }
    if (s_id != (uint8_t)id || s_total != total || s_parts != parts) {
        memset(s_wire, 0, FIG_CROSS_MAX_WIRE);          // 新一次传输：旧分片和位图全部作废
        memset(s_mask, 0, sizeof s_mask);
        s_id = (uint8_t)id; s_total = total; s_parts = parts; s_got = 0;
    }
    uint8_t bit = (uint8_t)(1u << (seq & 7));
    uint8_t *word = s_mask + (seq >> 3);
    if (*word & bit) return true;                       // 重复分片
    memcpy(s_wire + off, data + 15, chunk);
    *word |= bit;
    s_got++;
    if (s_got < parts) return true;

    s_id = 0; s_total = 0; s_parts = 0; s_got = 0;
    if (coarse) {
        // 粗图：先解到 100×64 暂存 → 放大到 300×192 → 刷圆角 → 直接替换（细图随后覆盖）
        uint8_t *small = psram_alloc(CROSS_COARSE_PIX_BYTES);
        if (!small) { fail(type, id, "alloc"); return true; }
        if (!decode_into(small, s_wire, total, FIG_CROSS_COARSE_W, FIG_CROSS_COARSE_H)) {
            free(small);
            fail(type, id, "decode");
            return true;
        }
        uint8_t *dst = psram_alloc(CROSS_PIX_BYTES);
        if (!dst) { free(small); fail(type, id, "alloc"); return true; }
        upscale_coarse(small, dst);
        free(small);
        mask_corners(dst);
        adopt(dst);
    } else {
        uint8_t *dst = psram_alloc(CROSS_PIX_BYTES);
        if (!dst) { fail(type, id, "alloc"); return true; }
        if (!decode_into(dst, s_wire, total, FIG_CROSS_W, FIG_CROSS_H)) {
            free(dst);
            fail(type, id, "decode");
            return true;
        }
        mask_corners(dst);
        adopt(dst);
    }
    CROSS_LOG("rx type=%d id=%d %u bytes -> v%u", type, id, (unsigned)total, (unsigned)s_version);
    ack_frame(type, id);
    return true;
}

const uint8_t *fig_cross_pixels(void)
{
    return s_ready ? s_pixels : NULL;
}

uint32_t fig_cross_version(void)
{
    return s_version;
}

void fig__cross_clear(void)
{
    if (s_pixels) { free(s_pixels); s_pixels = NULL; }
    s_ready = false;
    s_id = 0; s_total = 0; s_parts = 0; s_got = 0;
    s_version++;                                        // 让 HUD 静止层哈希失效、切回普通样式
}
