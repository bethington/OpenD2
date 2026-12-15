#include "D2ServerCollision.hpp"
#include "../Common/D2Common.hpp"
#include <stdlib.h>
#include <string.h>

// engine import table (declared in D2Server.cpp)
extern D2ModuleImportStrc *engine;

/*
 *	Per-block collision entry: identifies a DT1 tile by its (orientation,
 *	mainIndex, subIndex) key and records whether it blocks movement.
 */
struct TileCollisionEntry
{
	long orientation;
	long mainIndex;
	long subIndex;
	bool centerBlocked; // center subtile (index 12) has block-walk
	bool anyBlocked;     // any of the 25 subtiles has block-walk
};

// Subtile flag bit meaning (D2 DT1 format): 0x01 = block walk.
static const BYTE SUBTILE_BLOCK_WALK = 0x01;

// Decode a DS1 floor/wall cell's property bytes into a tile main/sub index.
// (Same decoding the client uses in D2World.)
static inline void DecodeCellProps(const DS1Cell *cell, long &mainIndex, long &subIndex)
{
	mainIndex = ((cell->prop4 & 0x03) << 4) | (cell->prop3 >> 4);
	subIndex = cell->prop2;
}

static inline bool CellHasData(const DS1Cell *cell)
{
	return cell != nullptr &&
		   !(cell->prop1 == 0 && cell->prop2 == 0 && cell->prop3 == 0 && cell->prop4 == 0);
}

D2ServerCollision::D2ServerCollision()
	: m_width(0), m_height(0), m_walkable(nullptr), m_walkableCount(0)
{
}

D2ServerCollision::~D2ServerCollision()
{
	Free();
}

void D2ServerCollision::Free()
{
	if (m_walkable != nullptr)
	{
		free(m_walkable);
		m_walkable = nullptr;
	}
	m_width = 0;
	m_height = 0;
	m_walkableCount = 0;
}

bool D2ServerCollision::IsWalkable(int x, int y) const
{
	if (m_walkable == nullptr || x < 0 || y < 0 || x >= m_width || y >= m_height)
		return false;
	return m_walkable[Index(x, y)] != 0;
}

