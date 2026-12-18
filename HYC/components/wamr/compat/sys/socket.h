/* PLAN-012: offline WAMR does not use sockets (no WASI, no socket native API). Its
 * platform_internal.h includes <sys/socket.h>, and esp-idf/espidf_platform.c defines readv/writev
 * over a complete `struct iovec`. lwIP normally supplied that type via lwip/sockets.h; here we
 * provide the minimal definition locally so WAMR has no dependency on the lwIP component. */
#ifndef FIG_WAMR_COMPAT_SYS_SOCKET_H
#define FIG_WAMR_COMPAT_SYS_SOCKET_H

#include <stddef.h>
#include <sys/types.h>

#ifndef iovec
struct iovec {
    void *iov_base;
    size_t iov_len;
};
#endif

#endif /* FIG_WAMR_COMPAT_SYS_SOCKET_H */
