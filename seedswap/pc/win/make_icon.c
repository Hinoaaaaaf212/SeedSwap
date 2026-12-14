// SPDX-License-Identifier: GPL-2.0-only
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_DDS
#define STBI_NO_PVR
#define STBI_NO_PKM
#define STBI_NO_QOI
#define STBI_NO_EXT
#define STBI_NO_THREAD_LOCALS
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../source/vendor/stb_image.h"
#include "../../source/vendor/stb_image_write.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *stbi_load_from_file_wrap(const char *path, int *w, int *h, int *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = malloc((size_t)sz);
    if (!d || fread(d, 1, (size_t)sz, f) != (size_t)sz) return NULL;
    fclose(f);
    return stbi_load_from_memory(d, (int)sz, w, h, n, 4);
}

typedef struct { unsigned char *d; int n, cap; } Buf;
static void put(void *ctx, void *data, int size) {
    Buf *b = ctx;
    if (b->n + size > b->cap) { b->cap = (b->n + size) * 2; b->d = realloc(b->d, (size_t)b->cap); }
    memcpy(b->d + b->n, data, (size_t)size);
    b->n += size;
}
static void le(unsigned char *p, unsigned v, int n) { for (int i = 0; i < n; i++) p[i] = (unsigned char)(v >> (8 * i)); }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    int w, h, n;
    unsigned char *src = stbi_load_from_file_wrap(argv[1], &w, &h, &n);
    if (!src) return 1;
    const int cx = 128, cy = 92, half = 80;
    static const int sizes[] = {256, 64, 48, 32, 16};
    enum { N = 5 };
    Buf png[N];
    for (int k = 0; k < N; k++) {
        int s = sizes[k];
        unsigned char *px = calloc((size_t)s * s, 4);
        for (int y = 0; y < s; y++)
            for (int x = 0; x < s; x++) {
                double x0 = cx - half + (double)x * 2 * half / s, x1 = cx - half + (double)(x + 1) * 2 * half / s;
                double y0 = cy - half + (double)y * 2 * half / s, y1 = cy - half + (double)(y + 1) * 2 * half / s;
                double acc[3] = {0, 0, 0}, wsum = 0;
                for (int yy = (int)y0; yy < (int)ceil(y1); yy++)
                    for (int xx = (int)x0; xx < (int)ceil(x1); xx++) {
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        const unsigned char *p = src + ((size_t)yy * w + xx) * 4;
                        for (int c = 0; c < 3; c++) acc[c] += p[c];
                        wsum += 1;
                    }
                double r = s / 2.0, dx = x + 0.5 - r, dy = y + 0.5 - r;
                double cov = r - sqrt(dx * dx + dy * dy) + 0.5;
                cov = cov < 0 ? 0 : cov > 1 ? 1 : cov;
                unsigned char *o = px + ((size_t)y * s + x) * 4;
                for (int c = 0; c < 3; c++) o[c] = wsum ? (unsigned char)(acc[c] / wsum + 0.5) : 0;
                o[3] = (unsigned char)(cov * 255 + 0.5);
            }
        png[k] = (Buf){0};
        stbi_write_png_to_func(put, &png[k], s, s, 4, px, s * 4);
        free(px);
    }
    FILE *f = fopen(argv[2], "wb");
    if (!f) return 1;
    unsigned char hdr[6 + 16 * N] = {0};
    le(hdr + 2, 1, 2);
    le(hdr + 4, N, 2);
    unsigned off = 6 + 16 * N;
    for (int k = 0; k < N; k++) {
        unsigned char *e = hdr + 6 + 16 * k;
        e[0] = e[1] = (unsigned char)(sizes[k] >= 256 ? 0 : sizes[k]);
        le(e + 4, 1, 2);
        le(e + 6, 32, 2);
        le(e + 8, (unsigned)png[k].n, 4);
        le(e + 12, off, 4);
        off += (unsigned)png[k].n;
    }
    fwrite(hdr, 1, sizeof(hdr), f);
    for (int k = 0; k < N; k++) fwrite(png[k].d, 1, (size_t)png[k].n, f);
    fclose(f);
    return 0;
}
