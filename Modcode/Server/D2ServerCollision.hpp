#pragma once
#include "../../Shared/D2Shared.hpp"

/*
 *	Server-side collision + pathfinding (slice S04).
 *
 *	Builds a per-tile walkability grid for a loaded level from the DS1 cell
 *	layout and the DT1 subtile collision flags, then answers walkability
 *	queries and computes tile paths with A*.
 *
 *	Resolution note: D2 collision is natively at subtile resolution (5x5 per
 *	tile). This slice keeps the existing tile-coordinate movement/packet system
 *	and reduces each tile to a single walkable bit (from its center subtile plus
 *	any blocking wall). Subtile-resolution movement is a later refinement that
 *	requires migrating the unit coordinate system. Memory: bounded, plain
 *	arrays (no STL) — the engine targets embedded ARM downstream.
 */

// A single tile step in a computed path.
struct D2PathStep
{
	short x;
	short y;
};

class D2ServerCollision
{
public:
	D2ServerCollision();
	~D2ServerCollision();

	// Build the walkability grid for the given level. Loads the level's DS1 +
	// DT1s through the engine import table. Returns true on success.
	bool BuildForLevel(int nLevelId, D2ModuleImportStrc *pEngine);

	void Free();

	bool IsBuilt() const { return m_walkable != nullptr; }
	int GetWidth() const { return m_width; }
	int GetHeight() const { return m_height; }

	// True if the tile is inside the map and walkable.
	bool IsWalkable(int x, int y) const;

	// Compute a path from (sx,sy) to (tx,ty), writing up to maxSteps tile steps
	// (excluding the start, including the destination) into outPath. Returns the
	// number of steps written, or 0 if no path was found. If the destination is
	// blocked, paths to the nearest walkable tile to it.
	int FindPath(int sx, int sy, int tx, int ty, D2PathStep *outPath, int maxSteps) const;

	// Diagnostics
	int GetWalkableCount() const { return m_walkableCount; }

private:
	int m_width;
	int m_height;
	BYTE *m_walkable;     // m_width * m_height, 1 = walkable
	int m_walkableCount;

	inline int Index(int x, int y) const { return y * m_width + x; }

	// Nearest walkable tile to (tx,ty) within a small radius; falls back to the
	// input if none found.
	void NearestWalkable(int tx, int ty, int &outX, int &outY) const;
};
