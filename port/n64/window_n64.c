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
static unsigned long idle_us;       /* time the game spent waiting (window_sleep), for the speed report */
static int eeprom_kind;              /* EEPROM_NONE, EEPROM_4K or EEPROM_16K */
static int warm_start;               /* started by RESET or by restart_cartridge: no logos */

/* Only crash reports disassemble; the room it takes is better spent */
unsigned int m68k_disassemble(char *str, unsigned int pc, unsigned int cpu_type)
{
    (void)pc;
    (void)cpu_type;
    str[0] = 0;
    return 2;
}

/* The game ended the way it does on a CD-i, where the player goes back to its own menu (after a game over and the
   credits): start the cartridge again, as the RESET button would. IPL2 leaves the ROM's boot code (0x40-0xFFF) in
   the RSP's DMEM and jumps there; this does the same, with the RCP quiet and the boot flags of a warm reset. */
__attribute__((noreturn)) static void restart_cartridge(void)
{
    volatile uint32_t *const sp_status = (uint32_t *)0xA4040010, *const sp_dma_busy = (uint32_t *)0xA4040018;
    volatile uint32_t *const pi_status = (uint32_t *)0xA4600010, *const si_status = (uint32_t *)0xA4800018;
    volatile uint32_t *const dmem = (uint32_t *)0xA4000000, *const rom = (uint32_t *)0xB0000000;
    uint32_t tv = (uint32_t)get_tv_type(), i;

    fprintf(stderr, "the game has ended: starting again\n");
    disable_interrupts();
    *(volatile uint32_t *)0xA4500008 = 0;           /* AI: no more sound DMA */
    *(volatile uint32_t *)0xA4400024 = 0;           /* VI: blank the picture */
    *sp_status = 0x2;                                /* RSP: halt */
    while (*sp_dma_busy) {}
    while (*pi_status & 3) {}
    while (*si_status & 3) {}
    *(volatile uint32_t *)0xA430000C = 0x555;       /* MI: mask every RCP interrupt */
    data_cache_writeback_invalidate_all();
    for (i = 0x40 / 4; i < 0x1000 / 4; i++) dmem[i] = rom[i];
    asm volatile(
        "move $s4, %0\n"                             /* TV type (first: %0 may be any of the others) */
        "move $s3, $zero\n"                          /* ROM type: cartridge */
        "li $s5, 1\n"                                /* reset type: warm */
        "li $s6, 0x3f\n"                             /* CIC seed */
        "move $s7, $zero\n"
        "move $t1, $zero\n"                          /* as IPL2 leaves them (boot_trampoline.S reads t3) */
        "li $t2, 0x40\n"
        "li $t3, 0xA4000040\n"
        "li $ra, 0xA4001550\n"
        "li $sp, 0xA4001FF0\n"
        "jr $t3\n"
        "nop\n"
        :: "r"(tv) : "memory");
    __builtin_unreachable();
}

