"""Common 68k and PowerPC instructions, recompiled and run on edge-case inputs, compared with the
Unicorn emulator (an implementation independent of this one).

A mismatch names the instruction and prints the inputs with both results. To cover another
instruction add its encoding to `m68k_cases` or `ppc_cases`.

    python -m unittest discover -s tests -v
"""
import os
import random
import struct
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

import unicorn
from unicorn import m68k_const as mc
from unicorn import ppc_const as pc

from centris.build import BuildError, find_gcc
from centris.ppc.decode import decode as ppc_decode
from centris.ppc.emit import emit_function as ppc_emit_function
from tests import test_library as library

CODE, MEMORY, MEMORY_SIZE = 0x20000, 0x5000, 64
EDGES = (0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF)


def pairs(rng):
    """Every pair of edge values, then random ones."""
    yield from ((a, b) for a in EDGES for b in EDGES)
    for _ in range(40):
        yield rng.getrandbits(32), rng.getrandbits(32) >> rng.choice((0, 0, 8, 16, 26))


class Differential:
    """Run every case on every input in both implementations. Subclasses describe one CPU's state as
    a list of 32-bit words: registers, then flags, then the bytes at MEMORY."""

    def compare(self, cases, inputs, source):
        """cases: [(name, code bytes, skip)]; skip(input) is true where the architecture leaves the result undefined."""
        try:
            find_gcc()
        except BuildError as e:
            raise unittest.SkipTest(str(e)) from e
        rows = [f"{{{', '.join(f'0x{v:X}u' for v in words)}}}" for words in inputs]
        skips = ['"' + "".join("01"[bool(skip and skip(words))] for words in inputs) + '"' for _, _, skip in cases]
        for mark, text in (("@INPUTS@", ",\n".join(rows)), ("@WORDS@", str(len(inputs[0]))), ("@SKIPS@", ",\n".join(skips))):
            source = source.replace(mark, text)
        lines = iter(library.compile_and_run_c(source).splitlines())
        failures = []
        for index, (name, code, skip) in enumerate(cases):
            self.load(index, code)
            wrong = []
            for words in inputs:
                if skip and skip(words):
                    continue
                ours = [int(v, 16) for v in next(lines).split()]
                want = self.emulate(index, code, words)
                if ours != want:
                    wrong.append((words, ours, want))
            if wrong:
                words, ours, want = wrong[0]
                changed = [f"{self.NAMES[i]}: ours {a:08X}, emulator {b:08X}"
                           for i, (a, b) in enumerate(zip(ours, want, strict=True)) if a != b]
                shown = " ".join(f"{n}={v:08X}" for n, v in zip(self.NAMES, words, strict=True) if n in self.SHOWN)
                failures.append(f"{name} ({code.hex()}): {len(wrong)} of {len(inputs)} inputs differ; first {shown}: "
                                + "; ".join(changed))
        self.assertEqual(list(lines), [], "more results than inputs")
        self.assertEqual(failures, [], "\n" + "\n".join(failures))

    def load(self, index, code):
        self.uc.mem_write(CODE + index * 64, code)

    def run_one(self, code):
        """Run one instruction elsewhere. Unicorn's register interface misses flags that it keeps apart
        from the flags register, so instructions move them in and out."""
        at = self.stubs.setdefault(code, 0x1000 + 64 * len(self.stubs))
        self.uc.mem_write(at, code)
        self.uc.emu_start(at, at + len(code))


MEMORY_NAMES = [f"mem+{i:02X}" for i in range(0, MEMORY_SIZE, 4)]


UNICORN_GETS_WRONG = (("as", 1), ("ls", 0))


