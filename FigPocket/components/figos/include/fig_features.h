// Global feature switches. Each FIG_FEATURE_* maps to a CONFIG_* from Kconfig, with a default when the symbol is
// absent. Use `#if FIG_FEATURE_*` to compile code in/out; the host build has no sdkconfig.h (-DHOST=1), so it takes
// the defaults here.
#pragma once

#ifdef HOST
#define FIG_FEATURE_NEVER_SLEEP 1
#else
#include "sdkconfig.h"
#ifndef FIG_FEATURE_NEVER_SLEEP
#ifdef CONFIG_FIG_NEVER_SLEEP
#define FIG_FEATURE_NEVER_SLEEP CONFIG_FIG_NEVER_SLEEP
#else
#define FIG_FEATURE_NEVER_SLEEP 1
#endif
#endif
#endif
