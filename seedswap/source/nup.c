// SPDX-License-Identifier: GPL-2.0-only
#include "nup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zstd.h>

#include "crypto.h"
#include "pkg.h"
#include "platform.h"
#include "wb.h"

#define NONE 0xFFFFFFFFu
#define CHUNK (4u * 1024 * 1024)
#define ZIN (1u * 1024 * 1024)
#define META_MAX (32u * 1024 * 1024)
#define CODEC_RAW 0
#define CODEC_ZSTD 1
#define CODEC_LZ4B 2
#define TABLE_MAX (512ull * 1024 * 1024)
#define MAX_ENTRIES (1u << 26)
#define MAX_UNFOLDED (1u << 23)
#define MAX_LAYERS 4
#define DATA_START 0x200u
#define DIR_FIXED 0x18
#define FILE_FIXED 0x20
#define SMALL (256u * 1024)

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void wr64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint64_t align_up(uint64_t v, uint64_t to) { return (v + to - 1) & ~(to - 1); }

static bool fail(char *err, size_t errn, const char *text) {
    snprintf(err, errn, "%s", text);
    return false;
}

typedef struct {
    uint32_t dirs, files;
    bool data;
} TreeSize;

struct Nup {
    NupReadFn read;
    NupReadFn try_read; /* optional non-blocking probe reader for planning */
    void *user;
    uint64_t size;
    uint8_t *toc;
    uint64_t toc_size;
    uint32_t ndirs;
    uint64_t nfiles, nchildren, names_size;
    const uint8_t *dirs, *files, *children, *names;
    NupTitle *titles;
    TreeSize *sizes;
    uint64_t *blob_off, *blob_size;
    int count, base, newest, under;
    uint32_t repaired;
    uint8_t *cache;
    uint64_t cache_at, cache_len;
    ZSTD_DCtx *dctx;
    uint8_t *zin;
};

bool nup_is_name(const char *path) {
    size_t n = strlen(path);
    return n >= 4 && !strcasecmp(path + n - 4, ".nup");
}

bool nup_is_header(const uint8_t *h, size_t n) { return n >= 4 && !memcmp(h, "NUP\x01", 4); }

static const uint8_t *dir_at(const Nup *n, uint32_t i) { return n->dirs + 0x18 * (size_t)i; }
static const uint8_t *file_at(const Nup *n, uint64_t i) { return n->files + 0x50 * (size_t)i; }
static uint32_t child_at(const Nup *n, uint64_t i) { return rd32(n->children + 4 * (size_t)i); }

static bool name_ok(const Nup *n, const uint8_t *e) {
    uint64_t off = rd32(e), len = rd32(e + 4);
    if (!len || len > 0x300 || off + len > n->names_size) return false;
    const uint8_t *s = n->names + off;
    for (uint64_t i = 0; i < len; i++)
        if (!s[i] || s[i] == '/' || s[i] == '\\') return false;
    return !(len == 1 && s[0] == '.') && !(len == 2 && s[0] == '.' && s[1] == '.');
}

static void name_of(const Nup *n, const uint8_t *e, char *out, size_t outn) {
    size_t len = rd32(e + 4) < outn ? rd32(e + 4) : outn - 1;
    memcpy(out, n->names + rd32(e), len);
    out[len] = 0;
}

static bool name_is(const Nup *n, const uint8_t *e, const char *s) {
    return rd32(e + 4) == strlen(s) && !memcmp(n->names + rd32(e), s, strlen(s));
}

static uint32_t sub_dir(const Nup *n, uint32_t dir, const char *name) {
    if (dir == NUP_NONE) return NUP_NONE;
    const uint8_t *d = dir_at(n, dir);
    for (uint32_t i = 0; i < rd32(d + 12); i++) {
        uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + i);
        if (v < n->ndirs && name_is(n, dir_at(n, v), name)) return v;
    }
    return NUP_NONE;
}

static uint32_t edition_dir(const Nup *n, uint32_t root) {
    uint32_t program = sub_dir(n, root, "program"), one = sub_dir(n, program, "1");
    if (one == NUP_NONE) one = sub_dir(n, program, "program1");
    return one != NUP_NONE ? one : sub_dir(n, root, "program1");
}

static bool has_code(const Nup *n, const NupTitle *t) { return t->exefs != NUP_NONE && rd32(dir_at(n, t->exefs) + 12); }

static const uint8_t *nonempty_child(const Nup *n, const uint8_t *dir, const char *name, bool folder) {
    if (!dir) return NULL;
    for (uint32_t i = 0; i < rd32(dir + 12); i++) {
        uint32_t v = child_at(n, (uint64_t)rd32(dir + 8) + i);
        if ((v < n->ndirs) != folder) continue;
        const uint8_t *e = folder ? dir_at(n, v) : file_at(n, v - n->ndirs);
        if (name_is(n, e, name) && (folder ? rd32(e + 12) : rd64(e + 8))) return e;
    }
    return NULL;
}

static const uint8_t *upgrade_version(const Nup *n, const uint8_t *system) {
    const uint8_t *v = nonempty_child(n, system, "AocUpgradeVersion.txt", false);
    return v ? v : nonempty_child(n, system, "AoCUpgradeVersion.txt", false);
}

static void select_merged_romfs(Nup *n, uint64_t tid, uint64_t s1) {
    const NupTitle *base = nup_base(n);
    if (base->title_id != tid) return;
    NupTitle *t = &n->titles[n->newest];
    if (t->romfs == NUP_NONE) return;
    const uint8_t *root = dir_at(n, t->romfs);
    const uint8_t *system = nonempty_child(n, root, "System", true);
    if (!system) return;
    bool mask_only = t->update && n->base != n->newest && base->romfs != NUP_NONE && rd32(root + 12) == 1 &&
                     rd32(system + 12) == 1 && nonempty_child(n, system, "RegionLangMask.txt", false);
    if (mask_only) system = nonempty_child(n, dir_at(n, base->romfs), "System", true);
    const uint8_t *version = upgrade_version(n, system);
    const uint8_t *heap = nonempty_child(n, system, "HeapSize", true);
    if (!version || !nonempty_child(n, system, "AddressTable", true) ||
        !nonempty_child(n, heap, "Product.Nin_NX_NVN.HeapDef.byml.zs", false) ||
        !nonempty_child(n, heap, "Product.Nin_Ounce_NVN2.HeapDef.byml.zs", false)) return;
    for (int i = 0; i < n->count; i++) {
        const NupTitle *a = &n->titles[i];
        if (!a->addon) continue;
        uint64_t app_id = (a->title_id & ~0xfffull) - 0x1000;
        if (app_id != s1 && app_id != (tid & ~0xfffull)) continue;
        const uint8_t *other = upgrade_version(n, nonempty_child(n, dir_at(n, a->romfs), "System", true));
        if (other && memcmp(version + 0x20, other + 0x20, 32)) return;
    }
    if (mask_only) n->under = n->base;
    t->merged_romfs = true;
}

static bool rd(Nup *n, uint64_t off, void *buf, size_t len) {
    if (!len) return true;
    if (off + len > n->size || off + len < off) return false;
    if (len >= SMALL || !n->cache) return n->read(n->user, off, buf, len) == 0;
    if (off < n->cache_at || off + len > n->cache_at + n->cache_len) {
        uint64_t want = n->size - off < CHUNK ? n->size - off : CHUNK;
        if (n->read(n->user, off, n->cache, (size_t)want)) {
            n->cache_len = 0;
            return false;
        }
        n->cache_at = off;
        n->cache_len = want;
    }
    memcpy(buf, n->cache + (off - n->cache_at), len);
    return true;
}

void nup_close(Nup *n) {
    if (!n) return;
    free(n->toc);
    free(n->titles);
    free(n->sizes);
    free(n->blob_off);
    free(n->blob_size);
    free(n->cache);
    ZSTD_freeDCtx(n->dctx);
    free(n->zin);
    free(n);
}

static void repair_counts(Nup *n, uint64_t capacity) {
    uint32_t wrong[64], nw = 0;
    for (uint32_t d = 0; d < n->ndirs; d++) {
        const uint8_t *e = dir_at(n, d);
        uint64_t first = rd32(e + 8), ends = first + rd32(e + 12);
        uint64_t next = d + 1 < n->ndirs ? rd32(dir_at(n, d + 1) + 8) : capacity;
        if (ends == next || (d + 1 == n->ndirs && ends <= next)) continue;
        if (rd32(e + 12) || next < first || d + 1 == n->ndirs || nw == 64) return;
        wrong[nw++] = d;
    }
    for (uint32_t k = 0; k < nw; k++) {
        uint8_t *e = n->toc + (dir_at(n, wrong[k]) - n->toc);
        wr32(e + 12, rd32(dir_at(n, wrong[k] + 1) + 8) - rd32(e + 8));
    }
    n->repaired = nw;
}

static uint32_t add_capped(uint32_t a, uint32_t b) { return a + b < MAX_UNFOLDED ? a + b : MAX_UNFOLDED; }

static bool size_trees(Nup *n, char *err, size_t errn) {
    const uint64_t nodes = n->ndirs + n->nfiles;
    uint32_t *parents = calloc(n->ndirs, 4), *order = malloc(4 * (size_t)n->ndirs), *in = calloc((size_t)nodes, 4);
    uint32_t count = 0;
    bool ok = false;
    n->sizes = calloc(n->ndirs, sizeof(*n->sizes));
    if (!parents || !order || !in || !n->sizes) {
        fail(err, errn, "Not enough memory.");
        goto done;
    }
    for (uint32_t i = 0; i < n->ndirs; i++) {
        const uint8_t *d = dir_at(n, i);
        for (uint32_t k = 0; k < rd32(d + 12); k++) {
            uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + k);
            if (v >= nodes || in[v] == i + 1) {
                char name[128];
                name_of(n, d, name, sizeof(name));
                snprintf(err, errn, "The .nup's folder \"%s\" lists %s: the dump is damaged.", name,
                         v >= nodes ? "a file that isn't there" : "the same file twice");
                goto done;
            }
            in[v] = i + 1;
            if (v < n->ndirs) parents[v]++;
        }
    }
    for (uint32_t i = 0; i < n->ndirs; i++)
        if (!parents[i]) order[count++] = i;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *d = dir_at(n, order[i]);
        for (uint32_t k = 0; k < rd32(d + 12); k++) {
            uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + k);
            if (v < n->ndirs && !--parents[v]) order[count++] = v;
        }
    }
    if (count < n->ndirs) {
        fail(err, errn, "The .nup has a folder that is inside itself: the dump is damaged.");
        goto done;
    }
    while (count) {
        uint32_t i = order[--count];
        const uint8_t *d = dir_at(n, i);
        TreeSize *s = &n->sizes[i];
        s->dirs = 1;
        for (uint32_t k = 0; k < rd32(d + 12); k++) {
            uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + k);
            if (v < n->ndirs) {
                s->dirs = add_capped(s->dirs, n->sizes[v].dirs);
                s->files = add_capped(s->files, n->sizes[v].files);
                s->data |= n->sizes[v].data;
            } else {
                s->files = add_capped(s->files, 1);
                s->data |= rd64(file_at(n, v - n->ndirs) + 8) != 0;
            }
        }
    }
    ok = true;
done:
    free(parents);
    free(order);
    free(in);
    return ok;
}

static void leave_out(NupTitle *x) {
    x->update = x->addon = false;
    x->exefs = x->romfs = x->romfs_below = NUP_NONE;
}

static void drop_older_addons(Nup *n) {
    for (int i = 0; i < n->count; i++)
        for (int k = 0; k < n->count && n->titles[i].addon; k++) {
            NupTitle *a = &n->titles[i], *b = &n->titles[k];
            if (i != k && b->addon && a->title_id == b->title_id)
                leave_out(b->version > a->version ? a : b);
        }
}

static int edition_update(const Nup *n, uint64_t id) {
    int best = -1;
    for (int i = 0; i < n->count; i++) {
        const NupTitle *x = &n->titles[i];
        if (x->update && (x->title_id >> 56) == 0x04 && has_code(n, x) &&
            ((x->title_id ^ id) & 0x00FFFFFFFFFFF000ull) == 0 &&
            (best < 0 || x->version > n->titles[best].version)) best = i;
    }
    return best;
}

static int update_for_empty_base(const Nup *n, uint64_t id) {
    int best = -1;
    for (int i = 0; i < n->count; i++) {
        const NupTitle *x = &n->titles[i];
        if (x->update && (x->title_id & ~0x800ull) == id &&
            (best < 0 || x->version > n->titles[best].version)) best = i;
    }
    return best;
}

