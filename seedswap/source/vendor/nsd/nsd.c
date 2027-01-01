// SPDX-License-Identifier: MIT
#include "internal.h"

#include <pthread.h>
#include <stdio.h>
#include <zstd.h>

// PFS0 ---------------------------------------------------------------------------------------------------------------

int nsdPfs0Open(const NsdSource *s, NsdPfs0 *out) {
    memset(out, 0, sizeof *out);
    uint8_t head[16];
    int rc = nsdRead(s, 0, head, sizeof head);
    if (rc) return rc;
    const uint32_t count = get32(head + 4), names = get32(head + 8);
    const uint64_t data = 0x10 + 0x18ULL * count + names;
    if (memcmp(head, "PFS0", 4) || data > s->size || (count && !names)) return NSD_DAMAGED;
    uint8_t *entries = malloc(0x18ULL * count + 1);
    out->names = malloc((size_t)names + 1);
    out->files = calloc((size_t)count + 1, sizeof *out->files);
    if (!entries || !out->names || !out->files) rc = NSD_MEMORY;
    if (!rc) rc = nsdRead(s, 0x10, entries, 0x18ULL * count);
    if (!rc) rc = nsdRead(s, 0x10 + 0x18ULL * count, out->names, names);
    if (!rc) out->names[names] = 0;
    for (uint32_t i = 0; !rc && i < count; i++) {
        const uint8_t *e = entries + 0x18ULL * i;
        const uint64_t offset = get64(e), size = get64(e + 8);
        const uint32_t name = get32(e + 16);
        if (name >= names || offset > s->size - data || size > s->size - data - offset) rc = NSD_DAMAGED;
        else out->files[i] = (NsdFile){out->names + name, data + offset, size};
    }
    out->count = count;
    free(entries);
    if (rc) nsdPfs0Free(out);
    return rc;
}

void nsdPfs0Free(NsdPfs0 *p) {
    free(p->names);
    free(p->files);
    memset(p, 0, sizeof *p);
}

static int builderRead(void *ctx, uint64_t offset, void *out, size_t n) {
    const NsdPfs0Builder *b = ctx;
    uint8_t *to = out;
    while (n) {
        size_t part;
        if (offset < b->header_size) {
            part = b->header_size - offset < n ? (size_t)(b->header_size - offset) : n;
            memcpy(to, b->header + offset, part);
        } else {
            uint32_t low = 0, high = b->count;  // the last file that starts at or before offset, and isn't empty
            while (high - low > 1) {
                const uint32_t mid = low + (high - low) / 2;
                if (b->offsets[mid] <= offset) low = mid;
                else high = mid;
            }
            const uint64_t inside = offset - b->offsets[low];
            if (inside >= b->files[low].size) return -1;
            part = b->files[low].size - inside < n ? (size_t)(b->files[low].size - inside) : n;
            if (nsdRead(&b->files[low], inside, to, part)) return -1;
        }
        to += part;
        offset += part;
        n -= part;
    }
    return 0;
}

typedef struct {
    const char *name;
    uint32_t at;
} Named;

static int byName(const void *a, const void *b) { return strcmp(((const Named *)a)->name, ((const Named *)b)->name); }

int nsdPfs0Build(const char *const *names, const NsdSource *files, uint32_t count, NsdPfs0Builder *out) {
    memset(out, 0, sizeof *out);
    Named *order = malloc(((size_t)count + 1) * sizeof *order);
    if (!order) return NSD_MEMORY;
    uint64_t strings = 0;
    for (uint32_t i = 0; i < count; i++) {
        order[i] = (Named){names[i], i};
        strings += strlen(names[i]) + 1;
    }
    qsort(order, count, sizeof *order, byName);
    const uint64_t tables = 0x10 + 0x18ULL * count;
    out->header_size = roundUp(tables + strings, 0x20);
    out->header = calloc(1, out->header_size);
    out->files = malloc(((size_t)count + 1) * sizeof *out->files);
    out->offsets = malloc(((size_t)count + 1) * sizeof *out->offsets);
    if (!out->header || !out->files || !out->offsets) {
        free(order);
        nsdPfs0BuilderFree(out);
        return NSD_MEMORY;
    }
    memcpy(out->header, "PFS0", 4);
    put32(out->header + 4, count);
    put32(out->header + 8, (uint32_t)(out->header_size - tables));
    uint64_t name = 0, data = 0;
    for (uint32_t i = 0; i < count; i++) {
        out->files[i] = files[order[i].at];
        out->offsets[i] = out->header_size + data;
        uint8_t *e = out->header + 0x10 + 0x18ULL * i;
        put64(e, data);
        put64(e + 8, out->files[i].size);
        put32(e + 16, (uint32_t)name);
        memcpy(out->header + tables + name, order[i].name, strlen(order[i].name) + 1);
        name += strlen(order[i].name) + 1;
        data += out->files[i].size;
    }
    free(order);
    out->count = count;
    out->source = (NsdSource){builderRead, out, out->header_size + data};
    return NSD_OK;
}

void nsdPfs0BuilderFree(NsdPfs0Builder *b) {
    free(b->header);
    free(b->files);
    free(b->offsets);
    memset(b, 0, sizeof *b);
}

// Writing ------------------------------------------------------------------------------------------------------------

static int put(NsdWriter *w, uint64_t offset, const void *data, size_t n) {
    return w->sink.write(w->sink.ctx, offset, data, n) ? NSD_IO : NSD_OK;
}

