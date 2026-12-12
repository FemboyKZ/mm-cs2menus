#include "cs2menus.h"
#include "common.h"

#include "interfaces/cs2admin/admin_access.h"

#include "config/config.h"
#include "sdk/entity/ccsplayercontroller.h"
#include "lang/translations.h"
#include "menu/manager.h"
#include "interfaces/cs2menus/ics2menus.h"
#include "interfaces/multiaddonmanager/imultiaddonmanager.h"
#include "render/panorama_hud.h"
#include "utils/print.h"
#include "game/cvarquery.h"
#include "interfaces/interface_bridge.h"
#include "utils/log.h"
#include "game/print.h"
#include "game/players.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include <engine2/gamesessionconfiguration.h>
#include <engine2/igameeventsystem.h>
#include <filesystem/ifilesystem.h>
#include <interfaces/interfaces.h>
#include <engine2/inetworkserverservice.h>
#include <engine2/networkgameserverbase.h>
#include <networksystem/inetworkmessages.h>
#include <schemasystem/schemasystem.h>

IServerGameDLL *g_pServerGameDLL = nullptr;
IServerGameClients *g_pGameClients = nullptr;
IVEngineServer *g_pEngine = nullptr;
ICvar *g_pICvar = nullptr;
IGameEventSystem *g_pGameEventSystem = nullptr;
static mmu::InterfaceBridge<IMultiAddonManager> s_multiAddonManager(MULTIADDONMANAGER_INTERFACE);

// A phrase in the caller's language, the default language for the console.
// Its {color} tags become chat colors here, the tables are loaded with them left literal for the menu labels.
static std::string MENU_Translate(int slot, const char *phrase)
{
	return mmu::ResolveColorTags(mmu::cvarquery::Translate(g_MenuTranslations, slot, phrase));
}

CGameEntitySystem *g_pEntitySystem = nullptr;

static mmu::AdminAccess s_admin("cs2menus");

static void MENU_RefreshAdmin()
{
	switch (s_admin.Refresh())
	{
		case mmu::BridgeChange::Loaded:
			MMU_LOG_INFO("mm-cs2admin loaded - command overrides active.\n");
			break;
		case mmu::BridgeChange::Unloaded:
			MMU_LOG_INFO("mm-cs2admin unloaded - command overrides inactive.\n");
			break;
		case mmu::BridgeChange::Unchanged:
			break;
	}
}

// Who is connected, so a late load can ask their language.
static mmu::Players<> s_players;

CS2MenusPlugin g_ThisPlugin;

PLUGIN_EXPOSE(CS2MenusPlugin, g_ThisPlugin);

// Public menu API: a thin forwarder onto g_MenuManager.
class CS2MenusAPI : public ICS2Menus
{
public:
	MenuHandle ShowFor(PluginId owner, int slot, const MenuSpec &spec, MenuShow how) override
	{
		// Off-thread calls are queued, and the manager stamps the time when it drains the queue on GameFrame.
		return g_MenuManager.Show(owner, slot, spec, how, MenuNow());
	}

	bool Update(MenuHandle menu, const MenuSpec &spec) override
	{
		return g_MenuManager.Update(menu, spec);
	}

	void CancelMenu(int slot) override
	{
		g_MenuManager.CancelMenu(slot);
	}

	bool StepBack(int slot, int steps) override
	{
		return g_MenuManager.StepBack(slot, steps);
	}

	void SuspendMenu(int slot) override
	{
		g_MenuManager.SuspendMenu(slot);
	}

	void ResumeMenu(int slot) override
	{
		g_MenuManager.ResumeMenu(slot);
	}

	MenuHandle GetActiveMenu(int slot) override
	{
		return g_MenuManager.GetActiveMenu(slot);
	}

	void SetExternalBusy(int slot, bool busy) override
	{
		g_MenuManager.SetExternalBusy(slot, busy);
	}

	bool ShowMessage(int slot, const char *text, MenuTone tone, float seconds) override
	{
		return g_MenuManager.ShowMenuMessage(slot, text, tone, seconds);
	}

