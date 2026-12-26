// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "model.h"
#include "pkg.h"
#include "nup.h"

#define CONVERT_MAX_PROGRAMS 256

typedef struct {
    int index;
    uint64_t program_id;
    char name[128];
    char publisher[96];
    char note[160];
    bool with_update;
    uint64_t romfs_size;
    uint64_t code_image_size;
    bool romfs_packed;
    int library;
    VersionRelation relation;
} ConvertProgram;

typedef struct {
    char base_path[320], update_path[320];
    char base_file[128];
    int app_idx;
    uint64_t app_id;
    uint32_t base_version, update_version;
    bool has_update;
    char display_version[32];
    char base_kind[8], update_kind[8];
    ConvertProgram programs[CONVERT_MAX_PROGRAMS];
    int count, addons;
    bool direct;
    int64_t sd_free;
} ConvertPlan;

typedef struct {
    char id[24], name[128], version[32];
    int64_t version_code;
    uint64_t romfs_size;
    int fixes_applied, fixes_failed;
    char fixes[320];
    char compat[160];
    char dlc[200];
    char warnings[600];
    bool replaced;
    char replaced_version[32];
    int seconds;
} ConvertResult;

typedef struct NupStream NupStream;

bool convert_plan(const Library *L, const char *base_path, const char *update_path, const char *keys_path, int app_idx,
                  ConvertPlan *plan, char *err, size_t errn);
/* True when the most recent dumps_open() failed only because the update
   holds no patch for the selected application (so a base-only retry is
   safe); false for every other failure. */
bool convert_update_mismatch(void);
/* True when the most recent dumps_open() failed only because the update
   dump could not be opened or read (so a base-only retry is safe);
   false for every other failure. */
bool convert_update_unreadable(void);
bool convert_plan_stream(const Library *L, NupStream *stream, ConvertPlan *plan, char *err, size_t errn);
const char *convert_blocker(const Library *L, const ConvertPlan *plan, int program, bool allow_older);
bool convert_run(Library *L, const ConvertPlan *plan, int program, bool allow_older, const char *keys_path, ProgressFn cb,
                 ConvertResult *res, char *err, size_t errn);
bool convert_run_direct(Library *L, const ConvertPlan *plan, int program, const char *keys_path, NupWriteFn write,
                        void *user, ProgressFn cb, ConvertResult *res, char *err, size_t errn);
bool convert_run_stream(Library *L, const ConvertPlan *plan, int program, bool allow_older, const char *keys_path,
                        NupStream *stream, NupWriteFn tee_write, void *tee_user, bool direct_home, ProgressFn cb,
                        ConvertResult *res, char *err, size_t errn);
