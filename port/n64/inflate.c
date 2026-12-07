/*
 * inflate.c - a small decoder for raw deflate streams (RFC 1951), for the chunks tools/n64/pack.py writes.
 * One call decodes a whole chunk from memory to memory, so there is no window to keep between calls.
 * Plain C, no library calls: it builds for the N64 and for tests on the PC alike.
 */
#include <stdint.h>
#include <string.h>

#include "inflate.h"

#define FAST_BITS 9

typedef struct {
    uint16_t count[16];         /* codes of each length */
    uint16_t symbol[288];       /* symbols, ordered by code */
    uint16_t fast[1 << FAST_BITS];  /* next FAST_BITS input bits -> symbol << 4 | length; 0 = longer code */
} Huff;

typedef struct {
    const uint8_t *in, *in_end;
    uint32_t bits;
    int nbits;
    uint8_t *out, *out_start, *out_end;
} State;

static int need(State *s, int n)
{
    while (s->nbits < n) {
        if (s->in >= s->in_end) return 0;
        s->bits |= (uint32_t)*s->in++ << s->nbits;
        s->nbits += 8;
    }
    return 1;
}

static int getbits(State *s, int n)
{
    int v;
    if (!n) return 0;
    if (!need(s, n)) return -1;
    v = (int)(s->bits & ((1u << n) - 1));
    s->bits >>= n;
    s->nbits -= n;
    return v;
}

static int build(Huff *h, const uint8_t *lengths, int n)
{
    uint16_t offs[16];
    int i;
    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = (uint16_t)(offs[i] + h->count[i]);
    for (i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (uint16_t)i;
    /* The lookup table: codes come most significant bit first, the input least significant first, so each code
       is reversed and repeated over every value of the bits after it */
    memset(h->fast, 0, sizeof h->fast);
    {
        int len, code = 0, index = 0;
        for (len = 1; len <= FAST_BITS; len++) {
            int k;
            for (k = 0; k < h->count[len]; k++, code++, index++) {
                int rev = 0, b, fill;
                for (b = 0; b < len; b++) rev |= ((code >> b) & 1) << (len - 1 - b);
                for (fill = rev; fill < (1 << FAST_BITS); fill += 1 << len)
                    h->fast[fill] = (uint16_t)(h->symbol[index] << 4 | len);
            }
            code <<= 1;
        }
    }
    return 0;
}

/* Canonical codes are read one bit at a time, most significant first */
static int decode(State *s, const Huff *h)
{
    int code = 0, first = 0, index = 0, len;
    uint16_t e;
    while (s->nbits < FAST_BITS && s->in < s->in_end) {   /* near the end there may be fewer: missing bits read 0 */
        s->bits |= (uint32_t)*s->in++ << s->nbits;
        s->nbits += 8;
    }
    e = h->fast[s->bits & ((1u << FAST_BITS) - 1)];
    if (e && (e & 15) <= s->nbits) {
        s->bits >>= e & 15;
        s->nbits -= e & 15;
        return e >> 4;
    }
    for (len = 1; len < 16; len++) {
        int b = getbits(s, 1), count;
        if (b < 0) return -1;
        code |= b;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const uint16_t LBASE[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
                                    115, 131, 163, 195, 227, 258 };
static const uint8_t LEXTRA[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t DBASE[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                    1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t DEXTRA[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                    13, 13 };

static int codes(State *s, const Huff *lit, const Huff *dist)
{
    for (;;) {
        int sym = decode(s, lit);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->out >= s->out_end) return -1;
            *s->out++ = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            int len, d, e;
            sym -= 257;
            if (sym >= 29 || (e = getbits(s, LEXTRA[sym])) < 0) return -1;
            len = LBASE[sym] + e;
            if ((sym = decode(s, dist)) < 0 || sym >= 30 || (e = getbits(s, DEXTRA[sym])) < 0) return -1;
            d = DBASE[sym] + e;
            if (d > s->out - s->out_start || len > s->out_end - s->out) return -1;
            while (len--) { *s->out = s->out[-d]; s->out++; }
        }
    }
}

static int fixed(State *s)
{
    static Huff lit, dist;
    static int made;
    if (!made) {
        uint8_t l[288];
        int i;
        for (i = 0; i < 144; i++) l[i] = 8;
        for (; i < 256; i++) l[i] = 9;
        for (; i < 280; i++) l[i] = 7;
        for (; i < 288; i++) l[i] = 8;
        build(&lit, l, 288);
        for (i = 0; i < 30; i++) l[i] = 5;
        build(&dist, l, 30);
        made = 1;
    }
    return codes(s, &lit, &dist);
}

static int dynamic(State *s)
{
    static const uint8_t ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    Huff lit, dist, lencode;
    uint8_t lengths[320];
    int nlen = getbits(s, 5), ndist = getbits(s, 5), ncode = getbits(s, 4), i;
    if (nlen < 0 || ndist < 0 || ncode < 0) return -1;
    nlen += 257;
    ndist += 1;
    ncode += 4;
    if (nlen > 286 || ndist > 30) return -1;
    memset(lengths, 0, 19);
    for (i = 0; i < ncode; i++) {
        int v = getbits(s, 3);
        if (v < 0) return -1;
        lengths[ORDER[i]] = (uint8_t)v;
    }
    build(&lencode, lengths, 19);
    for (i = 0; i < nlen + ndist;) {
        int sym = decode(s, &lencode), rep, v = 0;
        if (sym < 0) return -1;
        if (sym < 16) { lengths[i++] = (uint8_t)sym; continue; }
        if (sym == 16) {
            if (!i) return -1;
            v = lengths[i - 1];
            rep = getbits(s, 2);
            if (rep < 0) return -1;
            rep += 3;
        } else if (sym == 17) {
            if ((rep = getbits(s, 3)) < 0) return -1;
            rep += 3;
        } else {
            if ((rep = getbits(s, 7)) < 0) return -1;
            rep += 11;
        }
        if (i + rep > nlen + ndist) return -1;
        while (rep--) lengths[i++] = (uint8_t)v;
    }
    build(&lit, lengths, nlen);
    build(&dist, lengths + nlen, ndist);
    return codes(s, &lit, &dist);
}

long inflate_raw(const void *in, unsigned long in_size, void *out, unsigned long out_size)
{
    State s;
    int last;
    s.in = in;
    s.in_end = s.in + in_size;
    s.bits = 0;
    s.nbits = 0;
    s.out = s.out_start = out;
    s.out_end = s.out + out_size;
    do {
        int type, err;
        if ((last = getbits(&s, 1)) < 0 || (type = getbits(&s, 2)) < 0) return -1;
        if (type == 0) {
            unsigned len;
            /* stored: skip to the byte boundary. decode() reads ahead, so whole bytes it took go back first. */
            s.in -= s.nbits >> 3;
            s.bits = 0;
            s.nbits = 0;
            if (s.in_end - s.in < 4) return -1;
            len = (unsigned)(s.in[0] | s.in[1] << 8);
            s.in += 4;
            if ((unsigned long)(s.in_end - s.in) < len || (unsigned long)(s.out_end - s.out) < len) return -1;
            memcpy(s.out, s.in, len);
            s.in += len;
            s.out += len;
            err = 0;
        } else if (type == 1) {
            err = fixed(&s);
        } else if (type == 2) {
            err = dynamic(&s);
        } else {
            return -1;
        }
        if (err) return -1;
    } while (!last);
    return (long)(s.out - s.out_start);
}
