---
name: d2-implement-next
description: >
  Kick off one full unit of OpenD2 progress: find the highest-value missing or
  approximated gameplay functionality, then implement it against the original D2
  binaries using emulation-based conformance, verify it in-game, and land it with
  the project git workflow. Use when the user says "implement the next thing",
  "what's missing / do it", "continue the D2 build", "find and build missing
  functionality", "next slice", or invokes this as a command with no/loose args.
  Args (optional): a specific slice/system to target (e.g. "S14 drops", "treasure
  classes", "exact defense"); if omitted, pick the best next target yourself.
---

# Implement the next OpenD2 thing (gap → port → prove → verify → land)

This orchestrates the project's other skills into one loop. Read
`docs/IMPLEMENTATION_PLAN.md` (slice roadmap + what's DONE) and
`docs/EMULATION_CONFORMANCE_PLAN.md` (the method) before choosing.

## 0. Preflight

- Confirm current branch is `feature/editor-integration` and the tree is clean
  (`git status`). If a prior slice is unmerged, resolve that first.
- Bring up the Ghidra bridge (`connect_instance` project `diablo2`). If it's
  down, you can still do presentation/engine work but NOT mint new conformance
  vectors — tell the user and prefer a target that doesn't need them.

## 1. Choose the target (gap analysis)

If the user named a target, use it. Otherwise run the `d2-find-gaps` skill to
produce a ranked candidate list and a recommended pick. In brief, it:

- Prefers the next unfinished slice in `docs/IMPLEMENTATION_PLAN.md` (slices are
  ordered by dependency; the milestone gate is "kill Andariel with saves
  persisting").
- Scans for APPROXIMATIONS to upgrade — stand-in constants where a real
  formula/data table belongs, and each documented "Known follow-up" in the plan.
- Biases toward the seed-deterministic core when Ghidra is up (RNG → formulas →
  DRLG → drops) and toward small, verifiable increments (the user prefers
  low-risk incremental work).

State your chosen target and WHY in one sentence before starting. If the best
target is large (e.g. DRLG), scope it to a landable first slice.

## 2. Plan the slice

- Use TodoWrite to lay out the steps.
- Identify the reference function(s) in Ghidra and read their plate comments —
  that's the spec.
- Decide: is this conformance-gated (seed-deterministic/formula) or
  visual-only (presentation)? See the boundaries in the conformance plan.

## 3. Implement

- Start the branch (`d2-slice-workflow` skill).
- For conformance-gated logic: follow the `d2-port-function` skill — mint
  golden vectors, port, and prove with the `d2-conformance-harness` before
  integrating. Do NOT integrate an unproven port.
- For presentation/engine work: implement directly; the gate is visual.

## 4. Verify

- Always verify in-game with the `d2-verify-ingame` skill — observe the intended
  behavior on screen or in a log. A passing unit test is necessary, not
  sufficient (this project has hit multiple bugs that only appear when driving
  the real game). Remove any temporary verification logging.

## 5. Land

- Commit + merge --no-ff per `d2-slice-workflow`.
- Update `docs/IMPLEMENTATION_PLAN.md` (mark DONE, record the verified result +
  honest follow-ups) and the `session-progress-current` / goal memories to point
  at the next target.

## 6. Report

- Tell the user, in the final message: what you built, the VERIFIED result (the
  number/behavior observed, and any conformance-vector pass count), the honest
  limitations/follow-ups, and the natural next target. Offer to continue.

## Guardrails

- One landable slice per invocation — don't sprawl. If the target turns out
  bigger than a slice, land the first meaningful increment and note the rest.
- Never fake verification or weaken a conformance vector to force a pass.
- Stop and ask only for genuinely destructive or scope-changing decisions;
  otherwise proceed (the user is often not watching in real time).
