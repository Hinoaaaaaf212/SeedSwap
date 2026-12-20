// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto.h"
#include "nup.h"
#include "pkg.h"
#include "platform.h"
#include "stage.h"
#include "wb.h"

/* Minimal SHA-256 (FIPS 180-4) so the host test links with zero OpenSSL dep. */
typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t used;
} TestSha256;

static uint32_t ror32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(uint32_t h[8], const uint8_t b[64]) {
    static const uint32_t K[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 |
               (uint32_t)b[i * 4 + 2] << 8 | (uint32_t)b[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t maj = (a & bb) ^ (a & c) ^ (bb & c);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void fsha256_init(FastSha256 *ctx) {
    TestSha256 *s = (TestSha256 *)ctx;
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u; s->h[2] = 0x3c6ef372u; s->h[3] = 0xa54ff53au;
    s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu; s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    s->len = 0;
    s->used = 0;
}

void fsha256_update(FastSha256 *ctx, const void *data, size_t n) {
    TestSha256 *s = (TestSha256 *)ctx;
    const uint8_t *p = data;
    s->len += n;
    while (n) {
        size_t take = 64 - s->used < n ? 64 - s->used : n;
        memcpy(s->buf + s->used, p, take);
        s->used += take; p += take; n -= take;
        if (s->used == 64) { sha_block(s->h, s->buf); s->used = 0; }
    }
}

void fsha256_final(FastSha256 *ctx, uint8_t out[32]) {
    TestSha256 *s = (TestSha256 *)ctx;
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80;
    fsha256_update(ctx, &pad, 1);
    pad = 0;
    while (s->used != 56) fsha256_update(ctx, &pad, 1);
    uint8_t lbuf[8];
    for (int i = 0; i < 8; i++) lbuf[i] = (uint8_t)(bits >> (56 - 8 * i));
    fsha256_update(ctx, lbuf, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)s->h[i];
    }
}

void fsha256(const void *data, size_t n, uint8_t out[32]) {
    FastSha256 c;
    fsha256_init(&c);
    fsha256_update(&c, data, n);
    fsha256_final(&c, out);
}

/* Minimal stubs for unused host symbols referenced by nup.c */
bool pkg_text_ok(const char *s, size_t n) { (void)s; return n > 0; }
void pkg_copy_text(char *out, size_t outn, const char *s, size_t n) {
    if (!outn) return;
    if (!s || !n) { out[0] = 0; return; }
    size_t k = n < outn - 1 ? n : outn - 1;
    memcpy(out, s, k);
    out[k] = 0;
}
int pkg_nacp_names(const uint8_t *nacp, size_t n, char *name, size_t namen, char *pub, size_t pubn) {
    (void)nacp; (void)n;
    if (name && namen) name[0] = 0;
    if (pub && pubn) pub[0] = 0;
    return 0;
}
bool stage_lz4_block(const uint8_t *src, size_t sn, uint8_t *dst, size_t dn) { (void)src; (void)sn; (void)dst; (void)dn; return false; }
void stage_missing_code(const bool have[4], const char *where, char *out, size_t outn) { (void)have; snprintf(out, outn, "%s missing code", where); }
void stage_exefs_free(StageExefs *x) {
    if (!x) return;
    free(x->game_npdm);
    for (int i = 0; i < x->count; i++) free(x->files[i].data);
    memset(x, 0, sizeof(*x));
}
uint64_t plat_ms(void) { return 0; }
const char *vfs_last_error(void) { return "stub"; }
int vfs_delete(VfsRoot r, const char *p) { (void)r; (void)p; return -1; }
int vfs_create(VfsRoot r, const char *p, int64_t s) { (void)r; (void)p; (void)s; return -1; }
VfsFile *vfs_open(VfsRoot r, const char *p, bool w) { (void)r; (void)p; (void)w; return NULL; }
int vfs_flush(VfsFile *f) { (void)f; return -1; }
void vfs_close(VfsFile *f) { (void)f; }
int64_t vfs_size(VfsFile *f) { (void)f; return -1; }
int wb_vfs_write(void *u, uint64_t o, const void *b, size_t n) { (void)u; (void)o; (void)b; (void)n; return -1; }
int wb_vfs_read(void *u, uint64_t o, void *b, size_t n) { (void)u; (void)o; (void)b; (void)n; return -1; }
Wb *wb_start(WbWriteFn w, void *u, WbErrFn e, size_t bs) { (void)w; (void)u; (void)e; (void)bs; return NULL; }
bool wb_write(Wb *w, uint64_t o, const void *b, size_t n) { (void)w; (void)o; (void)b; (void)n; return false; }
void wb_sample(Wb *w, uint64_t e, size_t l) { (void)w; (void)e; (void)l; }
bool wb_threaded(const Wb *w) { (void)w; return false; }
bool wb_failed(const Wb *w) { (void)w; return true; }
const char *wb_error(const Wb *w) { (void)w; return "stub"; }
bool wb_finish(Wb *w) { (void)w; return false; }
uint64_t wb_wait_ms(const Wb *w) { (void)w; return 0; }
int wb_check(const Wb *w, WbReadFn r, void *u, uint64_t *bad) { (void)w; (void)r; (void)u; (void)bad; return -1; }
int wb_samples(const Wb *w) { (void)w; return 0; }
void wb_free(Wb *w) { (void)w; }

/* In-memory NUP builder */
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

typedef struct { uint8_t *data; size_t len, cap; } Buf;
static void buf_grow(Buf *b, size_t need) {
    if (need <= b->cap) return;
    size_t nc = b->cap ? b->cap : 1024;
    while (nc < need) nc *= 2;
    b->data = realloc(b->data, nc);
    assert(b->data);
    b->cap = nc;
}
static void buf_push(Buf *b, const void *p, size_t n) { buf_grow(b, b->len + n); memcpy(b->data + b->len, p, n); b->len += n; }
static void buf_align(Buf *b, size_t to) {
    size_t rem = b->len % to;
    if (!rem) return;
    size_t add = to - rem;
    buf_grow(b, b->len + add);
    memset(b->data + b->len, 0, add);
    b->len += add;
}

typedef struct {
    uint64_t title_id;
    uint32_t root, exefs, romfs, version;
    uint8_t kind;
    Buf meta;
} PkgSpec;

typedef struct { uint32_t name_off, name_len, first_child, child_count; } DirSpec;
typedef struct { uint32_t name_off, name_len; uint64_t size, off, stored; uint8_t sha[32]; } FileSpec;

typedef struct {
    PkgSpec pkgs[16]; int npkgs;
    DirSpec dirs[256]; int ndirs;
    FileSpec files[128]; int nfiles;
    uint32_t children[512]; int nchildren;
    Buf pool;
    Buf blobs;
} Builder;

static uint32_t b_name(Builder *b, const char *s) {
    uint32_t off = (uint32_t)b->pool.len;
    if (s && *s) buf_push(&b->pool, s, strlen(s));
    return off;
}
static uint32_t b_dir(Builder *b, const char *name, const uint32_t *kids, int nkids) {
    uint32_t id = (uint32_t)b->ndirs++;
    b->dirs[id].name_off = b_name(b, name);
    b->dirs[id].name_len = name ? (uint32_t)strlen(name) : 0;
    b->dirs[id].first_child = (uint32_t)b->nchildren;
    b->dirs[id].child_count = (uint32_t)nkids;
    for (int i = 0; i < nkids; i++) b->children[b->nchildren++] = kids[i];
    return id;
}
static uint32_t b_file(Builder *b, const char *name, const void *data, size_t n) {
    uint32_t fi = (uint32_t)b->nfiles++;
    buf_align(&b->blobs, 16);
    b->files[fi].name_off = b_name(b, name);
    b->files[fi].name_len = (uint32_t)strlen(name);
    b->files[fi].size = n;
    b->files[fi].off = b->blobs.len; /* relative; patched on finish */
    b->files[fi].stored = n;
    if (n) {
        buf_push(&b->blobs, data, n);
        fsha256(data, n, b->files[fi].sha);
    } else {
        fsha256("", 0, b->files[fi].sha);
    }
    return fi;
}
static void b_tlv(Buf *m, uint16_t type, const void *val, uint32_t len) {
    uint8_t h[8] = {0};
    wr32(h, type);
    wr32(h + 4, len);
    buf_push(m, h, 8);
    if (len) buf_push(m, val, len);
}
static Buf b_finish(Builder *b) {
    Buf toc = {0};
    uint64_t dirs_off = 0x30 + 0x40ull * b->npkgs;
    uint64_t files_off = dirs_off + 0x18ull * b->ndirs;
    uint64_t kids_off = files_off + 0x50ull * b->nfiles;
    uint64_t pool_off = kids_off + 4ull * b->nchildren;
    uint64_t toc_sz = pool_off + b->pool.len;
    uint64_t blob_off = (0x80 + toc_sz + 15) & ~15ull;

    buf_grow(&toc, (size_t)toc_sz);
    memset(toc.data, 0, (size_t)toc_sz);
    toc.len = (size_t)toc_sz;
    memcpy(toc.data, "TOC\x01", 4);
    wr32(toc.data + 4, (uint32_t)b->npkgs);
    wr64(toc.data + 8, (uint64_t)b->ndirs);
    wr64(toc.data + 0x10, (uint64_t)b->nfiles);
    wr64(toc.data + 0x18, pool_off);
    wr64(toc.data + 0x20, b->pool.len);

    uint64_t meta_cur = blob_off + b->blobs.len;
    for (int i = 0; i < b->npkgs; i++) {
        uint8_t *r = toc.data + 0x30 + 0x40 * i;
        wr64(r, b->pkgs[i].title_id);
        wr32(r + 8, b->pkgs[i].root);
        wr32(r + 12, b->pkgs[i].exefs);
        wr32(r + 16, b->pkgs[i].romfs);
        wr32(r + 20, b->pkgs[i].version);
        r[24] = b->pkgs[i].kind;
        if (b->pkgs[i].meta.len) {
            wr64(r + 32, meta_cur);
            wr32(r + 40, (uint32_t)b->pkgs[i].meta.len);
            meta_cur += b->pkgs[i].meta.len;
        }
    }
    for (int i = 0; i < b->ndirs; i++) {
        uint8_t *r = toc.data + dirs_off + 0x18 * i;
        wr32(r, b->dirs[i].name_off);
        wr32(r + 4, b->dirs[i].name_len);
        wr32(r + 8, b->dirs[i].first_child);
        wr32(r + 12, b->dirs[i].child_count);
    }
    for (int i = 0; i < b->nfiles; i++) {
        uint8_t *r = toc.data + files_off + 0x50 * i;
        wr32(r, b->files[i].name_off);
        wr32(r + 4, b->files[i].name_len);
        wr64(r + 8, b->files[i].size);
        wr64(r + 16, b->files[i].size ? blob_off + b->files[i].off : 0);
        wr64(r + 24, b->files[i].stored);
        memcpy(r + 0x20, b->files[i].sha, 32);
    }
    for (int i = 0; i < b->nchildren; i++) wr32(toc.data + kids_off + 4 * i, b->children[i]);
    if (b->pool.len) memcpy(toc.data + pool_off, b->pool.data, b->pool.len);

    Buf out = {0};
    uint8_t hdr[0x80] = {0};
    memcpy(hdr, "NUP\x01", 4);
    wr32(hdr + 4, 0x80);
    wr64(hdr + 8, 0x80);
    wr64(hdr + 0x10, toc_sz);
    fsha256(toc.data, toc.len, hdr + 0x18);
    wr64(hdr + 0x38, blob_off);
    wr32(hdr + 0x48, (uint32_t)b->npkgs);
    buf_push(&out, hdr, 0x80);
    buf_push(&out, toc.data, toc.len);
    buf_align(&out, 16);
    if (b->blobs.len) buf_push(&out, b->blobs.data, b->blobs.len);
    for (int i = 0; i < b->npkgs; i++)
        if (b->pkgs[i].meta.len) buf_push(&out, b->pkgs[i].meta.data, b->pkgs[i].meta.len);
    wr64(out.data + 0x40, out.len);
    free(toc.data);
    return out;
}

static void b_free(Builder *b) {
    for (int i = 0; i < b->npkgs; i++) free(b->pkgs[i].meta.data);
    free(b->pool.data);
    free(b->blobs.data);
}

static int mem_read(void *user, uint64_t off, void *buf, size_t n) {
    Buf *b = user;
    if (off > b->len || n > b->len - off) return -1;
    memcpy(buf, b->data + off, n);
    return 0;
}
static int mem_write(void *user, uint64_t off, const void *buf, size_t n) {
    Buf *b = user;
    buf_grow(b, (size_t)off + n);
    memcpy(b->data + off, buf, n);
    if ((size_t)off + n > b->len) b->len = (size_t)off + n;
    return 0;
}

static Buf make_npdm(uint64_t tid, bool sw2) {
    size_t acid_hdr = sw2 ? 0x300 : 0x200;
    size_t acid_off = 0x80;
    size_t aci_off = acid_off + acid_hdr + 0x100;
    size_t total = aci_off + 0x40;
    Buf b = {0};
    buf_grow(&b, total);
    memset(b.data, 0, total);
    b.len = total;
    memcpy(b.data, "META", 4);
    wr32(b.data + 0x70, (uint32_t)aci_off);
    wr32(b.data + 0x74, 0x40);
    wr32(b.data + 0x78, (uint32_t)acid_off);
    wr32(b.data + 0x7c, (uint32_t)(acid_hdr + 0x100));
    memcpy(b.data + acid_off + acid_hdr, "ACID", 4);
    memcpy(b.data + aci_off, "ACI0", 4);
    wr64(b.data + aci_off + 0x10, tid);
    return b;
}

static bool romfs_find_file(const Buf *img, const char *want, const uint8_t **data_out, uint64_t *size_out) {
    uint64_t fh_off = rd64(img->data + 0x28);
    uint64_t fh_sz = rd64(img->data + 0x30);
    uint64_t fm_off = rd64(img->data + 0x38);
    uint64_t data_off = rd64(img->data + 0x48);
    uint32_t nfh = (uint32_t)(fh_sz / 4);
    for (uint32_t i = 0; i < nfh; i++) {
        uint32_t off = rd32(img->data + fh_off + 4 * i);
        while (off != 0xFFFFFFFFu) {
            const uint8_t *r = img->data + fm_off + off;
            uint32_t nl = rd32(r + 28);
            if (nl == strlen(want) && !memcmp(r + 32, want, nl)) {
                *data_out = img->data + data_off + rd64(r + 8);
                *size_out = rd64(r + 16);
                return true;
            }
            off = rd32(r + 24);
        }
    }
    return false;
}

static void test_xc3_sw2e_layout(void) {
    Builder b = {0};
    /* Pass 1: allocate dirs/files carefully using fixed file_base offset = total dirs.
       To keep indices simple, build dummy romfs & nested exefs with known ndirs=12. */
    const uint32_t D = 12;
    /* Reserve 0..11 manually by filling in order: */
    uint32_t f_dummy1 = b_file(&b, "dummy.bin", "HELLO", 5);
    uint32_t f_dummy2 = b_file(&b, "dummy.bin", "WORLD", 5);
    uint32_t f_dlc1 = b_file(&b, "bf3_dlc01.ard", "D1", 2);
    uint32_t f_dlc9 = b_file(&b, "bf3.ard", "REALGAME", 8);
    Buf npdm = make_npdm(0x040074F013262001ULL, true);
    uint32_t f_npdm = b_file(&b, "main.npdm", npdm.data, npdm.len);
    uint32_t f_main = b_file(&b, "main", "MAIN", 4);
    uint32_t f_rtld = b_file(&b, "rtld", "RTLD", 4);
    uint32_t f_sdk  = b_file(&b, "sdk", "SDK!", 4);
    free(npdm.data);

    uint32_t d_base_romfs_k[1] = {D + f_dummy1};
    uint32_t d_base_romfs = b_dir(&b, "romfs", d_base_romfs_k, 1); /* 0 */
    uint32_t d_base_k[1] = {d_base_romfs};
    uint32_t d_base = b_dir(&b, "", d_base_k, 1); /* 1 */

    uint32_t d_upd_exefs_k[4] = {D + f_npdm, D + f_main, D + f_rtld, D + f_sdk};
    uint32_t d_upd_exefs = b_dir(&b, "exefs", d_upd_exefs_k, 4); /* 2 */
    uint32_t d_upd_romfs_k[1] = {D + f_dummy2};
    uint32_t d_upd_romfs = b_dir(&b, "romfs", d_upd_romfs_k, 1); /* 3 */
    uint32_t d_upd_1_k[2] = {d_upd_exefs, d_upd_romfs};
    uint32_t d_upd_1 = b_dir(&b, "1", d_upd_1_k, 2); /* 4 */
    uint32_t d_upd_prog_k[1] = {d_upd_1};
    uint32_t d_upd_prog = b_dir(&b, "program", d_upd_prog_k, 1); /* 5 */
    uint32_t d_upd_k[1] = {d_upd_prog};
    uint32_t d_upd = b_dir(&b, "", d_upd_k, 1); /* 6 */

    uint32_t d_dlc1_romfs_k[1] = {D + f_dlc1};
    uint32_t d_dlc1_romfs = b_dir(&b, "romfs", d_dlc1_romfs_k, 1); /* 7 */
    uint32_t d_dlc1_k[1] = {d_dlc1_romfs};
    uint32_t d_dlc1 = b_dir(&b, "", d_dlc1_k, 1); /* 8 */

    uint32_t d_dlc9_romfs_k[1] = {D + f_dlc9};
    uint32_t d_dlc9_romfs = b_dir(&b, "romfs", d_dlc9_romfs_k, 1); /* 9 */
    uint32_t d_dlc9_k[1] = {d_dlc9_romfs};
    uint32_t d_dlc9 = b_dir(&b, "", d_dlc9_k, 1); /* 10 */

    /* Extra empty dir to match D=12 */
    (void)b_dir(&b, "unused", NULL, 0); /* 11 */
    assert((uint32_t)b.ndirs == D);

    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013262000ULL, d_base, NUP_NONE, d_base_romfs, 0, 0, {0}};
    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013262800ULL, d_upd, NUP_NONE, NUP_NONE, 786432, 1, {0}};
    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013263001ULL, d_dlc1, NUP_NONE, d_dlc1_romfs, 1, 2, {0}};
    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013263009ULL, d_dlc9, NUP_NONE, d_dlc9_romfs, 5, 2, {0}};
    b_tlv(&b.pkgs[1].meta, 4, "3.0.0", 5);
    b_tlv(&b.pkgs[1].meta, 5, "Xenoblade Chronicles 3 - Nintendo Switch 2 Edition", 50);

    Buf img = b_finish(&b);
    char err[256] = "";
    Nup *n = nup_open(mem_read, &img, img.len, err, sizeof(err));
    assert(n && err[0] == 0);
    assert(nup_newest(n)->title_id == 0x040074F013262001ULL);
    assert(nup_addon_count(n) == 2);
    assert(nup_addon(n, 0)->title_id == 0x010074F013263001ULL);
    assert(nup_addon(n, 1)->title_id == 0x010074F013263009ULL);

    StageExefs ex = {0};
    assert(nup_exefs(n, nup_newest(n), 0x040074F013262001ULL, &ex, err, sizeof(err)));
    stage_exefs_free(&ex);

    Buf rom = {0};
    uint8_t sha[32];
    assert(nup_romfs_write(n, nup_newest(n), mem_write, &rom, 0, sha, NULL, NULL, err, sizeof(err)));
    const uint8_t *fd = NULL; uint64_t fs = 0;
    assert(romfs_find_file(&rom, "dummy.bin", &fd, &fs) && fs == 5 && !memcmp(fd, "WORLD", 5));

    char ver[32] = "", title[128] = "";
    nup_display_version(n, ver, sizeof(ver));
    nup_name(n, title, sizeof(title));
    assert(!strcmp(ver, "3.0.0"));
    assert(!strcmp(title, "Xenoblade Chronicles 3 - Nintendo Switch 2 Edition"));

    free(rom.data);
    nup_close(n);
    free(img.data);
    b_free(&b);
    puts("PASS: xc3_sw2e_layout");
}

