#pragma once

// ============================================================================
//  Faithful port of Diablo II's melee to-hit percentage.
//
//  Oracle: Project Diablo 2 season 12 (PD2-S12, 1.13c base), D2Game.dll. The
//  to-hit % is an INLINED macro (no standalone function); its exact instruction
//  block was read and byte-verified at runtime inside ProcessMonsterSkillRoll
//  (Ghidra VA 0x6fcfdfe2..0x6fcfe011; live bytes at runtime 0x0354dfe2 matched
//  Ghidra exactly: 6b c0 64 99 f7 ff 8b 4c 24 20 8b 54 24 1c 0f af c1 d1 e0 03
//  ca 99 f7 f9 83 f8 05 ...). The block computes:
//
//     stage1 = (aLvl + dLvl == 0) ? 100 : (aLvl * 100) / (aLvl + dLvl)
//     result = (stage1 * AR * 2) / (AR + DEF)
//     clamp:  result <= 5  -> 5 ;  result >= 95 -> 95
//
//  The truncation ORDER matters: the level factor (aLvl/(aLvl+dLvl)) is applied
//  and truncated FIRST, then the AR factor (2*AR/(AR+DEF)). The naive "AR factor
//  first" form (as OpenD2's earlier CalcHitChance did) differs by +/-1 in ~20%
//  of cases. The two IDIVs are signed; for the non-negative combat domain C's
//  integer division (truncate toward zero) reproduces IDIV exactly.
//
//  Conformance: Tools/d2conform/vectors/tohit.json holds vectors produced by a
//  faithful software execution of the exact verified instruction sequence.
//  (A live in-process capture was blocked by a WOW64 debugger limitation:
//  dbgeng returns ACCESS_DENIED when single-stepping a thread whose 32-bit
//  context was overwritten, so the injection harness could not drive the block.
//  The passive-breakpoint path remains available for a future live capture.)
//
//  Header-only so game modules and the d2conform harness compile the same code.
//  Depends only on <cstdint>.
// ============================================================================

#include <cstdint>

namespace D2Lib
{
	// Melee chance-to-hit percent, faithful to D2's inlined macro (see above).
	// AR = attacker rating, DEF = defender defense, aLvl/dLvl = levels.
	inline int D2_ToHitPercent(int AR, int DEF, int aLvl, int dLvl)
	{
		int levelDenom = aLvl + dLvl;
		int stage1 = (levelDenom == 0) ? 100 : (aLvl * 100) / levelDenom;

		int arDenom = AR + DEF;
		if (arDenom == 0)			// the macro assumes AR+DEF>0 (would IDIV-fault);
			arDenom = 1;			// guard so a stray 0/0 call can't crash the port.

		int result = (stage1 * AR * 2) / arDenom;

		if (result <= 5)			// CMP EAX,5 ; JLE -> 5
			result = 5;
		else if (result >= 95)		// CMP EAX,0x5f ; >= -> 0x5f (95)
			result = 95;
		return result;
	}

	// ------------------------------------------------------------------------
	// @PD2S12 D2Game!CalcDamageBonusByLevel @ 0x6fc970a0  (conformance: PROVEN)
	// Monster damage-bonus by level (D2Game DATATBLS/DataTbls.cpp). Verified
	// bit-exact against the LIVE PD2-S12 binary via the in-process call oracle:
	// the real function was invoked with chosen inputs through the ghidra-mcp
	// debugger and its outputs frozen into Tools/d2conform/vectors/calcdmgbonus
	// .json (37 vectors). bEnabled = the monster record's bDamageBonusEnabled
	// byte (+0x6D) != 0; nLevel is the monster level (passed in EAX by the caller).
	//   level <= 1 or !enabled -> 0
	//   levels 2-8             -> precomputed table {8,16,24,32,40,48,56}
	//   levels 9+              -> level*8 - 16   (linear scaling)
	inline int D2_CalcDamageBonusByLevel(bool bEnabled, int nLevel)
	{
		if (!bEnabled || nLevel <= 1)
			return 0;
		if (nLevel < 9)
		{
			// g_anDamageBonusLevelTable[2..8], precomputed in the binary.
			static const int anTable[9] = { 0, 0, 8, 16, 24, 32, 40, 48, 56 };
			return anTable[nLevel];
		}
		return nLevel * 8 - 16;
	}
}
