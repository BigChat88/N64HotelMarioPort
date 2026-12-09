/*
 * intro_n64.c - the "powered by libdragon" dragon, shown when the cartridge starts (about 5 seconds, silent).
 *
 * Taken from the N64 Dark Forces port (src/n64/intro_n64.cpp), itself from the N64 Doom port (src/i_intro.c), adapted
 * from lambertjamesd/n64brew2025's src/intro/logo.c (logo_libdragon), which credits:
 *
 *   logo_libdragon and logo_n64brew sourced from the N64brew-GameJam2024 repository
 *
 *   Copyright (c) 2024 N64brew
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 *   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 *   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
 *   to permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 *   the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 *   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
 *   CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 *   IN THE SOFTWARE.
 *
 * The animation was laid out in 640x480; it is drawn at half scale on a 320x240 screen of its own, opened and closed
 * here before the game's display starts. The images are assets/intro/*.png, made into rom:/dragonN.i8 by
 * tools/build_n64.py (u16 width, height, stride, then I8 rows).
 */
#include "n64_libdragon.h"
#include <malloc.h>

#define SCREEN_W 320
#define SCREEN_H 240
#define SCALE    ((float)SCREEN_H / 480.0f)

static float sxf(float v) { return v * SCALE; }
static int sx(float v) { return (int)sxf(v); }

typedef struct {
    surface_t surf;
    void *pixels;
} Image;

static int load_image(Image *im, const char *path)
{
    unsigned char h[6];
    unsigned w, ht, stride;
    FILE *f = fopen(path, "rb");
    im->pixels = 0;
    if (!f) return 0;
    if (fread(h, 1, 6, f) != 6) { fclose(f); return 0; }
    w = h[0] << 8 | h[1];
    ht = h[2] << 8 | h[3];
    stride = h[4] << 8 | h[5];
    im->pixels = memalign(16, stride * ht);    /* the RDP loads textures from 8-byte aligned memory */
    if (!im->pixels || fread(im->pixels, 1, stride * ht, f) != stride * ht) {
        fclose(f);
        free(im->pixels);
        im->pixels = 0;
        return 0;
    }
    fclose(f);
    data_cache_hit_writeback(im->pixels, stride * ht);
    im->surf = surface_make(im->pixels, FMT_I8, w, ht, stride);
    return 1;
}

