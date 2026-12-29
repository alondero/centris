"""Analyse a PowerPC program in a PEF container (Preferred Executable Format, the classic Mac
OS format for PowerPC code): relocate its data, identify the import glue stubs, transition
vectors, functions and switch tables.

A transition vector ("TVector") is how PowerPC Mac code points at a function: a pair of words,
the code address and the value register r2 must hold while it runs. r2 addresses the TOC (table
of contents), the program's table of pointers to its globals and to imported functions.

Addresses inside this module are offsets into the code section unless stated otherwise.
"""
import struct

from ..formats.pef import DATA_SECTION, PEF, VECTOR_SYMBOL
from .decode import decode_section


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
        self.code_end = min(self.stub_offsets) if self.stub_offsets else len(code) & ~3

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

    def _find_functions(self):
        insns = decode_section(self.code, 0, self.code_end)
        self.insns = {i.addr: i for i in insns}
        entries = {0}
        for v in self.tvectors.values():
            entries.add(v)
        for i in insns:
            if i.lk == 1 and i.op in ("b", "bc"):
                if i.op == "b":
                    target = (i.li - self.layout.CODE_BASE) if i.aa else (i.addr + i.li)
                else:
                    target = (i.bd - self.layout.CODE_BASE) if i.aa else (i.addr + i.bd)
                if target == i.addr + 4:
                    continue
                if target not in self.glue and target != self.tvector_stub:
                    entries.add(target)
        entries = sorted(e for e in entries if 0 <= e < self.code_end)
        self.functions = []
        for idx, entry in enumerate(entries):
            end = entries[idx + 1] if idx + 1 < len(entries) else self.code_end
            self.functions.append({
                "entry": entry, "end": end,
                "insns": [self.insns[a] for a in range(entry, end, 4)],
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
                        targets = self._unbounded_table(table_off, func)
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
                    targets.append(v)
                self.switches[ins.addr] = targets

    def _unbounded_table(self, table_off, func):
        targets = []
        while table_off in self.code_reloc_offsets:
            target = struct.unpack(">I", self.data[table_off:table_off + 4])[0] - self.layout.CODE_BASE
            if not func["entry"] < target < func["end"]:
                break
            targets.append(target)
            table_off += 4
        return targets

    def labels_for(self, func):
        labels = set()
        lo, hi = func["entry"], func["end"]
        for ins in func["insns"]:
            if ins.op == "b" and ins.lk == 0:
                t = (ins.li - self.layout.CODE_BASE) if ins.aa else (ins.addr + ins.li)
                labels.add(t)
            elif ins.op in ("bc", "bclr", "bcctr"):
                if ins.op == "bc" and not ins.lk:
                    t = (ins.bd - self.layout.CODE_BASE) if ins.aa else (ins.addr + ins.bd)
                    if lo <= t < hi:
                        labels.add(t)
                elif ins.op == "bcctr" and ins.addr in self.switches:
                    labels.update(self.switches[ins.addr])
        return labels
