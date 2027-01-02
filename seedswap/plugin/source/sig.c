// SPDX-License-Identifier: GPL-2.0-only
#include "sig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    uint8_t bytes[32];
    size_t len;
    size_t at;
} Pattern;

static const Pattern PATTERNS[SIG_SITES] = {
    {"NCA header check 1", {0xa0, 0x02, 0x00, 0x36, 0xe8, 0xfb, 0x45, 0xb9, 0x1f, 0x05, 0x00, 0x71, 0x41, 0x25, 0x00,
                            0x54}, 16, 0},
    {"NCA header check 2", {0xfa, 0x34, 0x00, 0x36, 0xe0, 0x03, 0x11, 0x91, 0x02, 0x25, 0x80, 0x52, 0xe1, 0x03, 0x1f,
                            0x2a}, 16, 0},
    {"save extra data check", {0x09, 0xf9, 0xff, 0xb5, 0xe0, 0x03, 0x1f, 0x2a, 0x68, 0x7e, 0x00, 0xa9, 0xc5, 0xff,
                               0xff, 0x17}, 16, 0},
    {"code verification data", {0xa3, 0x02, 0x08, 0x91, 0x02, 0x04, 0x80, 0x52, 0x04, 0x40, 0x80, 0x52, 0xe1, 0x03,
                                0x13, 0xaa, 0x00, 0x01, 0x3f, 0xd6, 0x80, 0x00, 0x00, 0x35, 0x9f, 0xce, 0x0f, 0xf8},
     28, 24},
    {"NCA reader", {0x7f, 0x23, 0x03, 0xd5, 0xff, 0x03, 0x01, 0xd1, 0xfd, 0x7b, 0x02, 0xa9, 0xf4, 0x4f, 0x03, 0xa9,
                    0xfd, 0x83, 0x00, 0x91, 0x88, 0x1c, 0x00, 0x12, 0x1f, 0x05, 0x00, 0x71, 0xa0, 0x01, 0x00, 0x54},
     32, 0},
    {"device save permission", {0x40, 0x63, 0x00, 0x91, 0x61, 0x02, 0x80, 0x52, 0xbb, 0xe1, 0xfe, 0x97, 0x68, 0x00,
                                0x80, 0x52, 0x1f, 0x01, 0x20, 0x6a, 0x01, 0x02, 0x00, 0x54},
     24, 20},
};

enum { FEATURE_HDR1 = 0, FEATURE_HDR2 = 1, FEATURE_CODEINFO = 3, FEATURE_READER = 4 };

#define NOP 0xd503201fu
#define RET 0xd65f03c0u

enum { K_RAW, K_B, K_BL, K_C19, K_BACK, K_PASSED, K_OUT19, K_REG, K_MOVED };
typedef struct {
    uint32_t word;
    uint8_t kind, target;
} Op;

enum { L_OK = 28, L_FAIL = 30, L_DONE = 31, L_CONT = 36 };
static const Op READER[] = {
    {0xa9bc7bfd, K_RAW, 0},
    {0x910003fd, K_RAW, 0},
    {0xa90153f3, K_RAW, 0},
    {0xa9025bf5, K_RAW, 0},
    {0xa90363f7, K_RAW, 0},
    {0xaa0003f3, K_RAW, 0},
    {0xaa0103f4, K_RAW, 0},
    {0xaa0203f5, K_RAW, 0},
    {0xaa0303f6, K_RAW, 0},
    {0x2a0403f7, K_RAW, 0},
    {0x94000000, K_BL, L_CONT},
    {0x34000000, K_C19, L_DONE},
    {0x12001ee8, K_RAW, 0},
    {0x7100051f, K_RAW, 0},
    {0x54000001, K_C19, L_DONE},
    {0xb4000013, K_C19, L_DONE},
    {0x2a0003f8, K_RAW, 0},
    {0xaa1303e0, K_RAW, 0},
    {0xaa1403e1, K_RAW, 0},
    {0xaa1503e2, K_RAW, 0},
    {0xaa1603e3, K_RAW, 0},
    {0x12185ee4, K_RAW, 0},
    {0x94000000, K_BL, L_CONT},
    {0x35000000, K_C19, L_FAIL},
    {0xf9400268, K_RAW, 0},
    {0xb4000008, K_C19, L_OK},
    {0x52800029, K_RAW, 0},
    {0x39000d09, K_RAW, 0},
    {0x2a1f03e0, K_RAW, 0},
    {0x14000000, K_B, L_DONE},
    {0x2a1803e0, K_RAW, 0},
    {0xa94363f7, K_RAW, 0},
    {0xa9425bf5, K_RAW, 0},
    {0xa94153f3, K_RAW, 0},
    {0xa8c47bfd, K_RAW, 0},
    {RET, K_RAW, 0},
    {0xd503237f, K_RAW, 0},
    {0x14000000, K_BACK, 0},
};

