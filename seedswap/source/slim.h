// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform.h"


#define SLIM_MAGIC "SSSLIM01"
#define SLIM_MAX_RANGES 4096

typedef struct {
    uint64_t off, len, at;
} SlimRange;

typedef struct {
    VfsFile *f;
    uint64_t size;
    SlimRange *r;
    int count;
} Slim;

bool slim_is_name(const char *path);
Slim *slim_open(VfsFile *f, char *err, size_t errn);
int slim_read(void *user, uint64_t off, void *buf, size_t n);
void slim_close(Slim *s);
