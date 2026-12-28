// SPDX-License-Identifier: GPL-2.0-only
#include "stand.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vfs_raw.h"

extern const uint8_t seedswap_standin_nso[], seedswap_standin_nso_end[];

static const char MAGIC[16] = "NX2STANDIN-SAC1";
#define STAND_NAMES 192

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static const uint8_t *sac(const uint8_t *npdm, size_t n, uint32_t *size) {
    *size = 0;
    if (!npdm || n < 0x80 || memcmp(npdm, "META", 4)) return NULL;
    uint32_t aci = rd32(npdm + 0x70), aci_size = rd32(npdm + 0x74);
    if (aci_size < 0x40 || (uint64_t)aci + aci_size > n || memcmp(npdm + aci, "ACI0", 4)) return NULL;
    uint32_t at = rd32(npdm + aci + 0x28), len = rd32(npdm + aci + 0x2c);
    if ((uint64_t)at + len > aci_size) return NULL;
    *size = len;
    return npdm + aci + at;
}

static bool sac_has(const uint8_t *r, uint32_t n, const uint8_t *entry) {
    uint32_t want = (entry[0] & 7) + 1;
    for (uint32_t at = 0; at < n;) {
        uint32_t len = (r[at] & 7) + 1;
        if (at + 1 + len > n) break;
        if (!(r[at] & 0x80) && len == want && !memcmp(r + at + 1, entry + 1, len)) return true;
        at += 1 + len;
    }
    return false;
}

static bool other_form(const uint8_t *r, uint32_t n, const char *name) {
    size_t stem = strcspn(name, ":");
    for (uint32_t at = 0; at < n;) {
        uint32_t len = (r[at] & 7) + 1;
        if (at + 1 + len > n) break;
        const char *e = (const char *)r + at + 1;
        if (!(r[at] & 0x80) && len >= stem && !memcmp(e, name, stem) && (len == stem || e[stem] == ':')) return true;
        at += 1 + len;
    }
    return false;
}

int stand_missing(const uint8_t *game, size_t gn, const uint8_t *run, size_t rn, char *names, size_t namesn) {
    uint32_t gs, rs;
    const uint8_t *g = sac(game, gn, &gs), *r = sac(run, rn, &rs);
    if (names && namesn) names[0] = 0;
    if (!g || !r) return 0;
    int count = 0;
    for (uint32_t at = 0; at < gs;) {
        uint32_t len = (g[at] & 7) + 1;
        if (at + 1 + len > gs) break;
        char name[9];
        snprintf(name, sizeof(name), "%.*s", (int)len, (const char *)g + at + 1);
        if (!(g[at] & 0x80) && !sac_has(r, rs, g + at) && strncmp(name, "jit", 3) && !other_form(r, rs, name)) {
            count++;
            if (names && strlen(names) + len + 3 < namesn)
                snprintf(names + strlen(names), namesn - strlen(names), "%s%s", names[0] ? ", " : "", name);
        }
        at += 1 + len;
    }
    return count;
}

static uint8_t *module_for(const uint8_t *run, size_t rn, size_t *out_n) {
    size_t n = (size_t)(seedswap_standin_nso_end - seedswap_standin_nso);
    uint8_t *m = malloc(n);
    if (!m) return NULL;
    memcpy(m, seedswap_standin_nso, n);
    uint8_t *list = NULL;
    for (size_t k = 0x100; k + 16 + 8 + STAND_NAMES * 8 <= n && !list; k++)
        if (!memcmp(m + k, MAGIC, 16)) list = m + k + 16;
    if (!list) {
        free(m);
        return NULL;
    }
    memset(list, 0, 8 + STAND_NAMES * 8);
    uint32_t rs, count = 0;
    const uint8_t *r = sac(run, rn, &rs);
    for (uint32_t at = 0; r && at < rs && count < STAND_NAMES;) {
        uint32_t len = (r[at] & 7) + 1;
        if (at + 1 + len > rs) break;
        if (!(r[at] & 0x80)) memcpy(list + 8 + 8 * count++, r + at + 1, len);
        at += 1 + len;
    }
    memcpy(list, &count, 4);
    *out_n = n;
    return m;
}

