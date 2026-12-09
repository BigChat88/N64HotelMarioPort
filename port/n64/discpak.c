/*
 * discpak.c - the N64 port's files: everything the game opens comes out of the cartridge's file system (rom:/),
 * which tools/build_n64.py fills from YOUR disc image.
 *
 *   real-time files (.rtf)  stored as .rtz: chunks of 16 sectors, deflated (tools/n64/pack.py), with the music in
 *                           the compact form of port/n64/xa_codec.h. Reading gives back raw 2352-byte sectors, the
 *                           way tools/cdi_fs.py extract writes them, because cdrtos.c reads them by that size.
 *   everything else         the file itself, read whole into memory when opened (the biggest is 114 KB)
 *   saves/...               the CD-i's NVRAM: a block of memory (disc_nvr), stored by the N64 side
 *
 * port/n64/n64_prefix.h maps fopen, fread and friends here, so os9.c and cdrtos.c need no changes, as on the DS.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "discpak.h"
#include "inflate.h"
#include "xa_codec.h"

#undef fopen
#undef fread
#undef fgetc
#undef fseek
#undef ftell
#undef fclose
#undef fputc
#undef fwrite
#undef fflush

#ifndef DISCPAK_ROOT                /* where the packed files are: the cartridge, or a folder for PC tests */
#define DISCPAK_ROOT "rom:/"
#endif
#define RAW 2352
#define MAX_OPEN 16
/* Real-time files open at once. The game leaves some open: at a game over intro_sub and the stage's three were, and
   exit.rtf (the credits) found no room, so the game showed "your disc may be dirty" and stopped. Each file's cache
   (about 45 KB) is only taken when it is read, and given up when memory runs short. */
#define MAX_RTZ 8

typedef struct {
    char name[32];
    FILE *f;
    uint32_t sectors, chunk_sectors, chunks;
    uint32_t *offs;                /* chunks + 1 file offsets */
    uint8_t *cache;                /* chunk_sectors raw sectors, rebuilt */
    int32_t cached;                /* chunk in the cache, -1 = none */
    XaExpand ex[32];               /* the music's state per channel, carried from chunk to chunk */
    unsigned users, last_use;
} Rtz;

struct DFile {
    int open, nvr;
    Rtz *rtz;                      /* 0 = a block of memory */
    const uint8_t *mem;
    uint8_t *owned;                /* memory to free on close */
    uint32_t pos, size;
};

unsigned char disc_nvr[NVR_SIZE];
unsigned disc_nvr_size;
void (*disc_nvr_changed)(void);
static int nvr_exists, nvr_dirty;

static Rtz rtz[MAX_RTZ];
static unsigned use_clock;
/* The slots are never freed: the game can close a file while the disc is still streaming from it (when a stage
   starts), and then the stream has to find it closed, read nothing, and end like any other stream. */
static struct DFile files[MAX_OPEN];
static int next_slot;
static uint8_t *zbuf, *recbuf;     /* one compressed chunk, its records once inflated */
static uint32_t zbuf_size, recbuf_size;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void rtz_free(Rtz *r)
{
    if (r->f) fclose(r->f);
    free(r->offs);
    free(r->cache);
    memset(r, 0, sizeof *r);
}

