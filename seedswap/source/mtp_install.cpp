// SPDX-License-Identifier: GPL-2.0-only
#include "mtp_install.h"

#include <haze.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <string>
#include <vector>

extern "C" {
#include "convert.h"
#include "crypto.h"
#include "gfx.h"
#include "home.h"
#include "home_prebuild.h"
#include "hosts.h"
#include "model.h"
#include "nsp.h"
#include "nupkg.h"
#include "nup_stream.h"
#include "stage.h"
#include "titleinfo.h"
#include "ui.h"
#include "util.h"
}

namespace {

using haze::Dir;
using haze::DirEntry;
using haze::File;
using haze::FileAttrType;
using haze::FileOpenMode;
using haze::FileAttrType_DIR;
using haze::FileAttrType_FILE;
using haze::FileOpenMode_READ;
using haze::FileOpenMode_WRITE;

struct MtpJob;
MtpJob *g_active_job = nullptr;
bool g_changed = false;
int64_t g_nand_free = -1;
bool g_sd_express = false;
bool g_ui_busy = false;
Mutex g_queue_mutex;
std::vector<UsbItem> g_queue;
uint64_t g_last_activity = 0;

void touch_activity() {
    mutexLock(&g_queue_mutex);
    g_last_activity = plat_ms();
    mutexUnlock(&g_queue_mutex);
}

bool ui_busy() {
    mutexLock(&g_queue_mutex);
    bool b = g_ui_busy;
    mutexUnlock(&g_queue_mutex);
    return b;
}

bool g_boost_active = false;
bool g_boost_broken = false;
u32 g_boost_from = 0;
AppletOperationMode g_boost_operation = AppletOperationMode_Handheld;

static u32 boost_performance_configuration() {
    u32 configuration = 0;
    appletGetCurrentPerformanceConfiguration(&configuration);
    return configuration;
}

static bool boost_restored() {
    for (int i = 0; i < 20; i++) {
        if (appletGetOperationMode() != g_boost_operation || boost_performance_configuration() == g_boost_from) return true;
        svcSleepThread(5000000);
    }
    return false;
}

static void cpu_boost_begin() {
    if (g_boost_broken) return;
    g_boost_from = boost_performance_configuration();
    g_boost_operation = appletGetOperationMode();
    Result rc = appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad);
    g_boost_active = R_SUCCEEDED(rc);
}

static void cpu_boost_end() {
    if (!g_boost_active) return;
    g_boost_active = false;
    Result rc = appletSetCpuBoostMode(ApmCpuBoostMode_Normal);
    if (R_SUCCEEDED(rc) && boost_restored()) return;
    Result cancel_rc = appletCancelCpuBoostMode();
    if (R_SUCCEEDED(cancel_rc) && boost_restored()) return;
    g_boost_broken = true;
    app_log("MTP: CPU boost restore failed config=0x%x before=0x%x normal=0x%x cancel=0x%x; future boosts disabled",
            boost_performance_configuration(), g_boost_from, rc, cancel_rc);
}

struct CpuBoostScope {
    CpuBoostScope() { cpu_boost_begin(); }
    ~CpuBoostScope() { cpu_boost_end(); }
};

struct KeepAwakeScope {
    KeepAwakeScope() { plat_keep_awake(true); }
    ~KeepAwakeScope() { plat_keep_awake(false); }
};

enum class JobState { Idle, Receiving, Converting, Installing, Done, Failed };

struct MtpJob {
    Mutex mutex;
    NupStream stream;
    Thread thread;
    HomeWhere where = HOME_SD;
    JobState state = JobState::Idle;
    bool thread_active = false, thread_done = false, enabled = false;
    char detail[400] = "";
    char error[400] = "";
    float fraction = -1.0f;
    double recv_bps = 0.0, install_bps = 0.0;
    uint64_t speed_ms = 0, install_ms = 0, speed_write = 0, speed_phase = 0;
    ConvertPlan plan;
    ConvertResult result;
    HomePrebuild *prebuild = nullptr;
    bool direct_home = false;
    bool session_file_valid = false;
    char session_file_name[160] = "";
    uint64_t session_file_size = 0;

    void init() { mutexInit(&mutex); }

    void drop_prebuild(bool delete_placeholder) {
        if (prebuild) {
            home_prebuild_destroy(prebuild, delete_placeholder);
            prebuild = nullptr;
        }
    }

    int tee_write(uint64_t off, const void *buf, size_t n) {
        if (!prebuild) return direct_home ? -1 : 0;
        if (home_prebuild_write(prebuild, off, buf, n)) {
            if (direct_home) {
                app_log("MTP: direct HOME write failed: %s", home_prebuild_error(prebuild));
                return -1;
            }
            app_log("MTP: parallel HOME write failed; continuing with the library copy only");
            drop_prebuild(true);
        }
        return 0;
    }

    static int tee_write_cb(void *user, uint64_t off, const void *buf, size_t n) {
        return static_cast<MtpJob *>(user)->tee_write(off, buf, n);
    }

    bool session_file_matches(const std::string &path, uint64_t *size) {
        mutexLock(&mutex);
        bool match = session_file_valid && path == session_file_name;
        if (match && size) *size = session_file_size;
        mutexUnlock(&mutex);
        return match;
    }

    bool busy_locked() const { return state == JobState::Receiving || state == JobState::Converting || state == JobState::Installing; }

