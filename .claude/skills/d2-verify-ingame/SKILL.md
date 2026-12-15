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
build_allegro\Debug\game.exe -w -log +basepath=C:/Diablo2/ProjectD2 +homepath=C:/Diablo2
```
Set working directory to `build_allegro\Debug` (logs write to CWD). `-w` = windowed
(pins to primary monitor at ~(80,80)); `-log` enables logging. `basepath` MUST point
at the real PD2-S12 install (`C:/Diablo2/ProjectD2`) — this project only targets
PD2-S12, not vanilla LoD or OpenD2's own bundled test data. Pointing basepath
anywhere else silently loads the wrong assets (no PD2-S12 branding, and at least
one screen — CharCreate — renders with corrupted/inverted colors under OpenD2's
bundled data due to a palette mismatch). `homepath` must point at `C:/Diablo2`
(the vanilla-LOD root, sibling of `ProjectD2`) so CharSelect finds the user's
real save games at `C:\Diablo2\Save` — `Pal-PT` (Lv92 Paladin) is the designated
primary test character. `.vscode/settings.json`'s `d2.basepath`/`d2.homepath`
already carry these values for the "D2 Debug"/"D2 Release"/"Map Viewer" launch
configs, so any of those work too.

If a build fails with `C1041: cannot open program database ... vc143.pdb`, an
orphaned `cl.exe` from an interrupted build holds the PDB — kill it
(`Stop-Process -Name cl -Force`) and rebuild.

## Capturing the screen — press F9 in-game (PREFERRED)

The game has a built-in screenshot key: **F9** dumps the exact current backbuffer
to `Screenshots/D2_<timestamp>_<counter>.png` relative to CWD (so
`build_allegro\Debug\Screenshots\` when launched per the Launch section above).
This is pixel-perfect, exact 1280x720 resolution, and has ZERO DPI/window-geometry
ambiguity — just `Read` the PNG directly. Use this for ALL render-output
verification going forward; it replaced the OS-level capture approach below, which
is now a fallback only.

To trigger it programmatically (e.g. from an automation script), send a `KEYEVENTF`
down+up for VK_F9 (0x78) to the focused game window. PrintScreen also works as a
secondary trigger but is unreliable: modern Windows' Game Bar/Snipping Tool often
intercepts it system-wide before any app sees it, and many keyboard/driver combos
never fire a KEY_DOWN for it at all (only KEY_UP).

## Capturing the screen — OS-level fallback (CRITICAL: it's a D3D surface)

Only needed now for things F9 can't show you (e.g. confirming the OS actually
delivered a click, or capturing OS-level dialogs). Window-capture / PrintWindow
CAN return black for this D3D/Allegro surface depending on driver state — prefer
monitor-region capture via .NET `Graphics.CopyFromScreen` if window-capture looks
wrong.
- The display is 125% DPI-scaled, and this creates TWO distinct coordinate
  spaces. Get them right or every click misses:
  - CAPTURE: `CopyFromScreen(64, 64, ...)` — the client area starts near (64,64)
    in the (DPI-virtualized) coordinate space PowerShell uses. The captured image
    shows the game's 1280x720 render roughly 1:1 with GAME pixels.
  - CLICK: the game's mouse space = game-render coords (0..1280, 0..720). To
    click a game feature at (gx,gy): `SetCursorPos(64 + gx*0.8, 64 + gy*0.8)`.
    (The 0.8 = 1/1.25 DPI factor.) This transform is still needed for CLICKING
    regardless of which capture method you verify with.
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
