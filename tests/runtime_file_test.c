#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "runtime.h"
#if RT_WINDOWS
#include <windows.h>
#include <io.h>
#else
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

const FuncEntry rt_functions[] = {{0, NULL}};
const int rt_function_count = 0;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = 0;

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
    "PBWriteSync", "PBFlushFileSync", "PBFlushVolSync", "PBCloseSync",
};
const int rt_import_count = (int)(sizeof rt_import_names / sizeof rt_import_names[0]);
const CodeFragment rt_fragment = {0};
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

static void test_old_traps(const char *dir) {
    uint32_t pb = new_buf(128);
    uint32_t name = new_buf(64), name2 = new_buf(64), buf = new_buf(256);
    pstr_at(name, "DataFile");
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    put32(mem + pb + 32, FOURCC('T', 'E', 'X', 'T'));
    put32(mem + pb + 36, FOURCC('T', 'E', 'S', 'T'));
    CHECK_EQ(call_pb(0xA008, pb, 0), 0);
    CHECK(host_exists(dir, "DataFile"));

    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    CHECK_EQ(call_pb(0xA000, pb, 0), 0);
    int ref = (int16_t)RD16(pb + 24);
    CHECK(ref >= 10);

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 11);
    WR16(pb + 44, 1);
    WR32(pb + 46, 0);
    memcpy(mem + buf, "hello world", 11);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0);
    CHECK_EQ(RD32(pb + 40), 11u);

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA018, pb, 0), 0);
    CHECK_EQ(RD32(pb + 46), 11u);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR16(pb + 44, 1);
    WR32(pb + 46, 6);
    CHECK_EQ(call_pb(0xA044, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 5);
    memset(mem + buf, 0, 16);
    CHECK_EQ(call_pb(0xA002, pb, 0), 0);
    CHECK_EQ(RD32(pb + 40), 5u);
    CHECK(!memcmp(mem + buf, "world", 5));

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 2);
    memcpy(mem + buf, "!!", 2);
    CHECK_EQ(call_pb(0xA003, pb, 0), 0);
    CHECK_EQ(RD32(pb + 40), 2u);

    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0);
    CHECK_EQ(RD32(pb + 28), 13u);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR16(pb + 44, 1);
    WR32(pb + 46, 11);
    CHECK_EQ(call_pb(0xA044, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, buf);
    WR32(pb + 36, 2);
    memset(mem + buf, 0, 16);
    CHECK_EQ(call_pb(0xA002, pb, 0), 0);
    CHECK_EQ(RD32(pb + 40), 2u);
    CHECK(!memcmp(mem + buf, "!!", 2));
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 28, 5);
    CHECK_EQ(call_pb(0xA012, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0);
    CHECK_EQ(RD32(pb + 28), 5u);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);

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

    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA00C, pb, 0), 0);
    CHECK_EQ(RD32(pb + 32), FOURCC('T', 'E', 'X', 'T'));
    CHECK_EQ(RD32(pb + 36), FOURCC('T', 'E', 'S', 'T'));
    CHECK_EQ(RD32(pb + 54), 5u);
    CHECK_EQ(RD32(pb + 64), 0u);
    CHECK(RD32(pb + 72) != 0);

    memset(mem + pb, 0, 128);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    CHECK_EQ(call_pb(0xA00A, pb, 0), 0);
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

    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA041, pb, 0), 0);
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA009, pb, 0), fLckdErr);
    memset(mem + pb, 0, 128);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(0xA042, pb, 0), 0);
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

    pstr_at(name, "HFile");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0);
    CHECK(host_exists(dir, "HFile"));

    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA200, pb, 0), 0);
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
    CHECK_EQ(call_pb(0xA20C, pb, 0), 0);
    CHECK_EQ(RD32(pb + 54), 4u);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    put32(mem + pb + 32, FOURCC('H', 'F', 'S', '!'));
    put32(mem + pb + 36, FOURCC('C', 'R', 'E', 'A'));
    CHECK_EQ(call_pb(0xA20D, pb, 0), 0);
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
    CHECK_EQ(call_pb(0xA20B, pb, 0), 0);
    CHECK(!host_exists(dir, "HFile"));
    CHECK(host_exists(dir, "HFile2"));
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name2);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA209, pb, 0), 0);
    CHECK(!host_exists(dir, "HFile2"));

    pstr_at(name, "Sub");
    WR16(pb + 16, 0);
    for (int i = 0; i < 120; i++) WR8(pb + (uint32_t)i, 0);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_fs(0x06, pb), 0);
    uint32_t sub_id = RD32(pb + 48);
    CHECK(sub_id > 2);
    CHECK(host_exists(dir, "Sub"));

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
    CHECK_EQ(call_pb(0xA208, pb, 0), 0);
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

    WR16(pb + 16, 0);
    for (int i = 0; i < 120; i++) WR8(pb + (uint32_t)i, 0);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(pb + 27, 3);
    WR32(pb + 48, sub_id);
    CHECK_EQ(call_fs(0x1A, pb), 0);
    ref = (int16_t)RD16(pb + 24);
    CHECK(ref >= 10);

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
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);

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
    CHECK_EQ(call_pb(0xA215, pb, 0), 0);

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
    CHECK_EQ(call_pb(0xA007, pb, 0), 0);
    pstr_to_c(RD32(pb + 18), nm, sizeof nm);
    CHECK(!strcmp(nm, "Macintosh HD"));
    CHECK_EQ((int16_t)RD16(pb + 22), -1);

    pstr_at(name, "Nope");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00F, pb, 0), nsvErr);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00E, pb, 0), nsvErr);

    pstr_at(name, "ExtraVol");
    char extra[1024];
    snprintf(extra, sizeof extra, "%s/ExtraVol", dir);
    CHECK_EQ(plat_fs_mkdir(extra), noErr);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00F, pb, 0), 0);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA007, pb, 0), 0);
    int16_t extra_ref = (int16_t)RD16(pb + 22);
    CHECK(extra_ref < -1);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA00E, pb, 0), 0);
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, 0);
    CHECK_EQ(call_pb(0xA007, pb, 0), nsvErr);

    pstr_at(name, "ResExisting");
    memset(mem + pb, 0, 256);
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA208, pb, 0), 0);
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
    call_trap(0xA81B, 'V', "WLL", (uint32_t)(int16_t)-1, 2, name);
    CHECK_EQ((int16_t)RD16(0xA60), 0);
    CHECK(host_exists(dir, ".ResExisting.rsrc"));
    WR16(0xA60, 0);
    call_trap(0xA81B, 'V', "WLL", (uint32_t)(int16_t)-1, 2, name);
    CHECK_EQ((int16_t)RD16(0xA60), dupFNErr);
    uint16_t rref1 = (uint16_t)call_trap(0xA997, 'W', "L", name);
    CHECK(rref1 >= 2);
    if (rref1 >= 2) call_trap(0xA99A, 'V', "W", (uint32_t)rref1);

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
    CHECK_EQ(call_pb(0xA014, pb, 0), nsvErr);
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

enum {
    openDenySelector = 0x38,
    openRFDenySelector = 0x39,
    askRead = 0x01,
    askWrite = 0x02,
    denyRead = 0x10,
    denyWrite = 0x20,
    curPermission = 0,
    readPermission = 1,
    exclusivePermission = 3,
};

static int16_t open_shared_file(uint32_t trap, uint16_t selector, uint16_t modes, int16_t *ref) {
    uint32_t pb = new_buf(128), name = new_buf(64);
    pstr_at(name, "Shared");
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR16(pb + 26, modes);
    WR32(pb + 48, 2);
    int16_t err = call_pb(trap, pb, selector);
    *ref = (int16_t)RD16(pb + 24);
    mm_dispose_ptr(name);
    mm_dispose_ptr(pb);
    return err;
}

static int16_t open_deny(uint16_t selector, uint16_t modes, int16_t *ref) {
    return open_shared_file(0xA260, selector, modes, ref);
}

static int16_t open_plain(uint16_t permission, int16_t *ref) {
    return open_shared_file(0xA200, 0, permission, ref);
}

static int16_t write_byte(int16_t ref) {
    uint32_t pb = new_buf(128), byte = new_buf(4);
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 32, byte);
    WR32(pb + 36, 1);
    int16_t err = call_pb(0xA003, pb, 0);
    mm_dispose_ptr(byte);
    mm_dispose_ptr(pb);
    return err;
}

static void close_file(int16_t ref) {
    uint32_t pb = new_buf(128);
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(0xA001, pb, 0), noErr);
    mm_dispose_ptr(pb);
}

