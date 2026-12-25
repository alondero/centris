"""Packed code resources that a program unpacks into the heap before calling them.

`[[m68k.module]] packing = ...` in game.toml names the format, so the recompiler can produce the code
exactly as it will be in memory and no copy of it has to be kept with the project.
"""
import struct


def lzss(data, size):
    """Flag bytes (low bit first): 1 copies a literal, 0 a run of 3 to 18 bytes given by a big-endian
    word whose top nibble is the length less 3 and whose rest is the start, counted from 4096 back."""
    out, pos = bytearray(), 0
    while len(out) < size:
        if pos >= len(data):
            raise ValueError("packed code ends early")
        flags = data[pos]
        pos += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if flags >> bit & 1:
                if pos >= len(data):
                    raise ValueError("packed code ends early")
                out.append(data[pos])
                pos += 1
                continue
            if pos + 2 > len(data):
                raise ValueError("packed code ends early")
            word = data[pos] << 8 | data[pos + 1]
            pos += 2
            start = len(out) - 0x1000 + (word & 0xFFF)
            if start < 0:
                raise ValueError("packed code refers to bytes before its start")
            for i in range(min((word >> 12) + 3, size - len(out))):
                out.append(out[start + i])
    return bytes(out)


def ciphered_lzss(data):
    """A longword size, then LZSS data ciphered from its fourth byte on with a 16-bit running key.
    The driver resources of a common music library are stored this way."""
    if len(data) < 7:
        raise ValueError("packed code is too short")
    size = struct.unpack(">I", data[:4])[0]
    plain, key = bytearray(data[4:7]), 56549
    for c in data[7:]:
        plain.append(c ^ key >> 8)
        key = (key + c) * 52845 + 22719 & 0xFFFF
    return lzss(plain, size)


PACKINGS = {"ciphered-lzss": ciphered_lzss}
