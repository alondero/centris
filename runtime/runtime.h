#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os_compat.h"
#include "cpu.h"
#if RT_CPU_PPC
#include "ppc.h"
#endif

typedef void (*GuestFn)(void);
typedef struct { uint32_t addr; GuestFn fn; } FuncEntry;                 /* sorted by address */
typedef struct { uint32_t base; uint32_t size; const uint8_t *data; } ImageBlob;
/* A width x height icon image, RGBA bytes in row-major order (top row first). */
typedef struct { int width; int height; const uint8_t *rgba; } RtIcon;

typedef struct {
    uint32_t key;
    int width, height;
    double hot_x, hot_y;
    const uint8_t *rgba;
} RtCursor;
typedef enum { DOCK_LEFT, DOCK_RIGHT, DOCK_FILL } DockEdge;
typedef struct { const char *title; DockEdge edge; } RtDock;
enum { PREFERENCE_HAS_NO_DEFAULT = -1 };
typedef struct {
    const char *key, *menu, *item, *label, *hint;
    int fallback;
} RtPreference;

extern const FuncEntry rt_functions[];
extern const int rt_function_count;
extern const ImageBlob rt_blobs[];
extern const int rt_blob_count;
typedef struct { int16_t id; uint32_t base; } MdefEntry;
extern const MdefEntry rt_mdefs[];
extern const int rt_mdef_count;
typedef struct { uint32_t type; int id; uint32_t base; } DefEntry;
extern const DefEntry rt_defs[];
extern const int rt_def_count;
extern const uint32_t rt_entry_point;
extern const uint8_t rt_rsrc_fork[], rt_rsrc_fork_end[];
#if RT_CPU_PPC
extern const uint32_t rt_toc_base;
extern const char *const rt_import_names[];
extern const int rt_import_count;
typedef struct { int import; uint32_t address; } WeakImportSlot;
typedef struct { const char *name; uint32_t value; bool in_data; uint8_t symbol_class; } FragmentExport;
typedef struct {
    const char *name;
    const uint8_t *container; uint32_t container_size;
    const uint8_t *data; uint32_t data_size;
    const uint32_t *pointers; int pointer_count;
    uint32_t main_offset, init_offset, term_offset;
    const WeakImportSlot *weak_slots; int weak_slot_count;
    const FragmentExport *exports; int export_count;
} MemoryFragment;
typedef struct {
    uint32_t init_vector, term_vector;
    const WeakImportSlot *weak_slots;
    int weak_slot_count;
    const MemoryFragment *memory_fragments;
    int memory_fragment_count;
} CodeFragment;
extern const CodeFragment rt_fragment;
#else
extern const uint32_t rt_jump_table_offset, rt_jump_table_size;
extern const uint32_t rt_below_a5, rt_above_a5;
typedef struct { uint32_t offset, size; } CodeRange;
typedef struct {
    const char *name;
    uint32_t size;
    const FuncEntry *functions; int function_count;
    const CodeRange *ranges; int range_count;
    const uint8_t *code;
} CodeModule;
extern const CodeModule rt_modules[];
extern const int rt_module_count;
#endif

typedef struct { int left, top, right, bottom; } RtPlayfield;
typedef enum { FRAMING_FILL, FRAMING_AMBIENT, FRAMING_SCREEN } Framing;
typedef enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_PIXEL_PERFECT, FILTER_REDRAWN, FILTER_VINTAGE } PictureFilter;

typedef struct RtGame {
    const char *name;
    const char *data_dir;
    const char *default_save;
    int default_scale;         /* screen pixels per Mac pixel; 0 picks one that fits the desktop */
    int modern_controls;
    int enhancements_menu;
    int screen_depth;
    int null_event_ms;
    int screen_w, screen_h;
    int stage;
    uint32_t accent;
    RtPlayfield playfield;
    Framing framing;
    PictureFilter picture;
    const RtDock *docks;
    int dock_count;
    const RtPreference *preferences;
    int preference_count;
    const RtCursor *cursors;
    int cursor_count;
    const RtIcon *icons;
    int icon_count;
    const char *original_name;
    uint32_t original_size, original_crc;
    void (*init)(void);
} RtGame;
extern const RtGame rt_game;

