/* Process startup, logging, trap routing and the pieces shared by both processors. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif
#include <stdio.h>
#include "runtime.h"

CPU cpu;          /* 68k register file: also the Toolbox calling convention for PowerPC programs */
uint8_t *mem;
int rt_trace_traps;
int rt_lag_trace;
int screen_w = 640, screen_h = 480;
bool screen_fixed;

static TrapFn tb_traps[1024];
static TrapFn os_traps[256];
static TrapFn hfs_traps[256];   /* OS traps with the HFS bit (0x0200), e.g. A200 _HOpen */
int rt_poll_suspend_depth;

void rt_poll_suspend(void) { rt_poll_suspend_depth++; }
void rt_poll_resume(void) { if (rt_poll_suspend_depth) rt_poll_suspend_depth--; }
int rt_poll_suspended(void) { return rt_poll_suspend_depth != 0; }

static double monotonic_ms(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq, t0;
    LARGE_INTEGER t;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
    }
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
#else
    static struct timespec t0;
    static int init;
    struct timespec t;
    if (!init) {
        clock_gettime(CLOCK_MONOTONIC, &t0);
        init = 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)(t.tv_sec - t0.tv_sec) * 1000.0 + (double)(t.tv_nsec - t0.tv_nsec) / 1e6;
#endif
}

/* Mac Roman text reaches the log from window titles and file names: keep the log ASCII. */
static void log_sanitized(const char *prefix, const char *fmt, va_list ap) {
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n < 0) return;
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) return;
    vsnprintf(buf, (size_t)n + 1, fmt, ap);
    if (prefix) fputs(prefix, stderr);
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)buf[i];
        fputc(c < 0x80 ? c : '?', stderr);
    }
    free(buf);
}

