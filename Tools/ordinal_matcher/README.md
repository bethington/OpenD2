# Ordinal Matcher — D2Common ordinal reconciliation

Implements the §17 Tier-0 (structural fingerprint) and Tier-1 (candidate-rank)
of the [emulation conformance plan](../../../docs/EMULATION_CONFORMANCE_PLAN.md).
Game-free, no Ghidra attached: runs on the raw PE files of both D2MOO and the
real PD2-S12 D2Common.dll.

The D2MOO `.def` ordinals are scrambled (§16). D2MOO's *names* are largely
correct, so the linker is fine — but the ordinal wiring was wrong, which means
a drop-in replacement can't rely on its `.def` until each ordinal is verified.
Tier 0 + 1 + 2 together correct it.

## Files

| File | Role |
|---|---|
| `tier0_fingerprint.py` | Read both DLLs' PE exports, slice each export's code bytes, decode with **capstone** (x86-32) and emit a per-ordinal structural fingerprint (size, instruction count, call count, magic-constant set, has_idiv / has_sse). Writes JSON. Requires `pip install capstone`. |
| `tier1_match.py`       | For every D2MOO export, score every PD2 export and emit the top-K candidates. Conservative scoring: a high score says "structurally similar", not "this is the one". |

**Fixed 2026-07-04:** `tier0_fingerprint.py` originally hand-rolled an opcode
byte-walk instead of using a real decoder. It didn't recognize ModRM-bearing
immediate opcodes (`0x69` IMUL r32,r/m32,imm32; `0x81` group1 r/m32,imm32) at
all, and for `0xC7` (MOV r/m32,imm32 — which *does* have a ModRM/SIB/disp
before the immediate) it wrongly assumed the imm32 started right after the
opcode byte, misreading ModRM/displacement bytes as the constant. Verified
against a real `imul eax, ecx, 0x6AC690C5` byte sequence (`69 C1 C5 90 C6 6A`):
the old walker did not extract `0x6AC690C5` at all; capstone does. Also
dropped the `has_sse` heuristic's opcode-byte-prefix check (`0x0F/0x66/0x67/
0xF2/0xF3` are ordinary opcode/prefix bytes with no SSE-specific meaning on
their own — meaningless noise) in favor of capstone's real SSE instruction
groups.

## Usage

```powershell
# 1. Fingerprint both DLLs, labelling D2MOO from its own .def
python tier0_fingerprint.py `
    "C:\Users\benam\source\cpp\D2MOO\build-1.13c\source\D2Common\Release\D2Common.dll" `
    "C:\Diablo2\ProjectD2\D2Common.dll" `
    --label "C:\Users\benam\source\cpp\D2MOO\source\D2Common\definitions\D2Common.1.13c.def" `
    -o out\fps.json

# 2. Rank candidates. D2MOO = query, PD2 = target.
python tier1_match.py out\fps.json out\fps.json `
    --query-dll D2MOO --target-dll Diablo2 `
    -k 5 -o out\candidates.tsv
```

## Output

`out/fps.json` —  {dll, dll_path, name, ordinal, rva, size, struct{}, constants[], has_idiv, has_sse} per export.

`out/candidates.tsv` — columns: `query_dll_path, query_ordinal, query_name, rank, target_dll_path, target_ordinal, score`. Top-K per query.

## Limits (deliberate)

- **Tier 1 does not resolve** — only narrows. Functions of identical shape
  (e.g. two getters) tie on these features; Tier-2 (behavioural) is the only
  tier that authors a `.def` ordinal to live.
- **Confirmed empirically (2026-07-04) even after the capstone fix:** small,
  shape-identical utility functions (e.g. coordinate transforms like
  `DUNGEON_GameTileToClientCoords`) still do not resolve at Tier 1 — the
  known-correct PD2 ordinal for `GameTileToClient` (10375, per §16) is absent
  from its top-5 candidates. This is a scoring/feature-richness ceiling (size,
  inst/call counts, IDIV/SSE flags, and a constant-set Jaccard can't
  distinguish a dozen near-identical small getters), not a decoding bug — a
  real decoder can extract the byte-level facts perfectly and still tie on
  them. Don't treat a clean Tier-0/1 run as validating a specific ordinal for
  these functions; only Tier 2 (behavioral) or Ghidra's richer call-graph
  features can. This is the honest state of the pipeline as of the fixes
  above — Tier 2 is not yet wired up to close this gap.
- The constant-set `0x1000` filter skips small immediates; configurable if the
  recall drops too low for the D2Game sweep.
- This is **not** a Ghidra replacement — when Ghidra can run alongside the
  caller, use the richer ghidra-mcp tools (`get_bulk_function_hashes`,
  `find_similar_functions_fuzzy`). Tier 0/1 here is the game-free fallback
  per the workspace setup.