    bool busy_now(char *err, size_t errn) {
        mutexLock(&mutex);
        bool b = busy_locked();
        if (b) snprintf(err, errn, "A .nup is still being received or installed.");
        else if (thread_done) reset_locked();
        mutexUnlock(&mutex);
        return b;
    }

    void join_locked() {
        if (thread_active) {
            threadWaitForExit(&thread);
            threadClose(&thread);
            thread_active = false;
        }
    }

    void reset_locked() {
        join_locked();
        drop_prebuild(true);
        nup_stream_destroy(&stream);
        state = JobState::Idle;
        thread_done = false;
        detail[0] = error[0] = 0;
        fraction = -1.0f;
        recv_bps = install_bps = 0.0;
        speed_ms = install_ms = speed_write = speed_phase = 0;
        direct_home = false;
        memset(&result, 0, sizeof(result));
    }

    void set_locked(JobState s, const char *text) {
        state = s;
        if (text) snprintf(detail, sizeof(detail), "%s", text);
    }

    void fail(const char *text) {
        app_log("MTP: failed: %s (stream: %s)", text ? text : "Unknown error", nup_stream_error(&stream));
        mutexLock(&mutex);
        set_locked(JobState::Failed, text);
        snprintf(error, sizeof(error), "%s", text ? text : "Unknown error");
        nup_stream_fail(&stream, text);
        thread_done = true;
        g_changed = true;
        mutexUnlock(&mutex);
    }

    static void worker(void *arg) { static_cast<MtpJob *>(arg)->run(); }
    static bool progress_fn(float f, const char *t) { return g_active_job->progress(f, t); }

    void cleanup_direct_temp() {
        if (!direct_home) return;
        direct_home = false;
        if (!plan.count) return;
        char dir[SS_PATH_MAX + 32];
        snprintf(dir, sizeof(dir), "%s/%016llx", GAMES_DIR, (unsigned long long)plan.programs[0].program_id);
        if (vfs_stat(VFS_SD, dir, NULL, NULL) != 0) return;
        if (vfs_rmtree(VFS_SD, dir) == 0) app_log("MTP: temporary conversion files deleted: %s", dir);
        else app_log("ERROR MTP: temporary conversion files could not be deleted: %s (%s)", dir, vfs_last_error());
    }
    void note_write() {
        mutexLock(&mutex);
        uint64_t now = plat_ms();
        if (!speed_ms) { speed_ms = now; speed_write = stream.write_pos; }
        if (now > speed_ms && now - speed_ms >= 1000) {
            recv_bps = (double)(stream.write_pos - speed_write) * 1000.0 / (double)(now - speed_ms);
            speed_ms = now;
            speed_write = stream.write_pos;
        }
        mutexUnlock(&mutex);
    }

    bool progress(float frac, const char *text) {
        mutexLock(&mutex);
        fraction = frac;
        if (text) snprintf(detail, sizeof(detail), "%s", text);
        uint64_t total = result.romfs_size ? result.romfs_size : stream.size;
        uint64_t bytes = frac >= 0 ? (uint64_t)(frac * total) : stream.read_pos;
        uint64_t now = plat_ms();
        if (!install_ms) { install_ms = now; speed_phase = bytes; }
        if (now > install_ms && now - install_ms >= 1000) {
            install_bps = (double)(bytes > speed_phase ? bytes - speed_phase : 0) * 1000.0 / (double)(now - install_ms);
            install_ms = now;
            speed_phase = bytes;
        }
        bool ok = enabled;
        mutexUnlock(&mutex);
        return ok;
    }

