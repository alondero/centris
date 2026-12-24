/* Deterministic headless coverage of the File Manager and Resource Manager file forks, built and
 * run against the runtime for both 68k and PowerPC. The test uses a temporary host directory as
 * the Mac volume so every operation is local and repeatable. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

/* ---- generated program stubs --------------------------------------------------------- */
const FuncEntry rt_functions[] = {{0, NULL}};
const int rt_function_count = 0;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = 0;

/* An empty resource map. The end label follows it directly, as in a generated program. */
#define APP_FORK_SIZE 60
__asm__(".data\n.global rt_rsrc_fork\n.global rt_rsrc_fork_end\n"
        "rt_rsrc_fork:\n"
        ".byte 0,0,0,16, 0,0,0,16, 0,0,0,0, 0,0,0,30\n"
        ".byte 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0\n"
        ".byte 0,0,0,0, 0,0,0,0\n"
        ".byte 0,28, 0,30, 0xFF, 0xFF\n"
        ".fill 14, 1, 0xA5\n"
        "rt_rsrc_fork_end:\n.byte 0\n.text\n");

#if RT_CPU_PPC
const uint32_t rt_toc_base = 0;
const char *const rt_import_names[] = {
    "FSMakeFSSpec", "FSpOpenDF", "FSpOpenRF", "FSpCreate", "FSpDirCreate",
    "FSpDelete", "FSpGetFInfo", "FSpSetFInfo", "FSpSetFLock", "FSpRstFLock",
    "FSpRename", "FSpCatMove", "FSpCreateResFile", "FSpOpenResFile",
    "FSpExchangeFiles", "HOpen", "HOpenDF", "HOpenRF", "HCreate", "DirCreate",
    "HDelete", "HGetFInfo", "HSetFInfo", "HSetFLock", "HRstFLock", "HRename",
    "CatMove", "OpenWD", "CloseWD", "GetWDInfo", "HGetVol", "HSetVol", "GetVol",
    "SetVol", "FlushVol", "UnmountVol", "Create", "Open", "OpenRF", "FSDelete",
    "Rename", "GetFInfo", "SetFInfo", "SetFLock", "RstFLock", "GetEOF", "SetEOF",
    "GetFPos", "SetFPos", "GetVRefNum", "FSRead", "FSWrite", "FSClose",
};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
#else
const CodeModule rt_modules[] = {{0}};
const int rt_module_count = 0;
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;
#endif

const RtGame rt_game = {
    .name = "file test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .modern_controls = 0,
    .enhancements_menu = 0,
    .screen_depth = 8,
    .init = NULL,
};

/* ---- trap helpers -------------------------------------------------------------------- */
static uint32_t call_trap(uint32_t op, char ret, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    va_list ap;
    va_start(ap, sig);
    if (ret == 'L' || ret == 'V') PUSH32(0);
    else PUSH16(0);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else if (sig[i] == 'B') PUSH16(v ? 0x0100u : 0u);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    TRAP(op);
    uint32_t r = 0;
    if (ret == 'L') r = POP32();
    else if (ret == 'W') r = POP16();
    else if (ret == 'B') r = ((POP16() >> 8) & 1) ? 1u : 0u;
    cpu.a[7] = save;
    return r;
}

/* Call a parameter-block OS trap (A0 = pb, result in pb+16 and D0). */
static int16_t call_pb(uint32_t op, uint32_t pb, uint16_t d0) {
    uint32_t saved_a0 = cpu.a[0], saved_d0 = cpu.d[0];
    cpu.a[0] = pb;
    cpu.d[0] = d0;
    TRAP(op);
    cpu.a[0] = saved_a0;
    cpu.d[0] = saved_d0;
    return (int16_t)RD16(pb + 16);
}

static int16_t call_fs(uint16_t selector, uint32_t pb) {
    WR16(pb + 16, 0);
    return call_pb(0xA260, pb, selector);
}

static int16_t call_hl(uint16_t selector, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    PUSH16(0); /* OSErr return slot */
    va_list ap;
    va_start(ap, sig);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    cpu.d[0] = selector;
    TRAP(0xAA52);
    int16_t err = (int16_t)POP16();
    cpu.a[7] = save;
    return err;
}

/* Call a void HighLevelFSDispatch procedure (no Pascal return slot on the stack). */
static void call_hl_void(uint16_t selector, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    va_list ap;
    va_start(ap, sig);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    cpu.d[0] = selector;
    TRAP(0xAA52);
    cpu.a[7] = save;
}

static uint32_t pstr_at(uint32_t p, const char *s) {
    c_to_pstr(s, p);
    return p;
}

static uint32_t new_buf(int n) {
    uint32_t p = mm_new_ptr((uint32_t)n);
    memset(mem + p, 0, (size_t)n);
    return p;
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint32_t get32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int host_exists(const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return plat_fs_stat(path, NULL) == noErr;
}

static void host_read(const char *dir, const char *name, char *out, int max) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { out[0] = 0; return; }
    size_t n = fread(out, 1, (size_t)(max - 1), f);
    out[n] = 0;
    fclose(f);
}

static void make_spec_buf(uint32_t spec, int16_t vref, int32_t parID, const char *name) {
    WR16(spec, (uint16_t)vref);
    WR32(spec + 2, (uint32_t)parID);
    c_to_pstr(name, spec + 6);
}

