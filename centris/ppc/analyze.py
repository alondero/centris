"""Analyse a PowerPC program in a PEF container (Preferred Executable Format, the classic Mac
OS format for PowerPC code): relocate its data, identify the import glue stubs, transition
vectors, functions and switch tables.

A transition vector ("TVector") is how PowerPC Mac code points at a function: a pair of words,
the code address and the value register r2 must hold while it runs. r2 addresses the TOC (table
of contents), the program's table of pointers to its globals and to imported functions.

Addresses inside this module are offsets into the code section unless stated otherwise.
"""
import struct
from bisect import bisect_right

from ..formats.pef import DATA_SECTION, PEF, VECTOR_SYMBOL
from .decode import decode

BRANCH_ALWAYS = 0b10100
IMPORT_STUB_SIZE, VECTOR_STUB_SIZE = 24, 20


def always_leaves(ins):
    """Whether control never goes on to the next instruction."""
    return not ins.lk and (ins.op == "b" or (ins.op in ("bc", "bclr", "bcctr") and ins.bo & BRANCH_ALWAYS == BRANCH_ALWAYS))


class Analysis:
    def __init__(self, pef: PEF, layout, patches=(), first_import=0, exports=()):
        """first_import numbers the container's imports among all of the program's. exports are symbols of
        this container that the program may look up."""
        self.pef = pef
        self.first_import = first_import
        self.layout = layout
        self.code = self._patched(pef.section_bytes(0), patches)
        self.data = bytearray(pef.section_bytes(1))
        ptrs, imports = pef.decode_relocations(
            pef.loader_data[pef.reloc_instr_offset:pef.loader_strings_offset])
        self.import_names = [s["name"] for s in pef.symbols]
        self.import_libraries = [s["library"] for s in pef.symbols]
        self.code_reloc_offsets = set()
        self.data_reloc_offsets = set()
        for off, sec in ptrs:
            val = struct.unpack(">I", self.data[off:off + 4])[0]
            if sec == 0:
                val += layout.CODE_BASE
                self.code_reloc_offsets.add(off)
            else:
                val += layout.DATA_BASE
                self.data_reloc_offsets.add(off)
            self.data[off:off + 4] = struct.pack(">I", val)
        self.import_slots = {}   # absolute address of a TOC slot -> import index
        for off, sym in imports:
            val = struct.unpack(">I", self.data[off:off + 4])[0] + layout.IMP_BASE + (first_import + sym) * 8
            self.data[off:off + 4] = struct.pack(">I", val)
            self.import_slots[layout.DATA_BASE + off] = first_import + sym
        self.weak_import_slots = sorted((sym, slot) for slot, sym in self.import_slots.items()
                                        if pef.symbols[sym - first_import]["weak"])
        self.toc = self._find_toc(exports)
        self.toc_offset = self.toc - layout.DATA_BASE
        if not 0 <= self.toc_offset <= len(self.data):
            raise ValueError("the entry point's TOC pointer is outside the data section")
        self.raw_code = self.code
        self.data = bytes(self.data)
        self._find_glue_stubs()
        self._find_tvectors()
        self._find_functions()
        self._analyse_switches()
        self._find_shared_tails()

    def _patched(self, code, patches):
        code = bytearray(code)
        base = self.layout.CODE_BASE
        for p in patches:
            off = p.address - base
            if not 0 <= off <= len(code) - len(p.expect):
                raise ValueError(f"patch at {p.address:06X} is outside the code section")
            found = bytes(code[off:off + len(p.expect)])
            if found != p.expect:
                raise ValueError(f"patch at {p.address:06X}: expected {p.expect.hex()}, found {found.hex()}")
            code[off:off + len(p.replace)] = p.replace
        return bytes(code)

    def _find_toc(self, exports):
        """The TOC pointer in the first transition vector that something outside the container can reach."""
        exported = [e.value for e in exports if e.section == DATA_SECTION and e.symbol_class == VECTOR_SYMBOL]
        for vector in (self.pef.main_vector, self.pef.init_vector, self.pef.term_vector, *exported):
            if vector in self.code_reloc_offsets and vector + 4 in self.data_reloc_offsets:
                return struct.unpack(">I", self.data[vector + 4:vector + 8])[0]
        raise ValueError("the container has no entry point with a transition vector")

    def _find_glue_stubs(self):
        """Find generated glue stubs that load a TOC slot and jump to an import's TVector."""
        code = self.code
        slot_to_import = self.import_slots
        self.glue = {}          # code offset -> import index
        self.stub_offsets = set()
        pat_stw = bytes.fromhex("90410014")
        pat_lwz0 = bytes.fromhex("800c0000")
        pat_lwz2 = bytes.fromhex("804c0004")
        pat_mtctr = bytes.fromhex("7c0903a6")
        pat_bctr = bytes.fromhex("4e800420")
        toc = self.toc
        for off in range(0, len(code) - 23, 4):
            w0 = struct.unpack(">I", code[off:off + 4])[0]
            if (w0 & 0xFFFF0000) != 0x81820000:
                continue
            if (code[off + 4:off + 8] != pat_stw or code[off + 8:off + 12] != pat_lwz0 or
                    code[off + 12:off + 16] != pat_lwz2 or code[off + 16:off + 20] != pat_mtctr or
                    code[off + 20:off + 24] != pat_bctr):
                continue
            disp = struct.unpack(">h", code[off + 2:off + 4])[0]
            slot = (toc + disp) & 0xFFFFFFFF
            if slot in slot_to_import:
                self.glue[off] = slot_to_import[slot]
                self.stub_offsets.add(off)
        pat_generic = bytes.fromhex("800c0000904100147c0903a6804c00044e800420")
        self.tvector_stub = None
        for off in range(0, len(code) - 19, 4):
            if code[off:off + 20] == pat_generic:
                self.tvector_stub = off
                self.stub_offsets.add(off)
                break
        self.stub_words = {word for off in self.stub_offsets
                           for word in range(off, off + (VECTOR_STUB_SIZE if off == self.tvector_stub else IMPORT_STUB_SIZE), 4)}
        last_pointer = max((struct.unpack_from(">I", self.data, off)[0] - self.layout.CODE_BASE
                            for off in self.code_reloc_offsets), default=0)
        self.code_end = min((off for off in self.stub_offsets if off > last_pointer), default=len(code) & ~3)

    def _find_tvectors(self):
        """Find transition vectors: (code address, TOC pointer) pairs in data."""
        layout = self.layout
        self.tvectors = {}
        data = self.data
        for off in self.code_reloc_offsets:
            if off + 8 > len(data):
                continue
            code_addr, toc = struct.unpack(">II", data[off:off + 8])
            if (layout.CODE_BASE <= code_addr < layout.CODE_BASE + self.code_end and
                    toc == self.toc):
                self.tvectors[off] = code_addr - layout.CODE_BASE
        self.main_code = self.tvectors.get(self.pef.main_vector)
        for vector in (self.pef.init_vector, self.pef.term_vector):
            if vector is not None and vector not in self.tvectors:
                raise ValueError(f"the initialisation or termination routine at data offset {vector:06x} is no transition vector")

    def _direct_target(self, ins):
        """The code offset that a b or bc instruction names, or None for any other instruction."""
        if ins.op not in ("b", "bc"):
            return None
        displacement = ins.li if ins.op == "b" else ins.bd
        return displacement - self.layout.CODE_BASE if ins.aa else ins.addr + displacement

    def _called_function(self, ins):
        """The offset of the program's own function that the instruction calls, or None."""
        target = self._direct_target(ins)
        if target is None or not ins.lk or target == ins.addr + 4 or target in self.glue or target == self.tvector_stub:
            return None
        return target

    def _decode_at(self, addr):
        if addr % 4:
            raise ValueError(f"code address {addr:06x} is not a multiple of 4")
        return decode(addr, struct.unpack_from(">I", self.code, addr)[0])

    def _reachable_from(self, starts):
        """The instructions control can reach from the starts and that self.insns does not hold yet."""
        found = {}
        waiting = list(starts)
        while waiting:
            addr = waiting.pop()
            if addr in found or addr in self.insns or addr in self.stub_words or not 0 <= addr < self.code_end:
                continue
            ins = found[addr] = self._decode_at(addr)
            if not always_leaves(ins):
                waiting.append(addr + 4)
            target = self._direct_target(ins)
            if target is not None:
                waiting.append(target)
        return found

    def _find_instructions(self):
        """Decode what the program can reach, and what it cannot reach where that is code too."""
        self.insns = {}
        self.insns.update(self._reachable_from(self.tvectors.values()))
        self.pointers_to_no_code = {}
        for off in sorted(self.code_reloc_offsets):
            pointer = struct.unpack(">I", self.data[off:off + 4])[0] - self.layout.CODE_BASE
            try:
                self.insns.update(self._reachable_from([pointer]))
            except ValueError as error:
                self.pointers_to_no_code[pointer] = error
        self.gaps = []
        unused = []
        for start, end in self._unreached_ranges():
            try:
                unused.append([self._decode_at(addr) for addr in range(start, end, 4)])
            except ValueError:
                self.gaps.append((start, end))
        reached = set(self.insns)
        reached_entries = self._entries()
        self.insns.update((ins.addr, ins) for block in unused for ins in block)
        while broken := self._blocks_with_impossible_branches(unused, reached, reached_entries):
            for block in broken:
                unused.remove(block)
                self.gaps.append((block[0].addr, block[-1].addr + 4))
                for ins in block:
                    del self.insns[ins.addr]
        self.gaps.sort()

    def _unreached_ranges(self):
        start = None
        for addr in range(0, self.code_end + 4, 4):
            if addr < self.code_end and addr not in self.insns and addr not in self.stub_words:
                start = addr if start is None else start
            elif start is not None:
                yield start, addr
                start = None

    def _blocks_with_impossible_branches(self, blocks, reached, reached_entries):
        entries = self._entries()

        def possible(ins):
            called = self._called_function(ins)
            if called is not None:
                return called in reached_entries or (called in self.insns and called not in reached)
            target = self._direct_target(ins)
            if target is None or ins.lk or target in self.stub_offsets:
                return True
            return target in self.insns and bisect_right(entries, target) == bisect_right(entries, ins.addr)

        return [block for block in blocks if not all(map(possible, block))]

    def _entries(self):
        entries = {0, self.main_code, *self.tvectors.values()}
        entries.update(self._called_function(ins) for ins in self.insns.values())
        return sorted(e for e in entries if e in self.insns)

    def _find_functions(self):
        self._find_instructions()
        entries = self._entries()
        self.functions = []
        for idx, entry in enumerate(entries):
            end = entries[idx + 1] if idx + 1 < len(entries) else self.code_end
            self.functions.append({
                "entry": entry, "end": end,
                "insns": [self.insns[a] for a in range(entry, end, 4) if a in self.insns],
            })
        self.entry_set = set(entries)

    def _analyse_switches(self):
        """Resolve each mtctr/lwzx/bctr switch jump by scanning the table it loads. Without a cmplwi the
        table ends at the first word that points at no code of the function."""
        layout = self.layout
        self.switches = {}
        data = self.data
        for func in self.functions:
            insns = func["insns"]
            for k, ins in enumerate(insns):
                if ins.op != "bcctr" or ins.lk:
                    continue
                table_off = None
                bound = None
                for back in range(k - 1, max(-1, k - 10), -1):
                    j = insns[back]
                    if j.op == "addi" and j.ra == 2:
                        table_off = self.toc_offset + j.simm
                        break
                    if j.op == "lwz" and j.ra == 2 and self.toc_offset + j.simm in self.data_reloc_offsets:
                        slot = self.toc_offset + j.simm
                        table_off = struct.unpack(">I", data[slot:slot + 4])[0] - layout.DATA_BASE
                        break
                for back in range(k - 1, max(-1, k - 24), -1):
                    j = insns[back]
                    if j.op == "cmplwi":
                        bound = j.uimm
                        break
                if table_off is None:
                    continue
                if bound is None:
                    if any(j.op == "lwzx" for j in insns[max(0, k - 10):k]):
                        targets = self._unbounded_table(table_off, func, ins)
                        if targets:
                            self.switches[ins.addr] = targets
                    continue
                targets = []
                for idx in range(bound + 1):
                    o = table_off + idx * 4
                    if o not in self.code_reloc_offsets:
                        raise ValueError(f"switch table entry at {o:06x} is not a code pointer")
                    v = struct.unpack(">I", data[o:o + 4])[0] - layout.CODE_BASE
                    if not (func["entry"] <= v < func["end"]):
                        raise ValueError(f"switch target {v:06x} outside function at {ins.addr:06x}")
                    self._require_code(v, ins)
                    targets.append(v)
                self.switches[ins.addr] = targets

    def _find_shared_tails(self):
        """Give each branch into the middle of another function a function of its own there. It has all of
        that function's code, because what follows the target may branch back before it."""
        starts = [f["entry"] for f in self.functions]
        tails = {}
        for func in self.functions:
            for ins in func["insns"]:
                target = self.leaving_target(ins, func)
                if target is None or target in self.entry_set or target in self.stub_offsets or target in tails:
                    continue
                if target not in self.insns:
                    raise ValueError(f"branch to unknown target {target:06x} at {ins.addr:06x}")
                owner = self.functions[bisect_right(starts, target) - 1]
                tails[target] = {**owner, "entry": target}
        self.functions = sorted([*self.functions, *tails.values()], key=lambda f: f["entry"])
        self.entry_set.update(tails)

    def leaving_target(self, ins, func):
        """Where a branch without a link leaves the function to, or None."""
        target = None if ins.lk else self._direct_target(ins)
        return None if target is None or func["insns"][0].addr <= target < func["end"] else target

    def _require_code(self, target, switch):
        if target in self.pointers_to_no_code:
            raise ValueError(f"switch at {switch.addr:06x}, case {target:06x}: {self.pointers_to_no_code[target]}")

    def _unbounded_table(self, table_off, func, switch):
        targets = []
        while table_off in self.code_reloc_offsets:
            target = struct.unpack(">I", self.data[table_off:table_off + 4])[0] - self.layout.CODE_BASE
            if not func["entry"] <= target < func["end"]:
                break
            self._require_code(target, switch)
            targets.append(target)
            table_off += 4
        return targets

    def labels_for(self, func):
        labels = {func["entry"]} if func["entry"] != func["insns"][0].addr else set()
        for ins in func["insns"]:
            target = self._direct_target(ins)
            if target is not None and not ins.lk and self.leaving_target(ins, func) is None:
                labels.add(target)
            labels.update(self.switches.get(ins.addr, ()))
        return labels
