/*
 * display_n64.c - the CD-i picture on the N64, composed by the RDP.
 *
 * The video interface is set to 384 x 240, the CD-i's own width, and stretches it to the TV's 4:3 by itself: lines
 * 2-241 of the CD-i's 280 (the TV crop, as on the PC) are shown one to one.
 *
 * The CPU follows the display tables (display.c's own code, the same steps as render_core) and prepares each
 * plane's lines; the RDP draws:
 *   CLUT7 / CLUT8 / CLUT4 / RL7 lines   the colour indices, copied (or run-length decoded) into an 8-bit picture per
 *                                       plane, drawn as a CI8 texture with a TLUT
 *   DYUV lines (full-colour stills)     decoded to 16-bit colour, once: a line is kept while it stays the same
 *   the CLUT                            the TLUT, plane A in 0-127 and plane B in 128-255 as on the CD-i
 *   colour key (transparency)           the alpha bit of each colour, tested by the RDP's alpha compare
 *   brightness (fades)                  applied to the colours
 *   plane order, backdrop               drawing order, and a fill first
 *   mixing (MCD212 0xC1 bit 23 clear)   the second plane added to the first by the blender (the Philips logo's
 *                                       cross-fade); the RDP's sum wraps instead of saturating, which a cross-fade
 *                                       doesn't reach
 * When the tables change the set-up partway down the picture, the lines from there on get a segment of their own.
 */
#include "n64_libdragon.h"
#include <malloc.h>

#include "../display.c"

#define TOP_LINE 2
#define SHOW_H 240
#define END_LINE (TOP_LINE + SHOW_H)
#define MAX_SEG 32

enum { K_EMPTY, K_INDEX, K_COLOUR, K_YUV };  /* K_YUV: a colour line the RDP converts from YUV */

typedef struct {
    uint16_t tlut[2][256];          /* RGBA5551; alpha 0 = see-through */
    uint32_t order, backdrop, mix;
    uint32_t icf[2];                /* brightness 0..63, applied to colour lines by the RDP */
} Seg;

typedef struct {                    /* what a kept colour line was made from */
    uint32_t addr, used, start, coding, valid, yuv;
    uint32_t transp_ctl, transp, mask, transp_set;   /* the colour key's set-up, whole: a hash of it could collide */
} LineKey;

unsigned n64_mario_calls;
static uint8_t idx[2][SHOW_H][W] __attribute__((aligned(16)));
static uint16_t (*colour)[SHOW_H][W];   /* [2]: colour lines, allocated on first use */
static LineKey colour_key[2][SHOW_H];
static Seg segs[MAX_SEG] __attribute__((aligned(16)));
static Seg cand __attribute__((aligned(16)));
static uint8_t kind[2][SHOW_H];
static int8_t seg_of[SHOW_H];
static uint8_t row_new[2][SHOW_H];  /* the row's line was decoded again for this picture: written back for the RDP */
static int nseg;
static int messages;                /* START + Z: the status line */
static char stop_text[64];
static unsigned long fps_from, fps_frames, fps_shown;

/* A picture starts with a fill of the backdrop (black, mostly). libdragon hands back a frame buffer as soon as the
   flip lets it go, which can be while the VI is still showing it for the rest of that field: drawing into it then
   showed as black lines across the screen (the same as in the GTA2 port's menu). So each buffer's last field on
   screen is noted at every VI interrupt, and a buffer is drawn into only once the next field has begun. */
#define VI_ORIGIN_REG ((volatile uint32_t *)0xA4400004)
#define FB_SEEN_N 4
static volatile uint32_t vblanks;
static struct { uint32_t origin; volatile uint32_t last; } fb_seen[FB_SEEN_N];

static void vblank_tick(void)
{
    uint32_t now = ++vblanks, origin = *VI_ORIGIN_REG & 0xFFFFFFu;
    int i;
    for (i = 0; i < FB_SEEN_N; i++)
        if (fb_seen[i].origin == origin || fb_seen[i].origin == 0) {
            fb_seen[i].origin = origin;
            fb_seen[i].last = now;
            return;
        }
}

static void wait_buffer_free(surface_t *fb)
{
    uint32_t origin = (uint32_t)PhysicalAddr(fb->buffer) & 0xFFFFFFu;
    int i;
    for (i = 0; i < FB_SEEN_N; i++)
        if (fb_seen[i].origin == origin) {
            while (vblanks == fb_seen[i].last) { }
            break;
        }
}

void display_n64_init(void)
{
    display_init((resolution_t){ W, SHOW_H, false }, DEPTH_16_BPP, 3, GAMMA_NONE, FILTERS_RESAMPLE);
    rdpq_init();
    register_VI_handler(vblank_tick);
}

/* -1 = toggle; n64_exit turns it on to show why the game stopped */
void display_n64_messages(int on)
{
    messages = on < 0 ? !messages : on;
    if (on > 0 && !stop_text[0]) snprintf(stop_text, sizeof stop_text, "The game stopped.");
}

static uint16_t c16(uint32_t c, int opaque)
{
    return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07C0) | ((c >> 2) & 0x003E) | (opaque ? 1 : 0));
}

/* The plane's 256 colours as draw_line would show them: which CLUT entry each byte picks, the colour key, the
   brightness */
static void make_tlut(int p, uint16_t *t)
{
    int coding = vs.coding[p], clut_off = p ? 128 : 0, icf = vs.icf[p], b, rl = plane_rl[p] && coding != 5;
    uint32_t cond = vs.transp_set ? (vs.transp_ctl >> (p ? 8 : 0)) & 0xF : 8;
    uint32_t care = ~vs.mask[p] & 0xFCFCFC, key = vs.transp[p] & care;
    int keyed = (cond & 7) == 1 || (cond & 7) == 5 || (cond & 7) == 6, inv = (cond & 8) != 0;
    int fixed = ((cond & 7) == 0) == inv;
    for (b = 0; b < 256; b++) {
        uint32_t c;
        int op;
        if (rl) c = vs.clut[clut_off + (b & 0x7F)];
        else if (coding == 0xB) c = vs.clut[clut_off + (b & 15)];
        else if (coding == 1) c = vs.clut[b];
        else c = vs.clut[clut_off + (b & 127)];
        op = keyed ? ((c & care) == key) == inv : fixed;
        if (icf < 63) {
            uint32_t r = ((c >> 16) & 255) * (uint32_t)icf / 63, g = ((c >> 8) & 255) * (uint32_t)icf / 63,
                     bl = (c & 255) * (uint32_t)icf / 63;
            c = r << 16 | g << 8 | bl;
        }
        t[b] = c16(c, op);
    }
}

