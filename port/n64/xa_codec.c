/*
 * xa_codec.c - CD-i 4-bit ADPCM encode/decode and the N64's compact music sectors (see xa_codec.h).
 * Plain C with no library calls: it builds into the PC packer and the N64 runtime alike.
 */
#include <string.h>

#include "xa_codec.h"

static const int K0[4] = { 0, 60, 115, 98 };
static const int K1[4] = { 0, 0, -52, -55 };

static int clamp16(int s) { return s < -32768 ? -32768 : s > 32767 ? 32767 : s; }

static int predict(const XaHist *h, int f) { return (h->h0 * K0[f] + h->h1 * K1[f] + 32) >> 6; }

/* The player's own formula: ((t << 12) >> shift) + prediction, written as a multiply for negative t */
static int reconstruct(int t, int shift, int pred) { return clamp16(((t * 4096) >> shift) + pred); }

unsigned long xa_clipped;      /* samples the decoder had to clamp (the speed report shows them) */

int xa_decode_sector(const uint8_t *p, int stereo, XaHist hist[2], int16_t *out)
{
    int g, k, j, n = 0;
    int16_t units[8][XA_UNIT];
    for (g = 0; g < XA_GROUPS; g++) {
        const uint8_t *grp = p + g * XA_GROUP_BYTES;
        for (k = 0; k < 8; k++) {
            int shift = grp[4 + k] & 0x0F, filt = (grp[4 + k] >> 4) & 3;
            XaHist *h = &hist[stereo ? (k & 1) : 0];
            for (j = 0; j < XA_UNIT; j++) {
                int nib = (grp[16 + j * 4 + (k >> 1)] >> ((k & 1) ? 4 : 0)) & 0x0F;
                int s = reconstruct(nib & 8 ? nib - 16 : nib, shift, predict(h, filt));
                if (s == 32767 || s == -32768) xa_clipped++;
                h->h1 = h->h0;
                h->h0 = s;
                units[k][j] = (int16_t)s;
            }
        }
        if (stereo) {
            for (k = 0; k < 8; k += 2)
                for (j = 0; j < XA_UNIT; j++) { out[n++] = units[k][j]; out[n++] = units[k + 1][j]; }
        } else {
            for (k = 0; k < 8; k++)
                for (j = 0; j < XA_UNIT; j++) out[n++] = units[k][j];
        }
    }
    return n;
}

/* Quantize one unit with a given filter and shift, as the decoder will rebuild it. Returns the squared error. */
static long long try_unit(const int16_t *in, XaHist h, int f, int shift, uint8_t *nib, XaHist *after)
{
    long long err = 0;
    int j, step_bits = 12 - shift;
    for (j = 0; j < XA_UNIT; j++) {
        int pred = predict(&h, f), r = in[j] - pred, t, s, d;
        t = step_bits > 0 ? (r + (1 << (step_bits - 1))) >> step_bits : r;
        t = t < -8 ? -8 : t > 7 ? 7 : t;
        s = reconstruct(t, shift, pred);
        d = in[j] - s;
        err += (long long)d * d;
        if (nib) nib[j] = (uint8_t)(t & 0x0F);
        h.h1 = h.h0;
        h.h0 = s;
    }
    if (after) *after = h;
    return err;
}

int xa_encode_unit(const int16_t *in, XaHist *h, uint8_t *nibbles)
{
    long long best = -1;
    int best_f = 0, best_s = 12, f;
    for (f = 0; f < 4; f++) {
        /* The residual from an ideal prediction tells the step size that fits; try it and one finer */
        int p1 = h->h1, p0 = h->h0, j, maxr = 0, s, k;
        for (j = 0; j < XA_UNIT; j++) {
            int r = in[j] - ((p0 * K0[f] + p1 * K1[f] + 32) >> 6);
            if (r < 0) r = -r;
            if (r > maxr) maxr = r;
            p1 = p0;
            p0 = in[j];
        }
        s = 12;
        while (s > 0 && (7 << (12 - s)) < maxr) s--;
        for (k = s; k <= s + 1 && k <= 12; k++) {
            long long e = try_unit(in, *h, f, k, 0, 0);
            if (best < 0 || e < best) { best = e; best_f = f; best_s = k; }
        }
    }
    try_unit(in, *h, best_f, best_s, nibbles, h);
    return best_f << 4 | best_s;
}

/* The N64's re-encode, at play time: the filter whose ideal prediction leaves the smallest residual, then its two
   step sizes, instead of all four filters (the packer's full search above). 4 times less work. */
static int encode_unit_fast(const int16_t *in, XaHist *h, uint8_t *nibbles)
{
    int best_f = 0, best_r = 0x7FFFFFFF, f, s, j;
    long long e0, e1;
    for (f = 0; f < 4; f++) {
        int p1 = h->h1, p0 = h->h0, maxr = 0;
        for (j = 0; j < XA_UNIT; j++) {
            int r = in[j] - ((p0 * K0[f] + p1 * K1[f] + 32) >> 6);
            if (r < 0) r = -r;
            if (r > maxr) maxr = r;
            p1 = p0;
            p0 = in[j];
        }
        if (maxr < best_r) { best_r = maxr; best_f = f; }
    }
    s = 12;
    while (s > 0 && (7 << (12 - s)) < best_r) s--;
    if (s < 12) {
        e0 = try_unit(in, *h, best_f, s, 0, 0);
        e1 = try_unit(in, *h, best_f, s + 1, 0, 0);
        if (e1 < e0) s++;
    }
    try_unit(in, *h, best_f, s, nibbles, h);
    return best_f << 4 | s;
}

