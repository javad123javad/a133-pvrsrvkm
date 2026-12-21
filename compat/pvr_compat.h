#ifndef PVR_COMPAT_H
#define PVR_COMPAT_H
#include <linux/string.h>
#define strlcpy(d, s, n) strscpy(d, s, n)
#endif
