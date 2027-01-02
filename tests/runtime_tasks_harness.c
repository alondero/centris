#include <stdio.h>
#include <stdlib.h>
#include "runtime.h"

void t_Delay(uint32_t op);
void t_TickCount(uint32_t op);
void t_NMInstall(uint32_t op);
void t_NMRemove(uint32_t op);
int ev_wait(uint16_t mask, uint32_t ev, uint32_t sleep_ticks);

CPU cpu;
uint8_t *mem;
#if RT_CPU_PPC
PPC ppc;
#else
uint32_t rt_addr_mask = ADDR_MASK_24;
#endif
const RtGame rt_game = {.name = "tasks test"};

static uint64_t now_us;
static int pump_calls, maybe_present_calls;
static uint32_t callback_log[32];
static int ncallbacks;
static int saves, restores;
static uint32_t io_seen_pb;
#if !RT_CPU_PPC
static uint32_t io_seen_result;
#endif
static int io_seen_argc;
static uint32_t vbl_seen_task;
static uint32_t tm_seen_task;
static int tm_x_primes;

uint64_t plat_microseconds(void) { return now_us; }
uint32_t plat_ticks(void) { return (uint32_t)((now_us * 60) / 1000000); }
uint32_t plat_uptime_ms(void) { return (uint32_t)(now_us / 1000); }
void display_tick(uint32_t ticks) { (void)ticks; }

bool plat_headless = true;
int rt_trace_traps;
void rt_log(const char *fmt, ...) { (void)fmt; }
void plat_pump(int wait_ms) {
    pump_calls++;
    if (plat_headless) now_us += (uint64_t)(wait_ms > 0 ? wait_ms : 1) * 1000u;
}
void plat_sleep_ms(int ms) { now_us += (uint64_t)ms * 1000u; }
void plat_present(void) {}
void plat_maybe_present(void) { maybe_present_calls++; }
void sound_idle(void) {}
int plat_next_event(HostEvent *ev, int remove) { (void)ev; (void)remove; return 0; }
int plat_auto_key(HostEvent *ev, int remove) { (void)ev; (void)remove; return 0; }
Point plat_mouse(void) { Point p = {0, 0}; return p; }
uint16_t plat_modifiers(void) { return 0; }
int plat_button(void) { return 0; }
void plat_keymap(uint8_t out[16]) { memset(out, 0, 16); }
int wm_next_activate(uint32_t *win, int *activate) { (void)win; (void)activate; return 0; }
int wm_next_update(uint32_t *win) { (void)win; return 0; }
void wm_note_mouse_down(const HostEvent *e) { (void)e; }
uint32_t qd_port(void) { return 0; }
Point port_origin(uint32_t port) { (void)port; Point p = {0, 0}; return p; }
void rt_lag(const char *fmt, ...) { (void)fmt; }
int rt_poll_suspended(void) { return 0; }
static int beeps, alerts;
static char alert_text[256];
void plat_beep(void) { beeps++; }
void pstr_to_c(uint32_t p, char *out, int max) {
    int length = mem[p] < max ? mem[p] : max - 1;
    memcpy(out, mem + p + 1, (size_t)length);
    out[length] = 0;
}
bool plat_toast(const char *mac_text) { (void)mac_text; return false; }

int plat_alert(int type, const char *title, const char *text, const char *const *buttons, int nbuttons,
               int default_button) {
    (void)type; (void)title; (void)buttons; (void)nbuttons; (void)default_button;
    alerts++;
    snprintf(alert_text, sizeof alert_text, "%s", text);
    return 1;
}
uint32_t wm_drawings;
void wm_screen_sync(void) {}
uint32_t mm_new_ptr(uint32_t size) { (void)size; return 0x300000u; }

