// Cruise: MotoNav's cruise dashboard on figOS, driven only by BLE frames (#z/#v/#k/#CN/#CW/#JL/#LAYOUT/#BG).
#pragma once
#include "figos.h"

extern const fig_app_t CRUISE_APP;

/// Launcher/tile artwork drawn from theme roles (no generated icon bitmap: resvg/PIL are not needed to build HYC).
void cruise_draw_icon(const fig_xf_t *f, float a, float cx, float cy, float size);