static void test_layered_romfs_and_recovery(void) {
    Builder b = {0};
    const uint32_t D = 8;
    uint32_t fa = b_file(&b, "a.bin", "AAA", 3);
    uint32_t fs0 = b_file(&b, "shared.bin", "BASE", 4);
    uint32_t fb = b_file(&b, "b.bin", "BBB", 3);
    uint32_t fs1 = b_file(&b, "shared.bin", "UPD1", 4);
    uint32_t fc = b_file(&b, "c.bin", "CCC", 3);
    uint32_t fs2 = b_file(&b, "shared.bin", "EMB2", 4);
    Buf npdm = make_npdm(0x0400123400000001ULL, true);
    uint32_t fn = b_file(&b, "main.npdm", npdm.data, npdm.len);
    uint32_t fm = b_file(&b, "main", "MAIN", 4);
    uint32_t fr = b_file(&b, "rtld", "RTLD", 4);
    uint32_t fk = b_file(&b, "sdk", "SDK!", 4);
    free(npdm.data);

    uint32_t base_r_k[2] = {D + fa, D + fs0};
    uint32_t base_r = b_dir(&b, "romfs", base_r_k, 2); /* 0 */
    uint32_t base_k[1] = {base_r};
    uint32_t base_d = b_dir(&b, "", base_k, 1); /* 1 */

    uint32_t upd_r_k[2] = {D + fb, D + fs1};
    uint32_t upd_r = b_dir(&b, "romfs", upd_r_k, 2); /* 2 */
    uint32_t emb_e_k[4] = {D + fn, D + fm, D + fr, D + fk};
    uint32_t emb_e = b_dir(&b, "exefs", emb_e_k, 4); /* 3 */
    uint32_t emb_r_k[2] = {D + fc, D + fs2};
    uint32_t emb_r = b_dir(&b, "romfs", emb_r_k, 2); /* 4 */
    uint32_t p1_k[2] = {emb_e, emb_r};
    uint32_t p1 = b_dir(&b, "1", p1_k, 2); /* 5 */
    uint32_t pr_k[1] = {p1};
    uint32_t pr = b_dir(&b, "program", pr_k, 1); /* 6 */
    uint32_t upd_k[2] = {upd_r, pr};
    uint32_t upd_d = b_dir(&b, "", upd_k, 2); /* 7 */
    assert((uint32_t)b.ndirs == D);

    b.pkgs[b.npkgs++] = (PkgSpec){0x0100123400000000ULL, base_d, NUP_NONE, base_r, 0, 0, {0}};
    b.pkgs[b.npkgs++] = (PkgSpec){0x0100123400000800ULL, upd_d, NUP_NONE, upd_r, 65536, 1, {0}};

    Buf img = b_finish(&b);
    char err[256] = "";
    Nup *n = nup_open(mem_read, &img, img.len, err, sizeof(err));
    assert(n && err[0] == 0);
    Buf rom = {0};
    uint8_t sha[32];
    assert(nup_romfs_write(n, nup_newest(n), mem_write, &rom, 0, sha, NULL, NULL, err, sizeof(err)));
    const uint8_t *fd = NULL; uint64_t fs = 0;
    assert(romfs_find_file(&rom, "a.bin", &fd, &fs) && !memcmp(fd, "AAA", 3));
    assert(romfs_find_file(&rom, "b.bin", &fd, &fs) && !memcmp(fd, "BBB", 3));
    assert(romfs_find_file(&rom, "c.bin", &fd, &fs) && !memcmp(fd, "CCC", 3));
    assert(romfs_find_file(&rom, "shared.bin", &fd, &fs) && !memcmp(fd, "EMB2", 4));
    free(rom.data);
    nup_close(n);
    free(img.data);

    /* Now test recovery when exefs_dir already points directly to program/1/exefs and romfs_dir == NUP_NONE */
    b.pkgs[1].exefs = emb_e;
    b.pkgs[1].romfs = NUP_NONE;
    img = b_finish(&b);
    n = nup_open(mem_read, &img, img.len, err, sizeof(err));
    assert(n && err[0] == 0);
    assert(nup_newest(n)->embedded_romfs == emb_r);
    rom = (Buf){0};
    assert(nup_romfs_write(n, nup_newest(n), mem_write, &rom, 0, sha, NULL, NULL, err, sizeof(err)));
    assert(romfs_find_file(&rom, "c.bin", &fd, &fs) && !memcmp(fd, "CCC", 3));
    free(rom.data);
    nup_close(n);
    free(img.data);
    b_free(&b);
    puts("PASS: layered_romfs_and_recovery");
}