int nsdWriterOpen(NsdWriter *w, NsdSink sink, const char *const *names, uint32_t count, unsigned exponent, int level, int threads) {
    memset(w, 0, sizeof *w);
    if (!count || exponent < NSD_MIN_EXPONENT || exponent > NSD_MAX_EXPONENT) return NSD_INPUT;
    w->sink = sink;
    w->level = level;
    w->threads = threads < 1 ? 1 : threads > 64 ? 64 : threads;
    w->exponent = exponent;
    w->count = count;
    uint64_t strings = 0;
    for (uint32_t i = 0; i < count; i++) strings += strlen(names[i]) + 1;
    const uint64_t tables = 0x10 + 0x18ULL * count;
    w->data = roundUp(tables + strings, 0x20);
    w->names_size = w->data - tables;
    w->names = calloc(1, w->names_size);
    w->offsets = calloc(count, sizeof *w->offsets);
    w->sizes = calloc(count, sizeof *w->sizes);
    w->name_offsets = calloc(count, sizeof *w->name_offsets);
    if (!w->names || !w->offsets || !w->sizes || !w->name_offsets) {
        nsdWriterFree(w);
        return NSD_MEMORY;
    }
    uint32_t at = 0;
    for (uint32_t i = 0; i < count; i++) {
        w->name_offsets[i] = at;
        memcpy(w->names + at, names[i], strlen(names[i]) + 1);
        at += (uint32_t)strlen(names[i]) + 1;
    }
    return NSD_OK;
}

static void keptFree(NsdWriter *w, uint32_t i) {
    nsdIndexFree(w->kept[i].index);
    w->kept[i] = w->kept[--w->kept_count];
}

static NsdKept *keptFind(NsdWriter *w, const NsdId *id, uint32_t section) {
    for (uint32_t i = 0; i < w->kept_count; i++)
        if (w->kept[i].section == section && !memcmp(&w->kept[i].id, id, sizeof *id)) return &w->kept[i];
    return NULL;
}

void nsdWriterFree(NsdWriter *w) {
    while (w->kept_count) keptFree(w, 0);
    free(w->kept);
    free(w->names);
    free(w->offsets);
    free(w->sizes);
    free(w->name_offsets);
    memset(w, 0, sizeof *w);
}

int nsdWriterAddCodeInfo(NsdWriter *w, const uint8_t info[NSD_CODE_INFO_SIZE]) {
    if (w->done == w->count || !strstr(w->names + w->name_offsets[w->done], ".codeinfo")) return NSD_INPUT;
    const int rc = put(w, w->data + w->at, info, NSD_CODE_INFO_SIZE);
    if (rc) return rc;
    w->offsets[w->done] = w->at;
    w->sizes[w->done++] = NSD_CODE_INFO_SIZE;
    w->at += NSD_CODE_INFO_SIZE;
    return NSD_OK;
}

int nsdWriterCopy(NsdWriter *w, const NsdSource *entry) {
    if (w->done == w->count || !entry->size) return NSD_INPUT;
    const size_t room = 4u << 20;
    uint8_t *buffer = malloc(room);
    int rc = buffer ? NSD_OK : NSD_MEMORY;
    for (uint64_t at = 0; !rc && at < entry->size;) {
        const size_t n = entry->size - at < room ? (size_t)(entry->size - at) : room;
        rc = nsdRead(entry, at, buffer, n) ? NSD_IO : put(w, w->data + w->at + at, buffer, n);
        at += n;
    }
    free(buffer);
    if (rc) return rc;
    w->offsets[w->done] = w->at;
    w->sizes[w->done++] = entry->size;
    w->at += entry->size;
    return NSD_OK;
}

int nsdWriterClose(NsdWriter *w) {
    if (w->done != w->count) return NSD_INPUT;
    uint8_t *header = calloc(1, w->data);
    if (!header) return NSD_MEMORY;
    memcpy(header, "PFS0", 4);
    put32(header + 4, w->count);
    put32(header + 8, (uint32_t)w->names_size);
    for (uint32_t i = 0; i < w->count; i++) {
        uint8_t *e = header + 0x10 + 0x18ULL * i;
        put64(e, w->offsets[i]);
        put64(e + 8, w->sizes[i]);
        put32(e + 16, w->name_offsets[i]);
    }
    memcpy(header + 0x10 + 0x18ULL * w->count, w->names, w->names_size);
    const int rc = put(w, 0, header, w->data);
    free(header);
    return rc;
}

// A section as it is stored. For a patch that is a header, the table, and the ranges the base doesn't have.
typedef struct {
    const NsdSectionInput *in;
    NsdKind kind;
    uint64_t offset, size;
    uint8_t sha256[32];
    Sha sha;
    uint8_t *head;
    uint64_t head_size;
    NsdRanges ranges;
    size_t range;  // where the last read was, as reads are in order
    NsdIndex *index;  // that is being made, for later patches
} Stored;

