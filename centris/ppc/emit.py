"""Emit C source for the recompiled PowerPC functions."""
from .analyze import always_leaves

import copy


def fname(an, offset):
    """C name of the function at a code-section offset (named by its guest address)."""
    return "fn_%06X" % (an.layout.CODE_BASE + offset)


_FP_SINGLE = {
    "fadds": "((float)ppc_fd(%(a)d) + (float)ppc_fd(%(b)d))",
    "fsubs": "((float)ppc_fd(%(a)d) - (float)ppc_fd(%(b)d))",
    "fdivs": "((float)ppc_fd(%(a)d) / (float)ppc_fd(%(b)d))",
    "fmuls": "((float)ppc_fd(%(a)d) * (float)ppc_fd(%(c)d))",
    "fmadds": "fmaf((float)ppc_fd(%(a)d), (float)ppc_fd(%(c)d), (float)ppc_fd(%(b)d))",
    "fmsubs": "fmaf((float)ppc_fd(%(a)d), (float)ppc_fd(%(c)d), -(float)ppc_fd(%(b)d))",
    "fnmsubs": "-fmaf((float)ppc_fd(%(a)d), (float)ppc_fd(%(c)d), -(float)ppc_fd(%(b)d))",
    "fnmadds": "-fmaf((float)ppc_fd(%(a)d), (float)ppc_fd(%(c)d), (float)ppc_fd(%(b)d))",
}
_FP_DOUBLE = {
    "fadd": "ppc_fd(%(a)d) + ppc_fd(%(b)d)",
    "fsub": "ppc_fd(%(a)d) - ppc_fd(%(b)d)",
    "fdiv": "ppc_fd(%(a)d) / ppc_fd(%(b)d)",
    "fmul": "ppc_fd(%(a)d) * ppc_fd(%(c)d)",
    "fmadd": "fma(ppc_fd(%(a)d), ppc_fd(%(c)d), ppc_fd(%(b)d))",
    "fmsub": "fma(ppc_fd(%(a)d), ppc_fd(%(c)d), -ppc_fd(%(b)d))",
    "fnmsub": "-fma(ppc_fd(%(a)d), ppc_fd(%(c)d), -ppc_fd(%(b)d))",
    "fnmadd": "-fma(ppc_fd(%(a)d), ppc_fd(%(c)d), ppc_fd(%(b)d))",
}
_CR_LOGIC = {
    "crand": "%s & %s", "crandc": "%s & !%s", "cror": "%s | %s", "crorc": "%s | !%s",
    "crxor": "%s ^ %s", "crnand": "!(%s & %s)", "crnor": "!(%s | %s)", "creqv": "!(%s ^ %s)",
}
_LOAD_PLAIN = {
    "lwzx": "RD32(ea)", "lwzux": "RD32(ea)", "lbzx": "RD8(ea)", "lbzux": "RD8(ea)",
    "lhzx": "RD16(ea)", "lhzux": "RD16(ea)", "lhax": "SX16(RD16(ea))",
    "lhaux": "SX16(RD16(ea))", "lwbrx": "ppc_bswap32(RD32(ea))", "lhbrx": "ppc_bswap16(RD16(ea))",
}
_STORE_PLAIN = {
    "stwx": "WR32(ea, ppc.r[%d])", "stwux": "WR32(ea, ppc.r[%d])", "stbx": "WR8(ea, ppc.r[%d])",
    "stbux": "WR8(ea, ppc.r[%d])", "sthx": "WR16(ea, ppc.r[%d])", "sthux": "WR16(ea, ppc.r[%d])",
    "stwbrx": "WR32(ea, ppc_bswap32(ppc.r[%d]))", "sthbrx": "WR16(ea, ppc_bswap16(ppc.r[%d]))",
}
_ADDENDS = {
    "add": ("ppc.r[%(a)d]", "ppc.r[%(b)d]"),
    "addc": ("ppc.r[%(a)d]", "ppc.r[%(b)d]"),
    "adde": ("ppc.r[%(a)d]", "ppc.r[%(b)d]"),
    "addze": ("ppc.r[%(a)d]", "0u"),
    "addme": ("ppc.r[%(a)d]", "~0u"),
    "subf": ("~ppc.r[%(a)d]", "ppc.r[%(b)d]"),
    "subfc": ("~ppc.r[%(a)d]", "ppc.r[%(b)d]"),
    "subfe": ("~ppc.r[%(a)d]", "ppc.r[%(b)d]"),
    "subfze": ("~ppc.r[%(a)d]", "0u"),
    "subfme": ("~ppc.r[%(a)d]", "~0u"),
    "neg": ("~ppc.r[%(a)d]", "0u"),
}
_CHECKED = {"mullw": "ppc_mullwo", "divw": "ppc_divwo", "divwu": "ppc_divwuo"}
_FP_INDEXED_LOAD = {"lfsx": "ppc_load_f32(ea)", "lfsux": "ppc_load_f32(ea)",
                    "lfdx": "ppc_rd64(ea)", "lfdux": "ppc_rd64(ea)"}