void xa_compact_encode(const int16_t *in, XaHist *h, uint8_t *out)
{
    int u, j;
    for (u = 0; u < XA_COMPACT_UNITS; u++) {
        uint8_t nib[XA_UNIT], *o = out + u * 15;
        o[0] = (uint8_t)xa_encode_unit(in + u * XA_UNIT, h, nib);
        for (j = 0; j < XA_UNIT / 2; j++) o[1 + j] = (uint8_t)(nib[2 * j] | nib[2 * j + 1] << 4);
    }
}

void xa_decode_right(const uint8_t *p, XaHist *h, int16_t *out)
{
    int g, b, j, n = 0;
    for (g = 0; g < XA_GROUPS; g++) {
        const uint8_t *grp = p + g * XA_GROUP_BYTES;
        for (b = 0; b < 4; b++) {
            int k = 2 * b + 1, shift = grp[4 + k] & 0x0F, filt = (grp[4 + k] >> 4) & 3;
            if (!grp[4 + k] && !h->h0 && !h->h1) {   /* silent and nothing to carry on: the usual case */
                int any = 0;
                for (j = 0; j < XA_UNIT; j++) any |= grp[16 + j * 4 + b] & 0xF0;
                if (!any) { memset(out + n, 0, XA_UNIT * sizeof *out); n += XA_UNIT; continue; }
            }
            for (j = 0; j < XA_UNIT; j++) {
                int nib = grp[16 + j * 4 + b] >> 4;
                int s = reconstruct(nib & 8 ? nib - 16 : nib, shift, predict(h, filt));
                if (s == 32767 || s == -32768) xa_clipped++;
                h->h1 = h->h0;
                h->h0 = s;
                out[n++] = (int16_t)s;
            }
        }
    }
}

/* compact units -> 12.6 kHz -> 37.8 kHz, linear */
static void compact_to_wide(const uint8_t *in, XaExpand *st, int16_t *wide)
{
    int16_t mono[XA_COMPACT_SAMPLES];
    int u, j;
    for (u = 0; u < XA_COMPACT_UNITS; u++) {
        const uint8_t *o = in + u * 15;
        int shift = o[0] & 0x0F, f = (o[0] >> 4) & 3;
        for (j = 0; j < XA_UNIT; j++) {
            int nib = (o[1 + j / 2] >> ((j & 1) ? 4 : 0)) & 0x0F;
            int s = reconstruct(nib & 8 ? nib - 16 : nib, shift, predict(&st->dec, f));
            st->dec.h1 = st->dec.h0;
            st->dec.h0 = s;
            mono[u * XA_UNIT + j] = (int16_t)s;
        }
    }
    for (j = 0; j < XA_COMPACT_SAMPLES; j++) {
        int a = st->last, d = mono[j] - a;
        wide[3 * j] = (int16_t)(a + d / 3);
        wide[3 * j + 1] = (int16_t)(a + 2 * d / 3);
        wide[3 * j + 2] = mono[j];
        st->last = mono[j];
    }
}

void xa_compact_music(const uint8_t *in, XaExpand *st, int16_t *music, uint8_t *sector)
{
    int g, b;
    compact_to_wide(in, st, music);
    for (g = 0; g < XA_GROUPS; g++) {
        uint8_t *grp = sector + g * XA_GROUP_BYTES;
        memset(grp, 0, XA_GROUP_BYTES);
        for (b = 0; b < 4; b++) grp[4 + 2 * b] = XA_MUSIC_MARK;
        memcpy(grp, grp + 4, 4);                /* the parameters are stored twice: 0-3 = 4-7, 12-15 = 8-11 */
        memcpy(grp + 12, grp + 8, 4);
    }
}

int xa_music_marked(const uint8_t *sector)
{
    int g, b;
    for (g = 0; g < XA_GROUPS; g++)
        for (b = 0; b < 4; b++)
            if (sector[g * XA_GROUP_BYTES + 4 + 2 * b] != XA_MUSIC_MARK) return 0;
    return 1;
}

void xa_compact_expand(const uint8_t *in, XaExpand *st, uint8_t *sector)
{
    int16_t wide[XA_STEREO_FRAMES];
    int j, g, b;
    compact_to_wide(in, st, wide);
    /* A stereo group is 4 blocks of 28 frames; unit 2b is the left of block b and 2b+1 the right. The music goes
       left and the right stays silent (parameter 0, nibbles 0), as on the disc: the game ORs its sound effects into
       the right units (cd_mix), which only works over silence, and the player sends both sides to both speakers */
    for (g = 0; g < XA_GROUPS; g++) {
        uint8_t *grp = sector + g * XA_GROUP_BYTES;
        for (b = 0; b < 4; b++) {
            uint8_t nib[XA_UNIT];
            int param = encode_unit_fast(wide + (g * 4 + b) * XA_UNIT, &st->enc, nib);
            grp[4 + 2 * b] = (uint8_t)param;
            grp[5 + 2 * b] = 0;
            for (j = 0; j < XA_UNIT; j++) grp[16 + j * 4 + b] = nib[j];
        }
        memcpy(grp, grp + 4, 4);                /* the parameters are stored twice: 0-3 = 4-7, 12-15 = 8-11 */
        memcpy(grp + 12, grp + 8, 4);
    }
}
