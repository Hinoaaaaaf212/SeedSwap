// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "model.h"

#ifndef SEEDSWAP_VERSION
#define SEEDSWAP_VERSION "dev"
#endif

void ui_init(void);
Library *ui_library(void);
const char *ui_keys_path(void);
bool ui_input(uint64_t down);
void ui_draw(void);
void ui_exit(void);
