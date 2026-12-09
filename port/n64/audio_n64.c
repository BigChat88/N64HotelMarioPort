/*
 * audio_n64.c - the N64 side of audio.c: CD-i ADPCM sectors decoded into a ring of 37.8 kHz stereo samples, which
 * the audio interface plays from its interrupt (libdragon's buffer callback).
 *
 * What keeps it clean (the same family of problems as the N64 Doom port's audio):
 *   - the AI's real rate isn't 37.8 kHz (37.6 on NTSC, measured): fill() resamples from the ring, with linear
 *     interpolation, and leans the rate a fraction of a percent to keep the ring about 0.15 s full. Otherwise the
 *     ring grew until whole stretches had to be dropped, a click each time.
 *   - running dry (the game late with a sector), audio_stop and pause never cut the wave: the last sample fades
 *     to silence over about 2 ms, and sound fades back in the same way.
 *   - 18.9 kHz sectors are doubled with the midpoint between samples, not each sample twice.
 *   - the stages' sound map holds the music on the left and the game's effects on the right (cd_mix ORs them into
 *     the right sound units): both go to both speakers, as the game's sc_atten sets the CD-i's mixer, the sum
 *     bent under full scale by a soft knee (cut hard, it clipped hundreds of samples whenever an effect met loud
 *     music). A stereo sector with a silent right (the music alone) plays its left on both sides.
 *   - the decoder clamps, and the volume only lowers.
 */
#include "n64_libdragon.h"
#include <string.h>

#include "m68k.h"
#include "runtime.h"
#include "xa_codec.h"

#define RING_RATE 37800
#define RING 16384                     /* stereo frames, a power of two */
#define MAX_LAG (RING_RATE / 2)
#define TARGET_LAG (RING_RATE * 15 / 100)
#define FADE_STEP 4                    /* gain 0..256 in 64 output samples */
#define KNEE 24576                     /* a sound map's music + effects: above this, compressed into the range */

const char *wav_path;                  /* --wav isn't available on the N64 */
static int16_t ring[RING * 2];
static volatile uint32_t rd, wr;       /* frames; rd moves in the interrupt, wr in the game */
static int volume = 10, paused, started;
static int cur_rate, cur_ch;
static XaHist hist[2];
static int16_t half_l, half_r;         /* the last 18.9 kHz sample, for the midpoints */
static unsigned long sectors_played;
static uint32_t step;                  /* ring frames per output sample, 16.16 */
static uint32_t frac;
static int gain, last_l, last_r;
volatile unsigned long audio_frames_out, audio_frames_sound, audio_dry;   /* for the speed report */
unsigned long mix_clipped;             /* samples clamped where the effects and the music add up */
unsigned long map_fx_sectors;          /* sound map sectors that carried effects */

static void fill(short *buf, size_t frames)
{
    size_t i;
    uint32_t r = rd, w = wr, st = step;
    uint32_t avail = w - r;
    audio_frames_out += frames;
    if (avail > TARGET_LAG + RING_RATE / 20) st += st >> 8;          /* behind: 0.4% faster */
    else if (avail < TARGET_LAG - RING_RATE / 20) st -= st >> 9;     /* ahead: 0.2% slower */
    for (i = 0; i < frames; i++) {
        int l, rr;
        if (!paused && w - r >= 2) {
            const int16_t *s0 = &ring[(r & (RING - 1)) * 2], *s1 = &ring[((r + 1) & (RING - 1)) * 2];
            int f = (int)(frac >> 1);                                 /* 15 bits, so the products fit */
            last_l = s0[0] + (((s1[0] - s0[0]) * f) >> 15);
            last_r = s0[1] + (((s1[1] - s0[1]) * f) >> 15);
            if (gain < 256) gain += FADE_STEP;
            frac += st;
            r += frac >> 16;
            frac &= 0xFFFF;
            audio_frames_sound++;
        } else {
            if (gain > 0) { gain -= FADE_STEP; if (!paused && gain == 256 - FADE_STEP) audio_dry++; }
        }
        l = (last_l * gain >> 8) * volume / 10;
        rr = (last_r * gain >> 8) * volume / 10;
        buf[2 * i] = (short)l;
        buf[2 * i + 1] = (short)rr;
    }
    rd = r;
}

void audio_init(void)
{
    lib_audio_init(RING_RATE, 4);
    step = (uint32_t)(((uint64_t)RING_RATE << 16) / (uint32_t)audio_get_frequency());
    audio_set_buffer_callback(fill);
    started = 1;
    /* libdragon starts the AI's DMA only from its write calls: one silent buffer gets it going, and from then on
       each AI interrupt asks fill() for more. With the callback alone nothing ever played. */
    audio_write_silence();
}

static void put(int16_t l, int16_t r)
{
    uint32_t w = wr;
    ring[(w & (RING - 1)) * 2] = l;
    ring[(w & (RING - 1)) * 2 + 1] = r;
    __asm__ volatile("" ::: "memory");     /* the samples are stored before the interrupt can see them counted */
    wr = w + 1;
}

