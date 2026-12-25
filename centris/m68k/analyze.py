"""Function discovery and control-flow recovery over the relocated code image."""
from .decode import DecodeError, Decoder, is_auto_pop, s16, s32

FLAG_NEUTRAL = {"addqa", "subqa", "adda", "suba", "lea", "movea"}
NORETURN_TRAPS = {0xA9F4, 0xA9C9}  # ExitToShell, SysError

# Aztec C runtime helpers in CODE 1 that read an inline case table after the JSR
# (offset in CODE 1 -> table kind). Used when the program was built with Aztec C.
AZTEC_SWITCH_HELPERS = {0x2A8: "swtw", 0x2BC: "swtl", 0x2D0: "swtr"}


class Function:
    def __init__(self, entry, weak):
        self.entry = entry
        self.weak = weak
        self.insns = {}
        self.errors = {}       # addr -> message (decode failure / out of code)
        self.switches = {}     # jsr addr -> (kind, cases [(value, target)], default, extra)
        self.jump_tables = {}  # jmp (An) addr -> [case targets]
        self.popped_returns = set()  # jmp (An) that returns through a popped return address
        self.branch_targets = set()
        self.return_points = set()
        self.nonreturn_calls = set()  # bsr/jsr addrs whose direct callee cannot return

    def labels(self):
        return {self.entry} | self.branch_targets | self.return_points


THINK_SWITCH_HELPERS = {
    # movea.l (a7)+,a0; move.w (a0)+,d1; loop: move.w (a0)+,d2; cmp (a0)+,d0; dbeq d1,loop;
    # tst.w d2; beq *; jmp d(a0,d2.w)
    "swtw": bytes.fromhex("205f 3218 3418 b058 57c9fffa 4a42 67fe 4ef020fc"),
    "swtl": bytes.fromhex("205f 3218 3418 b098 57c9fffa 4a42 67fe 4ef020fa"),
    # movea.l (a7)+,a0; move.w (a0)+,d1; move.w (a0)+,d2; cmp.w d2,d0; bgt default; sub.w d1,d0;
    # blt default; add.w d0,d0; lea 2(a0,d0.w),a0; default: move.w (a0),d0; beq *; jmp 0(a0,d0.w)
    "swtr": bytes.fromhex("205f 3218 3418 b042 6e0a 9041 6d06 d040 41f00002 3010 67fe 4ef00000"),
}


