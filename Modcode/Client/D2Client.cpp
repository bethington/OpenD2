#include "D2Client.hpp"
#include "../../Shared/D2DebugLog.hpp"
#include "MapSelector.hpp"
#include "MapRenderer.hpp"
#include "UI/Menus/Trademark.hpp"
#include "UI/Menus/Main.hpp"
#include "UI/Menus/Debug.hpp"
#include "UI/Menus/TCPIP.hpp"
#include "UI/Menus/Ingame.hpp"
#include "UI/Menus/Loading.hpp"
#include "Game/D2Game.hpp"
#include "Game/D2World.hpp"
#include "Game/D2Input.hpp"
#include "../../Shared/D2TownNPCs.hpp"
#ifdef _DEBUG
#include "D2ClientDebug.hpp"
#endif

D2ModuleImportStrc *engine = nullptr;
D2GameConfigStrc *config = nullptr;
OpenD2ConfigStrc *openConfig = nullptr;
D2Client cl;

/*
 *	Initializes the client
 */
static void D2Client_InitializeClient(D2GameConfigStrc *pConfig, OpenD2ConfigStrc *pOpenConfig)
{
	config = pConfig;
	openConfig = pOpenConfig;

	// Initialize debug logging
	D2Log::Init("debug.log");
	D2LOG(D2LogCat::General, "OpenD2 client initializing");

	memset(&cl, 0, sizeof(D2Client));

	cl.dwStartMS = engine->Milliseconds();
	// dwMS must start at "now", not 0 (the memset default) -- otherwise the
	// first D2Client_RunClientFrame() computes deltaMs as the ENTIRE elapsed
	// startup time (asset loading, on-demand DC6->PNG conversion, etc.), which
	// can be large enough to instantly expire a menu's own timer (observed:
	// Trademark's 10s display timer consumed in one gulp before it ever drew
	// a single frame) before the player ever sees it.
	cl.dwMS = cl.dwStartMS;

	// font16 is the only font loaded eagerly here -- it's the one confirmed
	// present in every known asset set and used almost everywhere. The rest
	// are lazily loaded on first access (see D2Client_GetFontXxx below),
	// matching the real client's D2WIN_SelectFont cache-on-first-use pattern:
	// the original game doesn't eager-load every font size at startup either,
	// only whichever screen is actually shown loads the size(s) it needs.
	cl.font16 = engine->graphics->LoadFont("data\\local\\font\\latin\\font16.dc6", "font16");

	// Initialize input bindings
	gpInputBindings = new D2InputBindings();

	// Check if mapviewer mode is requested
	if (pOpenConfig->bMapViewer)
	{
		engine->Print(PRIORITY_MESSAGE, "Map Viewer mode activated");
		pOpenConfig->currentGameMode = OpenD2GameModes::MapPreviewer;

		// Create and initialize the map selector
		gpMapSelector = new MapSelector();
		gpMapSelector->ScanDirectory(pOpenConfig->szBasePath);

		// Skip trademark menu, go straight to loading
		cl.gamestate = GS_LOADING;
		cl.nLoadState = 0;
		cl.pActiveMenu = nullptr;
		cl.pLoadingMenu = nullptr;
		return;
	}

	// Dev shortcut: +quickchar=<name> skips trademark/main menu/char select
	// and drops straight into the game with that save, for fast iteration
	// when testing gameplay (see feedback from 2026-07-06).
	if (pOpenConfig->szQuickChar[0] != '\0')
	{
		int nNumFiles = 0;
		char **szFileList = engine->FS_ListFilesInDirectory("Save", "*.d2s", &nNumFiles);
		bool bFound = false;

		for (int i = 0; i < nNumFiles && !bFound; i++)
		{
			// szFileList[i] looks like "Save/<name>.d2s" -- isolate <name>.
			const char *szSlash = strrchr(szFileList[i], '/');
			const char *szBase = szSlash ? szSlash + 1 : szFileList[i];
			size_t dwBaseLen = strlen(szBase);
			if (dwBaseLen < 4 || _stricmp(szBase + dwBaseLen - 4, ".d2s") != 0)
				continue;

			size_t dwNameLen = dwBaseLen - 4; // without ".d2s"
			if (dwNameLen == strlen(pOpenConfig->szQuickChar) &&
				_strnicmp(szBase, pOpenConfig->szQuickChar, dwNameLen) == 0)
			{
				fs_handle f;
				engine->FS_Open(szFileList[i], &f, FS_READ, true);
				if (f != INVALID_HANDLE)
				{
					engine->FS_Read(f, &cl.currentSave.header, sizeof(D2SaveHeader), 1);
					engine->FS_CloseFile(f);
					D2Lib::strncpyz(cl.szCurrentSave, szFileList[i], MAX_D2PATH_ABSOLUTE);
					D2Client_ParseFullSave(szFileList[i]);
					bFound = true;
				}
			}
		}

		engine->FS_FreeFileList(szFileList, nNumFiles);

		if (bFound)
		{
			D2LOG(D2LogCat::General, "QuickChar: loading '%s' directly, skipping menus", pOpenConfig->szQuickChar);
			cl.gamestate = GS_LOADING;
			cl.nLoadState = 0;
			cl.pActiveMenu = nullptr;
			cl.pLoadingMenu = new D2Menus::Loading();
			return;
		}

		D2LOG(D2LogCat::General, "QuickChar: no save named '%s' found in Save/, falling back to normal boot", pOpenConfig->szQuickChar);
	}

	// Set first menu to be trademark menu
	cl.gamestate = GS_TRADEMARK;
	cl.pActiveMenu = new D2Menus::Trademark();
}

