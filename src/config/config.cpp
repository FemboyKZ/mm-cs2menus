#include "config.h"
#include "utils/kv_parser.h"
#include "utils/log.h"
#include "utils/str.h"

#include <algorithm>
#include <cctype>
#include <iterator>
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

// Checked against fonts.css by workshop/tools/check_fonts.py.
static bool IsPanoramaFont(const std::string &name)
{
	static const char *const kPanoramaFonts[] = {
		"stratum2",           "stratum2-light", "stratum2-medium", "stratum2-bold",  "stratum2-black",
		"stratum2-condensed", "stratum2-mono",  "noto-sans",       "noto-sans-bold", "arial",
	};
	return std::any_of(std::begin(kPanoramaFonts), std::end(kPanoramaFonts), [&name](const char *font) { return name == font; });
}

static void CheckColor(const char *key, std::string &value, const std::string &fallback)
{
	const bool hex = (value.size() == 7 || value.size() == 9) && value[0] == '#'
					 && std::all_of(value.begin() + 1, value.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
	if (!hex)
	{
		MMU_LOG_WARN("Panorama %s \"%s\" is not a #RRGGBB or #RRGGBBAA color, using %s.\n", key, value.c_str(), fallback.c_str());
		value = fallback;
	}
}

static void CheckPanorama(MenuPanoramaCfg &cfg)
{
	const MenuPanoramaCfg defaults;
	if (!IsPanoramaFont(cfg.font))
	{
		MMU_LOG_WARN("Panorama Font \"%s\" is not in fonts.css, using %s.\n", cfg.font.c_str(), defaults.font.c_str());
		cfg.font = defaults.font;
	}
	CheckColor("TitleColor", cfg.titleColor, defaults.titleColor);
	CheckColor("ItemColor", cfg.itemColor, defaults.itemColor);
	CheckColor("DisabledColor", cfg.disabledColor, defaults.disabledColor);
}

static void ConfigHandler(const std::string &section, const std::string &key, const std::string &value, void *userdata)
{
	MenuConfig *cfg = static_cast<MenuConfig *>(userdata);
	std::string sec = ToLower(section);
	std::string k = ToLower(key);
	bool known = true;

	if (sec == "general")
	{
		if (k == "defaultlanguage")
		{
			cfg->defaultLanguage = value;
		}
		else
		{
			known = mmu::config::ApplyLogKey(cfg->log, k, value);
		}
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
			mmu::config::ApplyBoolValue(key, value, cfg->panorama.mountAddon);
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
			mmu::config::ApplyBoolValue(key, value, cfg->panorama.sounds);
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

	CheckPanorama(fresh.panorama);
	config = std::move(fresh);
	mmu::config::ApplyLogBlock(config.log);
	return true;
}
