# OpenD2 — Full Implementation Plan

Goal: a feature-complete, playable Diablo 2 (PD2-S12 / 1.13c base) on the OpenD2
engine — single player first, TCP/IP multiplayer second. No Battle.net, no BINK
cinematics (legal constraints, per README).

Method: every gameplay system below has a fully documented reference
implementation in the Ghidra `diablo2` project (`/Mods/PD2-S12/` binaries;
D2Common.dll 100% documented, D2Game.dll 99.8%, D2Client.dll 99.5%). Function
plate comments contain algorithm steps, parameter docs, and struct layouts.
For the seed-deterministic core (RNG, formulas, DRLG, drops), ports should be
proven against the original via emulation — see
[EMULATION_CONFORMANCE_PLAN.md](EMULATION_CONFORMANCE_PLAN.md).
The workflow for each slice is:

1. Decompile the relevant reference functions (named below) via ghidra-mcp.
2. Port the *algorithm* (not the code) into OpenD2 style — no STL in engine
   code, bounded allocations (embedded ARM is a downstream target).
3. Verify in-game (or via `+mapviewer` / `d2s_parser`) before the next slice.

Slice numbers S00–S10 match the references already in code comments
(`D2ServerGame.hpp:10`, `D2ServerGame.cpp:134,149,188,235,304`,
`D2World.hpp:101`, `D2Client.cpp:322`). Done: **S00 skeleton, S01 token
rendering, S02 click-to-move.**

**Scope & how this fits (2026-07-03).** This is the product *roadmap* — the order
systems get built to reach a complete, playable clone. It covers two kinds of
work with different verification:

- **Conformable core** (combat, drops, DRLG, AI, stats): ports that must match
  the binary bit-for-bit. These are *gated* by
  [EMULATION_CONFORMANCE_PLAN.md](EMULATION_CONFORMANCE_PLAN.md) — a slice here
  isn't done until its port is `PROVEN` against vectors minted from the original.
- **Presentation / engine** (rendering, HUD, menus, editor, input, Allegro):
  verified visually/behaviourally, NOT by conformance vectors. This half lives
  only here; the conformance plan deliberately does not govern it.

Per-function *status* (documented / ported / proven) now lives in the fun-doc
**dashboard coverage board**, not in this file, so this plan stays stable
strategy. The ✅ DONE markers below are the phase-level record; the dashboard is
the live per-function truth.

**Binary order.** The conformable core is tackled **one binary at a time,
foundation-first: `D2Common.dll` → `D2Game.dll` → `D2Client.dll`**, each driven
toward a byte-compatible drop-in replacement — see
[EMULATION_CONFORMANCE_PLAN.md](EMULATION_CONFORMANCE_PLAN.md) §15. The slice list
below (a feature/experience sequence) and the binary order are complementary: a
slice pulls in whatever functions it needs from the current focus binary.

---

## Phase 1 — Animated world & simulation foundations (S03–S07)

### S03 — Full unit animation  ✅ DONE (2026-07-02)
Replace the player marker with real COF/DCC composited, mode-driven animation.
Implemented and verified in-game (Paladin idle + walk in Rogue Encampment):
- Composited multi-layer character token now renders for idle **and** walk; the
  yellow marker is a fallback only when a decode yields no frames
  (`D2World.cpp` DrawUnits).
- **Frame-timing fix**: `AllegroRenderObject::AdvanceAnimation()` uses a
  fixed-timestep accumulator that carries partial-frame remainder between
  draws. The old code discarded it, freezing animation whenever render FPS
  exceeded animation FPS (`Renderer_Allegro.cpp`).
- **Faithful frame rates from AnimData.d2**: speed/256 frames per 25 Hz tick
  (from D2Common `ANIM_AdvanceFrame`, 8.8 fixed point). Verified TN idle =
  12.5 fps (speed 128), TW walk = 28.1 fps (speed 288) — matches game data.
  Lookup via new `editor_bridge_get_anim_info(basePath,...)` in
  `EditorCompat/editor_globals.c`.
