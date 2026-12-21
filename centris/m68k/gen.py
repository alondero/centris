"""68k back end: resource fork -> generated C sources."""
from ..gen import Writer, write_common
from .analyze import Analysis
from .emit import emit_function, fname
from .program import Program

PRELUDE = '#include "cpu.h"\n#include "gen.h"\n\n'


def _def_stem(typ, did):
    if did < 0:
        return f"{typ.decode('ascii').lower()}_neg{abs(did):04d}"
    return f"{typ.decode('ascii').lower()}_{did:04d}"


def load(fork, layout, cfg):
    prog = Program(fork, layout, cfg.patches)
    an = Analysis(prog, cfg.switch_helpers, cfg.extra_entries)
    funcs = an.run([s.base for s in prog.defs.values()])
    return prog, an, funcs


def generate(game, fork, rsrc_path, out_dir, layout):
    prog, an, funcs = load(fork, layout, game.m68k)
    w = Writer(out_dir)

    protos = ["#pragma once", "#include <stdint.h>"]
    protos += [f"void {fname(a)}(void);" for a in sorted(funcs)]
    w.write("gen.h", "\n".join(protos) + "\n")

    by_seg = {}
    for a, f in funcs.items():
        seg = prog.segment_at(a)
        key = id(seg)
        if key not in by_seg:
            by_seg[key] = (seg, [])
        by_seg[key][1].append(f)
    for seg, fl in sorted(by_seg.values(), key=lambda p: p[0].base):
        body = [PRELUDE]
        for f in sorted(fl, key=lambda f: f.entry):
            body.append(emit_function(an, f, funcs))
            body.append("")
        name = (_def_stem(seg.def_type, seg.def_id) + ".c" if seg.def_type is not None
                else f"seg_{seg.num:02d}.c")
        w.write(name, "\n".join(body))

    blobs = [(f"seg{num}", s.base, bytes(s.data)) for num, s in sorted(prog.segments.items())]
    blobs += [(_def_stem(typ, did).replace("_", "", 1), s.base, bytes(s.data))
              for (typ, did), s in sorted(prog.defs.items())]
    if prog.a5_image is not None:
        blobs.append(("a5world", layout.A5 - prog.below_a5, prog.a5_image))
    else:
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
    img.append("const MdefEntry rt_mdefs[] = {")
    for mid, s in sorted(prog.mdefs.items()):
        img.append(f"    {{ {mid}, 0x{s.base:08X}u }},")
    if not prog.mdefs:
        img.append("    { 0, 0 },")
    img.append("};")
    img.append(f"const int rt_mdef_count = {len(prog.mdefs)};")
    img.append("const DefEntry rt_defs[] = {")
    for (typ, did), s in sorted(prog.defs.items()):
        img.append(f"    {{ 0x{int.from_bytes(typ, 'big'):08X}u, {did}, 0x{s.base:08X}u }},")
    if not prog.defs:
        img.append("    { 0, 0, 0 },")
    img.append("};")
    img.append(f"const int rt_def_count = {len(prog.defs)};")
    w.write("image.c", "\n".join(img) + "\n")

    write_common(w, game, layout, blobs, rsrc_path)
    w.finish()
    return prog, an, funcs
