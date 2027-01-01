// SPDX-License-Identifier: MIT
#include "internal.h"

const char *nsdError(int rc) {
    switch (rc) {
        case NSD_OK: return "no error";
        case NSD_IO: return "a read or write failed";
        case NSD_MEMORY: return "out of memory";
        case NSD_DAMAGED: return "the file is damaged";
        case NSD_INPUT: return "this can't be stored in an NSD";
        case NSD_ZSTD: return "zstd failed";
        case NSD_CANCELLED: return "cancelled";
        default: return "unknown error";
    }
}

// Sources ------------------------------------------------------------------------------------------------------------

int nsdRead(const NsdSource *s, uint64_t offset, void *out, size_t n) {
    if (offset > s->size || n > s->size - offset) return NSD_DAMAGED;
    return !n || !s->read(s->ctx, offset, out, n) ? NSD_OK : NSD_IO;
}

int nsdHash(const NsdSource *s, uint8_t sha256[32]) {
    const size_t room = 1u << 20;
    uint8_t *buffer = malloc(room);
    if (!buffer) return NSD_MEMORY;
    Sha sha;
    shaInit(&sha);
    int rc = NSD_OK;
    for (uint64_t at = 0; !rc && at < s->size;) {
        const size_t n = s->size - at < room ? (size_t)(s->size - at) : room;
        rc = nsdRead(s, at, buffer, n);
        if (!rc) shaUpdate(&sha, buffer, n);
        at += n;
    }
    if (!rc) shaFinal(&sha, sha256);
    free(buffer);
    return rc;
}

static int sliceRead(void *ctx, uint64_t offset, void *out, size_t n) {
    const NsdSlice *s = ctx;
    return nsdRead(&s->of, s->offset + offset, out, n);
}

NsdSource nsdSlice(NsdSlice *slice, NsdSource of, uint64_t offset, uint64_t size) {
    *slice = (NsdSlice){of, offset};
    return (NsdSource){sliceRead, slice, size};
}

#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>

void shaInit(Sha *c) {
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &c->hash, NULL, 0, NULL, 0, 0)) abort();
}

void shaUpdate(Sha *c, const void *p, size_t n) {
    for (const uint8_t *from = p; n;) {
        const ULONG part = n < 1u << 30 ? (ULONG)n : 1u << 30;
        if (BCryptHashData(c->hash, (PUCHAR)from, part, 0)) abort();
        from += part;
        n -= part;
    }
}

void shaFinal(Sha *c, uint8_t out[32]) {
    if (BCryptFinishHash(c->hash, out, 32, 0)) abort();
    BCryptDestroyHash(c->hash);
}
#endif
