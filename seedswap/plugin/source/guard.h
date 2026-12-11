// SPDX-License-Identifier: GPL-2.0-only
// The applet guard (kaiHEN issue 41): while any RomFS mod is mounted, LayeredFS's hook runs for every RomFS open
// on the console, and library applets (software keyboard, error, controller support) and the HOME menu freeze in
// it. LayeredFS hooks FS's three RomFS opens; this makes FS skip the hook when the opened RomFS belongs to a system
// program. All access to FS goes through AgOps, so the host test can run the same code.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AG_SITES = 3, AG_CHECK_CAVES = 5, AG_CAVES = AG_SITES + AG_CHECK_CAVES };

typedef enum {
    AG_OK,
    AG_UNKNOWN_FS,      // no plan for this FS
    AG_NOT_HOOKED,      // LayeredFS's hooks aren't there (it's off, or another kaiHEN hooks elsewhere)
    AG_CHANGED,         // the code at a site isn't what it should be
    AG_NO_ROOM,
    AG_READ_FAILED,
    AG_INSTALL_FAILED,
    AG_REMOVE_FAILED,
} AgStatus;

// id: the ops' own number for an installed patch, -1 for none. staging: the bytes outlive the RO session.
typedef struct {
    int (*read)(uint64_t address, void *out, size_t size);
    int (*install)(uint64_t address, const void *expected, const void *replacement, size_t size, bool staging,
                   int *id);
    int (*remove)(int id);
    // Caves another patch of this plugin has chosen, filled or not: never used here.
    const uint64_t *avoid;
    int navoid;
} AgOps;

typedef struct {
    bool located, caves_in;
    uint64_t base;
    uint64_t site[AG_SITES];
    uint32_t original[AG_SITES], detour[AG_SITES];
    uint64_t cave[AG_CAVES];
    uint32_t code[AG_CAVES][4];
    int id[AG_SITES];   // -1: not installed
    int result;         // the ops' last failure
} Ag;

void ag_init(Ag *ag);
AgStatus ag_on(Ag *ag, const AgOps *ops, uint64_t base, uint64_t size);
AgStatus ag_off(Ag *ag, const AgOps *ops);
int ag_installed(const Ag *ag);   // sites on
const char *ag_name(AgStatus status);