static void test_deny_modes(void) {
    static const struct { uint16_t first, second; int16_t err; } pairs[] = {
        {askRead | askWrite, askRead | askWrite, noErr},
        {askRead | denyWrite, askRead | denyWrite, noErr},
        {askRead | denyWrite, askRead | askWrite, afpDenyConflict},
        {askRead | askWrite, askRead | denyWrite, afpDenyConflict},
        {askRead | denyRead, askRead, afpDenyConflict},
        {askRead, askRead | denyRead, afpDenyConflict},
        {askRead | askWrite | denyRead | denyWrite, askRead, afpDenyConflict},
        {askWrite | denyWrite, askRead, noErr},
    };
    uint32_t pb = new_buf(128), name = new_buf(64);
    pstr_at(name, "Shared");
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, 2);
    CHECK_EQ(call_pb(0xA208, pb, 0), noErr);
    int16_t first, second;
    for (uint16_t selector = openDenySelector; selector <= openRFDenySelector; selector++) {
        CHECK_EQ(open_deny(selector, askRead | askWrite | denyRead | denyWrite, &first), noErr);
        CHECK_EQ(write_byte(first), noErr);
        close_file(first);
        CHECK_EQ(open_deny(selector, askRead | denyWrite, &first), noErr);
        CHECK_EQ(write_byte(first), wrPermErr);
        close_file(first);
        for (size_t i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
            CHECK_EQ(open_deny(selector, pairs[i].first, &first), noErr);
            CHECK_EQ(open_deny(selector, pairs[i].second, &second), pairs[i].err);
            if (pairs[i].err == noErr) close_file(second);
            else CHECK_EQ(second, 0);
            close_file(first);
        }
    }

    CHECK_EQ(open_deny(openDenySelector, askRead | denyRead | denyWrite, &first), noErr);
    CHECK_EQ(open_deny(openRFDenySelector, askRead | askWrite, &second), noErr);
    close_file(second);
    CHECK_EQ(open_plain(readPermission, &second), permErr);
    CHECK_EQ(open_plain(curPermission, &second), permErr);
    close_file(first);

    CHECK_EQ(open_plain(exclusivePermission, &first), noErr);
    CHECK_EQ(open_deny(openDenySelector, askRead | askWrite, &second), afpDenyConflict);
    CHECK_EQ(open_deny(openDenySelector, askRead, &second), noErr);
    close_file(second);
    close_file(first);
    mm_dispose_ptr(name);
    mm_dispose_ptr(pb);
}

static void test_highlevel_dispatch(const char *dir) {
    uint32_t spec = new_buf(128), spec2 = new_buf(128), info = new_buf(32), name = new_buf(64), name2 = new_buf(64);
    char nm[256];

    pstr_at(name, "Fancy");
    CHECK_EQ(call_hl(0x0001, "WLLL", (uint32_t)-1, 2, name, spec), fnfErr);
    CHECK_EQ((int16_t)RD16(spec), -1);
    CHECK_EQ(RD32(spec + 2), 2u);
    pstr_to_c(spec + 6, nm, sizeof nm);
    CHECK(!strcmp(nm, "Fancy"));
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
    CHECK_EQ(call_hl(0x0002, "LWL", spec, 3, refp), 0);
    int16_t refnum = (int16_t)RD16(refp);
    CHECK(refnum >= 10);

    uint32_t buf = new_buf(64);
    memcpy(mem + buf, "fancy data", 10);
    WR32(buf + 32, 10);
    CHECK_EQ(ppc_FSWrite(refnum, buf + 32, buf), 0);
    CHECK_EQ(ppc_FSClose(refnum), 0);

    CHECK_EQ(call_hl(0x0007, "LL", spec, info), 0);
    CHECK_EQ(get32(mem + info), FOURCC('D', 'A', 'T', 'A'));
    CHECK_EQ(get32(mem + info + 4), FOURCC('T', 'E', 'S', 'T'));
    put32(mem + info, FOURCC('N', 'E', 'W', 'T'));
    put32(mem + info + 4, FOURCC('C', 'R', 'E', 'A'));
    CHECK_EQ(call_hl(0x0008, "LL", spec, info), 0);
    CHECK_EQ(call_hl(0x0007, "LL", spec, info), 0);
    CHECK_EQ(get32(mem + info), FOURCC('N', 'E', 'W', 'T'));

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

    pstr_at(name2, "Fancy2");
    CHECK_EQ(call_hl(0x000B, "LL", spec, name2), 0);
    CHECK(!host_exists(dir, "Fancy"));
    CHECK(host_exists(dir, "Fancy2"));

    uint32_t spec_dir = new_buf(128);
    pstr_at(name, "Folder");
    CHECK_EQ(call_hl(0x0001, "WLLL", (uint32_t)-1, 2, name, spec_dir), fnfErr);
    uint32_t createdp = new_buf(4);
    CHECK_EQ(call_hl(0x0005, "LWL", spec_dir, 0, createdp), 0);
    CHECK(host_exists(dir, "Folder"));
    uint32_t dir_id = RD32(createdp);
    CHECK(dir_id > 2);

    make_spec_buf(spec, -1, 2, "Fancy2");
    make_spec_buf(spec2, -1, 2, "Folder");
    CHECK_EQ(call_hl(0x000C, "LL", spec, spec2), 0);
    CHECK(host_exists(dir, "Folder/Fancy2"));
    CHECK(!host_exists(dir, "Fancy2"));
    make_spec_buf(spec2, -1, 2, "Fancy2");
    CHECK_EQ(call_hl(0x000C, "LL", spec, spec2), fnfErr);

    make_spec_buf(spec, -1, (int32_t)dir_id, "Fancy2");
    CHECK_EQ(call_hl(0x0009, "L", spec), 0);
    CHECK_EQ(call_hl(0x0006, "L", spec), fLckdErr);
    CHECK_EQ(call_hl(0x000A, "L", spec), 0);
    CHECK_EQ(call_hl(0x0006, "L", spec), 0);
    CHECK(!host_exists(dir, "Folder/Fancy2"));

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
    call_trap(0xA9AB, 'V', "LLWL", h, FOURCC('T', 'E', 'S', 'T'), 128, nmstr);
    call_trap(0xA9A9, 'V', "LWL", h, 128, nmstr);
    call_trap(0xA9AA, 'V', "L", h);
    call_trap(0xA9B0, 'V', "L", h);
    call_trap(0xA99A, 'V', "W", (uint32_t)(uint16_t)rref2);
    uint32_t rname = new_buf(64);
    pstr_at(rname, "ResFile");
    uint16_t rr = (uint16_t)call_trap(0xA997, 'W', "L", rname);
    CHECK(rr >= 2);
    int16_t rref3 = call_hl(0x000D, "LW", spec, 3);
    CHECK(rref3 >= 2);
    uint32_t got = call_trap(0xA9A0, 'L', "LW", FOURCC('T', 'E', 'S', 'T'), 128);
    CHECK(got != 0);
    if (got) {
        CHECK_EQ(mm_handle_size(got), 4u);
        CHECK(!memcmp(mem + RD32(got), "ABAC", 4));
    }
    uint32_t gname = call_trap(0xA9A1, 'L', "LL", FOURCC('T', 'E', 'S', 'T'), nmstr);
    CHECK(gname != 0);
    call_trap(0xA99A, 'V', "W", (uint32_t)(uint16_t)rref3);
    call_trap(0xA99A, 'V', "W", (uint32_t)rr);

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

    uint32_t dtbuf = new_buf(4);
    ppc.r[3] = dtbuf;
    ppc_custom_GetDateTime();
    CHECK_EQ(RD32(dtbuf), rt_mactime());
    mm_dispose_ptr(dtbuf);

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

    ppc.r[3] = name;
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
    CHECK(trap_is_registered(0xA31E));
    uint32_t saved_a0 = A(0), saved_d0 = D(0);
    D(0) = 32;
    TRAP(0xA31E);
    uint32_t p = A(0);
    CHECK(p != 0);
    A(0) = saved_a0;
    D(0) = saved_d0;
}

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
    TRAP(0xA008);
    CHECK_EQ(D(0) & 0xFFFF, 0);

    call_trap(0xA9EA, 'V', "LLLW", 0, name, reply, 5);         /* StandardPutFile */
    CHECK_EQ(RD8(reply), 1);
    CHECK_EQ(RD8(reply + 1), 1);                               /* sfReplacing */
    CHECK_EQ(RD32(reply + 8), 2);
    WR32(pb + 18, reply + 12);
    A(0) = pb;
    TRAP(0xA009);
    CHECK_EQ(D(0) & 0xFFFF, 0);
}

static void test_application_file(void) {
    uint32_t pb = mm_new_ptr(128), buf = mm_new_ptr(32);
    uint16_t ref = RD16(0x900);
    WR16(pb + 24, ref);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0);
    CHECK_EQ(RD32(pb + 28), APP_FORK_SIZE);

    WR32(pb + 32, buf);
    WR32(pb + 36, 16);
    WR16(pb + 44, 2);                    /* from the end */
    WR32(pb + 46, (uint32_t)-4);
    CHECK_EQ((int16_t)call_pb(0xA002, pb, 0), -39);
    CHECK_EQ(RD32(pb + 40), 4);
    CHECK_EQ(RD32(buf), 0xA5A5A5A5u);
    CHECK_EQ(RD32(pb + 46), APP_FORK_SIZE);

    CHECK_EQ((int16_t)call_pb(0xA003, pb, 0), -61);
    CHECK_EQ(call_pb(0xA001, pb, 0), 0);
    CHECK_EQ(call_pb(0xA011, pb, 0), 0);
}

static void test_application_file_control_block(void) {
    enum { ioNamePtr = 18, ioRefNum = 24, ioFCBFlags = 36, ioFCBEOF = 40, ioFCBVRefNum = 52, ioFCBParID = 58 };
    enum { resourceFork = 0x0200, rootDirectory = 2 };
    uint32_t pb = mm_new_ptr(128), name = mm_new_ptr(64);
    memset(mem + pb, 0, 128);
    WR32(pb + ioNamePtr, name);
    WR16(pb + ioRefNum, RD16(LM_CurApRefNum));
    CHECK_EQ(call_pb(0xA260, pb, 0x08), 0);
    CHECK_EQ(RD32(pb + ioFCBParID), rootDirectory);
    CHECK_EQ(RD32(pb + ioFCBEOF), APP_FORK_SIZE);
    CHECK_EQ(RD16(pb + ioFCBFlags), resourceFork);
    CHECK((int16_t)RD16(pb + ioFCBVRefNum) < 0);
    CHECK_EQ(memcmp(mem + name, mem + LM_CurApName, RD8(LM_CurApName) + 1u), 0);
}

enum { opHOpen = 0xA200, opClose = 0xA001, opRead = 0xA002, opWrite = 0xA003, opSetEOF = 0xA012,
       opHCreate = 0xA208, opHDelete = 0xA209, opHRename = 0xA20B, opHGetVInfo = 0xA207, opHOpenRF = 0xA20A, opGetFPos = 0xA018,
       opSetFPos = 0xA044, trapHCreateResFile = 0xA81B };
