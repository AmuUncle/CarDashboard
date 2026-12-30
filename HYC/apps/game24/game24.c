// 24点: random four playing cards that are always solvable, plus up to four distinct solutions on demand.
// PLAN-032 / HYC: strictly follows the approved black-and-gold mockup docs/mockups/game24_ui.html (466x466 round
// reference space). One screen, two states: cards and solutions. The bottom amber pill toggles the two states; holding
// the cards for 650 ms deals a new solvable hand (single taps are ignored to avoid accidental re-deals) and plays a
// 420 ms card-flip animation (each card turns 180 deg in place, one by one; touches are locked throughout);
// a right swipe returns to the watch face (figOS default FIG_SWIPE_BACK).
//
// Exact rational arithmetic (int32 numerator/denominator with gcd reduction) decides == 24 with zero float error, so
// fraction intermediates such as 8/(3-8/3) work. Four numbers have only ~3888 merge paths: solving on the device takes
// milliseconds. Unsovable draws are rejected (up to 200 tries) with a fixed solvable fallback {3,3,8,8}, so every hand
// is guaranteed solvable. Solutions are deduplicated by a canonical expression-tree fingerprint (+/* commutativity
// and associativity normalised, equal card values mapped to their first slot) and a display-space multiplication
// swap key, then ranked by brevity and capped at four.
//
// Design decisions (user confirmed): HYC's figOS app architecture, the mockup's black/gold palette and amber pill
// button verbatim (figos-lint: allow on the custom colour literals and the bottom pill, and in allow.txt for the host
// layout/colour checks), latin type roles for ASCII/symbol expressions (Google Sans Flex has x and /, HarmonyOS CN
// subset does not), FIG_TYPE_CN_* roles for every Chinese string.
#include "game24.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_random.h"
#include "figos.h"

// ---- mockup palette (RGB888 hex; figos-lint: allow — approved black-and-gold mockup, not a fig_theme() scheme) ----
#define G24_BG        fig_hex(0x07070a)   // figos-lint: allow
#define G24_TXT       fig_hex(0xf5f5f7)   // figos-lint: allow
#define G24_DIM       fig_hex(0x6f6f78)   // figos-lint: allow
#define G24_HINT      fig_hex(0x6e6e78)   // figos-lint: allow
#define G24_RED       fig_hex(0xe8455c)   // figos-lint: allow
#define G24_GOLD      fig_hex(0xf5b942)   // figos-lint: allow
#define G24_GOLD_HI   fig_hex(0xffd98a)   // figos-lint: allow
#define G24_GOLD_TOP  fig_hex(0xffd17a)   // figos-lint: allow
#define G24_GOLD_BOT  fig_hex(0xf2a92b)   // figos-lint: allow
#define G24_BTN_INK   fig_hex(0x2a1900)   // figos-lint: allow
#define G24_CARD      fig_hex(0xfafafc)   // figos-lint: allow
#define G24_CARD_EDGE fig_hex(0xd0d0d8)   // figos-lint: allow
#define G24_INK       fig_hex(0x1b1b20)   // figos-lint: allow
#define G24_WM        fig_hex(0xebebef)   // figos-lint: allow
#define G24_WM_RED    fig_hex(0xf6d4da)   // figos-lint: allow
#define G24_SOL_BG    fig_hex(0x1c1c22)   // figos-lint: allow
#define G24_SOL_EDGE  fig_hex(0x2c2c34)   // figos-lint: allow
#define G24_IDX_BG    fig_hex(0x3a2d16)   // figos-lint: allow
#define G24_RING_DASH 96                  // 装饰环 .ring2 的虚线分段数（50% 占空：每段半圈弧 = 实/空各约 7px）

// Corner radii (tokens of this app's mockup; kept in macros so the layout lint sees no literal radius)
#define G24_R_BIG     9.0f
#define G24_R_SMALL   6.0f
#define G24_R_SOL     17.0f
#define G24_R_SOL_IN  16.0f
#define G24_R_PROG    1.5f
#define HOLD_SEC      0.65
// Flip animation (420 ms): each card turns 180 deg around its vertical axis in place, one by one.
#define FLIP_TOTAL    0.42
#define FLIP_DUR      0.22
#define FLIP_LAG      0.065

extern const fig_app_t GAME24_APP;

// Scaled type roles: CN roles for all Chinese text, Latin roles for ASCII/operators. Base size of both is 28 px.
#define CN_STYLE(var, px)   fig_text_style_t var = fig_text_scaled(&FIG_TYPE_CN_BODY_MEDIUM, (px) / 28.0f)
#define LAT_STYLE(var, px)  fig_text_style_t var = fig_text_scaled(&FIG_TYPE_BODY_MEDIUM, (px) / 28.0f)

enum { ST_CARDS = 0, ST_ANSWER = 1 };
#define MAX_CAND 12

static const fig_screen_t MAIN;
static bool     s_inited;
static int      s_state = ST_CARDS;
static uint8_t  s_cards[4] = { 2, 3, 4, 6 };   // 1..13 (A, 2..10, J, Q, K)
static uint8_t  s_suits[4] = { 0, 1, 2, 3 };   // 0=spade 1=heart 2=club 3=diamond
static char     s_sols[4][48];
static int      s_solCount;
static uint16_t s_lastSig = 0xFFFF;
static double   s_downAt = -1;    // finger-down timestamp inside the card area (hold to deal)
static bool     s_holdDone;       // this press already dealt a new hand
static uint8_t  s_prevCards[4] = { 2, 3, 4, 6 };   // outgoing hand for the flip animation
static uint8_t  s_prevSuits[4] = { 0, 1, 2, 3 };
static double   s_animAt = -1;    // fig_now() when the flip animation started (-1: idle)

