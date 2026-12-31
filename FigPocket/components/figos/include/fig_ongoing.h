// Ongoing activities: a running task the OS keeps going while the screen is off (its app's on_frame runs once a
// second) and shows on its launcher icon as a progress ring (fig_app_t.progress is the app's own; this is the OS's
// record). FigPocket has no watch face: the ring on the launcher icon is where it shows.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "fig_nav.h"

struct fig_app;

typedef struct {
    int icon;                                   // FIG_ICON_*, or −1 and draw_icon
    void (*draw_icon)(const fig_xf_t *f, float a, float cx, float cy, float size);
    float progress;                             // 0…1, < 0: indeterminate
    const char *status;                         // optional text, copied
    void (*on_tap)(void);                       // NULL: the app's on_open
    const char *same_as;                        // kept for API compatibility (no face slots any more)
    double count_to, count_from;
    uint16_t timeout_s;                         // dropped when not updated for this long (0: 600 s)
} fig_ongoing_t;

/// Returns a handle (≥ 0; −1 when four are running already).
int fig_ongoing_start(const struct fig_app *app, const fig_ongoing_t *o);
void fig_ongoing_update(int handle, float progress, const char *status);
void fig_ongoing_end(int handle);
/// The progress (0…1, < 0 indeterminate) of an app's running activity, for its launcher icon ring (os.c).
float fig_ongoing_progress(const struct fig_app *app, bool *indeterminate);