static void test_dag_cycle_and_depth(void) {
    /* Shared subtree DAG: root -> {a, b}, a -> shared, b -> shared, shared -> file.bin */
    {
        Builder b = {0};
        const uint32_t D = 4;
        uint32_t ff = b_file(&b, "file.bin", "OK", 2);
        uint32_t sh_k[1] = {D + ff};
        uint32_t sh = b_dir(&b, "shared", sh_k, 1); /* 0 */
        uint32_t da_k[1] = {sh};
        uint32_t da = b_dir(&b, "a", da_k, 1); /* 1 */
        uint32_t db_k[1] = {sh};
        uint32_t db = b_dir(&b, "b", db_k, 1); /* 2 */
        uint32_t dr_k[2] = {da, db};
        uint32_t dr = b_dir(&b, "", dr_k, 2); /* 3 */
        b.pkgs[b.npkgs++] = (PkgSpec){0x0100000000010000ULL, dr, NUP_NONE, dr, 0, 0, {0}};
        Buf img = b_finish(&b);
        char err[256] = "";
        Nup *n = nup_open(mem_read, &img, img.len, err, sizeof(err));
        assert(n && err[0] == 0);
        Buf rom = {0};
        uint8_t sha[32];
        assert(nup_romfs_write(n, nup_newest(n), mem_write, &rom, 0, sha, NULL, NULL, err, sizeof(err)));
        free(rom.data);
        nup_close(n);
        free(img.data);
        b_free(&b);
    }
    /* Cycle: 0 -> 1 -> 0 */
    {
        Builder b = {0};
        uint32_t k0[1] = {1}, k1[1] = {0};
        b_dir(&b, "d0", k0, 1);
        b_dir(&b, "d1", k1, 1);
        b.pkgs[b.npkgs++] = (PkgSpec){0x0100000000010000ULL, 0, NUP_NONE, 0, 0, 0, {0}};
        Buf img = b_finish(&b);
        char err[256] = "";
        assert(!nup_open(mem_read, &img, img.len, err, sizeof(err)));
        free(img.data);
        b_free(&b);
    }
    /* Depth > 128 rejected */
    {
        Builder b = {0};
        for (uint32_t i = 0; i < 129; i++) {
            uint32_t next = i + 1;
            b_dir(&b, "d", i < 128 ? &next : NULL, i < 128 ? 1 : 0);
        }
        b.pkgs[b.npkgs++] = (PkgSpec){0x0100000000010000ULL, 0, NUP_NONE, 0, 0, 0, {0}};
        Buf img = b_finish(&b);
        char err[256] = "";
        assert(!nup_open(mem_read, &img, img.len, err, sizeof(err)));
        free(img.data);
        b_free(&b);
    }
    puts("PASS: dag_cycle_and_depth");
}

