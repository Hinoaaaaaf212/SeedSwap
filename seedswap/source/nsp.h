// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "util.h"

enum { NSP_BASE, NSP_UPDATE, NSP_DLC, NSP_UNKNOWN };

#define NSP_APP_MAX 16

typedef struct {
    char path[320], file[256];
    char name[128], version[16];
    int64_t size;
    uint64_t title_id;
    int kind;
    int ncas, files, cnmts;
    bool ticket, cnmt, inspected, ok;
    bool with_update;
    char err[96];
    char container[8];
    /* Every META_APPLICATION title ID in this dump, when enumerated by
       nsp_app_ids(). app_n is 0 for update-only dumps and when the dump
       could not be opened; app_ids_tried caches both outcomes. */
    uint64_t app_ids[NSP_APP_MAX];
    int app_n;
    bool app_ids_tried;
} NspInfo;

int nsp_scan(NspInfo **out, int *cap);
void nsp_sort(NspInfo *out, int count);
bool nsp_is_dump(const char *file_name);
bool nsp_inspect(NspInfo *n);
int nsp_app_ids(NspInfo *n, const char *keys_path);
const char *nsp_kind_name(int kind);
void nsp_name_from_file(const char *file, char *out, size_t outn);
bool nsp_name_is_id(const char *s);
uint64_t nsp_base_id(uint64_t title_id);
