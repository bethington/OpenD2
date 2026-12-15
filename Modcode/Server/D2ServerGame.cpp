#include "D2ServerGame.hpp"
#include "../../Shared/D2TownNPCs.hpp"
#include "../../Shared/D2Combat.hpp"

// engine is declared in D2Server.cpp
extern D2ModuleImportStrc *engine;

D2ServerGame *gpServerGame = nullptr;

/*
 *	Next unit ID counter. Incremented each time a unit is created.
 *	Starts at 1 (0 is reserved/invalid).
 */
static DWORD sgdwNextUnitId = 1;

D2ServerGame::D2ServerGame()
	: m_dwFrameCount(0),
	  m_dwMapSeed(0),
	  m_nCurrentAct(0),
	  m_nDifficulty(0),
	  m_bExpansion(false),
	  m_bInitialized(false),
	  m_dwLocalPlayerId(0),
	  m_nCurrentLevel(0),
	  m_playerPathLen(0),
	  m_playerPathIndex(0),
	  m_playerMoveAccum(0),
	  m_numNPCs(0),
	  m_dwPlayerAttackTarget(0),
	  m_nPlayerAttackCooldown(0)
{
}

/*
 *	Derive a deterministic per-unit RNG seed from the map seed and unit id.
 *	Retail seeds UnitAny.dwSeed2 during unit creation from the game seed; AI and
 *	combat then pull from that per-unit 64-bit stream (see MONSTER_UpdateAI
 *	0x6fc39662). This mix is a faithful-STREAM stand-in: deterministic, distinct
 *	per unit, and never all-zero. Porting the exact retail spawn-seed derivation
 *	is the remaining faithfulness follow-up; the RNG algorithm itself is now
 *	exact (Shared/D2Seed.hpp, proven by Tools/d2conform).
 */
static void SeedUnitRng(D2Seed *pSeed, DWORD dwMapSeed, DWORD dwUnitId)
{
	pSeed->dwLoSeed = (dwMapSeed ^ (dwUnitId * 2654435761u)) + 0x9E3779B9u;
	pSeed->dwHiSeed = ((dwUnitId + 1u) * 40503u) ^ (dwMapSeed * 0x6AC690C5u);
	if ((pSeed->dwLoSeed | pSeed->dwHiSeed) == 0) // never a dead all-zero seed
		pSeed->dwLoSeed = dwUnitId | 1u;
}

D2ServerGame::~D2ServerGame()
{
	m_units.Clear();
}

/*
 *	Initialize the server game from game config.
 *	In single-player, this reads from the config's character settings.
 *	Creates the local player unit and sends ASSIGNPLAYER to the client.
 */
/*
 *	Derive character class from the boolean flags in D2GameConfigStrc.
 */
static BYTE DeriveCharClass(D2GameConfigStrc *pConfig)
{
	if (pConfig->bAmazon)
		return D2CLASS_AMAZON;
	if (pConfig->bSorceress)
		return D2CLASS_SORCERESS;
	if (pConfig->bNecromancer)
		return D2CLASS_NECROMANCER;
	if (pConfig->bPaladin)
		return D2CLASS_PALADIN;
	if (pConfig->bBarbarian)
		return D2CLASS_BARBARIAN;
	if (pConfig->bDruid)
		return D2CLASS_DRUID;
	if (pConfig->bAssassin)
		return D2CLASS_ASSASSIN;
	return D2CLASS_BARBARIAN; // fallback
}