static int patchHead(Stored *s) {
    const NsdRanges *r = &s->ranges;
    const size_t nodes = (r->count + RANGES_PER_NODE - 1) / RANGES_PER_NODE;
    const uint64_t table = (uint64_t)NODE_SIZE * (nodes + 1);
    s->head_size = PATCH_HEADER + table;
    s->head = calloc(1, s->head_size);
    if (!s->head) return NSD_MEMORY;
    uint8_t *h = s->head;
    memcpy(h, s->in->base_id.b, 16);
    put32(h + 0x10, s->in->base_index);
    put64(h + 0x18, s->in->base.size);
    put64(h + 0x20, PATCH_HEADER);
    put64(h + 0x28, table);
    memcpy(h + 0x30, "BKTR", 4);
    put32(h + 0x34, 1);
    put32(h + 0x38, (uint32_t)r->count);
    put64(h + 0x40, s->head_size);
    put64(h + 0x48, r->patch_size);
    uint8_t *first = h + PATCH_HEADER;
    put32(first + 4, (uint32_t)nodes);
    put64(first + 8, r->image_size);
    for (size_t n = 0; n < nodes; n++) {
        const size_t from = n * RANGES_PER_NODE, to = from + RANGES_PER_NODE < r->count ? from + RANGES_PER_NODE : r->count;
        put64(first + NODE_HEADER + 8 * n, r->list[from].image);
        uint8_t *node = first + (n + 1) * NODE_SIZE;
        put32(node, (uint32_t)n);
        put32(node + 4, (uint32_t)(to - from));
        put64(node + 8, to < r->count ? r->list[to].image : r->image_size);
        for (size_t i = from; i < to; i++) {
            uint8_t *e = node + NODE_HEADER + (i - from) * RANGE_SIZE;
            put64(e, r->list[i].image);
            put64(e + 8, r->list[i].source);
            put32(e + 16, r->list[i].from_patch);
        }
    }
    return NSD_OK;
}

static int storedRead(Stored *s, uint64_t offset, uint8_t *out, size_t n) {
    if (!s->head) return nsdRead(&s->in->image, offset, out, n);
    while (n) {
        size_t part;
        if (offset < s->head_size) {
            part = s->head_size - offset < n ? (size_t)(s->head_size - offset) : n;
            memcpy(out, s->head + offset, part);
        } else {
            const uint64_t at = offset - s->head_size;
            const NsdRange *r;
            uint64_t size;
            for (;; s->range++) {
                if (s->range == s->ranges.count) return NSD_DAMAGED;
                r = &s->ranges.list[s->range];
                size = (s->range + 1 < s->ranges.count ? r[1].image : s->ranges.image_size) - r->image;
                if (r->from_patch && at < r->source + size) break;
            }
            part = r->source + size - at < n ? (size_t)(r->source + size - at) : n;
            const int rc = nsdRead(&s->in->image, r->image + (at - r->source), out, part);
            if (rc) return rc;
        }
        out += part;
        offset += part;
        n -= part;
    }
    return NSD_OK;
}

typedef struct {
    pthread_t thread;
    ZSTD_CCtx *zstd;
    const uint8_t *in;
    uint8_t *out;
    size_t in_size, block, room;
    uint32_t *sizes;
    uint32_t first, step, count;
    int level, rc;
} Job;

static void *compressBlocks(void *arg) {
    Job *j = arg;
    for (uint32_t i = j->first; i < j->count; i += j->step) {
        const size_t at = i * j->block, n = j->in_size - at < j->block ? j->in_size - at : j->block;
        uint8_t *out = j->out + i * j->room;
        const size_t size = ZSTD_compressCCtx(j->zstd, out, j->room, j->in + at, n, j->level);
        if (ZSTD_isError(size)) {
            j->rc = NSD_ZSTD;
            return NULL;
        }
        if (size < n) {
            j->sizes[i] = (uint32_t)size;
        } else {
            memcpy(out, j->in + at, n);
            j->sizes[i] = (uint32_t)n;
        }
    }
    return NULL;
}

// A batch on its way to the file, while the next one is read and compressed.
typedef struct {
    NsdWriter *w;
    pthread_t thread;
    const uint8_t *data;
    uint64_t at;
    size_t size;
    bool running;
    int rc;
} Flush;

static void *flushBatch(void *arg) {
    Flush *f = arg;
    f->rc = put(f->w, f->at, f->data, f->size);
    return NULL;
}

static int flushWait(Flush *f) {
    if (f->running) pthread_join(f->thread, NULL);
    f->running = false;
    return f->rc;
}

