# centris

Static recompiler (Python, `centris/`) and Toolbox runtime (C, `runtime/`) for classic Macintosh
programs, 68k and PowerPC. This repository is a generic library: it holds no programs, and each
program is a project in its own folder or repository that builds against this checkout. Read
`docs/architecture.md` before changing the runtime and `docs/porting-guide.md` before starting a
project.

## Commands (from the repository root)

```sh
.venv/bin/python -m centris build <project folder> [--clean]
.venv/bin/python -m centris render <project folder> [more project folders]
.venv/bin/python -m centris survey <project folder>
.venv/bin/python -m centris check-runtime
.venv/bin/python -m unittest discover -s tests -v
.venv/bin/python -m ruff check .
.venv/bin/python scripts/lint_comments.py
```

In PowerShell use `.venv\Scripts\python`. Windows and Linux (including the Steam Deck) are equally
supported: a change to one host's `plat_host_*.inc` or `file_*.inc` usually needs its twin, and CI runs
both. The runtime is compiled with `-Wall -Wextra -Werror`.

Before calling a change done, follow the `verify` skill (`.claude/skills/verify/SKILL.md`): it says
which check proves which kind of change, without needing a copy of any real program.

## Rules

- This repository must never contain a program's name, files, configuration or tests.
  `tests/test_library.py` enforces part of this.
- Program-specific behaviour goes in the program's `game.toml` or its `hooks.c` through a hook
  variable; add a hook rather than a program check in `runtime/`.
- A runtime change is a library change: keep the library tests green, and check it against real
  projects when their folders and original archives are available (at least one 68k and one PowerPC).
  Say so when they were not. Update goldens only when the new output is intended.
- Headless runs use virtual time only. Keep it that way: tests compare screenshots exactly.
- Addresses shared by recompiler and runtime come from `centris/layout.py` (generated `layout.h`);
  never hard-code one in C.
- Do not write code comments; `scripts/lint_comments.py` rejects them. Express the point as a name,
  type, constant or test, put a non-obvious decision in `docs/adr/`, and report a shortcut as an
  issue. Search `docs/adr/` for a symbol before changing it. `scripts/comment_baseline.txt` only
  shrinks: after removing a listed comment, run the script with `--update`.
- A new trap handler is `void t_Name(uint32_t op)` (non-static, so PowerPC bridges can link to
  it) plus a `TB(0xA...)` registration; a new PowerPC import is one line in
  `runtime/ppc_imports.inc`.
