"""68k back end: resource fork -> generated C sources."""
from ..gen import Writer, c_string, write_common
from .analyze import Analysis
from .emit import emit_function, fname
from .program import Program

PRELUDE = '#include "cpu.h"\n#include "gen.h"\n\n'


def _def_stem(typ, did):
    if did < 0:
        return f"{typ.decode('ascii').lower()}_neg{abs(did):04d}"
    return f"{typ.decode('ascii').lower()}_{did:04d}"


def load(fork, layout, cfg):
    prog = Program(fork, layout, cfg.patches, cfg.modules)
    an = Analysis(prog, cfg.switch_helpers, cfg.extra_entries)
    # A definition resource of zeros is a placeholder: the program writes a jump into it when it runs.
    funcs = an.run([s.base for s in prog.defs.values() if any(s.data)] + [e for m in prog.modules for e in m.entries])
    return prog, an, funcs


def code_ranges(functions):
    """Merged [start, end) address ranges of the instructions of these functions."""
    out = []
    for a, end in sorted({(a, a + ins.length) for f in functions for a, ins in f.insns.items()}):
        if out and a <= out[-1][1]:
            out[-1][1] = max(out[-1][1], end)
        else:
            out.append([a, end])
    return out


def _module_tables(prog, funcs):
    """C tables that let the runtime recognise a loaded module by its instructions."""
    img, rows = [], []
    for m in prog.modules:
        own = sorted(a for a in funcs if m.base <= a < m.end)
        img.append(f"static const FuncEntry module{m.index}_functions[] = {{")
        img += [f"    {{ 0x{a - m.base:X}u, {fname(a)} }}," for a in own]
        img.append("};")
        img.append(f"static const uint8_t module{m.index}_code[] = {{")
        ranges = code_ranges(funcs[a] for a in own)
        code = b"".join(bytes(m.data[a - m.base:end - m.base]) for a, end in ranges)
        img += ["    " + ", ".join(str(b) for b in code[i:i + 24]) + "," for i in range(0, len(code), 24)]
        img.append("};")
        img.append(f"static const CodeRange module{m.index}_ranges[] = {{")
        img += [f"    {{ 0x{a - m.base:X}u, {end - a}u }}," for a, end in ranges]
        img.append("};")
        rows.append(f"    {{ {c_string(m.name)}, {len(m.data)}u, module{m.index}_functions, {len(own)}, "
                    f"module{m.index}_ranges, {len(ranges)}, module{m.index}_code }},")
    img.append("const CodeModule rt_modules[] = {")
    img += rows or ["    { NULL, 0, NULL, 0, NULL, 0, NULL },"]
    img.append("};")
    img.append(f"const int rt_module_count = {len(prog.modules)};")
    return img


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
        name = (f"module_{seg.index:02d}.c" if seg.module else _def_stem(seg.def_type, seg.def_id) + ".c" if seg.def_type is not None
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
    img += _module_tables(prog, funcs)
    linked = [a for a in sorted(funcs) if not prog.segment_at(a).module]
    img.append("const FuncEntry rt_functions[] = {")
    for a in linked:
        img.append(f"    {{ 0x{a:X}u, {fname(a)} }},")
    img.append("};")
    img.append(f"const int rt_function_count = {len(linked)};")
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