- **Town-aware mode switching**: walk in town uses TW, idle uses TN; the client
  now resets mode to TN/NU on the stop packet (`D2Client_Packets.cpp`).
- Per-mode composite cache (decode once per mode); animation finished/frame
  callbacks implemented (were TODO stubs at `Renderer_Allegro.cpp:1074`).
- **Windowed multi-monitor fix**: pin the display to the primary monitor after
  create (`Window_Allegro.cpp`) — it was opening off-screen on negative-coord
  layouts.
- **Known follow-ups (deferred, documented in code):**
  1. **8-way facing** — the facing vector is computed and stored
     (`SetAnimationDirection`, `MapScreenDirToDcc` in `D2World.cpp`), but the
     engine's `DCCReference::LoadSingleDirection` hardcodes direction 0 and its
     per-direction cache returns already-decoded data without re-firing the
     decode callback, so only direction 0 is capturable. Wire per-direction
     decode there, then re-enable the dirty flag in `SetAnimationDirection` and
     switch the cache key back to `m_tokenDirection`.
  2. **EditorLib duplicate globals** — `EditorLib` is statically linked into
     both `game.exe` and `D2Client.dll`, so each has its own `glb_config`/
     `glb_ds1edit`. Worked around for AnimData by passing basepath in; consider
     making EditorLib a shared lib or moving its globals behind one owner.
- Ghidra ref used: D2Common `ANIM_AdvanceFrame` (0x6fd82460), `ANIM_GetFrameData`
  (0x6fd82770), `PATH_CalcDirectionFromDelta` (0x6fd8e230).

### S04 — Collision map + A* pathfinding  ✅ DONE (2026-07-02)
Server-side walkability grid built from DT1 subtile flags; A* pathfinding
replacing straight-line movement. Implemented and verified in-game (Paladin
routes around obstacles in Rogue Encampment — A* returned an 8-step path for a
4-tile gap, a clear detour; collision grid 57x41, 487/2337 tiles walkable).
- **Engine**: `DT1BlockInfo` now carries `subtileFlags[25]` (5x5 subtile
  collision, bit 0x01 = block walk), populated in `DT1::GetBlockInfo`
  (`Engine/DT1.cpp`, `Shared/D2Shared.hpp`).
