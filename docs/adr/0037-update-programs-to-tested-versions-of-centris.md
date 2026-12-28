# 37. Update programs to tested versions of centris

Status: accepted. Recorded 2026-12-28.

## Context

A program pins centris as a submodule, so fixes reach it only when somebody moves the pin. Changes are frequent and one program's fix can
break another, so a new version must be tried with each program. Those tests need the original, which is in a private repository.

## Decision

- `update-program.yml` (`.github/workflows`): One reusable workflow that each program's repository calls on a schedule, so a correction to it reaches every program. It names no program: the original's file name comes from `game.toml`, and the caller gives the runners.
- `find`: Takes the newest commit of `main` whose CI passed. It never moves a pin backwards, and stops when the pin is not on `main`, because somebody chose that commit deliberately.
- `test`, `android`: Build, test and package the program on its systems, and build its app, as its release would.
- `update`: Commits the new pin to the branch the workflow runs on only after that. There is no pull request: checks do not start on one opened with the workflow's own token, and nobody would have anything to decide.
- `report`: One issue stays open while the newest version does not work, and closes when an update succeeds.

Dependabot was not used: its pull requests cannot read the secret that gives access to the original, so it could not test them.

## Consequences

Programs release what they pin, so an update reaches players with the program's next release. The workflow on `main` runs in the programs'
repositories with permission to write to them, so a change to it deserves the care of a change to all of them.