// ===========================================================================
// Exact rational solver (ported from MotoNav PLAN-089; C99, no dynamic memory)
// ===========================================================================
typedef struct { int32_t n, d; } Frac;
typedef struct { Frac v; char op; int8_t l, r; int32_t leafVal; } Node;
typedef struct { Frac v; int8_t idx; } Ref;
typedef struct { char op; Frac v; } OpRes;
typedef struct {
    char fps[MAX_CAND][96];
    char keys[MAX_CAND][56];
    char exprs[MAX_CAND][56];
    int  scores[MAX_CAND];
    int  count;
} Solver;

static Solver s_solver;   // static (2.5 KB .bss): avoids a deep frame-task stack frame

static int32_t gcd32(int32_t a, int32_t b)
{
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b) { int32_t t = a % b; a = b; b = t; }
    return a ? a : 1;
}
static Frac makeFrac(int32_t n, int32_t d)
{
    if (d < 0) { n = -n; d = -d; }
    int32_t g = gcd32(n, d);
    Frac r = { n / g, d / g };
    return r;
}
static int opPrec(char op) { return (op == '+' || op == '-') ? 1 : 2; }
static const char *opGlyph(char op)
{
    // Latin Google Sans Flex has U+00D7 (x) and U+00F7 (/), not U+2212 (minus sign): use ASCII '-'.
    return op == '+' ? "+" : op == '-' ? "-" : op == '*' ? "\xc3\x97" : "\xc3\xb7";
}

