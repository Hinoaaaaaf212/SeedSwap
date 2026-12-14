# Preparing games on a PC

Converting a game on the console needs room on the SD card for the dump and the converted copy at the same time.
`prepare.sh` does the work on a PC instead. Only the converted game and a few MB go onto the card. SeedSwap then
offers to put the game on HOME the next time it starts.

## On Windows: seedswap-prepare.exe

One exe, nothing to install, no WSL. Open it, then:

1. **Game**: drop in (or browse to) the `.nsp`, `.nsz`, `.xci`, `.xcz` or `.nup`. The update is found next to it when
   its file name has the `[...800]` title id. Choose it yourself otherwise (not needed for a `.nup`, which holds it).
2. **Keys folder**: the folder with `prod.keys` (and `title.keys`). Found near the game if it can; remembered after.
3. **Output folder**: your SD card, or any folder to copy over later. A plugged-in SD card is suggested.
4. **Prepare game**. Your keys are copied to a temporary folder inside the output folder while it works, and that
   folder is deleted at the end (and if you cancel).

The same exe is the command-line tool. Run it with arguments (use `start /wait` from cmd so it waits):

    seedswap-prepare.exe prepare --out <folder> --keys <folder> <base> [<update>]

Build it (WSL Ubuntu with `mingw-w64 cmake curl python3-venv`): `bash seedswap/pc/win/build_win.sh`. It fetches and
builds zlib, zstd and json-c itself, and produces `~/seedswap-win-build/seedswap-prepare.exe`.

## On Linux/WSL: prepare.sh

    sudo apt install build-essential libzstd-dev zlib1g-dev libjson-c-dev libssl-dev

The console needs the SeedSwap build from this folder's source (`make` in `seedswap/`). The official one doesn't
know prepared games.

## Each game

From Windows (PowerShell), in the folder that holds the dumps and keys:

    wsl -- bash "SeedSwap/seedswap/pc/prepare.sh" ToSD Keys "base.nsp" "update.nsp"

- `Keys` holds `prod.keys`, and optionally `title.keys`. Copy `cmptldr.nso` from `SD:/switch/seedswap/system/` into
  it too, so that Nintendo's per-game patches are applied on the PC. Without it SeedSwap offers them on the console.
- The update is optional. `.nsp`, `.nsz`, `.xci`, `.xcz` and `.nup` work (a `.nup` takes no update; untested so far).
- Several games can go into the same `ToSD` folder.

Then copy `ToSD/switch` onto the SD card's root, merging folders, and open SeedSwap. For each prepared game it asks
**Add … to HOME?**:

- **X (SD card)**: the game runs from the library on the card, with a small part in system memory.
- **A (system memory)**: the whole game goes into system memory (the library copy stays on the card; delete it in
  Library if you don't need it).
- **B**: not now. It's offered again next time.

Once a game is on HOME, its `prepared/<id>` folder is deleted.

## What's in `prepared/<id>/`

`base.slim` and `update.slim` are the dumps without the program's RomFS (`source/slim.h`): only what Add to HOME
reads when the game's files come from the library. `prepared.ini` names them.

## Testing

`seedswap-pc <staging> home stub|library <base> [<update>]` runs Add to HOME against the PC preview's stand-in for
the console (`SEEDSWAP_HOME`, `SEEDSWAP_KLFS=3`, `SEEDSWAP_SIG=hen`). The slim packages gave byte-identical installs
to the full dumps for Sonic Mania with its update, in both modes. `WITH_UI=1 build.sh` also builds `seedswap-ui`, the
whole app on the preview platform, driven by `SEEDSWAP_SCRIPT`.
