// SPDX-License-Identifier: GPL-2.0-only
#include "nsdpkg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "crypto.h"
#include "nupkg.h"
#include "stage.h"
#include "vendor/nsd/nsd.h"

#define HEADER 0xc00u
#define CHUNK (4u << 20)
#define SDK_VERSION 0x000c1100u
#define CNMT_RECORD 0x38u
#define CNMT_MAX (16u << 20)
#define SECTIONS 4
#define TABLES (NUPKG_IVFC_LEVELS - 1)

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> 8 * i); }
static uint64_t align_up(uint64_t v, uint64_t to) { return (v + to - 1) / to * to; }

typedef struct {
    NsdSource image;
    uint8_t sha256[32];
    bool has_sha;
    bool romfs;
    uint64_t at, size;

    uint8_t *head;
    size_t head_size;

    NupkgTree tree;
    uint8_t *table[TABLES];
    uint64_t hashed;
    FastSha256 block, whole;
    bool complete;

    uint8_t fs[0x200];
} Section;

typedef struct {
    Section s[SECTIONS];
    uint8_t type;
    uint64_t id, offset, size;
    uint8_t *memory;
    bool ready;
    int later;
    uint8_t header[HEADER];
} Content;

struct NsdPkg {
    PkgReadFn read;
    void *user;
    Nsd nsd;
    Content *list;
    int count, cap;
    uint64_t end;
};

bool nsd_is_name(const char *path) {
    size_t n = strlen(path);
    return n >= 4 && !strcasecmp(path + n - 4, ".nsd");
}

static bool say(char *err, size_t errn, const char *text) {
    snprintf(err, errn, "%s", text);
    return false;
}

static void table_free(Section *s) {
    for (int i = 0; i < TABLES; i++) {
        free(s->table[i]);
        s->table[i] = NULL;
    }
    s->complete = false;
}

static uint64_t padded(uint64_t size) { return align_up(size, NUPKG_IVFC_BLOCK); }

static bool tree_begin(Section *s) {
    table_free(s);
    for (int i = 0; i < TABLES; i++)
        if (!(s->table[i] = calloc(1, (size_t)padded(s->tree.size[i])))) {
            table_free(s);
            return false;
        }
    s->hashed = 0;
    fsha256_init(&s->block);
    fsha256_init(&s->whole);
    return true;
}

static void tree_feed(Section *s, const uint8_t *data, size_t size) {
    fsha256_update(&s->whole, data, size);
    while (size) {
        size_t in = (size_t)(s->hashed % NUPKG_IVFC_BLOCK), n = NUPKG_IVFC_BLOCK - in < size ? NUPKG_IVFC_BLOCK - in : size;
        fsha256_update(&s->block, data, n);
        if (in + n == NUPKG_IVFC_BLOCK) {
            fsha256_final(&s->block, s->table[TABLES - 1] + s->hashed / NUPKG_IVFC_BLOCK * 32);
            fsha256_init(&s->block);
        }
        s->hashed += n;
        data += n;
        size -= n;
    }
}

static bool tree_end(Section *s, const char *name, char *err, size_t errn) {
    uint8_t digest[32];
    static const uint8_t zero[NUPKG_IVFC_BLOCK];
    size_t in = (size_t)(s->hashed % NUPKG_IVFC_BLOCK);
    if (s->hashed != s->image.size) return say(err, errn, "The game data was not read in full.");
    fsha256_final(&s->whole, digest);
    if (s->has_sha && memcmp(digest, s->sha256, 32)) {
        snprintf(err, errn, "%s does not have the checksum its .nsd gives: the dump is damaged. Dump or copy it again.", name);
        return false;
    }
    if (in) {
        fsha256_update(&s->block, zero, NUPKG_IVFC_BLOCK - in);
        fsha256_final(&s->block, s->table[TABLES - 1] + s->hashed / NUPKG_IVFC_BLOCK * 32);
    }
    for (int i = TABLES - 1; i > 0; i--)
        for (uint64_t at = 0; at < s->tree.size[i]; at += NUPKG_IVFC_BLOCK)
            fsha256(s->table[i] + at, NUPKG_IVFC_BLOCK, s->table[i - 1] + at / NUPKG_IVFC_BLOCK * 32);
    fsha256(s->table[0], NUPKG_IVFC_BLOCK, digest);
    nupkg_tree_fs(&s->tree, digest, s->fs);
    return s->complete = true;
}