const char *trap_name(unsigned op);

extern int rt_trace_traps;
extern int rt_lag_trace;
void rt_lag(const char *fmt, ...);
extern int rt_watch_active;
void rt_watch_pixel(int on, int h, int v);
void rt_watch_check(const char *call, int after);
int rt_watch_changes(void);
const char *rt_watch_report(void);
void rt_measure_input(void);
void rt_measure_draw(void);
int rt_measure_report(const char *path);
void rt_fatal(const char *fmt, ...);
extern int rt_exit_status;
__attribute__((noreturn)) void rt_exit(int status);
void rt_log(const char *fmt, ...);
void rt_warn_once(const char *key, const char *fmt, ...);
void rt_dump_cpu(void);

uint32_t guest_call(uint32_t proc, char ret, const char *args, ...);
uint32_t guest_call_c(uint32_t proc, char ret, const char *args, ...);
typedef struct GuestState GuestState;
GuestState *guest_state_save(void);
void guest_state_restore(GuestState *s);
void rt_poll_suspend(void);
void rt_poll_resume(void);
int rt_poll_suspended(void);
void guest_start(void);
void guest_finish(void);
void guest_init_registers(void);

uint32_t rt_def_code(uint32_t entry);
#if !RT_CPU_PPC
void call68k(uint32_t addr);
GuestFn rt_lookup(uint32_t addr);
uint32_t rt_def_entry(uint32_t type, int id);
extern uint32_t (*rt_resolve_hook)(uint32_t addr);
#else
uint32_t ppc_call_proc_args(uint32_t proc, uint32_t a0, uint32_t a1, uint32_t a2);
void ppc_import_register(const char *name, void (*fn)(void));
void ppc_import_bridge(const char *name, void (*trap)(uint32_t), const char *args, char ret);
int ppc_import_is_bound(const char *name);
typedef enum { SELECTOR_NONE, SELECTOR_WORD, SELECTOR_LONG, SELECTOR_D0 } SelectorPlace;
void ppc_bridge_trap(uint32_t op, const char *args, char ret, SelectorPlace place, uint32_t selector);
void ppc_clear_absent_weak_imports(const WeakImportSlot *slots, int count, uint32_t base);
void ppc_close_all_connections(void);
enum {
    INIT_BLOCK_SIZE = 36,
    INIT_BLOCK_CONNECTION = 8,
    INIT_BLOCK_LOCATOR_KIND = 12,
    INIT_BLOCK_FILE_SPEC = 16,
    INIT_BLOCK_MEMORY_ADDRESS = 16,
    INIT_BLOCK_MEMORY_LENGTH = 20,
    INIT_BLOCK_FRAGMENT_NAME = 28,
    MEMORY_LOCATOR = 0,
    DATA_FORK_LOCATOR = 1,
};
#endif
extern int rt_button_breaks_waits;
#if RT_CPU_PPC
extern int (*rt_headless_open_hook)(char *out, int max);
#endif

typedef void (*TrapFn)(uint32_t op);
void trap_register(uint32_t op, TrapFn fn);
#define TB(op, fn) trap_register(op, fn)

static inline uint32_t pop_l(void) { return POP32(); }
static inline int16_t pop_w(void) { return (int16_t)POP16(); }
static inline uint32_t pop_uw(void) { return POP16(); }
static inline int pop_bool(void) { return (POP16() >> 8) != 0; }
static inline int pop_char(void) { return POP16() & 0xFF; }
static inline void ret_w(uint32_t v) { WR16(A(7), v); }
static inline void ret_l(uint32_t v) { WR32(A(7), v); }
static inline void ret_bool(int v) { WR16(A(7), v ? 0x0100 : 0); }

typedef struct { int16_t top, left, bottom, right; } Rect;
typedef struct { int16_t v, h; } Point;