	void EndInput(int slot) override
	{
		g_MenuManager.EndMenuInput(slot);
	}

	bool AddHint(int slot, const char *keys, const char *text) override
	{
		return g_MenuManager.AddMenuHint(slot, keys, text);
	}

	void ClearHint(int slot) override
	{
		g_MenuManager.ClearMenuHint(slot);
	}

	void HideHint(int slot) override
	{
		g_MenuManager.HideMenuHint(slot);
	}

	bool AddHelp(int slot, const char *keys, const char *text) override
	{
		return g_MenuManager.AddMenuHelp(slot, keys, text);
	}

	void ClearHelp(int slot) override
	{
		g_MenuManager.ClearMenuHelp(slot);
	}

	void SetMirrored(int slot, bool mirrored) override
	{
		g_MenuManager.SetMenuMirrored(slot, mirrored);
	}

	bool ShowConfirmFor(PluginId owner, int slot, const char *title, const char *body, const char *cancel, const char *confirm, bool danger,
						MenuConfirmFn onDone) override
	{
		return g_MenuManager.ShowMenuConfirm(slot, title, body, cancel, confirm, danger, std::move(onDone), owner);
	}

	bool BeginInputFor(PluginId owner, int slot, const char *prompt, const char *hint, MenuInputCancelFn onCancel) override
	{
		return g_MenuManager.BeginMenuInput(slot, prompt, hint, std::move(onCancel), owner);
	}

	bool ShowNoticeFor(PluginId owner, int slot, const char *title, const char *text, const char *hint, float seconds, MenuNoticeFn onMouse1) override
	{
		return g_MenuManager.ShowNotice(slot, title, text, hint, seconds, std::move(onMouse1), owner);
	}

	void HideNoticeFor(PluginId owner, int slot) override
	{
		g_MenuManager.HideNotice(slot, owner);
	}
};

static CS2MenusAPI g_CS2MenusAPI;

void *CS2MenusPlugin::OnMetamodQuery(const char *iface, int *ret)
{
	// 009 is a new table, not a prefix extension: older clients must get nothing, or they call the wrong slots.
	if (!strcmp(iface, CS2MENUS_INTERFACE))
	{
		if (ret)
		{
			*ret = META_IFACE_OK;
		}
		return static_cast<ICS2Menus *>(&g_CS2MenusAPI);
	}

	if (ret)
	{
		*ret = META_IFACE_FAILED;
	}
	return nullptr;
}