static bool tree_now(Section *s, const char *name, char *err, size_t errn) {
    uint8_t *buf = malloc(CHUNK);
    bool ok = buf && tree_begin(s);
    if (!ok) say(err, errn, "Not enough memory.");
    for (uint64_t at = 0; ok && at < s->image.size;) {
        size_t n = s->image.size - at < CHUNK ? (size_t)(s->image.size - at) : CHUNK;
        ok = nsdRead(&s->image, at, buf, n) == NSD_OK || say(err, errn, "The dump could not be read.");
        if (ok) tree_feed(s, buf, n);
        at += n;
    }
    free(buf);
    return ok && tree_end(s, name, err, errn);
}

static bool head_now(Section *s, const char *name, char *err, size_t errn) {
    uint8_t digest[32], *image = malloc((size_t)s->image.size);
    uint64_t section;
    bool ok = image || say(err, errn, "Not enough memory.");
    ok = ok && (nsdRead(&s->image, 0, image, (size_t)s->image.size) == NSD_OK || say(err, errn, "The dump could not be read."));
    if (ok && s->has_sha) {
        fsha256(image, (size_t)s->image.size, digest);
        if (memcmp(digest, s->sha256, 32)) {
            snprintf(err, errn, "%s does not have the checksum its .nsd gives: the dump is damaged. Dump or copy it again.", name);
            ok = false;
        }
    }
    free(s->head);
    s->head = NULL;
    ok = ok && (nupkg_pfs_head(image, (size_t)s->image.size, s->fs, &s->head, &s->head_size, &section) ||
                say(err, errn, "Not enough memory."));
    free(image);
    return ok;
}

static void header_section(uint8_t h[HEADER], int i, const Section *s) {
    wr32(h + 0x240 + 16 * i, (uint32_t)(s->at / 0x200));
    wr32(h + 0x244 + 16 * i, (uint32_t)((s->at + s->size) / 0x200));
    memcpy(h + 0x400 + 0x200 * i, s->fs, 0x200);
    fsha256(s->fs, 0x200, h + 0x280 + 0x20 * i);
}

bool nsdpkg_prepare(NsdPkg *d, int entry, char *err, size_t errn) {
    Content *c = &d->list[entry];
    if (c->ready) return true;
    char name[40];
    snprintf(name, sizeof(name), "A file of %016llx", (unsigned long long)c->id);
    for (int i = 0; i < SECTIONS; i++) {
        Section *s = &c->s[i];
        static const uint8_t none[32];
        if (!s->size) continue;
        if (!s->romfs) {
            if (!head_now(s, name, err, errn)) return false;
        } else if (i == c->later) nupkg_tree_fs(&s->tree, none, s->fs);
        else if (!tree_now(s, name, err, errn)) return false;
        header_section(c->header, i, s);
    }
    memcpy(c->header + 0x200, "NCA3", 4);
    c->header[0x205] = c->type;
    c->header[0x206] = 1;
    wr64(c->header + 0x208, c->size);
    wr64(c->header + 0x210, c->id);
    wr32(c->header + 0x21c, SDK_VERSION);
    return c->ready = true;
}

static bool content_layout(Content *c) {
    uint64_t at = HEADER;
    c->later = -1;
    for (int i = 0; i < SECTIONS; i++) {
        Section *s = &c->s[i];
        if (!s->image.size) continue;
        if (s->romfs) {
            nupkg_tree(s->image.size, &s->tree);
            s->size = s->tree.total;
            if (c->type != NCA_CONTROL && c->later < 0) c->later = i;
        } else if (!nupkg_pfs_section_size((size_t)s->image.size, &s->size)) {
            return false;
        }
        s->at = at;
        at += s->size;
    }
    c->size = at;
    return at > HEADER && at / 0x200 <= UINT32_MAX;
}

static size_t part(uint64_t at, uint64_t start, uint64_t size, size_t n) {
    if (at < start || at >= start + size) return 0;
    return start + size - at < n ? (size_t)(start + size - at) : n;
}

