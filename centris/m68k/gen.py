"""68k back end: resource fork -> generated C sources."""
from ..gen import Writer, write_common
from .analyze import Analysis
from .emit import emit_function, fname
from .program import Program

PRELUDE = '#include "cpu.h"\n#include "gen.h"\n\n'


def load(fork, layout, cfg):
    prog = Program(fork, layout, cfg.patches)
    an = Analysis(prog, cfg.switch_helpers, cfg.extra_entries)
    funcs = an.run()
    return prog, an, funcs


def generate(game, fork, rsrc_path, out_dir, layout):
    prog, an, funcs = load(fork, layout, game.m68k)
    w = Writer(out_dir)

    protos = ["#pragma once", "#include <stdint.h>"]
    protos += [f"void {fname(a)}(void);" for a in sorted(funcs)]
    w.write("gen.h", "\n".join(protos) + "\n")

    by_seg = {}
    for a, f in funcs.items():
        by_seg.setdefault(prog.segment_at(a).num, []).append(f)
    for seg, fl in by_seg.items():
        body = [PRELUDE]
        for f in sorted(fl, key=lambda f: f.entry):
            body.append(emit_function(an, f, funcs))
            body.append("")
        w.write(f"seg_{seg:02d}.c", "\n".join(body))

    blobs = [(f"seg{num}", s.base, bytes(s.data)) for num, s in sorted(prog.segments.items())]
    blobs.append(("jumptable", layout.A5 + prog.jt_off, prog.jt_table_bytes()))
    if prog.strs:
        blobs.append(("strs", layout.STRS_BASE, prog.strs))

    img = ['#include "runtime.h"', '#include "gen.h"', ""]
    img.append(f"const uint32_t rt_jump_table_offset = 0x{prog.jt_off:X}u;")
    img.append(f"const uint32_t rt_jump_table_size = {prog.jt_len}u;")
    img.append(f"const uint32_t rt_below_a5 = 0x{prog.below_a5:X}u;")
    img.append(f"const uint32_t rt_above_a5 = 0x{prog.above_a5:X}u;")
    img.append(f"const uint32_t rt_entry_point = 0x{prog.entry_point:X}u;")
    img.append("const FuncEntry rt_functions[] = {")
    for a in sorted(funcs):
        img.append(f"    {{ 0x{a:X}u, {fname(a)} }},")
    img.append("};")
    img.append(f"const int rt_function_count = {len(funcs)};")
    w.write("image.c", "\n".join(img) + "\n")

    write_common(w, game, layout, blobs, rsrc_path)
    w.finish()
    return prog, an, funcs
