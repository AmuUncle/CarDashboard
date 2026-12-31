// Ongoing activities (fig_ongoing.h): four slots in PSRAM. A handle is the slot and its generation (slot | seq << 4):
// a handle whose activity ended or timed out (and whose slot another app took since) does nothing.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"

#include "fig_ongoing.h"
#include "figos.h"
#include "fig_os.h"

#define NONGOING 4
typedef struct {
    bool on;
    const fig_app_t *app;
    fig_ongoing_t o;
    char status[48], same[32];
    double started, updated;
    uint32_t seq;
} og_t;
static og_t *ogp;                  // [NONGOING], PSRAM
static uint32_t ogSeq;

static og_t *og_ready(void)
{
    if (!ogp) ogp = heap_caps_calloc(NONGOING, sizeof *ogp, MALLOC_CAP_SPIRAM);
    return ogp;
}

static int og_slot(int h)
{
    if (!ogp || h < 0) return -1;
    int i = h & 15;
    return i < NONGOING && ogp[i].on && ogp[i].seq == (uint32_t)h >> 4 ? i : -1;
}

static float quant(float p) { return p < 0 ? -1 : roundf(fminf(p, 1) * 360) / 360; }

int fig_ongoing_start(const fig_app_t *app, const fig_ongoing_t *o)
{
    if (!app || !o || !og_ready()) return -1;
    int h = -1;
    for (int i = 0; i < NONGOING; i++) if (!ogp[i].on) { h = i; break; }
    if (h < 0) return -1;
    og_t *e = &ogp[h];
    memset(e, 0, sizeof *e);
    e->o = *o;
    e->on = true; e->app = app;
    e->o.progress = quant(e->o.progress);
    snprintf(e->status, sizeof e->status, "%s", o->status ? o->status : "");
    snprintf(e->same, sizeof e->same, "%s", o->same_as ? o->same_as : "");
    e->o.status = e->status; e->o.same_as = e->same[0] ? e->same : NULL;
    e->started = e->updated = fig_now();
    e->seq = ++ogSeq & 0x0FFFFFFF;
    return (int)(h | e->seq << 4);
}

void fig_ongoing_update(int h, float progress, const char *status)
{
    int i = og_slot(h);
    if (i < 0) return;
    ogp[i].o.progress = quant(progress);
    if (status) snprintf(ogp[i].status, sizeof ogp[i].status, "%s", status);
    ogp[i].updated = fig_now();
}

void fig_ongoing_end(int h) { int i = og_slot(h); if (i >= 0) ogp[i].on = false; }

/// (os.c) The app's current activity progress (0…1, −1: none) and whether it has one; a slot not updated for its
/// timeout is dropped here.
float fig_ongoing_progress(const fig_app_t *app, bool *has)
{
    int best = -1;
    double now = fig_now();
    for (int i = 0; ogp && i < NONGOING; i++) {
        if (!ogp[i].on) continue;
        double timeout = ogp[i].o.timeout_s ? ogp[i].o.timeout_s : 600;
        if (now - ogp[i].updated > timeout) { ogp[i].on = false; continue; }
        if (ogp[i].app == app && (best < 0 || ogp[i].seq > ogp[best].seq)) best = i;
    }
    if (has) *has = best >= 0;
    return best >= 0 ? ogp[best].o.progress : -1;
}