static size_t section_part(const Section *s, uint64_t at, uint8_t *out, size_t n) {
    size_t k;
    const uint64_t data = s->romfs ? s->tree.off[TABLES] : s->head_size;
    if ((k = part(at, data, s->image.size, n))) return nsdRead(&s->image, at - data, out, k) ? 0 : k;
    if (!s->romfs && (k = part(at, 0, s->head_size, n))) {
        memcpy(out, s->head + at, k);
        return k;
    }
    for (int i = 0; s->romfs && i < TABLES; i++)
        if ((k = part(at, s->tree.off[i], padded(s->tree.size[i]), n))) {
            if (s->complete) memcpy(out, s->table[i] + (at - s->tree.off[i]), k);
            else memset(out, 0, k);
            return k;
        }
    k = at < data ? part(at, 0, data, n) : part(at, 0, s->size, n);
    memset(out, 0, k);
    return k;
}

static int presented_read(void *user, uint64_t off, void *buf, size_t n) {
    NsdPkg *d = user;
    uint8_t *out = buf;
    int i = 0;
    while (i < d->count && off >= d->list[i].offset + d->list[i].size) i++;
    if (i == d->count || off < d->list[i].offset || n > d->list[i].offset + d->list[i].size - off) return -1;
    Content *c = &d->list[i];
    char err[200];
    if (!nsdpkg_prepare(d, i, err, sizeof(err))) return -1;
    for (uint64_t at = off - c->offset; n;) {
        size_t k = part(at, 0, HEADER, n);
        if (k) memcpy(out, c->header + at, k);
        for (int s = 0; !k && s < SECTIONS; s++) {
            size_t in = part(at, c->s[s].at, c->s[s].size, n);
            if (in && !(k = section_part(&c->s[s], at - c->s[s].at, out, in))) return -1;
        }
        if (!k) return -1;
        out += k;
        at += k;
        n -= k;
    }
    return 0;
}

static Content *content_of(const Nca *n) { return &n->pkg->nsd->list[n->e - n->pkg->entries]; }

bool nsdpkg_hash_begin(Nca *n) {
    if (!n->pkg->nsd) return false;
    Content *c = content_of(n);
    return c->later >= 0 && !c->s[c->later].complete;
}

bool nsdpkg_hash_feed(Nca *n, uint64_t off, const void *data, size_t size) {
    Content *c = content_of(n);
    Section *s = &c->s[c->later];
    const uint64_t from = s->at + s->tree.off[TABLES], to = from + s->image.size;
    if (!s->table[0] && !tree_begin(s)) return false;
    const uint64_t a = off > from ? off : from, b = off + size < to ? off + size : to;
    if (a >= b) return true;
    if (a - from != s->hashed) return false;
    tree_feed(s, (const uint8_t *)data + (a - off), (size_t)(b - a));
    return true;
}

bool nsdpkg_hash_end(Nca *n, uint8_t h[0xc00], char *err, size_t errn) {
    Content *c = content_of(n);
    Section *s = &c->s[c->later];
    if (!s->table[0]) return say(err, errn, "The game data was not read in full.");
    if (!tree_end(s, n->e->name, err, errn)) return false;
    header_section(c->header, c->later, s);
    header_section(h, c->later, s);
    return true;
}

bool nsdpkg_hash_piece(const Nca *n, int i, uint64_t *off, const void **data, size_t *size) {
    const Content *c = content_of(n);
    const Section *s = &c->s[c->later];
    if (i >= TABLES) return false;
    *off = s->at + s->tree.off[i];
    *data = s->table[i];
    *size = (size_t)padded(s->tree.size[i]);
    return true;
}

void nsdpkg_release(Nca *n) {
    Content *c = content_of(n);
    if (c->later >= 0) table_free(&c->s[c->later]);
}

bool nsdpkg_hash_all(Nca *n, ProgressFn cb, char *err, size_t errn) {
    if (!nsdpkg_hash_begin(n)) return true;
    Content *c = content_of(n);
    Section *s = &c->s[c->later];
    const uint64_t from = s->at + s->tree.off[TABLES];
    uint8_t *buf = malloc(CHUNK);
    bool ok = buf || say(err, errn, "Not enough memory.");
    for (uint64_t at = 0; ok && at < s->image.size;) {
        size_t k = s->image.size - at < CHUNK ? (size_t)(s->image.size - at) : CHUNK;
        if (!nca_read_raw(n, from + at, buf, k)) ok = say(err, errn, "The game data could not be read; the dump is cut short or damaged.");
        else if (!nsdpkg_hash_feed(n, from + at, buf, k)) ok = say(err, errn, "Not enough memory.");
        at += k;
        if (ok && cb && !cb((float)((double)at / (double)s->image.size), "Checking the game data")) ok = say(err, errn, "Stopped.");
    }
    free(buf);
    return ok && nsdpkg_hash_end(n, n->header, err, errn);
}