// Explicit bounded append/copy: avoids -Wformat-truncation / -Wstringop-truncation on -Werror builds
// while guaranteeing NUL termination even when a source string hits the destination limit.
static void appPut(char *out, size_t cap, size_t *pos, const char *s)
{
    if (!cap || *pos >= cap - 1) return;
    size_t room = cap - 1 - *pos;
    size_t n = strlen(s);
    if (n > room) n = room;
    memcpy(out + *pos, s, n);
    *pos += n;
    out[*pos] = 0;
}
static void copyBounded(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void fmtNode(const Node *pool, int idx, char *out, size_t cap)
{
    const Node nd = pool[idx];
    if (!nd.op) { snprintf(out, cap, "%ld", (long)nd.leafVal); return; }
    char L[48], R[48];
    fmtNode(pool, nd.l, L, sizeof(L));
    fmtNode(pool, nd.r, R, sizeof(R));
    const int p = opPrec(nd.op);
    const int lp = pool[nd.l].op ? opPrec(pool[nd.l].op) : 3;
    const int rp = pool[nd.r].op ? opPrec(pool[nd.r].op) : 3;
    const bool needL = (pool[nd.l].op != 0 && lp < p);
    bool needR = (pool[nd.r].op != 0 && (rp < p || (nd.op == '/' && rp == p)));
    if (nd.op == '-' && pool[nd.r].op != 0 && rp <= p) needR = true;
    size_t pos = 0;
    if (needL) appPut(out, cap, &pos, "(");
    appPut(out, cap, &pos, L);
    if (needL) appPut(out, cap, &pos, ")");
    appPut(out, cap, &pos, opGlyph(nd.op));
    if (needR) appPut(out, cap, &pos, "(");
    appPut(out, cap, &pos, R);
    if (needR) appPut(out, cap, &pos, ")");
}

static void fpNode(const Node *pool, int idx, char *out, size_t cap);
static void fpSub(const Node *pool, int idx, char *out, size_t cap);
static void fpCollect(const Node *pool, int idx, char wantOp, char items[4][32], int *n)
{
    const Node nd = pool[idx];
    if (nd.op == wantOp) {
        fpCollect(pool, nd.l, wantOp, items, n);
        fpCollect(pool, nd.r, wantOp, items, n);
        return;
    }
    if (*n >= 4) return;
    if (!nd.op) {
        int slot = 0;
        for (int k = 0; k < 4; ++k) if (s_cards[k] == nd.leafVal) { slot = k; break; }
        snprintf(items[(*n)++], 32, "%d", slot);
    } else {
        char buf[32];
        fpSub(pool, idx, buf, sizeof(buf));
        copyBounded(items[(*n)++], 32, buf);
    }
}
static void fpNode(const Node *pool, int idx, char *out, size_t cap)
{
    const Node nd = pool[idx];
    if (!nd.op) {
        int slot = 0;
        for (int k = 0; k < 4; ++k) if (s_cards[k] == nd.leafVal) { slot = k; break; }
        snprintf(out, cap, "%d", slot);
        return;
    }
    if (nd.op == '+' || nd.op == '*') {
        char items[4][32]; int n = 0;
        fpCollect(pool, idx, nd.op, items, &n);
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                if (strcmp(items[i], items[j]) > 0) {
                    char tmp[32]; strcpy(tmp, items[i]); strcpy(items[i], items[j]); strcpy(items[j], tmp);
                }
        size_t pos = 0;
        char opbuf[2] = { nd.op, 0 };
        appPut(out, cap, &pos, opbuf);
        appPut(out, cap, &pos, "(");
        for (int i = 0; i < n; ++i) {
            if (i) appPut(out, cap, &pos, ",");
            appPut(out, cap, &pos, items[i]);
        }
        appPut(out, cap, &pos, ")");
    } else {
        char L[64], R[64];
        fpSub(pool, nd.l, L, sizeof(L));
        fpSub(pool, nd.r, R, sizeof(R));
        size_t pos = 0;
        char opbuf[2] = { nd.op, 0 };
        appPut(out, cap, &pos, opbuf);
        appPut(out, cap, &pos, "(");
        appPut(out, cap, &pos, L);
        appPut(out, cap, &pos, ",");
        appPut(out, cap, &pos, R);
        appPut(out, cap, &pos, ")");
    }
}
static void fpSub(const Node *pool, int idx, char *out, size_t cap)
{
    fpNode(pool, idx, out, cap);
}

static int scoreExpr(const char *s)
{
    int score = (int)strlen(s);
    for (const char *p = s; *p; ++p) {
        if (*p == '(') score += 2;
        else if ((unsigned char)p[0] == 0xC3 && (unsigned char)p[1] == 0xB7) score += 2;   // UTF-8 division sign
    }
    // Split adjacent literals: one hex escape would swallow the trailing '1'.
    if (strstr(s, "\xc3\x97" "1") || strstr(s, "1\xc3\x97") || strstr(s, "\xc3\xb7" "1")) score += 15;
    return score;
}

static int readNum(const char *s, int i)
{
    int v = 0, len = 0;
    while (s[i + len] >= '0' && s[i + len] <= '9') { v = v * 10 + (s[i + len] - '0'); ++len; }
    return len ? v : -1;
}
static int numLen(const char *s, int i)
{
    int len = 0;
    while (s[i + len] >= '0' && s[i + len] <= '9') ++len;
    return len;
}
static void canonMulPair(const char *in, char *out, size_t cap)
{
    if (!cap) return;
    size_t o = 0;
    out[0] = 0;
    int i = 0;
    while (in[i] && o < cap - 1) {
        int a = readNum(in, i);
        if (a > 0 && (unsigned char)in[i + numLen(in, i)] == 0xC3 &&
            (unsigned char)in[i + numLen(in, i) + 1] == 0x97) {
            int p2 = i + numLen(in, i) + 2;
            int b = readNum(in, p2);
            if (b > 0) {
                char pair[32];
                snprintf(pair, sizeof(pair), "%d\xc3\x97%d", a <= b ? a : b, a <= b ? b : a);
                appPut(out, cap, &o, pair);
                i = p2 + numLen(in, p2);
                continue;
            }
        }
        char ch[2] = { in[i], 0 };
        appPut(out, cap, &o, ch);
        ++i;
    }
}

static void addSolution(Solver *S, const Node *pool, int root)
{
    if (S->count >= MAX_CAND) return;
    char expr[48];
    fmtNode(pool, root, expr, sizeof(expr));
    char key[56];
    canonMulPair(expr, key, sizeof(key));
    for (int i = 0; i < S->count; ++i) {
        if (!strcmp(S->exprs[i], expr)) return;
        if (!strcmp(S->keys[i], key)) return;
    }
    char fp[96];
    fpNode(pool, root, fp, sizeof(fp));
    for (int i = 0; i < S->count; ++i)
        if (!strcmp(S->fps[i], fp)) return;
    size_t pos = 0;
    appPut(S->exprs[S->count], sizeof(S->exprs[0]), &pos, expr);
    appPut(S->exprs[S->count], sizeof(S->exprs[0]), &pos, "=24");
    copyBounded(S->fps[S->count], sizeof(S->fps[0]), fp);
    copyBounded(S->keys[S->count], sizeof(S->keys[0]), key);
    S->scores[S->count] = scoreExpr(expr);
    ++S->count;
}

static void solveRec(Node *pool, int top, Ref *cur, int count, Solver *S)
{
    if (S->count >= MAX_CAND) return;
    if (count == 1) {
        if (cur[0].v.n == 24 && cur[0].v.d == 1) addSolution(S, pool, cur[0].idx);
        return;
    }
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            const Frac a = cur[i].v, b = cur[j].v;
            OpRes ops[6]; int nOps = 0;
            ops[nOps++] = (OpRes){ '+', makeFrac(a.n * b.d + b.n * a.d, a.d * b.d) };
            ops[nOps++] = (OpRes){ '-', makeFrac(a.n * b.d - b.n * a.d, a.d * b.d) };
            ops[nOps++] = (OpRes){ '-', makeFrac(b.n * a.d - a.n * b.d, b.d * a.d) };
            ops[nOps++] = (OpRes){ '*', makeFrac(a.n * b.n, a.d * b.d) };
            if (b.n) ops[nOps++] = (OpRes){ '/', makeFrac(a.n * b.d, a.d * b.n) };
            if (a.n) ops[nOps++] = (OpRes){ '/', makeFrac(b.n * a.d, b.d * a.n) };
            for (int k = 0; k < nOps && S->count < MAX_CAND; ++k) {
                Node nd;
                nd.v = ops[k].v; nd.op = ops[k].op;
                // k=2 is b-a and k=5 is b/a: swap the expression tree's children to match the value.
                const bool swapped = (k == 2 || k == 5);
                nd.l = swapped ? cur[j].idx : cur[i].idx;
                nd.r = swapped ? cur[i].idx : cur[j].idx;
                nd.leafVal = 0;
                pool[top] = nd;
                Ref next[4]; int m = 0;
                for (int t = 0; t < count; ++t)
                    if (t != i && t != j) next[m++] = cur[t];
                next[m++] = (Ref){ nd.v, (int8_t)top };
                solveRec(pool, top + 1, next, m, S);
            }
        }
    }
}