static int line_empty(int p)
{
    uint32_t a = vs.line_addr[p];
    return !a || !vs.coding[p] || (plane_end[p] && a >= plane_end[p]);
}

/* Index lines: CLUT and run-length data that lies inside the CD-i memory. The rest (DYUV, or a line running off
   the end of the memory) is drawn in colour by draw_line. */
static int line_kind(int p)
{
    if (line_empty(p)) return K_EMPTY;
    if (plane_rl[p] && vs.coding[p] != 5) return K_INDEX;
    if (vs.coding[p] == 5) return K_COLOUR;
    return (vs.line_addr[p] & RAM_MASK) + W <= RAM_SIZE ? K_INDEX : K_COLOUR;
}

/* A byte of the CD-i memory: RAM_MASK reaches past the N64's smaller copy of it, which reads as zeros */
static inline int ram_byte(uint32_t a)
{
    a &= RAM_MASK;
    return a < RAM_SIZE ? RAM[a] : 0;
}

/* One line of a plane into its index picture (out = 0: only count the bytes, for lines not shown). Returns the
   bytes the line used, as draw_line does. */
static uint32_t index_line(int p, uint8_t *out)
{
    uint32_t a = vs.line_addr[p];
    int coding = vs.coding[p], x;
    if (line_empty(p)) return 0;
    if (plane_rl[p] && coding != 5) {
        /* (pair) run-length: most runs are a pixel or a few, so no memset per run; the source read straight while
           the line can't reach the end of the memory (2 bytes a pixel at most) */
        uint32_t s = a & RAM_MASK;
        if (s + 2 * W <= RAM_SIZE) {
            const uint8_t *src = RAM + s, *start = src;
            x = 0;
            if (!out) {
                while (x < W) {
                    int b = *src++, n = 1;
                    if (b & 0x80) { n = *src++; if (!n || x + n > W) n = W - x; }
                    x += n;
                }
            } else {
                uint8_t *o = out, *end = out + W;
                while (o < end) {
                    int b = *src++;
                    if (b & 0x80) {
                        int n = *src++;
                        uint8_t v = (uint8_t)(b & 0x7F), *stop;
                        if (!n || n > end - o) n = (int)(end - o);
                        stop = o + n;
                        if (n >= 16) { memset(o, v, (size_t)n); o = stop; }
                        else while (o < stop) *o++ = v;
                    } else {
                        *o++ = (uint8_t)b;
                    }
                }
            }
            return (uint32_t)(src - start);
        }
        s = a;
        x = 0;
        while (x < W) {
            int b = ram_byte(a++), n = 1;
            if (b & 0x80) {
                n = ram_byte(a++);
                if (!n || x + n > W) n = W - x;
            }
            if (out) memset(out + x, b & 0x7F, (size_t)n);
            x += n;
        }
        return a - s;
    }
    if (coding == 0xB) {
        if (out)
            for (x = 0; x < W; x += 2) {
                int b = (int)RAM[(a + x / 2) & RAM_MASK];
                out[x] = (uint8_t)(b >> 4);
                out[x + 1] = (uint8_t)(b & 15);
            }
        return W / 2;
    }
    if (out) {
        /* 64-bit unaligned loads (ldl/ldr), as the lines start at any address. Reading RDRAM is what costs (a
           line took 40 us): the picture's cache lines are written whole, so they're made in the cache without
           being read first (Create Dirty Exclusive; out is 16-byte aligned) */
        typedef struct __attribute__((packed)) { uint64_t v; } U64;
        const U64 *s = (const U64 *)(RAM + (a & RAM_MASK));
        uint64_t *o = (uint64_t *)out;
        for (x = 0; x < W / 8; x += 2) {
            __asm__ volatile("cache 0x0D, 0(%0)" : : "r"(o + x) : "memory");
            o[x] = s[x].v;
            o[x + 1] = s[x + 1].v;
        }
    }
    return W;
}

/* Cache lines that are about to be written whole are made in the cache without reading them from RDRAM first
   (Create Dirty Exclusive): p is 16-byte aligned, bytes a multiple of 16, and every byte gets written */
static inline void fresh_lines(void *p, unsigned bytes)
{
    uint8_t *c = p, *e = c + bytes;
    for (; c < e; c += 16) __asm__ volatile("cache 0x0D, 0(%0)" : : "r"(c) : "memory");
}

/* Index lines are decoded again only when their bytes may have changed: the memory's written pages are marked
   (m68k.h's wr8 and RAM_TOUCHED), and the marks are cleared after each picture */
uint8_t ram_dirty[(RAM_MASK >> RAM_DIRTY_SHIFT) + 1];
typedef struct { uint32_t addr, used, mode; } IdxKey;
static IdxKey idx_key[2][SHOW_H];
unsigned long n64_lines_decoded, n64_lines_kept, n64_lines_yuv;
#ifdef N64_CHECK
unsigned long n64_check_bad, n64_check_info[4];
#endif

static uint32_t index_line_kept(int p, int r)
{
    IdxKey *k = &idx_key[p][r];
    uint32_t a = vs.line_addr[p], mode = (uint32_t)vs.coding[p] | (uint32_t)plane_rl[p] << 8 | 1u << 16;
    if (k->mode == mode && k->addr == a && !line_empty(p)) {
        uint32_t lo = a & RAM_MASK, hi = lo + (k->used ? k->used : 1) - 1, pg;
        if (hi <= RAM_MASK) {
            for (pg = lo >> RAM_DIRTY_SHIFT; pg <= hi >> RAM_DIRTY_SHIFT; pg++)
                if (ram_dirty[pg]) break;
            if (pg > hi >> RAM_DIRTY_SHIFT) {
#ifdef N64_CHECK
                static uint8_t tmp[W] __attribute__((aligned(16)));
                uint32_t u = index_line(p, tmp);
                if (u != k->used || memcmp(tmp, idx[p][r], W)) {
                    extern unsigned long n64_check_bad, n64_check_info[4];
                    if (!n64_check_bad++) {
                        n64_check_info[0] = (unsigned long)(p << 16 | r); n64_check_info[1] = a;
                        n64_check_info[2] = k->used; n64_check_info[3] = u;
                    }
                }
#endif
                n64_lines_kept++; return k->used;
            }
        }
    }
    k->addr = a;
    k->mode = line_empty(p) ? 0 : mode;   /* an empty row keeps nothing: the same address may hold a line later */
    k->used = index_line(p, idx[p][r]);
    n64_lines_decoded++;
    return k->used;
}

