# SeedSwap

Play your Switch 1 games on a Switch 2. SeedSwap runs them in place of Seedsow Lullaby or another
game you have installed, or puts them on the HOME menu with their own icon.

Needs firmware 23.0.1 and kaiHEN 20261201.1.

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

All you need is **`seedswap.nro`** from the [latest release](../../releases/latest). The release also has
`seedswap-prepare.exe`, to prepare games on a PC (see below).

1. Start kaiHEN 20261201.1 the way you already do: with rushinz's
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
- Builds mods into a game (romfs, exefs and patch folders, as for Atmosphère).
- Prepares games on a Windows PC first (`seedswap-prepare.exe`), so the card never holds a dump and its converted copy together.

## Prepare games on a PC

Converting on the console needs room for the dump and the converted copy at the same time. A 100 GB game
doesn't fit that way on a 200 GB card. **`seedswap-prepare.exe`** does the conversion on a Windows PC instead:
one program, nothing to install.

1. Open it and choose the game (`.nsp`, `.nsz`, `.xci`, `.xcz` or `.nup`; drag and drop works). The update next to
   it, and your `prod.keys`, are found for you.
2. Choose the output folder: your SD card, or any folder to copy over later.
3. Press **Prepare game**. Only the converted game and a few MB go onto the card.
4. Start SeedSwap on the console. It finds the prepared game and asks **Add ... to HOME?**: press A.

Your keys are copied to a temporary folder while it works and deleted afterwards. They never leave the PC.
`seedswap/pc/README.md` has the command line, and how to build the exe.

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
- **GPL-2.0:** `seedswap/source/vendor/zstd-zbic/`, Zstandard with Atmosphère's changes (its `NOTICE`).
- **Ubuntu font licence:** `seedswap/source/font_data.c` and `seedswap/assets/fonts/`
  (`licenses/UBUNTU-FONT-LICENCE.txt`).
- **Built into the NRO from the toolchain:** json-c, MIT (`licenses/JSON-C-LICENCE.txt`), and zlib
  (`licenses/ZLIB-LICENCE.txt`).

## Credits

| Who | Project |
|---|---|
| ouncebrew | kaiHEN, libounce, ounce-devkit |
| Atmosphère-NX | Zstandard with ZBIC |
| Olmectron | nx2-flow's service stand-in (`seedswap/standin/`) |
