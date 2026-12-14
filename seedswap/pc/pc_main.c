// SPDX-License-Identifier: GPL-2.0-only
#include "../source/convert.h"
#include "../source/home.h"
#include "../source/model.h"
#include "../source/nup.h"
#include "../source/nupkg.h"
#include "../source/pkg.h"
#include "../source/slim.h"
#include "../source/platform.h"
#include "../source/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "pc_main.h"

#define SLIM_MAX_FILES 4096

static void env_set(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

static Library g_lib;
static int g_last_pct = -1;
static bool g_machine;
static char g_game_id[24], g_game_name[128], g_game_version[32];
static uint64_t g_app_id;

static bool progress(float frac, const char *text) {
    int pct = frac < 0 ? -1 : (int)(frac * 100.0f + 0.5f);
    if (g_machine) {
        static char last[160];
        if (pct != g_last_pct || strncmp(last, text ? text : "", sizeof(last) - 1)) {
            g_last_pct = pct;
            snprintf(last, sizeof(last), "%s", text ? text : "");
            printf("@P %d %s\n", pct, last);
            fflush(stdout);
        }
        return true;
    }
    if (pct != g_last_pct) {
        g_last_pct = pct;
        if (pct >= 0) fprintf(stderr, "\r[%3d%%] %-70.70s", pct, text ? text : "");
        else fprintf(stderr, "\r[ ...] %-70.70s", text ? text : "");
        fflush(stderr);
    }
    return true;
}

static int usage(void) {
    fprintf(stderr, "usage: seedswap-pc prepare --out <folder> --keys <folder> <base dump> [<update dump>] [--machine]\n"
                    "       seedswap-pc <staging-sd> prepare <SD-relative base dump> [<SD-relative update dump>]\n"
                    "       seedswap-pc <staging-sd> convert <base> [<update>]\n"
                    "       seedswap-pc <staging-sd> slim <dump> <out.slim>\n");
    return 2;
}

static int do_convert(const char *base, const char *update) {
    lib_load(&g_lib);
    static char keys[SS_PATH_MAX + 16];
    const char *places[] = {"/switch/prod.keys", NULL};
    char own[SS_PATH_MAX + 16];
    snprintf(own, sizeof(own), "%s/prod.keys", SS_ROOT);
    places[1] = own;
    keys[0] = 0;
    for (int k = 0; k < 2; k++) {
        bool d = false;
        if (vfs_stat(VFS_SD, places[k], &d, NULL) == 0 && !d) { snprintf(keys, sizeof(keys), "%s", places[k]); break; }
    }
    if (!keys[0]) {
        fprintf(stderr, "No prod.keys at SD:/switch/prod.keys in the staging folder.\n");
        return 1;
    }
    printf("Keys: SD:%s%s\n", keys, title_keys_path() ? " (+ title.keys)" : "");
    printf("Nintendo patcher (cmptldr.nso): %s\n", g_lib.patcher_present ? "present, patches will be applied" :
           "not present, the console will offer the patches later");

    static ConvertPlan plan;
    char err[600] = "";
    if (!convert_plan(&g_lib, base, update, keys, &plan, err, sizeof(err))) {
        fprintf(stderr, "Plan failed: %s\n", err);
        return 1;
    }
    printf("Game %016llx, version %s, %d program(s)%s\n", (unsigned long long)plan.app_id, plan.display_version,
           plan.count, plan.has_update ? ", with update" : "");
    int pi = 0;
    for (int i = 0; i < plan.count; i++) {
        const ConvertProgram *p = &plan.programs[i];
        printf("  [%d] %016llx %s  romfs %.2f GB%s %s\n", i, (unsigned long long)p->program_id, p->name,
               (double)p->romfs_size / 1e9, p->romfs_packed ? " (packed)" : "", p->note);
        if (p->program_id == plan.app_id) pi = i;
    }
    const char *why = convert_blocker(&g_lib, &plan, pi, false);
    if (why) {
        fprintf(stderr, "Blocked: %s\n", why);
        return 1;
    }
    static ConvertResult res;
    memset(&res, 0, sizeof(res));
    bool ok = convert_run(&g_lib, &plan, pi, false, keys, progress, &res, err, sizeof(err));
    fprintf(stderr, "\n");
    if (!ok) {
        fprintf(stderr, "Convert failed: %s\n", err);
        return 1;
    }
    printf("Converted: %s (%s) into SD:%s/games/%s\n", res.name, res.version, SS_ROOT, res.id);
    snprintf(g_game_id, sizeof(g_game_id), "%s", res.id);
    snprintf(g_game_name, sizeof(g_game_name), "%s", res.name);
    snprintf(g_game_version, sizeof(g_game_version), "%s", res.version);
    g_app_id = plan.app_id;
    printf("  romfs %.2f GB, %d s\n", (double)res.romfs_size / 1e9, res.seconds);
    if (res.fixes[0]) printf("  fixes: %s (%d applied, %d failed)\n", res.fixes, res.fixes_applied, res.fixes_failed);
    if (res.compat[0]) printf("  Nintendo patches: %s\n", res.compat);
    if (res.dlc[0]) printf("  DLC: %s\n", res.dlc);
    if (res.warnings[0]) printf("  warnings: %s\n", res.warnings);
    return 0;
}

static int file_cb(void *user, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read(user, (int64_t)off, buf, n, &got) == 0 && got == n ? 0 : -1;
}

static const char *find_keys(void) {
    static char keys[SS_PATH_MAX + 16];
    char own[SS_PATH_MAX + 16];
    snprintf(own, sizeof(own), "%s/prod.keys", SS_ROOT);
    const char *places[] = {"/switch/prod.keys", own};
    for (int k = 0; k < 2; k++) {
        bool d = false;
        if (vfs_stat(VFS_SD, places[k], &d, NULL) == 0 && !d) {
            snprintf(keys, sizeof(keys), "%s", places[k]);
            return keys;
        }
    }
    return NULL;
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

typedef struct {
    uint64_t off, len;
    int entry;
    uint64_t from;
} OutRange;

static int range_add(OutRange *r, int n, uint64_t off, uint64_t len, int entry, uint64_t from) {
    if (!len) return n;
    if (n && r[n - 1].off + r[n - 1].len == off && r[n - 1].entry == entry && r[n - 1].from + r[n - 1].len == from) {
        r[n - 1].len += len;
        return n;
    }
    if (n >= SLIM_MAX_RANGES) return -1;
    r[n] = (OutRange){off, len, entry, from};
    return n + 1;
}

static int do_slim(const char *in_path, const char *out_path) {
    const char *keys_path = find_keys();
    if (!keys_path) {
        fprintf(stderr, "No prod.keys at SD:/switch/prod.keys in the staging folder.\n");
        return 1;
    }
    char *keys = keys_read(keys_path);
    VfsFile *in = vfs_open(VFS_SD, in_path, false);
    if (!in) {
        fprintf(stderr, "%s can't be opened (%s).\n", in_path, vfs_last_error());
        free(keys);
        return 1;
    }
    char err[400] = "";
    Pkg *p = pkg_open(file_cb, in, (uint64_t)vfs_size(in), keys, err, sizeof(err));
    if (keys) memset(keys, 0, strlen(keys));
    free(keys);
    if (!p) {
        fprintf(stderr, "%s: %s\n", in_path, err);
        vfs_close(in);
        return 1;
    }
    int rc = 1, count = p->count, nr = 0;
    if (count > SLIM_MAX_FILES) {
        fprintf(stderr, "%s holds too many files (%d).\n", in_path, count);
        pkg_close(p);
        vfs_close(in);
        return 1;
    }
    static uint64_t sizes[SLIM_MAX_FILES], at[SLIM_MAX_FILES];
    static char names[SLIM_MAX_FILES][64];
    static OutRange r[SLIM_MAX_RANGES];
    VfsFile *out = NULL;
    uint8_t *head = NULL, *buf = NULL, *table = NULL;
    for (int k = 0; k < count; k++) {
        const PkgEntry *e = &p->entries[k];
        snprintf(names[k], sizeof(names[k]), "%s", e->name);
        sizes[k] = e->size;
        if (e->ncz) {
            Nca n;
            if (!nca_open(p, k, &n, err, sizeof(err))) {
                fprintf(stderr, "%s: %s\n", e->name, err);
                goto done;
            }
            sizes[k] = n.size;
            nca_close(&n);
            size_t L = strlen(names[k]);
            if (L > 4 && !strcmp(names[k] + L - 4, ".ncz")) memcpy(names[k] + L - 4, ".nca", 4);
        }
    }
    static int ord[SLIM_MAX_FILES];
    int no = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < count; k++)
            if ((p->entries[k].nca && p->entries[k].content_type == NCA_PROGRAM) == (pass == 1)) ord[no++] = k;
    size_t names_len = 0;
    for (int k = 0; k < count; k++) names_len += strlen(names[k]) + 1;
    size_t head_n = 16 + 0x18 * (size_t)count + names_len;
    size_t head_pad = (head_n + 0x1f) & ~(size_t)0x1f;
    if (!(head = calloc(1, head_pad))) goto done;
    memcpy(head, "PFS0", 4);
    put32(head + 4, (uint32_t)count);
    put32(head + 8, (uint32_t)(names_len + head_pad - head_n));
    uint64_t pos = 0;
    size_t name_at = 0;
    for (int q = 0; q < count; q++) {
        int k = ord[q];
        uint8_t *e = head + 16 + 0x18 * q;
        put64(e, pos);
        put64(e + 8, sizes[k]);
        put32(e + 16, (uint32_t)name_at);
        memcpy(head + 16 + 0x18 * count + name_at, names[k], strlen(names[k]) + 1);
        name_at += strlen(names[k]) + 1;
        at[k] = head_pad + pos;
        pos += sizes[k];
    }
    uint64_t full = head_pad + pos, kept = 0;
    nr = range_add(r, nr, 0, head_pad, -1, 0);
    int programs = 0;
    for (int q = 0; q < count && nr >= 0; q++) {
        int k = ord[q];
        const PkgEntry *e = &p->entries[k];
        if (!(e->nca && e->content_type == NCA_PROGRAM)) {
            nr = range_add(r, nr, at[k], sizes[k], k, 0);
            continue;
        }
        programs++;
        Nca n;
        if (!nca_open(p, k, &n, err, sizeof(err))) {
            fprintf(stderr, "%s: %s\n", e->name, err);
            goto done;
        }
        uint64_t st[4], en[4];
        int idx[4], ns = 0;
        for (int i = 0; i < 4; i++) {
            uint64_t a = (uint64_t)rd32(n.header + 0x240 + 16 * i) * 0x200, b = (uint64_t)rd32(n.header + 0x244 + 16 * i) * 0x200;
            const uint8_t *fs = n.header + 0x400 + 0x200 * i;
            if (!a || a >= b) continue;
            printf("  %s section %d: %s, %llu bytes%s\n", e->name, i, fs[2] == 0 ? "RomFS" : "PFS0",
                   (unsigned long long)(b - a), fs[2] == 0 ? " (left out)" : "");
            if (fs[2] == 0) continue;
            int j = ns++;
            while (j > 0 && st[j - 1] > a) { st[j] = st[j - 1]; en[j] = en[j - 1]; idx[j] = idx[j - 1]; j--; }
            st[j] = a; en[j] = b; idx[j] = i;
        }
        nca_close(&n);
        nr = range_add(r, nr, at[k], 0xc00, k, 0);
        for (int i = 0; i < ns && nr >= 0; i++) {
            uint64_t a = st[i] < 0xc00 ? 0xc00 : st[i];
            if (en[i] > a) nr = range_add(r, nr, at[k] + a, en[i] - a, k, a);
        }
    }
    if (nr < 0) {
        fprintf(stderr, "Too many pieces for a slim package.\n");
        goto done;
    }
    if (!programs) {
        fprintf(stderr, "%s has no program NCA.\n", in_path);
        goto done;
    }
    if (!(table = calloc((size_t)nr, 16))) goto done;
    for (int i = 0; i < nr; i++) {
        put64(table + 16 * i, r[i].off);
        put64(table + 16 * i + 8, r[i].len);
        kept += r[i].len;
    }
    uint8_t sh[24] = {0};
    memcpy(sh, SLIM_MAGIC, 8);
    put64(sh + 8, full);
    put32(sh + 16, (uint32_t)nr);
    vfs_delete(VFS_SD, out_path);
    if (vfs_create(VFS_SD, out_path, 0) || !(out = vfs_open(VFS_SD, out_path, true))) {
        fprintf(stderr, "%s can't be written (%s).\n", out_path, vfs_last_error());
        goto done;
    }
    uint64_t w = 0;
    if (vfs_write(out, 0, sh, sizeof(sh)) || vfs_write(out, 24, table, (size_t)nr * 16)) goto write_fail;
    w = 24 + (uint64_t)nr * 16;
    const size_t CH = 8u << 20;
    if (!(buf = malloc(CH))) goto done;
    for (int i = 0; i < nr; i++) {
        Nca n;
        const PkgEntry *e = r[i].entry >= 0 ? &p->entries[r[i].entry] : NULL;
        bool is_nca = e && (e->ncz || e->nca);
        if (is_nca && !nca_open(p, r[i].entry, &n, err, sizeof(err))) {
            fprintf(stderr, "%s: %s\n", e->name, err);
            goto done;
        }
        for (uint64_t o = 0; o < r[i].len;) {
            size_t c = r[i].len - o < CH ? (size_t)(r[i].len - o) : CH;
            bool ok = !e ? (memcpy(buf, head + r[i].from + o, c), true)
                    : is_nca ? nca_read_raw(&n, r[i].from + o, buf, c)
                             : file_cb(in, e->offset + r[i].from + o, buf, c) == 0;
            if (!ok) {
                fprintf(stderr, "%s couldn't be read.\n", e ? e->name : "header");
                if (is_nca) nca_close(&n);
                goto done;
            }
            if (vfs_write(out, (int64_t)w, buf, c)) {
                if (is_nca) nca_close(&n);
                goto write_fail;
            }
            w += c;
            o += c;
        }
        if (is_nca) nca_close(&n);
    }
    if (vfs_flush(out)) goto write_fail;
    printf("Slim package: %.2f MB of the dump's %.2f MB (%d pieces)\n", (double)w / 1e6, (double)full / 1e6, nr);
    rc = 0;
    goto done;
write_fail:
    fprintf(stderr, "Writing %s failed (%s).\n", out_path, vfs_last_error());
done:
    if (out) vfs_close(out);
    if (rc) vfs_delete(VFS_SD, out_path);
    free(head);
    free(buf);
    free(table);
    pkg_close(p);
    vfs_close(in);
    return rc;
}

static void step(int n, int of, const char *what) {
    if (!g_machine) return;
    g_last_pct = -2;
    printf("@S %d %d %s\n", n, of, what);
    fflush(stdout);
}

static int do_prepare(const char *base, const char *update) {
    if (nup_is_name(base) && update) {
        fprintf(stderr, "A .nup holds its update already; give only the .nup.\n");
        return 2;
    }
    int steps = nup_is_name(base) || !update ? 2 : 3;
    step(1, steps, "Converting the game");
    int rc = do_convert(base, update);
    if (rc) return rc;
    char dir[160], out[220], ini[1024];
    snprintf(dir, sizeof(dir), "%s/prepared/%016llx", SS_ROOT, (unsigned long long)g_app_id);
    vfs_rmtree(VFS_SD, dir);
    if (!mkdirs(VFS_SD, dir)) {
        fprintf(stderr, "SD:%s can't be made.\n", dir);
        return 1;
    }
    if (nup_is_name(base)) {
        char built[96], err[400] = "";
        NupHomeStyle style;
        memset(&style, 0, sizeof(style));
        printf("HOME package from the .nup:\n");
        step(2, steps, "Making the HOME package");
        if (!nupkg_build(base, &style, built, sizeof(built), progress, err, sizeof(err))) {
            fprintf(stderr, "\nThe HOME package couldn't be made: %s\n", err);
            return 1;
        }
        fprintf(stderr, "\n");
        snprintf(out, sizeof(out), "%s/home.nsp", dir);
        if (vfs_rename(VFS_SD, built, out) != 0) {
            fprintf(stderr, "SD:%s can't be moved to SD:%s.\n", built, out);
            return 1;
        }
        int64_t size = 0;
        vfs_stat(VFS_SD, out, NULL, &size);
        printf("  %.2f MB\n", (double)size / 1e6);
        snprintf(ini, sizeof(ini), "title_id=%016llx\nname=%s\nversion=%s\ngame=%s\nkind=nup\nbase=home.nsp\n",
                 (unsigned long long)g_app_id, g_game_name, g_game_version, g_game_id);
    } else {
        printf("Slim package of the base game:\n");
        step(2, steps, "Packing the base game for HOME");
        snprintf(out, sizeof(out), "%s/base.slim", dir);
        if ((rc = do_slim(base, out))) return rc;
        if (update) {
            printf("Slim package of the update:\n");
            step(3, steps, "Packing the update for HOME");
            snprintf(out, sizeof(out), "%s/update.slim", dir);
            if ((rc = do_slim(update, out))) return rc;
        }
        snprintf(ini, sizeof(ini), "title_id=%016llx\nname=%s\nversion=%s\ngame=%s\nbase=base.slim\nupdate=%s\n",
                 (unsigned long long)g_app_id, g_game_name, g_game_version, g_game_id, update ? "update.slim" : "");
    }
    snprintf(out, sizeof(out), "%s/prepared.ini", dir);
    if (!write_text(VFS_SD, out, ini)) {
        fprintf(stderr, "SD:%s can't be written.\n", out);
        return 1;
    }
    printf("PREPARED %s %016llx\n", g_game_id, (unsigned long long)g_app_id);
    return 0;
}

#ifndef _WIN32
static int do_home(const char *mode, const char *base, const char *update) {
    lib_load(&g_lib);
    const char *keys = find_keys();
    HomeTarget t;
    memset(&t, 0, sizeof(t));
    t.where = HOME_NAND;
    char exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80];
    if (!strcmp(mode, "stub")) t.files = HOME_FILES_STUB;
    else if (!strcmp(mode, "library")) t.files = HOME_FILES_LIBRARY;
    else if (!strcmp(mode, "dump")) t.files = HOME_FILES_DUMP;
    else return usage();
    if (t.files == HOME_FILES_LIBRARY) {
        int gi = -1;
        for (int i = 0; i < g_lib.count; i++)
            if (g_lib.games[i].title_id) gi = i;
        if (gi < 0 || !lib_game_files(&g_lib, gi, exefs, sizeof(exefs), romfs, sizeof(romfs))) {
            fprintf(stderr, "No game in the staging library.\n");
            return 1;
        }
        t.exefs = exefs;
        t.romfs = romfs;
    }
    char err[600] = "";
    HomeInstall res;
    memset(&res, 0, sizeof(res));
    bool ok = home_install(base, update, keys, &t, NULL, 0, progress, &res, err, sizeof(err));
    fprintf(stderr, "\n");
    if (!ok) {
        fprintf(stderr, "Add to HOME failed: %s\n", err);
        return 1;
    }
    printf("On HOME: %016llx %s v%s, %d contents, %lld bytes\n", (unsigned long long)res.app_id, res.name,
           res.display_version, res.contents, (long long)res.bytes);
    return 0;
}
#endif

