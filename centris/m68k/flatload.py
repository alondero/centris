"""Decoder for the compressed, self-relocating 68k application format.

Some late 68k applications do not use the Segment Loader's relocation format directly.  A small
uncompressed CODE 1 decompresses a DATA resource into the A5 world, then applies three variable
length relocation streams to each code segment.  This module is a faithful static version of that
loader, kept separate from Program so the byte-level format can be tested on its own.
"""
import struct
from dataclasses import dataclass


@dataclass
class FlatData:
    chunks: list          # [(signed destination offset from A5, bytes)]
    relocations: list     # three streams, each a list of longword positions
    end: int              # offset just after the compressed chunks


def _signed(value, bits):
    return value - (1 << bits) if value & (1 << (bits - 1)) else value


def decode_relocation_stream(data, pos):
    """Decode one stream at pos, returning (positions, end_pos).

    The first two forms are signed deltas added to the previous position.  The long form is an
    absolute position.  The odd shifts reproduce the original 68k decoder exactly.
    """
    if pos + 4 > len(data):
        raise ValueError("truncated relocation stream")
    count = struct.unpack(">I", data[pos:pos + 4])[0]
    pos += 4
    current = 0
    positions = []
    for _ in range(count):
        if pos >= len(data):
            raise ValueError("truncated relocation stream")
        b0 = data[pos]
        pos += 1
        if b0 & 0x80:
            delta = _signed((b0 * 2) & 0xFF, 8)
            current = (current + delta) & 0xFFFFFFFF
        elif b0 & 0x40:
            if pos >= len(data):
                raise ValueError("truncated relocation stream")
            w = (b0 << 8) | data[pos]
            pos += 1
            delta = _signed((w << 2) & 0xFFFF, 16) >> 1
            current = (current + delta) & 0xFFFFFFFF
        else:
            if pos + 3 > len(data):
                raise ValueError("truncated relocation stream")
            v = struct.unpack(">I", bytes([b0]) + data[pos:pos + 3])[0]
            pos += 3
            current = (_signed((v << 2) & 0xFFFFFFFF, 32) >> 1) & 0xFFFFFFFF
        positions.append(current)
    return positions, pos


def decode_relocation_streams(data, pos, count=3):
    streams = []
    for _ in range(count):
        stream, pos = decode_relocation_stream(data, pos)
        streams.append(stream)
    return streams, pos


def unpack_data(data):
    """Unpack a compressed DATA resource and validate its relocation streams."""
    if len(data) < 8:
        raise ValueError("compressed DATA resource is too short")
    reloc_off = struct.unpack(">I", data[:4])[0]
    pos = 4
    chunks = []
    for _ in range(3):
        if pos + 4 > len(data):
            raise ValueError("truncated compressed chunk header")
        dest = struct.unpack(">i", data[pos:pos + 4])[0]
        pos += 4
        out = bytearray()
        while True:
            if pos >= len(data):
                raise ValueError("unterminated compressed chunk")
            token = data[pos]
            pos += 1
            if token == 0:
                break
            if token & 0x80:
                n = (token & 0x7F) + 1
                if pos + n > len(data):
                    raise ValueError("truncated literal run")
                out += data[pos:pos + n]
                pos += n
            elif token & 0x40:
                out += bytes((token & 0x3F) + 1)
            elif token & 0x20:
                if pos >= len(data):
                    raise ValueError("truncated repeated byte run")
                out += data[pos:pos + 1] * ((token & 0x1F) + 2)
                pos += 1
            elif token & 0x10:
                out += b"\xFF" * ((token & 0x0F) + 1)
            elif token == 1:
                if pos + 2 > len(data):
                    raise ValueError("truncated compressed longword")
                out += bytes(4) + b"\xFF\xFF" + data[pos:pos + 2]
                pos += 2
            elif token == 2:
                if pos + 3 > len(data):
                    raise ValueError("truncated compressed longword")
                out += bytes(4) + b"\xFF" + data[pos:pos + 3]
                pos += 3
            elif token == 3:
                if pos + 3 > len(data):
                    raise ValueError("truncated jump-table entry")
                out += (b"\xA9\xF0" + bytes(2) + data[pos:pos + 2] + bytes(1)
                        + data[pos + 2:pos + 3])
                pos += 3
            elif token == 4:
                if pos + 4 > len(data):
                    raise ValueError("truncated jump-table entry")
                out += (b"\xA9\xF0" + bytes(1) + data[pos:pos + 3] + bytes(1)
                        + data[pos + 3:pos + 4])
                pos += 4
            else:
                raise ValueError(f"unknown compressed chunk token {token}")
        chunks.append((dest, bytes(out)))
    end = pos
    if end > reloc_off or reloc_off > len(data):
        raise ValueError("compressed DATA relocation offset is invalid")
    if any(data[end:reloc_off]):
        raise ValueError("compressed DATA has non-zero padding")
    relocations, reloc_end = decode_relocation_streams(data, reloc_off)
    if reloc_end != len(data):
        raise ValueError("compressed DATA has trailing bytes")
    return FlatData(chunks, relocations, end)


def apply_relocations(data, positions, addend):
    """Add addend to the big-endian longwords at positions in a bytearray."""
    for pos in positions:
        if pos + 4 > len(data):
            raise ValueError(f"relocation position {pos:X} is outside its segment")
        old = struct.unpack(">I", data[pos:pos + 4])[0]
        data[pos:pos + 4] = struct.pack(">I", (old + addend) & 0xFFFFFFFF)


def segment_relocations(data):
    """Read and validate the three relocation streams of a compressed CODE segment."""
    if len(data) < 12:
        raise ValueError("compressed CODE segment is too short")
    pos = struct.unpack(">I", data[8:12])[0]
    if pos >= len(data):
        raise ValueError("compressed CODE relocation offset is invalid")
    streams, end = decode_relocation_streams(data, pos)
    if end != len(data):
        raise ValueError("compressed CODE relocation streams do not end at the segment end")
    for stream in streams:
        for p in stream:
            if p + 4 > len(data):
                raise ValueError("compressed CODE relocation position is outside the segment")
    return streams