static bool check_update_data(const Nup *n, const NupTitle *t, char *err, size_t errn) {
    if ((t->romfs != NUP_NONE && n->sizes[t->romfs].data) ||
        (t->romfs_below != NUP_NONE && n->sizes[t->romfs_below].data)) return true;
    return fail(err, errn, "The .nup's update has no game data for its empty base.");
}

uint32_t nup_repaired(const Nup *n) { return n->repaired; }

Nup *nup_open(NupReadFn read, void *user, uint64_t size, char *err, size_t errn) {
    uint8_t h[0x80];
    if (size < sizeof(h) || read(user, 0, h, sizeof(h)) || !nup_is_header(h, sizeof(h))) {
        fail(err, errn, "This is not a .nup dump.");
        return NULL;
    }
    uint64_t toc_off = rd64(h + 8), toc_size = rd64(h + 0x10);
    if (toc_off < sizeof(h) || toc_size < 0x30 || toc_size > TABLE_MAX ||
        toc_off > size || toc_size > size - toc_off) {
        fail(err, errn, "The .nup's file table lies outside the file: it is cut short or damaged.");
        return NULL;
    }
    Nup *n = calloc(1, sizeof(Nup));
    if (!n || !(n->toc = malloc((size_t)toc_size))) {
        free(n);
        fail(err, errn, "Not enough memory for the .nup's file table.");
        return NULL;
    }
    n->read = read;
    n->user = user;
    n->size = size;
    n->toc_size = toc_size;
    uint8_t digest[32];
    const uint8_t *t = n->toc;
    if (read(user, toc_off, n->toc, (size_t)toc_size)) {
        fail(err, errn, "The .nup's file table could not be read.");
        goto bad;
    }
    fsha256(n->toc, (size_t)toc_size, digest);
    if (memcmp(digest, h + 0x18, 32)) {
        fail(err, errn, "The .nup's file table fails its checksum: the dump is damaged.");
        goto bad;
    }
    uint32_t ntitles = rd32(t + 4);
    uint64_t ndirs = rd64(t + 8);
    n->nfiles = rd64(t + 0x10);
    uint64_t names_off = rd64(t + 0x18);
    n->names_size = rd64(t + 0x20);
    if (memcmp(t, "TOC\x01", 4) || !ntitles || ntitles != rd32(h + 0x48) ||
        !ndirs || ndirs > MAX_ENTRIES || n->nfiles > MAX_ENTRIES) {
        fail(err, errn, "The .nup's file table has a layout SeedSwap does not know.");
        goto bad;
    }
    n->ndirs = (uint32_t)ndirs;
    uint64_t dirs_off = 0x30 + 0x40ull * ntitles;
    uint64_t files_off = dirs_off + 0x18 * ndirs;
    uint64_t children_off = files_off + 0x50 * n->nfiles;
    if (children_off > names_off || names_off > toc_size || n->names_size > toc_size - names_off) {
        fail(err, errn, "The .nup's file table is inconsistent: the dump is damaged.");
        goto bad;
    }
    n->dirs = t + dirs_off;
    n->files = t + files_off;
    n->children = t + children_off;
    n->names = t + names_off;
    n->titles = calloc(ntitles, sizeof(NupTitle));
    n->blob_off = calloc(ntitles, sizeof(uint64_t));
    n->blob_size = calloc(ntitles, sizeof(uint64_t));
    if (!n->titles || !n->blob_off || !n->blob_size) {
        fail(err, errn, "Not enough memory.");
        goto bad;
    }
    uint64_t capacity = (names_off - children_off) / 4;
    repair_counts(n, capacity);
    for (uint32_t i = 0; i < n->ndirs; i++) n->nchildren += rd32(dir_at(n, i) + 12);
    if (n->nchildren > MAX_ENTRIES) {
        fail(err, errn, "A folder entry in the .nup is damaged.");
        goto bad;
    }
    for (uint32_t i = 0; i < n->ndirs; i++) {
        const uint8_t *e = dir_at(n, i);
        if ((rd32(e + 4) && !name_ok(n, e)) || (uint64_t)rd32(e + 8) + rd32(e + 12) > capacity) {
            fail(err, errn, "A folder entry in the .nup is damaged.");
            goto bad;
        }
    }
    for (uint64_t i = 0; i < n->nfiles; i++) {
        const uint8_t *e = file_at(n, i);
        uint64_t fsize = rd64(e + 8), off = rd64(e + 16), stored = rd64(e + 24);
        uint8_t codec = e[0x40];
        if (codec > CODEC_LZ4B) {
            snprintf(err, errn, "The .nup packs files in a way SeedSwap does not read (codec %u).", codec);
            goto bad;
        }
        if (!name_ok(n, e) || (codec == CODEC_RAW ? stored != fsize : !stored || !fsize) || off > size ||
            stored > size - off) {
            fail(err, errn, "A file entry in the .nup is damaged or points outside the file.");
            goto bad;
        }
    }
    if (!size_trees(n, err, errn)) goto bad;
    n->base = n->newest = -1;
    for (uint32_t i = 0; i < ntitles; i++) {
        const uint8_t *r = t + 0x30 + 0x40 * i;
        NupTitle *x = &n->titles[i];
        x->title_id = rd64(r);
        x->root = rd32(r + 8);
        x->exefs = rd32(r + 12);
        x->romfs = rd32(r + 16);
        x->version = rd32(r + 20);
        uint8_t kind = r[24];
        x->update = kind == 1;
        x->addon = kind == 2;
        if (kind > 2) {
            fail(err, errn, "The .nup holds a kind of content SeedSwap does not know.");
            goto bad;
        }
        n->blob_off[i] = rd64(r + 32);
        n->blob_size[i] = rd32(r + 40);
        x->record_offset = n->blob_off[i];
        x->record_size = n->blob_size[i];
        x->romfs_below = NUP_NONE;
        const char *lost = x->root >= n->ndirs ? "main" : x->exefs != NUP_NONE && x->exefs >= n->ndirs ? "exefs"
                         : x->romfs != NUP_NONE && x->romfs >= n->ndirs ? "romfs" : NULL;
        if (lost) {
            snprintf(err, errn, "The .nup's %s folder for %016llx isn't there: the dump is damaged.", lost,
                     (unsigned long long)x->title_id);
            goto bad;
        }
        if (n->blob_off[i] > size || n->blob_size[i] > size - n->blob_off[i] || n->blob_size[i] > META_MAX) {
            snprintf(err, errn, "The .nup's details for %016llx point outside the file: it is cut short or damaged.",
                     (unsigned long long)x->title_id);
            goto bad;
        }
        n->count++;
        uint32_t edition = x->addon ? NUP_NONE : edition_dir(n, x->root), code = sub_dir(n, edition, "exefs");
        if (code != NUP_NONE && (x->exefs == NUP_NONE || x->exefs == code)) {
            uint32_t data = sub_dir(n, edition, "romfs");
            x->exefs = code;
            x->title_id = 0x0400000000000000ull | (x->title_id & 0x00FFFFFFFFFFF000ull) | 1;
            if (x->romfs == NUP_NONE || x->romfs == data) x->romfs = sub_dir(n, x->root, "romfs");
            if (data != NUP_NONE) {
                x->romfs_below = x->romfs;
                x->romfs = data;
            }
        }
        if ((x->addon && x->romfs == NUP_NONE) || (x->update && x->exefs == NUP_NONE && x->romfs == NUP_NONE))
            leave_out(x);
    }
    drop_older_addons(n);
    n->under = -1;
    int base_s2 = -1, base0 = -1, base_prog = -1;
    for (int i = 0; i < n->count; i++) {
        const NupTitle *x = &n->titles[i];
        if (x->update || x->addon) continue;
        uint64_t tid = x->title_id;
        if (!has_code(n, x) && (!tid || (x->exefs == NUP_NONE && x->romfs == NUP_NONE))) continue;
        if ((tid >> 56) == 0x04 && x->exefs != NUP_NONE && (tid & 0xfff) < 0x800 && base_s2 < 0) base_s2 = i;
        else if ((tid & 0xfff) == 0 && base0 < 0) base0 = i;
        else if (x->exefs != NUP_NONE && (tid & 0xfff) < 0x800 && base_prog < 0) base_prog = i;
    }
    n->base = base_s2 >= 0 ? base_s2 : base0 >= 0 ? base0 : base_prog;
    if (n->base < 0) {
        int best = -1;
        for (int i = 0; i < n->count; i++) {
            const NupTitle *x = &n->titles[i];
            if (!x->update || x->exefs == NUP_NONE) continue;
            bool s2 = (x->title_id >> 56) == 0x04;
            if (!s2 && (x->title_id & 0x7ff)) continue;
            if (best < 0) { best = i; continue; }
            bool best_s2 = (n->titles[best].title_id >> 56) == 0x04;
            if (s2 && !best_s2) best = i;
            else if (s2 == best_s2 &&
                     (x->title_id & ~0x800ull) == (n->titles[best].title_id & ~0x800ull) &&
                     x->version > n->titles[best].version)
                best = i;
        }
        if (best >= 0) {
            n->titles[best].title_id &= ~0x800ull;
            n->base = best;
        }
    }
    if (n->base < 0 && !nup_addon_count(n)) {
        fail(err, errn, n->titles[0].update ? "The .nup holds an update without its game. Use a .nup with the game in it."
                                            : "The .nup holds no base game.");
        goto bad;
    }
    n->newest = n->base;
    bool empty_base = n->base >= 0 && n->titles[n->base].romfs == NUP_NONE && !has_code(n, &n->titles[n->base]);
    for (int i = 0; n->base >= 0 && !empty_base && i < n->count; i++) {
        const NupTitle *x = &n->titles[i];
        const uint64_t base_id = n->titles[n->base].title_id;
        if (!x->update || x->exefs == NUP_NONE) continue;
        if ((x->title_id & 0x00FFFFFFFFFFF000ull) != (base_id & 0x00FFFFFFFFFFF000ull)) continue;
        bool cur_s2 = (n->titles[n->newest].title_id >> 56) == 0x04;
        bool x_s2 = (x->title_id >> 56) == 0x04;
        if (cur_s2 && !x_s2) continue;
        if (!n->titles[n->newest].update || (x_s2 && !cur_s2) ||
            (x_s2 == cur_s2 && x->version > n->titles[n->newest].version))
            n->newest = i;
    }
    for (int i = 0; n->base >= 0 && i < n->count; i++) {
        const NupTitle *x = &n->titles[i], *t = &n->titles[n->newest];
        if (x->update && x->exefs == NUP_NONE && (x->title_id & ~0x800ull) == (t->title_id & ~0x800ull) &&
            x->version > (t->update ? t->version : 0)) {
            snprintf(err, errn, "The .nup's update v%u has game data but no code (exefs).", x->version);
            goto bad;
        }
    }
    if (empty_base) {
        n->newest = update_for_empty_base(n, nup_base(n)->title_id);
        if (n->newest < 0 || !has_code(n, &n->titles[n->newest])) {
            int s2 = edition_update(n, nup_base(n)->title_id);
            if (s2 >= 0) {
                n->titles[s2].title_id &= ~0x800ull;
                n->base = n->newest = s2;
            }
        }
        const NupTitle *t = nup_newest(n);
        if (!t || !has_code(n, t)) {
            fail(err, errn, "The .nup has an empty base and needs a matching update with the game's code.");
            goto bad;
        }
        if (!check_update_data(n, t, err, errn)) goto bad;
    }
    if (n->newest >= 0) {
        NupTitle *latest = &n->titles[n->newest];
        const NupTitle *first = nup_base(n);
        if (latest->romfs == NUP_NONE && (latest->title_id & ~0x800ull) == first->title_id) {
            latest->romfs = first->romfs;
            latest->romfs_below = first->romfs_below;
        }
        uint64_t tid = n->titles[n->newest].title_id & ~0x800ull;
        if ((tid >> 56) == 0x04 && (tid & 0xfff) && (tid & 0xfff) < 0x10) {
            uint64_t s1 = (tid & 0x00fffffffffff000ull) | 0x0100000000000000ull;
            for (int k = 0; k < n->count; k++)
                if (!n->titles[k].update && !n->titles[k].addon && n->titles[k].title_id == s1) {
                    n->under = n->titles[k].romfs == NUP_NONE ? update_for_empty_base(n, s1) : k;
                    break;
                }
            for (int k = 0; n->under >= 0 && k < n->count; k++)
                if (n->titles[k].update && n->titles[k].romfs != NUP_NONE &&
                    n->titles[k].title_id == (n->titles[n->under].title_id | 0x800) &&
                    (!n->titles[n->under].update || n->titles[k].version > n->titles[n->under].version))
                    n->under = k;
            if (n->under < 0) select_merged_romfs(n, tid, s1);
        }
        const NupTitle *t = nup_newest(n);
        if (t->exefs == NUP_NONE) {
            fail(err, errn, "The .nup has no code for its game.");
            goto bad;
        }
        if (t->romfs == NUP_NONE && n->under < 0) {
            fail(err, errn, "The .nup has the game's code but not its data.");
            goto bad;
        }
    }
    n->cache = malloc(CHUNK);
    return n;
bad:
    nup_close(n);
    return NULL;
}