void rt_log(const char *fmt, ...) {
    if (rt_lag_trace) fprintf(stderr, "lag %.3f ", monotonic_ms());
    va_list ap;
    va_start(ap, fmt);
    log_sanitized(NULL, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

void rt_lag(const char *fmt, ...) {
    if (!rt_lag_trace) return;
    fprintf(stderr, "lag %.3f ", monotonic_ms());
    va_list ap;
    va_start(ap, fmt);
    log_sanitized(NULL, fmt, ap);
    va_end(ap);
    fputc(10, stderr);
    fflush(stderr);
}

/* ---- pixel watch ------------------------------------------------------------------- */
int rt_watch_active;
static int watch_h, watch_v, watch_count;
static uint32_t watch_rgb, watch_raw;
static char watch_line[256];

void rt_watch_pixel(int on, int h, int v) {
    rt_watch_active = on;
    watch_h = h;
    watch_v = v;
    watch_count = 0;
    watch_line[0] = 0;
    if (!on) return;
    watch_rgb = wm_screen_pixel_raw(h, v, &watch_raw) & 0xFFFFFF;
    rt_log("watch (%d,%d) starts at %06X [%X]", h, v, watch_rgb, watch_raw);
}

/* A pixel whose raw value moved was drawn; one that kept it was recoloured through the colour
 * table. A change found before a call was made by the program itself since the previous one. */
void rt_watch_check(const char *call, int after) {
    uint32_t raw = 0, rgb = wm_screen_pixel_raw(watch_h, watch_v, &raw) & 0xFFFFFF;
    if (rgb == watch_rgb && raw == watch_raw) return;
    snprintf(watch_line, sizeof watch_line, "watch (%d,%d) tick %u: %06X [%X] -> %06X [%X] %s by %s%s",
             watch_h, watch_v, (unsigned)RD32(LM_Ticks), watch_rgb, watch_raw, rgb, raw,
             raw == watch_raw ? "recoloured" : "drawn", after ? "" : "the program before ", call);
    watch_rgb = rgb;
    watch_raw = raw;
    watch_count++;
    rt_log("%s", watch_line);
}

int rt_watch_changes(void) { return watch_count; }
const char *rt_watch_report(void) { return watch_line; }

static int measure_active;
static unsigned measure_draws;
static double measure_input_wall, measure_draw_wall;

void rt_measure_input(void) {
    measure_active = 1;
    measure_draws = 0;
    measure_input_wall = measure_draw_wall = monotonic_ms();
}

void rt_measure_draw(void) {
    if (!measure_active) return;
    measure_draws++;
    measure_draw_wall = monotonic_ms();
}

int rt_measure_report(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "wall_ms=%.3f\ndraws=%u\n", measure_draw_wall - measure_input_wall, measure_draws);
    fclose(f);
    measure_active = 0;
    return 1;
}

void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_sanitized("FATAL: ", fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    rt_dump_cpu();
    fflush(stderr);
    rsrc_forget_app_changes();
    plat_shutdown();
    exit(3);
}

void rt_fatal_at(uint32_t pc, const char *msg) { rt_fatal("%s at guest pc %06X", msg, pc); }

typedef struct { char key[64]; } WarnKey;
static WarnKey warned[256];
static int nwarned;
void rt_warn_once(const char *key, const char *fmt, ...) {
    for (int i = 0; i < nwarned; i++)
        if (!strcmp(warned[i].key, key)) return;
    if (nwarned < 256) snprintf(warned[nwarned++].key, 64, "%s", key);
    va_list ap;
    va_start(ap, fmt);
    log_sanitized("warning: ", fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* ---- A-line traps ------------------------------------------------------------------ */
void trap_register(uint32_t op, TrapFn fn) {
    if (op & 0x0800) tb_traps[op & 0x3FF] = fn;
    else if (op & 0x0200) hfs_traps[op & 0xFF] = fn;
    else os_traps[op & 0xFF] = fn;
}

int trap_is_registered(uint32_t op) {
    if (op & 0x0800) return tb_traps[op & 0x3FF] != NULL;
    if (op & 0x0200) return hfs_traps[op & 0xFF] != NULL || os_traps[op & 0xFF] != NULL;
    return os_traps[op & 0xFF] != NULL;
}

static void dispatch_trap(uint32_t op);

void TRAP(uint32_t op) {
    if (!rt_poll_suspended()) ticks_update();
    if (rt_watch_active) rt_watch_check(trap_name(op), 0);
    dispatch_trap(op);
    if (rt_watch_active) rt_watch_check(trap_name(op), 1);
}

static void dispatch_trap(uint32_t op) {
    if (rt_trace_traps) rt_log("trap %04X %s  A7=%06X", op, trap_name(op), A(7));
    if (op & 0x0800) {
        TrapFn fn = tb_traps[op & 0x3FF];
        if (!fn) rt_fatal("unimplemented toolbox trap %04X (%s)", op, trap_name(op));
        fn(op);
    } else if (op & 0x0200) {
        TrapFn fn = hfs_traps[op & 0xFF];
        if (!fn) fn = os_traps[op & 0xFF];
        if (!fn) rt_fatal("unimplemented OS trap %04X (%s)", op, trap_name(op));
        fn(op);
        log16(D(0));
    } else {
        TrapFn fn = os_traps[op & 0xFF];
        if (!fn) rt_fatal("unimplemented OS trap %04X (%s)", op, trap_name(op));
        fn(op);
        log16(D(0));
    }
}

/* ---- Pascal string helpers ------------------------------------------------------- */
void pstr_to_c(uint32_t p, char *out, int max) {
    int n = p ? RD8(p) : 0;
    if (n > max - 1) n = max - 1;
    for (int i = 0; i < n; i++) out[i] = (char)RD8(p + 1 + i);
    out[n] = 0;
}

void c_to_pstr(const char *s, uint32_t p) {
    int n = (int)strlen(s);
    if (n > 255) n = 255;
    WR8(p, n);
    for (int i = 0; i < n; i++) WR8(p + 1 + i, (uint8_t)s[i]);
}

int pstr_eq_ci(uint32_t p, const char *s) {
    int n = RD8(p);
    if (n != (int)strlen(s)) return 0;
    for (int i = 0; i < n; i++) {
        int a = RD8(p + 1 + i), b = (uint8_t)s[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

/* ---- SYS area bump allocator ----------------------------------------------------- */
static uint32_t sys_next = LAYOUT_SYS_BASE;
uint32_t sys_alloc(uint32_t size) {
    uint32_t p = sys_next;
    sys_next = (sys_next + size + 15) & ~15u;
    if (sys_next > LAYOUT_SYS_END) rt_fatal("SYS area exhausted");
    memset(mem + p, 0, size);
    return p;
}

enum { SOUND_BUFFER_WORDS = 370 };

/* ---- startup ---------------------------------------------------------------------- */
static void init_lowmem(void) {
    WR32(LM_CurrentA5, LAYOUT_A5);
    WR32(LM_HeapEnd, LAYOUT_HEAP_END);
    WR32(LM_MemTop, LAYOUT_MEM_SIZE);
    WR32(LM_Lo3Bytes, 0x00FFFFFF);
    WR8(LM_CPUFlag, 2);
    WR16(LM_ROM85, 0x3FFF);
    WR8(LM_MMU32Bit, 0);
    WR16(LM_ScrVRes, 72);
    WR16(LM_ScrHRes, 72);
    WR32(LM_ScrnBase, LAYOUT_SCREEN_BASE);
    WR16(LM_MBarHeight, MBAR_H);
    WR8(LM_ResLoad, 1);
    WR16(LM_CurApRefNum, 1);
    WR16(LM_CurMap, 1);
    c_to_pstr(rt_game.name, LM_CurApName);
    c_to_pstr("Finder", LM_FinderName);
    WR16(LM_SysFontFam, 0);
    WR16(LM_SysFontSize, 12);
    WR16(LM_ApFontID, 1);
    WR32(LM_RndSeed, 1);
    WR16(LM_FSFCBLen, 94);
    WR16(LM_SysEvtMask, 0xFFEF);
    WR32(LM_ROMBase, 0x00F80000);
    /* The sound hardware's buffer: nothing plays it, but drivers written to the metal fill it. */
    uint32_t sound = sys_alloc(SOUND_BUFFER_WORDS * 2);
    for (uint32_t i = 0; i < SOUND_BUFFER_WORDS; i++) WR8(sound + 2 * i, 0x80);
    WR32(LM_SoundBase, sound);
    WR8(LM_SdVolume, 7); /* programs that mix their own sound are silent at volume 0 */
}

void rt_init(bool headless, int scale, const char *script) {
    mem = (uint8_t *)calloc((size_t)ADDR_MASK_32 + 1 + 64, 1);
    if (!mem) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    for (int i = 0; i < rt_blob_count; i++)
        memcpy(mem + rt_blobs[i].base, rt_blobs[i].data, rt_blobs[i].size);
    init_lowmem();
    memset(&cpu, 0, sizeof cpu);
    rt_fpu_reset();
    plat_init(headless, scale);
    if (script) {
        script_load(script);
        script_exit_when_done = true;
    }
    mm_init();
    rsrc_init();
    traps_register_all();
    guest_init_registers();
}

static void list_traps(void) {
    traps_register_all();
    for (int t = 0; t < 1024; t++)
        if (tb_traps[t]) printf("%04X\n", 0xA800 | t);
    for (int t = 0; t < 256; t++)
        if (os_traps[t]) printf("%04X\n", 0xA000 | t);
    for (int t = 0; t < 256; t++)
        if (hfs_traps[t]) printf("%04X\n", 0xA200 | t);
#if RT_CPU_PPC
    ppc_list_imports(stdout);
#endif
}

int rt_main(int argc, char **argv) {
    plat_attach_console();
    bool headless = false;
    int scale = rt_game.default_scale;
    const char *script = NULL;
    if (rt_game.screen_w > 0 && rt_game.screen_h > 0) {
        screen_w = rt_game.screen_w;
        screen_h = rt_game.screen_h;
        screen_fixed = true;
    }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) headless = true;
        else if (!strcmp(argv[i], "--trace-traps")) rt_trace_traps = 1;
        else if (!strcmp(argv[i], "--trace-lag")) rt_lag_trace = 1;
        else if (!strcmp(argv[i], "--trace-all")) rt_trace_traps = 2;
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--data-dir") && i + 1 < argc) plat_set_data_dir(argv[++i]);
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &screen_w, &screen_h) != 2 || screen_w < 640 || screen_h < 480) {
                fprintf(stderr, "--screen needs WIDTHxHEIGHT, at least 640x480\n");
                return 2;
            }
            screen_fixed = true;
        }
        else if (!strcmp(argv[i], "--list-traps")) {
            list_traps();
            return 0;
        }
    }
    rt_init(headless, scale, script);
    guest_start();
    plat_shutdown();
    return 0;
}

void traps_register_all(void) {
    os_register();
    mmtraps_register();
    rsrc_register();
    qd_register();
    text_register();
    wm_register();
    menu_register();
    event_register();
    tasks_register();
    dialog_register();
    ctl_register();
    te_register();
    list_register();
    sound_register();
    file_register();
    sane_register();
    misc_register();
    extras_register();
    palette_register();
    if (rt_game.init) rt_game.init();
}
