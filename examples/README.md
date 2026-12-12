# CS2Menus test consumer

A minimal consumer plugin, to validate the cs2menus interface end to end.
Its demo menu has every item kind and tone, a way into every layout, the messages and the input field, and it exercises the `SetExternalBusy` coordination hook.

It requires the cs2menus Metamod plugin installed and loaded on the server.

| Folder    | Host          | Trigger                                               |
| --------- | ------------- | ----------------------------------------------------- |
| `metamod` | Metamod (C++) | chat `!cs2menu`, `!cs2cancel`, `!cs2busy`, `!cs2free` |

## metamod (native)

Uses `ICS2Menus` through mm-utils' `CS2MenusClient`.
Built as an opt-in extra target that reuses the cs2menus SDK setup. `make build` turns it on.

bash:

```bash
cd build
CS2MENUS_BUILD_EXAMPLES=1 python3 ../configure.py --enable-optimize
ambuild
```

PowerShell:

```pwsh
cd build
$env:CS2MENUS_BUILD_EXAMPLES = "1"
python ../configure.py --enable-optimize
ambuild
```

The binary lands in the build tree as `cs2menus_consumer.*`.
Drop it next to a normal Metamod plugin and add a `.vdf` pointing at it.
Type `!cs2menu` in chat.