static inline Rect rd_rect(uint32_t p) {
    Rect r = { (int16_t)RD16(p), (int16_t)RD16(p + 2), (int16_t)RD16(p + 4), (int16_t)RD16(p + 6) };
    return r;
}
static inline void wr_rect(uint32_t p, Rect r) {
    WR16(p, (uint16_t)r.top); WR16(p + 2, (uint16_t)r.left); WR16(p + 4, (uint16_t)r.bottom); WR16(p + 6, (uint16_t)r.right);
}
static inline Point pt_from_l(uint32_t l) { Point p = { (int16_t)(l >> 16), (int16_t)l }; return p; }
static inline uint32_t pt_to_l(Point p) { return ((uint32_t)(uint16_t)p.v << 16) | (uint16_t)p.h; }
static inline Point rd_pt(uint32_t a) { Point p = { (int16_t)RD16(a), (int16_t)RD16(a + 2) }; return p; }
static inline void wr_pt(uint32_t a, Point p) { WR16(a, (uint16_t)p.v); WR16(a + 2, (uint16_t)p.h); }
static inline Rect mkrect(int t, int l, int b, int r) { Rect x = { (int16_t)t, (int16_t)l, (int16_t)b, (int16_t)r }; return x; }
static inline int rect_empty(Rect r) { return r.bottom <= r.top || r.right <= r.left; }
static inline Rect rect_sect(Rect a, Rect b) {
    Rect r = { a.top > b.top ? a.top : b.top, a.left > b.left ? a.left : b.left,
               a.bottom < b.bottom ? a.bottom : b.bottom, a.right < b.right ? a.right : b.right };
    if (rect_empty(r)) r = mkrect(0, 0, 0, 0);
    return r;
}
static inline Rect rect_offset(Rect r, int dh, int dv) {
    return mkrect(r.top + dv, r.left + dh, r.bottom + dv, r.right + dh);
}
static inline int pt_in_rect(Point p, Rect r) {
    return p.h >= r.left && p.h < r.right && p.v >= r.top && p.v < r.bottom;
}

void pstr_to_c(uint32_t p, char *out, int max);
void c_to_pstr(const char *s, uint32_t p);
int pstr_eq_ci(uint32_t p, const char *s);

#define LM_ScrVRes 0x102
#define LM_ScrHRes 0x104
#define LM_MemTop 0x108
#define LM_BufPtr 0x10C
#define LM_HeapEnd 0x114
#define LM_TheZone 0x118
#define LM_ApplLimit 0x130
#define LM_SysEvtMask 0x144
#define LM_RndSeed 0x156
#define LM_VBLQueue 0x160
#define LM_Ticks 0x16A
#define LM_KeyMap 0x174
#define LM_MBState 0x172
#define LM_Time 0x20C
#define LM_MemErr 0x220
#define LM_SdVolume 0x260
#define LM_SoundBase 0x266
#define LM_ROM85 0x28E
#define LM_SysZone 0x2A6
#define LM_ApplZone 0x2AA
#define LM_ROMBase 0x2AE
#define LM_Lo3Bytes 0x31A
#define LM_CPUFlag 0x12F
#define LM_SysVersion 0x15A
#define LM_ScrnBase 0x824
#define LM_MTemp 0x828
#define LM_RawMouse 0x82C
#define LM_Mouse 0x830
#define LM_CrsrRect 0x83C
#define LM_MainDevice 0x8A4
#define LM_DeviceList 0x8A8
#define LM_CurrentA5 0x904
#define LM_CurStackBase 0x908
#define LM_CurApName 0x910
#define LM_CurJTOffset 0x934
#define LM_CurApRefNum 0x900
#define LM_CurMap 0xA5A
#define LM_TopMapHndl 0xA50
#define LM_SysMap 0xA58
#define LM_ResErr 0xA60
#define LM_ResLoad 0xA5E
#define LM_WindowList 0x9D6
#define LM_SaveUpdate 0x9DA
#define LM_PaintWhite 0x9DC
#define LM_WMgrPort 0x9DE
#define LM_GrayRgn 0x9EE
#define LM_CurActivate 0xA64
#define LM_CurDeactive 0xA68
#define LM_DragHook 0x9F6
#define LM_DeskPattern 0xA3C
#define LM_TheMenu 0xA26
#define LM_DragPattern 0xA34
#define LM_MenuList 0xA1C
#define LM_MBarHeight 0xBAA
#define LM_TheGDevice 0xCC8
#define LM_MMU32Bit 0xCB2
#define LM_PrintErr     0x944
#define LM_QDErr 0xD6E
#define LM_FSFCBLen 0x3F6
#define LM_DlgFont 0xAFA
#define LM_ACount 0xA9A
#define LM_ANumber 0xA98
#define LM_DAStrings 0xAA0
#define LM_SysFontFam 0xBA6
#define LM_SysFontSize 0xBA8
#define LM_ApFontID 0x984
#define LM_CurDirStore 0x398
#define LM_SFSaveDisk 0x214
#define LM_HiliteMode 0x938
#define LM_HiliteRGB 0xDA0
#define LM_TheCrsr 0x844
#define LM_JIODone 0x8FC
#define LM_FractEnable 0xBF4
#define LM_MenuDisable 0xB54
#define LM_MenuFlash 0xA24
#define LM_FinderName 0x2E0

