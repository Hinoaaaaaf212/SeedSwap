// SPDX-License-Identifier: GPL-2.0-only
// A game dump installed as a real console title, with its own HOME menu icon. The dump's NCAs go to
// the SD card (a microSD Express card on Switch 2) or system memory through ncm as they are, except the header of an NCA that has a title key (moved into
// its key area, as a standard-crypto NCA) or the cartridge mark, and control data given another icon (made
// again in clear); content lists go to ncm's database and the record to ns. FS's header signature check has
// to be off: kaiHEN's signature patches (klfs.h, level 3), which SeedSwap turns on when it installs a game.
// Loader gets the original header's signature from code_verification.bin in the game's kaiHEN folder.
// SeedSwap never installs over a title it did not install; its own installs are listed in
// SD:/seedswap/home/<app>.ini, which is what home_remove undoes.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "util.h"

// HOME_DIR (util.h): SS_ROOT/home
#define HOME_OLD_CODEINFO_DIR "/ns2jb-modloader/codeinfo"   // where SeedSwap's old loader read them
#define HOME_MAX_INSTALLS 64
#define HOME_ICON_MAX 0x20000   // the icon space of a Switch 1 game's control data

typedef struct {
    uint64_t app_id;
    uint32_t version;          // the newest installed (the update's when there is one)
    char name[128];
    char display_version[32];   // the game's own version text ("1.4.1"); may be empty
    int contents;              // NCAs installed
    int64_t bytes;
    int converted;             // NCAs whose title key was put into the key area
    int code_infos;            // Program NCAs Loader needs the original signature for
    bool complete;             // false: an install that stopped part way (remove it)
    char signer[64];           // a Switch 2 game dumped in clear: the Switch 2 host whose signature it starts with
    int icon;                  // home_install's icon: 1 put in, -1 the dump's kept (it couldn't be), 0 none given
    HomeWhere where;           // the SD card or system memory (installs from before the choice: the SD card)
    bool files_sd;             // only its code is installed: its files come from its library copy on the SD card
    int dlc;                   // DLC installed with it (home_dlc_add)
} HomeInstall;

// What a game's Program NCAs hold on HOME
typedef enum {
    HOME_FILES_DUMP,      // as the dump has them (a whole game, or the code only of a package nupkg.h made)
    HOME_FILES_STUB,      // the code only, with a RomFS of one small file: the game's files come from its library
                          // copy on the SD card, which kaiHEN serves once the game is its own host
    HOME_FILES_LIBRARY,   // made again from the library copy: its code (exefs.nsp) and files (romfs.bin)
} HomeFiles;

typedef struct {
    HomeWhere where;
    HomeFiles files;
    bool stub_package;           // HOME_FILES_DUMP of a package with the code only (nupkg.h)
    const char *exefs, *romfs;   // HOME_FILES_LIBRARY: the library copy's exefs.nsp and romfs.bin (SD paths)
} HomeTarget;

// Room needed besides the game's own bytes
#define HOME_SPARE (64 << 20)

// Whether games can be installed there: *free_bytes gets the bytes free (-1 unknown). False with a sentence in
// err (an SD card that isn't a microSD Express card on Switch 2 can't hold installed games).
bool home_where_ready(HomeWhere where, int64_t *free_bytes, char *err, size_t errn);
const char *home_where_name(HomeWhere where);   // "on the SD card", "in system memory"
// What installing as t says would take, without writing anything (out->bytes: what goes into the storage). False
// with a sentence in err when it cannot be done.
bool home_check(const char *base_path, const char *update_path, const char *keys_path, const HomeTarget *t,
                HomeInstall *out, char *err, size_t errn);
// Installs a base game dump (and its update, may be NULL or "") as a console title on the SD card or in system
// memory, its Program NCAs as t says; SeedSwap's own earlier install of it is removed first, wherever it is. Stops
// when cb returns false; everything written so far is then removed again. icon (a JPEG, at most HOME_ICON_MAX
// bytes; NULL: the dump's) replaces every icon in its control data; the dump's stays where it can't (out->icon).
bool home_install(const char *base_path, const char *update_path, const char *keys_path, const HomeTarget *t,
                  const uint8_t *icon, size_t icon_n, ProgressFn cb, HomeInstall *out, char *err, size_t errn);
