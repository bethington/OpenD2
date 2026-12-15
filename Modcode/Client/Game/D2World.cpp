#include "D2World.hpp"
#include "D2Game.hpp"
#include "../../../Shared/D2DebugLog.hpp"
#include "../../../Shared/D2TownNPCs.hpp"
#include <allegro5/allegro_primitives.h>
#include <math.h>

D2ClientWorld *gpWorld = nullptr;

// Class token names (same as CharacterScreen)
static const char *g_szClassTokens[D2CLASS_MAX] = {
    "AM", "SO", "NE", "PA", "BA", "DZ", "AI"};

D2ClientWorld::D2ClientWorld()
    : m_nCurrentLevel(0),
      m_ds1Handle(INVALID_HANDLE),
      m_mapWidth(0),
      m_mapHeight(0),
      m_cameraX(0.0f),
      m_cameraY(0.0f),
      m_playerDrawX(-1.0f),
      m_playerDrawY(-1.0f),
      m_playerMoveTime(0.0),
      m_playerLastMoveMode(-1),
      m_debugText(nullptr),
      m_tokenDebugFrames(0),
      m_hoveredUnitId(0),
      m_selectedUnitId(0),
      m_hoverText(nullptr),
      m_interactText(nullptr),
      m_interactMsgUntil(0.0),
      m_spawnX(0),
      m_spawnY(0),
      m_act(0)
{
    m_statusText[0] = '\0';
    m_interactMsg[0] = '\0';
    m_debugText = engine->renderer->AllocateObject(0);
    if (m_debugText)
    {
        m_debugText->AttachFontResource(cl.font16);
        m_debugText->SetTextColor(TextColor_Gold);
        m_debugText->SetDrawCoords(10, 10, 0, 0);
    }
    m_hoverText = engine->renderer->AllocateObject(3);
    if (m_hoverText)
    {
        m_hoverText->AttachFontResource(cl.font16);
        m_hoverText->SetTextColor(TextColor_White);
    }
    m_interactText = engine->renderer->AllocateObject(3);
    if (m_interactText)
    {
        m_interactText->AttachFontResource(cl.font16);
        m_interactText->SetTextColor(TextColor_Gold);
    }
}

D2ClientWorld::~D2ClientWorld()
{
    Unload();
    if (m_debugText)
    {
        engine->renderer->Remove(m_debugText);
        m_debugText = nullptr;
    }
    if (m_hoverText)
    {
        engine->renderer->Remove(m_hoverText);
        m_hoverText = nullptr;
    }
    if (m_interactText)
    {
        engine->renderer->Remove(m_interactText);
        m_interactText = nullptr;
    }
}

void D2ClientWorld::Unload()
{
    CleanupUnitRenders();

    // Free cached Allegro bitmaps
    for (auto &pair : m_tileCache)
    {
        if (pair.second)
            al_destroy_bitmap(pair.second);
    }
    m_tileCache.clear();
    m_editorTileLookup.clear();

    m_tileLookup.clear();
    m_loadedDT1s.clear();
    m_ds1Handle = INVALID_HANDLE;
    m_mapWidth = 0;
    m_mapHeight = 0;
    m_nCurrentLevel = 0;
    m_act = 0;
}

/*
 *	Build tile lookup from the editor's global DT1 array.
 *	Scans glb_dt1[0..299] for loaded DT1 files and maps
 *	(orientation, mainIndex, subIndex) to (dt1Index, blockIndex).
 */
void D2ClientWorld::BuildEditorTileLookup()
{
    m_editorTileLookup.clear();

    for (int d = 0; d < DT1_MAX; d++)
    {
        DT1_S *dt1 = &glb_dt1[d];
        if (dt1->ds1_usage <= 0 || dt1->bh_buffer == NULL || dt1->block_num <= 0)
            continue;

        BLOCK_S *blocks = (BLOCK_S *)dt1->bh_buffer;

        for (long b = 0; b < dt1->block_num; b++)
        {
            TileKey key = {blocks[b].orientation, blocks[b].main_index, blocks[b].sub_index};
            EditorTileEntry entry = {d, (int)b};
            m_editorTileLookup[key].push_back(entry);
        }
    }
}

const D2ClientWorld::EditorTileEntry *D2ClientWorld::FindEditorTile(
    long orientation, long mainIndex, long subIndex)
{
    TileKey key = {orientation, mainIndex, subIndex};
    auto it = m_editorTileLookup.find(key);
    if (it == m_editorTileLookup.end() || it->second.empty())
        return nullptr;
    return &it->second[0];
}

/*
 *	Decode a DT1 tile block into an ALLEGRO_BITMAP via CACHED_TILE.
 *	Uses the editor's block_cache (palette-indexed + RGBA buffers)
 *	and converts to an Allegro 5 bitmap. Results are cached.
 */