static int writeBody(NsdWriter *w, Stored *stored, uint32_t count, uint64_t body, uint64_t at, uint32_t *sizes, uint64_t *end) {
    const size_t block = (size_t)1 << w->exponent, room = ZSTD_compressBound(block);
    const uint32_t batch = (uint32_t)w->threads * (block < 1u << 18 ? 32 : 8);
    uint8_t *in = malloc(batch * block), *buffers = malloc(2 * (batch * room)), *out = buffers;
    Flush flush = {.w = w};
    Job *jobs = calloc((size_t)w->threads, sizeof *jobs);
    int rc = in && buffers && jobs ? NSD_OK : NSD_MEMORY;
    for (int t = 0; !rc && t < w->threads; t++)
        if (!(jobs[t].zstd = ZSTD_createCCtx())) rc = NSD_MEMORY;

    uint32_t section = 0;
    for (uint64_t done = 0; !rc && done < body;) {
        const size_t n = body - done < batch * block ? (size_t)(body - done) : batch * block;
        if (w->progress && !w->progress(w->progress_ctx, done, body)) {
            rc = NSD_CANCELLED;
            break;
        }
        memset(in, 0, n);  // for the gaps between sections
        for (uint64_t have = done; !rc && have < done + n && section < count;) {
            Stored *s = &stored[section];
            if (have < s->offset) have = s->offset;
            if (have >= done + n) break;
            const uint64_t inside = have - s->offset;
            const size_t part = s->size - inside < done + n - have ? (size_t)(s->size - inside) : (size_t)(done + n - have);
            rc = storedRead(s, inside, in + (have - done), part);
            if (!rc && !s->head) shaUpdate(&s->sha, in + (have - done), part);
            if (!rc && s->index) rc = nsdIndexFeed(s->index, in + (have - done), part);
            have += part;
            if (inside + part == s->size) section++;
        }
        if (rc) break;
        const uint32_t blocks = (uint32_t)((n + block - 1) / block);
        for (int t = 0; t < w->threads; t++) {
            Job *j = &jobs[t];
            *j = (Job){.zstd = j->zstd, .in = in, .out = out, .in_size = n, .block = block, .room = room, .sizes = sizes,
                       .first = (uint32_t)t, .step = (uint32_t)w->threads, .count = blocks, .level = w->level};
        }
        int started = 1;  // this thread does the first job, and any that couldn't be given a thread
        for (; started < w->threads; started++)
            if (pthread_create(&jobs[started].thread, NULL, compressBlocks, &jobs[started])) break;
        compressBlocks(&jobs[0]);
        for (int t = started; t < w->threads; t++) compressBlocks(&jobs[t]);
        for (int t = 1; t < started; t++) pthread_join(jobs[t].thread, NULL);
        for (int t = 0; t < w->threads; t++)
            if (jobs[t].rc) rc = jobs[t].rc;
        // The blocks are moved together so that each batch is one write.
        size_t packed = 0;
        for (uint32_t i = 0; !rc && i < blocks; i++) {
            memmove(out + packed, out + i * room, sizes[i]);
            packed += sizes[i];
        }
        const int flushed = flushWait(&flush);
        if (!rc) rc = flushed;
        if (rc) break;
        flush = (Flush){.w = w, .data = out, .at = at, .size = packed};
        flush.running = !pthread_create(&flush.thread, NULL, flushBatch, &flush);
        if (!flush.running) flushBatch(&flush);
        out = out == buffers ? buffers + batch * room : buffers;
        at += packed;
        sizes += blocks;
        done += n;
    }
    const int flushed = flushWait(&flush);
    if (!rc) rc = flushed;
    for (int t = 0; jobs && t < w->threads; t++) ZSTD_freeCCtx(jobs[t].zstd);
    free(jobs);
    free(in);
    free(buffers);
    *end = at;
    return rc;
}

int nsdWriterAdd(NsdWriter *w, const NcdInput *input) {
    const uint32_t count = input->section_count;
    if (w->done == w->count || !count || count > NSD_MAX_SECTIONS) return NSD_INPUT;
    Stored *stored = calloc(count, sizeof *stored);
    if (!stored) return NSD_MEMORY;
    int rc = NSD_OK;
    uint64_t body = 0;
    w->matching = true;
    for (uint32_t i = 0; !rc && i < count; i++) {
        Stored *s = &stored[i];
        s->in = &input->sections[i];
        s->kind = s->in->kind;
        if ((i && s->in->index <= stored[i - 1].in->index) || !s->in->image.size) rc = NSD_INPUT;
        if (!rc && s->in->kind == NsdKind_Patch) {
            NsdKept *kept = keptFind(w, &s->in->base_id, s->in->base_index);
            rc = nsdMatch(&s->in->base, kept ? kept->index : NULL, &s->in->image, &s->ranges, s->sha256, w->progress, w->progress_ctx);
            if (kept && !--kept->uses) keptFree(w, (uint32_t)(kept - w->kept));
            if (!rc) rc = patchHead(s);
            s->size = s->head_size + s->ranges.patch_size;
            if (!rc && s->size >= s->in->image.size) {  // the patch saves nothing
                free(s->head);
                s->head = NULL;
                s->kind = NsdKind_RomFs;
            }
        }
        if (s->kind != NsdKind_Patch) {
            s->size = s->in->image.size;
            shaInit(&s->sha);
            if (!rc && s->in->later_patches) rc = nsdIndexOpen(&s->index, s->size);
        }
        s->offset = roundUp(body, 0x200);
        body = s->offset + s->size;
    }
    w->matching = false;
    if (!rc && !body) rc = NSD_INPUT;
    const uint64_t blocks = (body + ((uint64_t)1 << w->exponent) - 1) >> w->exponent;
    if (!rc && blocks > UINT32_MAX) rc = NSD_INPUT;

    const uint64_t start = w->data + w->at, table = TABLE_HEADER + 0x40ULL * count;
    const uint64_t head_size = NSD_PREFIX_SIZE + table + 0x18 + 4 * blocks;
    uint8_t *head = rc ? NULL : calloc(1, head_size);
    if (!rc && !head) rc = NSD_MEMORY;
    uint64_t end = 0;
    if (!rc) {
        uint32_t *sizes = calloc(blocks, sizeof *sizes);
        rc = sizes ? writeBody(w, stored, count, body, start + head_size, sizes, &end) : NSD_MEMORY;
        if (!rc) memcpy(head + NSD_PREFIX_SIZE + table + 0x18, sizes, 4 * blocks);
        free(sizes);
    }
    if (!rc) {
        memcpy(head, input->prefix, NSD_PREFIX_SIZE);
        uint8_t *t = head + NSD_PREFIX_SIZE;
        memcpy(t, "NCDSECTN", 8);
        put64(t + 8, count);
        put64(t + 16, input->raw_size);
        put32(t + 24, 1);
        Sha prefix;
        shaInit(&prefix);
        shaUpdate(&prefix, head, NSD_PREFIX_SIZE);
        shaFinal(&prefix, t + 0x20);
        for (uint32_t i = 0; i < count; i++) {
            uint8_t *e = t + TABLE_HEADER + 0x40ULL * i;
            if (!stored[i].head) shaFinal(&stored[i].sha, stored[i].sha256);
            put64(e, stored[i].offset);
            put64(e + 8, stored[i].size);
            put64(e + 16, stored[i].kind);
            put32(e + 24, stored[i].in->index);
            memcpy(e + 32, stored[i].sha256, 32);
        }
        uint8_t *b = t + table;
        memcpy(b, "NCZBLOCK", 8);
        b[8] = 2;
        b[9] = 1;
        b[11] = (uint8_t)w->exponent;
        put32(b + 12, (uint32_t)blocks);
        put64(b + 16, body);
        rc = put(w, start, head, head_size);
    }
    if (!rc) {
        w->offsets[w->done] = w->at;
        w->sizes[w->done++] = end - start;
        w->at = end - w->data;
    }
    free(head);
    NsdId id;
    if (!rc && !nsdIdParse(w->names + w->name_offsets[w->done - 1], &id)) memset(&id, 0, sizeof id);
    for (uint32_t i = 0; i < count; i++) {
        NsdKept *more = rc || !stored[i].index ? NULL : realloc(w->kept, (w->kept_count + 1) * sizeof *more);
        if (more) {
            w->kept = more;
            w->kept[w->kept_count++] = (NsdKept){id, stored[i].in->index, stored[i].in->later_patches, stored[i].index};
        } else {
            nsdIndexFree(stored[i].index);  // the patches read it again
        }
        free(stored[i].head);
        nsdRangesFree(&stored[i].ranges);
    }
    free(stored);
    return rc;
}