void n64_exit(int code)
{
    if (code == 0) restart_cartridge();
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

#ifdef N64_PROF
/* Test ROMs (make N64_PROF='70,130'): where the CPU is, 2000 times a second between those seconds, counted in 64-byte
   pieces of the program; then the busiest pieces go to the log for tools/n64/prof_report.py. While the interpreter
   runs (the screens' code modules streamed from the disc), its 68000 address too ([prof68]), and how often each
   interpreted routine was called. (A static table: the colour lines' 550 KB are allocated after it.) */
#define PROF_SHIFT 6
#define PROF_SPAN (2u << 20)
static uint32_t prof_hits[PROF_SPAN >> PROF_SHIFT];
static unsigned long prof_total, prof_outside;
static int prof_state;              /* 0 before, 1 sampling, 2 done */
static uint32_t prof_68k[0x140000 >> 5];   /* the interpreter's 68000 address, 32 bytes a piece */
static unsigned long prof_interp;
extern int interp_running(void);
extern unsigned interp_pc(void);
extern uint32_t prof_icall_addr[64];
extern unsigned long prof_icall_n[64];

/* memset, memcmp and memcpy are wrapped (the Makefile's --wrap): calls and bytes for each place they're called from,
   while sampling ([prof] lib lines) */
#define LIB_SITES 128
static struct { uint32_t ra; char what; unsigned long calls, bytes; } lib_site[LIB_SITES];

static void lib_count(char what, void *ra, size_t n)
{
    unsigned i;
    if (prof_state != 1) return;
    for (i = 0; i < LIB_SITES; i++) {
        if (!lib_site[i].ra) { lib_site[i].ra = (uint32_t)(uintptr_t)ra; lib_site[i].what = what; }
        if (lib_site[i].ra == (uint32_t)(uintptr_t)ra) { lib_site[i].calls++; lib_site[i].bytes += n; return; }
    }
}

void *__real_memset(void *d, int c, size_t n);
void *__real_memcpy(void *d, const void *s, size_t n);
int __real_memcmp(const void *a, const void *b, size_t n);
void *__wrap_memset(void *d, int c, size_t n) { lib_count('s', __builtin_return_address(0), n); return __real_memset(d, c, n); }
void *__wrap_memcpy(void *d, const void *s, size_t n) { lib_count('c', __builtin_return_address(0), n); return __real_memcpy(d, s, n); }
int __wrap_memcmp(const void *a, const void *b, size_t n) { lib_count('m', __builtin_return_address(0), n); return __real_memcmp(a, b, n); }

static void prof_irq(int ovfl)
{
    uint32_t pc;
    (void)ovfl;
    if (prof_state != 1) return;
    pc = (uint32_t)C0_EPC() - 0x80000000u;
    prof_total++;
    if (pc < PROF_SPAN) prof_hits[pc >> PROF_SHIFT]++;
    else prof_outside++;
    if (interp_running()) {
        uint32_t a = interp_pc();
        prof_interp++;
        if (a < 0x140000) prof_68k[a >> 5]++;
    }
}

static void prof_tick(unsigned long now)
{
    static const unsigned at[] = { N64_PROF };
    if (prof_state == 0 && now >= at[0] * 1000ul) {
        prof_state = 1;
        new_timer(TIMER_TICKS(500), TF_CONTINUOUS, prof_irq);
    } else if (prof_state == 1 && now >= at[1] * 1000ul) {
        unsigned n = PROF_SPAN >> PROF_SHIFT, i;
        unsigned long least, rest = 0;
        prof_state = 2;
        least = prof_total / 4000 + 1;      /* the pieces with 0.025% of the samples or more; the rest summed */
        fprintf(stderr, "[prof] samples %lu outside %lu\n", prof_total, prof_outside);
        for (i = 0; i < n; i++) {
            if (!prof_hits[i]) continue;
            if (prof_hits[i] < least) { rest += prof_hits[i]; continue; }
            fprintf(stderr, "[prof] %08lx %lu\n", (unsigned long)(0x80000000u + (i << PROF_SHIFT)),
                    (unsigned long)prof_hits[i]);
        }
        for (i = 0; i < LIB_SITES && lib_site[i].ra; i++)
            if (lib_site[i].bytes >= 65536)
                fprintf(stderr, "[prof] lib %c from %08lx %lu calls %lu bytes\n", lib_site[i].what,
                        (unsigned long)lib_site[i].ra, lib_site[i].calls, lib_site[i].bytes);
        fprintf(stderr, "[prof] interpreter %lu\n", prof_interp);
        for (i = 0; i < 0x140000 >> 5; i++)
            if (prof_68k[i] >= least) fprintf(stderr, "[prof68] %06lx %lu\n", (unsigned long)(i << 5), (unsigned long)prof_68k[i]);
        for (i = 0; i < 64 && prof_icall_addr[i]; i++)
            fprintf(stderr, "[prof] call %06lx %lu\n", (unsigned long)prof_icall_addr[i], prof_icall_n[i]);
        fprintf(stderr, "[prof] rest %lu\n[prof] end\n", rest);
    }
}
#else
#define prof_tick(now) ((void)0)
#endif

void window_init(void)
{
    settings_load();                 /* no options file in a cartridge: the defaults */
    if (warm_start) settings.skip_philips = 1;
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
#ifdef N64_POKE
    {   /* Test ROMs (make N64_POKE='ms:addr=value;...', hex addr/value): at each time, write a 16-bit word, as
           HM_POKE on the PC. 2057a=0 (open doors) with 2087e=0 (Bowser's phase) wins a stage. */
        static int n = -1;
        static long at[8];
        static unsigned addr[8], val[8];
        int i;
        if (n < 0) {
            const char *s = N64_POKE;
            int used;
            for (n = 0; n < 8 && sscanf(s, "%ld:%x=%x%n", &at[n], &addr[n], &val[n], &used) == 3; n++) {
                s += used;
                if (*s == ';') s++;
            }
        }
        for (i = 0; i < n; i++)
            if (at[i] >= 0 && (long)now >= at[i]) {
                wr16(addr[i], val[i]);
                fprintf(stderr, "  [poke] %06x = %04x at %lu ms\n", addr[i], val[i], now);
                at[i] = -1;
            }
    }
#endif
    prof_tick(now);
    refresh_count++;
    read_input();
    if (now >= next_report) {       /* the speed, in the emulator's log (ISViewer) */
        extern volatile unsigned long audio_frames_out, audio_frames_sound, audio_dry;
        extern unsigned long discpak_inflate_us, discpak_expand_us, discpak_expanded, discpak_chunks;
        extern unsigned frame_syncs, n64_mario_calls;
        extern unsigned long xa_clipped, mix_clipped, map_fx_sectors;
#ifdef N64_CHECK
        {   /* the game writing past the CD-i memory the N64 keeps (into the spare part of RAM[]) */
            uint32_t a;
            for (a = RAM_SIZE; a <= RAM_MASK && !RAM[a]; a++) ;
            if (a <= RAM_MASK) fprintf(stderr, "  [check] written past the CD-i memory: %06lx\n", (unsigned long)a);
        }
#endif
        static unsigned last_syncs, last_mario;
        fprintf(stderr, "  [n64] %lu s: %lu pictures, %lu ms each (worst %lu, longest gap %lu), %lu polls, %lu audio "
                "sectors; disc %lu chunks: inflate %lu ms, music %lu sectors %lu ms; audio out %lu frames, %lu with "
                "sound, ran dry %lu times, clipped %lu decoding %lu mixing, %lu with effects; game frames %u, mario() %u; waiting %lu%%\n",
                now / 1000, pictures, pictures ? draw_ms / pictures : 0, max_took,
                max_gap, polls, audio_sector_count(), discpak_chunks, discpak_inflate_us / 1000, discpak_expanded,
                discpak_expand_us / 1000, audio_frames_out, audio_frames_sound, audio_dry, xa_clipped, mix_clipped, map_fx_sectors, frame_syncs - last_syncs,
                n64_mario_calls - last_mario, idle_us / 50000);
        idle_us = 0;
        last_syncs = frame_syncs;
        last_mario = n64_mario_calls;
        discpak_inflate_us = discpak_expand_us = discpak_expanded = discpak_chunks = 0;
        audio_frames_out = audio_frames_sound = audio_dry = xa_clipped = mix_clipped = map_fx_sectors = 0;
        next_report = now + 5000;
        pictures = draw_ms = polls = max_took = max_gap = 0;
    }
}

/* Smooth pacing belongs to monitors: the N64 keeps to the clock, like the DS */
int window_refreshes_per_field(void) { return 0; }
unsigned long window_refresh_count(void) { return refresh_count; }

void window_sleep(int ms)
{
    uint64_t t = get_ticks();
    wait_ms((unsigned long)ms);
    idle_us += (unsigned long)TICKS_TO_US(get_ticks() - t);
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
    /* After RESET, or when the game has ended (restart_cartridge), the libdragon dragon and the Philips logo are
       left out: the game is back sooner. Test ROMs with an input script leave the dragon out too, so that their
       times stay as they were. */
    warm_start = sys_reset_type() == RESET_WARM;
#ifndef N64_INPUT
    if (!warm_start) {
        extern void intro_n64_play(void);
        intro_n64_play();
    }
#endif
    display_n64_init();
    eeprom_kind = eeprom_present();
    nvr_load();
#ifdef N64_SAVE
    {   /* test ROMs (make N64_SAVE=080f): the EEPROM's saves replaced by one in slot 1, "TST" at that hotel/stage */
        memset(disc_nvr, 0, 62);
        memcpy(disc_nvr + 0x24, "TST", 3);
        disc_nvr[0x34] = (unsigned char)(N64_SAVE >> 8);
        disc_nvr[0x35] = (unsigned char)N64_SAVE;
        disc_nvr_size = 62;
    }
#endif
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
