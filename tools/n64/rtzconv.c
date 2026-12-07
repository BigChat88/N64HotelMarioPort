/*
 * rtzconv.c - first step of packing a real-time file (.rtf, raw 2352-byte sectors) for the N64 cartridge.
 * Built and run on the PC by tools/build_n64.py; tools/n64/pack.py then compresses what it writes.
 *
 * Usage: rtzconv <in.rtf> <out.sec>
 *
 * Writes one record per sector: subheader (4 bytes: file, channel, submode, coding), kind (1 byte), payload length
 * (2 bytes, big-endian), payload. Kinds:
 *   0  the sector's 2324 bytes after the subheader, trailing zeros left out (data, video, other audio, empty)
 *   1  a 37.8 kHz stereo music sector, compact: mono, 12.6 kHz, 360 bytes (port/n64/xa_codec.h)
 * The sync, the header and the error codes are left out: the game only reads the subheader and the payload.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../../port/n64/xa_codec.h"

#define RAW 2352
#define PAYLOAD 2324
#define TAPS 47                         /* low-pass before keeping one sample in three */

static float fir[TAPS];

/* Windowed sinc (Blackman), cut at 5.6 kHz of 37.8, just under the 6.3 kHz the 12.6 kHz rate can carry */
static void make_fir(void)
{
    const double pi = 3.14159265358979, fc = 5600.0 / 37800.0;
    double sum = 0;
    int i;
    for (i = 0; i < TAPS; i++) {
        double x = i - (TAPS - 1) / 2.0, w = 0.42 - 0.5 * cos(2 * pi * i / (TAPS - 1)) + 0.08 * cos(4 * pi * i / (TAPS - 1));
        fir[i] = (float)((x == 0 ? 2 * fc : sin(2 * pi * fc * x) / (pi * x)) * w);
        sum += fir[i];
    }
    for (i = 0; i < TAPS; i++) fir[i] = (float)(fir[i] / sum);
}

static void put_record(FILE *o, const uint8_t *sub, int kind, const uint8_t *p, int len)
{
    uint8_t h[7] = { sub[0], sub[1], sub[2], sub[3], (uint8_t)kind, (uint8_t)(len >> 8), (uint8_t)len };
    fwrite(h, 1, 7, o);
    fwrite(p, 1, (size_t)len, o);
}

int main(int argc, char **argv)
{
    static XaHist dec[32][2], enc[32];
    static double level[32][2];          /* each side's level per channel, smoothed */
    static float hist[32][TAPS - 1];    /* the channel's last 37.8 kHz mono samples, for the decimation filter */
    uint8_t s[RAW];
    FILE *in, *out;
    long sectors = 0, compact = 0;
    if (argc != 3) { fprintf(stderr, "usage: rtzconv in.rtf out.sec\n"); return 2; }
    make_fir();
    if (!(in = fopen(argv[1], "rb")) || !(out = fopen(argv[2], "wb"))) { perror("rtzconv"); return 1; }
    while (fread(s, 1, RAW, in) == RAW) {
        const uint8_t *sub = s + 16;
        int ch = sub[1] & 31, sm = sub[2], ci = sub[3];
        sectors++;
        if ((sm & 0x04) && (ci & 0x3F) == 0x01) {
            int16_t frames[XA_STEREO_FRAMES * 2], small[XA_COMPACT_SAMPLES];
            float mono[TAPS - 1 + XA_STEREO_FRAMES];
            uint8_t c[XA_COMPACT_BYTES];
            int i, t;
            xa_decode_sector(s + 24, 1, dec[ch], frames);
            /* the channel's last TAPS - 1 samples, then this sector's, mixed to mono */
            memcpy(mono, hist[ch], sizeof hist[ch]);
            /* Weighted by each side's level, kept from sector to sector: the stages' music is on the left alone
               (the right is silent), and an average would halve it */
            {
                double el = 1, er = 1;
                float wl, wr;
                for (i = 0; i < XA_STEREO_FRAMES; i++) {
                    el += (double)frames[2 * i] * frames[2 * i];
                    er += (double)frames[2 * i + 1] * frames[2 * i + 1];
                }
                level[ch][0] = level[ch][0] * 0.9 + sqrt(el) * 0.1;
                level[ch][1] = level[ch][1] * 0.9 + sqrt(er) * 0.1;
                wl = (float)(level[ch][0] / (level[ch][0] + level[ch][1]));
                wr = 1.0f - wl;
                for (i = 0; i < XA_STEREO_FRAMES; i++) mono[TAPS - 1 + i] = frames[2 * i] * wl + frames[2 * i + 1] * wr;
            }
            memcpy(hist[ch], mono + XA_STEREO_FRAMES, sizeof hist[ch]);
            for (i = 0; i < XA_COMPACT_SAMPLES; i++) {
                float acc = 0;
                for (t = 0; t < TAPS; t++) acc += fir[t] * mono[i * XA_COMPACT_RATIO + t];
                small[i] = (int16_t)(acc < -32768 ? -32768 : acc > 32767 ? 32767 : acc);
            }
            xa_compact_encode(small, &enc[ch], c);
            put_record(out, sub, 1, c, XA_COMPACT_BYTES);
            compact++;
        } else {
            int len = PAYLOAD;
            while (len && !s[24 + len - 1]) len--;
            put_record(out, sub, 0, s + 24, len);
        }
    }
    fclose(in);
    if (fclose(out)) { perror("rtzconv"); return 1; }
    printf("%s: %ld sectors, %ld music sectors made compact\n", argv[1], sectors, compact);
    return 0;
}