static Rtz *rtz_open(const char *base)
{
    char path[64], name[32];
    uint8_t h[16];
    Rtz *r = 0, *victim = 0;
    size_t n = strlen(base);
    int i;
    if (n < 5 || n >= sizeof name) return 0;
    memcpy(name, base, n - 4);
    strcpy(name + n - 4, ".rtz");
    for (i = 0; i < MAX_RTZ; i++)
        if (rtz[i].f && !strcmp(rtz[i].name, name)) { r = &rtz[i]; break; }
    if (!r) {
        for (i = 0; i < MAX_RTZ; i++) {
            if (!rtz[i].f) { victim = &rtz[i]; break; }
            if (!rtz[i].users && (!victim || rtz[i].last_use < victim->last_use)) victim = &rtz[i];
        }
        if (!victim) {
            fprintf(stderr, "  [pak] %s: the %d real-time files kept are all open:", name, MAX_RTZ);
            for (i = 0; i < MAX_RTZ; i++) fprintf(stderr, " %s", rtz[i].name);
            fprintf(stderr, "\n");
            return 0;
        }
        rtz_free(victim);
        r = victim;
        snprintf(path, sizeof path, DISCPAK_ROOT "%s", name);
        if (!(r->f = fopen(path, "rb"))) return 0;
        if (fread(h, 1, 16, r->f) != 16 || memcmp(h, "RTZ1", 4)) { rtz_free(r); return 0; }
        strcpy(r->name, name);
        r->sectors = be32(h + 4);
        r->chunk_sectors = be32(h + 8);
        r->chunks = be32(h + 12);
        r->offs = malloc((r->chunks + 1) * 4);
        if (!r->offs || fread(r->offs, 4, r->chunks + 1, r->f) != r->chunks + 1) {
            fprintf(stderr, "  [pak] %s: %s\n", name, r->offs ? "can't read its index" : "out of memory");
            rtz_free(r);
            return 0;
        }
        for (i = 0; i <= (int)r->chunks; i++) r->offs[i] = be32((uint8_t *)&r->offs[i]);   /* no-op on the N64 */
        r->cached = -1;
    }
    r->last_use = ++use_clock;
    return r;
}

/* Rebuild the chunk's raw sectors: sync, header, the subheader twice, the payload */
#ifdef N64                                   /* time spent here, for the N64's speed report */
uint64_t get_ticks_us(void);
#define PAK_US() get_ticks_us()
#else
#define PAK_US() 0
#endif
unsigned long discpak_inflate_us, discpak_expand_us, discpak_expanded, discpak_chunks;

static int load_chunk(Rtz *r, uint32_t c)
{
    uint64_t t0 = PAK_US();
    uint32_t zsize = r->offs[c + 1] - r->offs[c], rsize, at = 0, k;
    long got;
    if (zsize > zbuf_size) {
        free(zbuf);
        zbuf_size = zsize + 4096;
        if (!(zbuf = malloc(zbuf_size))) { zbuf_size = 0; return 0; }
    }
    if (zsize < 4 || r->offs[c + 1] < r->offs[c]) return 0;
    while (!r->cache && !(r->cache = malloc(r->chunk_sectors * RAW))) {
        /* short of memory: take the cache of the file read least recently (it reads its chunk again later) */
        Rtz *old = 0;
        int i;
        for (i = 0; i < MAX_RTZ; i++)
            if (&rtz[i] != r && rtz[i].cache && (!old || rtz[i].last_use < old->last_use)) old = &rtz[i];
        if (!old) {
            fprintf(stderr, "  [pak] %s: out of memory\n", r->name);
            return 0;
        }
        free(old->cache);
        old->cache = 0;
        old->cached = -1;
        memset(old->ex, 0, sizeof old->ex);
    }
    if (fseek(r->f, (long)r->offs[c], SEEK_SET) || fread(zbuf, 1, zsize, r->f) != zsize) return 0;
    rsize = be32(zbuf);
    if (rsize > recbuf_size) {
        free(recbuf);
        recbuf_size = rsize + 4096;
        if (!(recbuf = malloc(recbuf_size))) { recbuf_size = 0; return 0; }
    }
    if ((got = inflate_raw(zbuf + 4, zsize - 4, recbuf, rsize)) != (long)rsize) return 0;
    discpak_inflate_us += (unsigned long)(PAK_US() - t0);
    discpak_chunks++;
    if (r->cached >= 0 && (uint32_t)r->cached + 1 != c) memset(r->ex, 0, sizeof r->ex);   /* a jump: start afresh */
    for (k = 0; k < r->chunk_sectors && at + 7 <= rsize; k++) {
        uint8_t *s = r->cache + k * RAW;
        const uint8_t *rec = recbuf + at;
        uint32_t len = (uint32_t)(rec[5] << 8 | rec[6]);
        if (len > RAW - 24 || at + 7 + len > rsize) break;   /* a damaged record: the rest of the chunk reads empty */
        memset(s, 0, RAW);
        memset(s + 1, 0xFF, 10);
        s[15] = 2;                               /* mode 2 */
        memcpy(s + 16, rec, 4);
        memcpy(s + 20, rec, 4);
        memcpy(s + 24, rec + 7, len);
        if (rec[4] == 1) {                       /* compact music: marked, expanded by disc_sector_ready */
            s[12] = 'Z';
            s[13] = (uint8_t)(r - rtz);
            s[14] = 1;
        }
        at += 7 + len;
    }
    for (; k < r->chunk_sectors; k++) memset(r->cache + k * RAW, 0, RAW);
    r->cached = (int32_t)c;
    return 1;
}

