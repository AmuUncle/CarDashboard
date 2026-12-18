// Global feature switches (PLAN-013). Each FIG_FEATURE_* maps to a CONFIG_* from Kconfig, with a default when the
// symbol is absent. Use `#if FIG_FEATURE_*` to compile code in/out; the host build has no sdkconfig.h (-DHOST=1), so
// it takes the defaults here. This is the single place to add a new switch; include it where a feature is gated.
#pragma once

#ifdef HOST
// The simulator has no sdkconfig. Keep these in sync with the Kconfig defaults below.
#define FIG_FEATURE_MANUAL_TIME 0
#else
#include "sdkconfig.h"
#ifndef FIG_FEATURE_MANUAL_TIME
#ifdef CONFIG_FIG_MANUAL_TIME
#define FIG_FEATURE_MANUAL_TIME CONFIG_FIG_MANUAL_TIME
#else
#define FIG_FEATURE_MANUAL_TIME 0
#endif
#endif
#endif