static const Section *only_romfs(const Pkg *p, int entry) {
    const Section *found = NULL;
    if (!p->nsd || entry < 0 || entry >= p->nsd->count) return NULL;
    for (int i = 0; i < SECTIONS; i++) {
        const Section *s = &p->nsd->list[entry].s[i];
        if (!s->image.size) continue;
        if (found || !s->romfs) return NULL;
        found = s;
    }
    return found;
}

uint64_t nsdpkg_romfs_size(const Pkg *p, int entry) {
    const Section *s = only_romfs(p, entry);
    return s ? s->image.size : 0;
}

bool nsdpkg_romfs_copy(const Pkg *p, int entry, NsdWriteFn write, void *wuser, uint64_t to, uint8_t sha[32],
                       NsdCopyFn progress, void *puser, char *err, size_t errn) {
    const Section *s = only_romfs(p, entry);
    if (!s) return say(err, errn, "The .nsd holds no game data there.");
    const uint64_t total = s->image.size;
    uint8_t *buf = malloc(CHUNK);
    FastSha256 c;
    fsha256_init(&c);
    bool ok = buf || say(err, errn, "Not enough memory.");
    for (uint64_t at = 0; ok && at < total;) {
        size_t n = total - at < CHUNK ? (size_t)(total - at) : CHUNK;
        if (nsdRead(&s->image, at, buf, n)) ok = say(err, errn, "The .nsd could not be read; it is cut short or damaged.");
        else if (write(wuser, to + at, buf, n)) ok = say(err, errn, "The DLC could not be written to the SD card.");
        if (ok) fsha256_update(&c, buf, n);
        at += n;
        if (ok && progress && !progress(puser, at, total)) ok = say(err, errn, "Stopped.");
    }
    fsha256_final(&c, sha);
    free(buf);
    if (ok && s->has_sha && memcmp(sha, s->sha256, 32))
        ok = say(err, errn, "The DLC does not have the checksum its .nsd gives: the dump is damaged. Dump or copy it again.");
    return ok;
}

typedef struct {
    const NsdContent *own, *base;
    int content;
    uint8_t type;
    uint8_t id_offset;
} Pick;

static const NsdContent *find_content(const NsdRecord *r, uint8_t type, uint8_t id_offset) {
    for (uint32_t i = 0; r && i < r->count; i++)
        if (r->contents[i].type == type && r->contents[i].id_offset == id_offset) return &r->contents[i];
    return NULL;
}

static const NsdRecord *update_of(const NsdRecord *list, uint32_t count, uint64_t id, uint8_t type) {
    const NsdRecord *best = NULL;
    for (uint32_t i = 0; i < count; i++) {
        const NsdRecord *r = &list[i];
        if (r->type != type || (id && r->base_id != id)) continue;
        if (!best || r->platform > best->platform || (r->platform == best->platform && r->version > best->version)) best = r;
    }
    return best;
}

static const NsdRecord *application(const NsdRecord *list, uint32_t count) {
    for (uint32_t i = 0; i < count; i++)
        if (list[i].type == NsdMeta_Application) return &list[i];
    return NULL;
}

static bool program_id_of(const NsdSource *exefs, uint64_t *id) {
    NsdPfs0 pfs0;
    uint8_t at[4], b[8];
    bool ok = false;
    if (nsdPfs0Open(exefs, &pfs0)) return false;
    for (uint32_t i = 0; i < pfs0.count; i++) {
        const NsdFile *f = &pfs0.files[i];
        if (strcmp(f->name, "main.npdm") || f->size < 0x80) continue;
        ok = !nsdRead(exefs, f->offset + 0x70, at, 4) && rd32(at) + 0x18ull <= f->size &&
             !nsdRead(exefs, f->offset + rd32(at) + 0x10, b, 8);
        if (ok) *id = rd64(b);
    }
    nsdPfs0Free(&pfs0);
    return ok;
}