/* DYUV straight to 16-bit colour, for the lines yuv_line can't give the RDP (a key on part of a channel's bits, or
   too many see-through spans): one pass, where draw_line takes three and looks up a 128 KB table that the N64's 8 KB
   data cache can't hold. Same results: the table's formula computed instead, clamped through a small table, the
   colour key compared on the 8-bit colour as draw_line does. Returns the bytes used, or -1 for draw_line to do it. */
static uint8_t clamp8[1280];        /* [v + 512] = v clamped to 0..255 */

static int dyuv_line(int p, uint16_t *out)
{
    uint32_t a = vs.line_addr[p], cond = vs.transp_set ? (vs.transp_ctl >> (p ? 8 : 0)) & 0xF : 8;
    uint32_t care = ~vs.mask[p] & 0xFCFCFC, key = vs.transp[p] & care;
    const uint8_t *src = RAM + (a & RAM_MASK);
    int keyed = (cond & 7) == 1 || (cond & 7) == 5 || (cond & 7) == 6, inv = (cond & 8) != 0;
    int Y = 16, U = 128, V = 128, x, k;
    uint16_t fixed;
    if (plane_end[p] && a >= plane_end[p]) return -1;
    fixed = (uint16_t)(((cond & 7) == 0) == inv);
    if (!clamp8[1279]) for (x = 0; x < 1280; x++) clamp8[x] = (uint8_t)(x < 512 ? 0 : x > 767 ? 255 : x - 512);
    if (vs.dyuv_set[p]) {
        Y = (int)(vs.dyuv_start[p] >> 16) & 255;
        U = (int)(vs.dyuv_start[p] >> 8) & 255;
        V = (int)vs.dyuv_start[p] & 255;
    }
    /* Flat stretches (a keyed background) cost nothing: zero deltas repeat the pixel before, and a colour is only
       worked out when Y, U or V changed */
    uint32_t last = ~0u, uv = ~0u;
    int rv = 0, g = 0, bu = 0;
    uint16_t c = 0;
    for (x = 0; x < W; x += 2) {
        int b0 = src[x], b1 = src[x + 1], y0;
        if (!(b0 | b1) && x) {
            out[x] = out[x + 1] = out[x - 1];
            continue;
        }
        U = (U + DQ[b0 >> 4]) & 255;
        y0 = (Y + DQ[b0 & 15]) & 255;
        V = (V + DQ[b1 >> 4]) & 255;
        Y = (y0 + DQ[b1 & 15]) & 255;
        if ((uint32_t)(U << 8 | V) != uv) {
            uv = (uint32_t)(U << 8 | V);
            rv = t_rv[V] + 512;
            bu = t_bu[U] + 512;
            g = 512 - (336 * (U - 128) + 698 * (V - 128)) / 1000;
            last = ~0u;
        }
        for (k = 0; k < 2; k++) {
            int yy = k ? Y : y0;
            if ((uint32_t)yy != last) {
                uint32_t r8 = clamp8[yy + rv], g8 = clamp8[yy + g], b8 = clamp8[yy + bu];
                uint16_t op = fixed;
                if (keyed) op = (uint16_t)((((r8 << 16 | g8 << 8 | b8) & care) == key) == inv);
                c = (uint16_t)((r8 >> 3) << 11 | (g8 >> 3) << 6 | (b8 >> 3) << 1 | op);
                last = (uint32_t)yy;
            }
            out[x + k] = c;
        }
    }
    return W;
}

/* DYUV for the RDP: the deltas undone into its YUV 4:2:2 texels (U Y0 V Y1 for each pixel pair, as DYUV has one U
   and one V per pair), and the RDP's colour conversion does the rest (draw_plane). Converting on the CPU cost over
   300 us a line, so a new video frame of the logos took up to 190 ms; this is about 100.

   A colour key (transparency by colour) is kept off the CPU's colours too: it compares the top 6 bits of R, G and B,
   and with U and V fixed each of them only grows with Y, so the colours that match are a range of Y. Worked out once
   for each U and V, it makes a pixel's transparency one comparison; the pixels shown are kept as spans, and
   draw_plane draws only those. A line with more spans than that, or a key on part of a channel's bits, goes through
   dyuv_line. Returns the bytes used, or -1. */
#define MAX_SPAN 24
static uint16_t span[2][SHOW_H][MAX_SPAN][2];   /* [x0, x1) of the pixels shown */
static uint8_t nspan[2][SHOW_H];
static uint32_t span_sum[2][SHOW_H];             /* a row's spans in one number: a change makes the commands again */
static int spans_changed;

/* The deltas are undone four lanes at a time: a 64-bit word holds U, Y0, V and Y1 16 bits apart (room for the
   carries, dropped by the mask), and two tables give each byte's deltas already in place, Y0's also added to Y1
   (tables by nibble, four lookups a pair, were slower) */
static uint64_t dq_a[256], dq_b[256];
#define DQ_PAIR(s, b0, b1) ((s) + dq_a[b0] + dq_b[b1])

/* The key's Y range for each U and V: R only depends on V, B on U; G on both, worked out as it goes */
static struct {
    uint32_t care, key;
    int16_t vlo[256], vhi[256], ulo[256], uhi[256];
    int glo, ghi, gcare, made;
} kr;

static void key_range(uint32_t care, uint32_t key, int off, int16_t *lo, int16_t *hi)
{                                   /* Y + off, clamped to 0..255, in [key, key + 3]: Y in [lo, hi] */
    int a = (int)key - off, b = (int)key + 3 - off;
    if (!care || key == 0) a = -1024;
    if (!care || key == 252) b = 1024;
    *lo = (int16_t)a;
    *hi = (int16_t)b;
}