#define TM_TASK 0x200000u
#define TM_PROC 0x421234u
#define TM_TASK2 0x200040u
#define TM_X_TASK 0x200080u
#define TM_X_PROC 0x421238u
#define TM_ORDER_A_TASK 0x2000C0u
#define TM_ORDER_B_TASK 0x2000E0u
#define TM_ORDER_A_PROC 0x421239u
#define TM_ORDER_B_PROC 0x421240u
#define VBL_TASK 0x200100u
#define VBL_PROC 0x421235u
#define VBL_REPEAT_TASK 0x200120u
#define VBL_REPEAT_PROC 0x421237u
#define VBL_REPEAT2_TASK 0x200160u
#define VBL_REPEAT2_PROC 0x421241u
#define VBL_PHASE_TASK 0x200140u
#define VBL_RM_A_TASK 0x200180u
#define VBL_RM_A_PROC 0x421242u
#define VBL_RM_B_TASK 0x2001A0u
#define VBL_RM_B_PROC 0x421243u
#define VBL_RM_C_TASK 0x2001C0u
#define VBL_RM_C_PROC 0x421244u
#define IO_PB 0x200200u
#define IO_PROC 0x421236u
#define EV_REC 0x200300u
#define NM_REQUEST 0x200400u
#define NM_TEXT 0x200440u
#define NM_PROC 0x421245u
enum { NM_TYPE = 4, NM_SOUND = 20, NM_STRING = 24, NM_RESPONSE = 28, NOTIFICATION_TYPE = 8 };
#define NM_REMOVE_WHEN_DONE 0xFFFFFFFFu
#define NM_WRONG_TYPE (-299)

struct GuestState {
    CPU cpu;
#if RT_CPU_PPC
    PPC ppc;
#endif
};

GuestState *guest_state_save(void) {
    GuestState *s = (GuestState *)calloc(1, sizeof *s);
    if (!s) exit(2);
    s->cpu = cpu;
#if RT_CPU_PPC
    s->ppc = ppc;
#endif
    saves++;
    return s;
}

void guest_state_restore(GuestState *s) {
    cpu = s->cpu;
#if RT_CPU_PPC
    ppc = s->ppc;
#endif
    restores++;
    free(s);
}

uint32_t guest_call(uint32_t proc, char ret, const char *args, ...) {
    (void)ret;
#if RT_CPU_PPC
    va_list ap;
    va_start(ap, args);
    for (int i = 0; args[i]; i++)
        ppc.r[3 + i] = va_arg(ap, uint32_t);
    va_end(ap);
#else
    (void)args;
#endif
    if (ncallbacks < 32) callback_log[ncallbacks] = proc;
    ncallbacks++;
    if (proc == IO_PROC) {
        io_seen_argc = (int)strlen(args);
#if RT_CPU_PPC
        io_seen_pb = ppc.r[3];
#else
        io_seen_pb = A(0);
        io_seen_result = D(0);
#endif
    }
    if (proc == VBL_RM_A_PROC)
        vbl_remove(VBL_RM_B_TASK);
    if (proc == VBL_PROC || proc == VBL_REPEAT_PROC || proc == VBL_REPEAT2_PROC) {
#if RT_CPU_PPC
        vbl_seen_task = ppc.r[3];
#else
        vbl_seen_task = A(0);
#endif
        if ((proc == VBL_REPEAT_PROC || proc == VBL_REPEAT2_PROC) && vbl_seen_task)
            WR16(vbl_seen_task + 10, 1);
    }
    if (proc == TM_PROC || proc == TM_X_PROC) {
#if RT_CPU_PPC
        tm_seen_task = ppc.r[3];
#else
        tm_seen_task = A(1);
#endif
        if (proc == TM_X_PROC && tm_x_primes < 2) {
            tm_x_primes++;
#if RT_CPU_PPC
            ppc.r[3] = tm_seen_task;
            ppc.r[4] = (uint32_t)(int32_t)-1000;
            ppc_custom_PrimeTime();
#else
            A(0) = tm_seen_task;
            D(0) = (uint32_t)(int32_t)-1000;
            t_PrimeTime(0xA05A);
#endif
        }
    }
#if RT_CPU_PPC
    ppc.r[7] = 0;
#else
    D(5) = 0;
#endif
    return 0;
}

void rt_fatal(const char *fmt, ...) {
    (void)fmt;
    exit(2);
}

static uint32_t registered_ops[32];
static int nregistered;
void trap_register(uint32_t op, TrapFn fn) {
    (void)fn;
    if (nregistered < 32) registered_ops[nregistered] = op;
    nregistered++;
}

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
        failures++; \
    } \
} while (0)

static void tm_install_binding(uint32_t task) {
#if RT_CPU_PPC
    ppc.r[3] = task;
    ppc_custom_InsTime();
#else
    A(0) = task;
    t_InsTime(0xA058);
#endif
}

