---
name: d2-port-function
description: >
  Port a function or system from the original Diablo 2 (PD2-S12) binaries into
  OpenD2 using emulation-based conformance, and prove it matches bit-for-bit. Use
  when implementing any gameplay logic that exists in the original — formulas,
  RNG, drops, DRLG, AI, stats — or when the user says "port X", "implement X
  faithfully", "make X match the original", "conform", "golden vectors". Do NOT
  use for presentation (render/HUD/audio) — verify those with d2-verify-ingame.
  Companion skills: d2-find-gaps (choose what to port), d2-conformance-harness
  (the test runner), d2-verify-ingame (runtime check), d2-slice-workflow (land it).
---

# Port a D2 function with emulation-based conformance

Port logic from the original binaries (the "oracle") into OpenD2 and PROVE the
port matches. Follow the steps in order; do not skip verification gates.
Strategy background: `docs/EMULATION_CONFORMANCE_PLAN.md`.

## Step 1 — Connect Ghidra

1. `mcp__ghidra-mcp__connect_instance` with project `diablo2`. Expected:
   `"connected": true`, ~205 tools registered. (`list_instances` first if unsure.)
2. If it fails: check `Get-Process javaw` for a window titled "Ghidra: diablo2".
   If absent, STOP and tell the user to open the Ghidra GUI on the `diablo2`
   project (F:\GhidraProjects). You cannot mint new vectors without it. For
   seed-deterministic systems (RNG/formulas/DRLG/drops) do NOT continue without
   Ghidra; for presentation-only work you may proceed and note the gap.
3. `mcp__ghidra-mcp__list_open_programs`: `/Mods/PD2-S12/D2Common.dll` (game
   math/data), `D2Game.dll` (server logic), `D2Client.dll` (client). ALWAYS pass
   `program` explicitly on every call — never rely on the "current" program.

## Step 2 — Find and read the reference function (the spec)

1. Search: `mcp__ghidra-mcp__search_functions_enhanced`, `name_pattern` with a
   domain prefix (`SEED_`, `COMBAT_`, `MONSTER_`, `ITEMS_`, `TREASURE_`, `DRLG_`,
   `PATH_`, `STATS_`, `QUEST_`, `SKILLS_`, `COLLISION_`), `regex: true` for
   alternations, `sort_by: "xrefs"`. High xref count = the core function.
2. `mcp__ghidra-mcp__get_plate_comment` — the algorithm steps, params, returns,
   special cases, struct layouts, magic constants. THIS IS YOUR SPEC; read it all.
3. `mcp__ghidra-mcp__decompile_function` — the exact code.
4. WATCH FOR in decompilations:
   - "IMPLICIT ECX/EDX/ESI/EDI" params — register-passed args shown as
     `in_EAX`/`unaff_EDI`. The plate comment names which register carries what;
     you need it for emulation inputs AND the port's parameter order.
   - `Unwind_*` calls / `extraout_*` vars — decompiler artifacts; trust the plate
     comment's Algorithm section for real behavior.
   - Magic constants — port them EXACTLY (`0x6AC690C5` = RNG LCG multiplier,
     `0x1FF` = stat-list terminator, `0x27` = default-blocked collision mask).
   - Integer width / overflow-safe paths (64-bit divide, `__alldiv`) — reproduce
     the exact width and rounding.

## Step 3 — Classify the function (picks the oracle mode)

- **Pure / leaf** (reads args + maybe a seed pointer; no global state): RNG,
  hit-chance, range rolls, defense math → conformance via **static emulation**.
- **Seed-deterministic but stateful** (reads unit/room structs, writes state):
  drops, DRLG, AI, stat totals → conformance via **golden vectors from a live
  trace** (`debugger_attach` to the real `Game.exe` in `C:\Diablo2`,
  `debugger_set_breakpoint`, `debugger_trace_function`/`debugger_read_args`).
- **Presentation / deliberately-changed** → NOT this skill. Verify visually
  (d2-verify-ingame) or just implement; conformance doesn't apply.

## Step 4 — Mint golden vectors

- Static: `mcp__ghidra-mcp__emulate_function` at the address with chosen
  register/memory inputs. Capture the return AND any memory the function mutates
  in place (e.g. the RNG seed advance — the return is not the whole story).
- Live: trace the breakpointed function during real play; capture (in→out) tuples.
- COVERAGE, not one sample: include the edges the plate comment flags — 0, 1,
  powers of two (RNG has an AND fast-path vs a modulo path — cover BOTH), and any
  documented overflow/underflow guards. Aim for dozens–thousands across the range.
- Write them to `Tools/d2conform/vectors/<system>.json` as an array of
  `{ "fn": "<PortFnName>", "in": {...}, "out": {...}, "note": "PD2-S12; src 0x..." }`.
  Always tag PD2-S12 (it's modded — not vanilla).

## Step 5 — Implement the port

- Port the ALGORITHM, not the decompiled C. OpenD2 house style: no STL in
  engine/modcode hot paths, bounded fixed arrays (ARM target), plain C-ish C++.
- Reproduce every constant, integer width, overflow behavior, and in-place side
  effect exactly.

## Step 6 — Prove it (the conformance gate — do not skip)

- Run the harness (d2-conformance-harness skill): it loads the fixtures, calls
  the port, asserts equality including mutated state. ALL vectors must pass.
- A single mismatch means the port is WRONG — re-read the decompilation
  (usually an integer-width, sign, rounding, or missed-side-effect bug). Do NOT
  weaken a vector to force a pass. If you truly suspect the vector, re-mint it and
  re-check the register mapping before doubting the oracle.

## Step 7 — Integrate, verify, land

- Wire the verified port into the game, replacing any approximation.
- Verify the behavior in-game (d2-verify-ingame) — a passing unit test is
  necessary, not sufficient. Remove any temporary logging.
- Commit + merge (d2-slice-workflow). Mark the slice done in
  `docs/IMPLEMENTATION_PLAN.md`.

## Verified reference constants (this project)

- D2 RNG (per-unit 64-bit LCG): `newSeed = low32(seed)*0x6AC690C5 + high32(seed)`;
  power-of-two range → `newSeed & (range-1)`, else `newSeed % range`. Source:
  D2Common `SEED_GetRandomNumberAlt` @ 0x6fd51100 (also `SEED_GetRandomInRange`
  0x6fd51180 for inclusive [min,max]).
- To-hit %: `100 * 2*AR/(AR+DEF) * alvl/(alvl+dlvl)`, clamped [5,95].
- Collision: per-subtile 16-bit grid, mask-based; default-blocked = 0x27
  (D2Common `COLLISION_CheckMaskFlagsByMode` 0x6fd9ce90).

## Common failure modes

- Emulation of a deep-pointer function returns garbage → switch to live tracing.
- Return matches but behavior wrong → you missed an in-place side effect.
- Matches one seed, diverges later → overfitting; widen vector coverage.
- Harness can't see the port (it's inside a DLL) → link the shared source/static
  lib; never copy the function into the test (see d2-conformance-harness).