    void run() {
        g_active_job = this;
        CpuBoostScope cpu_boost;
        KeepAwakeScope keep_awake;
        char why[400] = "";
        Library *L = ui_library();
        Nup *n = nup_open(nup_stream_read, &stream, stream.size, why, sizeof(why));
        if (!n) { fail(why); return; }
        int addon_count = nup_addon_count(n);
        bool prepared = nup_stream_prepare(&stream, n, why, sizeof(why));
        nup_close(n);
        if (!prepared) { fail(why[0] ? why : nup_stream_error(&stream)); return; }
        mutexLock(&mutex);
        set_locked(JobState::Converting, "Reading the NUP table");
        mutexUnlock(&mutex);
        if (!convert_plan_stream(L, &stream, &plan, why, sizeof(why))) { fail(why); return; }
        const char *block = convert_blocker(L, &plan, 0, false);
        if (block) { fail(block); return; }
        uint64_t app_id = plan.programs[0].program_id & ~0xFFFull;
        int existing = -1;
        if (!home_open(where)) {
            existing = home_record_exists(app_id);
            home_close();
        }
        if (existing > 0 || home_is_ours(app_id)) {
            snprintf(why, sizeof(why), "%016llX is already on HOME. Remove it there first.", (unsigned long long)app_id);
            fail(why);
            return;
        }
        char no_prebuild_marker[SS_PATH_MAX + 32], keep_library_marker[SS_PATH_MAX + 32];
        snprintf(no_prebuild_marker, sizeof(no_prebuild_marker), "%s/no-home-prebuild", SS_CONFIG);
        snprintf(keep_library_marker, sizeof(keep_library_marker), "%s/keep-nup-library", SS_CONFIG);
        bool prebuild_disabled = vfs_stat(VFS_SD, no_prebuild_marker, NULL, NULL) == 0;
        bool dlc_direct_ok = false;
        uint64_t home_romfs_size = plan.programs[0].romfs_size;
        if (!prebuild_disabled) {
            if (addon_count) {
                char plan_err[300] = "";
                Nup *pn = nup_open(nup_stream_read, &stream, stream.size, plan_err, sizeof(plan_err));
                bool planned = pn && convert_nup_home_romfs_plan(pn, plan.programs[0].program_id,
                                                                  &home_romfs_size,
                                                                  plan_err, sizeof(plan_err));
                if (pn) nup_close(pn);
                if (planned) {
                    dlc_direct_ok = true;
                    app_log("MTP: bundled add-on HOME plan: %llu bytes, sequential layout",
                            (unsigned long long)home_romfs_size);
                } else {
                    home_romfs_size = plan.programs[0].romfs_size;
                    app_log("MTP: bundled add-on parallel HOME write unavailable: %s", plan_err);
                }
            }
            if (!addon_count || dlc_direct_ok) {
                char pb_err[240] = "";
                uint64_t code_capacity = home_prebuild_code_room(plan.programs[0].code_image_size);
                prebuild = home_prebuild_start(where, plan.programs[0].program_id, home_romfs_size,
                                               code_capacity, pb_err, sizeof(pb_err));
                if (!prebuild) app_log("MTP: parallel HOME write unavailable: %s", pb_err);
            }
        } else {
            app_log("MTP: parallel HOME write disabled by %s", no_prebuild_marker);
        }
        bool keep_library = vfs_stat(VFS_SD, keep_library_marker, NULL, NULL) == 0;
        char temp_gdir[SS_PATH_MAX + 32];
        snprintf(temp_gdir, sizeof(temp_gdir), "%s/%016llx", GAMES_DIR,
                 (unsigned long long)plan.programs[0].program_id);
        bool temp_gdir_exists = vfs_stat(VFS_SD, temp_gdir, NULL, NULL) == 0;
        direct_home = prebuild && (!addon_count || dlc_direct_ok) &&
                      plan.programs[0].library < 0 && !temp_gdir_exists && !keep_library;
        if (direct_home) {
            app_log("MTP: direct HOME install: the RomFS library copy will not be written%s",
                    addon_count ? " (bundled add-ons included, no romfs.bin.part)" : "");
        } else if (prebuild) {
            app_log("MTP: direct HOME install not used (library=%d temp-dir=%d keep-library=%d)",
                    plan.programs[0].library, (int)temp_gdir_exists, (int)keep_library);
        }
        NupWriteFn tee = prebuild ? tee_write_cb : NULL;
        if (!convert_run_stream(L, &plan, 0, false, ui_keys_path(), &stream, tee, this, direct_home,
                                progress_fn, &result, why, sizeof(why))) {
            drop_prebuild(true);
            cleanup_direct_temp();
            fail(nup_stream_error(&stream) ? nup_stream_error(&stream) : why);
            return;
        }
        if (prebuild) {
            char pb_err[240] = "";
            if (!home_prebuild_finish_data(prebuild, pb_err, sizeof(pb_err))) {
                if (direct_home) {
                    app_log("MTP: direct HOME write incomplete: %s", pb_err);
                    drop_prebuild(true);
                    cleanup_direct_temp();
                    fail(pb_err);
                    return;
                }
                app_log("MTP: parallel HOME write incomplete: %s; using the library copy instead", pb_err);
                drop_prebuild(true);
            }
        }
        mutexLock(&mutex);
        set_locked(JobState::Installing, "Building the HOME package");
        mutexUnlock(&mutex);
        finish_home();
    }

    bool game_files(uint64_t program, char *exefs, size_t en, char *romfs, size_t rn) {
        const Library *L = ui_library();
        const Game *match = NULL;
        for (int i = 0; i < L->count; i++) {
            const Game *g = &L->games[i];
            if (!g->builtin && g->title_id == program) { match = g; break; }
        }
        if (match && match->host >= 0 && match->host < L->hs.count) {
            const Host *h = &L->hs.list[match->host];
            snprintf(exefs, en, "%s/exefs.nsp", h->dir);
            snprintf(romfs, rn, "%s/romfs.bin", h->dir);
            return true;
        }
        if (match) {
            snprintf(exefs, en, "%s/%s/exefs.nsp", GAMES_DIR, match->id);
            snprintf(romfs, rn, "%s/%s/romfs.bin", GAMES_DIR, match->id);
        } else {
            snprintf(exefs, en, "%s/%016llx/exefs.nsp", GAMES_DIR, (unsigned long long)program);
            snprintf(romfs, rn, "%s/%016llx/romfs.bin", GAMES_DIR, (unsigned long long)program);
        }
        return true;
    }

