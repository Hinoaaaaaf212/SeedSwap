// SPDX-License-Identifier: GPL-2.0-only
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../../source/platform.h"
#include "../../source/vfs_raw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char g_sd[1024];
static char g_err[512];
static char g_home_err[] = "This is the PC: HOME is on the console.";

struct PVfsFile {
    HANDLE h;
    VfsRoot r;
};

const char *pvfs_last_error(void) { return g_err; }

static void set_err(const char *what, const char *path) {
    DWORD e = GetLastError();
    char msg[256] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, msg, sizeof(msg), NULL);
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\r' || msg[n - 1] == '\n' || msg[n - 1] == '.')) msg[--n] = 0;
    snprintf(g_err, sizeof(g_err), "%s %s: %s (%lu)", what, path, msg, (unsigned long)e);
}

static wchar_t *wide_path(VfsRoot r, const char *path) {
    char full[2048];
    if (r != VFS_SD) return NULL;
    if (!strncmp(path, "/@/", 3)) snprintf(full, sizeof(full), "%s", path + 3);
    else snprintf(full, sizeof(full), "%s%s", g_sd, path);
    for (char *p = full; *p; p++)
        if (*p == '/') *p = '\\';
    int n = MultiByteToWideChar(CP_UTF8, 0, full, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = malloc(sizeof(wchar_t) * (size_t)n);
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, full, -1, w, n);
    DWORD m = GetFullPathNameW(w, 0, NULL, NULL);
    wchar_t *abs = m ? malloc(sizeof(wchar_t) * (m + 8)) : NULL;
    if (!abs) return w;
    GetFullPathNameW(w, m, abs + 4, NULL);
    free(w);
    if (abs[4] == L'\\' && abs[5] == L'\\') {
        wchar_t *unc = malloc(sizeof(wchar_t) * (m + 16));
        if (!unc) return abs;
        wcscpy(unc, L"\\\\?\\UNC");
        wcscat(unc, abs + 5);
        free(abs);
        return unc;
    }
    memcpy(abs, L"\\\\?\\", 4 * sizeof(wchar_t));
    return abs;
}

static void to_utf8(const wchar_t *w, char *out, size_t n) {
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL)) out[0] = 0;
}

bool plat_init(void) {
    const char *sd = getenv("SEEDSWAP_SD");
    if (!sd) {
        fprintf(stderr, "SEEDSWAP_SD isn't set\n");
        return false;
    }
    snprintf(g_sd, sizeof(g_sd), "%s", sd);
    size_t n = strlen(g_sd);
    while (n && (g_sd[n - 1] == '/' || g_sd[n - 1] == '\\')) g_sd[--n] = 0;
    return true;
}
void plat_exit(void) { plat_keep_awake(false); }
bool plat_loop(void) { return false; }
Canvas *plat_frame_begin(void) { return NULL; }
void plat_frame_end(void) {}
uint64_t plat_buttons_down(void) { return 0; }
uint64_t plat_buttons_held(void) { return 0; }
uint64_t plat_ms(void) { return GetTickCount64(); }
void plat_sleep_ms(int ms) { Sleep((DWORD)ms); }
void plat_keep_awake(bool on) { SetThreadExecutionState(on ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS); }
bool plat_poll_stop(void) { return false; }

