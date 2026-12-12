# CS2Menus Commands

cs2menus is a menu-rendering library. Its own commands are one for players and three for server operators.
The server console always has full access.

## Permissions

**Permission check order:**

1. Group overrides (`admin_groups.cfg`).
2. Global overrides (`cfg/cs2admin/admin_overrides.cfg`).
3. Default flag (below).

**If mm-cs2admin is not loaded:**

- open commands stay open.
- any command with a non-open default flag falls back to server console only.

## Commands

| Console                  | Default flag | Description                                                |
| ------------------------ | ------------ | ---------------------------------------------------------- |
| `mm_menus_reload`        | `z` root     | Reload core.cfg                                            |
| `mm_menus_version`       | `z` root     | Print plugin and interface versions                        |
| `mm_menus_panorama_diag` | `z` root     | Print panorama signatures, addon mount, clicks and windows |
| `mm_menu_close`          | open         | Go back in the open menu, or close it                      |

`mm_menu_close` denies **silently**, so gating it can't spam chat on every keypress.

> [!WARNING]
> Gating `menu_close` takes the key away from players for _any_ menu shown by consumer plugins,
> so leave it open unless you really intend that. The window's own buttons stay.

## admin_overrides.cfg examples

```json
"Overrides"
{
    "menus_reload"          "i"  // let config-flag admins reload instead of root only
}
```

## Flag reference

- `a` reservation
- `b` generic
- `c` kick
- `d` ban
- `e` unban
- `f` slay
- `g` changemap
- `h` convars
- `i` config
- `j` chat
- `k` vote
- `l` password
- `m` rcon
- `n` cheats
- `o`-`t` custom 1–6
- `z` root (all access)