void D2ServerGame::InitFromSave(D2GameConfigStrc *pConfig, OpenD2ConfigStrc *pOpenConfig)
{
	if (m_bInitialized)
	{
		return;
	}

	m_nDifficulty = pConfig->nDifficulty;
	m_nCurrentAct = (BYTE)pConfig->dwAct;
	m_bExpansion = (pConfig->dwExpansion != 0);

	BYTE nCharClass = DeriveCharClass(pConfig);

	// Build the collision/walkability grid for the starting level. Only the
	// Act 1 town is playable right now (matches the client's forced load);
	// later slices pass the real level from the load sequence.
	m_nCurrentLevel = D2LEVEL_ACT1_TOWN;
	bool bCollision = m_collision.BuildForLevel(m_nCurrentLevel, engine);

	// Spawn at the map center (the town entry fallback the client also uses),
	// snapped to the nearest walkable tile so pathfinding can start.
	WORD spawnX = 30, spawnY = 30;
	if (bCollision)
	{
		int cx = m_collision.GetWidth() / 2;
		int cy = m_collision.GetHeight() / 2;
		// Nudge to a walkable tile via a small outward search.
		int found = 0;
		for (int r = 0; r <= 12 && !found; r++)
		{
			for (int dy = -r; dy <= r && !found; dy++)
			{
				for (int dx = -r; dx <= r && !found; dx++)
				{
					if (m_collision.IsWalkable(cx + dx, cy + dy))
					{
						spawnX = (WORD)(cx + dx);
						spawnY = (WORD)(cy + dy);
						found = 1;
					}
				}
			}
		}
		engine->Print(PRIORITY_MESSAGE,
			"D2Server: collision grid %dx%d, %d walkable tiles, spawn (%d,%d)",
			m_collision.GetWidth(), m_collision.GetHeight(),
			m_collision.GetWalkableCount(), (int)spawnX, (int)spawnY);
	}
	else
	{
		engine->Print(PRIORITY_MESSAGE,
			"D2Server: collision build FAILED for level %d, movement will be unconstrained",
			m_nCurrentLevel);
	}

	// Create the local player at the resolved spawn tile.
	D2UnitStrc *pPlayer = CreatePlayer(
		sgdwNextUnitId++,
		nCharClass,
		pConfig->szCharName,
		spawnX, spawnY);

	if (pPlayer != nullptr)
	{
		m_dwLocalPlayerId = pPlayer->dwUnitId;

		// Note: In local server mode, the client creates its own player unit
		// at load state 9 (D2Client.cpp) because the server frame runs before
		// the client has created D2ClientGame. The ASSIGNPLAYER packet would
		// arrive while gpGame is still nullptr and be dropped.
		// Once we implement proper loading synchronization, the server will
		// send ASSIGNPLAYER and the client workaround will be removed.
	}

	// Spawn the town NPCs (units only). Announce them to the client from a
	// scheduled event ~1s in (the local client game is created after the
	// server's first frames). Give each NPC a recurring "think" event — the
	// AI substrate S10 fills in — staggered so they don't all fire together.
	SpawnTownNPCs();
	m_events.Schedule(25, D2SEVT_ANNOUNCE_NPCS, 0, 0);
	for (int i = 0; i < m_numNPCs; i++)
		m_events.Schedule(30 + i * 3, D2SEVT_MONSTER_THINK, m_npcIds[i], 0);

	m_bInitialized = true;

	engine->Print(PRIORITY_MESSAGE, "D2Server: Game initialized, player '%s' created (id=%d)",
				  pConfig->szCharName, m_dwLocalPlayerId);
}

/*
 *	Main server tick. Called at 25 FPS.
 *	Iterates all unit types and runs their update logic.
 */
void D2ServerGame::Tick()
{
	m_dwFrameCount++;

	// Drain all events due this tick (S08). Events may reschedule themselves.
	D2ServerEvent evt;
	while (m_events.PopDue(m_dwFrameCount, evt))
	{
		DispatchEvent(evt);
	}

	UpdatePlayers();
	UpdateMonsters();
	UpdateCombat();
}

/*
 *	Run one due scheduled event (S08).
 */
void D2ServerGame::DispatchEvent(const D2ServerEvent &evt)
{
	switch (evt.type)
	{
	case D2SEVT_ANNOUNCE_NPCS:
		SendNPCAssignments();
		break;
	case D2SEVT_MONSTER_THINK:
		MonsterThink(evt.unitId);
		break;
	default:
		break;
	}
}

/*
 *	Recurring per-monster AI tick. A stub for now — S10 fills in target search
 *	and probabilistic actions (per D2Game MONSTER_UpdateAI). It reschedules
 *	itself ~10 ticks out, matching the original's AI event cadence, so the event
 *	queue keeps a steady per-monster heartbeat that AI can hook into.
 */
void D2ServerGame::MonsterThink(DWORD dwUnitId)
{
	D2UnitStrc *pMon = m_units.FindUnit(UNIT_MONSTER, dwUnitId);
	if (pMon == nullptr)
		return; // unit gone — let the event lapse

	// Ported from D2Game MONSTER_UpdateAI (0x6fc39662): acquire a target, and
	// if found engage (80% roll, < 0x50) by walking toward it (per
	// MONSTER_ProcessUnitTargetDistance mode-2 walk); with no target, 20% roll
	// (< 0x14) to wander. Town NPCs are non-hostile and stay static. Attack
	// (the 30% attack-transition when adjacent) is S11 combat.
	if (D2_IsMonsterHostile((WORD)pMon->dwClassId))
	{
		static const int AGGRO_RANGE = 18;
		D2UnitStrc *pPlayer = m_units.FindUnit(UNIT_PLAYER, m_dwLocalPlayerId);
		if (pPlayer != nullptr)
		{
			int dx = (int)pPlayer->wX - (int)pMon->wX;
			int dy = (int)pPlayer->wY - (int)pMon->wY;
			int adx = dx < 0 ? -dx : dx;
			int ady = dy < 0 ? -dy : dy;
			int dist = adx > ady ? adx : ady; // chebyshev distance

			if (dist <= 1)
			{
				// Adjacent: stop moving, then a 30% chance to attack (matches
				// MONSTER_UpdateAI's idle attack-transition roll, < 0x1E).
				if (pMon->dwMode == MONMODE_WL || pMon->dwMode == MONMODE_RN)
					StopMonster(pMon);
				if ((int)D2Lib::smrand(&pMon->seed, 100) < 30)
					ResolveAttack(pMon, pPlayer, false);
			}
			else if (dist <= AGGRO_RANGE)
			{
				// Target in range: 80% chance to (re)pursue toward the player.
				if ((int)D2Lib::smrand(&pMon->seed, 100) < 80)
				{
					// Aim for the tile beside the player on the monster's side,
					// so the chaser ends up adjacent rather than overlapping.
					int sx = dx < 0 ? 1 : (dx > 0 ? -1 : 0);
					int sy = dy < 0 ? 1 : (dy > 0 ? -1 : 0);
					int tx = (int)pPlayer->wX + sx;
					int ty = (int)pPlayer->wY + sy;
					if (!m_collision.IsBuilt() || m_collision.IsWalkable(tx, ty))
						StartMonsterMove(pMon, (WORD)tx, (WORD)ty);
				}
			}
			else if (pMon->dwMode == MONMODE_NU && (int)D2Lib::smrand(&pMon->seed, 100) < 20)
			{
				// No target in range: idle-wander to a nearby walkable tile.
				int baseX = (int)pMon->wX, baseY = (int)pMon->wY;
				for (int tries = 0; tries < 6; tries++)
				{
					int wx = (int)D2Lib::smrand(&pMon->seed, 7) - 3;
					int wy = (int)D2Lib::smrand(&pMon->seed, 7) - 3;
					int tx = baseX + wx, ty = baseY + wy;
					if ((wx != 0 || wy != 0) && m_collision.IsBuilt() &&
						m_collision.IsWalkable(tx, ty))
					{
						StartMonsterMove(pMon, (WORD)tx, (WORD)ty);
						break;
					}
				}
			}
		}
	}

	m_events.Schedule(m_dwFrameCount + 10, D2SEVT_MONSTER_THINK, dwUnitId, 0);
}

