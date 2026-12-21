/* PowerPC CPU state and helpers used by the statically recompiled code.
 * Memory and Mac Toolbox state are shared with the classic-Mac runtime. */
#pragma once
#include <stdint.h>
#include <string.h>
#include "cpu.h"

typedef struct PPC {
    uint32_t r[32];
    uint64_t f[32];       /* raw IEEE-754 double bit patterns (single values widened) */
    uint32_t lr, ctr;
    uint32_t cr[8];       /* per-field nibble: LT=8 GT=4 EQ=2 SO=1 */
    uint32_t xer_ca, xer_ov, xer_so;
    uint32_t xer_bc;      /* XER[25:31] byte count for lswx/stswx */
    uint32_t fpscr;       /* modelled for mffs/mtfsf/mtfsb0/mtfsb1 */
    uint32_t sr[16];      /* segment registers for mfsr/mtsr/mfsrin/mtsrin */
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
static inline void ppc_set_cr_bit(int bi, int v) {
    uint32_t mask = 8u >> (bi & 3);
    if (v) ppc.cr[bi >> 2] |= mask; else ppc.cr[bi >> 2] &= ~mask;
}
static inline int ppc_get_cr(void) {
    return (int)((ppc.cr[0] << 28) | (ppc.cr[1] << 24) | (ppc.cr[2] << 20) | (ppc.cr[3] << 16) |
                 (ppc.cr[4] << 12) | (ppc.cr[5] << 8) | (ppc.cr[6] << 4) | ppc.cr[7]);
}
static inline void ppc_set_cr(uint32_t v, uint32_t crm) {
    for (int i = 0; i < 8; i++)
        if (crm & (0x80u >> i)) ppc.cr[i] = (v >> (28 - 4 * i)) & 0xFu;
}
/* Evaluate a bc/bclr/bcctr BO field (hint bits are ignored). */
static inline int ppc_branch_cond(int bo, int bi) {
    int cond = (bo & 16) ? 1 : (ppc_cr_bit(bi) == ((bo & 8) != 0));
    if (!(bo & 4)) {
        ppc.ctr--;
        cond = cond && (((ppc.ctr == 0) ? 1 : 0) == ((bo & 2) ? 1 : 0));
    }
    return cond;
}

/* ---- segment registers ---------------------------------------------------- */
static inline uint32_t ppc_sr_get(uint32_t n) { return ppc.sr[n & 15u]; }
static inline void ppc_sr_set(uint32_t n, uint32_t v) { ppc.sr[n & 15u] = v; }

/* ---- integer arithmetic helpers ------------------------------------------- */
static inline uint32_t ppc_add(uint32_t a, uint32_t b) { return a + b; }
static inline uint32_t ppc_addc(uint32_t a, uint32_t b) {
    uint64_t r = (uint64_t)a + (uint64_t)b;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_addme(uint32_t a) {
    uint64_t r = (uint64_t)a + 0xFFFFFFFFu + ppc.xer_ca;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_subfe(uint32_t a, uint32_t b) {
    uint64_t r = (uint64_t)(uint32_t)(~a) + (uint64_t)b + ppc.xer_ca;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_subfze(uint32_t a) {
    uint64_t r = (uint64_t)(uint32_t)(~a) + ppc.xer_ca;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_subfme(uint32_t a) {
    uint64_t r = (uint64_t)(uint32_t)(~a) + 0xFFFFFFFFu + ppc.xer_ca;
    ppc.xer_ca = (uint32_t)(r >> 32);
    return (uint32_t)r;
}
static inline uint32_t ppc_mulhw(uint32_t a, uint32_t b) {
    return (uint32_t)(((int64_t)(int32_t)a * (int64_t)(int32_t)b) >> 32);
}
static inline uint32_t ppc_mulhwu(uint32_t a, uint32_t b) {
    return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32);
}
static inline uint32_t ppc_slw(uint32_t v, uint32_t amount) {
    uint32_t n = amount & 0x3Fu;   /* bits 26-31 */
    return n >= 32u ? 0u : (v << n);
}
static inline uint32_t ppc_srw(uint32_t v, uint32_t amount) {
    uint32_t n = amount & 0x3Fu;
    return n >= 32u ? 0u : (v >> n);
}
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
static inline uint32_t ppc_rotl(uint32_t v, int sh) {
    sh &= 31;
    return sh ? ((v << sh) | (v >> (32 - sh))) : v;
}
/* Mask of the bits numbered mb..me inclusive, counting from the most significant bit. */
static inline uint32_t ppc_mask(int mb, int me) {
    uint32_t hi = 0xFFFFFFFFu << (31 - me);
    uint32_t lo = mb ? (0xFFFFFFFFu >> mb) : 0xFFFFFFFFu;
    return mb <= me ? (hi & lo) : (hi | lo);
}
static inline uint32_t ppc_rlwinm(uint32_t v, int sh, int mb, int me) {
    return ppc_rotl(v, sh) & ppc_mask(mb, me);
}
static inline uint32_t ppc_rlwimi(uint32_t v, uint32_t rs, int sh, int mb, int me) {
    uint32_t mask = ppc_mask(mb, me);
    return (v & ~mask) | (ppc_rotl(rs, sh) & mask);
}
static inline uint32_t ppc_rlwnm(uint32_t rs, uint32_t rb, int mb, int me) {
    return ppc_rotl(rs, (int)(rb & 31u)) & ppc_mask(mb, me);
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
static inline uint32_t ppc_bswap32(uint32_t v) {
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
}
static inline uint32_t ppc_bswap16(uint32_t v) {
    return ((v & 0x00FFu) << 8) | ((v & 0xFF00u) >> 8);
}
/* lsw/stsw: move n bytes between memory and consecutive registers starting at reg. */
static inline void ppc_lsw(uint32_t ea, int reg, uint32_t n) {
    if (n == 0) return;
    uint32_t limit = 32u - (uint32_t)reg;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w = i >> 2;
        if (w >= limit) break;
        if ((i & 3u) == 0) ppc.r[reg + w] = 0;
        ppc.r[reg + w] |= RD8(ea + i) << (8u * (3u - (i & 3u)));
    }
}
static inline void ppc_stsw(uint32_t ea, int reg, uint32_t n) {
    uint32_t limit = 32u - (uint32_t)reg;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t w = i >> 2;
        if (w >= limit) break;
        WR8(ea + i, (ppc.r[reg + w] >> (8u * (3u - (i & 3u)))) & 0xFFu);
    }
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
static inline uint32_t ppc_rd32f_bits(uint32_t a) { return RD32(a); }
static inline double ppc_load_f32(uint32_t a) {
    uint32_t u = RD32(a);
    float f;
    memcpy(&f, &u, 4);
    return (double)f;
}
static inline void ppc_store_f32(uint32_t a, double d) {
    float f = (float)d;
    uint32_t u;
    memcpy(&u, &f, 4);
    WR32(a, u);
}
static inline uint64_t ppc_mffs_value(void) {
    return 0xFFF8000000000000ULL | (uint64_t)ppc.fpscr;
}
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
/* Deterministic time base (virtual time in headless runs) for mftb. */
uint32_t ppc_time_base(void);
