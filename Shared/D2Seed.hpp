#pragma once

// ============================================================================
//  Faithful port of Diablo II's per-seed RNG (emulation-based conformance).
//
//  Oracle: Project Diablo 2 season 12 (PD2-S12, 1.13c base), D2Common.dll
//    SEED_GetRandomNumber     @ 0x6fd510b0  (max in EAX)
//    SEED_GetRandomNumberAlt  @ 0x6fd51100  (max in ESI; identical algorithm)
//    SEED_GetRandomInRange    @ 0x6fd51180  (inclusive [nMin,nMax], signed)
//
//  Seed advance (verified bit-exact vs the binary via Ghidra emulate_function):
//    newSeed64 = low32(seed) * 0x6AC690C5 + high32(seed)      // full 64-bit
//    low32(newSeed) and high32(newSeed) become the new seed state.
//  The returned "random number" is derived from low32(newSeed); high32 only
//  feeds the next call. Both dwords are proven against the oracle in
//  Tools/d2conform/vectors/rng.json (EDX carries high32 on the pow2 path).
//
//  This header is compiled BOTH into the game modules and into the d2conform
//  conformance harness, so the tested code is the shipping code (not a copy).
//  It depends only on <cstdint> — keep it that way.
// ============================================================================

#include <cstdint>

namespace D2Lib
{
	// D2 RNG LCG multiplier (0x6AC690C5). Same constant as D2SEED_MAGIC.
	static const uint32_t D2_RNG_MULT = 0x6AC690C5u;

	// @PD2S12 D2Common!SEED_GetRandomNumberAlt @ 0x6fd51100  (conformance: PROVEN)
	// Advance the 64-bit seed (lo/hi) in place. Returns the low dword, which is
	// the raw "random number" the original SEED_* advance yields.
	// Mirrors: MUL EDX ; ADD EAX,hi ; ADC EDX,0  (EDX:EAX = new 64-bit seed).
	inline uint32_t D2Seed_Advance(uint32_t& lo, uint32_t& hi)
	{
		uint64_t newSeed = (uint64_t)lo * (uint64_t)D2_RNG_MULT + (uint64_t)hi;
		lo = (uint32_t)(newSeed & 0xFFFFFFFFu);
		hi = (uint32_t)(newSeed >> 32);
		return lo;
	}

	// @PD2S12 D2Common!SEED_GetRandomNumber @ 0x6fd510b0  (conformance: PROVEN)
	// SEED_GetRandomNumber / SEED_GetRandomNumberAlt: number in [0, dwMax).
	// Guard, advance, then reduce low32 by a power-of-two mask or a modulo.
	inline uint32_t D2Seed_Random(uint32_t& lo, uint32_t& hi, uint32_t dwMax)
	{
		if ((int32_t)dwMax < 1)					// max <= 0 -> 0, seed NOT advanced
			return 0;
		D2Seed_Advance(lo, hi);
		if ((dwMax & (dwMax - 1)) != 0)			// not a power of two -> modulo
			return lo % dwMax;
		return lo & (dwMax - 1);				// power of two -> fast mask
	}

	// @PD2S12 D2Common!SEED_GetRandomInRange @ 0x6fd51180  (conformance: PROVEN)
	// SEED_GetRandomInRange: inclusive [nMin, nMax], signed semantics.
	// Range size is (nMax - nMin + 1); returns nMin on bad bounds / overflow.
	inline int32_t D2Seed_RandomInRange(uint32_t& lo, uint32_t& hi, int32_t nMin, int32_t nMax)
	{
		if (nMax <= nMin)						// empty/inverted range -> nMin
			return nMin;
		uint32_t rangeM1 = (uint32_t)(nMax - nMin);		// inclusive size minus one
		uint32_t range = rangeM1 + 1;
		if ((int32_t)range < 1)					// (nMax-nMin+1) overflowed -> nMin
			return nMin;
		D2Seed_Advance(lo, hi);
		uint32_t off = ((range & rangeM1) != 0)
			? (lo % range)						// non-power-of-two range -> modulo
			: (lo & rangeM1);					// power-of-two range -> fast mask
		return (int32_t)((uint32_t)nMin + off);
	}
}