/*
 *	Lazily loads a font on first access and caches it in *pCached. Falls back
 *	to font16 (always present -- loaded eagerly above) if szPath doesn't exist
 *	in the current asset set, logging once rather than looping through
 *	DC6::LoadImage's Log_WarnAssert (which pops a blocking MessageBox per
 *	failed load and previously stalled the boot entirely against asset sets,
 *	like PD2-S12's, that only ship font16 of the classic font family).
 */
static IGraphicsReference *D2Client_GetOrLoadFont(IGraphicsReference *&pCached,
												   const char *szPath, const char *szTbl)
{
	if (pCached != nullptr)
	{
		return pCached;
	}

	fs_handle f;
	if (engine->FS_Open(szPath, &f, FS_READ, true) == 0)
	{
		engine->Print(PRIORITY_MESSAGE,
					  "D2Client: '%s' not present in asset set, falling back to font16", szPath);
		pCached = cl.font16;
		return pCached;
	}
	engine->FS_CloseFile(f);

	pCached = engine->graphics->LoadFont(szPath, szTbl);
	return pCached;
}

IGraphicsReference *D2Client_GetFont30()
{
	return D2Client_GetOrLoadFont(cl.font30, "data\\local\\font\\latin\\font30.dc6", "font30");
}

IGraphicsReference *D2Client_GetFont42()
{
	return D2Client_GetOrLoadFont(cl.font42, "data\\local\\font\\latin\\font42.dc6", "font42");
}

IGraphicsReference *D2Client_GetFontFormal12()
{
	return D2Client_GetOrLoadFont(cl.fontFormal12,
								   "data\\local\\font\\latin\\fontformal12.dc6", "fontformal12");
}

IGraphicsReference *D2Client_GetFontExocet10()
{
	return D2Client_GetOrLoadFont(cl.fontExocet10,
								   "data\\local\\font\\latin\\fontexocet10.dc6", "fontexocet10");
}

IGraphicsReference *D2Client_GetFontRidiculous()
{
	return D2Client_GetOrLoadFont(cl.fontRidiculous,
								   "data\\local\\font\\latin\\fontridiculous.dc6", "fontridiculous");
}

/*
 *	Go back to the "main" menu, whereever it should be.
 *	The Trademark menu always goes to the main menu, but after that we depend on the charSelectContext to guide us.
 *	@author	eezstreet
 */
void D2Client_GoToContextMenu()
{
	switch (cl.charSelectContext)
	{
	case CSC_SINGLEPLAYER:
		cl.pActiveMenu = new D2Menus::Main();
		break;
	case CSC_TCPIP:
		cl.pActiveMenu = new D2Menus::TCPIP();
		break;
	}
}

/*
 *	Set up local game server
 *	@author	eezstreet
 */
void D2Client_SetupServerConnection()
{
	if (cl.szCurrentIPDestination[0] != '\0')
	{
		// If we have an IP, this means that we need to connect to that server. Not host one.
		if (!engine->NET_Connect(cl.szCurrentIPDestination, GAME_PORT))
		{
			// Error out!
			engine->Warning(__FILE__, __LINE__, "Failed to connect to server.");
			cl.gamestate = GS_MAINMENU;
			D2Client_GoToContextMenu();
		}
		cl.bLocalServer = false;
	}
	else
	{
		engine->NET_Listen(GAME_PORT);
		cl.bLocalServer = true;
	}
}

/*
 *	Handle window events
 */