enum { selCatMove = 0x05, selDirCreate = 0x06, selGetCatInfo = 0x09, selSetCatInfo = 0x0A, selSetVInfo = 0x0B,
       selLockRange = 0x10, selUnlockRange = 0x11, selCreateFileID = 0x14, selDeleteFileID = 0x15,
       selResolveFileID = 0x16, selCatSearch = 0x18, selGetVolParms = 0x30, selGetDirAccess = 0x32,
       selSetDirAccess = 0x33, selVolMountInfoSize = 0x3F, selVolMountInfo = 0x40, selVolumeMount = 0x41 };
enum { fromMark = 0, fromStart = 1, fromLEOF = 2 };
enum { fsRdPerm = 1, fsWrPerm = 2, fsRdWrShPerm = 4 };
enum { matchPartialName = 1, matchFullName = 2, matchAttributes = 4, matchFinderInfo = 8, matchFolderCount = 16,
       matchDataLength = 32, matchPhysicalLength = 64, matchResourceLength = 128, matchCreationDate = 512,
       matchParent = 8192, matchNegated = 16384 };
#define SPEC_BYTES 70u

static uint32_t cleared_pb(void) {
    static uint32_t pb;
    if (!pb) pb = new_buf(256);
    memset(mem + pb, 0, 256);
    return pb;
}

static uint32_t named_pb(uint32_t dir_id, const char *name) {
    static uint32_t text;
    if (!text) text = new_buf(256);
    uint32_t pb = cleared_pb();
    WR32(pb + 18, pstr_at(text, name));
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 48, dir_id);
    return pb;
}

static uint32_t make_folder(uint32_t parent, const char *name) {
    uint32_t pb = named_pb(parent, name);
    CHECK_EQ(call_fs(selDirCreate, pb), noErr);
    return RD32(pb + 48);
}

static int16_t open_path(uint32_t dir_id, const char *name, int perm) {
    uint32_t pb = named_pb(dir_id, name);
    WR8(pb + 27, perm);
    CHECK_EQ(call_pb(opHOpen, pb, 0), noErr);
    return (int16_t)RD16(pb + 24);
}

static void close_path(int16_t ref) {
    uint32_t pb = cleared_pb();
    WR16(pb + 24, (uint16_t)ref);
    CHECK_EQ(call_pb(opClose, pb, 0), noErr);
}

static uint32_t range_pb(int16_t ref, int mode, int32_t offset, int32_t count) {
    uint32_t pb = cleared_pb();
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 36, (uint32_t)count);
    WR16(pb + 44, (uint16_t)mode);
    WR32(pb + 46, (uint32_t)offset);
    return pb;
}

static int16_t range_call(uint16_t selector, int16_t ref, int mode, int32_t offset, int32_t count) {
    return call_fs(selector, range_pb(ref, mode, offset, count));
}

static int16_t transfer(uint32_t op, int16_t ref, int mode, int32_t offset, int32_t count, uint32_t buf,
                        uint32_t *moved) {
    uint32_t pb = range_pb(ref, mode, offset, count);
    WR32(pb + 32, buf);
    int16_t err = call_pb(op, pb, 0);
    if (moved) *moved = RD32(pb + 40);
    return err;
}

static void make_file(uint32_t dir_id, const char *name, const char *text) {
    CHECK_EQ(call_pb(opHCreate, named_pb(dir_id, name), 0), noErr);
    if (!*text) return;
    uint32_t buf = new_buf(256);
    int length = (int)strlen(text);
    memcpy(mem + buf, text, (size_t)length);
    int16_t ref = open_path(dir_id, name, fsWrPerm);
    CHECK_EQ(transfer(opWrite, ref, fromStart, 0, length, buf, NULL), noErr);
    close_path(ref);
    mm_dispose_ptr(buf);
}

static void test_range_locks(void) {
    uint32_t dir_id = make_folder(2, "Locks"), buf = new_buf(64), moved = 0;
    make_file(dir_id, "Shared", "0123456789abcdefghij");
    make_file(dir_id, "Other", "0123456789");
    int16_t mine = open_path(dir_id, "Shared", fsRdWrShPerm);
    int16_t theirs = open_path(dir_id, "Shared", fsRdWrShPerm);
    int16_t other = open_path(dir_id, "Other", fsRdWrShPerm);

    CHECK_EQ(range_call(selLockRange, 999, fromStart, 0, 4), rfNumErr);
    CHECK_EQ(range_call(selLockRange, mine, fromStart, 0, -2), paramErr);
    CHECK_EQ(range_call(selLockRange, mine, fromStart, 4, 4), noErr);
    CHECK_EQ(range_call(selLockRange, mine, fromStart, 7, 4), afpRangeOverlap);
    CHECK_EQ(range_call(selLockRange, theirs, fromStart, 7, 4), fLckdErr);
    CHECK_EQ(range_call(selLockRange, theirs, fromStart, 8, 4), noErr);
    CHECK_EQ(range_call(selLockRange, other, fromStart, 4, 4), noErr);

    CHECK_EQ(transfer(opRead, mine, fromStart, 4, 4, buf, &moved), noErr);
    CHECK_EQ(moved, 4u);
    CHECK_EQ(transfer(opRead, theirs, fromStart, 0, 4, buf, NULL), noErr);
    CHECK_EQ(transfer(opRead, theirs, fromStart, 0, 5, buf, &moved), fLckdErr);
    CHECK_EQ(moved, 0u);
    memcpy(mem + buf, "WXYZ", 4);
    CHECK_EQ(transfer(opWrite, theirs, fromStart, 7, 4, buf, &moved), fLckdErr);
    CHECK_EQ(moved, 0u);
    CHECK_EQ(transfer(opWrite, mine, fromStart, 4, 4, buf, &moved), noErr);
    CHECK_EQ(moved, 4u);

    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 3), afpRangeNotLocked);
    CHECK_EQ(range_call(selUnlockRange, theirs, fromStart, 4, 4), afpRangeNotLocked);
    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 4), noErr);
    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 4), afpRangeNotLocked);
    CHECK_EQ(transfer(opRead, theirs, fromStart, 4, 4, buf, NULL), noErr);
    CHECK(!memcmp(mem + buf, "WXYZ", 4));

    CHECK_EQ(range_call(selLockRange, mine, fromLEOF, 0, -1), noErr);
    CHECK_EQ(transfer(opWrite, theirs, fromLEOF, 0, 4, buf, NULL), fLckdErr);
    uint32_t pb = cleared_pb();
    WR16(pb + 24, (uint16_t)theirs);
    WR32(pb + 28, 40);
    CHECK_EQ(call_pb(opSetEOF, pb, 0), fLckdErr);
    CHECK_EQ(transfer(opWrite, mine, fromLEOF, 0, 4, buf, NULL), noErr);
    close_path(mine);
    CHECK_EQ(transfer(opWrite, theirs, fromLEOF, 0, 4, buf, NULL), noErr);

    CHECK_EQ(transfer(opRead, other, fromStart, 0, 2, buf, NULL), noErr);
    CHECK_EQ(range_call(selLockRange, other, fromMark, 0, 2), noErr);
    CHECK_EQ(range_call(selUnlockRange, other, fromStart, 2, 2), noErr);
    close_path(theirs);
    close_path(other);
    mm_dispose_ptr(buf);
}

static uint32_t file_id_pb(uint32_t id) {
    uint32_t pb = named_pb(0, "");
    WR32(pb + 54, id);
    return pb;
}

static void check_file_id_target(uint32_t id, const char *name, uint32_t parent) {
    char found[256];
    uint32_t pb = file_id_pb(id);
    CHECK_EQ(call_fs(selResolveFileID, pb), noErr);
    pstr_to_c(RD32(pb + 18), found, sizeof found);
    CHECK(!strcmp(found, name));
    CHECK_EQ(RD32(pb + 48), parent);
}

static uint32_t folder_id(uint32_t parent, const char *name) {
    uint32_t pb = named_pb(parent, name);
    CHECK_EQ(call_fs(selGetCatInfo, pb), noErr);
    return RD32(pb + 48);
}

