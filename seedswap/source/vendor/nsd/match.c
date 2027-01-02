// SPDX-License-Identifier: MIT
// Finds the ranges two images share, wherever they moved to.
//
// A rolling hash of the last 64 bytes picks anchors in both images: the places where its top bits are zero. The choice depends only
// on the data around it, so data that moved gets the same anchors. The base's anchors go in a table. Each of the image's that is
// in the table is compared with the base byte by byte and grown in both directions.
//
// Both can come from a cartridge, where reading takes nearly all of the time, so each is read once. The first pass over the base also
// keeps a hash of each of its blocks. A match goes on by comparing those, and only reads the base again where it starts and ends.
#include "internal.h"

#define ANCHOR_BITS 11         // an anchor every 2 KiB on average
#define WINDOW 64
#define MIN_MATCH 256          // a shorter match costs more in the table than it saves
#define CANDIDATES 8
#define TRIAL (64u << 10)      // how far candidates are compared to pick one
// Images are read in blocks of two sizes. Shared data can be in hundreds of thousands of scattered pieces, so a piece is read with
// small blocks, and large ones are only for reading on from there.
#define SMALL_BITS 15
#define LARGE_BITS 20
#define SMALL_BLOCKS 256
#define LARGE_BLOCKS 16
#define BLOCKS (SMALL_BLOCKS + LARGE_BLOCKS)
#define RUN 4                  // small blocks in a row before a large one

typedef struct {
    const NsdSource *source;
    uint8_t *data;
    uint64_t start[BLOCKS], used[BLOCKS], clock;
    uint64_t next;  // where the last block that was read ended
    unsigned last, run;
    int rc;
} Cache;

typedef struct {
    uint64_t hash, offset;
} Anchor;

typedef struct {
    uint64_t image, base, size;
} Match;

// Half of a SHA-256.
typedef struct {
    uint8_t b[16];
} BlockHash;

// The image's own hash, which is made as far as the image has been read.
typedef struct {
    Sha sha;
    uint64_t done, base_size;
    NsdProgress progress;
    void *ctx;
    bool cancelled;
} Whole;

static int cacheOpen(Cache *c, const NsdSource *source) {
    memset(c, 0, sizeof *c);
    c->source = source;
    for (unsigned i = 0; i < BLOCKS; i++) c->start[i] = UINT64_MAX;
    c->data = malloc(((size_t)SMALL_BLOCKS << SMALL_BITS) + ((size_t)LARGE_BLOCKS << LARGE_BITS));
    return c->data ? NSD_OK : NSD_MEMORY;
}

static bool blockHas(const Cache *c, unsigned i, uint64_t offset) {
    return c->start[i] == offset >> (i < SMALL_BLOCKS ? SMALL_BITS : LARGE_BITS) << (i < SMALL_BLOCKS ? SMALL_BITS : LARGE_BITS);
}

// The bytes at offset. after is how many follow in the same block, with this one, and before how many precede it there.
// offset must be inside the source.
static const uint8_t *view(Cache *c, uint64_t offset, size_t *after, size_t *before) {
    unsigned i = c->last;
    if (!blockHas(c, i, offset))
        for (i = 0; i < BLOCKS && !blockHas(c, i, offset); i++) {}
    const bool read = i == BLOCKS;
    if (read) {
        const uint64_t small = offset >> SMALL_BITS << SMALL_BITS;
        c->run = small == c->next ? c->run + 1 : 0;
        const bool large = c->run >= RUN;
        i = large ? SMALL_BLOCKS : 0;
        for (unsigned j = i; j < (large ? BLOCKS : SMALL_BLOCKS); j++)
            if (c->used[j] < c->used[i]) i = j;
    }
    const unsigned bits = i < SMALL_BLOCKS ? SMALL_BITS : LARGE_BITS;
    const uint64_t start = offset >> bits << bits;
    const size_t size = c->source->size - start < (1u << bits) ? (size_t)(c->source->size - start) : 1u << bits;
    uint8_t *data = c->data + (i < SMALL_BLOCKS ? (size_t)i << SMALL_BITS
                                                : ((size_t)SMALL_BLOCKS << SMALL_BITS) + ((size_t)(i - SMALL_BLOCKS) << LARGE_BITS));
    if (read) {
        c->start[i] = UINT64_MAX;
        if (nsdRead(c->source, start, data, size)) {
            c->rc = NSD_IO;
            return NULL;
        }
        c->start[i] = start;
        c->next = start + size;
    }
    c->last = i;
    c->used[i] = ++c->clock;
    *before = (size_t)(offset - start);
    *after = size - *before;
    return data + *before;
}

static uint64_t g_gear[256];

