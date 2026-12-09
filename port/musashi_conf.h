/*
 * musashi_conf.h - our settings for the Musashi 68000 core (MIT licence, (c) Karl Stenerud),
 * used to run the code modules the game streams from the disc. Passed to Musashi with
 * -DMUSASHI_CNF="musashi_conf.h"; everything not set here keeps Musashi's default (m68kconf.h).
 */
#ifndef HOTEL_MUSASHI_CONF_H
#define HOTEL_MUSASHI_CONF_H

/* a plain 68000, like the CD-i's 68070 */
#define M68K_EMULATE_010    M68K_OPT_OFF
#define M68K_EMULATE_EC020  M68K_OPT_OFF
#define M68K_EMULATE_020    M68K_OPT_OFF
#define M68K_EMULATE_030    M68K_OPT_OFF
#define M68K_EMULATE_040    M68K_OPT_OFF
#define M68K_EMULATE_PMMU   M68K_OPT_OFF

/* OS-9 system calls (trap #0 + call word) go to the port's os9_trap() */
#define M68K_TRAP_HAS_CALLBACK   M68K_OPT_SPECIFY_HANDLER
#define M68K_TRAP_CALLBACK(trap) interp_trap(trap)
int interp_trap(int trap);

/* return detection and real-time polling */
#define M68K_INSTRUCTION_HOOK         M68K_OPT_SPECIFY_HANDLER
#define M68K_INSTRUCTION_CALLBACK(pc) interp_hook(pc)
void interp_hook(unsigned int pc);

/* The N64: Musashi's reads are loads from the CD-i memory, inline, instead of calls to interp.c's functions that
   put words and longs together from bytes (in a stage, where each screen's code module runs here, the calls took
   15% of the CPU). Reads have no side effects in the port: only writes go through interp.c (code_write). The 68000
   reads words and longs at even addresses; the odd case is kept anyway. */
#ifdef N64
#include <stdint.h>
extern uint8_t RAM[];
#define HM_MUSASHI_FAST_READS 1
static inline unsigned int hm_mus_rd8(unsigned int a) { return RAM[a & RAM_MASK]; }
static inline unsigned int hm_mus_rd16(unsigned int a)
{
    a &= RAM_MASK;
    if (__builtin_expect(a & 1, 0)) return (unsigned int)RAM[a] << 8 | RAM[(a + 1) & RAM_MASK];
    return *(const uint16_t *)(RAM + a);
}
static inline unsigned int hm_mus_rd32(unsigned int a)
{
    typedef struct __attribute__((packed)) { uint32_t v; } U32;
    a &= RAM_MASK;
    if (__builtin_expect(a & 1, 0)) return hm_mus_rd16(a) << 16 | hm_mus_rd16(a + 2);
    return ((const U32 *)(RAM + a))->v;      /* the last address runs into RAM_PAD (runtime.c) */
}
#define m68k_read_memory_8  hm_mus_rd8
#define m68k_read_memory_16 hm_mus_rd16
#define m68k_read_memory_32 hm_mus_rd32
#endif

#include "m68kconf.h"   /* Musashi's own file, found through the include path */

#endif
