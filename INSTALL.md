# Installing SeedSwap

> [!WARNING]
> **SeedSwap can brick your console.** It's rare, but it can happen. It runs under kaiHEN, with full
> access to the system, and changes saves and files on the SD card. Use it at your own risk.

> [!CAUTION]
> **Nintendo can ban your console.** Putting games on the HOME menu installs games Nintendo didn't sign
> and patches the system so they start. That is the kind of thing Nintendo bans consoles for. Keep the
> console offline, and use it at your own risk!!

## You need

- A Switch 2 on **firmware 23.0.1** that runs
  **[kaiHEN 1.0.0](https://github.com/ouncebrew/kaihen/releases/tag/1.0.0)** or newer. 20261201.1, the release
  before it, still works too. Start it with one of these, following its own steps (update the one you use
  first: older ones may not start kaiHEN 1.0.0):
  - rushinz's [seedsow-semi-untethered](https://gitlab.com/rushinz/seedsow-semi-untethered), with
    Seedsow Lullaby.
  - kurumuz's [ns2jb](https://gitlab.com/kurumuz/ns2jb), with SmileBASIC 4 and a computer:
    `node hen.cjs --dir <the unzipped kaiHEN 1.0.0 or newer>`.
  - A CivSwitch-based tool, or any other way.
- **`seedswap.nro`** from the [latest release](../../releases/latest). That's all SeedSwap needs.

> **Use only your own games and keys:** dumps of games you own, and the `prod.keys` from your own
> console.

## 1. Install

1. Copy `seedswap.nro` to `SD:/switch/seedswap.nro`.
2. Start kaiHEN. Close the game you started it from, then hold **R** while you start any other game:
   the Homebrew Menu opens. If the game starts as usual the first time, close it and do it again.
3. Open **SeedSwap**. Go to **Saves**, press **Y**, and pick the user you play on (the play user).
   SeedSwap doesn't offer a user whose Seedsow or SmileBASIC 4 save runs the exploit.

Start kaiHEN every time you turn the console on.

## 2. Add games

1. Copy your `prod.keys` to `SD:/switch/prod.keys`.
2. Copy your dumps to `SD:/switch/seedswap/nsp/`, with their updates and DLC. SeedSwap reads `.nsp`,
   `.nsz`, `.xci`, `.xcz`, `.nup` and `.nsd`. On a FAT32 card, a dump over 4 GB can be a split folder
   (`game.nsp/00`, `01`, ...). You can also add extra dump folders (for example `dump_dirs=/games` or a
   comma-separated list) in `SD:/config/seedswap/config.ini`.
3. In SeedSwap, open **Convert**, pick the game and press **A**. Its update goes in too.
    - If the dump holds several games, SeedSwap asks which one to add. You can also add all of them.
   - To add a DLC, pick it and press **A**. A game can have up to 100. Press A again to remove one.
   - To add all of a game's DLC at once, pick one of its DLC, press **A**, then **X**. Afterwards
     SeedSwap offers to delete the DLC dumps. Keep them if you'll update the game here later.
   - DLC in a `.nup` or `.nsd` with its game goes into the library with it.
4. In **Library**, press **-** and pick a host: Seedsow, or any installed game (pick it under the
   hosts to add it). If the play user has no save in that game yet, start it from HOME once first. To
   remove a host you no longer use, pick it there and press **X**. SeedSwap removes a host by itself
   when its game is no longer on the console and no game is in it. **Best fit** marks the hosts whose
   permissions suit the game you have selected in **Library** best.
5. Pick a game and press **A**. Then start the host from HOME, on the play user.

Each game keeps its own save. A game in a host uses that host's save, so start the host only on the
play user. On the user whose Seedsow save runs the exploit, the game would use that save.

To delete a game from the library, pick it in **Library** and press **Y**.

## 3. Put a game on the HOME menu

This installs a game with its own HOME icon, so you start it from HOME instead of through a host. Read
the ban warning at the top first.

1. Copy the game's dump to `SD:/switch/seedswap/nsp/`, with its update if you have one, and your
   `prod.keys` to `SD:/switch/prod.keys`.
2. In SeedSwap, open **HOME**, pick **Add a game to HOME** and choose the dump. Choose its icon: the
   dump's own, one downloaded from Nintendo's store, or a picture from `SD:/switch/seedswap/icons/`. For a
   .nup you can also type a name, used in every language, or download one, used where the dump has none. The
   game keeps the dump's languages; if the dump has no list, the download gets it from the store. Then press
   **X** for the SD card or **A** for system memory:
   - **SD card**: with a microSD Express card the whole game goes on the card. With any other card, and
     for a .nup on any card, the game runs from its copy in the library on the card, and only a small part
     is installed. A very big game run that way loads slowly: use **A** for it, or **Move to system
     memory** on the HOME page later.
   - **System memory**: the whole game goes there.
3. The first time, SeedSwap puts its kaiHEN plugin on the SD card and starts it. If it asks you to restart,
   do that, start kaiHEN, open SeedSwap and do step 2 again.
4. Start the game from HOME.

- If a dump holds several games, SeedSwap asks which one to add, or all of them. Each gets its own HOME entry.
- A Switch 2 game needs the signature of a Switch 2 game installed on the console. SeedSwap finds one by itself, so
  you don't have to pick a host. If that game is on a game card, put the card in. If it's archived, download it
  again. A game with its Switch 2 Edition installed works too. If SeedSwap can't read the Edition, hold R while you
  start it, open SeedSwap from there once and try again.
- A dump with its own signature (some `.nsd` and `.nup` files) needs no host. Once it's on HOME, SeedSwap keeps
  its signature and can use it for your other games of the same console.
- To choose the signature yourself, open **Hosts** (**-** in **Library**), press **Y** and press **A** on one. It
  takes the place of the one you picked before for that console. Press **A** on it again to let SeedSwap choose. If
  the one you picked can't sign a game, SeedSwap uses another. **Under its ID** means other games have to run
  under that game's ID. The ones marked **Recommended** allow most games as they are.
- A signature only allows some game IDs. If none you have allows the game's ID, SeedSwap makes the game run under a
  free ID the signature does allow. HOME still shows it as itself, but it starts with a new save, mods for it don't
  load, and it can't run from the library: it has to go whole in system memory or on a microSD Express card.
- It starts only while kaiHEN runs. If it doesn't start after a restart, open SeedSwap once, then start
  the game.
- It works next to [sw2-home-tiles](https://github.com/ItsNerisma/sw2-home-tiles). Restart the console after you add
  or update either one.
- It has its own save, separate from the copy in SeedSwap's library.
- To add DLC, put the DLC dumps in `SD:/switch/seedswap/nsp/`, pick the game in **HOME** and choose
  **Add DLC**.
- To change its icon, pick it in **HOME** and choose **Change the icon**.
- To take it off HOME, pick it in **HOME**, choose **Remove from HOME**. Its save is kept.
- If HOME keeps asking to update it, choose **Hide the update notice**. **Y** on the HOME page undoes
  that.
- Games you put on HOME with SeedSwap 1.1.0 or older: take them off HOME and add them again.

### Over USB

A game can go on HOME straight from a computer.

1. Connect the console to the computer with a USB cable, open SeedSwap's **USB** page and press **A**.
2. On the computer, copy the game into **Add Home (SD)** or **Add Home (Internal)** (system memory):
   a `.nup`, `.nsd`, `.nsp`, `.nsz`, `.xci` or `.xcz`. Copy its update and DLC with it. If it holds
   several games, SeedSwap asks which one to add, and deletes the file only once they're all on HOME.
3. Wait for the page to say the game is on HOME, then start it from HOME.

A `.nup` goes on HOME as it arrives. The other dumps are copied to the SD card first, then go on HOME
the same way as from the Convert page, with your prod.keys. DLC in the same file as its game goes on
HOME too. The copies on the SD card are deleted once the game and that DLC are on HOME, and kept if
something goes wrong.

A `.nup` needs an installed game that can sign it. SeedSwap checks that first and stops before the game is copied
if there is none. A `.nup` with its own signature needs none, but has to be added from the SD card
then.

With an SD card that isn't microSD Express, **Add Home (SD)** shows as **Add Home (SD, slower)**: the
game is copied to the card, goes into the library and runs from there, with a small part in system
memory. This takes longer.

A `.nup` game without DLC sent to system memory or an Express card leaves no copy in the library. To
keep one, make an empty file `SD:/config/seedswap/keep-nup-library` first.

## 4. Mods

1. Put each mod in `SD:/switch/seedswap/mods/<title id>/<mod name>/`, laid out as for Atmosphère:
   `romfs/`, `exefs/` and `exefs_patches/`.
2. In SeedSwap, open **Mods**. Press **A** to turn a mod on or off, then **X** to build them into the
   game.

## Where SeedSwap keeps its files

| Folder | What |
|---|---|
| `SD:/switch/seedswap/` | your dumps (`nsp/`), games, saves, backups, mods and HOME icons (`icons/`) |
| `SD:/config/seedswap/` | `config.ini` and `log.txt` |

A card that has an `SD:/seedswap/` folder from an older SeedSwap keeps everything there. Use
`SD:/seedswap/nsp/` and `SD:/seedswap/mods/` in the steps above.

## Updating

- **New SeedSwap:** copy the new `seedswap.nro` to `SD:/switch/seedswap.nro`. Or open **Log** in SeedSwap
  and press **X**. That needs internet on the console, so use a PC if you keep it offline. The old version
  stays next to it as `seedswap.nro.bak`.
- **From 1.1.0 or older:** SeedSwap no longer has a Seedsow save, loader or SmileBASIC command of its
  own. Start kaiHEN 1.0.0 or newer with rushinz's seedsow-semi-untethered (update your Seedsow save with its
  uploader, as its README says) or with ns2jb. On its first start, SeedSwap deletes its old loader's
  files and shows what it deleted. Your games, saves and hosts stay.

Don't install system updates: kaiHEN needs firmware 23.0.1.

## Problems

| Problem | Fix |
|---|---|
| The Homebrew Menu doesn't open | kaiHEN isn't running. Start it first, then hold **R** while you start a game. |
| "kaiHEN's LayeredFS isn't on" | Use kaiHEN 1.0.0 or newer. `SD:/kaihen/layeredfs/status.txt` says why it's off. |
| A game finds no save | Start the host on the play user. |
| A game on HOME doesn't start | Open SeedSwap once, then start it again. Added with SeedSwap 1.1.0 or older? Add it again. |
| Black screen and the console stops after you put a game on HOME with SeedSwap 1.3.0 | On a PC, delete `SD:/kaihen/plugins/seedswap-sig.nso` and copy SeedSwap 1.3.1 to the SD card. |
| "Games on HOME need kaiHEN 1.0.0 or newer" | Update kaiHEN to 1.0.0 or newer, then restart. |
| A dump doesn't convert | SeedSwap says why. The **Log** page has details. |
| The Library shows "Unrecognised game" | Pick it and press **A**. Choose the game it is, or add it as a new game. |