def m68k_cases():
    cases = []

    def add(name, *words, skip=None):
        cases.append((name, struct.pack(f">{len(words)}H", *words), skip))

    sizes = (("b", 0x00), ("w", 0x40), ("l", 0x80))
    for size, bits in sizes:
        for name, op in (("add", 0xD200), ("sub", 0x9200), ("cmp", 0xB200), ("and", 0xC200), ("or", 0x8200), ("addx", 0xD300),
                         ("subx", 0x9300)):
            add(f"{name}.{size} d0,d1", op | bits)
        for name, op in (("add", 0xD310), ("sub", 0x9310), ("eor", 0xB310), ("and", 0xC310), ("or", 0x8310)):
            add(f"{name}.{size} d1,(a0)", op | bits)
        add(f"eor.{size} d1,d0", 0xB300 | bits)
        for name, op in (("neg", 0x4400), ("negx", 0x4000), ("not", 0x4600), ("clr", 0x4200), ("tst", 0x4A00)):
            add(f"{name}.{size} d0", op | bits)
            add(f"{name}.{size} (a0)", op | bits | 0x10)
        for name, op in (("addi", 0x0601), ("subi", 0x0401), ("cmpi", 0x0C01), ("andi", 0x0201), ("ori", 0x0001), ("eori", 0x0A01)):
            add(f"{name}.{size} #,d1", op | bits, *((0x0081,) if size == "b" else (0x8001,) if size == "w" else (0x8000, 0x7FFF)))
        add(f"addq.{size} #3,d1", 0x5601 | bits)
        add(f"subq.{size} #5,d1", 0x5B01 | bits)
        for kind, letters in enumerate(("as", "ls", "rox", "ro")):
            for left in (0, 1):
                name = letters + "rl"[left]
                op = 0xE001 | left << 8 | bits | kind << 3
                add(f"{name}.{size} d0,d1", op | 0x20)
                for count in (1, 3, 8):
                    add(f"{name}.{size} #{count},d1", op | (count & 7) << 9)
    for kind, letters in enumerate(("as", "ls", "rox", "ro")):
        for left in (0, 1):
            if (letters, left) not in UNICORN_GETS_WRONG:
                add(f"{letters}{'rl'[left]}.w (a0)", 0xE0D0 | kind << 9 | left << 8)
    for name, op in (("btst", 0x0100), ("bchg", 0x0140), ("bclr", 0x0180), ("bset", 0x01C0)):
        add(f"{name} d0,d1", op | 1)
        add(f"{name} d0,(a0)", op | 0x10)
    add("ext.w d1", 0x4881)
    add("ext.l d1", 0x48C1)
    add("extb.l d1", 0x49C1)
    add("swap d1", 0x4841)
    add("mulu.w d0,d1", 0xC2C0)
    add("muls.w d0,d1", 0xC3C0)
    add("mulu.l d0,d1", 0x4C00, 0x1001)
    add("muls.l d0,d1", 0x4C00, 0x1801)

    def quotient(words, signed, bits):
        """The quotient d1 / d0, or None for a division by zero."""
        n, d = words[1], words[0] & (1 << bits) - 1
        if signed:
            n, d = n - (n >> 31 << 32), d - (d >> bits - 1 << bits)
        return abs(n) // abs(d) * (1 if (n < 0) == (d < 0) else -1) if d else None

    def undefined(signed, bits):
        """A zero divisor traps; an overflow leaves N and Z undefined."""
        def skip(words):
            q = quotient(words, signed, bits)
            low, high = (-(1 << bits - 1), (1 << bits - 1) - 1) if signed else (0, (1 << bits) - 1)
            return q is None or not low <= q <= high
        return skip

    add("divu.w d0,d1", 0x82C0, skip=undefined(False, 16))
    add("divs.w d0,d1", 0x83C0, skip=undefined(True, 16))
    add("divu.l d0,d1", 0x4C40, 0x1001, skip=undefined(False, 32))
    add("divs.l d0,d1", 0x4C40, 0x1801, skip=undefined(True, 32))
    for name, *words in (
            ("move.b d0,d1", 0x1200), ("move.w d0,d1", 0x3200), ("move.l d0,d1", 0x2200), ("moveq #-16,d1", 0x72F0),
            ("move.w (a0)+,d1", 0x3218), ("move.l d1,-(a0)", 0x2101), ("move.b d1,(a0)+", 0x10C1),
            ("move.l 4(a0),8(a0)", 0x2168, 4, 8), ("movea.w d0,a1", 0x3240), ("movea.l d0,a1", 0x2240),
            ("adda.w d0,a1", 0xD2C0), ("adda.l d0,a1", 0xD3C0), ("suba.w d0,a1", 0x92C0), ("suba.l d0,a1", 0x93C0),
            ("cmpa.w d0,a1", 0xB2C0), ("cmpa.l d0,a1", 0xB3C0), ("cmpm.b (a0)+,(a1)+", 0xB308), ("cmpm.l (a0)+,(a1)+", 0xB388),
            ("addq.w #8,a0", 0x5048), ("lea 4(a0),a1", 0x43E8, 4), ("exg d0,d1", 0xC340), ("exg d0,a1", 0xC189),
            ("lea 6(a0,d2.w),a1", 0x43F0, 0x2006), ("lea -2(a0,d2.l*4),a1", 0x43F0, 0x2CFE), ("tas (a0)", 0x4AD0),
            ("movem.l d0-d3,-(a0)", 0x48E0, 0xF000), ("movem.l (a0)+,d4-d7", 0x4CD8, 0x00F0),
            ("movem.w (a0)+,d4-d7", 0x4C98, 0x00F0), ("dbra loop", 0x7005, 0x5281, 0x51C8, 0xFFFC)):
        add(name, *words)
    for condition in range(16):
        add(f"s{condition:X} d1", 0x50C1 | condition << 8)
        if condition != 1:
            add(f"b{condition:X} over moveq", 0x6002 | condition << 8, 0x7401)
    return cases


