/* mingw_compat.h - what libdragon's host tools use and Ubuntu's mingw-w64 lacks (MSYS2's has it), put in front of
   each tool's sources by tools/ci/make_sdk.sh when it cross-builds them for Windows */
#ifndef MINGW_COMPAT_H
#define MINGW_COMPAT_H
/* mingw's own C99 printf, so %zu/%zd print right at run time (msvcrt's knows no %z; this must come before any system
   header) */
#ifndef __USE_MINGW_ANSI_STDIO
#define __USE_MINGW_ANSI_STDIO 1
#endif
#ifdef __MINGW32__
/* mingw-w64 13 (Ubuntu 26.04) declares fprintf with no format attribute, so GCC still checks it against msvcrt's rules
   and -Wall -Werror stops on every %zu; a pragma wins over the Makefile's flags, which come after ours */
#pragma GCC diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wformat-extra-args"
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
