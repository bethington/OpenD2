# OpenD2 planning docs — read me first

OpenD2 is a **provably-faithful reimplementation of Project Diablo 2 (PD2-S12 /
1.13c base)**. The thesis: the PD2-S12 binaries are a complete, correct reference,
so **porting a function into OpenD2 and proving it against the binary is how the
analysis gets verified** — the clone and the verification are the same act.

Three artifacts, three jobs — kept separate on purpose:

| Artifact | Question it answers | Notes |
|---|---|---|
| **[IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md)** | *What do we build next, in what order, to reach a complete playable clone?* | Product roadmap. Sequences BOTH the conformable core (combat, drops, DRLG, AI) and the presentation/engine half (rendering, HUD, menus, editor, input) that conformance does not govern. |
| **[EMULATION_CONFORMANCE_PLAN.md](EMULATION_CONFORMANCE_PLAN.md)** | *How do we prove each conformable piece matches the original, with what machinery?* | Method + tooling. The `document → port → prove` pipeline, the `PROVEN` gate, oracle modes (static emulation + live capture), and the conformance factory (Ghidra tags, `@OPEND2`/`@PD2S12` links, the workbench dashboard). |
| **fun-doc dashboard / coverage board** (in the `ghidra-mcp` repo) | *Where does each function stand right now?* | Live state — documented / ported / proven, per function. Status lives here, not in the docs above, so the plans stay stable strategy. |

**Division of labor in one line:** the implementation plan is the *what/when*, the
conformance plan is the *how-proven + tooling*, the dashboard is the *live where*.
They are not redundant and are not merged — each covers something the others
cannot.
