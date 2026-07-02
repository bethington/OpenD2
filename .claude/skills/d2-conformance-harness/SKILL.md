---
name: d2-conformance-harness
description: >
  Build and run Tools/d2conform — the golden-vector test harness that asserts an
  OpenD2 port matches the original D2 function bit-for-bit. Use when you need to
  create the harness, add a port to it, or run the conformance suite. Triggers:
  "run the conformance harness", "d2conform", "check the golden vectors", "add a
  port to the conformance suite", "does my port match".
---

# The d2conform harness

A standalone test runner that replays committed golden vectors (minted from the
original binaries via Ghidra) against OpenD2's ports and asserts equality. It
runs OFFLINE — Ghidra is only needed to mint/expand vectors, not to test.

## Layout

```
Tools/d2conform/
  CMakeLists.txt           # standalone console target `d2conform`
  d2conform.cpp            # runner: parse vectors, dispatch to ports, assert
  vectors/<system>.json    # golden vectors, one file per system (rng, tohit, ...)
```

Vector file format — an array of cases:
```json
[
  { "fn": "SEED_GetRandomNumberAlt",
    "in":  { "seedLo": 305419896, "seedHi": 2596069104, "max": 100 },
    "out": { "ret": 47, "seedLo": 1234567, "seedHi": 305419896 },
    "note": "PD2-S12; src D2Common 0x6fd51100" }
]
```
`out` must include EVERY observable result, including in-place mutated state
(here the advanced seed), not just the return value.

## Building the harness (first time)

- Add `Tools/d2conform/` with a CMake console target that has NO engine/Allegro
  dependency — it links the pure port code only.
- Get the port code under test WITHOUT duplicating it: extract the ported
  function into a small shared source (e.g. `Modcode/Common/D2Rng.{cpp,hpp}` or a
  header-only helper) that BOTH the game module and `d2conform` compile. Never
  copy the function into the test — the test must exercise shipping code.
- The runner: read a vector JSON, for each case dispatch on `fn` to the port,
  build inputs from `in`, run, compare every field in `out` (return + mutated
  state), print `PASS`/`FAIL n: expected X got Y`, exit non-zero on any failure.
- After adding the new `.cpp`, reconfigure CMake (GLOB) — see `d2-slice-workflow`.
- Keep the JSON parser tiny/self-contained (a minimal hand-rolled reader or a
  single-header lib already vendored) — no heavy deps for a test tool.

## Running

```
cmake --build build_allegro --config Debug --target d2conform
build_allegro\Debug\d2conform.exe            # runs all vectors/*.json
build_allegro\Debug\d2conform.exe rng        # runs only vectors/rng.json
```
Exit 0 = all pass. Any FAIL means the port diverges from the original — the port
is wrong (re-read the decompilation for integer-width/sign/rounding/side-effect
bugs); do not weaken the vector to make it pass.

## Minting / expanding vectors (needs Ghidra)

See the `d2-port-function` skill for the full loop. Briefly: connect the
Ghidra bridge, `emulate_function` (or a live debugger trace) across a broad input
range incl. edge cases (0, 1, powers of two, documented overflow guards), and
write the (in→out) tuples into `vectors/<system>.json`. Always tag `note` with
"PD2-S12" and the source address.

## Invariants

- Vectors are committed to the repo so the suite is reproducible without Ghidra.
- A conformance-gated slice does not merge with any FAIL.
- One matched input is not enough — coverage across the input space is the point.