const NupTitle *nup_base(const Nup *n) { return n->base >= 0 ? &n->titles[n->base] : NULL; }
const NupTitle *nup_newest(const Nup *n) { return n->newest >= 0 ? &n->titles[n->newest] : NULL; }

uint32_t nup_exefs_span_count(const Nup *n, const NupTitle *t) {
    if (!n || !t || t->exefs == NUP_NONE) return 0;
    return rd32(dir_at(n, t->exefs) + 12);
}

bool nup_exefs_span(const Nup *n, const NupTitle *t, uint32_t index, uint64_t *off, uint64_t *stored) {
    if (!n || !t || t->exefs == NUP_NONE || index >= nup_exefs_span_count(n, t)) return false;
    const uint8_t *d = dir_at(n, t->exefs);
    uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + index);
    if (v < n->ndirs) return false;
    const uint8_t *e = file_at(n, v - n->ndirs);
    if (off) *off = rd64(e + 16);
    if (stored) *stored = rd64(e + 24);
    return true;
}

const NupTitle *nup_under(const Nup *n) { return n->under >= 0 ? &n->titles[n->under] : NULL; }

int nup_addon_count(const Nup *n) {
    int k = 0;
    for (int i = 0; i < n->count; i++) k += n->titles[i].addon;
    return k;
}

const NupTitle *nup_addon(const Nup *n, int i) {
    for (int k = 0; k < n->count; k++)
        if (n->titles[k].addon && !i--) return &n->titles[k];
    return NULL;
}

void nup_set_reader(Nup *n, NupReadFn read, void *user) {
    n->read = read;
    n->try_read = NULL;
    n->user = user;
    n->cache_len = 0;
}

void nup_set_try_reader(Nup *n, NupReadFn try_read) {
    if (n) n->try_read = try_read;
}

static const uint8_t *record_field(const uint8_t *b, uint64_t size, uint16_t type, uint32_t *len) {
    for (uint64_t at = 0; at + 8 <= size;) {
        uint32_t l = rd32(b + at + 4);
        if (l > size - at - 8) break;
        if ((b[at] | b[at + 1] << 8) == type && l) {
            *len = l;
            return b + at + 8;
        }
        at += 8 + (uint64_t)l;
    }
    return NULL;
}

static const uint8_t *field(const uint8_t *b, uint64_t size, uint16_t type, uint32_t *len) {
    uint32_t npdm_len = 0;
    const uint8_t *npdm = record_field(b, size, 0, &npdm_len);
    bool from_zero = npdm && npdm_len >= 4 && !memcmp(npdm, "META", 4);
    return record_field(b, size, from_zero ? type - 1 : type, len);
}

void nup_field_text(NupField field, char *out, size_t outn) {
    if (field.data && !pkg_text_ok((const char *)field.data, field.size)) field.size = 0;
    pkg_copy_text(out, outn, (const char *)field.data, field.size);
}

static bool localized_next(NupField *list, const char **tag, size_t *tag_len, NupField *value) {
    if (!list->size) return false;
    size_t len = list->data[0], head = 1 + len + 4;
    if (head > list->size) return false;
    uint32_t size = rd32(list->data + 1 + len);
    if (size > list->size - head) return false;
    *tag = (const char *)list->data + 1;
    *tag_len = len;
    *value = (NupField){list->data + head, size};
    list->data += head + size;
    list->size -= head + size;
    return true;
}

static bool tag_is(const char *tag, size_t len, const char *want) {
    return want && len == strlen(want) && !strncasecmp(tag, want, len);
}

NupField nup_localized(NupField list, const char *want, size_t want_len, const char *alias) {
    const char *tag;
    size_t len;
    NupField value, equivalent = {0};
    while (localized_next(&list, &tag, &len, &value)) {
        if (!value.size) continue;
        if (len == want_len && !strncasecmp(tag, want, len)) return value;
        if (tag_is(tag, len, alias)) equivalent = value;
    }
    return equivalent;
}

NupField nup_preferred_name(NupField list) {
    NupField value, best = {0};
    const char *tag;
    size_t tag_len;
    int rank = 4;
    while (localized_next(&list, &tag, &tag_len, &value)) {
        int r = tag_is(tag, tag_len, "en-us") ? 0 : tag_is(tag, tag_len, "en-gb") ? 1
              : tag_is(tag, tag_len, "en") || (tag_len > 2 && !strncasecmp(tag, "en-", 3)) ? 2 : 3;
        if (value.size && r < rank) {
            rank = r;
            best = value;
        }
    }
    return best;
}

static NupField record_nacp(const uint8_t *record, uint64_t size) {
    uint32_t len = 0;
    const uint8_t *data = field(record, size, 2, &len);
    if (len < NACP_SIZE || !memcmp(data, "\xff\xd8\xff", 3) || !memcmp(data, "\x89PNG\r\n\x1a\n", 8))
        return (NupField){0};
    for (size_t i = 0; i < NACP_SIZE; i++)
        if (data[i]) return (NupField){data, len};
    return (NupField){0};
}

void nup_record_name(const uint8_t *b, uint64_t size, char *out, size_t outn) {
    uint32_t len = 0;
    const uint8_t *v;
    out[0] = 0;
    if ((v = field(b, size, 5, &len))) nup_field_text((NupField){v, len}, out, outn);
    if (!out[0] && (v = field(b, size, 9, &len))) nup_field_text(nup_preferred_name((NupField){v, len}), out, outn);
    if (!out[0]) {
        NupField nacp = record_nacp(b, size);
        pkg_nacp_names(nacp.data, nacp.size, out, outn, NULL, 0);
    }
}

static uint8_t *record_read(const Nup *n, int i, uint64_t *size) {
    *size = 0;
    if (i < 0 || i >= n->count) return NULL;
    uint64_t sz = n->blob_size[i];
    uint8_t *b = sz >= 8 ? malloc((size_t)sz) : NULL;
    if (b && n->read(n->user, n->blob_off[i], b, (size_t)sz)) {
        free(b);
        return NULL;
    }
    *size = sz;
    return b;
}

bool nup_control(const Nup *n, const NupTitle *t, NupControl *out) {
    *out = (NupControl){0};
    int i = (int)(t - n->titles);
    if (n->blob_size[i] < 8) return true;
    uint64_t size;
    uint8_t *b = record_read(n, i, &size);
    if (!b) return false;
    out->record = b;
    out->nacp = record_nacp(b, size);
    out->icon.data = field(b, size, 3, &out->icon.size);
    out->version.data = field(b, size, 4, &out->version.size);
    out->name.data = field(b, size, 5, &out->name.size);
    out->publisher.data = field(b, size, 6, &out->publisher.size);
    out->names.data = field(b, size, 9, &out->names.size);
    out->icons.data = field(b, size, 10, &out->icons.size);
    return true;
}

static void name_in(const Nup *n, int i, char *out, size_t outn) {
    uint64_t size = 0;
    uint8_t *b = record_read(n, i, &size);
    if (b) nup_record_name(b, size, out, outn);
    free(b);
}

void nup_display_version(const Nup *n, char *out, size_t outn) {
    out[0] = 0;
    int order[2] = {n->newest >= 0 ? n->newest : n->base, n->base};
    for (int k = 0; k < 2 && !out[0]; k++) {
        int i = order[k];
        if (i < 0 || (k && i == order[0])) continue;
        NupControl m;
        if (nup_control(n, &n->titles[i], &m)) {
            nup_field_text(m.version, out, outn);
            free(m.record);
        }
    }
    if (!out[0] && n->newest >= 0) snprintf(out, outn, "%u", n->titles[n->newest].version);
}

void nup_publisher(const Nup *n, char *out, size_t outn) {
    out[0] = 0;
    int order[2] = {n->newest >= 0 ? n->newest : n->base, n->base};
    for (int k = 0; k < 2 && !out[0]; k++) {
        int i = order[k];
        if (i < 0 || (k && i == order[0])) continue;
        NupControl m;
        if (!nup_control(n, &n->titles[i], &m)) continue;
        if (m.nacp.data) pkg_nacp_names(m.nacp.data, m.nacp.size, NULL, 0, out, outn);
        if (!out[0] && m.publisher.data) nup_field_text(m.publisher, out, outn);
        free(m.record);
    }
}

static bool is_valid_jpeg(const uint8_t *d, size_t len) {
    return d && len >= 16 && len <= 2u * 1024 * 1024 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff;
}

bool nup_icon(const Nup *n, uint8_t **out, size_t *size) {
    *out = NULL;
    *size = 0;
    int order[2] = {n->newest >= 0 ? n->newest : n->base, n->base};
    for (int k = 0; k < 2; k++) {
        int i = order[k];
        if (i < 0 || (k && i == order[0])) continue;
        NupControl m;
        if (!nup_control(n, &n->titles[i], &m)) continue;
        NupField best = is_valid_jpeg(m.icon.data, m.icon.size) ? m.icon : (NupField){0};
        if (!best.size && m.icons.size) {
            NupField list = m.icons, val;
            const char *tag;
            size_t tl;
            int rank = 4;
            while (localized_next(&list, &tag, &tl, &val)) {
                int r = tag_is(tag, tl, "en-us") ? 0 : tag_is(tag, tl, "en-gb") ? 1
                      : tag_is(tag, tl, "en") || (tl > 2 && !strncasecmp(tag, "en-", 3)) ? 2 : 3;
                if (is_valid_jpeg(val.data, val.size) && r < rank) {
                    rank = r;
                    best = val;
                }
            }
        }
        if (best.data && best.size) {
            uint8_t *copy = malloc(best.size);
            if (copy) {
                memcpy(copy, best.data, best.size);
                *out = copy;
                *size = best.size;
                free(m.record);
                return true;
            }
        }
        free(m.record);
    }
    return false;
}

bool nup_nacp(const Nup *n, uint8_t out[0x4000]) {
    int order[2] = {n->newest >= 0 ? n->newest : n->base, n->base};
    for (int k = 0; k < 2; k++) {
        int i = order[k];
        if (i < 0 || (k && i == order[0])) continue;
        NupControl m;
        if (!nup_control(n, &n->titles[i], &m)) continue;
        if (m.nacp.data && m.nacp.size >= 0x4000) {
            memcpy(out, m.nacp.data, 0x4000);
            free(m.record);
            return true;
        }
        free(m.record);
    }
    return false;
}

void nup_name(const Nup *n, char *out, size_t outn) {
    out[0] = 0;
    if (n->newest >= 0) name_in(n, n->newest, out, outn);
    if (n->base >= 0 && !out[0]) name_in(n, n->base, out, outn);
    for (int i = 0; i < n->count && !out[0]; i++) name_in(n, i, out, outn);
}

static bool dctx_ready(Nup *n) { return n->dctx || (n->dctx = ZSTD_createDCtx()); }

static bool zstd_memory(size_t r) {
    return ZSTD_getErrorCode(r) == ZSTD_error_memory_allocation || ZSTD_getErrorCode(r) == ZSTD_error_frameParameter_windowTooLarge;
}

enum { GOT_OK, GOT_READ, GOT_DAMAGED, GOT_NOMEM };

#define LZ4B_HEAD 16u

static bool lz4b_head(const uint8_t *h, uint64_t size, uint64_t stored, uint64_t *blocks, uint32_t *shift) {
    uint32_t s = rd32(h + 4);
    if (memcmp(h, "LZ4B", 4) || rd32(h + 12) || s < 12 || s > 16) return false;
    uint64_t nb = rd32(h + 8);
    if (nb != (size + ((1ull << s) - 1)) >> s || LZ4B_HEAD + (nb + 1) * 8 > stored) return false;
    *blocks = nb;
    *shift = s;
    return true;
}

