/*
 * window_n64.c - the N64 side of window.c: start-up, the controller as the CD-i pointer, the game's clock, the OS-9
 * tick, and the NVRAM in the cartridge's EEPROM. The picture is in display_n64.c, the sound in audio_n64.c.
 *
 * Controller: stick or d-pad = move the pointer, A = button 1, B = button 2, START + Z = show the messages.
 * The game's files are in the cartridge (rom:/), packed from YOUR disc by tools/build_n64.py.
 */
#include "n64_libdragon.h"
#include <stdarg.h>

#include "m68k.h"
#include "runtime.h"
#include "settings.h"

#undef main

#define PTR_W 768
#define PTR_H 560

int full_frame;
int headless;
int hotel_main(int argc, char **argv);
extern int display_present(void);
extern void display_n64_init(void);
extern void display_n64_messages(int on);

static int ptr_x = PTR_W / 2, ptr_y = PTR_H / 2, ptr_buttons;
static unsigned long refresh_count;
static int eeprom_kind;              /* EEPROM_NONE, EEPROM_4K or EEPROM_16K */

/* Only crash reports disassemble; the room it takes is better spent */
unsigned int m68k_disassemble(char *str, unsigned int pc, unsigned int cpu_type)
{
    (void)pc;
    (void)cpu_type;
    str[0] = 0;
    return 2;
}

void n64_exit(int code)
{
    display_n64_messages(1);
    fprintf(stderr, "stopped (%d).\n", code);
    for (;;) {
        display_present();
        wait_ms(100);
    }
}

clock_t port_clock(void)
{
    return (clock_t)get_ticks_ms();
}

/* The game spins on the OS-9 tick counter without any system call, so a timer keeps it moving, like the ticker
   thread on the other ports. */
static void tick_irq(int ovfl)
{
    (void)ovfl;
    os9_tick();
}

/* ---- NVRAM in the EEPROM. The save file starts with its size (2 bytes), so a blank EEPROM reads as no file. ---- */

static size_t eeprom_bytes(void)
{
    return eeprom_kind == EEPROM_16K ? 2048 : eeprom_kind == EEPROM_4K ? 512 : 0;
}

/* What the EEPROM holds: each 8-byte block takes about 6 ms to write (the whole 16K one 1.5 s, with the game and the
   sound stopped), so only the blocks that changed are written */
static uint8_t eeprom_copy[2048];

static void nvr_load(void)
{
    uint8_t *buf = eeprom_copy;
    size_t cap = eeprom_bytes();
    unsigned n;
    if (!cap) return;
    eeprom_read_bytes(buf, 0, cap);
    n = (unsigned)(buf[0] << 8 | buf[1]);
    if (n && n <= cap - 2 && n <= NVR_SIZE) {
        memcpy(disc_nvr, buf + 2, n);
        disc_nvr_size = n;
    }
}

static void nvr_save(void)
{
    uint8_t buf[2048];
    size_t cap = eeprom_bytes(), n = disc_nvr_size, used, b, written = 0;
    if (!cap) return;
    if (n > cap - 2) {
        fprintf(stderr, "  [nvr] save file is %u bytes, the EEPROM holds %u: cut\n", (unsigned)n, (unsigned)(cap - 2));
        n = cap - 2;
    }
    buf[0] = (uint8_t)(n >> 8);
    buf[1] = (uint8_t)n;
    memcpy(buf + 2, disc_nvr, n);
    used = (n + 2 + 7) & ~(size_t)7;
    memset(buf + n + 2, 0, used - (n + 2));
    for (b = 0; b < used; b += 8)
        if (memcmp(buf + b, eeprom_copy + b, 8)) {
            eeprom_write((uint8_t)(b / 8), buf + b);
            memcpy(eeprom_copy + b, buf + b, 8);
            written++;
        }
    fprintf(stderr, "  [nvr] saved: %u of %u blocks written\n", (unsigned)written, (unsigned)(used / 8));
}

