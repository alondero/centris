"""Write the generated C for a recompiled program (shared by the 68k and PowerPC back ends)."""
import os
import zlib

from . import icon, traps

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
    parts = [("rt_rsrc_fork", fork)] + [(BLOB + name, data) for name, _, data in blobs] + list(tables)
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

    icons = icon.application_icon(fork) if game.embed_original else []

    init = game.init
    cfg = ['#include "runtime.h"', ""]
    if init:
        cfg.append(f"void {init}(void);")
    for i, image in enumerate(icons):
        cfg.append(f"static const uint8_t rt_app_icon_{i}[] = {{")
        for off in range(0, len(image.rgba), 16):
            cfg.append("    " + ", ".join(f"0x{b:02X}u" for b in image.rgba[off:off + 16]) + ",")
        cfg.append("};")
    if icons:
        cfg.append("static const RtIcon rt_app_icons[] = {")
        for i, image in enumerate(icons):
            cfg.append(f"    {{ {image.width}, {image.height}, rt_app_icon_{i} }},")
        cfg.append("};")
        cfg.append("")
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
        f"    .icons = {'rt_app_icons' if icons else 'NULL'},",
        f"    .icon_count = {len(icons)},",
        f"    .original_name = {c_string(os.path.basename(game.source.archive or 'the original game'))},",
        f"    .original_size = {len(original)}u,",
        f"    .original_crc = 0x{zlib.crc32(original):08X}u,",
        f"    .init = {init or 'NULL'},",
        "};",
    ]
    w.write("game.c", "\n".join(cfg) + "\n")