ALLEGRO_BITMAP *D2ClientWorld::DecodeTileBitmap(int dt1Index, int blockIndex, int act)
{
    uint64_t cacheKey = (uint64_t)dt1Index * 100000 + blockIndex;

    auto it = m_tileCache.find(cacheKey);
    if (it != m_tileCache.end())
        return it->second;

    DT1_S *dt1 = &glb_dt1[dt1Index];
    if (dt1->block_cache[0] == NULL || blockIndex >= dt1->block_num)
    {
        m_tileCache[cacheKey] = nullptr;
        return nullptr;
    }

    CACHED_TILE *cached = dt1->block_cache[0][blockIndex];
    if (cached == NULL)
    {
        m_tileCache[cacheKey] = nullptr;
        return nullptr;
    }

    ALLEGRO_BITMAP *bmp = cache_tile_to_a5_bitmap(cached, a5_current_palette);
    m_tileCache[cacheKey] = bmp;
    return bmp;
}

void D2ClientWorld::LoadDT1sForLevel(int nLevelId)
{
    if (sgptDataTables == nullptr)
        return;

    D2LevelDefBin *levelDef = &sgptDataTables->pLevelDefBin[nLevelId];
    DWORD levelType = levelDef->dwLevelType;

    if (sgptDataTables->pLvlTypesTxt == nullptr ||
        (int)levelType >= sgptDataTables->nLvlTypesTxtRecordCount)
        return;

    D2LvlTypesTxt *lvlType = &sgptDataTables->pLvlTypesTxt[levelType];

    // Get the DT1 mask from LvlPrest if available
    DWORD dt1Mask = 0xFFFFFFFF;
    D2LvlPrestTxt *prest = D2Common_GetLvlPrestForLevel(nLevelId);
    if (prest != nullptr)
    {
        dt1Mask = prest->dwDt1Mask;
    }

    // Load each DT1 file referenced by the level type
    for (int i = 0; i < 32; i++)
    {
        if (!(dt1Mask & (1u << i)))
            continue;

        if (lvlType->szFile[i][0] == '\0')
            continue;

        char path[MAX_D2PATH];
        snprintf(path, MAX_D2PATH, "data\\global\\tiles\\%s", lvlType->szFile[i]);

        handle dt1 = engine->DT1_Load(path);
        if (dt1 == INVALID_HANDLE)
            continue;

        m_loadedDT1s.push_back(dt1);

        // Index all blocks in this DT1
        DWORD numBlocks = engine->DT1_GetNumBlocks(dt1);
        for (DWORD b = 0; b < numBlocks; b++)
        {
            DT1BlockInfo info;
            if (!engine->DT1_GetBlockInfo(dt1, b, &info))
                continue;

            TileKey key = {info.orientation, info.mainIndex, info.subIndex};
            TileEntry entry = {dt1, (int)b};
            m_tileLookup[key].push_back(entry);
        }
    }
}

const D2ClientWorld::TileEntry *D2ClientWorld::FindTileEntry(long orientation, long mainIndex, long subIndex)
{
    TileKey key = {orientation, mainIndex, subIndex};
    auto it = m_tileLookup.find(key);
    if (it == m_tileLookup.end() || it->second.empty())
        return nullptr;

    return &it->second[0];
}

