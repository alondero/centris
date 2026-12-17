"""Motorola 68000 (plus the 68020 bits Aztec C emits) instruction decoder.

Produces Insn objects describing semantics for the C emitter rather than text.
"""


class DecodeError(Exception):
    pass


CONDS = ["t", "f", "hi", "ls", "cc", "cs", "ne", "eq", "vc", "vs", "pl", "mi", "ge", "lt", "gt", "le"]


class EA:
    """Effective address.

    mode: dn an ind pi pd d16 idx aw al pcd pci imm
    """
    __slots__ = ("addr", "disp", "full", "imm", "mode", "reg", "xlong", "xreg", "xscale")

    def __init__(self, mode, reg=0, disp=0, xreg=None, xlong=False, xscale=1, addr=None, imm=None):
        self.mode, self.reg, self.disp = mode, reg, disp
        self.xreg, self.xlong, self.xscale = xreg, xlong, xscale
        self.addr, self.imm = addr, imm
        self.full = None

    def is_mem(self):
        return self.mode not in ("dn", "an", "imm")

    def __repr__(self):
        m = self.mode
        if m == "dn":
            return f"d{self.reg}"
        if m == "an":
            return f"a{self.reg}"
        if m == "ind":
            return f"(a{self.reg})"
        if m == "pi":
            return f"(a{self.reg})+"
        if m == "pd":
            return f"-(a{self.reg})"
        if m == "d16":
            return f"{self.disp}(a{self.reg})"
        if m == "idx":
            return f"{self.disp}(a{self.reg},{self.xreg}{'.l' if self.xlong else '.w'}*{self.xscale})"
        if m in ("aw", "al"):
            return f"${self.addr:x}"
        if m == "pcd":
            return f"${self.addr:x}(pc)"
        if m == "pci":
            return f"${self.addr:x}(pc,{self.xreg})"
        if m == "imm":
            return f"#${self.imm:x}"
        return m


class Insn:
    __slots__ = ("addr", "cond", "dst", "extra", "length", "op", "src", "sz", "target")

    def __init__(self, addr, op, sz=None, src=None, dst=None, cond=None, target=None, extra=None):
        self.addr, self.op, self.sz, self.src, self.dst = addr, op, sz, src, dst
        self.cond, self.target, self.extra = cond, target, extra
        self.length = 0

    def __repr__(self):
        s = f"{self.addr:06x}: {self.op}"
        if self.sz:
            s += "." + {1: "b", 2: "w", 4: "l"}[self.sz]
        if self.cond:
            s += " " + self.cond
        ops = [repr(x) for x in (self.src, self.dst) if x is not None]
        if self.target is not None:
            ops.append(f"->${self.target:x}")
        if self.extra is not None:
            ops.append(f"[{self.extra}]")
        return s + " " + ", ".join(ops)


def s8(v):
    return v - 0x100 if v & 0x80 else v


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def s32(v):
    return v - 0x100000000 if v & 0x80000000 else v