    void finish_home() {
        char why[400] = "";
        uint64_t program = plan.programs[0].program_id;
        uint64_t app = program & ~0xFFFull;
        int existing = -1;
        if (!home_open(where)) {
            existing = home_record_exists(app);
            home_close();
        }
        if (existing > 0 || home_is_ours(app)) {
            snprintf(why, sizeof(why), "%016llX is already on HOME. Remove it there first.", (unsigned long long)app);
            drop_prebuild(true);
            cleanup_direct_temp();
            fail(why);
            return;
        }
        char exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80];
        game_files(program, exefs, sizeof(exefs), romfs, sizeof(romfs));
        NupHomeStyle style = {};
        style.name = result.name[0] ? result.name : plan.programs[0].name;
        style.lookup_id = app;
        uint8_t *icon = NULL;
        size_t icon_n = 0;
        Nup *meta = nup_open(nup_stream_read, &stream, stream.size, why, sizeof(why));
        bool has_icon = meta && nup_icon(meta, &icon, &icon_n);
        if (meta) nup_close(meta);
        if (!has_icon) app_log("MTP: the .nup has no icon; HOME shows the default one");
        style.icon = icon;
        style.icon_size = icon_n;
        if (prebuild) style.program_content_id = home_prebuild_content_id(prebuild);
        char stub[96];
        bool stub_ok = nupkg_build_reader(nup_stream_read, &stream, stream.size, stream.name, &style, stub, sizeof(stub),
                                         progress_fn, why, sizeof(why));
        free(icon);
        if (!stub_ok) {
            drop_prebuild(true);
            cleanup_direct_temp();
            fail(why);
            return;
        }
        HomeTarget target = {};
        target.where = where;
        target.files = HOME_FILES_LIBRARY;
        target.stub_package = where == HOME_SD;
        if (prebuild && !direct_home) {
            VfsFile *rf = vfs_open(VFS_SD, romfs, false);
            int64_t actual = rf ? vfs_size(rf) : -1;
            if (rf) vfs_close(rf);
            if (actual < 0 || (uint64_t)actual != home_prebuild_romfs_size(prebuild)) {
                app_log("MTP: parallel HOME write size mismatch (%lld/%llu); using the library copy instead",
                        (long long)actual, (unsigned long long)home_prebuild_romfs_size(prebuild));
                drop_prebuild(true);
            }
        }
        target.exefs = exefs;
        target.romfs = romfs;
        target.prebuild = prebuild;
        HomeInstall installed;
        bool installed_ok = home_install(stub, NULL, ui_keys_path(), &target, NULL, 0,
                                         progress_fn, &installed, why, sizeof(why));
        drop_prebuild(true);
        cleanup_direct_temp();
        if (!installed_ok) {
            fail(why);
            return;
        }
        mutexLock(&mutex);
        set_locked(JobState::Done, "Installed");
        thread_done = true;
        g_changed = true;
        mutexUnlock(&mutex);
        app_log("MTP: %s installed %016llx", where == HOME_SD ? "SD" : "NAND", (unsigned long long)app);
    }

    bool begin(const char *path, uint64_t size, HomeWhere w, char *err, size_t errn) {
        mutexLock(&mutex);
        if (thread_done) reset_locked();
        if (busy_locked()) {
            snprintf(err, errn, "Another NUP is still being received or installed.");
            mutexUnlock(&mutex);
            return false;
        }
        reset_locked();
        if (ui_busy()) {
            snprintf(err, errn, "SeedSwap is putting another game on HOME. Send this one when it's done.");
            mutexUnlock(&mutex);
            return false;
        }
        int64_t free_bytes = -1;
        if (!home_where_ready(w, &free_bytes, err, errn)) {
            mutexUnlock(&mutex);
            return false;
        }
        if (w == HOME_NAND) g_nand_free = free_bytes;
        where = w;
        nup_stream_init(&stream, path, size);
        snprintf(session_file_name, sizeof(session_file_name), "%s", path);
        session_file_size = size;
        session_file_valid = true;
        if (!stream.ring) {
            snprintf(err, errn, "Not enough memory for the stream buffer.");
            mutexUnlock(&mutex);
            return false;
        }
        set_locked(JobState::Receiving, "Receiving the .nup");
        Result rc = threadCreate(&thread, worker, this, NULL, 0x80000, 0x2c, -2);
        if (R_FAILED(rc) || R_FAILED(threadStart(&thread))) {
            snprintf(err, errn, "The install worker could not be started (0x%x).", rc);
            reset_locked();
            mutexUnlock(&mutex);
            return false;
        }
        thread_active = true;
        mutexUnlock(&mutex);
        return true;
    }

    void cancel() {
        mutexLock(&mutex);
        enabled = false;
        nup_stream_fail(&stream, "Stopped by the user.");
        session_file_valid = false;
        mutexUnlock(&mutex);
        join_locked();
    }

    std::string status() {
        mutexLock(&mutex);
        char text[900];
        if (state == JobState::Idle) {
            snprintf(text, sizeof(text), "Waiting for a game.\n");
        } else if (state == JobState::Failed) {
            snprintf(text, sizeof(text), "%s\nNot installed: %s\n", stream.name, error);
        } else if (state == JobState::Done) {
            snprintf(text, sizeof(text), "%s\nInstalled on HOME (%s).\n", stream.name,
                     where == HOME_SD ? "SD card" : "system memory");
        } else {
            snprintf(text, sizeof(text), "%s\n%s\nReceived %.2f of %.2f GB, %.1f MB/s\n%s%.0f%%\n", stream.name,
                     detail, (double)stream.write_pos / 1e9, (double)stream.size / 1e9, recv_bps / 1048576.0,
                     state == JobState::Receiving ? "" : "Installing: ", fraction < 0 ? 0.0 : fraction * 100.0);
        }
        std::string out = text;
        mutexUnlock(&mutex);
        return out;
    }
};

MtpJob g_job;
bool g_running = false;
constexpr size_t STATUS_FILE_SIZE = 4096;

struct FileRecv {
    Mutex mutex;
    bool active = false;
    std::string name;
    char temp[SS_PATH_MAX + 200] = "";
    VfsFile *file = nullptr;
    uint64_t size = 0, written = 0;
    HomeWhere where = HOME_SD;
    uint64_t speed_ms = 0, speed_written = 0;
    double bps = 0.0;
    char last[480] = "";