void window_init(void)
{
    settings_load();                 /* no options file in a cartridge: the defaults */
    audio_init();
    audio_set_volume(settings.volume);
    new_timer(TIMER_TICKS(5000), TF_CONTINUOUS, tick_irq);   /* 200 ticks a second */
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void read_input(void)
{
    joypad_inputs_t in;
    joypad_buttons_t down;
    int dx = 0, dy = 0, b = 0;
    joypad_poll();
    in = joypad_get_inputs(JOYPAD_PORT_1);
    down = joypad_get_buttons_pressed(JOYPAD_PORT_1);
    if (in.btn.start && down.z) display_n64_messages(-1);
    /* the stick moves the pointer at a speed that follows how far it's pushed, past a small dead zone */
    if (in.stick_x > 10 || in.stick_x < -10) dx = in.stick_x / 12;
    if (in.stick_y > 10 || in.stick_y < -10) dy = -in.stick_y / 12;
    if (in.btn.d_left) dx -= 6;
    if (in.btn.d_right) dx += 6;
    if (in.btn.d_up) dy -= 6;
    if (in.btn.d_down) dy += 6;
    if (in.btn.a) b |= 1;
    if (in.btn.b) b |= 2;
    ptr_x = clampi(ptr_x + dx, 0, PTR_W - 1);
    ptr_y = clampi(ptr_y + dy, 0, PTR_H - 1);
    ptr_buttons = b;
}

void window_tick(void)
{
    static unsigned long next_input, next_report, pictures, draw_ms, polls;
    static unsigned seen;
    static unsigned long seen_ms, next_draw, last_pic, max_took, max_gap;
    unsigned long now = (unsigned long)port_clock();
    polls++;
    /* Drawing a picture takes the CPU 20 ms or more, and the game only gets it back between rt_polls: drawing at
       every due field left it 256 branches a picture, and loops that count on work (the intro's waits) never
       ended. So the game gets at least as long as the last picture took before the next one. */
    if (now >= next_draw && display_frame_due(&seen, &seen_ms)) {
        unsigned long a = (unsigned long)port_clock(), took;
        if (display_present()) {
            pictures++;
            took = (unsigned long)port_clock() - a;
            draw_ms += took;
            if (took > max_took) max_took = took;
            if (last_pic && a - last_pic > max_gap) max_gap = a - last_pic;
            last_pic = a;
            next_draw = a + took + (took < 50 ? took : 50);   /* a slow picture doesn't freeze the next ones */
        }
    }
    if (now < next_input) return;
    next_input = now + 20;
    refresh_count++;
    read_input();
    if (now >= next_report) {       /* the speed, in the emulator's log (ISViewer) */
        extern volatile unsigned long audio_frames_out, audio_frames_sound, audio_dry;
        extern unsigned long discpak_inflate_us, discpak_expand_us, discpak_expanded, discpak_chunks;
        fprintf(stderr, "  [n64] %lu s: %lu pictures, %lu ms each (worst %lu, longest gap %lu), %lu polls, %lu audio "
                "sectors; disc %lu chunks: inflate %lu ms, music %lu sectors %lu ms; audio out %lu frames, %lu with "
                "sound, ran dry %lu times\n", now / 1000, pictures, pictures ? draw_ms / pictures : 0, max_took,
                max_gap, polls, audio_sector_count(), discpak_chunks, discpak_inflate_us / 1000, discpak_expanded,
                discpak_expand_us / 1000, audio_frames_out, audio_frames_sound, audio_dry);
        discpak_inflate_us = discpak_expand_us = discpak_expanded = discpak_chunks = 0;
        audio_frames_out = audio_frames_sound = audio_dry = 0;
        next_report = now + 5000;
        pictures = draw_ms = polls = max_took = max_gap = 0;
    }
}

/* Smooth pacing belongs to monitors: the N64 keeps to the clock, like the DS */
int window_refreshes_per_field(void) { return 0; }
unsigned long window_refresh_count(void) { return refresh_count; }

void window_sleep(int ms)
{
    wait_ms((unsigned long)ms);
}

void window_set_pointer(int x, int y)
{
    ptr_x = clampi(x, 0, PTR_W - 1);
    ptr_y = clampi(y, 0, PTR_H - 1);
}

void window_pointer(int *x, int *y, int *buttons)
{
    int scripted;
    window_tick();
    scripted = input_script ? script_buttons(&ptr_x, &ptr_y) : 0;
    *x = ptr_x;
    *y = ptr_y;
    *buttons = ptr_buttons | scripted;
}

/* Everything is in the cartridge: nothing to look for */
void find_game_files(int given)
{
    (void)given;
}

/* The recompiled game calls deep, and libdragon's own stack is 64 KB with the heap allowed to grow up to it: the
   game runs on a stack of its own, as on the DS */
#define GAME_STACK (256 * 1024)
static uint64_t game_stack[GAME_STACK / 8] __attribute__((aligned(16)));

static void game(void)
{
#ifdef N64_INPUT
    input_script = N64_INPUT;
#endif
#ifdef N64_TRACE                          /* make -f port/n64/Makefile N64_TRACE=1: the runtime's --trace log */
    static char *argv[] = { "HotelMario", "--trace", 0 };
    hotel_main(2, argv);
#else
    static char *argv[] = { "HotelMario", 0 };
    hotel_main(1, argv);
#endif
}

static void on_game_stack(void)
{
    /* o64 ABI: leave the callee its argument save area below the top */
    void *top = (uint8_t *)game_stack + GAME_STACK - 64;
    __asm__ volatile(
        "move $s0, $sp\n\t"
        "move $sp, %0\n\t"
        "jalr %1\n\t"
        "move $sp, $s0\n\t"
        :
        : "r"(top), "r"(game)
        : "s0", "$1", "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15",
          "$24", "$25", "$31", "hi", "lo", "$f0", "$f1", "$f2", "$f3", "$f4", "$f5", "$f6", "$f7", "$f8", "$f9",
          "$f10", "$f11", "$f12", "$f13", "$f14", "$f15", "$f16", "$f17", "$f18", "$f19", "memory");
}

int main(void)
{
    debug_init_isviewer();
    debug_init_usblog();
    dfs_init(DFS_DEFAULT_LOCATION);
    timer_init();
    joypad_init();
    display_n64_init();
    eeprom_kind = eeprom_present();
    nvr_load();
    disc_nvr_changed = nvr_save;
    fprintf(stderr, "Hotel Mario N64 port: %s, EEPROM %s\n", is_memory_expanded() ? "8 MB" : "4 MB",
            eeprom_kind == EEPROM_16K ? "16K" : eeprom_kind == EEPROM_4K ? "4K" : "none");
    {   /* the interpreter's tables, while the screen is still black (interp.c) */
        extern void interp_warm_up(void);
        unsigned long t = (unsigned long)port_clock();
        interp_warm_up();
        fprintf(stderr, "interpreter ready in %lu ms\n", (unsigned long)port_clock() - t);
    }
    on_game_stack();
    return 0;
}