/* Gestalt returns 0 and writes *value on success, or gestaltUndefSelectorErr (-5551)
 * and writes 0 when the selector is unknown. Shared by the 68k trap and PPC import. */
#if RT_CPU_PPC
enum { MODEL_CPU_FLAG = 4 };
#else
enum { MODEL_CPU_FLAG = 3 };
#endif
enum { MODEL_SYSTEM_VERSION = 0x0700 };
#define ROM_START 0x00F80000u
int gestalt_query(uint32_t selector, uint32_t *value);

enum { noErr = 0, memFullErr = -108, nilHandleErr = -109, memWZErr = -111, resNotFound = -192,
       dirFulErr = -33, dskFulErr = -34, fnfErr = -43, eofErr = -39, ioErr = -36, dupFNErr = -48,
       paramErr = -50, rfNumErr = -51, tmfoErr = -42, opWrErr = -49, permErr = -54, posErr = -40,
       nsvErr = -35, bdNamErr = -37, wPrErr = -44, fLckdErr = -45, vLckdErr = -46, fBsyErr = -47,
       fsRnErr = -59, wrPermErr = -61, tmwdoErr = -121, dirNFErr = -120, badMovErr = -122,
       diffVolErr = -1303, userCanceledErr = -128, extFSErr = -58,
       fidNotFoundErr = -1300, fidExists = -1301, notAFileErr = -1302, catChangedErr = -1304,
       afpDenyConflict = -5006, afpNoMoreLocks = -5015, afpRangeNotLocked = -5020, afpRangeOverlap = -5021,
       rgnTooBigError = -147, pixMapTooDeepErr = -148, cDepthErr = -157,
       rgnTooBigErr = -500, pictInfoVersionErr = -11000, pictInfoIDErr = -11001,
       pictInfoVerbErr = -11002, cantLoadPickMethodErr = -11003, colorsRequestedErr = -11004,
       pictureDataErr = -11005 };

void mm_init(void);
uint32_t mm_new_ptr(uint32_t size);
uint32_t mm_new_handle(uint32_t size);
uint32_t mm_new_handle_from(const void *data, uint32_t size);
uint32_t mm_new_empty_handle(void);
void mm_dispose_ptr(uint32_t p);
void mm_dispose_handle(uint32_t h);
uint32_t mm_ptr_size(uint32_t p);
uint32_t mm_handle_size(uint32_t h);
int mm_set_handle_size(uint32_t h, uint32_t size);
int mm_set_ptr_size(uint32_t p, uint32_t size);
uint32_t mm_recover_handle(uint32_t p);
void print_default_record(uint32_t h);     /* PrintDefault on a TPrint handle */
int mm_block_at(uint32_t addr, uint32_t *start, uint32_t *size);  /* the used block holding addr */
int mm_is_handle(uint32_t h);
uint8_t mm_get_state(uint32_t h);
void mm_set_state(uint32_t h, uint8_t s);
uint32_t mm_free_bytes(void);
void mm_set_err(int e);
static inline uint32_t deref(uint32_t h) { return h ? RD32(h) : 0; }

uint32_t sys_alloc(uint32_t size);