    void init() { mutexInit(&mutex); }

    bool begin(const std::string &n, uint64_t sz, HomeWhere w, char *err, size_t errn) {
        mutexLock(&mutex);
        if (active) {
            snprintf(err, errn, "Another file is still being received.");
            mutexUnlock(&mutex);
            return false;
        }
        int64_t room = vfs_free_space(VFS_SD);
        if (room >= 0 && (uint64_t)room < sz + (64ull << 20)) {
            snprintf(err, errn, "The SD card has %.1f GB free; %s needs %.1f GB.", (double)room / 1e9, n.c_str(),
                     (double)sz / 1e9);
            snprintf(last, sizeof(last), "%s\nNot received: the SD card doesn't have room for it.\n", n.c_str());
            mutexUnlock(&mutex);
            return false;
        }
        char dir[SS_PATH_MAX + 16];
        snprintf(dir, sizeof(dir), "%s/usb-in", SS_ROOT);
        vfs_mkdir(VFS_SD, dir);
        snprintf(temp, sizeof(temp), "%s/%s", dir, n.c_str());
        if (vfs_stat(VFS_SD, temp, NULL, NULL) == 0) vfs_delete(VFS_SD, temp);
        if (vfs_create(VFS_SD, temp, (int64_t)sz) != 0 || !(file = vfs_open(VFS_SD, temp, true))) {
            snprintf(err, errn, "%s couldn't be made on the SD card: %s", temp, vfs_last_error());
            if (vfs_stat(VFS_SD, temp, NULL, NULL) == 0) vfs_delete(VFS_SD, temp);
            mutexUnlock(&mutex);
            return false;
        }
        active = true;
        plat_keep_awake(true);
        name = n;
        size = sz;
        written = 0;
        where = w;
        speed_ms = speed_written = 0;
        bps = 0.0;
        last[0] = 0;
        mutexUnlock(&mutex);
        touch_activity();
        return true;
    }

    int write(uint64_t off, const void *buf, size_t n) {
        mutexLock(&mutex);
        int rc = -1;
        if (active && file && off + n <= size) {
            rc = vfs_write(file, (int64_t)off, buf, n);
            if (!rc && off + n > written) written = off + n;
            uint64_t now = plat_ms();
            if (!speed_ms) { speed_ms = now; speed_written = written; }
            if (now > speed_ms && now - speed_ms >= 1000) {
                bps = (double)(written - speed_written) * 1000.0 / (double)(now - speed_ms);
                speed_ms = now;
                speed_written = written;
            }
            if (rc) app_log("ERROR MTP: write to %s failed: %s", temp, vfs_last_error());
        }
        mutexUnlock(&mutex);
        touch_activity();
        return rc;
    }

    void finish() {
        mutexLock(&mutex);
        if (!active) { mutexUnlock(&mutex); return; }
        bool whole = written >= size && vfs_flush(file) == 0;
        vfs_close(file);
        file = nullptr;
        active = false;
        plat_keep_awake(false);
        UsbItem item = {};
        if (whole) {
            vfs_mkdir(VFS_SD, NSP_DIR);
            snprintf(item.path, sizeof(item.path), "%s/%s", NSP_DIR, name.c_str());
            if (vfs_stat(VFS_SD, item.path, NULL, NULL) == 0) vfs_delete(VFS_SD, item.path);
            if (vfs_rename(VFS_SD, temp, item.path) != 0) {
                app_log("ERROR MTP: %s couldn't be moved to %s: %s", temp, item.path, vfs_last_error());
                snprintf(last, sizeof(last), "%s\nNot received: it couldn't be moved to %s.\n", name.c_str(), NSP_DIR);
                vfs_delete(VFS_SD, temp);
                whole = false;
            }
        } else {
            app_log("MTP: %s stopped after %llu of %llu bytes", name.c_str(), (unsigned long long)written,
                    (unsigned long long)size);
            snprintf(last, sizeof(last), "%s\nNot received: the copy stopped before the end.\n", name.c_str());
            vfs_delete(VFS_SD, temp);
        }
        if (whole) {
            item.where = where;
            snprintf(item.name, sizeof(item.name), "%s", name.c_str());
            snprintf(last, sizeof(last), "%s\nReceived. It goes on HOME once nothing else is being sent.\n",
                     name.c_str());
            app_log("MTP: received %s (%llu bytes) for %s", item.path, (unsigned long long)size,
                    where == HOME_SD ? "SD" : "NAND");
            mutexLock(&g_queue_mutex);
            g_queue.push_back(item);
            mutexUnlock(&g_queue_mutex);
        }
        g_changed = true;
        mutexUnlock(&mutex);
        touch_activity();
    }

    void clear_last() {
        mutexLock(&mutex);
        last[0] = 0;
        mutexUnlock(&mutex);
    }

    void cancel() {
        mutexLock(&mutex);
        if (active) {
            vfs_close(file);
            file = nullptr;
            vfs_delete(VFS_SD, temp);
            active = false;
            plat_keep_awake(false);
            app_log("MTP: %s not received: USB stopped", name.c_str());
        }
        mutexUnlock(&mutex);
    }

    bool matches(const std::string &p, uint64_t *sz) {
        mutexLock(&mutex);
        bool m = active && p == name;
        if (m && sz) *sz = size;
        mutexUnlock(&mutex);
        return m;
    }