static bool copy_file(const char *from, const char *to) {
    VfsFile *a = vfs_open(VFS_SD, from, false), *b = NULL;
    int64_t n = a ? vfs_size(a) : -1;
    uint8_t *buf = n >= 0 && n < (64 << 20) ? malloc((size_t)n + 1) : NULL;
    size_t got = 0;
    bool ok = buf && vfs_read(a, 0, buf, (size_t)n, &got) == 0 && got == (size_t)n;
    vfs_delete(VFS_SD, to);
    ok = ok && vfs_create(VFS_SD, to, 0) == 0 && (b = vfs_open(VFS_SD, to, true)) && vfs_write(b, 0, buf, (size_t)n) == 0;
    if (b) vfs_close(b);
    if (a) vfs_close(a);
    if (buf) memset(buf, 0, (size_t)n);
    free(buf);
    return ok;
}

static bool host_mkdirs(const char *abs) {
    char cur[1300];
    size_t n = 0;
    for (const char *p = abs; *p; p++) {
        if ((*p == '/' || *p == '\\') && n > 0) {
            cur[n] = 0;
            char at[1310];
            snprintf(at, sizeof(at), "/@/%s", cur);
            vfs_mkdir(VFS_SD, at);
        }
        if (n + 1 >= sizeof(cur)) return false;
        cur[n++] = *p;
    }
    cur[n] = 0;
    char at[1310];
    bool dir = false;
    snprintf(at, sizeof(at), "/@/%s", cur);
    vfs_mkdir(VFS_SD, at);
    return vfs_stat(VFS_SD, at, &dir, NULL) == 0 && dir;
}