static bool lz4b_block(const uint8_t *offs, uint64_t i, uint64_t blocks, uint64_t size, uint64_t stored, uint32_t shift,
                       uint64_t *at, uint64_t *len, uint64_t *raw) {
    uint64_t a = rd64(offs + 8 * i), b = rd64(offs + 8 * (i + 1)), table_end = LZ4B_HEAD + (blocks + 1) * 8;
    *raw = size - (i << shift) < (1ull << shift) ? size - (i << shift) : 1ull << shift;
    if ((i == 0 && a != table_end) || (i + 1 == blocks && b != stored) || a < table_end || b <= a || b > stored ||
        b - a > *raw)
        return false;
    *at = a;
    *len = b - a;
    return true;
}

static bool lz4b_unpack_block(const uint8_t *src, uint64_t len, uint8_t *dst, uint64_t raw) {
    if (len == raw) {
        memcpy(dst, src, (size_t)raw);
        return true;
    }
    return stage_lz4_block(src, (size_t)len, dst, (size_t)raw);
}

static bool lz4b_unpack(const uint8_t *z, uint64_t stored, uint8_t *out, uint64_t size) {
    uint64_t blocks, at, len, raw;
    uint32_t shift;
    if (stored < LZ4B_HEAD || !lz4b_head(z, size, stored, &blocks, &shift)) return false;
    for (uint64_t i = 0; i < blocks; i++)
        if (!lz4b_block(z + LZ4B_HEAD, i, blocks, size, stored, shift, &at, &len, &raw) ||
            !lz4b_unpack_block(z + at, len, out + (i << shift), raw))
            return false;
    return true;
}

static int file_read(Nup *n, const uint8_t *e, uint8_t *out) {
    uint64_t size = rd64(e + 8), stored = rd64(e + 24);
    if (e[0x40] == CODEC_RAW) return n->read(n->user, rd64(e + 16), out, (size_t)size) ? GOT_READ : GOT_OK;
    uint8_t *z = malloc((size_t)stored);
    if (!z || (e[0x40] == CODEC_ZSTD && !dctx_ready(n))) {
        free(z);
        return GOT_NOMEM;
    }
    int r = GOT_READ;
    if (!n->read(n->user, rd64(e + 16), z, (size_t)stored)) {
        if (e[0x40] == CODEC_LZ4B) r = lz4b_unpack(z, stored, out, size) ? GOT_OK : GOT_DAMAGED;
        else {
            size_t got = ZSTD_decompressDCtx(n->dctx, out, (size_t)size, z, (size_t)stored);
            r = ZSTD_isError(got) ? (zstd_memory(got) ? GOT_NOMEM : GOT_DAMAGED) : got == size ? GOT_OK : GOT_DAMAGED;
        }
    }
    free(z);
    return r;
}

/* Use the non-blocking reader when probing NSO headers during stream planning. */
static int head_read(Nup *n, uint64_t off, void *buf, size_t len) {
    return n->try_read ? n->try_read(n->user, off, buf, len) : n->read(n->user, off, buf, len);
}

/* Read just the NSO header (first 0x100 bytes) of a file record, without unpacking the whole blob. */
static bool file_head(Nup *n, const uint8_t *e, uint8_t out[0x100]) {
    uint64_t size = rd64(e + 8), src = rd64(e + 16), stored = rd64(e + 24);
    if (size < 0x100) return false;
    if (e[0x40] == CODEC_RAW) return head_read(n, src, out, 0x100) == 0;
    if (!n->zin && !(n->zin = malloc(ZIN))) return false;
    if (e[0x40] == CODEC_ZSTD) {
        if (!dctx_ready(n)) return false;
        ZSTD_DCtx_reset(n->dctx, ZSTD_reset_session_only);
        ZSTD_inBuffer in = {n->zin, 0, 0};
        uint64_t in_at = 0, out_at = 0;
        while (out_at < 0x100) {
            if (in.pos == in.size) {
                if (in_at == stored) return false;
                size_t len = stored - in_at < ZIN ? (size_t)(stored - in_at) : ZIN;
                if (head_read(n, src + in_at, n->zin, len)) return false;
                in_at += len;
                in.size = len;
                in.pos = 0;
            }
            ZSTD_outBuffer ob = {out, 0x100 - (size_t)out_at, 0};
            size_t r = ZSTD_decompressStream(n->dctx, &ob, &in);
            if (ZSTD_isError(r)) return false;
            out_at += ob.pos;
            if (!ob.pos && !r) return false;
        }
        return true;
    }
    if (e[0x40] == CODEC_LZ4B) {
        uint8_t h[LZ4B_HEAD];
        if (stored < LZ4B_HEAD || head_read(n, src, h, sizeof(h))) return false;
        uint64_t blocks, at, len, raw;
        uint32_t shift;
        if (!lz4b_head(h, size, stored, &blocks, &shift) || (1u << shift) > CHUNK || blocks > ZIN / 8) return false;
        if (head_read(n, src + LZ4B_HEAD, n->zin, (size_t)((blocks + 1) * 8))) return false;
        uint8_t *tmp = malloc(1u << shift);
        if (!tmp) return false;
        uint64_t out_at = 0;
        for (uint64_t i = 0; out_at < 0x100 && i < blocks; i++) {
            if (!lz4b_block(n->zin, i, blocks, size, stored, shift, &at, &len, &raw) || len > ZIN ||
                head_read(n, src + at, n->zin, (size_t)len) || !lz4b_unpack_block(n->zin, len, tmp, raw)) {
                free(tmp);
                return false;
            }
            size_t take = 0x100 - (size_t)out_at < raw ? (size_t)(0x100 - out_at) : (size_t)raw;
            memcpy(out + out_at, tmp, take);
            out_at += take;
        }
        free(tmp);
        return out_at == 0x100;
    }
    return false;
}

bool nup_exefs_image_capacity(Nup *n, const NupTitle *t, uint64_t *size, char *err, size_t errn) {
    if (!n || !t || t->exefs == NUP_NONE) return fail(err, errn, "This part of the .nup has no code.");
    const uint8_t *d = dir_at(n, t->exefs);
    uint64_t total = 0, names = 0;
    uint32_t count = rd32(d + 12);
    if (!count || count > STAGE_MAX_FILES + 1) return fail(err, errn, "The game's code folder in the .nup is unexpected.");
    for (uint32_t k = 0; k < count; k++) {
        uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + k);
        if (v < n->ndirs) return fail(err, errn, "The game's code folder in the .nup is unexpected.");
        const uint8_t *e = file_at(n, v - n->ndirs);
        uint64_t file_size = rd64(e + 8), name_len = rd32(e + 4);
        if (!name_len || name_len >= 32 || file_size > STAGE_EXEFS_MAX)
            return fail(err, errn, "The game's code folder in the .nup is too large.");
        /* nso_build() writes a changed Switch 2 ZBIC NSO with every segment stored uncompressed (there is no
         * ZBIC compressor), so the converted code image can be far larger than the NSO in the .nup. Count that
         * worst case here so the HOME prebuild reserves enough code capacity. */
        if (file_size >= 0x100) {
            uint8_t hdr[0x100];
            if (file_head(n, e, hdr) && !memcmp(hdr, "NSO0", 4)) {
                uint32_t flags = rd32(hdr + 0x0c);
                if ((flags & 0x80) && (flags & 7)) {
                    uint64_t worst = 0x100ull + rd32(hdr + 0x2c);
                    for (int i = 0; i < 3; i++) worst += rd32(hdr + 0x18 + 0x10 * i);
                    if (worst > file_size) file_size = worst;
                }
            }
        }
        if (file_size > STAGE_EXEFS_MAX || file_size > STAGE_EXEFS_MAX - total)
            return fail(err, errn, "The game's code folder in the .nup is too large.");
        total += file_size;
        names += name_len + 1;
    }
    uint64_t unpadded = 16 + 0x18ull * count + names + total + STAGE_NPDM_PAD;
    if (unpadded > STAGE_EXEFS_MAX) return fail(err, errn, "The game's code in the .nup is too large.");
    *size = unpadded;
    return true;
}

bool nup_exefs(Nup *n, const NupTitle *t, uint64_t program_id, StageExefs *out, char *err, size_t errn) {
    memset(out, 0, sizeof(*out));
    if (t->exefs == NUP_NONE) return fail(err, errn, "This part of the .nup has no code.");
    const uint8_t *d = dir_at(n, t->exefs);
    bool ok = true, have[4] = {0};
    uint64_t total = 0;
    char why[160] = "The game's code folder (exefs) in the .nup has an unexpected file.";
    for (uint32_t k = 0; ok && k < rd32(d + 12); k++) {
        uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + k);
        if (v < n->ndirs) {
            ok = false;
            break;
        }
        const uint8_t *e = file_at(n, v - n->ndirs);
        char name[40];
        uint64_t size = rd64(e + 8);
        if (rd32(e + 4) >= 32 || size > STAGE_EXEFS_MAX || size > STAGE_EXEFS_MAX - total ||
            out->count >= STAGE_MAX_FILES) {
            ok = false;
            break;
        }
        total += size;
        name_of(n, e, name, sizeof(name));
        uint8_t *data = malloc(size ? (size_t)size : 1), digest[32];
        int got = data ? file_read(n, e, data) : GOT_NOMEM;
        if (got != GOT_OK) {
            free(data);
            snprintf(why, sizeof(why),
                     got == GOT_NOMEM   ? "Not enough memory to read the game's %s from the .nup."
                     : got == GOT_READ ? "The game's %s could not be read from the .nup."
                                       : "The game's %s in the .nup does not unpack: the dump is damaged.",
                     name);
            ok = false;
            break;
        }
        fsha256(data, (size_t)size, digest);
        if (memcmp(digest, e + 0x20, 32)) {
            free(data);
            snprintf(why, sizeof(why), "The game's %s in the .nup fails its checksum: the dump is damaged.", name);
            ok = false;
            break;
        }
        if (!strcmp(name, "main.npdm")) {
            free(out->game_npdm);
            out->game_npdm = data;
            out->game_npdm_size = (size_t)size;
            have[0] = true;
            continue;
        }
        StageFile *f = &out->files[out->count++];
        snprintf(f->name, sizeof(f->name), "%s", name);
        f->data = data;
        f->size = (size_t)size;
        have[1] |= !strcmp(name, "main");
        have[2] |= !strcmp(name, "rtld");
        have[3] |= stage_is_sdk(name);
    }
    if (ok && (!have[0] || !have[1])) {
        stage_missing_code(have, "The game's code folder in the .nup", why, sizeof(why));
        ok = false;
    }
    if (ok) {
        const uint8_t *p = out->game_npdm;
        size_t pn = out->game_npdm_size;
        uint32_t aci = pn >= 0x80 ? rd32(p + 0x70) : 0, aci_size = pn >= 0x80 ? rd32(p + 0x74) : 0;
        if (pn < 0x80 || memcmp(p, "META", 4) || (uint64_t)aci + aci_size > pn || aci_size < 0x40 ||
            memcmp(p + aci, "ACI0", 4) || rd64(p + aci + 0x10) != program_id) {
            snprintf(why, sizeof(why), "The game's main.npdm in the .nup does not name this program; the dump is damaged.");
            ok = false;
        }
    }
    if (!ok) {
        stage_exefs_free(out);
        return fail(err, errn, why);
    }
    return true;
}

typedef struct {
    uint32_t *dir, *dir_parent, *dir_meta;
    uint32_t *layer[MAX_LAYERS];
    uint32_t nd;
    uint32_t *file, *file_parent, *file_meta;
    uint64_t *file_off;
    uint32_t nf;
    uint32_t *order;
    uint32_t nu;
    uint64_t data_size, tables_at, total;
    uint8_t header[DATA_START];
    uint8_t *tail;
    size_t tail_size;
} Build;

static void build_free(Build *b) {
    free(b->dir);
    free(b->dir_parent);
    free(b->dir_meta);
    for (int i = 0; i < MAX_LAYERS; i++) free(b->layer[i]);
    free(b->file);
    free(b->file_parent);
    free(b->file_meta);
    free(b->file_off);
    free(b->order);
    free(b->tail);
    memset(b, 0, sizeof(*b));
}

uint32_t nup_name_hash(uint32_t parent, const uint8_t *name, size_t len) {
    uint32_t v = parent ^ 123456789u;
    for (size_t i = 0; i < len; i++) {
        v = v >> 5 | v << 27;
        v ^= name[i];
    }
    return v;
}

