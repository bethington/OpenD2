---
name: d2-find-gaps
description: >
  Find the highest-value missing or approximated Diablo 2 functionality in OpenD2
  and recommend what to port next. Use when the user says "what's missing",
  "what should we build next", "find gaps", "what's approximated", or as the
  first step of implementing the next slice. Produces a ranked, justified target
  — not an exhaustive dump.
---

# Find the next thing to build in OpenD2

Produce a short, ranked list of candidate targets and a single recommended pick.
Ground it in the roadmap and the actual code, not guesses.

## Inputs to read

1. `docs/IMPLEMENTATION_PLAN.md` — the slice roadmap. Slices are ordered by
   dependency; each done slice records a "Known follow-ups" list. The milestone
   gate is "kill Andariel with saves persisting" (end of Phase 5).
2. The `session-progress-current` memory — the last completed slice and the
   stated next target.
3. `docs/EMULATION_CONFORMANCE_PLAN.md` — which layer is unproven.

## How to find gaps

- **Next unfinished slice**: the first slice in `IMPLEMENTATION_PLAN.md` without
  a "✅ DONE" marker. Usually the right default.
- **Approximations to upgrade**: grep the codebase for stand-ins that a real
  formula/data-table/port should replace:
  - `grep -rniE "placeholder|approximation|TODO|FIXME|follow-up|stub"` in
    `Modcode/`, `Engine/`, `Shared/`.
  - Fixed magic values where data belongs: fixed monster AR/DEF/HP, synthetic
    class ids, a stand-in RNG (`ServerRand`), hardcoded aggro range, flat XP.
  - Empty/near-empty files (e.g. a 0-byte `TileCache.cpp`) and functions that are
    documented as "S## fills this".
- **Unproven conformance layers**: any seed-deterministic system shipped without
  golden vectors (currently: RNG, combat formulas, and everything above).

## How to rank

- Value × readiness. Prefer small, verifiable increments (the user favors
  low-risk incremental work) that unblock later slices.
- When Ghidra is up, bias toward the seed-deterministic core (RNG → formulas →
  DRLG → drops) where conformance adds the most and "close" is worthless.
- Respect dependencies: don't recommend items before the stat/StatList layer,
  or monster content before DRLG, unless scoping a deliberate test vehicle.
- If the best target is large (e.g. DRLG), scope it down to a landable first
  slice and say so.

## Output

- 3–5 ranked candidates, each one line: what it is, why it's valuable, rough size.
- ONE recommended pick with a one-sentence rationale.
- Note any that are NOT good conformance ports (engine bugs, our-code choices) vs
  genuine faithful ports.
- Then hand off: to `d2-port-function` (conformance-gated logic) or straight
  implementation (presentation), under the `d2-implement-next` orchestration.