static void say_error(const char *fmt, const char *a) {
    if (g_machine) printf("@E "), printf(fmt, a), printf("\n"), fflush(stdout);
    else fprintf(stderr, fmt, a), fputc('\n', stderr);
}

static int do_prepare_out(const char *out_arg, const char *keys_arg, const char *base_arg, const char *update_arg) {
    static char out[1024], keys[1024], base[1024], update_buf[1024];
    const char *update = update_arg ? update_buf : NULL;
    const char *args[4] = {out_arg, keys_arg, base_arg, update_arg};
    char *bufs[4] = {out, keys, base, update_buf};
    for (int i = 0; i < 4; i++) {
        if (!args[i]) continue;
        if (strlen(args[i]) >= sizeof(out)) {
            say_error("This path is too long: %s", args[i]);
            return 1;
        }
        snprintf(bufs[i], sizeof(out), "%s", args[i]);
        for (char *p = bufs[i]; *p; p++)
            if (*p == '\\') *p = '/';
        size_t n = strlen(bufs[i]);
        while (n > 1 && bufs[i][n - 1] == '/') bufs[i][--n] = 0;
    }
    char stage[1200], saves[1300], b[1200], u[1200], from[1300], to[1300], dst[1300];
    snprintf(stage, sizeof(stage), "%s/.seedswap-staging", out);
    snprintf(saves, sizeof(saves), "%s/.pc-saves", stage);
    env_set("SEEDSWAP_SD", stage);
    env_set("SEEDSWAP_SAVES", saves);
    if (!plat_init()) return 1;
    snprintf(to, sizeof(to), "/@/%s", stage);
    vfs_rmtree(VFS_SD, to);
    if (!host_mkdirs(stage) || !mkdirs(VFS_SD, "/switch/seedswap/system")) {
        say_error("The output folder %s can't be written.", out);
        return 1;
    }
    ss_paths_init();
    app_log("seedswap-pc %s started", SEEDSWAP_VERSION);
    int rc = 1;
    static const char *KEYS[][2] = {{"prod.keys", "/switch/prod.keys"}, {"title.keys", "/switch/title.keys"},
                                    {"cmptldr.nso", "/switch/seedswap/system/cmptldr.nso"}};
    for (int k = 0; k < 3; k++) {
        bool dir = false;
        snprintf(from, sizeof(from), "/@/%s/%s", keys, KEYS[k][0]);
        if (vfs_stat(VFS_SD, from, &dir, NULL) != 0 || dir) {
            if (k == 0) {
                say_error("There's no prod.keys in %s.", keys);
                goto done;
            }
            continue;
        }
        if (!copy_file(from, KEYS[k][1])) {
            say_error("%s couldn't be read.", from + 3);
            goto done;
        }
    }
    snprintf(b, sizeof(b), "/@/%s", base);
    if (update) snprintf(u, sizeof(u), "/@/%s", update);
    if ((rc = do_prepare(b, update ? u : NULL))) goto done;
    rc = 1;
    const char *what[2][2] = {{"games", g_game_id}, {"prepared", NULL}};
    char app[24];
    snprintf(app, sizeof(app), "%016llx", (unsigned long long)g_app_id);
    what[1][1] = app;
    for (int i = 0; i < 2; i++) {
        snprintf(from, sizeof(from), "%s/%s/%s", SS_ROOT, what[i][0], what[i][1]);
        snprintf(dst, sizeof(dst), "%s/switch/seedswap/%s", out, what[i][0]);
        host_mkdirs(dst);
        snprintf(to, sizeof(to), "/@/%s/%s", dst, what[i][1]);
        vfs_rmtree(VFS_SD, to);
        if (vfs_rename(VFS_SD, from, to) != 0) {
            say_error("The finished files couldn't be moved into the output folder (%s).", vfs_last_error());
            goto done;
        }
    }
    if (g_machine) printf("@D %s|%s|%s|%s\n", g_game_id, app, g_game_name, g_game_version), fflush(stdout);
    else printf("\nReady in %s/switch/seedswap: games/%s and prepared/%s\n", out, g_game_id, app);
    rc = 0;
done:
    snprintf(to, sizeof(to), "/@/%s", stage);
    vfs_rmtree(VFS_SD, to);
    return rc;
}

