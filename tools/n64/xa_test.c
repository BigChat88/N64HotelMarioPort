/*
 * xa_test.c - check the N64's music path on the PC: every music sector of a real-time file goes through what the
 * packer does (tools/n64/rtzconv.c's .sec records) and what the N64 does (xa_compact_expand), then through the
 * player's decoder. Reports the signal-to-noise ratio against the original disc sector, per channel, and writes the
 * chosen channel's result as a WAV (37.8 kHz stereo) to listen to.
 *
 * Usage: xa_test <in.rtf> <in.sec> <channel> <out.wav>
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../port/n64/xa_codec.h"

#define RAW 2352

static void le32(FILE *f, unsigned v) { unsigned char b[4] = { v, v >> 8, v >> 16, v >> 24 }; fwrite(b, 1, 4, f); }
static void le16(FILE *f, unsigned v) { unsigned char b[2] = { v, v >> 8 }; fwrite(b, 1, 2, f); }

int main(int argc, char **argv)
{
    static XaHist orig[32][2], back[32][2];
    static XaExpand ex[32];
    static double sig[32], noise[32];
    static int16_t *ref, *got;              /* the chosen channel, for the delay search */
    size_t n = 0, cap = 1 << 22;
    uint8_t s[RAW], rec[7], payload[2400], sector[XA_SECTOR_BYTES];
    int16_t a[XA_STEREO_FRAMES * 2], b[XA_STEREO_FRAMES * 2];
    FILE *rtf, *sec, *wav;
    int want, c, i;
    unsigned frames = 0;
    if (argc != 5) { fprintf(stderr, "usage: xa_test in.rtf in.sec channel out.wav\n"); return 2; }
    rtf = fopen(argv[1], "rb");
    sec = fopen(argv[2], "rb");
    want = atoi(argv[3]);
    wav = fopen(argv[4], "wb");
    if (!rtf || !sec || !wav) { perror("xa_test"); return 1; }
    fseek(wav, 44, SEEK_SET);
    while (fread(s, 1, RAW, rtf) == RAW && fread(rec, 1, 7, sec) == 7) {
        int len = rec[5] << 8 | rec[6], ch = rec[1] & 31;
        fread(payload, 1, (size_t)len, sec);
        if (rec[4] != 1) continue;
        xa_decode_sector(s + 24, 1, orig[ch], a);
        xa_compact_expand(payload, &ex[ch], sector);
        xa_decode_sector(sector, 1, back[ch], b);
        for (i = 0; i < XA_STEREO_FRAMES; i++) {
            double m = (a[2 * i] + a[2 * i + 1]) * 0.5, d = m - b[2 * i];
            sig[ch] += m * m;
            noise[ch] += d * d;
        }
        if (ch == want) {
            if (!ref) { ref = malloc(cap * 2); got = malloc(cap * 2); }
            for (i = 0; i < XA_STEREO_FRAMES && n < cap; i++, n++) {
                ref[n] = (int16_t)((a[2 * i] + a[2 * i + 1]) >> 1);
                got[n] = b[2 * i];
            }
            fwrite(b, 2, XA_STEREO_FRAMES * 2, wav);
            frames += XA_STEREO_FRAMES;
        }
    }
    for (c = 0; c < 32; c++)
        if (sig[c] > 0) printf("channel %2d: SNR %.1f dB\n", c, 10 * log10(sig[c] / (noise[c] + 1)));
    if (n > 100) {          /* the low-pass delays the music a little: compare at the best lag */
        int lag, best = 0;
        double bs = -1e9;
        for (lag = 0; lag < 60; lag++) {
            double sg = 0, nz = 0;
            size_t k;
            for (k = 0; k + lag < n; k++) {
                double d = ref[k] - got[k + lag];
                sg += (double)ref[k] * ref[k];
                nz += d * d;
            }
            if (10 * log10(sg / (nz + 1)) > bs) { bs = 10 * log10(sg / (nz + 1)); best = lag; }
        }
        printf("channel %d aligned: SNR %.1f dB at a lag of %d samples\n", want, bs, best);
    }
    fseek(wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, wav); le32(wav, 36 + frames * 4); fwrite("WAVEfmt ", 1, 8, wav); le32(wav, 16);
    le16(wav, 1); le16(wav, 2); le32(wav, 37800); le32(wav, 37800 * 4); le16(wav, 4); le16(wav, 16);
    fwrite("data", 1, 4, wav); le32(wav, frames * 4);
    fclose(wav);
    return 0;
}
