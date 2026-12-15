// PLAN-084 host shim: compile voice_ui.h with mock deps, render 灵动岛 animation frames.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>

static uint16_t gBuffer[466 * 466];
static uint32_t gNowMs = 0;
static int gDrawCalls = 0;

// ---- mock gfx (only methods voice_ui.h touches) ----
struct MockGfx {
    void fillRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
        for (int yy = y; yy < y + h; ++yy) for (int xx = x; xx < x + w; ++xx)
            if (xx >= 0 && xx < 466 && yy >= 0 && yy < 466) gBuffer[yy * 466 + xx] = c;
    }
    void drawRoundRect(int x, int y, int w, int h, int r, uint16_t c) {
        for (int xx = x; xx < x + w; ++xx) { gBuffer[y * 466 + xx] = c; gBuffer[(y + h - 1) * 466 + xx] = c; }
        for (int yy = y; yy < y + h; ++yy) { gBuffer[yy * 466 + x] = c; gBuffer[yy * 466 + x + w - 1] = c; }
    }
    void fillRect(int x, int y, int w, int h, uint16_t c) { fillRoundRect(x, y, w, h, 0, c); }
} mockGfx;
static MockGfx *gfx = &mockGfx;

uint32_t millis() { return gNowMs; }
#define LCD_WIDTH 466
#define RGB565(r, g, b) ((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))

// ---- mock cn font/text ----
struct CnFont { int ascent; int line; };
static CnFont cn24 = { 23, 29 };
static void cnTextVisualCenter(const CnFont &, const char *, int cx, int cy, uint16_t color, float, int = 0) {
    int x0 = cx - 40, x1 = cx + 40;
    for (int yy = cy - 8; yy <= cy + 8; ++yy)
        for (int xx = x0; xx <= x1; ++xx)
            if (xx >= 0 && xx < 466 && yy >= 0 && yy < 466) gBuffer[yy * 466 + xx] = color;
}

// ---- mock globals voice_ui.h expects from DeviceContext / Log ----
struct String {
    std::string s;
    String() {}
    String(const char *p) : s(p) {}
    String(float, int) {}
    String(int) {}
    String operator+(const String &o) const { String r; r.s = s + o.s; return r; }
    String &operator+=(const String &o) { s += o.s; return *this; }
};
static inline String operator+(const char *a, const String &b) { String r; r.s = std::string(a) + b.s; return r; }
struct Preferences {
    bool begin(const char *, bool) { return false; }
    float getFloat(const char *, float d) { return d; }
    int getInt(const char *, int d) { return d; }
    void end() {}
};
static bool needFlush = false;
static String pendingVoiceAck;
static bool cruiseOn = false, inNav = false;
static int dialStyle = 0;
inline void cruiseStart() {}
inline void cruiseStartRequest() {}
inline void cruiseExit() {}
inline void dialCycle() {}
#define LOGI(...) ((void)0)
#define LOGE(...) ((void)0)

// ---- mock word table (Chinese chars not rendered in shim) ----
#include "voice_words.h"
const vp_word_t g_vp_words[VP_WORD_COUNT] = {
    [VP_ID_WAKE] = { VP_ID_WAKE, "WAKE", "", 0xA78BFA },
    [VP_ID_LIGHT_ON] = { VP_ID_LIGHT_ON, "LIGHT ON", "", 0x22D3EE },
    [1] = { 1, "CMD", "", 0x22D3EE },
    [2] = { 2, "CMD", "", 0x60A5FA },
    [3] = { 3, "CMD", "", 0xFBBF24 },
    [4] = { 4, "CMD", "", 0x4ADE80 },
    [5] = { 5, "CMD", "", 0xFB7185 },
    [6] = { 6, "CMD", "", 0xEF4444 },
    [7] = { 7, "CMD", "", 0x94A3B8 },
    [8] = { 8, "CMD", "", 0x2DD4BF },
    [9] = { 9, "CMD", "", 0xF472B6 },
    [10] = { 10, "CMD", "", 0xFDBA74 },
};

#include "voice_ui.h"

static void writePPM(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n466 466\n255\n");
    for (int i = 0; i < 466 * 466; ++i) {
        uint16_t c = gBuffer[i];
        unsigned char r = ((c >> 11) & 31) * 255 / 31;
        unsigned char g = ((c >> 5) & 63) * 255 / 63;
        unsigned char b = (c & 31) * 255 / 31;
        fwrite(&r, 1, 1, f); fwrite(&g, 1, 1, f); fwrite(&b, 1, 1, f);
    }
    fclose(f);
}

// Simulate the real loop: advance time in small steps so dismissAt persists across
// frames and the state machine (intro/hold/shrink/listen/outro) actually transitions.
static uint32_t s_curMs = 0;
static void seed(uint32_t t, int id) {
    s_curMs = t;
    gNowMs = t;
    voiceCmd.resultId = id;
    voiceCmd.shownAt = t;
    voiceCmd.dismissAt = 0;
}
static void advanceTo(uint32_t target) {
    while (s_curMs < target) {
        s_curMs += 10;
        if (s_curMs > target) s_curMs = target;
        gNowMs = s_curMs;
        voiceUiTick();
    }
}
static void shot(const char *outDir, const char *name) {
    memset(gBuffer, 0, sizeof(gBuffer));
    drawVoiceCapsule();
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", outDir, name);
    writePPM(path);
}

int main(int argc, char **argv) {
    const char *outDir = argc > 1 ? argv[1] : ".";
    voiceUiInit();   // create the queue, otherwise voiceUiTick early-returns
    // ---- 唤醒(id=0)：弹出 → 满弹窗 3s → 收窄为聆听条 → 常驻至 6s → 收起 ----
    seed(0, 0);
    shot(outDir, "wake_intro_000");
    advanceTo(130);  shot(outDir, "wake_intro_130");
    advanceTo(2900); shot(outDir, "wake_full_2900");
    advanceTo(3100); shot(outDir, "wake_shrink_3100");
    advanceTo(3220); shot(outDir, "wake_shrink_3220");
    advanceTo(4500); shot(outDir, "wake_listen_4500");
    advanceTo(5900); shot(outDir, "wake_listen_5900");
    advanceTo(6100); shot(outDir, "wake_outro_6100");   // 6s 超时后进入收起
    advanceTo(6180); shot(outDir, "wake_outro_6180");
    advanceTo(6230); shot(outDir, "wake_gone_6230");    // 收起完毕，应为空

    // ---- 指令(id=8 巡航)：弹出 → 满弹窗 3s → 收起（无聆听态）----
    seed(0, 8);
    advanceTo(1000); shot(outDir, "cmd_full_1000");
    advanceTo(3100); shot(outDir, "cmd_outro_3100");
    advanceTo(3180); shot(outDir, "cmd_outro_3180");
    advanceTo(3230); shot(outDir, "cmd_gone_3230");
    printf("rendered 13 frames; drawCalls=%d\n", gDrawCalls);
    return 0;
}
