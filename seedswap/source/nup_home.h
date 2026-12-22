// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "convert.h"
#include "home.h"
#include "nupkg.h"

bool nup_home_can(const ConvertPlan *plan);
uint64_t nup_home_bytes(const ConvertPlan *plan);
bool nup_home_install(Library *L, ConvertPlan *plan, HomeWhere where, const char *keys_path, const NupHomeStyle *style,
                      ProgressFn cb, HomeInstall *out, char *err, size_t errn);
