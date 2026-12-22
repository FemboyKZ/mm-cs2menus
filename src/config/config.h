#ifndef _INCLUDE_MENU_CONFIG_H_
#define _INCLUDE_MENU_CONFIG_H_

#include "utils/config_blocks.h"

#include <string>

struct MenuPanoramaCfg
{
	// Our workshop addon, mounted through MultiAddonManager when set.
	std::string workshopId = "3801628903";
	bool mountAddon = true;
	// A face from the addon's fonts.css, without the "font-" prefix.
	std::string font = "stratum2-medium";
	std::string titleColor = "#FFFFFF";
	std::string itemColor = "#FFFFFF";
	std::string disabledColor = "#707070";
	bool sounds = false;
};

struct MenuConfig
{
	std::string defaultLanguage = "en";
	MenuPanoramaCfg panorama;

	mmu::config::LogBlock log;
};

// Parse cfg/cs2menus/core.cfg into `config`. Returns true on success, on failure `config` is left untouched.
// A color or font the addon can't show falls back to its default, with a warning.
bool MENU_LoadConfig(const char *path, MenuConfig &config);

extern MenuConfig g_MenuConfig;

#endif // _INCLUDE_MENU_CONFIG_H_
