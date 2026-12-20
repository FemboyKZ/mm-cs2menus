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

## For developers

- [API](API.md)
- [BUILDING](BUILDING.md)

## Credits

- [zer0.k's MetaMod Sample plugin fork](https://github.com/zer0k-z/mm_misc_plugins)
- [cs2kz-metamod](https://github.com/KZGlobalTeam/cs2kz-metamod) - gamedata signatures, button-state schema, the menu layout the workshop addon is based on

## Contributing

Feel free to create PRs or issues regarding anything, but keep in mind that this is very much just for fkz and I won't spend time adding features I won't use.
