#include <time.h>
#include "wm.h"

#define EQ_MAX 128
static HostEvent eq[EQ_MAX];
static int neq;
static uint32_t last_pump_ms;

static int local_utc_offset(void) {
#ifdef _WIN32
    return -_timezone;
#else
    static time_t asked;
    static int offset;
    time_t t = time(NULL);
    struct tm lt;
    if (t != asked && localtime_r(&t, &lt)) offset = (int)lt.tm_gmtoff;
    asked = t;
    return offset;
#endif
}

uint32_t rt_mactime(void) {
    if (plat_headless) return 2082844800u + plat_ticks() / 60;
    return (uint32_t)(time(NULL) + 2082844800u + local_utc_offset());
}

void ticks_update(void) {
    uint32_t t = plat_ticks();
    if (t != RD32(LM_Ticks)) wm_screen_sync();
    WR32(LM_Ticks, t);
    display_tick(t);
    WR32(LM_Time, rt_mactime());
    uint32_t now = plat_uptime_ms();
    if (plat_headless || now - last_pump_ms >= 15) {
        last_pump_ms = now;
        plat_pump(0);
        sound_idle();
    }
    tasks_pump();
}

static void idle(int ms) {
    if (plat_headless) {
        if (!rt_poll_suspended()) plat_sleep_ms(ms);
    } else plat_pump(ms > 1 ? 1 : 0);
}

enum { REST_AFTER_NULL_EVENTS = 8, IDLE_LOOP_US = 300, REST_AFTER_SPINS = 200, SPIN_US = 3 };

static int ms_to_next_tick(void) {
    uint64_t us = plat_microseconds(), tick = us * 60 / 1000000 + 1;
    return (int)((tick * 1000000 / 60 + 1 - us) / 1000) + 1;
}

static int nothing_drawn(uint32_t *seen) {
    int same = *seen == wm_drawings;
    *seen = wm_drawings;
    return same;
}

static int rest_after_null_event(uint16_t mask, uint32_t ev) {
    static uint32_t seen;
    static uint64_t last_us;
    static int null_events;
    if (plat_headless) return 0;
    int worked = plat_microseconds() - last_us > IDLE_LOOP_US, still = nothing_drawn(&seen);
    null_events = still && !worked ? null_events + 1 : 0;
    int got = 0;
    if (null_events > REST_AFTER_NULL_EVENTS) {
        plat_pump(ms_to_next_tick());
        ticks_update();
        got = ev_get(mask, ev, 1);
    }
    last_us = plat_microseconds();
    return got;
}

static void rest_if_spinning(void) {
    static uint32_t seen;
    static uint64_t last_us;
    static int spins;
    if (plat_headless) return;
    int worked = plat_microseconds() - last_us > SPIN_US, still = nothing_drawn(&seen);
    spins = still && !worked ? spins + 1 : 0;
    if (spins > REST_AFTER_SPINS) plat_pump(1);
    last_us = plat_microseconds();
}

static void drain_host(void) {
    HostEvent e;
    while (plat_next_event(&e, 1)) {
        if (e.what == evKeyUp && !(RD16(LM_SysEvtMask) & (1 << evKeyUp))) continue;
        if (neq < EQ_MAX) eq[neq++] = e;
    }
}

static void write_event(uint32_t ev, int what, uint32_t msg, Point where, uint16_t mods) {
    WR16(ev, (uint16_t)what);
    WR32(ev + 2, msg);
    WR32(ev + 6, plat_ticks());
    wr_pt(ev + 10, where);
    WR16(ev + 14, mods);
}

enum { EVQEL_SIZE = 22, EVQ_TYPE = 4, EVQ_RECORD = 6 };

static void refresh_posted(HostEvent *e) {
    if (!e->element) return;
    uint32_t r = e->element + EVQ_RECORD;
    e->what = RD16(r) & 0xF;
    e->message = RD32(r + 2);
    e->where.v = (int16_t)RD16(r + 10);
    e->where.h = (int16_t)RD16(r + 12);
    e->modifiers = (uint16_t)RD16(r + 14);
}