class Analysis:
    def __init__(self, prog, switch_helpers=None, extra_entries=()):
        self.prog = prog
        self.dec = Decoder(prog.read16)
        if switch_helpers is None:
            switch_helpers = AZTEC_SWITCH_HELPERS if prog.aztec else {}
        c1 = prog.segments[1].base if 1 in prog.segments else 0
        self.switch_helpers = self.find_switch_helpers()
        self.switch_helpers.update({c1 + off: kind for off, kind in switch_helpers.items()})
        self.extra_entries = tuple(extra_entries)
        self.functions = {}
        # Relocated references include callbacks whose address the code only stores.
        self.weak_candidates = set(getattr(prog, "code_references", ()))
        self.nonreturning = set()

    def find_switch_helpers(self):
        """The switch helpers THINK C links into every program and definition function it builds,
        found by their code. Calls reach them directly or through a table of jumps."""
        found = {}
        for seg in getattr(self.prog, "_all_segments", ()):
            data = bytes(seg.data)
            for kind, code in THINK_SWITCH_HELPERS.items():
                at = data.find(code)
                while at >= 0:
                    found[seg.base + at] = kind
                    at = data.find(code, at + 2)
            if not found:
                continue
            at = data.find(b"\x4e\xfa")                      # jmp helper(pc)
            while at >= 0:
                if not at & 1 and at + 4 <= len(data):
                    kind = found.get(seg.base + at + 2 + s16(data[at + 2] << 8 | data[at + 3]))
                    if kind:
                        found[seg.base + at] = kind
                at = data.find(b"\x4e\xfa", at + 1)
        return found

    def module_at(self, addr):
        """The code module holding `addr`, or None for the program's own code."""
        seg = self.prog.segment_at(addr)
        return seg if getattr(seg, "module", False) else None

    # ---- static target resolution -------------------------------------------------
    def static_target(self, ea, at):
        """Resolve the effective address of the JSR/JMP at `at` to (kind, addr): kind in code/jt/None.

        A code module runs with whatever A5 its caller had, so its A5-relative calls stay dynamic."""
        a5 = self.prog.a5
        if ea.mode in ("aw", "al", "pcd"):
            t = ea.addr & 0xFFFFFFFF
        elif ea.mode == "d16" and ea.reg == 5 and not getattr(self.prog.segment_at(at), "module", False):
            t = (a5 + ea.disp) & 0xFFFFFFFF
        else:
            return None, None
        if self.prog.is_jt_region(t):
            r = self.prog.resolve_jt(t)
            return ("jt", r) if r is not None else (None, None)
        if self.prog.segment_at(t):
            return "code", t
        return None, None

    def parse_switch(self, kind, ret):
        def r16(a):
            return self.prog.read16(a)

        cases = []
        if kind in ("swtw", "swtl"):
            n = r16(ret)
            step = 4 if kind == "swtw" else 6
            for k in range(n + 1):
                p = ret + 2 + step * k
                off = s16(r16(p))
                if kind == "swtw":
                    val = s16(r16(p + 2))
                else:
                    val = (r16(p + 2) << 16) | r16(p + 4)
                    if val & 0x80000000:
                        val -= 1 << 32
                tgt = None if off == 0 else p + off
                cases.append((val, tgt))
            default = cases[-1][1]
            body = cases[:-1]
            seen, uniq = set(), []
            for v, t in body:
                if v not in seen:
                    seen.add(v)
                    uniq.append((v, t))
            return uniq, default, None
        lo, hi = s16(r16(ret)), s16(r16(ret + 2))
        doff = s16(r16(ret + 4))
        default = None if doff == 0 else ret + 4 + doff
        cases = []
        for i in range(hi - lo + 1):
            p = ret + 6 + 2 * i
            off = s16(r16(p))
            cases.append((lo + i, None if off == 0 else p + off))
        return cases, default, (lo, hi)

    def is_popped_return(self, jmp_addr, areg):
        """movea.l (a7)+,An ; [addq/lea to drop arguments from a7] ; jmp (An)"""
        def dec(addr):
            try:
                return self.dec.decode(addr)
            except DecodeError:
                return None

        def is_pop(i):
            return (i and i.op == "movea" and i.sz == 4 and i.src.mode == "pi" and i.src.reg == 7
                    and i.dst.reg == areg)

        def is_sp_adjust(i):
            return (i and i.op in ("addqa", "lea", "adda") and i.dst.mode == "an" and i.dst.reg == 7
                    and (i.op != "lea" or (i.src.mode == "d16" and i.src.reg == 7)))

        for plen in (2, 4):
            p = dec(jmp_addr - plen)
            if not p or p.addr + p.length != jmp_addr:
                continue
            if is_pop(p):
                return True
            if is_sp_adjust(p) and is_pop(dec(p.addr - 2)):
                return True
        return False

    def inline_jump_table(self, jmp_addr, areg):
        """Recognise Aztec's inline word-offset jump table:
             cmp.w #N,Dn ; bhi default ; lea table(pc),An ; add.w Dn,Dn ;
             adda.w 0(An,Dn.w),An ; jmp (An)
        Returns the case targets, or None when the pattern does not match."""
        def dec(addr):
            try:
                return self.dec.decode(addr)
            except DecodeError:
                return None
        adda = dec(jmp_addr - 4)
        if not (adda and adda.op == "adda" and adda.src.mode == "idx"
                and adda.src.reg == areg and adda.dst.reg == areg):
            return None

        # The 68000 form explicitly doubles the index:
        #   lea table(pc),An ; add.w Dn,Dn ; adda.w 0(An,Dn.w),An ; jmp (An)
        # while the 68020 form uses the scaled index directly:
        #   lea table(pc),An ; adda.w 0(An,Dn.w*2),An ; jmp (An)
        add = dec(jmp_addr - 6)
        if add and add.op == "add" and add.src.mode == "dn" and add.dst.mode == "dn" and add.src.reg == add.dst.reg:
            lea = dec(jmp_addr - 10)
            dreg = add.src.reg
            if adda.src.xscale != 1:
                return None
        else:
            lea = dec(jmp_addr - 8)
            if adda.src.xscale != 2 or not adda.src.xreg or not adda.src.xreg.startswith("d"):
                return None
            dreg = int(adda.src.xreg[1:])
        if not (lea and lea.op == "lea" and lea.src.mode == "pcd" and lea.dst.reg == areg):
            return None
        bound = None
        for blen in (4, 2):
            br = dec(lea.addr - blen)
            if not (br and br.op == "bcc" and br.cond == "hi" and br.addr + br.length == lea.addr):
                continue
            for k in (2, 4, 6, 8, 10):
                cmp = dec(br.addr - k)
                if not (cmp and cmp.op == "cmp" and cmp.dst.mode == "dn" and cmp.dst.reg == dreg):
                    continue
                cmp_bound = None
                if cmp.src.mode == "imm":
                    cmp_bound = cmp.src.imm
                elif cmp.src.mode == "dn":
                    moveq = dec(cmp.addr - 2)
                    if (moveq and moveq.op == "moveq" and moveq.src.mode == "imm"
                            and moveq.dst.mode == "dn" and moveq.dst.reg == cmp.src.reg
                            and moveq.addr + moveq.length == cmp.addr):
                        cmp_bound = moveq.src.imm
                if cmp_bound is None:
                    continue
                a, ok = cmp.addr + cmp.length, True
                while ok and a < br.addr:
                    mid = dec(a)
                    ok = mid is not None and mid.op in FLAG_NEUTRAL
                    a += mid.length if mid else 0
                if ok and a == br.addr:
                    bound = cmp_bound
                    break
            if bound is not None:
                break
        if bound is None:
            return None
        table = lea.src.addr
        return [table + s16(self.prog.read16(table + 2 * i)) for i in range(bound + 1)]

    def pc_index_jump_table(self, jmp_addr, ea):
        """Recognise cmp.w #N,Dn ; bhi default ; add.w Dn,Dn ;
        move.w table(pc,Dn),Dn ; jmp table(pc,Dn), with or without the bounds check.

        MPW C places the table two bytes further on, right after the jump, while its entries
        still count from the jump's own base, and it may check and double the index as a long."""
        if ea.mode != "pci" or ea.xscale != 1 or not ea.xreg or not ea.xreg.startswith("d"):
            return None

        def dec(addr):
            try:
                return self.dec.decode(addr)
            except DecodeError:
                return None

        dreg = int(ea.xreg[1:])
        load = dec(jmp_addr - 4)
        if not (load and load.addr + load.length == jmp_addr
                and load.op == "move" and load.sz == 2
                and load.src.mode == "pci" and load.src.addr in (ea.addr, ea.addr + 2)
                and load.src.xreg == ea.xreg and load.src.xscale == ea.xscale
                and load.dst.mode == "dn" and load.dst.reg == dreg):
            return None
        double = dec(load.addr - 2)
        if not (double and double.addr + double.length == load.addr
                and double.op == "add" and double.sz in (2, 4)
                and double.src.mode == "dn" and double.dst.mode == "dn"
                and double.src.reg == dreg and double.dst.reg == dreg):
            return None
        bound = None
        count = None
        for blen in (2, 4):
            br = dec(double.addr - blen)
            if not (br and br.addr + br.length == double.addr
                    and br.op == "bcc" and br.cond in ("hi", "cc", "gt", "ge")):
                continue
            size = double.sz
            cmpins = dec(br.addr - 2 - size)
            if (cmpins and cmpins.addr + cmpins.length == br.addr
                    and cmpins.op == "cmp" and cmpins.sz == size
                    and cmpins.src.mode == "imm"
                    and cmpins.dst.mode == "dn" and cmpins.dst.reg == dreg):
                bound = cmpins.src.imm
                # BHI/BGT branch out when index > bound, making bound itself valid;
                # BCC/BGE branch out when index >= bound, so bound is one past the end.
                count = bound + 1 if br.cond in ("hi", "gt") else bound
                break
        table, base = load.src.addr, ea.addr
        if bound is None:
            return self.unbounded_pc_index_table(table, base)
        if bound > 1024 or count is None or count <= 0:
            return None
        targets = []
        for i in range(count):
            word = self.prog.read16(table + 2 * i)
            if word is None:
                return None
            target = (base + s16(word)) & 0xFFFFFFFF
            if self.prog.segment_at(target) is None:
                return None
            targets.append(target)
        return targets

    def unbounded_pc_index_table(self, table, base=None):
        """Targets of a compact table with no bounds check: its entries run up to the lowest case body.
        They count from `base`, by default the table itself.

        A zero entry marks an unused case. Returns None when the entries do not fit that shape."""
        targets, end, a = [], None, table
        while a < (table + 2048 if end is None else end):
            word = self.prog.read16(a)
            if word is None:
                return None
            off = s16(word)
            if off:
                target = (table if base is None else base) + off
                if off < 0 or off & 1 or self.prog.segment_at(target) is None:
                    return None
                targets.append(target)
                end = target if end is None else min(end, target)
            a += 2
        return targets if end == a else None

    def branch_table(self, jmp_addr, ea):
        """Recognise a jump into a run of branches, one per case:
             lsl.w #2,Dn ; lea table(pc),An ; jmp 0(An,Dn.w)     or     jmp table(pc,Dn.w)
             table: bra.w case0 ; bra.w case1 ; ...
        The run ends at the first other instruction; every entry in it becomes a target."""
        if not ea.xreg or not ea.xreg.startswith("d") or ea.xscale not in (1, 4) or ea.full:
            return None
        if ea.mode == "pci":
            table = ea.addr
        else:
            try:
                lea = self.dec.decode(jmp_addr - 4)
            except DecodeError:
                return None
            if not (lea.op == "lea" and lea.length == 4 and lea.src.mode == "pcd"
                    and lea.dst.mode == "an" and lea.dst.reg == ea.reg):
                return None
            table = lea.src.addr + ea.disp
        targets, a = [], table
        while self.prog.read16(a) == 0x6000 and self.prog.segment_at(a + 3) is not None:
            targets.append(a)
            a += 4
        return targets if len(targets) > 1 else None

    def loaded_jump_table(self, insns, jmp_addr, areg):
        """Recognise a case address worked out ahead of the jump:
             move.w table(pc,Dn),Dn ; lea table(pc,Dn),An ; ... ; jmp (An)
        with other straight-line code, but no other write to An, in between."""
        def is_lea(ins):
            return (ins and ins.op == "lea" and ins.src.mode == "pci" and ins.src.xscale == 1
                    and ins.dst.mode == "an" and ins.dst.reg == areg)

        lea = next((insns[a] for a in range(jmp_addr - 4, jmp_addr - 128, -2) if is_lea(insns.get(a))), None)
        if lea is None:
            return None
        a = lea.addr + lea.length
        while a < jmp_addr:
            try:
                ins = self.dec.decode(a)
            except DecodeError:
                return None
            if (ins.op in ("bra", "jmp", "jsr", "bsr", "rts", "movem", "aline")
                    or (ins.dst and ins.dst.mode == "an" and ins.dst.reg == areg)):
                return None
            a += ins.length
        load = insns.get(lea.addr - 4)
        if not (a == jmp_addr and load and load.op == "move" and load.sz == 2
                and load.src.mode == "pci" and load.src.xscale == 1
                and load.src.addr == lea.src.addr and load.src.xreg == lea.src.xreg
                and load.dst.mode == "dn" and lea.src.xreg == f"d{load.dst.reg}"):
            return None
        return self.unbounded_pc_index_table(lea.src.addr)

    def constant_pc_index_target(self, jmp_addr, ea):
        if ea.mode != "pci" or not ea.xreg or not ea.xreg.startswith("d"):
            return None
        try:
            prev = self.dec.decode(jmp_addr - 2)
        except DecodeError:
            return None
        dreg = int(ea.xreg[1:])
        if not (prev and prev.addr + prev.length == jmp_addr and prev.op == "moveq"
                and prev.src.mode == "imm" and prev.dst.mode == "dn" and prev.dst.reg == dreg):
            return None
        index = s32(prev.src.imm) if ea.xlong else s16(prev.src.imm & 0xFFFF)
        target = (ea.addr + index * ea.xscale) & 0xFFFFFFFF
        return target if self.prog.segment_at(target) else None

    def constant_index_target(self, jmp_addr, ea):
        """Recognise a jump whose base and index were both just loaded:
             lea table(pc),An ; movea.w #index,Am ; jmp d(An,Am.w*scale)
        Libraries use it to tell processors apart: a 68000 ignores the scale."""
        if ea.mode != "idx" or ea.full or not ea.xreg or not ea.xreg.startswith("a"):
            return None
        try:
            index, lea = self.dec.decode(jmp_addr - 4), self.dec.decode(jmp_addr - 8)
        except DecodeError:
            return None
        if not (index.op == "movea" and index.length == 4 and index.src.mode == "imm"
                and index.dst.mode == "an" and index.dst.reg == int(ea.xreg[1:]) != ea.reg
                and lea.op == "lea" and lea.length == 4 and lea.src.mode == "pcd"
                and lea.dst.mode == "an" and lea.dst.reg == ea.reg):
            return None
        target = (lea.src.addr + ea.disp + s16(index.src.imm & 0xFFFF) * ea.xscale) & 0xFFFFFFFF
        return target if self.prog.segment_at(target) else None

    # ---- non-return propagation ---------------------------------------------------
    def local_flow(self, f, ins, nonreturning):
        """Control-flow successors within one function under a non-return summary.

        Returns (successors, branch targets, return point, terminal call).  The last
        two values are None/False when the instruction has no such edge.
        """
        nxt, op = ins.addr + ins.length, ins.op
        succ, branches, ret, terminal_call = [], set(), None, False
        if op in ("bcc", "dbcc", "fbcc", "fdbcc"):
            if op == "fbcc" and ins.cond in ("f", "sf"):
                succ = [nxt]
            else:
                succ = [nxt, ins.target]
                branches.add(ins.target)
        elif op == "bra":
            succ = [ins.target]
            branches.add(ins.target)
        elif op == "bsr":
            if ins.target in nonreturning:
                terminal_call = True
            else:
                succ = [nxt]
                ret = nxt
        elif op == "jsr":
            if ins.addr in f.switches:
                _, cases, default, _ = f.switches[ins.addr]
                targets = [tg for _, tg in cases if tg is not None]
                if default is not None:
                    targets.append(default)
                succ = targets
                branches.update(targets)
            else:
                kind, t = self.static_target(ins.dst, ins.addr)
                if kind and t in nonreturning:
                    terminal_call = True
                else:
                    succ = [nxt]
                    ret = nxt
        elif op == "jmp":
            kind, t = self.static_target(ins.dst, ins.addr)
            if kind == "code" and ins.dst.mode == "pcd":
                succ = [t]
                branches.add(t)
            elif not kind and ins.addr in f.jump_tables:
                succ = list(f.jump_tables[ins.addr])
                branches.update(succ)
        elif op in ("rts", "rtd", "rte", "rtr", "illegal", "stop", "reset", "trap"):
            pass
        elif op == "aline":
            if ins.extra not in NORETURN_TRAPS and not is_auto_pop(ins.extra):
                succ = [nxt]
        else:
            succ = [nxt]
        return succ, branches, ret, terminal_call

    def possibly_returns(self, f, nonreturning):
        """Whether control can reach a return, treating the unknown as returning."""
        work, seen = [f.entry], set()
        while work:
            a = work.pop()
            if a in seen:
                continue
            seen.add(a)
            if a in f.errors or a not in f.insns:
                return True
            ins = f.insns[a]
            op = ins.op
            if op in ("rts", "rtd", "rte", "rtr") or (op == "aline" and is_auto_pop(ins.extra)):
                return True
            if op in ("illegal", "stop", "reset"):
                return True
            if op == "jmp":
                kind, t = self.static_target(ins.dst, ins.addr)
                local = kind == "code" and ins.dst.mode == "pcd"
                if kind and not local:
                    if t not in nonreturning:
                        return True
                    continue
                if not kind and ins.addr not in f.jump_tables:
                    return True
            succ, _, _, _ = self.local_flow(f, ins, nonreturning)
            work.extend(succ)
        return False

    def prune_nonreturn_fallthroughs(self, f, nonreturning):
        """Drop instructions reachable only by returning from a non-returning callee."""
        old_insns, old_errors = f.insns, f.errors
        insns, errors = {}, {}
        branches, returns, terminal_calls = set(), set(), set()
        work, seen = [f.entry], set()
        while work:
            a = work.pop()
            if a in seen:
                continue
            seen.add(a)
            if a in old_errors:
                errors[a] = old_errors[a]
                continue
            ins = old_insns.get(a)
            if ins is None:
                continue
            insns[a] = ins
            succ, br, ret, terminal = self.local_flow(f, ins, nonreturning)
            branches.update(br)
            if ret is not None:
                returns.add(ret)
            if terminal:
                terminal_calls.add(a)
            work.extend(succ)
        f.insns = insns
        f.errors = errors
        f.switches = {a: v for a, v in f.switches.items() if a in insns}
        f.jump_tables = {a: v for a, v in f.jump_tables.items() if a in insns}
        f.popped_returns = {a for a in f.popped_returns if a in insns}
        f.branch_targets = branches
        f.return_points = returns
        f.nonreturn_calls = terminal_calls

    def propagate_nonreturning(self):
        """Compute a conservative interprocedural non-returning-function summary."""
        nonreturning = set()
        while True:
            new = {e for e, f in self.functions.items()
                   if e not in nonreturning and not self.possibly_returns(f, nonreturning)}
            if not new:
                break
            nonreturning.update(new)
        if nonreturning:
            for f in self.functions.values():
                self.prune_nonreturn_fallthroughs(f, nonreturning)
        self.nonreturning = nonreturning

    # ---- weak-entry plausibility ---------------------------------------------------
    def _bytes_at(self, addr, count):
        seg = self.prog.segment_at(addr)
        if seg is None:
            return b""
        off = addr - seg.base
        if off < 0 or off >= len(seg.data):
            return b""
        return bytes(seg.data[off:off + count])

    @staticmethod
    def _printable(byte):
        return 0x20 <= byte <= 0x7E or byte in (0x09, 0x0A, 0x0D)

    def _looks_like_inline_data(self, addr):
        """Spot embedded strings and padding that happen to decode as instructions."""
        data = self._bytes_at(addr, 256)
        if not data:
            return False
        # Pascal string: one-byte length prefix followed by printable characters.
        n = data[0]
        if 1 <= n <= len(data) - 1 and all(self._printable(b) for b in data[1:1 + n]):
            return True
        # Two-byte big-endian length prefix.
        if len(data) >= 2:
            n = (data[0] << 8) | data[1]
            if 1 <= n <= len(data) - 2 and all(self._printable(b) for b in data[2:2 + n]):
                return True
        # Zero or 0xFF padding.
        return len(data) >= 4 and (not any(data[:4]) or all(b == 0xFF for b in data[:4]))

    @staticmethod
    def _is_register_save(ins):
        if ins.op == "movem":
            mask, to_regs = ins.extra
            return (mask != 0 and not to_regs and ins.dst is not None
                    and ins.dst.mode == "pd" and ins.dst.reg == 7)
        if ins.op == "move" and ins.sz == 4 and ins.dst is not None and ins.dst.mode == "pd":
            return (ins.dst.reg == 7 and ins.src is not None
                    and ins.src.mode in ("dn", "an") and ins.src.reg != 7)
        return False

    @staticmethod
    def _is_stack_adjust(ins):
        if ins.op in ("addqa", "subqa"):
            return (ins.dst is not None and ins.dst.mode == "an" and ins.dst.reg == 7
                    and ins.src is not None and ins.src.mode == "imm" and ins.src.imm <= 64)
        return (ins.op == "lea" and ins.sz == 4 and ins.src is not None and ins.dst is not None
                and ins.src.mode == "d16" and ins.src.reg == 7
                and ins.dst.mode == "an" and ins.dst.reg == 7)

    def _already_in_function(self, addr):
        return any(not f.weak and (addr in f.insns or addr in f.branch_targets or addr in f.return_points)
                   for f in self.functions.values())

    def _valid_weak_call_target(self, addr):
        """A direct call from an accepted weak function is code evidence even when frameless."""
        return (not addr & 1 and self.prog.segment_at(addr) is not None
                and not self._already_in_function(addr))

    def _plausible_weak_entry(self, addr):
        """Conservative filter for speculative entries (PC-relative refs and indirect calls)."""
        if addr & 1 or self.prog.segment_at(addr) is None:
            return False
        if self._already_in_function(addr) or self._looks_like_inline_data(addr):
            return False
        a = addr
        for _ in range(4):
            try:
                ins = self.dec.decode(a)
            except DecodeError:
                return False
            if ins.op == "link" or self._is_register_save(ins):
                return True
            if not self._is_stack_adjust(ins):
                return False
            a += ins.length
        return False

    def _prune_weak_functions(self):
        """Drop weak functions that overlap a real function or fall through into one."""
        entries = list(self.functions.items())
        strong = [(addr, f) for addr, f in entries if not f.weak]
        weak = [(addr, f) for addr, f in entries if f.weak]
        drop = set()
        for entry, f in weak:
            for other_addr, other in strong:
                if (entry in other.insns or entry in other.branch_targets or entry in other.return_points
                        or other_addr in f.insns or not f.insns.keys().isdisjoint(other.insns)):
                    drop.add(entry)
                    break
            else:
                for other_addr, _ in weak:
                    if other_addr != entry and other_addr in f.insns:
                        drop.add(entry)
                        break
        for entry in drop:
            del self.functions[entry]

    # ---- descent ------------------------------------------------------------------
    def build_function(self, entry, weak=False):
        f = Function(entry, weak)
        work = [entry]
        calls = set()
        while work:
            a = work.pop()
            if a in f.insns or a in f.errors:
                continue
            if self.prog.segment_at(a) is None or a & 1:
                f.errors[a] = "jump outside code"
                continue
            try:
                ins = self.dec.decode(a)
            except DecodeError as e:
                f.errors[a] = str(e)
                continue
            f.insns[a] = ins
            nxt = a + ins.length
            op = ins.op
            succ = []
            if op in ("bcc", "dbcc", "fbcc", "fdbcc"):
                if op == "fbcc" and ins.cond in ("f", "sf"):
                    # FBcc with a never-true condition (canonically FNOP) falls through;
                    # its nominal target lands inside the instruction itself.
                    succ = [nxt]
                else:
                    succ = [nxt, ins.target]
                    f.branch_targets.add(ins.target)
            elif op == "bra":
                succ = [ins.target]
                f.branch_targets.add(ins.target)
            elif op == "bsr":
                calls.add(ins.target)
                succ = [nxt]
                f.return_points.add(nxt)
            elif op == "jsr":
                kind, t = self.static_target(ins.dst, ins.addr)
                if kind and t in self.switch_helpers:
                    sk = self.switch_helpers[t]
                    cases, default, extra = self.parse_switch(sk, nxt)
                    f.switches[a] = (sk, cases, default, extra)
                    for _, tg in cases:
                        if tg is not None:
                            succ.append(tg)
                            f.branch_targets.add(tg)
                    if default is not None:
                        succ.append(default)
                        f.branch_targets.add(default)
                else:
                    if kind:
                        calls.add(t)
                    succ = [nxt]
                    f.return_points.add(nxt)
            elif op == "jmp":
                kind, t = self.static_target(ins.dst, ins.addr)
                if kind == "code" and ins.dst.mode == "pcd":
                    succ = [t]
                    f.branch_targets.add(t)
                elif kind:
                    calls.add(t)
                elif ins.dst.mode in ("ind", "pci", "idx"):
                    if ins.dst.mode == "ind":
                        targets = (self.inline_jump_table(a, ins.dst.reg)
                                   or self.loaded_jump_table(f.insns, a, ins.dst.reg))
                    else:
                        targets = self.branch_table(a, ins.dst)
                        if not targets and ins.dst.mode == "pci":
                            targets = self.pc_index_jump_table(a, ins.dst)
                    if not targets and ins.dst.mode == "pci":
                        constant = self.constant_pc_index_target(a, ins.dst)
                        targets = [constant] if constant is not None else None
                    if not targets and ins.dst.mode == "idx":
                        constant = self.constant_index_target(a, ins.dst)
                        targets = [constant] if constant is not None else None
                    if targets:
                        f.jump_tables[a] = targets
                        succ = list(targets)
                        f.branch_targets.update(targets)
                    elif ins.dst.mode == "ind" and self.is_popped_return(a, ins.dst.reg):
                        f.popped_returns.add(a)
            elif op in ("rts", "rtd", "rte", "rtr", "illegal", "stop", "reset", "trap"):
                pass
            elif op == "aline":
                if ins.extra not in NORETURN_TRAPS and not is_auto_pop(ins.extra):
                    succ = [nxt]
            else:
                succ = [nxt]
                if op in ("lea", "pea") and ins.src.mode == "pcd" and self.prog.segment_at(ins.src.addr):
                    self.weak_candidates.add(ins.src.addr)
            work.extend(succ)
        self.functions[entry] = f
        return calls

    def run(self, extra_entries=()):
        strong = [self.prog.entry_point] + [t for _, _, t, _ in self.prog.jt] + list(self.extra_entries) + list(extra_entries)
        pending = list(dict.fromkeys(strong))
        while pending:
            e = pending.pop()
            if e in self.functions:
                continue
            for c in self.build_function(e):
                if c not in self.functions:
                    pending.append(c)
        done = set()
        while True:
            speculative = self.weak_candidates - done - set(self.functions)
            direct = weak_calls(self) - done - set(self.functions)
            todo = sorted(speculative | direct)
            if not todo:
                break
            for e in todo:
                done.add(e)
                if e in direct:
                    if self._valid_weak_call_target(e):
                        self.build_function(e, weak=True)
                elif self._plausible_weak_entry(e):
                    self.build_function(e, weak=True)
        for e in [e for e, f in self.functions.items() if f.weak and f.errors]:
            del self.functions[e]
        self._prune_weak_functions()
        self.propagate_nonreturning()
        return self.functions


def weak_calls(an):
    out = set()
    for f in list(an.functions.values()):
        if not f.weak:
            continue
        for ins in f.insns.values():
            if ins.op == "bsr":
                out.add(ins.target)
            elif ins.op in ("jsr", "jmp"):
                kind, t = an.static_target(ins.dst, ins.addr)
                if kind and not (ins.op == "jmp" and ins.dst.mode == "pcd"):
                    out.add(t)
    return out