uint32_t nup_hash_count(uint32_t entries) {
    if (entries < 3) return 3;
    if (entries < 19) return entries | 1;
    uint32_t c = entries;
    while (c % 2 == 0 || c % 3 == 0 || c % 5 == 0 || c % 7 == 0 || c % 11 == 0 || c % 13 == 0 || c % 17 == 0) c++;
    return c;
}

static const Nup *g_sort;
static uint32_t *g_files;
static int cmp_data(const void *a, const void *b) {
    const uint8_t *x = file_at(g_sort, g_files[*(const uint32_t *)a]), *y = file_at(g_sort, g_files[*(const uint32_t *)b]);
    uint64_t xo = rd64(x + 16), yo = rd64(y + 16), xs = rd64(x + 8), ys = rd64(y + 8);
    if (xo != yo) return xo < yo ? -1 : 1;
    if (xs != ys) return xs < ys ? -1 : 1;
    return *(const uint32_t *)a < *(const uint32_t *)b ? -1 : 1;
}

static bool same_name(const Nup *n, const uint8_t *x, const uint8_t *y) {
    return rd32(x + 4) == rd32(y + 4) && !memcmp(n->names + rd32(x), n->names + rd32(y), rd32(x + 4));
}

static bool build_plan(Nup *n, const NupTitle *t, Build *b, char *err, size_t errn) {
    memset(b, 0, sizeof(*b));
    const NupTitle *under = t->addon || nup_under(n) == t ? NULL : nup_under(n);
    const uint32_t roots[MAX_LAYERS] = {under ? under->romfs_below : NONE, under ? under->romfs : NONE, t->romfs_below,
                                        t->romfs};
    uint32_t layers = 0, cap_d = 0, cap_f = 0, top[MAX_LAYERS];
    for (int i = 0; i < MAX_LAYERS; i++) {
        if (roots[i] == NONE) continue;
        cap_d = add_capped(cap_d, n->sizes[roots[i]].dirs);
        cap_f = add_capped(cap_f, n->sizes[roots[i]].files);
        top[layers++] = roots[i];
    }
    if (!layers) return fail(err, errn, "This part of the .nup has no game data.");
    if (cap_d >= MAX_UNFOLDED || cap_f >= MAX_UNFOLDED)
        return fail(err, errn, "The game data has too many files for a RomFS image.");
    b->dir = malloc(4 * (size_t)cap_d);
    b->dir_parent = malloc(4 * (size_t)cap_d);
    b->dir_meta = malloc(4 * (size_t)cap_d);
    b->file = malloc(4 * (size_t)(cap_f + 1));
    b->file_parent = malloc(4 * (size_t)(cap_f + 1));
    if (!b->dir || !b->dir_parent || !b->dir_meta || !b->file || !b->file_parent) goto nomem;
    for (uint32_t i = 0; i < layers; i++) {
        if (!(b->layer[i] = malloc(4 * (size_t)cap_d))) goto nomem;
        b->layer[i][0] = top[i];
    }
    b->dir[0] = top[0];
    b->dir_parent[0] = 0;
    b->nd = 1;
    for (uint32_t i = 0; i < b->nd; i++) {
        uint32_t d0 = b->nd, f0 = b->nf;
        for (uint32_t side = 0; side < layers; side++) {
            uint32_t src = b->layer[side][i];
            if (src == NONE) continue;
            const uint8_t *d = dir_at(n, src);
            for (uint32_t k = 0; k < rd32(d + 12); k++) {
                uint32_t v = child_at(n, (uint64_t)rd32(d + 8) + k), j = NONE;
                if (v < n->ndirs) {
                    if (!rd32(dir_at(n, v) + 4)) {
                        fail(err, errn, "The .nup's game data folders are damaged.");
                        goto fail_free;
                    }
                    for (uint32_t q = d0; side && q < b->nd && j == NONE; q++)
                        if (b->layer[side][q] == NONE && same_name(n, dir_at(n, b->dir[q]), dir_at(n, v))) j = q;
                    if (j != NONE) {
                        b->layer[side][j] = v;
                        continue;
                    }
                    if (b->nd >= cap_d) {
                        fail(err, errn, "The .nup's game data folders are damaged.");
                        goto fail_free;
                    }
                    b->dir_parent[b->nd] = i;
                    for (uint32_t s = 0; s < layers; s++) b->layer[s][b->nd] = s == side ? v : NONE;
                    b->dir[b->nd++] = v;
                } else {
                    for (uint32_t q = f0; side && q < b->nf && j == NONE; q++)
                        if (same_name(n, file_at(n, b->file[q]), file_at(n, v - n->ndirs))) j = q;
                    if (j != NONE) {
                        b->file[j] = v - n->ndirs;
                        continue;
                    }
                    if (b->nf >= cap_f) {
                        fail(err, errn, "The .nup's game data folders are damaged.");
                        goto fail_free;
                    }
                    b->file_parent[b->nf] = i;
                    b->file[b->nf++] = v - n->ndirs;
                }
            }
        }
    }
    b->file_meta = malloc(4 * (size_t)(b->nf + 1));
    b->file_off = malloc(8 * (size_t)(b->nf + 1));
    b->order = malloc(4 * (size_t)(b->nf + 1));
    if (!b->file_meta || !b->file_off || !b->order) goto nomem;
    for (uint32_t i = 0; i < b->nf; i++) b->order[i] = i;
    g_sort = n;
    g_files = b->file;
    qsort(b->order, b->nf, 4, cmp_data);
    uint64_t at = 0;
    uint32_t nu = 0;
    for (uint32_t k = 0; k < b->nf; k++) {
        uint32_t i = b->order[k];
        const uint8_t *e = file_at(n, b->file[i]);
        if (nu) {
            uint32_t p = b->order[nu - 1];
            const uint8_t *q = file_at(n, b->file[p]);
            if (rd64(q + 16) == rd64(e + 16) && rd64(q + 8) == rd64(e + 8)) {
                if (memcmp(q + 0x20, e + 0x20, 32)) {
                    fail(err, errn, "The .nup's file table is inconsistent: the dump is damaged.");
                    goto fail_free;
                }
                b->file_off[i] = b->file_off[p];
                continue;
            }
        }
        at = align_up(at, 16);
        b->file_off[i] = at;
        at += rd64(e + 8);
        b->order[nu++] = i;
    }
    b->nu = nu;
    b->data_size = align_up(at, 16);
    uint64_t dmeta = 0, fmeta = 0;
    for (uint32_t i = 0; i < b->nd; i++) {
        b->dir_meta[i] = (uint32_t)dmeta;
        dmeta += align_up(DIR_FIXED + (i ? rd32(dir_at(n, b->dir[i]) + 4) : 0), 4);
        if (dmeta > 0xffffffffu) {
            fail(err, errn, "The game data has too many folders for a RomFS image.");
            goto fail_free;
        }
    }
    for (uint32_t i = 0; i < b->nf; i++) {
        b->file_meta[i] = (uint32_t)fmeta;
        fmeta += align_up(FILE_FIXED + rd32(file_at(n, b->file[i]) + 4), 4);
        if (fmeta > 0xffffffffu) {
            fail(err, errn, "The game data has too many files for a RomFS image.");
            goto fail_free;
        }
    }
    uint32_t hd = nup_hash_count(b->nd), hf = nup_hash_count(b->nf);
    uint64_t data_end = DATA_START + b->data_size;
    b->tables_at = align_up(data_end, 4);
    uint64_t dh_at = b->tables_at, dm_at = dh_at + 4ull * hd, fh_at = dm_at + dmeta, fm_at = fh_at + 4ull * hf;
    b->total = fm_at + fmeta;
    uint64_t tail = b->total - data_end;
    if (tail > 256ull * 1024 * 1024) {
        fail(err, errn, "The game data's RomFS tables would be too large.");
        goto fail_free;
    }
    b->tail_size = (size_t)tail;
    b->tail = calloc(1, b->tail_size);
    if (!b->tail) goto nomem;
    uint8_t *dh = b->tail + (dh_at - data_end), *dm = b->tail + (dm_at - data_end), *fh = b->tail + (fh_at - data_end),
            *fm = b->tail + (fm_at - data_end);
    memset(dh, 0xff, 4ull * hd);
    memset(fh, 0xff, 4ull * hf);
    for (uint32_t i = 0; i < b->nd; i++) {
        uint8_t *r = dm + b->dir_meta[i];
        wr32(r, b->dir_meta[b->dir_parent[i]]);
        wr32(r + 4, NONE);
        wr32(r + 8, NONE);
        wr32(r + 12, NONE);
    }
    for (uint32_t i = 1; i < b->nd; i++) {
        uint8_t *parent = dm + b->dir_meta[b->dir_parent[i]];
        if (i == 1 || b->dir_parent[i - 1] != b->dir_parent[i]) wr32(parent + 8, b->dir_meta[i]);
        else wr32(dm + b->dir_meta[i - 1] + 4, b->dir_meta[i]);
    }
    for (uint32_t i = 0; i < b->nd; i++) {
        uint8_t *r = dm + b->dir_meta[i];
        uint32_t len = i ? rd32(dir_at(n, b->dir[i]) + 4) : 0;
        const uint8_t *name = n->names + rd32(dir_at(n, b->dir[i]));
        uint32_t bucket = nup_name_hash(b->dir_meta[b->dir_parent[i]], name, len) % hd;
        wr32(r + 16, rd32(dh + 4 * bucket));
        wr32(dh + 4 * bucket, b->dir_meta[i]);
        wr32(r + 20, len);
        if (len) memcpy(r + DIR_FIXED, name, len);
    }
    for (uint32_t i = 0; i < b->nf; i++) {
        uint8_t *r = fm + b->file_meta[i];
        const uint8_t *e = file_at(n, b->file[i]);
        uint32_t parent = b->dir_meta[b->file_parent[i]], len = rd32(e + 4);
        const uint8_t *name = n->names + rd32(e);
        if (i == 0 || b->file_parent[i - 1] != b->file_parent[i]) wr32(dm + parent + 12, b->file_meta[i]);
        wr32(r, parent);
        wr32(r + 4, i + 1 < b->nf && b->file_parent[i + 1] == b->file_parent[i] ? b->file_meta[i + 1] : NONE);
        wr64(r + 8, b->file_off[i]);
        wr64(r + 16, rd64(e + 8));
        uint32_t bucket = nup_name_hash(parent, name, len) % hf;
        wr32(r + 24, rd32(fh + 4 * bucket));
        wr32(fh + 4 * bucket, b->file_meta[i]);
        wr32(r + 28, len);
        memcpy(r + FILE_FIXED, name, len);
    }
    memset(b->header, 0, sizeof(b->header));
    uint64_t hdr[10] = {0x50, dh_at, 4ull * hd, dm_at, dmeta, fh_at, 4ull * hf, fm_at, fmeta, DATA_START};
    for (int i = 0; i < 10; i++) wr64(b->header + 8 * i, hdr[i]);
    return true;
nomem:
    fail(err, errn, "Not enough memory for the game data's RomFS tables.");
fail_free:
    build_free(b);
    return false;
}

bool nup_romfs_size(Nup *n, const NupTitle *t, uint64_t *size, char *err, size_t errn) {
    Build b;
    bool ok = build_plan(n, t, &b, err, errn);
    if (ok) *size = b.total;
    build_free(&b);
    return ok;
}

bool nup_romfs_tables(Nup *n, const NupTitle *t, uint8_t header[0x50], uint8_t **tail, size_t *tail_size,
                      uint64_t *tables_at, uint64_t *total, char *err, size_t errn) {
    Build b;
    if (!build_plan(n, t, &b, err, errn)) return false;
    uint8_t *copy = malloc(b.tail_size);
    if (!copy) {
        build_free(&b);
        return fail(err, errn, "Not enough memory for the RomFS table copy.");
    }
    memcpy(copy, b.tail, b.tail_size);
    memcpy(header, b.header, 0x50);
    *tail = copy;
    *tail_size = b.tail_size;
    *tables_at = b.tables_at;
    *total = b.total;
    build_free(&b);
    return true;
}

typedef struct {
    ProgressFn cb;
    NupCopyFn copy;
    void *puser;
    uint64_t done, total, last_ms;
} Progress;