void D2ClientWorld::LoadLevel(int nLevelId)
{
    Unload();

    if (sgptDataTables == nullptr ||
        sgptDataTables->pLevelDefBin == nullptr || nLevelId < 0)
    {
        snprintf(m_statusText, sizeof(m_statusText), "ERROR: No data tables (sgpt=%p, leveldef=%p)",
                 (void *)sgptDataTables,
                 sgptDataTables ? (void *)sgptDataTables->pLevelDefBin : nullptr);
        return;
    }

    if (nLevelId >= sgptDataTables->nLevelsTxtRecordCount)
    {
        snprintf(m_statusText, sizeof(m_statusText), "ERROR: Level %d >= record count %d",
                 nLevelId, sgptDataTables->nLevelsTxtRecordCount);
        return;
    }

    m_nCurrentLevel = nLevelId;

    D2LevelDefBin *levelDef = &sgptDataTables->pLevelDefBin[nLevelId];

    // Load DT1 files for this level type
    LoadDT1sForLevel(nLevelId);

    // Determine if this is a preset level (type 2)
    if (levelDef->dwDrlgType != 2)
    {
        snprintf(m_statusText, sizeof(m_statusText),
                 "Level %d: DrlgType=%d (not preset), DT1s=%d, tiles=%d",
                 nLevelId, (int)levelDef->dwDrlgType,
                 (int)m_loadedDT1s.size(), (int)m_tileLookup.size());
        return;
    }

    // Construct the level (loads DS1 into cache)
    int seed = 0;
    D2Common_ConstructSingleLevel(nLevelId, seed);

    // Load the DS1 to get the handle
    D2LvlPrestTxt *prest = D2Common_GetLvlPrestForLevel(nLevelId);
    if (prest == nullptr)
    {
        snprintf(m_statusText, sizeof(m_statusText),
                 "Level %d: No LvlPrest entry found (count=%d), DT1s=%d",
                 nLevelId, sgptDataTables->nLvlPrestTxtRecordCount,
                 (int)m_loadedDT1s.size());
        return;
    }

    // Pick the first non-empty DS1 file from the preset.
    // Note: dwFiles may read as 0 due to BIN alignment issues,
    // so we check the actual filename strings directly.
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
        snprintf(m_statusText, sizeof(m_statusText),
                 "Level %d: No DS1 filenames found in LvlPrest", nLevelId);
        return;
    }

    char ds1Path[MAX_D2PATH];
    snprintf(ds1Path, MAX_D2PATH, "data\\global\\tiles\\%s", ds1Name);
    m_ds1Handle = engine->DS1_Load(ds1Path);
    if (m_ds1Handle == INVALID_HANDLE)
    {
        snprintf(m_statusText, sizeof(m_statusText),
                 "Level %d: Failed to load DS1 '%s'", nLevelId, ds1Path);
        return;
    }

    engine->DS1_GetSize(m_ds1Handle, m_mapWidth, m_mapHeight);

    // Find the town entry warp object for spawn position
    FindTownEntrySpawn();

    // Center camera on the isometric center of the map
    float centerIsoX = (float)(m_mapWidth / 2 - m_mapHeight / 2) * HALF_W;
    float centerIsoY = (float)(m_mapWidth / 2 + m_mapHeight / 2) * HALF_H;
    m_cameraX = centerIsoX - SCREEN_W / 2.0f;
    m_cameraY = centerIsoY - SCREEN_H / 2.0f;

    // Set the palette for the level's act
    if (nLevelId < sgptDataTables->nLevelsTxtRecordCount &&
        sgptDataTables->pLevelsTxt != nullptr)
    {
        D2LevelsTxt *lvl = &sgptDataTables->pLevelsTxt[nLevelId];
        engine->renderer->SetGlobalPalette((D2Palettes)lvl->nPal);
    }

    // Get act number for palette lookup during tile rendering
    m_act = (int)engine->DS1_GetAct(m_ds1Handle) - 1;
    if (m_act < 0) m_act = 0;
    if (m_act > 4) m_act = 4;

    // Load DT1 tile bitmaps via the editor bridge pipeline.
    EnsureEditorBridgeInit();
    EditorBridge_SetPalette(m_act);
    editor_bridge_load_ds1(ds1Name);

    // Load level type DT1s into the editor pipeline
    {
        D2LevelDefBin *ld = &sgptDataTables->pLevelDefBin[nLevelId];
        DWORD lt = ld->dwLevelType;
        D2LvlTypesTxt *ltype = &sgptDataTables->pLvlTypesTxt[lt];
        DWORD mask = 0xFFFFFFFF;
        D2LvlPrestTxt *pr = D2Common_GetLvlPrestForLevel(nLevelId);
        if (pr != nullptr)
            mask = pr->dwDt1Mask;

        for (int i = 0; i < 32; i++)
        {
            if (!(mask & (1u << i)))
                continue;
            if (ltype->szFile[i][0] == '\0')
                continue;

            char dt1Path[MAX_D2PATH];
            snprintf(dt1Path, MAX_D2PATH, "data\\global\\tiles\\%s", ltype->szFile[i]);
            editor_bridge_dt1_add(dt1Path);
        }
    }

    // Restore default bitmap flags so subsequent bitmaps (UI, tokens)
    // are GPU-accelerated video bitmaps, not slow memory bitmaps.
    al_set_new_bitmap_flags(ALLEGRO_VIDEO_BITMAP);

    BuildEditorTileLookup();

    const char *levelName = "Unknown";
    if (sgptDataTables->pLevelsTxt != nullptr &&
        nLevelId < sgptDataTables->nLevelsTxtRecordCount)
    {
        levelName = sgptDataTables->pLevelsTxt[nLevelId].szLevelName;
    }

    snprintf(m_statusText, sizeof(m_statusText),
             "%s %dx%d DT1=%d ed=%d act=%d",
             levelName, m_mapWidth, m_mapHeight,
             (int)m_loadedDT1s.size(),
             (int)m_editorTileLookup.size(), m_act);
}

/*
 *	Ensure a render object exists for the given unit.
 *	Creates a token + render object on first call, updates mode on subsequent calls.
 */
