#pragma once
#include "D2Server.hpp"
#include "../Client/Game/D2Unit.hpp"
#include "D2ServerCollision.hpp"
#include "D2ServerEventQueue.hpp"

/*
 *	Server-side game state manager.
 *	This is the authoritative owner of all game world state.
 *	The client receives state updates via packets sent from here.
 *
 *	Slice S00a: Initial skeleton with unit storage and tick loop.
 */

class D2ServerGame
{
private:
	D2UnitList m_units;

	// Game state
	DWORD m_dwFrameCount;
	DWORD m_dwMapSeed;
	BYTE m_nCurrentAct;
	BYTE m_nDifficulty;
	bool m_bExpansion;
	bool m_bInitialized;

	// Local player info (from save data)
	DWORD m_dwLocalPlayerId;

	// Level geometry / collision (S04)
	int m_nCurrentLevel;
	D2ServerCollision m_collision;

	// Local player path (tile steps toward the movement target). S04 keeps a
	// single path for the local player; monsters get their own in S10.
	static const int MAX_PATH_STEPS = 128;
	D2PathStep m_playerPath[MAX_PATH_STEPS];
	int m_playerPathLen;
	int m_playerPathIndex;

	// Ground-speed accumulator (retail: charstats.txt walk 6 / run 9
	// subtiles per second against the 25Hz tick). One path node is consumed
	// each time a full subtile of velocity has accumulated.
	static const int SERVER_TICK_ACCUM = 25; // accumulator units per subtile (= tick rate)
	int m_playerMoveAccum;

	// Town NPCs (S05). Spawned on init; ASSIGNNPC packets are sent from a
	// scheduled event (S08) once the client is ready (a few ticks in), since
	// the local client game is created after the server's first frames.
	static const int MAX_NPCS = 16;
	DWORD m_npcIds[MAX_NPCS];
	int m_numNPCs;

	// Per-monster A* path (S10): chase/wander follow a collision-aware path so
	// they route around town obstacles. Indexed by the m_npcIds slot.
	static const int MAX_MON_PATH = 64;
	D2PathStep m_monPath[MAX_NPCS][MAX_MON_PATH];
	BYTE m_monPathLen[MAX_NPCS];
	BYTE m_monPathIdx[MAX_NPCS];
	int GetNPCSlot(DWORD dwUnitId);

	// Timed event queue (S08) — substrate for AI/skills/spawns/quests.
	D2ServerEventQueue m_events;

	// Combat (S11): the hostile the local player is attacking, + attack cadence.
	DWORD m_dwPlayerAttackTarget;
	int m_nPlayerAttackCooldown;

public:
	D2ServerGame();
	~D2ServerGame();

	// Initialization
	void InitFromSave(D2GameConfigStrc *pConfig, OpenD2ConfigStrc *pOpenConfig);

	// Frame update (called at 25 FPS)
	void Tick();

	// Unit management
	D2UnitStrc *CreatePlayer(DWORD dwUnitId, BYTE nCharClass, const char *szName,
							 WORD wX, WORD wY);
	D2UnitStrc *CreateMonster(DWORD dwUnitId, WORD wClassId, WORD wX, WORD wY);
	void RemoveUnit(D2UnitType nType, DWORD dwUnitId);
	D2UnitStrc *FindUnit(D2UnitType nType, DWORD dwUnitId);
	D2UnitList &GetUnits() { return m_units; }

	// Packet handling
	void HandleClientPacket(D2Packet *pPacket);

	// Accessors
	DWORD GetFrameCount() const { return m_dwFrameCount; }
	bool IsInitialized() const { return m_bInitialized; }

private:
	// Send a server packet to the local player (client mask = 1 for single player)
	void SendToClient(D2Packet *pPacket);

	// Per-unit-type update functions (to be expanded in later slices)
	void UpdatePlayers();
	void UpdateMonsters();

	// Begin walking/running the local player to a target tile using A*.
	void StartPlayerPath(D2UnitStrc *pPlayer, WORD wTargetX, WORD wTargetY, bool bRunning);

	// Streams the player's current tile to the client (PLAYERMOVECOORD). Called
	// once when a move starts and then every tick while following the path, the
	// same way UpdateMonsters streams NPCMOVECOORD per node — without this the
	// client's wX/wY (what it interpolates toward) never changes mid-walk.
	void SendPlayerMoveCoord(D2UnitStrc *pPlayer, bool bRunning);

	// S05: spawn the Act 1 town NPCs and (once the client is ready) tell the
	// client about them via ASSIGNNPC.
	void SpawnTownNPCs();
	void SendNPCAssignments();

	// S08: dispatch a due scheduled event; MonsterThink is the recurring
	// per-monster AI tick (a stub that reschedules itself until S10 fills it).
	void DispatchEvent(const D2ServerEvent &evt);
	void MonsterThink(DWORD dwUnitId);

	// S09: server-authoritative monster movement. StartMonsterMove sends
	// NPCMOVECOORD; StopMonster sends NPCSTOP.
	void StartMonsterMove(D2UnitStrc *pMon, WORD wTargetX, WORD wTargetY);
	void StopMonster(D2UnitStrc *pMon);

	// Combat (S11): resolve one melee attack (to-hit + damage + death); process
	// the player's current attack target each tick; sync player life; kill a
	// unit and grant XP.
	void ResolveAttack(D2UnitStrc *pAttacker, D2UnitStrc *pDefender, bool bAttackerIsPlayer);
	void UpdateCombat();
	void SendPlayerLife(D2UnitStrc *pPlayer);
	void KillMonster(D2UnitStrc *pMon);
};

// Global server game instance (nullptr when not in a game)
extern D2ServerGame *gpServerGame;
