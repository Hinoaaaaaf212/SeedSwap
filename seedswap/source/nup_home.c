// SPDX-License-Identifier: GPL-2.0-only
#include "nup_home.h"

#include <stdio.h>
#include <string.h>

#include "home_prebuild.h"
#include "util.h"

static ProgressFn g_cb;
static float g_from, g_to;

static bool part_progress(float frac, const char *text) {
    if (!g_cb) return true;
    return g_cb(frac < 0 ? -1.0f : g_from + (g_to - g_from) * frac, text);
}

static void part(ProgressFn cb, float from, float to) {
    g_cb = cb;
    g_from = from;
    g_to = to;
}

static bool marker(const char *name) {
    char path[SS_PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s/%s", SS_CONFIG, name);
    return vfs_stat(VFS_SD, path, NULL, NULL) == 0;
}

static void work_dir(const ConvertPlan *plan, char *out, size_t n) {
    snprintf(out, n, "%s/%016llx", GAMES_DIR, (unsigned long long)plan->programs[0].program_id);
}

bool nup_home_can(const ConvertPlan *plan) {
    if (plan->count != 1 || plan->addons || !nup_is_name(plan->base_path)) return false;
    const ConvertProgram *c = &plan->programs[0];
    if (c->library >= 0 || !c->romfs_size || !c->code_image_size) return false;
    char dir[SS_PATH_MAX + 32];
    work_dir(plan, dir, sizeof(dir));
    return vfs_stat(VFS_SD, dir, NULL, NULL) != 0 && !marker("no-home-prebuild") && !marker("keep-nup-library");
}

uint64_t nup_home_bytes(const ConvertPlan *plan) {
    const ConvertProgram *c = &plan->programs[0];
    return home_prebuild_need(c->romfs_size, home_prebuild_code_room(c->code_image_size));
}

bool nup_home_install(Library *L, ConvertPlan *plan, HomeWhere where, const char *keys_path, const NupHomeStyle *style,
                      ProgressFn cb, HomeInstall *out, char *err, size_t errn) {
    if (!nup_home_can(plan)) {
        snprintf(err, errn, "This .nup can't go straight onto HOME.");
        return false;
    }
    plan->direct = true;
    const ConvertProgram *c = &plan->programs[0];
    const char *why = convert_blocker(L, plan, 0, false);
    if (why) {
        snprintf(err, errn, "%s", why);
        return false;
    }
    char dir[SS_PATH_MAX + 32], exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80], stub[96] = "";
    work_dir(plan, dir, sizeof(dir));
    snprintf(exefs, sizeof(exefs), "%s/exefs.nsp", dir);
    snprintf(romfs, sizeof(romfs), "%s/romfs.bin", dir);
    HomePrebuild *pb = home_prebuild_start(where, c->program_id, c->romfs_size,
                                           home_prebuild_code_room(c->code_image_size), err, errn);
    if (!pb) return false;
    ConvertResult res;
    bool ok = false;
    part(cb, 0, 0.92f);
    if (!convert_run_direct(L, plan, 0, keys_path, home_prebuild_write, pb, part_progress, &res, err, errn)) {
        if (home_prebuild_error(pb)[0]) snprintf(err, errn, "%s", home_prebuild_error(pb));
        goto done;
    }
    if (!home_prebuild_finish_data(pb, err, errn)) goto done;
    NupHomeStyle st = *style;
    st.program_content_id = home_prebuild_content_id(pb);
    part(cb, 0.92f, 0.94f);
    if (!nupkg_build(plan->base_path, &st, stub, sizeof(stub), part_progress, err, errn)) goto done;
    HomeTarget t = {
        .where = where, .files = HOME_FILES_LIBRARY, .stub_package = where == HOME_SD, .exefs = exefs, .romfs = romfs,
        .store_languages = style->store_languages, .prebuild = pb,
    };
    part(cb, 0.94f, 1.0f);
    ok = home_install(stub, NULL, keys_path, 0, &t, NULL, 0, part_progress, out, err, errn);
done:
    part(NULL, 0, 1);
    home_prebuild_destroy(pb, true);
    if (stub[0]) {
        char sidecar[112];
        snprintf(sidecar, sizeof(sidecar), "%s.codeinfo", stub);
        if (vfs_stat(VFS_SD, sidecar, NULL, NULL) == 0) vfs_delete(VFS_SD, sidecar);
        vfs_delete(VFS_SD, stub);
    }
    if (vfs_stat(VFS_SD, dir, NULL, NULL) == 0 && vfs_rmtree(VFS_SD, dir) != 0)
        app_log("ERROR HOME: the working files in %s could not be deleted (%s)", dir, vfs_last_error());
    return ok;
}