static void D2Client_HandleWindowEvent(WindowEvent windowEvent)
{
	switch (windowEvent.event)
	{
	case D2WindowEventType::WINDOWEVENT_FOCUS_GAINED:
		engine->S_ResumeAudio();
		break;
	case D2WindowEventType::WINDOWEVENT_FOCUS_LOST:
		engine->S_PauseAudio();
		break;
	}
}

/*
 *	Pump input
 */
static void D2Client_HandleInput()
{
	engine->In_PumpEvents(openConfig);

	// All of the input data now lives in the OpenD2 config (yeah...) and we can iterate over it.
	for (DWORD i = 0; i < openConfig->dwNumPendingCommands; i++)
	{
		D2CommandQueue *pCmd = &openConfig->pCmds[i];

		// MapRenderer intercepts input when a map is loaded
		if (gpMapRenderer != nullptr && gpMapRenderer->IsLoaded())
		{
			if (pCmd->cmdType == IN_KEYDOWN)
			{
				if (pCmd->cmdData.button.buttonID == 27) // Escape
				{
					// Go back to map selector
					gpMapRenderer->UnloadMap();
					delete gpMapRenderer;
					gpMapRenderer = nullptr;

					gpMapSelector = new MapSelector();
					gpMapSelector->ScanDirectory(openConfig->szBasePath);
					continue;
				}
				gpMapRenderer->HandleKeyDown(pCmd->cmdData.button.buttonID);
				continue;
			}
			else if (pCmd->cmdType == IN_QUIT)
			{
				cl.bKillGame = true;
				return;
			}
			continue;
		}

		// MapSelector intercepts input when active
		if (gpMapSelector != nullptr && gpMapSelector->IsActive())
		{
			if (pCmd->cmdType == IN_KEYDOWN)
			{
				if (gpMapSelector->HandleKeyDown(pCmd->cmdData.button.buttonID))
					continue;
			}
			else if (pCmd->cmdType == IN_MOUSEMOVE)
			{
				cl.dwMouseX = pCmd->cmdData.motion.x;
				cl.dwMouseY = pCmd->cmdData.motion.y;
				gpMapSelector->HandleMouseMove(cl.dwMouseX, cl.dwMouseY);
				continue;
			}
			else if (pCmd->cmdType == IN_MOUSEDOWN)
			{
				if (gpMapSelector->HandleMouseDown(cl.dwMouseX, cl.dwMouseY))
					continue;
			}
			else if (pCmd->cmdType == IN_MOUSEUP)
			{
				gpMapSelector->HandleMouseUp(cl.dwMouseX, cl.dwMouseY);
				continue;
			}
			else if (pCmd->cmdType == IN_MOUSEWHEEL)
			{
				gpMapSelector->HandleMouseWheel(pCmd->cmdData.motion.y);
				continue;
			}
			else if (pCmd->cmdType == IN_QUIT)
			{
				cl.bKillGame = true;
				return;
			}
			continue;
		}

		// Handle all of the different event types
		switch (pCmd->cmdType)
		{
		case IN_WINDOW:
			D2Client_HandleWindowEvent(pCmd->cmdData.window);
			break;
		case IN_MOUSEMOVE:
			cl.dwMouseX = pCmd->cmdData.motion.x;
			cl.dwMouseY = pCmd->cmdData.motion.y;
			break;

		case IN_MOUSEDOWN:
			if (pCmd->cmdData.button.buttonID == B_MOUSE1)
			{
				cl.bMouseDown = true;
			}
			break;

		case IN_MOUSEUP:
			if (pCmd->cmdData.button.buttonID == B_MOUSE1)
			{
				if (cl.bMouseDown)
				{
					cl.bMouseDown = false;
					cl.bMouseClicked = true;
				}
			}
			break;

		case IN_KEYDOWN:
			if (cl.pActiveMenu != nullptr)
			{
				cl.pActiveMenu->HandleKeyDown(pCmd->cmdData.button.buttonID);
			}
			break;

		case IN_KEYUP:
			// FIXME: handle binds also
#ifdef _DEBUG
			if (openConfig->currentGameMode == OpenD2GameModes::MapPreviewer)
			{
				if (Debug::HandleKeyInput(pCmd->cmdData.button.buttonID))
				{
					break;
				}
			}
#endif
			// Process keybinds when in-game
			if (cl.gamestate == GS_INGAME && gpInputBindings != nullptr)
			{
				D2BindAction action = gpInputBindings->ProcessKeyUp(pCmd->cmdData.button.buttonID, 0);
				if (action != BIND_NONE)
				{
					D2Input_HandleBindAction(action);
					break;
				}
			}

			if (cl.pActiveMenu != nullptr)
			{
				cl.pActiveMenu->HandleKeyUp(pCmd->cmdData.button.buttonID);
			}
			break;

		case IN_TEXTEDITING:
			// only menus need to work with text editing
			if (cl.pActiveMenu != nullptr)
			{
				cl.pActiveMenu->HandleTextEditing(pCmd->cmdData.text.text,
												  pCmd->cmdData.text.start, pCmd->cmdData.text.length);
			}
			break;

		case IN_TEXTINPUT:
			if (cl.pActiveMenu != nullptr)
			{
				cl.pActiveMenu->HandleTextInput(pCmd->cmdData.text.text);
			}
			break;

		case IN_MOUSEWHEEL:
			if (cl.pActiveMenu != nullptr)
			{
				cl.pActiveMenu->HandleMouseWheel(pCmd->cmdData.motion.y);
			}
			break;

		case IN_QUIT:
			cl.bKillGame = true;
			break;
		}
	}

	if (cl.pActiveMenu != nullptr)
	{
		if (cl.bMouseClicked)
		{
			if (cl.pActiveMenu->HandleMouseClicked(cl.dwMouseX, cl.dwMouseY))
			{
				return;
			}
		}
		else if (cl.bMouseDown)
		{
			if (cl.pActiveMenu->HandleMouseDown(cl.dwMouseX, cl.dwMouseY))
			{
				return;
			}
		}
	}

	// Per-frame hover highlight for units under the cursor (S06)
	if (cl.gamestate == GS_INGAME && gpWorld != nullptr && gpWorld->IsLoaded())
	{
		gpWorld->UpdateHover((float)cl.dwMouseX, (float)cl.dwMouseY);
	}

	// Handle worldspace clicking (S02: click-to-move, S06: click NPC to interact)
	if (cl.gamestate == GS_INGAME && cl.bMouseClicked && gpWorld != nullptr && gpWorld->IsLoaded())
	{
		D2UnitStrc *pNPC = gpWorld->PickUnit((float)cl.dwMouseX, (float)cl.dwMouseY);
		if (pNPC != nullptr)
		{
			// Clicked an NPC: select it, approach it, and interact.
			gpWorld->SetSelectedUnit(pNPC->dwUnitId);

			// Walk toward the NPC's tile (pathfinding stops adjacent).
			D2Packet walk;
			memset(&walk, 0, sizeof(walk));
			walk.nPacketType = D2CPACKET_WALKCOORD;
			BYTE *wd = (BYTE *)&walk;
			*(WORD *)(wd + 1) = pNPC->wX;
			*(WORD *)(wd + 3) = pNPC->wY;
			engine->NET_SendClientPacket(&walk);

			// Tell the server we want to interact with this actor.
			D2Packet inter;
			memset(&inter, 0, sizeof(inter));
			inter.nPacketType = D2CPACKET_INTERACT;
			BYTE *id = (BYTE *)&inter;
			*(DWORD *)(id + 1) = (DWORD)pNPC->nUnitType;
			*(DWORD *)(id + 5) = pNPC->dwUnitId;
			engine->NET_SendClientPacket(&inter);

			// The "Talking to <name>" status is set when the server's NPCINFO
			// ack arrives (ProcessNPCInfo), so seeing it confirms the round-trip.
		}
		else
		{
			// Clicked the ground: walk there.
			gpWorld->SetSelectedUnit(0);

			int tileX, tileY;
			gpWorld->ScreenToTile((float)cl.dwMouseX, (float)cl.dwMouseY, tileX, tileY);

			D2Packet packet;
			memset(&packet, 0, sizeof(packet));
			packet.nPacketType = D2CPACKET_WALKCOORD;

			BYTE *data = (BYTE *)&packet;
			*(WORD *)(data + 1) = (WORD)tileX;
			*(WORD *)(data + 3) = (WORD)tileY;

			engine->NET_SendClientPacket(&packet);
		}
	}
}

