# centris

Static recompiler (Python, `centris/`) and Toolbox runtime (C, `runtime/`) for classic Macintosh
programs, 68k and PowerPC. This repository is a generic library: it holds no programs, and each
program is a project in its own folder or repository that builds against this checkout. Read
`docs/architecture.md` before changing the runtime and `docs/porting-guide.md` before starting a
project.

## Commands (run from PowerShell, from the repository root)

```powershell
.venv\Scripts\python -m centris build <project folder> [--clean]
.venv\Scripts\python -m centris render <project folder> [more project folders]
.venv\Scripts\python -m centris survey <project folder>
.venv\Scripts\python -m centris check-runtime
.venv\Scripts\python -m unittest discover -s tests -v
.venv\Scripts\python -m ruff check .
```

On Linux use `.venv/bin/python` or `python3`; `check-runtime` and `build` need gcc/clang,
`pkg-config`, SDL2 and FreeType development files (`libsdl2-dev libfreetype-dev` on Debian/Ubuntu).
The runtime is compiled with `-Wall -Wextra -Werror`.

## Rules

- This repository must never contain a program's name, files, configuration or tests.
  `tests/test_library.py` enforces part of this.
- Program-specific behaviour goes in the program's `game.toml` or its `hooks.c` through a hook
  variable; add a hook rather than a program check in `runtime/`.
- A runtime change is a library change: keep the library tests green and check it against a project.
- After changing rendering code, run `centris render` over the project folders available locally
  (at least one 68k and one PowerPC project); update goldens only when the new output is intended.
- Headless runs use virtual time only. Keep it that way: tests compare screenshots exactly.
- Addresses shared by recompiler and runtime come from `centris/layout.py` (generated `layout.h`);
  never hard-code one in C.
- A new trap handler is `void t_Name(uint32_t op)` (non-static, so PowerPC bridges can link to
  it) plus a `TB(0xA...)` registration; a new PowerPC import is one line in
  `runtime/ppc_imports.inc`.