static void key_tables(uint32_t care, uint32_t key)
{
    int i;
    if (kr.made && kr.care == care && kr.key == key) return;
    kr.made = 1;
    kr.care = care;
    kr.key = key;
    for (i = 0; i < 256; i++) {
        key_range((care >> 16) & 255, (key >> 16) & 255, t_rv[i], &kr.vlo[i], &kr.vhi[i]);
        key_range(care & 255, key & 255, t_bu[i], &kr.ulo[i], &kr.uhi[i]);
    }
    kr.gcare = (care >> 8) & 255;
    kr.glo = (int)((key >> 8) & 255);
    kr.ghi = kr.glo + 3;
    if (!kr.gcare || kr.glo == 0) kr.glo = -1024;
    if (!kr.gcare || kr.ghi == 255) kr.ghi = 1024;
}

static int yuv_line(int p, int r, uint16_t *out16)
{
    const uint64_t M = 0x00FF00FF00FF00FFull, UV = 0x00FF000000FF0000ull;
    uint32_t a = vs.line_addr[p], cond = vs.transp_set ? (vs.transp_ctl >> (p ? 8 : 0)) & 0xF : 8;
    uint32_t care = ~vs.mask[p] & 0xFCFCFC, key = vs.transp[p] & care;
    const uint8_t *src = RAM + (a & RAM_MASK);
    uint32_t *out = (uint32_t *)out16;
    uint32_t Y = 16, U = 128, V = 128, x, uv = ~0u;
    uint64_t s, w;
    int c = (int)(cond & 7), inv = (cond & 8) != 0, keyed = c == 1 || c == 5 || c == 6;
    int fixed = (c == 0) == inv, lo = 0, hi = -1, shown = 0, n = 0;
    if (plane_end[p] && a >= plane_end[p]) return -1;
    if (keyed && (((care >> 16) & 255) % 0xFC || ((care >> 8) & 255) % 0xFC || (care & 255) % 0xFC)) return -1;
    if (!dq_a[1]) {
        int b;
        for (b = 0; b < 256; b++) {
            uint64_t hi4 = (uint64_t)(DQ[b >> 4] & 255), lo4 = (uint64_t)(DQ[b & 15] & 255);
            dq_a[b] = hi4 << 48 | lo4 << 32 | lo4;
            dq_b[b] = hi4 << 16 | lo4;
        }
    }
    fresh_lines(out16, W * 2);      /* (a line that turns out to need dyuv_line is written whole there) */
    if (vs.dyuv_set[p]) {
        Y = (vs.dyuv_start[p] >> 16) & 255;
        U = (vs.dyuv_start[p] >> 8) & 255;
        V = vs.dyuv_start[p] & 255;
    }
    s = (uint64_t)U << 48 | (uint64_t)Y << 32 | V << 16 | Y;
    if (!keyed) {
        for (x = 0; x < W; x += 2) {
            uint64_t t;
            w = DQ_PAIR(s, src[x], src[x + 1]) & M;
            t = w | w >> 8;
            *out++ = (uint32_t)(t >> 16) & 0xFFFF0000u | ((uint32_t)t & 0xFFFF);
            s = (w & UV) | (w & 255) << 32 | (w & 255);
        }
        if (fixed) { span[p][r][0][0] = 0; span[p][r][0][1] = W; }
        nspan[p][r] = (uint8_t)fixed;
        return W;
    }
    key_tables(care, key);
    for (x = 0; x < W; x += 2) {
        uint64_t t;
        int y0, y1, on;
        w = DQ_PAIR(s, src[x], src[x + 1]) & M;
        t = w | w >> 8;
        *out++ = (uint32_t)(t >> 16) & 0xFFFF0000u | ((uint32_t)t & 0xFFFF);
        s = (w & UV) | (w & 255) << 32 | (w & 255);
        U = (uint32_t)(w >> 48);
        V = (uint32_t)(w >> 16) & 255;
        if ((U << 8 | V) != uv) {   /* the Y range that matches the key, for this U and V */
            int g, l2, h2;
            uv = U << 8 | V;
            lo = kr.vlo[V] > kr.ulo[U] ? kr.vlo[V] : kr.ulo[U];
            hi = kr.vhi[V] < kr.uhi[U] ? kr.vhi[V] : kr.uhi[U];
            if (kr.gcare) {
                g = -(336 * ((int)U - 128) + 698 * ((int)V - 128)) / 1000;
                l2 = kr.glo == -1024 ? -1024 : kr.glo - g;
                h2 = kr.ghi == 1024 ? 1024 : kr.ghi - g;
                if (l2 > lo) lo = l2;
                if (h2 < hi) hi = h2;
            }
        }
        y0 = (int)(w >> 32) & 255;
        y1 = (int)w & 255;
        on = (y0 >= lo && y0 <= hi) == inv;
        if (on != shown) {
            shown = on;
            if (on) {
                if (n == MAX_SPAN) return -1;
                span[p][r][n][0] = (uint16_t)x;
            } else {
                span[p][r][n++][1] = (uint16_t)x;
            }
        }
        on = (y1 >= lo && y1 <= hi) == inv;
        if (on != shown) {
            shown = on;
            if (on) {
                if (n == MAX_SPAN) return -1;
                span[p][r][n][0] = (uint16_t)(x + 1);
            } else {
                span[p][r][n++][1] = (uint16_t)(x + 1);
            }
        }
    }
    if (shown) span[p][r][n++][1] = W;
    nspan[p][r] = (uint8_t)n;
    return W;
}

/* A colour line, at full brightness (the RDP applies the fades): DYUV as YUV texels for the RDP (kind K_YUV), else
   in 16-bit colour with the transparency in the alpha bit. Decoding is what costs, so a line is decoded again only
   when what it's made from may have changed: its set-up, or a write to its bytes (ram_dirty). Returns the bytes
   used. */
static uint8_t (*same_src)[SHOW_H][W];  /* [2]: the bytes each DYUV line was made from */
static uint8_t same_ok[2][SHOW_H];
unsigned long n64_lines_same;

static int same_bytes(const uint8_t *a, const uint8_t *b)
{
    int i;
    if ((uintptr_t)a & 3) return !memcmp(a, b, W);
    for (i = 0; i < W; i += 16)
        if (*(const uint32_t *)(a + i) != *(const uint32_t *)(b + i) ||
            *(const uint32_t *)(a + i + 4) != *(const uint32_t *)(b + i + 4) ||
            *(const uint32_t *)(a + i + 8) != *(const uint32_t *)(b + i + 8) ||
            *(const uint32_t *)(a + i + 12) != *(const uint32_t *)(b + i + 12)) return 0;
    return 1;
}