_FP_INDEXED_STORE = {"stfsx": "ppc_store_f32(ea, ppc_fd(%d))", "stfsux": "ppc_store_f32(ea, ppc_fd(%d))",
                     "stfdx": "ppc_wr64(ea, ppc.f[%d])", "stfdux": "ppc_wr64(ea, ppc.f[%d])"}


def emit_insn(ins, an):
    """Return a list of C statement lines for one decoded instruction."""
    op = ins.op
    rd, ra, rb, rs = ins.rd, ins.ra, ins.rb, ins.rs
    out = []

    def cr0():
        out.append("ppc_set_cr0(ppc.r[%d]);" % rd)

    def rc0(reg=None):
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % (ra if reg is None else reg))

    def fatal(what):
        out.append('rt_fatal_at(0x%06Xu, "%s");' % (an.layout.CODE_BASE + ins.addr, what))

    if ins.oe and op in _ADDENDS:
        first, second = (term % {"a": ra, "b": rb} for term in _ADDENDS[op])
        plain = copy.copy(ins)
        plain.oe = plain.rc = 0
        out.append("{ uint32_t first = %s, second = %s; %s ppc_set_add_overflow(first, second, ppc.r[%d]); }" % (
            first, second, " ".join(emit_insn(plain, an)), rd))
        if ins.rc:
            cr0()
    elif ins.oe:
        out.append("ppc.r[%d] = %s(ppc.r[%d], ppc.r[%d]);" % (rd, _CHECKED[op], ra, rb))
        if ins.rc:
            cr0()
    elif op == "addi":
        if ra == 0:
            out.append("ppc.r[%d] = (uint32_t)(int32_t)%d;" % (rd, ins.simm))
        else:
            out.append("ppc.r[%d] = ppc.r[%d] + (uint32_t)(int32_t)%d;" % (rd, ra, ins.simm))
    elif op == "addis":
        val = (ins.uimm << 16) & 0xFFFFFFFF
        if ra == 0:
            out.append("ppc.r[%d] = 0x%08Xu;" % (rd, val))
        else:
            out.append("ppc.r[%d] = ppc.r[%d] + 0x%08Xu;" % (rd, ra, val))
    elif op == "mulli":
        out.append("ppc.r[%d] = ppc_mulli(ppc.r[%d], %d);" % (rd, ra, ins.simm))
    elif op == "subfic":
        out.append("ppc.r[%d] = ppc_subfic(ppc.r[%d], 0x%08Xu);" % (
            rd, ra, (ins.simm & 0xFFFFFFFF)))
    elif op == "addic":
        out.append("ppc.r[%d] = ppc_addic(ppc.r[%d], 0x%08Xu);" % (rd, ra, ins.uimm))
    elif op == "addic.":
        out.append("ppc.r[%d] = ppc_addic(ppc.r[%d], 0x%08Xu);" % (rd, ra, ins.uimm))
        cr0()
    elif op == "cmplwi":
        out.append("ppc_set_crf_unsigned(%d, ppc.r[%d], 0x%08Xu);" % (ins.bf, ra, ins.uimm))
    elif op == "cmpwi":
        out.append("ppc_set_crf_signed(%d, ppc.r[%d], 0x%08Xu);" % (
            ins.bf, ra, ins.simm & 0xFFFFFFFF))
    elif op in ("ori", "oris", "xori", "xoris", "andi.", "andis."):
        dest, src = ins.ra, ins.rd
        mask = ins.uimm if op in ("ori", "xori", "andi.") else (ins.uimm << 16)
        if op.startswith("and"):
            out.append("ppc.r[%d] = ppc.r[%d] & 0x%08Xu;" % (dest, src, mask))
            out.append("ppc_set_cr0(ppc.r[%d]);" % dest)
        elif op.startswith("xor"):
            out.append("ppc.r[%d] = ppc.r[%d] ^ 0x%08Xu;" % (dest, src, mask))
        else:
            out.append("ppc.r[%d] = ppc.r[%d] | 0x%08Xu;" % (dest, src, mask))
    elif op == "rlwinm":
        out.append("ppc.r[%d] = ppc_rlwinm(ppc.r[%d], %d, %d, %d);" % (
            ins.ra, ins.rs, ins.sh, ins.mb, ins.me))
        rc0()
    elif op == "rlwimi":
        out.append("ppc.r[%d] = ppc_rlwimi(ppc.r[%d], ppc.r[%d], %d, %d, %d);" % (
            ins.ra, ins.ra, ins.rs, ins.sh, ins.mb, ins.me))
        rc0()
    elif op == "rlwnm":
        out.append("ppc.r[%d] = ppc_rlwnm(ppc.r[%d], ppc.r[%d], %d, %d);" % (
            ins.ra, ins.rs, ins.rb, ins.mb, ins.me))
        rc0()
    elif op in ("or", "and", "xor"):
        out.append("ppc.r[%d] = ppc.r[%d] %s ppc.r[%d];" % (
            ins.ra, ins.rs, {"or": "|", "and": "&", "xor": "^"}[op], ins.rb))
        rc0()
    elif op in ("andc", "orc", "nand", "nor", "eqv"):
        expr = {
            "andc": "ppc.r[%d] & ~ppc.r[%d]",
            "orc": "ppc.r[%d] | ~ppc.r[%d]",
            "nand": "~(ppc.r[%d] & ppc.r[%d])",
            "nor": "~(ppc.r[%d] | ppc.r[%d])",
            "eqv": "~(ppc.r[%d] ^ ppc.r[%d])",
        }[op] % (rs, rb)
        out.append("ppc.r[%d] = %s;" % (ra, expr))
        rc0()
    elif op == "cmpw":
        out.append("ppc_set_crf_signed(%d, ppc.r[%d], ppc.r[%d]);" % (ins.bf, ins.ra, ins.rb))
    elif op == "cmplw":
        out.append("ppc_set_crf_unsigned(%d, ppc.r[%d], ppc.r[%d]);" % (ins.bf, ins.ra, ins.rb))
    elif op == "cntlzw":
        out.append("ppc.r[%d] = ppc_cntlzw(ppc.r[%d]);" % (ins.ra, ins.rs))
        rc0()
    elif op == "extsh":
        out.append("ppc.r[%d] = SX16(ppc.r[%d]);" % (ins.ra, ins.rs))
        rc0()
    elif op == "extsb":
        out.append("ppc.r[%d] = SX8(ppc.r[%d]);" % (ins.ra, ins.rs))
        rc0()
    elif op == "srawi":
        out.append("ppc.r[%d] = ppc_srawi(ppc.r[%d], %d);" % (ins.ra, ins.rs, ins.sh))
        rc0()
    elif op == "sraw":
        out.append("ppc.r[%d] = ppc_sraw(ppc.r[%d], ppc.r[%d]);" % (ins.ra, ins.rs, ins.rb))
        rc0()
    elif op in ("slw", "srw"):
        out.append("ppc.r[%d] = ppc_%s(ppc.r[%d], ppc.r[%d]);" % (ins.ra, op, ins.rs, ins.rb))
        rc0()
    elif op == "add":
        out.append("ppc.r[%d] = ppc_add(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "addc":
        out.append("ppc.r[%d] = ppc_addc(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "adde":
        out.append("ppc.r[%d] = ppc_adde(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "addze":
        out.append("ppc.r[%d] = ppc_addze(ppc.r[%d]);" % (rd, ra))
        if ins.rc:
            cr0()
    elif op == "addme":
        out.append("ppc.r[%d] = ppc_addme(ppc.r[%d]);" % (rd, ra))
        if ins.rc:
            cr0()
    elif op == "subf":
        out.append("ppc.r[%d] = ppc_subf(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "subfc":
        out.append("ppc.r[%d] = ppc_subfc(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "subfe":
        out.append("ppc.r[%d] = ppc_subfe(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "subfze":
        out.append("ppc.r[%d] = ppc_subfze(ppc.r[%d]);" % (rd, ra))
        if ins.rc:
            cr0()
    elif op == "subfme":
        out.append("ppc.r[%d] = ppc_subfme(ppc.r[%d]);" % (rd, ra))
        if ins.rc:
            cr0()
    elif op == "neg":
        out.append("ppc.r[%d] = 0u - ppc.r[%d];" % (rd, ra))
        if ins.rc:
            cr0()
    elif op == "mullw":
        out.append("ppc.r[%d] = ppc.r[%d] * ppc.r[%d];" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "mulhw":
        out.append("ppc.r[%d] = ppc_mulhw(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "mulhwu":
        out.append("ppc.r[%d] = ppc_mulhwu(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "divw":
        out.append("ppc.r[%d] = ppc_divw(ppc.r[%d], ppc.r[%d], 0x%06Xu);" % (
            rd, ra, rb, an.layout.CODE_BASE + ins.addr))
        if ins.rc:
            cr0()
    elif op == "divwu":
        out.append("ppc.r[%d] = ppc_divwu(ppc.r[%d], ppc.r[%d], 0x%06Xu);" % (
            rd, ra, rb, an.layout.CODE_BASE + ins.addr))
        if ins.rc:
            cr0()
    elif op == "mfcr":
        out.append("ppc.r[%d] = (uint32_t)ppc_get_cr();" % rd)
    elif op == "mtcrf":
        out.append("ppc_set_cr(ppc.r[%d], 0x%02Xu);" % (rs, ins.crm))
    elif op == "mcrxr":
        out.append("ppc.cr[%d] = (ppc.xer_so ? 8u : 0u) | (ppc.xer_ov ? 4u : 0u) | (ppc.xer_ca ? 2u : 0u);" % ins.bf)
        out.append("ppc.xer_so = ppc.xer_ov = ppc.xer_ca = 0u;")
    elif op == "mcrf":
        out.append("ppc.cr[%d] = ppc.cr[%d];" % (ins.bf, ins.bfa))
    elif op in _CR_LOGIC:
        expr = _CR_LOGIC[op] % ("ppc_cr_bit(%d)" % ins.ba, "ppc_cr_bit(%d)" % ins.bb)
        out.append("ppc_set_cr_bit(%d, %s);" % (ins.bt, expr))
    elif op == "mflr":
        out.append("ppc.r[%d] = ppc.lr;" % rd)
    elif op == "mfctr":
        out.append("ppc.r[%d] = ppc.ctr;" % rd)
    elif op == "mtlr":
        out.append("ppc.lr = ppc.r[%d];" % rs)
    elif op == "mtctr":
        out.append("ppc.ctr = ppc.r[%d];" % rs)
    elif op == "mfspr":
        if ins.spr == 1:
            out.append("ppc.r[%d] = (ppc.xer_so ? 0x80000000u : 0u) | (ppc.xer_ov ? 0x40000000u : 0u) | (ppc.xer_ca ? 0x20000000u : 0u) | (ppc.xer_bc & 0x7Fu);" % rd)
        else:
            out.append("ppc.r[%d] = 0u;" % rd)
    elif op == "mtspr":
        if ins.spr == 1:
            out.append("{ uint32_t v = ppc.r[%d]; ppc.xer_so = (v >> 31) & 1u; ppc.xer_ov = (v >> 30) & 1u; ppc.xer_ca = (v >> 29) & 1u; ppc.xer_bc = v & 0x7Fu; }" % rs)
    elif op == "mfsr":
        out.append("ppc.r[%d] = ppc_sr_get(%du);" % (rd, ins.sr))
    elif op == "mtsr":
        out.append("ppc_sr_set(%du, ppc.r[%d]);" % (ins.sr, rs))
    elif op == "mfsrin":
        out.append("ppc.r[%d] = ppc_sr_get(ppc.r[%d] >> 28);" % (rd, rb))
    elif op == "mtsrin":
        out.append("ppc_sr_set(ppc.r[%d] >> 28, ppc.r[%d]);" % (rb, rs))
    elif op == "mftb":
        if ins.tbr == 269:
            out.append("ppc.r[%d] = 0u;" % rd)
        else:
            out.append("ppc.r[%d] = ppc_time_base();" % rd)
    elif op == "mfmsr":
        out.append("ppc.r[%d] = 0x00001000u;" % rd)
    elif op == "mtmsr" or op in ("dcbf", "dcbi", "dcbst", "dcbt", "dcbtst", "icbi", "sync", "eieio",
                                 "isync", "tlbie", "tlbia", "tlbsync"):
        pass
    elif op == "dcbz":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ uint32_t ea = ((%s) + ppc.r[%d]) & ~31u; for (int i = 0; i < 32; i++) WR8(ea + (uint32_t)i, 0); }" % (
            base, rb))
    elif op == "lwz":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.r[%d] = RD32(ea); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "lwzu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; ppc.r[%d] = RD32(ea); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "lbz":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.r[%d] = RD8(ea); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "lbzu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; ppc.r[%d] = RD8(ea); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "lhz":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.r[%d] = RD16(ea); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "lhzu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; ppc.r[%d] = RD16(ea); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "lha":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.r[%d] = SX16(RD16(ea)); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "lhau":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; ppc.r[%d] = SX16(RD16(ea)); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "stw":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; WR32(ea, ppc.r[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "stwu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; WR32(ea, ppc.r[%d]); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "sth":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; WR16(ea, ppc.r[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "sthu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; WR16(ea, ppc.r[%d]); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "stb":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; WR8(ea, ppc.r[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "stbu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; WR8(ea, ppc.r[%d]); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "lmw":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; for (int i = %d; i < 32; i++) ppc.r[i] = RD32(ea + 4u * (uint32_t)(i - %d)); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd, rd))
    elif op == "stmw":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; for (int i = %d; i < 32; i++) WR32(ea + 4u * (uint32_t)(i - %d), ppc.r[i]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd, rd))
    elif op in _LOAD_PLAIN:
        base = "ppc.r[%d]" % ra if ra else "0u"
        if op.endswith("ux"):
            out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc.r[%d] = %s; ppc.r[%d] = ea; }" % (
                base, rb, rd, _LOAD_PLAIN[op], ra))
        else:
            out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc.r[%d] = %s; }" % (
                base, rb, rd, _LOAD_PLAIN[op]))
    elif op in _STORE_PLAIN:
        base = "ppc.r[%d]" % ra if ra else "0u"
        if op.endswith("ux"):
            out.append("{ uint32_t ea = %s + ppc.r[%d]; %s; ppc.r[%d] = ea; }" % (
                base, rb, _STORE_PLAIN[op] % rs, ra))
        else:
            out.append("{ uint32_t ea = %s + ppc.r[%d]; %s; }" % (
                base, rb, _STORE_PLAIN[op] % rs))
    elif op == "lwarx":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc.r[%d] = ppc_lwarx(ea); }" % (base, rb, rd))
    elif op == "stwcx.":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc_stwcx(ea, ppc.r[%d]); }" % (
            base, rb, rs))
    elif op == "lswx":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc_lsw(ea, %d, ppc.xer_bc & 0x7Fu); }" % (base, rb, rd))
    elif op == "lswi":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ ppc_lsw(%s, %d, %du); }" % (base, rd, rb if rb else 32))
    elif op == "stswx":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc_stsw(ea, %d, ppc.xer_bc & 0x7Fu); }" % (base, rb, rs))
    elif op == "stswi":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ ppc_stsw(%s, %d, %du); }" % (base, rs, rb if rb else 32))
    elif op in ("lfs", "lfsu", "lfdu"):
        base = "ppc.r[%d]" % ra if ra else "0u"
        if op == "lfdu":
            store = "ppc.f[%d] = ppc_rd64(ea)" % ins.frt
        else:
            store = "ppc_fs(%d, ppc_load_f32(ea))" % ins.frt
        upd = " ppc.r[%d] = ea;" % ra if op.endswith("u") else ""
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; %s;%s }" % (
            base, ins.simm, store, upd))
    elif op == "lfd":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.f[%d] = ppc_rd64(ea); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, ins.frt))
    elif op in ("stfs", "stfsu", "stfdu"):
        base = "ppc.r[%d]" % ra if ra else "0u"
        store = "ppc_wr64(ea, ppc.f[%d])" % ins.frt if op == "stfdu" else "ppc_store_f32(ea, ppc_fd(%d))" % ins.frt
        upd = " ppc.r[%d] = ea;" % ra if op.endswith("u") else ""
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; %s;%s }" % (
            base, ins.simm, store, upd))
    elif op == "stfd":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc_wr64(ea, ppc.f[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, ins.frt))
    elif op == "stfiwx":
        base = "ppc.r[%d]" % ra if ra else "0u"
        out.append("{ uint32_t ea = %s + ppc.r[%d]; WR32(ea, (uint32_t)ppc.f[%d]); }" % (
            base, rb, ins.frt))
    elif op in _FP_INDEXED_LOAD:
        base = "ppc.r[%d]" % ra if ra else "0u"
        upd = " ppc.r[%d] = ea;" % ra if op.endswith("ux") else ""
        store = ("ppc_fs(%d, %s)" % (ins.frt, _FP_INDEXED_LOAD[op])
                 if op.startswith("lfs") else "ppc.f[%d] = %s" % (ins.frt, _FP_INDEXED_LOAD[op]))
        out.append("{ uint32_t ea = %s + ppc.r[%d]; %s;%s }" % (
            base, rb, store, upd))
    elif op in _FP_INDEXED_STORE:
        base = "ppc.r[%d]" % ra if ra else "0u"
        upd = " ppc.r[%d] = ea;" % ra if op.endswith("ux") else ""
        out.append("{ uint32_t ea = %s + ppc.r[%d]; %s;%s }" % (
            base, rb, _FP_INDEXED_STORE[op] % ins.frt, upd))
    elif op == "b":
        target = (ins.li - an.layout.CODE_BASE) if ins.aa else (ins.addr + ins.li)
        if ins.lk:
            ret = an.layout.CODE_BASE + ins.addr + 4
            out.append("ppc.lr = 0x%08Xu;" % ret)
            if target == ins.addr + 4:
                pass
            elif target in an.glue:
                out.append("WR32(ppc.r[1] + 20, ppc.r[2]);")
                out.append("ppc_call_import(%du);" % an.glue[target])
            elif target == an.tvector_stub:
                out.append("ppc_call_tvector();")
            elif target in an.entry_set:
                out.append("%s();" % fname(an, target))
            else:
                raise ValueError(f"bl to unknown target {target:06x} at {ins.addr:06x}")
        else:
            out.append("goto L_%06X;" % target)
    elif op == "bc":
        target = (ins.bd - an.layout.CODE_BASE) if ins.aa else (ins.addr + ins.bd)
        lab = "L_%06X" % target
        if ins.lk:
            ret = an.layout.CODE_BASE + ins.addr + 4
            if target == ins.addr + 4:
                body = "ppc.lr = 0x%08Xu;" % ret
            elif target in an.glue:
                body = "ppc.lr = 0x%08Xu; WR32(ppc.r[1] + 20, ppc.r[2]); ppc_call_import(%du);" % (ret, an.glue[target])
            elif target == an.tvector_stub:
                body = "ppc.lr = 0x%08Xu; ppc_call_tvector();" % ret
            elif target in an.entry_set:
                body = "ppc.lr = 0x%08Xu; %s();" % (ret, fname(an, target))
            else:
                raise ValueError(f"bcl to unknown target {target:06x} at {ins.addr:06x}")
            if ins.bo == 12:
                out.append("if (ppc_cr_bit(%d)) { %s }" % (ins.bi, body))
            elif ins.bo == 4:
                out.append("if (!ppc_cr_bit(%d)) { %s }" % (ins.bi, body))
            elif ins.bo == 16:
                out.append("ppc.ctr--; if (ppc.ctr != 0u) { %s }" % body)
            elif ins.bo == 18:
                out.append("ppc.ctr--; if (ppc.ctr == 0u) { %s }" % body)
            else:
                out.append("if (ppc_branch_cond(%d, %d)) { %s }" % (ins.bo, ins.bi, body))
        elif ins.bo == 12:
            out.append("if (ppc_cr_bit(%d)) goto %s;" % (ins.bi, lab))
        elif ins.bo == 4:
            out.append("if (!ppc_cr_bit(%d)) goto %s;" % (ins.bi, lab))
        elif ins.bo == 16:
            out.append("ppc.ctr--; if (ppc.ctr != 0u) goto %s;" % lab)
        elif ins.bo == 18:
            out.append("ppc.ctr--; if (ppc.ctr == 0u) goto %s;" % lab)
        else:
            out.append("if (ppc_branch_cond(%d, %d)) goto %s;" % (ins.bo, ins.bi, lab))
    elif op == "bclr":
        if ins.lk:
            ret = an.layout.CODE_BASE + ins.addr + 4
            body = "uint32_t t = ppc.lr; ppc.lr = 0x%08Xu; ppc_call_code(t);" % ret
            if ins.bo == 20:
                out.append("{ %s }" % body)
            elif ins.bo == 12:
                out.append("if (ppc_cr_bit(%d)) { %s }" % (ins.bi, body))
            elif ins.bo == 4:
                out.append("if (!ppc_cr_bit(%d)) { %s }" % (ins.bi, body))
            else:
                out.append("if (ppc_branch_cond(%d, %d)) { %s }" % (ins.bo, ins.bi, body))
        elif ins.bo == 20:
            out.append("return;")
        elif ins.bo == 12:
            out.append("if (ppc_cr_bit(%d)) return;" % ins.bi)
        elif ins.bo == 4:
            out.append("if (!ppc_cr_bit(%d)) return;" % ins.bi)
        else:
            out.append("if (ppc_branch_cond(%d, %d)) return;" % (ins.bo, ins.bi))
    elif op == "bcctr":
        targets = an.switches.get(ins.addr)
        cond = "(%d & 16) ? 1 : (ppc_cr_bit(%d) == ((%d & 8) != 0))" % (ins.bo, ins.bi, ins.bo)
        if ins.lk:
            ret = an.layout.CODE_BASE + ins.addr + 4
            body = "uint32_t t = ppc.ctr; ppc.lr = 0x%08Xu; ppc_call_code(t);" % ret
            if ins.bo == 20:
                out.append("{ %s }" % body)
            elif ins.bo == 12:
                out.append("if (ppc_cr_bit(%d)) { %s }" % (ins.bi, body))
            elif ins.bo == 4:
                out.append("if (!ppc_cr_bit(%d)) { %s }" % (ins.bi, body))
            else:
                out.append("if (%s) { %s }" % (cond, body))
        elif targets is None:
            out.append("{ int cond = %s; if (cond) { uint32_t t = ppc.ctr; ppc_call_code(t); return; } }" % cond)
        else:
            lines = ["switch (ppc.ctr) {"]
            for t in sorted(set(targets)):
                lines.append("case 0x%08Xu: goto L_%06X;" % (an.layout.CODE_BASE + t, t))
            lines.append(f'default: rt_fatal("bad switch target %08X at {an.layout.CODE_BASE + ins.addr:06X}", ppc.ctr); break; }}')
            out.append(" ".join(lines))
    elif op in ("sc", "rfi", "eciwx", "ecowx"):
        fatal(op.upper())
    elif op in ("tw", "twi"):
        other = "ppc.r[%d]" % rb if op == "tw" else "0x%08Xu" % (ins.simm & 0xFFFFFFFF)
        out.append("{ uint32_t ua = ppc.r[%d], ub = %s; int32_t sa = (int32_t)ua, sb = (int32_t)ub; "
                   "if (((%du & 16u) && sa < sb) || ((%du & 8u) && sa > sb) || ((%du & 4u) && sa == sb) || "
                   "((%du & 2u) && ua < ub) || ((%du & 1u) && ua > ub)) rt_fatal_at(0x%06Xu, \"TW\"); }" % (
                       ra, other, ins.to, ins.to, ins.to, ins.to, ins.to, an.layout.CODE_BASE + ins.addr))
    elif op == "fmr":
        out.append("ppc.f[%d] = ppc.f[%d];" % (ins.frt, ins.frb))
    elif op == "fneg":
        out.append("ppc.f[%d] = ppc.f[%d] ^ 0x8000000000000000ULL;" % (ins.frt, ins.frb))
    elif op == "fabs":
        out.append("ppc.f[%d] = ppc.f[%d] & 0x7FFFFFFFFFFFFFFFULL;" % (ins.frt, ins.frb))
    elif op == "fnabs":
        out.append("ppc.f[%d] = ppc.f[%d] | 0x8000000000000000ULL;" % (ins.frt, ins.frb))
    elif op == "frsp":
        out.append("ppc_fs(%d, (double)(float)ppc_fd(%d));" % (ins.frt, ins.frb))
    elif op == "fsqrt":
        out.append("ppc_fs(%d, sqrt(ppc_fd(%d)));" % (ins.frt, ins.frb))
    elif op == "fsqrts":
        out.append("ppc_fs(%d, (double)sqrtf((float)ppc_fd(%d)));" % (ins.frt, ins.frb))
    elif op == "fctiw":
        out.append("{ double d = nearbyint(ppc_fd(%d)); uint32_t v = d != d ? 0x80000000u : "
                   "(d >= 2147483648.0 ? 0x7FFFFFFFu : (d < -2147483648.0 ? 0x80000000u : (uint32_t)(int32_t)d)); "
                   "ppc.f[%d] = v; }" % (ins.frb, ins.frt))
    elif op == "fctiwz":
        out.append("{ double d = ppc_fd(%d); uint32_t v = d != d ? 0x80000000u : "
                   "(d >= 2147483648.0 ? 0x7FFFFFFFu : (d < -2147483648.0 ? 0x80000000u : (uint32_t)(int32_t)d)); "
                   "ppc.f[%d] = v; }" % (ins.frb, ins.frt))
    elif op == "fsel":
        out.append("ppc_fs(%d, (ppc_fd(%d) >= 0.0) ? ppc_fd(%d) : ppc_fd(%d));" % (
            ins.frt, ins.fra, ins.frc, ins.frb))
    elif op == "fres":
        out.append("ppc_fs(%d, (double)(1.0f / (float)ppc_fd(%d)));" % (ins.frt, ins.frb))
    elif op == "frsqrte":
        out.append("ppc_fs(%d, (double)(1.0f / sqrtf((float)ppc_fd(%d))));" % (ins.frt, ins.frb))
    elif op == "mffs":
        out.append("ppc.f[%d] = ppc_mffs_value();" % ins.frt)
    elif op == "mtfsf":
        mask = 0
        for i in range(8):
            if ins.flm & (0x80 >> i):
                mask |= 0xF << (28 - 4 * i)
        out.append("ppc.fpscr = (ppc.fpscr & ~0x%08Xu) | (((uint32_t)ppc.f[%d]) & 0x%08Xu);" % (
            mask, ins.frb, mask))
    elif op == "mcrfs":
        sh = 28 - 4 * ins.bfa
        out.append("ppc.cr[%d] = (ppc.fpscr >> %d) & 0xFu;" % (ins.bf, sh))
        if ins.bfa <= 2:
            out.append("ppc.fpscr &= ~(0xFu << %d);" % sh)
        elif ins.bfa == 3:
            out.append("ppc.fpscr &= ~(0x8u << %d);" % sh)
    elif op == "mtfsfi":
        sh = 28 - 4 * ins.bf
        out.append("ppc.fpscr = (ppc.fpscr & ~(0xFu << %d)) | ((0x%Xu) << %d);" % (
            sh, ins.uimm & 0xF, sh))
    elif op == "mtfsb0":
        out.append("ppc.fpscr &= ~(1u << (31 - %d));" % (ins.frt & 31))
    elif op == "mtfsb1":
        out.append("ppc.fpscr |= (1u << (31 - %d));" % (ins.frt & 31))
    elif op in _FP_DOUBLE or op in _FP_SINGLE:
        frt, fra, frb, frc = ins.frt, ins.fra, ins.frb, ins.frc
        if op in _FP_SINGLE:
            expr = _FP_SINGLE[op] % {"a": fra, "b": frb, "c": frc}
        else:
            expr = _FP_DOUBLE[op] % {"a": fra, "b": frb, "c": frc}
        out.append("ppc_fs(%d, %s);" % (frt, expr))
        if ins.rc:
            out.append("{ double rv = ppc_fd(%d); ppc_set_crf_fp(1, rv < 0.0, rv > 0.0, rv == 0.0, 0); }" % frt)
    elif op in ("fcmpu", "fcmpo"):
        out.append("{ double fa = ppc_fd(%d), fb = ppc_fd(%d); int unord = (fa != fa) || (fb != fb); ppc_set_crf_fp(%d, !unord && fa < fb, !unord && fa > fb, !unord && fa == fb, unord); }" % (
            ins.fra, ins.frb, ins.bf))
    else:
        raise ValueError(f"no emitter for op {op} at {ins.addr:06x}")
    return out