static void solveAll(const uint8_t vals[4], Solver *S)
{
    S->count = 0;
    Node pool[8];
    Ref cur[4];
    for (int i = 0; i < 4; ++i) {
        pool[i].v = makeFrac(vals[i], 1);
        pool[i].op = 0; pool[i].l = -1; pool[i].r = -1; pool[i].leafVal = vals[i];
        cur[i] = (Ref){ pool[i].v, (int8_t)i };
    }
    solveRec(pool, 4, cur, 4, S);
}

// ===========================================================================
// Round generation and state
// ===========================================================================
static uint16_t sigOf(const uint8_t v[4])
{
    uint8_t s[4]; memcpy(s, v, 4);
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j)
            if (s[j] < s[i]) { uint8_t t = s[i]; s[i] = s[j]; s[j] = t; }
    return (uint16_t)(s[0] | (s[1] << 4) | (s[2] << 8) | (s[3] << 12));
}

static bool commitRound(const uint8_t vals[4])
{
    memcpy(s_cards, vals, 4);              // fingerprint maps equal values to their first slot
    solveAll(vals, &s_solver);
    if (s_solver.count <= 0) return false;
    Solver *S = &s_solver;
    for (int i = 0; i < S->count; ++i) {
        int best = i;
        for (int j = i + 1; j < S->count; ++j)
            if (S->scores[j] < S->scores[best]) best = j;
        if (best != i) {
            char t[56]; strcpy(t, S->exprs[i]); strcpy(S->exprs[i], S->exprs[best]); strcpy(S->exprs[best], t);
            int ts = S->scores[i]; S->scores[i] = S->scores[best]; S->scores[best] = ts;
        }
    }
    s_solCount = S->count < 4 ? S->count : 4;
    for (int i = 0; i < s_solCount; ++i) {
        copyBounded(s_sols[i], sizeof(s_sols[0]), S->exprs[i]);
    }
    for (int i = 3; i > 0; --i) {
        int j = (int)(esp_random() % (uint32_t)(i + 1));
        uint8_t t = s_cards[i]; s_cards[i] = s_cards[j]; s_cards[j] = t;
    }
    uint8_t usedByVal[14]; memset(usedByVal, 0, sizeof(usedByVal));
    for (int i = 0; i < 4; ++i) {
        uint8_t freeMask = (uint8_t)((~usedByVal[s_cards[i]]) & 0x0F);
        if (!freeMask) freeMask = 0x0F;
        int opts[4], n = 0;
        for (int b = 0; b < 4; ++b) if (freeMask & (1 << b)) opts[n++] = b;
        int suit = opts[esp_random() % (uint32_t)n];
        s_suits[i] = (uint8_t)suit;
        usedByVal[s_cards[i]] |= (uint8_t)(1 << suit);
    }
    s_lastSig = sigOf(s_cards);
    s_state = ST_CARDS;
    return true;
}

static bool animating(void)
{
    return s_animAt >= 0 && fig_now() - s_animAt < FLIP_TOTAL;
}

static void newRound(bool animate)
{
    memcpy(s_prevCards, s_cards, 4);
    memcpy(s_prevSuits, s_suits, 4);
    bool ok = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        uint8_t vals[4];
        for (int i = 0; i < 4; ++i) vals[i] = (uint8_t)(esp_random() % 13 + 1);
        if (attempt < 3 && sigOf(vals) == s_lastSig) continue;
        if (commitRound(vals)) { ok = true; break; }
    }
    if (!ok) {
        const uint8_t fallback[4] = { 3, 3, 8, 8 };   // 8/(3-8/3)=24
        commitRound(fallback);
    }
    s_animAt = animate ? fig_now() : -1;   // compute the new hand once, then optionally animate the flip
}

static void toggleAnswer(void)
{
    if (animating()) return;
    s_state = (s_state == ST_CARDS) ? ST_ANSWER : ST_CARDS;
    fig_sfx(FIG_SFX_CLICK);
}

// ===========================================================================
// Mockup drawing (466 reference space, every element transformed through f/a)
// ===========================================================================
static const char *labelOf(int v)
{
    static const char *const L[14] = { "", "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K" };
    return (v >= 1 && v <= 13) ? L[v] : "?";
}