/*
 *	Derives the starting town level ID and difficulty from the save header.
 *	Reads cl.currentSave.header.nTowns[] to find the active difficulty (bit 7 set)
 *	and the current act (bits 0-2).
 */
static int D2Client_GetStartingTownLevel(BYTE *pOutDifficulty = nullptr, BYTE *pOutAct = nullptr)
{
	static const int townLevels[MAX_ACTS] = {
		D2LEVEL_ACT1_TOWN,
		D2LEVEL_ACT2_TOWN,
		D2LEVEL_ACT3_TOWN,
		D2LEVEL_ACT4_TOWN,
		D2LEVEL_ACT5_TOWN};

	BYTE nDifficulty = D2DIFF_NORMAL;
	BYTE nAct = 0;

	// Find the active difficulty (bit 7 set in nTowns), search from Hell down
	for (int i = D2DIFF_MAX - 1; i >= 0; i--)
	{
		if (cl.currentSave.header.nTowns[i] & 0x80)
		{
			nDifficulty = (BYTE)i;
			nAct = cl.currentSave.header.nTowns[i] & 0x07;
			break;
		}
	}

	if (nAct >= MAX_ACTS)
		nAct = 0;

	if (pOutDifficulty)
		*pOutDifficulty = nDifficulty;
	if (pOutAct)
		*pOutAct = nAct;

	return townLevels[nAct];
}

