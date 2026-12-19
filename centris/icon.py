"""Finder application icon extraction from a classic Mac resource fork.

The Finder gets an application's icon through its bundle: 'BNDL' maps the 'APPL' file reference
('FREF') to an icon family ('ICN#', 'icl8', 'icl4', 'ics#', 'ics8', 'ics4').  System 7.5/8.5
icon families can also be stored in an 'icns' resource with the same ID.  This module turns
either form into width x height RGBA images for the host window icon.
"""
from dataclasses import dataclass

from .formats import rsrc

CUSTOM_ICON_ID = -16455
DEFAULT_ICON_ID = 128

CLUT4 = tuple(
    (value >> 16, (value >> 8) & 0xFF, value & 0xFF)
    for value in (
        0xFFFFFF, 0xFCF305, 0xFF6402, 0xDD0806, 0xF20884, 0x4600A5, 0x0000D4, 0x02ABEA,
        0x1FB714, 0x006411, 0x562C05, 0x90713A, 0xC0C0C0, 0x808080, 0x404040, 0x000000,
    )
)


def _make_clut8():
    table = []
    for i in range(256):
        if i < 215:
            r, g, b = 5 - i // 36, 5 - (i // 6) % 6, 5 - i % 6
            table.append((r * 0x33, g * 0x33, b * 0x33))
        elif i == 255:
            table.append((0, 0, 0))
        else:
            ramp = (0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11)
            k, v = (i - 215) // 10, ramp[(i - 215) % 10]
            table.append(((v, 0, 0), (0, v, 0), (0, 0, v), (v, v, v))[k])
    return tuple(table)


CLUT8 = _make_clut8()


@dataclass(frozen=True)
class IconImage:
    width: int
    height: int
    rgba: bytes


def _u16(data, off):
    return (data[off] << 8) | data[off + 1]


def _i16(data, off):
    value = _u16(data, off)
    return value - 0x10000 if value & 0x8000 else value


def _u32(data, off):
    return (data[off] << 24) | (data[off + 1] << 16) | (data[off + 2] << 8) | data[off + 3]


def _mask_from_list(data, width, height):
    n = (width * height + 7) // 8
    if data is None or len(data) < 2 * n:
        return None
    return data[n:2 * n]


def _expand_mask(mask, width, height):
    row_bytes = (width + 7) // 8
    if mask is None or len(mask) < row_bytes * height:
        return None
    out = bytearray(width * height)
    o = 0
    for y in range(height):
        row = y * row_bytes
        for x in range(width):
            bit = 0x80 >> (x & 7)
            out[o] = 255 if (mask[row + (x >> 3)] & bit) else 0
            o += 1
    return bytes(out)


def _decode_mono(bitmap, mask, width, height):
    if bitmap is None:
        return None
    row_bytes = (width + 7) // 8
    if len(bitmap) < row_bytes * height:
        return None
    mask_ok = mask is not None and len(mask) >= row_bytes * height
    out = bytearray(width * height * 4)
    o = 0
    for y in range(height):
        row = y * row_bytes
        for x in range(width):
            bit = 0x80 >> (x & 7)
            value = 0 if (bitmap[row + (x >> 3)] & bit) else 255
            if mask_ok:
                alpha = 255 if (mask[row + (x >> 3)] & bit) else 0
            else:
                alpha = 255
            out[o:o + 4] = bytes((value, value, value, alpha))
            o += 4
    return IconImage(width, height, bytes(out))


def _decode_indexed(data, mask, width, height, depth):
    if data is None:
        return None
    row_bytes = (width * depth + 7) // 8
    if len(data) < row_bytes * height:
        return None
    mask_row_bytes = (width + 7) // 8
    mask_ok = mask is not None and len(mask) >= mask_row_bytes * height
    palette = CLUT8 if depth == 8 else CLUT4
    out = bytearray(width * height * 4)
    o = 0
    for y in range(height):
        row = y * row_bytes
        mrow = y * mask_row_bytes
        for x in range(width):
            if depth == 8:
                index = data[row + x]
            else:
                byte = data[row + (x >> 1)]
                index = (byte >> 4) if (x & 1) == 0 else (byte & 0x0F)
            r, g, b = palette[index]
            if mask_ok:
                bit = 0x80 >> (x & 7)
                alpha = 255 if (mask[mrow + (x >> 3)] & bit) else 0
            else:
                alpha = 255
            out[o:o + 4] = bytes((r, g, b, alpha))
            o += 4
    return IconImage(width, height, bytes(out))