// Reading ------------------------------------------------------------------------------------------------------------

#define CACHED 8

struct SectionState {
    struct NcdState *ncd;
    uint64_t offset;  // in the body
    NsdRange *ranges;
    uint64_t data;    // where the patch data starts in the section
    NsdSource base;
};

struct NcdState {
    NsdSource source;
    unsigned exponent;
    uint64_t body;
    uint64_t *blocks;  // where each block starts in the entry, and where the last one ends
    uint8_t *packed, *cache;
    unsigned slots;  // how many blocks the cache holds
    uint32_t cached[CACHED];
    uint64_t used[CACHED], clock;
    ZSTD_DCtx *zstd;
    struct SectionState sections[NSD_MAX_SECTIONS];
};

static const uint8_t *readBlock(struct NcdState *s, uint32_t block) {
    unsigned slot = 0;
    for (unsigned i = 0; i < s->slots; i++) {
        if (s->used[i] && s->cached[i] == block) {
            s->used[i] = ++s->clock;
            return s->cache + ((size_t)i << s->exponent);
        }
        if (s->used[i] < s->used[slot]) slot = i;
    }
    uint8_t *out = s->cache + ((size_t)slot << s->exponent);
    s->used[slot] = 0;
    const uint64_t start = (uint64_t)block << s->exponent, size = (uint64_t)1 << s->exponent;
    const size_t n = s->body - start < size ? (size_t)(s->body - start) : (size_t)size;
    const size_t stored = (size_t)(s->blocks[block + 1] - s->blocks[block]);
    if (nsdRead(&s->source, s->blocks[block], stored == n ? out : s->packed, stored)) return NULL;
    if (stored != n && ZSTD_decompressDCtx(s->zstd, out, n, s->packed, stored) != n) return NULL;
    s->cached[slot] = block;
    s->used[slot] = ++s->clock;
    return out;
}

static int readBody(struct NcdState *s, uint64_t offset, uint8_t *out, size_t n) {
    if (offset > s->body || n > s->body - offset) return -1;
    while (n) {
        const uint8_t *block = readBlock(s, (uint32_t)(offset >> s->exponent));
        if (!block) return -1;
        const size_t inside = (size_t)(offset & (((uint64_t)1 << s->exponent) - 1));
        const size_t left = ((size_t)1 << s->exponent) - inside, part = left < n ? left : n;
        memcpy(out, block + inside, part);
        out += part;
        offset += part;
        n -= part;
    }
    return 0;
}

static int plainRead(void *ctx, uint64_t offset, void *out, size_t n) {
    const struct SectionState *s = ctx;
    return readBody(s->ncd, s->offset + offset, out, n);
}

// The list has one range more than its count, for the image's end.
static int patchRead(void *ctx, uint64_t offset, void *out, size_t n) {
    const struct SectionState *s = ctx;
    uint8_t *to = out;
    size_t low = 0, high = s->ranges[-1].source;  // the count is kept before the list
    while (high - low > 1) {
        const size_t mid = low + (high - low) / 2;
        if (s->ranges[mid].image <= offset) low = mid;
        else high = mid;
    }
    for (; n; low++) {
        const NsdRange *r = &s->ranges[low];
        const uint64_t inside = offset - r->image, left = r[1].image - offset;
        const size_t part = left < n ? (size_t)left : n;
        const int rc = r->from_patch ? readBody(s->ncd, s->offset + s->data + r->source + inside, to, part)
                                     : nsdRead(&s->base, r->source + inside, to, part);
        if (rc) return rc;
        to += part;
        offset += part;
        n -= part;
    }
    return 0;
}