static void tm_xinstall_binding(uint32_t task) {
#if RT_CPU_PPC
    ppc.r[3] = task;
    ppc_custom_InsXTime();
#else
    A(0) = task;
    t_InsTime(0xA458);
#endif
}

static void tm_prime_binding(uint32_t task, int32_t count) {
#if RT_CPU_PPC
    ppc.r[3] = task;
    ppc.r[4] = (uint32_t)count;
    ppc_custom_PrimeTime();
#else
    A(0) = task;
    D(0) = (uint32_t)count;
    t_PrimeTime(0xA05A);
#endif
}

static void tm_remove_binding(uint32_t task) {
#if RT_CPU_PPC
    ppc.r[3] = task;
    ppc_custom_RmvTime();
#else
    A(0) = task;
    t_RmvTime(0xA059);
#endif
}

static int16_t vbl_install_binding(uint32_t task) {
#if RT_CPU_PPC
    ppc.r[3] = task;
    ppc_custom_VInstall();
    return (int16_t)ppc.r[3];
#else
    A(0) = task;
    t_VInstall(0xA033);
    return (int16_t)D(0);
#endif
}

static int16_t vbl_remove_binding(uint32_t task) {
#if RT_CPU_PPC
    ppc.r[3] = task;
    ppc_custom_VRemove();
    return (int16_t)ppc.r[3];
#else
    A(0) = task;
    t_VRemove(0xA034);
    return (int16_t)D(0);
#endif
}

static void advance_us(uint64_t us) { now_us += us; }
static void advance_tick(void) { now_us += 17000; }
static void clobber_vbl_context_register(void) {
#if RT_CPU_PPC
    ppc.r[3] = 0xDEADBEEF;
#else
    A(0) = 0xDEADBEEF;
#endif
}

static int test_time_manager_deadline(void) {
    now_us = 1000000;
    WR32(TM_TASK + 6, TM_PROC);
    WR16(TM_TASK + 4, 0);

    tm_install_binding(TM_TASK);
    tasks_pump();
    CHECK(ncallbacks == 0, "installing a Time Manager task must not fire it");

    tm_prime_binding(TM_TASK, 40);
    CHECK((RD16(TM_TASK + 4) & 0x8000) != 0, "PrimeTime must mark the task active");
    advance_us(39999);
    tasks_pump();
    CHECK(ncallbacks == 0, "Time Manager task fired before its millisecond deadline");

#if RT_CPU_PPC
    ppc.r[7] = 0x77889900;
#else
    D(5) = 0x77889900;
#endif
    advance_us(1);
#if RT_CPU_PPC
    ppc.r[3] = 0xDEADBEEF;
#else
    A(1) = 0xDEADBEEF;
#endif
    tasks_pump();
    CHECK(ncallbacks == 1, "Time Manager task did not fire at its millisecond deadline");
    CHECK(callback_log[0] == TM_PROC, "Time Manager fired the wrong procedure");
    CHECK(tm_seen_task == TM_TASK, "Time Manager callback did not receive its task record");
    CHECK((RD16(TM_TASK + 4) & 0x8000) == 0, "expired Time Manager task remained active");
    CHECK(saves == 1 && restores == 1, "Time Manager callback did not use guest state save/restore");
#if RT_CPU_PPC
    CHECK(ppc.r[7] == 0x77889900, "PowerPC callback disturbed interrupted registers");
#else
    CHECK(D(5) == 0x77889900, "68k callback disturbed interrupted registers");
#endif

    tasks_pump();
    CHECK(ncallbacks == 1, "expired Time Manager task fired again without being primed");
    return failures;
}

