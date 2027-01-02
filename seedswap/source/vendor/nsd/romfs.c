// SPDX-License-Identifier: MIT
#include "internal.h"

#define NONE 0xFFFFFFFFu
#define MAX_TABLE (256u << 20)

static bool inside(uint64_t offset, uint64_t size, uint64_t of) { return offset <= of && size <= of - offset; }

// Reads a table and walks its entries, which follow each other. fixed is an entry's size before its name.
static int checkTable(const NsdSource *image, uint64_t offset, uint64_t size, uint32_t fixed, uint64_t data) {
    if (!size) return NSD_OK;
    uint8_t *table = malloc((size_t)size);
    if (!table) return NSD_MEMORY;
    int rc = nsdRead(image, offset, table, (size_t)size);
    for (uint64_t at = 0; !rc && at < size;) {
        if (size - at < fixed) {
            rc = NSD_DAMAGED;
            break;
        }
        const uint8_t *e = table + at;
        const uint32_t name = get32(e + fixed - 4), sibling = get32(e + 4);
        if (!inside(at + fixed, name, size) || (sibling != NONE && sibling >= size)) rc = NSD_DAMAGED;
        if (fixed == 0x20 && !inside(get64(e + 8), get64(e + 16), data)) rc = NSD_DAMAGED;
        at += fixed + roundUp(name, 4);
    }
    free(table);
    return rc;
}

int nsdRomFsCheck(const NsdSource *image) {
    uint8_t h[0x50];
    if (image->size < sizeof h) return NSD_DAMAGED;
    int rc = nsdRead(image, 0, h, sizeof h);
    if (rc) return rc;
    const uint64_t dirs = get64(h + 0x18), dirSize = get64(h + 0x20), files = get64(h + 0x38), fileSize = get64(h + 0x40);
    const uint64_t data = get64(h + 0x48);
    if (get64(h) != sizeof h || !inside(get64(h + 0x08), get64(h + 0x10), image->size) || !inside(dirs, dirSize, image->size) ||
        !inside(get64(h + 0x28), get64(h + 0x30), image->size) || !inside(files, fileSize, image->size) || data > image->size ||
        dirSize < 0x18 || dirSize > MAX_TABLE || fileSize > MAX_TABLE)
        return NSD_DAMAGED;
    rc = checkTable(image, dirs, dirSize, 0x18, 0);
    return rc ? rc : checkTable(image, files, fileSize, 0x20, image->size - data);
}

// Reads a table whole, for a RomFS that passed the check.
static uint8_t *readTable(const NsdSource *image, uint64_t offset, uint64_t size) {
    uint8_t *table = malloc((size_t)size + 1);
    if (table && nsdRead(image, offset, table, (size_t)size)) {
        free(table);
        table = NULL;
    }
    return table;
}

// The entry with this name among siblings, or NONE.
static uint32_t findSibling(const uint8_t *table, uint64_t size, uint32_t at, uint32_t fixed, const char *name, size_t n) {
    for (uint64_t steps = 0; at != NONE && (uint64_t)at + fixed <= size && steps < size / fixed; steps++) {
        const uint32_t length = get32(table + at + fixed - 4);
        if (length == n && inside((uint64_t)at + fixed, n, size) && !memcmp(table + at + fixed, name, n)) return at;
        at = get32(table + at + 4);
    }
    return NONE;
}

int nsdRomFsEach(const NsdSource *image, NsdFileEach each, void *ctx) {
    uint8_t h[0x50];
    int rc = nsdRead(image, 0, h, sizeof h);
    if (rc) return rc;
    const uint64_t dirSize = get64(h + 0x20), fileSize = get64(h + 0x40);
    uint8_t *dirs = readTable(image, get64(h + 0x18), dirSize), *files = readTable(image, get64(h + 0x38), fileSize);
    if (!dirs || !files) rc = NSD_IO;
    for (uint64_t at = 0; !rc && at < fileSize;) {
        const uint8_t *f = files + at;
        const uint32_t name = get32(f + 0x1C);
        char path[4096], *p = path + sizeof path - 1;
        *p = 0;
        if (name >= sizeof path - 1) rc = NSD_DAMAGED;
        else memcpy(p -= name, f + 0x20, name), *--p = '/';
        // Its folders, from the inside out, up to the root at 0. A path that is too long is a loop.
        for (uint32_t d = get32(f); !rc && d;) {
            const uint32_t n = inside(d, 0x18, dirSize) ? get32(dirs + d + 0x14) : NONE;
            if (n == NONE || !inside((uint64_t)d + 0x18, n, dirSize) || (uint64_t)(p - path) < (uint64_t)n + 1) rc = NSD_DAMAGED;
            else memcpy(p -= n, dirs + d + 0x18, n), *--p = '/', d = get32(dirs + d);
        }
        if (!rc) rc = each(ctx, p, get64(h + 0x48) + get64(f + 8), get64(f + 0x10));
        at += 0x20 + roundUp(name, 4);
    }
    free(dirs);
    free(files);
    return rc;
}