static void test_file_id_references(const char *dir) {
    uint32_t home = make_folder(2, "Ids"), inner = make_folder(home, "Inner");
    make_file(home, "Tracked", "x");
    make_file(home, "Second", "y");
    uint32_t catalog_id = folder_id(home, "Tracked");
    CHECK_EQ(call_fs(selResolveFileID, file_id_pb(catalog_id)), fidNotFoundErr);
    CHECK_EQ(call_fs(selCreateFileID, named_pb(home, "Missing")), fnfErr);
    CHECK_EQ(call_fs(selCreateFileID, named_pb(home, "Inner")), notAFileErr);
    CHECK_EQ(call_fs(selResolveFileID, file_id_pb(inner)), notAFileErr);

    uint32_t pb = named_pb(home, "Tracked");
    CHECK_EQ(call_fs(selCreateFileID, pb), noErr);
    uint32_t id = RD32(pb + 54);
    CHECK(id != 0);
    pb = named_pb(home, "Tracked");
    CHECK_EQ(call_fs(selCreateFileID, pb), fidExists);
    CHECK_EQ(RD32(pb + 54), id);
    CHECK_EQ(folder_id(home, "Tracked"), id);
    pb = named_pb(home, "Second");
    CHECK_EQ(call_fs(selCreateFileID, pb), noErr);
    uint32_t second = RD32(pb + 54);
    CHECK(second != id);
    check_file_id_target(id, "Tracked", home);

    uint32_t newname = pstr_at(new_buf(64), "Renamed");
    pb = named_pb(home, "Tracked");
    WR32(pb + 28, newname);
    CHECK_EQ(call_pb(opHRename, pb, 0), noErr);
    check_file_id_target(id, "Renamed", home);
    pb = named_pb(home, "Renamed");
    WR32(pb + 36, inner);
    CHECK_EQ(call_fs(selCatMove, pb), noErr);
    check_file_id_target(id, "Renamed", inner);

    char elsewhere[1024];
    snprintf(elsewhere, sizeof elsewhere, "%s/Elsewhere", dir);
    CHECK_EQ(plat_fs_mkdir(elsewhere), noErr);
    plat_set_data_dir(elsewhere);
    CHECK_EQ(call_fs(selResolveFileID, file_id_pb(id)), fidNotFoundErr);
    plat_set_data_dir(dir);
    pb = file_id_pb(id);
    CHECK_EQ(call_fs(selResolveFileID, pb), noErr);
    home = folder_id(2, "Ids");
    inner = folder_id(home, "Inner");
    check_file_id_target(id, "Renamed", inner);

    CHECK_EQ(call_fs(selDeleteFileID, file_id_pb(id)), noErr);
    CHECK_EQ(call_fs(selDeleteFileID, file_id_pb(id)), fidNotFoundErr);
    CHECK_EQ(call_fs(selResolveFileID, file_id_pb(id)), fidNotFoundErr);
    CHECK_EQ(call_pb(opHDelete, named_pb(home, "Second"), 0), noErr);
    CHECK_EQ(call_fs(selResolveFileID, file_id_pb(second)), fidNotFoundErr);
    pb = file_id_pb(id);
    WR16(pb + 22, (uint16_t)-77);
    CHECK_EQ(call_fs(selResolveFileID, pb), nsvErr);
    mm_dispose_ptr(newname);
}

typedef struct {
    uint32_t pb, low, high, matches, name;
} Search;

static Search new_search(uint32_t bits, int32_t limit) {
    Search s = {new_buf(128), new_buf(128), new_buf(128), new_buf(400 * (int)SPEC_BYTES), new_buf(64)};
    WR16(s.pb + 22, (uint16_t)-1);
    WR32(s.pb + 24, s.matches);
    WR32(s.pb + 28, (uint32_t)limit);
    WR32(s.pb + 36, bits);
    WR32(s.pb + 40, s.low);
    WR32(s.pb + 44, s.high);
    return s;
}

static void end_search(Search *s) {
    mm_dispose_ptr(s->pb); mm_dispose_ptr(s->low); mm_dispose_ptr(s->high);
    mm_dispose_ptr(s->matches); mm_dispose_ptr(s->name);
}

static void search_name(Search *s, const char *text) {
    WR32(s->low + 18, pstr_at(s->name, text));
}

static void search_range(Search *s, uint32_t field, uint32_t low, uint32_t high) {
    WR32(s->low + field, low);
    WR32(s->high + field, high);
}

static int found_names(const Search *s, const char *expected) {
    char all[8192] = "", one[256];
    for (uint32_t i = 0; i < RD32(s->pb + 32); i++) {
        pstr_to_c(s->matches + i * SPEC_BYTES + 6, one, sizeof one);
        snprintf(all + strlen(all), sizeof all - strlen(all), "%s,", one);
    }
    if (strcmp(all, expected)) fprintf(stderr, "found %s expected %s\n", all, expected);
    return !strcmp(all, expected);
}

static void test_catalog_search(void) {
    uint32_t top = make_folder(2, "Search"), deep = make_folder(top, "SearchDeep");
    make_file(top, "SearchAlpha", "12345");
    make_file(deep, "SearchBeta", "1234567890");
    make_file(deep, "Another", "123");
    make_file(top, "SearchZero", "");
    uint32_t pb = named_pb(deep, "SearchBeta");
    CHECK_EQ(call_fs(selGetCatInfo, pb), noErr);
    memcpy(mem + pb + 32, "GAMEabcd", 8);
    WR32(pb + 48, deep);
    WR32(pb + 72, 1000000u);
    CHECK_EQ(call_fs(selSetCatInfo, pb), noErr);

    Search s = new_search(matchPartialName, 100);
    search_name(&s, "sEARCH");
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "Search,SearchAlpha,SearchDeep,SearchZero,SearchBeta,"));
    CHECK_EQ((int16_t)RD16(s.matches), -1);
    CHECK_EQ(RD32(s.matches + 2), 2u);
    CHECK_EQ(RD32(s.matches + 4 * SPEC_BYTES + 2), deep);

    WR32(s.pb + 28, 2);
    WR32(s.pb + 52, 0);
    CHECK_EQ(call_fs(selCatSearch, s.pb), noErr);
    CHECK(found_names(&s, "Search,SearchAlpha,"));
    CHECK(RD32(s.pb + 52) != 0);
    Search between = new_search(0, 1);
    CHECK_EQ(call_fs(selCatSearch, between.pb), noErr);
    CHECK_EQ(RD32(between.matches + 2), 1u);
    CHECK(found_names(&between, "Macintosh HD,"));
    end_search(&between);
    CHECK_EQ(call_fs(selCatSearch, s.pb), noErr);
    CHECK(found_names(&s, "SearchDeep,SearchZero,"));
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "SearchBeta,"));
    end_search(&s);

    s = new_search(matchFullName, 100);
    search_name(&s, "searchalpha");
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "SearchAlpha,"));
    end_search(&s);

    s = new_search(matchPartialName, 100);
    search_name(&s, ".macfinder");
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK_EQ(RD32(s.pb + 32), 0u);
    end_search(&s);

    s = new_search(matchPartialName | matchAttributes, 100);
    search_name(&s, "Search");
    WR8(s.low + 30, 0x10);
    WR8(s.high + 30, 0x10);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "Search,SearchDeep,"));
    end_search(&s);

    s = new_search(matchPartialName | matchDataLength, 100);
    search_name(&s, "Search");
    search_range(&s, 54, 0, 5);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "SearchAlpha,SearchZero,"));
    end_search(&s);

    s = new_search(matchPartialName | matchPhysicalLength | matchResourceLength, 100);
    search_name(&s, "Search");
    search_range(&s, 58, 512, 512);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "SearchAlpha,SearchBeta,"));
    end_search(&s);

    s = new_search(matchFinderInfo | matchCreationDate, 100);
    memcpy(mem + s.low + 32, "GAMEzzzz", 8);
    memset(mem + s.high + 32, 0xFF, 4);
    search_range(&s, 72, 999999u, 1000001u);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "SearchBeta,"));
    end_search(&s);

    s = new_search(matchParent, 100);
    search_range(&s, 100, deep, deep);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "Another,SearchBeta,"));
    end_search(&s);

    s = new_search(matchPartialName | matchFolderCount, 100);
    search_name(&s, "Search");
    WR16(s.low + 52, 2);
    WR16(s.high + 52, 2);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "SearchDeep,"));
    end_search(&s);

    s = new_search(0, 400);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    uint32_t everything = RD32(s.pb + 32);
    end_search(&s);
    s = new_search(matchPartialName | matchNegated, 400);
    search_name(&s, "Search");
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK_EQ(RD32(s.pb + 32), everything - 5);
    WR16(s.pb + 22, (uint16_t)-77);
    CHECK_EQ(call_fs(selCatSearch, s.pb), nsvErr);
    end_search(&s);

    s = new_search(matchPartialName, 100);
    CHECK_EQ(call_fs(selCatSearch, s.pb), paramErr);
    end_search(&s);
}

static void test_catalog_search_of_a_large_folder(const char *dir) {
    uint32_t big = make_folder(2, "Big");
    for (int i = 0; i < 300; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/Big/entry%03d", dir, i);
        FILE *f = fopen(path, "wb");
        CHECK(f != NULL);
        if (f) fclose(f);
    }
    Search s = new_search(matchParent, 400);
    search_range(&s, 100, big, big);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK_EQ(RD32(s.pb + 32), 300u);
    end_search(&s);
}

static void test_volume_information(const char *dir) {
    uint32_t name = new_buf(256), pb = cleared_pb();
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    CHECK_EQ(call_pb(opHGetVInfo, pb, 0), noErr);
    WR32(pb + 30, 111111u);
    WR32(pb + 34, 222222u);
    WR16(pb + 38, 0x8000);
    WR32(pb + 72, 333333u);
    WR16(pb + 76, 7);
    WR32(pb + 90, 0x01020304u);
    WR32(pb + 118, 0x05060708u);
    pstr_at(name, "Renamed HD");
    CHECK_EQ(call_fs(selSetVInfo, pb), noErr);
    pb = cleared_pb();
    WR32(pb + 18, name);
    WR16(pb + 22, (uint16_t)-1);
    WR8(name, 0);
    CHECK_EQ(call_pb(opHGetVInfo, pb, 0), noErr);
    char shown[256];
    pstr_to_c(name, shown, sizeof shown);
    CHECK(!strcmp(shown, "Renamed HD"));
    CHECK_EQ(RD32(pb + 30), 111111u);
    CHECK_EQ(RD32(pb + 34), 222222u);
    CHECK_EQ(RD16(pb + 38) & 0x8000u, 0x8000u);
    CHECK_EQ(RD32(pb + 72), 333333u);
    CHECK_EQ(RD16(pb + 76), 7u);
    CHECK_EQ(RD32(pb + 90), 0x01020304u);
    CHECK_EQ(RD32(pb + 118), 0x05060708u);

    int16_t open_before = open_path(2, "PlainOpen", fsRdWrShPerm);
    CHECK_EQ(transfer(opWrite, open_before, fromStart, 0, 1, name, NULL), vLckdErr);
    close_path(open_before);
    CHECK_EQ(call_pb(opHCreate, named_pb(2, "Refused"), 0), vLckdErr);
    CHECK(!host_exists(dir, "Refused"));
    CHECK_EQ(call_pb(opHDelete, named_pb(2, "PlainOpen"), 0), vLckdErr);
    CHECK_EQ(call_fs(selDirCreate, named_pb(2, "Refused")), vLckdErr);
    CHECK_EQ(call_fs(selSetCatInfo, named_pb(2, "PlainOpen")), vLckdErr);
    CHECK_EQ(call_fs(selCreateFileID, named_pb(2, "PlainOpen")), vLckdErr);

    pb = cleared_pb();
    WR16(pb + 22, (uint16_t)-1);
    WR32(pb + 18, pstr_at(name, "Macintosh HD"));
    CHECK_EQ(call_fs(selSetVInfo, pb), noErr);
    CHECK_EQ(call_pb(opHCreate, named_pb(2, "Allowed"), 0), noErr);
    pb = cleared_pb();
    WR16(pb + 22, (uint16_t)-77);
    CHECK_EQ(call_fs(selSetVInfo, pb), nsvErr);
    mm_dispose_ptr(name);
}

