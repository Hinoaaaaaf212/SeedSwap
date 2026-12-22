// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform.h"
#include "util.h"

#define UPDATE_URL "https://api.github.com/repos/Hinoaaaaaf212/SeedSwap/releases/latest"
#define UPDATE_FILE "seedswap.nro"
#define UPDATE_DEFAULT_PATH "/switch/" UPDATE_FILE

typedef struct {
    char version[32];
    char url[512];
    int64_t size;
    uint8_t sha256[32];
    char *notes;
} UpdateInfo;

int update_compare(const char *a, const char *b);
bool update_parse(const void *json, size_t n, UpdateInfo *u, char *err, size_t errn);
bool update_check(UpdateInfo *u, HttpsProgressFn progress, void *user, char *err, size_t errn);
void update_free(UpdateInfo *u);
void update_path(char *out, size_t n);
bool update_install(const UpdateInfo *u, const char *path, HttpsProgressFn progress, void *user, ProgressFn write,
                    char *err, size_t errn);