void rsrc_init(void);
uint32_t rsrc_get(uint32_t type, int16_t id);
uint32_t rsrc_get_named(uint32_t type, uint32_t pname);
const uint8_t *rsrc_raw(uint32_t type, int16_t id, uint32_t *len);
uint32_t rsrc_loaded_data(uint32_t type, int16_t id);  /* its address in memory, 0 if not loaded */
int rsrc_release(uint32_t h);
const char *rsrc_name_at(uint32_t type, int index);
int16_t rsrc_read_partial(uint32_t h, uint32_t offset, uint32_t buffer, uint32_t count);
int16_t rsrc_write_partial(uint32_t h, uint32_t offset, uint32_t buffer, uint32_t count);
int16_t rsrc_set_size(uint32_t h, uint32_t size);
int rsrc_info_by_handle(uint32_t h, uint32_t *type, int16_t *id);
void rsrc_add_system(uint32_t type, int16_t id, const uint8_t *data, uint32_t len);
/* Open a resource file at a host path, returning its resource reference number (> 0) or an
 * OSError. Create writes an empty resource map at path (the caller's data fork already exists).
 * Shared with the high-level File Manager calls (FSpOpenResFile / FSpCreateResFile). */
int rsrc_open_path(const char *path);
int16_t rsrc_fork_missing(const char *data_path);
int16_t file_spec_location(uint32_t spec, char *mac_path, int max, bool *is_folder);
void t_CloseResFile(uint32_t op);
void alias_dispatch(int selector);
void sane_text_to_decimal(bool pascal_string);
void sane_decimal_to_text(void);
int rsrc_create_path(const char *path);
void rsrc_keep_app_changes(void);
void rsrc_forget_app_changes(void);
#define FOURCC(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

extern int screen_w, screen_h;
extern bool screen_fixed;
#define SCREEN_W screen_w
#define SCREEN_H screen_h
#define MBAR_H 20

enum { evNull = 0, evMouseDown = 1, evMouseUp = 2, evKeyDown = 3, evKeyUp = 4, evAutoKey = 5,
       evUpdate = 6, evDisk = 7, evActivate = 8, evOS = 15 };
enum { modActiveFlag = 1, modBtnState = 0x80, modCmdKey = 0x100, modShiftKey = 0x200,
       modAlphaLock = 0x400, modOptionKey = 0x800, modControlKey = 0x1000 };

typedef struct {
    int what;
    uint32_t message;
    Point where;
    uint16_t modifiers;
    uint32_t win;
    int part;
    uint32_t result;
    uint32_t element;
} HostEvent;

void plat_init(bool headless, int scale);
void plat_set_ui_scale(int scale);
void plat_attach_console(void);
void plat_set_data_dir(const char *dir);
void plat_shutdown(void);
void plat_present(void);
void plat_maybe_present(void);
void plat_pump(int wait_ms);
uint32_t plat_ticks(void);
uint32_t plat_uptime_ms(void);
int plat_next_event(HostEvent *ev, int remove);
int plat_auto_key(HostEvent *ev, int remove);
void plat_post_mouse_down(Point where, uint32_t win, int part, uint32_t result);
void plat_flush_events(void);
Point plat_mouse(void);
uint32_t qd_cursor_handle(void);
void qd_write_arrow_cursor(uint32_t cursor);
uint32_t qd_cursor_alloc(void);
uint32_t qd_cursor_current(void);
void qd_cursor_set_ccursor(uint32_t h);
void qd_cursor_dispose_ccursor(uint32_t h);
int qd_cursor_level(void);
enum { SYSTEM_IBEAM = 1, SYSTEM_CROSS = 2, SYSTEM_PLUS = 3, SYSTEM_WATCH = 4, SYSTEM_ARROW = 128 };
int qd_cursor_system_id(uint32_t cursor);
int qd_cursor_obscured(void);
int plat_button(void);
uint16_t plat_modifiers(void);
void plat_keymap(uint8_t out[16]);
void plat_beep(void);
const char *plat_data_dir(void);
void plat_program_dir(char *out, size_t size);
enum { EXIT_NO_ORIGINAL = 4 };
int plat_run_importer(const char *path);
void plat_startup_error(const char *title, const char *text);
void plat_report_fatal(const char *reason);
void rt_load_original(int argc, char **argv);
typedef struct {
    int is_dir;
    uint64_t size;
    uint32_t crdate;   /* seconds since 1904, matching Mac File Manager dates */
    uint32_t mddate;
} PlatFsInfo;
typedef int (*PlatFsDirFn)(const char *name, int is_dir, void *ctx);
int plat_fs_stat(const char *path, PlatFsInfo *out);
int plat_fs_mkdir(const char *path);
int plat_fs_remove_file(const char *path);
int plat_fs_remove_dir(const char *path);
int plat_fs_rename(const char *from, const char *to);
int plat_fs_read_dir(const char *dir, PlatFsDirFn fn, void *ctx);
int plat_fs_chsize(FILE *f, uint64_t size);
FILE *plat_fs_reopen_without_unwritten(FILE *f, int64_t *host_offset);
int host_write_error(int host_errno);