/* ---- tests --------------------------------------------------------------------------- */
static void test_old_traps(const char *dir) {
    uint32_t pb = new_buf(128);
    uint32_t name = new_buf(64), name2 = new_buf(64), buf = new_buf(256);
    pstr_at(name, "DataFile");
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    put32(mem + pb + 32, FOURCC('T', 'E', 'X', 'T'));
    put32(mem + pb + 36, FOURCC('T', 'E', 'S', 'T'));
    CHECK_EQ(call_pb(0xA008, pb, 0), 0); /* Create */
    CHECK(host_exists(dir, "DataFile"));

    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    CHECK_EQ(call_pb(0xA000, pb, 0), 0); /* Open */
    int ref = (int16_t)RD16(pb + 24);
    CHECK(ref >= 10);

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 11);
    WR16(pb + 44, 1);
    WR32(pb + 46, 0);
    memcpy(mem + buf, "hello world", 11);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0); /* Write */
    CHECK_EQ(RD32(pb + 40), 11u);

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA018, pb, 0), 0); /* GetFPos */
    CHECK_EQ(RD32(pb + 46), 11u);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR16(pb + 44, 1);
    WR32(pb + 46, 6);
    CHECK_EQ(call_pb(0xA044, pb, 0), 0); /* SetFPos */
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 5);
    memset(mem + buf, 0, 16);
    CHECK_EQ(call_pb(0xA002, pb, 0), 0); /* Read */
    CHECK_EQ(RD32(pb + 40), 5u);
    CHECK(!memcmp(mem + buf, "world", 5));

    /* A read immediately followed by a write on the same reference (no intervening SetFPos)
     * must switch the host update stream to output mode. */
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 2);
    memcpy(mem + buf, "!!", 2);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0); /* Write */
    CHECK_EQ(RD32(pb + 40), 2u);

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0); /* GetEOF */
    CHECK_EQ(RD32(pb + 28), 13u);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR16(pb + 44, 1);
    WR32(pb + 46, 11);
    CHECK_EQ(call_pb(0xA044, pb, 0), 0); /* SetFPos */
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 2);
    memset(mem + buf, 0, 16);
    CHECK_EQ(call_pb(0xA002, pb, 0), 0); /* Read */
    CHECK_EQ(RD32(pb + 40), 2u);
    CHECK(!memcmp(mem + buf, "!!", 2));
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 28, 5);
    CHECK_EQ(call_pb(0xA012, pb, 0), 0); /* SetEOF */
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0);
    CHECK_EQ(RD32(pb + 28), 5u);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0); /* Close */

    /* A read followed immediately by a write is legal Mac File Manager use. The C stream
     * underneath needs an explicit positioning call when the direction changes. */
    char rwpath[1024];
    snprintf(rwpath, sizeof rwpath, "%s/ReadWrite", dir);
    FILE *rw = fopen(rwpath, "wb");
    CHECK(rw != NULL);
    if (rw) {
        fputs("abcdef", rw);
        fclose(rw);
    }
    pstr_at(name, "ReadWrite");
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    CHECK_EQ(call_pb(0xA000, pb, 0), 0);
    int rwref = (int16_t)RD16(pb + 24);
    CHECK(rwref >= 10);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)rwref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 2);
    memset(mem + buf, 0, 8);
    CHECK_EQ(call_pb(0xA002, pb, 0), 0);
    memcpy(mem + buf, "XY", 2);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)rwref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 2);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)rwref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);
    {
        char contents[32];
        host_read(dir, "ReadWrite", contents, sizeof contents);
        CHECK(!strcmp(contents, "abXYef"));
    }
    pstr_at(name, "DataFile");

    /* Metadata through the old FileParam trap. */
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA00C, pb, 0), 0); /* GetFileInfo */
    CHECK_EQ(RD32(pb + 32), FOURCC('T', 'E', 'X', 'T'));
    CHECK_EQ(RD32(pb + 36), FOURCC('T', 'E', 'S', 'T'));
    CHECK_EQ(RD32(pb + 54), 5u);
    CHECK_EQ(RD32(pb + 64), 0u);
    CHECK(RD32(pb + 72) != 0);

    /* Resource fork is independent of the data fork. */
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    CHECK_EQ(call_pb(0xA00A, pb, 0), 0); /* OpenRF */
    int rref = (int16_t)RD16(pb + 24);
    CHECK(rref >= 10);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)rref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 4);
    WR16(pb + 44, 1);
    WR32(pb + 46, 0);
    memcpy(mem + buf, "Rsrc", 4);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)rref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);
    char data[64];
    host_read(dir, "DataFile", data, sizeof data);
    CHECK(!strcmp(data, "hello"));
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA00C, pb, 0), 0);
    CHECK_EQ(RD32(pb + 54), 5u);
    CHECK_EQ(RD32(pb + 64), 4u);

    /* SetFileInfo changes Finder metadata. */
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    put32(mem + pb + 32, FOURCC('D', 'A', 'T', 'A'));
    put32(mem + pb + 36, FOURCC('N', 'E', 'W', 'C'));
    CHECK_EQ(call_pb(0xA00D, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA00C, pb, 0), 0);
    CHECK_EQ(RD32(pb + 32), FOURCC('D', 'A', 'T', 'A'));
    CHECK_EQ(RD32(pb + 36), FOURCC('N', 'E', 'W', 'C'));

    /* Rename updates the host name and resources stay attached. */
    pstr_at(name2, "Renamed");
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 28, name2);
    CHECK_EQ(call_pb(0xA00B, pb, 0), 0);
    CHECK(!host_exists(dir, "DataFile"));
    CHECK(host_exists(dir, "Renamed"));
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA00C, pb, 0), 0);
    CHECK_EQ(RD32(pb + 64), 4u);

    /* Locked files cannot be deleted. */
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA041, pb, 0), 0); /* SetFilLock */
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA009, pb, 0), fLckdErr);
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA042, pb, 0), 0); /* RstFilLock */
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA009, pb, 0), 0);
    CHECK(!host_exists(dir, "Renamed"));

    mm_dispose_ptr(pb); mm_dispose_ptr(name); mm_dispose_ptr(name2); mm_dispose_ptr(buf);
}