/* returns 1 and fills ev if an event matching mask is available */
int ev_get(uint16_t mask, uint32_t ev, int remove) {
    drain_host();
    uint32_t w;
    int act;
    if ((mask & (1 << evActivate)) && wm_next_activate(&w, &act)) {
        write_event(ev, evActivate, w, plat_mouse(), (uint16_t)((plat_modifiers() & ~modActiveFlag) | (act ? modActiveFlag : 0)));
        return 1;
    }
    for (int i = 0; i < neq; i++) {
        refresh_posted(&eq[i]);
        if (!(mask & (1 << eq[i].what))) continue;
        HostEvent e = eq[i];
        if (remove) {
            memmove(&eq[i], &eq[i + 1], sizeof(HostEvent) * (neq - i - 1));
            neq--;
        }
        if (e.what == evKeyDown) rt_lag("game-key msg=%08X", e.message);
        if (e.what == evMouseDown) wm_note_mouse_down(&e);
        write_event(ev, e.what, e.message, e.where, e.modifiers);
        if (e.element) WR32(ev + 6, RD32(e.element + EVQ_RECORD + 6));
        return 1;
    }
    if (mask & (1 << evAutoKey)) {
        HostEvent e;
        if (plat_auto_key(&e, remove)) {
            write_event(ev, e.what, e.message, e.where, e.modifiers);
            return 1;
        }
    }
    if ((mask & (1 << evUpdate)) && wm_next_update(&w)) {
        write_event(ev, evUpdate, w, plat_mouse(), plat_modifiers());
        return 1;
    }
    write_event(ev, evNull, 0, plat_mouse(), plat_modifiers());
    return 0;
}

static int wait_out_null_event(uint16_t mask, uint32_t ev) {
    static uint64_t last_us;
    if (rt_game.null_event_ms <= 0) return 0;
    uint64_t until = last_us + (uint64_t)rt_game.null_event_ms * 1000;
    int got = 0;
    for (uint64_t now; !got && (now = plat_microseconds()) < until;) {
        int left = (int)((until - now + 999) / 1000);
        plat_pump(left > 5 ? 5 : left);
        ticks_update();
        got = ev_get(mask, ev, 1);
    }
    last_us = plat_microseconds();
    return got;
}

int ev_wait(uint16_t mask, uint32_t ev, uint32_t sleep_ticks) {
    uint32_t until = plat_ticks() + sleep_ticks;
    for (;;) {
        ticks_update();
        if (ev_get(mask, ev, 1)) {
            if (rt_trace_traps)
                rt_log("  event %d message %08X modifiers %04X", RD16(ev), RD32(ev + 2), RD16(ev + 14));
            return 1;
        }
        uint32_t now = plat_ticks();
        if (now >= until) return wait_out_null_event(mask, ev) || rest_after_null_event(mask, ev);
        uint32_t left = until - now;
        plat_pump((int)(left * 1000 / 60 > 20 ? 20 : left * 1000 / 60 + 1));
        sound_idle();
        tasks_pump();
    }
}

void t_GetNextEvent(uint32_t op) {
    (void)op;
    uint32_t ev = pop_l();
    uint16_t mask = (uint16_t)pop_w();
    plat_pump(0);
    sound_idle();
    int got = ev_get(mask, ev, 1) || wait_out_null_event(mask, ev) || rest_after_null_event(mask, ev);
    if (!got) idle(16);
    ret_bool(got);
}

void t_WaitNextEvent(uint32_t op) {
    (void)op;
    uint32_t rgn = pop_l();
    uint32_t sleep = pop_l();
    uint32_t ev = pop_l();
    uint16_t mask = (uint16_t)pop_w();
    (void)rgn;
    if (sleep > 60) sleep = 60;
    ret_bool(ev_wait(mask, ev, sleep));
}

void t_EventAvail(uint32_t op) {
    (void)op;
    uint32_t ev = pop_l();
    uint16_t mask = (uint16_t)pop_w();
    plat_pump(0);
    int got = ev_get(mask, ev, 0);
    if (!got) idle(1);
    if (!got) rest_if_spinning();
    ret_bool(got);
}

void t_GetOSEvent(uint32_t op) {
    uint16_t mask = (uint16_t)D(0) & ~((1 << evUpdate) | (1 << evActivate));
    plat_pump(0);
    int got = ev_get(mask, A(0), (op & 0xFF) == 0x31);
    D(0) = got ? 0 : 0xFFFFFFFFu;
}

void t_FlushEvents(uint32_t op) {
    (void)op;
    uint16_t mask = (uint16_t)D(0);
    drain_host();
    if (mask & (1 << evAutoKey)) {
        HostEvent e;
        plat_auto_key(&e, 1);
    }
    for (int i = 0; i < neq; i++)
        if (mask & (1 << eq[i].what)) {
            memmove(&eq[i], &eq[i + 1], sizeof(HostEvent) * (neq - i - 1));
            neq--;
            i--;
        }
    D(0) = 0;
}

