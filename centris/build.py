"""Build a game project: extract -> recompile to C -> compile with the Toolbox runtime -> link.

    python -m centris build path/to/game
"""
import concurrent.futures
import dataclasses
import os
import re
import shutil
import subprocess

from . import extract
from .layout import Layout

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHECKOUT_RUNTIME = os.path.join(ROOT, "runtime")
PACKAGE_RUNTIME = os.path.join(os.path.dirname(os.path.abspath(__file__)), "runtime")
RUNTIME = CHECKOUT_RUNTIME if os.path.exists(os.path.join(CHECKOUT_RUNTIME, "runtime.h")) else PACKAGE_RUNTIME
WINDOWS = os.name == "nt"

COMMON = ["-std=gnu11", "-O3", "-g", "-fno-strict-aliasing"]
RUNTIME_FLAGS = ["-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
                 "-Wno-sign-compare", "-Wno-format-truncation", "-Werror"]
GEN_FLAGS = ["-w"]
STAGE_HOST = "-DRT_STAGE_HOST=1"
LIBS = ["-lgdi32", "-lcomdlg32", "-lwinmm", "-luser32", "-Wl,--stack,67108864"]


class BuildError(Exception):
    pass


@dataclasses.dataclass(frozen=True)
class CrossTarget:
    """A system other than this one: how to compile for it and what to link. The result is a shared library."""
    name: str
    compiler: list
    cflags: list
    sdl: dict
    freetype: dict
    link: list


def find_gcc():
    if WINDOWS:
        for cand in (os.environ.get("CC"), shutil.which("gcc"), r"C:\ProgramData\mingw64\mingw64\bin\gcc.exe"):
            if cand and os.path.exists(cand):
                return cand
        raise BuildError("gcc (MinGW-w64) not found: set CC or add it to PATH")
    for cand in (os.environ.get("CC"), shutil.which("gcc"), shutil.which("cc"), shutil.which("clang")):
        if not cand:
            continue
        if os.path.exists(cand):
            return cand
        found = shutil.which(cand)
        if found:
            return found
    raise BuildError("C compiler not found: set CC or install gcc or clang")


def _pkg_config(package, option):
    if not shutil.which("pkg-config"):
        return None
    r = subprocess.run(["pkg-config", option, package], capture_output=True, text=True)
    if r.returncode != 0:
        return None
    return r.stdout.split()


def _split_cflags(tokens):
    includes, cflags = [], []
    for token in tokens or []:
        if token.startswith("-I") and len(token) > 2:
            includes.append(token[2:])
        else:
            cflags.append(token)
    include = includes[0] if includes else ""
    if len(includes) > 1:
        cflags = ["-I" + p for p in includes[1:]] + cflags
    return include, cflags


def find_sdl2():
    if not WINDOWS:
        cflags = _pkg_config("sdl2", "--cflags")
        libs = _pkg_config("sdl2", "--libs")
        if cflags is not None and libs is not None:
            include, extra = _split_cflags(cflags)
            if include:
                return {"include": include, "cflags": extra, "libs": libs or ["-lSDL2"], "lib": "", "dll": ""}
        for inc in ("/usr/include/SDL2", "/usr/local/include/SDL2"):
            if os.path.exists(os.path.join(inc, "SDL.h")):
                return {"include": inc, "cflags": [], "libs": ["-lSDL2"], "lib": "", "dll": ""}
        raise BuildError("SDL2 not found: install libsdl2-dev and pkg-config")
    candidates = [os.environ["SDL2_DIR"]] if os.environ.get("SDL2_DIR") else []
    candidates += [r"C:\msys64\mingw64", r"C:\ProgramData\mingw64\mingw64"]
    for root in candidates:
        inc = os.path.join(root, "include", "SDL2")
        lib = os.path.join(root, "lib")
        if os.path.exists(os.path.join(inc, "SDL.h")) and os.path.exists(os.path.join(lib, "libSDL2.dll.a")):
            return {"include": inc, "lib": lib, "dll": os.path.join(root, "bin", "SDL2.dll")}
    raise BuildError("SDL2 not found: install mingw-w64 SDL2 or set SDL2_DIR to its prefix "
                     "(or use the win32 backend)")