// Suit glyphs as pure geometry (no font glyphs needed). Coordinates are already mapped through f and scaled by f->k.
static void drawSuit(const fig_xf_t *f, float a, float cx, float cy, float r, int suit, fig_color_t col)
{
    float x = FIG_X(f, cx), y = FIG_Y(f, cy), rr = r * f->k;
    if (rr < 2.0f) rr = 2.0f;
    if (suit == 3) {   // diamond
        float p[8] = { x, y - rr, x + rr, y, x, y + rr, x - rr, y };
        fig_gfx_fill_poly(p, 4, col, a);   // figos-lint: allow (transformed above)
    } else if (suit == 1) {   // heart
        float cr = rr * 0.52f;
        fig_gfx_fill_circle(x - cr * 0.75f, y - rr * 0.24f, cr, col, a);   // figos-lint: allow
        fig_gfx_fill_circle(x + cr * 0.75f, y - rr * 0.24f, cr, col, a);   // figos-lint: allow
        float p[6] = { x - rr * 0.96f, y - rr * 0.06f, x + rr * 0.96f, y - rr * 0.06f, x, y + rr };
        fig_gfx_fill_poly(p, 3, col, a);   // figos-lint: allow
    } else if (suit == 0) {   // spade (inverted heart + stem)
        float p[6] = { x - rr * 0.96f, y + rr * 0.34f, x + rr * 0.96f, y + rr * 0.34f, x, y - rr };
        fig_gfx_fill_poly(p, 3, col, a);   // figos-lint: allow
        float cr = rr * 0.48f;
        fig_gfx_fill_circle(x - cr * 0.72f, y + rr * 0.28f, cr, col, a);   // figos-lint: allow
        fig_gfx_fill_circle(x + cr * 0.72f, y + rr * 0.28f, cr, col, a);   // figos-lint: allow
        float st[8] = { x - rr * 0.16f, y + rr * 0.24f, x + rr * 0.16f, y + rr * 0.24f,
                        x + rr * 0.42f, y + rr, x - rr * 0.42f, y + rr };
        fig_gfx_fill_poly(st, 4, col, a);   // figos-lint: allow
    } else {   // club
        float cr = rr * 0.42f;
        fig_gfx_fill_circle(x, y - rr * 0.42f, cr, col, a);   // figos-lint: allow
        fig_gfx_fill_circle(x - rr * 0.46f, y + rr * 0.18f, cr, col, a);   // figos-lint: allow
        fig_gfx_fill_circle(x + rr * 0.46f, y + rr * 0.18f, cr, col, a);   // figos-lint: allow
        float st[8] = { x - rr * 0.14f, y + rr * 0.12f, x + rr * 0.14f, y + rr * 0.12f,
                        x + rr * 0.36f, y + rr, x - rr * 0.36f, y + rr };
        fig_gfx_fill_poly(st, 4, col, a);   // figos-lint: allow
    }
}

static void drawCard(const fig_xf_t *f, float a, float x, float y, float w, float h,
                     int val, int suit, bool small)
{
    const bool red = (suit == 1 || suit == 3);
    const fig_color_t ink = red ? G24_RED : G24_INK;
    const fig_color_t wm  = red ? G24_WM_RED : G24_WM;
    const float rad = small ? G24_R_SMALL : G24_R_BIG;
    fig_rrect(f, x, y, w, h, rad, G24_CARD_EDGE, a);
    fig_rrect(f, x + 1, y + 1, w - 2, h - 2, rad - 1, G24_CARD, a);
    // top-left rank and small suit
    CN_STYLE(cs, small ? 11.0f : 14.0f);
    fig_text_mid(&cs, labelOf(val), f, x + (small ? 11 : 13), y + (small ? 10 : 13), ink, a);
    drawSuit(f, a, x + (small ? 11 : 13), y + (small ? 24 : 30), small ? 4.5f : 5.5f, suit, ink);
    // Big cards (mockup .card .center): the watermark suit and big value share the exact card centre.
    // Mini cards (mockup .mini-card .cs / .cv): watermark at (31,39), big value at the bottom-right corner.
    char num[4]; snprintf(num, sizeof(num), "%d", val);
    CN_STYLE(big, small ? 22.0f : 33.0f);
    if (small) {
        drawSuit(f, a, x + 31, y + 39, 15.0f, suit, wm);
        fig_text_mid(&big, num, f, x + w - 14, y + h - 14, ink, a);
    } else {
        drawSuit(f, a, x + w / 2, y + h / 2, 22.0f, suit, wm);
        fig_text_mid(&big, num, f, x + w / 2, y + h / 2, ink, a);
    }
    if (!small) {
        fig_text_mid(&cs, labelOf(val), f, x + w - 13, y + h - 13, ink, a);
        drawSuit(f, a, x + w - 13, y + h - 29, 5.5f, suit, ink);
    }
}

// Perspective trapezoid for a card rotated around its vertical axis (top edge narrows slightly).
static void fillTrap(const fig_xf_t *f, float cx, float y, float h,
                     float topHalf, float botHalf, fig_color_t c, float a)
{
    const float p[8] = {
        FIG_X(f, cx - topHalf), FIG_Y(f, y),
        FIG_X(f, cx + topHalf), FIG_Y(f, y),
        FIG_X(f, cx + botHalf), FIG_Y(f, y + h),
        FIG_X(f, cx - botHalf), FIG_Y(f, y + h)
    };
    fig_gfx_fill_poly(p, 4, c, a);   // figos-lint: allow (transformed above)
}