static int test_time_manager_microseconds_and_remove(void) {
    int base_callbacks = ncallbacks;
    now_us = 1500000;
    WR32(TM_TASK2 + 6, TM_PROC);
    WR16(TM_TASK2 + 4, 0);
    WR32(TM_TASK2 + 10, 0);

    tm_install_binding(TM_TASK2);
    tm_prime_binding(TM_TASK2, -1500);
    advance_us(1499);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks, "microsecond Time Manager task fired early");
    advance_us(1);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "microsecond Time Manager task did not fire on time");

    tm_prime_binding(TM_TASK2, 20);
    advance_us(7000);
    tm_remove_binding(TM_TASK2);
    CHECK(RD32(TM_TASK2 + 10) == (uint32_t)(int32_t)-13000,
          "RmvTime did not report the remaining time as negated microseconds");
    CHECK((RD16(TM_TASK2 + 4) & 0x8000) == 0, "RmvTime did not clear the active flag");
    advance_us(20000);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "removed Time Manager task fired later");

    tm_install_binding(TM_TASK2);
    tm_prime_binding(TM_TASK2, INT32_MAX);
    tm_remove_binding(TM_TASK2);
    CHECK(RD32(TM_TASK2 + 10) == 87724005,
          "PrimeTime did not clamp an excessive millisecond count to the Time Manager maximum");

    tm_install_binding(TM_TASK2);
    tm_prime_binding(TM_TASK2, 3000000);
    advance_us(1);
    tm_remove_binding(TM_TASK2);
    CHECK(RD32(TM_TASK2 + 10) == 2999999,
          "RmvTime did not truncate a large remaining time to whole milliseconds");
    return failures;
}

static int test_extended_time_manager_is_drift_free(void) {
    int base_callbacks = ncallbacks;
    now_us = 10000000;
    WR32(TM_X_TASK, 0);
    WR16(TM_X_TASK + 4, 0);
    WR32(TM_X_TASK + 6, TM_X_PROC);
    WR32(TM_X_TASK + 10, 0);
    WR32(TM_X_TASK + 14, 0);
    WR32(TM_X_TASK + 18, 0);

    tm_xinstall_binding(TM_X_TASK);
    CHECK((RD16(TM_X_TASK + 4) & 0x4000) != 0, "InsXTime did not mark the task record extended");
    tm_prime_binding(TM_X_TASK, -1000);
    advance_us(1500);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "extended Time Manager task did not fire");
    CHECK(tm_seen_task == TM_X_TASK, "extended Time Manager callback did not receive its task record");

    advance_us(499);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1,
          "extended Time Manager re-prime did not compensate for the late first callback");
    advance_us(1);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 2,
          "extended Time Manager re-prime did not fire at the drift-free deadline");
    tm_remove_binding(TM_X_TASK);
    CHECK((RD16(TM_X_TASK + 4) & 0x4000) == 0, "RmvTime did not clear the extended task flag");
    return failures;
}

static int test_vbl_one_shot(void) {
    int base_callbacks = ncallbacks;
    now_us = 11000000;
    WR32(VBL_TASK, 0);
    WR16(VBL_TASK + 4, 1);
    WR32(VBL_TASK + 6, VBL_PROC);
    WR16(VBL_TASK + 10, 2);
    WR16(VBL_TASK + 12, 0);

    CHECK(vbl_install_binding(VBL_TASK) == 0, "VInstall did not accept a valid task");
    tasks_pump();
    CHECK(ncallbacks == base_callbacks, "VBL task fired in the tick it was installed");

    advance_tick();
    tasks_pump();
    CHECK(RD16(VBL_TASK + 10) == 1, "VBL count was not decremented at the first tick boundary");
    CHECK(ncallbacks == base_callbacks, "VBL task fired before its count reached zero");

    clobber_vbl_context_register();
    advance_tick();
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "VBL task did not fire when its count reached zero");
    CHECK(callback_log[ncallbacks - 1] == VBL_PROC, "VBL fired the wrong procedure");
    CHECK(vbl_seen_task == VBL_TASK, "VBL callback did not receive its task record");

    advance_tick();
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "one-shot VBL task was not removed after firing");
    CHECK(vbl_remove_binding(VBL_TASK) == -1, "fired one-shot VBL task was still installed");
    return failures;
}

static int test_vbl_repeating_task(void) {
    int base_callbacks = ncallbacks;
    now_us = 12000000;
    WR32(VBL_REPEAT_TASK, 0);
    WR16(VBL_REPEAT_TASK + 4, 1);
    WR32(VBL_REPEAT_TASK + 6, VBL_REPEAT_PROC);
    WR16(VBL_REPEAT_TASK + 10, 1);
    WR16(VBL_REPEAT_TASK + 12, 0);

    CHECK(vbl_install_binding(VBL_REPEAT_TASK) == 0, "VInstall did not accept a repeating task");
    clobber_vbl_context_register();
    advance_tick();
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "repeating VBL task did not fire");
    CHECK(vbl_seen_task == VBL_REPEAT_TASK, "repeating VBL callback did not receive its task record");

    advance_tick();
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 2, "repeating VBL task did not fire again after resetting vblCount");
    CHECK(vbl_remove_binding(VBL_REPEAT_TASK) == 0, "repeating VBL task was not still installed");
    return failures;
}

