// SPDX-License-Identifier: MIT
// Checks a code info: an RSA-PSS signature with SHA-256 of a hash it also has, by the key in the program's main.npdm.
#include "internal.h"

#define MOST_WORDS 96  // of a 3072-bit key

// Numbers are little-endian lists of words. a = a * 2 + bit mod m, for a below m.
static void twice(uint32_t *a, uint32_t bit, const uint32_t *m, unsigned words) {
    uint32_t less[MOST_WORDS], carry = bit;
    for (unsigned i = 0; i < words; i++) {
        const uint32_t top = a[i] >> 31;
        a[i] = a[i] << 1 | carry;
        carry = top;
    }
    uint64_t borrow = 0;
    for (unsigned i = 0; i < words; i++) {
        const uint64_t v = (uint64_t)a[i] - m[i] - borrow;
        less[i] = (uint32_t)v;
        borrow = v >> 63;
    }
    if (carry || !borrow) memcpy(a, less, words * sizeof *a);
}

static void add(uint32_t *a, const uint32_t *b, const uint32_t *m, unsigned words) {
    uint32_t less[MOST_WORDS];
    uint64_t carry = 0, borrow = 0;
    for (unsigned i = 0; i < words; i++) {
        carry += (uint64_t)a[i] + b[i];
        a[i] = (uint32_t)carry;
        carry >>= 32;
    }
    for (unsigned i = 0; i < words; i++) {
        const uint64_t v = (uint64_t)a[i] - m[i] - borrow;
        less[i] = (uint32_t)v;
        borrow = v >> 63;
    }
    if (carry || !borrow) memcpy(a, less, words * sizeof *a);
}

static void multiply(uint32_t *out, const uint32_t *a, const uint32_t *b, const uint32_t *m, unsigned words) {
    uint32_t r[MOST_WORDS] = {0};
    for (unsigned i = words * 32; i--;) {
        twice(r, 0, m, words);
        if (b[i / 32] >> i % 32 & 1) add(r, a, m, words);
    }
    memcpy(out, r, words * sizeof *r);
}

static void load(uint32_t *out, const uint8_t *big, unsigned words) {
    for (unsigned i = 0; i < words; i++) {
        const uint8_t *p = big + 4 * (words - 1 - i);
        out[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    }
}

static bool signedBy(const uint8_t *key, unsigned size, const uint8_t *signature, const uint8_t hash[32]) {
    const unsigned words = size / 4, db = size - 33;
    uint32_t m[MOST_WORDS], s[MOST_WORDS], v[MOST_WORDS];
    uint8_t e[MOST_WORDS * 4];
    if (!(key[0] & 0x80) || memcmp(signature, key, size) >= 0) return false;
    load(m, key, words);
    load(s, signature, words);
    memcpy(v, s, sizeof v);
    for (int i = 0; i < 16; i++) multiply(v, v, v, m, words);  // the exponent is 65537
    multiply(v, v, s, m, words);
    for (unsigned i = 0; i < size; i++) e[i] = (uint8_t)(v[words - 1 - i / 4] >> (24 - 8 * (i % 4)));
    if (e[size - 1] != 0xBC || e[0] & 0x80) return false;
    Sha sha;
    for (uint32_t i = 0; i * 32 < db; i++) {
        uint8_t mask[32];
        const uint8_t counter[4] = {0, 0, 0, (uint8_t)i};
        shaInit(&sha);
        shaUpdate(&sha, e + db, 32);
        shaUpdate(&sha, counter, 4);
        shaFinal(&sha, mask);
        for (unsigned k = 0; k < 32 && i * 32 + k < db; k++) e[i * 32 + k] ^= mask[k];
    }
    e[0] &= 0x7F;
    for (unsigned i = 0; i < db - 33; i++)
        if (e[i]) return false;
    if (e[db - 33] != 1) return false;
    uint8_t want[32];
    shaInit(&sha);
    shaUpdate(&sha, (const uint8_t[8]){0}, 8);
    shaUpdate(&sha, hash, 32);
    shaUpdate(&sha, e + db - 32, 32);
    shaFinal(&sha, want);
    return !memcmp(want, e + db, 32);
}

int nsdCodeInfoCheck(const NsdSource *exefs, const uint8_t info[NSD_CODE_INFO_SIZE]) {
    static const uint8_t end[4] = {1};
    NsdPfs0 files;
    int rc = nsdPfs0Open(exefs, &files);
    if (rc) return rc;
    rc = NSD_DAMAGED;
    for (uint32_t i = 0; i < files.count; i++) {
        const NsdFile *f = &files.files[i];
        uint8_t h[0x80], acid[0x304];
        if (strcmp(f->name, "main.npdm") || f->size < sizeof h || nsdRead(exefs, f->offset, h, sizeof h)) continue;
        const uint64_t at = get32(h + 0x78), size = get32(h + 0x7C);
        if (size < sizeof acid || at > f->size || size > f->size - at || nsdRead(exefs, f->offset + at, acid, sizeof acid)) break;
        // The ACID starts with its own signature and then this key, which have the same size.
        const unsigned key = !memcmp(acid + 0x200, "ACID", 4) ? 0x100 : !memcmp(acid + 0x300, "ACID", 4) ? 0x180 : 0;
        bool ok = key && !memcmp(info + 0x1A0, end, sizeof end);
        for (unsigned k = key; ok && k < 0x180; k++) ok = !info[k];
        if (ok && signedBy(acid + key, key, info, info + 0x180)) rc = NSD_OK;
        break;
    }
    nsdPfs0Free(&files);
    return rc;
}