/*
 *	Create a player unit and add it to the unit list.
 */
D2UnitStrc *D2ServerGame::CreatePlayer(DWORD dwUnitId, BYTE nCharClass,
									   const char *szName, WORD wX, WORD wY)
{
	D2UnitStrc *pUnit = new D2UnitStrc();
	memset(pUnit, 0, sizeof(D2UnitStrc));

	pUnit->nUnitType = UNIT_PLAYER;
	pUnit->dwClassId = nCharClass;
	pUnit->dwUnitId = dwUnitId;
	pUnit->dwMode = PLRMODE_TN; // Town neutral
	pUnit->dwFlags = UNITSTATE_NONE;
	pUnit->wX = wX;
	pUnit->wY = wY;
	pUnit->wTargetX = wX;
	pUnit->wTargetY = wY;
	pUnit->nCharClass = nCharClass;

	if (szName != nullptr)
	{
		strncpy(pUnit->szName, szName, 15);
		pUnit->szName[15] = '\0';
	}

	// Placeholder stats until the client syncs the real save stats via
	// D2CPACKET_SETCHARSTATS (S07); overwritten on the player's first frame.
	pUnit->dwHP = 100 << 8;
	pUnit->dwHPMax = 100 << 8;
	pUnit->dwMana = 50 << 8;
	pUnit->dwManaMax = 50 << 8;
	pUnit->dwStamina = 100 << 8;
	pUnit->dwStaminaMax = 100 << 8;
	pUnit->dwLevel = 1;
	pUnit->nLightRadius = 13;

	SeedUnitRng(&pUnit->seed, m_dwMapSeed, dwUnitId);

	m_units.AddUnit(pUnit);
	return pUnit;
}

/*
 *	Create a monster/NPC unit. (Expanded in slice S05)
 */
D2UnitStrc *D2ServerGame::CreateMonster(DWORD dwUnitId, WORD wClassId,
										WORD wX, WORD wY)
{
	D2UnitStrc *pUnit = new D2UnitStrc();
	memset(pUnit, 0, sizeof(D2UnitStrc));

	pUnit->nUnitType = UNIT_MONSTER;
	pUnit->dwClassId = wClassId;
	pUnit->dwUnitId = dwUnitId;
	pUnit->dwMode = MONMODE_NU; // Neutral
	pUnit->dwFlags = UNITSTATE_NONE;
	pUnit->wX = wX;
	pUnit->wY = wY;
	pUnit->wTargetX = wX;
	pUnit->wTargetY = wY;

	pUnit->dwHP = 50 << 8;
	pUnit->dwHPMax = 50 << 8;
	pUnit->nLightRadius = 0;

	SeedUnitRng(&pUnit->seed, m_dwMapSeed, dwUnitId);

	m_units.AddUnit(pUnit);
	return pUnit;
}

void D2ServerGame::RemoveUnit(D2UnitType nType, DWORD dwUnitId)
{
	m_units.RemoveUnit(nType, dwUnitId);
}

D2UnitStrc *D2ServerGame::FindUnit(D2UnitType nType, DWORD dwUnitId)
{
	return m_units.FindUnit(nType, dwUnitId);
}

/*
 *	Handle a packet from the client.
 *	This is the server-side dispatch for client actions.
 *	(Expanded in slices S02, S06, S09)
 */