static int test_vbl_queue_in_low_memory(void) {
    const uint32_t first = VBL_TASK, second = VBL_REPEAT_TASK;
    uint32_t tasks[] = {first, second};
    for (int i = 0; i < 2; i++) {
        WR32(tasks[i], 0);
        WR16(tasks[i] + 4, 1);
        WR32(tasks[i] + 6, 0);
        WR16(tasks[i] + 10, 100);
        WR16(tasks[i] + 12, 0);
        CHECK(vbl_install_binding(tasks[i]) == 0, "VInstall did not accept a task");
    }
    CHECK(RD32(LM_VBLQueue + 2) == first && RD32(first) == second && RD32(second) == 0, "VBL queue is not linked in order");
    CHECK(RD32(LM_VBLQueue + 6) == second, "VBL queue tail is wrong");
    WR32(LM_VBLQueue + 2, second);
    WR32(second, first);
    WR32(first, 0);
    WR32(LM_VBLQueue + 6, first);
    advance_tick();
    tasks_pump();
    CHECK(RD32(LM_VBLQueue + 2) == second && RD32(second) == first, "the program's order of VBL tasks was lost");
    CHECK(vbl_remove_binding(second) == 0, "VRemove did not find the relinked task");
    CHECK(RD32(LM_VBLQueue + 2) == first && RD32(first) == 0, "VBL queue is not relinked after VRemove");
    CHECK(vbl_remove_binding(first) == 0, "VRemove did not find the last task");
    CHECK(RD32(LM_VBLQueue + 2) == 0 && RD32(LM_VBLQueue + 6) == 0, "VBL queue is not empty");
    return failures;
}

static int test_vbl_phase_aligns_to_tick_mod_count(void) {
    int base_callbacks = ncallbacks;
    now_us = 100000;
    WR32(VBL_PHASE_TASK, 0);
    WR16(VBL_PHASE_TASK + 4, 1);
    WR32(VBL_PHASE_TASK + 6, VBL_PROC);
    WR16(VBL_PHASE_TASK + 10, 4);
    WR16(VBL_PHASE_TASK + 12, 1);

    CHECK(vbl_install_binding(VBL_PHASE_TASK) == 0, "VInstall did not accept a phased task");
    CHECK(RD16(VBL_PHASE_TASK + 10) == 7,
          "VInstall did not align the initial count to vblPhase modulo vblCount");
    now_us = 200000;
    tasks_pump();
    CHECK(ncallbacks == base_callbacks, "phased VBL task fired before its aligned phase");
    now_us = 216667;
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "phased VBL task did not fire at its aligned phase");
    return failures;
}

static int test_vbl_catch_up_interleaves_repeating_tasks(void) {
    int base_callbacks = ncallbacks;
    now_us = 300000;
    uint32_t tasks[] = {VBL_REPEAT_TASK, VBL_REPEAT2_TASK};
    uint32_t procs[] = {VBL_REPEAT_PROC, VBL_REPEAT2_PROC};
    for (int i = 0; i < 2; i++) {
        WR32(tasks[i], 0);
        WR16(tasks[i] + 4, 1);
        WR32(tasks[i] + 6, procs[i]);
        WR16(tasks[i] + 10, 1);
        WR16(tasks[i] + 12, 0);
        CHECK(vbl_install_binding(tasks[i]) == 0, "VInstall did not accept a catch-up task");
    }

    now_us = 350000;
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 6, "VBL catch-up did not fire both repeating tasks three times");
    for (int i = 0; i < 3 && ncallbacks >= base_callbacks + 6; i++) {
        CHECK(callback_log[base_callbacks + i * 2] == VBL_REPEAT_PROC,
              "VBL catch-up did not fire the first repeating task in queue order");
        CHECK(callback_log[base_callbacks + i * 2 + 1] == VBL_REPEAT2_PROC,
              "VBL catch-up did not interleave the second repeating task on each tick");
    }
    vbl_remove_binding(VBL_REPEAT_TASK);
    vbl_remove_binding(VBL_REPEAT2_TASK);
    return failures;
}

