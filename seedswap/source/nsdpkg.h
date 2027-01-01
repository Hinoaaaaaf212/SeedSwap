// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pkg.h"
#include "util.h"

// An .nsd as a package of plain NCAs, with the game and its newest update as one record.

bool nsd_is_name(const char *path);

typedef struct {
    uint64_t app_id, addon_id;
    uint32_t version, addon_version;
    bool game, update;
    int addons, contents;
} NsdInfo;

bool nsdpkg_info(PkgReadFn read, void *user, uint64_t size, NsdInfo *out, char *err, size_t errn);

bool nsdpkg_open(Pkg *p, char *err, size_t errn);
void nsdpkg_close(NsdPkg *d);

bool nsdpkg_prepare(NsdPkg *d, int entry, char *err, size_t errn);

// A game's files are too big to read twice, so their hash tables are made while the content is copied. Until then those
// tables read as zeros.
bool nsdpkg_hash_begin(Nca *n);
bool nsdpkg_hash_feed(Nca *n, uint64_t off, const void *data, size_t size);
bool nsdpkg_hash_end(Nca *n, uint8_t h[0xc00], char *err, size_t errn);
bool nsdpkg_hash_piece(const Nca *n, int i, uint64_t *off, const void **data, size_t *size);
void nsdpkg_release(Nca *n);
bool nsdpkg_hash_all(Nca *n, ProgressFn cb, char *err, size_t errn);