static bool mark_read(const char *dir, char *module, size_t mn, char *owners, size_t on) {
    char p[200];
    snprintf(p, sizeof(p), "%s/" STAND_MARK, dir);
    char *t = read_text(VFS_SD, p, 1024);
    module[0] = owners[0] = 0;
    if (!t) return false;
    for (const char *l = t; *l;) {
        const char *eol = strchr(l, '\n');
        size_t len = eol ? (size_t)(eol - l) : strlen(l);
        if (len > 7 && !strncmp(l, "module=", 7)) snprintf(module, mn, "%.*s", (int)(len - 7), l + 7);
        else if (len > 6 && !strncmp(l, "owner=", 6) && strlen(owners) + len < on)
            snprintf(owners + strlen(owners), on - strlen(owners), "%.*s\n", (int)(len - 6), l + 6);
        l = eol ? eol + 1 : l + len;
    }
    free(t);
    return module[0] != 0;
}

static bool owner_in(const char *owners, const char *owner) {
    size_t n = strlen(owner);
    for (const char *l = owners; *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l))
        if (!strncmp(l, owner, n) && l[n] == '\n') return true;
    return false;
}

static void owner_drop(char *owners, const char *owner) {
    char kept[256] = "";
    size_t n = strlen(owner);
    for (const char *l = owners; *l;) {
        const char *eol = strchr(l, '\n');
        size_t len = eol ? (size_t)(eol - l) : strlen(l);
        if (len && !(len == n && !strncmp(l, owner, n)) && strlen(kept) + len + 2 < sizeof(kept))
            snprintf(kept + strlen(kept), sizeof(kept) - strlen(kept), "%.*s\n", (int)len, l);
        l = eol ? eol + 1 : l + len;
    }
    strcpy(owners, kept);
}

static bool is_standin_file(const char *path) {
    bool is_dir = false;
    int64_t sz = 0;
    if (pvfs_stat(VFS_SD, path, &is_dir, &sz) != 0 || is_dir || sz < 0x100 || sz > 65536) return false;
    PVfsFile *f = pvfs_open(VFS_SD, path, false);
    if (!f) return false;
    uint8_t *buf = malloc((size_t)sz);
    size_t got = 0;
    bool ok = buf && pvfs_read(f, 0, buf, (size_t)sz, &got) == 0 && got == (size_t)sz;
    pvfs_close(f);
    bool match = false;
    if (ok) {
        static const char PREFIX[] = "NX2STANDIN-";
        for (size_t k = 0; k + (sizeof(PREFIX) - 1) <= got; k++) {
            if (!memcmp(buf + k, PREFIX, sizeof(PREFIX) - 1)) {
                match = true;
                break;
            }
        }
    }
    free(buf);
    return match;
}

static void remove_module(const char *dir, const char *module) {
    char p[200], folder[176];
    snprintf(folder, sizeof(folder), "%s/exefs", dir);
    snprintf(p, sizeof(p), "%s/%s", folder, module);
    bool d = false;
    if (pvfs_stat(VFS_SD, p, &d, NULL) == 0 && !d) {
        if (!is_standin_file(p)) {
            app_log("stand-in: keeping %s (not a SeedSwap stand-in)", p);
            return;
        }
        pvfs_delete(VFS_SD, p);
    }
    VfsEntry *e = NULL;
    int count = 0;
    if (pvfs_list(VFS_SD, folder, &e, &count) == 0 && !count) pvfs_rmtree(VFS_SD, folder);
    free(e);
}

static bool mark_write(const char *dir, const char *module, const char *owners) {
    char text[400], p[200];
    size_t k = (size_t)snprintf(text, sizeof(text), "module=%s\n", module);
    for (const char *l = owners; *l && k < sizeof(text);) {
        const char *eol = strchr(l, '\n');
        size_t len = eol ? (size_t)(eol - l) : strlen(l);
        if (len) k += (size_t)snprintf(text + k, sizeof(text) - k, "owner=%.*s\n", (int)len, l);
        l = eol ? eol + 1 : l + len;
    }
    snprintf(p, sizeof(p), "%s/" STAND_MARK, dir);
    return k < sizeof(text) && write_text(VFS_SD, p, text);
}

