#pragma once
#include "../D2Panel.hpp"

// BeltPanel — S12 belt potion row.
//
// D2's belt is a 4-column x 3-row (or configurable widths per slot) grid of
// quickslot potions that sit above the inventory area. The visual full D2 belt
// uses the panel800ctrlpnl7.dc6 sheet — which we don't have as local assets
// (no orb/potion graphics yet). We render a plain dark rectangle per slot so
// the toggle wiring is observable in-game. Item placement populating the slots
// belongs to S13 (item-units/ground-drops) + S15 (inventory placement rules);
// the toggling, sizing, and slot-index panel member are established here so
// the toggle handler has something concrete to show/hide.
//
// Layout (fixed for 1280x720, matches IngameMain's hardcoded size): 4 columns
// of 32x32 cells, bottom-of-screen, 4 cells wide, centred.

#define BELT_COLS 4
#define BELT_ROWS 1
#define BELT_CELL_PX 32
#define BELT_GAP_PX  4

class BeltPanel : public D2Panel
{
private:
    IRenderObject *m_titleText = nullptr;

public:
    BeltPanel();
    ~BeltPanel();

    void Draw() override;
    void Tick(DWORD dwDeltaMs) override;
};