static void test_calls_a_local_volume_lacks(void) {
    CHECK_EQ(call_fs(selGetDirAccess, named_pb(2, "")), paramErr);
    CHECK_EQ(call_fs(selSetDirAccess, named_pb(2, "")), paramErr);
    CHECK_EQ(call_fs(selGetDirAccess, named_pb(2, "NoSuchFolder")), fnfErr);
    uint32_t buf = new_buf(64), pb = named_pb(0, "");
    WR32(pb + 32, buf);
    CHECK_EQ(call_fs(selVolMountInfoSize, pb), extFSErr);
    CHECK_EQ(call_fs(selVolMountInfo, pb), extFSErr);
    CHECK_EQ(call_fs(selVolumeMount, pb), extFSErr);
    WR16(pb + 22, (uint16_t)-77);
    CHECK_EQ(call_fs(selVolMountInfo, pb), nsvErr);

    pb = named_pb(0, "");
    WR32(pb + 32, buf);
    WR32(pb + 36, 20);
    CHECK_EQ(call_fs(selGetVolParms, pb), noErr);
    CHECK_EQ(RD32(buf + 2), (1u << 6) | (1u << 7));
    mm_dispose_ptr(buf);
}

static void set_volume(int16_t vref, const char *name, int software_locked) {
    uint32_t text = new_buf(64), pb = cleared_pb();
    WR32(pb + 18, pstr_at(text, name));
    WR16(pb + 22, (uint16_t)vref);
    WR16(pb + 38, software_locked ? 0x8000 : 0);
    CHECK_EQ(call_fs(selSetVInfo, pb), noErr);
    mm_dispose_ptr(text);
}

static int volume_is_called(int16_t vref, const char *name) {
    char shown[256];
    uint32_t text = new_buf(256), pb = cleared_pb();
    WR32(pb + 18, text);
    WR16(pb + 22, (uint16_t)vref);
    CHECK_EQ(call_pb(opHGetVInfo, pb, 0), noErr);
    pstr_to_c(text, shown, sizeof shown);
    mm_dispose_ptr(text);
    return !strcmp(shown, name);
}

static int16_t rename_item(uint32_t dir_id, const char *from, const char *to) {
    uint32_t text = new_buf(64), pb = named_pb(dir_id, from);
    WR32(pb + 28, pstr_at(text, to));
    int16_t err = call_pb(opHRename, pb, 0);
    mm_dispose_ptr(text);
    return err;
}

static int16_t create_resource_file(uint32_t dir_id, const char *name) {
    uint32_t text = new_buf(64);
    WR16(LM_ResErr, 0);
    call_trap(trapHCreateResFile, 'V', "WLL", (uint32_t)-1, dir_id, pstr_at(text, name));
    mm_dispose_ptr(text);
    return (int16_t)RD16(LM_ResErr);
}

static int16_t create_spec_resource_file(uint32_t dir_id, const char *name) {
    uint32_t spec = new_buf(72);
    make_spec_buf(spec, -1, (int32_t)dir_id, name);
    WR16(LM_ResErr, 0);
    call_hl_void(0x000E, "LLLW", spec, FOURCC('T', 'E', 'S', 'T'), FOURCC('R', 'S', 'R', 'C'), 0);
    mm_dispose_ptr(spec);
    return (int16_t)RD16(LM_ResErr);
}

static uint64_t host_size(const char *dir, const char *name) {
    char path[1024];
    PlatFsInfo info = {0};
    snprintf(path, sizeof path, "%s/%s", dir, name);
    CHECK_EQ(plat_fs_stat(path, &info), noErr);
    return info.size;
}

static void test_data_like_a_resource_fork_is_left_alone(const char *dir) {
    uint32_t home = make_folder(2, "Lookalike"), text = new_buf(64), spec = new_buf(70);
    char path[1024];
    snprintf(path, sizeof path, "%s/Lookalike/Level", dir);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fwrite(rt_rsrc_fork, 1, APP_FORK_SIZE, f);
    fclose(f);

    WR16(LM_ResErr, 0);
    CHECK_EQ((int16_t)call_trap(0xA81A, 'W', "WLLW", (uint32_t)-1, home, pstr_at(text, "Level"), 3), -1);
    CHECK_EQ((int16_t)RD16(LM_ResErr), fnfErr);
    make_spec_buf(spec, -1, (int32_t)home, "Level");
    CHECK_EQ(ppc_FSpOpenResFile(spec, 3), -1);
    CHECK_EQ((int16_t)RD16(LM_ResErr), fnfErr);

    CHECK_EQ(create_resource_file(home, "Level"), noErr);
    int16_t ref = (int16_t)call_trap(0xA81A, 'W', "WLLW", (uint32_t)-1, home, pstr_at(text, "Level"), 3);
    CHECK(ref >= 2);
    uint32_t handle = mm_new_handle(4);
    call_trap(0xA9AB, 'V', "LLWL", handle, FOURCC('T', 'E', 'S', 'T'), 128, 0);
    call_trap(0xA99A, 'V', "W", (uint32_t)(uint16_t)ref);
    CHECK_EQ(host_size(dir, "Lookalike/Level"), APP_FORK_SIZE);
    CHECK(host_size(dir, "Lookalike/.Level.rsrc") > APP_FORK_SIZE);
    mm_dispose_ptr(spec);
    mm_dispose_ptr(text);
}

static void test_software_volume_lock(const char *dir) {
    uint32_t home = make_folder(2, "Guarded"), text = new_buf(64);
    make_file(home, "Plain", "text");
    CHECK_EQ(create_resource_file(home, "Resources"), noErr);
    int16_t ref = (int16_t)call_trap(0xA81A, 'W', "WLLW", (uint32_t)-1, home, pstr_at(text, "Resources"), 3);
    CHECK(ref >= 2);
    uint64_t empty_fork = host_size(dir, "Guarded/.Resources.rsrc");
    uint32_t handle = mm_new_handle(4);
    call_trap(0xA9AB, 'V', "LLWL", handle, FOURCC('T', 'E', 'S', 'T'), 128, 0);

    set_volume(-1, "Macintosh HD", 1);
    CHECK_EQ(call_pb(opHCreate, named_pb(home, ":ForFile:Inner:File"), 0), vLckdErr);
    CHECK(!host_exists(dir, "Guarded/ForFile"));
    CHECK_EQ(call_fs(selDirCreate, named_pb(home, ":ForFolder:Folder")), vLckdErr);
    CHECK(!host_exists(dir, "Guarded/ForFolder"));
    CHECK_EQ(create_spec_resource_file(home, ":ForSpec:File"), vLckdErr);
    CHECK(!host_exists(dir, "Guarded/ForSpec"));
    CHECK_EQ(create_spec_resource_file(home, "Plain"), vLckdErr);
    CHECK_EQ(create_resource_file(home, ":ForResources:File"), vLckdErr);
    CHECK(!host_exists(dir, "Guarded/ForResources"));
    CHECK_EQ(create_resource_file(home, "New"), vLckdErr);
    CHECK(!host_exists(dir, "Guarded/New"));
    CHECK_EQ(create_resource_file(home, "Plain"), vLckdErr);
    CHECK(!host_exists(dir, "Guarded/.Plain.rsrc"));

    CHECK_EQ(rename_item(0, "", "Changed"), vLckdErr);
    CHECK_EQ(rename_item(0, "Macintosh HD", "Changed"), vLckdErr);
    CHECK(volume_is_called(-1, "Macintosh HD"));
    CHECK_EQ(rename_item(home, "Plain", "Changed"), vLckdErr);

    call_trap(0xA999, 'V', "W", (uint32_t)(uint16_t)ref);
    CHECK_EQ((int16_t)RD16(LM_ResErr), vLckdErr);
    call_trap(0xA9B0, 'V', "L", handle);
    CHECK_EQ((int16_t)RD16(LM_ResErr), vLckdErr);
    call_trap(0xA99A, 'V', "W", (uint32_t)(uint16_t)ref);
    CHECK_EQ((int16_t)RD16(LM_ResErr), vLckdErr);
    CHECK_EQ(host_size(dir, "Guarded/.Resources.rsrc"), empty_fork);

    set_volume(-1, "Macintosh HD", 0);
    CHECK_EQ(call_pb(opHCreate, named_pb(home, ":ForFile:Inner:File"), 0), noErr);
    CHECK_EQ(create_spec_resource_file(home, "Plain"), noErr);
    CHECK_EQ(rename_item(0, "", "Changed"), noErr);
    CHECK(volume_is_called(-1, "Changed"));
    CHECK_EQ(rename_item(0, "Changed", "Macintosh HD"), noErr);
    mm_dispose_ptr(text);
}

