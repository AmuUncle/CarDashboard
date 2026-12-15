// PLAN-082 host shim: compile DialSummer.h with mock gfx, render PNG/PPM frames.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <cmath>

static uint16_t gBuffer[466 * 466];
static uint32_t gNowMs = 0;

struct MockGfx {
    uint16_t *getFramebuffer() { return gBuffer; }
    void drawCircle(int, int, float, uint16_t) {}
    void setTextSize(int) {}
    void setTextColor(uint16_t) {}
    void setCursor(int, int) {}
    void print(const char *) {}
} mockGfx;
static MockGfx *gfx = &mockGfx;

uint32_t millis() { return gNowMs; }
void parallelRows(void (*fn)(int, int, int), int y0, int y1) { fn(y0, y1, 1); }

// minimal symbols DialSummer.h mini() touches
namespace DialCommon { inline void miniArc(int, int, float, float, float, uint16_t) {} }
#define C_WHITE 0xFFFF
void printCentered(const char *, int, int, int, uint16_t) {}

#include "../../main/app/src/pages/dials/DialSummer.h"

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

int main(int argc, char **argv) {
    const char *outDir = argc > 1 ? argv[1] : ".";
    int speeds[] = {0, 40, 120, 200};
    unsigned phases[] = {0, 375, 750, 1125, 1500};   // 3s 周期内 0/0.25/0.5/0.75/1.0
    char path[512];
    for (int s : speeds) {
        for (unsigned ph : phases) {
            gNowMs = ph;
            memset(gBuffer, 0, sizeof(gBuffer));
            DialSummer::draw(s);
            snprintf(path, sizeof(path), "%s/summer_%03d_%04u.ppm", outDir, s, ph);
            writePPM(path);
        }
    }
    printf("rendered %zu frames\n", sizeof(speeds) / sizeof(speeds[0]) * sizeof(phases) / sizeof(phases[0]));
    return 0;
}
