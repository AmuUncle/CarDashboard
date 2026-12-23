// Navigate: MotoNav's turn-by-turn guidance HUD on figOS (PLAN-025, 阶段A — a minimal native HUD, not a map). It reads
// only two RAM snapshots pushed over BLE: fig_guidance (the maneuver, the whole-route trip) and fig_cruise (the shared
// road name #CN already carries). It never starts a network request and never allocates. The OS opens it on a live
// maneuver and closes it on arrive, so the app is usually reached by BLE, not the launcher.
#pragma once
#include "figos.h"

extern const fig_app_t NAVIGATE_APP;

/// Launcher artwork, generated from res/icons/navigate.png by tools/gen-res-icons.py.
extern const fig_app_icon_t NAVIGATE_ICON;