class M68kInstructionTest(Differential, unittest.TestCase):
    NAMES = [f"d{i}" for i in range(8)] + [f"a{i}" for i in range(7)] + ["ccr", *MEMORY_NAMES]
    SHOWN = ("d0", "d1", "d2", "ccr", "mem+10")
    REGISTERS = (*(mc.UC_M68K_REG_D0 + i for i in range(8)), *(mc.UC_M68K_REG_A0 + i for i in range(7)))
    MOVE_D0_CCR, MOVE_CCR_D0 = bytes.fromhex("44C0"), bytes.fromhex("42C0")
    POLLING = "int rt_poll_counter = 0x7FFFFFFF, rt_poll_suspend_depth;\nuint32_t rt_poll_pc;\nvoid rt_poll(void) {}\n"
    MAIN = r'''
static const uint32_t inputs[][@WORDS@] = {
@INPUTS@
};
static const char *const skips[] = {
@SKIPS@
};
int main(void) {
    for (unsigned f = 0; f < sizeof functions / sizeof *functions; f++)
        for (unsigned i = 0; i < sizeof inputs / sizeof *inputs; i++) {
            if (skips[f][i] == '1') continue;
            const uint32_t *w = inputs[i];
            for (int r = 0; r < 8; r++) cpu.d[r] = w[r];
            for (int r = 0; r < 7; r++) cpu.a[r] = w[8 + r];
            cpu.a[7] = 0x6000;
            set_ccr(w[15]);
            for (int m = 0; m < 16; m++) WR32(0x5000 + 4 * m, w[16 + m]);
            functions[f]();
            for (int r = 0; r < 15; r++) printf("%X ", r < 8 ? cpu.d[r] : cpu.a[r - 8]);
            printf("%X", get_ccr());
            for (int m = 0; m < 16; m++) printf(" %X", RD32(0x5000 + 4 * m));
            putchar('\n');
        }
    return 0;
}
'''

    def emulate(self, index, code, words):
        uc = self.uc
        uc.reg_write(mc.UC_M68K_REG_D0, words[15])
        self.run_one(self.MOVE_D0_CCR)
        for register, value in zip(self.REGISTERS, words, strict=False):
            uc.reg_write(register, value)
        uc.reg_write(mc.UC_M68K_REG_A7, 0x6000)
        uc.mem_write(MEMORY, struct.pack(">16I", *words[16:]))
        uc.emu_start(CODE + index * 64, CODE + index * 64 + len(code))
        registers = [uc.reg_read(r) & 0xFFFFFFFF for r in self.REGISTERS]
        self.run_one(self.MOVE_CCR_D0)
        return registers + [uc.reg_read(mc.UC_M68K_REG_D0) & 0x1F, *struct.unpack(">16I", uc.mem_read(MEMORY, MEMORY_SIZE))]

    def test_matches_the_emulator(self):
        self.uc = unicorn.Uc(unicorn.UC_ARCH_M68K, unicorn.UC_MODE_BIG_ENDIAN)
        self.uc.ctl_set_cpu_model(mc.UC_CPU_M68K_M68020)
        self.uc.mem_map(0, 0x100000)
        self.stubs = {}
        rng = random.Random(68020)
        inputs = [[a, b, rng.randrange(8), *(rng.getrandbits(32) for _ in range(5)),
                   MEMORY + 16, MEMORY + 32, *(rng.getrandbits(32) for _ in range(5)),
                   rng.getrandbits(5), *(rng.choice((rng.getrandbits(32), rng.choice(EDGES))) for _ in range(16))]
                  for a, b in pairs(rng)]
        cases = m68k_cases()
        functions = [library.FpuEmitTest.emit68k(code.hex() + "4e75", name.endswith("over moveq"), CODE + i * 64)
                     for i, (name, code, _) in enumerate(cases)]
        names = ", ".join(f"f_{CODE + i * 64:06X}" for i in range(len(cases)))
        self.compare(cases, inputs, library.PackEmitTest.PRELUDE + self.POLLING + "\n".join(functions)
                     + f"\nstatic void (*const functions[])(void) = {{ {names} }};\n" + self.MAIN)

    def test_memory_shifts_that_unicorn_gets_wrong(self):
        library.PackEmitTest().run_generated("e1d0", r'''
    cpu.a[0] = 0x5000;
    WR16(0x5000, 0x6789);
    f_020000();
    if (RD16(0x5000) != 0xCF12 || get_ccr() != 0x0A) return 1;      /* the sign changed: N and V */
    WR16(0x5000, 0xC001);
    f_020000();
    if (RD16(0x5000) != 0x8002 || get_ccr() != 0x19) return 2;      /* it did not: X, N and C */
''')
        library.PackEmitTest().run_generated("e2d0", r'''
    cpu.a[0] = 0x5000;
    WR16(0x5000, 0x8001);
    f_020000();
    if (RD16(0x5000) != 0x4000 || get_ccr() != 0x11) return 1;      /* X and C */
    f_020000();
    if (RD16(0x5000) != 0x2000 || get_ccr() != 0x00) return 2;
''')


