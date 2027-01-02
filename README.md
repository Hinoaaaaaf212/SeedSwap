# SeedSwap

Play Switch 1 and Switch 2 games on a Switch 2. SeedSwap runs them in place of Seedsow Lullaby or
another game you have installed, or puts them on the HOME menu with their own icon.

Needs firmware 23.0.1 and kaiHEN 1.0.0 or newer. kaiHEN 20261201.1, the release before it, still works too.

> [!WARNING]
> **SeedSwap can brick your console.** It's rare, but it can happen. It runs under kaiHEN, with full
> access to the system, and changes saves and files on the SD card. Use it at your own risk.

> [!CAUTION]
> **Nintendo can ban your console.** Putting games on the HOME menu installs games Nintendo didn't sign
> and patches the system so they start. That is the kind of thing Nintendo bans consoles for. Keep the
> console offline, and use it at your own risk!!

| | |
|---|---|
| ![SeedSwap's Library](images/library.png) | ![Converting a dump on the console](images/convert.png) |
| ![Choosing the HOME icon for a game](images/home.png) | ![Picking a host](images/hosts.png) |
| ![Saves and backups](images/saves.png) | ![Mods](images/mods.png) |

*Screenshots from the PC preview. The users are made up.*

## Get started

All you need is **`seedswap.nro`** from the [latest release](../../releases/latest).

1. Start kaiHEN 1.0.0 or newer the way you already do: with rushinz's
   [seedsow-semi-untethered](https://gitlab.com/rushinz/seedsow-semi-untethered) (Seedsow Lullaby),
   kurumuz's [ns2jb](https://gitlab.com/kurumuz/ns2jb) (SmileBASIC 4) or a CivSwitch-based tool.
2. Copy `seedswap.nro` to `SD:/switch/seedswap.nro`.
3. Hold **R** while you start a game, and open SeedSwap in the Homebrew Menu.

**[INSTALL.md](INSTALL.md)** has the details.

> **Use only your own games and keys.** This repository has neither. Don't download them.

## What it does

- Converts your game dumps on the console, with their updates and DLC.
- Switches between games. Each game keeps its own save.
- Runs your games in place of Seedsow or any game you have installed (the host).
- Puts a game on the HOME menu with its own icon, on the SD card or in system memory, with its DLC.
- Takes [`.nsd`](https://github.com/Ben216k/NSD) dumps too. DLC in an `.nsd` only works for games on HOME, not in the library.
- Puts a game on HOME straight from a computer over USB (`.nup`, `.nsd`, `.nsp`, `.nsz`, `.xci`, `.xcz`).
- Builds mods into a game (romfs, exefs and patch folders, as for Atmosphère).
- Updates itself when you ask it to.

## Build it yourself

GitHub Actions builds `seedswap.nro` on every push and checks it against `SHA256SUMS.txt`. To build it
yourself, see `seedswap/README.md`.

## What's in this repository

| Path | What |
|---|---|
| `seedswap/` | SeedSwap's source, `plugin/`, its kaiHEN plugin for games on the HOME menu, and `standin/`, the module that answers services a game's host doesn't allow |
| `images/` | the screenshots above |

## Licences

- **GPL-2.0 (`LICENSE`)** for everything here except the parts below.
- **MIT or public domain:** `seedswap/source/vendor/stb_image.h`, `seedswap/source/vendor/stb_image_write.h`.
- **MIT:** `seedswap/source/vendor/nsd/`, the library of [NSD](https://github.com/Ben216k/NSD) (its `LICENSE`).
- **GPL-2.0:** `seedswap/source/vendor/zstd-zbic/`, Zstandard with Atmosphère's changes (its `NOTICE`), and
  `seedswap/source/vendor/libhaze/`, the MTP responder library derived from Atmosphère's haze.
- **Ubuntu font licence:** `seedswap/source/font_data.c` and `seedswap/assets/fonts/`
  (`licenses/UBUNTU-FONT-LICENCE.txt`).
- **Built into the NRO from the toolchain:** json-c, MIT (`licenses/JSON-C-LICENCE.txt`), and zlib
  (`licenses/ZLIB-LICENCE.txt`).

## Credits

| Who | Project |
|---|---|
| ouncebrew | kaiHEN, libounce, ounce-devkit |
| Atmosphère-NX | Zstandard with ZBIC, haze/libhaze |
| Olmectron | nx2-flow's service stand-in (`seedswap/standin/`) |