void D2ClientWorld::EnsureUnitRender(D2UnitStrc *pUnit, int nModeOverride)
{
    if (pUnit == nullptr)
        return;

    int nMode = (nModeOverride >= 0) ? nModeOverride : (int)pUnit->dwMode;

    // Check if we already have a render for this unit
    for (auto &info : m_unitRenders)
    {
        if (info.dwUnitId == pUnit->dwUnitId && info.nUnitType == pUnit->nUnitType)
        {
            // Update mode if it changed
            if (info.nLastMode != nMode && info.renderObj != nullptr)
            {
                info.renderObj->SetTokenMode(nMode);
                info.nLastMode = nMode;
            }
            return;
        }
    }

    // Create new render info for this unit
    UnitRenderInfo info = {};
    info.dwUnitId = pUnit->dwUnitId;
    info.nUnitType = pUnit->nUnitType;
    info.nLastMode = nMode;
    info.token = nullptr;
    info.renderObj = nullptr;

    if (pUnit->nUnitType == UNIT_PLAYER)
    {
        int charClass = pUnit->nCharClass;
        if (charClass < 0 || charClass >= D2CLASS_MAX)
            charClass = 0;

        D2LOG(D2LogCat::Token, "EnsureUnitRender: creating token for class=%d (%s)",
            charClass, g_szClassTokens[charClass]);
        info.token = engine->graphics->CreateReference(TOKEN_CHAR, g_szClassTokens[charClass]);
        D2LOG(D2LogCat::Token, "EnsureUnitRender: token=%p", (void*)info.token);
    }
    else if (pUnit->nUnitType == UNIT_MONSTER)
    {
        // S05: town NPCs. Map the (synthetic) class id to a monster token.
        const char *token = D2_GetTownNPCToken((WORD)pUnit->dwClassId);
        if (token != nullptr)
        {
            D2LOG(D2LogCat::Token, "EnsureUnitRender: creating monster token '%s' (class=%d)",
                token, (int)pUnit->dwClassId);
            info.token = engine->graphics->CreateReference(TOKEN_MONSTER, token);
        }
    }

    if (info.token != nullptr)
    {
        info.renderObj = engine->renderer->AllocateObject(2);
        D2LOG(D2LogCat::Token, "EnsureUnitRender: renderObj=%p, attaching token", (void*)info.renderObj);
        info.renderObj->AttachTokenResource(info.token);
        info.renderObj->SetTokenHitClass(WC_HTH);
        info.renderObj->SetTokenMode(nMode);

        // Default armor appearance
        for (int i = 0; i < COMP_MAX; i++)
        {
            info.renderObj->SetTokenArmorLevel(i, "lit");
        }
    }

    m_unitRenders.push_back(info);
}

/*
 *	Clean up all unit render objects.
 */
void D2ClientWorld::CleanupUnitRenders()
{
    for (auto &info : m_unitRenders)
    {
        if (info.renderObj)
        {
            engine->renderer->Remove(info.renderObj);
        }
        if (info.token)
        {
            engine->graphics->DeleteReference(info.token);
        }
    }
    m_unitRenders.clear();
}

/*
 *	Compute a monster unit's on-screen draw anchor (feet), matching DrawUnits.
 */
void D2ClientWorld::GetUnitScreenAnchor(D2UnitStrc *pUnit, float &drawX, float &drawY)
{
    float sx, sy;
    TileToScreenF((float)pUnit->wX, (float)pUnit->wY, sx, sy);
    drawX = sx + HALF_W;
    drawY = sy + HALF_H;
}

/*
 *	Return the monster/NPC unit whose sprite covers the given screen point, or
 *	nullptr. Uses a humanoid-sized box above the feet anchor; ties break to the
 *	unit whose torso is closest to the cursor.
 */
D2UnitStrc *D2ClientWorld::PickUnit(float screenX, float screenY)
{
    if (gpGame == nullptr)
        return nullptr;

    D2UnitStrc *units[64];
    int n = gpGame->GetUnits().GetUnitsOfType(UNIT_MONSTER, units, 64);

    D2UnitStrc *best = nullptr;
    float bestDist = 1e18f;
    for (int i = 0; i < n; i++)
    {
        float ax, ay;
        GetUnitScreenAnchor(units[i], ax, ay);

        if (screenX >= ax - 32.0f && screenX <= ax + 32.0f &&
            screenY >= ay - 96.0f && screenY <= ay + 8.0f)
        {
            float dx = screenX - ax;
            float dy = screenY - (ay - 40.0f); // aim at torso
            float d = dx * dx + dy * dy;
            if (d < bestDist)
            {
                bestDist = d;
                best = units[i];
            }
        }
    }
    return best;
}

void D2ClientWorld::UpdateHover(float screenX, float screenY)
{
    D2UnitStrc *u = PickUnit(screenX, screenY);
    m_hoveredUnitId = (u != nullptr) ? u->dwUnitId : 0;
}

void D2ClientWorld::SetInteractMessage(const char *msg)
{
    if (msg == nullptr)
    {
        m_interactMsg[0] = '\0';
        m_interactMsgUntil = 0.0;
        return;
    }
    strncpy(m_interactMsg, msg, sizeof(m_interactMsg) - 1);
    m_interactMsg[sizeof(m_interactMsg) - 1] = '\0';
    m_interactMsgUntil = al_get_time() + 3.0; // visible for 3 seconds
}

/*
 *	Map a screen-space movement vector to a DCC direction index.
 *
 *	Rotation order: index 0 = South (screen-down), increasing clockwise
 *	(S, SW, W, NW, N, NE, E, SE for 8 directions). DCC files store the four
 *	diagonals first, then cardinals, then in-betweens, so the rotation index
 *	is remapped to the file's storage order (per the DCC format spec; verify
 *	facing in-game and adjust here if mirrored).
 */