void D2ServerGame::HandleClientPacket(D2Packet *pPacket)
{
	BYTE *data = (BYTE *)pPacket;

	switch (pPacket->nPacketType)
	{
	case D2CPACKET_WALKCOORD:
	case D2CPACKET_RUNCOORD:
	{
		// Walk/run to coordinate
		// Format: BYTE type, WORD x, WORD y
		WORD wTargetX = *(WORD *)(data + 1);
		WORD wTargetY = *(WORD *)(data + 3);
		bool bRunning = (pPacket->nPacketType == D2CPACKET_RUNCOORD);

		D2UnitStrc *pPlayer = m_units.FindUnit(UNIT_PLAYER, m_dwLocalPlayerId);
		if (pPlayer != nullptr)
		{
			pPlayer->wTargetX = wTargetX;
			pPlayer->wTargetY = wTargetY;
			pPlayer->dwMode = bRunning ? PLRMODE_RN : PLRMODE_WL;

			// Compute an A* path around obstacles (S04). Falls back to
			// straight-line movement inside UpdatePlayers if no grid/path.
			StartPlayerPath(pPlayer, wTargetX, wTargetY, bRunning);

			SendPlayerMoveCoord(pPlayer, bRunning);
		}
		break;
	}
	case D2CPACKET_SETCHARSTATS:
	{
		// S07: adopt the local player's real stats (parsed from the .d2s by the
		// client) into the authoritative server unit, replacing the CreatePlayer
		// defaults. Layout matches D2Client_ApplySaveStatsToPlayer.
		D2UnitStrc *pPlayer = m_units.FindUnit(UNIT_PLAYER, m_dwLocalPlayerId);
		if (pPlayer != nullptr)
		{
			pPlayer->nStrength = *(WORD *)(data + 1);
			pPlayer->nDexterity = *(WORD *)(data + 3);
			pPlayer->nVitality = *(WORD *)(data + 5);
			pPlayer->nEnergy = *(WORD *)(data + 7);
			pPlayer->dwHP = *(DWORD *)(data + 9);
			pPlayer->dwHPMax = *(DWORD *)(data + 13);
			pPlayer->dwMana = *(DWORD *)(data + 17);
			pPlayer->dwManaMax = *(DWORD *)(data + 21);
			pPlayer->dwStamina = *(DWORD *)(data + 25);
			pPlayer->dwStaminaMax = *(DWORD *)(data + 29);
			pPlayer->dwLevel = *(WORD *)(data + 33);
			pPlayer->dwExp = *(DWORD *)(data + 35);
			pPlayer->dwGold = *(DWORD *)(data + 39);

			engine->Print(PRIORITY_MESSAGE,
				"D2Server: player stats synced - Lv%d HP%d/%d STR%d",
				(int)pPlayer->dwLevel, (int)(pPlayer->dwHP >> 8),
				(int)(pPlayer->dwHPMax >> 8), (int)pPlayer->nStrength);
		}
		break;
	}
	case D2CPACKET_INTERACT:
	{
		// S06: unit interaction. Format: BYTE type(0x13), DWORD actorType,
		// DWORD actorId. Acknowledge with NPCINFO so the client can open its
		// interaction (dialog trees / vendor come in later slices).
		DWORD dwActorType = *(DWORD *)(data + 1);
		DWORD dwActorId = *(DWORD *)(data + 5);

		D2UnitStrc *pTarget = m_units.FindUnit((D2UnitType)dwActorType, dwActorId);
		if (pTarget != nullptr)
		{
			// S11: clicking a hostile monster starts an attack; clicking a
			// friendly NPC opens the (talk) interaction as before.
			if (pTarget->nUnitType == UNIT_MONSTER &&
				D2_IsMonsterHostile((WORD)pTarget->dwClassId))
			{
				m_dwPlayerAttackTarget = pTarget->dwUnitId;
			}
			else
			{
				D2Packet response;
				memset(&response, 0, sizeof(response));
				response.nPacketType = D2SPACKET_NPCINFO;

				BYTE *rdata = (BYTE *)&response;
				*(rdata + 1) = (BYTE)pTarget->nUnitType;
				*(DWORD *)(rdata + 2) = pTarget->dwUnitId;
				// bytes 6.. are NPC state info; the client resolves the name.

				SendToClient(&response);
			}
		}
		break;
	}
	default:
		break;
	}
}

void D2ServerGame::SendToClient(D2Packet *pPacket)
{
	// Client mask of 1 = send to player 0 (local player in single-player)
	engine->NET_SendServerPacket(1, pPacket);
}

/*
 *	Send PLAYERMOVECOORD with the player's CURRENT tile + final target.
 *	Format: BYTE type(0x0F), BYTE unitType, DWORD unitId, BYTE moveType,
 *	        WORD targetX, WORD targetY, 0x00, WORD currentX, WORD currentY
 */
