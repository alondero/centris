"""Command line: python -m centris <command> ..."""
import argparse
import sys
import time

from . import android, android_import, config, extract, import_original, package, runtime_check
from . import build as build_mod
from . import render as render_mod
from .formats import archive


def cmd_build(a):
    game = config.load(a.game)
    build_mod.build(game, clean=a.clean, source=a.source, backend=a.backend)
    return 0


def cmd_package(a):
    print(package.package(config.load(a.game), a.version, a.source))
    return 0


def cmd_android(a):
    apk = android.build_app(config.load(a.game), a.source, a.clean, a.abi, a.debug)
    print(f"built {apk}\nnext: adb install -r {apk}")
    return 0


def cmd_import_original(a):
    import_original.import_original(a.folder, a.source)
    return 0


def cmd_check_runtime(_):
    jobs = runtime_check.check()
    print(f"runtime check passed ({jobs} compile jobs)")
    return 0


def cmd_inspect(a):
    """Show what is inside an archive, so you know what to put in [source]."""
    files = archive.unpack(a.source)
    print(f"{len(files)} files in {a.source}\n")
    print(f"{'type':4} {'crea':4} {'data':>9} {'rsrc':>9}  {'':5} path")
    for f in sorted(files, key=lambda f: f.path.lower()):
        kind = {"m68k": "68k", "ppc": "PPC"}.get(f.kind, "")
        print(f"{f.type.decode('mac_roman', 'replace'):4} {f.creator.decode('mac_roman', 'replace'):4} "
              f"{len(f.data):9} {len(f.rsrc):9}  {kind:5} {f.path}")
    apps = [f for f in files if f.kind]
    print()
    if apps:
        print("Recompilable applications (use as [source] app):")
        for f in apps:
            print(f"  {f.path}   ({'PowerPC PEF' if f.kind == 'ppc' else '68k CODE resources'})")
    else:
        print("No 68k or PowerPC application found.")
    return 0


def cmd_render(a):
    started = time.time()
    results, ok = render_mod.render(a.projects, update=a.update, only=a.only, build=not a.no_build,
                                    source=a.source, platform=a.platform, skip_missing=a.skip_missing)
    passed = sum(r.status == "pass" for r in results)
    updated = sum(r.status == "update" for r in results)
    skipped = sum(r.status == "skip" for r in results)
    failed = sum(r.status == "fail" for r in results)
    shots = sum(len(r.shots) for r in results)
    parts = [f"{passed} project(s) passed"]
    if updated:
        parts.append(f"{updated} project(s) updated")
    if skipped:
        parts.append(f"{skipped} project(s) skipped")
    if failed:
        parts.append(f"{failed} project(s) failed")
    print(f"{len(results)} project(s), {shots} screenshot(s): " + ", ".join(parts) + f" in {time.time() - started:.1f}s")
    return 0 if ok else 1


def cmd_survey(a):
    from . import survey
    game = config.load(a.game)
    return survey.report(game, a.source, show_all=a.all)


def cmd_new(a):
    from . import scaffold
    path = scaffold.create(a.dir, a.name, a.source, a.app)
    print(f"created {path}\nnext: python -m centris survey {a.dir}   then   python -m centris build {a.dir}")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(prog="centris", description="Static recompiler for classic Macintosh programs")
    sub = ap.add_subparsers(dest="cmd", required=True)

    b = sub.add_parser("build", help="extract, recompile and link a game")
    b.add_argument("game", help="folder containing game.toml")
    b.add_argument("--clean", action="store_true", help="re-extract and rebuild everything")
    b.add_argument("--source", help="your copy of the original game (overrides [source] archive)")
    b.add_argument("--backend", choices=("auto", "win32", "sdl2"), help="window backend (overrides [runtime] backend)")
    b.set_defaults(fn=cmd_build)

    p = sub.add_parser("package", help="pack a build that leaves the original game out, for others to complete with their copy")
    p.add_argument("game", help="folder containing game.toml")
    p.add_argument("version", help="version for the archive's name, such as v1.0.0")
    p.add_argument("--source", help="your copy of the original game")
    p.set_defaults(fn=cmd_package)

    d = sub.add_parser("android", help="build an Android app, which asks for the player's copy of the original")
    d.add_argument("game", help="folder containing game.toml")
    d.add_argument("--clean", action="store_true", help="re-extract and rebuild everything")
    d.add_argument("--source", help="your copy of the original game (overrides [source] archive)")
    d.add_argument("--abi", action="append", choices=sorted(android.ABIS),
                   help="processor to build for (repeatable; default arm64-v8a, use x86_64 for emulators)")
    d.add_argument("--debug", action="store_true", help="let adb inspect the app and start it with runtime options")
    d.set_defaults(fn=cmd_android)

    o = sub.add_parser("import-original", help="complete an unpacked package with your copy of the original game")
    o.add_argument("folder", help="the unpacked package")
    o.add_argument("source", nargs="?", help="your copy of the original game")
    o.set_defaults(fn=cmd_import_original)

    c = sub.add_parser("check-runtime", help="compile the runtime without a game")
    c.set_defaults(fn=cmd_check_runtime)

    i = sub.add_parser("inspect", help="list the files inside an archive or disk image")
    i.add_argument("source")
    i.set_defaults(fn=cmd_inspect)

    s = sub.add_parser("survey", help="list the Toolbox calls a game uses and which the runtime lacks")
    s.add_argument("game", help="folder containing game.toml")
    s.add_argument("--source", help="your copy of the original game")
    s.add_argument("--all", action="store_true", help="list implemented calls too")
    s.set_defaults(fn=cmd_survey)

    n = sub.add_parser("new", help="create a game project folder with a starter game.toml")
    n.add_argument("dir")
    n.add_argument("--name", required=True, help="the game's display name")
    n.add_argument("--source", help="your copy of the original game")
    n.add_argument("--app", help="the application inside the source, if there are several")
    n.set_defaults(fn=cmd_new)

    r = sub.add_parser("render", help="run golden-screenshot regression scenes for one or more projects")
    r.add_argument("projects", nargs="+", help="project folder(s) containing game.toml and tests/render/*.txt")
    r.add_argument("--update", action="store_true", help="write produced screenshots as the new goldens")
    r.add_argument("--platform", action="store_true",
                   help="use <name>.<platform>.png goldens (with --update, write them)")
    r.add_argument("--only", action="append", metavar="SCENE", help="run only this scene (repeatable)")
    r.add_argument("--no-build", action="store_true", help="use the existing executable; do not rebuild")
    r.add_argument("--source", help="your copy of the original game (one project only)")
    r.add_argument("--skip-missing", action="store_true", help="skip projects whose original source is not available")
    r.set_defaults(fn=cmd_render)

    a = ap.parse_args(argv)
    try:
        return a.fn(a)
    except (config.ConfigError, extract.SourceError, build_mod.BuildError, package.PackageError, android.AndroidError,
            android_import.RecipeError,
            render_mod.RenderError, LookupError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
