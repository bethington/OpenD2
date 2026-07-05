#!/usr/bin/env python3
"""Tier-1 candidate proposal: structural match between two Tier-0 fingerprint sets.

Given a `query` set (e.g. D2MOO D2Common fingerprints) and a `target` set
(e.g. PD2-S12 D2Common fingerprints), for each query entry, rank target entries
by a similarity score:

    +1.0  exact size match (within ±32 bytes; tier-0 extents are approximate)
    +0.4  instruction-count ratio within 0.85..1.18 of query
    +0.4  call-count ratio within ±1 of query
    +0.3  both have IDIV (or both don't)
    +0.3  both have SSE (or both don't)
    +0.5  set intersection of magic constants / union >= 0.5
    -0.5  missing the LCG multiplier 0x6AC690C5 when query has it (sanity)

Tiers 0-1 are "narrowing, not resolving" — accept the top K candidates per
query rather than only the best. Tier 2 (behav_match.py) proves the right one.

Usage:
    python tier1_match.py <query.json> <target.json> [-k 5]

Output: a TSV `query_dll \t query_ordinal \t rank \t target_dll \t target_ordinal \t score`
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


LCG_MULTIPLIER = 0x6AC690C5


def size_score(q: int, t: int) -> float:
    if q == 0:
        return 0.0
    ratio = t / q
    if 0.85 <= ratio <= 1.18:
        return 1.0
    if 0.7 <= ratio <= 1.4:
        return 0.5
    return 0.0


def inst_score(q: int, t: int) -> float:
    if q == 0:
        return 0.0
    ratio = t / q
    if 0.85 <= ratio <= 1.18:
        return 0.4
    return 0.0


def call_score(q: int, t: int) -> float:
    if abs(q - t) <= 1:
        return 0.4
    if abs(q - t) <= 3:
        return 0.2
    return 0.0


def const_score(q: list[str], t: list[str]) -> float:
    if not q or not t:
        return 0.0
    qs = set(q); ts = set(t)
    inter = len(qs & ts); union = len(qs | ts)
    if union == 0:
        return 0.0
    jacc = inter / union
    if jacc >= 0.5:
        return 0.5
    if jacc >= 0.25:
        return 0.25
    return 0.0


def score(q: dict, t: dict) -> float:
    qs = q["struct"]; ts = t["struct"]
    s = 0.0
    s += size_score(q["size"], t["size"])
    s += inst_score(qs["inst_count"], ts["inst_count"])
    s += call_score(qs["call_count"], ts["call_count"])
    s += 0.3 if q["has_idiv"] == t["has_idiv"] else 0.0
    s += 0.3 if q["has_sse"] == t["has_sse"] else 0.0
    s += const_score(q["constants"], t["constants"])
    # LCG sanity: query has 0x6AC690C5, target missing -> small penalty
    q_has_lcg = any(int(c, 16) == LCG_MULTIPLIER for c in q["constants"])
    t_has_lcg = any(int(c, 16) == LCG_MULTIPLIER for c in t["constants"])
    if q_has_lcg and not t_has_lcg:
        s -= 0.5
    return s


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("query", type=Path)
    ap.add_argument("target", type=Path)
    ap.add_argument("-k", type=int, default=5)
    ap.add_argument("-o", "--out", type=Path, default=None)
    ap.add_argument("--query-dll", type=str, default=None,
                    help="Substring to filter the query file (matched on dll OR dll_path)")
    ap.add_argument("--target-dll", type=str, default=None,
                    help="Substring to filter the target file (matched on dll OR dll_path)")
    args = ap.parse_args()

    qfps = json.loads(args.query.read_text(encoding="utf-8"))
    tfps = json.loads(args.target.read_text(encoding="utf-8"))
    if args.query_dll:
        qfps = [fp for fp in qfps
                if args.query_dll in fp.get("dll", "")
                or args.query_dll in fp.get("dll_path", "")]
    if args.target_dll:
        tfps = [fp for fp in tfps
                if args.target_dll in fp.get("dll", "")
                or args.target_dll in fp.get("dll_path", "")]
    if not qfps or not tfps:
        print(f"  ERROR: empty filter (q={len(qfps)}, t={len(tfps)})", file=sys.stderr)
        return 2

    rows = []
    for q in qfps:
        scored = []
        for t in tfps:
            scored.append((score(q, t), t["dll_path"], t["ordinal"], t))
        scored.sort(key=lambda r: -r[0])
        for rank, (s, dllp, ord_, fp) in enumerate(scored[: args.k], start=1):
            qname = q.get("name", "")
            rows.append((q.get("dll_path", q["dll"]), q["ordinal"], qname, rank,
                         dllp, ord_, f"{s:.2f}"))

    out_lines = ["query_dll_path\tquery_ordinal\tquery_name\trank\t"
                 "target_dll_path\ttarget_ordinal\tscore"]
    out_lines.extend("\t".join(map(str, r)) for r in rows)
    text = "\n".join(out_lines)
    if args.out:
        args.out.write_text(text, encoding="utf-8")
        print(f"  wrote {args.out}", file=sys.stderr)
    else:
        print(text)

    # Quick sanity: how many queries reached a >=1.0 score?
    high = sum(1 for r in rows if float(r[6]) >= 1.0 and r[3] == 1)
    print(f"  {len(rows)} candidates across {len(qfps)} queries; "
          f"{high} had a rank-1 score >= 1.0", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