// Keeps `target` and says so when a color key can't be used, since a silently ignored color reads as a broken setting.
static void ApplyHexColor(const char *key, const std::string &value, std::string &target)
{
	const bool hex = (value.size() == 7 || value.size() == 9) && value[0] == '#'
					 && std::all_of(value.begin() + 1, value.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
	if (hex)
	{
		target = value;
		return;
	}
	MMU_LOG_WARN("%s \"%s\" is not a #RRGGBB or #RRGGBBAA color, keeping %s.\n", key, value.c_str(), target.c_str());
}

// Keep in step with workshop/panorama/styles/custom_game/cs2menus/fonts.css.
static bool IsPanoramaFont(const std::string &name)
{
	static const char *const kPanoramaFonts[] = {
		"stratum2",           "stratum2-light", "stratum2-medium", "stratum2-bold",  "stratum2-black",
		"stratum2-condensed", "stratum2-mono",  "noto-sans",       "noto-sans-bold", "arial",
	};
	for (const char *font : kPanoramaFonts)
	{
		if (name == font)
		{
			return true;
		}
	}
	return false;
}

// Checked every map: a MultiAddonManager reload or an mm_extra_addons change drops it from the list.
static void MountPanoramaAddon()
{
	const MenuPanoramaCfg &p = g_MenuConfig.panorama;
	if (!s_multiAddonManager || !p.mountAddon || p.workshopId.empty() || s_multiAddonManager->IsAddonMounted(p.workshopId.c_str()))
	{
		return;
	}
	if (!s_multiAddonManager->AddAddon(p.workshopId.c_str(), true))
	{
		return;
	}
	// So addon reconnects stay rare.
	ConVarRefAbstract cacheClients("mm_cache_clients_with_addons");
	ConVarRefAbstract cacheDuration("mm_cache_clients_duration");
	if (cacheClients.IsValidRef())
	{
		cacheClients.SetBool(true);
	}
	if (cacheDuration.IsValidRef())
	{
		cacheDuration.SetFloat(30.0f);
	}
	MMU_LOG_INFO("Mounting panorama addon %s through MultiAddonManager.\n", p.workshopId.c_str());
}

static void LoadAndApplyConfig()
{
	char cfgPath[512];
	snprintf(cfgPath, sizeof(cfgPath), "%s/cfg/cs2menus/core.cfg", g_SMAPI->GetBaseDir());

	if (!MENU_LoadConfig(cfgPath, g_MenuConfig))
	{
		MMU_LOG_INFO("No core.cfg at %s, keeping the settings in use.\n", cfgPath);
	}

	MenuManagerSettings settings;

	const MenuPanoramaCfg &p = g_MenuConfig.panorama;
	if (IsPanoramaFont(p.font))
	{
		settings.panoramaFontClass = "font-" + p.font;
	}
	else
	{
		MMU_LOG_WARN("Panorama Font \"%s\" is not in fonts.css, keeping %s.\n", p.font.c_str(), settings.panoramaFontClass.c_str());
	}
	ApplyHexColor("Panorama TitleColor", p.titleColor, settings.panoramaTitleColor);
	ApplyHexColor("Panorama ItemColor", p.itemColor, settings.panoramaItemColor);
	ApplyHexColor("Panorama DisabledColor", p.disabledColor, settings.panoramaDisabledColor);
	settings.panoramaSounds = p.sounds;
	if (!p.workshopId.empty())
	{
		settings.addonUrl = "https://steamcommunity.com/sharedfiles/filedetails/?id=" + p.workshopId;
	}

	g_MenuManager.Configure(settings);

	g_MenuTranslations.SetResolveColorTags(false);
	g_MenuTranslations.Load(g_SMAPI->GetBaseDir(), "cs2menus");
	g_MenuTranslations.SetDefaultLanguage(g_MenuConfig.general.defaultLanguage);
	g_MenuManager.SetLanguageResolver([](int slot) { return mmu::cvarquery::SlotLanguage(g_MenuTranslations, slot); });
}

// Tells the player when they lack access.
static bool RequireAccess(int slot, const char *commandName, uint32_t defaultFlag)
{
	if (s_admin.CanUseCommand(slot, commandName, defaultFlag))
	{
		return true;
	}
	MENU_PrintToChat(slot, "%s", MENU_Translate(slot, "You don't have permission to use this command.").c_str());
	return false;
}

CON_COMMAND_F(mm_menus_reload, "Reload cs2menus core.cfg.", FCVAR_RELEASE | FCVAR_CLIENT_CAN_EXECUTE | FCVAR_GAMEDLL)
{
	int slot = context.GetPlayerSlot().Get();
	if (!RequireAccess(slot, "menus_reload", CS2ADMIN_FLAG_ROOT))
	{
		return;
	}
	LoadAndApplyConfig();
	MMU_LOG_INFO("Config reloaded.\n");
}

CON_COMMAND_F(mm_menus_version, "Print the cs2menus plugin and menu-API interface versions.",
			  FCVAR_RELEASE | FCVAR_CLIENT_CAN_EXECUTE | FCVAR_GAMEDLL)
{
	int slot = context.GetPlayerSlot().Get();
	if (!RequireAccess(slot, "menus_version", CS2ADMIN_FLAG_ROOT))
	{
		return;
	}
	MMU_LOG_INFO("Plugin version %s, interface %s.\n", PLUGIN_FULL_VERSION, CS2MENUS_INTERFACE);
}

CON_COMMAND_F(mm_menus_panorama_diag, "Print panorama menu status: signatures, addon, clicks and every player's window.",
			  FCVAR_RELEASE | FCVAR_CLIENT_CAN_EXECUTE | FCVAR_GAMEDLL)
{
	int slot = context.GetPlayerSlot().Get();
	if (!RequireAccess(slot, "menus_panorama_diag", CS2ADMIN_FLAG_ROOT))
	{
		return;
	}
	const MenuPanoramaCfg &p = g_MenuConfig.panorama;
	char header[256];
	snprintf(header, sizeof(header), "MultiAddonManager: %s, WorkshopId \"%s\", MountAddon %d\n", s_multiAddonManager ? "loaded" : "not loaded",
			 p.workshopId.c_str(), p.mountAddon ? 1 : 0);
	const std::string text = header + panorama_hud::Describe();
	// Line by line, a whole server's worth of windows can outgrow one console message.
	size_t start = 0;
	while (start < text.size())
	{
		size_t end = text.find('\n', start);
		end = end == std::string::npos ? text.size() : end + 1;
		const std::string line = text.substr(start, end - start);
		if (mmu::ValidSlot(slot))
		{
			mmu::SendConsoleToSlot(slot, line.c_str());
		}
		else
		{
			META_CONPRINT(line.c_str());
		}
		start = end;
	}
}

CS2MenusPlugin::CS2MenusPlugin()
	: m_GameFrame(&IServerGameDLL::GameFrame, this, nullptr, &CS2MenusPlugin::Hook_GameFrame),
	  m_OnClientConnected(&IServerGameClients::OnClientConnected, this, &CS2MenusPlugin::Hook_OnClientConnected, nullptr),
	  m_ClientDisconnect(&IServerGameClients::ClientDisconnect, this, nullptr, &CS2MenusPlugin::Hook_ClientDisconnect),
	  m_ClientPutInServer(&IServerGameClients::ClientPutInServer, this, nullptr, &CS2MenusPlugin::Hook_ClientPutInServer),
	  m_ClientSvcUserMessage(&IServerGameClients::ClientSvcUserMessage, this, &CS2MenusPlugin::Hook_ClientSvcUserMessage, nullptr),
	  m_CheckTransmit(&ISource2GameEntities::CheckTransmit, this, nullptr, &CS2MenusPlugin::Hook_CheckTransmit),
	  m_StartupServer(&INetworkServerService::StartupServer, this, nullptr, &CS2MenusPlugin::Hook_StartupServer)
{
}

static bool s_skipLevelInitReload = false;

bool CS2MenusPlugin::Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late)
{
	PLUGIN_SAVEVARS();

	mmu::log::Init("CS2Menus", "cs2menus");

	// Load runs on the game thread.
	// Record it so the menu API can tell main-thread callers from worker-thread callers.
	g_MenuManager.SetMainThread();

	MMU_GET_CORE_INTERFACES();
	GET_V_IFACE_ANY(GetEngineFactory, g_pNetworkServerService, INetworkServerService, NETWORKSERVERSERVICE_INTERFACE_VERSION);
	GET_V_IFACE_ANY(GetEngineFactory, g_pSchemaSystem, ISchemaSystem, SCHEMASYSTEM_INTERFACE_VERSION);
	GET_V_IFACE_ANY(GetEngineFactory, g_pGameResourceServiceServer, IGameResourceService, GAMERESOURCESERVICESERVER_INTERFACE_VERSION);
	GET_V_IFACE_ANY(GetServerFactory, g_pSource2GameEntities, ISource2GameEntities, SOURCE2GAMEENTITIES_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetFileSystemFactory, g_pFullFileSystem, IFileSystem, FILESYSTEM_INTERFACE_VERSION);

	g_SMAPI->AddListener(this, this);

	// Non fatal, labels fall back to the default language.
	mmu::cvarquery::Init(g_pEngine);

	m_GameFrame.Add(g_pServerGameDLL);
	m_OnClientConnected.Add(g_pGameClients);
	m_ClientDisconnect.Add(g_pGameClients);
	m_ClientPutInServer.Add(g_pGameClients);
	m_ClientSvcUserMessage.Add(g_pGameClients);
	m_CheckTransmit.Add(g_pSource2GameEntities);
	m_StartupServer.Add(g_pNetworkServerService);

	g_pCVar = g_pICvar;
	META_CONVAR_REGISTER(FCVAR_RELEASE | FCVAR_GAMEDLL);

	panorama_hud::Init();

	// On a late load the map is already running, so grab the entity system now.
	if (late)
	{
		s_players.OnLateLoad();
		for (int slot = 0; slot < MAXPLAYERS; slot++)
		{
			// Their connect, where the language is asked for, was before us too.
			if (s_players.Get(slot))
			{
				mmu::cvarquery::OnClientConnected(slot, false);
			}
		}
		g_pEntitySystem = GameEntitySystem();
		// A reload leaves the previous load's panorama windows behind.
		panorama_hud::RemoveOrphans();
	}

	LoadAndApplyConfig();
	s_skipLevelInitReload = !late;

	MMU_LOG_INFO("Plugin loaded.\n");
	return true;
}