enum { L_CV_DONE = 31 };
static const Op CODEINFO[] = {
    {0xf80fce9f, K_RAW, 0},
    {0xf94002a9, K_RAW, 0},
    {0xd28caa6a, K_RAW, 0},
    {0xf2ac8caa, K_RAW, 0},
    {0xf2ceea6a, K_RAW, 0},
    {0xf2eac86a, K_RAW, 0},
    {0xeb0a013f, K_RAW, 0},
    {0x54000001, K_C19, L_CV_DONE},
    {0xa9412aa9, K_RAW, 0},
    {0xa940326b, K_RAW, 0},
    {0xca0b0129, K_RAW, 0},
    {0xca0c014a, K_RAW, 0},
    {0xaa0a0129, K_RAW, 0},
    {0xa9422eaa, K_RAW, 0},
    {0xa941366c, K_RAW, 0},
    {0xca0c014a, K_RAW, 0},
    {0xca0d016b, K_RAW, 0},
    {0xaa0b014a, K_RAW, 0},
    {0xaa0a0129, K_RAW, 0},
    {0xb5000009, K_C19, L_CV_DONE},
    {0x29412aa9, K_RAW, 0},
    {0x7106015f, K_RAW, 0},
    {0x54000008, K_C19, L_CV_DONE},
    {0x8b0a012b, K_RAW, 0},
    {0xf130017f, K_RAW, 0},
    {0x54000008, K_C19, L_CV_DONE},
    {0xa94332ab, K_RAW, 0},
    {0xa9443aad, K_RAW, 0},
    {0xa900326b, K_RAW, 0},
    {0xa9013a6d, K_RAW, 0},
    {0x293f2a69, K_RAW, 0},
    {RET, K_RAW, 0},
};

enum { L_BESIDE_DONE = 31 };
static const Op CODEINFO_BESIDE[] = {
    {0x35000000, K_OUT19, 0},
    {0xf94002a9, K_RAW, 0},
    {0xd28caa6a, K_RAW, 0},
    {0xf2ac8caa, K_RAW, 0},
    {0xf2ceea6a, K_RAW, 0},
    {0xf2eac86a, K_RAW, 0},
    {0xeb0a013f, K_RAW, 0},
    {0x54000001, K_C19, L_BESIDE_DONE},
    {0xa9412aa9, K_RAW, 0},
    {0xa940326b, K_RAW, 0},
    {0xca0b0129, K_RAW, 0},
    {0xca0c014a, K_RAW, 0},
    {0xaa0a0129, K_RAW, 0},
    {0xa9422eaa, K_RAW, 0},
    {0xa941366c, K_RAW, 0},
    {0xca0c014a, K_RAW, 0},
    {0xca0d016b, K_RAW, 0},
    {0xaa0b014a, K_RAW, 0},
    {0xaa0a0129, K_RAW, 0},
    {0xb5000009, K_C19, L_BESIDE_DONE},
    {0x29412aa9, K_RAW, 0},
    {0x7106015f, K_RAW, 0},
    {0x54000008, K_C19, L_BESIDE_DONE},
    {0x8b0a012b, K_RAW, 0},
    {0xf130017f, K_RAW, 0},
    {0x54000008, K_C19, L_BESIDE_DONE},
    {0xa94332ab, K_RAW, 0},
    {0xa9443aad, K_RAW, 0},
    {0xa900326b, K_RAW, 0},
    {0xa9013a6d, K_RAW, 0},
    {0x293f2a69, K_RAW, 0},
    {0x14000000, K_BACK, 0},
};