static void gearInit(void) {
    uint64_t x = 0x9E3779B97F4A7C15ULL;
    for (unsigned i = 0; i < 256; i++) {  // splitmix64
        uint64_t z = x += 0x9E3779B97F4A7C15ULL;
        z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ z >> 27) * 0x94D049BB133111EBULL;
        g_gear[i] = z ^ z >> 31;
    }
}

static size_t sameForward(const uint8_t *a, const uint8_t *b, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const uint64_t d = get64(a + i) ^ get64(b + i);
        if (d) return i + (size_t)(__builtin_ctzll(d) >> 3);
    }
    while (i < n && a[i] == b[i]) i++;
    return i;
}

static uint64_t growForward(Cache *image, Cache *base, uint64_t u, uint64_t b, uint64_t limit) {
    uint64_t have = 0;
    const uint64_t left = image->source->size - u < base->source->size - b ? image->source->size - u : base->source->size - b;
    if (limit > left) limit = left;
    while (have < limit) {
        size_t nu, nb, ignored;
        const uint8_t *pu = view(image, u + have, &nu, &ignored), *pb = view(base, b + have, &nb, &ignored);
        if (!pu || !pb) return 0;
        size_t n = nu < nb ? nu : nb;
        if (n > limit - have) n = (size_t)(limit - have);
        const size_t same = sameForward(pu, pb, n);
        have += same;
        if (same < n) break;
    }
    return have;
}

// Hashes the image up to an offset that was just read.
static bool wholeTo(Whole *w, Cache *image, uint64_t end) {
    while (w->done < end) {
        size_t n, ignored;
        const uint8_t *p = view(image, w->done, &n, &ignored);
        if (!p) return false;
        if (w->progress && !w->progress(w->ctx, w->base_size + w->done, w->base_size + image->source->size)) {
            w->cancelled = true;
            return false;
        }
        shaUpdate(&w->sha, p, n);
        w->done += n;
    }
    return true;
}

static bool blockHash(Cache *c, uint64_t offset, size_t size, BlockHash *out) {
    Sha sha;
    shaInit(&sha);
    for (size_t have = 0; have < size;) {
        size_t n, ignored;
        const uint8_t *p = view(c, offset + have, &n, &ignored);
        if (!p) return false;
        if (n > size - have) n = size - have;
        shaUpdate(&sha, p, n);
        have += n;
    }
    uint8_t whole[32];
    shaFinal(&sha, whole);
    memcpy(out->b, whole, sizeof out->b);
    return true;
}

// Finds as much as growForward without a limit, but reads only the base's first and last block.
static uint64_t growFar(Cache *image, Cache *base, const BlockHash *hashes, uint64_t u, uint64_t b, Whole *whole) {
    const uint64_t block = 1u << SMALL_BITS;
    uint64_t have = 0;
    for (;;) {
        const uint64_t at = b + have, left = base->source->size - at, room = image->source->size - u - have;
        uint64_t size = block - at % block;
        if (size > left) size = left;
        if (!size || !room) break;
        BlockHash h;
        if (!(at % block) && room >= size) {
            if (!blockHash(image, u + have, (size_t)size, &h)) return 0;
            if (!memcmp(&h, &hashes[at >> SMALL_BITS], sizeof h)) {
                have += size;
                if (!wholeTo(whole, image, u + have)) return 0;
                continue;
            }
        }
        const uint64_t want = size < room ? size : room, same = growForward(image, base, u + have, at, want);
        have += same;
        if (same < want) break;
    }
    return have;
}

static uint64_t growBackward(Cache *image, Cache *base, uint64_t u, uint64_t b, uint64_t limit) {
    uint64_t have = 0;
    if (limit > b) limit = b;
    while (have < limit) {
        size_t ignored, nu, nb;
        const uint8_t *pu = view(image, u - have - 1, &ignored, &nu), *pb = view(base, b - have - 1, &ignored, &nb);
        if (!pu || !pb) return 0;
        uint64_t n = nu < nb ? nu : nb;
        n = n + 1 < limit - have ? n + 1 : limit - have;
        uint64_t i = 0;
        while (i < n && *(pu - i) == *(pb - i)) i++;
        have += i;
        if (i < n) break;
    }
    return have;
}

static uint64_t mix(uint64_t h) {
    h *= 0x9E3779B97F4A7C15ULL;
    return h ^ h >> 32;
}

struct NsdIndex {
    uint64_t size, at, h;
    Anchor *list, *table;  // the list becomes the table when all of the image has been fed
    size_t count, room, mask;
    BlockHash *hashes;
    Sha block;
};