void CS2MenusPlugin::OnLevelInit(char const * /*pMapName*/, char const * /*pMapEntities*/, char const * /*pOldLevel*/, char const * /*pLandmarkName*/,
								 bool /*loadGame*/, bool /*background*/)
{
	g_pEntitySystem = GameEntitySystem();

	// Retry the lookups in case they missed at load (server module not yet mapped). A no-op once the schema resolved.
	panorama_hud::Init();

	// Pick up config edits on each map change. Load has just read it for the first one.
	if (s_skipLevelInitReload)
	{
		s_skipLevelInitReload = false;
	}
	else
	{
		LoadAndApplyConfig();
	}
}

void CS2MenusPlugin::OnLevelShutdown()
{
	// The entity system is freed on level end. Drop it so GameFrame can't touch freed memory before OnLevelInit gets it again.
	g_pEntitySystem = nullptr;
	panorama_hud::OnLevelShutdown();
}

void CS2MenusPlugin::AllPluginsLoaded()
{
	// Resolve mm-cs2admin so admin_overrides.cfg can gate our commands.
	MENU_RefreshAdmin();
	s_multiAddonManager.Refresh();
}

void CS2MenusPlugin::OnPluginLoad(PluginId /*id*/)
{
	MENU_RefreshAdmin();
	s_multiAddonManager.Refresh();
}

