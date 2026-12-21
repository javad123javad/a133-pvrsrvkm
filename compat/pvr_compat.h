#ifndef PVR_COMPAT_H
#define PVR_COMPAT_H
#include <linux/string.h>
#define strlcpy(d, s, n) strscpy(d, s, n)
/* strncpy() was removed; no caller uses the return value */
#define strncpy(d, s, n) ((void)strscpy_pad(d, s, n), (d))
/* Removed/renamed kernel APIs */
#define ioremap_nocache(a, s) ioremap(a, s)
#ifndef from_timer
#define from_timer(var, t, f) timer_container_of(var, t, f)
#endif
#define del_timer_sync(t) timer_delete_sync(t)
#define del_timer(t) timer_delete(t)
#define dma_fence_enable_sw_signaling(f) dma_fence_enable_signaling(f)
#endif