static void test_hfs_and_fsdispatch(const char *dir) {
    uint32_t pb = new_buf(256);
    uint32_t name = new_buf(64), name2 = new_buf(64), buf = new_buf(256);
    uint32_t spec = new_buf(128), spec2 = new_buf(128);
    uint32_t info = new_buf(32);

    /* A2xx HFS traps: HCreate/HOpen/HGetFInfo/HSetFInfo/HRename/HDelete. */
    pstr_at(name, "HFile");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0); /* HCreate */
    CHECK(host_exists(dir, "HFile"));

    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA200, pb, 0), 0); /* HOpen */
    int ref = (int16_t)RD16(pb + 24);
    CHECK(ref >= 10);
    memset(mem + pb, 0, 256);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 4);
    memcpy(mem + buf, "hfs!", 4);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0);
    memset(mem + pb, 0, 256);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);

    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA20C, pb, 0), 0); /* HGetFInfo */
    CHECK_EQ(RD32(pb + 54), 4u);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    put32(mem + pb + 32, FOURCC('H', 'F', 'S', '!'));
    put32(mem + pb + 36, FOURCC('C', 'R', 'E', 'A'));
    CHECK_EQ(call_pb(0xA20D, pb, 0), 0); /* HSetFInfo */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA20C, pb, 0), 0);
    CHECK_EQ(RD32(pb + 32), FOURCC('H', 'F', 'S', '!'));
    CHECK_EQ(RD32(pb + 36), FOURCC('C', 'R', 'E', 'A'));

    pstr_at(name2, "HFile2");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 28, name2);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA20B, pb, 0), 0); /* HRename */
    CHECK(!host_exists(dir, "HFile"));
    CHECK(host_exists(dir, "HFile2"));
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA209, pb, 0), 0); /* HDelete */
    CHECK(!host_exists(dir, "HFile2"));

    /* PBDirCreate and catalog/file lookups through FSDispatch. */
    pstr_at(name, "Sub");
    WR16(pb + 16, 0);
    for (int i = 0; i < 120; i++) WR8(pb + (uint32_t)i, 0);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_fs(0x06, pb), 0); /* PBDirCreate */
    uint32_t sub_id = RD32(pb + 48);
    CHECK(sub_id > 2);
    CHECK(host_exists(dir, "Sub"));

    /* Enhanced Standard File replies carry a volume reference and the selected file's
     * parent directory ID, so the embedded FSSpec opens files below the volume root. */
    char selected_path[1024];
    snprintf(selected_path, sizeof selected_path, "%s/Sub/ReplySelected", dir);
    FILE *sf = fopen(selected_path, "wb");
    CHECK(sf != NULL);
    if (sf) {
        fputs("reply", sf);
        fclose(sf);
    }
    uint32_t stdreply = new_buf(96);
    uint32_t stdrefp = new_buf(4);
    ppc_fill_std_reply(stdreply, selected_path, 0);
    CHECK_EQ(RD8(stdreply), 1);
    CHECK_EQ((int16_t)RD16(stdreply + 6), -1);
    CHECK_EQ(RD32(stdreply + 8), sub_id);
    memset(mem + spec, 0, 128);
    memcpy(mem + spec, mem + stdreply + 6, 70);
    CHECK_EQ(call_hl(0x0002, "LWL", spec, 3, stdrefp), 0);
    int16_t reply_ref = (int16_t)RD16(stdrefp);
    CHECK(reply_ref >= 10);
    if (reply_ref >= 10) ppc_FSClose(reply_ref);
    mm_dispose_ptr(stdreply);
    mm_dispose_ptr(stdrefp);

    pstr_at(name, "Nested");
    WR16(pb + 16, 0);
    for (int i = 0; i < 120; i++) WR8(pb + (uint32_t)i, 0);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 26, 0);
    WR32(pb + 48, sub_id);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0); /* HCreate in subdirectory */
    CHECK(host_exists(dir, "Sub/Nested"));

    pstr_at(name2, "PlainOpen");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA008, pb, 0), 0);
    CHECK(host_exists(dir, "PlainOpen"));

    WR16(pb + 16, 0);
    for (int i = 0; i < 120; i++) WR8(pb + (uint32_t)i, 0);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    WR32(pb + 48, 0xDEADBEEF);
    CHECK_EQ(call_pb(0xA060, pb, 0x1A), 0);
    ref = (int16_t)RD16(pb + 24);
    CHECK(ref >= 10);
    memset(mem + pb, 0, 256);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);

    /* PBHOpenDF selector 0x1A. */
    WR16(pb + 16, 0);
    for (int i = 0; i < 120; i++) WR8(pb + (uint32_t)i, 0);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    WR32(pb + 48, sub_id);
    CHECK_EQ(call_fs(0x1A, pb), 0);
    ref = (int16_t)RD16(pb + 24);
    CHECK(ref >= 10);

    /* PBGetFCBInfo selector 0x08. */
    uint32_t fcb = new_buf(128);
    uint32_t fcbname = new_buf(64);
    WR32(fcb + 18, fcbname);
    WR16(fcb + 24, (uint16_t)ref);
    CHECK_EQ(call_fs(0x08, fcb), 0);
    char nm[256];
    pstr_to_c(RD32(fcb + 18), nm, sizeof nm);
    CHECK(!strcmp(nm, "Nested"));
    CHECK_EQ(RD16(fcb + 30), 0u);
    CHECK_EQ(RD32(fcb + 58), sub_id);
    mm_dispose_ptr(fcb);
    mm_dispose_ptr(fcbname);
    memset(mem + pb, 0, 256);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0); /* Close */

    /* PBGetCatInfo selector 0x09 for a file and a directory. */
    uint32_t cat = new_buf(160), catname = new_buf(64);
    pstr_at(catname, "Nested");
    WR32(cat + 18, catname);
    WR16(cat + 22, (uint16_t)-1);
    WR16(cat + 28, 0);
    WR32(cat + 48, sub_id);
    CHECK_EQ(call_fs(0x09, cat), 0);
    CHECK_EQ(RD8(cat + 30) & 0x10, 0);
    CHECK_EQ(RD32(cat + 100), sub_id);
    uint32_t file_id = RD32(cat + 48);
    CHECK(file_id != 0);
    memset(mem + cat, 0, 160);
    WR32(cat + 18, catname);
    WR16(cat + 22, (uint16_t)-1);
    WR16(cat + 28, (uint16_t)-1);
    WR32(cat + 48, sub_id);
    CHECK_EQ(call_fs(0x09, cat), 0);
    CHECK_EQ(RD8(cat + 30) & 0x10, 0x10);
    CHECK_EQ(RD32(cat + 48), sub_id);
    CHECK_EQ(RD32(cat + 100), 2u);

    /* PBSetCatInfo updates Finder info and dates. */
    memset(mem + cat, 0, 160);
    WR32(cat + 18, name);
    WR16(cat + 22, (uint16_t)-1);
    WR16(cat + 28, 0);
    WR32(cat + 48, sub_id);
    put32(mem + cat + 32, FOURCC('C', 'A', 'T', '!'));
    put32(mem + cat + 36, FOURCC('M', 'E', 'T', 'A'));
    WR32(cat + 72, 123456789u);
    WR32(cat + 76, 123456790u);
    CHECK_EQ(call_fs(0x0A, cat), 0);
    memset(mem + cat, 0, 160);
    WR32(cat + 18, name);
    WR16(cat + 22, (uint16_t)-1);
    WR16(cat + 28, 0);
    WR32(cat + 48, sub_id);
    CHECK_EQ(call_fs(0x09, cat), 0);
    CHECK_EQ(RD32(cat + 32), FOURCC('C', 'A', 'T', '!'));
    CHECK_EQ(RD32(cat + 36), FOURCC('M', 'E', 'T', 'A'));
    CHECK_EQ(RD32(cat + 72), 123456789u);
    CHECK_EQ(RD32(cat + 76), 123456790u);
    CHECK_EQ(RD32(cat + 48), file_id);
    mm_dispose_ptr(cat);
    mm_dispose_ptr(catname);
    mm_dispose_ptr(buf);
    mm_dispose_ptr(spec);

    /* Working directories: PBOpenWD/PBGetWDInfo/PBCloseWD. */
    uint32_t wd = new_buf(64);
    WR16(wd + 22, (uint16_t)-1);
    WR16(wd + 26, 0);
    WR32(wd + 28, 0x1234);
    WR32(wd + 48, sub_id);
    CHECK_EQ(call_fs(0x01, wd), 0);
    int16_t wdref = (int16_t)RD16(wd + 22);
    CHECK(wdref <= -100);
    memset(mem + wd, 0, 64);
    WR16(wd + 22, (uint16_t)wdref);
    WR16(wd + 26, 0);
    CHECK_EQ(call_fs(0x07, wd), 0);
    CHECK_EQ((int16_t)RD16(wd + 32), -1);
    CHECK_EQ(RD32(wd + 48), sub_id);
    CHECK_EQ(RD32(wd + 28), 0x1234u);

    /* Files created relative to a working directory. */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    c_to_pstr("ViaWD", RD32(pb + 18));
    WR16(pb + 22, (uint16_t)wdref);
    WR32(pb + 48, 0);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0);
    CHECK(host_exists(dir, "Sub/ViaWD"));

    memset(mem + wd, 0, 64);
    WR16(wd + 22, (uint16_t)wdref);
    CHECK_EQ(call_fs(0x02, wd), 0);
    memset(mem + wd, 0, 64);
    WR16(wd + 22, (uint16_t)wdref);
    WR16(wd + 26, 0);
    CHECK_EQ(call_fs(0x07, wd), rfNumErr);
    mm_dispose_ptr(wd);

    /* PBMakeFSSpec uses ioMisc (offset 28) as the FSSpec pointer. */
    uint32_t pbspec = new_buf(128);
    pstr_at(name, "Nested");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 28, pbspec);
    WR32(pb + 48, sub_id);
    CHECK_EQ(call_fs(0x1B, pb), 0);
    CHECK_EQ((int16_t)RD16(pbspec), -1);
    CHECK_EQ(RD32(pbspec + 2), sub_id);
    pstr_to_c(pbspec + 6, nm, sizeof nm);
    CHECK(!strcmp(nm, "Nested"));
    mm_dispose_ptr(pbspec);

    /* HSetVol changes the default directory used by vref 0 / dirID 0. */
    memset(mem + pb, 0, 256);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, sub_id);
    CHECK_EQ(call_pb(0xA215, pb, 0), 0);
    pstr_at(name, "ViaDefault");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    WR32(pb + 48, 0);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0);
    CHECK(host_exists(dir, "Sub/ViaDefault"));
    memset(mem + pb, 0, 256);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA215, pb, 0), 0); /* restore root as default directory */

    /* HGetVInfo and old GetVolInfo expose the mounted volume. */
    uint32_t vname = new_buf(64);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, vname);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA207, pb, 0), 0);
    pstr_to_c(RD32(pb + 18), nm, sizeof nm);
    CHECK(!strcmp(nm, "Macintosh HD"));
    CHECK_EQ(RD16(pb + 22), (uint16_t)-1);
    CHECK_EQ(RD16(pb + 64), 0x4244u);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, vname);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA007, pb, 0), 0); /* old GetVolInfo */
    pstr_to_c(RD32(pb + 18), nm, sizeof nm);
    CHECK(!strcmp(nm, "Macintosh HD"));
    CHECK_EQ((int16_t)RD16(pb + 22), -1);

    /* Mount/unmount: unknown names fail, and a host directory can be mounted by name. */
    pstr_at(name, "Nope");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00F, pb, 0), nsvErr); /* MountVol unknown */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00E, pb, 0), nsvErr); /* UnmountVol unknown */

    pstr_at(name, "ExtraVol");
    char extra[1024];
    snprintf(extra, sizeof extra, "%s/ExtraVol", dir);
    CHECK_EQ(plat_fs_mkdir(extra), noErr);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00F, pb, 0), 0); /* MountVol ExtraVol */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA007, pb, 0), 0);
    int16_t extra_ref = (int16_t)RD16(pb + 22);
    CHECK(extra_ref < -1);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00E, pb, 0), 0); /* UnmountVol ExtraVol */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA007, pb, 0), nsvErr);

    /* Unmount and remount the default volume. */
    /* HCreateResFile adds a resource map to an existing data fork. */
    pstr_at(name, "ResExisting");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0); /* HCreate */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA200, pb, 0), 0);
    int rref0 = RD16(pb + 24);
    memset(mem + pb, 0, 256);
    WR16(pb + 24, (uint16_t)rref0);
    WR32(pb + 32, buf);
    WR32(pb + 36, 3);
    memcpy(mem + buf, "abc", 3);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0);
    memset(mem + pb, 0, 256);
    WR16(pb + 24, (uint16_t)rref0);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);
    WR16(0xA60, 0);
    call_trap(0xA81B, 'V', "WLL", (uint32_t)(int16_t)-1, 2, name); /* HCreateResFile */
    CHECK_EQ((int16_t)RD16(0xA60), 0);
    CHECK(host_exists(dir, ".ResExisting.rsrc"));
    WR16(0xA60, 0);
    call_trap(0xA81B, 'V', "WLL", (uint32_t)(int16_t)-1, 2, name); /* existing map -> dupFNErr */
    CHECK_EQ((int16_t)RD16(0xA60), dupFNErr);
    uint16_t rref1 = (uint16_t)call_trap(0xA997, 'W', "L", name); /* OpenResFile */
    CHECK(rref1 >= 2);
    if (rref1 >= 2) call_trap(0xA99A, 'V', "W", (uint32_t)rref1);

    /* HCreateResFile / HOpenResFile honour a non-root directory ID. */
    pstr_at(name, "SubRes");
    WR16(0xA60, 0);
    call_trap(0xA81B, 'V', "WLL", (uint32_t)(int16_t)-1, sub_id, name);
    CHECK_EQ((int16_t)RD16(0xA60), 0);
    CHECK(host_exists(dir, "Sub/SubRes"));
    CHECK(host_exists(dir, "Sub/.SubRes.rsrc"));
    uint16_t rref2 = (uint16_t)call_trap(0xA81A, 'W', "WLLW", (uint32_t)(int16_t)-1, sub_id, name, 3);
    CHECK(rref2 >= 2);
    if (rref2 >= 2) call_trap(0xA99A, 'V', "W", (uint32_t)rref2);

    pstr_at(name, "Macintosh HD");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA00E, pb, 0), 0);
    memset(mem + pb, 0, 256);
    CHECK_EQ(call_pb(0xA014, pb, 0), nsvErr); /* GetVol sees no mounted volume */
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00F, pb, 0), 0);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, vname);
    CHECK_EQ(call_pb(0xA014, pb, 0), 0);
    pstr_to_c(RD32(pb + 18), nm, sizeof nm);
    CHECK(!strcmp(nm, "Macintosh HD"));
    CHECK_EQ((int16_t)RD16(pb + 22), -1);

    (void)info; (void)spec2;
    mm_dispose_ptr(vname);
    mm_dispose_ptr(pb); mm_dispose_ptr(name); mm_dispose_ptr(name2); mm_dispose_ptr(buf); mm_dispose_ptr(info); mm_dispose_ptr(spec2);
}

