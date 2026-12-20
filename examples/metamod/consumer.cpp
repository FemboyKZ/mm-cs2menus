// Test consumer for the CS2Menus C++ interface.
//
// Drives the API from chat through CS2MenusClient, which keeps the interface resolved and closes this plugin's menus on unload.
// Shows MenuSpec with its callbacks, Push and Update, BeginInput and SetExternalBusy.
//
// Chat commands (typed by any player):
//   !cs2menu   - every item kind and tone, and a way into every layout, the messages and the input field
//   !cs2cancel - CancelMenu on the caller's open menu
//   !cs2busy   - SetExternalBusy on for the caller, !cs2free off
//
// Build: wired in as an extra target by examples/metamod/AMBuilder,
// reusing the cs2menus SDK setup. Not shipped in releases (PackageScript ignores it).

#include <ISmmPlugin.h>

#include <engine2/isource2server.h>
#include <engine2/ivengineserver2.h>
#include <icvar.h>
#include <engine2/inetworkserverservice.h>
#include <engine2/networkgameserverbase.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "interfaces/cs2menus/menus_client.h"

#define CONSUMER_MAXPLAYERS 64

PLUGIN_GLOBALVARS();

ICvar *g_pICvar = nullptr;
static CS2MenusClient g_menus;
static bool g_busy[CONSUMER_MAXPLAYERS] = {};
static MenuHandle g_demo[CONSUMER_MAXPLAYERS] = {};
static int g_picks[CONSUMER_MAXPLAYERS] = {};
static bool g_typing[CONSUMER_MAXPLAYERS] = {};
static std::string g_typed[CONSUMER_MAXPLAYERS];

class ConsumerPlugin : public ISmmPlugin, public IMetamodListener
{
public:
	ConsumerPlugin();

	bool Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late) override;
	bool Unload(char *error, size_t maxlen) override;
	void AllPluginsLoaded() override;

	// IMetamodListener: re-resolve so we never hold a dangling cs2menus pointer.
	void OnPluginLoad(PluginId id) override;
	void OnPluginUnload(PluginId id) override;

	KHook::Return<void> Hook_DispatchConCommand(ICvar *, ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args);

	const char *GetAuthor() override
	{
		return "jvnipers";
	}

	const char *GetName() override
	{
		return "CS2Menus Consumer Example";
	}

	const char *GetDescription() override
	{
		return "Test consumer for the cs2menus C++ interface";
	}

	const char *GetURL() override
	{
		return "https://github.com/FemboyKZ/mm-cs2menus";
	}

	const char *GetLicense() override
	{
		return "GPL-3.0";
	}

	const char *GetVersion() override
	{
		return "2.0.0";
	}

	const char *GetDate() override
	{
		return __DATE__;
	}

	const char *GetLogTag() override
	{
		return "MENU-TEST";
	}

private:
	KHook::Virtual<ICvar, void, ConCommandRef, const CCommandContext &, const CCommand &> m_DispatchConCommand;
};

ConsumerPlugin::ConsumerPlugin() : m_DispatchConCommand(&ICvar::DispatchConCommand, this, &ConsumerPlugin::Hook_DispatchConCommand, nullptr) {}

ConsumerPlugin g_ThisPlugin;
PLUGIN_EXPOSE(ConsumerPlugin, g_ThisPlugin);

bool ConsumerPlugin::Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late)
{
	PLUGIN_SAVEVARS();

	GET_V_IFACE_CURRENT(GetEngineFactory, g_pICvar, ICvar, CVAR_INTERFACE_VERSION);

	g_SMAPI->AddListener(this, this);
	m_DispatchConCommand.Add(g_pICvar);

	g_menus.Refresh();
	if (!g_menus)
	{
		META_CONPRINTF("[CS2Menus-test] cs2menus not loaded yet, will resolve on plugin load.\n");
	}

	META_CONPRINTF("[CS2Menus-test] Loaded. Type !cs2menu in chat.\n");
	return true;
}

