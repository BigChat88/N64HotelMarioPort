/*
 * pc_small_prefix.h - PC test of the N64's set-up (tools/n64/build_pc_pak.py --small): the N64's 1.25 MB CD-i
 * memory layout and its code paths (-DN64), on the PC, to tell layout problems from N64-only ones.
 */
#ifndef PC_SMALL_PREFIX_H
#define PC_SMALL_PREFIX_H

#define RAM_SIZE   0x140000u
#define RAM_MASK   0x1FFFFFu
#define DATA_BASE  0x20000u
#define HEAP_START 0x28000u
#define HEAP_END   0x13E000u
#define SYSGLOB    0x13F000u
#define SENTINEL   0x13F800u
#define GAME_RECORD (HEAP_START + 0x50)
#define NTAB       8
#define HM_MEMWATCH                 /* debug: port/n64/memwatch.c */

#include "pc_pak_prefix.h"

#endif