static void test_addon_dedup_and_shifted_meta(void) {
    Builder b = {0};
    const uint32_t D = 3;
    uint32_t f1 = b_file(&b, "old.bin", "OLD", 3);
    uint32_t f2 = b_file(&b, "new.bin", "NEW", 3);
    uint32_t k1[1] = {D + f1};
    uint32_t r1 = b_dir(&b, "romfs", k1, 1); /* 0 */
    uint32_t k2[1] = {D + f2};
    uint32_t r2 = b_dir(&b, "romfs", k2, 1); /* 1 */
    uint32_t empty = b_dir(&b, "", NULL, 0); /* 2 */

    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013262000ULL, empty, NUP_NONE, r2, 0, 0, {0}};
    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013263001ULL, r1, NUP_NONE, r1, 1, 2, {0}};
    b.pkgs[b.npkgs++] = (PkgSpec){0x010074F013263001ULL, r2, NUP_NONE, r2, 65536, 2, {0}};
    /* Zero-based / shifted TLV layout on base */
    b_tlv(&b.pkgs[0].meta, 0, "META", 4);
    b_tlv(&b.pkgs[0].meta, 3, "1.2.3", 5);
    b_tlv(&b.pkgs[0].meta, 4, "Shifted Title", 13);

    Buf img = b_finish(&b);
    char err[256] = "";
    Nup *n = nup_open(mem_read, &img, img.len, err, sizeof(err));
    assert(n && err[0] == 0);
    assert(nup_addon_count(n) == 1);
    assert(nup_addon(n, 0)->version == 65536);

    char ver[32] = "", title[64] = "";
    nup_display_version(n, ver, sizeof(ver));
    nup_name(n, title, sizeof(title));
    assert(!strcmp(ver, "1.2.3"));
    assert(!strcmp(title, "Shifted Title"));

    nup_close(n);
    free(img.data);
    b_free(&b);
    puts("PASS: addon_dedup_and_shifted_meta");
}

int main(void) {
    test_xc3_sw2e_layout();
    test_layered_romfs_and_recovery();
    test_dag_cycle_and_depth();
    test_addon_dedup_and_shifted_meta();
    puts("ALL NUP TESTS PASSED");
    return 0;
}
