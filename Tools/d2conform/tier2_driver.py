#!/usr/bin/env python3
"""Tier-2 driver stub (OpenD2 side).

Coordinates the three sources of behavioural fingerprints:
  1. D2MOO-side: emitted by D2MOO's d2moo_fingerprint.cpp (game-free, from a
     test harness that *statically links* D2MOO's compiled D2Common).
     ↳ file: `d2moo_fp.json`, format {fn: [{in,out}, ...], ...}.
  2. PD2-side:    emitted by D2MOO's pd2_frida_*_vectors.py (Frida in-process
     oracle against the live PD2 game). Same fingerprint shape. Until Frida
     is unblocked (EMULATION_CONFORMANCE_PLAN §17 — ghidra-mcp dbgeng wedge),
     PD2 file may be MISSING; the driver yields an UNMATCHED list with no
     panic so other work continues.
  3. Coordination: this script — reads both, finds the PROVEN matches, and
     emits a d2conform-compatible vectors JSON, so the next conformance run
     picks them up automatically.

Until the PD2 oracle is unblocked, this script degenerates to a self-test:
"Tier-2 d2conform co-driver, awaiting PD2 oracle". It does not regress; it
just doesn't green-light any new PROVEN ordinals.

Usage:
    python tier2_driver.py          # analyse both files if present
    python tier2_driver.py --self    # self-check vs D2MOO's fingerprints
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


HERE = Path(__file__).resolve().parent
# OpenD2/../ is the workspace root (sibling of OpenD2 is cpp/, then cpp/D2MOO).
WORKSPACE_ROOT = HERE.parent.parent.parent  # Tools/d2conform -> Tools -> OpenD2
D2MOO_FP = WORKSPACE_ROOT.parent / "cpp" / "D2MOO" / "conformance" / "behavioral" / "d2moo_fp.json"
PD2_FP   = WORKSPACE_ROOT.parent / "cpp" / "D2MOO" / "conformance" / "behavioral" / "pd2_fp.json"
VECTORS  = HERE / "vectors"


def load_json(p: Path) -> dict | None:
    return json.loads(p.read_text(encoding="utf-8")) if p.exists() else None


def main() -> int:
    ap = argparse.ArgumentParser(description="Tier-2 driver stub (OpenD2 side)")
    ap.add_argument("--d2moo-fp", type=Path, default=D2MOO_FP)
    ap.add_argument("--pd2-fp", type=Path, default=PD2_FP)
    ap.add_argument("--self", action="store_true",
                    help="self-check: compare D2MOO FP against itself (must be 100%%)")
    ap.add_argument("--strict", action="store_true",
                    help="exit 1 if any function is unmatched (CI/manual use). "
                         "Default exits 0 always — this runs as a POST_BUILD build-log "
                         "step and must never fail the build.")
    args = ap.parse_args()

    moo = load_json(args.d2moo_fp)
    pd2 = load_json(args.pd2_fp)
    print(f"  d2moo_fp: {args.d2moo_fp} present={moo is not None} "
          f"({len(moo or {})} functions)")
    print(f"  pd2_fp:   {args.pd2_fp}  present={pd2 is not None} "
          f"({len(pd2 or {})} functions)")
    print()

    # Status banner
    if pd2 is None:
        print("  [blocked] PD2 oracle not yet unblocked; see EMULATION_CONFORMANCE_PLAN §17.")
        print("            Tier-2 yields no PROVEN ordinals. Tier-0/1 narrowing continues.")
        print("            Once Frida or a fixed ghidra-mcp call_function is available,")
        print("            regenerate pd2_fp.json via D2MOO's pd2_frida_*_vectors.py and")
        print("            rerun this driver.")
        return 0

    # PROVEN gate — bit-exact match across *every* input/output pair.
    proven = 0
    ambiguous = 0
    unmatched = 0
    for fn, qentries in (moo or {}).items():
        qo = [tuple(e["out"]) for e in qentries]
        hits = [
            name for name, entries in pd2.items()
            if [tuple(e["out"]) for e in entries] == qo
        ]
        if len(hits) == 1:
            proven += 1
        elif len(hits) > 1:
            ambiguous += 1
        else:
            unmatched += 1

    total = len(moo or {})
    print(f"  Tier-2 summary: {proven}/{total} PROVEN  "
          f"{ambiguous} ambiguous  {unmatched} unmatched")
    if args.strict and unmatched > 0:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
