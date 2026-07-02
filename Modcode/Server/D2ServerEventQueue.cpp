#include "D2ServerEventQueue.hpp"
#include <string.h>

void D2ServerEventQueue::Clear()
{
	memset(m_events, 0, sizeof(m_events));
	m_activeCount = 0;
}

bool D2ServerEventQueue::Schedule(DWORD fireTick, BYTE type, DWORD unitId, DWORD param)
{
	for (int i = 0; i < MAX_EVENTS; i++)
	{
		if (!m_events[i].active)
		{
			m_events[i].fireTick = fireTick;
			m_events[i].type = type;
			m_events[i].unitId = unitId;
			m_events[i].param = param;
			m_events[i].active = true;
			m_activeCount++;
			return true;
		}
	}
	return false; // queue full
}

bool D2ServerEventQueue::PopDue(DWORD currentTick, D2ServerEvent &out)
{
	int best = -1;
	DWORD bestTick = 0;
	for (int i = 0; i < MAX_EVENTS; i++)
	{
		if (!m_events[i].active || m_events[i].fireTick > currentTick)
			continue;
		if (best < 0 || m_events[i].fireTick < bestTick)
		{
			best = i;
			bestTick = m_events[i].fireTick;
		}
	}

	if (best < 0)
		return false;

	out = m_events[best];
	m_events[best].active = false;
	m_activeCount--;
	return true;
}