void D2ServerGame::SendPlayerMoveCoord(D2UnitStrc *pPlayer, bool bRunning)
{
	D2Packet response;
	memset(&response, 0, sizeof(response));
	response.nPacketType = D2SPACKET_PLAYERMOVECOORD;

	// Target = the next CORNER of the path (the node where direction next
	// changes), not the final destination. Retail paths are corner waypoints
	// and facing points at the current waypoint (PATH_CalcDirectionAndAngle),
	// so the client's facing stays constant along straight runs instead of
	// wobbling with each per-subtile step.
	WORD wCornerX = pPlayer->wTargetX;
	WORD wCornerY = pPlayer->wTargetY;
	if (m_playerPathIndex < m_playerPathLen)
	{
		int i = m_playerPathIndex;
		int px = (int)pPlayer->wX, py = (int)pPlayer->wY;
		int dx = (int)m_playerPath[i].x - px;
		int dy = (int)m_playerPath[i].y - py;
		while (i + 1 < m_playerPathLen)
		{
			int ndx = (int)m_playerPath[i + 1].x - (int)m_playerPath[i].x;
			int ndy = (int)m_playerPath[i + 1].y - (int)m_playerPath[i].y;
			if (ndx != dx || ndy != dy)
				break; // direction changes after node i -> i is the corner
			i++;
		}
		wCornerX = (WORD)m_playerPath[i].x;
		wCornerY = (WORD)m_playerPath[i].y;
	}

	BYTE *rdata = (BYTE *)&response;
	*(rdata + 1) = UNIT_PLAYER;
	*(DWORD *)(rdata + 2) = pPlayer->dwUnitId;
	*(rdata + 6) = bRunning ? 0x17 : 0x01;
	*(WORD *)(rdata + 7) = wCornerX;
	*(WORD *)(rdata + 9) = wCornerY;
	*(rdata + 11) = 0x00;
	*(WORD *)(rdata + 12) = pPlayer->wX;
	*(WORD *)(rdata + 14) = pPlayer->wY;

	SendToClient(&response);
}

/*
 *	Update all player units.
 *	Moves players toward their target position each tick.
 */
void D2ServerGame::UpdatePlayers()
{
	D2UnitStrc *pPlayer = m_units.FindUnit(UNIT_PLAYER, m_dwLocalPlayerId);
	if (pPlayer == nullptr)
		return;

	// Only move if we have a target different from current position
	if (pPlayer->dwMode != PLRMODE_WL && pPlayer->dwMode != PLRMODE_RN)
		return;

	bool bArrived = false;

	bool bRunning = (pPlayer->dwMode == PLRMODE_RN);

	// Retail ground speed (charstats.txt): walk 6 / run 9 subtiles per
	// second at 25 ticks per second. Accumulate velocity each tick and
	// consume one path node per full subtile; the client interpolates the
	// sub-tile remainder. (Previously 1 node/tick = 25 subtiles/sec, ~4x
	// retail, which made walking look like sliding.)
	int nVelocity = bRunning ? 9 : 6;
	m_playerMoveAccum += nVelocity;
	if (m_playerMoveAccum < SERVER_TICK_ACCUM)
		return; // mid-subtile this tick
	m_playerMoveAccum -= SERVER_TICK_ACCUM;

	if (m_playerPathIndex < m_playerPathLen)
	{
		// Follow the A* path: advance one node per accumulated subtile.
		D2PathStep step = m_playerPath[m_playerPathIndex++];
		pPlayer->wX = (WORD)step.x;
		pPlayer->wY = (WORD)step.y;
		bArrived = (m_playerPathIndex >= m_playerPathLen);

		// Stream the new tile every tick so the client has something to
		// interpolate toward mid-walk (mirrors UpdateMonsters/NPCMOVECOORD) —
		// without this the client's wX/wY never changes until PLAYERSTOP.
		if (!bArrived)
			SendPlayerMoveCoord(pPlayer, bRunning);
	}
	else if (pPlayer->wX == pPlayer->wTargetX && pPlayer->wY == pPlayer->wTargetY)
	{
		bArrived = true;
	}
	else
	{
		// No path available (no grid, or A* found none): fall back to the
		// original straight-line step so movement never fully breaks.
		int speed = 1;
		int dx = (int)pPlayer->wTargetX - (int)pPlayer->wX;
		int dy = (int)pPlayer->wTargetY - (int)pPlayer->wY;
		if (dx > speed) dx = speed;
		if (dx < -speed) dx = -speed;
		if (dy > speed) dy = speed;
		if (dy < -speed) dy = -speed;

		// Respect collision if we have a grid.
		int nx = (int)pPlayer->wX + dx;
		int ny = (int)pPlayer->wY + dy;
		if (!m_collision.IsBuilt() || m_collision.IsWalkable(nx, ny))
		{
			pPlayer->wX = (WORD)nx;
			pPlayer->wY = (WORD)ny;
		}
		else
		{
			bArrived = true; // blocked; stop here
		}
		if (pPlayer->wX == pPlayer->wTargetX && pPlayer->wY == pPlayer->wTargetY)
			bArrived = true;

		if (!bArrived)
			SendPlayerMoveCoord(pPlayer, bRunning);
	}

	if (bArrived)
	{
		// Arrived at destination (or as close as the path reached) — stop.
		pPlayer->dwMode = PLRMODE_TN;
		pPlayer->wTargetX = pPlayer->wX;
		pPlayer->wTargetY = pPlayer->wY;
		m_playerPathLen = 0;
		m_playerPathIndex = 0;

		D2Packet packet;
		memset(&packet, 0, sizeof(packet));
		packet.nPacketType = D2SPACKET_PLAYERSTOP;

		BYTE *data = (BYTE *)&packet;
		*(data + 1) = UNIT_PLAYER;
		*(DWORD *)(data + 2) = pPlayer->dwUnitId;
		*(data + 6) = 0x00;
		*(WORD *)(data + 7) = pPlayer->wX;
		*(WORD *)(data + 9) = pPlayer->wY;
		*(data + 11) = 0x00;
		*(data + 12) = (BYTE)(pPlayer->dwHP >> 8); // life as byte

		SendToClient(&packet);
	}
}