int nsdIndexOpen(NsdIndex **out, uint64_t size) {
    NsdIndex *x = *out = calloc(1, sizeof *x);
    if (!x) return NSD_MEMORY;
    gearInit();
    x->size = size;
    x->room = (size_t)(size >> ANCHOR_BITS) + 1024;
    x->list = malloc(x->room * sizeof *x->list);
    x->hashes = malloc((size_t)((size >> SMALL_BITS) + 1) * sizeof *x->hashes);
    shaInit(&x->block);
    return x->list && x->hashes ? NSD_OK : NSD_MEMORY;
}

void nsdIndexFree(NsdIndex *x) {
    if (!x) return;
    free(x->list);
    free(x->table);
    free(x->hashes);
    free(x);
}

static void feedHashes(NsdIndex *x, const uint8_t *p, size_t n) {
    const uint64_t block = 1u << SMALL_BITS;
    for (uint64_t at = x->at, end = x->at + n; at < end;) {
        const uint64_t left = block - at % block;
        const size_t part = end - at < left ? (size_t)(end - at) : (size_t)left;
        shaUpdate(&x->block, p, part);
        p += part;
        at += part;
        if (at % block && at < x->size) continue;
        uint8_t whole[32];
        shaFinal(&x->block, whole);
        memcpy(x->hashes[(at - 1) >> SMALL_BITS].b, whole, sizeof(BlockHash));
        if (at < x->size) shaInit(&x->block);
    }
}

static int buildTable(NsdIndex *x) {
    size_t size = 1024;
    while (size < x->count * 2) size *= 2;
    x->table = calloc(size, sizeof *x->table);  // an offset of 0 marks a free slot, as anchors start at WINDOW
    if (!x->table) return NSD_MEMORY;
    x->mask = size - 1;
    for (size_t i = 0; i < x->count; i++) {
        size_t slot = mix(x->list[i].hash) & x->mask;
        unsigned same = 0;
        while (x->table[slot].offset && same < CANDIDATES) {
            same += x->table[slot].hash == x->list[i].hash;
            slot = (slot + 1) & x->mask;
        }
        if (same < CANDIDATES) x->table[slot] = x->list[i];
    }
    free(x->list);
    x->list = NULL;
    return NSD_OK;
}

int nsdIndexFeed(NsdIndex *x, const uint8_t *p, size_t n) {
    if (n > x->size - x->at) return NSD_INPUT;
    feedHashes(x, p, n);
    uint64_t h = x->h;
    for (size_t i = 0; i < n; i++) {
        const uint64_t before = h;
        h = (h << 1) + g_gear[p[i]];
        if (h >> (64 - ANCHOR_BITS) || h == before || x->at + i + 1 < WINDOW) continue;  // equal in a run of one byte
        if (x->count == x->room) {
            Anchor *more = realloc(x->list, (x->room += x->room / 2) * sizeof *x->list);
            if (!more) return NSD_MEMORY;
            x->list = more;
        }
        x->list[x->count++] = (Anchor){h, x->at + i + 1};
    }
    x->h = h;
    x->at += n;
    return x->at == x->size ? buildTable(x) : NSD_OK;
}

static int indexBase(Cache *base, NsdIndex **out, NsdProgress progress, void *ctx, uint64_t total) {
    int rc = nsdIndexOpen(out, base->source->size);
    for (uint64_t at = 0; !rc && at < base->source->size;) {
        size_t n, ignored;
        const uint8_t *p = view(base, at, &n, &ignored);
        if (!p) return base->rc;
        if (progress && !progress(ctx, at, total)) return NSD_CANCELLED;
        rc = nsdIndexFeed(*out, p, n);
        at += n;
    }
    return rc;
}

static int toRanges(const Match *matches, size_t count, uint64_t size, NsdRanges *out) {
    // The table has a limit. Past it, the shortest matches become patch data.
    uint64_t least = 0;
    size_t need;
    for (;; least = least ? least * 2 : MIN_MATCH * 2) {
        need = 1;
        for (size_t i = 0; i < count; i++) need += matches[i].size >= least ? 2 : 0;
        if (need <= MAX_RANGES) break;
    }
    out->list = malloc(need * sizeof *out->list);
    if (!out->list) return NSD_MEMORY;
    out->count = 0;
    out->image_size = size;
    out->patch_size = 0;
    uint64_t at = 0;
    for (size_t i = 0; i <= count; i++) {
        if (i < count && matches[i].size < least) continue;
        const uint64_t next = i < count ? matches[i].image : size;
        if (next > at) {
            out->list[out->count++] = (NsdRange){at, out->patch_size, 1};
            out->patch_size += next - at;
        }
        if (i == count) break;
        out->list[out->count++] = (NsdRange){matches[i].image, matches[i].base, 0};
        at = matches[i].image + matches[i].size;
    }
    return NSD_OK;
}