def ppc_cases():
    """Results go to r5; the operands are r3 and r4."""
    cases = []

    def add(name, *words, skip=None):
        cases.append((name, struct.pack(f">{len(words)}I", *words), skip))

    X, D = library.PowerPcIsaTest.X, library.PowerPcIsaTest.D

    def zero_divisor(words):
        return words[4] == 0

    def undefined_quotient(words):
        return zero_divisor(words) or (words[3] == 0x80000000 and words[4] == 0xFFFFFFFF)

    record_overflow = 0x400
    for rc in (0, 1):
        dot = "." * rc
        for name, xo in (("add", 266), ("addc", 10), ("adde", 138), ("subf", 40), ("subfc", 8), ("subfe", 136), ("mullw", 235)):
            add(f"{name}o{dot} r5,r3,r4", X(31, 5, 3, 4, xo, rc) | record_overflow)
            add(f"{name}o{dot} r3,r3,r4", X(31, 3, 3, 4, xo, rc) | record_overflow)
        add(f"divwo{dot} r5,r3,r4", X(31, 5, 3, 4, 491, rc) | record_overflow, skip=undefined_quotient)
        add(f"divwuo{dot} r5,r3,r4", X(31, 5, 3, 4, 459, rc) | record_overflow, skip=zero_divisor)
        for name, xo in (("addze", 202), ("addme", 234), ("subfze", 200), ("subfme", 232), ("neg", 104)):
            add(f"{name}o{dot} r5,r3", X(31, 5, 3, 0, xo, rc) | record_overflow)
        for name, xo in (("add", 266), ("addc", 10), ("adde", 138), ("subf", 40), ("subfc", 8), ("subfe", 136), ("mullw", 235),
                         ("mulhw", 75), ("mulhwu", 11)):
            add(f"{name}{dot} r5,r3,r4", X(31, 5, 3, 4, xo, rc))
        add(f"divw{dot} r5,r3,r4", X(31, 5, 3, 4, 491, rc), skip=undefined_quotient)
        add(f"divwu{dot} r5,r3,r4", X(31, 5, 3, 4, 459, rc), skip=zero_divisor)
        for name, xo in (("addze", 202), ("addme", 234), ("subfze", 200), ("subfme", 232), ("neg", 104)):
            add(f"{name}{dot} r5,r3", X(31, 5, 3, 0, xo, rc))
        for name, xo in (("and", 28), ("andc", 60), ("or", 444), ("orc", 412), ("xor", 316), ("nand", 476), ("nor", 124), ("eqv", 284),
                         ("slw", 24), ("srw", 536), ("sraw", 792)):
            add(f"{name}{dot} r5,r3,r4", X(31, 3, 5, 4, xo, rc))
        for name, xo in (("cntlzw", 26), ("extsb", 954), ("extsh", 922)):
            add(f"{name}{dot} r5,r3", X(31, 3, 5, 0, xo, rc))
        for shift in (0, 1, 31):
            add(f"srawi{dot} r5,r3,{shift}", X(31, 3, 5, shift, 824, rc))
        for shift, begin, end in ((0, 0, 31), (2, 0, 29), (8, 24, 31), (31, 1, 31), (16, 28, 3)):
            tail = shift << 11 | begin << 6 | end << 1 | rc
            add(f"rlwinm{dot} r5,r3,{shift},{begin},{end}", 21 << 26 | 3 << 21 | 5 << 16 | tail)
            add(f"rlwimi{dot} r5,r3,{shift},{begin},{end}", 20 << 26 | 3 << 21 | 5 << 16 | tail)
        add(f"rlwnm{dot} r5,r3,r4,4,27", 23 << 26 | 3 << 21 | 5 << 16 | 4 << 11 | 4 << 6 | 27 << 1 | rc)
    for immediate in (1, 0x7FFF, 0x8000, 0xFFFF):
        for name, op in (("addi", 14), ("addis", 15), ("addic", 12), ("addic.", 13), ("subfic", 8), ("mulli", 7)):
            add(f"{name} r5,r3,{immediate:#x}", D(op, 5, 3, immediate))
        for name, op in (("andi.", 28), ("andis.", 29), ("ori", 24), ("oris", 25), ("xori", 26), ("xoris", 27)):
            add(f"{name} r5,r3,{immediate:#x}", D(op, 3, 5, immediate))
        for field in (0, 3):
            add(f"cmpwi cr{field},r3,{immediate:#x}", D(11, field << 2, 3, immediate))
            add(f"cmplwi cr{field},r3,{immediate:#x}", D(10, field << 2, 3, immediate))
    for field in (0, 3, 7):
        add(f"cmpw cr{field},r3,r4", X(31, field << 2, 3, 4, 0))
        add(f"cmplw cr{field},r3,r4", X(31, field << 2, 3, 4, 32))
    for name, op in (("lwz", 32), ("lwzu", 33), ("lbz", 34), ("lbzu", 35), ("lhz", 40), ("lhzu", 41), ("lha", 42), ("lhau", 43),
                     ("stw", 36), ("stwu", 37), ("stb", 38), ("stbu", 39), ("sth", 44), ("sthu", 45)):
        add(f"{name} r3,-4(r6)", D(op, 3, 6, 0xFFFC))
    for name, xo in (("lwzx", 23), ("lbzx", 87), ("lhzx", 279), ("lhax", 343), ("lwzux", 55), ("lhaux", 375), ("lwbrx", 534),
                     ("lhbrx", 790), ("stwx", 151), ("stbx", 215), ("sthx", 407), ("stwux", 183), ("stwbrx", 662), ("sthbrx", 918)):
        add(f"{name} r3,r6,r7", X(31, 3, 6, 7, xo))
    lwarx, store_r3, store_r4 = X(31, 5, 0, 6, 20), X(31, 3, 0, 6, 150, 1), X(31, 4, 0, 6, 150, 1)
    add("lwarx r5,0,r6; stwcx. r3,0,r6", lwarx, store_r3)
    add("lwarx r5,0,r6; stwcx. r3,0,r6; stwcx. r4,0,r6", lwarx, store_r3, store_r4)
    add("stwcx. r3,0,r6 without a reservation", store_r3)
    add("lmw r28,0(r6)", D(46, 28, 6, 0))
    add("stmw r28,0(r6)", D(47, 28, 6, 0))
    for name, xo in (("crand", 257), ("cror", 449), ("crxor", 193), ("crnor", 33), ("crandc", 129), ("creqv", 289)):
        add(f"{name} 2,5,30", X(19, 2, 5, 30, xo))
    add("mcrf cr2,cr7", X(19, 2 << 2, 7 << 2, 0, 0))
    add("mfcr r5", X(31, 5, 0, 0, 19))
    add("mtcrf 0x5A,r3", 31 << 26 | 3 << 21 | 0x5A << 12 | 144 << 1)
    add("mfxer r5", X(31, 5, 1, 0, 339))
    for bo, sense in ((12, "true"), (4, "false")):
        for bit in (0, 1, 2, 29):
            add(f"bc {sense},{bit} over li", 16 << 26 | bo << 21 | bit << 16 | 8, D(14, 5, 0, 1))
    add("bdnz loop", D(14, 8, 0, 5), X(31, 8, 9, 0, 467), D(14, 5, 5, 3), 16 << 26 | 16 << 21 | 0xFFFC)
    return cases


