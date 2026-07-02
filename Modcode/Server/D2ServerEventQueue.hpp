#pragma once
#include "../../Shared/D2Shared.hpp"

/*
 *	Server-side timed event queue (slice S08).
 *
 *	D2's server is event-scheduled, not per-frame polled: AI ticks, skill
 *	sequences, spawns, and quest triggers are queued to fire on a future game
 *	tick and drained by the 25 FPS loop. This queue is that substrate — AI
 *	(S10), skills, and quests schedule work here instead of scanning every unit
 *	every frame.
 *
 *	Bounded fixed array, no STL (the engine targets embedded ARM). Ordering is
 *	by fire tick via a linear "earliest due" scan — fine for the modest event
 *	counts here; a binary heap is a later optimization if profiling needs it.
 */

// Event kinds. Extend as later slices add scheduled work.
enum D2ServerEventType
{
	D2SEVT_NONE = 0,
	D2SEVT_ANNOUNCE_NPCS, // one-shot: send ASSIGNNPC for spawned town NPCs
	D2SEVT_MONSTER_THINK, // recurring per-monster AI tick (stub until S10)
};

struct D2ServerEvent
{
	DWORD fireTick; // game tick on/after which this fires
	DWORD unitId;   // target unit (0 if not unit-scoped)
	DWORD param;    // event-specific payload
	BYTE type;      // D2ServerEventType
	bool active;
};

class D2ServerEventQueue
{
public:
	D2ServerEventQueue() { Clear(); }

	void Clear();

	// Queue an event to fire on/after fireTick. Returns false if the queue is
	// full (event dropped).
	bool Schedule(DWORD fireTick, BYTE type, DWORD unitId, DWORD param);

	// Remove the earliest event whose fireTick <= currentTick into out and
	// return true; return false when nothing is due. Call in a loop each tick.
	bool PopDue(DWORD currentTick, D2ServerEvent &out);

	int GetActiveCount() const { return m_activeCount; }

private:
	static const int MAX_EVENTS = 512;
	D2ServerEvent m_events[MAX_EVENTS];
	int m_activeCount;
};
