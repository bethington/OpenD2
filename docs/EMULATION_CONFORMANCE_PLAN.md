# OpenD2 — Emulation-Based Conformance Plan

A methodology plan for building OpenD2 as a *provably faithful* Diablo 2
reimplementation (PD2-S12 / 1.13c base) by validating each port against the
original binaries as an executable oracle.

**How the planning docs fit together (read this first):**

- **[IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md)** — the product *roadmap*:
  what to build next and in what order to reach a complete, playable clone. It
  sequences BOTH the conformable core (combat, drops, DRLG, AI) and the
  presentation/engine half (rendering, HUD, menus, editor, input) that this plan
  deliberately does not govern.
- **This document** — the *method + machinery*: how each conformable slice is
  proven bit-identical to the PD2-S12 binary, and the tooling that executes that
  at scale (§13–§14).
- **The fun-doc dashboard / coverage board** — the *live state*: where each
  function stands right now (documented / ported / proven). Per-function status
  lives there, not in these docs, so the plans stay stable strategy.

The core thesis (below) is that **porting a function IS how its analysis gets
verified**: a port that passes vectors minted from the binary proves the
decompilation was right; a failing port means the analysis or the port is wrong.

---

## 1. Thesis

The PD2-S12 binaries (`D2Common.dll`, `D2Game.dll`, `D2Client.dll`) are a
complete, correct reference implementation, and they are ~100% documented in the
Ghidra `diablo2` project (named functions + algorithm plate comments; see
`reference_ghidra_documentation_coverage` memory). **Emulation-based
conformance** treats each original function as an executable oracle: run it with
chosen inputs, capture `(inputs → outputs)`, and assert the OpenD2 port produces
the identical result. This turns every port from "faithful-looking" into
"provably identical," and makes implementation test-driven instead of guesswork.

We already have empirical proof this matters: S03–S11 shipped on approximations
(a stand-in RNG, placeholder combat damage/AR/DEF, no data tables). Some are
correct (the canonical to-hit formula); others are guesses. Conformance replaces
the guesses with verified ports.

## 2. Why Diablo 2 fits this method

- **Determinism.** The whole engine runs off a per-unit 64-bit LCG:
  `newSeed = low32(seed) * 0x6AC690C5 + high32(seed)` (from
  `SEED_GetRandomNumberAlt` @ D2Common `0x6fd51100`). Same seed + same inputs →
  same outputs, always. That is exactly the property a conformance harness needs.
- **Formula- and table-heavy.** Hit chance, damage, defense, drops, and DRLG are
  math and data-table lookups where a subtle divergence compounds invisibly. A
  map that is one tile off is a wrong map; a drop rate that is 1% off is a
  different game.
- **Seed-sensitivity is the whole point.** Item drops and dungeon layouts *must*
  match bit-for-bit or the experience diverges. These are simultaneously the
  highest-risk to approximate and the highest-value to prove.

## 3. Four oracle modes

1. **Static emulation** — Ghidra MCP `emulate_function`. Run a self-contained
   function with controlled register/memory inputs. Best for leaf functions:
   RNG, hit chance, damage, treasure-class rolls.
2. **Live tracing** — Ghidra MCP `debugger_*` (attach to the real `Game.exe` in
   `C:\Diablo2`, set breakpoints, `debugger_trace_function`). Captures real
   inputs/outputs for functions too entangled to emulate in isolation (deep
   struct pointers, global state). Best for validating whole flows.
3. **In-process invocation (game-control harness)** — the debugger CALLS a
   documented function directly in the live process with chosen inputs (set up the
   calling convention, point EIP at the function, breakpoint the return, read the
   result + output memory), then restores state. Generates oracles for ANY
   function — entangled or not — with NO manual play, and sidesteps the WOW64
   `emulate_function` limit. A ghidra-mcp debugger feature (built 2026-07-03). The
   same harness reads/writes live game state to set up scenarios and understand
   behavior. See the `reference-debugger-sim-runs` memory.

   Two implementations of this mode now exist, for two different consumers:
   ghidra-mcp's dbgeng-based `call_function`, used to prove individual OpenD2 ports
   via fun-doc's conformance workbench (§14); and a Frida-based in-process oracle,
   used for bulk D2MOO-vs-PD2 ordinal matching (§17). dbgeng's WOW64 fragility at
   volume made Frida the practical choice for the latter — see §17's status note.