static int MapScreenDirToDcc(float sdx, float sdy, int nDirs)
{
	static const int remap8[8] = { 4, 0, 5, 1, 6, 2, 7, 3 };
	static const int remap16[16] = { 4, 8, 0, 9, 5, 10, 1, 11, 6, 12, 2, 13, 7, 14, 3, 15 };
	static const int remap32[32] = { 4, 16, 8, 17, 0, 18, 9, 19, 5, 20, 10, 21, 1, 22, 11, 23,
									 6, 24, 12, 25, 2, 26, 13, 27, 7, 28, 14, 29, 3, 30, 15, 31 };
	const float TWO_PI = 6.2831853f;

	// 0 at screen-down (0,+1), increasing toward screen-left (-1,0)
	float angle = atan2f(-sdx, sdy);
	if (angle < 0)
		angle += TWO_PI;

	if (nDirs >= 32)
		return remap32[(int)(angle / (TWO_PI / 32.0f) + 0.5f) % 32];
	if (nDirs >= 16)
		return remap16[(int)(angle / (TWO_PI / 16.0f) + 0.5f) % 16];
	if (nDirs >= 8)
		return remap8[(int)(angle / (TWO_PI / 8.0f) + 0.5f) % 8];
	if (nDirs >= 4)
	{
		// 4-direction files hold only the diagonals: SW, NW, NE, SE
		return (int)((angle - TWO_PI / 8.0f) / (TWO_PI / 4.0f) + 4.5f) % 4;
	}
	return 0;
}

/*
 *	Draw all units in the world at their tile positions.
 */
