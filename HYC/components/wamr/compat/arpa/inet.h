/* PLAN-012: offline WAMR only needs this header to exist (platform_internal.h includes it
 * unconditionally). The compiled WAMR sources never call any inet_* function, so no definitions
 * are required here. Kept local so WAMR does not pull in the lwIP component/network stack. */
#ifndef FIG_WAMR_COMPAT_ARPA_INET_H
#define FIG_WAMR_COMPAT_ARPA_INET_H
#endif /* FIG_WAMR_COMPAT_ARPA_INET_H */
