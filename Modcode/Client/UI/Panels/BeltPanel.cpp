#include "BeltPanel.hpp"
#include "../D2Panel.hpp"
#include "../../Game/D2Game.hpp"
#include <allegro5/allegro_primitives.h>
#include <stdio.h>

BeltPanel::BeltPanel()
    : m_titleText(nullptr)
{
    // Position the belt along the bottom edge, centered, 1 row of 4 cells.
    static const int SCREEN_W = 1280;
    static const int SCREEN_H = 720;
    const int cellsW = BELT_COLS * BELT_CELL_PX + (BELT_COLS - 1) * BELT_GAP_PX;
    const int cellsH = BELT_ROWS * BELT_CELL_PX + (BELT_ROWS - 1) * BELT_GAP_PX;
    const int originX = (SCREEN_W - cellsW) / 2;
    const int originY = SCREEN_H - 8 - cellsH;

    x = originX - 8;
    y = originY - 18;
    m_bVisible = false; // S12: hidden by default; toggle via BIND_TOGGLE_BELT.

    // Title label "Belt" above the slots.
    m_titleText = engine->renderer->AllocateObject(1);
    m_titleText->AttachFontResource(cl.font16);
    m_titleText->SetTextColor(TextColor_Gold);
    m_titleText->SetDrawCoords(originX, originY - 16, 0, 0);
    m_titleText->SetText(u"Belt");
}

BeltPanel::~BeltPanel()
{
    if (m_titleText != nullptr)
        engine->renderer->Remove(m_titleText);
}

void BeltPanel::Draw()
{
    if (!m_bVisible)
        return;

    static const int SCREEN_W = 1280;
    static const int SCREEN_H = 720;
    const int cellsW = BELT_COLS * BELT_CELL_PX + (BELT_COLS - 1) * BELT_GAP_PX;
    const int cellsH = BELT_ROWS * BELT_CELL_PX + (BELT_ROWS - 1) * BELT_GAP_PX;
    const int originX = (SCREEN_W - cellsW) / 2;
    const int originY = SCREEN_H - 8 - cellsH;

    // Frame
    al_draw_filled_rectangle(originX - 4, originY - 4,
                             originX + cellsW + 4, originY + cellsH + 4,
                             al_map_rgba(0, 0, 0, 180));
    al_draw_rectangle(originX - 4, originY - 4,
                      originX + cellsW + 4, originY + cellsH + 4,
                      al_map_rgba(255, 215, 0, 220), 1.0f);

    // Empty slots (will populate from the local player's belt list once item
    // units wire up in S13/S15).
    for (int row = 0; row < BELT_ROWS; ++row)
    {
        for (int col = 0; col < BELT_COLS; ++col)
        {
            int sx = originX + col * (BELT_CELL_PX + BELT_GAP_PX);
            int sy = originY + row * (BELT_CELL_PX + BELT_GAP_PX);
            al_draw_filled_rectangle(sx, sy,
                                     sx + BELT_CELL_PX, sy + BELT_CELL_PX,
                                     al_map_rgba(40, 40, 40, 220));
            al_draw_rectangle(sx, sy,
                              sx + BELT_CELL_PX, sy + BELT_CELL_PX,
                              al_map_rgba(160, 160, 160, 200), 1.0f);
        }
    }

    if (m_titleText != nullptr)
        m_titleText->Draw();
}

void BeltPanel::Tick(DWORD dwDeltaMs)
{
    D2Panel::Tick(dwDeltaMs);
}