static uint32_t colour_line(int p, int r)
{
    static uint32_t rgb[W];
    static uint8_t op[W];
    LineKey k, *kept = &colour_key[p][r];
    uint32_t lo = vs.line_addr[p] & RAM_MASK;
    int x, icf;
    if (!colour) {
        colour = memalign(16, sizeof(uint16_t) * 2 * SHOW_H * W);
        same_src = memalign(16, 2 * SHOW_H * W);
        if (!colour || !same_src) n64_exit(5);
    }
    k.addr = vs.line_addr[p];
    k.start = vs.dyuv_set[p] ? vs.dyuv_start[p] | 0x80000000u : 0;
    k.transp_ctl = vs.transp_ctl;
    k.transp = vs.transp[p];
    k.mask = vs.mask[p];
    k.transp_set = (uint32_t)vs.transp_set;
    k.coding = (uint32_t)vs.coding[p] | (uint32_t)plane_rl[p] << 8;
    k.valid = lo + W <= RAM_SIZE;    /* a line off the end of memory: never kept */
    k.used = kept->used;
    k.yuv = kept->yuv;
    if (k.valid && !memcmp(&k, kept, sizeof k)) {
        uint32_t pg, hi = lo + (k.used ? k.used : 1) - 1;
        for (pg = lo >> RAM_DIRTY_SHIFT; pg <= hi >> RAM_DIRTY_SHIFT; pg++)
            if (ram_dirty[pg]) break;
        if (pg > hi >> RAM_DIRTY_SHIFT) {
#ifdef N64_CHECK
            if (same_ok[p][r] && !same_bytes(RAM + lo, same_src[p][r])) {
                extern unsigned long n64_check_bad, n64_check_info[4];
                if (!n64_check_bad++) {
                    n64_check_info[0] = (unsigned long)(0x100 << 16 | p << 16 | r); n64_check_info[1] = k.addr;
                    n64_check_info[2] = k.used; n64_check_info[3] = 0;
                }
            }
#endif
            n64_lines_kept++;
            if (k.yuv) kind[p][r] = K_YUV;
            return k.used;
        }
    }
    /* A video frame is written in full, but most of its lines (the background around a logo) are the same as in
       the frame before, often in the other buffer: a DYUV line whose bytes and set-up are those it was made from
       last time is kept too */
    if (same_ok[p][r] && k.valid && k.start == kept->start && k.coding == kept->coding &&
        k.transp_ctl == kept->transp_ctl && k.transp == kept->transp && k.mask == kept->mask &&
        k.transp_set == kept->transp_set && same_bytes(RAM + lo, same_src[p][r])) {
        kept->addr = k.addr;
        n64_lines_kept++;
        n64_lines_same++;
        if (kept->yuv) kind[p][r] = K_YUV;
        return kept->used;
    }
    same_ok[p][r] = 0;
    n64_lines_decoded++;
    k.yuv = 0;
    if (vs.coding[p] == 5 && !plane_rl[p] && k.valid) {
        if ((x = yuv_line(p, r, colour[p][r])) >= 0) {
            uint32_t sum = nspan[p][r];
            int i;
            for (i = 0; i < nspan[p][r]; i++) sum = sum * 31 + (span[p][r][i][0] << 16 | span[p][r][i][1]);
            if (sum != span_sum[p][r]) { span_sum[p][r] = sum; spans_changed = 1; }
            n64_lines_yuv++;
            k.yuv = 1;
            kind[p][r] = K_YUV;
        } else {
            x = dyuv_line(p, colour[p][r]);
        }
        if (x >= 0) {
            k.used = (uint32_t)x;
            *kept = k;
            {
                typedef struct __attribute__((packed)) { uint64_t v; } U64;
                const U64 *from = (const U64 *)(RAM + lo);
                uint64_t *to = (uint64_t *)same_src[p][r];
                fresh_lines(to, W);
                for (x = 0; x < W / 8; x++) to[x] = from[x].v;
            }
            same_ok[p][r] = 1;
            return k.used;
        }
    }
    icf = vs.icf[p];
    vs.icf[p] = 63;
    k.used = draw_line(p, rgb, op);
    vs.icf[p] = icf;
    *kept = k;
    for (x = 0; x < W; x++) colour[p][r][x] = c16(rgb[x], op[x]);
    return k.used;
}

/* The memory the last walk read, a range for each plane, and whether walking again would give the same picture: the
   tables the same (tables_gen), none of those bytes written, and the walk starting from the state it ended in (the
   registers it doesn't set carry over from the field before). Then the picture is shown again as it is: the title
   and the menus spent 4.5 ms a picture following tables that hadn't changed. */
static uint32_t read_lo[2], read_hi[2];
static unsigned long walk_gen;
static int walk_again_same;
unsigned long n64_walks_skipped;

static inline void note_read(int p, uint32_t a, uint32_t n)
{
    if (!n || !a) return;
    a &= RAM_MASK;
    if (a < read_lo[p]) read_lo[p] = a;
    if (a + n > read_hi[p]) read_hi[p] = a + n;
}

static int walk_needed(void)
{
    int p;
    if (!walk_again_same || walk_gen != tables_gen) return 1;
    for (p = 0; p < 2; p++) {
        uint32_t pg;
        if (read_hi[p] > RAM_MASK + 1) return 1;
        for (pg = read_lo[p] >> RAM_DIRTY_SHIFT; read_lo[p] < read_hi[p] && pg <= (read_hi[p] - 1) >> RAM_DIRTY_SHIFT;
             pg++)
            if (ram_dirty[pg]) return 1;
    }
    return 0;
}