enum { L_TILES_HOME = 9 };
static const Op TILES_CHECK[] = {
    {0xf94123e9, K_RAW, 0},
    {0xd355fd29, K_RAW, 0},
    {0xd2c0040a, K_RAW, 0},
    {0xf2a0f00a, K_RAW, 0},
    {0xeb0a013f, K_RAW, 0},
    {0x54000000, K_C19, L_TILES_HOME},
    {0x12000009, K_REG, 0},
    {0x34000009, K_OUT19, 0},
    {0x14000000, K_BACK, 0},
    {0xd288e92a, K_RAW, 0},
    {0xf2a9a82a, K_RAW, 0},
    {0xf2ca6aea, K_RAW, 0},
    {0xf9000f0a, K_RAW, 0},
    {0x14000000, K_BACK, 0},
};

enum { L_MOVED = 9 };
static const Op PASS[] = {
    {0xd2c00410, K_RAW, 0},
    {0xf2a0f010, K_RAW, 0},
    {0xeb10015f, K_RAW, 0},
    {0x54000001, K_C19, L_MOVED},
    {0x12000010, K_REG, 0},
    {0x2a090210, K_RAW, 0},
    {0x35000010, K_C19, L_MOVED},
    {0xaa1f03ea, K_RAW, 0},
    {0x14000000, K_PASSED, 0},
    {0, K_MOVED, 0},
    {0x14000000, K_BACK, 0},
};

typedef struct {
    const Op *op;
    int len;
    uint32_t entry;
} Program;

typedef struct {
    uint64_t site, passed, out;
    uint32_t reg, moved;
} Around;

#define MAX_PROGRAM 40
static const Program PROGRAMS[SIG_SITES] = {
    [FEATURE_CODEINFO] = {CODEINFO, (int)(sizeof(CODEINFO) / sizeof(*CODEINFO)), 0x94000000},
    [FEATURE_READER] = {READER, (int)(sizeof(READER) / sizeof(*READER)), 0x14000000},
};
static const Program BESIDE[SIG_SITES] = {
    [FEATURE_HDR1] = {PASS, (int)(sizeof(PASS) / sizeof(*PASS)), 0x14000000},
    [FEATURE_HDR2] = {PASS, (int)(sizeof(PASS) / sizeof(*PASS)), 0x14000000},
    [FEATURE_CODEINFO] = {CODEINFO_BESIDE, (int)(sizeof(CODEINFO_BESIDE) / sizeof(*CODEINFO_BESIDE)), 0x14000000},
    [FEATURE_READER] = {READER, (int)(sizeof(READER) / sizeof(*READER)), 0x14000000},
};
static const Program TILES = {TILES_CHECK, (int)(sizeof(TILES_CHECK) / sizeof(*TILES_CHECK)), 0x14000000};

static const Program *program(const Sig *s, int f) { return s->beside ? &BESIDE[f] : &PROGRAMS[f]; }

static bool terminal(const Op *op) {
    return op->kind == K_B || op->kind == K_BACK || op->kind == K_PASSED || op->word == RET;
}

static int place(const Program *p, int cave[MAX_PROGRAM], int slot[MAX_PROGRAM], bool link[SIG_MAX_CAVES]) {
    int c = 0, k = 0;
    memset(link, 0, sizeof(bool) * SIG_MAX_CAVES);
    for (int i = 0; i < p->len; i++) {
        if (k == 3 && i != p->len - 1 && !terminal(&p->op[i])) {
            if (c < SIG_MAX_CAVES) link[c] = true;
            c++;
            k = 0;
        }
        cave[i] = c;
        slot[i] = k;
        if (++k == 4) {
            c++;
            k = 0;
        }
    }
    return k ? c + 1 : c;
}

static int caves_needed(const Sig *s, int f) {
    int cave[MAX_PROGRAM], slot[MAX_PROGRAM];
    bool link[SIG_MAX_CAVES];
    return program(s, f)->op ? place(program(s, f), cave, slot, link) : 0;
}

static uint32_t imm26(uint32_t word, uint64_t from, uint64_t to) {
    return word | ((uint32_t)((int64_t)(to - from) >> 2) & 0x3ffffffu);
}

