"""PowerPC back end: PEF container -> generated C sources."""
import dataclasses
import re
import struct
from dataclasses import dataclass

from ..formats import rsrc
from ..formats.pef import CODE_SECTION, DATA_SECTION, PEF, REEXPORTED_IMPORT
from ..gen import Writer, c_string, write_common
from .analyze import Analysis
from .emit import emit_function, fname

PRELUDE = '#include "runtime.h"\n#include "gen.h"\n\n'
CHUNKS = 16
FRAGMENT_ALIGN = 16
NO_OFFSET = 0xFFFFFFFF
GAPS_SHOWN = 8


@dataclass
class MemoryFragment:
    """A container in a resource that the program loads itself.

    Its code has a fixed address. Its data has none, because each connection gets a copy: the analysis
    places it at 0, so every address in the data section is an offset until the runtime adds the copy's."""
    name: str
    analysis: Analysis
    exports: list


def load(pef_bytes, layout, cfg):
    pef = PEF(pef_bytes)
    layout.fit_code(layout.CODE_BASE + pef.code_section["total_size"], pef.data_section["total_size"])
    an = Analysis(pef, layout, cfg.patches)
    if an.main_code is None:
        raise ValueError("the program's main entry point is no transition vector into its code section")
    return an


def _aligned(address):
    return (address + FRAGMENT_ALIGN - 1) & ~(FRAGMENT_ALIGN - 1)


def load_fragments(fork, layout, cfg, first_free, first_import):
    """The containers that [[ppc.fragment]] names, with their code placed from first_free on."""
    out = []
    resources = rsrc.parse(fork) if cfg.fragments else []
    for spec in cfg.fragments:
        found = [(rid, res.data) for rid, res in sorted(rsrc.by_type(resources, spec.resource.encode("mac_roman")).items())
                 if spec.ids is None or rid in spec.ids]
        if not found:
            raise ValueError(f"[[ppc.fragment]]: the application has no matching '{spec.resource}' resource")
        for rid, data in found:
            name = f"{spec.resource} {rid}"
            base = _aligned(first_free)
            try:
                pef = PEF(data)
                exports = pef.exports()
                an = Analysis(pef, dataclasses.replace(layout, CODE_BASE=base, DATA_BASE=0), (), first_import, exports)
            except (ValueError, IndexError, struct.error) as e:
                raise ValueError(f"[[ppc.fragment]] {name}: {e}") from e
            first_free = base + len(an.code)
            first_import += len(an.import_names)
            out.append(MemoryFragment(name, an, exports))
    layout.fit_code(first_free)
    return out


def load_program(pef_bytes, fork, layout, cfg):
    """The analysis of the program and the fragments it loads from its resources."""
    an = load(pef_bytes, layout, cfg)
    return an, load_fragments(fork, layout, cfg, layout.DATA_BASE + len(an.data), len(an.import_names))


def _function_entries(an):
    return [f"    {{ 0x{an.layout.CODE_BASE + f['entry']:08X}u, {fname(an, f['entry'])} }}," for f in an.functions]


def _weak_slots(symbol, an):
    if not an.weak_import_slots:
        return []
    return [f"static const WeakImportSlot {symbol}[] = {{",
            *(f"    {{ {index}, 0x{slot:08X}u }}," for index, slot in an.weak_import_slots), "};"]


def _c_bytes(name):
    """A C string of the name's Mac characters, whichever they are."""
    return '"' + re.sub(r"[^0-9A-Za-z_]", lambda m: f"\\{ord(m[0]):03o}", name) + '"'


def _export_rows(fragment):
    an = fragment.analysis
    for e in fragment.exports:
        value = e.value
        if e.section == CODE_SECTION:
            value += an.layout.CODE_BASE
        elif e.section == REEXPORTED_IMPORT:
            value = an.layout.IMP_BASE + (an.first_import + e.value) * 8
        in_data = "true" if e.section == DATA_SECTION else "false"
        yield f"    {{ {_c_bytes(e.name)}, 0x{value & 0xFFFFFFFF:08X}u, {in_data}, {e.symbol_class} }},"


