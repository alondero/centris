#include "runtime.h"

#define TM_ACTIVE 0x8000u
#define TM_EXTENDED 0x4000u
#define TM_ADDR 6
#define TM_COUNT 10
#define TM_WAKEUP 14

#define VBL_TYPE 1
#define VBL_ADDR 6
#define VBL_COUNT 10
#define VBL_PHASE 12
#define Q_ERR (-1)
#define V_TYP_ERR (-2)
#define PB_COMPLETION 12
#define PB_RESULT 16
#define TM_MAX_MS 87724005

typedef struct TmEntry {
    uint32_t task;
    uint64_t due_us;
    uint64_t wakeup_us;
    int active;
    int extended;
    struct TmEntry *next;
} TmEntry;

typedef struct VblEntry {
    uint32_t task;
    uint32_t last_tick;
    struct VblEntry *next;
} VblEntry;

typedef struct IoCompletion {
    uint32_t pb;
    uint32_t proc;
    int16_t result;
    struct IoCompletion *next;
} IoCompletion;

static TmEntry *tm_head;
static VblEntry *vbl_head;
static IoCompletion *io_head, *io_tail;
static int in_pump;

static TmEntry *tm_find(uint32_t task) {
    for (TmEntry *e = tm_head; e; e = e->next)
        if (e->task == task) return e;
    return NULL;
}

static void tm_sync_links(void) {
    for (TmEntry *e = tm_head; e; e = e->next)
        WR32(e->task, e->next ? e->next->task : 0);
}

static void tm_install_ex(uint32_t task, int extended) {
    if (!task) return;
    TmEntry *e = tm_find(task);
    if (!e) {
        e = (TmEntry *)calloc(1, sizeof *e);
        if (!e) rt_fatal("out of memory installing a Time Manager task");
        e->task = task;
        TmEntry **tail = &tm_head;
        while (*tail) tail = &(*tail)->next;
        *tail = e;
    }
    e->active = 0;
    e->extended = extended;
    WR16(task + 4, (RD16(task + 4) & ~(TM_ACTIVE | TM_EXTENDED)) |
             (extended ? TM_EXTENDED : 0));
    tm_sync_links();
}

void tm_install(uint32_t task) { tm_install_ex(task, 0); }

static uint64_t tm_delay_us(int32_t count) {
    if (count > TM_MAX_MS) count = TM_MAX_MS;
    return count > 0 ? (uint64_t)count * 1000u : (uint64_t)-(int64_t)count;
}

static void tm_write_wakeup(uint32_t task, uint64_t wakeup) {
    uint32_t encoded = (uint32_t)(wakeup / 20);
    WR32(task + TM_WAKEUP, encoded ? encoded : 1);
}

void tm_prime(uint32_t task, int32_t count) {
    TmEntry *e = tm_find(task);
    if (!e) {
        tm_install(task);
        e = tm_find(task);
    }
    if (!e) return;
    uint64_t now = plat_microseconds();
    int32_t saved = (int32_t)RD32(task + TM_COUNT);
    int resume = e->extended && count == 0 && saved != 0;
    uint64_t delay = tm_delay_us(resume ? saved : count);
    if (!e->extended) {
        e->due_us = now + delay;
    } else {
        uint64_t base = !resume && e->wakeup_us && RD32(task + TM_WAKEUP) ? e->wakeup_us : now;
        uint64_t intended = base + delay;
        e->wakeup_us = intended;
        tm_write_wakeup(task, intended);
        e->due_us = intended < now ? now : intended;
    }
    e->active = 1;
    WR16(task + 4, RD16(task + 4) | TM_ACTIVE);
}

void tm_remove(uint32_t task) {
    TmEntry **at = &tm_head;
    while (*at && (*at)->task != task) at = &(*at)->next;
    TmEntry *e = *at;
    if (!e) return;
    if (e->active) {
        uint64_t now = plat_microseconds();
        int64_t left = e->due_us > now ? (int64_t)(e->due_us - now) : 0;
        uint32_t count = 0;
        if (left > 0) {
            if (left <= INT32_MAX) count = (uint32_t)(int32_t)-left;
            else count = (uint32_t)(left / 1000);
        }
        WR32(task + TM_COUNT, count);
    }
    WR16(task + 4, RD16(task + 4) & ~(TM_ACTIVE | TM_EXTENDED));
    *at = e->next;
    free(e);
    tm_sync_links();
}

static VblEntry *vbl_find(uint32_t task) {
    for (VblEntry *e = vbl_head; e; e = e->next)
        if (e->task == task) return e;
    return NULL;
}

static void vbl_sync_links(void) {
    uint32_t tail = 0;
    for (VblEntry *e = vbl_head; e; e = e->next) {
        WR32(e->task, e->next ? e->next->task : 0);
        tail = e->task;
    }
    WR32(LM_VBLQueue + 2, vbl_head ? vbl_head->task : 0);
    WR32(LM_VBLQueue + 6, tail);
}