static uint32_t imm19(uint32_t word, uint64_t from, uint64_t to) {
    return word | (((uint32_t)((int64_t)(to - from) >> 2) & 0x7ffffu) << 5);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t to26(uint32_t w, uint64_t from) {
    return from + (uint64_t)((int64_t)((uint64_t)(w & 0x3ffffffu) << 38) >> 36);
}

static uint64_t to19(uint32_t w, uint64_t from) {
    return from + (uint64_t)((int64_t)((uint64_t)((w >> 5) & 0x7ffffu) << 45) >> 43);
}

static uint64_t to14(uint32_t w, uint64_t from) {
    return from + (uint64_t)((int64_t)((uint64_t)((w >> 5) & 0x3fffu) << 50) >> 48);
}

static uint32_t pattern_word(int f) { return get32(PATTERNS[f].bytes + PATTERNS[f].at); }

static Around around_check(const Sig *s, int f) {
    const uint32_t w = pattern_word(f);
    return (Around){s->spot[f], 0, to14(w, s->spot[f]), w & 31, 0};
}

static Around around(const Sig *s, int f) {
    Around a = {.site = s->site[f], .moved = s->original[f]};
    if (s->beside && f == FEATURE_CODEINFO) a.out = to19(s->original[f], a.site);
    if (s->beside && (f == FEATURE_HDR1 || f == FEATURE_HDR2)) {
        a.passed = s->spot[f] + 4;
        a.reg = pattern_word(f) & 31;
    }
    return a;
}

static bool move(uint32_t w, uint64_t from, uint64_t to, uint32_t *out) {
    *out = w;
    if (!w || (w & 0xff000000u) == 0x54000000u || (w & 0x7e000000u) == 0x36000000u) return false;
    if ((w & 0x7c000000u) == 0x14000000u) {
        *out = imm26(w & 0xfc000000u, to, to26(w, from));
        return true;
    }
    const bool adr = (w & 0x1f000000u) == 0x10000000u, page = adr && w >> 31;
    if (!adr && (w & 0x7e000000u) != 0x34000000u && (w & 0x3b000000u) != 0x18000000u) return true;
    int64_t d = (int64_t)((uint64_t)((w >> 5) & 0x7ffffu) << 45) >> 45;
    if (adr) {
        d = d * 4 + (w >> 29 & 3);
        d += page ? (int64_t)(from >> 12) - (int64_t)(to >> 12) : (int64_t)(from - to);
    } else d += (int64_t)(from - to) / 4;
    const int64_t reach = adr ? 1 << 20 : 1 << 18;
    if (d < -reach || d >= reach) return false;
    const uint32_t high = (uint32_t)(adr ? d >> 2 : d) & 0x7ffffu;
    *out = (w & ~(0x7ffffu << 5)) | high << 5;
    if (adr) *out = (*out & ~(3u << 29)) | ((uint32_t)d & 3) << 29;
    return true;
}

static int build(const Program *p, const uint64_t *caves, const Around *a, uint8_t out[][16]) {
    int cave[MAX_PROGRAM], slot[MAX_PROGRAM];
    bool link[SIG_MAX_CAVES];
    int n = place(p, cave, slot, link);
    memset(out, 0, (size_t)n * 16);
    uint64_t at[MAX_PROGRAM];
    for (int i = 0; i < p->len; i++) at[i] = caves[cave[i]] + (uint64_t)slot[i] * 4;
    for (int i = 0; i < p->len; i++) {
        const Op *op = &p->op[i];
        uint32_t w = op->word;
        switch (op->kind) {
        case K_B:
        case K_BL: w = imm26(w, at[i], at[op->target]); break;
        case K_C19: w = imm19(w, at[i], at[op->target]); break;
        case K_BACK: w = imm26(w, at[i], a->site + 4); break;
        case K_PASSED: w = imm26(w, at[i], a->passed); break;
        case K_OUT19: w = imm19(w, at[i], a->out); break;
        case K_REG: w |= a->reg << 5; break;
        case K_MOVED:
            if (!move(a->moved, a->site, at[i], &w)) return -1;
            break;
        default: break;
        }
        put32(out[cave[i]] + slot[i] * 4, w);
    }
    for (int c = 0; c + 1 < n; c++)
        if (link[c]) put32(out[c] + 12, imm26(0x14000000, caves[c] + 12, caves[c + 1]));
    return n;
}

int sig_program(const Sig *s, int f, uint8_t out[][16], int max) {
    if (f < 0 || f >= SIG_SITES || !program(s, f)->op || !s->site[f]) return -1;
    int n = caves_needed(s, f);
    if (n > max || n != s->cave_count[f]) return -1;
    const Around a = around(s, f);
    return build(program(s, f), s->caves + s->first_cave[f], &a, out);
}

uint32_t sig_replacement(const Sig *s, int f) {
    if (program(s, f)->op) return imm26(program(s, f)->entry, s->site[f], s->caves[s->first_cave[f]]);
    return NOP;
}

static bool is_terminator(uint32_t w) {
    return w == RET || w == 0xd65f0fff || w == 0xd65f0bff ||
           (w & 0xfc000000) == 0x14000000 ||
           (w & 0xfffffc1f) == 0xd61f0000;
}

static void fail(Sig *s, int rc, const char *fmt, const char *what) {
    s->result = rc;
    snprintf(s->why, sizeof(s->why), fmt, what);
}

enum { CHUNK = 0x40000, BEFORE = 16, AFTER = 64, REACH = 0x80000 };

static uint64_t dist(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

static int find_caves(Sig *s, const SigOps *ops, uint8_t *buf, int f) {
    int need = caves_needed(s, f);
    if (s->ncaves + need > SIG_MAX_CAVES) return SIG_ERR_NO_CAVES;
    uint64_t site = s->site[f] - s->base;
    uint64_t best[SIG_MAX_CAVES];
    int got = 0;
    static const uint8_t zero[16];
    uint64_t lo = site > REACH + 0x10000 ? (site - REACH) & ~(uint64_t)15 : 0x10000;
    uint64_t hi = site + REACH < s->size - 0x1000 ? site + REACH : s->size - 0x1000;
    for (uint64_t off = lo; off < hi; off += CHUNK) {
        uint64_t end = off + CHUNK < hi ? off + CHUNK : hi;
        int rc = ops->read(ops->ctx, s->base + off - BEFORE, buf, (size_t)(end - off + BEFORE));
        if (rc) return rc;
        for (uint64_t o = off; o + 16 <= end; o += 16) {
            const uint8_t *at = buf + BEFORE + (o - off);
            if (memcmp(at, zero, 16) || !is_terminator(get32(at - 4))) continue;
            uint64_t d = dist(o, site);
            if (d >= REACH) continue;
            bool taken = false;
            for (int i = 0; i < s->ncaves; i++) taken |= s->caves[i] == s->base + o;
            if (taken) continue;
            if (got < need) best[got++] = o;
            else {
                int far = 0;
                for (int i = 1; i < got; i++)
                    if (dist(best[i], site) > dist(best[far], site)) far = i;
                if (d < dist(best[far], site)) best[far] = o;
            }
        }
    }
    if (got < need) return SIG_ERR_NO_CAVES;
    for (int i = 1; i < got; i++)
        for (int j = i; j > 0 && best[j - 1] > best[j]; j--) {
            uint64_t t = best[j];
            best[j] = best[j - 1];
            best[j - 1] = t;
        }
    s->first_cave[f] = s->ncaves;
    s->cave_count[f] = got;
    for (int i = 0; i < got; i++) s->caves[s->ncaves++] = s->base + best[i];
    return 0;
}

static bool in_text(const Sig *s, uint64_t a) {
    return !(a & 3) && a >= s->base && a + 16 <= s->base + s->size;
}

static bool read_program(const Sig *s, const SigOps *ops, const Program *p, const Around *a, uint32_t word,
                         uint64_t at[SIG_MAX_CAVES]) {
    int cave[MAX_PROGRAM], slot[MAX_PROGRAM];
    bool link[SIG_MAX_CAVES];
    const int n = place(p, cave, slot, link);
    if ((word & 0xfc000000u) != p->entry || n > SIG_MAX_CAVES) return false;
    bool known[SIG_MAX_CAVES] = {false}, loaded[SIG_MAX_CAVES] = {false};
    uint8_t now[SIG_MAX_CAVES][16], want[SIG_MAX_CAVES][16];
    at[0] = to26(word, a->site);
    known[0] = true;
    for (bool more = true; more;) {
        more = false;
        for (int c = 0; c < n; c++) {
            if (!known[c] || loaded[c]) continue;
            if (!in_text(s, at[c]) || ops->read(ops->ctx, at[c], now[c], 16)) return false;
            loaded[c] = more = true;
            for (int i = 0; i < p->len; i++) {
                const Op *op = &p->op[i];
                if (cave[i] != c || (op->kind != K_B && op->kind != K_BL && op->kind != K_C19)) continue;
                const uint64_t from = at[c] + (uint64_t)slot[i] * 4;
                const uint32_t w = get32(now[c] + slot[i] * 4);
                const int t = op->target;
                const uint64_t dest = (op->kind == K_C19 ? to19(w, from) : to26(w, from)) - (uint64_t)slot[t] * 4;
                if (known[cave[t]] && at[cave[t]] != dest) return false;
                at[cave[t]] = dest;
                known[cave[t]] = true;
            }
            if (link[c] && c + 1 < n) {
                const uint64_t dest = to26(get32(now[c] + 12), at[c] + 12);
                if (known[c + 1] && at[c + 1] != dest) return false;
                at[c + 1] = dest;
                known[c + 1] = true;
            }
        }
    }
    for (int c = 0; c < n; c++)
        if (!loaded[c]) return false;
    return build(p, at, a, want) == n && !memcmp(now, want, (size_t)n * 16);
}

static bool adopt(Sig *s, const SigOps *ops, int f, uint32_t word) {
    if (!program(s, f)->op) return word == NOP;
    uint64_t at[SIG_MAX_CAVES];
    const int n = caves_needed(s, f);
    const Around a = around(s, f);
    if (s->ncaves + n > SIG_MAX_CAVES || !read_program(s, ops, program(s, f), &a, word, at)) return false;
    s->first_cave[f] = s->ncaves;
    s->cave_count[f] = n;
    for (int c = 0; c < n; c++) s->caves[s->ncaves++] = at[c];
    s->staged |= 1u << f;
    return true;
}

static bool find_kept(Sig *s, const SigOps *ops, uint8_t *buf, int f) {
    const Program *p = program(s, f);
    const uint64_t site = s->site[f] - s->base;
    const uint64_t lo = site > REACH + 0x10000 ? (site - REACH) & ~(uint64_t)15 : 0x10000;
    const uint64_t hi = site + REACH < s->size - 0x1000 ? site + REACH : s->size - 0x1000;
    for (uint64_t off = lo; off < hi; off += CHUNK) {
        const uint64_t end = off + CHUNK < hi ? off + CHUNK : hi;
        if (ops->read(ops->ctx, s->base + off, buf, (size_t)(end - off))) return false;
        for (uint64_t o = off; o + 16 <= end; o += 16) {
            bool head = true;
            for (int i = 0; i < 3 && head; i++)
                head = p->op[i].kind != K_RAW || get32(buf + (o - off) + i * 4) == p->op[i].word;
            if (head &&
                adopt(s, ops, f, imm26(p->entry, s->site[f], s->base + o))) {
                s->reused |= 1u << f;
                return true;
            }
        }
    }
    return false;
}

static bool like(const uint8_t *at, const Pattern *p) {
    return !memcmp(at, p->bytes, p->at) && !memcmp(at + p->at + 4, p->bytes + p->at + 4, p->len - p->at - 4);
}

int sig_scan(Sig *s, const SigOps *ops, uint64_t base, uint64_t size) {
    memset(s, 0, sizeof(*s));
    for (int i = 0; i < SIG_SITES; i++) s->site_id[i] = -1;
    for (int i = 0; i < SIG_MAX_CAVES; i++) s->cave_id[i] = -1;
    if (!ops || !ops->read || !size || size > 0x1000000 || (base & 0xfff) || (size & 0xfff)) {
        fail(s, SIG_ERR_BAD_INPUT, "%s", "no FS code to look at");
        return s->result;
    }
    s->base = base;
    s->size = size;
    uint8_t *buf = malloc(BEFORE + CHUNK + AFTER);
    if (!buf) {
        fail(s, SIG_ERR_NO_MEMORY, "%s", "no memory for FS's code");
        return s->result;
    }
    int count[SIG_SITES] = {0};
    uint64_t hit[SIG_SITES] = {0};
    const uint64_t scan = size - 0x1000;
    for (uint64_t off = 0; off < scan; off += CHUNK) {
        uint64_t end = off + CHUNK < scan ? off + CHUNK : scan;
        uint64_t we = end + AFTER < scan ? end + AFTER : scan;
        int rc = ops->read(ops->ctx, base + off, buf, (size_t)(we - off));
        if (rc) {
            free(buf);
            fail(s, rc, "%s", "reading FS's code failed");
            return rc;
        }
        for (int f = 0; f < SIG_SITES; f++) {
            const Pattern *p = &PATTERNS[f];
            const size_t key = p->at ? 0 : 4;
            for (uint64_t o = off; o < end && o + p->len <= we; o += 4)
                if (buf[o - off + key] == p->bytes[key] && like(buf + (o - off), p)) {
                    if (!count[f]++) hit[f] = o;
                }
        }
    }
    free(buf);
    for (int f = 0; f < SIG_SITES; f++)
        if (count[f] == 1) s->spot[f] = base + hit[f] + PATTERNS[f].at;
    return 0;
}

static bool read_word(const SigOps *ops, uint64_t address, uint32_t *word) {
    uint8_t w[4];
    if (ops->read(ops->ctx, address, w, 4)) return false;
    *word = get32(w);
    return true;
}

SigNeighbour sig_neighbour(const Sig *s, const SigOps *ops) {
    static const int SHARED[] = {FEATURE_HDR1, FEATURE_HDR2, FEATURE_CODEINFO, FEATURE_READER};
    uint64_t at[SIG_MAX_CAVES];
    int theirs = 0, checks = 0;
    for (int i = 0; i < 4; i++) {
        const int f = SHARED[i];
        uint32_t w;
        if (!s->spot[f] || !read_word(ops, s->spot[f], &w)) return SIG_ALONE;
        if (w == pattern_word(f)) continue;
        if (f == FEATURE_CODEINFO) {
            theirs += (w & 0xfc000000u) == PROGRAMS[f].entry && in_text(s, to26(w, s->spot[f]));
            continue;
        }
        const Around a = f == FEATURE_READER ? (Around){.site = s->spot[f]} : around_check(s, f);
        const bool ok = read_program(s, ops, f == FEATURE_READER ? &PROGRAMS[f] : &TILES, &a, w, at);
        theirs += ok;
        checks += ok && f != FEATURE_READER;
    }
    return !checks ? SIG_ALONE : theirs == 4 ? SIG_BESIDE : SIG_BUSY;
}

static bool site_beside(Sig *s, const SigOps *ops, int f) {
    s->site[f] = f == FEATURE_CODEINFO ? s->spot[f] - 4 : to14(pattern_word(f), s->spot[f]);
    return in_text(s, s->site[f]) && read_word(ops, s->site[f], &s->original[f]);
}

int sig_locate(Sig *s, const SigOps *ops) {
    if (!s->size) return s->result;
    uint8_t *buf = malloc(BEFORE + CHUNK + AFTER);
    if (!buf) {
        fail(s, SIG_ERR_NO_MEMORY, "%s", "no memory for FS's code");
        return s->result;
    }
    s->beside = sig_neighbour(s, ops) == SIG_BESIDE;
    for (int f = 0; f < SIG_SITES; f++) {
        if (!s->spot[f]) continue;
        if (s->beside && f != FEATURE_READER && program(s, f)->op) {
            if (site_beside(s, ops, f)) s->found |= 1u << f;
            else fail(s, SIG_ERR_NOT_FOUND, "the code after FS's %s couldn't be read", PATTERNS[f].name);
            continue;
        }
        uint32_t word;
        s->site[f] = s->spot[f];
        s->original[f] = pattern_word(f);
        if (!read_word(ops, s->site[f], &word)) {
            fail(s, SIG_ERR_NOT_FOUND, "FS's %s couldn't be read", PATTERNS[f].name);
        } else if (word == s->original[f]) {
            s->found |= 1u << f;
        } else if (adopt(s, ops, f, word)) {
            s->found |= 1u << f;
            s->on |= 1u << f;
            s->adopted |= 1u << f;
        } else {
            fail(s, SIG_ERR_NOT_FOUND, "FS's %s was already changed by something else", PATTERNS[f].name);
        }
    }
    for (int f = 0; f < SIG_SITES; f++) {
        if (!program(s, f)->op || !(s->found & (1u << f)) || (s->adopted & (1u << f))) continue;
        if (find_kept(s, ops, buf, f)) continue;
        int rc = find_caves(s, ops, buf, f);
        if (rc == SIG_ERR_NO_CAVES) {
            s->found &= ~(1u << f);
            fail(s, rc, "not enough unused space near FS's %s", PATTERNS[f].name);
        } else if (rc) {
            free(buf);
            fail(s, rc, "%s", "reading FS's code failed");
            return rc;
        } else {
            uint8_t code[SIG_MAX_CAVES][16];
            if (sig_program(s, f, code, SIG_MAX_CAVES) < 0) {
                s->found &= ~(1u << f);
                fail(s, SIG_ERR_NOT_FOUND, "the code after FS's %s can't be moved", PATTERNS[f].name);
            }
        }
    }
    free(buf);
    if (!s->found && !s->result) fail(s, SIG_ERR_NOT_FOUND, "%s", "this FS has none of the code the patches change");
    snprintf(s->note, sizeof(s->note), "%s", s->why);
    return s->found ? 0 : s->result;
}

static int install_word(Sig *s, const SigOps *ops, int f) {
    uint8_t exp[4], rep[4];
    put32(exp, s->original[f]);
    put32(rep, sig_replacement(s, f));
    int id = -1;
    int rc = ops->install(ops->ctx, s->site[f], exp, rep, 4, false, &id);
    if (id >= 0) s->site_id[f] = id;
    if (rc) {
        if (s->site_id[f] >= 0 && !ops->remove(ops->ctx, s->site_id[f])) s->site_id[f] = -1;
        fail(s, rc, "patching the %s failed", PATTERNS[f].name);
        return rc;
    }
    s->on |= 1u << f;
    return 0;
}

static int remove_word(Sig *s, const SigOps *ops, int f) {
    if (s->site_id[f] >= 0) {
        int rc = ops->remove(ops->ctx, s->site_id[f]);
        if (rc) {
            fail(s, rc, "restoring the %s failed", PATTERNS[f].name);
            return rc;
        }
        s->site_id[f] = -1;
    }
    s->on &= ~(1u << f);
    return 0;
}

static int stage_program(Sig *s, const SigOps *ops, int f) {
    uint8_t code[SIG_MAX_CAVES][16];
    int n = sig_program(s, f, code, SIG_MAX_CAVES);
    if (n < 0) {
        fail(s, SIG_ERR_NO_CAVES, "the code for the %s doesn't fit", PATTERNS[f].name);
        return s->result;
    }
    static const uint8_t zero[16];
    int first = s->first_cave[f];
    for (int c = 0; c < n; c++) {
        int id = -1;
        int rc = ops->install(ops->ctx, s->caves[first + c], zero, code[c], 16, true, &id);
        if (id >= 0) s->cave_id[first + c] = id;
        if (rc) {
            for (int k = c; k >= 0; k--)
                if (s->cave_id[first + k] >= 0 && !ops->remove(ops->ctx, s->cave_id[first + k]))
                    s->cave_id[first + k] = -1;
            fail(s, rc, "writing the code for the %s failed", PATTERNS[f].name);
            return rc;
        }
    }
    s->staged |= 1u << f;
    return 0;
}

int sig_set(Sig *s, const SigOps *ops, uint32_t want) {
    s->result = 0;
    s->why[0] = 0;
    want &= s->found;
    int rc = 0;
    for (int f = SIG_SITES - 1; f >= 0; f--)
        if ((s->on & (1u << f)) && !(want & (1u << f)) && !(s->adopted & (1u << f)) &&
            (rc = remove_word(s, ops, f)))
            return rc;
    for (int f = 0; f < SIG_SITES; f++) {
        if (!(want & (1u << f)) || (s->on & (1u << f))) continue;
        if (program(s, f)->op && !(s->staged & (1u << f)) && (rc = stage_program(s, ops, f))) return rc;
        if ((rc = install_word(s, ops, f))) return rc;
    }
    return 0;
}

uint32_t sig_refresh(Sig *s, const SigOps *ops) {
    uint32_t changed = 0;
    for (int f = 0; f < SIG_SITES; f++) {
        const uint32_t bit = 1u << f;
        if (!(s->adopted & bit)) continue;
        uint32_t word;
        if (!read_word(ops, s->site[f], &word)) continue;
        uint64_t at[SIG_MAX_CAVES];
        const Around a = around(s, f);
        if (word == sig_replacement(s, f) &&
            (!program(s, f)->op || read_program(s, ops, program(s, f), &a, word, at)))
            continue;
        s->adopted &= ~bit;
        s->on &= ~bit;
        s->staged &= ~bit;
        if (word != s->original[f]) {
            s->found &= ~bit;
            snprintf(s->note, sizeof(s->note), "FS's %s was changed by something else", PATTERNS[f].name);
        }
        changed |= bit;
    }
    return changed;
}