void intro_n64_play(void)
{
    const color_t RED = RGBA32(221, 46, 26, 255), WHITE = RGBA32(255, 255, 255, 255);
    static const char *const names[4] = { "rom:/dragon1.i8", "rom:/dragon2.i8", "rom:/dragon3.i8", "rom:/dragon4.i8" };
    Image d[4];
    float angle1 = 3.2f, angle2 = 1.9f, angle3 = 0.9f;
    float scale1 = 0.0f, scale2 = 0.4f, scale3 = 0.8f, scroll4 = 400.0f;
    const int X0 = 10, Y0 = 30;                 /* where the animation sits (centres it) */
    uint32_t ms0;
    int i, ok = 1;

    for (i = 0; i < 4; i++) ok &= load_image(&d[i], names[i]);
    if (!ok) {                                  /* the intro is optional: skipped without its images */
        for (i = 0; i < 4; i++) free(d[i].pixels);
        return;
    }

    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_RESAMPLE);
    rdpq_init();
    ms0 = (uint32_t)get_ticks_ms();
    for (;;) {
        /* 0: the head turns, 1: body and tail turn and grow, 2: the name scrolls in, 3: fade out */
        const uint32_t tt = (uint32_t)get_ticks_ms() - ms0;
        int part = tt < 1000 ? 0 : tt < 1500 ? 1 : tt < 4000 ? 2 : tt < 5000 ? 3 : 4;
        color_t red = RED, white = WHITE;
        surface_t *fb;
        if (part == 4) break;

        /* quadratic ease-out */
        angle1 -= angle1 * 0.04f; if (angle1 < 0.010f) angle1 = 0;
        if (part >= 1) {
            angle2 -= angle2 * 0.06f; if (angle2 < 0.01f) angle2 = 0;
            angle3 -= angle3 * 0.06f; if (angle3 < 0.01f) angle3 = 0;
            scale2 -= scale2 * 0.06f; if (scale2 < 0.01f) scale2 = 0;
            scale3 -= scale3 * 0.06f; if (scale3 < 0.01f) scale3 = 0;
        }
        if (part >= 2) scroll4 -= scroll4 * 0.08f;
        if (part >= 3) {
            red.a = (uint8_t)(255 - (tt - 4000) * 255 / 1000);
            white.a = (uint8_t)(255 - (tt - 4000) * 255 / 1000);
        }

        fb = display_get();
        rdpq_attach_clear(fb, NULL);

        /* The head is scissored so that it seems to jump out; at first also on the right, hiding its tail */
        if (angle1 > 1.0f) rdpq_set_scissor(0, 0, sx(X0 + 300), sx(Y0 + 240));
        else rdpq_set_scissor(0, 0, sx(640), sx(Y0 + 240));

        rdpq_set_mode_standard();
        rdpq_mode_alphacompare(1);
        rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY);
        rdpq_mode_combiner(RDPQ_COMBINER1((0, 0, 0, PRIM), (TEX0, 0, PRIM, 0)));
        rdpq_set_prim_color(red);
        rdpq_tex_blit(&d[0].surf, sx(X0 + 216), sx(Y0 + 205), &(rdpq_blitparms_t){
            .theta = angle1, .scale_x = (scale1 + 1) * SCALE, .scale_y = (scale1 + 1) * SCALE, .cx = 176, .cy = 171 });

        rdpq_set_scissor(0, 0, SCREEN_W, SCREEN_H);

        {   /* a black rectangle fading in downwards, over the head's tail */
            float vtx[4][6] = {
                { sxf(X0 + 0),   sxf(Y0 + 180), 0, 0, 0, 0 },
                { sxf(X0 + 200), sxf(Y0 + 180), 0, 0, 0, 0 },
                { sxf(X0 + 200), sxf(Y0 + 240), 0, 0, 0, 1 },
                { sxf(X0 + 0),   sxf(Y0 + 240), 0, 0, 0, 1 },
            };
            rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
            rdpq_mode_dithering(DITHER_NOISE_NOISE);
            rdpq_triangle(&TRIFMT_SHADE, vtx[0], vtx[1], vtx[2]);
            rdpq_triangle(&TRIFMT_SHADE, vtx[0], vtx[2], vtx[3]);
        }

        if (part >= 1) {                        /* body and tail, fading in */
            color_t c = red;
            c.r = (uint8_t)(c.r * (1 - scale3));
            c.g = (uint8_t)(c.g * (1 - scale3));
            c.b = (uint8_t)(c.b * (1 - scale3));
            rdpq_set_mode_standard();
            rdpq_mode_alphacompare(1);
            rdpq_mode_blender(RDPQ_BLENDER_MULTIPLY);
            rdpq_mode_combiner(RDPQ_COMBINER1((0, 0, 0, PRIM), (TEX0, 0, PRIM, 0)));
            rdpq_set_prim_color(c);
            rdpq_tex_blit(&d[1].surf, sx(X0 + 246), sx(Y0 + 230), &(rdpq_blitparms_t){
                .theta = angle2, .scale_x = (1 - scale2) * SCALE, .scale_y = (1 - scale2) * SCALE, .cx = 145, .cy = 113 });
            rdpq_tex_blit(&d[2].surf, sx(X0 + 266), sx(Y0 + 256), &(rdpq_blitparms_t){
                .theta = -angle3, .scale_x = (1 - scale3) * SCALE, .scale_y = (1 - scale3) * SCALE, .cx = 91, .cy = 24 });
        }

        if (part >= 2) {                        /* the name, scrolling in */
            rdpq_set_prim_color(white);
            rdpq_tex_blit(&d[3].surf, sx(X0 + 161 + (int)scroll4), sx(Y0 + 182), &(rdpq_blitparms_t){
                .scale_x = SCALE, .scale_y = SCALE });
        }

#ifdef N64_SHOTS                                /* test ROMs: the intro can be in the shots too (display_n64.c) */
        {
            extern int shot_maybe(surface_t *s, unsigned long now);
            if (!shot_maybe(fb, (unsigned long)get_ticks_ms())) rdpq_detach_show();
        }
#else
        rdpq_detach_show();
#endif
    }

    rspq_wait();
    for (i = 0; i < 4; i++) free(d[i].pixels);
    rdpq_close();                               /* the game's display (display_n64.c) opens both again */
    display_close();
}
