#include "translations.h"

#include "game/cvarquery.h"
#include "utils/chat_colors.h"

mmu::Translations g_MenuTranslations;

std::string MENU_Label(int slot, const char *phrase)
{
	return mmu::cvarquery::Translate(g_MenuTranslations, slot, phrase);
}

std::string MENU_ChatPhrase(int slot, const char *phrase)
{
	return mmu::ResolveColorTags(MENU_Label(slot, phrase));
}
