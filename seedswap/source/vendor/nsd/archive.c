// SPDX-License-Identifier: MIT
#include "internal.h"

#include <stdarg.h>
#include <stdio.h>

void nsdIdText(const NsdId *id, char out[33]) {
    for (unsigned i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", id->b[i]);
}

bool nsdIdParse(const char *text, NsdId *out) {
    for (unsigned i = 0; i < 32; i++) {
        const char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        const uint8_t v = (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10);
        out->b[i / 2] = (uint8_t)(i % 2 ? out->b[i / 2] | v : v << 4);
    }
    return true;
}

int nsdRecordRead(const NsdSource *source, NsdRecord *out) {
    NsdPfs0 pfs0;
    int rc = nsdPfs0Open(source, &pfs0);
    if (rc) return rc;
    rc = NSD_DAMAGED;
    for (uint32_t i = 0; i < pfs0.count; i++) {
        const NsdFile *f = &pfs0.files[i];
        const size_t n = strlen(f->name);
        if (n < 5 || strcmp(f->name + n - 5, ".cnmt") || f->size > 16u << 20) continue;
        uint8_t *data = malloc((size_t)f->size + 1);
        rc = data ? nsdRead(source, f->offset, data, (size_t)f->size) : NSD_MEMORY;
        if (!rc) rc = nsdRecordParse(data, (size_t)f->size, out);
        free(data);
        break;
    }
    nsdPfs0Free(&pfs0);
    return rc;
}

const NsdContent *nsdBaseOf(const NsdRecord *records, uint32_t count, const NsdRecord *update, const NsdContent *content) {
    for (uint32_t r = 0; update->base_id && r < count; r++) {
        if (records[r].id != update->base_id) continue;
        for (uint32_t i = 0; i < records[r].count; i++) {
            const NsdContent *c = &records[r].contents[i];
            if (c->type == content->type && c->id_offset == content->id_offset) return c;
        }
    }
    return NULL;
}

static int byId(const void *a, const void *b) { return memcmp(&((const NsdEntry *)a)->id, &((const NsdEntry *)b)->id, sizeof(NsdId)); }

NsdEntry *nsdFind(const Nsd *nsd, const NsdId *id) {
    const NsdEntry key = {.id = *id};
    return nsd->entries ? bsearch(&key, nsd->entries, nsd->count, sizeof key, byId) : NULL;
}

static int fail(char problem[256], int rc, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(problem, 256, fmt, ap);
    va_end(ap);
    return rc;
}

static int link(Nsd *nsd, char problem[256]) {
    char text[33], other[33];
    for (uint32_t i = 0; i < nsd->count; i++) {
        NsdEntry *e = &nsd->entries[i];
        nsdIdText(&e->id, text);
        for (uint32_t s = 0; s < e->ncd.section_count; s++) {
            const NcdSection *section = &e->ncd.sections[s];
            if (section->kind != NsdKind_Patch) continue;
            const NsdEntry *base = nsdFind(nsd, &section->base_id);
            nsdIdText(&section->base_id, other);
            if (!base) return fail(problem, NSD_DAMAGED, "%s is a patch over %s, which isn't here", text, other);
            const NcdSection *of = NULL;
            for (uint32_t k = 0; k < base->ncd.section_count; k++)
                if (base->ncd.sections[k].index == section->base_index) of = &base->ncd.sections[k];
            if (!of || of->kind != NsdKind_RomFs || ncdSetBase(&e->ncd, s, of->image))
                return fail(problem, NSD_DAMAGED, "%s is a patch over a section %s doesn't have", text, other);
        }
    }
    return NSD_OK;
}

static int inOrder(const void *a, const void *b) { return nsdRecordOrder(a, b); }

static bool isCodeInfo(const char *name) { return strlen(name) == 41 && !strcmp(name + 32, ".codeinfo"); }

static int readCodeInfos(Nsd *nsd, char problem[256]) {
    for (uint32_t i = 0; i < nsd->pfs0.count; i++) {
        const NsdFile *f = &nsd->pfs0.files[i];
        if (!isCodeInfo(f->name)) continue;
        NsdId id;
        NsdEntry *e = nsdIdParse(f->name, &id) ? nsdFind(nsd, &id) : NULL;
        if (!e || !e->content || e->content->type != NsdContent_Program) return fail(problem, NSD_DAMAGED, "%s isn't of a program", f->name);
        if (e->has_code_info) return fail(problem, NSD_DAMAGED, "%s is here twice", f->name);
        if (f->size != NSD_CODE_INFO_SIZE) return fail(problem, NSD_DAMAGED, "%s has the wrong size", f->name);
        if (nsdRead(&nsd->source, f->offset, e->code_info, NSD_CODE_INFO_SIZE)) return fail(problem, NSD_IO, "%s can't be read", f->name);
        e->has_code_info = true;
    }
    return NSD_OK;
}

int nsdOpen(Nsd *nsd, NsdSource source, char problem[256]) {
    memset(nsd, 0, sizeof *nsd);
    problem[0] = 0;
    nsd->source = source;
    char text[33];
    int rc = nsdPfs0Open(&source, &nsd->pfs0);
    if (rc) return fail(problem, rc, "the container can't be read: %s", nsdError(rc));
    uint32_t count = 0;
    for (uint32_t i = 0; i < nsd->pfs0.count; i++) count += !isCodeInfo(nsd->pfs0.files[i].name);
    nsd->entries = calloc((size_t)count + 1, sizeof *nsd->entries);
    nsd->records = calloc((size_t)count + 1, sizeof *nsd->records);
    if (!nsd->entries || !nsd->records) rc = fail(problem, NSD_MEMORY, "out of memory");
    for (uint32_t i = 0, at = 0; !rc && i < nsd->pfs0.count; i++) {
        const NsdFile *f = &nsd->pfs0.files[i];
        if (isCodeInfo(f->name)) continue;
        NsdEntry *e = &nsd->entries[at++];
        const size_t n = strlen(f->name);
        e->meta = n == 41 && !strcmp(f->name + 32, ".cnmt.ncd");
        if ((!e->meta && (n != 36 || strcmp(f->name + 32, ".ncd"))) || !nsdIdParse(f->name, &e->id))
            rc = fail(problem, NSD_DAMAGED, "%.64s isn't an NCD's name", f->name);
        e->slice = (NsdSlice){source, f->offset};
        e->ncd.raw_size = f->size;  // kept here until the entries are sorted, as an open Ncd can't move
    }
    if (!rc) {
        nsd->count = count;
        qsort(nsd->entries, count, sizeof *nsd->entries, byId);
    }
    for (uint32_t i = 0; !rc && i < count; i++) {
        NsdEntry *e = &nsd->entries[i];
        nsdIdText(&e->id, text);
        if (i && !byId(e, e - 1)) rc = fail(problem, NSD_DAMAGED, "%s is here twice", text);
        const uint64_t size = e->ncd.raw_size;
        if (!rc && (rc = ncdOpen(&e->ncd, nsdSlice(&e->slice, source, e->slice.offset, size))))
            fail(problem, rc, "%s can't be opened: %s", text, nsdError(rc));
        if (!rc && e->meta && e->ncd.sections[0].kind != NsdKind_Pfs0) rc = fail(problem, NSD_DAMAGED, "%s doesn't hold a content record", text);
        if (!rc && e->meta && (rc = nsdRecordRead(&e->ncd.sections[0].image, &nsd->records[nsd->record_count])))
            fail(problem, rc, "%s doesn't hold a content record", text);
        if (!rc && e->meta) nsd->records[nsd->record_count++].meta = e->id;
    }
    if (!rc) qsort(nsd->records, nsd->record_count, sizeof *nsd->records, inOrder);
    if (!rc && !nsd->record_count) rc = fail(problem, NSD_DAMAGED, "there is no content record");
    for (uint32_t r = 1; !rc && r < nsd->record_count; r++) {
        if ((nsd->records[r].id ^ nsd->records[0].id) >> 13)
            rc = fail(problem, NSD_DAMAGED, "%016llx and %016llx aren't of the same application", (unsigned long long)nsd->records[0].id,
                      (unsigned long long)nsd->records[r].id);
    }
    for (uint32_t r = 0; !rc && r < nsd->record_count; r++) {
        for (uint32_t i = 0; !rc && i < nsd->records[r].count; i++) {
            const NsdContent *c = &nsd->records[r].contents[i];
            if (c->type == NsdContent_DeltaFragment) continue;
            NsdEntry *e = nsdFind(nsd, &c->id);
            nsdIdText(&c->id, text);
            if (!e || e->meta)
                rc = fail(problem, NSD_DAMAGED, "%s, listed by %016llx, is missing", text, (unsigned long long)nsd->records[r].id);
            else if (e->ncd.raw_size != c->size)
                rc = fail(problem, NSD_DAMAGED, "%s doesn't have the size its record gives", text);
            else if (c->type == NsdContent_Program && (e->ncd.sections[0].index || e->ncd.sections[0].kind != NsdKind_Pfs0))
                rc = fail(problem, NSD_DAMAGED, "%s has no code", text);
            else
                e->content = c;
        }
    }
    for (uint32_t i = 0; !rc && i < count; i++) {
        nsdIdText(&nsd->entries[i].id, text);
        if (!nsd->entries[i].meta && !nsd->entries[i].content) rc = fail(problem, NSD_DAMAGED, "%s isn't listed by any record", text);
    }
    if (!rc) rc = readCodeInfos(nsd, problem);
    if (!rc) rc = link(nsd, problem);
    if (rc) nsdClose(nsd);
    return rc;
}

static int byOffset(const void *a, const void *b) {
    const NsdFile *x = *(NsdFile *const *)a, *y = *(NsdFile *const *)b;
    return x->offset < y->offset ? -1 : x->offset > y->offset;
}

bool nsdIsClean(const Nsd *nsd) {
    const NsdPfs0 *p = &nsd->pfs0;
    uint8_t h[0x18];
    if (nsdRead(&nsd->source, 0, h, 0x10) || get32(h + 12)) return false;
    const uint32_t size = get32(h + 8);
    const NsdFile **order = malloc(((size_t)p->count + 1) * sizeof *order);
    bool *named = calloc((size_t)size + 1, sizeof *named), ok = order && named;
    for (uint32_t i = 0; ok && i < p->count; i++) {
        order[i] = &p->files[i];
        ok = !nsdRead(&nsd->source, 0x10 + 0x18ULL * i, h, 0x18) && !get32(h + 20);
        memset(named + (p->files[i].name - p->names), true, strlen(p->files[i].name));
    }
    for (uint32_t i = 0; ok && i < size; i++) ok = named[i] || !p->names[i];
    if (ok) qsort(order, p->count, sizeof *order, byOffset);
    uint64_t at = 0x10 + 0x18ULL * p->count + size;
    for (uint32_t i = 0; ok && i < p->count; i++) {
        ok = order[i]->offset >= at && nsdZeros(&nsd->source, at, order[i]->offset);
        at = order[i]->offset + order[i]->size;
    }
    ok = ok && nsdZeros(&nsd->source, at, nsd->source.size);
    free(order);
    free(named);
    return ok;
}

typedef struct {
    const NsdContent *content;
    const NcdSection *section;
} Line;

static int byPlace(const void *a, const void *b) {
    const Line *x = a, *y = b;
    if (x->content->type != y->content->type) return (int)x->content->type - (int)y->content->type;
    if (x->content->id_offset != y->content->id_offset) return (int)x->content->id_offset - (int)y->content->id_offset;
    if (x->section->index != y->section->index) return x->section->index < y->section->index ? -1 : 1;
    return memcmp(x->section->sha256, y->section->sha256, 32);
}

int nsdRecordText(const Nsd *nsd, const NsdRecord *record, char **text) {
    *text = NULL;
    Line *lines = malloc(((size_t)record->count * NSD_MAX_SECTIONS + 1) * sizeof *lines);
    if (!lines) return NSD_MEMORY;
    size_t count = 0;
    for (uint32_t i = 0; i < record->count; i++) {
        const NsdContent *c = &record->contents[i];
        const NsdEntry *e = c->type == NsdContent_DeltaFragment ? NULL : nsdFind(nsd, &c->id);
        for (uint32_t s = 0; e && s < e->ncd.section_count; s++) lines[count++] = (Line){c, &e->ncd.sections[s]};
    }
    qsort(lines, count, sizeof *lines, byPlace);
    const size_t room = 64 + count * 160;
    char *out = malloc(room);
    if (!out) {
        free(lines);
        return NSD_MEMORY;
    }
    size_t at = (size_t)snprintf(out, room, "%016llx %u %u %u\n", (unsigned long long)record->id, record->version, record->type, record->platform);
    for (size_t i = 0; i < count; i++) {
        at += (size_t)snprintf(out + at, room - at, "%u %u %u %llu ", lines[i].content->type, lines[i].content->id_offset,
                               lines[i].section->index, (unsigned long long)lines[i].section->image.size);
        for (unsigned b = 0; b < 32; b++) at += (size_t)snprintf(out + at, room - at, "%02x", lines[i].section->sha256[b]);
        at += (size_t)snprintf(out + at, room - at, "\n");
    }
    free(lines);
    *text = out;
    return NSD_OK;
}

void nsdClose(Nsd *nsd) {
    for (uint32_t i = 0; i < nsd->count; i++) ncdClose(&nsd->entries[i].ncd);
    for (uint32_t i = 0; i < nsd->record_count; i++) nsdRecordFree(&nsd->records[i]);
    free(nsd->entries);
    free(nsd->records);
    nsdPfs0Free(&nsd->pfs0);
    memset(nsd, 0, sizeof *nsd);
}