static void test_moving_off_a_locked_volume(const char *dir) {
    char root[1024];
    int16_t vref = 0;
    snprintf(root, sizeof root, "%s/LockedDisk", dir);
    CHECK_EQ(plat_fs_mkdir(root), noErr);
    CHECK_EQ(file_add_volume("LockedDisk", root, &vref), noErr);
    uint32_t pb = named_pb(2, "Stays");
    WR16(pb + 22, (uint16_t)vref);
    CHECK_EQ(call_pb(opHCreate, pb, 0), noErr);
    uint32_t target = make_folder(2, "Target");
    set_volume(vref, "LockedDisk", 1);
    pb = named_pb(0, "LockedDisk:Stays");
    WR32(pb + 36, target);
    CHECK_EQ(call_fs(selCatMove, pb), vLckdErr);
    CHECK(host_exists(dir, "LockedDisk/Stays"));
    set_volume(vref, "LockedDisk", 0);
}

static Search next_page_search(const char *text) {
    Search s = new_search(matchPartialName, 2);
    search_name(&s, text);
    return s;
}

static void test_catalog_search_positions(const char *dir) {
    uint32_t top = make_folder(2, "Pages"), deep = make_folder(top, "PagesDeep");
    make_file(top, "PagesB", "");
    make_file(top, "PagesC", "");
    make_file(deep, "PagesLast", "");

    Search s = next_page_search("pages");
    CHECK_EQ(call_fs(selCatSearch, s.pb), noErr);
    CHECK(found_names(&s, "Pages,PagesB,"));
    make_file(top, "PagesA", "");
    Search between = new_search(0, 1);
    CHECK_EQ(call_fs(selCatSearch, between.pb), noErr);
    end_search(&between);
    CHECK_EQ(call_fs(selCatSearch, s.pb), noErr);
    CHECK(found_names(&s, "PagesC,PagesDeep,"));
    CHECK_EQ(rename_item(top, "PagesDeep", "PagesMoved"), noErr);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "PagesLast,"));
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK_EQ(RD32(s.pb + 32), 0u);
    end_search(&s);

    char root[1024], path[1100];
    int16_t vref = 0;
    snprintf(root, sizeof root, "%s/SearchDisk", dir);
    CHECK_EQ(plat_fs_mkdir(root), noErr);
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof path, "%s/disk%d", root, i);
        FILE *f = fopen(path, "wb");
        CHECK(f != NULL);
        if (f) fclose(f);
    }
    CHECK_EQ(file_add_volume("SearchDisk", root, &vref), noErr);
    Search first = next_page_search("pages"), second = next_page_search("disk");
    WR16(second.pb + 22, (uint16_t)vref);
    CHECK_EQ(call_fs(selCatSearch, first.pb), noErr);
    CHECK(found_names(&first, "Pages,PagesA,"));
    CHECK_EQ(call_fs(selCatSearch, second.pb), noErr);
    CHECK(found_names(&second, "SearchDisk,disk0,"));
    CHECK_EQ(call_fs(selCatSearch, first.pb), noErr);
    CHECK(found_names(&first, "PagesB,PagesC,"));
    CHECK_EQ(call_fs(selCatSearch, second.pb), noErr);
    CHECK(found_names(&second, "disk1,disk2,"));

    WR16(first.pb + 22, (uint16_t)vref);
    CHECK_EQ(call_fs(selCatSearch, first.pb), catChangedErr);
    CHECK_EQ(RD32(first.pb + 32), 0u);
    WR16(first.pb + 22, (uint16_t)-1);
    CHECK_EQ(call_fs(selCatSearch, first.pb), noErr);
    CHECK(found_names(&first, "Pages,PagesA,"));

    for (int i = 0; i < 20; i++) {
        Search abandoned = new_search(0, 1);
        CHECK_EQ(call_fs(selCatSearch, abandoned.pb), noErr);
        end_search(&abandoned);
    }
    CHECK_EQ(call_fs(selCatSearch, second.pb), catChangedErr);
    CHECK_EQ(RD32(second.pb + 32), 0u);
    CHECK_EQ(call_fs(selCatSearch, second.pb), noErr);
    CHECK(found_names(&second, "SearchDisk,disk0,"));
    end_search(&first);
    end_search(&second);
}

static void test_large_folder_entries(void) {
    uint32_t big = folder_id(2, "Big"), pb = named_pb(2, "Big");
    CHECK_EQ(call_fs(selGetCatInfo, pb), noErr);
    CHECK_EQ(RD16(pb + 52), 300u);
    Search s = new_search(matchFullName | matchFolderCount, 10);
    search_name(&s, "Big");
    WR16(s.low + 52, 300);
    WR16(s.high + 52, 300);
    CHECK_EQ(call_fs(selCatSearch, s.pb), eofErr);
    CHECK(found_names(&s, "Big,"));
    end_search(&s);

    uint32_t text = new_buf(256);
    char last[256];
    pb = named_pb(big, "");
    WR32(pb + 18, text);
    WR16(pb + 28, 300);
    CHECK_EQ(call_fs(selGetCatInfo, pb), noErr);
    pstr_to_c(text, last, sizeof last);
    CHECK(!strcmp(last, "entry299"));
    pb = named_pb(big, "");
    WR16(pb + 28, 301);
    CHECK_EQ(call_fs(selGetCatInfo, pb), fnfErr);
    mm_dispose_ptr(text);
}

static void start_new_run(const char *dir) {
    char elsewhere[1024];
    snprintf(elsewhere, sizeof elsewhere, "%s/Elsewhere", dir);
    plat_set_data_dir(elsewhere);
    folder_id(1, "");
    plat_set_data_dir(dir);
}

static uint32_t create_file_id(uint32_t dir_id, const char *name) {
    uint32_t pb = named_pb(dir_id, name);
    CHECK_EQ(call_fs(selCreateFileID, pb), noErr);
    return RD32(pb + 54);
}

static void store_file_id(const char *dir, const char *sidecar, uint32_t id) {
    char path[1024];
    uint8_t bytes[32] = {0};
    put32(bytes + 28, id);
    snprintf(path, sizeof path, "%s/%s", dir, sidecar);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fwrite(bytes, 1, sizeof bytes, f);
    fclose(f);
}

static void test_file_ids_stay_unique(const char *dir) {
    char inside[1024], outside[1024];
    snprintf(inside, sizeof inside, "%s/Unique/Hidden", dir);
    snprintf(outside, sizeof outside, "%s-hidden", dir);
    uint32_t home = make_folder(2, "Unique"), hidden = make_folder(home, "Hidden");
    make_file(home, "One", "");
    make_file(home, "Two", "");
    make_file(home, "Three", "");
    make_file(hidden, "Unseen", "");
    uint32_t unseen = create_file_id(hidden, "Unseen");
    CHECK_EQ(plat_fs_rename(inside, outside), noErr);
    start_new_run(dir);
    home = folder_id(2, "Unique");
    uint32_t one = create_file_id(home, "One");
    CHECK(one != unseen);
    CHECK_EQ(plat_fs_rename(outside, inside), noErr);

    CHECK_EQ(call_pb(opHDelete, named_pb(home, "One"), 0), noErr);
    start_new_run(dir);
    home = folder_id(2, "Unique");
    uint32_t two = create_file_id(home, "Two");
    CHECK(two != one);
    CHECK_EQ(call_fs(selResolveFileID, file_id_pb(one)), fidNotFoundErr);

    store_file_id(dir, "Unique/.Three.macfinder", 0xFFFFFFFFu);
    start_new_run(dir);
    home = folder_id(2, "Unique");
    uint32_t three = create_file_id(home, "Three");
    CHECK(three != 0 && three != 0xFFFFFFFFu && three != two);
    check_file_id_target(three, "Three", home);
}

static void test_file_ids_run_out(const char *dir) {
    char root[1024];
    int16_t vref = 0;
    snprintf(root, sizeof root, "%s-full", dir);
    CHECK_EQ(plat_fs_mkdir(root), noErr);
    CHECK_EQ(file_add_volume("Full", root, &vref), noErr);
    static const char *const names[] = {"Last", "Next"};
    for (int i = 0; i < 2; i++) {
        uint32_t pb = named_pb(2, names[i]);
        WR16(pb + 22, (uint16_t)vref);
        CHECK_EQ(call_pb(opHCreate, pb, 0), noErr);
    }
    store_file_id(root, ".Last.macfinder", 0x7FFFFFFFu);
    uint32_t pb = named_pb(2, "Next");
    WR16(pb + 22, (uint16_t)vref);
    CHECK_EQ(call_fs(selCreateFileID, pb), ioErr);
    CHECK_EQ(RD32(pb + 54), 0u);
}

static void test_empty_ranges(void) {
    uint32_t dir_id = make_folder(2, "EmptyRanges");
    make_file(dir_id, "Shared", "0123456789");
    int16_t mine = open_path(dir_id, "Shared", fsRdWrShPerm);
    int16_t theirs = open_path(dir_id, "Shared", fsRdWrShPerm);
    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 0), afpRangeNotLocked);
    CHECK_EQ(range_call(selLockRange, mine, fromStart, 4, 0), noErr);
    CHECK_EQ(range_call(selLockRange, theirs, fromStart, 2, 4), noErr);
    CHECK_EQ(range_call(selLockRange, mine, fromStart, 3, 0), noErr);
    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 0), noErr);
    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 0), afpRangeNotLocked);
    close_path(mine);
    close_path(theirs);
}

