"""Parse a PowerPC PEF container: sections, pattern-initialized data,
loader imports and relocations.

The application's data fork is a Preferred Executable Format (PEF) fragment
containing a code section, a pattern-compressed data section and a loader
section importing InterfaceLib and MathLib symbols.
"""
import struct
from collections import namedtuple


def expand_pidata(pi: bytes) -> bytes:
    """Expand a PEF pattern-initialized (pidata) data section."""
    out = bytearray()
    pos = 0

    def pullarg():
        nonlocal pos
        r = 0
        for _ in range(5):
            cont = pi[pos]
            pos += 1
            r = (r << 7) | (cont & 0x7F)
            if not (cont & 0x80):
                return r & 0xFFFFFFFF
        raise ValueError("pidata argument too long")

    while pos < len(pi):
        first = pi[pos]
        pos += 1
        opcode = first >> 5
        arg = first & 31
        if arg == 0:
            arg = pullarg()
        if opcode == 0:  # zero
            out += b"\0" * arg
        elif opcode == 1:  # blockCopy
            out += pi[pos:pos + arg]
            pos += arg
        elif opcode == 2:  # repeatedBlock
            block_size = arg
            repeat = pullarg() + 1
            block = pi[pos:pos + block_size]
            pos += block_size
            out += block * repeat
        elif opcode in (3, 4):  # interleave repeat block with copy / zero
            common_size = arg
            custom_size = pullarg()
            repeat = pullarg()
            if opcode == 3:
                common = pi[pos:pos + common_size]
                pos += common_size
            else:
                common = b"\0" * common_size
            for _ in range(repeat):
                out += common
                out += pi[pos:pos + custom_size]
                pos += custom_size
            out += common
        else:
            raise ValueError(f"bad pidata opcode {opcode} at {pos}")
    return bytes(out)


DATA_SECTION = 1
NO_SECTION = -1
CODE_SECTION = 0
ABSOLUTE_SECTION = -2
REEXPORTED_IMPORT = -3
VECTOR_SYMBOL = 2
SYMBOL_CLASS_MASK = 0xF
WEAK_LIBRARY = 0x40 << 24
WEAK_SYMBOL = 0x80

Export = namedtuple("Export", "name symbol_class section value")


