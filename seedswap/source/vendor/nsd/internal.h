// SPDX-License-Identifier: MIT
#pragma once

#include "nsd.h"

#include <stdlib.h>
#include <string.h>

#if defined(__SWITCH__)
#include <switch.h>
typedef Sha256Context Sha;
#define shaInit(c) sha256ContextCreate(c)
#define shaUpdate(c, p, n) sha256ContextUpdate(c, p, n)
#define shaFinal(c, out) sha256ContextGetHash(c, out)
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
typedef CC_SHA256_CTX Sha;
#define shaInit(c) CC_SHA256_Init(c)
#define shaUpdate(c, p, n) CC_SHA256_Update(c, p, (CC_LONG)(n))
#define shaFinal(c, out) CC_SHA256_Final(out, c)
#elif defined(_WIN32)
typedef struct {
    void *hash;
} Sha;
void shaInit(Sha *c);
void shaUpdate(Sha *c, const void *p, size_t n);
void shaFinal(Sha *c, uint8_t out[32]);
#else
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/sha.h>
typedef SHA256_CTX Sha;
#define shaInit(c) SHA256_Init(c)
#define shaUpdate(c, p, n) SHA256_Update(c, p, n)
#define shaFinal(c, out) SHA256_Final(out, c)
#endif

// The format is little-endian, and so is everything this is built for.
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "big-endian hosts aren't supported"
#endif

bool nsdZeros(const NsdSource *source, uint64_t from, uint64_t to);

static inline uint32_t get32(const void *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static inline uint64_t get64(const void *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static inline void put32(void *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void put64(void *p, uint64_t v) { memcpy(p, &v, 8); }
static inline uint64_t roundUp(uint64_t v, uint64_t to) { return (v + to - 1) / to * to; }

#define TABLE_HEADER 0x40u  // of the section table

// The relocation table.
#define NODE_SIZE 0x4000u
#define NODE_HEADER 0x10u
#define RANGE_SIZE 0x14u
#define RANGES_PER_NODE ((NODE_SIZE - NODE_HEADER) / RANGE_SIZE)
#define MAX_NODES ((NODE_SIZE - NODE_HEADER) / 8)
#define MAX_RANGES ((size_t)RANGES_PER_NODE * MAX_NODES)
#define PATCH_HEADER 0x200u