    bool busy() {
        mutexLock(&mutex);
        bool b = active;
        mutexUnlock(&mutex);
        return b;
    }

    std::string status() {
        mutexLock(&mutex);
        char text[600];
        if (active)
            snprintf(text, sizeof(text), "%s\nCopying to the SD card: %.2f of %.2f GB, %.1f MB/s\n", name.c_str(),
                     (double)written / 1e9, (double)size / 1e9, bps / 1048576.0);
        else
            snprintf(text, sizeof(text), "%s", last);
        std::string out = text;
        mutexUnlock(&mutex);
        return out;
    }
};

FileRecv g_recv;

static size_t queued_count() {
    mutexLock(&g_queue_mutex);
    size_t n = g_queue.size();
    mutexUnlock(&g_queue_mutex);
    return n;
}

static std::string all_status() {
    if (g_recv.busy()) return g_recv.status();
    mutexLock(&g_job.mutex);
    bool idle = g_job.state == JobState::Idle;
    mutexUnlock(&g_job.mutex);
    std::string recv = g_recv.status();
    std::string text = idle && !recv.empty() ? recv : g_job.status();
    size_t q = queued_count();
    if (q) {
        char line[96];
        snprintf(line, sizeof(line), "%zu file%s waiting to go on HOME.\n", q, q == 1 ? "" : "s");
        text += line;
    }
    return text;
}

static std::string status_snapshot() {
    std::string text = all_status();
    if (text.size() > STATUS_FILE_SIZE) text.resize(STATUS_FILE_SIZE);
    else text.append(STATUS_FILE_SIZE - text.size(), ' ');
    return text;
}

struct VirtualFile {
    bool status = false;
    bool recv = false;
    std::string snapshot;
};

struct VirtualDir {
    std::vector<std::string> names;
    size_t pos = 0;
};

bool ends_nup(const std::string &name) {
    return name.size() >= 4 && !strcasecmp(name.c_str() + name.size() - 4, ".nup");
}

bool streams(const std::string &name, HomeWhere where) { return ends_nup(name) && (where == HOME_NAND || g_sd_express); }

bool current_file(const std::string &p, uint64_t *size) {
    return g_job.session_file_matches(p, size) || g_recv.matches(p, size);
}

class InstallProxy final : public haze::FileSystemProxyImpl {
public:
    InstallProxy(HomeWhere where, bool slow) : where_(where) {
        snprintf(name_, sizeof(name_), "%s", where == HOME_NAND ? "Add Home (Internal)"
                                             : slow             ? "Add Home (SD, slower)"
                                                                : "Add Home (SD)");
    }

    std::string path_of(const char *path) const {
        std::string p = path && *path ? path : "/";
        const char *root = GetName();
        size_t n = strlen(root);
        if (p == root) return "/";
        if (p.size() > n + 1 && !strncasecmp(p.c_str(), root, n) && p[n] == '/') return p.substr(n + 1);
        if (p.size() > 1 && p[0] == '/') return p.substr(1);
        return p;
    }

    const char *GetName() const override { return name_; }
    const char *GetDisplayName() const override { return GetName(); }

    Result GetTotalSpace(const char *, s64 *out) override { return GetFreeSpace(nullptr, out); }
    Result GetFreeSpace(const char *, s64 *out) override {
        if (where_ == HOME_SD) {
            *out = vfs_free_space(VFS_SD);
            return 0;
        }
        mutexLock(&g_job.mutex);
        bool busy = g_job.busy_locked();
        mutexUnlock(&g_job.mutex);
        if (!busy && !ui_busy()) {
            char err[200];
            int64_t free_bytes = -1;
            if (home_where_ready(HOME_NAND, &free_bytes, err, sizeof(err))) g_nand_free = free_bytes;
        }
        *out = g_nand_free;
        return 0;
    }

    Result GetEntryType(const char *path, FileAttrType *out) override {
        std::string p = path_of(path);
        if (p == "/" || p.empty()) { *out = FileAttrType_DIR; return 0; }
        if (p == "_status.txt") { *out = FileAttrType_FILE; return 0; }
        if (current_file(p, nullptr)) { *out = FileAttrType_FILE; return 0; }
        return ams::fs::ResultPathNotFound::Value;
    }

    Result GetEntryAttributes(const char *path, haze::FileAttr *out) override {
        std::string p = path_of(path);
        uint64_t stream_size = 0;
        if (p == "/" || p.empty()) {
            out->type = FileAttrType_DIR;
            return 0;
        }
        if (p == "_status.txt") {
            out->type = FileAttrType_FILE;
            out->size = STATUS_FILE_SIZE;
            out->ctime = out->mtime = (uint64_t)time(nullptr);
            return 0;
        }
        if (current_file(p, &stream_size)) {
            out->type = FileAttrType_FILE;
            out->size = stream_size;
            out->ctime = out->mtime = (uint64_t)time(nullptr);
            return 0;
        }
        return ams::fs::ResultPathNotFound::Value;
    }