/* Follow the display tables through a whole field, as render_core does: index pictures, colour lines, segments */
static void walk_field(void)
{
    int y, c, p, dirty = 1;
    const uint8_t *live[2];
    static __typeof__(vs) start;
    src_ram = RAM;
    src_regions = regions;
    for (p = 0; p < 2; p++) {
        src_fct[p] = active_fct[p] >= 0 ? fct[active_fct[p]] : 0;
        src_lct[p] = active_lct[p] >= 0 ? (const uint32_t (*)[LCT_COLS])lct[active_lct[p]] : 0;
        live[p] = active_lct[p] >= 0 ? lct_live[active_lct[p]] : 0;
    }
    vs.icf[0] = vs.icf[1] = 63;
    start = vs;
    read_lo[0] = read_lo[1] = ~0u;
    read_hi[0] = read_hi[1] = 0;
    if (!t_ready) yuv_tables();
    run_fct(0);
    run_fct(1);
    plane_rl[0] = plane_rl[1] = 0;
    nseg = 0;
    for (y = 0; y < H; y++) {
        int r = y - TOP_LINE, shown = y >= TOP_LINE && y < END_LINE;
        for (p = 0; p < 2; p++) {
            uint32_t before = vs.line_addr[p];
            if (src_lct[p] && y < LCT_LINES && live[p][y])
                for (c = 0; c < LCT_COLS; c++) {
                    uint32_t v = src_lct[p][y][c];
                    if ((v >> 24) != 0x10) { instr(v, p); dirty = 1; }
                }
            if (vs.line_addr[p] != before || y == 0) {
                int was = plane_rl[p];
                note_read(p, vs.line_addr[p], 2048);      /* what is_run_length may look at */
                plane_rl[p] = is_run_length(vs.line_addr[p]);
                plane_end[p] = plane_rl[p] ? region_end(vs.line_addr[p]) : 0;
                if (plane_rl[p] != was) dirty = 1;
            }
        }
        if (y == 0) { frame_start[0] = vs.line_addr[0]; frame_start[1] = vs.line_addr[1]; }
        if (!shown) {
            for (p = 0; p < 2; p++) {
                uint32_t n = index_line(p, 0);
                note_read(p, vs.line_addr[p], n);
                vs.line_addr[p] += n;
            }
            continue;
        }
        if (dirty) {                        /* the set-up may have changed: a new segment if it did */
            make_tlut(0, cand.tlut[0]);
            make_tlut(1, cand.tlut[1]);
            cand.order = vs.order & 1;
            cand.backdrop = vs.backdrop & 0xFFFFFF;
            cand.mix = vs.transp_set && !(vs.transp_ctl & 0x800000);
            cand.icf[0] = (uint32_t)vs.icf[0];
            cand.icf[1] = (uint32_t)vs.icf[1];
            if (!nseg || memcmp(&cand, &segs[nseg - 1], sizeof cand)) {
                if (nseg == MAX_SEG) nseg--;  /* out of segments: the last one takes the change */
                segs[nseg++] = cand;
            }
            dirty = 0;
        }
        seg_of[r] = (int8_t)(nseg - 1);
        for (p = 0; p < 2; p++) {
            unsigned long decoded = n64_lines_decoded;
            int was = kind[p][r];
            kind[p][r] = (uint8_t)line_kind(p);
            /* The marks of written pages only cover the time since the last picture: a row that took the other
               way in this one can't trust what the first way kept for it any more (each key is cleared when its
               row changes way, not on every picture: a store into each row's key missed the cache) */
            uint32_t n;
            if (kind[p][r] == K_COLOUR) {
                if (was == K_INDEX || was == K_EMPTY) idx_key[p][r].mode = 0;
                n = colour_line(p, r);
            } else {
                if (was == K_COLOUR || was == K_YUV) colour_key[p][r].valid = 0;
                n = index_line_kept(p, r);
            }
            note_read(p, vs.line_addr[p], n);
            vs.line_addr[p] += n;
            row_new[p][r] = n64_lines_decoded != decoded;
        }
    }
#ifdef N64_CHECK
    {   /* a picture that suddenly has rows with nothing in them (black lines) */
        static int was;
        int e = 0, rr, first = -1;
        for (rr = 0; rr < SHOW_H; rr++)
            if (kind[0][rr] == K_EMPTY && kind[1][rr] == K_EMPTY) { e++; if (first < 0) first = rr; }
        if (e > was + 8) fprintf(stderr, "  [check] %d empty rows (was %d), first %d, at %lu ms\n", e, was, first,
                                 (unsigned long)port_clock());
        was = e;
    }
#endif
    memset(ram_dirty, 0, sizeof ram_dirty);
    {
        int icf0 = vs.icf[0], icf1 = vs.icf[1];
        vs.icf[0] = vs.icf[1] = 63;
        walk_again_same = !memcmp(&start, &vs, sizeof vs);
        vs.icf[0] = icf0;
        vs.icf[1] = icf1;
    }
    walk_gen = tables_gen;
}

static void blit_rows(const void *base, tex_format_t fmt, int bpp, int r0, int r1)
{
    surface_t s = surface_make((uint8_t *)base + (size_t)r0 * W * bpp, fmt, W, (uint16_t)(r1 - r0), (uint16_t)(W * bpp));
    rdpq_tex_blit(&s, 0, (float)r0, NULL);
}