/*
 *	Compute an A* path for the local player from its current tile to the target.
 *	On success the per-tick follower in UpdatePlayers walks the nodes; on failure
 *	(no grid or unreachable) the follower straight-lines with collision checks.
 */
void D2ServerGame::StartPlayerPath(D2UnitStrc *pPlayer, WORD wTargetX, WORD wTargetY, bool bRunning)
{
	(void)bRunning;
	m_playerPathLen = 0;
	m_playerPathIndex = 0;

	// Prime the accumulator so the first node advances on the next tick.
	// Retail integrates velocity the same tick the mode is set
	// (ANIM_SetUnitMode -> PATH_SetVelocityFromDirection), so movement is
	// visible immediately; starting from zero here would leave the walk
	// animation playing in place for ~4 ticks before the first step.
	m_playerMoveAccum = SERVER_TICK_ACCUM;

	if (!m_collision.IsBuilt())
		return;

	m_playerPathLen = m_collision.FindPath(
		(int)pPlayer->wX, (int)pPlayer->wY,
		(int)wTargetX, (int)wTargetY,
		m_playerPath, MAX_PATH_STEPS);
	m_playerPathIndex = 0;
}

/*
 *	Spawn the Act 1 town NPCs as monster units at their (walkable-snapped) tiles.
 *	Units only; the client is told about them from Tick via ASSIGNNPC.
 */
void D2ServerGame::SpawnTownNPCs()
{
	m_numNPCs = 0;
	for (int i = 0; i < g_numTownNPCs && m_numNPCs < MAX_NPCS; i++)
	{
		const D2TownNPCDef &def = g_townNPCs[i];

		WORD x = (WORD)def.nTileX;
		WORD y = (WORD)def.nTileY;
		if (m_collision.IsBuilt() && !m_collision.IsWalkable(x, y))
		{
			// Nudge to a nearby walkable tile.
			int found = 0;
			for (int r = 1; r <= 8 && !found; r++)
			{
				for (int dy = -r; dy <= r && !found; dy++)
				{
					for (int dx = -r; dx <= r && !found; dx++)
					{
						if (m_collision.IsWalkable(def.nTileX + dx, def.nTileY + dy))
						{
							x = (WORD)(def.nTileX + dx);
							y = (WORD)(def.nTileY + dy);
							found = 1;
						}
					}
				}
			}
		}

		D2UnitStrc *pNPC = CreateMonster(sgdwNextUnitId++, def.wClassId, x, y);
		if (pNPC != nullptr)
		{
			m_monPathLen[m_numNPCs] = 0;
			m_monPathIdx[m_numNPCs] = 0;
			m_npcIds[m_numNPCs++] = pNPC->dwUnitId;
		}
	}
}

/*
 *	Tell the client about each spawned town NPC via ASSIGNNPC (0xAC).
 *	Packet: BYTE type, DWORD actorID, WORD classId, WORD x, WORD y, BYTE life.
 */
void D2ServerGame::SendNPCAssignments()
{
	for (int i = 0; i < m_numNPCs; i++)
	{
		D2UnitStrc *pNPC = m_units.FindUnit(UNIT_MONSTER, m_npcIds[i]);
		if (pNPC == nullptr)
			continue;

		D2Packet packet;
		memset(&packet, 0, sizeof(packet));
		packet.nPacketType = D2SPACKET_ASSIGNNPC;

		BYTE *data = (BYTE *)&packet;
		*(DWORD *)(data + 1) = pNPC->dwUnitId;
		*(WORD *)(data + 5) = (WORD)pNPC->dwClassId;
		*(WORD *)(data + 7) = pNPC->wX;
		*(WORD *)(data + 9) = pNPC->wY;
		*(data + 11) = (BYTE)(pNPC->dwHP >> 8);

		SendToClient(&packet);
	}

	engine->Print(PRIORITY_MESSAGE, "D2Server: sent %d town NPC assignments", m_numNPCs);
}

/*
 *	Find the m_npcIds slot for a monster (indexes per-monster path storage).
 */
int D2ServerGame::GetNPCSlot(DWORD dwUnitId)
{
	for (int i = 0; i < m_numNPCs; i++)
		if (m_npcIds[i] == dwUnitId)
			return i;
	return -1;
}

/*
 *	Begin a monster walking to a target tile (S09/S10). Computes an A* path so
 *	the monster routes around town obstacles; UpdateMonsters walks the nodes and
 *	streams NPCMOVECOORD to the client. Re-called each think while chasing.
 */
