#!/usr/bin/env python3
"""Tier-0 ordinal fingerprint indexer (static, game-free).

Walks the PE export directory of a 32-bit DLL, slices each export's code bytes
between its export-RVA and the next export's RVA (PE exports are not always
contiguous in memory; the next lower RVA defines the function's rough extent
in practice for hand-export tables), and emits a per-ordinal fingerprint:

    {
      "ordinal": int,
      "rva":      "0x... ",
      "size":     int,
      "struct":   { "bb_count": int, "inst_count": int,
                    "ret_count": int, "call_count": int },
      "constants": ["0x6AC690C5", ...],   # immediate operands >= 0x1000
      "has_idiv":  bool,
      "has_sse":   bool,
      "arg_count": int   # heuristic from stdcall-pop / arg-setup bytes
    }

These structural features let Tier-1 prune candidates before Tier-2 (which is
throughput-bound on the in-process call_function oracle) without touching Ghidra
or the live game. See EMULATION_CONFORMANCE_PLAN §17.

Usage:
    python tier0_fingerprint.py <path-to-dll> [path-to-dll ...] [-o out.json]
                                [--label path-to.def]

Output: a JSON array of {dll, ordinal, name, rva, size, ...} entries. Cross-
binary matching is the consumer's job (e.g. via `tier1_match.py`).
"""
from __future__ import annotations

import argparse
import json
import re
import struct
import sys
from pathlib import Path

import capstone
from capstone.x86_const import (
    X86_GRP_SSE1, X86_GRP_SSE2, X86_GRP_SSE3, X86_GRP_SSE41,
    X86_GRP_SSE42, X86_GRP_SSE4A, X86_GRP_SSSE3, X86_OP_IMM,
)

# Earlier version hand-rolled an opcode byte-walk instead of a real decoder.
# It didn't recognize ModRM-bearing immediate opcodes (0x69 IMUL r32,r/m32,imm32;
# 0x81 group1 r/m32,imm32) at all, and for 0xC7 (MOV r/m32,imm32, which DOES have
# a ModRM/SIB/disp before the immediate) it wrongly assumed the imm32 started
# right after the opcode byte -- misreading ModRM/displacement bytes as the
# constant. This is exactly how the LCG multiplier 0x6AC690C5 (an IMUL operand
# in SEED_GetRandomValue) got extracted as garbage (0x0A95C069): the walker
# never even recognized 0x69 as an immediate-bearing opcode, so it drifted
# byte-by-byte through the ModRM/immediate bytes and coincidentally re-aligned
# on an unrelated 4-byte window. A real decoder (capstone) has no such
# alignment risk. See ordinal_matcher/README.md.
_SSE_GROUPS = {X86_GRP_SSE1, X86_GRP_SSE2, X86_GRP_SSE3, X86_GRP_SSE41,
               X86_GRP_SSE42, X86_GRP_SSE4A, X86_GRP_SSSE3}
_IDIV_MNEMONICS = {"idiv", "div"}
_RET_MNEMONICS = {"ret", "retf"}
_CALL_MNEMONICS = {"call"}

_disasm = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
_disasm.detail = True


def parse_pe_exports(path: Path):
    """Yield (ordinal, rva) for every non-null export of a 32-bit PE DLL."""
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"{path}: not a PE file (no MZ)")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise ValueError(f"{path}: missing PE signature")
    coff = e_lfanew + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    if magic not in (0x10B, 0x20B):
        raise ValueError(f"{path}: not a PE32/PE32+ image")
    is64 = magic == 0x20B
    image_base = struct.unpack_from("<Q" if is64 else "<I", data, opt + (24 if is64 else 28))[0]
    dd = opt + (112 if is64 else 96)
    export_rva = struct.unpack_from("<I", data, dd)[0]
    sec_off = opt + opt_size
    sections = []
    for i in range(num_sections):
        o = sec_off + i * 40
        # [vsize, vaddr, rawsize, rawptr]
        vsize = struct.unpack_from("<I", data, o + 8)[0]
        vaddr = struct.unpack_from("<I", data, o + 12)[0]
        rawsize = struct.unpack_from("<I", data, o + 16)[0]
        rawptr = struct.unpack_from("<I", data, o + 20)[0]
        sections.append((vaddr, vsize, rawptr, rawsize))

    def rva2off(rva: int) -> int | None:
        for vaddr, vsize, rawptr, rawsize in sections:
            if vaddr <= rva < vaddr + max(vsize, rawsize):
                return rawptr + (rva - vaddr)
        return None

    eo = rva2off(export_rva)
    if eo is None:
        raise ValueError(f"{path}: export directory RVA not mapped")
    ord_base = struct.unpack_from("<I", data, eo + 16)[0]
    naddr = struct.unpack_from("<I", data, eo + 20)[0]
    nnames = struct.unpack_from("<I", data, eo + 24)[0]
    addr_rva = struct.unpack_from("<I", data, eo + 28)[0]
    addr_off = rva2off(addr_rva)
    if addr_off is None:
        raise ValueError(f"{path}: EAT not mapped")
    for i in range(naddr):
        fn_rva = struct.unpack_from("<I", data, addr_off + i * 4)[0]
        if fn_rva == 0:
            continue
        yield (ord_base + i, fn_rva)
    # suppress unused-warning, names table is informational only here
    _ = nnames