def _decode_rle_channels(data, n):
    off = 0
    planes = []
    for _ in range(3):
        out = bytearray()
        while len(out) < n:
            if off >= len(data):
                return None
            control = data[off]
            off += 1
            if control < 0x80:
                count = control + 1
                if off + count > len(data) or len(out) + count > n:
                    return None
                out += data[off:off + count]
                off += count
            else:
                count = control - 0x80 + 3
                if off >= len(data) or len(out) + count > n:
                    return None
                out += bytes((data[off],)) * count
                off += 1
        planes.append(bytes(out))
    return planes


def _decode_rgb24(data, width, height, mask, header=0):
    if data is None or len(data) < header:
        return None
    payload = data[header:]
    n = width * height
    mask_ok = mask is not None and len(mask) >= n
    if len(payload) == 4 * n:
        # Uncompressed ARGB or XRGB pixels; a zero padding byte means XRGB.
        has_alpha = any(payload[0::4])
        out = bytearray(n * 4)
        for i in range(n):
            off = i * 4
            out[off] = payload[off + 1]
            out[off + 1] = payload[off + 2]
            out[off + 2] = payload[off + 3]
            if mask_ok:
                out[off + 3] = mask[i]
            elif has_alpha:
                out[off + 3] = payload[off]
            else:
                out[off + 3] = 255
        return IconImage(width, height, bytes(out))
    if len(payload) == 3 * n:
        planes = (payload[:n], payload[n:2 * n], payload[2 * n:])
    else:
        planes = _decode_rle_channels(payload, n)
        if planes is None:
            return None
    out = bytearray(n * 4)
    o = 0
    for i in range(n):
        out[o] = planes[0][i]
        out[o + 1] = planes[1][i]
        out[o + 2] = planes[2][i]
        out[o + 3] = mask[i] if mask_ok else 255
        o += 4
    return IconImage(width, height, bytes(out))


def _parse_icns_elements(data):
    elements = {}
    pos, end = 0, len(data)
    if len(data) >= 8 and data[:4] == b"icns":
        total = _u32(data, 4)
        if 8 <= total <= len(data):
            end = total
        pos = 8
    while pos + 8 <= end:
        etype = data[pos:pos + 4]
        elen = _u32(data, pos + 4)
        if elen < 8 or pos + elen > end:
            break
        if etype not in elements:
            elements[etype] = data[pos + 8:pos + elen]
        pos += elen
    return elements


def _decode_icns(data):
    elements = _parse_icns_elements(data)
    if not elements:
        return []
    out = {}
    for mono_type, color8_type, color4_type, size in (
        (b"ics#", b"ics8", b"ics4", 16),
        (b"ICN#", b"icl8", b"icl4", 32),
        (b"ich#", b"ich8", b"ich4", 48),
    ):
        mono = elements.get(mono_type)
        mask = _mask_from_list(mono, size, size)
        image = None
        if color8_type in elements:
            image = _decode_indexed(elements[color8_type], mask, size, size, 8)
        if image is None and color4_type in elements:
            image = _decode_indexed(elements[color4_type], mask, size, size, 4)
        if image is None and mono is not None:
            image = _decode_mono(mono, mask, size, size)
        if image is not None:
            out[size] = image

    # 24-bit RGB elements override the indexed/1-bit versions of the same size.  Without an
    # 8-bit mask, fall back to the 1-bit mask from the matching 1-bit icon element.
    mono_masks = {
        size: _expand_mask(_mask_from_list(elements.get(mono_type), size, size), size, size)
        for mono_type, size in ((b"ics#", 16), (b"ICN#", 32), (b"ich#", 48))
    }
    for rgb_type, mask_type, size, header in (
        (b"is32", b"s8mk", 16, 0),
        (b"il32", b"l8mk", 32, 0),
        (b"ih32", b"h8mk", 48, 0),
        (b"it32", b"t8mk", 128, 4),
    ):
        if rgb_type not in elements:
            continue
        mask = elements.get(mask_type)
        if mask is None or len(mask) < size * size:
            mask = mono_masks.get(size)
        image = _decode_rgb24(elements[rgb_type], size, size, mask, header=header)
        if image is not None:
            out[size] = image
    return [out[size] for size in sorted(out)]