// Gives one of SeedSwap's installs another icon (a JPEG of at most HOME_ICON_MAX bytes), its control data made
// again as home_install makes it; icon NULL puts the dump's icon back. The control data a new icon replaces is
// kept in HOME_DIR/<app>/. 1 = changed, 0 = nothing to change, -1 = err says why.
int home_set_icon(uint64_t app, const char *keys_path, const uint8_t *icon, size_t icon_n, char *err, size_t errn);
typedef struct {
    int64_t bytes;      // the DLC's size
    int left_out;       // DLC that needs a newer version of the game than the one installed
    uint32_t needs;     // the newest version one of those needs
} HomeDlcInfo;
// DLC for a game SeedSwap installed whole (not one that runs from its library copy): the add-on content for app
// in the dumps at paths (.nsp, .nsz, .xci) that it doesn't have yet goes into the game's storage, and its HOME entry
// gets it; Remove takes it off with the game. DLC for a newer version of the game is left out. check_only: nothing
// is written. The number of DLC added (to add), 0 when the dumps hold none new, -1 with err.
int home_dlc_add(uint64_t app, const char *const *paths, int npaths, const char *keys_path, bool check_only,
                 ProgressFn cb, HomeDlcInfo *info, char *err, size_t errn);
bool home_dlc_has(uint64_t app, uint64_t dlc);   // that DLC is installed with it
// SeedSwap's own installs (from SD:/seedswap/home), at most max.
int home_list(HomeInstall *out, int max);
// Once a run, under a kaiHEN with signature patches: the games an older SeedSwap put on HOME for its loader
// get their code_verification.bin, and the patches are turned on when SeedSwap has games on HOME.
void home_adopt(void);
// Whether SD:/ns2jb-modloader/codeinfo may still be needed: until home_adopt has run (kaiHEN level 3) and made
// every old HOME entry's code_verification.bin.
bool home_old_codeinfo_needed(void);
bool home_is_ours(uint64_t app);
// Removes one of SeedSwap's installs: record, content lists, NCAs, code verification files.
bool home_remove(uint64_t app, char *err, size_t errn);
// Moves one of SeedSwap's installs to the other storage: its content and content lists are copied, its HOME
// record is pushed there, and the source's copies are removed. The install's ini gets the new place. Stops when
// cb returns false (nothing in the target is kept). False with err.
bool home_move(uint64_t app, HomeWhere to, ProgressFn cb, HomeInstall *out, char *err, size_t errn);
// Moves a game that runs from its library copy (files_sd) to system memory as a whole install: the installed
// content is used as the package, and the Program NCAs are made again from the library copy (exefs/romfs). The
// library copy must exist. force: reinstall even when it is already in `to` (repairing an install whose host
// signature was lost). False with err.
bool home_move_full(uint64_t app, HomeWhere to, const char *exefs, const char *romfs, const char *keys_path,
                    bool force, ProgressFn cb, HomeInstall *out, char *err, size_t errn);
// Deletes and re-pushes the ns application record for a completed SeedSwap HOME install, clearing a
// "Corrupted data" flag (e.g. if the game was tapped before signature patches were active) without touching its NCAs.
bool home_repair_record(uint64_t app, char *err, size_t errn);
// The console's version list says `version` is the newest for app, so HOME offers no update. The list is backed
// up (SS_CONFIG/version-list/) and what changed is kept, so home_show_updates can undo it.
bool home_hide_update(uint64_t app, uint32_t version, char *err, size_t errn);
// Undoes SeedSwap's changes to the list (entries changed since stay): how many, -1 with err on failure.
int home_show_updates(char *err, size_t errn);
bool home_updates_hidden(void);