bool nsdRomFsFind(const NsdSource *image, const char *path, uint64_t *offset, uint64_t *size) {
    uint8_t h[0x50];
    if (nsdRead(image, 0, h, sizeof h)) return false;
    const uint64_t dirSize = get64(h + 0x20), fileSize = get64(h + 0x40);
    uint8_t *dirs = readTable(image, get64(h + 0x18), dirSize), *files = readTable(image, get64(h + 0x38), fileSize);
    bool found = false;
    uint32_t dir = 0;
    while (dirs && files && dir != NONE && *path == '/') {
        const char *name = path + 1, *end = strchr(name, '/');
        if (end) {
            dir = findSibling(dirs, dirSize, get32(dirs + dir + 8), 0x18, name, (size_t)(end - name));
            path = end;
            continue;
        }
        const uint32_t file = findSibling(files, fileSize, get32(dirs + dir + 12), 0x20, name, strlen(name));
        if (file != NONE) {
            *offset = get64(h + 0x48) + get64(files + file + 8);
            *size = get64(files + file + 16);
            found = true;
        }
        break;
    }
    free(dirs);
    free(files);
    return found;
}

// Building -----------------------------------------------------------------------------------------------------------

typedef struct {
    NsdTreeEntry *entry;  // NULL for the root
    uint32_t at, parent;  // offsets in the tables
    uint64_t data;
} Node;

static int byPath(const void *a, const void *b) { return strcmp(((const NsdTreeEntry *)a)->path, ((const NsdTreeEntry *)b)->path); }

static uint32_t buckets(uint32_t count) {
    if (count < 3) return 3;
    if (count < 19) return count | 1;
    while (!(count % 2 && count % 3 && count % 5 && count % 7 && count % 11 && count % 13 && count % 17)) count++;
    return count;
}

static uint32_t nameHash(uint32_t parent, const char *name, size_t n) {
    uint32_t h = parent ^ 123456789;
    for (size_t i = 0; i < n; i++) h = (h >> 5 | h << 27) ^ (uint8_t)name[i];
    return h;
}

// The folder that holds a path, or NULL if it has no entry.
static const Node *parentOf(const Node *dirs, uint32_t count, const char *path) {
    const size_t n = (size_t)(strrchr(path, '/') - path);
    if (!n) return &dirs[0];
    uint32_t low = 1, high = count;
    while (low < high) {
        const uint32_t mid = low + (high - low) / 2;
        const char *p = dirs[mid].entry->path;
        int order = strncmp(path, p, n);
        if (!order) order = p[n] ? -1 : 0;
        if (!order) return &dirs[mid];
        if (order < 0) high = mid;
        else low = mid + 1;
    }
    return NULL;
}

// Links an entry into its hash bucket, and writes its name.
static void finish(uint8_t *table, uint8_t *hashes, uint32_t bucketCount, const Node *n, uint32_t fixed) {
    const char *name = n->entry ? strrchr(n->entry->path, '/') + 1 : "";
    const size_t length = strlen(name);
    uint8_t *e = table + n->at, *bucket = hashes + 4 * (size_t)(nameHash(n->parent, name, length) % bucketCount);
    put32(e, n->parent);
    put32(e + fixed - 8, get32(bucket));
    put32(e + fixed - 4, (uint32_t)length);
    memcpy(e + fixed, name, length);
    put32(bucket, n->at);
}