void CS2MenusPlugin::OnPluginUnload(PluginId id)
{
	MENU_RefreshAdmin();
	s_multiAddonManager.Refresh();

	// Metamod tells listeners after the plugin's code is unmapped, so its callbacks can no longer be called.
	if (const int left = g_MenuManager.DropOwnedBy(id))
	{
		MMU_LOG_WARN("Plugin %d unloaded with %d of its menus still shown. Their callbacks are dropped and leaked.\n", id, left);
	}
}

bool CS2MenusPlugin::Unload(char *error, size_t maxlen)
{
	ConVar_Unregister();
	s_admin.Shutdown();

	m_GameFrame.Remove(g_pServerGameDLL);
	m_OnClientConnected.Remove(g_pGameClients);
	m_ClientDisconnect.Remove(g_pGameClients);
	m_ClientPutInServer.Remove(g_pGameClients);
	m_ClientSvcUserMessage.Remove(g_pGameClients);
	m_CheckTransmit.Remove(g_pSource2GameEntities);
	m_StartupServer.Remove(g_pNetworkServerService);

	// Drops pending callbacks pointing into this binary.
	mmu::cvarquery::Shutdown();

	panorama_hud::Shutdown();
	// Drop all menus + displays without firing callbacks into consumer plugins.
	g_MenuManager.Shutdown();

	mmu::log::Shutdown();

	return true;
}