class PpcInstructionTest(Differential, unittest.TestCase):
    NAMES = [f"r{i}" for i in range(32)] + ["cr", "xer", *MEMORY_NAMES]
    SHOWN = ("r3", "r4", "r5", "r6", "r7", "cr", "xer")
    REGISTERS = tuple(pc.UC_PPC_REG_0 + i for i in range(32))
    MAIN = r'''
static const uint32_t inputs[][@WORDS@] = {
@INPUTS@
};
static const char *const skips[] = {
@SKIPS@
};
int main(void) {
    for (unsigned f = 0; f < sizeof functions / sizeof *functions; f++)
        for (unsigned i = 0; i < sizeof inputs / sizeof *inputs; i++) {
            if (skips[f][i] == '1') continue;
            const uint32_t *w = inputs[i];
            for (int r = 0; r < 32; r++) ppc.r[r] = w[r];
            for (int r = 0; r < 8; r++) ppc.cr[r] = (w[32] >> (28 - 4 * r)) & 15;
            ppc.xer_so = w[33] >> 31; ppc.xer_ov = (w[33] >> 30) & 1; ppc.xer_ca = (w[33] >> 29) & 1;
            for (int m = 0; m < 16; m++) WR32(0x5000 + 4 * m, w[34 + m]);
            functions[f]();
            for (int r = 0; r < 32; r++) printf("%X ", ppc.r[r]);
            printf("%X %X", (uint32_t)ppc_get_cr(), ppc.xer_so << 31 | ppc.xer_ov << 30 | ppc.xer_ca << 29);
            for (int m = 0; m < 16; m++) printf(" %X", RD32(0x5000 + 4 * m));
            putchar('\n');
        }
    return 0;
}
'''

    MTXER_R0, MFXER_R0 = bytes.fromhex("7C0103A6"), bytes.fromhex("7C0102A6")

    def emulate(self, index, code, words):
        uc = self.uc
        uc.reg_write(pc.UC_PPC_REG_0, words[33])
        self.run_one(self.MTXER_R0)
        for register, value in zip(self.REGISTERS, words, strict=False):
            uc.reg_write(register, value)
        uc.reg_write(pc.UC_PPC_REG_CR, words[32])
        uc.mem_write(MEMORY, struct.pack(">16I", *words[34:]))
        uc.emu_start(CODE + index * 64, CODE + index * 64 + len(code))
        registers = [uc.reg_read(r) & 0xFFFFFFFF for r in self.REGISTERS]
        self.run_one(self.MFXER_R0)
        return registers + [uc.reg_read(pc.UC_PPC_REG_CR), uc.reg_read(pc.UC_PPC_REG_0) & 0xFFFFFFFF,
                            *struct.unpack(">16I", uc.mem_read(MEMORY, MEMORY_SIZE))]

    def test_matches_the_emulator(self):
        self.uc = unicorn.Uc(unicorn.UC_ARCH_PPC, unicorn.UC_MODE_PPC32 | unicorn.UC_MODE_BIG_ENDIAN)
        self.uc.mem_map(0, 0x100000)
        self.stubs = {}
        rng = random.Random(603)
        inputs = [[*(rng.getrandbits(32) for _ in range(3)), a, b, rng.getrandbits(32), MEMORY + 32, rng.randrange(-8, 9) * 2 & 0xFFFFFFFF,
                   *(rng.getrandbits(32) for _ in range(24)), rng.getrandbits(32), rng.getrandbits(3) << 29,
                   *(rng.choice((rng.getrandbits(32), rng.choice(EDGES))) for _ in range(16))] for a, b in pairs(rng)]
        cases = ppc_cases()
        functions, names = [], []
        for i, (_, code, _) in enumerate(cases):
            base = CODE + i * 64
            stub = library.PowerPcIsaTest.AnalysisStub()
            entry = base - stub.layout.CODE_BASE
            words = [*struct.unpack(f">{len(code) // 4}I", code), 0x4E800020]
            insns = [ppc_decode(entry + 4 * n, word) for n, word in enumerate(words)]
            stub.labels = {entry + 4 * n for n in range(len(words))}
            functions.append(ppc_emit_function(stub, {"entry": entry, "end": entry + 4 * len(words), "insns": insns}))
            names.append(f"fn_{base:06X}")
        self.compare(cases, inputs, library.PowerPcIsaTest.PRELUDE + "\n".join(functions)
                     + f"\nstatic void (*const functions[])(void) = {{ {', '.join(names)} }};\n" + self.MAIN)


if __name__ == "__main__":
    unittest.main()