bool ConsumerPlugin::Unload(char * /*error*/, size_t /*maxlen*/)
{
	m_DispatchConCommand.Remove(g_pICvar);
	// The slots this plugin made busy would refuse every plugin's menus until their players reconnect.
	const bool menus = g_menus.Revalidate();
	for (int slot = 0; menus && slot < CONSUMER_MAXPLAYERS; slot++)
	{
		if (g_busy[slot])
		{
			g_menus->SetExternalBusy(slot, false);
		}
	}
	// Ends this plugin's menus while their callbacks can still run.
	g_menus.Shutdown();
	return true;
}

void ConsumerPlugin::AllPluginsLoaded()
{
	g_menus.Refresh();
}

void ConsumerPlugin::OnPluginLoad(PluginId /*id*/)
{
	g_menus.Refresh();
}

void ConsumerPlugin::OnPluginUnload(PluginId /*id*/)
{
	// Handles of an unloaded cs2menus mean nothing to the next one.
	if (g_menus.Refresh() == mmu::BridgeChange::Unloaded)
	{
		for (int slot = 0; slot < CONSUMER_MAXPLAYERS; slot++)
		{
			g_demo[slot] = kInvalidMenuHandle;
			g_typing[slot] = false;
		}
	}
}

static void Say(int slot, const std::string &text)
{
	g_menus->ShowMessage(slot, text.c_str(), MenuTone::Default, 2.0f);
}

static MenuItem *Add(MenuSpec &spec, const char *section, const char *text, MenuItemKind kind = MenuItemKind::Button)
{
	MenuItem item;
	item.id = item.text = text;
	item.section = section;
	item.kind = kind;
	spec.items.push_back(std::move(item));
	return &spec.items.back();
}

static MenuSpec SecondMenu()
{
	MenuSpec spec;
	spec.title = "Second menu";
	spec.keepOpen = true;
	for (const char *name : {"Alpha", "Bravo", "Charlie"})
	{
		Add(spec, "", name);
	}
	spec.onSelect = [](MenuHandle, int slot, int, const std::string &id) { Say(slot, "Picked " + id); };
	return spec;
}

static MenuSpec TileMenu(MenuLayout layout)
{
	MenuSpec spec;
	spec.title = layout == MenuLayout::Columns ? "Columns" : "Grid";
	spec.layout = layout;
	spec.keepOpen = true;

	struct Tile
	{
		const char *section;
		const char *name;
		const char *image;
		const char *price;
	};

	const Tile tiles[] = {
		{"Pistols", "Glock-18", "glock", "$200"},
		{"Pistols", "USP-S", "usp_silencer", "$200"},
		{"Pistols", "P250", "p250", "$300"},
		{"Pistols", "Desert Eagle", "deagle", "$700"},
		{"Rifles", "AK-47", "ak47", "$2700"},
		{"Rifles", "M4A4", "m4a1", "$3100"},
		{"Rifles", "M4A1-S", "m4a1_silencer", "$2900"},
		{"Rifles", "AWP", "awp", "$4750"},
	};
	for (const Tile &tile : tiles)
	{
		MenuItem *item = Add(spec, tile.section, tile.name);
		item->image = tile.image;
		item->sub = tile.price;
	}
	// More tiles than a grid page holds, for its page arrows. A column shows its first 16.
	for (int i = 1; i <= 30; i++)
	{
		const std::string name = "Grenade " + std::to_string(i);
		MenuItem *item = Add(spec, "Gear", name.c_str());
		item->image = "hegrenade";
		item->disabled = i % 7 == 0;
	}
	spec.onSelect = [](MenuHandle, int slot, int, const std::string &id) { Say(slot, "Picked " + id); };
	return spec;
}

