"""Fails when the cm-col colors in menu.css and kPalette in src/render/panorama_hud.cpp differ.

py check_palette.py
"""

import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read()


css = read("workshop", "panorama", "styles", "custom_game", "cs2menus", "menu.css")
plugin = read("src", "render", "panorama_hud.cpp")

styles = {
    name: color.lower()
    for name, color in re.findall(
        r"^\.(cm-col\d+)\s*\{\s*color:\s*#([0-9a-fA-F]{6});", css, re.M
    )
}
palette = {
    name: "".join(re.findall(r"0x([0-9a-fA-F]{2})", color)).lower()
    for name, color in re.findall(r'\{"(cm-col\d+)",([^}]*)\}', plugin)
}
if not styles or not palette:
    sys.exit("check_palette.py: the cm-col rules or kPalette not found")

bad = [name for name in {**styles, **palette} if styles.get(name) != palette.get(name)]
for name in bad:
    print(f"{name}: menu.css {styles.get(name)}, kPalette {palette.get(name)}")
sys.exit(1 if bad else 0)