def fingerprint(dll: Path, ordinal: int, fn_rva: int, extent: int, code: bytes) -> dict:
    """Structural fingerprint over a function's code bytes via a real x86
    decoder (capstone) -- see the module docstring for why the previous
    hand-rolled byte-walk mis-extracted constants."""
    inst_count = 0
    call_count = 0
    ret_count = 0
    constants: list[str] = []
    has_idiv = False
    has_sse = False
    n = min(len(code), extent)

    for insn in _disasm.disasm(code[:n], fn_rva):
        inst_count += 1
        mnem = insn.mnemonic
        if mnem in _RET_MNEMONICS:
            ret_count += 1
        elif mnem in _CALL_MNEMONICS:
            call_count += 1
        elif mnem in _IDIV_MNEMONICS:
            has_idiv = True
        if not has_sse and set(insn.groups) & _SSE_GROUPS:
            has_sse = True
        for op in insn.operands:
            if op.type == X86_OP_IMM:
                imm = op.imm & 0xFFFFFFFF
                if imm >= 0x1000:
                    constants.append(f"0x{imm:08X}")

    return {
        "ordinal": ordinal,
        "rva": f"0x{fn_rva:08X}",
        "size": extent,
        "struct": {
            "inst_count": inst_count,
            "call_count": call_count,
            "ret_count": ret_count,
        },
        "constants": sorted(set(constants)),
        "has_idiv": has_idiv,
        "has_sse": has_sse,
    }


def parse_def(path: Path) -> dict[int, str]:
    """Parse a MSVC .def file: 'NAME @ORD' -> ordinal -> name."""
    out: dict[int, str] = {}
    pat = re.compile(r"^\s*(\S+)\s+@(\d+)\s*$")
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = pat.match(line)
        if m:
            out[int(m.group(2))] = m.group(1)
    return out


def fingerprint_dll(path: Path, label_map: dict[int, str] | None = None) -> list[dict]:
    data = path.read_bytes()
    exports = list(parse_pe_exports(path))
    # extent per export: distance to next export with higher RVA (cap at 4 KiB)
    exports.sort(key=lambda kv: kv[1])
    spans = []
    for idx, (ord_, rva) in enumerate(exports):
        next_rva = exports[idx + 1][1] if idx + 1 < len(exports) else rva + 0x1000
        extent = min(next_rva - rva, 0x1000)
        # Resolve RVA -> file offset (skipped here: assume loader-into-vma with
        # identical RVAs; for fully accurate slicing wire rva2off when needed).
        spans.append((ord_, rva, extent))

    # We need a real rva2off to fetch code bytes. Re-derive simply via section walk.
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    coff = e_lfanew + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    sections = []
    for i in range(num_sections):
        o = opt + opt_size + i * 40
        vsize = struct.unpack_from("<I", data, o + 8)[0]
        vaddr = struct.unpack_from("<I", data, o + 12)[0]
        rawsize = struct.unpack_from("<I", data, o + 16)[0]
        rawptr = struct.unpack_from("<I", data, o + 20)[0]
        sections.append((vaddr, vsize, rawptr, rawsize))

    def rva2off(rva: int) -> int | None:
        for vaddr, vsize, rawptr, rawsize in sections:
            if vaddr <= rva < vaddr + max(vsize, rawsize):
                return rawptr + (rva - vaddr)
        return None

    out = []
    for ord_, rva, extent in spans:
        off = rva2off(rva)
        if off is None:
            continue
        code = data[off:off + extent]
        out.append({
            "dll": path.name,
            "dll_path": str(path.resolve()),
            "name": (label_map or {}).get(ord_, ""),
            **fingerprint(path, ord_, rva, extent, code),
        })
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Tier-0 ordinal fingerprint indexer")
    ap.add_argument("dlls", nargs="+", type=Path)
    ap.add_argument("-o", "--out", type=Path, default=None)
    ap.add_argument("--label", type=Path, action="append", default=[],
                    help="Optional .def to label entries (repeat per DLL)")
    args = ap.parse_args()

    all_fps: list[dict] = []
    for i, dll in enumerate(args.dlls):
        if not dll.exists():
            print(f"  WARNING: skipping missing DLL '{dll}'", file=sys.stderr)
            continue
        label_map: dict[int, str] = {}
        if i < len(args.label) and args.label[i].exists():
            label_map = parse_def(args.label[i])
            print(f"  loaded labels from {args.label[i].name}: {len(label_map)} names",
                  file=sys.stderr)
        fps = fingerprint_dll(dll, label_map)
        print(f"  {dll.name}: {len(fps)} exports fingerprinted", file=sys.stderr)
        all_fps.extend(fps)

    text = json.dumps(all_fps, indent=2)
    if args.out:
        args.out.write_text(text, encoding="utf-8")
        print(f"  wrote {args.out}", file=sys.stderr)
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
