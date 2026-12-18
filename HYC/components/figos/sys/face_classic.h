#pragma once
#include <stdbool.h>
#include "fig_nav.h"

/// MotoNav DialClassic, ported element for element (including the original mini() thumbnail).
void fig__classic_draw(const fig_xf_t *f, float a, int hour, int minute, float second, bool valid);
void fig__classic_mini(const fig_xf_t *f, float a);
