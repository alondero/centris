"""Emit C source for the recompiled PowerPC functions."""


def fname(an, offset):
    """C name of the function at a code-section offset (named by its guest address)."""
    return "fn_%06X" % (an.layout.CODE_BASE + offset)


def emit_insn(ins, an):
    """Return a list of C statement lines for one decoded instruction."""
    op = ins.op
    rd, ra, rb, rs = ins.rd, ins.ra, ins.rb, ins.rs
    out = []

    def cr0():
        out.append("ppc_set_cr0(ppc.r[%d]);" % rd)

    if op == "addi":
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
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op in ("or", "and", "xor"):
        out.append("ppc.r[%d] = ppc.r[%d] %s ppc.r[%d];" % (
            ins.ra, ins.rs, {"or": "|", "and": "&", "xor": "^"}[op], ins.rb))
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op == "cmpw":
        out.append("ppc_set_crf_signed(%d, ppc.r[%d], ppc.r[%d]);" % (ins.bf, ins.ra, ins.rb))
    elif op == "cmplw":
        out.append("ppc_set_crf_unsigned(%d, ppc.r[%d], ppc.r[%d]);" % (ins.bf, ins.ra, ins.rb))
    elif op == "cntlzw":
        out.append("ppc.r[%d] = ppc_cntlzw(ppc.r[%d]);" % (ins.ra, ins.rs))
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op == "extsh":
        out.append("ppc.r[%d] = SX16(ppc.r[%d]);" % (ins.ra, ins.rs))
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op == "extsb":
        out.append("ppc.r[%d] = SX8(ppc.r[%d]);" % (ins.ra, ins.rs))
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op == "srawi":
        out.append("ppc.r[%d] = ppc_srawi(ppc.r[%d], %d);" % (ins.ra, ins.rs, ins.sh))
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op == "sraw":
        out.append("ppc.r[%d] = ppc_sraw(ppc.r[%d], ppc.r[%d]);" % (ins.ra, ins.rs, ins.rb))
        if ins.rc:
            out.append("ppc_set_cr0(ppc.r[%d]);" % ins.ra)
    elif op == "add":
        out.append("ppc.r[%d] = ppc_add(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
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
    elif op == "subf":
        out.append("ppc.r[%d] = ppc_subf(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
        if ins.rc:
            cr0()
    elif op == "subfc":
        out.append("ppc.r[%d] = ppc_subfc(ppc.r[%d], ppc.r[%d]);" % (rd, ra, rb))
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
    elif op == "lha":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.r[%d] = SX16(RD16(ea)); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "stw":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; WR32(ea, ppc.r[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
    elif op == "stwu":
        out.append("{ uint32_t ea = ppc.r[%d] + (uint32_t)(int32_t)%d; WR32(ea, ppc.r[%d]); ppc.r[%d] = ea; }" % (
            ra, ins.simm, rd, ra))
    elif op == "sth":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; WR16(ea, ppc.r[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, rd))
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
    elif op in ("lwzx", "lwzux", "lbzx", "lbzux", "lhzx", "lhax"):
        base = "ppc.r[%d]" % ra if (ra or op.endswith("ux")) else "0u"
        load = {"lwzx": "RD32", "lwzux": "RD32", "lbzx": "RD8", "lbzux": "RD8",
                "lhzx": "RD16", "lhax": None}[op]
        expr = "SX16(RD16(ea))" if load is None else f"{load}(ea)"
        if op.endswith("ux"):
            out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc.r[%d] = %s; ppc.r[%d] = ea; }" % (
                base, rb, rd, expr, ra))
        else:
            out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc.r[%d] = %s; }" % (
                base, rb, rd, expr))
    elif op in ("stwx", "stwux", "stbx", "stbux", "sthx"):
        base = "ppc.r[%d]" % ra if (ra or op.endswith("ux")) else "0u"
        store = {"stwx": "WR32", "stwux": "WR32", "stbx": "WR8", "stbux": "WR8", "sthx": "WR16"}[op]
        if op.endswith("ux"):
            out.append("{ uint32_t ea = %s + ppc.r[%d]; %s(ea, ppc.r[%d]); ppc.r[%d] = ea; }" % (
                base, rb, store, rs, ra))
        else:
            out.append("{ uint32_t ea = %s + ppc.r[%d]; %s(ea, ppc.r[%d]); }" % (
                base, rb, store, rs))
    elif op == "lfd":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc.f[%d] = ppc_rd64(ea); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, ins.frt))
    elif op == "stfd":
        out.append("{ uint32_t ea = (%s) + (uint32_t)(int32_t)%d; ppc_wr64(ea, ppc.f[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", ins.simm, ins.frt))
    elif op == "lfdx":
        out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc.f[%d] = ppc_rd64(ea); }" % (
            "ppc.r[%d]" % ra if ra else "0u", rb, ins.frt))
    elif op == "stfdx":
        out.append("{ uint32_t ea = %s + ppc.r[%d]; ppc_wr64(ea, ppc.f[%d]); }" % (
            "ppc.r[%d]" % ra if ra else "0u", rb, ins.frt))
    elif op == "mflr":
        out.append("ppc.r[%d] = ppc.lr;" % rd)
    elif op == "mtlr":
        out.append("ppc.lr = ppc.r[%d];" % rs)
    elif op == "mtctr":
        out.append("ppc.ctr = ppc.r[%d];" % rs)
    elif op == "b":
        if ins.lk:
            target = ins.addr + ins.li
            ret = an.layout.CODE_BASE + ins.addr + 4
            out.append("ppc.lr = 0x%08Xu;" % ret)
            if target in an.glue:
                out.append("WR32(ppc.r[1] + 20, ppc.r[2]);")
                out.append("ppc_call_import(%du);" % an.glue[target])
            elif target == an.tvector_stub:
                out.append("ppc_call_tvector();")
            elif target in an.entry_set:
                out.append("%s();" % fname(an, target))
            else:
                raise ValueError(f"bl to unknown target {target:06x} at {ins.addr:06x}")
        else:
            out.append("goto L_%06X;" % (ins.addr + ins.li))
    elif op == "bc":
        target = ins.addr + ins.bd
        lab = "L_%06X" % target
        if ins.bo == 12:
            out.append("if (ppc_cr_bit(%d)) goto %s;" % (ins.bi, lab))
        elif ins.bo == 4:
            out.append("if (!ppc_cr_bit(%d)) goto %s;" % (ins.bi, lab))
        elif ins.bo == 16:
            out.append("ppc.ctr--; if (ppc.ctr != 0u) goto %s;" % lab)
        elif ins.bo == 18:
            out.append("ppc.ctr--; if (ppc.ctr == 0u) goto %s;" % lab)
        else:
            raise ValueError(f"unsupported bc BO {ins.bo} at {ins.addr:06x}")
    elif op == "bclr":
        if ins.bo == 20:
            out.append("return;")
        elif ins.bo == 12:
            out.append("if (ppc_cr_bit(%d)) return;" % ins.bi)
        elif ins.bo == 4:
            out.append("if (!ppc_cr_bit(%d)) return;" % ins.bi)
        else:
            raise ValueError(f"unsupported bclr BO {ins.bo} at {ins.addr:06x}")
    elif op == "bcctr":
        targets = an.switches.get(ins.addr)
        if not targets:
            raise ValueError(f"bcctr at {ins.addr:06x} has no switch table")
        lines = ["switch (ppc.ctr) {"]
        for t in sorted(set(targets)):
            lines.append("case 0x%08Xu: goto L_%06X;" % (an.layout.CODE_BASE + t, t))
        lines.append(f'default: rt_fatal("bad switch target %08X at {an.layout.CODE_BASE + ins.addr:06X}", ppc.ctr); break; }}')
        out.append(" ".join(lines))
    elif op == "fmr":
        out.append("ppc.f[%d] = ppc.f[%d];" % (ins.frt, ins.frb))
    elif op == "fneg":
        out.append("ppc.f[%d] = ppc.f[%d] ^ 0x8000000000000000ULL;" % (ins.frt, ins.frb))
    elif op == "fadd":
        out.append("ppc_fs(%d, ppc_fd(%d) + ppc_fd(%d));" % (ins.frt, ins.fra, ins.frb))
    elif op == "fsub":
        out.append("ppc_fs(%d, ppc_fd(%d) - ppc_fd(%d));" % (ins.frt, ins.fra, ins.frb))
    elif op == "fdiv":
        out.append("ppc_fs(%d, ppc_fd(%d) / ppc_fd(%d));" % (ins.frt, ins.fra, ins.frb))
    elif op == "fmul":
        out.append("ppc_fs(%d, ppc_fd(%d) * ppc_fd(%d));" % (ins.frt, ins.fra, ins.frc))
    elif op == "fmadd":
        out.append("ppc_fs(%d, ppc_fd(%d) * ppc_fd(%d) + ppc_fd(%d));" % (
            ins.frt, ins.fra, ins.frc, ins.frb))
    elif op == "fmsub":
        out.append("ppc_fs(%d, ppc_fd(%d) * ppc_fd(%d) - ppc_fd(%d));" % (
            ins.frt, ins.fra, ins.frc, ins.frb))
    elif op == "fnmsub":
        out.append("ppc_fs(%d, -(ppc_fd(%d) * ppc_fd(%d) - ppc_fd(%d)));" % (
            ins.frt, ins.fra, ins.frc, ins.frb))
    elif op == "fnmadd":
        out.append("ppc_fs(%d, -(ppc_fd(%d) * ppc_fd(%d) + ppc_fd(%d)));" % (
            ins.frt, ins.fra, ins.frc, ins.frb))
    elif op == "fctiwz":
        out.append("{ double d = ppc_fd(%d); int32_t v = (int32_t)d; ppc.f[%d] = (uint32_t)v; }" % (
            ins.frb, ins.frt))
    elif op in ("fcmpu", "fcmpo"):
        out.append("{ double fa = ppc_fd(%d), fb = ppc_fd(%d); int unord = (fa != fa) || (fb != fb); ppc_set_crf_fp(%d, !unord && fa < fb, !unord && fa > fb, !unord && fa == fb, unord); }" % (
            ins.fra, ins.frb, ins.bf))
    else:
        raise ValueError(f"no emitter for op {op} at {ins.addr:06x}")
    return out


def emit_function(an, func):
    lines = ["void %s(void) {" % fname(an, func["entry"])]
    labels = an.labels_for(func)
    for ins in func["insns"]:
        if ins.addr in labels:
            lines.append("L_%06X: ;" % ins.addr)
        for line in emit_insn(ins, an):
            lines.append("    " + line)
    lines.append("    return;")
    lines.append("}")
    return "\n".join(lines)