def _fragment_tables(fragments):
    """C tables that let the runtime recognise and load the fragments, and the bytes they refer to."""
    img, rows, tables = [], [], []
    for i, fragment in enumerate(fragments):
        an, prefix = fragment.analysis, f"fragment{i}"
        pef = an.pef
        tables += [(f"rt_{prefix}_container", pef.container), (f"rt_{prefix}_data", an.data)]
        img += [f"extern const uint8_t rt_{prefix}_container[], rt_{prefix}_data[];"]
        img += [f"static const uint32_t {prefix}_pointers[] = {{",
                *(f"    0x{at:X}u," for at in sorted(an.data_reloc_offsets)), "};"]
        img += _weak_slots(f"{prefix}_weak_slots", an)
        if fragment.exports:
            img += [f"static const FragmentExport {prefix}_exports[] = {{", *_export_rows(fragment), "};"]
        main, init, term = (NO_OFFSET if at is None else at for at in (pef.main_vector, pef.init_vector, pef.term_vector))
        rows += [
            "    {",
            f"        .name = {c_string(fragment.name)},",
            f"        .container = rt_{prefix}_container,",
            f"        .container_size = {len(pef.container)}u,",
            f"        .data = rt_{prefix}_data,",
            f"        .data_size = {len(an.data)}u,",
            f"        .pointers = {prefix}_pointers,",
            f"        .pointer_count = {len(an.data_reloc_offsets)},",
            f"        .main_offset = 0x{main:X}u,",
            f"        .init_offset = 0x{init:X}u,",
            f"        .term_offset = 0x{term:X}u,",
            f"        .weak_slots = {prefix + '_weak_slots' if an.weak_import_slots else 'NULL'},",
            f"        .weak_slot_count = {len(an.weak_import_slots)},",
            f"        .exports = {prefix + '_exports' if fragment.exports else 'NULL'},",
            f"        .export_count = {len(fragment.exports)},",
            "    },",
        ]
    if fragments:
        img += ["static const MemoryFragment memory_fragments[] = {", *rows, "};"]
    return img, tables


def gap_report(an):
    """One line on the parts of the code section that were not recompiled."""
    base = an.layout.CODE_BASE
    shown = [f"{base + start:06X}-{base + end:06X}" for start, end in an.gaps[:GAPS_SHOWN]]
    if len(an.gaps) > GAPS_SHOWN:
        shown.append("...")
    size = sum(end - start for start, end in an.gaps)
    return f"left out {len(an.gaps)} ranges ({size} bytes) that are no code the program can reach, at {', '.join(shown)}"


def generate(game, pef_bytes, rsrc_path, out_dir, layout):
    with open(rsrc_path, "rb") as f:
        an, fragments = load_program(pef_bytes, f.read(), layout, game.ppc)
    analyses = [an, *(f.analysis for f in fragments)]
    for of, part in ((game.name, an), *((f.name, f.analysis) for f in fragments)):
        if part.gaps:
            print(f"{of}: {gap_report(part)}")
    w = Writer(out_dir)

    protos = ["#pragma once"] + [f"void {fname(a, f['entry'])}(void);" for a in analyses for f in a.functions]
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
    for i, fragment in enumerate(fragments):
        a = fragment.analysis
        w.write(f"fragment_{i:02d}.c", PRELUDE + "\n\n".join(emit_function(a, f) for f in a.functions) + "\n")

    import_names = [name for a in analyses for name in a.import_names]
    functions = [row for a in analyses for row in _function_entries(a)]
    img = ['#include "runtime.h"', '#include "gen.h"', ""]
    img.append(f"const uint32_t rt_entry_point = 0x{layout.CODE_BASE + an.main_code:08X}u;")
    img.append(f"const uint32_t rt_toc_base = 0x{an.toc:08X}u;")
    img.append("const FuncEntry rt_functions[] = {")
    img += functions
    img.append("};")
    img.append(f"const int rt_function_count = {len(functions)};")
    img.append("const char *const rt_import_names[] = {")
    img += [f"    {c_string(name)}," for name in import_names]
    img.append("};")
    img.append(f"const int rt_import_count = {len(import_names)};")
    img += _weak_slots("weak_import_slots", an)
    fragment_tables, tables = _fragment_tables(fragments)
    img += fragment_tables
    init, term = (0 if at is None else layout.DATA_BASE + at for at in (an.pef.init_vector, an.pef.term_vector))
    img += [
        "const CodeFragment rt_fragment = {",
        f"    .init_vector = 0x{init:08X}u,",
        f"    .term_vector = 0x{term:08X}u,",
        f"    .weak_slots = {'weak_import_slots' if an.weak_import_slots else 'NULL'},",
        f"    .weak_slot_count = {len(an.weak_import_slots)},",
        f"    .memory_fragments = {'memory_fragments' if fragments else 'NULL'},",
        f"    .memory_fragment_count = {len(fragments)},",
        "};",
    ]
    img.append("const MdefEntry rt_mdefs[] = {{ 0, 0 }};")
    img.append("const int rt_mdef_count = 0;")
    w.write("image.c", "\n".join(img) + "\n")

    blobs = [("code", layout.CODE_BASE, an.code), ("data", layout.DATA_BASE, an.data)]
    blobs += [(f"fragment{i}_code", f.analysis.layout.CODE_BASE, f.analysis.code) for i, f in enumerate(fragments)]
    write_common(w, game, layout, blobs, rsrc_path, tables)
    w.finish()
    return an
