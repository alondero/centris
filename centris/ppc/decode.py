"""PowerPC (32-bit, big-endian) decoder for the classic 601/603/604 instruction set used by
CodeWarrior-generated PEF code for Mac OS 7-9.

Each decoded instruction is an Insn with canonical op names and raw fields.
"""
import struct


class Insn:
    __slots__ = (
        "aa",
        "addr",
        "ba",
        "bb",
        "bd",
        "bf",
        "bfa",
        "bi",
        "bo",
        "bt",
        "crm",
        "flm",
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
        "spr",
        "sr",
        "tbr",
        "to",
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
        self.bf = self.bfa = 0
        self.bt = self.ba = self.bb = 0
        self.crm = self.flm = 0
        self.spr = self.tbr = self.sr = self.to = 0
        self.frt = self.fra = self.frb = self.frc = 0
        self.xo = 0
        self.li = 0
        self.bd = 0

    def __repr__(self):
        return f"<Insn {self.addr:06x} {self.op} w={self.word:08x}>"


def _s16(v):
    return v - 0x10000 if v & 0x8000 else v


# Primary opcodes with a register-and-FPR D-form immediate load/store.
_LOADSTORE_D = {
    32: "lwz", 33: "lwzu", 34: "lbz", 35: "lbzu", 36: "stw",
    37: "stwu", 38: "stb", 39: "stbu", 40: "lhz", 41: "lhzu",
    42: "lha", 43: "lhau", 44: "sth", 45: "sthu", 46: "lmw",
    47: "stmw", 48: "lfs", 49: "lfsu", 50: "lfd", 51: "lfdu",
    52: "stfs", 53: "stfsu", 54: "stfd", 55: "stfdu",
}
_FP_LOADSTORE = {48, 49, 50, 51, 52, 53, 54, 55}

# op 31 (X/XO-form) with two register operands, by the 10-bit extended opcode.
_X_RR = {
    8: "subfc", 10: "addc", 11: "mulhwu", 20: "lwarx", 23: "lwzx",
    24: "slw", 28: "and", 40: "subf", 55: "lwzux", 60: "andc",
    75: "mulhw", 87: "lbzx", 119: "lbzux", 124: "nor", 136: "subfe",
    138: "adde", 150: "stwcx.", 151: "stwx", 183: "stwux", 215: "stbx",
    235: "mullw", 247: "stbux", 266: "add", 279: "lhzx", 310: "eciwx", 311: "lhzux",
    316: "xor", 343: "lhax", 375: "lhaux", 407: "sthx", 412: "orc", 438: "ecowx",
    284: "eqv", 439: "sthux", 444: "or", 459: "divwu", 476: "nand", 491: "divw",
    533: "lswx", 534: "lwbrx", 535: "lfsx", 536: "srw", 567: "lfsux",
    597: "lswi", 599: "lfdx", 631: "lfdux", 661: "stswx", 662: "stwbrx",
    663: "stfsx", 695: "stfsux", 725: "stswi", 727: "stfdx",
    759: "stfdux", 790: "lhbrx", 792: "sraw", 918: "sthbrx", 983: "stfiwx",
}
_X_FP_RR = {535, 567, 599, 631, 663, 695, 727, 759, 983}
# XO-form with RT/RS and RA only (no RB operand); the RB bit field is zero.
_X_RT_RA = {104: "neg", 200: "subfze", 202: "addze", 232: "subfme", 234: "addme"}
# XO-form with RS, RA and a shift amount in the RB field.
_X_RA_SHIFT = {824: "srawi"}
_X_UNARY = {26: "cntlzw", 922: "extsh", 954: "extsb"}
# Cache/TLB control treated as no-ops by the runtime (dcbz is emitted separately).
_X_NONE = {54: "dcbst", 86: "dcbf", 246: "dcbtst", 278: "dcbt", 306: "tlbie",
           370: "tlbia", 470: "dcbi", 566: "tlbsync", 598: "sync", 854: "eieio",
           982: "icbi", 1014: "dcbz"}

_CR_OPS = {
    33: "crnor", 129: "crandc", 193: "crxor", 225: "crnand", 257: "crand",
    289: "creqv", 417: "crorc", 449: "cror",
}
_FP_A = {
    18: "fdiv", 20: "fsub", 21: "fadd", 25: "fmul", 28: "fmsub",
    29: "fmadd", 30: "fnmsub", 31: "fnmadd",
}
_FP_AS = {
    18: "fdivs", 20: "fsubs", 21: "fadds", 25: "fmuls", 28: "fmsubs",
    29: "fmadds", 30: "fnmsubs", 31: "fnmadds",
}
# op 63 X-form (non-arithmetic) instructions by 10-bit extended opcode.
_FP_MISC = {
    12: "frsp", 14: "fctiw", 15: "fctiwz", 38: "mtfsb1", 40: "fneg",
    64: "mcrfs", 70: "mtfsb0", 72: "fmr", 134: "mtfsfi", 136: "fnabs",
    264: "fabs", 583: "mffs", 711: "mtfsf",
}
# op 63 A-form (4-operand FP) instructions by 5-bit extended opcode.
_FP_AFORM = {23: "fsel", 24: "fres", 26: "frsqrte"}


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

    if op == 3:
        ins.op = "twi"
        ins.to = b21
        ins.ra = b16
        ins.simm = _s16(imm)
    elif op == 7:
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
        ins.bd = _s16(word & 0xFFFC)
        ins.aa = (word >> 1) & 1
        ins.lk = rc
    elif op == 17:
        ins.op = "sc"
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
        if xo == 0:
            ins.op = "mcrf"
            ins.bf = (word >> 23) & 7
            ins.bfa = (word >> 18) & 7
        elif xo == 16:
            ins.op = "bclr"
        elif xo == 528:
            ins.op = "bcctr"
        elif xo in _CR_OPS:
            ins.op = _CR_OPS[xo]
            ins.bt = b21
            ins.ba = b16
            ins.bb = b11
        elif xo == 50:
            ins.op = "rfi"
        elif xo == 150:
            ins.op = "isync"
        else:
            raise ValueError(f"unknown opcode 19 xo {xo} at {addr:06x}")
    elif op == 20:
        ins.op = "rlwimi"
        ins.rs = b21
        ins.ra = b16
        ins.sh = b11
        ins.mb = b6
        ins.me = (word >> 1) & 31
        ins.rc = rc
    elif op == 21:
        ins.op = "rlwinm"
        ins.rs = b21
        ins.ra = b16
        ins.sh = b11
        ins.mb = b6
        ins.me = (word >> 1) & 31
        ins.rc = rc
    elif op == 23:
        ins.op = "rlwnm"
        ins.rs = b21
        ins.ra = b16
        ins.rb = b11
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
        if xo10 in (0, 32):
            ins.op = "cmpw" if xo10 == 0 else "cmplw"
            ins.bf = (word >> 23) & 7
            ins.ra = b16
            ins.rb = b11
        elif xo10 in _X_RR:
            ins.op = _X_RR[xo10]
            ins.rd = b21
            ins.rs = b21
            ins.ra = b16
            ins.rb = b11
            ins.rc = rc
            if xo10 in _X_FP_RR:
                ins.frt = b21
            if xo10 in (150,):
                ins.rc = 1
        elif xo10 in _X_RT_RA:
            ins.op = _X_RT_RA[xo10]
            ins.rd = b21
            ins.rs = b21
            ins.ra = b16
            ins.rc = rc
        elif xo10 in _X_UNARY:
            ins.op = _X_UNARY[xo10]
            ins.rd = b21
            ins.rs = b21
            ins.ra = b16
            ins.rc = rc
        elif xo10 in _X_RA_SHIFT:
            ins.op = _X_RA_SHIFT[xo10]
            ins.rs = b21
            ins.ra = b16
            ins.sh = b11
            ins.rc = rc
        elif xo10 == 19:
            ins.op = "mfcr"
            ins.rd = b21
        elif xo10 == 144:
            ins.op = "mtcrf"
            ins.rs = b21
            ins.crm = (word >> 12) & 0xFF
        elif xo10 == 512:
            ins.op = "mcrxr"
            ins.bf = (word >> 23) & 7
        elif xo10 == 339:
            ins.spr = ((b11) << 5) | b16
            ins.rd = b21
            if ins.spr == 8:
                ins.op = "mflr"
            elif ins.spr == 9:
                ins.op = "mfctr"
            else:
                ins.op = "mfspr"
        elif xo10 == 467:
            ins.spr = ((b11) << 5) | b16
            ins.rs = b21
            if ins.spr == 8:
                ins.op = "mtlr"
            elif ins.spr == 9:
                ins.op = "mtctr"
            else:
                ins.op = "mtspr"
        elif xo10 == 595:
            ins.op = "mfsr"
            ins.rd = b21
            ins.sr = b16 & 0xF
        elif xo10 == 210:
            ins.op = "mtsr"
            ins.rs = b21
            ins.sr = b16 & 0xF
        elif xo10 == 659:
            ins.op = "mfsrin"
            ins.rd = b21
            ins.rb = b11
        elif xo10 == 242:
            ins.op = "mtsrin"
            ins.rs = b21
            ins.rb = b11
        elif xo10 == 371:
            ins.op = "mftb"
            ins.tbr = ((b11) << 5) | b16
            ins.rd = b21
        elif xo10 == 4:
            ins.op = "tw"
            ins.to = b21
            ins.ra = b16
            ins.rb = b11
        elif xo10 in _X_NONE:
            ins.op = _X_NONE[xo10]
            ins.ra = b16
            ins.rb = b11
        elif xo10 == 83:
            ins.op = "mfmsr"
            ins.rd = b21
        elif xo10 == 146:
            ins.op = "mtmsr"
            ins.rs = b21
        else:
            raise ValueError(f"unknown opcode 31 xo {xo10} at {addr:06x} word {word:08x}")
    elif op in _LOADSTORE_D:
        ins.op = _LOADSTORE_D[op]
        ins.rd = b21
        ins.rs = b21
        ins.ra = b16
        ins.imm = imm
        ins.simm = _s16(imm)
        ins.uimm = imm
        if op in _FP_LOADSTORE:
            ins.frt = b21
    elif op == 59:
        ins.frt = b21
        ins.fra = b16
        ins.frb = b11
        ins.frc = b6
        ins.rc = rc
        xo5 = (word >> 1) & 31
        xo10 = (word >> 1) & 0x3FF
        if xo10 == 22:
            ins.op = "fsqrts"
        elif xo5 not in _FP_AS:
            raise ValueError(f"unknown opcode 59 xo5 {xo5} at {addr:06x}")
        else:
            ins.op = _FP_AS[xo5]
    elif op == 63:
        xo5 = (word >> 1) & 31
        xo10 = (word >> 1) & 0x3FF
        ins.frt = b21
        ins.fra = b16
        ins.frb = b11
        ins.frc = b6
        ins.rc = rc
        if xo10 in (0, 32):
            ins.op = "fcmpu" if xo10 == 0 else "fcmpo"
            ins.bf = (word >> 23) & 7
            ins.fra = b16
            ins.frb = b11
        elif xo10 == 22:
            ins.op = "fsqrt"
        elif xo10 in _FP_MISC:
            ins.op = _FP_MISC[xo10]
            if ins.op == "mtfsf":
                ins.flm = (word >> 17) & 0xFF
                ins.frb = b11
            elif ins.op == "mcrfs":
                ins.bf = (word >> 23) & 7
                ins.bfa = (word >> 18) & 7
            elif ins.op == "mtfsfi":
                ins.bf = (word >> 23) & 7
                ins.uimm = (word >> 12) & 0xF
        elif xo5 in _FP_A:
            ins.op = _FP_A[xo5]
        elif xo5 in _FP_AFORM:
            ins.op = _FP_AFORM[xo5]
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