static bool tick(Progress *p, uint64_t add, const char *phase, uint64_t of_done, uint64_t of_total) {
    p->done += add;
    uint64_t now = plat_ms();
    if ((!p->cb && !p->copy) || (now - p->last_ms < 250 && p->done < p->total)) return true;
    p->last_ms = now;
    if (p->copy) return p->copy(p->puser, of_done, of_total);
    char text[160];
    snprintf(text, sizeof(text), "%s: %.2f of %.2f GB", phase, (double)of_done / 1e9, (double)of_total / 1e9);
    return p->cb(p->total ? (float)((double)p->done / (double)p->total) : -1.0f, text);
}

static void damaged(const Nup *n, const uint8_t *e, const char *what, char *err, size_t errn) {
    char name[128];
    name_of(n, e, name, sizeof(name));
    snprintf(err, errn, "The game file %s %s.", name, what);
}

typedef struct {
    NupWriteFn write;
    void *user;
    uint64_t to, next;
    FastSha256 *sha;
    bool sha_by_sink; /* ordered sink already feeds every emitted byte into sha */
} Writer;

typedef struct {
    Writer *writers;
    size_t count;
} WriterGroup;

static bool put(Writer *w, uint64_t off, const void *buf, size_t len);

static bool put_group_at(WriterGroup *g, const uint64_t *dsts, uint64_t rel, const void *buf, size_t len) {
    static const uint8_t zero[65536];
    for (size_t i = 0; i < g->count; i++) {
        if (dsts[i] == UINT64_MAX) continue;
        Writer *w = &g->writers[i];
        uint64_t dst = dsts[i] + rel;
        if (dst < w->next) return false;
        while (w->next < dst) {
            size_t gap = dst - w->next < sizeof(zero) ? (size_t)(dst - w->next) : sizeof(zero);
            if (!put(w, w->next, zero, gap)) return false;
        }
        if (!put(w, dst, buf, len)) return false;
    }
    return true;
}

static bool put(Writer *w, uint64_t off, const void *buf, size_t len) {
    if (off != w->next) return false;
    if (w->sha && !w->sha_by_sink) fsha256_update(w->sha, buf, len);
    w->next += len;
    return w->write(w->user, w->to + off, buf, len) == 0;
}

enum { PUT_OK, PUT_READ, PUT_WRITE, PUT_DAMAGED, PUT_NOMEM, PUT_STOPPED };

static int unpack_error(size_t r) { return zstd_memory(r) ? PUT_NOMEM : PUT_DAMAGED; }

static int put_packed(Nup *n, const uint8_t *e, WriterGroup *g, const uint64_t *dsts, uint8_t *obuf, FastSha256 *h,
                      Progress *pr, uint64_t copied, uint64_t total) {
    uint64_t size = rd64(e + 8), src = rd64(e + 16), stored = rd64(e + 24), in_at = 0, out_at = 0;
    if (!n->zin && !(n->zin = malloc(ZIN))) return PUT_NOMEM;
    ZSTD_DCtx_reset(n->dctx, ZSTD_reset_session_only);
    ZSTD_inBuffer in = {n->zin, 0, 0};
    while (out_at < size) {
        if (in.pos == in.size) {
            if (in_at == stored) return PUT_DAMAGED;
            size_t len = stored - in_at < ZIN ? (size_t)(stored - in_at) : ZIN;
            if (!rd(n, src + in_at, n->zin, len)) return PUT_READ;
            in_at += len;
            in.size = len;
            in.pos = 0;
        }
        ZSTD_outBuffer out = {obuf, size - out_at < CHUNK ? (size_t)(size - out_at) : CHUNK, 0};
        size_t r = ZSTD_decompressStream(n->dctx, &out, &in);
        if (ZSTD_isError(r)) return unpack_error(r);
        if (out.pos) {
            fsha256_update(h, obuf, out.pos);
            if (!put_group_at(g, dsts, out_at, obuf, out.pos)) return PUT_WRITE;
            out_at += out.pos;
            if (!tick(pr, out.pos, "Copying the game data", copied + out_at, total)) return PUT_STOPPED;
        }
    }
    return PUT_OK;
}

static int put_lz4b(Nup *n, const uint8_t *e, WriterGroup *g, const uint64_t *dsts, uint8_t *obuf, FastSha256 *h,
                    Progress *pr, uint64_t copied, uint64_t total) {
    uint64_t size = rd64(e + 8), src = rd64(e + 16), stored = rd64(e + 24), blocks, out_at = 0, fill = 0;
    uint32_t shift;
    uint8_t head[LZ4B_HEAD];
    if (stored < LZ4B_HEAD || !rd(n, src, head, sizeof(head))) return PUT_READ;
    if (!lz4b_head(head, size, stored, &blocks, &shift) || (1u << shift) > CHUNK) return PUT_DAMAGED;
    if (!n->zin && !(n->zin = malloc(ZIN))) return PUT_NOMEM;
    uint8_t *offs = malloc((size_t)(blocks + 1) * 8);
    if (!offs) return PUT_NOMEM;
    int r = rd(n, src + LZ4B_HEAD, offs, (size_t)(blocks + 1) * 8) ? PUT_OK : PUT_READ;
    for (uint64_t i = 0; r == PUT_OK && i < blocks; i++) {
        uint64_t at, len, raw;
        if (!lz4b_block(offs, i, blocks, size, stored, shift, &at, &len, &raw)) r = PUT_DAMAGED;
        else if (!rd(n, src + at, n->zin, (size_t)len)) r = PUT_READ;
        else if (!lz4b_unpack_block(n->zin, len, obuf + fill, raw)) r = PUT_DAMAGED;
        else {
            fill += raw;
            if (fill + (1u << shift) <= CHUNK && i + 1 < blocks) continue;
            fsha256_update(h, obuf, (size_t)fill);
            if (!put_group_at(g, dsts, out_at, obuf, (size_t)fill)) r = PUT_WRITE;
            out_at += fill;
            if (r == PUT_OK && !tick(pr, fill, "Copying the game data", copied + out_at, total)) r = PUT_STOPPED;
            fill = 0;
        }
    }
    free(offs);
    return r;
}

static bool write_image(Nup *n, const Build *b, uint8_t *wbuf, uint8_t *rbuf, Writer *w, Progress *pr, char *err,
                        size_t errn) {
    uint64_t data_end = DATA_START + b->data_size;
    memcpy(wbuf, b->header, DATA_START);
    uint64_t wat = 0, wlen = DATA_START, copied = 0;
    const uint8_t *e = NULL;
    for (uint32_t k = 0; k < b->nu; k++) {
        uint32_t i = b->order[k];
        e = file_at(n, b->file[i]);
        uint64_t size = rd64(e + 8), src = rd64(e + 16), stored = rd64(e + 24), dst = DATA_START + b->file_off[i];
        uint64_t gap = dst - (wat + wlen);
        uint8_t codec = e[0x40];
        bool packed = codec != CODEC_RAW;
        bool big = size > CHUNK / 2 || (packed && stored > CHUNK);
        if (codec == CODEC_ZSTD && !dctx_ready(n)) goto nomem;
        if (wlen + gap + (big ? 0 : size) > CHUNK) {
            if (!put(w, wat, wbuf, (size_t)wlen)) goto write_failed;
            wat += wlen;
            wlen = 0;
        }
        memset(wbuf + wlen, 0, (size_t)gap);
        wlen += gap;
        FastSha256 h;
        fsha256_init(&h);
        if (!big) {
            if (!rd(n, src, packed ? rbuf : wbuf + wlen, (size_t)(packed ? stored : size))) goto read_failed;
            if (codec == CODEC_LZ4B && !lz4b_unpack(rbuf, stored, wbuf + wlen, size)) goto unpack_failed;
            if (codec == CODEC_ZSTD) {
                size_t got = ZSTD_decompressDCtx(n->dctx, wbuf + wlen, (size_t)size, rbuf, (size_t)stored);
                if (ZSTD_isError(got) && unpack_error(got) == PUT_NOMEM) goto nomem;
                if (ZSTD_isError(got) || got != size) goto unpack_failed;
            }
            fsha256_update(&h, wbuf + wlen, (size_t)size);
            wlen += size;
        } else {
            if (wlen && !put(w, wat, wbuf, (size_t)wlen)) goto write_failed;
            for (uint64_t at = 0; !packed && at < size;) {
                size_t len = size - at < CHUNK ? (size_t)(size - at) : CHUNK;
                if (!rd(n, src + at, rbuf, len)) goto read_failed;
                fsha256_update(&h, rbuf, len);
                if (!put(w, dst + at, rbuf, len)) goto write_failed;
                at += len;
                if (!tick(pr, len, "Copying the game data", copied + at, b->data_size)) goto stopped;
            }
            WriterGroup group = {w, 1};
            uint64_t dsts[1] = {dst};
            switch (codec == CODEC_ZSTD   ? put_packed(n, e, &group, dsts, rbuf, &h, pr, copied, b->data_size)
                    : codec == CODEC_LZ4B ? put_lz4b(n, e, &group, dsts, rbuf, &h, pr, copied, b->data_size)
                                          : PUT_OK) {
            case PUT_OK: break;
            case PUT_READ: goto read_failed;
            case PUT_WRITE: goto write_failed;
            case PUT_NOMEM: goto nomem;
            case PUT_STOPPED: goto stopped;
            default: goto unpack_failed;
            }
            wat = dst + size;
            wlen = 0;
        }
        uint8_t digest[32];
        fsha256_final(&h, digest);
        if (memcmp(digest, e + 0x20, 32)) {
            damaged(n, e, "in the .nup fails its checksum: the dump is damaged. Dump or download it again", err, errn);
            return false;
        }
        copied += size;
        if (!big && !tick(pr, size, "Copying the game data", copied, b->data_size)) goto stopped;
    }
    if (wlen + (data_end - (wat + wlen)) > CHUNK) {
        if (!put(w, wat, wbuf, (size_t)wlen)) goto write_failed;
        wat += wlen;
        wlen = 0;
    }
    memset(wbuf + wlen, 0, (size_t)(data_end - (wat + wlen)));
    wlen = data_end - wat;
    if (wlen && !put(w, wat, wbuf, (size_t)wlen)) goto write_failed;
    if (!put(w, data_end, b->tail, b->tail_size)) goto write_failed;
    return true;
read_failed:
    return fail(err, errn, "The game data could not be read from the .nup; the file is cut short or damaged.");
write_failed:
    snprintf(err, errn, "Writing to the SD card failed (%s).", vfs_last_error());
    return false;
stopped:
    return fail(err, errn, "Stopped.");
nomem:
    return fail(err, errn, "Not enough memory to unpack the .nup's game data.");
unpack_failed:
    damaged(n, e, "in the .nup does not unpack: the dump is damaged. Dump or download it again", err, errn);
    return false;
}

bool nup_romfs_write(Nup *n, const NupTitle *t, NupWriteFn write, void *wuser, uint64_t to, uint8_t sha_out[32],
                     NupCopyFn progress, void *puser, char *err, size_t errn) {
    Build b;
    if (!build_plan(n, t, &b, err, errn)) return false;
    uint8_t *wbuf = malloc(CHUNK), *rbuf = malloc(CHUNK);
    FastSha256 whole;
    fsha256_init(&whole);
    Writer w = {write, wuser, to, 0, &whole, false};
    Progress pr = {.copy = progress, .puser = puser, .total = b.data_size};
    bool ok = wbuf && rbuf ? write_image(n, &b, wbuf, rbuf, &w, &pr, err, errn) : fail(err, errn, "Not enough memory.");
    if (ok && w.next != b.total) ok = fail(err, errn, "Internal error: the RomFS image came out at the wrong size.");
    if (ok) fsha256_final(&whole, sha_out);
    free(wbuf);
    free(rbuf);
    build_free(&b);
    return ok;
}

static int wb_sink(void *user, uint64_t off, const void *buf, size_t n) {
    return wb_write((Wb *)user, off, buf, n) ? 0 : -1;
}

typedef struct {
    const NupRomfsOutput *pub;
    Build b;
    Writer *w;
} MultiOut;

typedef struct {
    MultiOut *out;
    uint32_t index;
    const uint8_t *e;
} SourceRef;

static MultiOut *g_multi_outs;
static int cmp_source_ref(const void *a, const void *b) {
    const SourceRef *x = a, *y = b;
    uint64_t xo = rd64(x->e + 16), yo = rd64(y->e + 16), xs = rd64(x->e + 8), ys = rd64(y->e + 8);
    if (xo != yo) return xo < yo ? -1 : 1;
    if (xs != ys) return xs < ys ? -1 : 1;
    /* Deterministic tie-break by output order, then target offset: pointer order is
     * arbitrary and can make a sequential HOME sink jump backwards on shared blocks. */
    ptrdiff_t xout = x->out - g_multi_outs, yout = y->out - g_multi_outs;
    if (xout != yout) return xout < yout ? -1 : 1;
    uint64_t xf = x->out->b.file_off[x->index], yf = y->out->b.file_off[y->index];
    if (xf != yf) return xf < yf ? -1 : 1;
    return x < y ? -1 : x > y;
}