KHook::Return<void> CS2MenusPlugin::Hook_GameFrame(IServerGameDLL *, bool /*simulating*/, bool /*bFirstTick*/, bool /*bLastTick*/)
{
	CGlobalVars *globals = mmu::GetGameGlobals();
	if (!globals)
	{
		return {KHook::Action::Ignore};
	}

	float curtime = MenuNow();

	if (g_pEntitySystem)
	{
		int maxClients = globals->maxClients;
		for (int slot = 0; slot < maxClients && slot < MAXPLAYERS; slot++)
		{
			if (!g_MenuManager.WantsButtonInput(slot))
			{
				continue;
			}
			CCSPlayerController *controller = CCSPlayerController::FromSlot(slot);
			if (!controller)
			{
				continue;
			}
			// The controlled pawn, so a dead or spectating player's presses still count.
			CBasePlayerPawn *pawn = controller->GetInputPawn();
			if (!pawn)
			{
				continue;
			}
			g_MenuManager.PollButtons(slot, pawn->GetHeldButtons(), pawn->GetPressedButtons(), curtime);
		}
	}

	g_MenuManager.Tick(curtime);
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2MenusPlugin::Hook_OnClientConnected(IServerGameClients *, CPlayerSlot slot, const char *pszName, uint64 xuid,
														   const char * /*pszNetworkID*/, const char *pszAddress, bool bFakePlayer)
{
	int s = slot.Get();
	mmu::cvarquery::OnClientConnected(s, bFakePlayer);
	s_players.OnClientConnected(s, pszName, xuid, pszAddress, bFakePlayer);
	if (mmu::ValidSlot(s))
	{
		// A display queued for this slot after its last player left would otherwise take this player's input.
		g_MenuManager.OnPlayerDisconnect(s);
	}
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2MenusPlugin::Hook_ClientPutInServer(IServerGameClients *, CPlayerSlot slot, char const *, ClientPutInServerType_t, uint64)
{
	s_players.OnClientPutInServer(slot.Get());
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2MenusPlugin::Hook_ClientDisconnect(IServerGameClients *, CPlayerSlot slot, ENetworkDisconnectionReason /*reason*/,
														  const char * /*pszName*/, uint64 /*xuid*/, const char * /*pszNetworkID*/)
{
	int s = slot.Get();
	mmu::cvarquery::OnClientDisconnect(s);
	g_MenuManager.OnPlayerDisconnect(s);
	panorama_hud::OnClientDisconnect(s);
	s_players.OnClientDisconnect(s);
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2MenusPlugin::Hook_ClientSvcUserMessage(IServerGameClients *, CPlayerSlot slot, int type, uint32 size, const void *buf)
{
	uint32_t layout = 0;
	std::string buttonId;
	if (type != panorama_hud::kClickMessageId || !panorama_hud::DecodeClick(buf, size, layout, buttonId))
	{
		return {KHook::Action::Ignore};
	}
	int index = -1;
	panorama_hud::Click click = panorama_hud::ParseClick(slot.Get(), layout, buttonId.c_str(), index);
	if (click != panorama_hud::Click::None)
	{
		g_MenuManager.OnPanoramaClick(slot.Get(), click, index, MenuNow());
	}
	// Other plugins' layouts read the same message.
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2MenusPlugin::Hook_StartupServer(INetworkServerService *, const GameSessionConfiguration_t &, ISource2WorldSession *,
													   const char *)
{
	MountPanoramaAddon();
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2MenusPlugin::Hook_CheckTransmit(ISource2GameEntities *, CCheckTransmitInfo **pInfo, int infoCount, CBitVec<16384> &,
													   CBitVec<16384> &, const Entity2Networkable_t **, const uint16 *, int)
{
	panorama_hud::OnCheckTransmit(pInfo, infoCount);
	return {KHook::Action::Ignore};
}

// Back or close, like the window's buttons. Server console has no player slot and no menu.
CON_COMMAND_F(mm_menu_close, "Go back in the open menu, or close it.", FCVAR_CLIENT_CAN_EXECUTE | FCVAR_GAMEDLL)
{
	int slot = context.GetPlayerSlot().Get();
	if (!mmu::ValidSlot(slot) || !s_admin.CanUseCommand(slot, "menu_close", 0))
	{
		return;
	}
	g_MenuManager.CommandClose(slot, MenuNow());
}