def find_freetype():
    if WINDOWS:
        return None
    cflags = _pkg_config("freetype2", "--cflags")
    libs = _pkg_config("freetype2", "--libs")
    if cflags is not None and libs is not None:
        include, extra = _split_cflags(cflags)
        if include:
            return {"include": include, "cflags": extra, "libs": libs or ["-lfreetype"]}
    for inc in ("/usr/include/freetype2", "/usr/local/include/freetype2"):
        if os.path.exists(os.path.join(inc, "ft2build.h")):
            return {"include": inc, "cflags": [], "libs": ["-lfreetype"]}
    raise BuildError("FreeType not found: install libfreetype-dev and pkg-config")


def resolve_backend(backend, stage="windows"):
    """Pick the window backend that can run here: win32 on Windows, SDL2 elsewhere and for the one-window stage."""
    if not WINDOWS or backend == "sdl2":
        return "sdl2"
    if stage != "desktop" or backend == "win32":
        return "win32"
    try:
        find_sdl2()
    except BuildError as e:
        print(f"the one-window stage is left out: {e}")
        return "win32"
    return "sdl2"


def detect_cpu(game, data_path):
    if game.cpu:
        return game.cpu
    if data_path:
        with open(data_path, "rb") as f:
            if f.read(8) == b"Joy!peff":
                return "ppc"
    return "m68k"


def generate(game, source=None, clean=False):
    """Extract and recompile; returns (cpu, result of the back end's generate)."""
    rsrc_path, data_path = extract.ensure_inputs(game, source, force=clean)
    cpu = detect_cpu(game, data_path)
    gen_dir = os.path.join(game.build_dir, "gen")
    layout = Layout()
    with open(rsrc_path, "rb") as f:
        fork = f.read()
    if cpu == "ppc":
        if not data_path:
            raise BuildError("cpu is ppc but the application has no PEF data fork")
        from .ppc.gen import generate as gen
        with open(data_path, "rb") as f:
            result = gen(game, f.read(), rsrc_path, gen_dir, layout)
    else:
        from .m68k.gen import generate as gen
        result = gen(game, fork, rsrc_path, gen_dir, layout)
    return cpu, result


def _newest(paths):
    return max((os.path.getmtime(p) for p in paths if os.path.exists(p)), default=0)


def _read_text(path):
    try:
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            return f.read()
    except OSError:
        return None


def _included_files(depfile):
    """The files a compiler dependency file (-MMD) names, or None when there is no such file."""
    text = _read_text(depfile)
    if text is None:
        return None
    text = re.sub(r"\\\r?\n", " ", text)
    _, _, names = text.partition(".o:")
    return [re.sub(r"\\([ #])", r"\1", n).replace("$$", "$") for n in re.findall(r"(?:\\[ #]|\S)+", names)]


def _up_to_date(src, obj, deps):
    """Whether obj is newer than its source, the files that source included last time and `deps`."""
    if not os.path.exists(obj):
        return False
    included = _included_files(obj[:-2] + ".d")
    if included is None or not all(os.path.exists(p) for p in included):
        return False
    return os.path.getmtime(obj) >= _newest([src] + included + deps)