/* The stages' music: each compact sector from the cartridge becomes the music's samples and a silent sector for the
   game (xa_compact_music), instead of being encoded again into ADPCM that this file decodes right away (7.6 ms a
   sector, 15% of the CPU in a stage, and a loss of quality). The samples are kept by the sector's address: where
   cdrtos.c read it, then where it copied it in the sound map. The game makes one map of one sector: a few places
   are plenty. */
#define MUSIC_SLOTS 4
static struct { const uint8_t *at; unsigned long age; int16_t pcm[XA_STEREO_FRAMES]; } music[MUSIC_SLOTS];
static unsigned long music_age;

static int music_find(const uint8_t *at)
{
    int i;
    for (i = 0; i < MUSIC_SLOTS; i++) if (music[i].at == at) return i;
    return -1;
}

void audio_music_attach(const unsigned char *sector, const short *pcm)
{
    int i = music_find(sector), k;
    if (i < 0)                                           /* the place used longest ago */
        for (i = 0, k = 1; k < MUSIC_SLOTS; k++) if (music[k].age < music[i].age) i = k;
    music[i].at = sector;
    music[i].age = ++music_age;
    memcpy(music[i].pcm, pcm, sizeof music[i].pcm);
}

void audio_music_copied(const unsigned char *from, const unsigned char *to)
{
    int i = music_find(from), j = music_find(to);
    if (j >= 0 && j != i) music[j].at = 0;               /* whatever was there before is gone */
    if (i >= 0) {
        music[i].at = to;
        music[i].age = ++music_age;
    }
}

void audio_sector(const uint8_t *payload, int coding)
{
    static int16_t pcm[XA_SECTOR_BYTES / 128 * 8 * 28];   /* 4032 */
    int rate = (coding & 0x04) ? 18900 : 37800, ch = (coding & 0x01) ? 2 : 1, n, i, m;
    sectors_played++;
    if (!started || (coding & 0x30)) return;              /* 8-bit level A is not used by this disc */
    if (rate != cur_rate || ch != cur_ch) {
        cur_rate = rate;
        cur_ch = ch;
        memset(hist, 0, sizeof hist);
        half_l = half_r = 0;
    }
    if (ch == 2 && rate == 37800 && (m = music_find(payload)) >= 0 && xa_music_marked(payload)) {
        /* music from the cartridge: its samples on the left, only the right units (the game's effects) decoded.
           The marks say the game hasn't put anything else there since. */
        static int16_t right[XA_STEREO_FRAMES];
        xa_decode_right(payload, &hist[1], right);
        for (i = 0; i < XA_STEREO_FRAMES; i++) {
            pcm[2 * i] = music[m].pcm[i];
            pcm[2 * i + 1] = right[i];
        }
        n = 2 * XA_STEREO_FRAMES;
    } else {
        n = xa_decode_sector(payload, ch == 2, hist, pcm);
    }
    if (ch == 2) {
        if (coding & AUDIO_MAP) {
            /* a sound map: the music on the left, the game's effects on the right, and the game's sc_atten sends
               both to both speakers. The sum is clamped (it's where the effects meet loud music). */
            for (i = 1; i < n && !pcm[i]; i += 2) ;
            if (i < n) map_fx_sectors++;
            for (i = 0; i < n; i += 2) {
                int s = pcm[i] + pcm[i + 1];
                if (s > KNEE || s < -KNEE) {          /* a soft knee: the peaks bent into the range, not cut */
                    int a = s < 0 ? -s : s;
                    a = KNEE + (a - KNEE) * (32767 - KNEE) / (65536 - KNEE);
                    if (a > 32767) { a = 32767; mix_clipped++; }
                    s = s < 0 ? -a : a;
                }
                pcm[i] = pcm[i + 1] = (int16_t)s;
            }
        } else {
            /* left alone (the cartridge's compact music, or the disc's own): both speakers, as sc_atten has it */
            for (i = 1; i < n && !pcm[i]; i += 2) ;
            if (i >= n) for (i = 1; i < n; i += 2) pcm[i] = pcm[i - 1];
        }
    }
    disable_interrupts();
    if (wr - rd > MAX_LAG) rd = wr - MAX_LAG / 2;          /* far behind (a long stall): drop the oldest */
    enable_interrupts();
    if (wr - rd + (uint32_t)n * 2 >= RING) return;         /* no room even then */
    for (i = 0; i < n; i += ch) {
        int16_t l = pcm[i], r = ch == 2 ? pcm[i + 1] : pcm[i];
        if (rate != 37800) {
            put((int16_t)((half_l + l) >> 1), (int16_t)((half_r + r) >> 1));
            half_l = l;
            half_r = r;
        }
        put(l, r);
    }
}

void audio_set_volume(int v) { volume = v < 0 ? 0 : v > 10 ? 10 : v; }

void audio_pause(int p) { paused = p; }

void audio_stop(void)                  /* playback ended or was aborted: silence what is still queued */
{
    disable_interrupts();
    rd = wr;
    enable_interrupts();
    memset(hist, 0, sizeof hist);
    half_l = half_r = 0;
}

unsigned long audio_sector_count(void) { return sectors_played; }