bool plat_now(char *out, size_t n, bool compact) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    if (compact)
        snprintf(out, n, "%04u%02u%02uT%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    else
        snprintf(out, n, "%04u-%02u-%02u %02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    return true;
}

struct PlatThread {
    HANDLE h;
    void (*fn)(void *);
    void *arg;
};
struct PlatSem {
    HANDLE h;
};

static DWORD WINAPI thread_entry(LPVOID p) {
    PlatThread *t = p;
    t->fn(t->arg);
    return 0;
}

PlatThread *plat_thread_start(void (*fn)(void *), void *arg) {
    PlatThread *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->fn = fn;
    t->arg = arg;
    if (!(t->h = CreateThread(NULL, 0, thread_entry, t, 0, NULL))) {
        free(t);
        return NULL;
    }
    return t;
}
void plat_thread_join(PlatThread *t) {
    if (!t) return;
    WaitForSingleObject(t->h, INFINITE);
    CloseHandle(t->h);
    free(t);
}
PlatSem *plat_sem_new(int count) {
    PlatSem *s = malloc(sizeof(*s));
    if (s && !(s->h = CreateSemaphoreW(NULL, count, 0x7fffffff, NULL))) {
        free(s);
        return NULL;
    }
    return s;
}
void plat_sem_wait(PlatSem *s) { WaitForSingleObject(s->h, INFINITE); }
void plat_sem_post(PlatSem *s) { ReleaseSemaphore(s->h, 1, NULL); }
void plat_sem_free(PlatSem *s) {
    if (!s) return;
    CloseHandle(s->h);
    free(s);
}

int pvfs_stat(VfsRoot r, const char *path, bool *is_dir, int64_t *size) {
    wchar_t *w = wide_path(r, path);
    WIN32_FILE_ATTRIBUTE_DATA a;
    bool ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &a);
    free(w);
    if (!ok) return -1;
    bool d = (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (is_dir) *is_dir = d;
    if (size) *size = d ? 0 : (int64_t)((uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow);
    return 0;
}

int pvfs_list(VfsRoot r, const char *dir, VfsEntry **out, int *count) {
    *out = NULL;
    *count = 0;
    char pat[2048];
    snprintf(pat, sizeof(pat), "%s/*", dir);
    wchar_t *w = wide_path(r, pat);
    if (!w) return -1;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        set_err("list", dir);
        return -1;
    }
    int cap = 16, n = 0;
    VfsEntry *e = malloc(sizeof(*e) * (size_t)cap);
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (n == cap) {
            VfsEntry *g = realloc(e, sizeof(*e) * (size_t)(cap *= 2));
            if (!g) break;
            e = g;
        }
        to_utf8(fd.cFileName, e[n].name, sizeof(e[n].name));
        e[n].is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e[n].size = e[n].is_dir ? 0 : (int64_t)((uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow);
        n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    *out = e;
    *count = n;
    return 0;
}

static HANDLE open_handle(VfsRoot r, const char *path, DWORD access, DWORD disposition) {
    wchar_t *w = wide_path(r, path);
    if (!w) {
        snprintf(g_err, sizeof(g_err), "open %s: not on the PC", path);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = CreateFileW(w, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) set_err("open", path);
    return h;
}

int pvfs_create(VfsRoot r, const char *path, int64_t size) {
    HANDLE h = open_handle(r, path, GENERIC_WRITE, CREATE_NEW);
    if (h == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER li;
    li.QuadPart = size;
    bool ok = !size || (SetFilePointerEx(h, li, NULL, FILE_BEGIN) && SetEndOfFile(h));
    if (!ok) set_err("create", path);
    CloseHandle(h);
    if (!ok) {
        wchar_t *w = wide_path(r, path);
        if (w) DeleteFileW(w);
        free(w);
    }
    return ok ? 0 : -1;
}

PVfsFile *pvfs_open(VfsRoot r, const char *path, bool write) {
    HANDLE h = open_handle(r, path, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, OPEN_EXISTING);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    PVfsFile *f = malloc(sizeof(*f));
    if (!f) {
        CloseHandle(h);
        return NULL;
    }
    f->h = h;
    f->r = r;
    return f;
}

int pvfs_read(PVfsFile *f, int64_t off, void *buf, size_t n, size_t *got) {
    size_t done = 0;
    while (done < n) {
        DWORD want = n - done > 0x40000000 ? 0x40000000 : (DWORD)(n - done), k = 0;
        OVERLAPPED o;
        memset(&o, 0, sizeof(o));
        uint64_t at = (uint64_t)off + done;
        o.Offset = (DWORD)at;
        o.OffsetHigh = (DWORD)(at >> 32);
        if (!ReadFile(f->h, (char *)buf + done, want, &k, &o)) {
            if (GetLastError() == ERROR_HANDLE_EOF) break;
            set_err("read", "file");
            if (got) *got = done;
            return -1;
        }
        if (!k) break;
        done += k;
    }
    if (got) *got = done;
    return 0;
}

int pvfs_write(PVfsFile *f, int64_t off, const void *buf, size_t n) {
    size_t done = 0;
    while (done < n) {
        DWORD want = n - done > 0x40000000 ? 0x40000000 : (DWORD)(n - done), k = 0;
        OVERLAPPED o;
        memset(&o, 0, sizeof(o));
        uint64_t at = (uint64_t)off + done;
        o.Offset = (DWORD)at;
        o.OffsetHigh = (DWORD)(at >> 32);
        if (!WriteFile(f->h, (const char *)buf + done, want, &k, &o) || !k) {
            set_err("write", "file");
            return -1;
        }
        done += k;
    }
    return 0;
}

int pvfs_flush(PVfsFile *f) {
    if (FlushFileBuffers(f->h)) return 0;
    set_err("flush", "file");
    return -1;
}
int64_t pvfs_size(PVfsFile *f) {
    LARGE_INTEGER li;
    return GetFileSizeEx(f->h, &li) ? (int64_t)li.QuadPart : -1;
}
void pvfs_close(PVfsFile *f) {
    if (!f) return;
    CloseHandle(f->h);
    free(f);
}

int vfs_mkdir(VfsRoot r, const char *path) {
    wchar_t *w = wide_path(r, path);
    if (!w) return -1;
    bool ok = CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
    if (!ok) set_err("mkdir", path);
    free(w);
    return ok ? 0 : -1;
}

int pvfs_delete(VfsRoot r, const char *path) {
    wchar_t *w = wide_path(r, path);
    bool ok = w && DeleteFileW(w);
    if (!ok) set_err("delete", path);
    free(w);
    return ok ? 0 : -1;
}

int pvfs_rmtree(VfsRoot r, const char *path) {
    VfsEntry *e;
    int n;
    if (pvfs_list(r, path, &e, &n) != 0) return -1;
    for (int i = 0; i < n; i++) {
        char sub[2048];
        snprintf(sub, sizeof(sub), "%s/%s", path, e[i].name);
        if (e[i].is_dir) pvfs_rmtree(r, sub);
        else pvfs_delete(r, sub);
    }
    free(e);
    wchar_t *w = wide_path(r, path);
    bool ok = w && RemoveDirectoryW(w);
    if (!ok) set_err("rmdir", path);
    free(w);
    return ok ? 0 : -1;
}

int pvfs_rename(VfsRoot r, const char *from, const char *to) {
    wchar_t *a = wide_path(r, from), *b = wide_path(r, to);
    bool ok = a && b && MoveFileExW(a, b, 0);
    if (!ok) set_err("rename", from);
    free(a);
    free(b);
    return ok ? 0 : -1;
}

int64_t vfs_free_space(VfsRoot r) {
    wchar_t *w = wide_path(r, "/");
    ULARGE_INTEGER avail;
    bool ok = w && GetDiskFreeSpaceExW(w, &avail, NULL, NULL);
    free(w);
    return ok ? (int64_t)avail.QuadPart : -1;
}

static uint64_t g_title = SEEDSOW_TITLE;
void save_set_title(uint64_t title) { g_title = title ? title : SEEDSOW_TITLE; }
uint64_t save_title(void) { return g_title; }
int save_list_users(Uid *out, int max) { (void)out; (void)max; return -1; }
int save_list_users_of(uint64_t title, Uid *out, int max) { (void)title; (void)out; (void)max; return -1; }
int user_list_all(Uid *out, int max) { (void)out; (void)max; return -1; }
void save_allow_only(const Uid *uid) { (void)uid; }
int save_find_files(uint64_t title, const Uid *uid, const char *const *names, int n, char *found, size_t fn) {
    (void)title; (void)uid; (void)names; (void)n;
    if (fn) found[0] = 0;
    return -1;
}
int save_check_files(uint64_t title, const Uid *uid, const char *dir, int depth, size_t max_bytes, SaveFileCheck check,
                     void *ctx, char *found, size_t fn) {
    (void)title; (void)uid; (void)dir; (void)depth; (void)max_bytes; (void)check; (void)ctx;
    if (fn) found[0] = 0;
    return -1;
}
int save_mount(const Uid *uid, bool write) { (void)uid; (void)write; return -1; }
int save_commit(void) { return -1; }
void save_unmount(void) {}
int save_get_size(const Uid *uid, int64_t *data, int64_t *journal) { (void)uid; (void)data; (void)journal; return -1; }
int save_extend(const Uid *uid, int64_t data, int64_t journal) { (void)uid; (void)data; (void)journal; return -1; }
bool user_name(const Uid *uid, char *out, size_t n) { (void)uid; (void)out; (void)n; return false; }
int apps_list(AppEntry **out) {
    *out = NULL;
    return -1;
}

int save_create_device(uint64_t title, int64_t size, int64_t journal) {
    (void)title;
    (void)size;
    (void)journal;
    return 0;
}
int plat_error_reports(ErrorReport *out, int max) { (void)out; (void)max; return 0; }
bool plat_https_get(const char *url, uint8_t **out, size_t *n, size_t max, HttpsProgressFn progress, void *user,
                    char *err, size_t errn) {
    (void)url; (void)max; (void)progress; (void)user;
    *out = NULL;
    *n = 0;
    snprintf(err, errn, "Downloads are done on the console.");
    return false;
}
bool plat_keyboard(const char *guide, const char *initial, char *out, size_t outn) {
    (void)guide; (void)initial; (void)out; (void)outn;
    return false;
}
int plat_layeredfs(void) { return -1; }
SigSource plat_signature_source(void) { return SIGSRC_NONE; }
int plat_hen_protocol(void) { return 0; }
int plat_signature_patches(void) { return -1; }
int plat_signature_patches_set(bool on) { (void)on; return -1; }
int plat_signature_plugin_install(void) { return -1; }
int plat_read_program_policy(uint64_t program, uint8_t **npdm, size_t *n, uint8_t info[0x1a4]) {
    (void)program; (void)info;
    *npdm = NULL;
    *n = 0;
    return -1;
}
int plat_read_system_patcher(uint8_t **out, size_t *size, char *err, size_t errn) {
    *out = NULL;
    *size = 0;
    snprintf(err, errn, "The system's patcher is on the console.");
    return -1;
}

const char *home_last_error(void) { return g_home_err; }
int home_open(HomeWhere where) { (void)where; return -1; }
void home_close(void) {}
int64_t home_free_space(void) { return -1; }
int home_record_exists(uint64_t app) { (void)app; return -1; }
int home_placeholder_create(const uint8_t content[16], uint8_t placeholder_out[16], int64_t size) {
    (void)content; (void)placeholder_out; (void)size; return -1;
}
int home_placeholder_write(const uint8_t placeholder[16], int64_t off, const void *buf, size_t n) {
    (void)placeholder; (void)off; (void)buf; (void)n; return -1;
}
int home_placeholder_delete(const uint8_t placeholder[16]) { (void)placeholder; return -1; }
int home_content_register(const uint8_t content[16], const uint8_t placeholder[16]) {
    (void)content; (void)placeholder; return -1;
}
int home_content_delete(const uint8_t content[16]) { (void)content; return -1; }
bool home_content_has(const uint8_t content[16]) { (void)content; return false; }
int home_content_size(const uint8_t content[16], int64_t *size) { (void)content; (void)size; return -1; }
int home_content_read(const uint8_t content[16], int64_t off, void *buf, size_t n) {
    (void)content; (void)off; (void)buf; (void)n; return -1;
}
int home_meta_set(const uint8_t key[16], const void *meta, size_t n) { (void)key; (void)meta; (void)n; return -1; }
int home_meta_remove(const uint8_t key[16]) { (void)key; return -1; }
int home_meta_get(const uint8_t key[16], void *out, size_t max, size_t *n) {
    (void)key; (void)out; (void)max; (void)n; return -1;
}
int home_record_push(uint64_t app, const uint8_t (*keys)[16], int n) { (void)app; (void)keys; (void)n; return -1; }
int home_record_push_with(uint64_t app, const uint8_t (*keys)[16], int n, const uint8_t (*more)[24], int nm) {
    (void)app; (void)keys; (void)n; (void)more; (void)nm; return -1;
}
int home_record_list(uint64_t app, uint8_t (*out)[24], int max, int *n) {
    (void)app; (void)out; (void)max; (void)n; return -1;
}
int home_record_delete(uint64_t app) { (void)app; return -1; }
int home_move_install(HomeWhere from, HomeWhere to, uint64_t app, const uint8_t (*keys)[16], int nkeys,
                      const uint8_t (*contents)[16], int ncontents, bool (*cb)(float, const char *), bool *stopped) {
    (void)from; (void)to; (void)app; (void)keys; (void)nkeys; (void)contents; (void)ncontents; (void)cb;
    if (stopped) *stopped = false;
    return -1;
}
int home_launch_version(uint64_t app, uint32_t version) { (void)app; (void)version; return -1; }
int home_control_invalidate(uint64_t app) { (void)app; return -1; }
int home_version_list_read(VersionEntry *out, uint32_t max, uint32_t *count) {
    (void)out; (void)max; (void)count; return -1;
}
int home_version_list_write(const VersionEntry *e, uint32_t count) { (void)e; (void)count; return -1; }
