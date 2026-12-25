"""Load a 68k Macintosh application into a static memory image.

Mirrors what the Segment Loader (and, for Aztec C programs, CODE 1's startup) does at run time,
so every address is known when the code is recompiled:

- CODE 0 gives the size of the A5 world and the jump table; each jump-table entry names a
  segment and an offset, which becomes a fixed address because segments get fixed bases.
- Aztec C programs carry CREL resources (relocations of each CODE segment against A5 or the
  STRS string pool); those are applied here.
- Patches from game.toml replace bytes of the loaded image before analysis.
"""
import os
import struct

from ..formats import rsrc
from . import flatload
from .decode import DecodeError, Decoder, s16
from .unpack import PACKINGS


class Segment:
    def __init__(self, num, base, data, header_size=4, far=False, mdef_id=None, def_type=None, def_id=None):
        self.num, self.base, self.data = num, base, data
        self.header_size, self.far = header_size, far
        self.mdef_id = mdef_id
        self.def_type = def_type or (b"MDEF" if mdef_id is not None else None)
        self.def_id = def_id if def_id is not None else mdef_id
        self.module = False

    @property
    def code_base(self):
        return self.base + self.header_size

    @property
    def end(self):
        return self.base + len(self.data)


class Module(Segment):
    """Position-independent code the program loads into the heap itself.

    The recompiler gives it a base past all guest memory, only to tell its addresses apart; the
    generated code computes real addresses from wherever the program put its copy."""

    BASE, STRIDE = 0x40000000, 0x01000000

    def __init__(self, index, name, data, entries=(0,)):
        if len(data) > self.STRIDE:
            raise ValueError(f"code module {name} is too large")
        super().__init__(None, self.BASE + index * self.STRIDE, bytearray(data), header_size=0)
        self.module, self.index, self.name = True, index, name
        self.entries = [self.base + e for e in entries]
        for e in entries:
            if not 0 <= e < len(data) or e & 1:
                raise ValueError(f"code module {name}: entry 0x{e:X} is outside the module or odd")


class Patch:
    """Replace bytes at a guest address; `expect` guards against patching the wrong build."""

    def __init__(self, address, expect, replace, comment=""):
        self.address, self.expect, self.replace, self.comment = address, expect, replace, comment
        if len(expect) != len(replace):
            raise ValueError(f"patch at {address:06X}: expect and replace differ in length")