def _compile(compiler, src, obj, flags, deps):
    """Compile one file unless it is up to date. The compiler records the headers it reads; `deps`
    names only what it cannot see, such as the binary files an assembler source embeds."""
    cmd = compiler + COMMON + flags + ["-MMD", "-MF", obj[:-2] + ".d", "-c", src, "-o", obj]
    cmd_file = obj[:-2] + ".cmd"
    if _read_text(cmd_file) == "\n".join(cmd) and _up_to_date(src, obj, deps):
        return None
    if os.path.exists(cmd_file):
        os.remove(cmd_file)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        return f"{os.path.basename(src)}:\n{r.stdout}{r.stderr}"
    with open(cmd_file, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write("\n".join(cmd))
    if r.stderr.strip():
        print(r.stderr.strip())
    return None


def build(game, clean=False, source=None, backend=None, exe=None, main_src=None, quiet=False, target=None):
    """Build the game's executable and return its path.

    main_src replaces the runtime's main.c (C unit tests link against the game this way) and
    makes a console program instead of a windowed one. target is a CrossTarget, or None for this system."""
    windows = WINDOWS and not target
    compiler = target.compiler if target else [find_gcc()]
    requested = backend or os.environ.get("CENTRIS_BACKEND") or game.backend
    if requested not in ("auto", "win32", "sdl2"):
        raise BuildError(f"unknown window backend: {requested!r}")
    backend = "sdl2" if target else resolve_backend(requested, game.stage)
    if target:
        sdl, freetype = target.sdl, target.freetype
    else:
        sdl = find_sdl2() if backend == "sdl2" else None
        freetype = find_freetype()
    gen_dir = os.path.join(game.build_dir, "gen")
    obj_dir = os.path.join(game.build_dir, "obj", target.name) if target else os.path.join(game.build_dir, "obj")
    if clean:
        for sub in (gen_dir, obj_dir):
            shutil.rmtree(sub, ignore_errors=True)
    os.makedirs(obj_dir, exist_ok=True)
    cpu, result = generate(game, source, clean)

    include = (target.cflags if target else []) + ["-I", RUNTIME, "-I", gen_dir, f"-DRT_CPU_PPC={1 if cpu == 'ppc' else 0}"]
    rt_flags = RUNTIME_FLAGS + include
    if not windows:
        rt_flags += ["-pthread"]
    if sdl:
        rt_flags += ["-I", sdl["include"]] + sdl.get("cflags", [])
    if windows and sdl and game.stage == "desktop":
        rt_flags += [STAGE_HOST]
    if freetype:
        rt_flags += ["-I", freetype["include"]] + freetype.get("cflags", [])
    blobs = [os.path.join(gen_dir, f) for f in os.listdir(gen_dir) if f.endswith(".bin")]
    blobs.append(os.path.join(game.build_dir, "app.rsrc"))
    tag = f"{cpu}_{backend}_"
    jobs = []
    for f in sorted(os.listdir(RUNTIME)):
        if not f.endswith(".c") or (main_src is not None and f == "main.c"):
            continue
        if windows:
            if f == ("plat_win32.c" if backend == "sdl2" else "plat_sdl.c"):
                continue
        elif f == "plat_win32.c":
            continue
        jobs.append((os.path.join(RUNTIME, f), os.path.join(obj_dir, "rt_" + tag + f[:-2] + ".o"), rt_flags, []))
    for f in sorted(os.listdir(gen_dir)):
        if f.endswith((".c", ".S")):
            flags = (rt_flags if f in ("game.c", "blobs.c", "image.c") else GEN_FLAGS + include)
            deps = blobs if f.endswith(".S") else []
            jobs.append((os.path.join(gen_dir, f), os.path.join(obj_dir, "gen_" + f.replace(".", "_") + ".o"), flags, deps))
    for hook in game.hooks:
        src = game.path(hook)
        if not os.path.exists(src):
            raise BuildError(f"[runtime] hooks: {src} not found")
        jobs.append((src, os.path.join(obj_dir, "hook_" + tag + os.path.splitext(os.path.basename(src))[0] + ".o"), rt_flags, []))
    if main_src:
        main_obj = "main_" + tag + os.path.splitext(os.path.basename(main_src))[0] + ".o"
        jobs.append((main_src, os.path.join(obj_dir, main_obj), rt_flags, []))

    errors = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for err in ex.map(lambda j: _compile(compiler, *j), jobs):
            if err:
                errors.append(err)
    if errors:
        raise BuildError("compile failed\n" + "\n".join(errors))

    exe = exe or game.exe_path
    gui = []
    if target:
        libs = ["-shared"] + sdl["libs"] + freetype["libs"] + target.link
    elif windows:
        libs = (["-L", sdl["lib"], "-lmingw32", "-lSDL2main", "-lSDL2"] if sdl else []) + LIBS
        gui = ["-mwindows"] if main_src is None else []
    else:
        libs = []
        if sdl:
            libs += sdl.get("libs") or ["-lSDL2"]
        if freetype:
            libs += freetype.get("libs") or ["-lfreetype"]
        libs += ["-pthread", "-lm"]
    strip = [] if game.embed_original else ["-s"]
    r = subprocess.run(compiler + ["-o", exe] + [j[1] for j in jobs] + libs + gui + strip, capture_output=True, text=True)
    if r.returncode != 0:
        raise BuildError("link failed\n" + r.stdout + r.stderr)
    if windows and sdl and os.path.exists(sdl.get("dll", "")):
        dest = os.path.join(os.path.dirname(os.path.abspath(exe)), "SDL2.dll")
        if os.path.abspath(sdl["dll"]) != os.path.abspath(dest):
            shutil.copyfile(sdl["dll"], dest)
    if game.embed_original and not target:
        extract.copy_data_files(game, os.path.join(os.path.dirname(os.path.abspath(exe)), game.data_dir))
    if not quiet:
        print(f"built {exe} ({cpu}, {target.name if target else backend + ' backend'})")
    return exe