static Content *content_add(NsdPkg *d, Pkg *p, const char *name, uint8_t type, uint64_t id) {
    if (!grow(&d->list, &d->cap, d->count + 1, sizeof(Content))) return NULL;
    PkgEntry *e = pkg_entry_add(p, name);
    if (!e) return NULL;
    Content *c = &d->list[d->count++];
    memset(c, 0, sizeof(*c));
    c->type = type;
    c->id = id;
    e->nca = e->plain = true;
    e->content_type = type;
    e->program_id = id;
    return c;
}

static bool content_done(NsdPkg *d, Pkg *p, Content *c, char *err, size_t errn) {
    if (!content_layout(c)) return say(err, errn, "A file in the .nsd has a size SeedSwap can't handle.");
    c->offset = d->end;
    d->end += c->size;
    p->entries[c - d->list].offset = c->offset;
    p->entries[c - d->list].size = c->size;
    return true;
}

static void sections_take(Content *c, const NsdEntry *e) {
    for (uint32_t i = 0; e && i < e->ncd.section_count; i++) {
        const NcdSection *from = &e->ncd.sections[i];
        if (from->index >= SECTIONS || c->s[from->index].image.size) continue;
        Section *s = &c->s[from->index];
        s->image = from->image;
        s->romfs = from->kind != NsdKind_Pfs0;
        memcpy(s->sha256, from->sha256, 32);
        s->has_sha = true;
    }
}

static uint8_t nca_type(uint8_t content) {
    switch (content) {
    case NsdContent_Program: return NCA_PROGRAM;
    case NsdContent_Control: return NCA_CONTROL;
    case NsdContent_HtmlDocument:
    case NsdContent_LegalInformation: return NCA_MANUAL;
    case NsdContent_Data: return NCA_PUBLIC_DATA;
    default: return NCA_DATA;
    }
}

static uint8_t *record_read(const Nsd *nsd, const NsdRecord *r, size_t *size) {
    const NsdEntry *e = nsdFind(nsd, &r->meta);
    NsdPfs0 pfs0;
    uint8_t *out = NULL;
    if (!e || nsdPfs0Open(&e->ncd.sections[0].image, &pfs0)) return NULL;
    for (uint32_t i = 0; i < pfs0.count && !out; i++) {
        const NsdFile *f = &pfs0.files[i];
        size_t n = strlen(f->name);
        if (n < 5 || strcmp(f->name + n - 5, ".cnmt") || f->size < 0x20 || f->size > CNMT_MAX) continue;
        if (!(out = malloc((size_t)f->size))) break;
        *size = (size_t)f->size;
        if (nsdRead(&e->ncd.sections[0].image, f->offset, out, *size)) {
            free(out);
            out = NULL;
            break;
        }
    }
    nsdPfs0Free(&pfs0);
    return out;
}

static int memory_read(void *ctx, uint64_t offset, void *out, size_t n) {
    memcpy(out, (const uint8_t *)ctx + offset, n);
    return 0;
}

