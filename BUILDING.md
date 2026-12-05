# Building CS2 Menu API

## Requirements

- git and make (on Windows, run make from Git Bash, or `.\make` from cmd or PowerShell, which runs it with Git Bash's sh)
- Docker, or Python 3 with [AMBuild](https://github.com/alliedmodders/ambuild) 2.2+ and:
  - **Windows**: Visual Studio Build Tools with the C++ tools
  - **Linux**: clang

## Make

```bash
git clone https://github.com/FemboyKZ/mm-cs2menus
cd mm-cs2menus
make
```

`make` runs `setup`, `build` and `release`; the targets are in `mm-utils/build/plugin.mk`, which `make` fetches first on a fresh clone:

| Target         | Does                                                                                                               |
| -------------- | ------------------------------------------------------------------------------------------------------------------ |
| `make setup`   | The submodules, shallow and sparse at their pinned commits, and Metamod:Source's `hl2sdk-manifests` and `khook`    |
| `make build`   | Linux in Docker if it runs, else natively on Linux (`output/` / `build/`); Windows with MSVC on Windows (`build/`) |
| `make release` | `dist/cs2menus-<version>-{linux,windows}.zip` from the builds that exist, laid out as the release zips             |
| `make format`  | clang-format over `src/` (`CLANG_FORMAT`, else PATH, else Visual Studio's)                                         |

`make setup` leaves a submodule that is already checked out as it is, wherever it points.
It skips the folders the build doesn't read (most of protobuf, s2sdk's tests, Metamod:Source's loader and samples);
`git -C <dir> sparse-checkout disable` gives a sparse checkout its whole tree.

On Windows keep the clone's path short: the generated protobuf object names embed the build folder's path,
and past roughly 70 characters for it MSVC fails with `C1083 Cannot open compiler generated file`.

## Without make

```bash
git clone --recursive https://github.com/FemboyKZ/mm-cs2menus
cd mm-cs2menus

# Docker (Linux):
docker compose run --rm build

# Native:
mkdir -p build && cd build
python3 ../configure.py --enable-optimize
ambuild
```

The package is in `output/package/` (Docker) or `build/package/` (native).
