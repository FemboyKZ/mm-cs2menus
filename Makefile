ARTIFACT := cs2menus

include mm-utils/build/plugin.mk

# A fresh clone has no mm-utils yet: fetch it, and make rereads this file with plugin.mk in it.
mm-utils/build/plugin.mk:
	$(if $(wildcard mm-utils/.git),,git submodule update --init --depth 1 mm-utils)
