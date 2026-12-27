/* Host-side recovery test for A/B/C interrupted-install leftovers.
 * Links the REAL home_prebuild.c and convert.c (gc-sections drops unused code)
 * and stubs only the Switch VFS / NCM layers with POSIX files.
 *
 * Build (nx2-devkit container, host gcc):
 *   gcc -O2 -std=gnu11 -ffunction-sections -fdata-sections -Wl,--gc-sections \
 *       -I../seedswap/source test_recovery.c ../seedswap/source/home_prebuild.c \
 *       ../seedswap/source/convert.c -o test_recovery
 */
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../seedswap/source/home_prebuild.h"
#include "../seedswap/source/convert.h"
#include "../seedswap/source/util.h"

char SS_ROOT[SS_PATH_MAX] = "/tmp/ss_rec", SS_CONFIG[SS_PATH_MAX] = "/tmp/ss_rec";
char NSP_DIR[SS_PATH_MAX], HOME_DIR[SS_PATH_MAX], HOSTS_DIR[SS_PATH_MAX], MODS_DIR[SS_PATH_MAX];
char NUPKG_DIR[SS_PATH_MAX], KLFS_HOSTS_INI[SS_PATH_MAX], COMPAT_PATCHER[SS_PATH_MAX], COMPAT_PATCHER_TRY[SS_PATH_MAX];
char LEGACY_HOST_NPDM[SS_PATH_MAX], CONFIG_INI[SS_PATH_MAX], LOG_PATH[SS_PATH_MAX], GAMES_DIR[SS_PATH_MAX];
char SAVES_DIR[SS_PATH_MAX], BACKUPS_DIR[SS_PATH_MAX], SYSTEM_DIR[SS_PATH_MAX], STATE_INI[SS_PATH_MAX];
char JOURNAL_INI[SS_PATH_MAX];

static char g_root[512];
static const char *g_last_err = "ok";
static int g_verbose = 0;

void app_log(const char *fmt, ...) {
    if (!g_verbose) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap);
}
const char *vfs_last_error(void) { return g_last_err; }
const char *home_last_error(void) { return g_last_err; }

static void join(char *out, size_t n, const char *a, const char *b) {
    snprintf(out, n, "%s/%s", a, b);
}
static bool mkdir_p(const char *p) {
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s", p);
    for (char *s = tmp + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
        *s = '/';
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST;
}
bool mkdirs(VfsRoot r, const char *path) { (void)r; return mkdir_p(path); }

int vfs_stat(VfsRoot r, const char *path, bool *is_dir, int64_t *size) {
    (void)r;
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (is_dir) *is_dir = S_ISDIR(st.st_mode);
    if (size) *size = (int64_t)st.st_size;
    return 0;
}
int vfs_list(VfsRoot r, const char *dir, VfsEntry **out, int *count) {
    (void)r;
    DIR *d = opendir(dir);
    if (!d) return -1;
    VfsEntry *ents = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[600]; join(p, sizeof(p), dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        if (n == cap) { cap = cap ? cap * 2 : 16; ents = realloc(ents, (size_t)cap * sizeof(*ents)); }
        snprintf(ents[n].name, sizeof(ents[n].name), "%s", e->d_name);
        ents[n].is_dir = S_ISDIR(st.st_mode);
        ents[n].size = (int64_t)st.st_size;
        n++;
    }
    closedir(d);
    *out = ents; *count = n;
    return 0;
}
int vfs_delete(VfsRoot r, const char *path) { (void)r; return unlink(path) == 0 ? 0 : -1; }
int vfs_rmtree(VfsRoot r, const char *path) {
    (void)r;
    VfsEntry *ents = NULL; int n = 0;
    if (vfs_list(r, path, &ents, &n) == 0) {
        for (int i = 0; i < n; i++) {
            char p[600]; join(p, sizeof(p), path, ents[i].name);
            if (ents[i].is_dir) vfs_rmtree(r, p);
            else vfs_delete(r, p);
        }
        free(ents);
    }
    return rmdir(path) == 0 ? 0 : -1;
}
bool write_text(VfsRoot r, const char *path, const char *text) {
    (void)r;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(text, 1, strlen(text), f) == strlen(text);
    fclose(f);
    return ok;
}
char *read_text(VfsRoot r, const char *path, size_t max) {
    (void)r;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *t = calloc(1, max + 1);
    size_t n = fread(t, 1, max, f);
    fclose(f);
    t[n] = 0;
    return t;
}
bool ini_get(const char *text, const char *key, char *out, size_t outn) {
    size_t kl = strlen(key);
    const char *p = text;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t vlen = len - kl - 1;
            if (vlen >= outn) vlen = outn - 1;
            memcpy(out, p + kl + 1, vlen);
            out[vlen] = 0;
            return true;
        }
        p = nl ? nl + 1 : NULL;
    }
    return false;
}

/* NCM content storage simulated by two sets of 16-byte hex IDs. */
static uint8_t g_phs[16][16]; static int g_ph_n = 0;
static uint8_t g_contents[16][16]; static int g_content_n = 0;
static bool same16(const uint8_t a[16], const uint8_t b[16]) { return !memcmp(a, b, 16); }
static void add_id(uint8_t arr[16][16], int *n, const uint8_t id[16]) {
    for (int i = 0; i < *n; i++) if (same16(arr[i], id)) return;
    if (*n < 16) memcpy(arr[(*n)++], id, 16);
}
static void del_id(uint8_t arr[16][16], int *n, const uint8_t id[16]) {
    for (int i = 0; i < *n; i++) if (same16(arr[i], id)) {
        memmove(arr + i, arr + i + 1, (size_t)(--(*n) - i) * 16);
        return;
    }
}
int home_open(HomeWhere w) { (void)w; return 0; }
void home_close(void) {}
int home_placeholder_has(const uint8_t ph[16]) {
    for (int i = 0; i < g_ph_n; i++) if (same16(g_phs[i], ph)) return 1;
    return 0;
}
int home_placeholder_delete(const uint8_t ph[16]) { del_id(g_phs, &g_ph_n, ph); return 0; }
bool home_content_has(const uint8_t id[16]) {
    for (int i = 0; i < g_content_n; i++) if (same16(g_contents[i], id)) return true;
    return false;
}
int home_content_delete(const uint8_t id[16]) { del_id(g_contents, &g_content_n, id); return 0; }

