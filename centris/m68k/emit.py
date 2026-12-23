"""Translate analysed 68k functions to C source."""
from ..traps import trap_name
from .decode import FPU_CONDS, FPU_DYADIC, FPU_FORMAT_SIZE, FPU_MONADIC, is_auto_pop

BITS = {1: 8, 2: 16, 4: 32}
MASK = {1: "0xFFu", 2: "0xFFFFu", 4: "0xFFFFFFFFu"}
CC = {"t": "1", "f": "0", "hi": "CC_HI", "ls": "CC_LS", "cc": "CC_CC", "cs": "CC_CS", "ne": "CC_NE",
      "eq": "CC_EQ", "vc": "CC_VC", "vs": "CC_VS", "pl": "CC_PL", "mi": "CC_MI", "ge": "CC_GE",
      "lt": "CC_LT", "gt": "CC_GT", "le": "CC_LE"}
TERMINATORS = {"bra", "rts", "rtd", "rte", "rtr", "jmp", "illegal", "stop", "reset", "trap"}


def fname(addr):
    return f"f_{addr:06X}"


def label(addr):
    return f"L_{addr:06X}"


def hx(v):
    return f"0x{v & 0xFFFFFFFF:X}u"


class FuncEmitter:
    def __init__(self, an, func, all_funcs):
        self.an, self.f, self.all = an, func, all_funcs
        self.t = 0
        self.lines = []
        self.labels = func.labels() | set(func.errors)
        self.uses_tail = False
        self.mod = an.module_at(func.entry)

    def ax(self, addr):
        """A guest address as C: relative to the load address inside a code module."""
        if self.mod and self.mod.base <= addr <= self.mod.end:
            return f"(mb + {hx(addr - self.mod.base)})"
        return hx(addr)

    def direct_call(self, target):
        prefix = "rt_module_base = mb; " if self.mod else ""
        return f"{prefix}{fname(target)}();"

    def tmp(self):
        self.t += 1
        return f"t{self.t}"

    # ---- operands -----------------------------------------------------------------
    def idx(self, ea):
        r = ea.xreg
        base = f"D({r[1]})" if r[0] == "d" else f"A({r[1]})"
        if not ea.xlong:
            base = f"SX16({base})"
        if ea.xscale != 1:
            base = f"({base} * {ea.xscale}u)"
        return base

    def addr(self, ea, sz, out):
        m, r = ea.mode, ea.reg
        t = self.tmp()
        if ea.full and len(ea.full) == 4 and ea.full[2]:
            bs, is_, iis, od = ea.full
            x = f" + {self.idx(ea)}" if ea.xreg else ""
            if m == "pci":
                base = self.ax(ea.addr)
            elif m == "absidx":
                base = hx(ea.disp)
            else:
                base = f"A({r}) + {hx(ea.disp)}"
            indirect = self.tmp()
            if iis in (1, 2, 3):
                out.append(f"uint32_t {indirect} = RD32({base}{x});")
                post = ""
            else:
                out.append(f"uint32_t {indirect} = RD32({base});")
                post = x
            out.append(f"uint32_t {t} = {indirect} + {hx(od)}{post};")
            return t
        if m == "ind":
            out.append(f"uint32_t {t} = A({r});")
        elif m == "pi":
            inc = 2 if (r == 7 and sz == 1) else sz
            out.append(f"uint32_t {t} = A({r}); A({r}) += {inc};")
        elif m == "pd":
            inc = 2 if (r == 7 and sz == 1) else sz
            out.append(f"A({r}) -= {inc}; uint32_t {t} = A({r});")
        elif m == "d16":
            out.append(f"uint32_t {t} = A({r}) + {hx(ea.disp)};")
        elif m == "idx":
            x = f" + {self.idx(ea)}" if ea.xreg else ""
            out.append(f"uint32_t {t} = A({r}) + {hx(ea.disp)}{x};")
        elif m == "absidx":
            x = f" + {self.idx(ea)}" if ea.xreg else ""
            out.append(f"uint32_t {t} = {hx(ea.disp)}{x};")
        elif m in ("aw", "al", "pcd"):
            return self.ax(ea.addr)
        elif m == "pci":
            out.append(f"uint32_t {t} = {self.ax(ea.addr)} + {self.idx(ea)};")
        else:
            raise ValueError(f"no address for {m}")
        return t

    def read(self, ea, sz, out, at=None):
        m, r = ea.mode, ea.reg
        if m == "dn":
            return f"D({r})" if sz == 4 else f"(D({r}) & {MASK[sz]})"
        if m == "an":
            return f"A({r})" if sz == 4 else f"(A({r}) & {MASK[sz]})"
        if m == "imm":
            return hx(ea.imm & int(MASK[sz][:-1], 16))
        a = at if at is not None else self.addr(ea, sz, out)
        v = self.tmp()
        out.append(f"uint32_t {v} = RD{BITS[sz]}({a});")
        return v

    def write(self, ea, sz, val, out, at=None):
        m, r = ea.mode, ea.reg
        if m == "dn":
            out.append(f"D({r}) = {val};" if sz == 4 else f"SETD{BITS[sz]}({r}, {val});")
        elif m == "an":
            out.append(f"A({r}) = {val};")
        else:
            a = at if at is not None else self.addr(ea, sz, out)
            out.append(f"WR{BITS[sz]}({a}, {val});")

    def rmw(self, ea, sz, out, fn):
        """Read-modify-write: fn(value_expr) -> (stmts, result_expr or None)"""
        at = None
        if ea.mode not in ("dn", "an"):
            at = self.addr(ea, sz, out)
        d = self.read(ea, sz, out, at)
        res = fn(d)
        if res is not None:
            self.write(ea, sz, res, out, at)

    def fp_read(self, ea, fmt, out):
        if ea.mode == "fp":
            return f"cpu.fp[{ea.reg}]"
        if ea.mode == "imm":
            raw = (ea.raw or b"").ljust(12, b"\0")
            words = [int.from_bytes(raw[i:i + 2], "big") for i in range(0, 12, 2)]
            return f"rt_fpu_imm({fmt}, " + ", ".join(f"0x{w:X}u" for w in words) + ")"
        if ea.mode == "dn":
            return f"rt_fpu_reg_value({fmt}, D({ea.reg}))"
        at = self.addr(ea, FPU_FORMAT_SIZE[fmt], out)
        return f"rt_fpu_load({fmt}, {at})"

    def fp_store(self, ea, fmt, val, opmode, out):
        if ea.mode == "dn":
            v = self.tmp()
            out.append(f"uint32_t {v} = rt_fpu_reg_store_value({fmt}, {val});")
            self.write(ea, FPU_FORMAT_SIZE[fmt], v, out)
            return
        at = self.addr(ea, FPU_FORMAT_SIZE[fmt], out)
        if fmt == 3:
            k = f"rt_fpu_kfactor({opmode})"
        elif fmt == 7:
            k = f"rt_fpu_kfactor(D({(opmode >> 4) & 7}))"
        else:
            k = "0"
        out.append(f"rt_fpu_store({fmt}, {at}, {val}, {k});")

    def fpu_general(self, ins, out):
        fmt, opclass, opmode = ins.extra
        out.append(f"cpu.fpiar = {self.ax(ins.addr)};")
        if opclass == 3:
            value = f"cpu.fp[{ins.src.reg}]"
            self.fp_store(ins.dst, fmt, value, opmode, out)
            return
        src = self.fp_read(ins.src, fmt, out)
        dst = ins.dst.reg
        if ins.op == "fcmp":
            out.append(f"rt_fpu_compare(cpu.fp[{dst}], {src});")
        elif ins.op == "ftst":
            out.append(f"rt_fpu_test({src});")
        elif ins.op == "fsincos":
            out.append(f"rt_fpu_sincos({src}, {dst}, {opmode & 7});")
        else:
            put = "rt_fpu_put_forced" if opmode & 0x40 else "rt_fpu_put"
            out.append(f"{put}({dst}, rt_fpu_op({opmode}, {src}, cpu.fp[{dst}]));")

    def fpu_control(self, ins, out):
        is_write, mask = ins.extra
        ea = ins.src
        store = 1 if is_write else 0
        if ea.mode == "imm" and not is_write:
            raw = (ea.raw or ea.imm.to_bytes(4, "big")).ljust(12, b"\0")
            stream = [int.from_bytes(raw[i:i + 4], "big") for i in (0, 4, 8)]
            values = [0, 0, 0]
            pos = 0
            for slot, bit in enumerate((4, 2, 1)):
                if mask & bit:
                    values[slot] = stream[pos]
                    pos += 1
            out.append(f"rt_fpu_ctl_imm({mask}, " + ", ".join(hx(v) for v in values) + ");")
            return
        if ea.mode in ("dn", "an"):
            value = f"D({ea.reg})" if ea.mode == "dn" else f"A({ea.reg})"
            if is_write:
                out.append(f"{value} = rt_fpu_ctl_value({mask});")
            else:
                out.append(f"rt_fpu_ctl_write({mask}, {value});")
            return
        if ea.mode in ("pi", "pd"):
            adjust = 1 if ea.mode == "pi" else 2
            out.append(f"A({ea.reg}) = rt_fpu_movem_ctl(A({ea.reg}), {mask}, {store}, {adjust});")
            return
        at = self.addr(ea, 4, out)
        out.append(f"rt_fpu_movem_ctl({at}, {mask}, {store}, 0);")

    def fpu_movem_data(self, ins, out):
        is_write, mask, dynamic, maskreg, postorder = ins.extra
        ea = ins.src
        maskexpr = f"(D({maskreg}) & 0xFFu)" if dynamic else str(mask)
        store = 1 if is_write else 0
        order = 1 if postorder else 0
        if ea.mode in ("pi", "pd"):
            adjust = 1 if ea.mode == "pi" else 2
            out.append(f"A({ea.reg}) = rt_fpu_movem_data(A({ea.reg}), {maskexpr}, {store}, {order}, {adjust});")
            return
        at = self.addr(ea, 12, out)
        out.append(f"rt_fpu_movem_data({at}, {maskexpr}, {store}, {order}, 0);")

    def bitfield(self, ins, out):
        dstreg, doff, off, dwid, width = ins.extra
        d = ins.dst
        mem = d.mode != "dn"
        if doff:
            offexpr = f"D({off})" if mem else f"(D({off}) & 31u)"
        else:
            offexpr = str(off)
        widthexpr = f"(D({width}) & 31u)" if dwid else str(width)
        ov, wv, field = self.tmp(), self.tmp(), self.tmp()
        at = self.addr(d, 1, out) if mem else None
        if mem:
            out.append(f"int32_t {ov} = (int32_t)({offexpr});")
        else:
            out.append(f"uint32_t {ov} = ({offexpr}) & 31u;")
        out.append(f"uint32_t {wv} = bf_width32({widthexpr});")
        inserted = None
        if ins.op == "bfins":
            inserted = self.tmp()
            out.append(f"uint32_t {inserted} = bf_lowbits32(D({dstreg}), {wv});")
            flagvalue = inserted
        else:
            if mem:
                out.append(f"uint32_t {field} = bf_mem_read({at}, {ov}, {wv});")
            else:
                out.append(f"uint32_t {field} = bf_extu32(D({d.reg}), {ov}, {wv});")
            flagvalue = field
        out.append(f"cpu.n = ({flagvalue} >> ({wv} - 1)) & 1; cpu.z = {flagvalue} == 0; cpu.v = 0; cpu.c = 0;")
        if ins.op == "bftst":
            return
        if ins.op == "bfextu":
            out.append(f"D({dstreg}) = {field};")
            return
        if ins.op == "bfexts":
            out.append(f"D({dstreg}) = bf_sx32({field}, {wv});")
            return
        if ins.op == "bfffo":
            index = f"bf_ffo32({field}, {wv})"
            if mem:
                out.append(f"D({dstreg}) = (uint32_t)({ov} + (int32_t){index});")
            else:
                out.append(f"D({dstreg}) = {ov} + {index};")
            return
        if ins.op == "bfclr":
            newvalue = "0"
        elif ins.op == "bfset":
            newvalue = f"bf_lowbits32(0xFFFFFFFFu, {wv})"
        elif ins.op == "bfchg":
            newvalue = f"({field} ^ bf_lowbits32(0xFFFFFFFFu, {wv}))"
        else:
            newvalue = inserted
        if mem:
            out.append(f"bf_mem_write({at}, {ov}, {wv}, {newvalue});")
        else:
            out.append(f"D({d.reg}) = bf_insert32(D({d.reg}), {ov}, {wv}, {newvalue});")

    # ---- instructions ---------------------------------------------------------------
    def call_static(self, target, ret, out, returns=True):
        out.append(f"PUSH32({self.ax(ret)});")
        if target in self.all:
            out.append(self.direct_call(target))
        else:
            out.append(f"rt_call({self.ax(target)});")
        if returns:
            out.append(f"if (cpu.pc != {self.ax(ret)}) goto resync;")
        else:
            out.append("return;")

    def insn(self, ins, out):
        op, sz, s, d = ins.op, ins.sz, ins.src, ins.dst
        nxt = ins.addr + ins.length
        N = BITS.get(sz)
        if op == "move":
            v = self.read(s, sz, out)
            tv = self.tmp()
            out.append(f"uint32_t {tv} = {v}; log{N}({tv});")
            self.write(d, sz, tv, out)
        elif op == "movea":
            v = self.read(s, sz, out)
            out.append(f"A({d.reg}) = {'SX16(' + v + ')' if sz == 2 else v};")
        elif op in ("bftst", "bfextu", "bfchg", "bfexts", "bfclr", "bfffo", "bfset", "bfins"):
            self.bitfield(ins, out)
        elif op == "cas":
            dc, du = ins.extra
            at = self.addr(d, sz, out)
            memv = self.tmp()
            out.append(f"uint32_t {memv} = RD{N}({at});")
            out.append(f"cmp{N}(D({dc}), {memv});")
            out.append("if (cpu.z) {")
            out.append(f"WR{N}({at}, D({du}));")
            out.append("} else {")
            if sz == 1:
                out.append(f"SETD8({dc}, {memv});")
            elif sz == 2:
                out.append(f"SETD16({dc}, {memv});")
            else:
                out.append(f"D({dc}) = {memv};")
            out.append("}")
        elif op == "cas2":
            dc1, du1, rn1, dc2, du2, rn2 = ins.extra
            r1 = f"D({rn1 & 7})" if rn1 < 8 else f"A({rn1 & 7})"
            r2 = f"D({rn2 & 7})" if rn2 < 8 else f"A({rn2 & 7})"
            v1, v2, ok = self.tmp(), self.tmp(), self.tmp()
            out.append(f"uint32_t {v1} = RD{N}({r1});")
            out.append(f"uint32_t {v2} = RD{N}({r2});")
            out.append(f"cmp{N}(D({dc1}), {v1});")
            out.append(f"uint32_t {ok} = cpu.z;")
            out.append(f"if ({ok}) {{ cmp{N}(D({dc2}), {v2}); {ok} = cpu.z; }}")
            out.append(f"if ({ok}) {{")
            out.append(f"WR{N}({r1}, D({du1}));")
            out.append(f"WR{N}({r2}, D({du2}));")
            out.append("} else {")
            if sz == 2:
                out.append(f"SETD16({dc2}, {v2});")
                out.append(f"SETD16({dc1}, {v1});")
            else:
                out.append(f"D({dc2}) = {v2};")
                out.append(f"D({dc1}) = {v1};")
            out.append("}")
        elif op in ("cmp2", "chk2"):
            is_addr, rn = ins.extra
            at = self.addr(s, sz, out)
            lo, hi, rv = self.tmp(), self.tmp(), self.tmp()
            if sz == 1:
                lower = f"(int32_t)(int8_t)RD8({at})"
                upper = f"(int32_t)(int8_t)RD8({at} + 1)"
            elif sz == 2:
                lower = f"(int32_t)(int16_t)RD16({at})"
                upper = f"(int32_t)(int16_t)RD16({at} + 2)"
            else:
                lower = f"(int32_t)RD32({at})"
                upper = f"(int32_t)RD32({at} + 4)"
            out.append(f"int32_t {lo} = {lower};")
            out.append(f"int32_t {hi} = {upper};")
            if is_addr:
                regvalue = f"(int32_t)A({rn})"
            elif sz == 1:
                regvalue = f"(int32_t)(int8_t)D({rn})"
            elif sz == 2:
                regvalue = f"(int32_t)(int16_t)D({rn})"
            else:
                regvalue = f"(int32_t)D({rn})"
            out.append(f"int32_t {rv} = {regvalue};")
            out.append(f"cpu.z = {rv} == {lo} || {rv} == {hi};")
            out.append(f"cpu.c = {lo} <= {hi} ? ({rv} < {lo} || {rv} > {hi}) : ({rv} > {hi} && {rv} < {lo});")
            if op == "chk2":
                out.append(f"if (cpu.c) {{ rt_fatal_at({self.ax(ins.addr)}, \"CHK2\"); return; }}")
        elif op == "movep":
            dr, ar, disp, tomem = ins.extra
            base = self.tmp()
            out.append(f"uint32_t {base} = A({ar}) + {disp};")
            if tomem:
                if sz == 2:
                    lanes = ((8, 0), (0, 2))
                else:
                    lanes = ((24, 0), (16, 2), (8, 4), (0, 6))
                for shift, byteoff in lanes:
                    out.append(f"WR8({base} + {byteoff}, D({dr}) >> {shift});")
            elif sz == 2:
                out.append(f"SETD16({dr}, (RD8({base}) << 8) | RD8({base} + 2));")
            else:
                out.append(f"D({dr}) = (RD8({base}) << 24) | (RD8({base} + 2) << 16) | (RD8({base} + 4) << 8) | RD8({base} + 6);")
        elif op in ("pack", "unpk"):
            srcr, dstr, mem, adj = ins.extra
            if mem:
                if op == "pack":
                    out.append(f"A({srcr}) -= 2;")
                    v = self.tmp()
                    out.append(f"uint32_t {v} = bcd_pack(RD16(A({srcr})), {hx(adj)});")
                    out.append(f"A({dstr}) -= {'2' if dstr == 7 else '1'};")
                    out.append(f"WR8(A({dstr}), {v});")
                else:
                    out.append(f"A({srcr}) -= {'2' if srcr == 7 else '1'};")
                    v = self.tmp()
                    out.append(f"uint32_t {v} = bcd_unpk(RD8(A({srcr})), {hx(adj)});")
                    out.append(f"A({dstr}) -= 2;")
                    out.append(f"WR16(A({dstr}), {v});")
            elif op == "pack":
                out.append(f"SETD8({dstr}, bcd_pack(D({srcr}), {hx(adj)}));")
            else:
                out.append(f"SETD16({dstr}, bcd_unpk(D({srcr}), {hx(adj)}));")
        elif op == "moveq":
            out.append(f"D({d.reg}) = {hx(s.imm)}; log32(D({d.reg}));")
        elif op == "lea":
            out.append(f"A({d.reg}) = {self.addr(s, 4, out)};")
        elif op == "pea":
            a = self.addr(s, 4, out)
            out.append(f"PUSH32({a});")
        elif op == "clr":
            self.write(d, sz, "0", out)
            out.append("cpu.n = 0; cpu.z = 1; cpu.v = 0; cpu.c = 0;")
        elif op == "tst":
            v = self.read(d, sz, out)
            out.append(f"log{N}({v});")
        elif op in ("add", "sub", "addq", "subq", "and", "or", "eor", "cmp", "addx_", ):
            base = op.rstrip("q") if op in ("addq", "subq") else op
            sv = self.read(s, sz, out)
            if base == "cmp":
                dv = self.read(d, sz, out)
                out.append(f"cmp{N}({sv}, {dv});")
                return
            ts = self.tmp()
            out.append(f"uint32_t {ts} = {sv};")

            def f(dv):
                r = self.tmp()
                if base in ("add", "sub"):
                    out.append(f"uint32_t {r} = {base}{N}({ts}, {dv});")
                else:
                    cop = {"and": "&", "or": "|", "eor": "^"}[base]
                    out.append(f"uint32_t {r} = ({dv} {cop} {ts}) & {MASK[sz]}; log{N}({r});")
                return r
            self.rmw(d, sz, out, f)
        elif op in ("or_ccr", "and_ccr", "eor_ccr", "or_sr", "and_sr", "eor_sr"):
            cop = {"or": "|", "and": "&", "eor": "^"}[op.split("_")[0]]
            out.append(f"set_ccr(get_ccr() {cop} {hx(s.imm & 0x1F)});")
        elif op in ("addqa", "subqa"):
            out.append(f"A({d.reg}) {'+' if op == 'addqa' else '-'}= {hx(s.imm)};")
        elif op in ("adda", "suba"):
            v = self.read(s, sz, out)
            if sz == 2:
                v = f"SX16({v})"
            out.append(f"A({d.reg}) {'+' if op == 'adda' else '-'}= {v};")
        elif op == "cmpa":
            v = self.read(s, sz, out)
            if sz == 2:
                v = f"SX16({v})"
            out.append(f"cmp32({v}, A({d.reg}));")
        elif op == "cmpm":
            sv = self.read(s, sz, out)
            dv = self.read(d, sz, out)
            out.append(f"cmp{N}({sv}, {dv});")
        elif op in ("addx", "subx"):
            ry, rx, mem = ins.extra
            if mem:
                sv = self.read(_pd(ry), sz, out)
                a = self.addr(_pd(rx), sz, out)
                dv = self.tmp()
                out.append(f"uint32_t {dv} = RD{N}({a}); WR{N}({a}, {op}{N}({sv}, {dv}));")
            else:
                r = self.tmp()
                out.append(f"uint32_t {r} = {op}{N}(D({ry}), D({rx}));")
                self.write(_dn(rx), sz, r, out)
        elif op in ("abcd", "sbcd"):
            ry, rx, mem = ins.extra
            helper = "bcd_add8" if op == "abcd" else "bcd_sub8"
            if mem:
                sv = self.read(_pd(ry), 1, out)
                a = self.addr(_pd(rx), 1, out)
                dv = self.tmp()
                out.append(f"uint32_t {dv} = RD8({a}); WR8({a}, {helper}({sv}, {dv}));")
            else:
                out.append(f"SETD8({rx}, {helper}(D({ry}), D({rx})));")
        elif op == "nbcd":
            def nbcd(dv):
                r = self.tmp()
                out.append(f"uint32_t {r} = bcd_neg8({dv});")
                return r
            self.rmw(d, 1, out, nbcd)
        elif op in ("neg", "negx", "not"):
            def f(dv):
                r = self.tmp()
                if op == "not":
                    out.append(f"uint32_t {r} = (~{dv}) & {MASK[sz]}; log{N}({r});")
                else:
                    out.append(f"uint32_t {r} = {op}{N}({dv});")
                return r
            self.rmw(d, sz, out, f)
        elif op == "ext":
            if sz == 2:
                out.append(f"SETD16({d.reg}, SX8(D({d.reg}))); log16(D({d.reg}));")
            else:
                out.append(f"D({d.reg}) = SX16(D({d.reg})); log32(D({d.reg}));")
        elif op == "extb":
            out.append(f"D({d.reg}) = SX8(D({d.reg})); log32(D({d.reg}));")
        elif op == "swap":
            out.append(f"D({d.reg}) = (D({d.reg}) >> 16) | (D({d.reg}) << 16); log32(D({d.reg}));")
        elif op == "exg":
            a = ("D" if s.mode == "dn" else "A") + f"({s.reg})"
            b = ("D" if d.mode == "dn" else "A") + f"({d.reg})"
            out.append(f"uint32_t tx = {a}; {a} = {b}; {b} = tx;")
        elif op == "link":
            r = d.reg
            out.append(f"PUSH32(A({r})); A({r}) = A(7); A(7) += {hx(s.imm)};")
        elif op == "unlk":
            r = d.reg
            out.append(f"A(7) = A({r}); A({r}) = POP32();")
        elif op == "movem":
            self.movem(ins, out)
        elif op in ("mulu", "muls"):
            v = self.read(s, 2, out)
            out.append(f"D({d.reg}) = {op}16({v}, D({d.reg}));")
        elif op in ("divu", "divs"):
            v = self.read(s, 2, out)
            out.append(f"D({d.reg}) = {op}16({v}, D({d.reg}), {self.ax(ins.addr)});")
        elif op[:-1] in ("as", "ls", "rox", "ro"):
            fn = op + str(N)
            if s.mode == "imm":
                cnt = str(s.imm)
            else:
                cnt = f"(D({s.reg}) & 63u)"

            def f(dv):
                r = self.tmp()
                out.append(f"uint32_t {r} = {fn}({dv}, {cnt});")
                return r
            self.rmw(d, sz, out, f)
        elif op in ("btst", "bchg", "bclr", "bset"):
            bits = 31 if d.mode == "dn" else 7
            b = self.tmp()
            bv = hx(s.imm & bits) if s.mode == "imm" else f"(D({s.reg}) & {bits}u)"
            out.append(f"uint32_t {b} = {bv};")
            szz = 4 if d.mode == "dn" else 1

            def f(dv):
                out.append(f"cpu.z = !(({dv} >> {b}) & 1u);")
                if op == "btst":
                    return None
                r = self.tmp()
                e = {"bchg": f"{dv} ^ (1u << {b})", "bclr": f"{dv} & ~(1u << {b})", "bset": f"{dv} | (1u << {b})"}[op]
                out.append(f"uint32_t {r} = {e};")
                return r
            self.rmw(d, szz, out, f)
        elif op == "scc":
            self.write(d, 1, f"({CC[ins.cond]} ? 0xFFu : 0u)", out)
        elif op == "tas":
            def f(dv):
                out.append(f"log8({dv});")
                return f"({dv} | 0x80u)"
            self.rmw(d, 1, out, f)
        elif op == "nop":
            pass
        elif op == "bcc":
            if ins.target <= ins.addr:
                out.append(f"POLL({self.ax(ins.addr)});")
            out.append(f"if ({CC[ins.cond]}) goto {label(ins.target)};")
        elif op == "bra":
            if ins.target <= ins.addr:
                out.append(f"POLL({self.ax(ins.addr)});")
            out.append(f"goto {label(ins.target)};")
        elif op == "dbcc":
            r = d.reg
            if ins.target <= ins.addr:
                out.append(f"POLL({self.ax(ins.addr)});")
            out.append(f"if (!({CC[ins.cond]})) {{ uint32_t c = (D({r}) - 1u) & 0xFFFFu; SETD16({r}, c); "
                       f"if (c != 0xFFFFu) goto {label(ins.target)}; }}")
        elif op == "bsr":
            self.call_static(ins.target, nxt, out, ins.addr not in self.f.nonreturn_calls)
        elif op == "jsr":
            if ins.addr in self.f.switches:
                self.switch(ins, out)
                return
            kind, t = self.an.static_target(d, ins.addr)
            if kind:
                self.call_static(t, nxt, out, ins.addr not in self.f.nonreturn_calls)
            else:
                a = self.addr(d, 4, out)
                out.append(f"PUSH32({self.ax(nxt)}); rt_call({a}); if (cpu.pc != {self.ax(nxt)}) goto resync;")
        elif op == "jmp":
            kind, t = self.an.static_target(d, ins.addr)
            if kind == "code" and d.mode == "pcd":
                out.append(f"goto {label(t)};")
            elif kind:
                if t in self.all:
                    out.append(f"{self.direct_call(t)} return;")
                else:
                    out.append(f"rt_call({self.ax(t)}); return;")
            elif ins.addr in self.f.popped_returns:
                out.append(f"cpu.pc = A({d.reg}); return;")
            else:
                a = self.addr(d, 4, out)
                out.append(f"cpu.pc = {a}; goto resync_jmp;")
                self.uses_tail = True
        elif op == "rts":
            out.append("cpu.pc = POP32(); return;")
        elif op == "rtd":
            out.append(f"cpu.pc = POP32(); A(7) += {hx(ins.extra)}; return;")
        elif op == "rtr":
            out.append("set_ccr(POP16()); cpu.pc = POP32(); return;")
        elif op == "aline" and is_auto_pop(ins.extra):
            out.append(f"{{ uint32_t caller = POP32(); TRAP(0x{ins.extra & ~0x0400:04X}); cpu.pc = caller; }}"
                       f" /* {trap_name(ins.extra)}, auto-pop */")
            out.append("return;")
        elif op == "aline":
            out.append(f"TRAP(0x{ins.extra:04X}); /* {trap_name(ins.extra)} */")
            if ins.extra in (0xA9F4, 0xA9C9):
                out.append("return;")
        elif op == "move_to_ccr":
            v = self.read(s, 2, out)
            out.append(f"set_ccr({v});")
        elif op == "move_to_sr":
            v = self.read(s, 2, out)
            out.append(f"set_sr({v});")
        elif op in ("move_from_sr", "move_from_ccr"):
            self.write(d, 2, "get_sr()" if op == "move_from_sr" else "get_ccr()", out)
        elif op == "chk":
            v = self.read(s, sz, out)
            ty = "int16_t" if sz == 2 else "int32_t"
            out.append(f"if (({ty})D({d.reg}) < 0 || ({ty})D({d.reg}) > ({ty}){v}) rt_fatal_at({self.ax(ins.addr)}, \"CHK\");")
        elif op in ("divl", "mull"):
            ext = ins.extra
            divisor = self.read(s, 4, out)
            # 32-bit-result MULx.L/DIVx.L: the destination register is the Dq field (bits 14-12).
            rd = (ext >> 12) & 7
            is_signed = (ext & 0x800) != 0
            if op == "divl":
                if is_signed:
                    out.append(f"if (!{divisor}) rt_fatal_at({self.ax(ins.addr)}, \"division by zero\");")
                    out.append(f"{{ int64_t dv = (int64_t)(int32_t)D({rd}) / (int32_t){divisor}; "
                               f"D({rd}) = (uint32_t)dv; cpu.n = (int32_t)D({rd}) < 0; cpu.z = D({rd}) == 0; cpu.v = 0; cpu.c = 0; }}")
                else:
                    out.append(f"if (!{divisor}) rt_fatal_at({self.ax(ins.addr)}, \"division by zero\");")
                    out.append(f"{{ uint64_t dv = (uint64_t)D({rd}) / {divisor}; "
                               f"D({rd}) = (uint32_t)dv; cpu.n = (int32_t)D({rd}) < 0; cpu.z = D({rd}) == 0; cpu.v = dv > 0xFFFFFFFFu; cpu.c = 0; }}")
                out.append(f"log32(D({rd}));")
            else:
                if is_signed:
                    out.append(f"{{ int64_t m = (int64_t)(int32_t)D({rd}) * (int32_t){divisor}; "
                               f"D({rd}) = (uint32_t)m; cpu.n = (int32_t)D({rd}) < 0; cpu.z = D({rd}) == 0; cpu.v = m != (int64_t)(int32_t)D({rd}); cpu.c = 0; }}")
                else:
                    out.append(f"{{ uint64_t m = (uint64_t)D({rd}) * {divisor}; "
                               f"D({rd}) = (uint32_t)m; cpu.n = (int32_t)D({rd}) < 0; cpu.z = D({rd}) == 0; cpu.v = m > 0xFFFFFFFFu; cpu.c = 0; }}")
                out.append(f"log32(D({rd}));")
        elif op in tuple(FPU_MONADIC.values()) + tuple(FPU_DYADIC.values()) + ("fsincos", "ftst"):
            self.fpu_general(ins, out)
        elif op == "fmovecr":
            out.append(f"cpu.fpiar = {self.ax(ins.addr)};")
            out.append(f"rt_fpu_put({d.reg}, rt_fpu_rom({ins.extra}));")
        elif op == "fbcc":
            if ins.cond not in ("f", "sf"):
                if ins.target <= ins.addr:
                    out.append(f"POLL({self.ax(ins.addr)});")
                out.append(f"if (rt_fpu_cond({FPU_CONDS.index(ins.cond)})) goto {label(ins.target)};")
        elif op == "fdbcc":
            r = d.reg
            if ins.target <= ins.addr:
                out.append(f"POLL({self.ax(ins.addr)});")
            cond = FPU_CONDS.index(ins.cond)
            out.append(f"if (!rt_fpu_cond({cond})) {{ uint32_t c = (D({r}) - 1u) & 0xFFFFu; SETD16({r}, c); "
                       f"if (c != 0xFFFFu) goto {label(ins.target)}; }}")
        elif op == "fscc":
            self.write(d, 1, f"(rt_fpu_cond({FPU_CONDS.index(ins.cond)}) ? 0xFFu : 0u)", out)
        elif op == "trap":
            out.append(f"rt_fatal_at({self.ax(ins.addr)}, \"TRAP #{ins.extra}\"); return;")
        elif op == "trapv":
            out.append(f"if (cpu.v) {{ rt_fatal_at({self.ax(ins.addr)}, \"TRAPV\"); return; }}")
        elif op == "trapcc":
            out.append(f"if ({CC[ins.cond]}) {{ rt_fatal_at({self.ax(ins.addr)}, \"TRAPcc {ins.cond}\"); return; }}")
        elif op == "ftrapcc":
            out.append(f"if (rt_fpu_cond({FPU_CONDS.index(ins.cond)})) rt_fatal_at({self.ax(ins.addr)}, \"FTRAPcc\");")
        elif op == "fsave":
            if d.mode == "pd":
                out.append(f"A({d.reg}) -= 28; rt_fpu_save(A({d.reg}));")
            else:
                at = self.addr(d, 4, out)
                out.append(f"rt_fpu_save({at});")
        elif op == "frestore":
            if s.mode == "pi":
                out.append(f"A({s.reg}) += rt_fpu_restore(A({s.reg}));")
            else:
                at = self.addr(s, 4, out)
                out.append(f"rt_fpu_restore({at});")
        elif op == "fmovectl":
            self.fpu_control(ins, out)
        elif op == "fmovemfp":
            self.fpu_movem_data(ins, out)
        elif op in ("movec", "move_usp"):
            out.append("/* privileged register move ignored */")
        else:
            out.append(f"rt_fatal_at({self.ax(ins.addr)}, \"unsupported instruction {op}\"); return;")

    def movem(self, ins, out):
        mask, to_regs = ins.extra
        sz, d = ins.sz, ins.dst
        N = BITS[sz]
        regs = [f"D({i})" for i in range(8)] + [f"A({i})" for i in range(8)]
        a = self.tmp()
        if not to_regs:
            if d.mode == "pd":
                out.append(f"uint32_t {a} = A({d.reg});")
                for bit in range(16):
                    if mask & (1 << bit):
                        out.append(f"{a} -= {sz}; WR{N}({a}, {regs[15 - bit]});")
                out.append(f"A({d.reg}) = {a};")
            else:
                out.append(f"uint32_t {a} = {self.addr(d, sz, out)};")
                for bit in range(16):
                    if mask & (1 << bit):
                        out.append(f"WR{N}({a}, {regs[bit]}); {a} += {sz};")
        else:
            if d.mode == "pi":
                out.append(f"uint32_t {a} = A({d.reg});")
            else:
                out.append(f"uint32_t {a} = {self.addr(d, sz, out)};")
            for bit in range(16):
                if mask & (1 << bit):
                    v = f"SX16(RD16({a}))" if sz == 2 else f"RD32({a})"
                    out.append(f"{regs[bit]} = {v}; {a} += {sz};")
            if d.mode == "pi":
                out.append(f"A({d.reg}) = {a};")

    def switch(self, ins, out):
        kind, cases, default, extra = self.f.switches[ins.addr]
        dflt = f"goto {label(default)};" if default is not None else \
            f"rt_fatal_at({self.ax(ins.addr)}, \"switch without default\"); return;"
        if kind == "swtr":
            lo, hi = extra
            out.append("int32_t sv = (int16_t)D(0);")
            out.append(f"if (sv > {hi} || sv < {lo}) {{ {dflt} }}")
        elif kind == "swtw":
            out.append("int32_t sv = (int16_t)D(0);")
        else:
            out.append("int32_t sv = (int32_t)D(0);")
        out.append("switch (sv) {")
        for v, t in cases:
            if t is None:
                out.append(f"case {v}: rt_fatal_at({self.ax(ins.addr)}, \"null switch case\"); return;")
            else:
                out.append(f"case {v}: goto {label(t)};")
        out.append(f"default: {dflt}")
        out.append("}")

    # ---- function -----------------------------------------------------------------
    def emit(self):
        f = self.f
        L = self.lines
        L.append(f"void {fname(f.entry)}(void)\n{{")
        L.append("    int tail = 0;")
        if self.mod:
            L.append("    const uint32_t mb = rt_module_base;  /* where this copy of the module was loaded */")
        addrs = sorted(set(f.insns) | set(f.errors))
        if not addrs or addrs[0] != f.entry:
            L.append(f"    goto {label(f.entry)};")
        for i, a in enumerate(addrs):
            if a in self.labels:
                L.append(f"{label(a)}:;")
            if a in f.errors:
                L.append(f"    rt_fatal_at({self.ax(a)}, \"{f.errors[a]}\"); return;")
                continue
            ins = f.insns[a]
            out = []
            self.t = 0
            self.insn(ins, out)
            L.append(f"    {{ /* {ins!r} */")
            for line in out:
                L.append("        " + line)
            L.append("    }")
            falls = ins.op not in TERMINATORS and not (ins.op == "jsr" and ins.addr in f.switches) \
                and not (ins.op in ("bsr", "jsr") and ins.addr in f.nonreturn_calls) \
                and not (ins.op == "aline" and (ins.extra in (0xA9F4, 0xA9C9) or is_auto_pop(ins.extra)))
            nxt = a + ins.length
            if falls and (i + 1 >= len(addrs) or addrs[i + 1] != nxt):
                if nxt in f.insns or nxt in f.errors:
                    L.append(f"    goto {label(nxt)};")
                    self.labels.add(nxt)
                else:
                    L.append(f"    rt_fatal_at({self.ax(nxt)}, \"fell off decoded code\"); return;")
        # resync: a callee returned somewhere other than its call site (longjmp-like)
        L.append("resync_jmp:")
        L.append("    tail = 1;")
        L.append("resync:")
        L.append("    switch (cpu.pc - mb) {" if self.mod else "    switch (cpu.pc) {")
        origin = self.mod.base if self.mod else 0
        for a in sorted(self.labels):
            if a in f.insns or a in f.errors:
                L.append(f"    case {hx(a - origin)}: goto {label(a)};")
        L.append("    default: break;")
        L.append("    }")
        L.append("    if (tail) rt_tail_jump(cpu.pc);")
        L.append("}")
        # labels referenced by fallthrough gotos must exist: re-render if new ones appeared
        return "\n".join(L)


def _dn(r):
    from .decode import EA
    return EA("dn", r)


def _pd(r):
    from .decode import EA
    return EA("pd", r)


def emit_function(an, func, all_funcs):
    fe = FuncEmitter(an, func, all_funcs)
    fe.emit()
    # A goto added for a non-contiguous fallthrough may target an address that wasn't
    # labelled during the first pass; a second pass with the final label set fixes it.
    fe2 = FuncEmitter(an, func, all_funcs)
    fe2.labels = fe.labels
    return fe2.emit()