static void drop_all(const char *dir, const char *module) {
    char p[200];
    remove_module(dir, module);
    snprintf(p, sizeof(p), "%s/" STAND_MARK, dir);
    bool d = false;
    if (pvfs_stat(VFS_SD, p, &d, NULL) == 0) pvfs_delete(VFS_SD, p);
}

bool stand_marked(const char *dir) {
    char module[16], owners[256];
    return mark_read(dir, module, sizeof(module), owners, sizeof(owners));
}

void stand_clear(const char *dir, const char *owner) {
    char module[16], owners[256];
    if (!mark_read(dir, module, sizeof(module), owners, sizeof(owners)) || !owner_in(owners, owner)) return;
    owner_drop(owners, owner);
    if (owners[0] && mark_write(dir, module, owners)) return;
    drop_all(dir, module);
    app_log("stand-in: %s/exefs/%s removed", dir, module);
}

bool stand_apply(const char *dir, const uint8_t *game, size_t gn, const uint8_t *run, size_t rn, unsigned used_slots,
                 const char *owner) {
    char names[400];
    int missing = gn >= 0x10 && (game[0x0c] & 1) ? stand_missing(game, gn, run, rn, names, sizeof(names)) : 0;
    char module[16], owners[256], want[16], folder[176], p[200];
    bool had = mark_read(dir, module, sizeof(module), owners, sizeof(owners));
    for (int k = 0; k < 10; k++) {
        if (used_slots >> k & 1) continue;
        char cand[16], cp[200];
        bool cd = false;
        snprintf(cand, sizeof(cand), "subsdk%d", k);
        snprintf(cp, sizeof(cp), "%s/exefs/%s", dir, cand);
        if (pvfs_stat(VFS_SD, cp, &cd, NULL) == 0) {
            if (had && !strcmp(module, cand) && !cd && is_standin_file(cp)) continue;
            used_slots |= 1u << k;
        }
    }
    int slot = -1;
    for (int k = 0; k < 10; k++) {
        if (!(used_slots >> k & 1)) {
            slot = k;
            break;
        }
    }
    if (!missing || slot < 0) {
        if (missing)
            app_log("stand-in: %s: the game and existing SD exefs mods use every module slot, so none is left for it",
                    dir);
        stand_clear(dir, owner);
        return false;
    }
    snprintf(want, sizeof(want), "subsdk%d", slot);
    if (had && strcmp(module, want)) {
        remove_module(dir, module);
        owners[0] = 0;
    }
    if (!had) owners[0] = 0;
    size_t n = 0;
    uint8_t *m = module_for(run, rn, &n);
    snprintf(folder, sizeof(folder), "%s/exefs", dir);
    snprintf(p, sizeof(p), "%s/%s", folder, want);
    bool d = false, ok = m && mkdirs(VFS_SD, folder);
    if (ok && pvfs_stat(VFS_SD, p, &d, NULL) == 0) pvfs_delete(VFS_SD, p);
    PVfsFile *f = ok && pvfs_create(VFS_SD, p, (int64_t)n) == 0 ? pvfs_open(VFS_SD, p, true) : NULL;
    ok = f && pvfs_write(f, 0, m, n) == 0 && pvfs_flush(f) == 0;
    if (f) pvfs_close(f);
    free(m);
    if (!owner_in(owners, owner) && strlen(owners) + strlen(owner) + 2 < sizeof(owners))
        snprintf(owners + strlen(owners), sizeof(owners) - strlen(owners), "%s\n", owner);
    if (!ok || !mark_write(dir, want, owners)) {
        app_log("ERROR stand-in: %s could not be written: %s", p, pvfs_last_error());
        drop_all(dir, want);
        return false;
    }
    app_log("stand-in: %s/exefs/%s opens %d service%s the game may not open through kaiHEN: %s", dir, want, missing,
            missing == 1 ? "" : "s", names);
    return true;
}
