// SPDX-License-Identifier: GPL-2.0-only
// A .nup dump (nup.h) as a small package Add to HOME (home.h) can install: an .nsp with three NCAs stored in
// clear, as NSP Box makes them from an emulator snapshot. The Program NCA holds the newest tree's code as it is
// and a RomFS with one small file, the Control NCA a synthetic control.nacp and the HOME icons,
// the Meta NCA the content list. The game's files are not in it: an installed game reads them from its library
// copy, which kaiHEN's LayeredFS serves once the game is a host and that copy is switched in.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "stage.h"
#include "util.h"

// NUPKG_DIR (util.h): SS_ROOT/home-build

typedef struct {
    const char *name, *publisher;
    bool name_typed;
    const uint8_t *icon;
    size_t icon_size;
    uint64_t lookup_id;
    uint32_t store_languages;
} NupHomeStyle;

// Builds SD:/seedswap/home-build/<title id>.nsp from the .nup; out_path gets that path. The caller deletes the
// file when it is done with it. False with a sentence in err (nothing is left on the card).
// A typed name overrides each locale. A downloaded name fills missing titles. The store language mask
// is used only for the matching game when both NACP records lack a mask.
bool nupkg_build(const char *nup_path, const NupHomeStyle *style, char *out_path, size_t outn,
                 ProgressFn cb, char *err, size_t errn);
// A Control NCA in clear, made as nupkg_build makes its own, holding the files f (control.nacp, the icons) in its
// RomFS root, for program id: *out (malloc'd) is the whole NCA, its header in clear. False: not enough memory.
bool nupkg_control_nca(const StagePfsFile *f, int n, uint64_t id, uint8_t **out, size_t *size);
// A Program NCA in clear holding `code` (the game's ExeFS image) and a small RomFS note, for program_id: *out
// (malloc'd) is the whole NCA. False with err. home.c uses it to build a package from a library copy when the
// installed Program NCA is too big to copy.
bool nupkg_stub_program(const uint8_t *code, size_t code_n, uint64_t program_id, uint8_t **out, size_t *out_n,
                        char *err, size_t errn);

// ---- the sections of an NCA in clear, as nupkg_build makes them (also for Program NCAs home.c makes again)
#define NUPKG_IVFC_BLOCK 0x4000u
#define NUPKG_IVFC_LEVELS 6
// A RomFS image of a few files in its root folder (malloc'd, *size bytes), or NULL.
uint8_t *nupkg_small_romfs(const StagePfsFile *f, int n, size_t *size);
// A PFS0 section: its fs header and the SHA-256 block table that goes in front of the PFS0 (*head, malloc'd,
// padded to 0x200); *section_size: table and PFS0 padded to 0x200. False: not enough memory.
bool nupkg_pfs_head(const uint8_t *pfs, size_t size, uint8_t fs[0x200], uint8_t **head, size_t *head_size,
                    uint64_t *section_size);
// A RomFS section: a RomFS image of `size` bytes under its hash tree. Level i (0 = the top, 5 = the image) is at
// off[i] in the section, size[i] bytes, each level padded with zeros to a block; a level's 32-byte entries are
// the SHA-256 of the next level's blocks (the last one padded with zeros). total: the section's size.
typedef struct {
    uint64_t off[NUPKG_IVFC_LEVELS], size[NUPKG_IVFC_LEVELS], total;
} NupkgTree;
void nupkg_tree(uint64_t size, NupkgTree *t);
// Its fs header; master: the SHA-256 of level 0's block.
void nupkg_tree_fs(const NupkgTree *t, const uint8_t master[32], uint8_t fs[0x200]);
