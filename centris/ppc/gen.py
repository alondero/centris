"""PowerPC back end: PEF container -> generated C sources."""
from ..formats.pef import PEF
from ..gen import Writer, c_string, write_common
from .analyze import Analysis
from .emit import emit_function, fname

PRELUDE = '#include "runtime.h"\n#include "gen.h"\n\n'
CHUNKS = 16
GAPS_SHOWN = 8


def load(pef_bytes, layout, cfg):
    return Analysis(PEF(pef_bytes), layout, cfg.patches)


def gap_report(an):
    """One line on the parts of the code section that were not recompiled."""
    base = an.layout.CODE_BASE
    shown = [f"{base + start:06X}-{base + end:06X}" for start, end in an.gaps[:GAPS_SHOWN]]
    if len(an.gaps) > GAPS_SHOWN:
        shown.append("...")
    size = sum(end - start for start, end in an.gaps)
    return f"left out {len(an.gaps)} ranges ({size} bytes) that are no code the program can reach, at {', '.join(shown)}"


def generate(game, pef_bytes, rsrc_path, out_dir, layout):
    an = load(pef_bytes, layout, game.ppc)
    if an.gaps:
        print(gap_report(an))
    w = Writer(out_dir)

    protos = ["#pragma once"] + [f"void {fname(an, f['entry'])}(void);" for f in an.functions]
    w.write("gen.h", "\n".join(protos) + "\n")

    chunks = [[] for _ in range(CHUNKS)]
    sizes = [0] * CHUNKS
    for func in an.functions:
        k = sizes.index(min(sizes))
        chunks[k].append(func)
        sizes[k] += len(func["insns"])
    for i, funcs in enumerate(chunks):
        if funcs:
            w.write(f"code_{i:02d}.c", PRELUDE + "\n\n".join(emit_function(an, f) for f in funcs) + "\n")

    base = layout.CODE_BASE
    img = ['#include "runtime.h"', '#include "gen.h"', ""]
    img.append(f"const uint32_t rt_entry_point = 0x{base + an.main_code:08X}u;")
    img.append(f"const uint32_t rt_toc_base = 0x{an.toc:08X}u;")
    img.append("const FuncEntry rt_functions[] = {")
    img += [f"    {{ 0x{base + f['entry']:08X}u, {fname(an, f['entry'])} }}," for f in an.functions]
    img.append("};")
    img.append(f"const int rt_function_count = {len(an.functions)};")
    img.append("const char *const rt_import_names[] = {")
    img += [f"    {c_string(name)}," for name in an.import_names]
    img.append("};")
    img.append(f"const int rt_import_count = {len(an.import_names)};")
    if an.weak_import_slots:
        img.append("static const WeakImportSlot weak_import_slots[] = {")
        img += [f"    {{ {index}, 0x{slot:08X}u }}," for index, slot in an.weak_import_slots]
        img.append("};")
    init, term = (0 if at is None else layout.DATA_BASE + at for at in (an.pef.init_vector, an.pef.term_vector))
    img += [
        "const CodeFragment rt_fragment = {",
        f"    .init_vector = 0x{init:08X}u,",
        f"    .term_vector = 0x{term:08X}u,",
        f"    .weak_slots = {'weak_import_slots' if an.weak_import_slots else 'NULL'},",
        f"    .weak_slot_count = {len(an.weak_import_slots)},",
        "};",
    ]
    img.append("const MdefEntry rt_mdefs[] = {{ 0, 0 }};")
    img.append("const int rt_mdef_count = 0;")
    w.write("image.c", "\n".join(img) + "\n")

    blobs = [("code", layout.CODE_BASE, an.code), ("data", layout.DATA_BASE, an.data)]
    write_common(w, game, layout, blobs, rsrc_path)
    w.finish()
    return an