static void vbl_adopt_order(void) {
    VblEntry *order = NULL, **tail = &order;
    uint32_t task = RD32(LM_VBLQueue + 2);
    while (task && vbl_head) {
        VblEntry **at = &vbl_head;
        while (*at && (*at)->task != task) at = &(*at)->next;
        if (!*at) break;
        VblEntry *e = *at;
        *at = e->next;
        e->next = NULL;
        *tail = e;
        tail = &e->next;
        task = RD32(task);
    }
    int complete = !task && !vbl_head;
    *tail = vbl_head;
    vbl_head = order;
    if (!complete) vbl_sync_links();
}

int16_t vbl_install(uint32_t task) {
    if (!task || (int16_t)RD16(task + 4) != VBL_TYPE) return V_TYP_ERR;
    vbl_adopt_order();
    if (vbl_find(task)) return noErr;
    VblEntry *e = (VblEntry *)calloc(1, sizeof *e);
    if (!e) rt_fatal("out of memory installing a VBL task");
    e->task = task;
    e->last_tick = plat_ticks();
    uint16_t count = RD16(task + VBL_COUNT);
    int16_t phase = (int16_t)RD16(task + VBL_PHASE);
    if (count && phase) {
        uint32_t slice = e->last_tick % count;
        int16_t adjust = (int16_t)((uint16_t)phase - (uint16_t)slice);
        if (adjust < 0) adjust = (int16_t)(adjust + count);
        WR16(task + VBL_COUNT, (uint16_t)(count + (uint16_t)adjust));
    }
    VblEntry **tail = &vbl_head;
    while (*tail) tail = &(*tail)->next;
    *tail = e;
    vbl_sync_links();
    return noErr;
}

int16_t vbl_remove(uint32_t task) {
    if (!task || (int16_t)RD16(task + 4) != VBL_TYPE) return V_TYP_ERR;
    vbl_adopt_order();
    VblEntry **at = &vbl_head;
    while (*at && (*at)->task != task) at = &(*at)->next;
    if (!*at) return Q_ERR;
    VblEntry *e = *at;
    *at = e->next;
    free(e);
    vbl_sync_links();
    return noErr;
}

static void call_guest_task(uint32_t proc, uint32_t task, int addr_reg) {
    GuestState *saved = guest_state_save();
#if RT_CPU_PPC
    (void)addr_reg;
    guest_call(proc, 'V', "L", task);
#else
    cpu.a[addr_reg] = task;
    guest_call(proc, 'V', "");
#endif
    guest_state_restore(saved);
}

void rt_queue_io_completion(uint32_t pb) {
    if (!pb) return;
    uint32_t proc = RD32(pb + PB_COMPLETION);
    if (!proc) return;
    IoCompletion *c = (IoCompletion *)calloc(1, sizeof *c);
    if (!c) rt_fatal("out of memory queueing an async I/O completion");
    c->pb = pb;
    c->proc = proc;
    c->result = (int16_t)RD16(pb + PB_RESULT);
    if (io_tail) io_tail->next = c;
    else io_head = c;
    io_tail = c;
}

static void io_dispatch_completions(void) {
    while (io_head) {
        IoCompletion *c = io_head;
        io_head = c->next;
        if (!io_head) io_tail = NULL;
        GuestState *saved = guest_state_save();
#if RT_CPU_PPC
        guest_call(c->proc, 'V', "L", c->pb);
#else
        A(0) = c->pb;
        D(0) = (uint32_t)(int32_t)c->result;
        guest_call(c->proc, 'V', "");
#endif
        guest_state_restore(saved);
        free(c);
    }
}

static uint32_t vbl_advance_one_tick(VblEntry *e) {
    e->last_tick++;
    int16_t count = (int16_t)RD16(e->task + VBL_COUNT);
    if (!count) return 0;
    count--;
    WR16(e->task + VBL_COUNT, (uint16_t)count);
    return count ? 0 : RD32(e->task + VBL_ADDR);
}

static void vbl_dispatch_due(void) {
    if (!vbl_head) return;
    vbl_adopt_order();
    uint32_t now = plat_ticks();
    for (;;) {
        uint32_t oldest = 0;
        int found = 0;
        for (VblEntry *e = vbl_head; e; e = e->next) {
            if ((int32_t)(now - e->last_tick) <= 0) continue;
            if (!found || (int32_t)(e->last_tick - oldest) < 0) {
                oldest = e->last_tick;
                found = 1;
            }
        }
        if (!found) return;

        uint32_t tick = oldest + 1;
        for (;;) {
            VblEntry *e = vbl_head;
            while (e && (int32_t)(tick - e->last_tick) <= 0) e = e->next;
            if (!e) break;
            uint32_t task = e->task;
            uint32_t proc = vbl_advance_one_tick(e);
            if (proc) {
                call_guest_task(proc, task, 0);
                if (vbl_find(task) == e && !(int16_t)RD16(task + VBL_COUNT)) vbl_remove(task);
            }
        }
    }
}

static void tm_dispatch_due(void) {
    for (;;) {
        uint64_t now = plat_microseconds();
        TmEntry *due = NULL;
        for (TmEntry *e = tm_head; e; e = e->next)
            if (e->active && e->due_us <= now && (!due || e->due_us < due->due_us)) due = e;
        if (!due) return;
        uint32_t task = due->task;
        uint32_t proc = RD32(task + TM_ADDR);
        due->active = 0;
        WR16(task + 4, RD16(task + 4) & ~TM_ACTIVE);
        WR32(task + TM_COUNT, 0);
        if (proc) call_guest_task(proc, task, 1);
    }
}

