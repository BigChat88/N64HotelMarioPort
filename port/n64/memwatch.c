/*
 * memwatch.c - debug builds only (tools/n64/build_pc_pak.py --small, HM_MEMWATCH): report every write the game
 * makes into a watched range of the CD-i memory. HM_MEMWATCH=lo,len (hex) picks the range.
 */
#include <stdio.h>
#include <stdlib.h>

#include "m68k.h"
#include "runtime.h"

uint32_t memwatch_lo = 0xFFFFFFFFu, memwatch_len;
extern unsigned int m68k_get_reg(void *context, int reg);
extern int interp_running(void);

static void __attribute__((constructor)) memwatch_init(void)
{
    const char *s = getenv("HM_MEMWATCH");
    if (!s) return;
    memwatch_lo = (uint32_t)strtoul(s, (char **)&s, 16);
    if (*s == ',') memwatch_len = (uint32_t)strtoul(s + 1, 0, 16);
}

void memwatch_hit(uint32_t a, uint32_t v)
{
    static unsigned n;
    if (n++ > 200) return;
    fprintf(stderr, "  [memwatch] %06x <- %02x  a7=%06x d0=%08x a0=%08x host ret %p at %lu ms\n", a, v & 0xFF,
            cpu.a[7], cpu.d[0], cpu.a[0], __builtin_return_address(0),
            (unsigned long)(clock() * 1000 / CLOCKS_PER_SEC));
}

/* writes that bypass wr8: compare the watched range with what wr8 last stored */
static uint8_t mw_shadow[256];
static int mw_have;
void memwatch_store(uint32_t a, uint32_t v)
{
    if (a - memwatch_lo < sizeof mw_shadow) mw_shadow[a - memwatch_lo] = (uint8_t)v;
}
void memwatch_check(const char *where)
{
    uint32_t i, n = memwatch_len < sizeof mw_shadow ? memwatch_len : sizeof mw_shadow;
    static int told;
    if (memwatch_lo == 0xFFFFFFFFu) return;
    if (!mw_have) { for (i = 0; i < n; i++) mw_shadow[i] = RAM[memwatch_lo + i]; mw_have = 1; return; }
    for (i = 0; i < n; i++)
        if (RAM[memwatch_lo + i] != mw_shadow[i]) {
            if (told++ < 20)
                fprintf(stderr, "  [memwatch] %06x changed %02x -> %02x behind wr8's back, seen at %s (a7=%06x)\n",
                        memwatch_lo + i, mw_shadow[i], RAM[memwatch_lo + i], where, cpu.a[7]);
            mw_shadow[i] = RAM[memwatch_lo + i];
        }
}
