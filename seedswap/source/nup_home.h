// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "home.h"
#include "model.h"
#include "nupkg.h"
#include "util.h"

bool nup_home_install_file(Library *L, const char *nup_path, HomeWhere where, const char *keys_path,
                           const NupHomeStyle *ov, ProgressFn cb, HomeInstall *out, char *err, size_t errn);
