/* discpak.h - the game's files on the N64, out of the cartridge (see discpak.c). Same calls as port/ds/discfile.h. */
#ifndef DISCPAK_H
#define DISCPAK_H

#include <stdio.h>
#include <stddef.h>

FILE *disc_fopen(const char *path, const char *mode);
FILE *disc_fmemopen(const void *data, size_t size);
size_t disc_fread(void *out, size_t size, size_t count, FILE *f);
int disc_fgetc(FILE *f);
int disc_fseek(FILE *f, long off, int whence);
long disc_ftell(FILE *f);
int disc_fclose(FILE *f);
int disc_fputc(int c, FILE *f);
int disc_fflush(FILE *f);
size_t disc_fwrite(const void *data, size_t size, size_t count, FILE *f);

/* Music sectors stay in their compact form (xa_codec.h) until something uses them: cdrtos.c calls this on a sector
   whose channel the play selected, before it reads the sound in it. The others (a stage's music file interleaves
   several tunes) are never expanded. */
void disc_sector_ready(unsigned char *sector);
#define DISC_SECTOR_READY(s) disc_sector_ready(s)

/* A music sector's own samples go with it (audio_n64.c, xa_codec.h's xa_compact_music): disc_sector_ready attaches
   them to the sector it expanded, and cdrtos.c tells where it copied that sector in the CD-i memory */
void audio_music_attach(const unsigned char *sector, const short *music);
void audio_music_copied(const unsigned char *from, const unsigned char *to);
#define DISC_SECTOR_COPIED(from, to) audio_music_copied(from, to)

/* The NVRAM (saved games and high scores): a block of memory; n64 code stores it in the cartridge's EEPROM */
#define NVR_SIZE 8192
extern unsigned char disc_nvr[NVR_SIZE];
extern unsigned disc_nvr_size;
extern void (*disc_nvr_changed)(void);   /* called when the game closes or flushes the save file */

#endif