    Result CreateFile(const char *path, s64 size) override {
        std::string p = path_of(path);
        if (!nsp_is_dump(p.c_str()) || size <= 0 || p.find('/') != std::string::npos)
            return ams::fs::ResultNotImplemented::Value;
        char err[300];
        bool stream = streams(p, where_);
        if (stream && g_recv.busy()) snprintf(err, sizeof(err), "Another file is still being received.");
        bool ok = stream ? !g_recv.busy() && g_job.begin(p.c_str(), (uint64_t)size, where_, err, sizeof(err))
                         : !g_job.busy_now(err, sizeof(err)) && g_recv.begin(p, (uint64_t)size, where_, err, sizeof(err));
        if (!ok) {
            app_log("MTP: rejected %s: %s", p.c_str(), err);
            return ams::fs::ResultNotImplemented::Value;
        }
        if (stream) g_recv.clear_last();
        app_log("MTP: receiving %s (%llu bytes) into %s%s", p.c_str(), (unsigned long long)size, GetName(),
                stream ? "" : ", to the SD card first");
        return 0;
    }

    Result DeleteFile(const char *) override { return ams::fs::ResultNotImplemented::Value; }
    Result RenameFile(const char *, const char *) override { return ams::fs::ResultNotImplemented::Value; }

    Result OpenFile(const char *path, FileOpenMode mode, File *out_file) override {
        if (mode != FileOpenMode_READ && mode != FileOpenMode_WRITE) return ams::fs::ResultNotImplemented::Value;
        auto f = new (std::nothrow) VirtualFile;
        if (!f) return ams::fs::ResultNotImplemented::Value;
        std::string p = path_of(path);
        f->status = p == "_status.txt";
        f->recv = !f->status && g_recv.matches(p, nullptr);
        if (mode == FileOpenMode_READ && !f->status) {
            delete f;
            return ams::fs::ResultNotImplemented::Value;
        }
        if (f->status) f->snapshot = status_snapshot();
        out_file->impl = f;
        return 0;
    }

    Result GetFileSize(File *file, s64 *out_size) override {
        auto f = static_cast<VirtualFile *>(file->impl);
        uint64_t rs = 0;
        if (f && f->status) {
            *out_size = (s64)STATUS_FILE_SIZE;
        } else if (f && f->recv && g_recv.matches(g_recv.name, &rs)) {
            *out_size = (s64)rs;
        } else {
            mutexLock(&g_job.mutex);
            *out_size = (s64)g_job.stream.size;
            mutexUnlock(&g_job.mutex);
        }
        return 0;
    }

    Result SetFileSize(File *file, s64 size) override {
        auto f = static_cast<VirtualFile *>(file->impl);
        uint64_t rs = 0;
        if (f && f->recv) return g_recv.matches(g_recv.name, &rs) && size >= 0 && (uint64_t)size == rs
                                      ? 0 : ams::fs::ResultNotImplemented::Value;
        mutexLock(&g_job.mutex);
        bool ok = size >= 0 && (uint64_t)size == g_job.stream.size;
        mutexUnlock(&g_job.mutex);
        return ok ? 0 : ams::fs::ResultNotImplemented::Value;
    }

    Result ReadFile(File *file, s64 off, void *buf, u64 read_size, u64 *out_bytes_read) override {
        auto f = static_cast<VirtualFile *>(file->impl);
        if (!f || !f->status || off < 0) return ams::fs::ResultNotImplemented::Value;
        size_t at = (size_t)off;
        if (at >= f->snapshot.size()) { *out_bytes_read = 0; return 0; }
        size_t n = std::min<size_t>(read_size, f->snapshot.size() - at);
        memcpy(buf, f->snapshot.data() + at, n);
        *out_bytes_read = n;
        return 0;
    }

    Result WriteFile(File *file, s64 off, const void *buf, u64 write_size) override {
        g_job.note_write();
        auto f = static_cast<VirtualFile *>(file->impl);
        if (!f || f->status) return ams::fs::ResultNotImplemented::Value;
        if (f->recv) return off >= 0 && !g_recv.write((uint64_t)off, buf, (size_t)write_size)
                                ? 0 : ams::fs::ResultNotImplemented::Value;
        if (off < 0 || nup_stream_write(&g_job.stream, (uint64_t)off, buf, (size_t)write_size)) {
            mutexLock(&g_job.mutex);
            bool failed_job = g_job.state == JobState::Failed;
            mutexUnlock(&g_job.mutex);
            if (failed_job) return 0;
            app_log("MTP: stream write failed: %s", nup_stream_error(&g_job.stream));
            return ams::fs::ResultNotImplemented::Value;
        }
        return 0;
    }

    void CloseFile(File *file) override {
        auto f = static_cast<VirtualFile *>(file->impl);
        if (f && f->recv) g_recv.finish();
        else if (f && !f->status) nup_stream_finish(&g_job.stream);
        delete f;
        file->impl = nullptr;
    }

    Result CreateDirectory(const char *) override { return ams::fs::ResultNotImplemented::Value; }
    Result DeleteDirectoryRecursively(const char *) override { return ams::fs::ResultNotImplemented::Value; }
    Result RenameDirectory(const char *, const char *) override { return ams::fs::ResultNotImplemented::Value; }

    Result OpenDirectory(const char *path, Dir *out_dir) override {
        if (path_of(path) != "/") return ams::fs::ResultPathNotFound::Value;
        auto d = new (std::nothrow) VirtualDir;
        if (!d) return ams::fs::ResultNotImplemented::Value;
        d->names.emplace_back("_status.txt");
        mutexLock(&g_job.mutex);
        if (g_job.session_file_valid) d->names.emplace_back(g_job.session_file_name);
        mutexUnlock(&g_job.mutex);
        mutexLock(&g_recv.mutex);
        if (g_recv.active) d->names.emplace_back(g_recv.name);
        mutexUnlock(&g_recv.mutex);
        out_dir->impl = d;
        return 0;
    }

