/*
 * xa_codec.h - CD-i 4-bit ADPCM (levels B and C) encode/decode, shared by the N64 packer (tools/n64/rtzconv.c,
 * on the PC) and the N64 runtime (port/n64/discpak.c).
 *
 * The N64 cartridge holds 64 MB; the disc's music is 188 MB of 37.8 kHz stereo ADPCM. The game copies that music
 * into its sound map and mixes its sound effects into the ADPCM itself (cd_mix), so what reaches memory must stay a
 * real Level B stereo sector. The packer therefore stores each such sector "compact": mono, 12.6 kHz, 24 units of
 * 28 samples (360 bytes, a sixth), and the N64 decodes it as it reads it (triple rate) into the music's samples, which
 * the player takes as they are, and a valid 2304-byte stereo sector for the game: its left units marked silent, its
 * right ones silent, as on the disc, for the game's effects (xa_compact_music).
 */
#ifndef XA_CODEC_H
#define XA_CODEC_H

#include <stdint.h>

#define XA_GROUPS        18
#define XA_GROUP_BYTES   128
#define XA_SECTOR_BYTES  (XA_GROUPS * XA_GROUP_BYTES)   /* 2304 */
#define XA_UNIT          28
#define XA_STEREO_FRAMES (XA_GROUPS * 4 * XA_UNIT)      /* 2016 frames in a stereo sector */
#define XA_COMPACT_RATIO 3                              /* 37.8 kHz / 12.6 kHz */
#define XA_COMPACT_SAMPLES (XA_STEREO_FRAMES / XA_COMPACT_RATIO)   /* 672 */
#define XA_COMPACT_UNITS (XA_COMPACT_SAMPLES / XA_UNIT) /* 24 */
#define XA_COMPACT_BYTES (XA_COMPACT_UNITS * 15)        /* 360: a parameter byte and 14 data bytes per unit */

typedef struct {
    int h0, h1;                 /* decoder history: the two last reconstructed samples */
} XaHist;

typedef struct {
    XaHist dec;                 /* decoding the compact units */
    XaHist enc;                 /* what the player's decoder will hold after our encoded units */
    int last;                   /* last 12.6 kHz sample, for the interpolation across sectors */
} XaExpand;

/* Decode one Level B/C sector (18 sound groups). stereo: out gets interleaved L/R frames (2016 of them);
   mono: 4032 samples. hist[0] is left (or mono), hist[1] right. Returns the number of int16 written. */
int xa_decode_sector(const uint8_t *p, int stereo, XaHist hist[2], int16_t *out);

/* Encode 28 samples as one unit: returns the parameter byte (filter << 4 | shift), writes 28 nibbles (0-15). */
int xa_encode_unit(const int16_t *in, XaHist *h, uint8_t *nibbles);

/* Packer: 672 mono samples at 12.6 kHz -> 360 compact bytes */
void xa_compact_encode(const int16_t *in, XaHist *h, uint8_t *out);

/* 360 compact bytes -> a 2304-byte Level B stereo sector (the music left, the right silent). The N64 used this until
   it cost a stage 15% of the CPU (encoding again what the player decodes at once); tools/n64/xa_test.c checks it. */
void xa_compact_expand(const uint8_t *in, XaExpand *st, uint8_t *sector);

/* N64: 360 compact bytes -> the music itself (2016 samples at 37.8 kHz) and a Level B stereo sector that is silent,
   its left units marked with the parameter XA_MUSIC_MARK. That sector is what the game gets (it ORs its effects
   into the right units, cd_mix), and the player takes the music from the samples instead of the left units, as long
   as the marks are there (audio_n64.c). */
#define XA_MUSIC_MARK 0x0C          /* filter 0, shift 12: decodes to silence like 0, which the game's own data uses */
void xa_compact_music(const uint8_t *in, XaExpand *st, int16_t *music, uint8_t *sector);
int xa_music_marked(const uint8_t *sector);

/* Only the right units of a Level B/C stereo sector: 2016 samples */
void xa_decode_right(const uint8_t *p, XaHist *h, int16_t *out);

#endif
