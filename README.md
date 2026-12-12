# CS2 Menu API

![Downloads](https://img.shields.io/github/downloads/FemboyKZ/mm-cs2menus/total?style=flat-square) ![Last commit](https://img.shields.io/github/last-commit/FemboyKZ/mm-cs2menus?style=flat-square) ![Open issues](https://img.shields.io/github/issues/FemboyKZ/mm-cs2menus?style=flat-square) ![Closed issues](https://img.shields.io/github/issues-closed/FemboyKZ/mm-cs2menus?style=flat-square) ![Size](https://img.shields.io/github/repo-size/FemboyKZ/mm-cs2menus?style=flat-square) ![GitHub Workflow Status](https://img.shields.io/github/actions/workflow/status/FemboyKZ/mm-cs2menus/build.yml?style=flat-square)

A Metamod:Source plugin that provides a shared **menu API** for CS2.

Menus are Panorama windows from its [workshop addon](./workshop/README.md), clicked with the mouse.
It owns rendering, clicks and pagination so other Metamod plugins can create interactive menus without each one reimplementing them.

For commands see: [COMMANDS.md](./COMMANDS.md).

## Plugins that support this library

- [CS2RockTheVote](https://github.com/FemboyKZ/mm-cs2rockthevote)
- [CS2Admin](https://github.com/FemboyKZ/mm-cs2admin)
- [CS2Dressup](https://github.com/jvnipers/cs2dressup)

## Usage

### Dependencies

- CS2 Server
- [Metamod:Source 2.0](https://www.metamodsource.net/downloads.php?branch=dev)
- [MultiAddonManager](https://github.com/Source2ZE/MultiAddonManager) - Mounts the workshop addon, unless the server mounts it some other way.
- (Optional) [MM-CS2Admin](https://github.com/FemboyKZ/mm-cs2admin) - For command overrides (gate commands to admins only).

### Installation

1. Download the [latest release](https://github.com/FemboyKZ/mm-cs2menus/releases/latest).
2. Extract the downloaded `.zip` file into your server's root folder (`~/game/csgo/`).

> [!note]
> On its own, this plugin does nothing visible, it's a library other plugins use.

### Configuration

[`cfg/cs2menus/core.cfg`](configs/core.cfg), reloaded automatically on every map change. Every key is explained in the file.

| Section    | What it sets                                                                                          |
| ---------- | ----------------------------------------------------------------------------------------------------- |
| `General`  | Default language of the built-in labels, logging                                                      |
| `Panorama` | The workshop addon's ID and whether MultiAddonManager mounts it, the window's font, colors and sounds |

Menus need the [workshop addon](./workshop/README.md) on the clients, so the server has to mount it:
with MultiAddonManager loaded and `MountAddon` on, cs2menus does that itself.
Without it menus are refused, and a player who opens one is given the addon's link.

## API

Acquire the interface via Metamod's factory:

```cpp
#include "ics2menus.h"

ICS2Menus *g_pMenus = nullptr;

void AcquireMenus() {
    g_pMenus = (ICS2Menus *)g_SMAPI->MetaFactory(CS2MENUS_INTERFACE, nullptr, nullptr);
}
```

Re-resolve it from `IMetamodListener::OnPluginLoad` / `OnPluginUnload` so you never hold a dangling pointer.

### Example

```cpp
MenuSpec spec;
spec.title = "Pick a map";
for (const char *map : {"de_dust2", "de_mirage"})
{
    MenuItem item;
    item.id = map;   // handed back to the callbacks
    item.text = map;
    spec.items.push_back(item);
}
MenuItem soon;
soon.text = "Coming soon";
soon.disabled = true;
spec.items.push_back(soon);

spec.onSelect = [](MenuHandle menu, int slot, int item, const std::string &id) {
    // ... act on the selection, e.g. change to `id`
};
spec.duration = 20.0f; // seconds, 0 for none

// cs2menus keeps the menu until its display ends: no destroying it yourself.
MenuHandle m = g_pMenus->Show(slot, spec);
// Later, the same menu changed in place: g_pMenus->Update(m, spec);
```

The full surface is documented in [`ics2menus.h`](https://github.com/FemboyKZ/mm-utils/blob/master/interfaces/cs2menus/ics2menus.h),
which lives in [mm-utils](https://github.com/FemboyKZ/mm-utils) with a `menus_client.h` helper that does the acquiring above.
Its `Shutdown()`, called from your `Unload`, ends your menus while their callbacks can still run.
Without it cs2menus drops them after the unload and logs a warning.

Past plain lists it has value items (toggles, steppers, choices), sections, tones, a history with a back arrow,
columns of cells, the grid, showcase, studio and columns layouts with tile badges, tabs, chips, an info card,
typed input, a message line, a confirm dialog and notices.

## Build

See [BUILDING](BUILDING.md)

## Credits

- [zer0.k's MetaMod Sample plugin fork](https://github.com/zer0k-z/mm_misc_plugins)
- [cs2kz-metamod](https://github.com/KZGlobalTeam/cs2kz-metamod) - gamedata signatures, button-state schema, the menu layout the workshop addon is based on

## Contributing

Feel free to create PRs or issues regarding anything, but keep in mind that this is very much just for fkz and I won't spend time adding features I won't use.
