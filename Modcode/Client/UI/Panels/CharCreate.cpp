#include "CharCreate.hpp"
#include "../Menus/Main.hpp"
#include "../Menus/Loading.hpp"
#include "../Menus/CharCreate.hpp"
#include "../Menus/CharSelect.hpp"

#define TBLTEXT_EXIT 5101
#define TBLTEXT_OK 5102

namespace D2Panels
{
	/*
	 *
	 *	STATIC PANEL
	 *
	 */
	CharCreate_Static::CharCreate_Static() : D2Panel()
	{
		// Overlay UI buttons, native size (not part of the scaled background
		// scene) -- repositioned for the 1280x720 canvas instead of the old
		// native 800x600 layout.
		pCancelButton = new D2Widgets::Button(50, 650, SMALL_BUTTON_FETCHAR_DC6, "medium", 0, 0, 1, 1, 0, 0);
		pOKButton = new D2Widgets::Button(1100, 650, SMALL_BUTTON_FETCHAR_DC6, "medium", 0, 0, 1, 1, 0, 0);

		AddWidget(pCancelButton);
		AddWidget(pOKButton);

		pCancelButton->AttachText(engine->TBL_FindStringFromIndex(TBLTEXT_EXIT));
		pOKButton->AttachText(engine->TBL_FindStringFromIndex(TBLTEXT_OK));

		pCancelButton->AttachIdentifier("cc_cancel");
		pOKButton->AttachIdentifier("cc_ok");

		pCancelButton->AddEventListener(Clicked, []
										{
			delete cl.pActiveMenu;
			cl.pActiveMenu = new D2Menus::CharSelect(); });

		pOKButton->AddEventListener(Clicked, []
									{
			D2Menus::CharCreate* charCreate = dynamic_cast<D2Menus::CharCreate*>(cl.pActiveMenu);
			if (charCreate != nullptr && charCreate->TrySaveCharacter())
			{
				delete cl.pActiveMenu;
				cl.pActiveMenu = new D2Menus::CharSelect();
			} });

		pOKButton->Disable();
	}

	CharCreate_Static::~CharCreate_Static()
	{
		delete pCancelButton;
		delete pOKButton;
	}

	void CharCreate_Static::Draw()
	{
		DrawAllWidgets();
	}

	/*
	 *
	 *	DYNAMIC PANEL
	 *
	 */

	CharCreate_Dynamic::CharCreate_Dynamic() : D2Panel()
	{
		// Overlay UI panel, native size -- repositioned for the 1280x720
		// canvas, between the (now much larger) hero portraits and the
		// EXIT/OK buttons below.
		x = 512;
		y = 560;

		pNameEntry = new D2Widgets::TextEntry(0, 0, true, true, true, false);
		pExpansionCheckbox = new D2Widgets::Checkbox(0, 35, true);
		pHardcoreCheckbox = new D2Widgets::Checkbox(0, 55, false);

		AddWidget(pNameEntry);
		AddWidget(pExpansionCheckbox);
		AddWidget(pHardcoreCheckbox);

		pNameEntry->AttachLabel(engine->TBL_FindStringFromIndex(5125));
		pExpansionCheckbox->AttachLabel(engine->TBL_FindStringFromIndex(22731));
		pHardcoreCheckbox->AttachLabel(engine->TBL_FindStringFromIndex(5126));
	}

	CharCreate_Dynamic::~CharCreate_Dynamic()
	{
		delete pNameEntry;
		delete pExpansionCheckbox;
		delete pHardcoreCheckbox;
	}

	void CharCreate_Dynamic::Draw()
	{
		DrawAllWidgets();
	}
}