static int test_io_completion_deferred(void) {
    int base_callbacks = ncallbacks;
    int base_saves = saves;
    WR32(IO_PB + 12, IO_PROC);
    WR16(IO_PB + 16, (uint16_t)-39);

    rt_queue_io_completion(IO_PB);
    CHECK(ncallbacks == base_callbacks, "async I/O completion ran before the task pump");
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "async I/O completion was not pumped");
    CHECK(callback_log[ncallbacks - 1] == IO_PROC, "async I/O completion called the wrong procedure");
    CHECK(io_seen_pb == IO_PB, "async I/O completion did not receive its parameter block");
#if RT_CPU_PPC
    CHECK(io_seen_argc == 1, "PowerPC async I/O completion did not use the one-parameter UPP convention");
#else
    CHECK(io_seen_result == (uint32_t)(int32_t)(int16_t)-39,
          "async I/O completion did not receive the sign-extended ioResult");
#endif
    CHECK(saves == base_saves + 1 && restores == base_saves + 1,
          "async I/O completion did not use guest state save/restore");
    return failures;
}

static int test_delay_pumps_due_tasks(void) {
    now_us = 13000000;
    int base_callbacks = ncallbacks;
    tm_prime_binding(TM_TASK, 20);
    A(0) = 2;
    t_Delay(0xA03B);
    CHECK(ncallbacks == base_callbacks + 1, "Delay returned without pumping a due Time Manager task");
    CHECK(callback_log[ncallbacks - 1] == TM_PROC, "Delay pumped the wrong procedure");
    return failures;
}

static int test_ticks_update_and_event_wait_pump_due_tasks(void) {
    now_us = 15000000;
    int base_callbacks = ncallbacks;
    tm_prime_binding(TM_TASK, 1);
    advance_us(1000);
    ticks_update();
    CHECK(ncallbacks == base_callbacks + 1, "ticks_update did not pump a due Time Manager task");

    now_us = 16000000;
    base_callbacks = ncallbacks;
    tm_prime_binding(TM_TASK, 1);
    CHECK(ev_wait(0, EV_REC, 1) == 0, "event wait unexpectedly returned an event");
    CHECK(ncallbacks == base_callbacks + 1, "event wait did not pump a due Time Manager task");
    tm_remove_binding(TM_TASK);
    return failures;
}

static int test_trap_registrations(void) {
    tasks_register();
    int needed[] = {0xA058, 0xA059, 0xA05A, 0xA033, 0xA034};
    for (int i = 0; i < 5; i++) {
        int found = 0;
        for (int j = 0; j < nregistered; j++)
            if (registered_ops[j] == needed[i]) found = 1;
        CHECK(found, "Time Manager or VBL trap was not registered");
    }
    return failures;
}

static int test_extended_time_manager_resume(void) {
    int base_callbacks = ncallbacks;
    now_us = 14000000;
    WR32(TM_X_TASK, 0);
    WR16(TM_X_TASK + 4, 0);
    WR32(TM_X_TASK + 6, TM_X_PROC);
    WR32(TM_X_TASK + 10, 0);
    WR32(TM_X_TASK + 14, 0);
    WR32(TM_X_TASK + 18, 0);

    tm_xinstall_binding(TM_X_TASK);
    tm_prime_binding(TM_X_TASK, -10000);
    advance_us(3000);
    tm_remove_binding(TM_X_TASK);
    CHECK(RD32(TM_X_TASK + 10) == (uint32_t)(int32_t)-7000,
          "extended Time Manager test setup did not preserve the remaining time");

    tm_xinstall_binding(TM_X_TASK);
    tm_prime_binding(TM_X_TASK, 0);
    advance_us(6999);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks, "reinstalled extended Time Manager task fired before its remaining time");
    advance_us(1);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1, "reinstalled extended Time Manager task did not continue its previous delay");
    tm_remove_binding(TM_X_TASK);
    return failures;
}