void D2ClientWorld::DrawUnits()
{
    if (gpGame == nullptr)
        return;

    D2UnitStrc *pPlayer = gpGame->GetLocalPlayer();
    if (pPlayer == nullptr)
        return;

    float targetX = (float)pPlayer->wX;
    float targetY = (float)pPlayer->wY;

    // Initialize interpolated position on first frame
    if (m_playerDrawX < 0)
    {
        m_playerDrawX = targetX;
        m_playerDrawY = targetY;
    }

    // Constant-velocity motion toward the server's streamed tile, matching
    // retail: PATH_ComputeDirectionAndVelocity builds a fixed-magnitude
    // velocity vector that is integrated linearly every tick — there is no
    // easing, so arrival is exact and the walk never "slides" to a stop.
    // Ground speed mirrors the server (charstats.txt): walk 6 / run 9
    // subtiles per second.
    double now = al_get_time();
    float dt = (m_playerMoveTime > 0.0) ? (float)(now - m_playerMoveTime) : 0.0f;
    m_playerMoveTime = now;
    if (dt > 0.25f)
        dt = 0.25f; // resync after a stall instead of teleporting

    bool bMoveMode = (pPlayer->dwMode == PLRMODE_WL || pPlayer->dwMode == PLRMODE_RN ||
                      pPlayer->dwMode == PLRMODE_TW);
    if (bMoveMode)
        m_playerLastMoveMode = (int)pPlayer->dwMode;

    float prevDrawX = m_playerDrawX;
    float prevDrawY = m_playerDrawY;
    float dx = targetX - m_playerDrawX;
    float dy = targetY - m_playerDrawY;
    float dist = sqrtf(dx * dx + dy * dy);
    if (dist > 0.0f)
    {
        float fVelocity = (m_playerLastMoveMode == PLRMODE_RN) ? 9.0f : 6.0f;
        // The server streams one node ahead; if we've fallen further behind
        // (dropped frame, rapid re-clicks) catch up faster rather than lag.
        if (dist > 2.0f)
            fVelocity *= 1.0f + (dist - 2.0f) * 0.5f;
        float step = fVelocity * dt;
        if (step >= dist)
        {
            m_playerDrawX = targetX;
            m_playerDrawY = targetY;
        }
        else
        {
            m_playerDrawX += dx / dist * step;
            m_playerDrawY += dy / dist * step;
        }
    }

    // Hold the walk/run animation until the drawn position has actually
    // arrived — the server flips to town-neutral the tick it lands on the
    // final tile, but our draw position is still up to a node behind.
    bool bStillMoving = (dist > 0.05f);
    int nEffectiveMode = (int)pPlayer->dwMode;
    if (!bMoveMode && bStillMoving && m_playerLastMoveMode >= 0)
        nEffectiveMode = m_playerLastMoveMode;

    // Center camera on interpolated player position
    m_cameraX = (m_playerDrawX - m_playerDrawY) * (float)HALF_W - SCREEN_W / 2.0f;
    m_cameraY = (m_playerDrawX + m_playerDrawY) * (float)HALF_H - SCREEN_H / 2.0f;

    // Convert interpolated position to screen coords
    float sx, sy;
    TileToScreenF(m_playerDrawX, m_playerDrawY, sx, sy);
    float drawX = sx + HALF_W;
    float drawY = sy + HALF_H;

    // Try token-based rendering
    EnsureUnitRender(pPlayer, nEffectiveMode);
    bool tokenDrawn = false;
    int tokenFrames = 0;
    static bool s_loggedOnce = false;
    for (auto &info : m_unitRenders)
    {
        if (info.dwUnitId == pPlayer->dwUnitId && info.renderObj != nullptr)
        {
            // Face the current path corner (wTargetX/Y — the server streams
            // the node where direction next changes). This matches retail,
            // where facing comes from the path direction toward the current
            // waypoint (PATH_CalcDirectionAndAngle) the same tick the walk
            // starts — constant along straight runs, no per-step wobble.
            // When idle, keep the last facing.
            float ddx, ddy;
            if (bMoveMode || bStillMoving)
            {
                ddx = (float)pPlayer->wTargetX - m_playerDrawX;
                ddy = (float)pPlayer->wTargetY - m_playerDrawY;
            }
            else
            {
                ddx = m_playerDrawX - prevDrawX;
                ddy = m_playerDrawY - prevDrawY;
            }
            float sdx = (ddx - ddy) * (float)HALF_W;
            float sdy = (ddx + ddy) * (float)HALF_H;
            if (sdx * sdx + sdy * sdy > 0.25f)
            {
                int nDirs = info.renderObj->GetTokenDirectionCount();
                info.renderObj->SetAnimationDirection(MapScreenDirToDcc(sdx, sdy, nDirs));
            }

            info.renderObj->SetDrawCoords((int)drawX, (int)drawY, 0, 0);
            info.renderObj->Draw();
            tokenFrames = info.renderObj->GetAnimFrameCount();
            tokenDrawn = (tokenFrames > 0);
            if (!s_loggedOnce)
            {
                D2LOG(D2LogCat::Token, "DrawUnits: first draw, frames=%d drawn=%d", tokenFrames, tokenDrawn ? 1 : 0);
                s_loggedOnce = true;
            }
            break;
        }
    }
    if (!s_loggedOnce && m_unitRenders.empty())
    {
        D2LOG_ERROR(D2LogCat::Token, "DrawUnits: no unit renders created!");
        s_loggedOnce = true;
    }

    // Fallback marker only when the token failed to render
    if (!tokenDrawn)
    {
        float mx = drawX, my = drawY - 4.0f;
        al_draw_filled_triangle(mx, my - 12, mx - 8, my, mx + 8, my,
            al_map_rgba(220, 180, 50, 220));
        al_draw_filled_triangle(mx, my + 12, mx - 8, my, mx + 8, my,
            al_map_rgba(180, 140, 30, 220));
        al_draw_circle(mx, my, 10.0f, al_map_rgba(255, 220, 80, 255), 1.5f);
    }

    // Draw monster/NPC units (S05) at their tile positions relative to the
    // camera already centered on the player.
    D2UnitStrc *monsters[64];
    int nMonsters = gpGame->GetUnits().GetUnitsOfType(UNIT_MONSTER, monsters, 64);
    for (int m = 0; m < nMonsters; m++)
    {
        D2UnitStrc *pMon = monsters[m];
        EnsureUnitRender(pMon);

        // Find this monster's render info (holds interpolation state).
        UnitRenderInfo *ri = nullptr;
        for (auto &info : m_unitRenders)
        {
            if (info.dwUnitId == pMon->dwUnitId && info.nUnitType == UNIT_MONSTER)
            {
                ri = &info;
                break;
            }
        }

        // S09: smooth interpolation. While walking, dead-reckon toward the
        // server's target (from NPCMOVECOORD); otherwise sit at the
        // authoritative position (set on NPCSTOP).
        bool moving = (pMon->dwMode == MONMODE_WL || pMon->dwMode == MONMODE_RN);
        float tgtX = moving ? (float)pMon->wTargetX : (float)pMon->wX;
        float tgtY = moving ? (float)pMon->wTargetY : (float)pMon->wY;

        float tileX = (float)pMon->wX, tileY = (float)pMon->wY;
        if (ri != nullptr)
        {
            if (!ri->bDrawInit)
            {
                ri->fDrawTileX = (float)pMon->wX;
                ri->fDrawTileY = (float)pMon->wY;
                ri->bDrawInit = true;
            }
            // Constant-velocity motion like the player (retail integrates a
            // fixed velocity vector; no easing). Town NPCs walk ~4 subtiles
            // per second (monstats.txt Velocity for town folk).
            float prevX = ri->fDrawTileX, prevY = ri->fDrawTileY;
            float mdx = tgtX - ri->fDrawTileX;
            float mdy = tgtY - ri->fDrawTileY;
            float mdist = sqrtf(mdx * mdx + mdy * mdy);
            if (mdist > 0.0f)
            {
                float fVel = 4.0f;
                if (mdist > 2.0f)
                    fVel *= 1.0f + (mdist - 2.0f) * 0.5f;
                float mstep = fVel * dt;
                if (mstep >= mdist)
                {
                    ri->fDrawTileX = tgtX;
                    ri->fDrawTileY = tgtY;
                }
                else
                {
                    ri->fDrawTileX += mdx / mdist * mstep;
                    ri->fDrawTileY += mdy / mdist * mstep;
                }
            }
            tileX = ri->fDrawTileX;
            tileY = ri->fDrawTileY;

            // Face the movement direction (screen-space delta). Monster/NPC
            // tokens often lack a COF, and the DCC decoder only yields
            // direction 0 today (S03), so facing is stored but uses a fixed
            // 8-direction remap rather than querying the COF direction count
            // (which is the crashy path for COF-less monster tokens).
            if (ri->renderObj != nullptr)
            {
                float ddx = ri->fDrawTileX - prevX;
                float ddy = ri->fDrawTileY - prevY;
                float sdx = (ddx - ddy) * (float)HALF_W;
                float sdy = (ddx + ddy) * (float)HALF_H;
                if (sdx * sdx + sdy * sdy > 0.25f)
                    ri->renderObj->SetAnimationDirection(MapScreenDirToDcc(sdx, sdy, 8));
            }
        }

        float msx, msy;
        TileToScreenF(tileX, tileY, msx, msy);
        float mDrawX = msx + HALF_W;
        float mDrawY = msy + HALF_H;

        // Cull off-screen units.
        if (mDrawX < -128 || mDrawX > SCREEN_W + 128 ||
            mDrawY < -256 || mDrawY > SCREEN_H + 128)
            continue;

        bool isHovered = (pMon->dwUnitId == m_hoveredUnitId);
        bool isSelected = (pMon->dwUnitId == m_selectedUnitId);

        // Selection/hover ring at the unit's feet (drawn under the sprite).
        if (isHovered || isSelected)
        {
            ALLEGRO_COLOR ring = isSelected ? al_map_rgba(255, 230, 120, 230)
                                            : al_map_rgba(200, 200, 200, 180);
            al_draw_ellipse(mDrawX, mDrawY, 26.0f, 13.0f, ring, 2.0f);
        }

        bool monDrawn = false;
        if (ri != nullptr && ri->renderObj != nullptr)
        {
            ri->renderObj->SetDrawCoords((int)mDrawX, (int)mDrawY, 0, 0);
            ri->renderObj->Draw();
            monDrawn = (ri->renderObj->GetAnimFrameCount() > 0);
        }

        // Fallback marker (blue) when the NPC token failed to render.
        if (!monDrawn)
        {
            al_draw_filled_circle(mDrawX, mDrawY - 6, 6.0f, al_map_rgba(80, 140, 220, 220));
            al_draw_circle(mDrawX, mDrawY - 6, 7.0f, al_map_rgba(160, 200, 255, 255), 1.5f);
        }

        // Name label above the hovered/selected NPC.
        if ((isHovered || isSelected) && m_hoverText != nullptr)
        {
            const char *name = D2_GetTownNPCName((WORD)pMon->dwClassId);
            if (name != nullptr)
            {
                char16_t wide[64];
                int wi = 0;
                for (; name[wi] != '\0' && wi < 63; wi++)
                    wide[wi] = (char16_t)(unsigned char)name[wi];
                wide[wi] = 0;
                m_hoverText->SetText(wide);
                m_hoverText->SetDrawCoords((int)(mDrawX - 40), (int)(mDrawY - 110), 0, 0);
                m_hoverText->Draw();
            }
        }
    }

    // Transient interaction message (e.g. "Talking to Warriv"), centered near
    // the top of the play area.
    if (m_interactText != nullptr && m_interactMsg[0] != '\0' &&
        al_get_time() < m_interactMsgUntil)
    {
        char16_t wide[64];
        int wi = 0;
        for (; m_interactMsg[wi] != '\0' && wi < 63; wi++)
            wide[wi] = (char16_t)(unsigned char)m_interactMsg[wi];
        wide[wi] = 0;
        m_interactText->SetText(wide);
        m_interactText->SetDrawCoords(SCREEN_W / 2 - 100, 60, 0, 0);
        m_interactText->Draw();
    }

    // Store token debug info for the debug overlay
    m_tokenDebugFrames = tokenFrames;
}