static int openPatch(NcdSection *section, struct SectionState *s) {
    uint8_t h[0x50];
    const uint64_t size = section->stored_size;
    if (size < PATCH_HEADER || readBody(s->ncd, s->offset, h, sizeof h)) return NSD_DAMAGED;
    const uint64_t table = get64(h + 0x20), tableSize = get64(h + 0x28), data = get64(h + 0x40);
    const uint32_t count = get32(h + 0x38);
    memcpy(section->base_id.b, h, 16);
    section->base_index = get32(h + 0x10);
    section->base_size = get64(h + 0x18);
    section->patch_size = get64(h + 0x48);
    section->range_count = count;
    if (memcmp(h + 0x30, "BKTR", 4) || get32(h + 0x34) != 1 || !count || count > MAX_RANGES || table > size ||
        tableSize > size - table || tableSize < NODE_SIZE || data > size || section->patch_size > size - data)
        return NSD_DAMAGED;

    uint8_t *node = malloc(2 * NODE_SIZE);
    NsdRange *list = malloc(((size_t)count + 2) * sizeof *list);
    if (!node || !list) {
        free(node);
        free(list);
        return NSD_MEMORY;
    }
    list[0] = (NsdRange){.source = count};
    s->ranges = ++list;  // freed from its real start, one before
    s->data = data;
    uint8_t *first = node, *bucket = node + NODE_SIZE;
    int rc = readBody(s->ncd, s->offset + table, first, NODE_SIZE) ? NSD_DAMAGED : NSD_OK;
    const uint32_t buckets = get32(first + 4);
    const uint64_t image = get64(first + 8);
    if (!rc && (!buckets || buckets > MAX_NODES || tableSize / NODE_SIZE < (uint64_t)buckets + 1)) rc = NSD_DAMAGED;
    size_t have = 0;
    for (uint32_t b = 0; !rc && b < buckets; b++) {
        if (readBody(s->ncd, s->offset + table + (uint64_t)NODE_SIZE * (b + 1), bucket, NODE_SIZE)) rc = NSD_DAMAGED;
        const uint32_t n = rc ? 0 : get32(bucket + 4);
        if (rc || get32(bucket) != b || !n || n > RANGES_PER_NODE || n > count - have ||
            get64(first + NODE_HEADER + 8 * (size_t)b) != get64(bucket + NODE_HEADER)) {
            rc = NSD_DAMAGED;
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *e = bucket + NODE_HEADER + (size_t)i * RANGE_SIZE;
            list[have++] = (NsdRange){get64(e), get64(e + 8), get32(e + 16)};
        }
        const uint64_t next = b + 1 < buckets ? get64(first + NODE_HEADER + 8 * (size_t)(b + 1)) : image;
        if (get64(bucket + 8) != next) rc = NSD_DAMAGED;
    }
    if (!rc && (have != count || list[0].image)) rc = NSD_DAMAGED;
    list[have] = (NsdRange){.image = image};
    for (size_t i = 0; !rc && i < have; i++) {
        const uint64_t of = list[i].from_patch ? section->patch_size : section->base_size;
        if (list[i].from_patch > 1 || list[i + 1].image <= list[i].image || list[i].source > of ||
            list[i + 1].image - list[i].image > of - list[i].source)
            rc = NSD_DAMAGED;
    }
    free(node);
    section->image = (NsdSource){patchRead, s, image};
    return rc;
}