bool D2ServerCollision::BuildForLevel(int nLevelId, D2ModuleImportStrc *pEngine)
{
	Free();

	if (pEngine == nullptr || sgptDataTables == nullptr ||
		sgptDataTables->pLevelDefBin == nullptr)
		return false;
	if (nLevelId < 0 || nLevelId >= sgptDataTables->nLevelsTxtRecordCount)
		return false;

	D2LevelDefBin *levelDef = &sgptDataTables->pLevelDefBin[nLevelId];
	DWORD levelType = levelDef->dwLevelType;
	if (sgptDataTables->pLvlTypesTxt == nullptr ||
		(int)levelType >= sgptDataTables->nLvlTypesTxtRecordCount)
		return false;

	D2LvlTypesTxt *lvlType = &sgptDataTables->pLvlTypesTxt[levelType];

	DWORD dt1Mask = 0xFFFFFFFF;
	D2LvlPrestTxt *prest = D2Common_GetLvlPrestForLevel(nLevelId);
	if (prest != nullptr)
		dt1Mask = prest->dwDt1Mask;

	// --- Load DT1s and build a (orientation,mainIndex,subIndex) -> block-walk
	//     lookup, mirroring the client's LoadDT1sForLevel. ---
	int entryCap = 0;
	handle loadedDT1[32];
	int nLoadedDT1 = 0;
	for (int i = 0; i < 32; i++)
	{
		if (!(dt1Mask & (1u << i)) || lvlType->szFile[i][0] == '\0')
			continue;

		char path[MAX_D2PATH];
		snprintf(path, MAX_D2PATH, "data\\global\\tiles\\%s", lvlType->szFile[i]);
		handle dt1 = pEngine->DT1_Load(path);
		if (dt1 == INVALID_HANDLE)
			continue;

		loadedDT1[nLoadedDT1++] = dt1;
		entryCap += (int)pEngine->DT1_GetNumBlocks(dt1);
		if (nLoadedDT1 >= 32)
			break;
	}

	if (entryCap <= 0)
		return false;

	TileCollisionEntry *entries =
		(TileCollisionEntry *)malloc(sizeof(TileCollisionEntry) * entryCap);
	if (entries == nullptr)
		return false;

	int nEntries = 0;
	for (int d = 0; d < nLoadedDT1; d++)
	{
		handle dt1 = loadedDT1[d];
		DWORD numBlocks = pEngine->DT1_GetNumBlocks(dt1);
		for (DWORD b = 0; b < numBlocks && nEntries < entryCap; b++)
		{
			DT1BlockInfo info;
			if (!pEngine->DT1_GetBlockInfo(dt1, b, &info))
				continue;

			bool anyBlocked = false;
			for (int s = 0; s < 25; s++)
			{
				if (info.subtileFlags[s] & SUBTILE_BLOCK_WALK)
				{
					anyBlocked = true;
					break;
				}
			}

			TileCollisionEntry &e = entries[nEntries++];
			e.orientation = info.orientation;
			e.mainIndex = info.mainIndex;
			e.subIndex = info.subIndex;
			e.centerBlocked = (info.subtileFlags[12] & SUBTILE_BLOCK_WALK) != 0;
			e.anyBlocked = anyBlocked;
		}
	}

	// --- Load the DS1 for cell layout. ---
	int seed = 0;
	D2Common_ConstructSingleLevel(nLevelId, seed);
	prest = D2Common_GetLvlPrestForLevel(nLevelId);
	if (prest == nullptr)
	{
		free(entries);
		return false;
	}

	const char *ds1Name = nullptr;
	for (int fi = 0; fi < 6; fi++)
	{
		if (prest->szFile[fi][0] != '\0')
		{
			ds1Name = prest->szFile[fi];
			break;
		}
	}
	if (ds1Name == nullptr)
	{
		free(entries);
		return false;
	}

	char ds1Path[MAX_D2PATH];
	snprintf(ds1Path, MAX_D2PATH, "data\\global\\tiles\\%s", ds1Name);
	handle ds1 = pEngine->DS1_Load(ds1Path);
	if (ds1 == INVALID_HANDLE)
	{
		free(entries);
		return false;
	}

	int32_t w = 0, h = 0;
	pEngine->DS1_GetSize(ds1, w, h);
	if (w <= 0 || h <= 0 || w > 1024 || h > 1024)
	{
		free(entries);
		return false;
	}

	m_walkable = (BYTE *)malloc((size_t)w * h);
	if (m_walkable == nullptr)
	{
		free(entries);
		return false;
	}
	m_width = w;
	m_height = h;
	m_walkableCount = 0;

	// --- Build the walkability grid. A tile is blocked when it has no floor
	//     (void), when its floor's center subtile blocks walking, or when a
	//     wall tile with any block-walk subtile occupies it. ---
	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			bool blocked = false;

			DS1Cell *floorCell = pEngine->DS1_GetCellAt(ds1, x, y, DS1Cell_Floor);
			if (!CellHasData(floorCell))
			{
				blocked = true; // no floor -> void
			}
			else
			{
				long mainIdx, subIdx;
				DecodeCellProps(floorCell, mainIdx, subIdx);
				for (int e = 0; e < nEntries; e++)
				{
					if (entries[e].orientation == 0 &&
						entries[e].mainIndex == mainIdx &&
						entries[e].subIndex == subIdx)
					{
						if (entries[e].centerBlocked)
							blocked = true;
						break;
					}
				}
			}

			if (!blocked)
			{
				DS1Cell *wallCell = pEngine->DS1_GetCellAt(ds1, x, y, DS1Cell_Wall);
				if (CellHasData(wallCell) && wallCell->orientation != 0)
				{
					long mainIdx, subIdx;
					DecodeCellProps(wallCell, mainIdx, subIdx);
					for (int e = 0; e < nEntries; e++)
					{
						if (entries[e].orientation == (long)wallCell->orientation &&
							entries[e].mainIndex == mainIdx &&
							entries[e].subIndex == subIdx)
						{
							if (entries[e].anyBlocked)
								blocked = true;
							break;
						}
					}
				}
			}

			BYTE walk = blocked ? 0 : 1;
			m_walkable[Index(x, y)] = walk;
			if (walk)
				m_walkableCount++;
		}
	}

	free(entries);
	return true;
}

