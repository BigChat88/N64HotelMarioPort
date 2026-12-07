/*
 * n64_recomp.h - put in front of the recompiled game on the N64 (gcc -include), as ds_recomp.h on the DS: the
 * --watch test at the top of every function compiles away, leaving only the one in mario(), which tells the
 * display that a stage is on.
 */
#ifndef N64_RECOMP_H
#define N64_RECOMP_H

#include "n64_prefix.h"
#include "m68k.h"

extern unsigned n64_mario_calls;
#define MARIO 0x96beu               /* mario() in the European disc's cdi_hotel */
#undef watch_pc
#define watch_pc MARIO
#define watch_hit(addr) ((void)(n64_mario_calls++))

#endif