void host_mac_path_vref(int16_t vref, const char *name, char *out, int max);
void host_mac_path(const char *name, char *out, int max);
void host_resource_sidecar_path(const char *data_path, char *out, int max);
int host_mac_path_resolve(int16_t vref, const char *name, char *out, int max, int create_parents);
int host_mac_path_resolve_dir(int16_t vref, int32_t dirID, const char *name, char *out, int max,
                              int create_parents);
int16_t host_volume_lock_error(const char *host_path);
void file_set_volume(int16_t vref);
int file_add_volume(const char *name, const char *host_dir, int16_t *vref_out);
int plat_file_dialog(int save, const char *prompt, const char *defname, char *out, int outlen);
int file_save_dialog(const char *prompt, const char *defname, char *out, int outlen);
/* Host alert dialog: type 0 stop, 1 note, 2 caution, 3 plain. buttons is up to three
 * labels; default_button is 1-based. Returns the 1-based button chosen. */
int plat_alert(int type, const char *title, const char *text,
               const char *const *buttons, int nbuttons, int default_button);
bool plat_draws_dialogs(void);
bool plat_toast(const char *mac_text);
void plat_sleep_ms(int ms);
uint64_t plat_microseconds(void);
uint32_t rt_mactime(void);
uint32_t rt_date_to_seconds(uint32_t rec);
void rt_text_case(uint32_t text, int length, int upper, int strip_marks);
void rt_shut_down(int restart);
void plat_clipboard_set(const char *mac_text, int n);
int plat_clipboard_get(char **mac_text);
void plat_screenshot(const char *path);
int trap_is_registered(uint32_t op);
uint32_t trap_at_address(uint32_t address);
extern bool plat_headless;

int plat_win_create(uint32_t macw, int proc, int go_away, const char *title);
void plat_win_destroy(int id);
void plat_win_set_title(int id, const char *title);
/* Content in Mac global coordinates; pixels is the Mac address of width x height pixels at
 * depth (1/2/4/8/16/32) with the given color table for indexed depths. */
void plat_win_set_frame(int id, Rect content, uint32_t pixels, int width, int height, int depth, uint32_t ctab);
void plat_win_set_fullscreen(int id, int fullscreen);
void plat_present_fullscreen(uint32_t pixels, int width, int height, int depth, uint32_t ctab);
void plat_win_show(int id, int show, int activate);
void plat_win_activate(int id);
void plat_win_order(const int *front_to_back, int count, int host_raised_front);
void plat_win_enable(int id, int enable);
void plat_win_dirty(int id);
int plat_win_read_pixel(int id, int x, int y, uint32_t *rgb);
void plat_win_set_main(int id);
/* native resize started from the Mac grow box; returns 0 if the size did not change */
int plat_win_track_grow(int id, int *width, int *height);
void plat_menu_changed(void);
/* native popup menu at global top-left where; returns the item, 0 for none, -1 when headless */
int plat_popup_menu(uint32_t menu, Rect control, int cur);
void plat_use_touch_screen(int width, int height);
void plat_use_stage(int width, int height);
void plat_text_field(uint32_t win, const Rect *global_field);