/*
 *	S07: read a parsed character stat (ids 0-15) from the loaded save.
 */
static DWORD D2Client_GetSaveStat(WORD statId)
{
	D2SaveExtendedData &ext = cl.currentSave.extended;
	for (int i = 0; i < ext.nStatCount; i++)
	{
		if (ext.stats[i].nStatId == statId)
			return ext.stats[i].dwValue;
	}
	return 0;
}

// Character stat ids in the .d2s stat block.
enum
{
	D2SAVESTAT_STRENGTH = 0,
	D2SAVESTAT_ENERGY = 1,
	D2SAVESTAT_DEXTERITY = 2,
	D2SAVESTAT_VITALITY = 3,
	D2SAVESTAT_HITPOINTS = 6,
	D2SAVESTAT_MAXHP = 7,
	D2SAVESTAT_MANA = 8,
	D2SAVESTAT_MAXMANA = 9,
	D2SAVESTAT_STAMINA = 10,
	D2SAVESTAT_MAXSTAMINA = 11,
	D2SAVESTAT_LEVEL = 12,
	D2SAVESTAT_EXPERIENCE = 13,
	D2SAVESTAT_GOLD = 14,
};

/*
 *	S07: fill a player unit's stats from the loaded save, and sync them to the
 *	authoritative server unit via D2CPACKET_SETCHARSTATS. HP/mana/stamina are
 *	stored <<8 (fixed point) in both the save and the unit.
 */
static void D2Client_ApplySaveStatsToPlayer(D2UnitStrc *pPlayer)
{
	if (pPlayer == nullptr)
		return;

	pPlayer->nStrength = (WORD)D2Client_GetSaveStat(D2SAVESTAT_STRENGTH);
	pPlayer->nEnergy = (WORD)D2Client_GetSaveStat(D2SAVESTAT_ENERGY);
	pPlayer->nDexterity = (WORD)D2Client_GetSaveStat(D2SAVESTAT_DEXTERITY);
	pPlayer->nVitality = (WORD)D2Client_GetSaveStat(D2SAVESTAT_VITALITY);
	pPlayer->dwHP = D2Client_GetSaveStat(D2SAVESTAT_HITPOINTS);
	pPlayer->dwHPMax = D2Client_GetSaveStat(D2SAVESTAT_MAXHP);
	pPlayer->dwMana = D2Client_GetSaveStat(D2SAVESTAT_MANA);
	pPlayer->dwManaMax = D2Client_GetSaveStat(D2SAVESTAT_MAXMANA);
	pPlayer->dwStamina = D2Client_GetSaveStat(D2SAVESTAT_STAMINA);
	pPlayer->dwStaminaMax = D2Client_GetSaveStat(D2SAVESTAT_MAXSTAMINA);
	pPlayer->dwLevel = D2Client_GetSaveStat(D2SAVESTAT_LEVEL);
	pPlayer->dwExp = D2Client_GetSaveStat(D2SAVESTAT_EXPERIENCE);
	pPlayer->dwGold = D2Client_GetSaveStat(D2SAVESTAT_GOLD);

	D2Packet sp;
	memset(&sp, 0, sizeof(sp));
	sp.nPacketType = D2CPACKET_SETCHARSTATS;
	BYTE *d = (BYTE *)&sp;
	*(WORD *)(d + 1) = pPlayer->nStrength;
	*(WORD *)(d + 3) = pPlayer->nDexterity;
	*(WORD *)(d + 5) = pPlayer->nVitality;
	*(WORD *)(d + 7) = pPlayer->nEnergy;
	*(DWORD *)(d + 9) = pPlayer->dwHP;
	*(DWORD *)(d + 13) = pPlayer->dwHPMax;
	*(DWORD *)(d + 17) = pPlayer->dwMana;
	*(DWORD *)(d + 21) = pPlayer->dwManaMax;
	*(DWORD *)(d + 25) = pPlayer->dwStamina;
	*(DWORD *)(d + 29) = pPlayer->dwStaminaMax;
	*(WORD *)(d + 33) = (WORD)pPlayer->dwLevel;
	*(DWORD *)(d + 35) = pPlayer->dwExp;
	*(DWORD *)(d + 39) = pPlayer->dwGold;
	engine->NET_SendClientPacket(&sp);

	D2LOG(D2LogCat::General,
		"Player stats from save: Lv%d STR%d DEX%d VIT%d ENE%d HP%d/%d gold=%d",
		(int)pPlayer->dwLevel, (int)pPlayer->nStrength, (int)pPlayer->nDexterity,
		(int)pPlayer->nVitality, (int)pPlayer->nEnergy,
		(int)(pPlayer->dwHP >> 8), (int)(pPlayer->dwHPMax >> 8), (int)pPlayer->dwGold);
}