4. **Golden vectors** — freeze captured `(input, output)` tuples from any mode
   above into repo-checked fixtures. Unit tests replay them, so the suite runs
   **with no Ghidra attached**. Ghidra mints/expands vectors; it is not a
   test-time dependency.

## 4. Layered architecture (build bottom-up, gate each layer on conformance)

A layer is not "done" until it matches the oracle, because everything above
inherits its errors.

| Layer | Subsystem | Conformance approach | Key Ghidra refs |
|---|---|---|---|
| **0** | RNG / determinism | Emulate across 1000s of (seed, max) pairs; assert bit-identical incl. power-of-two fast path | `SEED_GetRandomNumberAlt` 0x6fd51100, `SEED_GetRandomNumber` 0x6fd510b0, `SEED_GetRandomInRange` 0x6fd51180 (D2Common) |
| **1** | Data tables | Trace loaded table pointers; diff parsed struct fields | monstats/itemstatcost/TreasureClassEx/levels loaders |
| **2** | StatList (base + mod chains) | Known stat lists → compare totals | `STATS_CalculateTotalDefenseRating` 0x6fd82890, `STAT_*` family |
| **3** | Core formulas | Emulate + golden vectors | to-hit, `COMBAT_ProcessDamage` 0x6fcfe0c0, `RollBlockChance` 0x6fcfb790, `CalculateRandomChanceResult` 0x6fcfb030 (D2Game) |
| **4** | DRLG generation | Seed → tile grid must match cell-for-cell | `DRLG_GenerateLevelByType` 0x6fd7e360, `DRLG_GenerateMazeLevelComplete` 0x6fd61bf0, per-act layouts (D2Common) |
| **5** | Simulation (AI/move/skill/quest) | Seed a scenario, step port + traced reference, diff unit state over N frames | `MONSTER_UpdateAI` 0x6fc39662, `PATH_*`, `QUEST_*` |
| **6** | Presentation (render/HUD/audio/menus) | Visual/behavioral verification — NOT diff | n/a |

Layer 0 is the linchpin: once the RNG matches, every seed-driven system above can
be reproduced against the original.

## 5. The per-slice loop

For each function/subsystem:

1. Decompile + read the plate comment — that is the spec.
2. Mint golden vectors via `emulate_function` or a live trace.
3. Implement the port.
4. Assert `port(in) == oracle(out)` across the vectors; fix until identical.
5. Integrate and verify in-game (drive the actual flow).
6. Commit on a per-slice branch, merge `--no-ff` (see
   `git-slice-workflow` memory).

This is the existing loop with a **conformance gate inserted between steps 3
and 5**.

## 6. The harness (concrete)

A standalone test target, `Tools/d2conform`:

- Loads JSON fixture files: `{ "fn": "SEED_GetRandomNumberAlt", "in": {...},
  "out": {...} }`.
- Runs the corresponding OpenD2 port and asserts equality (including in-place
  seed-state mutation and any captured side effects).
- Optional "regen" mode: calls Ghidra MCP `emulate_function` to refresh/expand
  vectors when the port's function set changes.

Fixtures are committed so CI runs offline. Directory sketch:

```
Tools/d2conform/
  d2conform.cpp            # runner: load fixtures, call ports, assert
  vectors/
    seed_rng.json          # Layer 0 golden vectors
    tohit.json             # Layer 3
    treasureclass.json     # Layer 4-ish
    drlg_bloodmoor.json    # Layer 4 (seed -> map hash)
  ports/                   # thin wrappers exposing OpenD2 functions for testing
```

Where a port lives inside a DLL (D2Common/D2Game), the harness links the same
source or a shared static lib so it tests the shipping code, not a copy.

## 7. Boundaries — where conformance applies (and where it must not)

- **Great fit:** RNG, all combat/skill formulas, data parsing, stat calc, DRLG,
  treasure classes. Pure or seed-deterministic; cheap to diff; catastrophic to
  get subtly wrong.
- **Partial fit:** AI and full combat resolution — deterministic given a seed but
  entangled with world state, so conform *whole traced scenarios*, not isolated
  calls.
- **Poor fit (verify visually instead):** rendering, audio, input, netcode
  framing, UI layout, and the Allegro 5 engine itself. These are feel and
  presentation; drive the app and look. Emulation adds nothing.