static void test_set_eof_keeps_the_mark_of_a_new_resource_fork(void) {
    uint32_t dir_id = make_folder(2, "Marks");
    make_file(dir_id, "Forkless", "");
    uint32_t pb = named_pb(dir_id, "Forkless");
    CHECK_EQ(call_pb(opHOpenRF, pb, 0), noErr);
    int16_t ref = (int16_t)RD16(pb + 24);
    CHECK_EQ(call_pb(opSetFPos, range_pb(ref, fromStart, 4, 0), 0), noErr);
    pb = cleared_pb();
    WR16(pb + 24, (uint16_t)ref);
    WR32(pb + 28, 10);
    CHECK_EQ(call_pb(opSetEOF, pb, 0), noErr);
    pb = range_pb(ref, fromMark, 0, 0);
    CHECK_EQ(call_pb(opGetFPos, pb, 0), noErr);
    CHECK_EQ(RD32(pb + 46), 4u);
    close_path(ref);
}

static int16_t open_deny_path(uint16_t selector, uint32_t dir_id, const char *name, uint16_t modes, int16_t *ref) {
    uint32_t pb = named_pb(dir_id, name);
    WR16(pb + 26, modes);
    int16_t err = call_fs(selector, pb);
    *ref = (int16_t)RD16(pb + 24);
    return err;
}

static void test_range_locks_between_deny_mode_paths(const char *dir) {
    uint32_t home = make_folder(2, "DenyRanges"), buf = new_buf(64), moved = 0;
    make_file(home, "Data", "0123456789");
    int16_t mine, theirs, reader, fork;
    CHECK_EQ(open_deny_path(openDenySelector, home, "Data", askRead | askWrite, &mine), noErr);
    CHECK_EQ(open_deny_path(openDenySelector, home, "Data", askRead | askWrite, &theirs), noErr);
    CHECK_EQ(open_deny_path(openDenySelector, home, "Data", askRead, &reader), noErr);
    int16_t ordinary = open_path(home, "Data", fsRdWrShPerm);

    CHECK_EQ(range_call(selLockRange, mine, fromStart, 4, 4), noErr);
    CHECK_EQ(range_call(selLockRange, theirs, fromStart, 6, 4), fLckdErr);
    CHECK_EQ(range_call(selLockRange, ordinary, fromStart, 6, 4), fLckdErr);
    CHECK_EQ(transfer(opRead, reader, fromStart, 0, 8, buf, &moved), fLckdErr);
    CHECK_EQ(moved, 0u);
    CHECK_EQ(transfer(opWrite, theirs, fromStart, 4, 1, buf, NULL), fLckdErr);
    CHECK_EQ(transfer(opRead, reader, fromStart, 0, 4, buf, NULL), noErr);
    CHECK_EQ(range_call(selUnlockRange, mine, fromStart, 4, 4), noErr);
    memcpy(mem + buf, "WXYZ", 4);
    CHECK_EQ(transfer(opWrite, mine, fromStart, 0, 4, buf, NULL), noErr);
    CHECK_EQ(transfer(opRead, reader, fromStart, 0, 4, buf + 8, NULL), noErr);
    CHECK(!memcmp(mem + buf + 8, "WXYZ", 4));
    CHECK_EQ(range_call(selLockRange, mine, fromStart, 0, 4), noErr);
    close_path(mine);
    CHECK_EQ(range_call(selLockRange, theirs, fromStart, 0, 4), noErr);
    close_path(theirs);
    close_path(ordinary);
    close_path(reader);

    CHECK_EQ(open_deny_path(openDenySelector, home, "Data", askRead | askWrite | denyWrite, &mine), noErr);
    uint32_t pb = named_pb(home, "Data");
    WR8(pb + 27, fsRdWrShPerm);
    CHECK_EQ(call_pb(opHOpen, pb, 0), permErr);
    close_path(mine);

    CHECK_EQ(open_deny_path(openDenySelector, home, "Data", askRead | askWrite, &mine), noErr);
    CHECK_EQ(open_deny_path(openRFDenySelector, home, "Data", askRead | askWrite, &fork), noErr);
    set_volume(-1, "Macintosh HD", 1);
    CHECK_EQ(transfer(opWrite, mine, fromStart, 0, 1, buf, NULL), vLckdErr);
    CHECK_EQ(transfer(opWrite, fork, fromStart, 0, 1, buf, NULL), vLckdErr);
    CHECK(!host_exists(dir, "DenyRanges/.Data.rsrc"));
    set_volume(-1, "Macintosh HD", 0);
    close_path(mine);
    close_path(fork);
    mm_dispose_ptr(buf);
}

static int injected_flush_errno, injected_close_errno;
int __real_fflush(FILE *f);
int __real_fclose(FILE *f);
int __wrap_fflush(FILE *f);
int __wrap_fclose(FILE *f);

int __wrap_fflush(FILE *f) {
    if (!injected_flush_errno || f == stderr || f == stdout) return __real_fflush(f);
    errno = injected_flush_errno;
    return EOF;
}

int __wrap_fclose(FILE *f) {
    int result = __real_fclose(f);
    if (!injected_close_errno) return result;
    errno = injected_close_errno;
    return EOF;
}

#if RT_WINDOWS
enum { refusedWriteError = ioErr, refusedWriteFits = 0 };
static HANDLE write_blocker;

static void refuse_host_growth_beyond(const char *path, long size) {
    write_blocker = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
    CHECK(write_blocker != INVALID_HANDLE_VALUE);
    CHECK(LockFile(write_blocker, (DWORD)size, 0, 0x10000000, 0));
}

static void allow_host_growth(void) { CloseHandle(write_blocker); }

enum { MAX_HOST_DESCRIPTORS = 8192 };
static int spare_descriptors[MAX_HOST_DESCRIPTORS], spare_count;

static void use_up_host_descriptors(void) {
    int fd = 0;
    while (spare_count < MAX_HOST_DESCRIPTORS && (fd = _dup(_fileno(stderr))) >= 0) spare_descriptors[spare_count++] = fd;
    CHECK(fd < 0);
}

static void release_host_descriptors(void) {
    while (spare_count) _close(spare_descriptors[--spare_count]);
}
#else
enum { refusedWriteError = dskFulErr, refusedWriteFits = 2 };
static struct rlimit usual_file_size;

static void refuse_host_growth_beyond(const char *path, long size) {
    signal(SIGXFSZ, SIG_IGN);
    CHECK_EQ(getrlimit(RLIMIT_FSIZE, &usual_file_size), 0);
    struct rlimit limit = {.rlim_cur = (rlim_t)size + refusedWriteFits, .rlim_max = usual_file_size.rlim_max};
    CHECK_EQ(setrlimit(RLIMIT_FSIZE, &limit), 0);
}

static void allow_host_growth(void) { CHECK_EQ(setrlimit(RLIMIT_FSIZE, &usual_file_size), 0); }

static struct rlimit usual_descriptors;

static void use_up_host_descriptors(void) {
    CHECK_EQ(getrlimit(RLIMIT_NOFILE, &usual_descriptors), 0);
    struct rlimit limit = {.rlim_cur = 0, .rlim_max = usual_descriptors.rlim_max};
    CHECK_EQ(setrlimit(RLIMIT_NOFILE, &limit), 0);
}

static void release_host_descriptors(void) { CHECK_EQ(setrlimit(RLIMIT_NOFILE, &usual_descriptors), 0); }
#endif

enum { opFlushFile = 0xA045, opFlushVol = 0xA013, opGetEOF = 0xA011 };

static uint32_t ref_pb(int16_t ref) {
    uint32_t pb = cleared_pb();
    WR16(pb + 24, (uint16_t)ref);
    return pb;
}

static uint32_t mark_of(int16_t ref) {
    uint32_t pb = ref_pb(ref);
    CHECK_EQ(call_pb(opGetFPos, pb, 0), noErr);
    return RD32(pb + 46);
}

static uint32_t logical_eof_of(int16_t ref) {
    uint32_t pb = ref_pb(ref);
    CHECK_EQ(call_pb(opGetEOF, pb, 0), noErr);
    return RD32(pb + 28);
}

static int16_t flush_volume(int16_t vref) {
    uint32_t pb = cleared_pb();
    WR16(pb + 22, (uint16_t)vref);
    return call_pb(opFlushVol, pb, 0);
}

static int16_t write_at_mark(int through_import, int16_t ref, uint32_t buf, int32_t count, uint32_t *moved) {
#if RT_CPU_PPC
    if (through_import) {
        uint32_t countp = new_buf(4);
        WR32(countp, (uint32_t)count);
        int16_t err = (int16_t)call_import("FSWrite", 3, (uint32_t)ref, countp, buf);
        *moved = RD32(countp);
        mm_dispose_ptr(countp);
        return err;
    }
#endif
    return transfer(opWrite, ref, fromMark, 0, count, buf, moved);
}

static void check_refused_write(const char *dir, uint32_t folder, int perm, int resource_fork, int32_t count,
                                int through_import) {
    static int serial;
    char name[32], shown[64], path[1100];
    snprintf(name, sizeof name, "Full %d", ++serial);
    snprintf(shown, sizeof shown, resource_fork ? "FullDisk/.%s.rsrc" : "FullDisk/%s", name);
    snprintf(path, sizeof path, "%s/%s", dir, shown);
    make_file(folder, name, "");
    uint32_t pb = named_pb(folder, name), buf = new_buf(count), moved = 0;
    WR8(pb + 27, perm);
    CHECK_EQ(call_pb(resource_fork ? opHOpenRF : opHOpen, pb, 0), noErr);
    int16_t ref = (int16_t)RD16(pb + 24);
    memcpy(mem + buf, "0123", 4);
    CHECK_EQ(transfer(opWrite, ref, fromStart, 0, 4, buf, NULL), noErr);
    CHECK_EQ(flush_volume(-1), noErr);

    memset(mem + buf, 'x', (size_t)count);
    refuse_host_growth_beyond(path, 4);
    CHECK_EQ(write_at_mark(through_import, ref, buf, count, &moved), refusedWriteError);
    allow_host_growth();
    uint32_t kept = 4 + refusedWriteFits;
    CHECK_EQ(moved, (uint32_t)refusedWriteFits);
    CHECK_EQ(mark_of(ref), kept);
    CHECK_EQ(logical_eof_of(ref), kept);
    CHECK_EQ(transfer(opRead, ref, fromMark, 0, 1, buf, NULL), eofErr);

    memcpy(mem + buf, "done", 4);
    CHECK_EQ(transfer(opWrite, ref, fromStart, kept, 4, buf, NULL), noErr);
    CHECK_EQ(call_pb(opFlushFile, ref_pb(ref), 0), noErr);
    CHECK_EQ(call_pb(opClose, ref_pb(ref), 0), noErr);
    CHECK_EQ(host_size(dir, shown), kept + 4);
    char contents[32];
    host_read(dir, shown, contents, sizeof contents);
    CHECK(!strcmp(contents, refusedWriteFits ? "0123xxdone" : "0123done"));
    mm_dispose_ptr(buf);
}