def _tail_call(an, target):
    """What a branch to the start of another function, or to linker glue, does: whatever returns from there
    returns to this function's caller."""
    if target in an.glue:
        return "WR32(ppc.r[1] + 20, ppc.r[2]); ppc_call_import(%du); return;" % an.glue[target]
    if target == an.tvector_stub:
        return "ppc_call_tvector(); return;"
    return "%s(); return;" % fname(an, target)


def _emit_leaving_branch(an, ins, target):
    call = _tail_call(an, target)
    if ins.op == "b":
        return call
    return "if (ppc_branch_cond(%d, %d)) { %s }" % (ins.bo, ins.bi, call)


def emit_function(an, func):
    lines = ["void %s(void) {" % fname(an, func["entry"])]
    labels = an.labels_for(func)
    insns = func["insns"]
    if func["entry"] != insns[0].addr:
        lines.append("    goto L_%06X;" % func["entry"])
    for ins in insns:
        if ins.addr in labels:
            lines.append("L_%06X: ;" % ins.addr)
        target = an.leaving_target(ins, func)
        for line in emit_insn(ins, an) if target is None else [_emit_leaving_branch(an, ins, target)]:
            lines.append("    " + line)
    if not always_leaves(insns[-1]) and func["end"] in an.entry_set:
        lines.append("    " + _tail_call(an, func["end"]))
    lines.append("    return;")
    lines.append("}")
    return "\n".join(lines)
