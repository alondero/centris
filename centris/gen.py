"""Write the generated C for a recompiled program (shared by the 68k and PowerPC back ends)."""
import os

from . import icon, traps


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
.balign 16
{symbol}:
.incbin "{path}"
"""


def write_common(w, game, layout, blobs, rsrc_path):
    """Files every program needs: the layout, trap names, game settings and binary images.

    blobs is a list of (name, guest_address, bytes) copied into guest memory at startup."""
    w.write("layout.h", layout.c_header())
    w.write("trapnames.c", traps.c_table())

    section = '.section .rdata,"dr"' if os.name == "nt" else ".section .rodata"
    asm = [section, incbin("rt_rsrc_fork", rsrc_path), ".global rt_rsrc_fork_end", "rt_rsrc_fork_end:"]
    img = ['#include "runtime.h"', ""]
    for name, _, data in blobs:
        w.write_bytes(f"{name}.bin", data)
        asm.append(incbin(f"rt_blob_{name}", os.path.join(w.out_dir, f"{name}.bin")))
        img.append(f"extern const uint8_t rt_blob_{name}[];")
    img.append("const ImageBlob rt_blobs[] = {")
    for name, base, data in blobs:
        img.append(f"    {{ 0x{base:08X}u, {len(data)}u, rt_blob_{name} }},")
    img.append("};")
    img.append(f"const int rt_blob_count = {len(blobs)};")
    if os.name != "nt":
        asm.append('.section .note.GNU-stack,"",@progbits')
    w.write("images.S", "\n".join(asm) + "\n")
    w.write("blobs.c", "\n".join(img) + "\n")

    try:
        with open(rsrc_path, "rb") as f:
            icons = icon.application_icon(f.read())
    except OSError:
        icons = []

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
        f"    .icon_count = {len(icons)},"
        f"    .init = {init or 'NULL'},",
        "};",
    ]
    w.write("game.c", "\n".join(cfg) + "\n")
