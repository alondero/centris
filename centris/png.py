"""Read PNG files without an image library."""
import struct
import zlib


class PngError(Exception):
    pass


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def read(path):
    """Read an 8-bit RGB or RGBA non-interlaced PNG: (width, height, channels, rows of bytes)."""
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError as e:
        raise PngError(f"{path}: {e}") from e
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise PngError(f"{path}: not a PNG file")
    pos = 8
    width = height = color_type = None
    idat = []
    while pos + 8 <= len(data):
        length, tag = struct.unpack_from(">I4s", data, pos)
        if pos + 12 + length > len(data):
            raise PngError(f"{path}: truncated PNG chunk {tag!r}")
        payload = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            if len(payload) != 13:
                raise PngError(f"{path}: malformed PNG header")
            width, height, depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", payload)
            if depth != 8 or color_type not in (2, 6) or interlace != 0:
                raise PngError(f"{path}: need a non-interlaced 8-bit RGB/RGBA PNG")
            if not width or not height:
                raise PngError(f"{path}: the picture is empty")
        elif tag == b"IDAT":
            idat.append(payload)
        elif tag == b"IEND":
            break
    if width is None:
        raise PngError(f"{path}: missing PNG header")
    channels = 4 if color_type == 6 else 3
    stride = width * channels
    try:
        raw = zlib.decompress(b"".join(idat))
    except zlib.error as e:
        raise PngError(f"{path}: bad PNG data: {e}") from e
    if len(raw) < (stride + 1) * height:
        raise PngError(f"{path}: truncated PNG data")
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        base = y * (stride + 1)
        kind = raw[base]
        line = bytearray(raw[base + 1:base + 1 + stride])
        if kind == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif kind == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif kind == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif kind == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                upper = previous[i]
                upper_left = previous[i - channels] if i >= channels else 0
                line[i] = (line[i] + _paeth(left, upper, upper_left)) & 0xFF
        elif kind != 0:
            raise PngError(f"{path}: unknown PNG row filter {kind}")
        rows.append(bytes(line))
        previous = line
    return width, height, channels, rows


def read_rgba(path):
    """The same as (width, height, top-down RGBA bytes)."""
    width, height, channels, rows = read(path)
    data = b"".join(rows)
    if channels == 4:
        return width, height, data
    out = bytearray(b"\xff" * (width * height * 4))
    for channel in range(3):
        out[channel::4] = data[channel::3]
    return width, height, bytes(out)