void D2ServerCollision::NearestWalkable(int tx, int ty, int &outX, int &outY) const
{
	outX = tx;
	outY = ty;
	if (IsWalkable(tx, ty))
		return;

	for (int r = 1; r <= 8; r++)
	{
		for (int dy = -r; dy <= r; dy++)
		{
			for (int dx = -r; dx <= r; dx++)
			{
				// only the ring at radius r
				if (dx > -r && dx < r && dy > -r && dy < r)
					continue;
				int nx = tx + dx, ny = ty + dy;
				if (IsWalkable(nx, ny))
				{
					outX = nx;
					outY = ny;
					return;
				}
			}
		}
	}
}

/*
 *	A* over the tile grid. 8-directional; orthogonal step cost 10, diagonal 14.
 *	Diagonal moves are disallowed when they would cut a blocked corner. Uses
 *	plain fixed arrays sized to the grid (no STL) — bounded for embedded ARM.
 */
int D2ServerCollision::FindPath(int sx, int sy, int tx, int ty,
								D2PathStep *outPath, int maxSteps) const
{
	if (m_walkable == nullptr || outPath == nullptr || maxSteps <= 0)
		return 0;
	if (!IsWalkable(sx, sy))
		return 0;

	// Retarget to the nearest walkable tile if the destination is blocked.
	int gx, gy;
	NearestWalkable(tx, ty, gx, gy);
	if (!IsWalkable(gx, gy))
		return 0;
	if (sx == gx && sy == gy)
		return 0;

	const int total = m_width * m_height;
	const int INF = 0x3fffffff;

	int *gScore = (int *)malloc(sizeof(int) * total);
	int *fScore = (int *)malloc(sizeof(int) * total);
	int *cameFrom = (int *)malloc(sizeof(int) * total);
	BYTE *closed = (BYTE *)malloc((size_t)total);
	// Binary min-heap over fScore (array-based, no STL) plus a position index
	// so the open set supports O(log n) push/pop/decrease-key instead of an
	// O(n) linear scan per iteration.
	int *heap = (int *)malloc(sizeof(int) * total);
	int *heapPos = (int *)malloc(sizeof(int) * total);
	if (!gScore || !fScore || !cameFrom || !closed || !heap || !heapPos)
	{
		free(gScore); free(fScore); free(cameFrom); free(closed);
		free(heap); free(heapPos);
		return 0;
	}
	for (int i = 0; i < total; i++)
	{
		gScore[i] = INF;
		fScore[i] = INF;
		cameFrom[i] = -1;
		closed[i] = 0;
		heapPos[i] = -1;
	}
	int heapSize = 0;

	auto heapSwap = [&](int i, int j) {
		int tmp = heap[i]; heap[i] = heap[j]; heap[j] = tmp;
		heapPos[heap[i]] = i;
		heapPos[heap[j]] = j;
	};
	auto siftUp = [&](int i) {
		while (i > 0)
		{
			int parent = (i - 1) / 2;
			if (fScore[heap[i]] < fScore[heap[parent]])
			{
				heapSwap(i, parent);
				i = parent;
			}
			else break;
		}
	};
	auto siftDown = [&](int i) {
		for (;;)
		{
			int left = 2 * i + 1, right = 2 * i + 2, smallest = i;
			if (left < heapSize && fScore[heap[left]] < fScore[heap[smallest]])
				smallest = left;
			if (right < heapSize && fScore[heap[right]] < fScore[heap[smallest]])
				smallest = right;
			if (smallest == i)
				break;
			heapSwap(i, smallest);
			i = smallest;
		}
	};
	auto heapPush = [&](int idx) {
		heap[heapSize] = idx;
		heapPos[idx] = heapSize;
		heapSize++;
		siftUp(heapSize - 1);
	};
	auto heapPopMin = [&]() -> int {
		int top = heap[0];
		heapPos[top] = -1;
		heapSize--;
		if (heapSize > 0)
		{
			heap[0] = heap[heapSize];
			heapPos[heap[0]] = 0;
			siftDown(0);
		}
		return top;
	};

	const int startIdx = Index(sx, sy);
	const int goalIdx = Index(gx, gy);

	// Octile heuristic (matches 10/14 step costs).
	auto heuristic = [&](int x, int y) -> int {
		int dx = x > gx ? x - gx : gx - x;
		int dy = y > gy ? y - gy : gy - y;
		int lo = dx < dy ? dx : dy;
		int hi = dx < dy ? dy : dx;
		return 14 * lo + 10 * (hi - lo);
	};

	gScore[startIdx] = 0;
	fScore[startIdx] = heuristic(sx, sy);
	heapPush(startIdx);

	static const int DX[8] = {1, -1, 0, 0, 1, 1, -1, -1};
	static const int DY[8] = {0, 0, 1, -1, 1, -1, 1, -1};

	int result = 0;

	while (true)
	{
		if (heapSize == 0)
			break; // open set empty -> no path

		int currentIdx = heapPopMin();

		if (currentIdx == goalIdx)
		{
			// Reconstruct path (reversed), then emit forward.
			int len = 0;
			int cur = goalIdx;
			while (cur != startIdx && cur != -1)
			{
				len++;
				cur = cameFrom[cur];
			}
			if (len > 0 && len <= maxSteps)
			{
				int cur2 = goalIdx;
				for (int i = len - 1; i >= 0; i--)
				{
					outPath[i].x = (short)(cur2 % m_width);
					outPath[i].y = (short)(cur2 / m_width);
					cur2 = cameFrom[cur2];
				}
				result = len;
			}
			else if (len > maxSteps)
			{
				// Path too long for the buffer: emit the first maxSteps steps.
				// Walk from start following cameFrom is not directly available,
				// so rebuild forward by collecting then truncating.
				int cur2 = goalIdx;
				// collect full reversed path into a temp on the heap
				int *tmp = (int *)malloc(sizeof(int) * len);
				if (tmp != nullptr)
				{
					for (int i = len - 1; i >= 0; i--)
					{
						tmp[i] = cur2;
						cur2 = cameFrom[cur2];
					}
					int emit = maxSteps;
					for (int i = 0; i < emit; i++)
					{
						outPath[i].x = (short)(tmp[i] % m_width);
						outPath[i].y = (short)(tmp[i] / m_width);
					}
					result = emit;
					free(tmp);
				}
			}
			break;
		}

		closed[currentIdx] = 1;
		int cx = currentIdx % m_width;
		int cy = currentIdx / m_width;

		for (int dir = 0; dir < 8; dir++)
		{
			int nx = cx + DX[dir];
			int ny = cy + DY[dir];
			if (nx < 0 || ny < 0 || nx >= m_width || ny >= m_height)
				continue;
			if (!IsWalkable(nx, ny))
				continue;

			bool diagonal = (dir >= 4);
			if (diagonal)
			{
				// Disallow cutting blocked corners.
				if (!IsWalkable(cx + DX[dir], cy) || !IsWalkable(cx, cy + DY[dir]))
					continue;
			}

			int nIdx = Index(nx, ny);
			if (closed[nIdx])
				continue;

			int stepCost = diagonal ? 14 : 10;
			int tentative = gScore[currentIdx] + stepCost;
			if (tentative < gScore[nIdx])
			{
				cameFrom[nIdx] = currentIdx;
				gScore[nIdx] = tentative;
				fScore[nIdx] = tentative + heuristic(nx, ny);
				if (heapPos[nIdx] != -1)
					siftUp(heapPos[nIdx]);
				else
					heapPush(nIdx);
			}
		}
	}

	free(gScore);
	free(fScore);
	free(cameFrom);
	free(closed);
	free(heap);
	free(heapPos);
	return result;
}
