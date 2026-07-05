# Treasure-class drop capture protocol

Completes the §9.3 TODO from `docs/EMULATION_CONFORMANCE_PLAN.md`:

> "capture the output items from `ProcessTreasureClassDrop` (with `pOutputArray=0`
> they're created in-world, so you need to read the created units), so drops get
> a full input→output vector rather than input-only."

## Capture script: `Tools/d2conform/drop_capture_frida.js`

The capture is delegated to a Frida agent against the live PD2-S12 game
(Frida is the strategic pivot per the EMULATION_CONFORMANCE_PLAN §17; it
sidesteps the ghidra-mcp dbgeng/WOW64 wedge). Pseudocode:

```
onEnter:
    pUnit       = this.context.ecx         // ProcessTreasureClassDrop @ 0x6fc32380
    nDifficulty = Memory.readU8(pUnit + 0x??)
    pTreasure   = Memory.readPointer(pUnit + 0x??)  // TC struct
    seedLo      = Memory.readU32(pUnit + 0x20)        // per-monster RNG seed
    seedHi      = Memory.readU32(pUnit + 0x24)
    tc_seed     = Memory.readU32(pTreasure + 0x??)   // TC's own seed offset
    send({ event: "enter", seedLo, seedHi, tc_seed, pTreasure })
onLeave:
    // pOutputArray passed in is NULL → items are created in-world, not written
    // through the output buffer. Read the items the function spawned by walking
    // the in-game item list (covered by D2Game @ ITEMS_GenerateItemDrop
    // upstream of this call) and snapshot their UnitAny record offsets so the
    // OpenD2 port can replay them deterministically by seeding + offset.
    spawn = read_spawned_items(this.context)
    send({ event: "leave", items: spawn })
```

The captured `(seedLo, seedHi, tc_seed, treasure_struct_bytes, item_offsets)`
becomes one vector entry in `Tools/d2conform/vectors/treasureclass.json` of
the form:

```json
{
  "fn": "ProcessTreasureClassDrop",
  "in": {
    "seedLo":  "<decimal>",
    "seedHi":  "<decimal>",
    "tc":      "<hex bytes of TC struct>",
    "difficulty": <0..2>
  },
  "out": {
    "items": [
      { "unit_offset": "<hex>", "item_type": "<txt/codex id>" }
    ]
  }
}
```

## What this proves

The captured `seedLo / seedHi` is the per-monster 64-bit LCG, already PROVEN
in Layer 0 via `D2Seed_Random`. The `ProcessTreasureClassDrop` outcome for a
given seed + TC struct is therefore a **fixed output**. Once 20+ such vectors
exist spanning common TC entries (`gold`, `Normal`, `Magic`, `Set`, `Rare`,
`Unique`, `NoDrop`), the OpenD2 port in `Shared/D2TreasureClass.hpp` (next
slice) can replay each one and assert bit-exact.

## Status (2026-07-04)

The capture protocol is documented here and the JSON skeleton is committed
(empty placeholder). The actual `drop_capture_frida.js` agent is **not yet
written** — it requires:

1. Frida installed in a non-elevated venv per `D2MOO/conformance/behavioral/
   requirements-frida.txt`,
2. The capture itself run during a live game (Fallen kills → `ProcessTreasure
   ClassDrop` breakpoint hits — proven already in §9.3),
3. Snapshotting 50–100 monster kills to span the seed space.

The Tier-2 driver (`tier2_driver.py`) will pick this vector file up the moment
its first vector is appended, and the `d2conform` build target will surface
the count in the build log.
