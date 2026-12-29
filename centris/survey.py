"""Which Toolbox calls does a program use, and which of them does the runtime not implement yet?

This is the first thing to run on a new game: it needs no compiler, only the game's files.

- 68k programs call the Toolbox through A-line traps (opcodes 0xA000-0xAFFF); some traps are
  dispatchers that take a routine selector, which is reported when it can be read off the code.
- PowerPC programs import named functions from shared libraries (InterfaceLib, MathLib).
"""
import os
import re

from . import build as build_mod
from . import extract, traps
from .layout import Layout
from .m68k.decode import s32
from .traps import trap_name

RUNTIME = build_mod.RUNTIME

STACK_SELECTOR = {0xA9E7, 0xA9EA, 0xA9EB, 0xA9EE, 0xA9ED, 0xA82E, 0xA8B5}
D0_SELECTOR = {0xAB1D, 0xAA52, 0xA060, 0xA260, 0xA8B5, 0xA0DD, 0xAAA2, 0xAAAA, 0xAAA3, 0xA831}
HFS_TRAP_NUMBERS = {0x00, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x10, 0x14, 0x15, 0x41, 0x42, 0x60}


def selector_name(trap, sel):
    """Routine name for a dispatcher selector, or None when it has no known name."""
    if trap is None:
        return None
    return traps.selector_name(trap, sel)


def format_selector(trap, sel):
    if sel is None:
        return "?"
    name = selector_name(trap, sel)
    return f"{sel:X}({name})" if name else hex(sel)


def _selector(f, addrs, i, trap):
    for back in range(1, 6):
        if i - back < 0:
            break
        p = f.insns[addrs[i - back]]
        if trap in STACK_SELECTOR and p.op == "move" and p.sz in (2, 4) and p.src.mode == "imm" \
                and p.dst.mode == "pd" and p.dst.reg == 7:
            return p.src.imm if p.sz == 2 else p.src.imm & 0xFFFFFFFF
        if trap in D0_SELECTOR and p.op in ("moveq", "move") and p.dst.mode == "dn" and p.dst.reg == 0 \
                and p.src.mode == "imm":
            return p.src.imm & 0xFFFFFFFF
    return None


def trap_uses(funcs):
    """{trap: set(selectors)} for 68k functions; None in a set marks an unresolved selector."""
    uses = {}
    for f in funcs.values():
        addrs = sorted(f.insns)
        for i, a in enumerate(addrs):
            ins = f.insns[a]
            if ins.op != "aline":
                continue
            sels = uses.setdefault(ins.extra, set())
            if ins.extra in STACK_SELECTOR or ins.extra in D0_SELECTOR:
                sels.add(_selector(f, addrs, i, ins.extra))
    return uses


def _sources(game):
    paths = [os.path.join(RUNTIME, f) for f in sorted(os.listdir(RUNTIME)) if f.endswith((".c", ".inc"))]
    return paths + [game.path(h) for h in game.hooks if os.path.exists(game.path(h))]


def implemented_traps(game):
    """Traps registered by the runtime or the game's hooks, read from the C sources.

    The dispatcher is keyed like the Mac's: Toolbox traps by their low 10 bits, OS traps by
    their low 8 bits (the bits above are flags), so traps are normalised the same way."""
    found = set()
    for path in _sources(game):
        with open(path, encoding="utf-8") as f:
            for m in re.finditer(r"\b(?:TB|trap_register)\(\s*0x([0-9A-Fa-f]{4})\s*,", f.read()):
                found.add(normalise(int(m.group(1), 16)))
    return found


def normalise(op):
    if op & 0x0800:
        return 0xA800 | (op & 0x3FF)
    if (op & 0x0200) and (op & 0xFF) in HFS_TRAP_NUMBERS:
        return 0xA200 | (op & 0xFF)
    return 0xA000 | (op & 0xFF)


def implemented_imports(game):
    """PowerPC imports bound by the runtime or the game's hooks."""
    found = set()
    for path in _sources(game):
        with open(path, encoding="utf-8") as f:
            text = f.read()
        found.update(re.findall(r"^IMPORT_(?:BRIDGE|BRIDGE_AS|SELECTOR|PARAM_BLOCK|NATIVE)\(\s*(\w+)", text, re.M))
        for name in re.findall(r"^IMPORT_PARAM_BLOCK_PAIR\(\s*(\w+)", text, re.M):
            found.update((f"{name}Sync", f"{name}Async"))
        found.update(re.findall(r"\bppc_import_(?:register|bridge)\(\s*\"(\w+)\"", text))
    return found


HANDLER = re.compile(r"^void (t_\w+)\(uint32_t op\)\s*\{(.*?)(?:^\}|\}[ \t]*$)", re.M | re.S)
IDLE_STATEMENT = re.compile(r"(?:\(void\)\s*)?(?:op|pop_\w+\(\)|POP\d+\(\)|ret_\w+\(\s*-?\w*\d\w*\s*\)|return)?")


