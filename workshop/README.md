# cs2menus workshop addon

The Panorama layouts cs2menus draws its menus with. Clients need the addon, so the server mounts it.

Unlike the rest of this repository, everything in this folder is licensed under the GNU AGPL v3, see [LICENSE](LICENSE.txt).

## Building and publishing

1. Install the CS2 Workshop Tools and create an addon, e.g. `cs2menus`.
2. Copy `panorama/` into the addon without comments and blank lines:
   `python tools/minify.py <cs2>/content/csgo_addons/cs2menus/panorama`
3. Open the addon in the tools so the layouts and styles compile, then publish it to the Workshop.
4. Put the Workshop ID in `cfg/cs2menus/core.cfg` under `Panorama` > `WorkshopId`.
   With [MultiAddonManager](https://github.com/Source2ZE/MultiAddonManager) loaded, cs2menus mounts it on server start.

## Layouts

| File           | Shows                                           |
| -------------- | ----------------------------------------------- |
| `menu.xml`     | A list, with cells under column headings if any |
| `grid.xml`     | Image tiles                                     |
| `showcase.xml` | Buttons beside an image and an info card        |
| `studio.xml`   | The showcase, docked beside a 3D preview        |
| `columns.xml`  | Everything at a glance                          |
| `notice.xml`   | `ICS2Menus::ShowNotice`'s box, not a menu       |

- Without `menu.vxml_c` mounted, menus are refused and the player gets the addon's link.
- A menu whose layout isn't mounted falls back to the list.

Changing the layouts or styles: see [DEVELOPING.md](DEVELOPING.md).

## Credits

Derived from cs2kz's menu layout ([cs2kz-metamod](https://github.com/KZGlobalTeam/cs2kz-metamod) `workshop/panorama`, by zer0.k).
