/*
 * inflate.c - a small decoder for raw deflate streams (RFC 1951), for the chunks tools/n64/pack.py writes.
 * One call decodes a whole chunk from memory to memory, so there is no window to keep between calls.
 * Plain C, no library calls: it builds for the N64 and for tests on the PC alike.
 *
 * The stages stream video and sound that hardly compress, so most of a chunk is literals: the main loop keeps the
 * input bits in a 64-bit word in registers, fills it a byte at a time only when a whole symbol (with its extra bits
 * and a distance) might not fit any more, and looks codes of up to 10 bits up in one step. (Reading bit by bit
 * through function calls, a chunk took 9 ms on the N64, long enough to make the stages miss a frame.)
 */
#include <stdint.h>
#include <string.h>

#include "inflate.h"

#define FAST_BITS 10
#define FAST_MASK ((1u << FAST_BITS) - 1)
#define MAX_OVER 8                  /* zero bytes read past the end: more than the lookahead means damaged data */

typedef struct {
    uint16_t count[16];         /* codes of each length */
    uint16_t symbol[288];       /* symbols, ordered by code */
    uint16_t fast[1 << FAST_BITS];  /* next FAST_BITS input bits -> symbol << 4 | length; 0 = longer code */
} Huff;

typedef struct {
    const uint8_t *in, *in_end;
    uint64_t bits;              /* input bits, the next one lowest */
    int nbits;
    int over;                   /* zero bytes put in the bits past the end of the input */
    uint8_t *out, *out_start, *out_end;
} State;

/* Up to 57 bits or more in the word; past the end of the input, zeros (counted: they must never be used) */
#define REFILL(in, in_end, bits, nbits, over)                                         \
    while ((nbits) <= 56) {                                                           \
        if ((in) < (in_end)) (bits) |= (uint64_t)*(in)++ << (nbits);                  \
        else (over)++;                                                                \
        (nbits) += 8;                                                                 \
    }

static int getbits(State *s, int n)
{
    int v;
    if (s->nbits < n) {
        REFILL(s->in, s->in_end, s->bits, s->nbits, s->over);
        if (s->over > MAX_OVER) return -1;
    }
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

/* A code longer than FAST_BITS (or none): canonical codes, one bit at a time, most significant first. The word
   holds 15 bits or more. */
static int decode_slow(const Huff *h, uint64_t *bits, int *nbits)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int count;
        code |= (int)(*bits & 1);
        *bits >>= 1;
        (*nbits)--;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

#define DECODE(h, bits, nbits, sym)                                                   \
    do {                                                                              \
        uint32_t e_ = (h)->fast[(uint32_t)(bits) & FAST_MASK];                        \
        if (e_) {                                                                     \
            (bits) >>= e_ & 15;                                                       \
            (nbits) -= (int)(e_ & 15);                                                \
            (sym) = (int)(e_ >> 4);                                                   \
        } else {                                                                      \
            (sym) = decode_slow((h), &(bits), &(nbits));                              \
        }                                                                             \
    } while (0)

static int decode(State *s, const Huff *h)
{
    int sym;
    if (s->nbits < 15) {
        REFILL(s->in, s->in_end, s->bits, s->nbits, s->over);
        if (s->over > MAX_OVER) return -1;
    }
    DECODE(h, s->bits, s->nbits, sym);
    return sym;
}

static const uint16_t LBASE[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
                                    115, 131, 163, 195, 227, 258 };
static const uint8_t LEXTRA[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t DBASE[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                    1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t DEXTRA[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                    13, 13 };

/* The symbols of one block, until its end code. The state is kept in locals (registers) and put back at the end. */
static int codes(State *s, const Huff *lit, const Huff *dist)
{
    const uint8_t *in = s->in, *in_end = s->in_end;
    uint64_t bits = s->bits;
    int nbits = s->nbits, over = s->over, ok = 0;
    uint8_t *out = s->out, *const out_start = s->out_start, *const out_end = s->out_end;
    for (;;) {
        int sym, len, d, e;
        /* a literal/length code (15), its extra bits (5), a distance code (15) and its extra bits (13): 48 */
        if (nbits < 48) {
            REFILL(in, in_end, bits, nbits, over);
            if (over > MAX_OVER) break;
        }
        DECODE(lit, bits, nbits, sym);
        if (sym < 256) {
            if (sym < 0 || out >= out_end) break;
            *out++ = (uint8_t)sym;
            continue;
        }
        if (sym == 256) { ok = 1; break; }
        sym -= 257;
        if (sym >= 29) break;
        e = LEXTRA[sym];
        len = LBASE[sym] + (int)((uint32_t)bits & ((1u << e) - 1));
        bits >>= e;
        nbits -= e;
        DECODE(dist, bits, nbits, sym);
        if (sym < 0 || sym >= 30) break;
        e = DEXTRA[sym];
        d = DBASE[sym] + (int)((uint32_t)bits & ((1u << e) - 1));
        bits >>= e;
        nbits -= e;
        if (d > out - out_start || len > out_end - out) break;
        {
            const uint8_t *from = out - d;
            while (len--) *out++ = *from++;
        }
    }
    s->in = in;
    s->bits = bits;
    s->nbits = nbits;
    s->over = over;
    s->out = out;
    return ok ? 0 : -1;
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
    static Huff lit, dist, lencode;     /* 2 KB each: off the stack */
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
    s.over = 0;
    s.out = s.out_start = out;
    s.out_end = s.out + out_size;
    do {
        int type, err;
        if ((last = getbits(&s, 1)) < 0 || (type = getbits(&s, 2)) < 0) return -1;
        if (type == 0) {
            unsigned len;
            int back;
            /* stored: skip to the byte boundary; the whole bytes still in the word go back to the input (not
               the zeros put in past its end) */
            s.bits >>= s.nbits & 7;
            s.nbits -= s.nbits & 7;
            back = s.nbits / 8 - s.over;
            if (back < 0) return -1;
            s.in -= back;
            s.bits = 0;
            s.nbits = 0;
            s.over = 0;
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
    if (s.nbits < s.over * 8) return -1;    /* the last symbols used bits past the end of the input */
    return (long)(s.out - s.out_start);
}