void disc_sector_ready(unsigned char *s)
{
    uint8_t compact[XA_COMPACT_BYTES];
    int16_t music[XA_STEREO_FRAMES];
    uint64_t t0;
    if (s[12] != 'Z' || s[14] != 1 || s[13] >= MAX_RTZ) return;
    t0 = PAK_US();
    memcpy(compact, s + 24, sizeof compact);
    xa_compact_music(compact, &rtz[s[13]].ex[s[17] & 31], music, s + 24);
    audio_music_attach(s + 24, music);
    s[12] = s[13] = s[14] = 0;
    discpak_expanded++;
    discpak_expand_us += (unsigned long)(PAK_US() - t0);
}

static const uint8_t *rtz_sector(Rtz *r, uint32_t lba)
{
    uint32_t c = lba / r->chunk_sectors;
    if (lba >= r->sectors) return 0;
    if ((int32_t)c != r->cached && !load_chunk(r, c)) { r->cached = -1; return 0; }
    r->last_use = ++use_clock;
    return r->cache + (lba % r->chunk_sectors) * RAW;
}

static FILE *new_file(Rtz *r, const void *mem, uint32_t size)
{
    int i;
    for (i = 0; i < MAX_OPEN; i++) {
        struct DFile *d = &files[(next_slot + i) % MAX_OPEN];
        if (d->open) continue;
        next_slot = (next_slot + i + 1) % MAX_OPEN;
        free(d->owned);
        memset(d, 0, sizeof *d);
        d->open = 1;
        d->rtz = r;
        d->mem = mem;
        d->size = size;
        if (r) r->users++;
        return (FILE *)d;
    }
    fprintf(stderr, "  [pak] all %d open files are in use\n", MAX_OPEN);
    return 0;
}

/* stdin, stdout, stderr and real files are the C library's: they go past this layer */
static struct DFile *is_ours(FILE *f)
{
    struct DFile *d = (struct DFile *)f;
    return d >= files && d < files + MAX_OPEN ? d : 0;
}

static FILE *nvr_open(const char *mode)
{
    FILE *f;
    if (mode[0] == 'w') {
        nvr_exists = nvr_dirty = 1;
        disc_nvr_size = 0;
    }
    if (!nvr_exists && disc_nvr_size) nvr_exists = 1;   /* loaded from the EEPROM at start-up */
    if (!nvr_exists) return 0;
    f = new_file(0, disc_nvr, disc_nvr_size);
    if (f) ((struct DFile *)f)->nvr = 1;
    return f;
}

static void nvr_store(void)
{
    if (!nvr_dirty) return;
    nvr_dirty = 0;
    if (disc_nvr_changed) disc_nvr_changed();
}

