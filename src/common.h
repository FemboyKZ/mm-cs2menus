#ifndef _INCLUDE_MENU_COMMON_H_
#define _INCLUDE_MENU_COMMON_H_

#include "sdk/plugin_globals.h"

#include <ISmmPlugin.h>

// Schema + entity system.
// g_pSchemaSystem and g_pGameResourceServiceServer come from the SDK's interfaces.lib.
class CGameEntitySystem;
extern CGameEntitySystem *g_pEntitySystem;

// From load, so the float keeps its precision. Not a local static: the Linux build has -fno-threadsafe-statics.
inline const double g_menuClockStart = Plat_FloatTime();

// Clock for every menu time value, callable from any thread.
// Not globals->curtime, which restarts each map, so a menu open across a map change would wait on the old map's times.
inline float MenuNow()
{
	return static_cast<float>(Plat_FloatTime() - g_menuClockStart);
}

#endif // _INCLUDE_MENU_COMMON_H_
