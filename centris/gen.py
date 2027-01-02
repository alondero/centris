"""Write the generated C for a recompiled program (shared by the 68k and PowerPC back ends)."""
import itertools
import os
import re
import zlib

from . import icon, png, traps
from .config import FRAMINGS, PICTURES, ConfigError
from .formats import rsrc

ORIGINAL_BIN = "original.bin"
ORIGINAL_ALIGN = 16
BLOB = "rt_blob_"


class Writer:
    """Writes files into the gen directory, leaving unchanged files alone so that incremental
    builds only recompile what really changed, and removing stale files from earlier runs."""

    def __init__(self, out_dir):
        self.out_dir = out_dir
        self.written = set()
        os.makedirs(out_dir, exist_ok=True)

    def write(self, name, text):
        self.written.add(name)
        path = os.path.join(self.out_dir, name)
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                if f.read() == text:
                    return
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def write_bytes(self, name, data):
        self.written.add(name)
        path = os.path.join(self.out_dir, name)
        if os.path.exists(path):
            with open(path, "rb") as f:
                if f.read() == data:
                    return
        with open(path, "wb") as f:
            f.write(data)

    def finish(self):
        for name in os.listdir(self.out_dir):
            if name not in self.written and os.path.isfile(os.path.join(self.out_dir, name)):
                os.remove(os.path.join(self.out_dir, name))


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def mac_c_string(s):
    """C text in the Mac's character set, which is how the runtime holds the program's own strings."""
    return '"' + "".join(f"\\{b:03o}" if b < 32 or b > 126 or b in b'"\\' else chr(b) for b in s.encode("mac_roman")) + '"'


CURSOR_RECORD_SIZE = 68
COLOUR_CURSOR_RECORD_AT = 20


def cursor_keys(fork, cursor_id):
    """What tells a pointer apart at run time: a checksum of its one-bit record, as CURS and crsr each hold it."""
    keys = []
    for resource in rsrc.parse(fork):
        start = {b"CURS": 0, b"crsr": COLOUR_CURSOR_RECORD_AT}.get(resource.type)
        if start is None or resource.id != cursor_id:
            continue
        key = zlib.crc32(resource.data[start:start + CURSOR_RECORD_SIZE])
        if key not in keys:
            keys.append(key)
    return keys


def write_cursors(w, game, fork):
    """The pointers of [[runtime.cursor]], as the C table's text and the count of its rows."""
    rows, asm = [], [READ_ONLY_SECTION]
    declarations = []
    for i, cursor in enumerate(game.cursors):
        try:
            width, height, rgba = png.read_rgba(cursor.image)
        except png.PngError as e:
            raise ConfigError(f"[[runtime.cursor]][{i}]: {e}") from e
        keys = cursor_keys(fork, cursor.id)
        if not keys:
            raise ConfigError(f"[[runtime.cursor]][{i}]: the program has no CURS or crsr resource {cursor.id}")
        w.write_bytes(f"cursor_{i}.bin", rgba)
        asm.append(incbin(f"rt_cursor_art_{i}", os.path.join(w.out_dir, f"cursor_{i}.bin")))
        declarations.append(f"extern const uint8_t rt_cursor_art_{i}[];")
        x, y = cursor.hotspot
        rows += [f"    {{ 0x{key:08X}u, {width}, {height}, {float(x)}, {float(y)}, rt_cursor_art_{i} }}," for key in keys]
    if rows:
        w.write("cursors.S", "\n".join(asm + [NO_EXECUTABLE_STACK]) + "\n")
    return declarations, rows


def table(ctype, name, rows):
    return [f"static const {ctype} {name}[] = {{", *rows, "};", ""] if rows else []


def preference_keys(preferences):
    """A settings key for each preference, numbered where the names alone would give the same key."""
    keys = []
    for p in preferences:
        name = "gameplay." + re.sub(r"[^a-z0-9]+", "_", f"{p.menu} {p.item}".lower()).strip("_")[:44]
        keys.append(next(k for k in itertools.chain([name], (f"{name}_{n}" for n in itertools.count(2))) if k not in keys))
    return keys


def incbin(symbol, path):
    path = os.path.abspath(path).replace("\\", "/")
    return f""".global {symbol}
.balign {ORIGINAL_ALIGN}
{symbol}:
.incbin "{path}"
"""


READ_ONLY_SECTION = """#ifdef _WIN32
.section .rdata,"dr"
#else
.section .rodata
#endif"""
NO_EXECUTABLE_STACK = """#ifndef _WIN32
.section .note.GNU-stack,"",@progbits
#endif"""


def original_image(parts):
    """The original's bytes as one block, laid out as `reserve` lays out the memory they are read into."""
    out = bytearray()
    for _, data in parts:
        out += bytes(-len(out) % ORIGINAL_ALIGN) + data
    return bytes(out)


def reserve(symbol, size):
    return f""".global {symbol}
.balign {ORIGINAL_ALIGN}
{symbol}:
.skip {size}
"""


