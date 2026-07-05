#pragma once
#include "../../Shared/D2Common_Shared.hpp"
#include "../../Shared/D2Packets.hpp"

/////////////////////////////////////////////////
//
//	Forward Declarations

class D2Menu;
class D2Panel;
class D2Widget;

/////////////////////////////////////////////////
//
//	Types

// Menu signals can be passed to the
typedef void (*MenuSignal)(D2Panel *pCallingPanel, D2Widget *pCallingWidget);

/////////////////////////////////////////////////
//
//	Data structures

// What "gamestate" we are in
enum D2Client_GameState
{
	GS_TRADEMARK,
	GS_MAINMENU, // main menu, or anything in between main menu and ingame (charselect, bnet, etc)
	GS_LOADING,
	GS_INGAME, // in the actual game itself
};

// The "context" associated with the charselect menu. That is, where we should go back to if we change our mind
enum D2Client_CharSelectContext
{
	CSC_SINGLEPLAYER, // Singleplayer context - return to main menu after game complete or we cancel charselect
	CSC_TCPIP,		  // TCP/IP context - return to TCP/IP menu
};

// Global status structure
struct D2Client
{
	D2Client_GameState gamestate;
	bool bLocalServer;
	bool bClientReadyForServer;
	bool bKillGame;
	DWORD dwMouseX;
	DWORD dwMouseY;
	bool bMouseClicked;
	bool bMouseDown;
	DWORD dwMS;
	DWORD dwStartMS;
	int nLoadState;

	// font16 is the only one loaded eagerly (D2Client_InitializeClient); the
	// rest are lazily loaded on first access -- see D2Client_GetFontXxx below.
	IGraphicsReference *fontExocet10;
	IGraphicsReference *font16;
	IGraphicsReference *font30;
	IGraphicsReference *font42;
	IGraphicsReference *fontFormal12;
	IGraphicsReference *fontRidiculous;

	char szCurrentSave[MAX_D2PATH_ABSOLUTE]; // current save path
	char szCurrentIPDestination[32];
	D2Savegame currentSave; // the actual save data

	D2Menu *pActiveMenu;  // drawn when not loading
	D2Menu *pLoadingMenu; // drawn when loading
	D2Client_CharSelectContext charSelectContext;

	DWORD dwLastPingPacket;
	bool bValidatedSave;
	DWORD dwPing; // only valid on network games
};

/////////////////////////////////////////////////
//
//	Global variables

extern D2ModuleImportStrc *engine;
extern D2GameConfigStrc *config;
extern OpenD2ConfigStrc *openConfig;
extern D2Client cl;

/////////////////////////////////////////////////
//
//	Helper functions

bool Client_classMale(int nCharClass);
char16_t *Client_className(int nCharClass);
char16_t *Client_getItemName(const char *szCode);
char16_t *Client_getSkillName(int nCharClass, int nSkillIndex);
char16_t *Client_getUniqueItemName(const char *szCode, BYTE nQuality);

// Lazily loads a font on first use (matching D2Win.dll's D2WIN_SelectFont
// cache-on-first-use behavior -- the original client doesn't eager-load every
// font size at startup, only whichever screen is actually shown needs it) and
// falls back to font16 if the specific size isn't present in the current
// asset set. Use these instead of the cl.fontXxx fields directly.
IGraphicsReference *D2Client_GetFont30();
IGraphicsReference *D2Client_GetFont42();
IGraphicsReference *D2Client_GetFontFormal12();
IGraphicsReference *D2Client_GetFontExocet10();
IGraphicsReference *D2Client_GetFontRidiculous();
const char *Client_getItemInvFile(const char *szCode, BYTE nQuality);

/////////////////////////////////////////////////
//
//	Client functions

// D2Client.cpp
void D2Client_SetupServerConnection();
void D2Client_GoToContextMenu();

// D2Client_SaveParse.cpp
void D2Client_ParseFullSave(const char *savePath);

// D2Client_Packets.cpp
namespace ClientPacket
{
	void ProcessCompressionPacket(D2Packet *pPacket);
	void ProcessSavegameStatusPacket(D2Packet *pPacket);
	void ProcessServerMetaPacket(D2Packet *pPacket);
	void ProcessPongPacket(D2Packet *pPacket);

	// In-game packets (informed by Ghidra: GAME/SCmd.cpp, DispatchServerMessageArray)
	void ProcessAssignPlayer(D2Packet *pPacket);
	void ProcessPlayerJoined(D2Packet *pPacket);
	void ProcessPlayerLeft(D2Packet *pPacket);
	void ProcessAssignNPC(D2Packet *pPacket);
	void ProcessNPCInfo(D2Packet *pPacket);
	void ProcessRemoveObject(D2Packet *pPacket);
	void ProcessPlayerStop(D2Packet *pPacket);
	void ProcessPlayerMoveCoord(D2Packet *pPacket);
	void ProcessNPCMoveCoord(D2Packet *pPacket);
	void ProcessNPCStop(D2Packet *pPacket);
	void ProcessNPCState(D2Packet *pPacket);
	void ProcessChat(D2Packet *pPacket);
	void ProcessLifeMana(D2Packet *pPacket);
	void ProcessLoadAct(D2Packet *pPacket);
}