- **Deliberately non-conformant:** things we intentionally change — bug fixes,
  mod-friendliness, cross-platform behavior, no Battle.net, no BINK. Conformance
  is a tool for the parts meant to match, not a straitjacket.

## 8. Risks and how to handle them

- **Emulation setup cost** for functions with deep pointer chains / global state
  → lean on live tracing (debugger) for entangled functions; reserve
  `emulate_function` for leaf/pure functions.
- **Coverage, not overfitting** — one matching seed is not all seeds. Fuzz the
  input space broadly, especially edge cases the decompilation already flags
  (0, power-of-two, signed-overflow guards).
- **Side effects** — functions that write global/unit state must have those
  writes captured and compared, not just the return value.
- **PD2-S12 is modded** — the oracle reflects Project Diablo 2 balance (the
  stated target), not vanilla. State this on every vector set so they are not
  mistaken for vanilla truth.
- **Build-time only** — we never emulate at runtime. Conformance produces the
  vectors; the game ships the verified port.
- **Legal/scope** — the original binaries are used as a local oracle and are not
  redistributed; OpenD2 ships only its own code + the user's own game data.

## 9. Retrofit path from the current state (S00–S11 done)

1. **Land Layer 0** — ✅ DONE. Ported the exact `SEED_*` RNG into
   `Shared/D2Seed.hpp` (faithful `newSeed = low32*0x6AC690C5 + high32`, power-of-
   two mask vs modulo, signed inclusive-range with overflow guard) and stood up
   `Tools/d2conform`, which replays 20 golden vectors minted from the PD2-S12
   binary via Ghidra `emulate_function` (result via EAX; new-seed high dword via
   EDX on the pow2 path) and asserts a bit-exact match — **20/20 pass**. A
   negative test (restoring the old formula) fails 17/20, confirming the gate has
   teeth. This also **fixed a real faithfulness bug**: the previous
   `D2Lib::srand` computed `(hi+MAGIC)*lo` (a spurious `hi*lo` term) and
   `D2Lib::srrand` used an exclusive `max-min` range. Follow-up: rewire
   `D2ServerGame::ServerRand` (and per-unit seeds) onto these faithful functions
   — that is the first slice with in-game-observable RNG behavior.