// Without a preview the studio's view keys do nothing, the window is what's shown.
static MenuSpec ShowcaseMenu(bool studio)
{
	MenuSpec spec;
	spec.title = studio ? "Studio" : "Showcase";
	spec.layout = studio ? MenuLayout::Studio : MenuLayout::Showcase;
	spec.keepOpen = true;
	spec.image = "ak47";
	spec.info.title = "AK-47";
	spec.info.subtitle = "Redline";
	spec.info.subtitleRarity = "classified";
	spec.info.meter = 0.12f;
	spec.info.bands = {0.07f, 0.15f, 0.38f, 0.45f, 1.0f};
	spec.info.meterLabel = "Minimal Wear";
	spec.info.meterValue = "0.120";
	spec.info.rows = {{"Pattern", "661"}, {"Kills", "1337"}};
	Add(spec, "Finish", "Paint")->image = "ak47";
	Add(spec, "Finish", "Wear")->sub = "0.120";
	Add(spec, "Finish", "Pattern")->sub = "661";
	MenuItem *tagged = Add(spec, "Finish", "Gold tag");
	tagged->tag = "NEW";
	tagged->tagStyle = "gold";
	Add(spec, "Finish", "Covert")->rarity = "covert";
	Add(spec, "Finish", "Locked")->locked = true;
	Add(spec, "Finish", "StatTrak", MenuItemKind::Toggle)->span = 3;
	Add(spec, "Extras", "Stickers")->teams = kMenuTeamT | kMenuTeamCT;
	Add(spec, "Extras", "Charm")->disabled = true;
	Add(spec, "Extras", "Name tag")->highlight = true;
	Add(spec, "Extras", "Equip");
	Add(spec, "Extras", "Reset");
	spec.pinned = "Equip";
	spec.secondary = "Reset";
	if (studio)
	{
		for (const char *view : {"Front", "Side", "Top"})
		{
			Add(spec, "View", view)->control = true;
		}
		MenuItem *pose = Add(spec, "Pose", "Pose", MenuItemKind::Choice);
		pose->options = {"Idle", "Inspect"};
		pose->control = true;
	}
	spec.onSelect = [](MenuHandle, int slot, int, const std::string &id) { Say(slot, "Picked " + id); };
	spec.onChange = [](MenuHandle, int slot, int, const std::string &id, int value) { Say(slot, id + " = " + std::to_string(value)); };
	return spec;
}

// Sorted and longer than a page, for the pager and the "Jump to" chip.
static MenuSpec LongList(int mode)
{
	MenuSpec spec;
	spec.title = "Long list";
	spec.keepOpen = true;
	spec.indexDelimiter = '_';
	spec.columns = {{"Map", 0, 1}, {"Tier", 1, 0}};
	MenuChip chip;
	chip.label = "Mode";
	chip.options = {"CKZ", "VNL"};
	chip.selected = mode;
	spec.chips.push_back(std::move(chip));
	const char *words[] = {"alpha", "bhop",  "canyon", "dust",   "echo",  "frost",  "glide",  "haze",  "ice",    "jungle", "kiwi", "lava", "mirage",
						   "neon",  "orbit", "pixel",  "quartz", "ruins", "summit", "temple", "umbra", "vortex", "wave",   "xeno", "yard", "zen"};
	std::vector<std::string> names;
	for (const char *word : words)
	{
		for (const char *suffix : {"", "_v2", "_pro"})
		{
			names.push_back(std::string("kz_") + word + suffix);
		}
	}
	std::sort(names.begin(), names.end());
	for (size_t i = 0; i < names.size(); i++)
	{
		const int tier = static_cast<int>(i % 10);
		Add(spec, "", names[i].c_str())->cells.push_back({std::to_string(tier + 1), static_cast<MenuTone>(static_cast<int>(MenuTone::Tier1) + tier)});
	}
	spec.onSelect = [](MenuHandle, int slot, int, const std::string &id) { Say(slot, "Picked " + id); };
	spec.onChip = [](MenuHandle menu, int, int, int selected) { g_menus.Update(menu, LongList(selected)); };
	return spec;
}