static int test_extended_time_manager_prime_after_reinstall_waits(void) {
    int base_callbacks = ncallbacks;
    now_us = 18000000;
    WR32(TM_X_TASK, 0);
    WR16(TM_X_TASK + 4, 0);
    WR32(TM_X_TASK + 6, TM_X_PROC);
    WR32(TM_X_TASK + 10, 0);
    WR32(TM_X_TASK + 14, 0);
    WR32(TM_X_TASK + 18, 0);

    tm_xinstall_binding(TM_X_TASK);
    tm_prime_binding(TM_X_TASK, -1000);
    tm_remove_binding(TM_X_TASK);
    CHECK(RD32(TM_X_TASK + 14) != 0, "extended Time Manager test setup did not leave tmWakeUp set");

    tm_xinstall_binding(TM_X_TASK);
    tm_prime_binding(TM_X_TASK, -5000);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks,
          "reinstalled extended Time Manager task fired immediately instead of waiting for its delay");
    advance_us(4999);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks,
          "reinstalled extended Time Manager task fired before its delay elapsed");
    advance_us(1);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 1,
          "reinstalled extended Time Manager task did not fire at its deadline");
    tm_remove_binding(TM_X_TASK);
    return failures;
}

static int test_vbl_callback_removing_next_task_is_safe(void) {
    int base_callbacks = ncallbacks;
    now_us = 400000;
    uint32_t tasks[] = {VBL_RM_A_TASK, VBL_RM_B_TASK, VBL_RM_C_TASK};
    uint32_t procs[] = {VBL_RM_A_PROC, VBL_RM_B_PROC, VBL_RM_C_PROC};
    for (int i = 0; i < 3; i++) {
        WR32(tasks[i], 0);
        WR16(tasks[i] + 4, 1);
        WR32(tasks[i] + 6, procs[i]);
        WR16(tasks[i] + 10, 1);
        WR16(tasks[i] + 12, 0);
        CHECK(vbl_install_binding(tasks[i]) == 0, "VInstall did not accept a removal-test task");
    }

    advance_tick();
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 2,
          "VBL dispatch did not run exactly the surviving tasks");
    CHECK(callback_log[base_callbacks] == VBL_RM_A_PROC,
          "VBL dispatch did not fire the first task in queue order");
    CHECK(callback_log[base_callbacks + 1] == VBL_RM_C_PROC,
          "VBL dispatch fired a task its predecessor removed mid-callback");
    CHECK(vbl_remove_binding(VBL_RM_B_TASK) == -1,
          "task removed by the callback was still installed");
    vbl_remove_binding(VBL_RM_A_TASK);
    vbl_remove_binding(VBL_RM_C_TASK);
    return failures;
}

static int test_time_manager_catch_up_is_chronological(void) {
    int base_callbacks = ncallbacks;
    now_us = 17000000;
    WR32(TM_ORDER_A_TASK + 6, TM_ORDER_A_PROC);
    WR16(TM_ORDER_A_TASK + 4, 0);
    WR32(TM_ORDER_B_TASK + 6, TM_ORDER_B_PROC);
    WR16(TM_ORDER_B_TASK + 4, 0);

    tm_install_binding(TM_ORDER_A_TASK);
    tm_install_binding(TM_ORDER_B_TASK);
    tm_prime_binding(TM_ORDER_A_TASK, 10);
    tm_prime_binding(TM_ORDER_B_TASK, 1);
    advance_us(10000);
    tasks_pump();
    CHECK(ncallbacks == base_callbacks + 2, "catch-up pump did not fire both due Time Manager tasks");
    CHECK(callback_log[base_callbacks] == TM_ORDER_B_PROC,
          "catch-up pump did not fire the earlier Time Manager deadline first");
    CHECK(callback_log[base_callbacks + 1] == TM_ORDER_A_PROC,
          "catch-up pump did not fire the later Time Manager deadline second");
    tm_remove_binding(TM_ORDER_A_TASK);
    tm_remove_binding(TM_ORDER_B_TASK);
    return failures;
}

