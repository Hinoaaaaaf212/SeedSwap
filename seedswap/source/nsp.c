// SPDX-License-Identifier: GPL-2.0-only
#include "nsp.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nsdpkg.h"
#include "nup.h"
#include "pkg.h"
#include "util.h"

static bool ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcasecmp(s + a - b, suffix);
}

static bool parse_hex16(const char *s, uint64_t *out) {
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        int c = tolower((unsigned char)s[i]);
        if (c >= '0' && c <= '9') v = v << 4 | (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v = v << 4 | (uint64_t)(c - 'a' + 10);
        else return false;
    }
    *out = v;
    return true;
}

static int kind_of(uint64_t tid) {
    if (!tid) return NSP_UNKNOWN;
    unsigned low = (unsigned)(tid & 0xfff);
    if ((tid & 0x1000ull) == 0) return low < 0x800 ? NSP_BASE : NSP_UPDATE;
    return NSP_DLC;
}

uint64_t nsp_base_id(uint64_t tid) {
    unsigned low = (unsigned)(tid & 0xfff);
    if (low == 0) return tid;
    if (low == 0x800) return tid & ~0xfffULL;
    if ((tid & 0x1000ULL) == 0) return tid & ~0xfffULL;
    return (tid & ~0xfffULL) - 0x1000;
}

const char *nsp_kind_name(int kind) {
    switch (kind) {
    case NSP_BASE: return "Base game";
    case NSP_UPDATE: return "Update";
    case NSP_DLC: return "DLC";
    default: return "Unknown";
    }
}

bool nsp_name_is_id(const char *s) {
    size_t n = strlen(s), digits = 0;
    for (size_t i = 0; i < n; i++) {
        if (isxdigit((unsigned char)s[i])) digits++;
        else if (!strchr("[]() _-", s[i])) return false;
    }
    return digits == 16 || digits == 32;
}

void nsp_name_from_file(const char *file, char *out, size_t outn) {
    const char *f = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
    const char *br = strchr(f, '['), *dot = strrchr(f, '.');
    size_t nl = br ? (size_t)(br - f) : dot ? (size_t)(dot - f) : strlen(f);
    while (nl && f[nl - 1] == ' ') nl--;
    if (nl >= outn) nl = outn - 1;
    memcpy(out, f, nl);
    out[nl] = 0;
    if (nsp_name_is_id(out)) out[0] = 0;
}

static void parse_file_name(NspInfo *n) {
    const char *f = n->file;
    nsp_name_from_file(f, n->name, sizeof(n->name));
    for (const char *p = f; (p = strchr(p, '[')); p++) {
        const char *q = strchr(p, ']');
        if (!q) break;
        size_t len = (size_t)(q - p - 1);
        if (len == 16 && !n->title_id) parse_hex16(p + 1, &n->title_id);
        else if (len < sizeof(n->version) && p[1] == 'v' && isdigit((unsigned char)p[2]))
            snprintf(n->version, sizeof(n->version), "%.*s", (int)len, p + 1);
    }
    n->kind = kind_of(n->title_id);
}

bool nsp_is_dump(const char *f) {
    return ends_with(f, ".nsp") || ends_with(f, ".nsz") || ends_with(f, ".xci") || ends_with(f, ".xcz") || ends_with(f, ".nup") ||
           ends_with(f, ".nsd");
}

static void scan_dir(const char *dir, NspInfo **out, int *cap, int *count) {
    VfsEntry *e;
    int k;
    if (vfs_list(VFS_SD, dir, &e, &k) != 0) return;
    for (int i = 0; i < k; i++) {
        if (e[i].is_dir || !nsp_is_dump(e[i].name)) continue;
        NspInfo n;
        memset(&n, 0, sizeof(n));
        snprintf(n.file, sizeof(n.file), "%s", e[i].name);
        snprintf(n.container, sizeof(n.container), "%s", e[i].name + strlen(e[i].name) - 4);
        for (char *c = n.container; *c; c++) *c = (char)tolower((unsigned char)*c);
        snprintf(n.path, sizeof(n.path), "%s/%s", strcmp(dir, "/") ? dir : "", e[i].name);
        n.size = e[i].size;
        parse_file_name(&n);
        if (!strcmp(n.container, ".nup") || !strcmp(n.container, ".nsd")) nsp_inspect(&n);
        if (grow(out, cap, *count + 1, sizeof(NspInfo))) (*out)[(*count)++] = n;
    }
    free(e);
}