static MenuSpec DemoMenu(int slot)
{
	MenuSpec spec;
	spec.title = "cs2menus demo";
	spec.keepOpen = true;
	MenuItem *field = Add(spec, "Items", "Name", MenuItemKind::Input);
	field->id = "name";
	field->text = g_typed[slot];
	field->sub = "Click to type a name";
	Add(spec, "Items", "Open a second menu");
	Add(spec, "Items", "Count my picks")->sub = std::to_string(g_picks[slot]);
	spec.items.back().tone = g_picks[slot] > 0 ? MenuTone::Ok : MenuTone::Default;
	Add(spec, "Items", "Disabled item")->disabled = true;
	Add(spec, "Items", "Item with subtext")->sub = "$2700";
	Add(spec, "Items", "Ask to confirm");
	Add(spec, "Items", "Readout", MenuItemKind::Readout)->sub = "Label";
	Add(spec, "Values", "A heading", MenuItemKind::Heading);
	Add(spec, "Values", "Toggle", MenuItemKind::Toggle)->value = 1;
	Add(spec, "Values", "Disabled toggle", MenuItemKind::Toggle)->disabled = true;
	MenuItem *stepper = Add(spec, "Values", "Stepper 0-100 by 5", MenuItemKind::Stepper);
	stepper->value = 50;
	stepper->max = 100;
	stepper->step = 5;
	MenuItem *small = Add(spec, "Values", "Stepper 1-5", MenuItemKind::Stepper);
	small->value = 3;
	small->min = 1;
	small->max = 5;
	MenuItem *choice = Add(spec, "Values", "Choice", MenuItemKind::Choice);
	choice->options = {"Low", "Medium", "High"};
	choice->value = 1;
	// Enough options for the list popup to page.
	MenuItem *longChoice = Add(spec, "Values", "Long choice", MenuItemKind::Choice);
	for (int i = 1; i <= 40; i++)
	{
		longChoice->options.push_back("Option " + std::to_string(i));
	}
	const std::pair<const char *, MenuTone> tones[] = {
		{"Muted", MenuTone::Muted}, {"Accent", MenuTone::Accent}, {"Ok", MenuTone::Ok}, {"Warn", MenuTone::Warn}, {"Bad", MenuTone::Bad}};
	for (const auto &[name, tone] : tones)
	{
		Add(spec, "Tones", name)->tone = tone;
	}
	MenuItem *tiers = Add(spec, "Tones", "Tiers");
	for (int tier = 0; tier < 10; tier++)
	{
		tiers->cells.push_back({std::to_string(tier + 1), static_cast<MenuTone>(static_cast<int>(MenuTone::Tier1) + tier)});
	}
	spec.columns = {{"Item", 0, 0}, {"Tiers", 10, 0}};
	for (const char *layout : {"Grid", "Columns", "Showcase", "Studio", "Long list"})
	{
		Add(spec, "Layouts", layout);
	}
	Add(spec, "Window", "Message");
	Add(spec, "Window", "Notice");

	spec.onSelect = [](MenuHandle menu, int s, int, const std::string &id)
	{
		if (id == "name")
		{
			// The chat hook takes the next message.
			g_typing[s] = g_menus->BeginInput(s, "Type a name in chat", "Click the menu to cancel", [](MenuHandle, int s2) { g_typing[s2] = false; });
		}
		else if (id == "Open a second menu")
		{
			g_menus.Show(s, SecondMenu(), MenuShow::Push);
		}
		else if (id == "Count my picks")
		{
			// The menu in place, the player keeping their page.
			g_picks[s]++;
			g_menus.Update(menu, DemoMenu(s));
		}
		else if (id == "Ask to confirm")
		{
			g_menus->ShowConfirm(s, "Go ahead?", "It only shows a message.", "Cancel", "Confirm", false,
								 [](int s2, bool confirmed) { Say(s2, confirmed ? "Confirmed" : "Cancelled"); });
		}
		else if (id == "Grid" || id == "Columns")
		{
			g_menus.Show(s, TileMenu(id == "Grid" ? MenuLayout::Grid : MenuLayout::Columns), MenuShow::Push);
		}
		else if (id == "Showcase")
		{
			g_menus.Show(s, ShowcaseMenu(false), MenuShow::Push);
		}
		else if (id == "Studio")
		{
			g_menus.Show(s, ShowcaseMenu(true), MenuShow::Push);
			// The hint and the key list belong to the display, a second Studio would add to them.
			g_menus->ClearHint(s);
			g_menus->ClearHelp(s);
			g_menus->AddHint(s, "LMB", "Turn the view");
			g_menus->AddHelp(s, "W S", "Closer, further");
			g_menus->AddHelp(s, "R", "Back to the start");
		}
		else if (id == "Long list")
		{
			g_menus.Show(s, LongList(0), MenuShow::Push);
		}
		else if (id == "Message")
		{
			g_menus->ShowMessage(s, "A message", MenuTone::Ok, 3.0f);
		}
		else if (id == "Notice")
		{
			g_menus->ShowNotice(s, "Notice", "A box apart from menus.", "Mouse1 hides it", 5.0f, [](int s2) { g_menus.HideNotice(s2); });
		}
		else
		{
			Say(s, "Picked " + id);
		}
	};
	spec.onChange = [](MenuHandle, int s, int, const std::string &id, int value) { Say(s, id + " = " + std::to_string(value)); };
	spec.onEnd = [](MenuHandle menu, int s, MenuEndReason reason)
	{
		// Typing ends with the display, the close key included, so the next chat line is chat again.
		if (g_demo[s] == menu)
		{
			g_demo[s] = kInvalidMenuHandle;
			g_typing[s] = false;
		}
		META_CONPRINTF("[CS2Menus-test] slot %d demo menu ended, reason %d\n", s, static_cast<int>(reason));
	};
	return spec;
}