/* Alignment holes up to 4 KiB between consecutive physical blocks are synthesized as zeros
 * when emitting a strictly monotonic HOME RomFS stream. */
#define ORDERED_GAP 4096u

typedef struct {
    uint64_t at;
    const uint8_t *data;
    size_t n;
} OrderedDesc;

typedef struct {
    NupWriteFn write;
    void *user;
    uint64_t next, limit;
    OrderedDesc *desc;
    size_t count, pos;
    Writer *writers;
    uint64_t *ends;
    size_t nouts;
    bool dry_run;
    bool failed;
} OrderedSink;

static void ordered_desc_sort(OrderedDesc *d, size_t n) {
    for (size_t i = 1; i < n; i++) {
        OrderedDesc key = d[i];
        size_t j = i;
        while (j && d[j - 1].at > key.at) { d[j] = d[j - 1]; j--; }
        d[j] = key;
    }
}

/* Feed every byte emitted to the append-only sink into the matching output's
 * per-package SHA (the non-sequential path does this inside put()). */
static void ordered_feed_sha(OrderedSink *s, uint64_t off, const void *buf, size_t n) {
    if (!s->writers || !n) return;
    const uint8_t *p = buf;
    for (size_t i = 0; i < s->nouts; i++) {
        Writer *w = &s->writers[i];
        if (!w->sha) continue;
        uint64_t lo = w->to, hi = s->ends[i];
        if (off + n <= lo || off >= hi) continue;
        uint64_t a = off > lo ? off : lo;
        uint64_t b = off + n < hi ? off + n : hi;
        fsha256_update(w->sha, p + (a - off), (size_t)(b - a));
    }
}

static bool ordered_chunk(OrderedSink *s, uint64_t off, const void *buf, size_t n) {
    if (n && s->write(s->user, off, buf, n)) { s->failed = true; return false; }
    ordered_feed_sha(s, off, buf, n);
    return true;
}

static bool ordered_pad_to(OrderedSink *s, uint64_t off) {
    static const uint8_t zero[65536];
    while (s->next < off) {
        size_t gap = off - s->next < sizeof(zero) ? (size_t)(off - s->next) : sizeof(zero);
        if (!ordered_chunk(s, s->next, zero, gap)) return false;
        s->next += gap;
    }
    return true;
}

static bool ordered_accept(OrderedSink *s, uint64_t off, const void *buf, size_t n) {
    if (s->failed) return false;
    if (off < s->next) { s->failed = true; return false; }
    if (off - s->next > ORDERED_GAP) { s->failed = true; return false; }
    if (!ordered_pad_to(s, off)) return false;
    if (n && !ordered_chunk(s, off, buf, n)) return false;
    s->next = off + n;
    return true;
}

static bool ordered_emit(OrderedSink *s, uint64_t off, const void *buf, size_t n) {
    if (s->failed) return false;
    while (s->pos < s->count && s->desc[s->pos].at <= off) {
        OrderedDesc d = s->desc[s->pos++];
        if (!ordered_accept(s, d.at, d.data, d.n)) return false;
    }
    return ordered_accept(s, off, buf, n);
}

static int ordered_write(void *user, uint64_t off, const void *buf, size_t n) {
    return ordered_emit(user, off, buf, n) ? 0 : -1;
}

static bool ordered_flush(OrderedSink *s) {
    while (!s->failed && s->pos < s->count) {
        OrderedDesc d = s->desc[s->pos++];
        if (!ordered_accept(s, d.at, d.data, d.n)) return false;
    }
    return !s->failed && ordered_pad_to(s, s->limit);
}

typedef struct {
    uint64_t next, limit;
    int bad;
    uint64_t bad_off, bad_next;
} MonoCheck;

static int mono_check_write(void *user, uint64_t off, const void *buf, size_t n) {
    (void)buf;
    MonoCheck *m = user;
    if (off < m->next || off + n > m->limit) {
        if (!m->bad) { m->bad = 1; m->bad_off = off; m->bad_next = m->next; }
        return -1;
    }
    m->next = off + n;
    return 0;
}

static void ordered_sink_free(OrderedSink *os) {
    free(os);
}

static bool write_image_multi(Nup *n, MultiOut *outs, Writer *writers, size_t nouts, uint8_t *wbuf, uint8_t *rbuf,
                              Progress *pr, bool ordered, bool dry_run, NupWriteFn sink_write, void *sink_user,
                              const uint8_t *final_header,
                              const uint8_t *final_tail, uint64_t final_tail_at, size_t final_tail_size,
                              char *err, size_t errn) {
    OrderedSink *os = NULL;
    OrderedDesc *desc = NULL;
    uint64_t *ends = NULL;
    if (ordered) {
        desc = calloc(2 * nouts + 1, sizeof(*desc));
        os = calloc(1, sizeof(*os));
        ends = calloc(nouts, sizeof(*ends));
        if (!desc || !os || !ends) {
            free(desc); ordered_sink_free(os); free(ends);
            return fail(err, errn, "Not enough memory for the sequential RomFS plan.");
        }
        size_t nd = 0;
        for (size_t i = 0; i < nouts; i++) {
            /* The base header carries the final /addon/ table coordinates once add-ons
             * are merged; emit it lazily at offset 0 instead of the base-only header. */
            const uint8_t *hdr = (i == 0 && final_header) ? final_header : outs[i].b.header;
            size_t hdr_n = (i == 0 && final_header) ? 0x50 : DATA_START;
            desc[nd++] = (OrderedDesc){writers[i].to, hdr, hdr_n};
            desc[nd++] = (OrderedDesc){writers[i].to + DATA_START + outs[i].b.data_size,
                                       outs[i].b.tail, outs[i].b.tail_size};
            /* With a final /addon/ table block, output 0's finished image extends
             * to the end of that block, not just the base-only total. */
            ends[i] = (i == 0 && final_tail_size) ? final_tail_at + final_tail_size
                                                  : writers[i].to + outs[i].b.total;
            writers[i].next = DATA_START;
            writers[i].write = ordered_write;
            writers[i].user = os;
            writers[i].sha_by_sink = true;
        }
        if (final_tail_size)
            desc[nd++] = (OrderedDesc){final_tail_at, final_tail, final_tail_size};
        ordered_desc_sort(desc, nd);
        *os = (OrderedSink){sink_write, sink_user, 0, final_tail_at + final_tail_size,
                            desc, nd, 0, writers, ends, nouts, dry_run, false};
    }
    size_t ref_count = 0, ref_cap = 0;
    for (size_t i = 0; i < nouts; i++) ref_cap += outs[i].b.nu;
    SourceRef *refs = malloc(ref_cap * sizeof(*refs));
    if (!refs) {
        free(desc); ordered_sink_free(os); free(ends);
        return fail(err, errn, "Not enough memory for the combined RomFS plan.");
    }
    for (size_t i = 0; i < nouts; i++) {
        for (uint32_t k = 0; k < outs[i].b.nu; k++) {
            uint32_t index = outs[i].b.order[k];
            refs[ref_count++] = (SourceRef){&outs[i], index, file_at(n, outs[i].b.file[index])};
        }
    }
    g_multi_outs = outs;
    qsort(refs, ref_count, sizeof(*refs), cmp_source_ref);
    const uint8_t *bad = NULL;
    if (!ordered)
        for (size_t i = 0; i < nouts; i++)
            if (!put(&writers[i], 0, outs[i].b.header, DATA_START)) {
                free(refs); free(desc); ordered_sink_free(os); free(ends);
                snprintf(err, errn, "Writing the combined RomFS headers failed (%s).", vfs_last_error());
                return false;
            }
    uint64_t copied = 0;
    for (size_t first = 0; first < ref_count;) {
        size_t last = first + 1;
        const uint8_t *e = refs[first].e;
        uint64_t off = rd64(e + 16), size = rd64(e + 8), stored = rd64(e + 24);
        while (last < ref_count && rd64(refs[last].e + 16) == off && rd64(refs[last].e + 8) == size) last++;
        for (size_t i = first + 1; i < last; i++)
            if (memcmp(e + 0x20, refs[i].e + 0x20, 32)) {
                free(refs);
                return fail(err, errn, "The .nup's shared source entries have inconsistent hashes.");
            }
        uint64_t *dsts = malloc(nouts * sizeof(*dsts));
        if (!dsts) { free(refs); return fail(err, errn, "Not enough memory for the combined RomFS output plan."); }
        for (size_t i = 0; i < nouts; i++) dsts[i] = UINT64_MAX;
        for (size_t k = first; k < last; k++) {
            MultiOut *out = refs[k].out;
            size_t index = 0;
            for (size_t j = 0; j < nouts; j++) if (&outs[j] == out) { index = j; break; }
            dsts[index] = DATA_START + out->b.file_off[refs[k].index];
        }
        if (dry_run) {
            /* TOC-only monotonicity check: emit the exact write offsets in CHUNK-sized blocks
             * so the dry-run order matches the real payload emitters. */
            static const uint8_t zero[CHUNK];
            WriterGroup group = {writers, nouts};
            for (uint64_t at = 0; at < size;) {
                size_t len = size - at < CHUNK ? (size_t)(size - at) : CHUNK;
                if (!put_group_at(&group, dsts, at, zero, len)) { free(dsts); bad = e; goto write_failed_multi; }
                at += len;
            }
            copied += stored;
            free(dsts);
            first = last;
            continue;
        }
        if (!size) { /* zero-length files emit no bytes and must not advance a sequential sink */
            free(dsts);
            first = last;
            continue;
        }
        uint8_t codec = e[0x40];
        bool packed = codec != CODEC_RAW, big = size > CHUNK / 2 || (packed && stored > CHUNK);
        if (codec == CODEC_ZSTD && !dctx_ready(n)) { free(dsts); bad = e; goto nomem_multi; }
        FastSha256 h;
        fsha256_init(&h);
        if (!big) {
            if (!rd(n, off, packed ? rbuf : wbuf, (size_t)(packed ? stored : size))) {
                free(dsts); bad = e; goto read_failed_multi;
            }
            if (codec == CODEC_LZ4B && !lz4b_unpack(rbuf, stored, wbuf, size)) {
                free(dsts); bad = e; goto unpack_failed_multi;
            }
            if (codec == CODEC_ZSTD) {
                size_t got = ZSTD_decompressDCtx(n->dctx, wbuf, (size_t)size, rbuf, (size_t)stored);
                if (ZSTD_isError(got) && unpack_error(got) == PUT_NOMEM) { free(dsts); bad = e; goto nomem_multi; }
                if (ZSTD_isError(got) || got != size) { free(dsts); bad = e; goto unpack_failed_multi; }
            }
            fsha256_update(&h, wbuf, (size_t)size);
            WriterGroup group = {writers, nouts};
            if (!put_group_at(&group, dsts, 0, wbuf, (size_t)size)) { free(dsts); bad = e; goto write_failed_multi; }
        } else {
            WriterGroup group = {writers, nouts};
            for (uint64_t at = 0; !packed && at < size;) {
                size_t len = size - at < CHUNK ? (size_t)(size - at) : CHUNK;
                if (!rd(n, off + at, rbuf, len)) { free(dsts); bad = e; goto read_failed_multi; }
                fsha256_update(&h, rbuf, len);
                if (!put_group_at(&group, dsts, at, rbuf, len)) { free(dsts); bad = e; goto write_failed_multi; }
                at += len;
                if (!tick(pr, len, "Copying the game data", copied + at, pr->total)) { free(dsts); bad = e; goto stopped_multi; }
            }
            int r = codec == CODEC_ZSTD ? put_packed(n, e, &group, dsts, rbuf, &h, pr, copied, pr->total)
                                        : codec == CODEC_LZ4B ? put_lz4b(n, e, &group, dsts, rbuf, &h, pr, copied, pr->total)
                                                              : PUT_OK;
            if (r == PUT_READ) { free(dsts); bad = e; goto read_failed_multi; }
            if (r == PUT_WRITE) { free(dsts); bad = e; goto write_failed_multi; }
            if (r == PUT_DAMAGED) { free(dsts); bad = e; goto unpack_failed_multi; }
            if (r == PUT_NOMEM) { free(dsts); bad = e; goto nomem_multi; }
            if (r == PUT_STOPPED) { free(dsts); bad = e; goto stopped_multi; }
        }
        uint8_t digest[32];
        fsha256_final(&h, digest);
        if (memcmp(digest, e + 0x20, 32)) {
            damaged(n, e, "in the .nup fails its checksum: the dump is damaged. Dump or download it again", err, errn);
            free(dsts); free(refs); free(desc); ordered_sink_free(os); free(ends); return false;
        }
        copied += stored;
        free(dsts);
        first = last;
    }
    if (ordered) {
        if (!ordered_flush(os)) {
            snprintf(err, errn, "The sequential RomFS output was not monotonic: the NUP's physical order does not "
                     "match HOME's append-only layout.");
            free(refs); free(desc); ordered_sink_free(os); free(ends);
            return false;
        }
        free(refs); free(desc); ordered_sink_free(os); free(ends);
        return true;
    }
    static const uint8_t zero[4096];
    for (size_t i = 0; i < nouts; i++) {
        uint64_t data_end = DATA_START + outs[i].b.data_size;
        if (writers[i].next > data_end) {
            snprintf(err, errn, "The combined RomFS output overran its data area (output %zu: next=%llu end=%llu).", i,
                     (unsigned long long)writers[i].next, (unsigned long long)data_end);
            free(refs);
            return false;
        }
        while (writers[i].next < data_end) {
            size_t gap = data_end - writers[i].next < sizeof(zero) ? (size_t)(data_end - writers[i].next) : sizeof(zero);
            if (!put(&writers[i], writers[i].next, zero, gap)) {
                snprintf(err, errn, "Writing the combined RomFS data padding failed (%s).", vfs_last_error());
                free(refs);
                return false;
            }
        }
        if (!put(&writers[i], data_end, outs[i].b.tail, outs[i].b.tail_size) ||
            writers[i].next != outs[i].b.total) {
            snprintf(err, errn, "The combined RomFS output has the wrong size (output %zu: next=%llu total=%llu).", i,
                     (unsigned long long)writers[i].next, (unsigned long long)outs[i].b.total);
            free(refs);
            return false;
        }
    }
    free(refs);
    return true;

nomem_multi:
    free(refs); free(desc); ordered_sink_free(os); free(ends);
    return fail(err, errn, "Not enough memory.");
read_failed_multi:
    damaged(n, bad, "could not be read from the .nup", err, errn);
    free(refs); free(desc); ordered_sink_free(os); free(ends);
    return false;
unpack_failed_multi:
    damaged(n, bad, "could not be decompressed: the dump is damaged. Dump or download it again", err, errn);
    free(refs); free(desc); ordered_sink_free(os); free(ends);
    return false;
write_failed_multi:
    if (ordered && dry_run)
        snprintf(err, errn, "HOME needs the RomFS data in physical order; the NUP's layout is not monotonic.");
    else
        snprintf(err, errn, "Writing the combined RomFS output failed (%s).", vfs_last_error());
    free(refs); free(desc); ordered_sink_free(os); free(ends);
    return false;
stopped_multi:
    snprintf(err, errn, "Stopped.");
    free(refs); free(desc); ordered_sink_free(os); free(ends);
    return false;
}