void wm_host_moved(uint32_t w, int h, int v);
void wm_host_activated(uint32_t w);
uint32_t wm_find_by_title(const char *title);
uint32_t wm_screen_pixel(int h, int v);
uint32_t wm_screen_pixel_raw(int h, int v, uint32_t *raw);
void wm_note_draw(uint32_t port);
void wm_note_pixels_drawn(uint32_t base);
int wm_screen_written(void);

/* submenu is the menu a hierarchical item opens, 0 for an ordinary item. */
typedef struct { int enabled, separator, checked, key; uint32_t submenu; } MenuItemState;
int menu_bar_count(void);
uint32_t menu_bar_get(int index);
int16_t menu_get_id(uint32_t m);
void menu_get_title(uint32_t m, char *out, int max);
uint32_t menu_by_title(const char *title);
int menu_count_items(uint32_t m);
void menu_item_text(uint32_t m, int item, char *out, int max);
void menu_item_state(uint32_t m, int item, MenuItemState *out);

void script_load(const char *path);
void script_tick(void);
extern bool script_exit_when_done;

void traps_register_all(void);
void rt_init(bool headless, int scale, const char *script);
void os_register(void);
void mmtraps_register(void);
void rsrc_register(void);
void qd_register(void);
void text_register(void);
void wm_register(void);
void menu_register(void);
void event_register(void);
void dialog_register(void);
void ctl_register(void);
void te_register(void);
void te_text_box(uint32_t port, uint32_t text, int len, Rect box, int just);
void list_register(void);
void sound_register(void);
void file_register(void);
void sane_register(void);
void misc_register(void);
void extras_register(void);
void palette_register(void);

void ticks_update(void);
/* A NumVersion: major, minor and fix, stage, release. This is 3.0, final. */
#define SOUND_VERSION 0x03008000u
void sound_idle(void);
void sound_register_settings(void);
void sound_host_focus(bool focused);
uint8_t *file_contents(int16_t ref, uint32_t *size);

void tm_install(uint32_t task);
void tm_prime(uint32_t task, int32_t count);
void tm_remove(uint32_t task);
int16_t vbl_install(uint32_t task);
int16_t vbl_remove(uint32_t task);
int16_t nm_install(uint32_t request);
int16_t nm_remove(uint32_t request);
void rt_queue_io_completion(uint32_t pb);
void tasks_pump(void);
void tasks_register(void);
void t_InsTime(uint32_t op);
void t_PrimeTime(uint32_t op);
void t_RmvTime(uint32_t op);
void t_VInstall(uint32_t op);
void t_VRemove(uint32_t op);
#if RT_CPU_PPC
void ppc_custom_InsTime(void);
void ppc_custom_InsXTime(void);
void ppc_custom_PrimeTime(void);
void ppc_custom_RmvTime(void);
void ppc_custom_VInstall(void);
void ppc_custom_VRemove(void);
#endif