KHook::Return<void> ConsumerPlugin::Hook_DispatchConCommand(ICvar *, ConCommandRef /*cmd*/, const CCommandContext &ctx, const CCommand &args)
{
	const char *cmdName = args.Arg(0);
	if (!cmdName || (strcmp(cmdName, "say") != 0 && strcmp(cmdName, "say_team") != 0))
	{
		return {KHook::Action::Ignore};
	}

	int slot = ctx.GetPlayerSlot().Get();
	if (slot < 0 || slot >= CONSUMER_MAXPLAYERS)
	{
		return {KHook::Action::Ignore};
	}

	const char *msg = args.ArgS();
	if (!msg)
	{
		return {KHook::Action::Ignore};
	}

	if (!g_menus)
	{
		return {KHook::Action::Ignore};
	}

	if (g_typing[slot])
	{
		g_typing[slot] = false;
		g_menus->EndInput(slot);
		// args.ArgS() includes the quotes CS2 wraps around chat.
		std::string text = msg;
		if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
		{
			text = text.substr(1, text.size() - 2);
		}
		g_typed[slot] = text;
		g_menus.Update(g_demo[slot], DemoMenu(slot));
		return {KHook::Action::Supersede};
	}

	if (strstr(msg, "!cs2menu"))
	{
		g_demo[slot] = g_menus.Show(slot, DemoMenu(slot));
		return {KHook::Action::Supersede};
	}

	if (strstr(msg, "!cs2cancel"))
	{
		g_menus->CancelMenu(slot);
		return {KHook::Action::Supersede};
	}

	// cs2menus forgets a slot's busy flag when its player leaves, so set it, never toggle it.
	if (strstr(msg, "!cs2busy") || strstr(msg, "!cs2free"))
	{
		g_busy[slot] = strstr(msg, "!cs2busy") != nullptr;
		g_menus->SetExternalBusy(slot, g_busy[slot]);
		META_CONPRINTF("[CS2Menus-test] slot %d external-busy: %d\n", slot, g_busy[slot] ? 1 : 0);
		return {KHook::Action::Supersede};
	}

	return {KHook::Action::Ignore};
}