2. **Retrofit the formula slices** — give S11 combat golden vectors once the stat
   system (Layer 2) exists; port exact character AR/defense then.
   - **To-hit % — ✅ DONE.** Ported D2's melee to-hit into `Shared/D2Combat.hpp`
     (`D2_ToHitPercent`), replacing S11's `CalcHitChance`, which had the wrong
     integer truncation ORDER (AR-factor first) — off by ±1 vs the original in
     ~20% of cases. The to-hit is an INLINED macro (no standalone function to
     `emulate_function`); its exact instruction block was **byte-verified at
     runtime** against the live PD2-S12 `D2Game.dll` (Ghidra VA 0x6fcfdfe2, in
     `ProcessMonsterSkillRoll`). `Tools/d2conform/vectors/tohit.json` (25 cases)
     is a faithful software execution of those verified instructions — the port
     passes; the old AR-first order fails exactly the order-sensitive cases.
   - **Live-capture tooling built:** added `write_memory`/`write_registers` to
     the ghidra-mcp debugger server (already upstream in main, v5.15.0 #357) to
     inject inputs and run an inlined block in-process. FINDING: this is blocked
     for WOW64 targets — dbgeng returns `ACCESS_DENIED` when single-stepping /
     run-controlling a thread whose 32-bit context was overwritten (the set EIP
     isn't committed on `step`/`go`). Passive breakpoint capture during real
     play still works and remains the path for a true live-execution oracle.
3. **Gate the big deterministic slices from day one** — S14 treasure drops and
   S17–S19 DRLG. For these, "close" is worthless; build them conformance-first.
   - **Live drop capture PROVEN (2026-07-03).** The real monster-drop path is
     `ProcessTreasureClassDrop` @ D2Game `0x6fc32380` (vanilla, still live under
     PD2 — not overridden), reached via `ITEMS_GenerateItemDrop` `0x6fc31a70`
     (nMode=4). `TREASURE_PickItemsFromTC` `0x6fcea760` is a chest/init path, not
     monster drops. Attaching the ghidra-mcp debugger to the running PD2 game
     (see `reference_debugger_sim_runs` memory) and breakpointing
     `ProcessTreasureClassDrop`, we captured real oracles off Fallen kills: the
     per-monster 64-bit RNG seed (`pSourceUnit+0x20`) that drives the drop — the
     same LCG proved in Layer 0 — plus the treasure-class struct bytes. This
     confirms drops are conformance-capturable from the live binary. Still TODO
     for a full golden vector: capture the OUTPUT items (with `pOutputArray`=0 the
     items are created directly in-world) and build the port to assert against.

## 10. Milestone that proves it works

Given a specific save + seed, the port:
- generates the **same Blood Moor map** the original does (cell-for-cell),
- rolls the **same drop** off the same Fallen,
- computes the **same hit chance** for the same attacker/defender.

A "diff-clean" vertical slice from RNG up through content is the proof the
method is real.

## 11. Tooling reference

- Ghidra MCP: `connect_instance("diablo2")`; `emulate_function`,
  `debugger_attach`/`debugger_trace_function`/`debugger_set_breakpoint`,
  `decompile_function`, `get_plate_comment`, `get_function_pcode`.
- Live oracle: the real `Game.exe` in `C:\Diablo2`.
- Programs loaded: D2Common (2569 fns, 100% doc), D2Game (99.8%), D2Client
  (99.5%).

## 12. The pragmatic summary

Conformance where it is cheap and the cost of being wrong is high — **RNG →
formulas → DRLG → drops**. Visual and behavioral verification everywhere else.
Not conformance-everywhere dogma; a scalpel aimed at the seed-deterministic core
that makes Diablo 2 *Diablo 2*.

## 13. The conformance factory (tooling)

The method above is executed by a concrete toolchain — the "factory" in the
`ghidra-mcp` repo — kept decoupled from OpenD2 (the "product"). OpenD2 ships only
its own code + committed vectors; the factory's state stays in `ghidra-mcp`.

- **Ghidra = source of truth for per-function state.** Four function tags carry
  the conformance lifecycle: `ANALYZED_RUNTIME` (verified against the live
  running process), `ORACLE` (mints / can mint golden vectors), `PORTED` (a live
  OpenD2 equivalent exists), `PROVEN` (that port passes its vectors). Queryable,
  scalable to ~10k functions, visible in CodeBrowser.
- **Bidirectional links.** A Ghidra `@OPEND2 path=… symbol=…` comment points at
  the port; the OpenD2 source carries the reverse
  `@PD2S12 Module!Symbol @ 0xADDR` marker. The OpenD2 markers are the link source
  of truth (grep-able, in sync with committed code).
- **Live-capture oracle (unblocked 2026-07-03).** Mode 2 (live tracing) now
  works: attach the ghidra-mcp debugger to the running PD2 game with exception
  pass-through + the window focused, breakpoint the real function, read
  inputs→outputs. Proven on the RNG and on `ProcessTreasureClassDrop` drop rolls.
  See the `reference-debugger-sim-runs` memory.
- **The workbench dashboard.** fun-doc's dashboard has a Conformance tab: an
  implementation-coverage board (ported/proven per binary) + a side-by-side view
  (PD2-S12 assembly │ decompiled pseudocode │ live OpenD2 port) for any linked
  function. Headlessly testable (Flask test client) and browser-testable
  (Playwright).
- **Protection.** Conformance-tagged functions are excluded from the auto-doc
  selector so a cheap worker can never overwrite a hand-verified plate.

## 14. The document → port → prove pipeline

fun-doc already runs Stage-1 workers that DOCUMENT a function in Ghidra (static
analysis, cheap models like MiniMax, scored 0–100 %, supervised). The conformance
method extends this into a gated pipeline:

1. **Document** (Stage 1, existing) — name / type / plate / struct the function.
2. **Port** (Stage 2) — draft the OpenD2 equivalent, bottom-up (leaves first).
3. **Prove** (the gate) — mint vectors from the binary (static emulation or live
   capture), run the conformance test. `PROVEN` is applied ONLY on green.

**PROVEN is a gate, not a label.** A port with no passing vector is a hypothesis,
not verification. Never merge or tag an unproven port. A cheap model may DRAFT a
port, but the vector gate — not the model — decides correctness. Weak vectors give
false confidence, so fuzz the input space broadly and include the edge cases the
decompiler flags (0, powers of two, overflow guards).

**Supervisor stays in the loop at the PROVE step** (vector failures, ambiguous
ports, harness gaps), not the draft step. The dashboard's dual tests (headless
data + Playwright UI) verify the TOOLING; the conformance vectors verify the
PORTS — two different safety nets, don't conflate them.

**Prioritization = conformance-cheapness × game-value.** Pure leaf functions in
the seed-deterministic core first (RNG → formulas → DRLG → drops). Never port
library code (glide3x / libcrypto / bink) — use real libraries or stubs. Prove the
vertical slice (§10 milestone) before broadening.

## 15. Which binary, in what order (the per-binary drop-in strategy)

Port and prove **one binary at a time**, foundation-first, and aim each toward a
byte-compatible **drop-in replacement** the real game can load in place of the
original. Rationale: a proven drop-in makes the *real game the test harness* — the
strongest conformance signal there is — and it narrows scope hard (you replace one
binary's logic and lean on the other original DLLs for everything else).

**Order: `D2Common.dll` → `D2Game.dll` → `D2Client.dll`** (foundation → gameplay →
presentation).

- **`D2Common.dll` — FIRST (current focus binary).** Shared rules / data model /
  world generation: data tables, item generation, DRLG, stat calc, RNG, inventory.
  Everything above inherits its correctness (D2Game *and* D2Client call into it),
  so it must be proven first. Most self-contained (no rendering/net/OS coupling) →
  most feasible drop-in; ~100% documented; the deepest customization lever. RNG is
  already proven (Layer 0).
- **`D2Game.dll` — SECOND.** The server-authoritative simulation: combat, damage,
  AI, drops, quests, skill execution, the game loop. The **highest gameplay-
  customization ceiling** — to change how the game plays, you change D2Game — but
  it cannot be verified without a correct D2Common underneath it.
- **`D2Client.dll` — LAST.** Presentation: rendering, HUD, UI, input, automap.
  Hardest (coupled to the D2gfx/Direct3D/Glide backends); mostly visual → verify by
  playing, not by vectors.

**Drop-in / proxy-forwarding technique** (makes it incremental + real-game tested):
build the OpenD2 DLL exporting EVERY original ordinal; for functions not yet
ported, FORWARD to the original (e.g. `D2Common_orig.dll`); for ported+proven
functions, run OpenD2 code. Ship a working drop-in from day one (100% forwarded)
and flip functions one at a time, **testing each in the LIVE game** — the real
`Game.exe` + the other original DLLs are the harness. A binary at 100%
ported+proven = a complete drop-in replacement. The fun-doc coverage board is
tracked *per binary* (fun-doc already scopes work by `--binary`), so "% of this
binary's exports ported+proven" is the burn-down.

**ABI lock-in (honest caveat):** a drop-in must match the original's export
ordinals, calling conventions, and **byte-exact struct layouts** (the other
original DLLs share those structs) — so it is x86-Windows-only: a *verification
vehicle + Windows deliverable*, not the portable/ARM product. Reconcile by keeping
the game LOGIC portable (the `Shared/` ports) and compiling it two ways — the x86
drop-in DLL for live-game verification, and the portable OpenD2 engine for
ARM/cross-platform. Same proven functions feed both.

## 16. The D2MOO integration (don't build the drop-in from scratch)

**[D2MOO](https://github.com/ThePhrozenKeep/D2MOO)** — fork at `bethington/D2MOO`,
cloned at `c:\Users\benam\source\cpp\D2MOO` — is an MIT-licensed, byte-compatible
reimplementation of the D2 DLLs that already provides the drop-in vehicle:
- Byte-exact struct definitions with compile-time `static_assert` layout checks —
  the ABI foundation.
- Reimplemented **D2Common** (73 cpp: Units, DataTbls, DRLG, Path, Collision) +
  partial D2Game. Logic is 1.10f-derived.
- The **D2.Detours per-ordinal patching** framework (`GetPatchAction()` →
  `FunctionReplaceOriginalByPatch` / `...ByOriginal` / `Ignore`) — *this is* the
  proxy-forwarding drop-in mechanism (§15), already built.
- A `D2Common.1.13c.def` (1,211 exports) + a 1.13c patch dir + a `build-1.13c`
  config. **⚠️ CORRECTION (2026-07-04): its ordinals are SCRAMBLED, not done.**
  Function-identity decompilation proved D2MOO's `.def` ordinals do not match the
  real PD2-S12 export table for either D2Common or D2Game (e.g. `.def`
  `GameTileToClient@10110` is really `ITEMS_CheckItemTypeFilter`; the real
  `GameTileToClient` is `@10375`). The *names* are broadly right (D2MOO has real
  implementation coverage) but the ordinal *wiring* is untrustworthy. Nothing may
  be treated as verified until the harness proves it — see §17. Every 1.13c
  D2.Detours patch currently defaults to safe passthrough (0 live), which is why
  this hasn't shipped as a bug.
- doctest unit tests + static struct-layout tests.

**What D2MOO lacks — and what our factory supplies:** automated conformance against
a *specific target binary*. D2MOO's logic is 1.10f-derived; for 1.13c/PD2-S12 some
functions differ, and PD2's own changes aren't there. Our in-process oracle mints
ground-truth vectors from the REAL PD2-S12 binary and proves each D2MOO function
matches — the piece D2MOO doesn't have.

**Correction (2026-07-05):** in practice this vector-minting oracle is
**Frida**-based (`D2MOO/conformance/behavioral/`), not ghidra-mcp's `call_function`
— see §17's status note for why the pivot happened and what's proven so far via
this route. `call_function` remains ghidra-mcp's own mechanism, used for the
separate OpenD2-port-proving pipeline (§14), not for D2MOO ordinal matching.

**The unified loop** (per D2Common ordinal): mint PD2-S12 vectors via
`call_function` → run D2MOO's implementation against them → match → flip the
D2.Detours patch to use D2MOO's code, test in the live PD2 game (a proven-conformant
drop-in function); diverge → fix D2MOO's 1.13c code, re-verify. The fun-doc coverage
board tracks *"% of D2Common's 1,211 ordinals proven-conformant vs PD2-S12."*

**PROVEN 2026-07-03:** D2MOO's real `SEED_RollLimitedRandomNumber` (`D2Seed.h`) is
bit-exact with the PD2-S12 `D2Seed_Random` vectors (14/14) — the first
D2MOO-vs-PD2-S12 conformance win, validating the loop.

**Three tracks, one proven-logic source:** D2MOO = the x86-Windows drop-in DLL
(loads in the real `Game.exe`); OpenD2 = the portable/ARM engine; the conformance
factory proves both against PD2-S12. The conformance capability is contributable
back to upstream D2MOO (MIT).

## 17. Automated ordinal matching (scaling the burn-down)

**Why.** D2MOO ships ~1,211 D2Common functions (plus D2Game, etc.) with correct
*names* but *scrambled ordinals* (§16 correction). Hand-matching each one — decompile
the real function, compare behavior, assign the ordinal — is how the coord family
(5 functions) and RNG were proven, but it does not scale to ~1,900 exports across
the modules. We now hold two *callable* oracles plus Ghidra's binary-diff
primitives; combining them turns the slog into a tiered pipeline where each cheap
tier narrows candidates for the next expensive one.

**Problem statement.** For each D2MOO symbol `F_moo` (name known, real ordinal
wrong/unknown), find the PD2-S12 export ordinal whose function is *behaviorally
identical*. Emit a regenerated `.def` assigning each D2MOO symbol its **verified**
ordinal — and because it uses D2MOO's *own* symbol names, that `.def` actually links
(unlike `conformance/corrected_defs/`, which used PD2/Ghidra names and failed
1165/1172 at link time).

**The two oracles.**
- *D2MOO side* — link D2MOO's compiled `D2Common.dll` (via `D2CommonTests`/doctest);
  call any exported symbol *by name* with chosen inputs.
- *PD2-S12 side* — **Frida in-process** (`frida.attach("Game.exe")`, resolve the
  module base at runtime, call via `NativeFunction`/a register-ABI trampoline), not
  ghidra-mcp's `call_function`. See the status note immediately below for why this
  pivot happened and what's proven so far.

**Status (2026-07-05) — resolved: Frida is the working PD2-side oracle, not
ghidra-mcp's dbgeng.** ghidra-mcp's `call_function` (Mode 3) is a real, working
primitive — it proved `CalcDamageBonusByLevel` end-to-end (§14) — but driving it
*at the volume Tier 2 needs* (hundreds of candidate calls across an ordinal-matching
sweep) ran straight into dbgeng's WOW64 fragility: the anti-debug INT3 flood,
comtypes COM crashes on the engine thread, and an inability to hijack a parked
(non-current) thread. Rather than harden dbgeng further for this specific use case,
the D2MOO side of the house pivoted to **Frida**
(`D2MOO/conformance/behavioral/`): `frida.attach("Game.exe")` runs from inside the
process's own address space via Frida's injected script thread, so there is no
external debugger for PD2's anti-debug checks to detect and no dbgeng COM object to
crash. A raw-machine-code trampoline stub handles Blizzard's non-standard register
ABIs (args in EAX/ESI/EDI rather than stack or ECX/EDX); a first-call safety gate
verifies each candidate address against the reference before bulk capture (a wrong
address AVs harmlessly under Frida; a *near*-right one runs real code mid-function
and can crash the game).

Proven so far via this route (bit-exact PD2-S12 == D2MOO): the 5-function coord
family (`DUNGEON_GameTileToClientCoords` and siblings, 60 calls,
`D2MOO/conformance/behavioral/compare_fp.py`) and the whole `SEED_*` RNG family
across all 3 register ABIs (135 calls, `pd2_rng_family.json`). Data-table functions
(`DATATBLS_*`) and state-dependent combat/drop functions are the documented
frontier — the D2MOO side needs matching loaded tables / an in-game session
respectively (see `D2MOO/conformance/behavioral/README.md`, "Frontier").

`ghidra-mcp`'s `call_function` is **not deprecated** — it remains the oracle for a
different consumer: fun-doc's document→port→prove pipeline (§14), proving OpenD2's
*own* ports (not D2MOO's) against PD2-S12 one function at a time. That path is
still being hardened as of 2026-07-05 (a WOW64 exception-filter bug — stale
breakpoint-address bookkeeping after a oneshot breakpoint fires — was found and
fixed, but not yet confirmed against a live WOW64 target).

### Tier 0 — Structural fingerprint index (static, no execution)

Load **both** D2MOO's *own* compiled `D2Common.dll` **and** PD2-S12's `D2Common.dll`
into Ghidra. Fingerprint every function in each via existing ghidra-mcp primitives
(`get_bulk_function_hashes`, `find_similar_functions_fuzzy`, `bulk_fuzzy_match`):
basic-block/instruction counts, the immediate-constant set (esp. "magic" values like
the LCG multiplier `0x6AC690C5`), call-graph neighborhood, distinctive opcodes
(`IDIV`/`SAR`/SSE), arg count + calling convention. D2MOO's DLL carries its symbol
names, so a structural match yields `D2MOO_name → PD2_address → PD2_ordinal`
directly. **This is BinDiff between a build you control and the target** — a
well-trodden technique (BinDiff/Diaphora), not new research.

### Tier 1 — Structural candidate proposal

Fuzzy-match D2MOO functions ↔ PD2 functions. Distinctive functions (unique constant,
unique call-graph position) resolve *uniquely* here. Output per D2MOO symbol: a
ranked candidate-ordinal list (usually 1, sometimes a few). This prunes the
all-pairs space (1,211 × 1,172 ≈ 1.4M) to a handful each — the pruning is what makes
Tier 2 affordable.

### Tier 2 — Behavioral confirmation (the Oracle) — the **PROVEN** gate

For candidates that are **leaf/scalar** (scalar in → scalar out: RNG, coord, to-hit,
damage/defense/block, table math — identified by a signature with no pointer args):
generate *N* diverse input vectors, call `F_moo` (test harness) and the candidate PD2
ordinal (via the Frida oracle — see the status note above; ghidra-mcp's
`call_function` remains a working fallback), and require **bit-exact** across all
*N*. Bit-exact ⇒
**PROVEN**. This is the only tier that authorizes flipping a `.def` ordinal to live
(`FunctionReplaceOriginalByPatch`). It also catches structural false-positives (two
same-shape getters) for the scalar set.

**Runtime constraint (verified 2026-07-04):** the two sides of the comparison run
in DIFFERENT hosts, because D2's DLLs cannot be loaded standalone. A minimal
`LoadLibraryEx` of PD2's `D2Common.dll` (or even the base `Fog.dll`) fails with
`err=1114 ERROR_DLL_INIT_ROUTINE_FAILED` — the `DllMain`s depend on the game's
bootstrap. So:
- **PD2 side** — must call into the *running* PD2 `Game.exe`. No game ⇒ no PD2
  fingerprints. As of 2026-07-04 this runs via **Frida** (proven route, see the
  status note above); ghidra-mcp's `call_function` (Mode 3) also works but is
  WOW64-fragile at the volume this tier needs.
- **D2MOO side** — call D2MOO's functions from a test harness that *statically
  links* the compiled `D2Common` (as `D2CommonTests` does) — this is game-free.
  (D2MOO's own DLL likely fails standalone too, for the same reason.)
The driver therefore: (1) game-free — generate inputs + capture D2MOO fingerprints
via the linked harness; (2) game-required — capture PD2 candidate fingerprints via
the oracle; (3) match bit-exact. The `d2conform` / `D2CommonTests` harness does the
D2MOO-side call + compare for the coord family and RNG; the Frida agents
(`D2MOO/conformance/behavioral/`) do the PD2-side capture for those same two
families today. Still open: input generation and candidate iteration at the scale
of D2Common's ~1,200 exports, and joining the two fingerprint sets automatically —
`tier2_driver.py` in OpenD2's `Tools/d2conform/` sketches this coordination but
predates the Frida proof (it was written expecting the PD2 oracle to still be
blocked) and isn't yet wired to D2MOO's real, now-populated
`d2moo_fp.json`/`pd2_fp.json` outputs.

### Tier 3 — Adjudication for the tail

Most of D2Common takes **pointers** (`UnitAny*`, `Room*`, `StatList*`) and cannot be
fuzzed with random inputs (they need valid struct graphs). These rest on Tier-1
structural confidence only → labeled **STRUCTURAL**, never auto-live. Ambiguous or
unmatched functions fall to LLM-assisted proposal (names + plate comments +
decompilation) then manual confirm — today's process, but applied only to the
residual, not all 1,900.

### Confidence labels (drive the go-live rule)

| Label | Basis | May flip `.def` ordinal to live? |
|---|---|---|
| **PROVEN** | Tier 2 bit-exact | ✅ yes |
| **STRUCTURAL** | Tier 1 BinDiff, unconfirmed | ❌ passthrough until proven |
| **AMBIGUOUS / UNMATCHED** | needs manual work | ❌ |

This *is* the "no ordinal goes live without a passing conformance test" gate,
mechanized. The fun-doc coverage board tracks `% PROVEN / STRUCTURAL / UNMATCHED` per
binary.

### Honest limits

- The clean, fully-**PROVEN** win is the scalar-leaf subset (Layers 0/3) — which is
  also the highest gameplay value. Pointer-heavy functions get *structural*
  confidence only; behavioral proof there needs struct-graph construction (real
  future work, materially harder).
- Tier-2 throughput is bounded by the live in-process oracle's call speed (Frida
  injection, or `call_function`'s thread hijack) — run it only on Tier-1-narrowed
  candidates, batched, never all-pairs.
- Structural matching can false-positive on trivially-similar functions; Tier 2 kills
  those for scalars, and field-offset in the decompile disambiguates pointer getters.

### Build order

1. Load D2MOO's compiled `D2Common.dll` into Ghidra beside PD2-S12's; wire the fuzzy
   tools into a batch matcher → emit Tier-0/1 candidate lists + confidence.
2. A Tier-2 driver joining `D2CommonTests`-callable symbols with the Frida oracle:
   input-gen + bit-compare, seeded from the coord/RNG functions already PROVEN via
   Frida (use them as ground-truth regression anchors for the matcher itself). The
   stub at `OpenD2/Tools/d2conform/tier2_driver.py` sketches this but isn't wired to
   D2MOO's real `d2moo_fp.json`/`pd2_fp.json` outputs yet.
3. Emit the linkable `.def` + the coverage report; feed the board.

Tiers 0–1 are generic "BinDiff my build against the target binary" — reusable beyond
D2 and aligned with the ghidra-mcp generic-improvements directive.