int nsdRomFsBuild(NsdTreeEntry *entries, uint32_t count, uint8_t **image, uint64_t *size) {
    *image = NULL;
    qsort(entries, count, sizeof *entries, byPath);
    Node *dirs = calloc((size_t)count + 1, sizeof *dirs), *files = calloc((size_t)count + 1, sizeof *files);
    uint32_t dirCount = 1, fileCount = 0;
    uint64_t dirSize = 0x18, fileSize = 0, data = 0x200;
    int rc = dirs && files ? NSD_OK : NSD_MEMORY;
    for (uint32_t i = 0; !rc && i < count; i++) {
        NsdTreeEntry *e = &entries[i];
        const char *slash = strrchr(e->path, '/');
        if (e->path[0] != '/' || !slash[1] || (i && !byPath(e, e - 1))) {
            rc = NSD_INPUT;
            break;
        }
        const uint64_t name = roundUp(strlen(slash + 1), 4);
        if (e->folder) {
            dirs[dirCount++] = (Node){.entry = e, .at = (uint32_t)dirSize};
            dirSize += 0x18 + name;
        } else {
            data = roundUp(data, 0x10);
            files[fileCount++] = (Node){.entry = e, .at = (uint32_t)fileSize, .data = data - 0x200};
            fileSize += 0x20 + name;
            data += e->size;
        }
        if (dirSize > MAX_TABLE || fileSize > MAX_TABLE) rc = NSD_INPUT;
    }
    const uint32_t dirBuckets = buckets(dirCount), fileBuckets = buckets(fileCount);
    const uint64_t dirHash = roundUp(data, 8), dirAt = dirHash + 4ULL * dirBuckets;
    const uint64_t fileHash = dirAt + dirSize, fileAt = fileHash + 4ULL * fileBuckets;
    *size = fileAt + fileSize;
    uint8_t *b = rc ? NULL : calloc(1, (size_t)*size);
    if (!rc && !b) rc = NSD_MEMORY;
    if (!rc) {
        const uint64_t header[] = {0x50, dirHash, 4ULL * dirBuckets, dirAt, dirSize, fileHash, 4ULL * fileBuckets, fileAt, fileSize, 0x200};
        for (unsigned i = 0; i < 10; i++) put64(b + 8 * i, header[i]);
        memset(b + dirHash, 0xFF, 4ULL * dirBuckets);
        memset(b + fileHash, 0xFF, 4ULL * fileBuckets);
        for (uint32_t i = 0; i < dirCount; i++) memset(b + dirAt + dirs[i].at + 4, 0xFF, 12);  // no sibling, folder or file
    }
    // Backwards, so that each folder's list starts with its first name.
    for (uint32_t i = dirCount; !rc && --i;) {
        const Node *p = parentOf(dirs, dirCount, dirs[i].entry->path);
        if (!p) {
            rc = NSD_INPUT;
            break;
        }
        dirs[i].parent = p->at;
        put32(b + dirAt + dirs[i].at + 4, get32(b + dirAt + p->at + 8));
        put32(b + dirAt + p->at + 8, dirs[i].at);
    }
    for (uint32_t i = fileCount; !rc && i--;) {
        const Node *p = parentOf(dirs, dirCount, files[i].entry->path);
        if (!p) {
            rc = NSD_INPUT;
            break;
        }
        uint8_t *e = b + fileAt + files[i].at;
        files[i].parent = p->at;
        put32(e + 4, get32(b + dirAt + p->at + 12));
        put32(b + dirAt + p->at + 12, files[i].at);
        put64(e + 8, files[i].data);
        put64(e + 16, files[i].entry->size);
        if (files[i].entry->size) memcpy(b + 0x200 + files[i].data, files[i].entry->data, (size_t)files[i].entry->size);
    }
    for (uint32_t i = 0; !rc && i < dirCount; i++) finish(b + dirAt, b + dirHash, dirBuckets, &dirs[i], 0x18);
    for (uint32_t i = 0; !rc && i < fileCount; i++) finish(b + fileAt, b + fileHash, fileBuckets, &files[i], 0x20);
    free(dirs);
    free(files);
    if (rc) free(b);
    else *image = b;
    return rc;
}