static void test_write_to_a_full_disk(const char *dir) {
    uint32_t folder = make_folder(2, "FullDisk");
    for (int through_import = 0; through_import <= RT_CPU_PPC; through_import++) {
        for (int resource_fork = 0; resource_fork < 2; resource_fork++) {
            check_refused_write(dir, folder, 0, resource_fork, 4, through_import);
            check_refused_write(dir, folder, 0, resource_fork, 20000, through_import);
            check_refused_write(dir, folder, fsRdWrShPerm, resource_fork, 20000, through_import);
        }
    }
}

static void test_growing_a_file_on_a_full_disk(const char *dir) {
    uint32_t folder = make_folder(2, "FullSetEOF");
    make_file(folder, "Data", "0123");
    int16_t ref = open_path(folder, "Data", 0);
    char path[1100];
    snprintf(path, sizeof path, "%s/FullSetEOF/Data", dir);
    refuse_host_growth_beyond(path, 4);
    uint32_t pb = ref_pb(ref);
    WR32(pb + 28, 20000);
    int16_t err = call_pb(opSetEOF, pb, 0);
    allow_host_growth();
    CHECK_EQ(err, refusedWriteError);
    close_path(ref);
}

static void test_a_lost_host_stream_keeps_failing(const char *dir) {
    uint32_t folder = make_folder(2, "LostStream"), buf = new_buf(8);
    for (int resource_fork = 0; resource_fork < 2; resource_fork++) {
        const char *name = resource_fork ? "Fork" : "Data";
        char path[1100];
        snprintf(path, sizeof path, resource_fork ? "%s/LostStream/.%s.rsrc" : "%s/LostStream/%s", dir, name);
        make_file(folder, name, "");
        uint32_t pb = named_pb(folder, name), moved = 0;
        CHECK_EQ(call_pb(resource_fork ? opHOpenRF : opHOpen, pb, 0), noErr);
        int16_t ref = (int16_t)RD16(pb + 24);
        CHECK_EQ(transfer(opWrite, ref, fromStart, 0, 4, buf, NULL), noErr);

        refuse_host_growth_beyond(path, 4);
        use_up_host_descriptors();
        int16_t err = transfer(opWrite, ref, fromMark, 0, 4, buf, &moved);
        release_host_descriptors();
        allow_host_growth();
        CHECK_EQ(err, refusedWriteError);
        CHECK_EQ(moved, (uint32_t)refusedWriteFits);

        CHECK_EQ(transfer(opRead, ref, fromMark, 0, 1, buf, &moved), ioErr);
        CHECK_EQ(moved, 0u);
        CHECK_EQ(transfer(opWrite, ref, fromMark, 0, 1, buf, &moved), ioErr);
        CHECK_EQ(moved, 0u);
        CHECK_EQ(call_pb(opSetFPos, range_pb(ref, fromStart, 0, 0), 0), ioErr);
        CHECK_EQ(call_pb(opGetEOF, ref_pb(ref), 0), ioErr);
        pb = ref_pb(ref);
        WR32(pb + 28, 2);
        CHECK_EQ(call_pb(opSetEOF, pb, 0), ioErr);
        close_path(ref);
        CHECK_EQ(call_pb(resource_fork ? opHOpenRF : opHOpen, named_pb(folder, name), 0), noErr);
        close_path(ref);
    }
    mm_dispose_ptr(buf);
}

static void test_late_host_errors(const char *dir) {
    uint32_t folder = make_folder(2, "LateErrors"), buf = new_buf(8), moved = 0;
    make_file(folder, "Data", "0123");
    char other_root[1100];
    int16_t other_volume = 0;
    snprintf(other_root, sizeof other_root, "%s/LateErrors", dir);
    CHECK_EQ(file_add_volume("Late", other_root, &other_volume), noErr);
    static const struct { int host, mac; } errors[] = {{ENOSPC, dskFulErr}, {EFBIG, dskFulErr}, {EIO, ioErr}};
    for (int i = 0; i < 3; i++) {
        int16_t ref = open_path(folder, "Data", 0);
        injected_flush_errno = errors[i].host;
        CHECK_EQ(call_pb(opFlushFile, ref_pb(ref), 0), errors[i].mac);
        CHECK_EQ(flush_volume(-1), errors[i].mac);
        CHECK_EQ(flush_volume(other_volume), noErr);
#if RT_CPU_PPC
        CHECK_EQ((int16_t)call_import("FlushVol", 2, 0u, (uint32_t)-1), errors[i].mac);
        CHECK_EQ((int16_t)call_import("PBFlushFileSync", 1, ref_pb(ref)), errors[i].mac);
        uint32_t volume_pb = cleared_pb();
        WR16(volume_pb + 22, (uint16_t)-1);
        CHECK_EQ((int16_t)call_import("PBFlushVolSync", 1, volume_pb), errors[i].mac);
#endif
        injected_flush_errno = 0;
        CHECK_EQ(flush_volume(-1), noErr);

        injected_close_errno = errors[i].host;
        CHECK_EQ(call_pb(opClose, ref_pb(ref), 0), errors[i].mac);
        CHECK_EQ(call_pb(opClose, ref_pb(ref), 0), rfNumErr);
#if RT_CPU_PPC
        injected_close_errno = 0;
        ref = open_path(folder, "Data", 0);
        injected_close_errno = errors[i].host;
        CHECK_EQ((int16_t)call_import("FSClose", 1, (uint32_t)ref), errors[i].mac);
        injected_close_errno = 0;
        ref = open_path(folder, "Data", 0);
        injected_close_errno = errors[i].host;
        CHECK_EQ((int16_t)call_import("PBCloseSync", 1, ref_pb(ref)), errors[i].mac);
#endif
        injected_close_errno = 0;
    }
    int16_t ref = open_path(folder, "Data", 0);
    memcpy(mem + buf, "abcd", 4);
    injected_flush_errno = ENOSPC;
    CHECK_EQ(transfer(opWrite, ref, fromStart, 0, 4, buf, &moved), noErr);
    injected_flush_errno = 0;
    CHECK_EQ(moved, 4u);
    close_path(ref);
    mm_dispose_ptr(buf);
}

static void test_write_to_a_host_read_only_file(const char *dir) {
    uint32_t folder = make_folder(2, "HostReadOnly"), buf = new_buf(8), moved = 9;
    make_file(folder, "Data", "0123");
    char path[1100];
    snprintf(path, sizeof path, "%s/HostReadOnly/Data", dir);
#if RT_WINDOWS
    SetFileAttributesA(path, FILE_ATTRIBUTE_READONLY);
#else
    chmod(path, 0444);
#endif
    FILE *writable = fopen(path, "r+b");
    if (writable) {
        fclose(writable);
    } else {
        int16_t ref = open_path(folder, "Data", 0);
        CHECK_EQ(transfer(opWrite, ref, fromStart, 0, 4, buf, &moved), wrPermErr);
        CHECK_EQ(moved, 0u);
        CHECK_EQ(transfer(opRead, ref, fromStart, 0, 4, buf, NULL), noErr);
        CHECK(!memcmp(mem + buf, "0123", 4));
        close_path(ref);
    }
#if RT_WINDOWS
    SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
#endif
    mm_dispose_ptr(buf);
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
    test_application_file_control_block();
    test_old_traps(argv[1]);
    test_save_dialog_name();
    test_hfs_and_fsdispatch(argv[1]);
    test_deny_modes();
    test_highlevel_dispatch(argv[1]);
    test_range_locks();
    test_file_id_references(argv[1]);
    test_catalog_search();
    test_catalog_search_of_a_large_folder(argv[1]);
    test_volume_information(argv[1]);
    test_calls_a_local_volume_lacks();
    test_software_volume_lock(argv[1]);
    test_data_like_a_resource_fork_is_left_alone(argv[1]);
    test_range_locks_between_deny_mode_paths(argv[1]);
    test_moving_off_a_locked_volume(argv[1]);
    test_catalog_search_positions(argv[1]);
    test_large_folder_entries();
    test_file_ids_stay_unique(argv[1]);
    test_file_ids_run_out(argv[1]);
    test_empty_ranges();
    test_set_eof_keeps_the_mark_of_a_new_resource_fork();
    test_write_to_a_full_disk(argv[1]);
    test_growing_a_file_on_a_full_disk(argv[1]);
    test_a_lost_host_stream_keeps_failing(argv[1]);
    test_late_host_errors(argv[1]);
    test_write_to_a_host_read_only_file(argv[1]);
#if RT_CPU_PPC
    test_ppc_imports(argv[1]);
#endif
    if (failures)
        fprintf(stderr, "file tests: %d failure(s)\n", failures);
    else
        printf("file tests: ok\n");
    return failures ? 1 : 0;
}