static int cmp_nsp(const void *a, const void *b) {
    const NspInfo *x = a, *y = b;
    int c = (x->kind == NSP_DLC) - (y->kind == NSP_DLC);
    if (c) return c;
    c = strcasecmp(x->name, y->name);
    return c ? c : x->kind - y->kind;
}

void nsp_sort(NspInfo *out, int count) { qsort(out, (size_t)count, sizeof(NspInfo), cmp_nsp); }

static bool normalize_dir(const char *raw, char *out, size_t outn) {
    if (!raw || outn < 2) return false;
    while (*raw == ' ' || *raw == '\t') raw++;
    size_t len = strlen(raw);
    while (len && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n')) len--;
    if (len >= 5 && !strncasecmp(raw, "sdmc:", 5)) { raw += 5; len -= 5; }
    else if (len >= 3 && !strncasecmp(raw, "sd:", 3)) { raw += 3; len -= 3; }
    if (!len) return false;

    size_t j = 0;
    if (raw[0] != '/' && raw[0] != '\\') out[j++] = '/';
    for (size_t i = 0; i < len; i++) {
        char c = raw[i] == '\\' ? '/' : raw[i];
        if (c == '/' && j > 0 && out[j - 1] == '/') continue;
        if (j + 1 >= outn) return false;
        out[j++] = c;
    }
    while (j > 1 && out[j - 1] == '/') j--;
    out[j] = 0;
    return j > 0;
}

static bool dir_seen(char seen[][256], int nseen, const char *dir) {
    for (int i = 0; i < nseen; i++)
        if (!strcasecmp(seen[i], dir)) return true;
    return false;
}

int nsp_scan(NspInfo **out, int *cap) {
    int count = 0, nseen = 0;
    char seen[34][256];
    const char *defaults[] = {NSP_DIR, "/"};
    for (size_t i = 0; i < sizeof(defaults) / sizeof(*defaults); i++) {
        char dir[256];
        if (normalize_dir(defaults[i], dir, sizeof(dir)) && !dir_seen(seen, nseen, dir)) {
            snprintf(seen[nseen++], sizeof(seen[0]), "%s", dir);
            scan_dir(dir, out, cap, &count);
        }
    }
    char *cfg = read_text(VFS_SD, CONFIG_INI, 4096);
    if (cfg) {
        char raw[1024] = "";
        if (ini_get(cfg, "dump_dirs", raw, sizeof(raw))) {
            for (char *p = raw; p && *p && nseen < 34;) {
                char *comma = strchr(p, ',');
                if (comma) *comma = 0;
                char dir[256];
                if (normalize_dir(p, dir, sizeof(dir)) && !dir_seen(seen, nseen, dir)) {
                    snprintf(seen[nseen++], sizeof(seen[0]), "%s", dir);
                    scan_dir(dir, out, cap, &count);
                }
                p = comma ? comma + 1 : NULL;
            }
        }
        free(cfg);
    }
    if (count) nsp_sort(*out, count);
    return count;
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

typedef struct {
    VfsFile *f;
    uint64_t dirs, children, names, ndirs;
} NupFolders;

static uint32_t nup_folder(const NupFolders *t, uint32_t dir, const char *name) {
    uint8_t d[0x18], c[4], e[0x18];
    char s[16];
    size_t got = 0, len = strlen(name);
    if (dir >= t->ndirs || vfs_read(t->f, (int64_t)(t->dirs + 0x18ull * dir), d, sizeof(d), &got) || got != sizeof(d))
        return NUP_NONE;
    for (uint32_t k = 0; k < rd32(d + 12) && k < 64; k++) {
        if (vfs_read(t->f, (int64_t)(t->children + 4 * ((uint64_t)rd32(d + 8) + k)), c, sizeof(c), &got) || got != sizeof(c))
            return NUP_NONE;
        if (rd32(c) >= t->ndirs) continue;
        if (vfs_read(t->f, (int64_t)(t->dirs + 0x18ull * rd32(c)), e, sizeof(e), &got) || got != sizeof(e))
            return NUP_NONE;
        if (rd32(e + 4) != len || len > sizeof(s)) continue;
        if (vfs_read(t->f, (int64_t)(t->names + rd32(e)), s, len, &got) == 0 && got == len && !memcmp(s, name, len))
            return rd32(c);
    }
    return NUP_NONE;
}

static uint32_t nup_edition_code(const NupFolders *t, uint32_t root) {
    uint32_t program = nup_folder(t, root, "program"), one = nup_folder(t, program, "1");
    if (one == NUP_NONE) one = nup_folder(t, program, "program1");
    if (one == NUP_NONE) one = nup_folder(t, root, "program1");
    return nup_folder(t, one, "exefs");
}

static int file_read(void *user, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read(user, (int64_t)off, buf, n, &got) == 0 && got == n ? 0 : -1;
}

static bool nsd_inspect(NspInfo *n, VfsFile *f) {
    NsdInfo in;
    if (!nsdpkg_info(file_read, f, (uint64_t)vfs_size(f), &in, n->err, sizeof(n->err))) return false;
    n->title_id = in.game ? in.app_id : in.addon_id;
    n->kind = in.game ? NSP_BASE : NSP_DLC;
    n->with_update = in.update;
    n->addons = in.game ? in.addons : 0;
    n->ncas = in.contents;
    snprintf(n->version, sizeof(n->version), "v%u", in.game ? in.version : in.addon_version);
    return n->ok = true;
}

bool nsp_inspect(NspInfo *n) {
    n->inspected = true;
    VfsFile *f = vfs_open(VFS_SD, n->path, false);
    if (!f) { snprintf(n->err, sizeof(n->err), "cannot open: %s", vfs_last_error()); return false; }
    if (nsd_is_name(n->path)) {
        bool read = nsd_inspect(n, f);
        vfs_close(f);
        return read;
    }
    uint8_t h[0x400];
    size_t got = 0;
    bool ok = vfs_read(f, 0, h, sizeof(h), &got) == 0 && got == sizeof(h) && !memcmp(h, "PFS0", 4);
    if (!ok && got >= 0x80 && !memcmp(h, "NUP\x01", 4)) {
        uint64_t toc_off = rd64(h + 8);
        uint8_t toc_hdr[0x30];
        const uint64_t max_toc_off = (uint64_t)INT64_MAX - 0x30u - 64u * 0x40u;
        if (toc_off < 0x80 || toc_off > max_toc_off ||
            (n->size > 0 && toc_off + 0x30u > (uint64_t)n->size) ||
            vfs_read(f, (int64_t)toc_off, toc_hdr, sizeof(toc_hdr), &got) != 0 ||
            got != sizeof(toc_hdr) || memcmp(toc_hdr, "TOC\x01", 4)) {
            vfs_close(f);
            snprintf(n->err, sizeof(n->err), "a .nup SeedSwap cannot read");
            return false;
        }
        uint32_t titles = rd32(toc_hdr + 4);
        if (!titles || titles > 64) {
            vfs_close(f);
            snprintf(n->err, sizeof(n->err), "a .nup SeedSwap cannot read");
            return false;
        }
        size_t recs_size = 0x40u * (size_t)titles;
        uint8_t *recs = (n->size <= 0 || toc_off + 0x30u + recs_size <= (uint64_t)n->size) ? malloc(recs_size) : NULL;
        if (!recs || vfs_read(f, (int64_t)(toc_off + 0x30), recs, recs_size, &got) != 0 || got != recs_size) {
            free(recs);
            vfs_close(f);
            snprintf(n->err, sizeof(n->err), "a .nup SeedSwap cannot read");
            return false;
        }
        NupFolders folders = {.f = f};
        const uint64_t ndirs = rd64(toc_hdr + 8), nfiles = rd64(toc_hdr + 0x10), names = rd64(toc_hdr + 0x18);
        if (toc_off < 1ull << 62 && ndirs < 1u << 26 && nfiles < 1u << 26 && names < 1u << 30) {
            folders.ndirs = ndirs;
            folders.dirs = toc_off + 0x30 + recs_size;
            folders.children = folders.dirs + 0x18 * ndirs + 0x50 * nfiles;
            folders.names = toc_off + names;
        }
        uint32_t newest = 0, addon_version = 0;
        uint64_t base_s2 = 0, base0 = 0, base_prog = 0, addon = 0, upd = 0;
        bool file_named = n->name[0] != 0;
        int name_rank = 0;
        for (uint32_t i = 0; i < titles; i++) {
            const uint8_t *r = recs + 0x40u * (size_t)i;
            uint64_t tid = rd64(r), rec_at = rd64(r + 32);
            uint32_t exefs_dir = rd32(r + 12);
            uint32_t what = r[24], rec_size = rd32(r + 40);
            uint32_t code = what < 2 ? nup_edition_code(&folders, rd32(r + 8)) : NUP_NONE;
            if (code != NUP_NONE && (exefs_dir == NUP_NONE || exefs_dir == code)) {
                exefs_dir = code;
                tid = 0x0400000000000000ull | (tid & 0x00FFFFFFFFFFF000ull) | 1;
            }
            bool rec_ok = rec_size >= 8 && rec_size <= 8u * 1024 * 1024 && rec_at <= (uint64_t)INT64_MAX &&
                          (n->size <= 0 || (rec_at <= (uint64_t)n->size && rec_size <= (uint64_t)n->size - rec_at));
            bool is_s2 = (tid >> 56) == 0x04;
            int rank = what == 1 ? (is_s2 ? 5 : 3) : what == 0 ? (is_s2 ? 4 : 2) : 1;
            uint8_t *rec = !file_named && rank > name_rank && rec_ok ? malloc(rec_size) : NULL;
            if (rec && vfs_read(f, (int64_t)rec_at, rec, rec_size, &got) == 0 && got == rec_size) {
                char tmp[sizeof(n->name)] = "";
                nup_record_name(rec, rec_size, tmp, sizeof(tmp));
                if (tmp[0]) {
                    snprintf(n->name, sizeof(n->name), "%s", tmp);
                    name_rank = rank;
                }
            }
            free(rec);
            if (what == 0) {
                if ((tid >> 56) == 0x04 && exefs_dir != NUP_NONE && (tid & 0xfff) < 0x800 && !base_s2) base_s2 = tid;
                else if ((tid & 0xfff) == 0 && !base0) base0 = tid;
                else if (exefs_dir != NUP_NONE && (tid & 0xfff) < 0x800 && !base_prog) base_prog = tid;
            }
            if (what == 1 && exefs_dir != NUP_NONE && ((tid >> 56) == 0x04 || !(tid & 0x7ff))) {
                uint32_t ver = rd32(r + 20);
                bool u_s2 = (tid >> 56) == 0x04, cur_s2 = (upd >> 56) == 0x04;
                if (!upd || (u_s2 && !cur_s2) || (u_s2 == cur_s2 && ver > newest)) {
                    newest = ver;
                    upd = tid;
                }
            }
            if (what == 2 && !addon) {
                addon = tid;
                addon_version = rd32(r + 20);
            }
        }
        free(recs);
        vfs_close(f);
        uint64_t base = base_s2 ? base_s2 : base0 ? base0 : base_prog;
        if (!base && upd) base = upd & ~0x800ull;
        else if (base && upd && (upd >> 56) == 0x04 && (base >> 56) != 0x04 &&
                 (upd & 0x00FFFFFFFFFFF000ull) == (base & 0x00FFFFFFFFFFF000ull))
            base = upd & ~0x800ull;
        if (base) {
            n->title_id = base;
            n->kind = NSP_BASE;
        } else if (addon) {
            n->title_id = addon;
            n->version[0] = 0;
            if (addon_version) snprintf(n->version, sizeof(n->version), "v%u", addon_version);
            n->kind = NSP_DLC;
        } else {
            n->kind = n->title_id ? kind_of(n->title_id) : NSP_BASE;
        }
        n->with_update = newest != 0;
        if (!n->version[0] && newest) snprintf(n->version, sizeof(n->version), "v%u", newest);
        n->ok = true;
        return true;
    }
    if (!ok && got == sizeof(h)) {
        bool xci = !memcmp(h + 0x100, "HEAD", 4) ||
                   (vfs_read(f, 0x1000, h, sizeof(h), &got) == 0 && got == sizeof(h) && !memcmp(h + 0x100, "HEAD", 4));
        vfs_close(f);
        if (!xci) { snprintf(n->err, sizeof(n->err), "not a game dump (no PFS0 table, no cartridge header)"); return false; }
        if (!n->title_id) n->kind = NSP_BASE;
        n->ok = true;
        return true;
    }
    uint32_t count = ok ? rd32(h + 4) : 0, strsz = ok ? rd32(h + 8) : 0;
    if (!ok || count == 0 || count > 4096 || strsz > 512 * 1024) {
        snprintf(n->err, sizeof(n->err), "not a PFS0 container");
        vfs_close(f);
        return false;
    }
    size_t hsz = 0x10 + (size_t)count * 0x18 + strsz;
    uint8_t *buf = malloc(hsz + 1);
    ok = buf && vfs_read(f, 0, buf, hsz, &got) == 0 && got == hsz;
    vfs_close(f);
    if (!ok) { free(buf); snprintf(n->err, sizeof(n->err), "short read"); return false; }
    buf[hsz] = 0;
    const char *names = (const char *)buf + 0x10 + count * 0x18;
    int64_t data = (int64_t)hsz, end = 0;
    uint64_t best = 0, name_tid = n->title_id;
    bool has_base = false, has_update = false;
    n->cnmts = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *ent = buf + 0x10 + i * 0x18;
        uint64_t off = rd64(ent), size = rd64(ent + 8);
        uint32_t no = rd32(ent + 16);
        if (no >= strsz) continue;
        const char *nm = names + no;
        if ((int64_t)(off + size) + data > end) end = (int64_t)(off + size) + data;
        n->files++;
        if (ends_with(nm, ".cnmt.nca") || ends_with(nm, ".cnmt.ncz")) {
            n->cnmt = true;
            n->cnmts++;
        }
        if (ends_with(nm, ".nca") || ends_with(nm, ".ncz")) n->ncas++;
        if (ends_with(nm, ".tik")) {
            n->ticket = true;
            uint64_t tid;
            if (strlen(nm) >= 36 && parse_hex16(nm, &tid)) {
                if (!best || kind_of(tid) < kind_of(best)) best = tid;
                has_base |= kind_of(tid) == NSP_BASE;
                has_update |= kind_of(tid) == NSP_UPDATE;
            }
        }
    }
    free(buf);
    if (best) n->title_id = best;
    if (has_update && !has_base && n->cnmts >= 2 && kind_of(name_tid) == NSP_BASE && nsp_base_id(best) == name_tid) {
        n->title_id = name_tid;
        has_base = true;
    }
    n->with_update = has_base && has_update;
    n->kind = kind_of(n->title_id);
    if (end > n->size) { snprintf(n->err, sizeof(n->err), "file is cut short (%lld of %lld bytes)", (long long)n->size, (long long)end); return false; }
    n->ok = true;
    return true;
}

static int app_ids_read(void *user, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read((VfsFile *)user, (int64_t)off, buf, n, &got) != 0 || got != n;
}

static int dlc_count(const Pkg *p, uint64_t app) {
    int n = 0;
    const PkgMeta *m, *o;
    for (int i = 0; (m = pkg_meta(p, META_AOC, i)); i++) {
        if (m->other_id != app) continue;
        int k = 0;
        while (k < i && (o = pkg_meta(p, META_AOC, k)) && o->title_id != m->title_id) k++;
        n += k == i;
    }
    return n;
}

int nsp_app_ids(NspInfo *n, const char *keys_path) {
    if (!n || n->app_ids_tried) return n ? n->app_n : 0;
    if (!n->inspected) nsp_inspect(n);
    if (!n->ok || nup_is_name(n->path)) {
        n->app_ids_tried = true;
        n->app_n = 0;
        return 0;
    }
    bool needs_open = !nsd_is_name(n->path) && (!strcmp(n->container, ".xci") || !strcmp(n->container, ".xcz") || n->cnmts >= 2 ||
                      n->with_update || !n->title_id);
    if (!needs_open) {
        n->app_ids_tried = true;
        if (n->title_id && n->kind != NSP_UPDATE) {
            n->app_ids[0] = n->title_id;
            n->app_dlc[0] = n->addons;
            n->app_n = 1;
        } else
            n->app_n = 0;
        return n->app_n;
    }
    if (!keys_path || !keys_path[0]) return 0;
    n->app_ids_tried = true;
    n->app_n = 0;
    char *keys = keys_read(keys_path);
    if (!keys) return 0;
    VfsFile *f = vfs_open(VFS_SD, n->path, false);
    if (!f) {
        memset(keys, 0, strlen(keys));
        free(keys);
        return 0;
    }
    char e[300];
    Pkg *p = pkg_open(app_ids_read, f, (uint64_t)vfs_size(f), keys, e, sizeof(e));
    memset(keys, 0, strlen(keys));
    free(keys);
    vfs_close(f);
    if (!p) return 0;
    PkgAppInfo infos[NSP_APP_MAX];
    int count = pkg_apps(p, infos, NSP_APP_MAX);
    for (int i = 0; i < count; i++) {
        n->app_ids[i] = infos[i].title_id;
        n->app_dlc[i] = dlc_count(p, infos[i].title_id);
    }
    pkg_close(p);
    n->app_n = count;
    return n->app_n;
}
