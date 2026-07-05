#include "Palette.hpp"
#include "FileSystem.hpp"

/*
 *
 *	ALL ABOUT PALETTES
 *	Diablo II has 16 palettes + 1 general purpose "units" palette for all things GUI related.
 *	When rendering any image or animation, we must also specify which palette we want to use.
 *	The reason is simple: the image and animation files are actually encoded as 8-bit, to save on memory.
 *	The following is a brief explanation of each palette and what it does:
 *
 *	ACT1 - Act 1 world palette
 *	ACT2 - Act 2 world palette
 *	ACT3 - Act 3 world palette
 *	ACT4 - Act 4 world palette
 *	ACT5 - Act 5 world palette
 *	ENDGAME - Used for the endgame screen only
 *	FECHAR - Used for the character creation screen only
 *	LOADING - Used for the loading screen only
 *	MENU0 - Not used
 *	MENU1 - Not used
 *	MENU2 - Not used
 *	MENU3 - Not used
 *	MENU4 - Not used
 *	SKY - Unknown; most likely not used
 *	STATIC - Unknown
 *	TRADEMARK - Used for the trademark screen only
 *	UNITS - Used for 99% of things, including most UI
 *
 *	TODO: handle .pl2 files for colormapping
 */

namespace Pal
{
	static bool gbPalettesInitialized = false;

	struct D2PaletteEntry {
		char szPath[MAX_D2PATH];
		char szPL2Path[MAX_D2PATH];
		D2Palette pal;
		PL2File pl2;
		bool bRegistered; // false = this palette's files were missing/bad in the current asset set
	};

	static D2PaletteEntry D2Palettes[PAL_MAX_PALETTES] = {
		{ "data\\global\\palette\\ACT1\\pal.dat",     "data\\global\\palette\\ACT1\\pal.pl2",     { 0 }, { 0 } },
		{ "data\\global\\palette\\ACT2\\pal.dat",     "data\\global\\palette\\ACT2\\pal.pl2",     { 0 }, { 0 } },
		{ "data\\global\\palette\\ACT3\\pal.dat",     "data\\global\\palette\\ACT3\\pal.pl2",     { 0 }, { 0 } },
		{ "data\\global\\palette\\ACT4\\pal.dat",     "data\\global\\palette\\ACT4\\pal.pl2",     { 0 }, { 0 } },
		{ "data\\global\\palette\\ACT5\\pal.dat",     "data\\global\\palette\\ACT5\\pal.pl2",     { 0 }, { 0 } },
		{ "data\\global\\palette\\ENDGAME\\pal.dat",  "data\\global\\palette\\ENDGAME\\pal.pl2",  { 0 }, { 0 } },
		{ "data\\global\\palette\\ENDGAME2\\pal.dat", "data\\global\\palette\\ENDGAME2\\pal.pl2", { 0 }, { 0 } },
		{ "data\\global\\palette\\FECHAR\\pal.dat",   "data\\global\\palette\\FECHAR\\pal.pl2",   { 0 }, { 0 } },
		{ "data\\global\\palette\\LOADING\\pal.dat",  "data\\global\\palette\\LOADING\\pal.pl2",  { 0 }, { 0 } },
		{ "data\\global\\palette\\MENU0\\pal.dat",    "data\\global\\palette\\MENU0\\pal.pl2",    { 0 }, { 0 } },
		{ "data\\global\\palette\\MENU1\\pal.dat",    "data\\global\\palette\\MENU1\\pal.pl2",    { 0 }, { 0 } },
		{ "data\\global\\palette\\MENU2\\pal.dat",    "data\\global\\palette\\MENU2\\pal.pl2",    { 0 }, { 0 } },
		{ "data\\global\\palette\\MENU3\\pal.dat",    "data\\global\\palette\\MENU3\\pal.pl2",    { 0 }, { 0 } },
		{ "data\\global\\palette\\MENU4\\pal.dat",    "data\\global\\palette\\MENU4\\pal.pl2",    { 0 }, { 0 } },
		{ "data\\global\\palette\\SKY\\pal.dat",      "data\\global\\palette\\SKY\\pal.pl2",      { 0 }, { 0 } },
		{ "data\\global\\palette\\STATIC\\pal.dat",   "data\\global\\palette\\STATIC\\pal.pl2",   { 0 }, { 0 } },
		{ "data\\global\\palette\\TRADEMARK\\pal.dat","data\\global\\palette\\TRADEMARK\\pal.pl2",{ 0 }, { 0 } },
		{ "data\\global\\palette\\UNITS\\pal.dat",    "data\\global\\palette\\UNITS\\pal.pl2",    { 0 }, { 0 } },
	};

