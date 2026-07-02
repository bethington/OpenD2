# OpenD2 project skills

Reusable, step-by-step procedures for building OpenD2 as a *provably faithful*
Diablo 2 reimplementation using emulation-based conformance. These make the
methodology in `docs/EMULATION_CONFORMANCE_PLAN.md` executable by encoding the
hard-won procedural specifics (Ghidra tool calls, the DPI/coordinate transforms
for in-game verification, the temp-logging pattern, the git discipline) so they
don't have to be rediscovered — and so a smaller model can follow them reliably.

These are versioned in the repo (the surrounding `.claude/` local state is
gitignored) because they ARE the project's methodology, not personal config.

## The skills and how they compose

- **d2-implement-next** — the kickoff/orchestrator. "Do the next thing": gap
  analysis → pick target → implement → prove → verify → land. Calls the others.
- **d2-find-gaps** — find the highest-value missing/approximated functionality
  and recommend one target. The "what should we build next" step.
- **d2-port-function** — port one original function and prove it bit-for-bit
  (Ghidra emulate/trace → golden vectors → port → harness gate). The core loop
  for any seed-deterministic logic (RNG, formulas, DRLG, drops).
- **d2-conformance-harness** — build/run `Tools/d2conform`, the golden-vector
  test runner that asserts a port matches the original.
- **d2-verify-ingame** — launch the game and observe the change works
  (screenshots + logs; the D3D-capture + DPI-transform specifics).
- **d2-slice-workflow** — build targets + the branch/commit/merge git discipline.

Typical flow: `d2-implement-next` orchestrates; it picks a target via
`d2-find-gaps`, delegates the port to `d2-port-function` (which uses
`d2-conformance-harness` to prove), then `d2-verify-ingame` to observe, then
`d2-slice-workflow` to land.

## Scope

Conformance is for the seed-deterministic core (RNG → formulas → DRLG → drops),
where "close" is worthless and the original is the source of truth. Presentation
(render/HUD/audio/menus) and anything OpenD2 deliberately changes are verified
visually/behaviorally, not conformed. See the plan doc for the full boundaries.