    Result ReadDirectory(Dir *d, s64 *out_total_entries, size_t max_entries, DirEntry *buf) override {
        auto dir = static_cast<VirtualDir *>(d->impl);
        if (!dir) return ams::fs::ResultPathNotFound::Value;
        size_t count = 0;
        while (dir->pos < dir->names.size() && count < max_entries) {
            snprintf(buf[count].name, sizeof(buf[count].name), "%s", dir->names[dir->pos++].c_str());
            count++;
        }
        *out_total_entries = (s64)count;
        return 0;
    }

    Result GetDirectoryEntryCount(Dir *d, s64 *out_count) override {
        auto dir = static_cast<VirtualDir *>(d->impl);
        if (!dir) return ams::fs::ResultPathNotFound::Value;
        *out_count = (s64)dir->names.size();
        return 0;
    }

    void CloseDirectory(Dir *d) override {
        delete static_cast<VirtualDir *>(d->impl);
        d->impl = nullptr;
    }

private:
    HomeWhere where_;
    char name_[32];
};

}

static Result settings_ready() {
    Result rc = setsysInitialize();
    if (R_FAILED(rc)) return rc;
    SetSysSerialNumber serial;
    SetSysFirmwareVersion firmware;
    rc = setsysGetSerialNumber(&serial);
    if (R_SUCCEEDED(rc)) rc = setsysGetFirmwareVersion(&firmware);
    setsysExit();
    return rc;
}

bool mtp_install_start(char *err, size_t errn) {
    if (g_running) return true;
    Result settings = settings_ready();
    if (R_FAILED(settings)) {
        snprintf(err, errn, "USB could not be started: the console's settings could not be read (0x%x).", settings);
        return false;
    }
    static bool inited = false;
    if (!inited) {
        g_job.init();
        g_recv.init();
        mutexInit(&g_queue_mutex);
        inited = true;
    }
    g_job.enabled = true;
    char in_dir[SS_PATH_MAX + 16];
    snprintf(in_dir, sizeof(in_dir), "%s/usb-in", SS_ROOT);
    if (vfs_stat(VFS_SD, in_dir, NULL, NULL) == 0) vfs_rmtree(VFS_SD, in_dir);
    char nand_err[200], sd_err[200];
    int64_t nand_free = -1, sd_free = -1;
    if (home_where_ready(HOME_NAND, &nand_free, nand_err, sizeof(nand_err))) g_nand_free = nand_free;
    g_sd_express = home_where_ready(HOME_SD, &sd_free, sd_err, sizeof(sd_err));
    if (!g_sd_express) app_log("MTP: Add Home (SD) copies to the card first: %s", sd_err);
    haze::FsEntries entries;
    entries.emplace_back(std::make_shared<InstallProxy>(HOME_SD, !g_sd_express));
    entries.emplace_back(std::make_shared<InstallProxy>(HOME_NAND, false));
    haze::log_file_init();
    if (!haze::Initialize([](const haze::CallbackData *data) {
            (void)data;
        }, entries, 0x057e, 0x201d, "SeedSwap MTP Install", true)) {
        snprintf(err, errn, "USB could not be started. If another app is using MTP, close it first.");
        g_job.enabled = false;
        return false;
    }
    g_running = true;
    app_log("MTP: started");
    return true;
}

void mtp_install_stop(void) {
    if (!g_running) return;
    g_job.cancel();
    haze::Exit();
    g_recv.cancel();
    haze::log_file_exit();
    g_running = false;
    g_job.reset_locked();
    app_log("MTP: stopped");
}

bool mtp_install_running(void) { return g_running; }

bool mtp_install_busy(void) {
    if (!g_running) return false;
    mutexLock(&g_job.mutex);
    bool busy = g_job.busy_locked();
    mutexUnlock(&g_job.mutex);
    return busy || g_recv.busy();
}

int mtp_install_take(UsbItem *out, int max) {
    mutexLock(&g_queue_mutex);
    int n = 0;
    bool quiet = !g_running || plat_ms() - g_last_activity >= 4000;
    if (quiet && !g_ui_busy) {
        while (n < max && !g_queue.empty()) {
            out[n++] = g_queue.front();
            g_queue.erase(g_queue.begin());
        }
    }
    mutexUnlock(&g_queue_mutex);
    if (n && g_running && (mtp_install_busy())) {
        mutexLock(&g_queue_mutex);
        g_queue.insert(g_queue.begin(), out, out + n);
        mutexUnlock(&g_queue_mutex);
        n = 0;
    }
    return n;
}

void mtp_install_ui_busy(bool busy) {
    mutexLock(&g_queue_mutex);
    g_ui_busy = busy;
    g_last_activity = plat_ms();
    mutexUnlock(&g_queue_mutex);
}

bool mtp_install_take_changed(void) {
    if (!g_running) {
        bool c = g_changed;
        g_changed = false;
        return c;
    }
    mutexLock(&g_job.mutex);
    bool c = g_changed;
    g_changed = false;
    mutexUnlock(&g_job.mutex);
    return c;
}

bool mtp_install_slow_sd(void) { return g_running && !g_sd_express; }

void mtp_install_status(char *out, size_t n) { snprintf(out, n, "%s", all_status().c_str()); }