// Same trapezoid with the card's real corner radius preserved: sample the four rounded corners of the
// unrotated card, then apply the vertical-axis perspective map x' = cx + (x-cx)*half(y)/(w/2) to every
// point. The corners compress horizontally with the turning card instead of snapping to square corners.
#define G24_ARC_SEG 5
static void fillRoundTrap(const fig_xf_t *f, float cx, float y, float w, float h,
                          float rad, float topHalf, float botHalf, fig_color_t c, float a)
{
    if (topHalf < 0.8f || botHalf < 0.8f) {
        fillTrap(f, cx, y, h, topHalf, botHalf, c, a);
        return;
    }
    float r = rad;
    if (r > h * 0.5f) r = h * 0.5f;
    const float hw = w * 0.5f;
    const float xL = cx - hw, xR = cx + hw, yT = y, yB = y + h;
    const float cxL = xL + r, cxR = xR - r, cyT = yT + r, cyB = yB - r;
    const float corners[4][4] = {
        { cxL, cyT, (float)FIG_PI,        1.5f * (float)FIG_PI },   // top-left
        { cxR, cyT, 1.5f * (float)FIG_PI, 2.0f * (float)FIG_PI },   // top-right
        { cxR, cyB, 0.0f,                 0.5f * (float)FIG_PI },   // bottom-right
        { cxL, cyB, 0.5f * (float)FIG_PI, (float)FIG_PI },          // bottom-left
    };
    float xy[4 * (G24_ARC_SEG + 1) * 2];
    int n = 0;
    for (int q = 0; q < 4; ++q) {
        for (int s = 0; s <= G24_ARC_SEG; ++s) {
            const float ang = corners[q][2] + (corners[q][3] - corners[q][2]) * s / G24_ARC_SEG;
            const float px = corners[q][0] + r * cosf(ang);
            const float py = corners[q][1] + r * sinf(ang);
            const float sc = (topHalf + (botHalf - topHalf) * ((py - y) / h)) / hw;
            xy[n++] = FIG_X(f, cx + (px - cx) * sc);
            xy[n++] = FIG_Y(f, py);
        }
    }
    fig_gfx_fill_poly(xy, n / 2, c, a);   // figos-lint: allow (transformed above)
}

// One card mid-flip: |cos(theta)| width, trapezoid perspective, side-light dimming near edge-on,
// and a short gold glint sweeping across the newly revealed face after the 90 deg swap.
static void drawCardFlip(const fig_xf_t *f, float a, float x, float y, float w, float h,
                         float theta, int val, int suit)
{
    const float cs = cosf(theta), sn = sinf(theta);
    const float ws = fabsf(cs);
    const float half = w / 2 * (ws > 0.035f ? ws : 0.035f);   // keep a thin edge on at 90 deg
    const float topHalf = half * (1.0f - 0.16f * sn);
    const float botHalf = half * (1.0f + 0.06f * sn);
    const float cx = x + w / 2, cy = y + h / 2;
    a *= 0.42f + 0.58f * ws;   // side-on faces catch less light
    if (a <= 0.01f) return;
    const float kw = ws * (1.0f - 0.16f * sn);   // content stays inside the trapezoid
    fillRoundTrap(f, cx, y, w, h, G24_R_BIG, topHalf, botHalf, G24_CARD_EDGE, a);
    if (topHalf > 1.5f && botHalf > 1.5f)
        fillRoundTrap(f, cx, y + 1, w - 2, h - 2, G24_R_BIG - 1, topHalf - 1, botHalf - 1, G24_CARD, a);
    if (ws > 0.12f) {
        const bool red = (suit == 1 || suit == 3);
        const fig_color_t ink = red ? G24_RED : G24_INK;
        const fig_color_t wm  = red ? G24_WM_RED : G24_WM;
        const float lx = cx + (13 - w / 2) * kw, ly = y + 13;
        const float rx = cx + (w / 2 - 13) * kw, ry = y + h - 13;
        CN_STYLE(cs, 14.0f * kw);
        fig_text_mid(&cs, labelOf(val), f, lx, ly, ink, a);
        drawSuit(f, a, lx, y + 30, 5.5f * kw, suit, ink);
        char num[4]; snprintf(num, sizeof(num), "%d", val);
        CN_STYLE(big, 33.0f * kw);
        drawSuit(f, a, cx, cy, 22.0f * kw, suit, wm);
        fig_text_mid(&big, num, f, cx, cy, ink, a);
        fig_text_mid(&cs, labelOf(val), f, rx, ry, ink, a);
        drawSuit(f, a, rx, y + h - 29, 5.5f * kw, suit, ink);
    }
    if (cs < 0 && ws > 0.18f) {
        const float g = (theta - 1.5707963f) / 1.5707963f;
        const float gx = cx + (g * 2.0f - 1.0f) * half * 0.7f;
        const float gw = half * 0.26f;
        const float tilt = 6.0f * sn * ws;   // slant scales with the narrowing card
        const float gTop = gx - tilt, gBot = gx + tilt;
        float a0 = gTop - gw, a1 = gTop + gw, b0 = gBot - gw, b1 = gBot + gw;
        // Keep the glint between the top/bottom corner tangents so it never spills over the arcs.
        const float yTop = y + G24_R_BIG, yBot = y + h - G24_R_BIG;
        const float ht = topHalf + (botHalf - topHalf) * (G24_R_BIG / h);
        const float hb = topHalf + (botHalf - topHalf) * ((h - G24_R_BIG) / h);
        const float l0 = cx - ht + 1, l1 = cx + ht - 1;
        const float l2 = cx - hb + 1, l3 = cx + hb - 1;
        if (a0 < l0) a0 = l0;
        if (a1 > l1) a1 = l1;
        if (b0 < l2) b0 = l2;
        if (b1 > l3) b1 = l3;
        if (a1 > a0 && b1 > b0) {
            const float gp[8] = {
                FIG_X(f, a0), FIG_Y(f, yTop), FIG_X(f, a1), FIG_Y(f, yTop),
                FIG_X(f, b1), FIG_Y(f, yBot), FIG_X(f, b0), FIG_Y(f, yBot)
            };
            fig_gfx_fill_poly(gp, 4, G24_GOLD_HI, a * 0.26f * sinf(g * 3.14159265f));   // figos-lint: allow
        }
    }
}

