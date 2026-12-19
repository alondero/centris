"""Load a 68k Macintosh application into a static memory image.

Mirrors what the Segment Loader (and, for Aztec C programs, CODE 1's startup) does at run time,
so every address is known when the code is recompiled:

- CODE 0 gives the size of the A5 world and the jump table; each jump-table entry names a
  segment and an offset, which becomes a fixed address because segments get fixed bases.
- Aztec C programs carry CREL resources (relocations of each CODE segment against A5 or the
  STRS string pool); those are applied here.
- Patches from game.toml replace bytes of the loaded image before analysis.
"""
import struct

from ..formats import rsrc
from .decode import s16


class Segment:
    def __init__(self, num, base, data, mdef_id=None):
        self.num, self.base, self.data = num, base, data
        self.mdef_id = mdef_id

    @property
    def end(self):
        return self.base + len(self.data)


class Patch:
    """Replace bytes at a guest address; `expect` guards against patching the wrong build."""

    def __init__(self, address, expect, replace, comment=""):
        self.address, self.expect, self.replace, self.comment = address, expect, replace, comment
        if len(expect) != len(replace):
            raise ValueError(f"patch at {address:06X}: expect and replace differ in length")


class Program:
    def __init__(self, fork: bytes, layout, patches=()):
        self.layout = layout
        self.resources = rsrc.parse(fork)
        code = rsrc.by_type(self.resources, b"CODE")
        crel = rsrc.by_type(self.resources, b"CREL")
        strs = rsrc.by_type(self.resources, b"STRS")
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
        base = layout.CODE_BASE
        for num in sorted(k for k in code if k != 0):
            data = bytearray(code[num].data)
            if data[:2] == b"\xff\xff":
                raise ValueError(f"CODE {num} uses the far (32-bit) model, which is not supported yet")
            if num in crel:
                self._apply_crel(data, crel[num].data)
            self.segments[num] = Segment(num, base, data)
            base = (base + len(data) + 0xFF) & ~0xFF
        # Custom menu definition functions are standalone 68k code resources. Recompile every
        # MDEF in the application's resource fork so PopUpMenuSelect can call it like the Menu
        # Manager does, placing the segments in the code area after the CODE segments.
        self.mdefs = {}
        for mid, res in sorted(rsrc.by_type(self.resources, b"MDEF").items()):
            if not res.data:
                continue
            data = bytearray(res.data)
            self.mdefs[mid] = Segment(None, base, data, mdef_id=mid)
            base = (base + len(data) + 0xFF) & ~0xFF
        self._all_segments = list(self.segments.values()) + list(self.mdefs.values())
        self.code_end = base
        layout.fit_code(base)
        self._apply_patches(patches)

        self.jt = []  # list of (entry_index, call_address, target_address, segnum)
        body = jt0[16:16 + self.jt_len]
        for i in range(len(body) // 8):
            off, _, seg, _ = struct.unpack(">HHHH", body[i * 8:i * 8 + 8])
            if seg not in self.segments:
                continue
            call = self.a5 + self.jt_off + i * 8 + 2
            target = self.segments[seg].base + 4 + off
            self.jt.append((i, call, target, seg))
        if not self.jt:
            raise ValueError("empty jump table")
        self.jt_by_call = {c: t for _, c, t, _ in self.jt}
        self.entry_point = self.jt[0][2]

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
        out = bytearray(self.jt_len)
        for i, _, target, seg in self.jt:
            out[i * 8:i * 8 + 8] = struct.pack(">HHI", seg, 0x4EF9, target)
        return bytes(out)

    def resolve_jt(self, addr):
        """A5-relative jump-table call address -> code target."""
        return self.jt_by_call.get(addr)

    def is_jt_region(self, addr):
        return self.a5 + self.jt_off <= addr < self.a5 + self.jt_off + self.jt_len