/*
 *	Load stuff between main menu and regular game
 *	@author	eezstreet
 */
static void D2Client_LoadData()
{
	if (cl.nLoadState == 0)
	{ // load D2Common
		D2Common_Init(engine, config, openConfig);
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 1)
	{ // load interface

		// Set up server connection (determines local vs remote)
		D2Client_SetupServerConnection();

		// Prime the server for init.
		if (cl.bLocalServer)
		{
			cl.bClientReadyForServer = true;
		}
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 2)
	{ // D2Game is loaded on this step if we are running a local game. The client need not do anything here.
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 3)
	{ // START HERE if in an inter-act loading.
	  // Create the level
#ifdef _DEBUG
		if (openConfig->currentGameMode == OpenD2GameModes::MapPreviewer)
		{
			Debug::LoadWorld();
		}
		else
#endif
		{
			// Normal game: load the world for the character's last town
			if (gpWorld == nullptr)
			{
				gpWorld = new D2ClientWorld();
			}
			// Force Act 1 town — only DrlgType=2 (preset) levels are supported currently.
		// GetStartingTownLevel() reads the save's last act, which may be a non-preset level.
		gpWorld->LoadLevel(D2LEVEL_ACT1_TOWN);
		}
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 4)
	{ // ??
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 5)
	{ // ??
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 6)
	{ // ??
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 7)
	{ // ??
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 8)
	{ // ??
		cl.nLoadState++;
	}
	else if (cl.nLoadState == 9)
	{ // go ingame
		cl.nLoadState = 0;
		cl.gamestate = GS_INGAME;

		// Clean up the loading menu
		if (cl.pLoadingMenu != nullptr)
		{
			delete cl.pLoadingMenu;
			cl.pLoadingMenu = nullptr;
		}

		// Create the client game state from save header
		if (gpGame == nullptr)
		{
			BYTE nSaveDifficulty = D2DIFF_NORMAL;
			BYTE nSaveAct = 0;
			int nTownLevel = D2Client_GetStartingTownLevel(&nSaveDifficulty, &nSaveAct);
			bool bExpansion = (cl.currentSave.header.nCharStatus & 0x20) != 0;

			gpGame = new D2ClientGame();
			gpGame->Initialize(0, nSaveAct, (WORD)nTownLevel,
							   cl.currentSave.header.dwSeed,
							   bExpansion, nSaveDifficulty);

			// In single-player (local server), create the local player directly
			// since the server stub doesn't send D2SPACKET_ASSIGNPLAYER
			if (cl.bLocalServer)
			{
				// Spawn at the town entry warp point (parsed from DS1 objects)
				WORD spawnX = gpWorld ? gpWorld->GetSpawnX() : 28;
				WORD spawnY = gpWorld ? gpWorld->GetSpawnY() : 20;
				BYTE saveClass = cl.currentSave.header.nCharClass;
				D2LOG(D2LogCat::General, "Save header: name='%s' class=%d level=%d status=0x%02X",
					cl.currentSave.header.szCharacterName, (int)saveClass,
					(int)cl.currentSave.header.nCharLevel, (int)cl.currentSave.header.nCharStatus);
				D2UnitStrc *pPlayer = gpGame->AddPlayer(
					1, saveClass,
					cl.currentSave.header.szCharacterName,
					spawnX, spawnY);
				D2LOG(D2LogCat::General, "Player spawned at (%d,%d) class=%d", (int)spawnX, (int)spawnY, (int)saveClass);

				// S07: populate the unit's stats from the save + sync to server.
				D2Client_ApplySaveStatsToPlayer(pPlayer);

				gpGame->Initialize(1, nSaveAct, (WORD)nTownLevel,
								   cl.currentSave.header.dwSeed,
								   bExpansion, nSaveDifficulty);
			}
		}

		// Switch to the in-game menu
		if (cl.pActiveMenu != nullptr)
		{
			delete cl.pActiveMenu;
		}
		cl.pActiveMenu = new D2Menus::Ingame();
	}
}