void D2ServerGame::StartMonsterMove(D2UnitStrc *pMon, WORD wTargetX, WORD wTargetY)
{
	int slot = GetNPCSlot(pMon->dwUnitId);
	if (slot < 0)
		return;

	int len = 0;
	if (m_collision.IsBuilt())
		len = m_collision.FindPath((int)pMon->wX, (int)pMon->wY,
								   (int)wTargetX, (int)wTargetY,
								   m_monPath[slot], MAX_MON_PATH);
	m_monPathLen[slot] = (BYTE)len;
	m_monPathIdx[slot] = 0;

	pMon->wTargetX = wTargetX;
	pMon->wTargetY = wTargetY;
	if (len > 0)
		pMon->dwMode = MONMODE_WL;
}

/*
 *	Stop a monster at its current tile. Clears its path and sends NPCSTOP so the
 *	client snaps to the authoritative position and returns to idle.
 */
void D2ServerGame::StopMonster(D2UnitStrc *pMon)
{
	int slot = GetNPCSlot(pMon->dwUnitId);
	if (slot >= 0)
	{
		m_monPathLen[slot] = 0;
		m_monPathIdx[slot] = 0;
	}

	pMon->wTargetX = pMon->wX;
	pMon->wTargetY = pMon->wY;
	pMon->dwMode = MONMODE_NU;

	// NPCSTOP (0x6D): DWORD unitId, WORD x, WORD y, BYTE life.
	D2Packet pkt;
	memset(&pkt, 0, sizeof(pkt));
	pkt.nPacketType = D2SPACKET_NPCSTOP;
	BYTE *d = (BYTE *)&pkt;
	*(DWORD *)(d + 1) = pMon->dwUnitId;
	*(WORD *)(d + 5) = pMon->wX;
	*(WORD *)(d + 7) = pMon->wY;
	*(d + 9) = (BYTE)(pMon->dwHP >> 8);
	SendToClient(&pkt);
}

/*
 *	Update all monster units (S09/S10). Walks each moving monster one node along
 *	its A* path per tick and streams the new tile to the client via NPCMOVECOORD
 *	(the client dead-reckons to each adjacent node, so curved paths stay in sync).
 *	Note: one packet per moving monster per tick — fine for a few monsters;
 *	batch/whole-path sends are the optimization when monster counts grow.
 */
void D2ServerGame::UpdateMonsters()
{
	D2UnitStrc *monsters[MAX_NPCS];
	int n = m_units.GetUnitsOfType(UNIT_MONSTER, monsters, MAX_NPCS);

	for (int i = 0; i < n; i++)
	{
		D2UnitStrc *pMon = monsters[i];
		if (pMon->dwMode != MONMODE_WL && pMon->dwMode != MONMODE_RN)
			continue;

		int slot = GetNPCSlot(pMon->dwUnitId);
		if (slot < 0 || m_monPathIdx[slot] >= m_monPathLen[slot])
		{
			StopMonster(pMon);
			continue;
		}

		D2PathStep step = m_monPath[slot][m_monPathIdx[slot]++];
		pMon->wX = (WORD)step.x;
		pMon->wY = (WORD)step.y;

		// Stream the new tile so the client renders the move.
		D2Packet pkt;
		memset(&pkt, 0, sizeof(pkt));
		pkt.nPacketType = D2SPACKET_NPCMOVECOORD;
		BYTE *d = (BYTE *)&pkt;
		*(DWORD *)(d + 1) = pMon->dwUnitId;
		*(d + 5) = 0x01; // walk
		*(WORD *)(d + 6) = pMon->wX;
		*(WORD *)(d + 8) = pMon->wY;
		SendToClient(&pkt);

		if (m_monPathIdx[slot] >= m_monPathLen[slot])
			StopMonster(pMon);
	}
}

/*
 *	Diablo 2 to-hit chance (percent), clamped to [5, 95]. Faithful to D2's
 *	inlined to-hit macro (PD2-S12 D2Game, byte-verified at runtime): the level
 *	factor alvl/(alvl+dlvl) is applied and truncated FIRST, then 2*AR/(AR+DEF).
 *	The earlier AR-first form here was off by +/-1 in ~20% of cases; the exact
 *	port lives in Shared/D2Combat.hpp, proven by Tools/d2conform (tohit.json).
 */
static int CalcHitChance(int atkAR, int atkLvl, int defDEF, int defLvl)
{
	return D2Lib::D2_ToHitPercent(atkAR, defDEF, atkLvl, defLvl);
}

/*
 *	Send the player's authoritative life/mana/stamina to the client (LIFEMANA,
 *	0x95). Values are display units (unit HP is stored <<8).
 */
void D2ServerGame::SendPlayerLife(D2UnitStrc *pPlayer)
{
	D2Packet pkt;
	memset(&pkt, 0, sizeof(pkt));
	pkt.nPacketType = D2SPACKET_LIFEMANA;
	BYTE *d = (BYTE *)&pkt;
	*(WORD *)(d + 1) = (WORD)(pPlayer->dwHP >> 8);
	*(WORD *)(d + 3) = (WORD)(pPlayer->dwMana >> 8);
	*(WORD *)(d + 5) = (WORD)(pPlayer->dwStamina >> 8);
	*(WORD *)(d + 7) = pPlayer->wX;
	*(WORD *)(d + 9) = pPlayer->wY;
	SendToClient(&pkt);
}

