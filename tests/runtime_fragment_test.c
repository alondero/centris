#include <stdio.h>
#include <string.h>
#include "runtime.h"

static int failures;
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

enum { INIT_CODE = 0x10000, MAIN_CODE = 0x10010, INIT_VECTOR = 0x10100, PROGRAM_TOC = 0x10200 };

static uint32_t init_result, block, init_toc;
static int main_ran;
static void init_routine(void) {
    block = ppc.r[3];
    init_toc = ppc.r[2];
    ppc.r[3] = init_result;
}
static void main_routine(void) {
    CHECK_EQ(block != 0, 1);
    main_ran++;
}

const FuncEntry rt_functions[] = {{INIT_CODE, init_routine}, {MAIN_CODE, main_routine}};
const int rt_function_count = 2;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = MAIN_CODE;
const uint8_t rt_rsrc_fork[] = {
    0,0,0,16, 0,0,0,16, 0,0,0,0, 0,0,0,30,
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
    0,0,0,0, 0,0,0,0,
    0,28, 0,30, 0xFF, 0xFF
};
const uint8_t rt_rsrc_fork_end[] = {0};
const uint32_t rt_toc_base = PROGRAM_TOC;
const char *const rt_import_names[] = {"TickCount"};
const int rt_import_count = 1;
const CodeFragment rt_fragment = {.init_vector = INIT_VECTOR};

const RtGame rt_game = {
    .name = "Fragment",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .screen_depth = 8,
};

static void check_init_block(void) {
    for (uint32_t offset = 0; offset < 12; offset += 4) CHECK_EQ(RD32(block + offset), 0);
    CHECK_EQ(RD32(block + 12), 1);
    uint32_t file = RD32(block + 16), name = RD32(block + 28);
    CHECK_EQ(RD32(block + 20), 0);
    CHECK_EQ(RD32(block + 24), 0);
    CHECK_EQ(RD32(block + 32), 0);
    CHECK_EQ(file != 0, 1);
    CHECK_EQ(memcmp(mem + file + 6, "\010Fragment", 9), 0);
    CHECK_EQ((int16_t)RD16(file) < 0, 1);
    CHECK_EQ(RD32(file + 2) != 0, 1);
    CHECK_EQ(memcmp(mem + name, "\010Fragment", 9), 0);
}

int main(int argc, char **argv) {
    rt_init(true, 1, NULL);
    WR32(INIT_VECTOR, INIT_CODE);
    WR32(INIT_VECTOR + 4, PROGRAM_TOC);
    init_result = argc > 1 && !strcmp(argv[1], "fail") ? 0xFFFFFFD5u : 0;
    guest_start();
    check_init_block();
    CHECK_EQ(init_toc, PROGRAM_TOC);
    CHECK_EQ(main_ran, 1);
    if (!failures) printf("fragment tests: ok\n");
    return failures ? 1 : 0;
}