static void test_highlevel_dispatch(const char *dir) {
    uint32_t spec = new_buf(128), spec2 = new_buf(128), info = new_buf(32), name = new_buf(64), name2 = new_buf(64);
    char nm[256];

    /* FSMakeFSSpec reports a missing target but still fills the record. */
    pstr_at(name, "Fancy");
    CHECK_EQ(call_hl(0x0001, "WLLL", (uint32_t)-1, 2, name, spec), fnfErr);
    CHECK_EQ((int16_t)RD16(spec), -1);
    CHECK_EQ(RD32(spec + 2), 2u);
    pstr_to_c(spec + 6, nm, sizeof nm);
    CHECK(!strcmp(nm, "Fancy"));
    /* PBMakeFSSpec also reports the missing target with a valid FSSpec. */
    {
        uint32_t pbs = new_buf(128), bs = new_buf(128), nmb = new_buf(64);
        pstr_at(nmb, "Fancy");
        WR32(pbs + 18, nmb);
        WR16(pbs + 22, (uint16_t)-1);
        WR32(pbs + 28, bs);
        WR32(pbs + 48, 2);
        CHECK_EQ(call_fs(0x1B, pbs), fnfErr);
        CHECK_EQ((int16_t)RD16(bs), -1);
        CHECK_EQ(RD32(bs + 2), 2u);
        pstr_to_c(bs + 6, nm, sizeof nm);
        CHECK(!strcmp(nm, "Fancy"));
        mm_dispose_ptr(pbs); mm_dispose_ptr(bs); mm_dispose_ptr(nmb);
    }

    CHECK_EQ(call_hl(0x0004, "LLLW", spec, FOURCC('T', 'E', 'S', 'T'), FOURCC('D', 'A', 'T', 'A'), 0), 0);
    CHECK(host_exists(dir, "Fancy"));

    uint32_t refp = new_buf(4);
    CHECK_EQ(call_hl(0x0002, "LWL", spec, 3, refp), 0); /* FSpOpenDF */
    int16_t refnum = (int16_t)RD16(refp);
    CHECK(refnum >= 10);

    uint32_t buf = new_buf(64);
    memcpy(mem + buf, "fancy data", 10);
    WR32(buf + 32, 10);
    CHECK_EQ(ppc_FSWrite(refnum, buf + 32, buf), 0);
    CHECK_EQ(ppc_FSClose(refnum), 0);

    CHECK_EQ(call_hl(0x0007, "LL", spec, info), 0); /* FSpGetFInfo */
    CHECK_EQ(get32(mem + info), FOURCC('D', 'A', 'T', 'A'));
    CHECK_EQ(get32(mem + info + 4), FOURCC('T', 'E', 'S', 'T'));
    put32(mem + info, FOURCC('N', 'E', 'W', 'T'));
    put32(mem + info + 4, FOURCC('C', 'R', 'E', 'A'));
    CHECK_EQ(call_hl(0x0008, "LL", spec, info), 0); /* FSpSetFInfo */
    CHECK_EQ(call_hl(0x0007, "LL", spec, info), 0);
    CHECK_EQ(get32(mem + info), FOURCC('N', 'E', 'W', 'T'));

    /* FSpOpenRF writes the resource fork without touching the data fork. */
    uint32_t rrefp = new_buf(4);
    CHECK_EQ(call_hl(0x0003, "LWL", spec, 3, rrefp), 0);
    int16_t rref = (int16_t)RD16(rrefp);
    CHECK(rref >= 10);
    uint32_t rbuf = new_buf(64);
    memcpy(mem + rbuf, "RID!", 4);
    uint32_t rcount = new_buf(4);
    WR32(rcount, 4);
    CHECK_EQ(ppc_FSWrite(rref, rcount, rbuf), 0);
    CHECK_EQ(ppc_FSClose(rref), 0);
    char data[64];
    host_read(dir, "Fancy", data, sizeof data);
    CHECK(!strcmp(data, "fancy data"));
    CHECK_EQ(call_hl(0x0007, "LL", spec, info), 0);
    CHECK_EQ(get32(mem + info), FOURCC('N', 'E', 'W', 'T'));
    uint32_t cat = new_buf(160);
    WR32(cat + 18, name);
    WR16(cat + 22, (uint16_t)-1);
    WR32(cat + 48, 2);
    CHECK_EQ(call_fs(0x09, cat), 0);
    CHECK_EQ(RD32(cat + 64), 4u);
    mm_dispose_ptr(cat);

    /* FSpRename. */
    pstr_at(name2, "Fancy2");
    CHECK_EQ(call_hl(0x000B, "LL", spec, name2), 0);
    CHECK(!host_exists(dir, "Fancy"));
    CHECK(host_exists(dir, "Fancy2"));

    /* FSpDirCreate and FSpCatMove. */
    uint32_t spec_dir = new_buf(128);
    pstr_at(name, "Folder");
    CHECK_EQ(call_hl(0x0001, "WLLL", (uint32_t)-1, 2, name, spec_dir), fnfErr);
    uint32_t createdp = new_buf(4);
    CHECK_EQ(call_hl(0x0005, "LWL", spec_dir, 0, createdp), 0);
    CHECK(host_exists(dir, "Folder"));
    uint32_t dir_id = RD32(createdp);
    CHECK(dir_id > 2);

    /* FSpCatMove moves a file into the destination directory, keeping its own name. */
    make_spec_buf(spec, -1, 2, "Fancy2");
    make_spec_buf(spec2, -1, 2, "Folder");
    CHECK_EQ(call_hl(0x000C, "LL", spec, spec2), 0);
    CHECK(host_exists(dir, "Folder/Fancy2"));
    CHECK(!host_exists(dir, "Fancy2"));
    make_spec_buf(spec2, -1, 2, "Fancy2");
    CHECK_EQ(call_hl(0x000C, "LL", spec, spec2), fnfErr); /* destination must be a directory */

    /* FSpSetFLock / FSpRstFLock / FSpDelete. */
    make_spec_buf(spec, -1, (int32_t)dir_id, "Fancy2");
    CHECK_EQ(call_hl(0x0009, "L", spec), 0);
    CHECK_EQ(call_hl(0x0006, "L", spec), fLckdErr);
    CHECK_EQ(call_hl(0x000A, "L", spec), 0);
    CHECK_EQ(call_hl(0x0006, "L", spec), 0);
    CHECK(!host_exists(dir, "Folder/Fancy2"));

    /* FSpOpenDF/FSpOpenRF resolve FSSpec parID, not just vRefNum. */
    make_spec_buf(spec, -1, 2, "Same");
    make_spec_buf(spec2, -1, (int32_t)dir_id, "Same");
    CHECK_EQ(call_hl(0x0004, "LLLW", spec, 0, 0, 0), 0);
    CHECK_EQ(call_hl(0x0004, "LLLW", spec2, 0, 0, 0), 0);
    CHECK_EQ(call_hl(0x0002, "LWL", spec2, 3, refp), 0);
    int16_t same_ref = (int16_t)RD16(refp);
    CHECK(same_ref >= 10);
    WR32(buf + 32, 3);
    memcpy(mem + buf, "sub", 3);
    CHECK_EQ(ppc_FSWrite(same_ref, buf + 32, buf), 0);
    ppc_FSClose(same_ref);
    CHECK_EQ(call_hl(0x0003, "LWL", spec2, 3, rrefp), 0);
    int16_t same_rref = (int16_t)RD16(rrefp);
    CHECK(same_rref >= 10);
    WR32(rcount, 2);
    memcpy(mem + rbuf, "RR", 2);
    CHECK_EQ(ppc_FSWrite(same_rref, rcount, rbuf), 0);
    ppc_FSClose(same_rref);
    host_read(dir, "Folder/Same", data, sizeof data);
    CHECK(!strcmp(data, "sub"));
    CHECK(host_exists(dir, "Folder/.Same.rsrc"));
    host_read(dir, "Same", data, sizeof data);
    CHECK(!strcmp(data, ""));
    CHECK(!host_exists(dir, ".Same.rsrc"));
    CHECK_EQ(call_hl(0x0006, "L", spec), 0);
    CHECK_EQ(call_hl(0x0006, "L", spec2), 0);

    /* FSpCreateResFile is a void 68k procedure that reports errors through ResError. */
    make_spec_buf(spec, -1, 2, "ResFile");
    WR16(0xA60, 0);
    uint32_t stack_sentinel_addr = cpu.a[7];
    WR16(stack_sentinel_addr, 0xABCD);
    call_hl_void(0x000E, "LLLW", spec, FOURCC('T', 'E', 'S', 'T'), FOURCC('R', 'S', 'R', 'C'), 0);
    CHECK_EQ((int16_t)RD16(0xA60), 0);
    CHECK_EQ(RD16(stack_sentinel_addr), 0xABCDu);
    CHECK(host_exists(dir, "ResFile"));
    WR16(0xA60, 0);
    call_hl_void(0x000E, "LLLW", spec, FOURCC('T', 'E', 'S', 'T'), FOURCC('R', 'S', 'R', 'C'), 0);
    CHECK_EQ((int16_t)RD16(0xA60), dupFNErr);
    int16_t rref2 = call_hl(0x000D, "LW", spec, 3);
    CHECK(rref2 >= 2);

    uint32_t h = mm_new_handle(4);
    memcpy(mem + RD32(h), "ABAC", 4);
    uint32_t nmstr = new_buf(32);
    c_to_pstr("pair", nmstr);
    call_trap(0xA9AB, 'V', "LLWL", h, FOURCC('T', 'E', 'S', 'T'), 128, nmstr); /* AddResource */
    call_trap(0xA9A9, 'V', "LWL", h, 128, nmstr); /* SetResInfo */
    call_trap(0xA9AA, 'V', "L", h);              /* ChangedResource */
    call_trap(0xA9B0, 'V', "L", h);              /* WriteResource */
    call_trap(0xA99A, 'V', "W", (uint32_t)(uint16_t)rref2); /* CloseResFile */
    uint32_t rname = new_buf(64);
    pstr_at(rname, "ResFile");
    uint16_t rr = (uint16_t)call_trap(0xA997, 'W', "L", rname); /* OpenResFile */
    CHECK(rr >= 2);
    int16_t rref3 = call_hl(0x000D, "LW", spec, 3);
    CHECK(rref3 >= 2);
    uint32_t got = call_trap(0xA9A0, 'L', "LW", FOURCC('T', 'E', 'S', 'T'), 128); /* GetResource */
    CHECK(got != 0);
    if (got) {
        CHECK_EQ(mm_handle_size(got), 4u);
        CHECK(!memcmp(mem + RD32(got), "ABAC", 4));
    }
    uint32_t gname = call_trap(0xA9A1, 'L', "LL", FOURCC('T', 'E', 'S', 'T'), nmstr); /* GetNamedResource */
    CHECK(gname != 0);
    call_trap(0xA99A, 'V', "W", (uint32_t)(uint16_t)rref3);
    call_trap(0xA99A, 'V', "W", (uint32_t)rr);

    /* FSpExchangeFiles swaps data forks. */
    pstr_at(name, "One"); pstr_at(name2, "Two");
    make_spec_buf(spec, -1, 2, "One");
    make_spec_buf(spec2, -1, 2, "Two");
    CHECK_EQ(call_hl(0x0004, "LLLW", spec, 0x11223344u, 0x55667788u, 0), 0);
    CHECK_EQ(call_hl(0x0004, "LLLW", spec2, 0x11223344u, 0x55667788u, 0), 0);
    uint32_t rp = new_buf(4);
    CHECK_EQ(call_hl(0x0002, "LWL", spec, 3, rp), 0);
    uint32_t one_ref = RD16(rp);
    uint32_t cnt = new_buf(4), wb = new_buf(32);
    WR32(cnt, 3); memcpy(mem + wb, "ONE", 3);
    CHECK_EQ(ppc_FSWrite((int16_t)one_ref, cnt, wb), 0);
    ppc_FSClose((int16_t)one_ref);
    CHECK_EQ(call_hl(0x0002, "LWL", spec2, 3, rp), 0);
    uint32_t two_ref = RD16(rp);
    WR32(cnt, 3); memcpy(mem + wb, "TWO", 3);
    CHECK_EQ(ppc_FSWrite((int16_t)two_ref, cnt, wb), 0);
    ppc_FSClose((int16_t)two_ref);
    CHECK_EQ(call_hl(0x000F, "LL", spec, spec2), 0);
    host_read(dir, "One", data, sizeof data); CHECK(!strcmp(data, "TWO"));
    host_read(dir, "Two", data, sizeof data); CHECK(!strcmp(data, "ONE"));

    mm_dispose_ptr(spec); mm_dispose_ptr(spec2); mm_dispose_ptr(info); mm_dispose_ptr(name); mm_dispose_ptr(name2);
    mm_dispose_ptr(refp); mm_dispose_ptr(buf); mm_dispose_ptr(rrefp); mm_dispose_ptr(rbuf); mm_dispose_ptr(rcount);
    mm_dispose_ptr(spec_dir); mm_dispose_ptr(createdp); mm_dispose_ptr(nmstr); mm_dispose_ptr(rname);
    mm_dispose_ptr(got); mm_dispose_ptr(gname); mm_dispose_ptr(rp); mm_dispose_ptr(cnt); mm_dispose_ptr(wb);
}