int nsdMatch(const NsdSource *baseSource, const NsdIndex *index, const NsdSource *imageSource, NsdRanges *out, uint8_t sha256[32],
             NsdProgress progress, void *ctx) {
    memset(out, 0, sizeof *out);
    gearInit();
    Cache base, image;
    NsdIndex *own = NULL;
    Match *matches = NULL;
    size_t count = 0, room = 0;
    int rc = cacheOpen(&base, baseSource);
    const int rc2 = cacheOpen(&image, imageSource);
    if (!rc) rc = rc2;
    if (index && (index->size != baseSource->size || index->at != index->size)) rc = NSD_INPUT;
    if (!rc && !index) {
        rc = indexBase(&base, &own, progress, ctx, baseSource->size + imageSource->size);
        index = own;
    }
    const Anchor *table = rc ? NULL : index->table;
    const BlockHash *hashes = rc ? NULL : index->hashes;
    const size_t mask = rc ? 0 : index->mask;

    Whole whole = {.base_size = own ? baseSource->size : 0, .progress = progress, .ctx = ctx};
    shaInit(&whole.sha);
    uint64_t literal = 0, h = 0, delta = 0;
    bool haveDelta = false;
    for (uint64_t at = 0; !rc && at < image.source->size;) {
        size_t n, ignored;
        const uint8_t *p = view(&image, at, &n, &ignored);
        if (!p || !wholeTo(&whole, &image, at + n)) break;
        p = view(&image, at, &n, &ignored);
        if (!p) break;
        size_t i = 0;
        uint64_t resume = 0;
        for (; i < n; i++) {
            const uint64_t before = h;
            h = (h << 1) + g_gear[p[i]];
            if (h >> (64 - ANCHOR_BITS) || h == before) continue;
            const uint64_t u = at + i + 1;
            if (u < literal + WINDOW) continue;

            // Data usually goes on from where the last match was, so that place is tried first. It isn't read unless the table has
            // it too, or had no room for it.
            const uint64_t expected = haveDelta && u + delta >= WINDOW && u + delta < base.source->size ? u + delta : 0;
            const size_t first = mix(h) & mask;
            unsigned same = 0;
            bool listed = false;
            for (size_t slot = first; table[slot].offset; slot = (slot + 1) & mask) {
                if (table[slot].hash != h) continue;
                same++;
                listed |= table[slot].offset == expected;
            }
            uint64_t best = 0, bestSize = 0;
            if (expected && (listed || same == CANDIDATES)) {
                best = expected;
                bestSize = growForward(&image, &base, u - WINDOW, best - WINDOW, TRIAL);
            }
            for (size_t slot = first; table[slot].offset && bestSize < TRIAL; slot = (slot + 1) & mask) {
                if (table[slot].hash != h || table[slot].offset == expected) continue;
                const uint64_t size = growForward(&image, &base, u - WINDOW, table[slot].offset - WINDOW, TRIAL);
                if (size > bestSize) best = table[slot].offset, bestSize = size;
            }
            if (image.rc || base.rc) break;
            if (bestSize < WINDOW) continue;

            const uint64_t back = growBackward(&image, &base, u - WINDOW, best - WINDOW, u - WINDOW - literal);
            const uint64_t size = back + growFar(&image, &base, hashes, u - WINDOW, best - WINDOW, &whole);
            if (image.rc || base.rc || whole.cancelled) break;
            if (size < MIN_MATCH) continue;
            if (count == room) {
                Match *more = realloc(matches, (room = room ? room * 2 : 4096) * sizeof *matches);
                if (!more) {
                    rc = NSD_MEMORY;
                    break;
                }
                matches = more;
            }
            matches[count++] = (Match){u - WINDOW - back, best - WINDOW - back, size};
            delta = best - u;
            haveDelta = true;
            literal = u - WINDOW - back + size;
            resume = literal;
            break;
        }
        if (image.rc || base.rc) rc = NSD_IO;
        if (rc || whole.cancelled) break;
        if (!resume) {
            at += n;
            continue;
        }
        if (!wholeTo(&whole, &image, resume)) break;
        at = resume;
        h = 0;
    }
    if (!rc) rc = image.rc ? image.rc : base.rc;
    if (!rc && whole.cancelled) rc = NSD_CANCELLED;
    if (!rc) shaFinal(&whole.sha, sha256);
    if (!rc) rc = toRanges(matches, count, image.source->size, out);
    free(matches);
    nsdIndexFree(own);
    free(base.data);
    free(image.data);
    return rc;
}

void nsdRangesFree(NsdRanges *ranges) {
    free(ranges->list);
    memset(ranges, 0, sizeof *ranges);
}