static int g_pass = 0, g_fail = 0;
static void check(const char *name, bool ok) {
    printf("%-46s %s\n", name, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
}
static void reset(void) {
    g_ph_n = 0; g_content_n = 0;
    char p[600];
    snprintf(p, sizeof(p), "%s/placeholders", NUPKG_DIR);
    vfs_rmtree(VFS_SD, p);
    mkdirs(VFS_SD, p);
    snprintf(p, sizeof(p), "%s/games", g_root);
    vfs_rmtree(VFS_SD, p);
    mkdirs(VFS_SD, p);
}
static void make_id(uint8_t id[16], int seed) { memset(id, 0, 16); id[0] = (uint8_t)seed; id[15] = (uint8_t)seed; }
static void put_note(const uint8_t content[16], const uint8_t ph[16]) {
    char err[200];
    if (!home_prebuild_recovery_write(content, ph, HOME_NAND, 0x0100000000000000ull, err, sizeof(err))) {
        fprintf(stderr, "write note failed: %s\n", err); exit(2);
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "-v")) g_verbose = 1;
    snprintf(g_root, sizeof(g_root), "/tmp/ss_rec_%d", (int)getpid());
    snprintf(SS_ROOT, sizeof(SS_ROOT), "%s", g_root);
    snprintf(NUPKG_DIR, sizeof(NUPKG_DIR), "%s/home-build", g_root);
    snprintf(GAMES_DIR, sizeof(GAMES_DIR), "%s/games", g_root);
    mkdirs(VFS_SD, NUPKG_DIR);
    reset();

    uint8_t c[16], ph[16];
    char note_path[600];

    /* A: orphan main prebuild placeholder (no registered content) */
    make_id(c, 1); make_id(ph, 101);
    add_id(g_phs, &g_ph_n, ph);
    put_note(c, ph);
    home_prebuild_cleanup_orphans();
    check("A orphan main placeholder deleted", g_ph_n == 0 && !home_content_has(c));
    char ch[33]; static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) { ch[2 * i] = digits[c[i] >> 4]; ch[2 * i + 1] = digits[c[i] & 15]; }
    ch[32] = 0;
    snprintf(note_path, sizeof(note_path), "%s/placeholders/%s.ini", NUPKG_DIR, ch);
    check("A recovery note file gone", vfs_stat(VFS_SD, note_path, NULL, NULL) != 0);

    /* A2: main placeholder already registered as a real game - must NOT delete content */
    reset();
    make_id(c, 5); make_id(ph, 105);
    add_id(g_contents, &g_content_n, c);
    put_note(c, ph);
    home_prebuild_cleanup_orphans();
    check("A2 registered main content preserved", home_content_has(c));

    /* C: interrupted conversion directory with marker removed; legit directory kept */
    reset();
    char d1[600], d2[600], marker[640];
    snprintf(d1, sizeof(d1), "%s/0400aaaa00000001", GAMES_DIR);
    snprintf(d2, sizeof(d2), "%s/0400bbbb00000002", GAMES_DIR);
    mkdirs(VFS_SD, d1); mkdirs(VFS_SD, d2);
    snprintf(marker, sizeof(marker), "%s/seedswap-work.ini", d1);
    write_text(VFS_SD, marker, "program=0400aaaa00000001\n");
    char keep[640]; snprintf(keep, sizeof(keep), "%s/game.ini", d2);
    write_text(VFS_SD, keep, "id=0400bbbb00000002\n");
    char d3[600], d4[600], d5[600];
    snprintf(d3, sizeof(d3), "%s/0400cccc00000003", GAMES_DIR); /* empty 16-hex leftover */
    snprintf(d4, sizeof(d4), "%s/0400zzzz00000004", GAMES_DIR); /* 16 chars but non-hex, empty */
    snprintf(d5, sizeof(d5), "%s/unknown", GAMES_DIR);           /* non-hex name, empty */
    mkdirs(VFS_SD, d3); mkdirs(VFS_SD, d4); mkdirs(VFS_SD, d5);
    convert_cleanup_temp_dirs();
    check("C temp conversion dir cleaned", vfs_stat(VFS_SD, d1, NULL, NULL) != 0);
    check("C legit library dir preserved", vfs_stat(VFS_SD, d2, NULL, NULL) == 0);
    check("C empty 16-hex dir cleaned", vfs_stat(VFS_SD, d3, NULL, NULL) != 0);
    check("C empty non-hex dir preserved", vfs_stat(VFS_SD, d4, NULL, NULL) == 0 && vfs_stat(VFS_SD, d5, NULL, NULL) == 0);

    /* Idempotency: running cleanup twice is a no-op */
    home_prebuild_cleanup_orphans();
    convert_cleanup_temp_dirs();
    check("cleanup idempotent", g_ph_n == 0 && g_content_n == 0 && vfs_stat(VFS_SD, d2, NULL, NULL) == 0);

    printf("SUMMARY recovery: PASS=%d FAIL=%d\n", g_pass, g_fail);
    char cleaner[600]; snprintf(cleaner, sizeof(cleaner), "%s", g_root);
    vfs_rmtree(VFS_SD, cleaner);
    return g_fail ? 1 : 0;
}