	/*
	 *	Registers a palette and stores it in pPalette argument
	 */
	static bool RegisterPalette(const char* szPalettePath, const char* szPL2Path, D2Palette* pPalette, PL2File* pl2)
	{
		if (pPalette == nullptr || pl2 == nullptr)
		{	// bad palette pointer
			return false;
		}

		bool bHaveDat = false;
		fs_handle f;
		DWORD dwPaletteSize = FS::Open(szPalettePath, &f, FS_READ, true);
		if (f != INVALID_HANDLE)
		{
			if (dwPaletteSize == sizeof(D2Palette))
			{
				// read the palette
				FS::Read(f, **pPalette, dwPaletteSize);
				bHaveDat = true;
			}
			FS::CloseFile(f);
		}
		// pal.dat missing/bad is not fatal by itself -- some asset sets (e.g.
		// PD2-S12) ship only pal.pl2, no separate pal.dat. The real client
		// agrees: WIN_InitPaletteFromArchive is called with only the .pl2
		// path (verified via Ghidra decompilation of D2Win.dll's LoadPalette/
		// D2WIN_LoadActPalette). pl2's pRGBAPalette[256] embeds the same base
		// 256-color table pal.dat would have held, so derive it from there
		// below when .dat isn't present.

		// open the PL2 now
		dwPaletteSize = FS::Open(szPL2Path, &f, FS_READ, true);
		if (f == INVALID_HANDLE)
		{	// bad PL2 file
			return false;
		}
		if(dwPaletteSize == 0)
		{
			// bad file
			FS::CloseFile(f);
			return false;
		}

		// read the PL2 file
		FS::Read(f, pl2, dwPaletteSize);
		FS::CloseFile(f);

		if (!bHaveDat)
		{
			// Derive the base palette from PL2's embedded table. NOTE the byte
			// order difference: pl2's pRGBAPalette stores R,G,B(,pad) while
			// pal.dat -- and therefore D2Palette, which every consumer indexes
			// as [0]=B,[1]=G,[2]=R -- stores B,G,R. Verified byte-for-byte
			// against ACT1's known-good loose pal.dat + Pal.PL2 pair: all 256
			// entries match exactly when reversed (and only 43/256 as-is, the
			// grayscale ones where R==B).
			for (int i = 0; i < 256; i++)
			{
				const BYTE* pEntry = (const BYTE*)&pl2->pRGBAPalette[i];
				(*pPalette)[i][0] = pEntry[2]; // B <- pl2 byte 2
				(*pPalette)[i][1] = pEntry[1]; // G
				(*pPalette)[i][2] = pEntry[0]; // R <- pl2 byte 0
			}
		}

		return true;
	}

	/*
	 *	Initializes the palette subsystem
	 */
	bool Init()
	{
		// Try every palette rather than bailing on the first miss: some asset
		// sets (e.g. PD2-S12) don't ship every named palette (ENDGAME, SKY,
		// etc.), and one missing entry must not prevent the rest from
		// registering. Per-palette success is tracked in bRegistered so
		// GetPalette can substitute a registered palette for a missing one
		// instead of handing out an all-zero (renders-everything-black) table.
		bool bAnyOk = false;
		for (int i = 0; i < PAL_STATIC; i++)
		{
			D2PaletteEntry* pEntry = &D2Palettes[i];
			pEntry->bRegistered =
				RegisterPalette(pEntry->szPath, pEntry->szPL2Path, &pEntry->pal, &pEntry->pl2);
			if (pEntry->bRegistered)
			{
				bAnyOk = true;
			}
		}
		gbPalettesInitialized = bAnyOk;
		return bAnyOk;
	}

	/*
	 *	Returns whether the palette at nIndex actually loaded from the current
	 *	asset set (vs. being substituted by GetPalette's fallback). Callers
	 *	that persist decoded output (e.g. the renderer's on-disk PNG cache)
	 *	should check this and skip persisting fallback-palette output.
	 */
	bool IsRegistered(int nIndex)
	{
		if (!gbPalettesInitialized || nIndex < 0 || nIndex >= PAL_MAX_PALETTES)
		{
			return false;
		}
		return D2Palettes[nIndex].bRegistered;
	}

	/*
	 *	Retrieves a palette with the specified index. If that palette is
	 *	missing from the current asset set (PD2-S12 ships no SKY/ENDGAME/...),
	 *	falls back to the first registered palette (ACT1 in practice) --
	 *	slightly wrong colors beat an all-zero table that renders everything
	 *	as opaque black (the root cause of the "solid black screen": the
	 *	trademark screen selects PAL_SKY, absent from PD2's archives).
	 */
	D2Palette* GetPalette(int nIndex)
	{
		if (!gbPalettesInitialized || nIndex < 0 || nIndex >= PAL_MAX_PALETTES)
		{
			return nullptr;
		}
		if (!D2Palettes[nIndex].bRegistered)
		{
			for (int i = 0; i < PAL_MAX_PALETTES; i++)
			{
				if (D2Palettes[i].bRegistered)
				{
					return &D2Palettes[i].pal;
				}
			}
			return nullptr;
		}
		return &D2Palettes[nIndex].pal;
	}

	/**
	 *  Gets the color modulation for a particular color.
	 */
	bool GetPL2ColorModulation(int palette, int color, float& R, float& G, float& B)
	{
		if(!gbPalettesInitialized || palette < 0 || palette >= PAL_MAX_PALETTES)
		{
			return false;
		}
		if(color < 0 || color >= 13)
		{
			return false;
		}
		
		R = D2Palettes[palette].pl2.pStandardColors[color][0] / 255.0f;
		G = D2Palettes[palette].pl2.pStandardColors[color][1] / 255.0f;
		B = D2Palettes[palette].pl2.pStandardColors[color][2] / 255.0f;
		return true;
	}
}