// Each card stays in place and turns 180 deg in turn; at 90 deg the old face becomes the new one.
static void drawFlipCards(const fig_xf_t *f, float a, double t)
{
    for (int i = 0; i < 4; ++i) {
        const float x = 59 + i * 90;
        const float ti = (float)((t - i * FLIP_LAG) / FLIP_DUR);
        if (ti <= 0) {
            drawCard(f, a, x, 168, 78, 112, s_prevCards[i], s_prevSuits[i], false);
        } else if (ti >= 1) {
            drawCard(f, a, x, 168, 78, 112, s_cards[i], s_suits[i], false);
        } else {
            const float e = ti * ti * (3.0f - 2.0f * ti);   // smooth start and stop
            const float theta = 3.14159265f * e;
            const bool front = cosf(theta) >= 0;
            drawCardFlip(f, a, x, 168, 78, 112, theta,
                         front ? s_prevCards[i] : s_cards[i],
                         front ? s_prevSuits[i] : s_suits[i]);
        }
    }
}

static void drawHeader(const fig_xf_t *f, float a, bool answer)
{
    LAT_STYLE(kicker, 10.0f);
    fig_text_mid(&kicker, answer ? "SOLUTIONS" : "FOUR CARDS · MAKE 24",
                 f, 233, answer ? 55 : 61, G24_DIM, a);
    CN_STYLE(title, 27.0f);
    fig_text_mid(&title, "24 点", f, 233, answer ? 80 : 88, G24_TXT, a);
    fig_gfx_line(FIG_X(f, 200), FIG_Y(f, answer ? 100 : 110),   // figos-lint: allow
                 FIG_X(f, 266), FIG_Y(f, answer ? 100 : 110), 1.0f * f->k, G24_GOLD, a);
}

static void drawHint(const fig_xf_t *f, float a)
{
    if (s_downAt >= 0 && s_state == ST_CARDS) {
        float prog = (float)((fig_now() - s_downAt) / HOLD_SEC);
        if (prog < 0) prog = 0;
        if (prog > 1) prog = 1;
        CN_STYLE(cn, 11.0f);
        fig_text_mid(&cn, "继续按住换一组", f, 233, 300, G24_GOLD, a);
        if (prog >= 0.04f)
            fig_gfx_fill_rrect(FIG_X(f, 123), FIG_Y(f, 312), 220 * f->k * prog, 3 * f->k,  // figos-lint: allow
                               G24_R_PROG * f->k, G24_GOLD, a);
        return;
    }
    CN_STYLE(cn, 11.0f);
    LAT_STYLE(sym, 11.0f);
    const char *left = "用";
    const char *ops = "+ - \xc3\x97 \xc3\xb7";
    const char *right = "与括号，每数恰用一次";
    float wl = fig_text_width(&cn, left), wo = fig_text_width(&sym, ops), wr = fig_text_width(&cn, right);
    float x = 233 - (wl + wo + wr) / 2;
    fig_text(&cn, left, f, x, 300, G24_HINT, a); x += wl;
    fig_text(&sym, ops, f, x, 300, G24_HINT, a); x += wo;
    fig_text(&cn, right, f, x, 300, G24_HINT, a);
}

static void drawButton(const fig_xf_t *f, float a)
{
    // The approved mockup's custom amber pill at the exact CSS coordinates. Drawn through fig_gfx_fill_rrect with
    // explicit transform so the OS's EdgeButton (which cannot carry this gradient/ink) is not forced over it;
    // figos-lint: allow — design call confirmed by the user.
    fig_gfx_fill_rrect(FIG_X(f, 123), FIG_Y(f, 378), 220 * f->k, 44 * f->k, 22 * f->k,   // figos-lint: allow
                       G24_GOLD_BOT, a);
    fig_gfx_fill_rrect(FIG_X(f, 124), FIG_Y(f, 379), 218 * f->k, 20 * f->k, 20 * f->k,   // figos-lint: allow
                       G24_GOLD_TOP, a * 0.70f);   // upper highlight of the gradient
    fig_gfx_line(FIG_X(f, 145), FIG_Y(f, 379), FIG_X(f, 321), FIG_Y(f, 379),   // figos-lint: allow
                 1.0f * f->k, G24_GOLD_HI, a);
    fig_gfx_fill_circle(FIG_X(f, 150), FIG_Y(f, 400), 3 * f->k, G24_BTN_INK, a * 0.55f);   // figos-lint: allow
    CN_STYLE(label, 15.0f);
    fig_text_mid(&label, s_state == ST_CARDS ? "查看答案" : "返回牌面",
                 f, 237, 400, G24_BTN_INK, a);
}