/* One plane over rows [r0, r1) of a segment: runs of index lines with the TLUT, runs of colour lines */
static void draw_plane(int p, const Seg *s, int r0, int r1, int add)
{
    int pass;
    for (pass = K_INDEX; pass <= K_YUV; pass++) {
        int a = r0, set = 0;
        while (a < r1) {
            int b;
            if (kind[p][a] != pass) { a++; continue; }
            for (b = a; b < r1 && kind[p][b] == pass; b++) ;
            if (!set && pass == K_YUV) {
                /* the RDP's conversion with the CD-i's coefficients (display.c's yuv_tables, times 128) and the
                   full 0..255 range of Y, so no second step (K4 = K5 = 0); the brightness (icf) in the combiner */
                uint8_t v = (uint8_t)(s->icf[p] * 255 / 63);
                rdpq_set_mode_yuv(false);
                rdpq_set_yuv_parms(175, -43, -89, 222, 0, 0);
                rdpq_mode_combiner(RDPQ_COMBINER1((TEX0, 0, PRIM, 0), (0, 0, 0, 1)));
                if (add) rdpq_mode_blender(RDPQ_BLENDER_ADDITIVE);
                rdpq_set_prim_color(RGBA32(v, v, v, 255));
                set = 1;
            }
            if (pass == K_YUV) {        /* whole lines two at a time (YUV texels take TMEM as 32-bit ones do), the
                                           others span by span */
                int y = a;
                while (y < b) {
                    int e = y, i;
                    while (e < b && e < y + 2 && nspan[p][e] == 1 && span[p][e][0][0] == 0 && span[p][e][0][1] == W) e++;
                    if (e > y) { blit_rows(colour[p], FMT_YUV16, 2, y, e); y = e; continue; }
                    if (nspan[p][y]) {
                        surface_t ln = surface_make(colour[p][y], FMT_YUV16, W, 1, W * 2);
                        rdpq_tex_upload(TILE0, &ln, NULL);
                        for (i = 0; i < nspan[p][y]; i++)
                            rdpq_texture_rectangle(TILE0, span[p][y][i][0], y, span[p][y][i][1], y + 1,
                                                   span[p][y][i][0], 0);
                    }
                    y++;
                }
                a = b;
                continue;
            }
            if (!set) {
                uint32_t icf = s->icf[p];
                if (pass == K_COLOUR && icf < 63) {   /* a fade: the colours times icf/63 */
                    uint8_t v = (uint8_t)(icf * 255 / 63);
                    rdpq_set_mode_standard();
                    rdpq_mode_combiner(RDPQ_COMBINER1((TEX0, 0, PRIM, 0), (0, 0, 0, TEX0)));
                    rdpq_mode_alphacompare(1);
                    if (add) rdpq_mode_blender(RDPQ_BLENDER_ADDITIVE);
                    rdpq_set_prim_color(RGBA32(v, v, v, 255));
                } else if (add) {
                    rdpq_set_mode_standard();
                    rdpq_mode_combiner(RDPQ_COMBINER_TEX);
                    rdpq_mode_alphacompare(1);
                    rdpq_mode_blender(RDPQ_BLENDER_ADDITIVE);
                } else {
                    rdpq_set_mode_copy(true);
                }
                if (pass == K_INDEX) {
                    rdpq_mode_tlut(TLUT_RGBA16);
                    rdpq_tex_upload_tlut((uint16_t *)s->tlut[p], 0, 256);
                } else {
                    rdpq_mode_tlut(TLUT_NONE);
                }
                set = 1;
            }
            if (pass == K_INDEX) blit_rows(idx[p], FMT_CI8, 1, a, b);
            else blit_rows(colour[p], FMT_RGBA16, 2, a, b);
            a = b;
        }
    }
}

/* The RDP's commands for a picture only depend on its shape: the segments' settings, which segment and kind each
   row is. The lines and the TLUTs are read from memory when the commands run. In a stage the shape stays the same
   picture after picture, so the commands are recorded once in a block and run again (building them took the CPU
   1.5 ms a picture; 9 ms in the title, a DYUV picture). The spans of the DYUV rows are part of the shape too, as a
   sum per row (span_sum). */
typedef struct {
    int nseg;
    uint32_t seg[MAX_SEG][5];
    int8_t seg_of[SHOW_H];
    uint8_t kind[2][SHOW_H];
} Shape;
static Shape shape_kept, shape_now;
static rspq_block_t *shape_block;
unsigned long n64_blocks_made;

static void draw_commands(void)
{
    int r = 0;
    while (r < SHOW_H) {
        int r1 = r + 1, k;
        const Seg *s;
        while (r1 < SHOW_H && seg_of[r1] == seg_of[r]) r1++;
        s = &segs[seg_of[r]];
        rdpq_set_mode_fill(color_from_packed16(c16(s->backdrop, 1)));
        rdpq_fill_rectangle(0, r, W, r1);
        for (k = 0; k < 2; k++) {
            int p = s->order ? k : 1 - k;          /* order bit set: B in front, so A first */
            draw_plane(p, s, r, r1, s->mix && k == 1);
        }
        r = r1;
    }
}

/* What changed since the last picture goes out of the CPU's cache for the RDP to read: the rows decoded again and
   the segments (their TLUTs) */
static void write_back(void)
{
    int p, r;
    for (p = 0; p < 2; p++)
        for (r = 0; r < SHOW_H; r++) {
            int e;
            if (!row_new[p][r]) continue;
            for (e = r + 1; e < SHOW_H && row_new[p][e]; e++) ;
            data_cache_hit_writeback(idx[p][r], (unsigned long)(e - r) * W);
            if (colour) data_cache_hit_writeback(colour[p][r], (unsigned long)(e - r) * W * 2);
            r = e;
        }
    data_cache_hit_writeback(segs, sizeof(Seg) * (size_t)(nseg ? nseg : 1));
}

static void draw_field(surface_t *fb)
{
    int i;
    write_back();
    rdpq_attach(fb, NULL);
    memset(&shape_now, 0, sizeof shape_now);
    shape_now.nseg = nseg;
    for (i = 0; i < nseg; i++) {
        shape_now.seg[i][0] = segs[i].order;
        shape_now.seg[i][1] = segs[i].backdrop;
        shape_now.seg[i][2] = segs[i].mix;
        shape_now.seg[i][3] = segs[i].icf[0];
        shape_now.seg[i][4] = segs[i].icf[1];
    }
    memcpy(shape_now.seg_of, seg_of, sizeof seg_of);
    memcpy(shape_now.kind, kind, sizeof kind);
    if (!shape_block || spans_changed || memcmp(&shape_now, &shape_kept, sizeof shape_now)) {
        spans_changed = 0;
        if (shape_block) rspq_block_free(shape_block);   /* the RSP is done with it: rspq_wait before the walk */
        rspq_block_begin();
        draw_commands();
        shape_block = rspq_block_end();
        shape_kept = shape_now;
        n64_blocks_made++;
    }
    rspq_block_run(shape_block);
}

#ifdef N64_SHOTS
/* Test ROMs (make N64_SHOTS='20,40'): the picture shown at those seconds, written to the log for
   tools/n64/log_shots.py, compactly because ares prints the log slowly:
     [shot] seconds w h digits      digits = 2: colours by palette index, 3: the colour itself (over 4096 colours)
     [pal] ccc ccc...               the palette, 15-bit colours in 3 base-64 digits
     [row] y tokens                 a token is a colour (digits), or "!" + count-1 (1 digit) + a colour: a run */
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static char *put64(char *o, unsigned v, int digits)
{
    while (digits--) *o++ = b64[(v >> (6 * digits)) & 63];
    return o;
}