def _parse_bundle(data):
    if data is None or len(data) < 8:
        return None
    type_count = _u16(data, 6) + 1
    off = 8
    mappings = {}
    for _ in range(type_count):
        if off + 6 > len(data):
            return None
        rtype = data[off:off + 4]
        pair_count = _u16(data, off + 4) + 1
        off += 6
        if off + pair_count * 4 > len(data):
            return None
        mappings[rtype] = [(_i16(data, off + 4 * k), _i16(data, off + 4 * k + 2))
                           for k in range(pair_count)]
        off += pair_count * 4
    return mappings


def _bundle_app_icon_id(by_type):
    frefs = by_type.get(b"FREF", {})
    bundles = sorted(by_type.get(b"BNDL", {}).values(), key=lambda r: r.id)
    for bundle in bundles:
        mappings = _parse_bundle(bundle.data)
        if not mappings:
            continue
        icon_pairs = mappings.get(b"ICN#", []) or mappings.get(b"icns", [])
        fref_pairs = mappings.get(b"FREF", [])
        for _local_id, fref_id in fref_pairs:
            fref = frefs.get(fref_id)
            if fref is None or len(fref.data) < 6 or fref.data[:4] != b"APPL":
                continue
            app_local = _i16(fref.data, 4)
            for local_id, resource_id in icon_pairs:
                if local_id == app_local:
                    return resource_id
        if icon_pairs and not any(fref_id in frefs for _local_id, fref_id in fref_pairs):
            return icon_pairs[0][1]
    return None


def _decode_classic_family(by_type, icon_id):
    out = {}
    for mono_type, color8_type, color4_type, size in (
        (b"ics#", b"ics8", b"ics4", 16),
        (b"ICN#", b"icl8", b"icl4", 32),
    ):
        mono = by_type.get(mono_type, {}).get(icon_id)
        color8 = by_type.get(color8_type, {}).get(icon_id)
        color4 = by_type.get(color4_type, {}).get(icon_id)
        mask = _mask_from_list(mono.data, size, size) if mono else None
        image = None
        if color8 is not None:
            image = _decode_indexed(color8.data, mask, size, size, 8)
        if image is None and color4 is not None:
            image = _decode_indexed(color4.data, mask, size, size, 4)
        if image is None and mono is not None:
            image = _decode_mono(mono.data[:(size * size) // 8], mask, size, size)
        if image is not None:
            out[size] = image
    if 32 not in out:
        icon = by_type.get(b"ICON", {}).get(icon_id)
        if icon is not None:
            image = _decode_mono(icon.data[:128], None, 32, 32)
            if image is not None:
                out[32] = image
    return [out[size] for size in sorted(out)]


def _decode_icon_id(by_type, icon_id):
    out = {}
    icns = by_type.get(b"icns", {}).get(icon_id)
    if icns is not None:
        for image in _decode_icns(icns.data):
            out[image.width] = image
    for image in _decode_classic_family(by_type, icon_id):
        out.setdefault(image.width, image)
    return [out[size] for size in sorted(out)]


def application_icon(fork):
    """Return the application's Finder icon as IconImage objects sorted by size.

    Resolution follows the Finder: the 'BNDL' resource's 'APPL' 'FREF' selects the icon family.
    Without a bundle, custom-icon resources (-16455) and then the conventional ID 128 are tried.
    """
    try:
        resources = rsrc.parse(fork)
    except Exception:
        return []
    by_type = {}
    for resource in resources:
        by_type.setdefault(resource.type, {})[resource.id] = resource
    ids = set()
    for rtype in (b"ICN#", b"icl8", b"icl4", b"ics#", b"ics8", b"ics4", b"icns", b"ICON"):
        ids.update(by_type.get(rtype, {}).keys())
    if not ids:
        return []
    candidates = []
    bundle_id = _bundle_app_icon_id(by_type)
    if bundle_id is not None:
        candidates.append(bundle_id)
    for icon_id in (CUSTOM_ICON_ID, DEFAULT_ICON_ID):
        if icon_id in ids and icon_id not in candidates:
            candidates.append(icon_id)
    for icon_id in sorted(ids, key=lambda v: (v < 0, abs(v), v)):
        if icon_id not in candidates:
            candidates.append(icon_id)
    for icon_id in candidates:
        try:
            images = _decode_icon_id(by_type, icon_id)
        except Exception:
            images = []
        if images:
            return images
    return []
