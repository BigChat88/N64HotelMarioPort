/* mingw_compat.h - what libdragon's host tools use and Ubuntu's mingw-w64 lacks (MSYS2's has it), put in front of
   each tool's sources by tools/ci/make_sdk.sh when it cross-builds them for Windows */
#ifndef MINGW_COMPAT_H
#define MINGW_COMPAT_H
#ifdef __MINGW32__
#include <stdlib.h>
#include <string.h>

static inline char *hm_strndup(const char *s, size_t n)
{
    size_t len = strnlen(s, n);
    char *d = (char *)malloc(len + 1);
    if (d) {
        memcpy(d, s, len);
        d[len] = 0;
    }
    return d;
}
#define strndup hm_strndup
#endif
#endif