int ncdOpen(Ncd *ncd, NsdSource source) {
    memset(ncd, 0, sizeof *ncd);
    ncd->source = source;
    struct NcdState *s = ncd->state = calloc(1, sizeof *s);
    if (!s) return NSD_MEMORY;
    s->source = source;
    uint8_t h[0x40];
    int rc = nsdRead(&source, NSD_PREFIX_SIZE, h, TABLE_HEADER);
    const uint64_t count = rc ? 0 : get64(h + 8);
    if (!rc && (memcmp(h, "NCDSECTN", 8) || !count || count > NSD_MAX_SECTIONS || get32(h + 24) != 1)) rc = NSD_DAMAGED;
    ncd->raw_size = rc ? 0 : get64(h + 16);
    if (!rc) memcpy(ncd->prefix_sha256, h + 0x20, 32);
    const uint64_t block = NSD_PREFIX_SIZE + TABLE_HEADER + 0x40 * count;
    if (!rc) rc = nsdRead(&source, block, h, 0x18);
    if (!rc && (memcmp(h, "NCZBLOCK", 8) || h[8] != 2 || h[9] != 1 || h[11] < NSD_MIN_EXPONENT || h[11] > NSD_MAX_EXPONENT))
        rc = NSD_DAMAGED;
    if (rc) goto fail;
    s->exponent = ncd->exponent = h[11];
    s->body = ncd->body_size = get64(h + 16);
    const uint32_t blocks = ncd->block_count = get32(h + 12);
    const uint64_t size = (uint64_t)1 << s->exponent;
    rc = NSD_DAMAGED;
    if (!s->body || (s->body - 1) >> s->exponent != (uint64_t)blocks - 1 || source.size < block + 0x18 + 4ULL * blocks) goto fail;

    rc = NSD_MEMORY;
    s->blocks = malloc(((size_t)blocks + 1) * sizeof *s->blocks);
    const uint64_t largest = blocks > 1 ? size : s->body;
    s->slots = blocks < CACHED ? blocks : CACHED;
    s->packed = malloc(largest);
    s->cache = malloc(largest * s->slots);
    s->zstd = ZSTD_createDCtx();
    if (!s->blocks || !s->packed || !s->cache || !s->zstd) goto fail;
    // The sizes are read into the end of the list and turned into offsets from its start.
    uint32_t *sizes = (uint32_t *)(s->blocks + blocks + 1) - blocks;
    if ((rc = nsdRead(&source, block + 0x18, sizes, 4ULL * blocks))) goto fail;
    uint64_t at = block + 0x18 + 4ULL * blocks;
    for (uint32_t i = 0; i < blocks; i++) {
        uint32_t stored;
        memcpy(&stored, sizes + i, 4);
        const uint64_t n = i + 1 < blocks ? size : s->body - ((uint64_t)i << s->exponent);
        s->blocks[i] = at;
        if (!stored || stored > n) {
            rc = NSD_DAMAGED;
            goto fail;
        }
        at += stored;
    }
    s->blocks[blocks] = at;
    rc = NSD_DAMAGED;
    if (at != source.size) goto fail;

    ncd->section_count = (uint32_t)count;
    uint64_t end = 0;
    for (uint32_t i = 0; i < count; i++) {
        NcdSection *section = &ncd->sections[i];
        struct SectionState *state = &s->sections[i];
        if ((rc = nsdRead(&source, NSD_PREFIX_SIZE + TABLE_HEADER + 0x40ULL * i, h, 0x40))) goto fail;
        rc = NSD_DAMAGED;
        const uint64_t offset = get64(h), kind = get64(h + 16);
        section->stored_size = get64(h + 8);
        section->kind = (NsdKind)kind;
        section->index = get32(h + 24);
        memcpy(section->sha256, h + 32, 32);
        if (kind < NsdKind_Pfs0 || kind > NsdKind_Patch || offset % 0x200 || offset < end || offset > s->body || !section->stored_size ||
            section->stored_size > s->body - offset || (i && section->index <= section[-1].index))
            goto fail;
        end = offset + section->stored_size;
        state->ncd = s;
        state->offset = offset;
        section->image = (NsdSource){plainRead, state, section->stored_size};
        if (kind == NsdKind_Patch && (rc = openPatch(section, state))) goto fail;
    }
    return NSD_OK;
fail:
    ncdClose(ncd);
    return rc;
}

bool nsdZeros(const NsdSource *source, uint64_t from, uint64_t to) {
    uint8_t b[0x400];
    for (; from < to; from += sizeof b) {
        const size_t n = to - from < sizeof b ? (size_t)(to - from) : sizeof b;
        if (nsdRead(source, from, b, n)) return false;
        for (size_t i = 0; i < n; i++)
            if (b[i]) return false;
    }
    return true;
}

static bool bodyZeros(struct NcdState *s, uint64_t from, uint64_t to) {
    uint8_t b[0x400];
    for (; from < to; from += sizeof b) {
        const size_t n = to - from < sizeof b ? (size_t)(to - from) : sizeof b;
        if (readBody(s, from, b, n)) return false;
        for (size_t i = 0; i < n; i++)
            if (b[i]) return false;
    }
    return true;
}

// The parts of a patch section that aren't in its hash, which only covers the image it gives.
static bool patchIsClean(struct NcdState *s, const NcdSection *section, uint64_t at, const NsdRange *ranges) {
    uint8_t h[PATCH_HEADER], node[NODE_HEADER];
    if (readBody(s, at, h, 0x50)) return false;
    const uint64_t table = get64(h + 0x20), data = get64(h + 0x40);
    if (get32(h + 0x14) || get32(h + 0x3C) || table < 0x50 || readBody(s, at + table, node, NODE_HEADER) || get32(node)) return false;
    const uint64_t buckets = get32(node + 4), end = table + NODE_SIZE * (buckets + 1);
    if (data < end || !bodyZeros(s, at + 0x50, at + table) || !bodyZeros(s, at + end, at + data) ||
        !bodyZeros(s, at + data + section->patch_size, at + section->stored_size) ||
        !bodyZeros(s, at + table + NODE_HEADER + 8 * buckets, at + table + NODE_SIZE)) return false;
    for (uint64_t b = 1; b <= buckets; b++) {
        const uint64_t start = at + table + NODE_SIZE * b;
        if (readBody(s, start, node, NODE_HEADER)) return false;
        if (!bodyZeros(s, start + NODE_HEADER + (uint64_t)RANGE_SIZE * get32(node + 4), start + NODE_SIZE)) return false;
    }
    uint64_t used = 0;
    for (const NsdRange *r = ranges; r < ranges + section->range_count; r++) used += r->from_patch ? r[1].image - r->image : 0;
    return used >= section->patch_size;
}