int16_t ppc_FSMakeFSSpec(int16_t vref, int32_t dirID, uint32_t pname, uint32_t spec);
int16_t ppc_FSpOpenDF(uint32_t spec, int perm, uint32_t refp);
int16_t ppc_FSpOpenRF(uint32_t spec, int perm, uint32_t refp);
int16_t ppc_FSpCreate(uint32_t spec, uint32_t creator, uint32_t ftype, int script);
int16_t ppc_FSpDirCreate(uint32_t spec, int script, uint32_t createdp);
int16_t ppc_FSpDelete(uint32_t spec);
int16_t ppc_FSpGetFInfo(uint32_t spec, uint32_t info);
int16_t ppc_FSpSetFInfo(uint32_t spec, uint32_t info);
int16_t ppc_FSpSetFLock(uint32_t spec);
int16_t ppc_FSpRstFLock(uint32_t spec);
int16_t ppc_FSpRename(uint32_t spec, uint32_t pnewname);
int16_t ppc_FSpCatMove(uint32_t src, uint32_t dst);
int16_t ppc_FSpOpenResFile(uint32_t spec, int perm);
int16_t ppc_FSpCreateResFile(uint32_t spec, uint32_t creator, uint32_t ftype, int script);
int16_t ppc_FSpExchangeFiles(uint32_t src, uint32_t dst);
int16_t ppc_HOpenDF(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp);
int16_t ppc_HOpenRF(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp);
int16_t ppc_HOpen(int16_t vref, int32_t dirID, uint32_t pname, int perm, uint32_t refp);
int16_t ppc_HCreate(int16_t vref, int32_t dirID, uint32_t pname, uint32_t creator, uint32_t ftype);
int16_t ppc_DirCreate(int16_t vref, int32_t parentDirID, uint32_t pname, uint32_t createdp);
int16_t ppc_HDelete(int16_t vref, int32_t dirID, uint32_t pname);
int16_t ppc_HGetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info);
int16_t ppc_HSetFInfo(int16_t vref, int32_t dirID, uint32_t pname, uint32_t info);
int16_t ppc_HSetFLock(int16_t vref, int32_t dirID, uint32_t pname);
int16_t ppc_HRstFLock(int16_t vref, int32_t dirID, uint32_t pname);
int16_t ppc_HRename(int16_t vref, int32_t dirID, uint32_t pold, uint32_t pnew);
int16_t ppc_CatMove(int16_t vref, int32_t dirID, uint32_t pold, int32_t newDirID, uint32_t pnew);
int16_t ppc_OpenWD(int16_t vref, int32_t dirID, int32_t procID, uint32_t wdrefp);
int16_t ppc_CloseWD(int16_t wdref);
int16_t ppc_GetWDInfo(int16_t wdref, uint32_t vrefp, uint32_t diridp, uint32_t procidp);
int16_t ppc_HGetVol(uint32_t namep, uint32_t vrefp, uint32_t diridp);
int16_t ppc_HSetVol(uint32_t namep, int16_t vref, int32_t dirID);
int16_t ppc_GetVol(uint32_t namep, uint32_t vrefp);
int16_t ppc_GetVInfo(int16_t drvNum, uint32_t namep, uint32_t vrefp, uint32_t freep);
int16_t ppc_SetVol(uint32_t namep, int16_t vref);
int16_t ppc_FlushVol(uint32_t namep, int16_t vref);
int16_t ppc_UnmountVol(uint32_t namep, int16_t vref);
int16_t ppc_Create(uint32_t pname, int16_t vref, uint32_t creator, uint32_t ftype);
int16_t ppc_Open(int16_t vref, uint32_t pname, uint32_t refp);
int16_t ppc_OpenRF(int16_t vref, uint32_t pname, uint32_t refp);
int16_t ppc_FSDelete(int16_t vref, uint32_t pname);
int16_t ppc_Rename(int16_t vref, uint32_t pold, uint32_t pnew);
int16_t ppc_GetFInfo(int16_t vref, uint32_t pname, uint32_t info);
int16_t ppc_SetFInfo(int16_t vref, uint32_t pname, uint32_t info);
int16_t ppc_SetFLock(int16_t vref, uint32_t pname);
int16_t ppc_RstFLock(int16_t vref, uint32_t pname);
int16_t ppc_FSRead(int16_t ref, uint32_t countp, uint32_t buf);
int16_t ppc_FSWrite(int16_t ref, uint32_t countp, uint32_t buf);
int16_t ppc_FSClose(int16_t ref);
int16_t ppc_GetEOF(int16_t ref, uint32_t eofp);
int16_t ppc_SetEOF(int16_t ref, int32_t size);
int16_t ppc_GetFPos(int16_t ref, uint32_t posp);
int16_t ppc_SetFPos(int16_t ref, int16_t mode, int32_t off);
int16_t ppc_GetVRefNum(int16_t ref, uint32_t vrefp);
int16_t ppc_FindFolder(int16_t vref, uint32_t folderType, int create, uint32_t outVRef, uint32_t outDirID);
void ppc_fill_std_reply(uint32_t reply, const char *path, int replacing);
int16_t dialog_find_item(uint32_t d, Point local);
int16_t dialog_set_default_item(uint32_t d, int16_t item);
int16_t dialog_set_cancel_item(uint32_t d, int16_t item);
int dialog_standard_filter(uint32_t d, uint32_t ev, uint32_t item_ptr);