/*
 *	Find the town entry spawn point by scanning DS1 objects.
 *	Looks for warp/portal objects (type 59, 60) or the town start
 *	dummy object. Falls back to map center if none found.
 *	DS1 object coordinates are in subtiles (5 per tile).
 */
void D2ClientWorld::FindTownEntrySpawn()
{
    m_spawnX = (WORD)(m_mapWidth / 2);
    m_spawnY = (WORD)(m_mapHeight / 2);

    if (m_ds1Handle == INVALID_HANDLE)
        return;

    DWORD numObjects = engine->DS1_GetObjectCount(m_ds1Handle);
    D2LOG(D2LogCat::General, "DS1 has %d objects, scanning for town entry...", (int)numObjects);

    // Scan all objects, log them, and pick the best spawn point.
    // Priority: type 59/60 (portal) > first object with reasonable coords > map center
    bool foundWarp = false;
    for (DWORD i = 0; i < numObjects; i++)
    {
        const DS1Object &obj = engine->DS1_GetObject(m_ds1Handle, i);
        D2LOG_DEBUG(D2LogCat::General, "  obj[%d]: type=%d id=%d pos=(%d,%d)",
            (int)i, (int)obj.dwType, (int)obj.dwId, (int)obj.dwX, (int)obj.dwY);

        // DS1 object coords are in subtiles (5 per tile)
        WORD tileX = (WORD)(obj.dwX / 5);
        WORD tileY = (WORD)(obj.dwY / 5);

        // Town portal / permanent portal
        if (obj.dwType == 59 || obj.dwType == 60)
        {
            m_spawnX = tileX;
            m_spawnY = tileY;
            foundWarp = true;
            D2LOG(D2LogCat::General, "  -> Town warp found at tile (%d,%d)", (int)m_spawnX, (int)m_spawnY);
        }
    }

    if (!foundWarp)
    {
        D2LOG(D2LogCat::General, "  No warp object found, using map center (%d,%d)", (int)m_spawnX, (int)m_spawnY);
    }
}

void D2ClientWorld::ScrollCamera(float dx, float dy)
{
    m_cameraX += dx;
    m_cameraY += dy;
}

