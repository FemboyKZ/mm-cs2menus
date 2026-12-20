#ifndef _INCLUDE_MENU_TRANSLATIONS_H_
#define _INCLUDE_MENU_TRANSLATIONS_H_

#include "utils/translations.h"

#include <string>

// SourceMod-style phrase tables for the built-in menu chrome labels and the command replies, resolved per client language.
// Of a consumer's menu only the labels are translated.
// Item text and titles are passed through verbatim, the consumer localizes those itself.
// Color tags stay literal in menu text. The command replies resolve theirs when sent.
extern mmu::Translations g_MenuTranslations;

// In the player's language, the default one for the console. Color tags stay literal.
std::string MENU_Label(int slot, const char *phrase);
// With color tags resolved, for chat.
std::string MENU_ChatPhrase(int slot, const char *phrase);

#endif // _INCLUDE_MENU_TRANSLATIONS_H_