static bool record_add(NsdPkg *d, Pkg *p, const NsdRecord *base, const NsdRecord *update, char *err, size_t errn) {
    const NsdRecord *own = update ? update : base;
    const uint64_t title = base ? base->id : update->base_id;
    const uint8_t type = own->type == NsdMeta_AddOnContent || own->type == NsdMeta_DataPatch ? META_AOC : META_APPLICATION;
    const int room = (int)own->count + (base ? (int)base->count : 0);
    Pick *pick = calloc((size_t)room + 1, sizeof(*pick));
    uint8_t *cnmt = NULL, *old = NULL;
    size_t old_size = 0;
    int count = 0;
    bool ok = pick || say(err, errn, "Not enough memory.");
    for (int round = 0; ok && round < 2; round++) {
        const NsdRecord *r = round ? base : own;
        if (!r || (round && r == own)) continue;
        for (uint32_t i = 0; i < r->count; i++) {
            const NsdContent *c = &r->contents[i];
            if (c->type == NsdContent_DeltaFragment || c->type == NsdContent_Meta ||
                (round && find_content(own, c->type, c->id_offset)))
                continue;
            pick[count++] = (Pick){c, round ? NULL : find_content(base, c->type, c->id_offset), -1, c->type, c->id_offset};
        }
    }
    for (int pass = 0; ok && pass < 2; pass++)
        for (int i = 0; ok && i < count; i++) {
            Pick *x = &pick[i];
            if ((x->type == NsdContent_Program) != !pass) continue;
            const NsdEntry *e = nsdFind(&d->nsd, &x->own->id), *b = x->base ? nsdFind(&d->nsd, &x->base->id) : NULL;
            char name[40];
            nsdIdText(&x->own->id, name);
            strcat(name, ".nca");
            uint64_t id = type == META_AOC ? title : title + x->id_offset;
            for (int k = 0; pass && k < count; k++)
                if (pick[k].type == NsdContent_Program && pick[k].id_offset == x->id_offset) id = d->list[pick[k].content].id;
            if (!pass && !program_id_of(&e->ncd.sections[0].image, &id)) {
                ok = say(err, errn, "The game's main.npdm can't be read.");
                break;
            }
            Content *c = content_add(d, p, name, nca_type(x->type), id);
            if (!c) {
                ok = say(err, errn, "Not enough memory.");
                break;
            }
            x->content = (int)(c - d->list);
            sections_take(c, e);
            sections_take(c, b);
            if (e->has_code_info) p->entries[x->content].code_info = e->code_info;
            ok = content_done(d, p, c, err, errn);
        }
    if (ok && base && !(old = record_read(&d->nsd, base, &old_size))) ok = say(err, errn, "A content record can't be read.");
    const size_t extended = old && 0x20u + (old[0xe] | old[0xf] << 8) <= old_size ? (size_t)(old[0xe] | old[0xf] << 8) : 0x10;
    const size_t size = 0x20 + extended + CNMT_RECORD * (size_t)count + 0x20;
    char file[48], name[48];
    snprintf(file, sizeof(file), "%s_%016llx.cnmt", type == META_AOC ? "AddOnContent" : "Application", (unsigned long long)title);
    if (ok && !(cnmt = calloc(1, size))) ok = say(err, errn, "Not enough memory.");
    if (ok) {
        if (old) memcpy(cnmt, old, 0x20 + extended);
        else wr64(cnmt + 0x20, title | 0x800);
        wr64(cnmt, title);
        wr32(cnmt + 8, own->version);
        cnmt[0xc] = type;
        cnmt[0xd] = own->platform;
        wr16(cnmt + 0xe, (uint16_t)extended);
        wr16(cnmt + 0x10, (uint16_t)count);
        wr16(cnmt + 0x12, 0);
        for (int i = 0; i < count; i++) {
            uint8_t *r = cnmt + 0x20 + extended + CNMT_RECORD * (size_t)i;
            const uint64_t n = d->list[pick[i].content].size;
            memcpy(r + 0x20, pick[i].own->id.b, 16);
            wr32(r + 0x30, (uint32_t)n);
            r[0x34] = (uint8_t)(n >> 32);
            r[0x35] = own->platform && pick[i].type == NsdContent_Program && d->list[pick[i].content].id >> 56 == 0x01;
            r[0x36] = pick[i].type;
            r[0x37] = pick[i].id_offset;
        }
        StagePfsFile f = {file, cnmt, size};
        uint8_t digest[32], *pfs = NULL;
        size_t head = stage_pfs0_header(&f, 1, NULL);
        if ((pfs = malloc(head + size))) {
            stage_pfs0_header(&f, 1, pfs);
            memcpy(pfs + head, cnmt, size);
            fsha256(pfs, head + size, digest);
            for (int i = 0; i < 16; i++) snprintf(name + 2 * i, 3, "%02x", digest[i]);
            strcat(name, ".cnmt.nca");
        }
        Content *c = pfs ? content_add(d, p, name, NCA_META, title) : NULL;
        if (c) {
            c->memory = pfs;
            c->s[0].image = (NsdSource){memory_read, pfs, head + size};
            ok = content_done(d, p, c, err, errn);
        } else {
            free(pfs);
            ok = say(err, errn, "Not enough memory.");
        }
    }
    free(old);
    free(cnmt);
    free(pick);
    return ok;
}

