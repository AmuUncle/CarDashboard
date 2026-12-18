// Global feature switches (PLAN-013). Each FIG_FEATURE_* maps to a CONFIG_* from Kconfig, with a default when the
// symbol is absent. Use `#if FIG_FEATURE_*` to compile code in/out; the host build has no sdkconfig.h (-DHOST=1), so
// it takes the defaults here. This is the single place to add a new switch; include it where a feature is gated.
#pragma once

#ifdef HOST
// The simulator has no sdkconfig. Keep these in sync with the Kconfig defaults below.
#define FIG_FEATURE_MANUAL_TIME 0
#define FIG_FEATURE_NEVER_SLEEP 1
#define FIG_FEATURE_DEBUG_BT_RX 0
#define FIG_FEATURE_USER_BG 0
#else
#include "sdkconfig.h"
#ifndef FIG_FEATURE_MANUAL_TIME
#ifdef CONFIG_FIG_MANUAL_TIME
#define FIG_FEATURE_MANUAL_TIME CONFIG_FIG_MANUAL_TIME
#else
#define FIG_FEATURE_MANUAL_TIME 0
#endif
#endif
#ifndef FIG_FEATURE_NEVER_SLEEP
#ifdef CONFIG_FIG_NEVER_SLEEP
#define FIG_FEATURE_NEVER_SLEEP CONFIG_FIG_NEVER_SLEEP
#else
#define FIG_FEATURE_NEVER_SLEEP 1
#endif
#endif
#ifndef FIG_FEATURE_DEBUG_BT_RX
#ifdef CONFIG_FIG_DEBUG_BT_RX
#define FIG_FEATURE_DEBUG_BT_RX CONFIG_FIG_DEBUG_BT_RX
#else
#define FIG_FEATURE_DEBUG_BT_RX 0
#endif
#endif
#ifndef FIG_FEATURE_USER_BG
#ifdef CONFIG_FIG_USER_BG
#define FIG_FEATURE_USER_BG CONFIG_FIG_USER_BG
#else
#define FIG_FEATURE_USER_BG 0
#endif
#endif
#endif
