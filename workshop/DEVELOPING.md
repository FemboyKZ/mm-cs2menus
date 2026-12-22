# Developing the workshop layouts

The plugin spawns one `custom_hud_layout` per player and layout, pointing at `panorama/layout/custom_game/cs2menus/<layout>.vxml_c`.
`src/render/panorama_hud.cpp` writes the panel ids, dialog variables and classes the layouts declare: keep both sides in step.

## Generated files

Edit the generator, not its output. Rerun the style generators and republish after a game update adds items.

| Script                     | Writes                                       | Classes                                                                            |
| -------------------------- | -------------------------------------------- | ---------------------------------------------------------------------------------- |
| `tools/gen_layouts.py`     | Every layout but `notice.xml` (hand-written) | Prints each layout's id count                                                      |
| `tools/gen_econ_images.py` | `econ.css`                                   | `img-<name>`: equipment (`ak47`), skins (`<item>_<paint kit>`), agents, base items |
|                            | `econ_wear.css`                              | Worn renders (`_medium`, `_heavy`)                                                 |
|                            | `econ_stickers.css`                          | `sticker__<sticker_material, / as __>`                                             |
|                            | The game's SVG icons, scaled up              | The game draws an SVG at its own size                                              |
| `tools/gen_tints.py`       | `tints.css`                                  | Graffiti tints: `img-tint_<id>`, `tint-<id>`                                       |

`tools/check_fonts.py` fails when `fonts.css`, `kPanoramaFonts` in `src/config/config.cpp` and the `Font` comment in `configs/core.cfg` list different faces, `tools/check_palette.py` when `menu.css` and `kPalette` have different colors. CI runs both with the layout check.

## Keep in step

| When you change                 | Also change                                                                                                    |
| ------------------------------- | -------------------------------------------------------------------------------------------------------------- |
| A layout's slot counts          | The `k...` constant in `src/render/panorama_hud.h`, then rerun `gen_layouts.py`, which reads them              |
| Tab row styles                  | `kTabRow` and the pixel constants beside it in `src/render/panorama_hud.cpp`: the server can't measure text    |
| Button heights in `buttons.css` | `kButtonLine` and the heights beside it in `src/render/panorama_hud.h`, which page the showcase and the studio |
| `cm-col<N>` in `menu.css`       | `kPalette` (`check_palette.py`) and `ToneColorClass` in `src/render/panorama_hud.cpp`                          |
| The classes in `fonts.css`      | `kPanoramaFonts` in `src/config/config.cpp` and the `Font` comment in `configs/core.cfg` (`check_fonts.py`)    |

## Rules

- **Prefix every id and dialog variable** with its layout's: `cm_` list, `cg_` grid, `cx_` showcase, `cs_` studio, `cl_` columns, `cn_` notice.
  The client matches them by name across all custom HUD layouts, so an unprefixed `item0` collides with cs2kz's menu.
  After the prefix the layouts share names, so one writer serves them all.
- **Only `Panel`, `Label` and `Button`.** A custom HUD layout rejects anything else, and a `Label` rejects `html`. Text is plain; colors and states are classes.
- **At most 1024 ids and dialog variables per layout.** `studio.xml` uses the most, 587.

## Game quirks the styles work around

- **Leave a pixel spare.** A wrapping flow filled to the pixel wraps early; a scrolling panel filled to the pixel shows a scroll bar with nothing to scroll.
- **No borders inside scrolling panels.** The game clips a child's fill at the panel's edge but draws its border on past it.
