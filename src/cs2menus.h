#ifndef _INCLUDE_MENU_PLUGIN_H_
#define _INCLUDE_MENU_PLUGIN_H_

#include "version_gen.h"
#include <ISmmPlugin.h>
#include <igameevents.h>
#include <engine2/inetworkserverservice.h>
#include <engine2/isource2server.h>
#include <engine2/networkgameserverbase.h>

class CS2MenusPlugin : public ISmmPlugin, public IMetamodListener
{
public:
	CS2MenusPlugin();

	bool Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late);
	bool Unload(char *error, size_t maxlen);

public: // IMetamodListener
	void *OnMetamodQuery(const char *iface, int *ret);
	void OnLevelInit(char const *pMapName, char const *pMapEntities, char const *pOldLevel, char const *pLandmarkName, bool loadGame,
					 bool background);
	void OnLevelShutdown();
	void AllPluginsLoaded();
	void OnPluginLoad(PluginId id);
	void OnPluginUnload(PluginId id);

public: // KHook hook handlers
	KHook::Return<void> Hook_GameFrame(IServerGameDLL *, bool simulating, bool bFirstTick, bool bLastTick);
	KHook::Return<void> Hook_OnClientConnected(IServerGameClients *, CPlayerSlot slot, const char *pszName, uint64 xuid, const char *pszNetworkID,
											   const char *pszAddress, bool bFakePlayer);
	KHook::Return<void> Hook_ClientDisconnect(IServerGameClients *, CPlayerSlot slot, ENetworkDisconnectionReason reason, const char *pszName,
											  uint64 xuid, const char *pszNetworkID);
	KHook::Return<void> Hook_ClientPutInServer(IServerGameClients *, CPlayerSlot slot, char const *pszName, ClientPutInServerType_t type,
											   uint64 xuid);
	KHook::Return<void> Hook_DispatchConCommand(ICvar *, ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args);
	KHook::Return<void> Hook_ClientSvcUserMessage(IServerGameClients *, CPlayerSlot slot, int type, uint32 size, const void *buf);
	KHook::Return<void> Hook_CheckTransmit(ISource2GameEntities *, CCheckTransmitInfo **pInfo, int infoCount, CBitVec<16384> &, CBitVec<16384> &,
										   const Entity2Networkable_t **pNetworkables, const uint16 *pEntityIndicies, int nEntities);
	KHook::Return<void> Hook_StartupServer(INetworkServerService *, const GameSessionConfiguration_t &config, ISource2WorldSession *, const char *);

public:
	const char *GetAuthor()
	{
		return PLUGIN_AUTHOR;
	}

	const char *GetName()
	{
		return PLUGIN_DISPLAY_NAME;
	}

	const char *GetDescription()
	{
		return PLUGIN_DESCRIPTION;
	}

	const char *GetURL()
	{
		return PLUGIN_URL;
	}

	const char *GetLicense()
	{
		return PLUGIN_LICENSE;
	}

	const char *GetVersion()
	{
		return PLUGIN_FULL_VERSION;
	}

	const char *GetDate()
	{
		return __DATE__;
	}

	const char *GetLogTag()
	{
		return PLUGIN_LOGTAG;
	}

private:
	KHook::Virtual<IServerGameDLL, void, bool, bool, bool> m_GameFrame;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, const char *, uint64, const char *, const char *, bool> m_OnClientConnected;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, ENetworkDisconnectionReason, const char *, uint64, const char *> m_ClientDisconnect;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, char const *, ClientPutInServerType_t, uint64> m_ClientPutInServer;
	KHook::Virtual<ICvar, void, ConCommandRef, const CCommandContext &, const CCommand &> m_DispatchConCommand;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, int, uint32, const void *> m_ClientSvcUserMessage;
	KHook::Virtual<ISource2GameEntities, void, CCheckTransmitInfo **, int, CBitVec<16384> &, CBitVec<16384> &, const Entity2Networkable_t **,
				   const uint16 *, int>
		m_CheckTransmit;
	KHook::Virtual<INetworkServerService, void, const GameSessionConfiguration_t &, ISource2WorldSession *, const char *> m_StartupServer;
};

extern CS2MenusPlugin g_ThisPlugin;

PLUGIN_GLOBALVARS();

#endif //_INCLUDE_MENU_PLUGIN_H_