class PEF:
    def __init__(self, data: bytes):
        self.data = data
        if data[:12] != b"Joy!peffpwpc":
            raise ValueError("not a PowerPC PEF container")
        self.section_count = struct.unpack(">H", data[32:34])[0]
        self.sections = []
        for i in range(self.section_count):
            o = 40 + i * 28
            (name_off, default_addr, total_size, unpacked_size, packed_size,
             container_off, kind, share, align, reserved) = struct.unpack(">iIIIII4B", data[o:o + 28])
            self.sections.append({
                "name_off": name_off, "default_addr": default_addr,
                "total_size": total_size, "unpacked_size": unpacked_size,
                "packed_size": packed_size, "container_off": container_off,
                "kind": kind, "share": share, "align": align,
            })
        self.code_section = self.sections[0]
        self.data_section = self.sections[1]
        self.loader_section = self.sections[2]
        ls = self.loader_bytes()
        self.loader_data = ls
        (self.main_section, self.main_offset, self.init_section, self.init_offset,
         self.term_section, self.term_offset) = struct.unpack(">iIiIiI", ls[:24])
        self.main_vector = self._routine_vector("main", self.main_section, self.main_offset)
        self.init_vector = self._routine_vector("initialisation", self.init_section, self.init_offset)
        self.term_vector = self._routine_vector("termination", self.term_section, self.term_offset)
        (self.imported_library_count, self.imported_symbol_count, self.reloc_section_count,
         self.reloc_instr_offset, self.loader_strings_offset, self.export_hash_offset,
         self.export_hash_power, self.exported_symbol_count) = struct.unpack(">8I", ls[24:56])
        self.libraries = []
        for i in range(self.imported_library_count):
            o = 56 + i * 24
            name_off, old_ver, cur_ver, nsyms, first_sym, options = struct.unpack(">6I", ls[o:o + 24])
            self.libraries.append({
                "name": self._string(name_off), "old_ver": old_ver, "cur_ver": cur_ver,
                "symbols": nsyms, "first": first_sym, "options": options,
            })
        symtab = 56 + self.imported_library_count * 24
        self.symbols = []
        for i in range(self.imported_symbol_count):
            w = struct.unpack(">I", ls[symtab + i * 4:symtab + i * 4 + 4])[0]
            name = self._string(w & 0xFFFFFF)
            lib = next(l for l in self.libraries if l["first"] <= i < l["first"] + l["symbols"])
            weak = bool(w >> 24 & WEAK_SYMBOL or lib["options"] & WEAK_LIBRARY)
            self.symbols.append({"library": lib["name"], "name": name, "class": w >> 24, "weak": weak})
        self.reloc_headers_offset = symtab + self.imported_symbol_count * 4
        self.relocations = []
        for i in range(self.reloc_section_count):
            o = self.reloc_headers_offset + i * 12
            section_index, reserved, count, first_off = struct.unpack(">HHII", ls[o:o + 12])
            self.relocations.append({"section": section_index, "count": count, "first": first_off})

    @staticmethod
    def _routine_vector(role, section, offset):
        """The offset in the data section of a routine's transition vector, or None without the routine."""
        if section == NO_SECTION:
            return None
        if section != DATA_SECTION:
            raise ValueError(f"the {role} routine's transition vector is in section {section}, not the data section")
        return offset

    @property
    def container(self) -> bytes:
        """The container without anything that follows its last section."""
        return self.data[:max(s["container_off"] + s["packed_size"] for s in self.sections)]

    def exports(self):
        """The symbols other fragments can look up by name."""
        lengths_at = self.export_hash_offset + 4 * (1 << self.export_hash_power)
        symbols_at = lengths_at + 4 * self.exported_symbol_count
        out = []
        for i in range(self.exported_symbol_count):
            length, _ = struct.unpack_from(">HH", self.loader_data, lengths_at + 4 * i)
            word, value, section = struct.unpack_from(">IIh", self.loader_data, symbols_at + 10 * i)
            name_at = self.loader_strings_offset + (word & 0xFFFFFF)
            name = self.loader_data[name_at:name_at + length].decode("latin-1")
            if section not in (CODE_SECTION, DATA_SECTION, ABSOLUTE_SECTION, REEXPORTED_IMPORT):
                raise ValueError(f"the exported symbol {name} is in section {section}, not the code or data section")
            out.append(Export(name, word >> 24 & SYMBOL_CLASS_MASK, section, value))
        return out

    def loader_bytes(self) -> bytes:
        s = self.loader_section
        return self.data[s["container_off"]:s["container_off"] + s["packed_size"]]

    def _string(self, off: int) -> str:
        base = self.loader_strings_offset + off
        end = self.loader_data.index(b"\0", base)
        return self.loader_data[base:end].decode("latin-1")

    def section_bytes(self, index: int) -> bytes:
        s = self.sections[index]
        raw = self.data[s["container_off"]:s["container_off"] + s["packed_size"]]
        if s["kind"] == 2:
            raw = expand_pidata(raw)
        elif s["kind"] == 1:
            raw = raw[:s["unpacked_size"]]
        if len(raw) < s["total_size"]:
            raw = raw + b"\0" * (s["total_size"] - len(raw))
        elif len(raw) > s["total_size"]:
            raw = raw[:s["total_size"]]
        return raw

    def decode_relocations(self, code: bytes):
        """Decode the PEF relocation pseudo-instructions.

        Returns (ptr_relocs, import_relocs): ptr_relocs are (offset, section_index)
        pairs to add a section base to; import_relocs are (offset, import_index)
        pairs to add an imported symbol's TVector address to.
        """
        ops = list(struct.unpack(f">{len(code) // 2}H", code))
        ptrs = []
        imports = []
        section_c, section_d, import_index, reloc_addr = 0, 1, 0, 0
        repeats_left = {}

        def repeat(following, block, times):
            left = repeats_left.pop(following, times)
            if left == 0:
                return following
            repeats_left[following] = left - 1
            return block

        i = 0
        while i < len(ops):
            op = ops[i]
            i += 1
            if op >> 14 == 0:
                skip = (op >> 6) & 0xFF
                count = op & 0x3F
                reloc_addr += skip * 4
                for _ in range(count):
                    ptrs.append((reloc_addr, section_d))
                    reloc_addr += 4
            elif op >> 13 == 0b010:
                sub = (op >> 9) & 0xF
                run = (op & 0x1FF) + 1
                if sub == 0:
                    for _ in range(run):
                        ptrs.append((reloc_addr, section_c)); reloc_addr += 4
                elif sub == 1:
                    for _ in range(run):
                        ptrs.append((reloc_addr, section_d)); reloc_addr += 4
                elif sub == 2:
                    for _ in range(run):
                        ptrs.append((reloc_addr, section_c)); reloc_addr += 4
                        ptrs.append((reloc_addr, section_d)); reloc_addr += 8
                elif sub == 3:
                    for _ in range(run):
                        ptrs.append((reloc_addr, section_c)); reloc_addr += 4
                        ptrs.append((reloc_addr, section_d)); reloc_addr += 4
                elif sub == 4:
                    for _ in range(run):
                        ptrs.append((reloc_addr, section_d)); reloc_addr += 8
                elif sub == 5:
                    for _ in range(run):
                        imports.append((reloc_addr, import_index)); reloc_addr += 4; import_index += 1
                else:
                    raise ValueError(f"bad relocation subopcode {sub}")
            elif op >> 13 == 0b011:
                sub = (op >> 9) & 0xF
                index = op & 0x1FF
                if sub == 0:
                    imports.append((reloc_addr, index)); reloc_addr += 4; import_index = index + 1
                elif sub == 1:
                    section_c = index
                elif sub == 2:
                    section_d = index
                elif sub == 3:
                    ptrs.append((reloc_addr, index)); reloc_addr += 4
                else:
                    raise ValueError(f"bad relocation index subopcode {sub}")
            elif op >> 12 == 0b1000:
                reloc_addr += (op & 0xFFF) + 1
            elif op >> 12 == 0b1001:
                chunks, times = ((op >> 8) & 0xF) + 1, (op & 0xFF) + 1
                i = repeat(i, i - 1 - chunks, times)
            elif op >> 10 == 0b101000:
                reloc_addr = ((op & 0x3FF) << 16) + ops[i]; i += 1
            elif op >> 10 == 0b101001:
                index = ((op & 0x3FF) << 16) + ops[i]; i += 1
                imports.append((reloc_addr, index)); reloc_addr += 4; import_index = index + 1
            elif op >> 10 == 0b101100:
                chunks, times = ((op >> 6) & 0xF) + 1, ((op & 0x3F) << 16) + ops[i]
                i = repeat(i + 1, i - 1 - chunks, times)
            elif op >> 10 == 0b101101:
                sub = (op >> 6) & 0xF
                index = ((op & 0x3F) << 16) + ops[i]; i += 1
                if sub == 0:
                    ptrs.append((reloc_addr, index)); reloc_addr += 4
                elif sub == 1:
                    section_c = index
                elif sub == 2:
                    section_d = index
                else:
                    raise ValueError(f"bad relocation extended subopcode {sub}")
            else:
                raise ValueError(f"bad relocation opcode 0x{op:04X}")
        return ptrs, imports
