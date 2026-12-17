/* PowerPC CPU state and helpers used by the statically recompiled code.
 * Memory and Mac Toolbox state are shared with the classic-Mac runtime. */
#pragma once
#include <stdint.h>
#include <string.h>
#include "cpu.h"

typedef struct PPC {
    uint32_t r[32];
    uint64_t f[32];       /* raw IEEE-754 double bit patterns */
    uint32_t lr, ctr;
    uint32_t cr[8];       /* per-field nibble: LT=8 GT=4 EQ=2 SO=1 */
    uint32_t xer_ca, xer_ov, xer_so;
} PPC;

extern PPC ppc;

/* ---- condition register --------------------------------------------------- */
static inline int ppc_cr_bit(int bi) {
    return (ppc.cr[bi >> 2] & (8u >> (bi & 3))) != 0;
}
static inline void ppc_set_cr0(uint32_t res) {
    int32_t s = (int32_t)res;
    ppc.cr[0] = (uint32_t)(s < 0 ? 8 : (s > 0 ? 4 : 2)) | ppc.xer_so;
}
static inline void ppc_set_cr0_signed(uint32_t a, uint32_t b) {
    int32_t x = (int32_t)a, y = (int32_t)b;
    ppc.cr[0] = (uint32_t)(x < y ? 8 : (x > y ? 4 : 2)) | ppc.xer_so;
}
static inline void ppc_set_cr0_unsigned(uint32_t a, uint32_t b) {
    ppc.cr[0] = (uint32_t)(a < b ? 8 : (a > b ? 4 : 2)) | ppc.xer_so;
}
static inline void ppc_set_crf_signed(int bf, uint32_t a, uint32_t b) {
    int32_t x = (int32_t)a, y = (int32_t)b;
    ppc.cr[bf] = (uint32_t)(x < y ? 8 : (x > y ? 4 : 2)) | ppc.xer_so;
}
static inline void ppc_set_crf_unsigned(int bf, uint32_t a, uint32_t b) {
    ppc.cr[bf] = (uint32_t)(a < b ? 8 : (a > b ? 4 : 2)) | ppc.xer_so;
}
static inline void ppc_set_crf_fp(int bf, int lt, int gt, int eq, int so) {
    ppc.cr[bf] = (uint32_t)((lt ? 8u : 0u) | (gt ? 4u : 0u) | (eq ? 2u : 0u) | (so ? 1u : 0u));
}

/* ---- integer arithmetic helpers ------------------------------------------- */
static inline uint32_t ppc_add(uint32_t a, uint32_t b) { return a + b; }
static inline uint32_t ppc_adde(uint32_t a, uint32_t b) {
    uint64_t r = (uint64_t)a + (uint64_t)b + ppc.xer_ca;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_addze(uint32_t a) {
    uint64_t r = (uint64_t)a + ppc.xer_ca;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_subf(uint32_t a, uint32_t b) { return b - a; }
static inline uint32_t ppc_subfc(uint32_t a, uint32_t b) {
    uint32_t r = b - a;
    ppc.xer_ca = (b >= a) ? 1u : 0u;
    return r;
}
static inline uint32_t ppc_subfic(uint32_t a, uint32_t imm) {
    uint32_t r = imm - a;
    ppc.xer_ca = (imm >= a) ? 1u : 0u;
    return r;
}
static inline uint32_t ppc_addic(uint32_t a, uint32_t imm) {
    uint64_t r = (uint64_t)a + (uint64_t)(int64_t)(int16_t)imm;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_mulli(uint32_t a, int32_t imm) {
    return (uint32_t)((int32_t)a * imm);
}
static inline uint32_t ppc_rlwinm(uint32_t v, int sh, int mb, int me) {
    uint32_t rot = sh ? ((v << sh) | (v >> (32 - sh))) : v;
    int lo = 31 - me;   /* first selected bit from LSB side */
    int hi = 31 - mb;   /* last selected bit from LSB side */
    uint32_t lowmask = lo ? ((1u << lo) - 1u) : 0u;
    uint32_t himask = (hi == 31) ? 0xFFFFFFFFu : ((1u << (hi + 1)) - 1u);
    return rot & (himask & ~lowmask);
}
static inline uint32_t ppc_srawi(uint32_t v, int sh) {
    if (sh == 0) { return v; }
    ppc.xer_ca = (v >> (sh - 1)) & 1u;
    return (uint32_t)((int32_t)v >> sh);
}
static inline uint32_t ppc_sraw(uint32_t v, uint32_t amount) {
    uint32_t sh = amount & 0x3Fu;
    if (sh == 0) return v;
    if (sh >= 32) {
        ppc.xer_ca = v >> 31;
        return (uint32_t)((int32_t)v >> 31);
    }
    ppc.xer_ca = (v >> (sh - 1)) & 1u;
    return (uint32_t)((int32_t)v >> sh);
}
static inline uint32_t ppc_cntlzw(uint32_t v) {
    if (!v) return 32;
    uint32_t n = 0;
    while (!(v & 0x80000000u)) { v <<= 1; n++; }
    return n;
}
static inline uint32_t ppc_divw(uint32_t a, uint32_t b, uint32_t pc) {
    if (b == 0) rt_fatal_at(pc, "PPC divide by zero");
    return (uint32_t)((int32_t)a / (int32_t)b);
}
static inline uint32_t ppc_divwu(uint32_t a, uint32_t b, uint32_t pc) {
    if (b == 0) rt_fatal_at(pc, "PPC divide by zero");
    return a / b;
}

/* ---- floating point helpers ----------------------------------------------- */
static inline double ppc_fd(int i) { double d; memcpy(&d, &ppc.f[i], 8); return d; }
static inline void ppc_fs(int i, double d) { memcpy(&ppc.f[i], &d, 8); }
static inline uint64_t ppc_rd64(uint32_t a) {
    return ((uint64_t)RD32(a) << 32) | (uint64_t)RD32(a + 4);
}
static inline void ppc_wr64(uint32_t a, uint64_t v) {
    WR32(a, (uint32_t)(v >> 32));
    WR32(a + 4, (uint32_t)v);
}

/* ---- control transfer and imported Toolbox calls -------------------------- */
void ppc_call_import(unsigned idx);
void ppc_bridge(void (*fn)(uint32_t), const char *sig, char ret);
void ppc_list_imports(FILE *f);
uint32_t ppc_arg(int i);
void ppc_call_tvector(void);
void ppc_call_code(uint32_t addr);
uint32_t ppc_call_proc(uint32_t proc);
