#pragma once
#include "D2Shared.hpp"

/*
 *	Act 1 town (Rogue Encampment) NPC table — slice S05.
 *
 *	Shared by the server (spawns these units and sends ASSIGNNPC) and the client
 *	(maps a unit's class id to a monster token for rendering). Positions are
 *	approximate town tiles; the server snaps each to the nearest walkable tile.
 *
 *	The class ids are synthetic (a small local index) as a bridge until
 *	monstats.txt is parsed into the data tables — at which point these become
 *	real monstats rows and the token comes from the monster record instead.
 *	Only NPCs with a plain single-layer neutral-idle DCC
 *	(data\global\monsters\<token>\TR\<token>TRLITNUHTH.dcc) are listed, so they
 *	render through the existing token pipeline without a COF.
 */

struct D2TownNPCDef
{
	WORD wClassId;       // synthetic class id (index key)
	const char *szToken; // monster token folder under data\global\monsters
	int nTileX;
	int nTileY;
	const char *szName;
	bool bHostile;       // S10: hostile monsters run chase AI; NPCs stay static
};

static const D2TownNPCDef g_townNPCs[] = {
	{1, "WA", 34, 22, "Warriv", false},
	{2, "AK", 30, 14, "Akara", false},
	{3, "GH", 22, 24, "Gheed", false},
	{4, "DC", 24, 17, "Cain", false},
	// S10 test hostile: a Fallen spawned near the player spawn (~28,20) so it
	// immediately acquires and chases. (Real hostiles arrive with dungeon
	// generation; this is the AI test vehicle. Town has no real monsters.)
	{10, "FA", 24, 18, "Fallen", true},
};
static const int g_numTownNPCs = (int)(sizeof(g_townNPCs) / sizeof(g_townNPCs[0]));

// Map a class id to a monster token for rendering. Returns nullptr if unknown.
static inline const char *D2_GetTownNPCToken(WORD wClassId)
{
	for (int i = 0; i < g_numTownNPCs; i++)
	{
		if (g_townNPCs[i].wClassId == wClassId)
			return g_townNPCs[i].szToken;
	}
	return nullptr;
}

// Map a class id to a display name. Returns nullptr if unknown.
static inline const char *D2_GetTownNPCName(WORD wClassId)
{
	for (int i = 0; i < g_numTownNPCs; i++)
	{
		if (g_townNPCs[i].wClassId == wClassId)
			return g_townNPCs[i].szName;
	}
	return nullptr;
}

// True if the class id is a hostile monster (runs chase AI). S10.
static inline bool D2_IsMonsterHostile(WORD wClassId)
{
	for (int i = 0; i < g_numTownNPCs; i++)
	{
		if (g_townNPCs[i].wClassId == wClassId)
			return g_townNPCs[i].bHostile;
	}
	return false;
}