class Decoder:
    def __init__(self, read16):
        """read16(addr) -> int or None if outside code"""
        self.read16 = read16

    def _w(self):
        v = self.read16(self.pos)
        if v is None:
            raise DecodeError(f"read outside code at {self.pos:x}")
        self.pos += 2
        return v

    def _l(self):
        hi = self._w()
        return (hi << 16) | self._w()

    def ea(self, mode, reg, sz):
        if mode == 0:
            return EA("dn", reg)
        if mode == 1:
            return EA("an", reg)
        if mode == 2:
            return EA("ind", reg)
        if mode == 3:
            return EA("pi", reg)
        if mode == 4:
            return EA("pd", reg)
        if mode == 5:
            return EA("d16", reg, disp=s16(self._w()))
        if mode == 6:
            return self._index(EA("idx", reg))
        if reg == 0:
            return EA("aw", addr=s16(self._w()) & 0xFFFFFFFF)
        if reg == 1:
            return EA("al", addr=self._l())
        if reg == 2:
            base = self.pos
            return EA("pcd", addr=(base + s16(self._w())) & 0xFFFFFFFF)
        if reg == 3:
            base = self.pos
            e = self._index(EA("pci"))
            e.addr = (base + e.disp) & 0xFFFFFFFF
            return e
        if reg == 4:
            if sz == 1:
                return EA("imm", imm=self._w() & 0xFF)
            if sz == 2:
                return EA("imm", imm=self._w())
            if sz == 4:
                return EA("imm", imm=self._l())
            raise DecodeError("imm without size")
        raise DecodeError(f"bad ea mode 7 reg {reg}")

    def _index(self, e):
        ext = self._w()
        e.xreg = ("a" if ext & 0x8000 else "d") + str((ext >> 12) & 7)
        e.xlong = bool(ext & 0x800)
        e.xscale = 1 << ((ext >> 9) & 3)
        if ext & 0x100:
            # 68020 full-format extension word
            bs, is_, bdsz, iis = (ext >> 7) & 1, (ext >> 6) & 1, (ext >> 4) & 3, ext & 7
            bd = 0
            if bdsz == 2:
                bd = s16(self._w())
            elif bdsz == 3:
                bd = s32(self._l())
            od = 0
            if iis in (2, 6):
                od = s16(self._w())
            elif iis in (3, 7):
                od = s32(self._l())
            e.disp = bd
            e.full = (bs, is_, iis, od)
            if is_:
                e.xreg = None
            if bs and e.mode == "idx":
                e.mode = "absidx"
        else:
            e.disp = s8(ext & 0xFF)
        return e

    def decode(self, addr):
        self.pos = addr
        w = self._w()
        ins = self._decode(addr, w)
        ins.length = self.pos - addr
        return ins

    def _decode(self, addr, w):
        line = w >> 12
        mode, reg = (w >> 3) & 7, w & 7
        insn = Insn
        if line == 0:
            return self._line0(addr, w, mode, reg)
        if line in (1, 2, 3):
            sz = {1: 1, 3: 2, 2: 4}[line]
            src = self.ea(mode, reg, sz)
            dmode, dreg = (w >> 6) & 7, (w >> 9) & 7
            if dmode == 1:
                if sz == 1:
                    raise DecodeError("movea.b")
                return insn(addr, "movea", sz, src, EA("an", dreg))
            if dmode == 7 and dreg > 1:
                raise DecodeError("move to bad ea")
            return insn(addr, "move", sz, src, self.ea(dmode, dreg, sz))
        if line == 4:
            return self._line4(addr, w, mode, reg)
        if line == 5:
            if (w & 0xC0) == 0xC0:
                cond = CONDS[(w >> 8) & 0xF]
                if mode == 1:
                    disp = s16(self._w())
                    return insn(addr, "dbcc", 2, dst=EA("dn", reg), cond=cond, target=(addr + 2 + disp) & 0xFFFFFFFF)
                if mode == 7 and reg in (2, 3, 4):
                    if reg == 2:
                        self._w()
                    elif reg == 3:
                        self._l()
                    return insn(addr, "trapcc", cond=cond)
                return insn(addr, "scc", 1, dst=self.ea(mode, reg, 1), cond=cond)
            data = (w >> 9) & 7 or 8
            sz = [1, 2, 4][(w >> 6) & 3]
            op = "subq" if w & 0x100 else "addq"
            dst = self.ea(mode, reg, sz)
            if dst.mode == "an":
                return insn(addr, op + "a", 4, EA("imm", imm=data), dst)
            return insn(addr, op, sz, EA("imm", imm=data), dst)
        if line == 6:
            cond = (w >> 8) & 0xF
            d = w & 0xFF
            base = addr + 2
            if d == 0:
                disp = s16(self._w())
            elif d == 0xFF:
                disp = s32(self._l())
            else:
                disp = s8(d)
            tgt = (base + disp) & 0xFFFFFFFF
            if cond == 0:
                return insn(addr, "bra", target=tgt)
            if cond == 1:
                return insn(addr, "bsr", target=tgt)
            return insn(addr, "bcc", cond=CONDS[cond], target=tgt)
        if line == 7:
            if w & 0x100:
                raise DecodeError("bad moveq")
            return insn(addr, "moveq", 4, EA("imm", imm=s8(w & 0xFF) & 0xFFFFFFFF), EA("dn", (w >> 9) & 7))
        if line in (8, 9, 0xB, 0xC, 0xD):
            return self._arith(addr, w, line, mode, reg)
        if line == 0xA:
            return insn(addr, "aline", extra=w)
        if line == 0xE:
            return self._shift(addr, w, mode, reg)
        raise DecodeError(f"line F {w:04x}")

    def _line0(self, addr, w, mode, reg):
        insn = Insn
        if (w & 0x0138) == 0x0108:
            dx, opm = (w >> 9) & 7, (w >> 6) & 7
            disp = s16(self._w())
            return insn(addr, "movep", 2 if opm in (4, 6) else 4, extra=(dx, reg, disp, opm >= 6))
        bitops = ["btst", "bchg", "bclr", "bset"]
        if w & 0x100:
            t = (w >> 6) & 3
            dst = self.ea(mode, reg, 1)
            return insn(addr, bitops[t], 4 if dst.mode == "dn" else 1, EA("dn", (w >> 9) & 7), dst)
        if (w & 0x0F00) == 0x0800:
            t = (w >> 6) & 3
            bit = self._w() & 0xFF
            dst = self.ea(mode, reg, 1)
            return insn(addr, bitops[t], 4 if dst.mode == "dn" else 1, EA("imm", imm=bit), dst)
        top = (w >> 9) & 7
        ops = {0: "or", 1: "and", 2: "sub", 3: "add", 5: "eor", 6: "cmp"}
        szb = (w >> 6) & 3
        if top not in ops or szb == 3:
            raise DecodeError(f"line0 {w:04x}")
        sz = [1, 2, 4][szb]
        imm = self.ea(7, 4, sz)
        if (w & 0x3F) == 0x3C:
            if top in (0, 1, 5):
                return insn(addr, ops[top] + ("_ccr" if sz == 1 else "_sr"), sz, imm)
            raise DecodeError("bad imm to sr")
        dst = self.ea(mode, reg, sz)
        return insn(addr, ops[top], sz, imm, dst)

    def _line4(self, addr, w, mode, reg):
        insn = Insn
        if w == 0x4AFC:
            return insn(addr, "illegal")
        if (w & 0xFFF0) == 0x4E40:
            return insn(addr, "trap", extra=w & 0xF)
        if (w & 0xFFF8) == 0x4E50:
            return insn(addr, "link", 2, EA("imm", imm=s16(self._w())), EA("an", reg))
        if (w & 0xFFF8) == 0x4808:
            return insn(addr, "link", 4, EA("imm", imm=s32(self._l())), EA("an", reg))
        if (w & 0xFFF8) == 0x4E58:
            return insn(addr, "unlk", dst=EA("an", reg))
        simple = {0x4E70: "reset", 0x4E71: "nop", 0x4E73: "rte", 0x4E75: "rts", 0x4E76: "trapv", 0x4E77: "rtr"}
        if w in simple:
            return insn(addr, simple[w])
        if w == 0x4E72:
            return insn(addr, "stop", extra=self._w())
        if w == 0x4E74:
            return insn(addr, "rtd", extra=s16(self._w()))
        if (w & 0xFFF0) == 0x4E60:
            return insn(addr, "move_usp", extra=w)
        if w in (0x4E7A, 0x4E7B):
            return insn(addr, "movec", extra=(w, self._w()))
        if (w & 0xFFC0) == 0x4E80:
            return insn(addr, "jsr", dst=self.ea(mode, reg, 4))
        if (w & 0xFFC0) == 0x4EC0:
            return insn(addr, "jmp", dst=self.ea(mode, reg, 4))
        if (w & 0xFFF8) == 0x4840:
            return insn(addr, "swap", 4, dst=EA("dn", reg))
        if (w & 0xFFC0) == 0x4840:
            return insn(addr, "pea", 4, src=self.ea(mode, reg, 4))
        if (w & 0xFFC0) == 0x4800:
            return insn(addr, "nbcd", 1, dst=self.ea(mode, reg, 1))
        if (w & 0xFFF8) == 0x4880:
            return insn(addr, "ext", 2, dst=EA("dn", reg))
        if (w & 0xFFF8) == 0x48C0:
            return insn(addr, "ext", 4, dst=EA("dn", reg))
        if (w & 0xFFF8) == 0x49C0:
            return insn(addr, "extb", 4, dst=EA("dn", reg))
        if (w & 0xFB80) == 0x4880:
            sz = 4 if w & 0x40 else 2
            mask = self._w()
            e = self.ea(mode, reg, sz)
            return insn(addr, "movem", sz, dst=e, extra=(mask, bool(w & 0x400)))
        if (w & 0xFFC0) == 0x40C0:
            return insn(addr, "move_from_sr", 2, dst=self.ea(mode, reg, 2))
        if (w & 0xFFC0) == 0x42C0:
            return insn(addr, "move_from_ccr", 2, dst=self.ea(mode, reg, 2))
        if (w & 0xFFC0) == 0x44C0:
            return insn(addr, "move_to_ccr", 2, src=self.ea(mode, reg, 2))
        if (w & 0xFFC0) == 0x46C0:
            return insn(addr, "move_to_sr", 2, src=self.ea(mode, reg, 2))
        if (w & 0xFFC0) == 0x4AC0:
            return insn(addr, "tas", 1, dst=self.ea(mode, reg, 1))
        if (w & 0xFFC0) == 0x4C00:
            ext = self._w()
            return insn(addr, "mull", 4, src=self.ea(mode, reg, 4), extra=ext)
        if (w & 0xFFC0) == 0x4C40:
            ext = self._w()
            return insn(addr, "divl", 4, src=self.ea(mode, reg, 4), extra=ext)
        if (w & 0xF1C0) == 0x41C0:
            return insn(addr, "lea", 4, self.ea(mode, reg, 4), EA("an", (w >> 9) & 7))
        if (w & 0xF1C0) == 0x4180:
            return insn(addr, "chk", 2, self.ea(mode, reg, 2), EA("dn", (w >> 9) & 7))
        if (w & 0xF1C0) == 0x4100:
            return insn(addr, "chk", 4, self.ea(mode, reg, 4), EA("dn", (w >> 9) & 7))
        szb = (w >> 6) & 3
        if szb != 3:
            sz = [1, 2, 4][szb]
            top = (w >> 8) & 0xF
            names = {0x0: "negx", 0x2: "clr", 0x4: "neg", 0x6: "not", 0xA: "tst"}
            if top in names:
                return insn(addr, names[top], sz, dst=self.ea(mode, reg, sz))
        raise DecodeError(f"line4 {w:04x}")

    def _arith(self, addr, w, line, mode, reg):
        insn = Insn
        rx = (w >> 9) & 7
        opm = (w >> 6) & 7
        if line == 8:
            if (w & 0x1F0) == 0x100:
                return insn(addr, "sbcd", 1, extra=(reg, rx, bool(w & 8)))
            if opm == 3:
                return insn(addr, "divu", 2, self.ea(mode, reg, 2), EA("dn", rx))
            if opm == 7:
                return insn(addr, "divs", 2, self.ea(mode, reg, 2), EA("dn", rx))
            return self._binop(addr, "or", opm, mode, reg, rx)
        if line in (9, 0xD):
            name = "sub" if line == 9 else "add"
            if opm in (3, 7):
                sz = 2 if opm == 3 else 4
                return insn(addr, name + "a", sz, self.ea(mode, reg, sz), EA("an", rx))
            if opm >= 4 and (w & 0x30) == 0:
                sz = [1, 2, 4][opm - 4]
                return insn(addr, name + "x", sz, extra=(reg, rx, bool(w & 8)))
            return self._binop(addr, name, opm, mode, reg, rx)
        if line == 0xB:
            if opm in (3, 7):
                sz = 2 if opm == 3 else 4
                return insn(addr, "cmpa", sz, self.ea(mode, reg, sz), EA("an", rx))
            if opm < 3:
                sz = [1, 2, 4][opm]
                return insn(addr, "cmp", sz, self.ea(mode, reg, sz), EA("dn", rx))
            sz = [1, 2, 4][opm - 4]
            if mode == 1:
                return insn(addr, "cmpm", sz, EA("pi", reg), EA("pi", rx))
            return insn(addr, "eor", sz, EA("dn", rx), self.ea(mode, reg, sz))
        if line == 0xC:
            if opm == 3:
                return insn(addr, "mulu", 2, self.ea(mode, reg, 2), EA("dn", rx))
            if opm == 7:
                return insn(addr, "muls", 2, self.ea(mode, reg, 2), EA("dn", rx))
            if (w & 0x1F0) == 0x100:
                return insn(addr, "abcd", 1, extra=(reg, rx, bool(w & 8)))
            x = w & 0x1F8
            if x == 0x140:
                return insn(addr, "exg", 4, EA("dn", rx), EA("dn", reg))
            if x == 0x148:
                return insn(addr, "exg", 4, EA("an", rx), EA("an", reg))
            if x == 0x188:
                return insn(addr, "exg", 4, EA("dn", rx), EA("an", reg))
            return self._binop(addr, "and", opm, mode, reg, rx)
        raise DecodeError("arith")

    def _binop(self, addr, name, opm, mode, reg, rx):
        if opm < 3:
            sz = [1, 2, 4][opm]
            src = self.ea(mode, reg, sz)
            if src.mode == "an" and (name in ("or", "and") or sz == 1):
                raise DecodeError("bad binop src")
            return Insn(addr, name, sz, src, EA("dn", rx))
        sz = [1, 2, 4][opm - 4]
        dst = self.ea(mode, reg, sz)
        if not dst.is_mem() or dst.mode in ("pcd", "pci"):
            raise DecodeError("bad binop dst")
        return Insn(addr, name, sz, EA("dn", rx), dst)

    def _shift(self, addr, w, mode, reg):
        kinds = ["as", "ls", "rox", "ro"]
        if (w & 0xC0) == 0xC0:
            if w & 0x800:
                opnum = (w >> 8) & 7
                names = ["bftst", "bfextu", "bfchg", "bfexts", "bfclr", "bfffo", "bfset", "bfins"]
                opname = names[opnum]
                if opname != "bfclr":
                    raise DecodeError(f"bitfield {opname}")
                ext = self._w()
                return Insn(addr, opname, 4, dst=self.ea(mode, reg, 4),
                            extra=((ext >> 12) & 7, (ext >> 11) & 1, (ext >> 6) & 31,
                                   (ext >> 5) & 1, ext & 31))
            kind = kinds[(w >> 9) & 3]
            d = "l" if w & 0x100 else "r"
            return Insn(addr, kind + d, 2, EA("imm", imm=1), self.ea(mode, reg, 2))
        sz = [1, 2, 4][(w >> 6) & 3]
        kind = kinds[(w >> 3) & 3]
        d = "l" if w & 0x100 else "r"
        cnt = (w >> 9) & 7
        if w & 0x20:
            src = EA("dn", cnt)
        else:
            src = EA("imm", imm=cnt or 8)
        return Insn(addr, kind + d, sz, src, EA("dn", reg))
