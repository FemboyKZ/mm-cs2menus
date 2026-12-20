# API

Acquire the interface via Metamod's factory:

```cpp
#include "ics2menus.h"

ICS2Menus *g_pMenus = nullptr;

void AcquireMenus() {
    g_pMenus = (ICS2Menus *)g_SMAPI->MetaFactory(CS2MENUS_INTERFACE, nullptr, nullptr);
}
```

Re-resolve it from `IMetamodListener::OnPluginLoad` / `OnPluginUnload` so you never hold a dangling pointer.

## Example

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
Its `Shutdown()`, called from your `Unload`, ends the displays your menus are on screen in while their callbacks can still run.
Without it, and for a menu of yours left in another plugin's history, cs2menus drops them after the unload and logs a warning.

Past plain lists it has value items (toggles, steppers, choices), sections, tones, a history with a back arrow,
columns of cells, the grid, showcase, studio and columns layouts with tile badges, tabs, chips, an info card,
typed input, a message line, a confirm dialog and notices.