class Program:
    def __init__(self, fork: bytes, layout, patches=(), modules=()):
        self.layout = layout
        self.resources = rsrc.parse(fork)
        code = rsrc.by_type(self.resources, b"CODE")
        crel = rsrc.by_type(self.resources, b"CREL")
        strs = rsrc.by_type(self.resources, b"STRS")
        data_resources = rsrc.by_type(self.resources, b"DATA")
        if 0 not in code:
            raise ValueError("no CODE 0 resource: not a 68k application")
        self.aztec = bool(crel) or bool(strs)
        self.a5 = layout.A5
        self.strs_base = layout.STRS_BASE
        self.strs = strs[0].data if 0 in strs else b""
        if len(self.strs) > layout.CODE_BASE - layout.STRS_BASE:
            raise ValueError("STRS string pool does not fit below CODE_BASE")

        jt0 = code[0].data
        self.above_a5, self.below_a5, self.jt_len, self.jt_off = struct.unpack(">IIII", jt0[:16])

        self.segments = {}
        self.code_references = set()    # addresses in their own segment that far segments hold
        far_segments = []
        base = layout.CODE_BASE
        for num in sorted(k for k in code if k != 0):
            data = bytearray(code[num].data)
            if len(data) < 4:
                raise ValueError(f"CODE {num} is too short for a segment header")
            far = data[:2] == b"\xff\xff"
            think_far = not far and bool(struct.unpack(">H", data[2:4])[0] & 0x4000)
            if think_far:
                raise ValueError(f"CODE {num} uses the Symantec/THINK far model, which is not supported yet")
            header_size = 40 if far else 4
            if far and len(data) < header_size:
                raise ValueError(f"CODE {num} is too short for a far-model segment header")
            if num in crel:
                self._apply_crel(data, crel[num].data)
            seg = Segment(num, base, data, header_size, far)
            self.segments[num] = seg
            if far:
                far_segments.append(seg)
            base = (base + len(data) + 0xFF) & ~0xFF
        # Custom definition functions are standalone 68k code resources. Recompile every
        # MDEF, WDEF and CDEF in the application's resource fork, placing the segments in the
        # code area after the CODE segments so the managers can call them like the Toolbox does.
        self.defs = {}
        self.mdefs = {}
        for typ in (b"MDEF", b"WDEF", b"CDEF"):
            for did, res in sorted(rsrc.by_type(self.resources, typ).items()):
                if not res.data:
                    continue
                data = bytearray(res.data)
                seg = Segment(None, base, data, mdef_id=did if typ == b"MDEF" else None,
                              def_type=typ, def_id=did)
                self.defs[(typ, did)] = seg
                if typ == b"MDEF":
                    self.mdefs[did] = seg
                base = (base + len(data) + 0xFF) & ~0xFF
        self.modules = self._load_modules(modules)
        self._all_segments = list(self.segments.values()) + list(self.defs.values()) + self.modules
        self.flat = self._probe_flat(data_resources)
        self.a5_image = None
        if self.flat:
            self._load_flat(*self.flat)
        self.code_end = base
        layout.fit_code(base)

        if not self.flat:
            self.jt = []  # list of (entry_index, call_address, target_address, segnum)
            body = jt0[16:16 + self.jt_len]
            self.jt_unloaded = bytes(body).ljust(self.jt_len, b"\0")
            far_entries = False
            for i in range(len(body) // 8):
                entry = body[i * 8:i * 8 + 8]
                if entry == b"\0\0\xff\xff\0\0\0\0":
                    far_entries = True
                    continue
                w0, w1, w2, w3 = struct.unpack(">HHHH", entry)
                far_entry = far_entries or w1 == 0xA9F0
                if far_entry:
                    seg, off = w0, struct.unpack(">I", entry[4:])[0]
                else:
                    off, seg = w0, w2
                if seg not in self.segments:
                    continue
                call = self.a5 + self.jt_off + i * 8 + 2
                target_seg = self.segments[seg]
                # Near-format jump-table offsets skip the four-byte header, even when they
                # refer into a far-model segment. Far-format offsets are measured from the
                # start of the segment (the first routine is normally at offset 0x28,
                # immediately after the 40-byte header).
                target = target_seg.base + off if far_entry else target_seg.base + 4 + off
                self.jt.append((i, call, target, seg))
            if not self.jt:
                raise ValueError("empty jump table")
            self.jt_by_call = {c: t for _, c, t, _ in self.jt}
            self.entry_point = self._skip_bootstrap(self.jt)
            for seg in far_segments:
                self._apply_far_relocations(seg)

        self._apply_patches(patches)

    # adda.w CurJTOffset,a0 ; jsr $12(a0): how the 32-bit bootstrap starts the program.
    BOOTSTRAP_CALL = bytes.fromhex("d0f809344ea80012")

    def _skip_bootstrap(self, jt):
        """The program's first routine.

        MPW links far-model programs with a small near-model segment that runs first, patches
        _LoadSeg and _UnloadSeg so that older systems can load far segments, and then calls the
        jump-table entry after the far-model marker. All segments are already loaded here, so
        that entry is where the program starts."""
        index, _, target, num = jt[0]
        if index == 0 and self.BOOTSTRAP_CALL in self.segments[num].data:
            for i, _, main, _ in jt:
                if i == 2:
                    return main
        return target

    def _load_modules(self, specs):
        """Code modules named in game.toml: files, or resources of the application."""
        out = []
        for spec in specs:
            if spec.file is not None:
                try:
                    with open(spec.file, "rb") as f:
                        found = [(os.path.basename(spec.file), f.read())]
                except OSError as e:
                    raise ValueError(f"code module {spec.file}: {e.strerror}") from e
            else:
                typ = spec.resource.encode("mac_roman")
                found = [(f"{spec.resource} {rid}", res.data)
                         for rid, res in sorted(rsrc.by_type(self.resources, typ).items())
                         if spec.ids is None or rid in spec.ids]
                if not found:
                    raise ValueError(f"code module: the application has no matching '{spec.resource}' resource")
                if spec.packing:
                    found = [(name, PACKINGS[spec.packing](data)) for name, data in found]
            for name, data in found:
                out.append(Module(len(out), name, data, spec.entries))
        return out

    def _probe_flat(self, data_resources):
        """Return (FlatData, {segment: relocation streams}) for the compressed format, or None."""
        if 0 not in data_resources or 1 not in self.segments:
            return None
        try:
            flat = flatload.unpack_data(data_resources[0].data)
        except ValueError:
            return None
        segments = {}
        for num, seg in self.segments.items():
            if num == 1:
                continue
            segments[num] = flatload.segment_relocations(seg.data)
        if not segments:
            return None
        return flat, segments

    def _flat_code1_base_global(self, code1, scan_len):
        """A5-relative offset where CODE 1's loader stores its own base address."""
        dec = Decoder(self.read16)
        loaded = {}
        pos = code1.base
        end = code1.base + min(len(code1.data), scan_len)
        while pos < end:
            try:
                ins = dec.decode(pos)
            except DecodeError:
                pos += 2
                loaded.clear()
                continue
            if (ins.op == "lea" and ins.sz == 4 and ins.src.mode == "pcd"
                    and ins.src.addr == code1.base and ins.dst.mode == "an"):
                loaded[ins.dst.reg] = True
            elif (ins.op == "move" and ins.sz == 4 and ins.src.mode == "an"
                    and loaded.get(ins.src.reg) and ins.dst.mode == "d16"
                    and ins.dst.reg == 5):
                return ins.dst.disp
            elif ins.dst is not None and ins.dst.mode == "an" and ins.dst.reg in loaded:
                loaded.pop(ins.dst.reg, None)
            pos += ins.length
        raise ValueError("compressed loader does not store CODE 1 base in the A5 world")

    def _load_flat(self, flat, segment_relocations):
        """Apply the compressed format's loader statically and build its A5 world."""
        code1 = self.segments[1]
        for positions, addend in zip(flat.relocations, (self.a5, code1.base, code1.base), strict=True):
            flatload.apply_relocations(code1.data, positions, addend)
        for num, streams in segment_relocations.items():
            seg = self.segments[num]
            for positions, addend in zip(streams, (self.a5, code1.base, seg.base), strict=True):
                flatload.apply_relocations(seg.data, positions, addend)

        tables = []
        table_end = self.above_a5
        for num in sorted(segment_relocations):
            data = self.segments[num].data
            start = struct.unpack(">I", data[4:8])[0]
            count = struct.unpack(">H", data[2:4])[0] + 1
            tables.append((num, start, count))
            table_end = max(table_end, start + count * 8)
        self.above_a5 = table_end

        image = bytearray(self.below_a5 + self.above_a5)
        for dest, out in flat.chunks:
            at = self.below_a5 + dest
            if at < 0 or at + len(out) > len(image):
                raise ValueError("compressed DATA writes outside the A5 world")
            image[at:at + len(out)] = out

        # CODE 1's startup stores its own base at an A5 global before running the program.
        entry_offset = flat.relocations[1][0] - 2 if flat.relocations[1] else len(code1.data)
        code1_disp = self._flat_code1_base_global(code1, entry_offset)
        code1_global = self.below_a5 + code1_disp
        if code1_global < 0 or code1_global + 4 > len(image):
            raise ValueError("compressed loader's CODE 1 base global is outside the A5 world")
        image[code1_global:code1_global + 4] = struct.pack(">I", code1.base)

        self.jt = []
        first_table = min(start for _, start, _ in tables)
        last_table = max(start + count * 8 for _, start, count in tables)
        for table_seg, start, count in tables:
            for i in range(count):
                pos = self.below_a5 + start + i * 8
                raw = bytes(image[pos:pos + 8])
                off = struct.unpack(">I", raw[2:6])[0]
                segnum = table_seg
                target = self.segments[segnum].base + off
                image[pos:pos + 6] = struct.pack(">HI", 0x4EF9, target)
                call = self.a5 + start + i * 8
                entry_index = (start - first_table) // 8 + i
                self.jt.append((entry_index, call, target, segnum))
        self.jt_off = first_table
        self.jt_len = last_table - first_table
        self.jt_unloaded = bytes(self.jt_len)
        self.jt_by_call = {c: t for _, c, t, _ in self.jt}
        self.a5_image = bytes(image)

        # The first relocated helper call in CODE 1 is the point where the original startup has
        # finished loading and enters normal program initialization.  Start there: the memory image
        # above already contains everything the earlier decompression and relocation steps produce.
        if flat.relocations[1]:
            self.entry_point = code1.base + flat.relocations[1][0] - 2
        else:
            self.entry_point = self.jt[0][2]

    def _decode_far_relocations(self, data, start, num, kind):
        if start == 0:
            return []
        if start >= len(data):
            raise ValueError(f"CODE {num}: {kind} relocation stream starts outside the segment")
        pos, offset, out = start, 0, []

        def need(n):
            if pos + n > len(data):
                raise ValueError(f"CODE {num}: truncated {kind} relocation stream")

        while True:
            need(1)
            a = data[pos]
            pos += 1
            if a == 0:
                need(1)
                a = data[pos]
                pos += 1
                if a == 0:
                    return out
                if not a & 0x80:
                    raise ValueError(f"CODE {num}: invalid {kind} relocation command")
                need(3)
                wide = (data[pos] << 16) | (data[pos + 1] << 8) | data[pos + 2]
                pos += 3
                delta = (((a & 0x7F) << 25) | (wide << 1)) & 0xFFFFFFFF
            elif a & 0x80:
                need(1)
                delta = ((a & 0x7F) << 9) | (data[pos] << 1)
                pos += 1
            else:
                delta = a << 1
            offset = (offset + delta) & 0xFFFFFFFF
            if offset + 4 > len(data):
                raise ValueError(f"CODE {num}: {kind} relocation target {offset:x} is outside the segment")
            out.append(offset)

    def _apply_far_relocations(self, seg):
        data = seg.data
        # Both streams hold offsets the loader adds the base to; the linker leaves references below
        # A5 (global data) negative and references above it (the jump table) positive. References
        # into the segment itself count from the end of the header.
        for off in self._decode_far_relocations(data, struct.unpack(">I", data[0x14:0x18])[0], seg.num, "A5"):
            old = struct.unpack(">I", data[off:off + 4])[0]
            data[off:off + 4] = struct.pack(">I", (old + self.a5) & 0xFFFFFFFF)
        for off in self._decode_far_relocations(data, struct.unpack(">I", data[0x1C:0x20])[0], seg.num, "PC"):
            old = struct.unpack(">I", data[off:off + 4])[0]
            target = (old + seg.code_base) & 0xFFFFFFFF
            data[off:off + 4] = struct.pack(">I", target)
            self.code_references.add(target)
        data[0x18:0x1C] = struct.pack(">I", self.a5)
        data[0x20:0x24] = struct.pack(">I", seg.base)

    def _apply_patches(self, patches):
        for p in patches:
            seg = self.segment_at(p.address)
            if seg is None or p.address + len(p.expect) > seg.end:
                raise ValueError(f"patch at {p.address:06X} is outside the code segments")
            off = p.address - seg.base
            found = bytes(seg.data[off:off + len(p.expect)])
            if found != p.expect:
                raise ValueError(f"patch at {p.address:06X}: expected {p.expect.hex()}, found {found.hex()}")
            seg.data[off:off + len(p.replace)] = p.replace

    def _apply_crel(self, data, rel):
        for i in range(0, len(rel) - 1, 2):
            w = struct.unpack(">H", rel[i:i + 2])[0]
            add = self.strs_base if w & 1 else self.a5
            off = s16(w & 0xFFFE)
            old = struct.unpack(">I", data[off:off + 4])[0]
            data[off:off + 4] = struct.pack(">I", (old + add) & 0xFFFFFFFF)

    def segment_at(self, addr):
        for s in self._all_segments:
            if s.base <= addr < s.end:
                return s
        return None

    def read16(self, addr):
        s = self.segment_at(addr)
        if s is None or addr + 2 > s.end:
            return None
        o = addr - s.base
        return (s.data[o] << 8) | s.data[o + 1]

    def jt_table_bytes(self):
        """The whole jump table in 'loaded' form (segment number ; JMP abs.l), as it sits above A5."""
        out = bytearray(self.jt_unloaded)
        for i, _, target, seg in self.jt:
            out[i * 8:i * 8 + 8] = struct.pack(">HHI", seg, 0x4EF9, target)
        return bytes(out)

    def resolve_jt(self, addr):
        """A5-relative jump-table call address -> code target."""
        return self.jt_by_call.get(addr)

    def is_jt_region(self, addr):
        return self.a5 + self.jt_off <= addr < self.a5 + self.jt_off + self.jt_len