static bool nup_romfs_multi_impl(Nup *n, const NupRomfsOutput *outputs, size_t output_count,
                                 bool ordered, bool dry_run, NupWriteFn sink_write, void *sink_user,
                                 const uint8_t *final_header,
                                 const uint8_t *final_tail, uint64_t final_tail_at, size_t final_tail_size,
                                 NupCopyFn copy, void *user, char *err, size_t errn) {
    if (!n || !outputs || !output_count) return fail(err, errn, "No RomFS outputs were supplied.");
    MultiOut *outs = calloc(output_count, sizeof(*outs));
    Writer *writers = calloc(output_count, sizeof(*writers));
    if (!outs || !writers) {
        free(outs); free(writers);
        return fail(err, errn, "Not enough memory for the combined RomFS plan.");
    }
    bool ok = false;
    FastSha256 *shas = calloc(output_count, sizeof(*shas));
    if (!shas) {
        free(outs); free(writers);
        return fail(err, errn, "Not enough memory for the combined RomFS checksums.");
    }
    for (size_t i = 0; i < output_count; i++) {
        outs[i].pub = &outputs[i];
        outs[i].w = &writers[i];
        if (!dry_run && outputs[i].sha256) fsha256_init(&shas[i]);
        writers[i] = (Writer){outputs[i].write, outputs[i].user, outputs[i].to, ordered ? DATA_START : 0,
                              !dry_run && outputs[i].sha256 ? &shas[i] : NULL, false};
        if (!build_plan(n, outputs[i].title, &outs[i].b, err, errn)) goto done;
    }
    uint8_t *wbuf = dry_run ? NULL : malloc(CHUNK), *rbuf = dry_run ? NULL : malloc(CHUNK);
    if (!dry_run && (!wbuf || !rbuf)) {
        free(wbuf); free(rbuf);
        snprintf(err, errn, "Not enough memory.");
        goto done;
    }
    uint64_t total = 0;
    for (size_t i = 0; i < output_count; i++) total += outs[i].b.data_size;
    Progress pr = {.copy = copy, .puser = user, .total = total};
    ok = write_image_multi(n, outs, writers, output_count, wbuf, rbuf, &pr, ordered, dry_run,
                           sink_write, sink_user, final_header, final_tail, final_tail_at, final_tail_size,
                           err, errn);
    if (ok)
        for (size_t i = 0; i < output_count; i++)
            if (!dry_run && outputs[i].sha256) fsha256_final(&shas[i], outputs[i].sha256);
    free(wbuf); free(rbuf);
done:
    for (size_t i = 0; i < output_count; i++) build_free(&outs[i].b);
    free(shas);
    free(outs);
    free(writers);
    return ok;
}

bool nup_romfs_write_multi(Nup *n, const NupRomfsOutput *outputs, size_t output_count, NupCopyFn copy, void *user,
                           char *err, size_t errn) {
    return nup_romfs_multi_impl(n, outputs, output_count, false, false, NULL, NULL, NULL, NULL, 0, 0,
                                copy, user, err, errn);
}

bool nup_romfs_write_multi_seq(Nup *n, const NupRomfsOutput *outputs, size_t output_count,
                               NupWriteFn sink_write, void *sink_user,
                               const uint8_t *final_header,
                               const uint8_t *final_tail, uint64_t final_tail_at, size_t final_tail_size,
                               NupCopyFn copy, void *user, char *err, size_t errn) {
    return nup_romfs_multi_impl(n, outputs, output_count, true, false, sink_write, sink_user,
                                final_header, final_tail, final_tail_at, final_tail_size,
                                copy, user, err, errn);
}

bool nup_romfs_multi_monotonic(Nup *n, const NupRomfsOutput *outputs, size_t output_count,
                               const uint8_t *final_header,
                               const uint8_t *final_tail, uint64_t final_tail_at, size_t final_tail_size,
                               char *err, size_t errn) {
    MonoCheck m = {.limit = final_tail_at + final_tail_size};
    bool ok = nup_romfs_multi_impl(n, outputs, output_count, true, true, mono_check_write, &m,
                                   final_header, final_tail, final_tail_at, final_tail_size,
                                   NULL, NULL, err, errn);
    if (!ok && m.bad)
        snprintf(err, errn, "HOME needs the RomFS data in physical order, but offset %llu would follow %llu.",
                 (unsigned long long)m.bad_off, (unsigned long long)m.bad_next);
    return ok && m.next == m.limit;
}

typedef struct {
    Wb *wb;
    NupWriteFn extra;
    void *extra_user;
    bool extra_failed;
} RomfsFanout;

static int romfs_fanout_sink(void *user, uint64_t off, const void *buf, size_t n) {
    RomfsFanout *f = user;
    if (!wb_write(f->wb, off, buf, n)) return -1;
    if (f->extra && f->extra(f->extra_user, off, buf, n)) {
        f->extra_failed = true;
        return -1;
    }
    return 0;
}

static bool nup_romfs_impl(Nup *n, const NupTitle *t, const char *path, NupWriteFn extra, void *extra_user,
                           ProgressFn cb, RomfsResult *out, char *err, size_t errn) {
    memset(out, 0, sizeof(*out));
    Build b;
    if (!build_plan(n, t, &b, err, errn)) return false;
    VfsFile *f = NULL;
    Wb *wb = NULL;
    uint8_t *wbuf = malloc(CHUNK), *rbuf = malloc(CHUNK);
    bool ok = false, created = false;
    Progress pr = {.cb = cb, .total = b.data_size};
    if (!wbuf || !rbuf) {
        fail(err, errn, "Not enough memory.");
        goto done;
    }
    out->size = b.total;
    out->patched = t->update;
    vfs_delete(VFS_SD, path);
    if (vfs_create(VFS_SD, path, (int64_t)b.total) != 0) {
        snprintf(err, errn, "SeedSwap could not create a %.2f GB file on the SD card (%s).", (double)b.total / 1e9,
                 vfs_last_error());
        goto done;
    }
    created = true;
    if (!(f = vfs_open(VFS_SD, path, true))) {
        snprintf(err, errn, "SeedSwap could not open %s for writing (%s).", path, vfs_last_error());
        goto done;
    }
    if (!(wb = wb_start(wb_vfs_write, f, vfs_last_error, CHUNK))) {
        fail(err, errn, "Not enough memory.");
        goto done;
    }
    wb_sample(wb, WB_SPOT_EVERY, WB_SPOT_LEN);
    out->threaded = wb_threaded(wb);

    FastSha256 whole;
    fsha256_init(&whole);
    RomfsFanout fanout = {wb, extra, extra_user, false};
    Writer w = {extra ? romfs_fanout_sink : wb_sink, extra ? (void *)&fanout : (void *)wb, 0, 0, &whole, false};
    uint64_t t0 = plat_ms();
    if (!write_image(n, &b, wbuf, rbuf, &w, &pr, err, errn)) {
        if (fanout.extra_failed) snprintf(err, errn, "Writing the parallel HOME copy failed.");
        else if (wb_failed(wb)) snprintf(err, errn, "Writing to the SD card failed (%s).", wb_error(wb));
        goto done;
    }
    if (w.next != b.total) {
        fail(err, errn, "Internal error: the RomFS image came out at the wrong size.");
        goto done;
    }
    if (!wb_finish(wb) || vfs_flush(f) != 0) goto write_failed;
    vfs_close(f);
    f = NULL;
    fsha256_final(&whole, out->sha256);
    out->sha_known = true;
    out->ms = plat_ms() - t0;
    out->wait_ms = wb_wait_ms(wb);

    f = vfs_open(VFS_SD, path, false);
    if (!f || vfs_size(f) != (int64_t)b.total) {
        fail(err, errn, "The game data file on the SD card does not have the size it was written with.");
        goto done;
    }
    uint64_t bad = 0;
    int c = wb_check(wb, wb_vfs_read, f, &bad);
    if (c < 0) {
        snprintf(err, errn, "Reading the game data back from the SD card failed (%s).", vfs_last_error());
        goto done;
    }
    if (c > 0) {
        snprintf(err, errn, "The game data read back from the SD card differs from what was written (near %.2f GB): the "
                 "SD card may be damaged.", (double)bad / 1e9);
        goto done;
    }
    out->card_checked = (uint64_t)wb_samples(wb) * WB_SPOT_LEN;
    out->levels = 0;
    out->from_patch = t->update ? b.data_size : 0;
    out->from_base = t->update ? 0 : b.data_size;
    ok = true;
    goto done;
write_failed:
    snprintf(err, errn, "Writing to the SD card failed (%s).", wb_failed(wb) ? wb_error(wb) : vfs_last_error());
done:
    wb_free(wb);
    if (f) vfs_close(f);
    if (!ok && created) vfs_delete(VFS_SD, path);
    free(wbuf);
    free(rbuf);
    build_free(&b);
    return ok;
}

bool nup_romfs(Nup *n, const NupTitle *t, const char *path, ProgressFn cb, RomfsResult *out, char *err, size_t errn) {
    return nup_romfs_impl(n, t, path, NULL, NULL, cb, out, err, errn);
}

bool nup_romfs_extra(Nup *n, const NupTitle *t, const char *path, NupWriteFn extra, void *extra_user, ProgressFn cb,
                     RomfsResult *out, char *err, size_t errn) {
    return nup_romfs_impl(n, t, path, extra, extra_user, cb, out, err, errn);
}