/*
 *	Ping the server, telling it that we're still alive.
 *	@author	eezstreet
 */
static void D2Client_PingServer()
{
	DWORD dwTicks;
	D2Packet packet;

	if (cl.bLocalServer || !cl.bValidatedSave)
	{ // We don't need to do this in a local server, or if we haven't started the handshake yet.
		return;
	}

	dwTicks = engine->Milliseconds();

	if (dwTicks - cl.dwLastPingPacket >= 5000)
	{ // Send one packet every 5 seconds
		packet.nPacketType = D2CPACKET_PING;
		packet.packetData.Ping.dwTickCount = dwTicks;
		packet.packetData.Ping.dwUnknown = 0;
		engine->NET_SendClientPacket(&packet);
		cl.dwLastPingPacket = dwTicks;
	}
}

/*
 *	Runs a single frame on the client.
 */
static void D2Client_RunClientFrame()
{
	const DWORD currentMs = engine->Milliseconds();
	DWORD deltaMs = currentMs - cl.dwMS;

	cl.dwMS = currentMs;

	// Pipe in input events
	D2Client_HandleInput();

	// Handle menus
	if (cl.pActiveMenu != nullptr && cl.gamestate != GS_LOADING)
	{
		// Tick on the current menu.
		cl.pActiveMenu->Tick(deltaMs);

		// Clear before drawing: not every menu's background covers the full
		// 1280x720 canvas (e.g. CharCreate's is a native 800x600 scene), and
		// without a clear the uncovered edges show the PREVIOUS frame's
		// pixels rather than black -- visible as the last menu's content
		// bleeding through around/behind the new one.
		engine->renderer->Clear();

		// Draw the active menu.
		if (cl.pActiveMenu != nullptr)
		{ // it can become null between now and then
			cl.pActiveMenu->Draw();
		}
	}
	else if (cl.pLoadingMenu != nullptr && cl.nLoadState != 0)
	{
		engine->renderer->Clear();
		cl.pLoadingMenu->Draw();
	}
	// MapSelector UI takes over rendering when active
	if (gpMapSelector != nullptr && gpMapSelector->IsActive())
	{
		gpMapSelector->Draw();
		goto frame_end;
	}
	else if (gpMapSelector != nullptr && gpMapSelector->HasSelection())
	{
		// User made a selection - load with MapRenderer
		const char *selectedPath = gpMapSelector->GetSelectedPath();
		engine->Print(PRIORITY_MESSAGE, "Selected map: %s", selectedPath);

		// Create MapRenderer and load the selected map
		if (gpMapRenderer == nullptr)
			gpMapRenderer = new MapRenderer();
		gpMapRenderer->LoadMap(selectedPath);

		delete gpMapSelector;
		gpMapSelector = nullptr;
	}
	else if (gpMapSelector != nullptr && !gpMapSelector->IsActive() && !gpMapSelector->HasSelection())
	{
		// User pressed Escape — go back to Debug menu or exit if launched via +mapviewer
		delete gpMapSelector;
		gpMapSelector = nullptr;

		if (openConfig->bMapViewer)
		{
			cl.bKillGame = true;
		}
		else
		{
			openConfig->currentGameMode = OpenD2GameModes::Menu;
			cl.gamestate = GS_MAINMENU;
			cl.pActiveMenu = new D2Menus::Debug();
		}
		goto frame_end;
	}

	// MapRenderer draws the loaded map
	if (gpMapRenderer != nullptr && gpMapRenderer->IsLoaded())
	{
		gpMapRenderer->Draw();
		goto frame_end;
	}

#ifdef _DEBUG
	if (openConfig->currentGameMode == OpenD2GameModes::MapPreviewer)
	{
		Debug::DrawWorld();
	}
#endif

	engine->renderer->Present();

frame_end:

	// Load stuff, if we need to
	if (cl.gamestate == GS_LOADING)
	{
		D2Client_LoadData();
	}

	// Ping the server
	if (cl.gamestate == GS_LOADING || cl.gamestate == GS_INGAME)
	{
		D2Client_PingServer();
	}

	// Clear out data
	cl.bMouseClicked = false;
}

/*
 *	This gets called every frame. We return the next module to run after this one.
 */
static OpenD2Modules D2Client_RunModuleFrame(D2GameConfigStrc *pConfig, OpenD2ConfigStrc *pOpenConfig)
{
	if (config == nullptr && openConfig == nullptr && pConfig != nullptr && pOpenConfig != nullptr)
	{
		// now is our chance! initialize!
		D2Client_InitializeClient(pConfig, pOpenConfig);
	}

	D2Client_RunClientFrame();

	if (cl.bKillGame)
	{
		return MODULE_NONE;
	}

	if (cl.bLocalServer && cl.bClientReadyForServer)
	{ // If we're running a local server, we need to run that next (it will *always* run the client in the next step)
		return MODULE_SERVER;
	}

	return MODULE_CLIENT;
}