void t_PostEvent(uint32_t op) {
    static uint32_t elements;
    static int next;
    uint16_t what = (uint16_t)A(0) & 0xF;
    if (!(RD16(LM_SysEvtMask) & (1 << what))) {
        D(0) = 1;                                               /* evtNotEnb */
        if (op & 0x100) A(0) = 0;
        return;
    }
    if (!elements) elements = mm_new_ptr(EQ_MAX * 24);
    if (neq == EQ_MAX) {
        memmove(&eq[0], &eq[1], sizeof(HostEvent) * (EQ_MAX - 1));
        neq--;
    }
    uint32_t element = elements + 24u * (uint32_t)next;
    next = (next + 1) % EQ_MAX;
    memset(mem + element, 0, EVQEL_SIZE);
    WR16(element + EVQ_TYPE, 4);                                /* evType */
    write_event(element + EVQ_RECORD, what, D(0), plat_mouse(), plat_modifiers());
    HostEvent e = {.what = what, .element = element};
    refresh_posted(&e);
    eq[neq++] = e;
    D(0) = 0;
    if (op & 0x100) A(0) = element;
}

void t_GetMouse(uint32_t op) {
    (void)op;
    uint32_t a = pop_l();
    uint32_t port = qd_port();
    wr_pt(a, port ? wm_to_local(port, plat_mouse()) : plat_mouse());
}

static int mouse_up_queued(void) {
    drain_host();
    for (int i = 0; i < neq; i++)
        if (eq[i].what == evMouseUp) return i + 1;
    return 0;
}

static int take_event(int what) {
    drain_host();
    for (int i = 0; i < neq; i++)
        if (eq[i].what == what) {
            memmove(&eq[i], &eq[i + 1], sizeof(HostEvent) * (neq - i - 1));
            neq--;
            return 1;
        }
    return 0;
}

int ev_popup_take_mouse_up(void) { return take_event(evMouseUp); }
int ev_popup_take_mouse_down(void) { return take_event(evMouseDown); }

int ev_popup_take_escape(void) {
    drain_host();
    for (int i = 0; i < neq; i++)
        if (eq[i].what == evKeyDown && (eq[i].message & 0xFF) == 0x1B) {
            memmove(&eq[i], &eq[i + 1], sizeof(HostEvent) * (neq - i - 1));
            neq--;
            return 1;
        }
    return 0;
}

int rt_button_breaks_waits;

static int quit_event_queued(void) {
    drain_host();
    for (int i = 0; i < neq; i++) {
        if (eq[i].what == evMouseDown && (eq[i].part == inGoAway || eq[i].part == inMenuBar)) return 1;
        if (eq[i].what == evKeyDown && (eq[i].modifiers & modCmdKey) && (eq[i].message & 0xFF) == 'q') return 1;
    }
    return 0;
}

void t_Button(uint32_t op) {
    (void)op;
    plat_pump(0);
    idle(1);
    rest_if_spinning();
    ret_bool(plat_button() || (rt_button_breaks_waits && quit_event_queued()));
}
void t_StillDown(uint32_t op) {
    (void)op;
    plat_pump(5);
    plat_present();
    ret_bool(plat_button() && !mouse_up_queued());
}
void t_WaitMouseUp(uint32_t op) {
    (void)op;
    plat_pump(5);
    plat_present();
    int i = mouse_up_queued();
    if (i) {
        memmove(&eq[i - 1], &eq[i], sizeof(HostEvent) * (neq - i));
        neq--;
        ret_bool(0);
        return;
    }
    ret_bool(plat_button());
}
void t_GetKeys(uint32_t op) {
    (void)op;
    uint32_t a = pop_l();
    uint8_t km[16];
    plat_pump(0);
    plat_keymap(km);
    for (int i = 0; i < 16; i++) WR8(a + i, km[i]);
}
void t_TickCount(uint32_t op) {
    (void)op;
    if (plat_headless) idle(1);
    else plat_maybe_present();
    rest_if_spinning();
    ret_l(plat_ticks());
}
void t_Delay(uint32_t op) {
    (void)op;
    uint32_t until = plat_ticks() + A(0);
    plat_present();
    while (plat_ticks() < until) {
        plat_pump(5);
        sound_idle();
        if (plat_headless) plat_sleep_ms(17);
        tasks_pump();
    }
    tasks_pump();
    D(0) = plat_ticks();
}


void event_register(void) {
    TB(0xA970, t_GetNextEvent);
    TB(0xA860, t_WaitNextEvent);
    TB(0xA971, t_EventAvail);
    TB(0xA031, t_GetOSEvent);
    TB(0xA030, t_GetOSEvent);
    TB(0xA032, t_FlushEvents);
    TB(0xA02F, t_PostEvent);
    TB(0xA972, t_GetMouse);
    TB(0xA974, t_Button);
    TB(0xA973, t_StillDown);
    TB(0xA977, t_WaitMouseUp);
    TB(0xA976, t_GetKeys);
    TB(0xA975, t_TickCount);
    TB(0xA03B, t_Delay);
}