bool ncdIsClean(const Ncd *ncd) {
    struct NcdState *s = ncd->state;
    const uint64_t table = NSD_PREFIX_SIZE + TABLE_HEADER, block = table + 0x40ULL * ncd->section_count;
    if (ncd->raw_size < NSD_PREFIX_SIZE && !nsdZeros(&s->source, ncd->raw_size, NSD_PREFIX_SIZE)) return false;
    if (!nsdZeros(&s->source, NSD_PREFIX_SIZE + 0x1C, NSD_PREFIX_SIZE + 0x20) || !nsdZeros(&s->source, block + 10, block + 11)) return false;
    uint64_t end = 0;
    for (uint32_t i = 0; i < ncd->section_count; i++) {
        const NcdSection *section = &ncd->sections[i];
        const uint64_t at = s->sections[i].offset;
        if (!nsdZeros(&s->source, table + 0x40ULL * i + 0x1C, table + 0x40ULL * i + 0x20) || !bodyZeros(s, end, at)) return false;
        if (section->kind == NsdKind_Patch && !patchIsClean(s, section, at, s->sections[i].ranges)) return false;
        end = at + section->stored_size;
    }
    return bodyZeros(s, end, ncd->body_size);
}

int ncdReadPrefix(const Ncd *ncd, uint8_t prefix[NSD_PREFIX_SIZE]) { return nsdRead(&ncd->source, 0, prefix, NSD_PREFIX_SIZE); }

int ncdSetBase(Ncd *ncd, uint32_t section, NsdSource base) {
    if (section >= ncd->section_count || ncd->sections[section].kind != NsdKind_Patch) return NSD_INPUT;
    if (base.size != ncd->sections[section].base_size) return NSD_DAMAGED;
    ncd->state->sections[section].base = base;
    return NSD_OK;
}

void ncdClose(Ncd *ncd) {
    struct NcdState *s = ncd->state;
    if (s) {
        for (unsigned i = 0; i < NSD_MAX_SECTIONS; i++)
            if (s->sections[i].ranges) free(s->sections[i].ranges - 1);
        free(s->blocks);
        free(s->packed);
        free(s->cache);
        ZSTD_freeDCtx(s->zstd);
        free(s);
    }
    memset(ncd, 0, sizeof *ncd);
}

// Content records ----------------------------------------------------------------------------------------------------

int nsdRecordParse(const uint8_t *p, size_t size, NsdRecord *out) {
    memset(out, 0, sizeof *out);
    if (size < 0x20) return NSD_DAMAGED;
    const uint32_t extended = p[0x0E] | (uint32_t)p[0x0F] << 8, count = p[0x10] | (uint32_t)p[0x11] << 8;
    if (0x20 + (uint64_t)extended + 0x38ULL * count > size) return NSD_DAMAGED;
    out->id = get64(p);
    out->version = get32(p + 8);
    out->type = p[0x0C];
    out->platform = p[0x0D];
    // An update's extended header starts with the ID of what it updates.
    if ((out->type == NsdMeta_Patch || out->type == NsdMeta_DataPatch) && extended >= 8) out->base_id = get64(p + 0x20);
    out->contents = calloc((size_t)count + 1, sizeof *out->contents);
    if (!out->contents) return NSD_MEMORY;
    out->count = count;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = p + 0x20 + extended + 0x38ULL * i + 0x20;
        NsdContent *c = &out->contents[i];
        memcpy(c->id.b, e, 16);
        c->size = get32(e + 16) | (uint64_t)e[20] << 32;
        c->attributes = e[21];
        c->type = e[22];
        c->id_offset = e[23];
    }
    return NSD_OK;
}

int nsdRecordOrder(const NsdRecord *a, const NsdRecord *b) {
    const NsdRecord *r[] = {a, b};
    uint64_t key[2][5];
    for (int i = 0; i < 2; i++) {
        const bool addOn = r[i]->type != NsdMeta_Application && r[i]->type != NsdMeta_Patch;
        const uint64_t k[] = {addOn, addOn && r[i]->base_id ? r[i]->base_id : addOn ? r[i]->id : 0, r[i]->type, r[i]->version, r[i]->platform};
        memcpy(key[i], k, sizeof k);
    }
    for (int k = 0; k < 5; k++)
        if (key[0][k] != key[1][k]) return key[0][k] < key[1][k] ? -1 : 1;
    return memcmp(&a->meta, &b->meta, sizeof a->meta);
}

static int recordInOrder(const void *a, const void *b) { return nsdRecordOrder(a, b); }

static int idInOrder(const void *a, const void *b) { return memcmp(a, b, sizeof(NsdId)); }

static bool recordHas(const NsdRecord *r, const NsdId *id, bool meta) {
    if (meta) return !memcmp(&r->meta, id, sizeof *id);
    for (uint32_t c = 0; c < r->count; c++)
        if (!memcmp(&r->contents[c].id, id, sizeof *id)) return true;
    return false;
}

void nsdFileOrder(NsdRecord *records, uint32_t record_count, NsdId *contents, uint32_t count) {
    qsort(records, record_count, sizeof *records, recordInOrder);
    qsort(contents, count, sizeof *contents, idInOrder);
    // What no record lists stays at the end.
    uint32_t placed = 0;
    for (uint32_t r = 0; r < record_count; r++) {
        for (int meta = 1; meta >= 0; meta--) {
            for (uint32_t i = placed; i < count; i++) {
                if (!recordHas(&records[r], &contents[i], meta)) continue;
                const NsdId id = contents[i];
                memmove(&contents[placed + 1], &contents[placed], (i - placed) * sizeof id);
                contents[placed++] = id;
            }
        }
    }
}

void nsdRecordFree(NsdRecord *r) {
    free(r->contents);
    memset(r, 0, sizeof *r);
}
