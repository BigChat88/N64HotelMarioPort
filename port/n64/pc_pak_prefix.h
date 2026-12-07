/*
 * pc_pak_prefix.h - a PC test of the N64's data path (tools/n64/build_pc_pak.py, gcc -include): the ordinary PC
 * port, but every game file comes out of the packed files in build/n64/fs through port/n64/discpak.c, exactly as on
 * the cartridge, music expansion included.
 */
#ifndef PC_PAK_PREFIX_H
#define PC_PAK_PREFIX_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "discpak.h"

#ifndef DISCPAK_IMPL
#define fopen(path, mode)           disc_fopen(path, mode)
#define fread(out, size, count, f)  disc_fread(out, size, count, f)
#define fwrite(p, size, count, f)   disc_fwrite(p, size, count, f)
#define fgetc(f)                    disc_fgetc(f)
#define fseek(f, off, whence)       disc_fseek(f, off, whence)
#define ftell(f)                    disc_ftell(f)
#define fclose(f)                   disc_fclose(f)
#define fputc(c, f)                 disc_fputc(c, f)
#define fflush(f)                   disc_fflush(f)
#endif

#endif