#if RT_CPU_PPC
extern void ppc_custom_GetDateTime(void);

static int import_index(const char *name) {
    for (int i = 0; i < rt_import_count; i++)
        if (!strcmp(rt_import_names[i], name)) return i;
    return -1;
}

static uint32_t call_import(const char *name, int nargs, ...) {
    int i = import_index(name);
    CHECK(i >= 0);
    if (i < 0) return 0;
    va_list ap;
    va_start(ap, nargs);
    for (int a = 0; a < nargs; a++) ppc.r[3 + a] = va_arg(ap, uint32_t);
    va_end(ap);
    ppc_call_import((unsigned)i);
    return ppc.r[3];
}

static void test_ppc_imports(const char *dir) {
    uint32_t spec = new_buf(128), name = new_buf(64), refp = new_buf(4);
    pstr_at(name, "PpcFile");
    uint32_t args[4] = {(uint32_t)-1, 2, name, spec};
    /* call through a small guest stack frame for 4 args */
    ppc.r[3] = (uint32_t)(int16_t)-1;
    ppc.r[4] = 2;
    ppc.r[5] = name;
    ppc.r[6] = spec;
    int idx = import_index("FSMakeFSSpec");
    CHECK(idx >= 0);
    ppc_call_import((unsigned)idx);
    CHECK_EQ((int32_t)ppc.r[3], fnfErr);
    (void)args;

    ppc.r[3] = spec; ppc.r[4] = FOURCC('T', 'E', 'S', 'T'); ppc.r[5] = FOURCC('D', 'A', 'T', 'A'); ppc.r[6] = 0;
    ppc_call_import((unsigned)import_index("FSpCreate"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    CHECK(host_exists(dir, "PpcFile"));

    ppc.r[3] = spec; ppc.r[4] = 3; ppc.r[5] = refp;
    ppc_call_import((unsigned)import_index("FSpOpenDF"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    int16_t ref = (int16_t)RD16(refp);
    CHECK(ref >= 10);
    /* Volume wrappers reuse shared helpers instead of growing the SYS arena. */
    uint32_t vrefp = new_buf(2);
    for (int i = 0; i < 10000; i++) {
        ppc.r[3] = 0;
        ppc.r[4] = vrefp;
        ppc_call_import((unsigned)import_index("GetVol"));
        if ((int32_t)ppc.r[3] != 0) { CHECK_EQ((int32_t)ppc.r[3], 0); break; }
    }
    CHECK_EQ((int16_t)RD16(vrefp), -1);
    mm_dispose_ptr(vrefp);
    uint32_t cnt = new_buf(4), wb = new_buf(32);
    WR32(cnt, 4); memcpy(mem + wb, "abcd", 4);
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = cnt; ppc.r[5] = wb;
    ppc_call_import((unsigned)import_index("FSWrite"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    uint32_t posp = new_buf(4);
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = posp;
    ppc_call_import((unsigned)import_index("GetFPos"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    CHECK_EQ(RD32(posp), 4u);
    /* FSRead immediately followed by FSWrite at the resulting position. */
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = 1; ppc.r[5] = 0;
    ppc_call_import((unsigned)import_index("SetFPos"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    WR32(cnt, 2);
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = cnt; ppc.r[5] = wb;
    ppc_call_import((unsigned)import_index("FSRead"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    CHECK_EQ(RD32(cnt), 2u);
    CHECK(!memcmp(mem + wb, "ab", 2));
    WR32(cnt, 2); memcpy(mem + wb, "XY", 2);
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = cnt; ppc.r[5] = wb;
    ppc_call_import((unsigned)import_index("FSWrite"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    CHECK_EQ(RD32(cnt), 2u);
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = 1; ppc.r[5] = 2;
    ppc_call_import((unsigned)import_index("SetFPos"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    ppc.r[3] = (uint32_t)(int16_t)ref; ppc.r[4] = posp;
    ppc_call_import((unsigned)import_index("GetFPos"));
    CHECK_EQ(RD32(posp), 2u);
    ppc.r[3] = (uint32_t)(int16_t)ref;
    ppc_call_import((unsigned)import_index("FSClose"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    {
        char pdata[16];
        host_read(dir, "PpcFile", pdata, sizeof pdata);
        CHECK(!strcmp(pdata, "abXY"));
    }

    /* GetDateTime follows the headless virtual clock instead of the host wall clock. */
    uint32_t dtbuf = new_buf(4);
    ppc.r[3] = dtbuf;
    ppc_custom_GetDateTime();
    CHECK_EQ(RD32(dtbuf), rt_mactime());
    mm_dispose_ptr(dtbuf);

    /* old-style OpenRF/Rename/GetFInfo imports */
    pstr_at(name, "PpcFile");
    uint32_t oldname = new_buf(64), newname = new_buf(64);
    pstr_at(oldname, "PpcFile");
    pstr_at(newname, "PpcRenamed");
    ppc.r[3] = oldname; ppc.r[4] = (uint32_t)(int16_t)-1; ppc.r[5] = refp;
    ppc_call_import((unsigned)import_index("OpenRF"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    int16_t rref = (int16_t)RD16(refp);
    CHECK(rref >= 10);
    ppc.r[3] = (uint32_t)(int16_t)rref;
    ppc_call_import((unsigned)import_index("FSClose"));
    ppc.r[3] = oldname; ppc.r[4] = (uint32_t)(int16_t)-1; ppc.r[5] = newname;
    ppc_call_import((unsigned)import_index("Rename"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    CHECK(host_exists(dir, "PpcRenamed"));

    /* HOpen/HGetFInfo/HDelete high-level imports */
    ppc.r[3] = name; /* PpcFile does not exist now; use new name */
    ppc.r[3] = (uint32_t)(int16_t)-1; ppc.r[4] = 2; ppc.r[5] = newname;
    ppc.r[6] = 3; ppc.r[7] = refp;
    ppc_call_import((unsigned)import_index("HOpen"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    ppc.r[3] = (uint32_t)(int16_t)RD16(refp);
    ppc_call_import((unsigned)import_index("FSClose"));
    uint32_t hinfo = new_buf(32);
    ppc.r[3] = (uint32_t)(int16_t)-1; ppc.r[4] = 2; ppc.r[5] = newname; ppc.r[6] = hinfo;
    ppc_call_import((unsigned)import_index("HGetFInfo"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    ppc.r[3] = (uint32_t)(int16_t)-1; ppc.r[4] = 2; ppc.r[5] = newname;
    ppc_call_import((unsigned)import_index("HDelete"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    CHECK(!host_exists(dir, "PpcRenamed"));

    /* A StandardFileReply for a file in a subdirectory carries that subdirectory's ID, so
     * FSpOpenDF on the returned FSSpec resolves the nested file instead of the volume root. */
    char sub[1024], nested[1024];
    snprintf(sub, sizeof sub, "%s/SubDir", dir);
    CHECK_EQ(plat_fs_mkdir(sub), 0);
    snprintf(nested, sizeof nested, "%s/SubDir/Inner", dir);
    FILE *nf = fopen(nested, "wb");
    CHECK(nf != NULL);
    if (nf) { fwrite("inner", 1, 5, nf); fclose(nf); }
    uint32_t reply = new_buf(128), nrefp = new_buf(4);
    ppc_fill_std_reply(reply, nested, 0);
    CHECK(RD32(reply + 8) > 2u);
    ppc.r[3] = reply + 6; ppc.r[4] = 1; ppc.r[5] = nrefp;
    ppc_call_import((unsigned)import_index("FSpOpenDF"));
    CHECK_EQ((int32_t)ppc.r[3], 0);
    if ((int32_t)ppc.r[3] == 0) {
        ppc.r[3] = (uint32_t)(int16_t)RD16(nrefp);
        ppc_call_import((unsigned)import_index("FSClose"));
        CHECK_EQ((int32_t)ppc.r[3], 0);
    }
    mm_dispose_ptr(reply); mm_dispose_ptr(nrefp);

    /* A file at the root of a secondary mounted volume keeps directory ID 2. */
    char other[1024], otherfile[1024];
    snprintf(other, sizeof other, "%s/OtherVol", dir);
    CHECK_EQ(plat_fs_mkdir(other), 0);
    snprintf(otherfile, sizeof otherfile, "%s/OtherVol/AtRoot", dir);
    FILE *of = fopen(otherfile, "wb");
    CHECK(of != NULL);
    if (of) { fwrite("root", 1, 4, of); fclose(of); }
    int16_t other_vref = 0;
    CHECK_EQ(file_add_volume("OtherVol", other, &other_vref), 0);
    CHECK(other_vref < -1);
    uint32_t reply2 = new_buf(128);
    ppc_fill_std_reply(reply2, otherfile, 0);
    CHECK_EQ((int16_t)RD16(reply2 + 6), other_vref);
    CHECK_EQ(RD32(reply2 + 8), 2u);
    mm_dispose_ptr(reply2);
    (void)call_import;
    mm_dispose_ptr(spec); mm_dispose_ptr(name); mm_dispose_ptr(refp);
    mm_dispose_ptr(oldname); mm_dispose_ptr(newname); mm_dispose_ptr(cnt); mm_dispose_ptr(wb);
    mm_dispose_ptr(posp); mm_dispose_ptr(hinfo);
}
#endif

static void test_headless_clock(void) {
    uint32_t t0 = rt_mactime();
    CHECK_EQ(t0, 2082844800u + plat_ticks() / 60);
    plat_sleep_ms(1000);
    CHECK(rt_mactime() >= t0 + 1u);
}

static void test_bit9_non_hfs_os_trap_fallback(void) {
    /* 0xA31E is NewPtrClear: bit 9 is an OS-trap modifier, not an HFS File Manager trap. */
    CHECK(trap_is_registered(0xA31E));
    uint32_t saved_a0 = A(0), saved_d0 = D(0);
    D(0) = 32;
    TRAP(0xA31E);
    uint32_t p = A(0);
    CHECK(p != 0);
    A(0) = saved_a0;
    D(0) = saved_d0;
}

/* A suggested name may hold "/", which is no folder on a Mac. */
static void test_save_dialog_name(void) {
    uint32_t reply = mm_new_ptr(96), name = mm_new_ptr(32), pb = mm_new_ptr(128);
    c_to_pstr("Game/3940 BC", name);
    call_trap(0xA9EA, 'V', "LLLLLW", 0, 0, name, 0, reply, 1); /* SFPutFile */
    CHECK_EQ(RD8(reply), 1);
    CHECK_EQ((int16_t)RD16(reply + 6), -1);
    char got[256];
    pstr_to_c(reply + 10, got, sizeof got);
    CHECK(!strcmp(got, "Game_3940 BC"));

    memset(mem + pb, 0, 128);
    WR32(pb + 18, reply + 10);
    WR16(pb + 22, RD16(reply + 6));
    A(0) = pb;
    TRAP(0xA008);                                              /* Create */
    CHECK_EQ(D(0) & 0xFFFF, 0);

    call_trap(0xA9EA, 'V', "LLLW", 0, name, reply, 5);         /* StandardPutFile */
    CHECK_EQ(RD8(reply), 1);
    CHECK_EQ(RD8(reply + 1), 1);                               /* sfReplacing */
    CHECK_EQ(RD32(reply + 8), 2);
    WR32(pb + 18, reply + 12);
    A(0) = pb;
    TRAP(0xA009);                                              /* Delete */
    CHECK_EQ(D(0) & 0xFFFF, 0);
}

/* A program can measure and read its own file through the reference number in CurApRefNum. */
static void test_application_file(void) {
    uint32_t pb = mm_new_ptr(128), buf = mm_new_ptr(32);
    uint16_t ref = RD16(0x900);
    WR16(pb + 24, ref);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0); /* GetEOF */
    CHECK_EQ(RD32(pb + 28), APP_FORK_SIZE);

    WR32(pb + 32, buf);
    WR32(pb + 36, 16);
    WR16(pb + 44, 2);                    /* from the end */
    WR32(pb + 46, (uint32_t)-4);
    CHECK_EQ((int16_t)call_pb(0xA002, pb, 0), -39); /* Read: the last four bytes, then eofErr */
    CHECK_EQ(RD32(pb + 40), 4);
    CHECK_EQ(RD32(buf), 0xA5A5A5A5u);
    CHECK_EQ(RD32(pb + 46), APP_FORK_SIZE);

    CHECK_EQ((int16_t)call_pb(0xA003, pb, 0), -61); /* Write: read-only */
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);            /* Close leaves it usable */
    CHECK_EQ(call_pb(0xA011, pb, 0), 0);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "file tests: need a temporary directory\n");
        return 2;
    }
    rt_init(true, 1, NULL);
    plat_set_data_dir(argv[1]);
    test_headless_clock();
    test_bit9_non_hfs_os_trap_fallback();
    test_application_file();
    test_old_traps(argv[1]);
    test_save_dialog_name();
    test_hfs_and_fsdispatch(argv[1]);
    test_highlevel_dispatch(argv[1]);
#if RT_CPU_PPC
    test_ppc_imports(argv[1]);
#endif
    if (failures)
        fprintf(stderr, "file tests: %d failure(s)\n", failures);
    else
        printf("file tests: ok\n");
    return failures ? 1 : 0;
}
