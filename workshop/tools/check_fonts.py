"""Fails when fonts.css, kPanoramaFonts in src/config/config.cpp and the Font comment in configs/core.cfg list different faces.

py check_fonts.py
"""

import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read()


css = read("workshop", "panorama", "styles", "custom_game", "cs2menus", "fonts.css")
plugin = read("src", "config", "config.cpp")
config = read("configs", "core.cfg")

table = re.search(r"kPanoramaFonts\[\] = \{(.*?)\};", plugin, re.S)
comment = re.search(r"// Font face:(.*?)\"Font\"", config, re.S)
if not table or not comment:
    sys.exit("check_fonts.py: kPanoramaFonts or the Font comment not found")

lists = {
    "fonts.css": re.findall(r"^\.font-([a-z0-9-]+)\s*\{", css, re.M),
    "src/config/config.cpp": re.findall(r'"([a-z0-9-]+)"', table.group(1)),
    "configs/core.cfg": re.findall(
        r"[a-z0-9][a-z0-9-]*", comment.group(1).replace("//", " ")
    ),
}
expected = lists["fonts.css"]
bad = [name for name, fonts in lists.items() if fonts != expected]
for name in bad:
    print(f"{name}: {', '.join(lists[name])}\n  fonts.css: {', '.join(expected)}")
sys.exit(1 if bad else 0)
