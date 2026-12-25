# Contributing to Centris

Thank you for helping. The short version: keep the library generic, keep the tests green, and never
commit anything from a game.

## Before you start

- Read [docs/architecture.md](docs/architecture.md) for how the pieces fit together.
- For a new program, read [docs/porting-guide.md](docs/porting-guide.md).

## Checks

Run these before you open a pull request:

```powershell
.venv\Scripts\python -m unittest discover -s tests -v
.venv\Scripts\python -m ruff check .
.venv\Scripts\python scripts\lint_comments.py
.venv\Scripts\python -m centris check-runtime
```

On Linux use `.venv/bin/python` (or `python3`); install `gcc`/`clang`, `pkg-config`,
`libsdl2-dev` and `libfreetype-dev` first.

`tests/test_instructions.py` compares recompiled instructions with an emulator, and
`tests/test_end_to_end.py` takes two small original programs through the whole build. Extend them when you
touch the recompiler or a Toolbox call those programs could use.

If you change the runtime, also build and run a project that uses it, because the runtime serves
every project.

## Ground rules

- **The library is generic.** Nothing in this repository may name a particular program, or hold a
  program's files, configuration or tests. Put program-specific behaviour in that program's own
  project, using one of the hook variables documented in the architecture guide. The library's test
  suite fails if a program's name appears here.
- **Fix bugs test-first.** Write a test that fails for the bug, see it fail, then make it pass.
- **Headless runs are deterministic.** Time advances only when the program waits, so screenshots must
  match exactly from run to run. Do not add reads of the real clock to the headless path.
- **Never commit program files.** That includes archives, extracted resources, built executables,
  data files and screenshots taken from a program. The `.gitignore` covers the usual cases; check
  `git status` before you commit.
- **No code comments.** Say it with a name, a type, a constant or a test. If a comment would record a
  non-obvious decision, put it in [docs/adr](docs/adr/README.md). If it would excuse a shortcut, open
  an issue instead. `scripts/lint_comments.py` rejects new comments. The ones that already existed are
  listed in `scripts/comment_baseline.txt`; that list may only shrink. After removing one, run the
  script with `--update` and commit the shorter list.
- **Use the layout module for addresses.** Addresses shared by the recompiler and the runtime come
  from `centris/layout.py`; never hard-code one in C.

## Licence

By contributing you agree that your contribution is released under the MIT licence in
[LICENSE](LICENSE).