static int test_windowed_polling_presents_each_frame(void) {
    plat_headless = false;
    now_us = 50000000;
    int base_pumps = pump_calls;
    ticks_update();
    CHECK(pump_calls == base_pumps + 1, "ticks_update did not pump the windowed host");
    ticks_update();
    CHECK(pump_calls == base_pumps + 1, "ticks_update pumped again without 15 ms elapsed");
    advance_us(14000);
    ticks_update();
    CHECK(pump_calls == base_pumps + 1, "ticks_update pumped before 15 ms elapsed");
    advance_us(1000);
    ticks_update();
    CHECK(pump_calls == base_pumps + 2, "ticks_update did not pump the windowed host at 60 Hz");

    int base_presents = maybe_present_calls;
    t_TickCount(0xA975);
    CHECK(maybe_present_calls == base_presents + 1,
          "windowed TickCount did not ask the host to present dirty windows");

    plat_headless = true;
    int headless_presents = maybe_present_calls;
    uint64_t before = now_us;
    t_TickCount(0xA975);
    CHECK(maybe_present_calls == headless_presents, "headless TickCount requested presentation");
    CHECK(now_us == before + 1000, "headless TickCount did not advance one virtual millisecond");
    return failures;
}

static int16_t call_notification_trap(void (*trap)(uint32_t), uint32_t request) {
    cpu.a[0] = request;
    trap(0);
    return (int16_t)cpu.d[0];
}

static void prepare_notification(uint32_t response) {
    memset(mem + NM_REQUEST, 0, 36);
    WR16(NM_REQUEST + NM_TYPE, NOTIFICATION_TYPE);
    WR32(NM_REQUEST + NM_SOUND, 0xFFFFFFFFu);
    WR32(NM_REQUEST + NM_STRING, NM_TEXT);
    WR32(NM_REQUEST + NM_RESPONSE, response);
    memcpy(mem + NM_TEXT, "\005Hello", 6);
    beeps = alerts = ncallbacks = 0;
}

static int test_notification_is_given_once_until_removed(void) {
    prepare_notification(NM_PROC);
    CHECK(call_notification_trap(t_NMInstall, NM_REQUEST) == 0, "NMInstall failed");
    CHECK(alerts == 0, "a notification was given inside NMInstall");
    tasks_pump();
    tasks_pump();
    CHECK(alerts == 1 && beeps == 1, "a notification was not given exactly once");
    CHECK(!strcmp(alert_text, "Hello"), "a notification showed the wrong text");
    CHECK(ncallbacks == 1 && callback_log[0] == NM_PROC, "the response procedure was not called once");
    CHECK(call_notification_trap(t_NMRemove, NM_REQUEST) == 0, "NMRemove did not find the request");
    CHECK(call_notification_trap(t_NMRemove, NM_REQUEST) != 0, "NMRemove removed a request twice");
    return failures;
}

static int test_notification_removes_itself_when_asked(void) {
    prepare_notification(NM_REMOVE_WHEN_DONE);
    CHECK(call_notification_trap(t_NMInstall, NM_REQUEST) == 0, "NMInstall failed");
    tasks_pump();
    CHECK(alerts == 1 && ncallbacks == 0, "a notification without a response procedure was not just given");
    CHECK(call_notification_trap(t_NMRemove, NM_REQUEST) != 0, "a finished notification stayed installed");
    WR16(NM_REQUEST + NM_TYPE, 0);
    CHECK(call_notification_trap(t_NMInstall, NM_REQUEST) == NM_WRONG_TYPE, "NMInstall took a wrong queue type");
    return failures;
}

int main(void) {
    mem = (uint8_t *)calloc(LAYOUT_MEM_SIZE, 1);
    if (!mem) return 2;
    failures = 0;
    test_time_manager_deadline();
    test_time_manager_microseconds_and_remove();
    test_extended_time_manager_is_drift_free();
    test_vbl_one_shot();
    test_vbl_repeating_task();
    test_vbl_queue_in_low_memory();
    test_vbl_phase_aligns_to_tick_mod_count();
    test_vbl_catch_up_interleaves_repeating_tasks();
    test_io_completion_deferred();
    test_delay_pumps_due_tasks();
    test_trap_registrations();
    test_extended_time_manager_resume();
    test_ticks_update_and_event_wait_pump_due_tasks();
    test_time_manager_catch_up_is_chronological();
    test_extended_time_manager_prime_after_reinstall_waits();
    test_vbl_callback_removing_next_task_is_safe();
    test_windowed_polling_presents_each_frame();
    test_notification_is_given_once_until_removed();
    test_notification_removes_itself_when_asked();
    free(mem);
    if (!failures) printf("ok\n");
    return failures ? 1 : 0;
}
