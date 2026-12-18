"""Compile the runtime without a game, catching C errors before a project build.

The SDL2 presenter is optional, so it is included when SDL2 is installed and skipped otherwise.
"""
import concurrent.futures
import os
import tempfile

from .build import RUNTIME, RUNTIME_FLAGS, BuildError, _compile, find_gcc, find_sdl2
from .layout import Layout

OPTIONAL_BACKENDS = {"plat_sdl.c"}


def sources(include_optional=False):
    return [os.path.join(RUNTIME, f) for f in sorted(os.listdir(RUNTIME))
            if f.endswith(".c") and (include_optional or f not in OPTIONAL_BACKENDS)]


def check():
    """Compile the runtime for both CPU modes and return the number of compile jobs."""
    gcc = find_gcc()
    try:
        sdl = find_sdl2()
    except BuildError:
        sdl = None
    jobs = []
    srcs = sources(include_optional=sdl is not None)
    with tempfile.TemporaryDirectory(prefix="centris-runtime-check-") as tmp:
        with open(os.path.join(tmp, "layout.h"), "w", encoding="utf-8") as f:
            f.write(Layout().c_header())
        for cpu in (0, 1):
            flags = RUNTIME_FLAGS + ["-I", RUNTIME, "-I", tmp, f"-DRT_CPU_PPC={cpu}"]
            for src in srcs:
                name = os.path.splitext(os.path.basename(src))[0]
                src_flags = flags + (["-I", sdl["include"]] if sdl and os.path.basename(src) in OPTIONAL_BACKENDS else [])
                jobs.append((src, os.path.join(tmp, f"{name}_cpu{cpu}.o"), src_flags))

        errors = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
            for err in ex.map(lambda j: _compile(gcc, j[0], j[1], j[2], []), jobs):
                if err:
                    errors.append(err)
        if errors:
            raise BuildError("compile failed\n" + "\n".join(errors))
    return len(jobs)