int shot_maybe(surface_t *s, unsigned long now)   /* 1: taken, and the picture shown (also intro_n64.c) */
{
    static const unsigned at[] = { N64_SHOTS };
    static unsigned next;
    static int16_t pal_of[32768];
    static uint16_t pal[4096];
    static char line[W * 5 + 32];
    int x, y, npal = 0, digits = 2;
    if (next >= sizeof at / sizeof at[0] || now < at[next] * 1000ul) return 0;
    rdpq_detach_wait();             /* the frame buffers are uncached: read straight */
    memset(pal_of, 0xFF, sizeof pal_of);
    for (y = 0; y < s->height && digits == 2; y++) {
        const uint16_t *px = (const uint16_t *)((const uint8_t *)s->buffer + (size_t)y * s->stride);
        for (x = 0; x < s->width; x++) {
            unsigned c = px[x] >> 1;
            if (pal_of[c] >= 0) continue;
            if (npal == 4096) { digits = 3; break; }
            pal_of[c] = (int16_t)npal;
            pal[npal++] = (uint16_t)c;
        }
    }
#ifdef N64_CHECK
    {   /* what each row was: the two planes' kinds and the segment */
        char *o = line;
        o += sprintf(o, "  [rows] nseg %d:", nseg);
        for (y = 0; y < SHOW_H; y++) o += sprintf(o, " %d%d.%d", kind[0][y], kind[1][y], seg_of[y]);
        fprintf(stderr, "%s\n", line);
        for (y = 0; y < nseg; y++)
            fprintf(stderr, "  [seg] %d: order %lu backdrop %06lx mix %lu icf %lu %lu\n", y, (unsigned long)segs[y].order,
                    (unsigned long)segs[y].backdrop, (unsigned long)segs[y].mix, (unsigned long)segs[y].icf[0],
                    (unsigned long)segs[y].icf[1]);
    }
#endif
    fprintf(stderr, "[shot] %u %d %d %d\n", at[next], s->width, s->height, digits);
    if (digits == 2)
        for (x = 0; x < npal; x += 256) {
            char *o = line + snprintf(line, sizeof line, "[pal]");
            for (y = x; y < npal && y < x + 256; y++) { *o++ = ' '; o = put64(o, pal[y], 3); }
            *o = 0;
            fprintf(stderr, "%s\n", line);
        }
    for (y = 0; y < s->height; y++) {
        const uint16_t *px = (const uint16_t *)((const uint8_t *)s->buffer + (size_t)y * s->stride);
        char *o = line + snprintf(line, sizeof line, "[row] %d ", y);
        for (x = 0; x < s->width;) {
            unsigned c = px[x] >> 1;
            int k = 1;
            while (x + k < s->width && k < 64 && (px[x + k] >> 1) == c) k++;
            if (k > 1) { *o++ = '!'; *o++ = b64[k - 1]; }
            o = put64(o, digits == 2 ? (unsigned)pal_of[c] : c, digits);
            x += k;
        }
        *o = 0;
        fprintf(stderr, "%s\n", line);
    }
    next++;
    display_show(s);
    return 1;
}
#else
#define shot_maybe(s, now) 0
#endif

int display_present(void)
{
    static unsigned long t_walk, t_rdp, n;
    surface_t *s;
    uint64_t a, b;
    unsigned long now = (unsigned long)port_clock();
    rspq_wait();                    /* the last picture's drawing has finished with the buffers */
    if (!(s = display_try_get())) return 0;
    unsigned long d0 = n64_lines_decoded, y0 = n64_lines_yuv, s0 = n64_lines_same;
    a = get_ticks();
    if (walk_needed()) {
        walk_field();
    } else {                        /* the same picture: nothing to decode, nothing new to write back */
#ifdef N64_CHECK
        int pp, rr, n = 0;
        walk_field();
        for (pp = 0; pp < 2; pp++)      /* (an empty row counts as decoded every time: it reads nothing) */
            for (rr = 0; rr < SHOW_H; rr++) n += row_new[pp][rr] && kind[pp][rr] != K_EMPTY;
        if (n)
            fprintf(stderr, "  [check] a picture taken as the same decoded %d lines, at %lu ms\n", n,
                    (unsigned long)port_clock());
#endif
        memset(row_new, 0, sizeof row_new);
        n64_walks_skipped++;
    }
    b = get_ticks();
    if (TICKS_TO_US(b - a) > 50000)          /* a slow picture (a new video frame): what in it, in the log */
        fprintf(stderr, "  [n64] slow picture %lu ms: %lu lines decoded (%lu YUV), %lu the same\n",
                (unsigned long)TICKS_TO_US(b - a) / 1000, n64_lines_decoded - d0, n64_lines_yuv - y0,
                n64_lines_same - s0);
    wait_buffer_free(s);             /* after the walk: by now the field has usually moved on */
    draw_field(s);
    if (messages) {
        char line[64];
        rdpq_detach_wait();
        graphics_set_color(graphics_make_color(255, 255, 255, 255), graphics_make_color(0, 0, 0, 255));
        snprintf(line, sizeof line, "%lu pictures/s", fps_shown);
        graphics_draw_text(s, 8, 8, line);
        if (stop_text[0]) graphics_draw_text(s, 8, 20, stop_text);
        data_cache_hit_writeback(s->buffer, (unsigned long)s->stride * s->height);
        display_show(s);
    } else {
        if (!shot_maybe(s, now)) rdpq_detach_show();
    }
    t_walk += TICKS_TO_US(b - a);
    t_rdp += TICKS_TO_US(get_ticks() - b);
#ifdef N64_CHECK
    {
        extern unsigned long n64_check_bad, n64_check_info[4];
        if (n64_check_bad) {
            fprintf(stderr, "  [check] %lu stale lines; first: %lx addr %lx used %lu now %lu\n", n64_check_bad,
                    n64_check_info[0], n64_check_info[1], n64_check_info[2], n64_check_info[3]);
            n64_check_bad = 0;
        }
    }
#endif
    if (++n == 50) {
        fprintf(stderr, "  [n64] tables + lines %lu us, RDP set-up %lu us a picture, %d segments, lines %lu decoded %lu "
                "kept (%lu by their bytes), %lu shown again, %lu command blocks made\n", t_walk / n, t_rdp / n, nseg,
                n64_lines_decoded / n, n64_lines_kept / n, n64_lines_same / n, n64_walks_skipped, n64_blocks_made);
        n64_blocks_made = n64_walks_skipped = 0;
        n64_lines_decoded = n64_lines_kept = n64_lines_same = 0;
        t_walk = t_rdp = n = 0;
    }
    fps_frames++;
    if (now - fps_from >= 1000) {
        fps_shown = fps_frames * 1000 / (now - fps_from);
        fps_frames = 0;
        fps_from = now;
    }
    return 1;
}