enum { NM_LINK = 0, NM_TYPE = 4, NM_SOUND = 20, NM_STRING = 24, NM_RESPONSE = 28 };
enum { nmType = 8, nmTypErr = -299 };
#define REMOVE_WHEN_DONE 0xFFFFFFFFu
#define MAX_NOTIFICATIONS 16

static struct { uint32_t request; int given; } notifications[MAX_NOTIFICATIONS];
static int nnotifications;

static int nm_find(uint32_t request) {
    for (int i = 0; i < nnotifications; i++)
        if (notifications[i].request == request) return i;
    return -1;
}

int16_t nm_install(uint32_t request) {
    if (!request || (int16_t)RD16(request + NM_TYPE) != nmType) return nmTypErr;
    if (nm_find(request) >= 0) return noErr;
    if (nnotifications == MAX_NOTIFICATIONS) return memFullErr;
    WR32(request + NM_LINK, 0);
    if (nnotifications) WR32(notifications[nnotifications - 1].request + NM_LINK, request);
    notifications[nnotifications].request = request;
    notifications[nnotifications++].given = 0;
    return noErr;
}

int16_t nm_remove(uint32_t request) {
    if (!request || (int16_t)RD16(request + NM_TYPE) != nmType) return nmTypErr;
    int at = nm_find(request);
    if (at < 0) return Q_ERR;
    if (at) WR32(notifications[at - 1].request + NM_LINK, RD32(request + NM_LINK));
    nnotifications--;
    memmove(&notifications[at], &notifications[at + 1], sizeof notifications[0] * (size_t)(nnotifications - at));
    return noErr;
}

static void nm_give(uint32_t request) {
    static const char *const buttons[] = { "OK" };
    uint32_t text = RD32(request + NM_STRING), response = RD32(request + NM_RESPONSE);
    if (RD32(request + NM_SOUND)) plat_beep();
    if (text) {
        char message[256];
        pstr_to_c(text, message, sizeof message);
        if (!plat_toast(message)) plat_alert(1, rt_game.name, message, buttons, 1, 1);
    }
    if (response == REMOVE_WHEN_DONE) nm_remove(request);
    else if (response) {
        GuestState *saved = guest_state_save();
        guest_call(response, 'V', "L", request);
        guest_state_restore(saved);
    }
}

static void nm_dispatch(void) {
    for (int i = 0; i < nnotifications; i++) {
        if (notifications[i].given) continue;
        notifications[i].given = 1;
        nm_give(notifications[i].request);
        i = -1;
    }
}

void t_NMInstall(uint32_t op) { (void)op; D(0) = (uint32_t)(int32_t)nm_install(A(0)); }
void t_NMRemove(uint32_t op) { (void)op; D(0) = (uint32_t)(int32_t)nm_remove(A(0)); }

void tasks_pump(void) {
    if (in_pump) return;
    in_pump = 1;
    tm_dispatch_due();
    vbl_dispatch_due();
    io_dispatch_completions();
    nm_dispatch();
    in_pump = 0;
}

void t_InsTime(uint32_t op) {
    tm_install_ex(A(0), (op & 0x0400) != 0);
    D(0) = 0;
}

void t_PrimeTime(uint32_t op) {
    (void)op;
    tm_prime(A(0), (int32_t)D(0));
    D(0) = 0;
}

void t_RmvTime(uint32_t op) {
    (void)op;
    tm_remove(A(0));
    D(0) = 0;
}

void t_VInstall(uint32_t op) {
    (void)op;
    D(0) = (uint32_t)(int32_t)vbl_install(A(0));
}

void t_VRemove(uint32_t op) {
    (void)op;
    D(0) = (uint32_t)(int32_t)vbl_remove(A(0));
}

void tasks_register(void) {
    TB(0xA058, t_InsTime);
    TB(0xA05A, t_PrimeTime);
    TB(0xA059, t_RmvTime);
    TB(0xA033, t_VInstall);
    TB(0xA034, t_VRemove);
    TB(0xA06F, t_VInstall);
    TB(0xA070, t_VRemove);
    TB(0xA05E, t_NMInstall);
    TB(0xA05F, t_NMRemove);
}

#if RT_CPU_PPC
void ppc_custom_InsTime(void) { tm_install_ex(ppc.r[3], 0); }
void ppc_custom_InsXTime(void) { tm_install_ex(ppc.r[3], 1); }
void ppc_custom_PrimeTime(void) { tm_prime(ppc.r[3], (int32_t)ppc.r[4]); }
void ppc_custom_RmvTime(void) { tm_remove(ppc.r[3]); }
void ppc_custom_VInstall(void) { ppc.r[3] = (uint32_t)(int32_t)vbl_install(ppc.r[3]); }
void ppc_custom_VRemove(void) { ppc.r[3] = (uint32_t)(int32_t)vbl_remove(ppc.r[3]); }
#endif
