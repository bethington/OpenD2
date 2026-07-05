---
name: d2-slice-workflow
description: >
  Build OpenD2 and land a completed slice with the project's git discipline:
  branch per slice, commit only when verified, merge --no-ff back to the
  integration branch. Use when starting or finishing any OpenD2 change. Triggers:
  "build", "commit", "merge", "start slice S##", "finish the slice", "wrap up".
---

# OpenD2 build + slice git workflow

## Build

CMake + Visual Studio 2022 generator, output in `build_allegro/`.

- Build a target: `cmake --build build_allegro --config Debug --target <T>`
  where `<T>` is `game` (the engine exe), `D2Client`, `D2Server`, or `D2Common`.
- Which targets to rebuild:
  - Engine sources (`Engine/*`, e.g. renderer, DT1) → `game`.
  - Client (`Modcode/Client/*`, UI, D2World) → `D2Client`.
  - Server (`Modcode/Server/*`) → `D2Server`.
  - Shared headers (`Shared/*`) → rebuild ALL that include them.
- NEW source files: the modules use `file(GLOB_RECURSE ...)`, so after ADDING a
  new `.cpp` you must reconfigure first:
  `cmake -S <repo> -B build_allegro` then build. (A link error for a brand-new
  file's symbols is the tell you forgot this.)
- Kill a running `game.exe` before rebuilding a DLL it has loaded.
- Long builds: run in the background and read the output file when notified.

## Git discipline (the project standard)

The user asked for per-slice branches + verified commits + merges (see the
`git-slice-workflow` memory). Do NOT let verified work pile up uncommitted.

1. Start a slice: `git checkout -b feature/sNN-<name>` off
   `feature/editor-integration` (the active dev branch; `master` is far behind).
2. Implement + verify in-game (see the `d2-verify-ingame` skill). Remove any
   temporary verification logging.
3. Commit ONLY when it builds clean and the behavior is verified:
   ```
   git add <specific files>   # not `git add -A` — never stage debug logs / aseprite
   git commit -F - <<'EOF'
   S##: <what + the verified result>

   <what changed, key ports/refs, follow-ups>

   Co-Authored-By: Claude Opus 4.8 <noreply@anthropic.com>
   EOF
   ```
   The commit body should state the VERIFIED outcome (the number/behavior you
   observed) and list honest follow-ups.
4. Merge back and clean up:
   ```
   git checkout feature/editor-integration
   git merge --no-ff feature/sNN-<name> -m "Merge S##: <name>"
   git branch -d feature/sNN-<name>
   ```
5. Do NOT push unless the user asks.

## Never commit

- Runtime logs (`debug.log`, `debug_engine.log`, `s*_*.log`) — gitignored.
- `Tools/aseprite/` (third-party nested repo) — gitignored.
- Temporary verification `fopen` logging in source — remove before committing.

## After a slice: update tracking

- Mark the slice DONE in `docs/IMPLEMENTATION_PLAN.md` with the verified result
  and follow-ups.
- Update the `session-progress-current` and goal memories to point at the next
  slice.
