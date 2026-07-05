---
name: d2-verify-ingame
description: >
  Launch OpenD2, drive it to the in-game world, and verify a change actually
  works by observing behavior (screenshots + server/client logs). Use after ANY
  gameplay change — a passing unit test is necessary but not sufficient; three
  real bugs this project hit (frozen-animation timer, COF-null crash, HP clobber)
  only appeared when driving the actual game. Triggers: "verify in-game", "does
  it work in the game", "launch/run the game", "screenshot the game", "test the
  change live".
---

# Verify OpenD2 in-game

Windows-only. The game is a DirectX/Allegro5 app; drive it and observe.

## Launch

```
build_allegro\Debug\game.exe -w -log +basepath=c:/Users/benam/source/cpp/OpenD2
```
Set working directory to `build_allegro\Debug` (logs write to CWD). `-w` = windowed
(pins to primary monitor at ~(80,80)); `-log` enables logging.

If a build fails with `C1041: cannot open program database ... vc143.pdb`, an
orphaned `cl.exe` from an interrupted build holds the PDB — kill it
(`Stop-Process -Name cl -Force`) and rebuild.

## Capturing the screen (CRITICAL: it's a D3D surface)

- Window-capture / PrintWindow returns BLACK (can't grab the D3D backbuffer).
  You MUST use monitor-region capture via .NET `Graphics.CopyFromScreen`.
- The display is 125% DPI-scaled, and this creates TWO distinct coordinate
  spaces. Get them right or every click misses:
  - CAPTURE: `CopyFromScreen(64, 64, ...)` — the client area starts near (64,64)
    in the (DPI-virtualized) coordinate space PowerShell uses. The captured image
    shows the game's 1280x720 render roughly 1:1 with GAME pixels.
  - CLICK: the game's mouse space = game-render coords (0..1280, 0..720). To
    click a game feature at (gx,gy): `SetCursorPos(64 + gx*0.8, 64 + gy*0.8)`.
    (The 0.8 = 1/1.25 DPI factor.)
  - DO NOT click at raw capture-image pixel offsets — capture is ~1.25x the game
    coord for in-world features. When unsure, add a temporary debug-HUD readout
    of an on-screen anchor and calibrate against it (see below).
- Bottom HUD bar (HP/MP/Lv): a 660-tall capture from (64,64) cuts it off. Use
  origin (85,82) size 1300x740 to include it.

Use the `screenshot` skill or a `CopyFromScreen` PowerShell snippet, then Read
the PNG.

## Driving the menus to in-game

Click via `SetCursorPos` + `mouse_event` (down 0x0002 / up 0x0004), calling
`SetForegroundWindow` first and settling ~500ms. Image coords (capture origin
64,64), converted to clicks with `64 + img*0.8`:
1. Trademark screen: click center ~(640,300).
2. SINGLE PLAYER: image ~(655,384).
3. Character-select OK (loads the highlighted save): image ~(1110,672).
4. Wait ~12-14s for load + NPC spawn.

Clicks sometimes miss on the first try — verify each screen with a screenshot
and retry stepwise rather than blasting the whole sequence blind. Submenu
CANCEL is at image ~(655,628); ESC may not back out.

To move/attack in-world: click a destination/target tile with the same transform.
The player stays camera-centered; monsters render at their tile offsets.

## Reading logs

- Client: `build_allegro\Debug\debug.log` (D2LOG General/Token categories).
- Engine/renderer: `build_allegro\Debug\debug_engine.log` (token decode, AnimData).
- SERVER (`D2ServerGame`): `engine->Print` is gated by log flags and usually
  NOT written. For server-only verification, add a TEMPORARY `fopen`/`fprintf`
  to a file in CWD (e.g. `s##_thing.log`), rebuild D2Server, read it, then
  REMOVE the temp logging before committing. This is the project's standard
  server-verification pattern (used for collision, stats, movement, AI, combat).

## The verification gate

A change is verified only when you have OBSERVED the intended behavior — the
right sprite/number on screen, or the right values in a log — not merely that
the game didn't crash. State what you observed. If a temp log was added, confirm
it's removed and the tree rebuilds clean before handing off.