def do_nothing_traps(text):
    """Traps in C source whose handler has no effect beyond consuming its arguments.

    Such a trap counts as implemented, yet a program that relies on it misbehaves silently."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    idle = {name for name, body in HANDLER.findall(text)
            if all(IDLE_STATEMENT.fullmatch(s.strip()) for s in body.split(";"))}
    return {normalise(int(op, 16)) for op, name in re.findall(r"\bTB\(\s*0x([0-9A-Fa-f]{4})\s*,\s*(t_\w+)\s*\)", text)
            if name in idle}


def do_nothing_handlers(game):
    found = set()
    for path in _sources(game):
        with open(path, encoding="utf-8") as f:
            found |= do_nothing_traps(f.read())
    return found


def unresolved_jumps(funcs):
    """PC-indexed jumps the 68k analysis found no table for, as sorted (function, jump, table) tuples.

    Their targets are not recompiled, so the program stops when it takes one."""
    out = []
    for entry, f in funcs.items():
        for addr, ins in f.insns.items():
            if ins.op != "jmp" or ins.dst.mode != "pci" or addr in f.jump_tables:
                continue
            if not any(t in f.branch_targets for t in _constant_targets(f, addr, ins)):
                out.append((entry, addr, ins.dst.addr))
    return sorted(out)


def _constant_targets(f, addr, ins):
    """The target of moveq #n,Dx ; jmp table(pc,Dx), which the analysis follows without a table."""
    prev = f.insns.get(addr - 2)
    if prev is not None and prev.op == "moveq" and prev.dst.mode == "dn" and ins.dst.xreg == f"d{prev.dst.reg}":
        yield ins.dst.addr + s32(prev.src.imm) * ins.dst.xscale


def analyse_details(game, source=None):
    """Returns (cpu, used, missing, functions). The functions value is None for PowerPC."""
    rsrc_path, data_path = extract.ensure_inputs(game, source)
    cpu = build_mod.detect_cpu(game, data_path)
    layout = Layout()
    if cpu == "ppc":
        from .ppc.gen import load_program
        with open(data_path, "rb") as f, open(rsrc_path, "rb") as fork:
            an, fragments = load_program(f.read(), fork.read(), layout, game.ppc)
        used, required = {}, set()
        for symbol in [s for a in (an, *(f.analysis for f in fragments)) for s in a.pef.symbols]:
            libraries = used.setdefault(symbol["name"], [])
            if symbol["library"] not in libraries:
                libraries.append(symbol["library"])
            if not symbol["weak"]:
                required.add(symbol["name"])
        used = {name: ", ".join(libraries) for name, libraries in used.items()}
        return cpu, used, sorted(required - implemented_imports(game)), None
    from .m68k.gen import load
    with open(rsrc_path, "rb") as f:
        _, _, funcs = load(f.read(), layout, game.m68k)
    used = trap_uses(funcs)
    have = implemented_traps(game)
    return cpu, used, sorted(t for t in used if normalise(t) not in have), funcs


def analyse(game, source=None):
    """Returns (cpu, used, missing): for 68k, used is {trap: selectors} and missing a sorted list
    of traps; for PowerPC, used is {import name: library} and missing a sorted list of names."""
    cpu, used, missing, _ = analyse_details(game, source)
    return cpu, used, missing


def analysis_errors(funcs):
    """Static 68k analysis failures as sorted (function entry, address, message) tuples."""
    out = []
    for entry, f in funcs.items():
        for addr, message in f.errors.items():
            out.append((entry, addr, message))
    return sorted(out)


def report(game, source=None, show_all=False):
    cpu, used, missing, funcs = analyse_details(game, source)
    if cpu == "ppc":
        print(f"{game.name}: PowerPC, {len(used)} imported functions, {len(missing)} not implemented")
        absent = used.keys() - implemented_imports(game)
        for name in sorted(used, key=str.lower):
            if show_all or name in absent:
                state = "MISSING" if name in missing else "weak   " if name in absent else "ok     "
                print(f"  {state} {name:28s} {used[name]}")
    else:
        print(f"{game.name}: 68k, {len(used)} traps used, {len(missing)} not implemented")
        for trap in sorted(used):
            if show_all or trap in missing:
                sels = " ".join(format_selector(trap, x) for x in sorted(used[trap], key=lambda v: -1 if v is None else v))
                print(f"  {'MISSING' if trap in missing else 'ok     '} {trap:04X} {trap_name(trap):24s} {sels}")
    errors = analysis_errors(funcs) if funcs is not None else []
    if errors:
        print(f"\n{len(errors)} 68k analysis errors; generated code would stop if execution reaches them:")
        for entry, addr, message in errors[:10]:
            print(f"  {addr:06X} (function {entry:06X}): {message}")
        if len(errors) > 10:
            print(f"  ... {len(errors) - 10} more")
    jumps = unresolved_jumps(funcs) if funcs is not None else []
    if jumps:
        plural = "s" if len(jumps) > 1 else ""
        print(f"\n{len(jumps)} computed jump{plural} the 68k analysis cannot follow; the game stops if it takes one:")
        for entry, addr, table in jumps[:10]:
            print(f"  {addr:06X} (function {entry:06X}): table at {table:06X}")
        if len(jumps) > 10:
            print(f"  ... {len(jumps) - 10} more")
    if cpu != "ppc":
        idle = do_nothing_handlers(game)
        quiet = [t for t in sorted(used) if normalise(t) in idle]
        if quiet:
            print("\nImplemented as calls that do nothing; check these first when something is missing on screen:")
            for trap in quiet:
                print(f"  {trap:04X} {trap_name(trap)}")
    if missing:
        print("\nImplement the missing calls in runtime/ (or in the game's hooks) before the game can run that code.")
    return 1 if missing or errors else 0