FILE *disc_fopen(const char *path, const char *mode)
{
    const char *base = path, *p;
    size_t n;
    for (p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    n = strlen(base);
    if (!strncmp(path, "saves/", 6)) return nvr_open(mode);
#ifdef DISCPAK_PASS_WRITES                              /* PC tests: --wav, frame dumps */
    if (mode[0] == 'w') return fopen(path, mode);
#endif
    if (mode[0] != 'r' || mode[1] == '+') return 0;     /* the cartridge is read-only */
    if (n > 4 && !strcmp(base + n - 4, ".rtf")) {
        Rtz *r = rtz_open(base);
        return r ? new_file(r, 0, r->sectors * RAW) : 0;
    } else {
        char rp[64];
        FILE *f, *d;
        long size;
        uint8_t *buf;
        snprintf(rp, sizeof rp, DISCPAK_ROOT "%s", base);
        if (!(f = fopen(rp, "rb"))) return 0;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        buf = malloc(size ? (size_t)size : 1);
        if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) { free(buf); fclose(f); return 0; }
        fclose(f);
        if (!(d = new_file(0, buf, (uint32_t)size))) { free(buf); return 0; }
        ((struct DFile *)d)->owned = buf;
        return d;
    }
}

FILE *disc_fmemopen(const void *data, size_t size)
{
    return new_file(0, data, (uint32_t)size);
}

size_t disc_fread(void *out, size_t size, size_t count, FILE *f)
{
    struct DFile *d = is_ours(f);
    uint8_t *to = out;
    uint32_t want = (uint32_t)(size * count), done = 0;
    if (!d) return (fread)(out, size, count, f);
    if (!d->open) return 0;
    if (d->nvr) d->size = disc_nvr_size;
    if (d->pos >= d->size) want = 0;                    /* (compared so that a far position can't wrap around) */
    else if (want > d->size - d->pos) want = d->size - d->pos;
    if (!d->rtz) {
        memcpy(to, d->mem + d->pos, want);
        done = want;
    }
    while (done < want) {
        uint32_t off = d->pos + done, in = off % RAW, n = RAW - in;
        const uint8_t *s = rtz_sector(d->rtz, off / RAW);
        if (!s) break;
        if (n > want - done) n = want - done;
        memcpy(to + done, s + in, n);
        done += n;
    }
    d->pos += done;
    return size ? done / size : 0;
}

int disc_fgetc(FILE *f)
{
    struct DFile *d = is_ours(f);
    unsigned char c;
    if (!d) return (fgetc)(f);
    return disc_fread(&c, 1, 1, f) == 1 ? c : EOF;
}

int disc_fseek(FILE *f, long off, int whence)
{
    struct DFile *d = is_ours(f);
    if (!d) return (fseek)(f, off, whence);
    if (!d->open) return -1;
    if (d->nvr) d->size = disc_nvr_size;
    {
        long to = whence == SEEK_SET ? off : whence == SEEK_CUR ? (long)d->pos + off : (long)d->size + off;
        if (to < 0) return -1;
        d->pos = (uint32_t)to;
    }
    return 0;
}

long disc_ftell(FILE *f)
{
    struct DFile *d = is_ours(f);
    return d ? (long)d->pos : (ftell)(f);
}

int disc_fclose(FILE *f)
{
    struct DFile *d = is_ours(f);
    if (!d) return (fclose)(f);
    if (d->nvr) nvr_store();
    if (d->rtz && d->rtz->users) d->rtz->users--;
    free(d->owned);
    d->owned = 0;
    d->open = 0;
    return 0;
}

int disc_fputc(int c, FILE *f)
{
    struct DFile *d = is_ours(f);
    if (!d) return (fputc)(c, f);
    if (!d->open || !d->nvr || d->pos >= NVR_SIZE) return EOF;
    disc_nvr[d->pos++] = (uint8_t)c;
    if (d->pos > disc_nvr_size) disc_nvr_size = d->pos;
    nvr_dirty = 1;
    return c;
}

size_t disc_fwrite(const void *data, size_t size, size_t count, FILE *f)
{
    struct DFile *d = is_ours(f);
    const uint8_t *p = data;
    size_t i, n = size * count;
    if (!d) return (fwrite)(data, size, count, f);
    for (i = 0; i < n; i++)
        if (disc_fputc(p[i], f) == EOF) break;
    return size ? i / size : 0;
}

int disc_fflush(FILE *f)
{
    struct DFile *d = is_ours(f);
    if (!d) return (fflush)(f);
    if (d->nvr) nvr_store();
    return 0;
}