int pc_main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (!getenv("SEEDSWAP_TIME")) {
        char now[32];
        time_t t = time(NULL);
        strftime(now, sizeof(now), "%Y-%m-%d %H:%M", localtime(&t));
        env_set("SEEDSWAP_TIME", now);
    }
    if (!strcmp(argv[1], "prepare")) {
        const char *out = NULL, *keys = NULL, *files[2] = {NULL, NULL};
        int nf = 0;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
            else if (!strcmp(argv[i], "--keys") && i + 1 < argc) keys = argv[++i];
            else if (!strcmp(argv[i], "--machine")) g_machine = true;
            else if (nf < 2) files[nf++] = argv[i];
            else return usage();
        }
        if (!out || !keys || !files[0]) return usage();
        int rc = do_prepare_out(out, keys, files[0], files[1]);
        plat_exit();
        return rc;
    }
    if (argc < 3) return usage();
    char saves[1024];
    snprintf(saves, sizeof(saves), "%s/.pc-saves", argv[1]);
#ifndef _WIN32
    mkdir(saves, 0755);
#endif
    env_set("SEEDSWAP_SD", argv[1]);
    env_set("SEEDSWAP_SAVES", saves);
    if (!plat_init()) return 1;
    ss_paths_init();
    app_log("seedswap-pc %s started", SEEDSWAP_VERSION);
    int rc;
    if (!strcmp(argv[2], "prepare") && argc >= 4) rc = do_prepare(argv[3], argc >= 5 ? argv[4] : NULL);
    else if (!strcmp(argv[2], "convert") && argc >= 4) rc = do_convert(argv[3], argc >= 5 ? argv[4] : NULL);
    else if (!strcmp(argv[2], "slim") && argc >= 5) rc = do_slim(argv[3], argv[4]);
#ifndef _WIN32
    else if (!strcmp(argv[2], "home") && argc >= 5) rc = do_home(argv[3], argv[4], argc >= 6 ? argv[5] : NULL);
#endif
    else rc = usage();
    plat_exit();
    return rc;
}

#ifndef PC_NO_MAIN
int main(int argc, char **argv) { return pc_main(argc, argv); }
#endif