/*
 *	Kill a monster: grant the player a little XP, tell the client to remove it
 *	(REMOVEOBJECT), and free the unit. Its AI think event lapses on its own
 *	(MonsterThink finds no unit and stops rescheduling).
 */
void D2ServerGame::KillMonster(D2UnitStrc *pMon)
{
	DWORD dwId = pMon->dwUnitId;

	D2UnitStrc *pPlayer = m_units.FindUnit(UNIT_PLAYER, m_dwLocalPlayerId);
	if (pPlayer != nullptr)
		pPlayer->dwExp += 5; // placeholder XP; monstats-driven award is a follow-up

	if (m_dwPlayerAttackTarget == dwId)
		m_dwPlayerAttackTarget = 0;

	// REMOVEOBJECT (0x0A): BYTE actorType, DWORD actorID.
	D2Packet pkt;
	memset(&pkt, 0, sizeof(pkt));
	pkt.nPacketType = D2SPACKET_REMOVEOBJECT;
	BYTE *d = (BYTE *)&pkt;
	*(d + 1) = UNIT_MONSTER;
	*(DWORD *)(d + 2) = dwId;
	SendToClient(&pkt);

	m_units.RemoveUnit(UNIT_MONSTER, dwId);
}

/*
 *	Resolve one melee attack: roll to-hit (AR vs defense), and on a hit apply
 *	damage to the defender, killing it / syncing life as needed. Stats come from
 *	the character attributes (players) or fixed values (the S10 test Fallen);
 *	weapon/monstats-driven AR and damage arrive with items (S13+) and the
 *	monstats data table.
 */
void D2ServerGame::ResolveAttack(D2UnitStrc *pAttacker, D2UnitStrc *pDefender, bool bAttackerIsPlayer)
{
	if (pAttacker == nullptr || pDefender == nullptr)
		return;

	int atkAR, atkLvl, defDEF, defLvl, dmg;
	if (bAttackerIsPlayer)
	{
		// Player attacking a monster.
		atkAR = (int)pAttacker->nDexterity * 5;             // base AR from dex
		atkLvl = (int)pAttacker->dwLevel;
		defDEF = 15;                                        // Fallen defense
		defLvl = 3;
		// Placeholder melee damage until weapons/items (S13+): a modest amount
		// scaled by strength and level so the fight resolves in a few hits.
		dmg = 8 + (int)pAttacker->nStrength / 20 + (int)pAttacker->dwLevel / 10
			  + (int)D2Lib::smrand(&pAttacker->seed, 6);
	}
	else
	{
		// Monster (Fallen) attacking the player.
		atkAR = 80;
		atkLvl = 3;
		defDEF = (int)pDefender->nDexterity / 4;            // base defense from dex
		defLvl = (int)pDefender->dwLevel;
		dmg = 2 + (int)D2Lib::smrand(&pAttacker->seed, 4);  // 2-5
	}

	int chance = CalcHitChance(atkAR, atkLvl, defDEF, defLvl);
	bool bHit = (int)D2Lib::smrand(&pAttacker->seed, 100) < chance;
	if (!bHit)
		return; // miss

	DWORD dmgShifted = (DWORD)dmg << 8;
	if (pDefender->dwHP <= dmgShifted)
		pDefender->dwHP = 0;
	else
		pDefender->dwHP -= dmgShifted;

	if (pDefender->dwHP == 0)
	{
		if (pDefender->nUnitType == UNIT_MONSTER)
			KillMonster(pDefender);
		// (Player death handling is a later slice; the Fallen can't out-damage
		// a level-94 character here.)
		return;
	}

	// Sync the affected unit's life to the client.
	if (pDefender->nUnitType == UNIT_PLAYER)
		SendPlayerLife(pDefender);
	// Monster life rides along on its next NPC packet; a health bar is later.
}

/*
 *	Drive the local player's melee attack against its current target (S11).
 *	When adjacent, attack on a fixed cadence; the click-to-walk (S06) brings the
 *	player into range, and the Fallen's own chase keeps it there.
 */
void D2ServerGame::UpdateCombat()
{
	if (m_nPlayerAttackCooldown > 0)
		m_nPlayerAttackCooldown--;

	if (m_dwPlayerAttackTarget == 0)
		return;

	D2UnitStrc *pPlayer = m_units.FindUnit(UNIT_PLAYER, m_dwLocalPlayerId);
	D2UnitStrc *pTarget = m_units.FindUnit(UNIT_MONSTER, m_dwPlayerAttackTarget);
	if (pPlayer == nullptr || pTarget == nullptr)
	{
		m_dwPlayerAttackTarget = 0;
		return;
	}

	int dx = (int)pTarget->wX - (int)pPlayer->wX;
	int dy = (int)pTarget->wY - (int)pPlayer->wY;
	int adx = dx < 0 ? -dx : dx;
	int ady = dy < 0 ? -dy : dy;
	int dist = adx > ady ? adx : ady;

	static const int ATTACK_PERIOD = 8; // ~3 hits/sec at 25 fps
	if (dist <= 1 && m_nPlayerAttackCooldown <= 0)
	{
		ResolveAttack(pPlayer, pTarget, true);
		m_nPlayerAttackCooldown = ATTACK_PERIOD;
	}
}
