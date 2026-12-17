"""PowerPC (32-bit, big-endian) decoder for the instruction subset used by
CodeWarrior-generated PEF code.

Each decoded instruction is an Insn with canonical op names and raw fields.
"""
import struct


class Insn:
    __slots__ = (
        "aa",
        "addr",
        "bd",
        "bf",
        "bi",
        "bo",
        "fra",
        "frb",
        "frc",
        "frt",
        "imm",
        "li",
        "lk",
        "mb",
        "me",
        "op",
        "ra",
        "rb",
        "rc",
        "rd",
        "rs",
        "sh",
        "simm",
        "uimm",
        "word",
        "xo",
    )

    def __init__(self, addr, word):
        self.addr = addr
        self.word = word
        self.op = None
        self.rd = self.ra = self.rb = self.rs = 0
        self.rc = 0
        self.imm = self.uimm = self.simm = 0
        self.sh = self.mb = self.me = 0
        self.bo = self.bi = self.lk = self.aa = 0
        self.bf = 0
        self.frt = self.fra = self.frb = self.frc = 0
        self.xo = 0
        self.li = 0
        self.bd = 0

    def __repr__(self):
        return f"<Insn {self.addr:06x} {self.op} w={self.word:08x}>"


def _s16(v):
    return v - 0x10000 if v & 0x8000 else v


