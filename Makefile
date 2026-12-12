ARTIFACT := cs2menus
# Local builds include the test consumer, which is never packaged.
export CS2MENUS_BUILD_EXAMPLES := 1

include mm-utils/build/plugin.mk

# A fresh clone has no mm-utils yet: fetch it, and make rereads this file with plugin.mk in it.
mm-utils/build/plugin.mk:
	$(if $(wildcard mm-utils/.git),,git submodule update --init --depth 1 mm-utils)
