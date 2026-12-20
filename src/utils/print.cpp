#include "print.h"

#include "game/print.h"

void MENU_PrintToChat(int slot, const std::string &text)
{
	// Leading space keeps the first color code from being eaten by the client.
	mmu::SendChatToSlot(slot, (" " + text).c_str());
}