/*
 *	This gets called whenever the module is cleaned up.
 */
static void D2Client_Shutdown()
{
	// Clean up map viewer
	if (gpMapRenderer != nullptr)
	{
		delete gpMapRenderer;
		gpMapRenderer = nullptr;
	}
	if (gpMapSelector != nullptr)
	{
		delete gpMapSelector;
		gpMapSelector = nullptr;
	}

	if (cl.pActiveMenu != nullptr)
	{
		delete cl.pActiveMenu;
		cl.pActiveMenu = nullptr;
	}

	// Clean up world
	if (gpWorld != nullptr)
	{
		delete gpWorld;
		gpWorld = nullptr;
	}

	// Clean up game state
	if (gpGame != nullptr)
	{
		delete gpGame;
		gpGame = nullptr;
	}

	// Clean up input bindings
	if (gpInputBindings != nullptr)
	{
		delete gpInputBindings;
		gpInputBindings = nullptr;
	}
}

/*
 *	This gets called whenever we receive a packet.
 *	@author	eezstreet
 */
static bool D2Client_HandlePacket(D2Packet *pPacket)
{
	switch (pPacket->nPacketType)
	{
	// Handshake / connection packets
	case D2SPACKET_COMPRESSIONINFO:
		ClientPacket::ProcessCompressionPacket(pPacket);
		break;
	case D2SPACKET_SAVESTATUS:
		ClientPacket::ProcessSavegameStatusPacket(pPacket);
		break;
	case D2SPACKET_GAMEFLAGS:
		ClientPacket::ProcessServerMetaPacket(pPacket);
		break;
	case D2SPACKET_PONG:
		ClientPacket::ProcessPongPacket(pPacket);
		break;

	// In-game packets (from Ghidra: GAME/SCmd.cpp dispatch table)
	case D2SPACKET_ASSIGNPLAYER:
		ClientPacket::ProcessAssignPlayer(pPacket);
		break;
	case D2SPACKET_PLAYERJOINED:
		ClientPacket::ProcessPlayerJoined(pPacket);
		break;
	case D2SPACKET_PLAYERLEFT:
		ClientPacket::ProcessPlayerLeft(pPacket);
		break;
	case D2SPACKET_ASSIGNNPC:
		ClientPacket::ProcessAssignNPC(pPacket);
		break;
	case D2SPACKET_NPCINFO:
		ClientPacket::ProcessNPCInfo(pPacket);
		break;
	case D2SPACKET_REMOVEOBJECT:
		ClientPacket::ProcessRemoveObject(pPacket);
		break;
	case D2SPACKET_PLAYERSTOP:
		ClientPacket::ProcessPlayerStop(pPacket);
		break;
	case D2SPACKET_PLAYERMOVECOORD:
		ClientPacket::ProcessPlayerMoveCoord(pPacket);
		break;
	case D2SPACKET_NPCMOVECOORD:
		ClientPacket::ProcessNPCMoveCoord(pPacket);
		break;
	case D2SPACKET_NPCSTOP:
		ClientPacket::ProcessNPCStop(pPacket);
		break;
	case D2SPACKET_NPCSTATE:
		ClientPacket::ProcessNPCState(pPacket);
		break;
	case D2SPACKET_CHAT:
		ClientPacket::ProcessChat(pPacket);
		break;
	case D2SPACKET_LIFEMANA:
		ClientPacket::ProcessLifeMana(pPacket);
		break;
	case D2SPACKET_LOADACT:
		ClientPacket::ProcessLoadAct(pPacket);
		break;
	}
	return true;
}

/*
 *	GetModuleAPI allows us to exchange a series of function pointers with the engine.
 */
static D2ModuleExportStrc gExports{0};
extern "C"
{
	D2EXPORT D2ModuleExportStrc *GetModuleAPI(D2ModuleImportStrc *pImports)
	{
		if (pImports == nullptr)
		{
			return nullptr;
		}

		if (pImports->nApiVersion != D2CLIENTAPI_VERSION)
		{ // not the right API version
			return nullptr;
		}

		engine = pImports;

		gExports.nApiVersion = D2CLIENTAPI_VERSION;
		gExports.RunModuleFrame = D2Client_RunModuleFrame;
		gExports.CleanupModule = D2Client_Shutdown;
		gExports.HandlePacket = D2Client_HandlePacket;

		return &gExports;
	}
}
