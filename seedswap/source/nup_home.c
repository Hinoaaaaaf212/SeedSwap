// SPDX-License-Identifier: GPL-2.0-only
#include "nup_home.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "convert.h"
#include "home_prebuild.h"
#include "nup.h"
#include "nup_stream.h"
#include "nupkg.h"
#include "platform.h"
#include "stage.h"

void app_log(const char *fmt, ...);

typedef struct {
    HomePrebuild *pb;
    bool direct;
} HomeTee;

static const char *file_name(const char *path) {
    const char *s = path ? strrchr(path, '/') : NULL;
    return s ? s + 1 : path ? path : "";
}

static int home_tee_write(void *user, uint64_t off, const void *buf, size_t n) {
    HomeTee *t = user;
    if (!t->pb) return t->direct ? -1 : 0;
    if (home_prebuild_write(t->pb, off, buf, n)) {
        app_log("NUP HOME: parallel HOME write failed: %s", home_prebuild_error(t->pb));
        return t->direct ? -1 : 0;
    }
    return 0;
}

bool nup_home_install_file(Library *L, const char *nup_path, HomeWhere where, const char *keys_path,
                           const NupHomeStyle *ov, ProgressFn cb, HomeInstall *out, char *err, size_t errn) {
    NupStream stream;
    if (!nup_stream_init_file(&stream, nup_path)) {
        snprintf(err, errn, "%s cannot be opened (%s).", file_name(nup_path), vfs_last_error());
        return false;
    }
    bool ok = false, created_temp = false, direct = false;
    HomePrebuild *prebuild = NULL;
    char gdir[SS_PATH_MAX + 32] = "";
    char why[400] = "", stub[96] = "";
    ConvertPlan plan;
    ConvertResult result;
    memset(&plan, 0, sizeof(plan));
    memset(&result, 0, sizeof(result));

    Nup *n = nup_open(nup_stream_read, &stream, stream.size, why, sizeof(why));
    if (!n) {
        snprintf(err, errn, "%s", why);
        goto done;
    }
    int addon_count = nup_addon_count(n);
    nup_close(n);

    if (!convert_plan_stream(L, &stream, &plan, why, sizeof(why))) {
        snprintf(err, errn, "%s", why);
        goto done;
    }
    const char *block = convert_blocker(L, &plan, 0, false);
    if (block) {
        snprintf(err, errn, "%s", block);
        goto done;
    }
    uint64_t program = plan.programs[0].program_id;
    uint64_t app = program & ~0xFFFull;
    int existing = -1;
    if (!home_open(where)) {
        existing = home_record_exists(app);
        home_close();
    }
    if (existing > 0 && !home_is_ours(app)) {
        snprintf(err, errn, "%016llX is already on HOME. Remove it there first.", (unsigned long long)app);
        goto done;
    }

    if (plan.programs[0].library >= 0 && plan.programs[0].library < L->count)
        snprintf(gdir, sizeof(gdir), "%s/%s", GAMES_DIR, L->games[plan.programs[0].library].id);
    else
        snprintf(gdir, sizeof(gdir), "%s/%016llx", GAMES_DIR, (unsigned long long)program);
    bool preexisting = plan.programs[0].library >= 0 || vfs_stat(VFS_SD, gdir, NULL, NULL) == 0;

    char no_prebuild_marker[SS_PATH_MAX + 32], keep_library_marker[SS_PATH_MAX + 32];
    snprintf(no_prebuild_marker, sizeof(no_prebuild_marker), "%s/no-home-prebuild", SS_CONFIG);
    snprintf(keep_library_marker, sizeof(keep_library_marker), "%s/keep-nup-library", SS_CONFIG);
    bool prebuild_disabled = vfs_stat(VFS_SD, no_prebuild_marker, NULL, NULL) == 0;
    bool keep_library = vfs_stat(VFS_SD, keep_library_marker, NULL, NULL) == 0;
    if (!addon_count && !prebuild_disabled) {
        uint64_t code = plan.programs[0].code_image_size;
        uint64_t grown = code * 4;
        if (grown > (144ull << 20)) grown = 144ull << 20;
        if (grown < code) grown = code;
        size_t code_capacity = stage_image_size((size_t)grown);
        prebuild = home_prebuild_start(where, program, plan.programs[0].romfs_size, code_capacity, why,
                                       sizeof(why));
        if (!prebuild) app_log("NUP HOME: parallel HOME write unavailable: %s", why);
    } else if (addon_count) {
        app_log("NUP HOME: parallel HOME write skipped: the NUP has bundled add-on content");
    } else {
        app_log("NUP HOME: parallel HOME write disabled by %s", no_prebuild_marker);
    }
    direct = prebuild && !addon_count && !preexisting && !keep_library;
    created_temp = !preexisting && !keep_library;
    if (direct) app_log("NUP HOME: direct HOME install: the RomFS library copy will not be written");
    HomeTee tee = {prebuild, direct};
    if (!convert_run_stream(L, &plan, 0, false, keys_path, &stream, prebuild ? home_tee_write : NULL, &tee,
                            direct, cb, &result, why, sizeof(why))) {
        snprintf(err, errn, "%s", nup_stream_error(&stream) ? nup_stream_error(&stream) : why);
        goto done;
    }
    if (prebuild) {
        if (!home_prebuild_finish_data(prebuild, why, sizeof(why))) {
            if (direct) {
                snprintf(err, errn, "%s", why);
                goto done;
            }
            app_log("NUP HOME: parallel HOME write incomplete: %s; using the library copy instead", why);
            home_prebuild_destroy(prebuild, true);
            prebuild = NULL;
        }
    }

    char exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80];
    snprintf(exefs, sizeof(exefs), "%s/exefs.nsp", gdir);
    snprintf(romfs, sizeof(romfs), "%s/romfs.bin", gdir);
    NupHomeStyle style = {};
    if (ov) style = *ov;
    if (!style.name || !style.name[0]) style.name = result.name[0] ? result.name : plan.programs[0].name;
    if (!style.lookup_id) style.lookup_id = app;
    uint8_t *icon = NULL;
    size_t icon_n = 0;
    if (!style.icon || !style.icon_size) {
        Nup *meta = nup_open(nup_stream_read, &stream, stream.size, why, sizeof(why));
        bool has_icon = meta && nup_icon(meta, &icon, &icon_n);
        if (meta) nup_close(meta);
        if (!has_icon) app_log("NUP HOME: the .nup has no icon; HOME shows the default one");
        style.icon = icon;
        style.icon_size = icon_n;
    }
    if (prebuild && !direct) {
        VfsFile *rf = vfs_open(VFS_SD, romfs, false);
        int64_t actual = rf ? vfs_size(rf) : -1;
        if (rf) vfs_close(rf);
        if (actual < 0 || (uint64_t)actual != home_prebuild_romfs_size(prebuild)) {
            app_log("NUP HOME: parallel HOME write size mismatch (%lld/%llu); using the library copy instead",
                    (long long)actual, (unsigned long long)home_prebuild_romfs_size(prebuild));
            home_prebuild_destroy(prebuild, true);
            prebuild = NULL;
        }
    }
    if (prebuild) style.program_content_id = home_prebuild_content_id(prebuild);
    bool stub_ok = nupkg_build_reader(nup_stream_read, &stream, stream.size, stream.name, &style, stub, sizeof(stub),
                                     cb, why, sizeof(why));
    free(icon);
    if (!stub_ok) {
        snprintf(err, errn, "%s", why);
        goto done;
    }
    HomeTarget target = {};
    target.where = where;
    target.files = HOME_FILES_LIBRARY;
    target.stub_package = where == HOME_SD;
    target.store_languages = style.store_languages;
    target.exefs = exefs;
    target.romfs = romfs;
    target.prebuild = prebuild;
    HomeInstall installed;
    bool installed_ok = home_install(stub, NULL, keys_path, &target, NULL, 0, cb, &installed, why, sizeof(why));
    if (installed_ok) {
        if (out) *out = installed;
        ok = true;
    } else {
        snprintf(err, errn, "%s", why);
    }

done:
    if (stub[0]) vfs_delete(VFS_SD, stub);
    if (prebuild) {
        home_prebuild_destroy(prebuild, true);
        prebuild = NULL;
    }
    if (created_temp && gdir[0]) {
        if (vfs_stat(VFS_SD, gdir, NULL, NULL) == 0) {
            if (vfs_rmtree(VFS_SD, gdir) == 0)
                app_log("NUP HOME: temporary conversion files deleted: %s", gdir);
            else
                app_log("ERROR NUP HOME: temporary conversion files could not be deleted: %s (%s)", gdir,
                        vfs_last_error());
        }
    } else if (!ok && gdir[0]) {
        char part[SS_PATH_MAX + 48];
        snprintf(part, sizeof(part), "%s/romfs.bin.part", gdir);
        vfs_delete(VFS_SD, part);
        snprintf(part, sizeof(part), "%s/exefs.nsp.part", gdir);
        vfs_delete(VFS_SD, part);
    }
    nup_stream_destroy(&stream);
    return ok;
}
