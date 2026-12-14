// SPDX-License-Identifier: GPL-2.0-only
#include "slim.h"

#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool slim_is_name(const char *path) {
    size_t n = path ? strlen(path) : 0;
    return n > 5 && !strcmp(path + n - 5, ".slim");
}

static bool get(VfsFile *f, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read(f, (int64_t)off, buf, n, &got) == 0 && got == n;
}

Slim *slim_open(VfsFile *f, char *err, size_t errn) {
    uint8_t h[24];
    int64_t fsize = vfs_size(f);
    if (fsize < 24 || !get(f, 0, h, sizeof(h)) || memcmp(h, SLIM_MAGIC, 8)) {
        snprintf(err, errn, "This isn't a slim package made by seedswap-pc.");
        return NULL;
    }
    uint64_t size = get64(h + 8);
    uint32_t count = get32(h + 16);
    if (!count || count > SLIM_MAX_RANGES) {
        snprintf(err, errn, "The slim package's table is damaged.");
        return NULL;
    }
    Slim *s = calloc(1, sizeof(*s));
    uint8_t *t = malloc((size_t)count * 16);
    if (s) s->r = calloc(count, sizeof(SlimRange));
    if (!s || !t || !s->r || !get(f, 24, t, (size_t)count * 16)) {
        snprintf(err, errn, "The slim package's table can't be read.");
        free(t);
        slim_close(s);
        return NULL;
    }
    uint64_t at = 24 + (uint64_t)count * 16, end = 0;
    for (uint32_t i = 0; i < count; i++) {
        SlimRange *r = &s->r[i];
        r->off = get64(t + 16 * i);
        r->len = get64(t + 16 * i + 8);
        r->at = at;
        if (r->off < end || !r->len || r->off + r->len > size || r->off + r->len < r->off) {
            snprintf(err, errn, "The slim package's table is damaged.");
            free(t);
            slim_close(s);
            return NULL;
        }
        end = r->off + r->len;
        at += r->len;
    }
    free(t);
    if (at != (uint64_t)fsize) {
        snprintf(err, errn, "The slim package is %lld bytes; its table says %llu. The copy was probably cut short.",
                 (long long)fsize, (unsigned long long)at);
        slim_close(s);
        return NULL;
    }
    s->f = f;
    s->size = size;
    s->count = (int)count;
    return s;
}

static int first_after(const Slim *s, uint64_t off) {
    int lo = 0, hi = s->count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s->r[mid].off + s->r[mid].len <= off) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int slim_read(void *user, uint64_t off, void *buf, size_t n) {
    Slim *s = user;
    uint8_t *out = buf;
    const uint64_t end = off + n;
    int i = first_after(s, off);
    if (i >= s->count || s->r[i].off >= end) {
        app_log("slim: a read at %llu (%zu bytes) falls in a part the slim package left out",
                (unsigned long long)off, n);
        return -1;
    }
    while (off < end) {
        if (i >= s->count || s->r[i].off >= end) {
            memset(out, 0, (size_t)(end - off));
            break;
        }
        const SlimRange *r = &s->r[i];
        if (r->off > off) {
            memset(out, 0, (size_t)(r->off - off));
            out += r->off - off;
            off = r->off;
        }
        size_t k = r->off + r->len < end ? (size_t)(r->off + r->len - off) : (size_t)(end - off);
        if (!get(s->f, r->at + (off - r->off), out, k)) return -1;
        out += k;
        off += k;
        i++;
    }
    return 0;
}

void slim_close(Slim *s) {
    if (!s) return;
    free(s->r);
    free(s);
}
