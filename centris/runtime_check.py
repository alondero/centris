"""Compile the runtime without a game, catching C errors before a project build.

The SDL2 presenter is optional on Windows, so it is included there when SDL2 is installed and
skipped otherwise. Linux builds always use the SDL2 host and also need FreeType for text.
"""
import concurrent.futures
import os
import tempfile

from .build import RUNTIME, RUNTIME_FLAGS, STAGE_HOST, WINDOWS, BuildError, _compile, find_freetype, find_gcc, find_sdl2
from .layout import Layout

OPTIONAL_BACKENDS = {"plat_sdl.c"}


def sources(include_optional=False):
    excluded = {"plat_win32.c"} if not WINDOWS else set()
    return [os.path.join(RUNTIME, f) for f in sorted(os.listdir(RUNTIME))
            if f.endswith(".c") and f not in excluded and (include_optional or f not in OPTIONAL_BACKENDS)]


def check():
    """Compile the runtime for both CPU modes and return the number of compile jobs."""
    gcc = find_gcc()
    freetype = None if WINDOWS else find_freetype()
    try:
        sdl = find_sdl2()
    except BuildError:
        if not WINDOWS:
            raise
        sdl = None
    jobs = []
    srcs = sources(include_optional=sdl is not None)
    with tempfile.TemporaryDirectory(prefix="centris-runtime-check-") as tmp:
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        for cpu in (0, 1):
            base_flags = RUNTIME_FLAGS + (["-pthread"] if not WINDOWS else [])
            base_flags += ["-I", RUNTIME, "-I", tmp, f"-DRT_CPU_PPC={cpu}"]
            if freetype:
                base_flags += ["-I", freetype["include"]] + freetype.get("cflags", [])
            for src in srcs:
                base = os.path.basename(src)
                name = os.path.splitext(base)[0]
                src_flags = list(base_flags)
                if sdl and (base == "plat_sdl.c" or (not WINDOWS and base == "sound.c")):
                    src_flags += ["-I", sdl["include"]] + sdl.get("cflags", [])
                jobs.append((src, os.path.join(tmp, f"{name}_cpu{cpu}.o"), src_flags))
                if WINDOWS and base == "plat_sdl.c":
                    jobs.append((src, os.path.join(tmp, f"{name}_stage_cpu{cpu}.o"), [*src_flags, STAGE_HOST]))

        errors = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
            for err in ex.map(lambda j: _compile([gcc], j[0], j[1], j[2], []), jobs):
                if err:
                    errors.append(err)
        if errors:
            raise BuildError("compile failed\n" + "\n".join(errors))
    return len(jobs)
