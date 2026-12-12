#include "config.h"
#include "utils/kv_parser.h"
#include "utils/log.h"
#include "utils/str.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

MenuConfig g_MenuConfig;

using str::ToLower;

// Sections of the removed chat and HTML menus and preferences: one warning per section a load, not one per key.
static std::vector<std::string> s_removedWarned;

static void WarnRemoved(const std::string &section)
{
	if (std::find(s_removedWarned.begin(), s_removedWarned.end(), section) == s_removedWarned.end())
	{
		s_removedWarned.push_back(section);
		MMU_LOG_WARN("Section \"%s\" is no longer used, remove it.\n", section.c_str());
	}
}

static void ConfigHandler(const std::string &section, const std::string &key, const std::string &value, void *userdata)
{
	MenuConfig *cfg = static_cast<MenuConfig *>(userdata);
	std::string sec = ToLower(section);
	std::string k = ToLower(key);
	bool known = true;

	if (sec == "general")
	{
		known = mmu::config::ApplyGeneralKey(cfg->general, k, value) || mmu::config::ApplyLogKey(cfg->log, k, value);
	}
	else if (sec == "menu" || sec == "chat" || sec == "html" || sec == "database")
	{
		WarnRemoved(section);
	}
	else if (sec == "panorama")
	{
		if (k == "workshopid")
		{
			cfg->panorama.workshopId = value;
		}
		else if (k == "mountaddon")
		{
			cfg->panorama.mountAddon = (value != "0");
		}
		else if (k == "font")
		{
			cfg->panorama.font = ToLower(value);
		}
		else if (k == "titlecolor")
		{
			cfg->panorama.titleColor = value;
		}
		else if (k == "itemcolor")
		{
			cfg->panorama.itemColor = value;
		}
		else if (k == "disabledcolor")
		{
			cfg->panorama.disabledColor = value;
		}
		else if (k == "sounds")
		{
			cfg->panorama.sounds = (value != "0");
		}
		else
		{
			known = false;
		}
	}
	else
	{
		known = false;
	}
	if (!known)
	{
		mmu::config::WarnUnknownKey(section, key);
	}
}

bool MENU_LoadConfig(const char *path, MenuConfig &config)
{
	// Fresh, so a removed key reverts to its default.
	MenuConfig fresh;
	s_removedWarned.clear();
	if (!kv::LoadFile(path ? path : "", ConfigHandler, &fresh))
	{
		return false;
	}

	config = std::move(fresh);
	mmu::config::ApplyLogBlock(config.log);
	return true;
}
