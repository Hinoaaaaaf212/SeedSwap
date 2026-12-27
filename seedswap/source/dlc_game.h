// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "util.h"
#include "aoc.h"
#include "nup.h"

#define DLC_KEPT_IMAGE "exefs-nodlc.nsp"
#define GAME_INI_MAX (1 << 20)
#define DLC_NAMES_TEXT 2048

typedef struct {
    char title_id[17];
    char name[96];
    int index;
    uint32_t version, required_version;
    int64_t tail_bytes;
    int changed;
    char mount_name[32];
    bool first;
    char warning[420];
    int added;
    char skipped[700];
} DlcResult;

typedef bool (*DlcStreamFn)(const RomfsPlan *plan, const RomfsNewFile *files, int count, VfsFile *romfs, void *user,
                           char *err, size_t errn);

const char *dlc_known_name(uint64_t title_id);
bool dlc_for_game(uint64_t dlc_app_id, uint64_t game_id);
bool dlc_same_id(uint64_t a, uint64_t b, uint64_t game_id);
bool dlc_add(const char *nsp_path, const char *keys_path, const char *folder, const char *game_dir, uint64_t program_id,
             int64_t version_code, const char *const *siblings, int nsiblings, ProgressFn cb, DlcResult *out, char *err,
             size_t errn);
bool dlc_add_many(const char *const *nsp_paths, int npaths, const char *keys_path, const char *folder,
                  const char *game_dir, uint64_t program_id, int64_t version_code, const char *const *siblings,
                  int nsiblings, ProgressFn cb, DlcResult *out, char *err, size_t errn);
bool dlc_add_many_stream(const char *const *nsp_paths, int npaths, const char *keys_path, const char *folder,
                         const char *game_dir, uint64_t program_id, int64_t version_code, const char *const *siblings,
                         int nsiblings, ProgressFn cb, Nup *stream_nup, DlcStreamFn stream_fn, void *stream_user,
                         bool romfs_done, DlcResult *out, char *err, size_t errn);
bool dlc_remove(const char *folder, const char *game_dir, char *err, size_t errn);
bool dlc_none(const char *folder, const char *game_dir, bool *done, char *err, size_t errn);

typedef struct {
    uint8_t *main, *sdk;
    size_t main_size, sdk_size;
    char sdk_name[8];
    int *built, nbuilt;
} DlcCode;

typedef struct {
    int64_t bytes;
    int left_out;
    uint32_t needs;
    char warning[420];
} DlcBeside;

void dlc_code_free(DlcCode *c);
bool dlc_code_answers(DlcCode *c);
bool dlc_beside_has(const char *dir, uint64_t program_id, uint64_t dlc);
int dlc_beside_count(const char *dir);
void dlc_beside_clear(const char *dir, uint64_t program_id);
int dlc_beside_add(const char *dir, DlcCode *code, const char *const *paths, int npaths, const char *keys_path,
                   uint64_t program_id, uint32_t version, bool check_only, ProgressFn cb, DlcBeside *out, char *err,
                   size_t errn);