void D2ClientWorld::CenterCameraOnTile(int tileX, int tileY)
{
    m_cameraX = (float)(tileX - tileY) * HALF_W - SCREEN_W / 2.0f;
    m_cameraY = (float)(tileX + tileY) * HALF_H - SCREEN_H / 2.0f;
}

void D2ClientWorld::Draw()
{
    static float black[] = {0.0f, 0.0f, 0.0f, 1.0f};

    engine->renderer->Clear();
    engine->renderer->DrawRectangle(0, 0, (float)SCREEN_W, (float)SCREEN_H, 0, nullptr, black);

    if (m_ds1Handle == INVALID_HANDLE || m_mapWidth <= 0 || m_mapHeight <= 0)
    {
        // Still draw debug text even when no map is loaded
        if (m_debugText && m_statusText[0] != '\0')
        {
            char16_t wideStatus[256];
            for (int i = 0; i < 256; i++)
            {
                wideStatus[i] = (char16_t)(unsigned char)m_statusText[i];
                if (m_statusText[i] == '\0')
                    break;
            }
            m_debugText->SetText(wideStatus);
            m_debugText->Draw();
        }
        return;
    }

    // Draw floor tiles
    for (int ty = 0; ty < m_mapHeight; ty++)
    {
        for (int tx = 0; tx < m_mapWidth; tx++)
        {
            float sx, sy;
            TileToScreen(tx, ty, sx, sy);

            if (sx + TILE_WIDTH < 0 || sx > SCREEN_W ||
                sy + TILE_HEIGHT < 0 || sy > SCREEN_H + 200)
                continue;

            DS1Cell *floorCell = engine->DS1_GetCellAt(m_ds1Handle, tx, ty, DS1Cell_Floor);
            if (floorCell == nullptr)
                continue;

            if (floorCell->prop1 == 0 && floorCell->prop2 == 0 &&
                floorCell->prop3 == 0 && floorCell->prop4 == 0)
                continue;

            long mainIndex, subIndex;
            DecodeCellProps(floorCell, mainIndex, subIndex);

            const EditorTileEntry *entry = FindEditorTile(0, mainIndex, subIndex);
            if (entry == nullptr)
                continue;

            ALLEGRO_BITMAP *tileBmp = DecodeTileBitmap(entry->dt1Index, entry->blockIndex, m_act);
            if (tileBmp)
                al_draw_bitmap(tileBmp, sx, sy, 0);
        }
    }

    // Draw wall tiles on top using actual DT1 tile bitmaps
    for (int ty = 0; ty < m_mapHeight; ty++)
    {
        for (int tx = 0; tx < m_mapWidth; tx++)
        {
            float sx, sy;
            TileToScreen(tx, ty, sx, sy);

            if (sx + TILE_WIDTH < 0 || sx > SCREEN_W ||
                sy + 400 < 0 || sy > SCREEN_H + 200)
                continue;

            DS1Cell *wallCell = engine->DS1_GetCellAt(m_ds1Handle, tx, ty, DS1Cell_Wall);
            if (wallCell == nullptr)
                continue;

            if (wallCell->prop1 == 0 && wallCell->prop2 == 0 &&
                wallCell->prop3 == 0 && wallCell->prop4 == 0)
                continue;

            long mainIndex, subIndex;
            DecodeCellProps(wallCell, mainIndex, subIndex);
            long orientation = wallCell->orientation;

            if (orientation == 0)
                continue;

            const EditorTileEntry *entry = FindEditorTile(orientation, mainIndex, subIndex);
            if (entry == nullptr)
                continue;

            ALLEGRO_BITMAP *tileBmp = DecodeTileBitmap(entry->dt1Index, entry->blockIndex, m_act);
            if (tileBmp)
            {
                int bmpH = al_get_bitmap_height(tileBmp);
                float wallY = sy + TILE_HEIGHT - (float)bmpH;
                al_draw_bitmap(tileBmp, sx, wallY, 0);
            }
        }
    }

    // Draw units (players, NPCs) as animated tokens
    DrawUnits();

    // Draw debug overlay with player status
    if (m_debugText)
    {
        char dbg[256];
        if (gpGame == nullptr)
        {
            snprintf(dbg, sizeof(dbg), "%s gpGame=NULL", m_statusText);
        }
        else
        {
            D2UnitStrc *pl = gpGame->GetLocalPlayer();
            if (pl == nullptr)
                snprintf(dbg, sizeof(dbg), "%s player=NULL id=%d", m_statusText, (int)gpGame->GetLocalPlayerId());
            else
                snprintf(dbg, sizeof(dbg), "%s @%d,%d tgt=%d,%d mode=%d tok=%d sel=%u",
                    m_statusText, (int)pl->wX, (int)pl->wY,
                    (int)pl->wTargetX, (int)pl->wTargetY, (int)pl->dwMode,
                    m_tokenDebugFrames, m_selectedUnitId);
        }
        char16_t wideStatus[256];
        for (int i = 0; i < 256; i++)
        {
            wideStatus[i] = (char16_t)(unsigned char)dbg[i];
            if (dbg[i] == '\0')
                break;
        }
        m_debugText->SetText(wideStatus);
        m_debugText->Draw();
    }
}