static int source_read(void *ctx, uint64_t offset, void *out, size_t n) {
    const NsdPkg *d = ctx;
    return d->read(d->user, offset, out, n);
}

void nsdpkg_close(NsdPkg *d) {
    if (!d) return;
    for (int i = 0; i < d->count; i++) {
        for (int s = 0; s < SECTIONS; s++) {
            table_free(&d->list[i].s[s]);
            free(d->list[i].s[s].head);
        }
        free(d->list[i].memory);
    }
    free(d->list);
    nsdClose(&d->nsd);
    free(d);
}

bool nsdpkg_open(Pkg *p, char *err, size_t errn) {
    NsdPkg *d = calloc(1, sizeof(*d));
    if (!d) return say(err, errn, "Not enough memory.");
    p->nsd = d;
    d->read = p->read;
    d->user = p->user;
    char problem[256];
    if (nsdOpen(&d->nsd, (NsdSource){source_read, d, p->size}, problem)) {
        snprintf(err, errn, "The .nsd can't be used: %s.", problem);
        return false;
    }
    p->count = 0;
    p->read = presented_read;
    p->user = d;
    const NsdRecord *list = d->nsd.records;
    const uint32_t count = d->nsd.record_count;
    const NsdRecord *app = application(list, count), *update = update_of(list, count, app ? app->id : 0, NsdMeta_Patch);
    if ((app || update) && !record_add(d, p, app, update, err, errn)) return false;
    for (uint32_t i = 0; i < count; i++)
        if (list[i].type == NsdMeta_AddOnContent &&
            !record_add(d, p, &list[i], update_of(list, count, list[i].id, NsdMeta_DataPatch), err, errn))
            return false;
    p->size = d->end;
    p->kind = PKG_NSD;
    return true;
}

typedef struct {
    PkgReadFn read;
    void *user;
} Reader;

static int reader_read(void *ctx, uint64_t offset, void *out, size_t n) {
    const Reader *r = ctx;
    return r->read(r->user, offset, out, n);
}

bool nsdpkg_info(PkgReadFn read, void *user, uint64_t size, NsdInfo *out, char *err, size_t errn) {
    memset(out, 0, sizeof(*out));
    Reader reader = {read, user};
    NsdSource file = {reader_read, &reader, size};
    NsdPfs0 pfs0;
    if (nsdPfs0Open(&file, &pfs0)) return say(err, errn, "not an .nsd SeedSwap can read");
    NsdRecord *list = calloc((size_t)pfs0.count + 1, sizeof(*list));
    uint32_t count = 0;
    bool ok = list != NULL;
    for (uint32_t i = 0; ok && i < pfs0.count; i++) {
        const NsdFile *f = &pfs0.files[i];
        const size_t n = strlen(f->name);
        out->contents += n > 4 && !strcmp(f->name + n - 4, ".ncd");
        if (n < 9 || strcmp(f->name + n - 9, ".cnmt.ncd")) continue;
        NsdSlice slice;
        Ncd *ncd = malloc(sizeof(*ncd));
        ok = ncd && !ncdOpen(ncd, nsdSlice(&slice, file, f->offset, f->size));
        if (ok) {
            ok = !nsdRecordRead(&ncd->sections[0].image, &list[count]);
            count += ok;
            ncdClose(ncd);
        }
        free(ncd);
    }
    if (ok) {
        const NsdRecord *app = application(list, count), *update = update_of(list, count, app ? app->id : 0, NsdMeta_Patch);
        out->game = app || update;
        out->update = update != NULL;
        if (out->game) {
            out->app_id = app ? app->id : update->base_id;
            out->version = update ? update->version : app->version;
        }
        for (uint32_t i = 0; i < count; i++) {
            if (list[i].type != NsdMeta_AddOnContent) continue;
            if (!out->addons++) {
                const NsdRecord *newest = update_of(list, count, list[i].id, NsdMeta_DataPatch);
                out->addon_id = list[i].id;
                out->addon_version = newest ? newest->version : list[i].version;
            }
        }
        ok = out->game || out->addons;
    }
    for (uint32_t i = 0; list && i < count; i++) nsdRecordFree(&list[i]);
    free(list);
    nsdPfs0Free(&pfs0);
    return ok || say(err, errn, "not an .nsd SeedSwap can read");
}
