/*
 * n64_libdragon.h - include libdragon.h from a port file. libdragon's audio_init and audio_pause would otherwise
 * be renamed by n64_prefix.h along with the port's; here they keep their names inside libdragon's headers, are
 * reachable as lib_audio_init / lib_audio_pause, and the port's names come back afterwards.
 */
#ifndef N64_LIBDRAGON_H
#define N64_LIBDRAGON_H

#undef audio_init
#undef audio_pause
#undef fopen
#undef fread
#undef fwrite
#undef fgetc
#undef fseek
#undef ftell
#undef fclose
#undef fputc
#undef fflush
#undef mkdir
#undef tmpfile
#undef exit
#undef clock
#include <libdragon.h>

static inline void lib_audio_init(int frequency, int buffers) { audio_init(frequency, buffers); }
static inline void lib_audio_pause(int pause) { audio_pause(pause != 0); }

#define audio_init  hm_audio_init
#define audio_pause hm_audio_pause
#include "n64_filemap.h"
#define clock() port_clock()

#endif