def decode(addr: int, word: int) -> Insn:
    ins = Insn(addr, word)
    op = word >> 26
    b21 = (word >> 21) & 31
    b16 = (word >> 16) & 31
    b11 = (word >> 11) & 31
    b6 = (word >> 6) & 31
    rc = word & 1
    imm = word & 0xFFFF

    def d_form(name):
        ins.op = name
        ins.rd = b21
        ins.ra = b16
        ins.imm = imm
        ins.simm = _s16(imm)
        ins.uimm = imm

    if op == 7:
        d_form("mulli")
    elif op == 8:
        d_form("subfic")
    elif op == 10:
        ins.op = "cmplwi"
        ins.bf = (word >> 23) & 7
        ins.ra = b16
        ins.uimm = imm
    elif op == 11:
        ins.op = "cmpwi"
        ins.bf = (word >> 23) & 7
        ins.ra = b16
        ins.simm = _s16(imm)
    elif op == 12:
        d_form("addic")
    elif op == 13:
        d_form("addic.")
    elif op == 14:
        d_form("addi")
    elif op == 15:
        d_form("addis")
    elif op == 16:
        ins.op = "bc"
        ins.bo = b21
        ins.bi = b16
        off = _s16(word & 0xFFFC)
        ins.bd = off
        ins.aa = (word >> 1) & 1
        ins.lk = rc
    elif op == 18:
        ins.op = "b"
        li = word & 0x03FFFFFC
        if li & 0x02000000:
            li -= 0x04000000
        ins.li = li
        ins.aa = (word >> 1) & 1
        ins.lk = rc
    elif op == 19:
        xo = (word >> 1) & 0x3FF
        ins.bo = b21
        ins.bi = b16
        ins.lk = rc
        ins.xo = xo
        if xo == 16:
            ins.op = "bclr"
        elif xo == 528:
            ins.op = "bcctr"
        else:
            raise ValueError(f"unknown opcode 19 xo {xo} at {addr:06x}")
    elif op == 21:
        ins.op = "rlwinm"
        ins.rs = b21
        ins.ra = b16
        ins.sh = b11
        ins.mb = b6
        ins.me = (word >> 1) & 31
        ins.rc = rc
    elif op == 24:
        d_form("ori")
    elif op == 25:
        d_form("oris")
    elif op == 26:
        d_form("xori")
    elif op == 27:
        d_form("xoris")
    elif op == 28:
        d_form("andi.")
    elif op == 29:
        d_form("andis.")
    elif op == 31:
        xo10 = (word >> 1) & 0x3FF
        ins.xo = xo10
        if xo10 in (266, 40, 235, 491, 459, 104, 202, 138, 8):
            names = {266: "add", 40: "subf", 235: "mullw", 491: "divw",
                     459: "divwu", 104: "neg", 202: "addze", 138: "adde", 8: "subfc"}
            ins.op = names[xo10]
            ins.rd = b21
            ins.ra = b16
            ins.rb = b11
            ins.rc = rc
        elif xo10 in (444, 28, 316):
            ins.op = {444: "or", 28: "and", 316: "xor"}[xo10]
            ins.rs = b21
            ins.ra = b16
            ins.rb = b11
            ins.rc = rc
        elif xo10 in (0, 32):
            ins.op = "cmpw" if xo10 == 0 else "cmplw"
            ins.bf = (word >> 23) & 7
            ins.ra = b16
            ins.rb = b11
        elif xo10 == 26:
            ins.op = "cntlzw"
            ins.rs = b21
            ins.ra = b16
            ins.rc = rc
        elif xo10 == 922:
            ins.op = "extsh"
            ins.rs = b21
            ins.ra = b16
            ins.rc = rc
        elif xo10 == 954:
            ins.op = "extsb"
            ins.rs = b21
            ins.ra = b16
            ins.rc = rc
        elif xo10 == 824:
            ins.op = "srawi"
            ins.rs = b21
            ins.ra = b16
            ins.sh = b11
            ins.rc = rc
        elif xo10 == 792:
            ins.op = "sraw"
            ins.rs = b21
            ins.ra = b16
            ins.rb = b11
            ins.rc = rc
        elif xo10 == 23:
            ins.op = "lwzx"; ins.rd = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 55:
            ins.op = "lwzux"; ins.rd = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 87:
            ins.op = "lbzx"; ins.rd = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 119:
            ins.op = "lbzux"; ins.rd = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 151:
            ins.op = "stwx"; ins.rs = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 183:
            ins.op = "stwux"; ins.rs = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 215:
            ins.op = "stbx"; ins.rs = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 247:
            ins.op = "stbux"; ins.rs = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 279:
            ins.op = "lhzx"; ins.rd = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 343:
            ins.op = "lhax"; ins.rd = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 407:
            ins.op = "sthx"; ins.rs = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 599:
            ins.op = "lfdx"; ins.frt = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 727:
            ins.op = "stfdx"; ins.frt = b21; ins.ra = b16; ins.rb = b11
        elif xo10 == 339 and b16 == 8:
            ins.op = "mflr"; ins.rd = b21
        elif xo10 == 467 and b16 == 8:
            ins.op = "mtlr"; ins.rs = b21
        elif xo10 == 467 and b16 == 9:
            ins.op = "mtctr"; ins.rs = b21
        else:
            raise ValueError(f"unknown opcode 31 xo {xo10} at {addr:06x} word {word:08x}")
    elif op in (32, 33, 34, 35, 36, 37, 38, 39, 40, 42, 44, 46, 47):
        names = {32: "lwz", 33: "lwzu", 34: "lbz", 35: "lbzu", 36: "stw",
                 37: "stwu", 38: "stb", 39: "stbu", 40: "lhz", 42: "lha",
                 44: "sth", 46: "lmw", 47: "stmw"}
        ins.op = names[op]
        ins.rd = b21
        ins.rs = b21
        ins.ra = b16
        ins.imm = imm
        ins.simm = _s16(imm)
    elif op == 50:
        ins.op = "lfd"
        ins.frt = b21
        ins.ra = b16
        ins.imm = imm
        ins.simm = _s16(imm)
    elif op == 54:
        ins.op = "stfd"
        ins.frt = b21
        ins.ra = b16
        ins.imm = imm
        ins.simm = _s16(imm)
    elif op == 63:
        xo5 = (word >> 1) & 31
        xo10 = (word >> 1) & 0x3FF
        ins.frt = b21
        ins.fra = b16
        ins.frb = b11
        ins.frc = b6
        ins.rc = rc
        if xo10 == 0 or xo10 == 32:
            ins.op = "fcmpu" if xo10 == 0 else "fcmpo"
            ins.bf = (word >> 23) & 7
            ins.fra = b16
            ins.frb = b11
        elif xo10 == 72:
            ins.op = "fmr"; ins.frb = b11
        elif xo10 == 40:
            ins.op = "fneg"; ins.frb = b11
        elif xo10 == 15:
            ins.op = "fctiwz"; ins.frb = b11
        elif xo5 in (21, 20, 18, 25, 29, 30, 28, 31):
            ins.op = {21: "fadd", 20: "fsub", 18: "fdiv", 25: "fmul",
                      29: "fmadd", 30: "fnmsub", 28: "fmsub", 31: "fnmadd"}[xo5]
        else:
            raise ValueError(f"unknown opcode 63 xo5 {xo5} xo10 {xo10} at {addr:06x}")
    else:
        raise ValueError(f"unknown opcode {op} at {addr:06x} word {word:08x}")
    return ins


def decode_section(code: bytes, start=0, end=None):
    end = len(code) if end is None else end
    out = []
    for off in range(start, end, 4):
        if off + 4 > len(code):
            break
        out.append(decode(off, struct.unpack(">I", code[off:off + 4])[0]))
    return out