- **New `Modcode/Server/D2ServerCollision.{hpp,cpp}`**: loads the level's DS1 +
  DT1s via the engine import table (mirroring the client's `LoadDT1sForLevel`),
  builds a per-tile walkability grid (blocked if: no floor / floor center
  subtile blocks / a wall tile with any block-walk subtile occupies it), and an
  8-direction A* (10/14 integer costs, octile heuristic, corner-cut
  prevention, nearest-walkable retarget). Plain arrays, no STL (ARM-bounded).
- **`D2ServerGame`**: builds the grid on init, spawns the player on a snapped
  walkable tile (map center = town entry), replaces straight-line movement with
  path-following. Straight-line-with-collision fallback keeps movement working
  if no path is found.
- **Known follow-ups (documented in code):**
  1. **Tile resolution, not subtile** — this slice keeps the existing tile
     coordinate system and reduces each tile to one walkable bit. Subtile-
     resolution movement (D2's native 5x5) is a later slice; it requires
     migrating the unit coordinate system (packets, client interp, camera).
  2. **Collision semantics unverified vs Ghidra** — the GUI was closed during
     this slice so the DT1 subtile-flag bit meanings and D2's exact path cost
     model were taken from the file-format convention (0x01 = block walk), not
     confirmed against `COLLISION_*`/`PATH_*`. 20% walkable may be slightly
     over-blocking; tune the reduction rule against Ghidra when available.
  3. **Collision only for the local player** — monsters get path-following in
     S10; the per-player path buffer generalizes to per-unit then.
- Ghidra refs (targets for the verification/refinement pass): D2Common
  `PATH_FindOptimalPath_BidirectionalAStar` (0x6fd68830), `PATH_CalcPathToCoords`
  (0x6fd815e0), `COLLISION_GetUnitSize` (0x6fd80f80),
  `InitializeTileCallbacksForPathfinding` (0x6fd93100).

### S05 — Monster/NPC unit creation  ✅ DONE (2026-07-02)
Spawn town NPCs; idle animation, no AI yet. Implemented and verified in-game —
4 Act 1 town NPCs (Warriv, Akara, Gheed, Cain) render as idle sprites in the
Rogue Encampment, each with its own AnimData rate (12.5 / 25 / 9.4 / 17.2 fps).
- **Server** (`D2ServerGame.cpp`): `SpawnTownNPCs()` creates the NPCs as monster
  units on walkable-snapped tiles; `SendNPCAssignments()` sends `ASSIGNNPC`
  (0xAC) once (~1s in, after the local client game exists).
- **Client**: `ProcessAssignNPC`→`AddNPC` already created the units; extended
  `EnsureUnitRender` to build a `TOKEN_MONSTER` from the class id and
  `DrawUnits` to draw all monster units (new `D2UnitList::GetUnitsOfType`).
  Monster tokens render through the S03 pipeline without a COF (frame count
  comes from the DCC; e.g. `data\global\monsters\WA\TR\WATRlitNUHTH.dcc`).
- **Shared**: new `Shared/D2TownNPCs.hpp` table (class id → token/tile), used by
  both sides.
- **Known follow-ups (documented in code):**
  1. **Synthetic class ids** — `monstats.txt` is not yet parsed into the data
     tables, so `D2TownNPCs.hpp` uses a small hardcoded class-id→token/pos
     table. Load monstats.txt (extend `DataTables.cpp`) to drive real
     class ids, stats, and token lookup, then retire the table.
  2. **Hardcoded approximate positions** — real NPC placement comes from the
     DS1 preset/objects; wire that when object placement lands (S20).
  3. **Limited NPC set** — only NPCs with a single-layer NU-idle DCC are listed
     (Charsi/CR etc. need multi-component COF-driven composition); add once COF
     loading for monsters is verified.
- Ghidra refs (for the monstats/stat-driven pass): D2Game
  `MONSTER_CreateFromRecord` (0x6fc67cf0), `MONSTER_SpawnMonsterInstance`
  (0x6fc47130), `MONSTER_ActivateRoomMonsters` (0x6fc4cb80).

### S06 — Unit interaction  ✅ DONE (2026-07-02)
Click-on-unit targeting: NPC select/highlight + interaction round-trip.
Implemented and verified in-game — hovering Warriv shows a name label + hover
ring; clicking selects him (yellow ring), walks the player over, and the
"Talking to Warriv" status appears from the server NPCINFO ack.
- **Client hit-testing** (`D2World.cpp`): `PickUnit(screenX,screenY)` returns
  the monster/NPC under the cursor (humanoid box above the tile feet-anchor);
  `UpdateHover` runs each frame from `D2Client.cpp`. Hover/selected units draw a
  feet ellipse + name label (`D2_GetTownNPCName`).
- **Click → interact** (`D2Client.cpp`): clicking an NPC selects it, sends
  `WALKCOORD` to approach, and `D2CPACKET_INTERACT` (0x13:
  actorType+actorId).
- **Server** (`D2ServerGame.cpp` INTERACT case): finds the target and replies
  with `D2SPACKET_NPCINFO` (0x27). **Client** `ProcessNPCInfo` resolves the name
  and shows the transient "Talking to <name>" status — so the message is a
  genuine round-trip indicator (local highlight proves picking; the message
  proves the server cycle).
- **Known follow-ups:**
  1. **No dialog/vendor UI yet** — interaction just acks + shows a status. Talk
     trees, vendor/gamble/repair windows are S21.
  2. **Interact fires on click, not on arrival** — the player walks to the NPC
     but INTERACT is sent immediately; gate it on adjacency when the walk-to-
     interact state machine lands.
  3. **Monster (hostile) selection** — hit-testing is generic, but only NPCs
     have names/interaction; hostile-target selection comes with combat (S11).
- Ghidra refs (for faithful hit-testing + dialog): D2Client unit-under-cursor
  pick, D2Game interaction/NPC-menu handlers, `D2SPACKET_NPCINFO` layout.

### S07 — Stats from saves  ✅ DONE (2026-07-02)  — completes Phase 1
Populate the player unit from the `.d2s` instead of hardcoded defaults.
Verified in-game: HUD shows Lv94 HP 1307/754 MP 338/201 sourced from the live
unit; server log confirmed its authoritative unit synced to
Lv94 HP1307/754 STR163 DEX211 VIT176 ENE15 gold=18364.
- The `.d2s` stat block was already parsed (`D2Client_SaveParse.cpp` →
  `cl.currentSave.extended`) and the character screen already displays it, so
  the gap was the *unit* carrying real stats.
- `D2UnitStrc` gains str/dex/vit/energy/gold. The client fills its player unit
  from the save (`D2Client_ApplySaveStatsToPlayer`) and syncs to the server via
  new `D2CPACKET_SETCHARSTATS` (0x5A); the server adopts them into its
  authoritative unit, replacing the `CreatePlayer` placeholders. The in-game
  HUD (`IngameMain`) now reads HP/mana/level from the live unit.
- **Known follow-ups:**
  1. **Not a full StatList yet** — this is a flat stat copy, not the base +
     item/buff modifier-chain system (`STAT_*` mod chains). Build the real
     StatList when items/buffs need derived stats (S15/S28); `maxHP` here is the
     save's base value (item life bonuses aren't recomputed, so current can
     exceed shown max, as in the raw save).
  2. **Client→server sync is backwards vs retail** — real D2 is server-
     authoritative (server reads the save, pushes stats to the client). This
     bridge fits OpenD2's current client-reads-save flow; invert it when the
     server owns save loading. D2BitReader is client-only today.
  3. Ghidra unavailable this slice — `STATS_DecodeSaveStat` (0x6fd79d90) /
     itemstatcost-driven behavior not cross-checked; the CSvBits widths come
     from the working client parser.
- Ghidra refs (for the full StatList): D2Common `STAT_*`/`STATS_*` (161 fns),
  `STATS_DecodeSaveStat` (0x6fd79d90), `STAT_FreeStatListModChain`.

## Phase 2 — A living, dangerous world (S08–S12)

### S08 — Server event queue  ✅ DONE (2026-07-02)  — starts Phase 2
Timed events drained by the 25 FPS loop instead of per-frame polling.
Verified: one-shot events fire on their tick and recurring events reschedule at
a precise 10-tick cadence per unit.
- New `Modcode/Server/D2ServerEventQueue.{hpp,cpp}`: bounded fixed-array queue
  (no STL; ARM), `Schedule(fireTick,type,unitId,param)` + `PopDue(currentTick)`
  (earliest-due linear scan). `D2ServerGame::Tick` drains all due events;
  `DispatchEvent` routes by type.
- Converted the ad-hoc `frame==25` NPC announce into a scheduled
  `D2SEVT_ANNOUNCE_NPCS` event; each NPC gets a recurring `D2SEVT_MONSTER_THINK`
  (staggered `30+i*3`, reschedules `+10`) — the AI heartbeat S10 fills in,
  matching the original's ~10-tick AI cadence (`MONSTER_UpdateAI`).
- **Known follow-ups:** linear-scan `PopDue` is O(N) — swap for a binary heap if
  event counts grow (skills/missiles/quests). Player movement + NPC announce are
  the only non-think users so far; migrate more per-frame work onto the queue as
  slices land.
- Ghidra refs: D2Game `GAME_RescheduleMonsterAIEvent`,
  `MONSTER_ScheduleSpawnEvents` (0x6fc57e20).

### S09 — Server-authoritative movement  ✅ DONE (2026-07-02)
Server-driven monster movement with smooth client interpolation. Verified:
NPCs idle-wander (server picks a nearby walkable tile, drives the unit tile by
tile), the client renders them walking smoothly, and the game is stable
(43 moves in a stress test at a raised wander rate).
- **Server** (`D2ServerGame.cpp`): `MonsterThink` (the S08 event) gives idle
  NPCs a ~15% chance to pick a nearby walkable tile; `StartMonsterMove` sends
  `NPCMOVECOORD` and `UpdateMonsters` steps each walking monster one tile/tick
  (collision-checked), `StopMonster` sends `NPCSTOP` on arrival/block. Uses
  straight-line moves so the server step and the client dead-reckon stay in
  sync (curved A* paths for monsters come with S10 via per-path-node sends).
- **Client** (`D2World.cpp`): per-monster interpolation (`UnitRenderInfo`
  `fDrawTileX/Y`) dead-reckons toward the server's target while walking and
  snaps on stop; the walk-mode DCC animates via the existing token pipeline.
- **Crash fixed (real bug):** `ITokenReference::GetNumberOfDirections/Frames`
  dereferenced a null COF for COF-less monster/NPC tokens (many ship DCC-only).
  Now null-safe (defaults 8 dirs / 1 frame); monster facing also avoids the COF
  query and uses a fixed 8-direction remap (decode is direction-0 only per S03).
- **Known follow-ups:** velocity is a flat 1 tile/tick (run + `monstats`/charstats
  Speed columns are a data-table follow-up); monster moves are straight-line
  (A*-path sends with real AI in S10); the town-NPC wander is a movement demo —
  S10 makes town NPCs static and hostile monsters chase.
- Ghidra refs: D2Common `PATH_StepUnitAlongPath`, `AdvanceUnitPathStep`
  (0x6fd5d820), `PATH_SetVelocityFromDirection`.

### S10 — Monster AI  ✅ DONE (2026-07-02)  — ported from Ghidra MONSTER_UpdateAI
Per-monster AI in the `MonsterThink` event (S08). Verified in-game: a hostile
test Fallen acquires the player, A*-chases around town obstacles (a 4-node path
took it from dist 4 to adjacent), holds when adjacent, and correctly can't
path through walls; it renders as the red Fallen sprite next to the player.
- **Ported from D2Game `MONSTER_UpdateAI` (0x6fc39662):** acquire target; if in
  range, **80%** roll (< 0x50) to engage = walk toward it (per
  `MONSTER_ProcessUnitTargetDistance` mode-2 walk); if no target, **20%** roll
  (< 0x14) to wander; reschedule +10 ticks. `ServerRand` now uses D2's monster
  LCG multiplier **0x6AC690C5**. The 30% adjacent attack-transition is stubbed
  for S11 combat.
- **A* chase** (`D2ServerGame.cpp`): hostiles pursue via `D2ServerCollision`
  A* (new per-monster path storage), `UpdateMonsters` walks one node/tick and
  streams `NPCMOVECOORD` per node (client dead-reckons each adjacent tile, so
  curved paths stay in sync). Town NPCs are non-hostile → static (S09 wander
  removed for them). New `bHostile` in `Shared/D2TownNPCs.hpp` + a Fallen entry.
- **Known follow-ups:** per-monster seeded RNG (D2 keys off `UnitAny.dwSeed2`);
  aggro range is a fixed 18 (monstats has it); no unit-unit collision yet (the
  player can walk onto a monster); attack/damage is S11; per-tick node packets
  don't scale to many monsters (batch/whole-path send later); the Fallen is a
  test vehicle until real monsters arrive with DRLG (S18).
- Ghidra refs: `MONSTER_UpdateAI` (0x6fc39662),
  `MONSTER_ProcessUnitTargetDistance` (0x6fc36970), `FindValidTargetUnit`,
  `MONSTER_ProcessAIState` (0x6fc3e640).

### S11 — Combat: attack, damage, death  ✅ DONE (2026-07-02)
Melee combat both ways. Verified in-game: clicking the hostile Fallen attacks
it (2 hits killed it; it vanishes), the Fallen attacks the player (HP 1307→1304
in the HUD), and the character survives.
- **D2 to-hit** (`CalcHitChance`, `D2ServerGame.cpp`): the canonical
  `100·2·AR/(AR+DEF)·alvl/(alvl+dlvl)` clamped [5,95]. Verified extremes: the
  level-94 Paladin (AR 1055 vs DEF 15) → 95% clamp; the Fallen (AR 80 vs DEF 52,
  huge level gap) → 5% clamp.
- **Attack flow**: `INTERACT` on a **hostile** monster sets the player's attack
  target (vs the NPC talk path); `UpdateCombat` attacks on an 8-tick cadence
  when adjacent (the S06 click-walk closes the gap, the S10 chase keeps it
  there). Monsters attack via the S10 30% adjacent roll. `ResolveAttack` rolls
  to-hit then applies damage; death → `KillMonster` (REMOVEOBJECT + placeholder
  XP). Player life syncs via `LIFEMANA` (0x95).
- **Fixed a real pre-existing bug:** `PLAYERSTOP`'s "life" is a lossy BYTE, and
  the client set `dwHP = nLife` from it — so once the HUD read HP from the unit
  (S07), stopping after a move clobbered 1304 HP to `1304 & 0xFF >> 8 = 0`.
  Life is now authoritative via LIFEMANA/SETCHARSTATS; movement packets no
  longer touch `dwHP`.
- **Known follow-ups:** damage is a placeholder (weapon/`monstats` min-max +
  str/ED is S13–S15); AR/DEF/HP for the Fallen are fixed (monstats data table);
  no block/dodge/resistances yet; no attack/gethit/death **animations** (the
  Fallen just vanishes — send A1/GH/DT modes for polish); player death is a
  later slice; XP is a flat +5 (monstats XP award + level-up curve later).
- Ghidra refs: `COMBAT_ProcessDamage` (0x6fcfe0c0, death is event-scheduled at
  frame 74 — fits the S08 queue), `COMBAT_ExecuteWeaponCombatAction`
  (0x6fcc2c40), `MONSTER_UpdateAI` attack transition.

### S12 — Life/mana/HUD wiring
Real orbs, belt potion rows, death/respawn flow. The IngameMain panel exists;
wire it to server stats.
- OpenD2: `Modcode/Client/UI/Panels/` (IngameMain, CharacterScreen).

## Phase 3 — Items & loot (S13–S16)

### S13 — Item units & ground drops
Item unit type, ground placement, pickup/drop, cursor item, inventory grid
placement rules.
- Ghidra: D2Game `ITEMS_CreateItemUnit`, `ITEMS_DropItemToGround` (0x6fc911d0),
  `ITEMS_DropItemAtUnitPosition` (0x6fcf2d90); D2Common
  `DRLG_CheckItemCanBeDroppedAtLocation` (0x6fd856e0), INV_* grid functions.

### S14 — Treasure classes & drop generation
TC recursion, NoDrop, gold, quality selection (magic/rare/set/unique per PD2
rates).
- Ghidra: D2Game `ITEMS_GenerateItemDrop` (0x6fc31a70 — decompiled, 33-dword
  creation descriptor documented), `TREASURE_PickItemsFromTC` (0x6fcea760),
  `TREASURE_GetRandomItem`, `ITEMS_DropRandomItemForMonster`,
  `TREASURE_ProcessChestMsfLootDrop` (chests).

### S15 — Affixes, item stats, equipping
Magic prefix/suffix rolls, item StatList integration, equip slots affecting
player stats, item requirements. Item tooltips client-side.
- Ghidra: D2Common ITEMS_ affix generation + itemstatcost application;
  D2Client tooltip builders.

### S16 — Save round-trip for items
Serialize inventory/equipment back to `.d2s` (bit-packed item format).
Character progress persists.
- OpenD2: extend `Tools/D2SaveParser` into shared read/write.
- Ghidra: D2Common `STATS_DecodeSaveStat` inverse, D2Game save-write path.

## Phase 4 — Leaving town: DRLG (S17–S20)

### S17 — Preset-level completion + level links
All Act 1 preset areas loadable; level-to-level warps (town ⇄ Blood Moor edge
transitions), room activation/deactivation around players.
- OpenD2: `Modcode/Common/DRLG_Main.cpp` (58 lines), `DRLG_DS1.cpp` (40 lines),
  `Modcode/Client/D2Client.cpp:425` (preset-only restriction).
- Ghidra: D2Common `DRLG_CreateLevel` (0x6fd7d9b0, 24 xrefs),
  `DRLG_GenerateLevelByType` (0x6fd7e360 — decompiled: type 1 maze / 2 preset /
  3 outdoor; RNG = act seed + levelId, hi 0x29A), `DRLG_GenerateActAreas`,
  room lifecycle (`DRLG_SetupRoomGridData`, `ROOM_CalculateSpawnPositions`).

### S18 — Maze DRLG (type 1)
Act 1 dungeons: Den of Evil, Caves, Catacombs, Tower, Jail, Barracks.
- Ghidra: `DRLG_GenerateMazeLevelComplete` (0x6fd61bf0),
  `DRLG_CreateMazeRoomWithExit` (0x6fd5f000, 26 xrefs),
  `DRLG_ExpandMazeRoomsRandomly` (0x6fd60160),
  `DRLG_GenerateLinearRoomPath` (0x6fd602f0), per-area layouts
  (`DRLG_GenerateCatacombsExitLayout`, `DRLG_GenerateAct1DungeonLayout`,
  `DRLG_GenerateTowerExitLayout`).

### S19 — Outdoor DRLG (type 3)
Blood Moor → Cold Plains → ... overworld generation with border stitching.
- Ghidra: `DRLG_InitializeOutdoorLevelAndGenerateRooms`,
  `DRLG_GenerateOutdoorPlacement` (0x6fd65a80),
  `DRLG_GenerateTownExitRooms`, `DRLG_ProcessAct1OutdoorPresets`,
  `DRLG_GenerateOutdoorExitLayout`.

### S20 — Objects & interactables
Doors, chests, shrines, waypoints, stashes, portals. Object units from
objects.txt with modes and operate functions.
- Ghidra: D2Game OBJECTS_ family; D2Common object record accessors.

## Phase 5 — Act 1 playable end-to-end (S21–S24)

- **S21 — NPCs full function:** vendor inventories (buy/sell/gamble/repair),
  hireling hire. Ghidra: D2Game NPC_/HIRELING_ (`MONSTER_GetHirelingDataField`).
- **S22 — Quests:** event-driven quest engine (hash table + quest events), Act 1
  quest line (Den → Andariel). OpenD2 `Panels/QuestLog.cpp:90` shell exists.
  Ghidra: D2Game QUEST_ (278 functions: `QUEST_HandleQuestEvent`,
  `QUEST_ActivateTargetForUnit`, quest hash table).
- **S23 — Waypoints + TPs:** waypoint UI/state, town portal books/scrolls.
- **S24 — Automap:** the Automap panel exists as a shell; render explored rooms.
  Ghidra: D2Client AUTOMAP_ family.

Milestone: **kill Andariel, take the waypoint, save & exit, restore.**

## Phase 6 — Skills & classes (S25–S28)

Biggest system (387 SKILLS_ functions in D2Game). Order:
- **S25 — Skill framework:** skill trees, skill points, srvdofunc/cltdofunc
  dispatch tables, mana costs, cooldowns. SkillTree panel exists as shell;
  skill-select packet TODO at `D2Input.cpp:66`.
- **S26 — Missiles:** missile units, trajectories, collision
  (missiles.txt). Ghidra: D2Game MISSILE_ family.
- **S27 — Class skills in waves:** melee/passive first (Barbarian, Paladin
  auras), then casters (Sorceress), summons (Necromancer), hybrids
  (Amazon/Assassin/Druid shapeshift). PD2 skill balance applies.
- **S28 — States/buffs/curses:** state system driving stat mods + overlays
  (states.txt). Ghidra: D2Common STATES_ family,
  `MONSTER_ApplyStateEffect` (0x6fc366d0).

## Phase 7 — Acts 2–5 + difficulties (S29–S32)

Content scale-out on finished systems: act-specific DRLG generators (already
named per-act in Ghidra: `DRLG_GenerateHaremExitLayout`,
`DRLG_GenerateAct3DungeonLayout`, `DRLG_GenerateAct4BossLayout`,
`DRLG_ProcessAct5OutdoorPresets`), act bosses (`MONSTER_HandleBossSpawn`,
`DRLG_PlaceActBossPresets`), act quests, Nightmare/Hell (difficulty columns in
TXT), Horadric Cube recipes (cubemain.txt), runewords (PD2 set), sets/uniques,
corpse recovery, hardcore flag.

## Phase 8 — Multiplayer (S33–S35)

- **S33 — Fix TCP/IP join:** the stall on loading (README known issue);
  handshake/level-sync sequencing. FIXMEs in
  `Modcode/Client/D2Client_Packets.cpp:61,188,504`. Ghidra: D2Net.dll,
  D2Game join sequence, `Shared/D2Packets.hpp` already mirrors retail enum.
- **S34 — Multi-client sim:** unit visibility scoping per room, delta updates,
  8-player scaling (Engine/Network.cpp already supports 8 sockets),
  players-X difficulty scaling.
- **S35 — Trade/party/chat:** trade window, party panel
  (`D2Input.cpp:71` TODO), chat (ChatPanel exists).

## Parallel track — Engine & editor (any time)

- **E1 — PL2 colormapping** (`Engine/Palette.cpp:30`): correct lighting,
  translucency, gamma. Reference: D2gfx/D2Client palette pipeline; the
  editor's D2CMP-derived blend modes in `reference/d2-ds1-edit/` docs.
- **E2 — Editor overlay completion** (active branch): F12 toggle
  (`D2Input.cpp:274`), ImGui layer toggles/tile selection
  (`Renderer_Allegro.cpp:1245-1262`), then in-game DS1 editing round-trip.
- **E3 — GraphicsManager cleanup:** leak at `GraphicsManager.cpp:1000`,
  unimplemented branches; texture atlas/cache budget (ARM headroom).
- **E4 — Audio completeness:** positional/environment sound events
  (sounds.txt), music transitions per level.
- **E5 — Docs refresh:** README/CONTRIBUTING still say SDL2; update to
  Allegro 5, document module architecture and this plan.
- **E6 — CI + smoke test:** headless boot-to-town test to keep slices from
  regressing; `d2s_parser` round-trip test.

## Explicit non-goals

- Battle.net protocol/realms (legal).
- BINK video playback (legal) — Cinematics panel stays disabled.
- Vanilla 1.10/1.14 compatibility — PD2-S12 (1.13c base) is the only target.

## Sizing (rough, sequential)

| Phase | Slices | Relative effort |
|---|---|---|
| 1 Foundations | S03–S07 | ██ |
| 2 Monsters/combat | S08–S12 | ██ |
| 3 Items/loot | S13–S16 | ███ |
| 4 DRLG | S17–S20 | ███ |
| 5 Act 1 complete | S21–S24 | ██ |
| 6 Skills | S25–S28 | ████ |
| 7 Acts 2–5 + difficulty | S29–S32 | ████ |
| 8 Multiplayer | S33–S35 | ██ |

Skills (Phase 6) and content scale-out (Phase 7) dominate. Everything through
Phase 5 is the critical path to "it's a real game"; the milestone gate is
killing Andariel with saves persisting.
