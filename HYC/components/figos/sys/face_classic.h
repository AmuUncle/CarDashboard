#pragma once
#include <stdbool.h>
#include "fig_nav.h"

/// MotoNav DialClassic, ported element for element (including the original mini() thumbnail).
/// PLAN-021: hands=true draws the base plus the three hands (the picker, the neighbours, a transition — a whole frame).
/// hands=false draws the still base only: the live face defers its hands to fig__classic_draw_moving and declares
/// them as the face screen's moving part, so a retained frame redraws and sends only their box instead of the whole
/// 651 KB base every frame (the sweep hand moved every frame and defeated the unchanged-frame skip, ~42 ms a frame).
void fig__classic_draw(const fig_xf_t *f, float a, int hour, int minute, float second, bool valid, bool hands);
/// The hands alone, over the base: the face screen's .draw_moving for the classic face.
void fig__classic_draw_moving(const fig_xf_t *f, float a, int hour, int minute, float second, bool valid);
/// The box the hands sweep, in screen px at rest (the .moving_box): always true.
bool fig__classic_moving_box(int box[4]);
void fig__classic_mini(const fig_xf_t *f, float a);
/// PLAN-022: select the visual variant (0=classic dark, 1=simple3d white). Invalidates the cached base.
void fig__classic_set_variant(int v);
/// Frees the classic face's baked 651 KB base (PLAN-022). Call when switching away from classic so it does not
/// stay resident on top of the new face's own buffers; the next classic draw re-bakes it lazily.
void fig__classic_release(void);
/// PLAN-022: drops the cached base pointer when its owner (fig__dial_art) frees the underlying blob on HOST/CrowPanel.
/// Called from fig__dial_art_release so face_classic never blits freed memory; the next draw re-acquires the base.
void fig__classic_invalidate(void);