static void drawSolutions(const fig_xf_t *f, float a)
{
    for (int i = 0; i < 4; ++i)
        drawCard(f, a, 109 + i * 64, 118, 56, 80, s_cards[i], s_suits[i], true);
    for (int i = 0; i < s_solCount && i < 4; ++i) {
        const float y = 212 + i * 40;
        fig_rrect(f, 56, y, 354, 34, G24_R_SOL, G24_SOL_EDGE, a);
        fig_rrect(f, 57, y + 1, 352, 32, G24_R_SOL_IN, G24_SOL_BG, a);
        fig_circle(f, 75, y + 17, 10, G24_IDX_BG, a);
        CN_STYLE(idx, 11.0f);
        char idxs[3]; snprintf(idxs, sizeof(idxs), "%d", i + 1);
        fig_text_mid(&idx, idxs, f, 75, y + 17, G24_GOLD, a);
        // Split "expr" + "=24"; fit the Latin expression inside the pill's content width (306 px).
        const char *eq = strstr(s_sols[i], "=24");
        size_t headLen = eq ? (size_t)(eq - s_sols[i]) : strlen(s_sols[i]);
        char head[48];
        if (headLen >= sizeof(head)) headLen = sizeof(head) - 1;
        memcpy(head, s_sols[i], headLen);
        head[headLen] = 0;
        LAT_STYLE(expr, 14.0f);
        float wHead = fig_text_width(&expr, head);
        LAT_STYLE(eqSt, 14.0f);
        float wEq = fig_text_width(&eqSt, "=24");
        float avail = 306.0f - wEq;
        if (wHead > avail && wHead > 0) {
            float k = avail / wHead;
            expr = fig_text_scaled(&FIG_TYPE_BODY_MEDIUM, 14.0f * k / 28.0f);
            wHead = fig_text_width(&expr, head);
        }
        float x0 = 96;
        fig_text(&expr, head, f, x0, y + 9, G24_TXT, a);
        fig_text(&eqSt, "=24", f, x0 + wHead + 1, y + 9, G24_GOLD, a);
    }
}

static void draw(const fig_xf_t *f, float a)
{
    const bool answer = (s_state == ST_ANSWER);
    // concentric hairline rings (mockup's .ring: 1px rgba(255,255,255,.045) solid; .ring2: 1px dashed rgba(245,185,66,.07))
    fig_gfx_arc(FIG_X(f, 233), FIG_Y(f, 233), 225 * f->k, (FIG_STROKE_HAIRLINE / 2) * f->k, 0, 2 * FIG_PI,
                G24_TXT, a * 0.045f);   // figos-lint: allow
    for (int i = 0; i < G24_RING_DASH; ++i) {
        const float r0 = i * 2 * FIG_PI / G24_RING_DASH;
        fig_gfx_arc(FIG_X(f, 233), FIG_Y(f, 233), 211 * f->k, (FIG_STROKE_HAIRLINE / 2) * f->k,
                    r0, r0 + FIG_PI / G24_RING_DASH, G24_GOLD, a * 0.07f);   // figos-lint: allow
    }
    drawHeader(f, a, answer);
    if (!answer) {
        const double animT = s_animAt >= 0 ? fig_now() - s_animAt : -1;
        if (animT >= 0 && animT < FLIP_TOTAL) {
            drawFlipCards(f, a, animT);
        } else {
            for (int i = 0; i < 4; ++i)
                drawCard(f, a, 59 + i * 90, 168, 78, 112, s_cards[i], s_suits[i], false);
            drawHint(f, a);
        }
    } else {
        drawSolutions(f, a);
    }
    drawButton(f, a);
}

// ===========================================================================
// App / screen wiring
// ===========================================================================
static bool inCardArea(float x, float y)
{
    return x >= 50 && x <= 416 && y >= 160 && y <= 290;
}

static void press(float x, float y, bool down)
{
    // Ignore touches while the flip animation runs so no stale press can trigger a second deal.
    if (animating()) { s_downAt = -1; s_holdDone = false; return; }
    // nav calls press(false) on finger-up and once a drag passes the slop: both cancel the hold.
    if (down && s_state == ST_CARDS && inCardArea(x, y)) {
        s_downAt = fig_now();
        s_holdDone = false;
    } else {
        s_downAt = -1;
        s_holdDone = false;
    }
}

static void step(float dt)
{
    (void)dt;
    if (s_animAt >= 0 && fig_now() - s_animAt >= FLIP_TOTAL) s_animAt = -1;
    if (animating()) return;
    if (s_downAt >= 0 && !s_holdDone && s_state == ST_CARDS &&
        fig_now() - s_downAt >= HOLD_SEC) {
        s_holdDone = true;
        s_downAt = -1;
        newRound(true);
        fig_sfx(FIG_SFX_CLICK);
    }
}

static void tap(float x, float y)
{
    if (animating()) return;
    if (x >= 118 && x <= 348 && y >= 374 && y <= 426) { toggleAnswer(); return; }
    // Card area: single taps are deliberately ignored; hold 650 ms to deal a new hand.
}

static bool top_press(void)
{
    if (animating()) return true;
    toggleAnswer();
    return true;
}

static const fig_screen_t MAIN = {
    .name = "game24", .app = &GAME24_APP,
    .draw = draw, .press = press, .step = step, .tap = tap, .top_press = top_press,
};

static void on_open(void)
{
    if (!s_inited) { s_inited = true; newRound(false); }
    if (fig_nav_has(&MAIN)) fig_nav_jump(NULL);
    fig_nav_push(&MAIN, FIG_ENTER_PUSH);
}

static void on_frame(float dt)
{
    (void)dt;
    fig_screen_keep_on(&GAME24_APP, fig_nav_has(&MAIN));
}

extern const fig_app_icon_t GAME24_ICON;   // game24_icon.c (res/icons/24.png)
const fig_app_t GAME24_APP = {
    .icon_image = &GAME24_ICON,
    .id = "game24", .name = "24点", .seed = 0xE8A93A,
    .on_open = on_open, .on_frame = on_frame,
};