def write_common(w, game, layout, blobs, rsrc_path, tables=()):
    """Files every program needs: the layout, trap names, game settings and binary images.

    blobs is a list of (name, guest_address, bytes) copied into guest memory at startup, and tables a
    list of (symbol, bytes) that the runtime only reads. All of them, and the resource fork, are the
    original's own bytes: they go into the executable, or into original.bin when the game is built
    without its original."""
    w.write("layout.h", layout.c_header())
    w.write("trapnames.c", traps.c_table())

    fork_end = [".global rt_rsrc_fork_end", "rt_rsrc_fork_end:"]
    fork = b""
    if os.path.exists(rsrc_path):
        with open(rsrc_path, "rb") as f:
            fork = f.read()
    icons = icon.application_icon(fork) if game.window_icon else []
    icon_parts = [(f"rt_app_icon_{i}", image.rgba) for i, image in enumerate(icons)]
    parts = [("rt_rsrc_fork", fork)] + [(BLOB + name, data) for name, _, data in blobs] + list(tables) + icon_parts
    original = b""
    if game.embed_original:
        asm = [READ_ONLY_SECTION, incbin("rt_rsrc_fork", rsrc_path), *fork_end]
        for symbol, data in parts[1:]:
            w.write_bytes(f"{symbol.removeprefix(BLOB)}.bin", data)
            asm.append(incbin(symbol, os.path.join(w.out_dir, f"{symbol.removeprefix(BLOB)}.bin")))
    else:
        original = original_image(parts)
        w.write_bytes(ORIGINAL_BIN, original)
        asm = [".bss", reserve("rt_rsrc_fork", len(fork)), *fork_end]
        asm += [reserve(symbol, len(data)) for symbol, data in parts[1:]]
    img = ['#include "runtime.h"', ""]
    for name, _, _ in blobs:
        img.append(f"extern const uint8_t rt_blob_{name}[];")
    img.append("const ImageBlob rt_blobs[] = {")
    for name, base, data in blobs:
        img.append(f"    {{ 0x{base:08X}u, {len(data)}u, rt_blob_{name} }},")
    img.append("};")
    img.append(f"const int rt_blob_count = {len(blobs)};")
    asm.append(NO_EXECUTABLE_STACK)
    w.write("images.S", "\n".join(asm) + "\n")
    w.write("blobs.c", "\n".join(img) + "\n")

    init = game.init
    cfg = ['#include "runtime.h"', ""]
    if init:
        cfg.append(f"void {init}(void);")
    cfg += [f"extern const uint8_t {symbol}[];" for symbol, _ in icon_parts]
    if icons:
        cfg.append("static const RtIcon rt_app_icons[] = {")
        for i, image in enumerate(icons):
            cfg.append(f"    {{ {image.width}, {image.height}, rt_app_icon_{i} }},")
        cfg.append("};")
        cfg.append("")
    declarations, cursors = write_cursors(w, game, fork)
    cfg += declarations
    docks = [f"    {{ {c_string(d.window)}, DOCK_{d.edge.upper()} }}," for d in game.docks]
    preferences = [
        f"    {{ {c_string(key)}, {mac_c_string(p.menu)}, {mac_c_string(p.item)}, {c_string(p.label)}, "
        f"{c_string(p.hint) if p.hint else 'NULL'}, {-1 if p.default is None else int(p.default)} }},"
        for key, p in zip(preference_keys(game.preferences), game.preferences, strict=True)]
    cfg += table("RtCursor", "cursors", cursors) + table("RtDock", "docks", docks)
    cfg += table("RtPreference", "preferences", preferences)
    cfg += [
        "const RtGame rt_game = {",
        f"    .name = {c_string(game.name)},",
        f"    .data_dir = {c_string(game.data_dir)},",
        f"    .default_save = {c_string(game.default_save)},",
        f"    .default_scale = {game.scale},",
        f"    .modern_controls = {1 if game.controls == 'modern' else 0},",
        f"    .enhancements_menu = {1 if game.enhancements_menu else 0},",
        f"    .screen_depth = {game.screen_depth},",
        f"    .null_event_ms = {game.null_event_ms},",
        f"    .screen_w = {game.screen[0] if game.screen else 0},",
        f"    .screen_h = {game.screen[1] if game.screen else 0},",
        f"    .stage = {1 if game.stage == 'desktop' else 0},",
        f"    .accent = 0x{game.accent or 0:06X}u,",
        f"    .playfield = {{ {', '.join(map(str, game.playfield.rect if game.playfield else (0, 0, 0, 0)))} }},",
        f"    .framing = {FRAMINGS.index(game.playfield.framing) if game.playfield else 0},",
        f"    .picture = {PICTURES.index(game.picture)},",
        f"    .docks = {'docks' if docks else 'NULL'},",
        f"    .dock_count = {len(docks)},",
        f"    .cursors = {'cursors' if cursors else 'NULL'},",
        f"    .cursor_count = {len(cursors)},",
        f"    .preferences = {'preferences' if preferences else 'NULL'},",
        f"    .preference_count = {len(preferences)},",
        f"    .icons = {'rt_app_icons' if icons else 'NULL'},",
        f"    .icon_count = {len(icons)},",
        f"    .original_name = {c_string(os.path.basename(game.source.archive or 'the original game'))},",
        f"    .original_size = {len(original)}u,",
        f"    .original_crc = 0x{zlib.crc32(original):08X}u,",
        f"    .init = {init or 'NULL'},",
        "};",
    ]
    w.write("game.c", "\n".join(cfg) + "\n")
