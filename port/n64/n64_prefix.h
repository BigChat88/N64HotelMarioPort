/*
 * n64_prefix.h - put in front of every runtime file of the N64 build (port/n64/Makefile, gcc -include).
 *
 * The CD-i memory, as on the DS: the game asks for 950 KB in all, so the 16 MB flat image of the PC port shrinks to
 * 1.25 MB, with the data and the heap moved down to fit:
 *   0x000000 program, 0x020000 data, 0x028000 heap, 0x13F000 system globals, 0x13F800 interpreter's return address
 * The N64 is big-endian like the 68000, so the CD-i memory is read as it is.
 */
#ifndef N64_PREFIX_H
#define N64_PREFIX_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "discpak.h"

#define RAM_SIZE   0x140000u
#define RAM_MASK   0x1FFFFFu
#define DATA_BASE  0x20000u
#define HEAP_START 0x28000u
#define HEAP_END   0x13E000u
#define SYSGLOB    0x13F000u
#define SENTINEL   0x13F800u
#define GAME_RECORD (HEAP_START + 0x50)   /* the game's first allocation: gdsP in the decompilation */
#define RAM_DIRTY_SHIFT 9          /* 512-byte pages: written pages are marked (m68k.h), for display_n64.c */
#define NTAB       8                /* the game makes 5 display tables, against 32 in the shared code */

/* Milliseconds from the CPU's counter (window_n64.c) */
#undef CLOCKS_PER_SEC
#define CLOCKS_PER_SEC 1000
clock_t port_clock(void);
#define clock() port_clock()

#include "n64_filemap.h"           /* the game's files come out of the cartridge */

/* libdragon has an audio_init and an audio_pause of its own: the port's (runtime.h) get other names. Files that
   include libdragon.h do it through n64_libdragon.h, which keeps the two apart. */
#define audio_init        hm_audio_init
#define audio_pause       hm_audio_pause

#define main hotel_main             /* main() is window_n64.c's: it sets up the console first */

#endif
