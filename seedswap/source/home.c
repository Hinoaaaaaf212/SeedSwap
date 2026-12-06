// SPDX-License-Identifier: GPL-2.0-only
#include "home.h"
#include "wb.h"
#include "sigcmd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat/nsofile.h"
#include "crypto.h"
#include "hosts.h"
#include "nsp.h"
#include "nup.h"
#include "nupkg.h"
#include "pkg.h"
#include "stage.h"

#define MAX_ITEMS 96
#define MAX_METAS 2
#define MAX_CODEINFO 8
#define CHUNK (4u << 20)
#define CODEINFO_ENTRY (0x20 + 0x1a4)
#define CONTROL_MAX (64u << 20)
#define META_MAX (256u << 10)

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> 8 * i); }

static void hex(const uint8_t *b, size_t n, char *out) {
    static const char D[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2 * i] = D[b[i] >> 4]; out[2 * i + 1] = D[b[i] & 15]; }
    out[2 * n] = 0;
}

static int nib(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool unhex(const char *s, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int a = nib(s[2 * i]), b = a < 0 ? -1 : nib(s[2 * i + 1]);
        if (b < 0) return false;
        out[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}

static bool ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcmp(s + a - b, suffix);
}

static int generation(const uint8_t *h) {
    int g = h[0x206] > h[0x220] ? h[0x206] : h[0x220];
    return g > 0 ? g - 1 : 0;
}

typedef struct {
    Pkg *pkg;
    int entry;
    uint8_t id[16];
    uint64_t size;
    bool convert;      // title key into the key area
    bool cartridge;    // the cartridge mark is cleared
    bool plain;
    bool program;      // a Program NCA
    bool donor_sig;    // this program takes the donor host's signed ACID and signature
    uint64_t program_id;
} Item;

typedef struct {
    uint8_t key[16];   // ncm's content meta key: id, version, type, install type 0
    uint32_t version;
    uint8_t *cnmt;     // the packaged content list, as in the dump
    size_t cnmt_size;
    int item;          // the Meta NCA's item
} Meta;

typedef struct {
    uint64_t program;
    uint8_t entry[CODEINFO_ENTRY];
} CodeInfo;

// A Switch 2 host whose own signed NPDM and code data SeedSwap keeps (SD:/seedswap/hosts/<id>/).
typedef struct {
    uint64_t id;
    char name[64];
    uint8_t *npdm;
    size_t n;
    uint8_t info[0x1a4];
} Donor;

typedef struct {
    VfsFile *f[2];
    Pkg *pkg[2];
    Meta metas[MAX_METAS];
    int meta_count;
    Item items[MAX_ITEMS];
    int item_count;
    uint64_t programs[MAX_CODEINFO];   // programs that get a code info file
    int program_count;
    CodeInfo infos[MAX_CODEINFO];
    int info_count;
    HomeInstall info;
    Donor donor;       // a Switch 2 game stored in clear: whose signature it starts with (npdm NULL: none needed)
    const uint8_t *icon;
    size_t icon_n;
    bool icon_used, icon_kept;
    int next_subsdk;
    HomeTarget t;
} Job;

static bool exefs_file(Nca *n, NcaSection *s, const char *name, uint64_t *at, uint64_t *size, uint64_t *room,
                       uint64_t *size_at);
static bool exefs_npdm(Nca *n, uint8_t **out, size_t *size, uint64_t *room);
static bool find_donor(const uint8_t *game, size_t gn, uint64_t room, Donor *d, char *why, size_t whyn);

// Games on HOME need signature patches: FS then opens an NCA whose header fails its signature check, and a
// Switch 2 game dumped in the Switch 1 format with the content attributes Switch 2 content has. They come from
// the HEN of ouncebrew/kaihen#34, or from SeedSwap's plugin (plat_signature_source). SeedSwap hands the plugin
// FS's process from HEN when it starts (kaiHEN 20261201.1 and newer); on 20261201 the Seedsow launcher does.
// SeedSwap puts the plugin on the SD card here when it isn't there or is another build; kaiHEN starts it at its
// next start.
static bool patches_ready(char *err, size_t errn) {
    if (klfs_level() < 1) {
        snprintf(err, errn, "Games on HOME need kaiHEN's LayeredFS, which isn't on now.");
        return false;
    }
    SigSource src = plat_signature_source();
    if (src == SIGSRC_HEN || src == SIGSRC_PLUGIN) return true;
    if (klfs_level() < 3) {
        snprintf(err, errn, "Games on HOME need kaiHEN 20261201.1 or newer.");
        return false;
    }
    int put = plat_signature_plugin_install();   // also replaces an older build of the plugin
    if (put >= 0) app_log("HOME: signature patch plugin %s SD:" SIGCMD_PLUGIN_FILE, put ? "put on" : "already on");
    else app_log("ERROR HOME: SD:" SIGCMD_PLUGIN_FILE " could not be written: %s", vfs_last_error());
    bool old_hen = src == SIGSRC_PLUGIN_OLD_HEN || plat_hen_protocol() < 14;
    if (put < 0)
        snprintf(err, errn, "Games on HOME need SeedSwap's signature patch plugin, which couldn't be put on the "
                 "SD card (SD:" SIGCMD_PLUGIN_FILE ").");
    else if (old_hen)
        snprintf(err, errn, "Games on HOME need kaiHEN 20261201.1 or newer. Update kaiHEN, then restart the "
                 "console.");
    else if (src == SIGSRC_PLUGIN_OUTDATED)
        snprintf(err, errn, "A new build of SeedSwap's signature patch plugin is on the SD card. Restart the "
                 "console to start it.");
    else if (src == SIGSRC_PLUGIN_NO_FS && !put)
        snprintf(err, errn, "SeedSwap couldn't hand FS's process to its signature patch plugin. Restart the "
                 "console. If it happens again, see SD:" SIGCMD_STATUS_FILE ".");
    else
        snprintf(err, errn, "Games on HOME need SeedSwap's signature patch plugin. It's on the SD card now: "
                 "restart the console.");
    return false;
}

static int vfs_cb(void *user, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read((VfsFile *)user, (int64_t)off, buf, n, &got) == 0 && got == n ? 0 : -1;
}

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void job_close(Job *j) {
    free(j->donor.npdm);
    for (int i = 0; i < j->meta_count; i++) free(j->metas[i].cnmt);
    if (j->pkg[1] && j->pkg[1] != j->pkg[0]) pkg_close(j->pkg[1]);
    pkg_close(j->pkg[0]);
    for (int i = 0; i < 2; i++)
        if (j->f[i]) vfs_close(j->f[i]);
    memset(j, 0, sizeof(*j));
}

// The packaged content list (.cnmt) inside a Meta NCA, malloc'd.
static uint8_t *cnmt_read(Pkg *p, int entry, size_t *size) {
    Nca n;
    char err[240];
    if (!nca_open(p, entry, &n, err, sizeof(err))) return NULL;
    NcaSection s;
    uint8_t *pfs = NULL, *out = NULL;
    uint64_t pfs_off = 0, pfs_size = 0;
    if (nca_section(&n, 1, 0, &s)) {
        pfs_off = rd64(s.fs + 0x40);
        pfs_size = rd64(s.fs + 0x48);
    }
    if (pfs_size >= 0x10 && pfs_size <= 1024 * 1024 && (pfs = malloc((size_t)pfs_size)) &&
        nca_section_read(&n, &s, pfs_off, pfs, (size_t)pfs_size) && !memcmp(pfs, "PFS0", 4)) {
        Pfs0Entry inner[8];
        int count = pfs0_list(pfs, (size_t)pfs_size, inner, 8);
        for (int k = 0; k < count && !out; k++)
            if (ends_with(inner[k].name, ".cnmt") && inner[k].size >= 0x20 && inner[k].offset + inner[k].size <= pfs_size &&
                (out = malloc((size_t)inner[k].size))) {
                memcpy(out, pfs + inner[k].offset, (size_t)inner[k].size);
                *size = (size_t)inner[k].size;
            }
    }
    free(pfs);
    nca_close(&n);
    return out;
}

static int add_item(Job *j, Pkg *p, int entry, const uint8_t id[16], char *err, size_t errn) {
    for (int i = 0; i < j->item_count; i++)
        if (!memcmp(j->items[i].id, id, 16)) return i;
    if (j->item_count >= MAX_ITEMS) {
        snprintf(err, errn, "The game has more than %d files; that is more than SeedSwap handles.", MAX_ITEMS);
        return -1;
    }
    Nca n;
    char e2[240];
    if (!nca_open(p, entry, &n, e2, sizeof(e2))) {
        snprintf(err, errn, "%s", e2);
        return -1;
    }
    Item *it = &j->items[j->item_count];
    memset(it, 0, sizeof(*it));
    it->pkg = p;
    it->entry = entry;
    memcpy(it->id, id, 16);
    it->size = n.size;
    static const uint8_t zero[16];
    it->convert = memcmp(n.header + 0x230, zero, 16) != 0;
    it->cartridge = n.header[0x204] == 1;
    it->plain = n.e->plain;
    it->program = n.header[0x205] == NCA_PROGRAM;
    it->program_id = rd64(n.header + 0x210);
    nca_close(&n);
    return j->item_count++;
}

// A content list of the dump (by title and type) with its NCAs added to the job.
static bool add_meta(Job *j, Pkg *p, const PkgMeta *want, char *err, size_t errn) {
    for (int e = 0; e < p->count; e++) {
        const PkgEntry *pe = &p->entries[e];
        if (!pe->nca || pe->content_type != NCA_META) continue;
        size_t size = 0;
        uint8_t *c = cnmt_read(p, e, &size);
        if (!c) continue;
        if (rd64(c) != want->title_id || c[0xc] != want->type || rd32(c + 8) != want->version) {
            free(c);
            continue;
        }
        uint8_t id[16];
        if (strlen(pe->name) < 32 || !unhex(pe->name, id, 16)) {
            free(c);
            snprintf(err, errn, "The content list file %s is not named by its ID.", pe->name);
            return false;
        }
        Meta *m = &j->metas[j->meta_count++];
        m->cnmt = c;
        m->cnmt_size = size;
        m->version = want->version;
        memset(m->key, 0, 16);
        wr64(m->key, want->title_id);
        wr32(m->key + 8, want->version);
        m->key[12] = want->type;
        uint16_t ext = rd16(c + 0xe), records = rd16(c + 0x10);
        if (0x20u + ext + 0x38u * records > size) {
            snprintf(err, errn, "The content list in %s is cut short.", pe->name);
            return false;
        }
        if ((m->item = add_item(j, p, e, id, err, errn)) < 0) return false;
        for (unsigned r = 0; r < records; r++) {
            const uint8_t *rec = c + 0x20 + ext + 0x38 * r;
            if (rec[0x36] == 6) continue;   // delta fragments: only for updating an older install
            PkgContent pc = {0};
            memcpy(pc.id, rec + 0x20, 16);
            int entry = pkg_content_entry(p, &pc);
            if (entry < 0) {
                char name[33];
                hex(pc.id, 16, name);
                snprintf(err, errn, "The dump lacks %s.nca, which its content list names; the dump is incomplete.", name);
                return false;
            }
            if (add_item(j, p, entry, pc.id, err, errn) < 0) return false;
        }
        return true;
    }
    snprintf(err, errn, "The content list of %016llx cannot be read from the dump.", (unsigned long long)want->title_id);
    return false;
}

static bool job_open(const char *base_path, const char *update_path, const char *keys_path, Job *j, char *err,
                     size_t errn) {
    memset(j, 0, sizeof(*j));
    if (nup_is_name(base_path) || (update_path && nup_is_name(update_path))) {
        snprintf(err, errn, "A .nup holds the game's files, not the packages HOME needs. Add it to the library instead.");
        return false;
    }
    char *keys = keys_read(keys_path);
    const char *paths[2] = {base_path, update_path && update_path[0] && strcmp(update_path, base_path) ? update_path : NULL};
    char e2[300];
    bool ok = true;
    for (int i = 0; ok && i < 2; i++) {
        if (!paths[i]) continue;
        j->f[i] = vfs_open(VFS_SD, paths[i], false);
        if (!j->f[i]) {
            snprintf(err, errn, "%s cannot be opened (%s).", base_name(paths[i]), vfs_last_error());
            ok = false;
        } else if (!(j->pkg[i] = pkg_open(vfs_cb, j->f[i], (uint64_t)vfs_size(j->f[i]), keys, e2, sizeof(e2)))) {
            snprintf(err, errn, "%s: %s", base_name(paths[i]), e2);
            ok = false;
        }
    }
    if (keys) memset(keys, 0, strlen(keys));
    free(keys);
    if (!ok) {
        job_close(j);
        return false;
    }
    Pkg *base = j->pkg[0], *upd = j->pkg[1] ? j->pkg[1] : base;
    const PkgMeta *app = pkg_meta(base, META_APPLICATION, 0), *patch = NULL;
    if (!app) {
        snprintf(err, errn, "%s holds no base game.", base_name(base_path));
        job_close(j);
        return false;
    }
    for (int k = 0; pkg_meta(upd, META_PATCH, k); k++)
        if (pkg_meta(upd, META_PATCH, k)->other_id == app->title_id) patch = pkg_meta(upd, META_PATCH, k);
    if (j->pkg[1] && !patch) {
        snprintf(err, errn, "%s is not an update for %016llx.", base_name(update_path), (unsigned long long)app->title_id);
        job_close(j);
        return false;
    }
    if (!add_meta(j, base, app, err, errn) || (patch && !add_meta(j, upd, patch, err, errn))) {
        job_close(j);
        return false;
    }
    HomeInstall *in = &j->info;
    in->app_id = app->title_id;
    in->version = patch ? patch->version : app->version;
    PkgControl ctl;
    if (pkg_control(base, patch ? upd : NULL, 0, &ctl)) {
        snprintf(in->name, sizeof(in->name), "%s", ctl.name);
        snprintf(in->display_version, sizeof(in->display_version), "%s", ctl.display_version);
        pkg_control_free(&ctl);
    }
    if (!in->name[0]) nsp_name_from_file(base_path, in->name, sizeof(in->name));
    if (!in->name[0]) snprintf(in->name, sizeof(in->name), "%016llx", (unsigned long long)app->title_id);
    for (int i = 0; i < j->item_count; i++) {
        Item *it = &j->items[i];
        in->contents++;
        in->bytes += (int64_t)it->size;
        in->converted += it->convert;
        if (it->plain && !it->pkg->have_header_key) {
            snprintf(err, errn, "This game's files are not encrypted. prod.keys is needed to put them on HOME "
                                "(SD:/switch/prod.keys).");
            job_close(j);
            return false;
        }
        if (!it->program || !(it->convert || it->cartridge || it->plain)) continue;
        // Loader checks every program's header signature with the key in main.npdm (retail Loader always does):
        // a Switch 2 game in clear has none that holds, so it starts with a host's signature and ACID.
        // Ask the NPDM, not the title ID: a Switch 1 game shipped with its Switch 2 Edition keeps a 01... ID
        // but still loads as a 64-bit Switch 2 program, and a dump signature cannot hold for that either.
        if (it->plain) {
            Nca n;
            memset(&n, 0, sizeof(n));
            uint8_t *npdm = NULL;
            size_t nn = 0;
            uint64_t room = 0;
            char why[300];
            bool opened = nca_open(it->pkg, it->entry, &n, e2, sizeof(e2));
            bool read = opened && exefs_npdm(&n, &npdm, &nn, &room);
            if (opened) {
                for (int slot = 0; slot < 10; slot++) {
                    char sn[16];
                    snprintf(sn, sizeof(sn), "subsdk%d", slot);
                    NcaSection ss;
                    uint64_t sat = 0, ssz = 0;
                    if (!exefs_file(&n, &ss, sn, &sat, &ssz, NULL, NULL)) {
                        if (slot > j->next_subsdk) j->next_subsdk = slot;
                        break;
                    }
                }
                nca_close(&n);
            }
            bool s2 = (it->program_id >> 56) == 0x04;
            if (read && npdm_acid_key_bits(npdm, nn) == 3072) s2 = true;
            if (!read && s2) {
                free(npdm);
                snprintf(err, errn, "The game's main.npdm can't be read.");
                job_close(j);
                return false;
            }
            if (s2) {
                it->donor_sig = true;
                if (!j->donor.npdm) {
                    bool found = find_donor(npdm, nn, room, &j->donor, why, sizeof(why));
                    if (!found) {
                        free(npdm);
                        snprintf(err, errn, "%s", why);
                        job_close(j);
                        return false;
                    }
                    snprintf(in->signer, sizeof(in->signer), "%s", j->donor.name);
                    app_log("HOME: %016llx starts with the signature of host %016llx (%s)",
                            (unsigned long long)it->program_id, (unsigned long long)j->donor.id, j->donor.name);
                }
            }
            free(npdm);
        }
        in->code_infos++;
        bool known = false;
        for (int k = 0; k < j->program_count; k++) known |= j->programs[k] == it->program_id;
        if (!known && j->program_count < MAX_CODEINFO) j->programs[j->program_count++] = it->program_id;
    }
    return true;
}

// ---- SeedSwap's list of its installs

static void ini_path(uint64_t app, char *out, size_t n) {
    snprintf(out, n, "%s/%016llx.ini", HOME_DIR, (unsigned long long)app);
}

static void old_codeinfo_path(uint64_t program, char *out, size_t n) {
    snprintf(out, n, HOME_OLD_CODEINFO_DIR "/%016llx.bin", (unsigned long long)program);
}

// The control data a new icon replaced, so home_set_icon can put the dump's icon back: HOME_DIR/<app>/<content>.nca
static void kept_dir(uint64_t app, char *out, size_t n) {
    snprintf(out, n, "%s/%016llx", HOME_DIR, (unsigned long long)app);
}

static void kept_path(uint64_t app, const uint8_t id[16], char *out, size_t n) {
    char h[33];
    hex(id, 16, h);
    snprintf(out, n, "%s/%016llx/%s.nca", HOME_DIR, (unsigned long long)app, h);
}

static bool write_whole(const char *path, const void *data, size_t n) {
    if (vfs_stat(VFS_SD, path, NULL, NULL) == 0) vfs_delete(VFS_SD, path);
    VfsFile *f = vfs_create(VFS_SD, path, (int64_t)n) == 0 ? vfs_open(VFS_SD, path, true) : NULL;
    bool ok = f && vfs_write(f, 0, data, n) == 0 && vfs_flush(f) == 0;
    if (f) vfs_close(f);
    return ok;
}

static bool write_ini(const Job *j, bool complete) {
    size_t cap = 1024 + (size_t)(j->item_count + j->meta_count + j->program_count) * 48;
    char *t = malloc(cap), line[64];
    if (!t) return false;
    const HomeInstall *in = &j->info;
    snprintf(t, cap,
             "app=%016llx\nversion=%u\ndisplay_version=%s\nname=%s\nsigner=%s\ncomplete=%d\ncontents=%d\nbytes=%lld\n"
             "converted=%d\ncode_infos=%d\nwhere=%s\nfiles=%s\n",
             (unsigned long long)in->app_id, in->version, in->display_version, in->name, in->signer, complete ? 1 : 0,
             in->contents, (long long)in->bytes, in->converted, in->code_infos, in->where == HOME_NAND ? "nand" : "sd",
             in->files_sd ? "sd" : "installed");
    for (int i = 0; i < j->meta_count; i++) {
        char h[33];
        hex(j->metas[i].key, 16, h);
        snprintf(line, sizeof(line), "key=%s\n", h);
        strcat(t, line);
    }
    for (int i = 0; i < j->item_count; i++) {
        char h[33];
        hex(j->items[i].id, 16, h);
        snprintf(line, sizeof(line), "content=%s\n", h);
        strcat(t, line);
    }
    for (int i = 0; i < j->program_count; i++) {
        snprintf(line, sizeof(line), "codeinfo=%016llx\n", (unsigned long long)j->programs[i]);
        strcat(t, line);
    }
    char path[96];
    ini_path(in->app_id, path, sizeof(path));
    bool ok = mkdirs(VFS_SD, HOME_DIR) && write_text(VFS_SD, path, t);
    free(t);
    return ok;
}

static bool parse_install(const char *text, HomeInstall *out) {
    memset(out, 0, sizeof(*out));
    char v[160];
    if (!ini_get(text, "app", v, sizeof(v))) return false;
    out->app_id = strtoull(v, NULL, 16);
    out->version = (uint32_t)ini_get_i64(text, "version", 0);
    if (ini_get(text, "display_version", v, sizeof(v)))
        snprintf(out->display_version, sizeof(out->display_version), "%s", v);
    if (ini_get(text, "name", v, sizeof(v))) snprintf(out->name, sizeof(out->name), "%s", v);
    if (ini_get(text, "signer", v, sizeof(v))) snprintf(out->signer, sizeof(out->signer), "%s", v);
    out->complete = ini_get_i64(text, "complete", 0) == 1;
    out->contents = (int)ini_get_i64(text, "contents", 0);
    out->bytes = ini_get_i64(text, "bytes", 0);
    out->converted = (int)ini_get_i64(text, "converted", 0);
    out->code_infos = (int)ini_get_i64(text, "code_infos", 0);
    out->where = ini_get(text, "where", v, sizeof(v)) && !strcmp(v, "nand") ? HOME_NAND : HOME_SD;
    out->files_sd = ini_get(text, "files", v, sizeof(v)) && !strcmp(v, "sd");
    for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        uint8_t k[16];
        if (!strncmp(l, "key=", 4) && unhex(l + 4, k, 16) && k[12] == META_AOC) out->dlc++;
    }
    return out->app_id != 0;
}

bool home_is_ours(uint64_t app) {
    char path[96];
    ini_path(app, path, sizeof(path));
    return vfs_stat(VFS_SD, path, NULL, NULL) == 0;
}

int home_list(HomeInstall *out, int max) {
    VfsEntry *e = NULL;
    int count = 0, n = 0;
    if (vfs_list(VFS_SD, HOME_DIR, &e, &count)) return 0;
    for (int i = 0; i < count && n < max; i++) {
        if (e[i].is_dir || !ends_with(e[i].name, ".ini")) continue;
        char path[300];
        snprintf(path, sizeof(path), "%s/%s", HOME_DIR, e[i].name);
        char *t = read_text(VFS_SD, path, 64 * 1024);
        if (t && parse_install(t, &out[n])) n++;
        free(t);
    }
    free(e);
    return n;
}

bool home_move(uint64_t app, HomeWhere to, ProgressFn cb, HomeInstall *out, char *err, size_t errn) {
    char path[96];
    ini_path(app, path, sizeof(path));
    char *t = read_text(VFS_SD, path, 64 * 1024);
    HomeInstall in;
    if (!t || !parse_install(t, &in)) {
        snprintf(err, errn, "SeedSwap did not install %016llx, so it does not move it.", (unsigned long long)app);
        free(t);
        return false;
    }
    if (!in.complete) {
        snprintf(err, errn, "Its install didn't finish. Remove it from HOME first.");
        free(t);
        return false;
    }
    if (in.where == to) {
        if (out) *out = in;
        free(t);
        return true;
    }
    int nk = 0, nc = 0;
    for (const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        if (!strncmp(l, "key=", 4)) nk++;
        else if (!strncmp(l, "content=", 8)) nc++;
    }
    uint8_t (*keys)[16] = calloc((size_t)nk, 16), (*contents)[16] = calloc((size_t)nc, 16);
    bool ok = keys && contents, moved = false, stopped = false;
    int r = 0;
    char *orig = NULL;
    if (ok) {
        int ki = 0, ci = 0;
        for (const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
            if (!strncmp(l, "key=", 4) && ki < nk) {
                if (!unhex(l + 4, keys[ki], 16)) ok = false;
                else ki++;
            } else if (!strncmp(l, "content=", 8) && ci < nc) {
                if (!unhex(l + 8, contents[ci], 16)) ok = false;
                else ci++;
            }
        }
        ok = ok && ki == nk && ci == nc;
    }
    if (!ok) {
        snprintf(err, errn, "Its install list cannot be read.");
        goto done;
    }
    int64_t free_bytes = -1;
    if (!home_where_ready(to, &free_bytes, err, errn)) goto done;
    if (free_bytes >= 0 && free_bytes < in.bytes + HOME_SPARE) {
        char need[32], have[32];
        fmt_bytes(in.bytes + HOME_SPARE, need, sizeof(need));
        fmt_bytes(free_bytes, have, sizeof(have));
        snprintf(err, errn, "It needs %s %s; %s is free.", need, home_where_name(to), have);
        goto done;
    }
    if (!(orig = malloc(strlen(t) + 1))) {
        snprintf(err, errn, "Not enough memory.");
        goto done;
    }
    strcpy(orig, t);
    ini_text_set(&t, "where", to == HOME_NAND ? "nand" : "sd");
    if (!write_text(VFS_SD, path, t)) {
        snprintf(err, errn, "Its install list could not be written (%s).", vfs_last_error());
        write_text(VFS_SD, path, orig);
        goto done;
    }
    app_log("HOME: moving %016llx from %s to %s", (unsigned long long)app, home_where_name(in.where),
            home_where_name(to));
    r = home_move_install(in.where, to, app, (const uint8_t (*)[16])keys, nk,
                          (const uint8_t (*)[16])contents, nc, cb, &stopped);
    if (r || stopped) {
        if (!write_text(VFS_SD, path, orig))
            app_log("ERROR HOME: %016llx: its install list could not be put back (%s)",
                    (unsigned long long)app, vfs_last_error());
        snprintf(err, errn, "%s", r ? home_last_error() : "Stopped.");
        goto done;
    }
    if (out && !parse_install(t, out)) memset(out, 0, sizeof(*out));
    if (home_open(to) == 0) home_control_invalidate(app);
    app_log("HOME: moved %016llx to %s", (unsigned long long)app, home_where_name(to));
    moved = true;
done:
    home_close();
    free(orig);
    free(keys);
    free(contents);
    free(t);
    return moved;
}

// A package of the content already installed, for a full move: a PFS0 with each NCA as <id>.nca. A Program NCA
// is made again from the library copy's ExeFS as a small stub, so home_install can read the title's content
// lists and rebuild the whole game, and so a Switch 2 game's host signature is found and applied.
static bool move_package(uint64_t app, const uint8_t (*contents)[16], int ncontents, const uint8_t *code,
                         size_t code_n, char *out, size_t outn, const char *keys_path, ProgressFn cb,
                         char *err, size_t errn) {
    uint64_t *sizes = calloc((size_t)ncontents, sizeof(uint64_t));
    uint8_t **stubs = calloc((size_t)ncontents, sizeof(uint8_t *));
    uint8_t *buf = malloc(CHUNK);
    char *keys = NULL;
    uint8_t header_key[32];
    bool have_header = false;
    bool ok = sizes && stubs && buf;
    uint64_t total = 0;
    if (!ok) {
        snprintf(err, errn, "Not enough memory.");
        goto done;
    }
    keys = keys_read(keys_path);
    have_header = keys && keys_get(keys, "header_key", header_key, 32);
    uint8_t head[0xc00], dec[0xc00];
    for (int i = 0; i < ncontents && ok; i++) {
        int64_t s = 0;
        if (home_content_size(contents[i], &s) || s <= 0) {
            snprintf(err, errn, "The game's installed data can't be read (%s).", home_last_error());
            ok = false;
            break;
        }
        size_t head_n = (uint64_t)s < sizeof(head) ? (size_t)s : sizeof(head);
        if (home_content_read(contents[i], 0, head, head_n)) {
            snprintf(err, errn, "The game's installed data can't be read (%s).", home_last_error());
            ok = false;
            break;
        }
        const uint8_t *h = head;
        if (head_n == sizeof(head) && memcmp(head + 0x200, "NCA3", 4)) {
            if (!have_header) {
                snprintf(err, errn, "prod.keys is needed for the game's data.");
                ok = false;
                break;
            }
            aes128_xts_decrypt(header_key, 0, head, dec, sizeof(dec));
            h = dec;
        }
        if (head_n == sizeof(head) && !memcmp(h + 0x200, "NCA3", 4) && h[0x205] == NCA_PROGRAM) {
            if (!nupkg_stub_program(code, code_n, rd64(h + 0x210), &stubs[i], &sizes[i], err, errn)) {
                ok = false;
                break;
            }
        } else {
            sizes[i] = (uint64_t)s;
        }
        total += sizes[i];
    }
    if (!ok) goto done;
    size_t names = (size_t)ncontents * 37;
    size_t header = 16 + 0x18 * (size_t)ncontents + names;
    snprintf(out, outn, "%s/%016llx.move.nsp", NUPKG_DIR, (unsigned long long)app);
    if (vfs_stat(VFS_SD, out, NULL, NULL) == 0) vfs_delete(VFS_SD, out);
    if (!mkdirs(VFS_SD, NUPKG_DIR) || vfs_create(VFS_SD, out, (int64_t)(header + total)) != 0) {
        snprintf(err, errn, "%s can't be written (%s).", out, vfs_last_error());
        vfs_delete(VFS_SD, out);
        ok = false;
        goto done;
    }
    VfsFile *f = vfs_open(VFS_SD, out, true);
    uint8_t *hdr = calloc(1, header);
    if (!f || !hdr) {
        snprintf(err, errn, "Not enough memory.");
        if (f) vfs_close(f);
        free(hdr);
        vfs_delete(VFS_SD, out);
        ok = false;
        goto done;
    }
    memcpy(hdr, "PFS0", 4);
    wr32(hdr + 4, (uint32_t)ncontents);
    wr32(hdr + 8, (uint32_t)names);
    size_t name_at = 0;
    uint64_t at = 0;
    for (int i = 0; i < ncontents; i++) {
        char nm[40];
        hex(contents[i], 16, nm);
        strcat(nm, ".nca");
        uint8_t *r = hdr + 16 + 0x18 * (size_t)i;
        wr64(r, at);
        wr64(r + 8, sizes[i]);
        wr32(r + 16, (uint32_t)name_at);
        memcpy(hdr + 16 + 0x18 * (size_t)ncontents + name_at, nm, strlen(nm) + 1);
        name_at += strlen(nm) + 1;
        at += sizes[i];
    }
    ok = vfs_write(f, 0, hdr, header) == 0;
    free(hdr);
    uint64_t data_at = header;
    for (int i = 0; i < ncontents && ok; i++) {
        if (stubs[i]) {
            if (vfs_write(f, (int64_t)data_at, stubs[i], (size_t)sizes[i]) != 0) {
                snprintf(err, errn, "The package can't be written (%s).", vfs_last_error());
                ok = false;
                break;
            }
        } else {
            for (uint64_t off = 0; off < sizes[i];) {
                size_t k = sizes[i] - off < CHUNK ? (size_t)(sizes[i] - off) : CHUNK;
                if (home_content_read(contents[i], (int64_t)off, buf, k)) {
                    snprintf(err, errn, "The game's installed data can't be read (%s).", home_last_error());
                    ok = false;
                    break;
                }
                if (vfs_write(f, (int64_t)(data_at + off), buf, k) != 0) {
                    snprintf(err, errn, "The package can't be written (%s).", vfs_last_error());
                    ok = false;
                    break;
                }
                off += k;
            }
        }
        data_at += sizes[i];
        if (ok && cb && !cb(total ? (float)(data_at - header) / (float)total : 1.0f, "Preparing the move")) {
            snprintf(err, errn, "Stopped.");
            ok = false;
        }
    }
    if (ok && vfs_flush(f) != 0) {
        snprintf(err, errn, "The package can't be written (%s).", vfs_last_error());
        ok = false;
    }
    vfs_close(f);
    if (!ok) vfs_delete(VFS_SD, out);
done:
    for (int i = 0; i < ncontents; i++) free(stubs ? stubs[i] : NULL);
    free(stubs);
    if (keys) {
        memset(keys, 0, strlen(keys));
        free(keys);
    }
    memset(header_key, 0, sizeof(header_key));
    free(sizes);
    free(buf);
    return ok;
}

// The library ExeFS with room after main.npdm for a larger host ACID (stage_image's npdm pad), so a Switch 2
// game whose library copy was made before that padding can still take a bigger host signature.
static bool exefs_with_room(const uint8_t *pfs, size_t n, uint8_t **out, size_t *out_n, char *err, size_t errn) {
    Pfs0Entry e[STAGE_MAX_FILES + 2];
    size_t needed = 0;
    int count = pfs0_parse(pfs, n, n, e, STAGE_MAX_FILES + 2, &needed);
    if (count <= 0) {
        snprintf(err, errn, "The game's code section can't be read.");
        return false;
    }
    StageExefs x;
    memset(&x, 0, sizeof(x));
    const uint8_t *npdm = NULL;
    size_t npdm_n = 0;
    for (int i = 0; i < count; i++) {
        if (!strcmp(e[i].name, "main.npdm")) {
            npdm = pfs + e[i].offset;
            npdm_n = e[i].size;
            continue;
        }
        if (x.count >= STAGE_MAX_FILES) {
            snprintf(err, errn, "The game's code section has too many files.");
            return false;
        }
        snprintf(x.files[x.count].name, sizeof(x.files[x.count].name), "%s", e[i].name);
        x.files[x.count].data = (uint8_t *)(pfs + e[i].offset);
        x.files[x.count].size = e[i].size;
        x.count++;
    }
    if (!npdm || !npdm_n) {
        snprintf(err, errn, "The game's code section has no main.npdm.");
        return false;
    }
    size_t unpadded = 0;
    bool ok = stage_image(&x, npdm, npdm_n, STAGE_NPDM_PAD, out, &unpadded, err, errn);
    if (ok) *out_n = unpadded;
    return ok;
}

static ProgressFn g_move_progress;
static bool move_progress_part(float f, const char *text) {
    return !g_move_progress || g_move_progress(f * 0.3f, text);
}
static bool move_progress_rest(float f, const char *text) {
    return !g_move_progress || g_move_progress(0.3f + f * 0.7f, text);
}

bool home_move_full(uint64_t app, HomeWhere to, const char *exefs, const char *romfs, const char *keys_path,
                    bool force, ProgressFn cb, HomeInstall *out, char *err, size_t errn) {
    char path[96];
    ini_path(app, path, sizeof(path));
    char *t = read_text(VFS_SD, path, 64 * 1024);
    HomeInstall in;
    if (!t || !parse_install(t, &in)) {
        snprintf(err, errn, "SeedSwap did not install %016llx, so it does not move it.", (unsigned long long)app);
        free(t);
        return false;
    }
    if (!in.complete) {
        snprintf(err, errn, "Its install didn't finish. Remove it from HOME first.");
        free(t);
        return false;
    }
    if (in.where == to && !force) {
        if (out) *out = in;
        free(t);
        return true;
    }
    int64_t rs = -1;
    if (!exefs || !romfs || vfs_stat(VFS_SD, exefs, NULL, NULL) || vfs_stat(VFS_SD, romfs, NULL, &rs) || rs <= 0) {
        snprintf(err, errn, "Its game files aren't in SeedSwap's library copy. Add it to HOME again from its dump.");
        free(t);
        return false;
    }
    int nc = 0;
    for (const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, "content=", 8)) nc++;
    if (nc <= 0 || nc > 64) {
        snprintf(err, errn, "Its install list can't be read.");
        free(t);
        return false;
    }
    uint8_t (*contents)[16] = calloc((size_t)nc, 16);
    bool ok = contents != NULL;
    if (ok) {
        int ci = 0;
        for (const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
            if (!strncmp(l, "content=", 8) && ci < nc) {
                if (!unhex(l + 8, contents[ci], 16)) ok = false;
                else ci++;
            }
        }
        ok = ok && ci == nc;
    }
    if (!ok) {
        snprintf(err, errn, "Its install list cannot be read.");
        free(contents);
        free(t);
        return false;
    }
    void *code = NULL;
    size_t code_n = 0;
    if (!read_blob(VFS_SD, exefs, STAGE_EXEFS_MAX, &code, &code_n)) {
        snprintf(err, errn, "The game's library code can't be read (%s).", vfs_last_error());
        free(contents);
        free(t);
        return false;
    }
    uint8_t *padded = NULL;
    size_t padded_n = 0;
    if (!exefs_with_room(code, code_n, &padded, &padded_n, err, errn)) {
        free(code);
        free(contents);
        free(t);
        return false;
    }
    free(code);
    code = padded;
    code_n = padded_n;
    char pkg[SS_PATH_MAX + 64];
    pkg[0] = 0;
    if (home_open(in.where)) {
        snprintf(err, errn, "The game's installed data can't be opened (%s).", home_last_error());
        free(code);
        free(contents);
        free(t);
        return false;
    }
    g_move_progress = cb;
    ok = move_package(app, (const uint8_t (*)[16])contents, nc, code, code_n, pkg, sizeof(pkg), keys_path,
                      move_progress_part, err, errn);
    free(code);
    home_close();
    free(contents);
    free(t);
    if (!ok) {
        g_move_progress = NULL;
        return false;
    }
    HomeTarget target;
    memset(&target, 0, sizeof(target));
    target.where = to;
    target.files = HOME_FILES_LIBRARY;
    target.exefs = exefs;
    target.romfs = romfs;
    HomeInstall res;
    ok = home_install(pkg, NULL, keys_path, &target, NULL, 0, move_progress_rest, &res, err, errn);
    g_move_progress = NULL;
    vfs_delete(VFS_SD, pkg);
    if (ok && out) *out = res;
    return ok;
}

// Undoes an install as listed in its ini text (each line "key=", "content=", "codeinfo="). Goes on past
// failures; false (first failure in err) if any step failed.
static bool undo(uint64_t app, const char *text, bool record, char *err, size_t errn) {
    bool ok = true;
    err[0] = 0;
#define FAIL(...) do { if (ok) snprintf(err, errn, __VA_ARGS__); ok = false; } while (0)
    if (record && home_record_exists(app) == 1 && home_record_delete(app))
        FAIL("The HOME entry could not be removed (%s).", home_last_error());
    for (const char *l = text; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        uint8_t id[16];
        if (!strncmp(l, "key=", 4) && unhex(l + 4, id, 16)) {
            // not there when the install stopped before it, or the console's Data Management deleted the game
            if (home_meta_remove(id)) app_log("HOME: content list %.32s not removed (%s)", l + 4, home_last_error());
        } else if (!strncmp(l, "content=", 8) && unhex(l + 8, id, 16)) {
            if (home_content_has(id) && home_content_delete(id)) FAIL("Game data could not be removed (%s).", home_last_error());
        } else if (!strncmp(l, "codeinfo=", 9)) {
            char path[128];
            uint64_t program = strtoull(l + 9, NULL, 16);
            klfs_code_verification_path(program, path, sizeof(path));
            if (vfs_stat(VFS_SD, path, NULL, NULL) == 0 && vfs_delete(VFS_SD, path))
                FAIL("%s could not be deleted (%s).", path, vfs_last_error());
            old_codeinfo_path(program, path, sizeof(path));
            if (vfs_stat(VFS_SD, path, NULL, NULL) == 0) vfs_delete(VFS_SD, path);
        }
    }
    char dir[SS_PATH_MAX + 32];
    kept_dir(app, dir, sizeof(dir));
    if (vfs_stat(VFS_SD, dir, NULL, NULL) == 0 && vfs_rmtree(VFS_SD, dir))
        app_log("HOME: %s not deleted (%s)", dir, vfs_last_error());
#undef FAIL
    return ok;
}

const char *home_where_name(HomeWhere where) { return where == HOME_NAND ? "in system memory" : "on the SD card"; }

static HomeWhere where_of(const char *ini) {
    HomeInstall h;
    return parse_install(ini, &h) ? h.where : HOME_SD;
}

static bool open_where(HomeWhere where, char *err, size_t errn) {
    if (!home_open(where)) return true;
    snprintf(err, errn, "The console's title storage %s cannot be opened (%s).", home_where_name(where),
             home_last_error());
    return false;
}

bool home_where_ready(HomeWhere where, int64_t *free_bytes, char *err, size_t errn) {
    *free_bytes = -1;
    if (home_open(where)) {
        app_log("HOME: no installs %s (%s)", home_where_name(where), home_last_error());
        if (where == HOME_SD) snprintf(err, errn, "Games can't be installed on this SD card. On Switch 2 only a microSD "
                                       "Express card can hold them.");
        else snprintf(err, errn, "System memory can't be opened for installing (%s).", home_last_error());
        return false;
    }
    *free_bytes = home_free_space();
    home_close();
    return true;
}

bool home_remove(uint64_t app, char *err, size_t errn) {
    char path[96];
    ini_path(app, path, sizeof(path));
    char *t = read_text(VFS_SD, path, 64 * 1024);
    if (!t) {
        snprintf(err, errn, "SeedSwap did not install %016llx, so it does not remove it.", (unsigned long long)app);
        return false;
    }
    if (!open_where(where_of(t), err, errn)) {
        free(t);
        return false;
    }
    bool ok = undo(app, t, true, err, errn);
    if (ok && home_control_invalidate(app)) {}   // the entry is gone; a stale name cache does no harm
    home_close();
    free(t);
    if (ok && vfs_delete(VFS_SD, path)) {
        snprintf(err, errn, "%s could not be deleted (%s).", path, vfs_last_error());
        return false;
    }
    if (ok) app_log("HOME: removed %016llx", (unsigned long long)app);
    return ok;
}

// ---- installing

// The header as it goes on the SD card: a title key moves into the key area (standard crypto), the
// cartridge mark is cleared. 1 = changed, 0 = as in the dump, -1 = error.
static int fix_header(const Nca *n, uint8_t h[0xc00], char *err, size_t errn) {
    int changed = 0;
    static const uint8_t zero[16];
    if (memcmp(h + 0x230, zero, 16)) {
        char name[48];
        snprintf(name, sizeof(name), "key_area_key_application_%02x", generation(h));
        uint8_t kak[16], area[0x40] = {0};
        if (!keys_get(n->pkg->keys, name, kak, 16)) {
            snprintf(err, errn, "prod.keys has no %s, which this game needs.", name);
            return -1;
        }
        memcpy(area + 0x20, n->key, 16);
        aes128_ecb_encrypt(kak, area, h + 0x300, sizeof(area));
        memset(kak, 0, sizeof(kak));
        memset(area, 0, sizeof(area));
        h[0x207] = 0;
        memset(h + 0x230, 0, 16);
        changed = 1;
    }
    if (h[0x204] == 1) {
        h[0x204] = 0;
        changed = 1;
    }
    return changed;
}

// ---- the control data of games on HOME
// Started from HOME, a game syncs its BCAT data (Nintendo's data delivery) before it loads; where the service
// can't be reached that waits for a time-out (Odyssey: 74 s on the logo). A hosted game runs as its host, which
// has no BCAT, and never waits. So the installed control data says the game has none: control.nacp's delivery
// cache storage size (0x30a0) and passphrase (0x3100, 0x41 bytes) are zeroed.
// Some dumps carry control data their repacker made up (NSP Box: "original control not preserved"), with every
// save size 0. From HOME such a game asks for its save (EnsureSaveData), none is made, and its save mount fails
// with 2002-1002 (Bananza: "closed because an error occurred" 2 s in). A hosted game uses its host's save, so the
// host route never shows it. So control data with no save of any kind gets an account save of 256 MiB with a
// 128 MiB journal (more than Pokopia's 198 + 99 MiB, in which hosted Bananza runs), and temporary storage of
// 128 MiB when it has none: Ocarina of Time (.nup, control data made up by nupkg.c) mounts temporary storage
// (nn::fs::MountTemporaryStorage) 2 s in and closed with 2002-1002 while its size was 0 (erptdump, 2026-11-30).
// Temporary storage exists only while the game runs, so a game that never mounts it loses nothing.
// Such control data also names the game after its folder in every language, with no publisher; HOME then shows
// "DonkeyKongBananza". Those names get spaces between their words (pkg_name_words): "Donkey Kong Bananza".
// It also leaves video capture (0x3035) at 0, "off": holding the capture button then saves no clip (Switch 1 games
// clip fine, user 2026-11-30; the console's error reports of 2026-11-28 say AcpVideoCapture 0 for Bananza from HOME,
// 2 for Pokopia). Made-up control data with 0 there gets 2, "on", as most games have it.
// The RomFS hash tree, the section's master hash and the header's section hash follow. The changed blocks go into
// the copied bytes as XOR deltas: the section is AES-CTR (or plain), so stored ^ old ^ new is the new stored data.
#define MAX_DELTAS 16
#define NACP_VIDEO_CAPTURE 0x3035  // 0 off, 1 the game turns it on, 2 on
#define NACP_SAVE_USER 0x3080      // account save size, then its journal size
#define NACP_SAVE_DEVICE 0x3090    // device save size, then its journal size
#define NACP_BCAT_SIZE 0x30a0
#define NACP_BCAT_PASS 0x3100
#define NACP_BCAT_PASS_LEN 0x41
#define NACP_SAVE_USER_MAX 0x3148
#define NACP_TEMP_SIZE 0x3168      // temporary storage size
#define NACP_CACHE_SIZE 0x3170
#define MADE_UP_SAVE (256ull << 20)
#define MADE_UP_JOURNAL (128ull << 20)
#define MADE_UP_TEMP (128ull << 20)
#define CONTROL_NO_BCAT 1
#define CONTROL_SAVE 2
#define CONTROL_NAME 4
#define CONTROL_CLIPS 8

typedef struct {
    uint64_t off;   // in the NCA
    size_t len;
    uint8_t *x;     // old ^ new
} Delta;

typedef struct {
    Delta d[MAX_DELTAS];
    int count;
} Deltas;

static void deltas_free(Deltas *ds) {
    for (int i = 0; i < ds->count; i++) free(ds->d[i].x);
    ds->count = 0;
}

static bool delta_add(Deltas *ds, uint64_t off, const uint8_t *old, const uint8_t *new_, size_t len) {
    if (ds->count >= MAX_DELTAS) return false;
    uint8_t *x = malloc(len);
    if (!x) return false;
    for (size_t i = 0; i < len; i++) x[i] = old[i] ^ new_[i];
    ds->d[ds->count].off = off;
    ds->d[ds->count].len = len;
    ds->d[ds->count].x = x;
    ds->count++;
    return true;
}

static void deltas_apply(const Deltas *ds, uint64_t off, uint8_t *buf, size_t len) {
    for (int i = 0; i < ds->count; i++) {
        const Delta *d = &ds->d[i];
        uint64_t a = d->off > off ? d->off : off;
        uint64_t b = d->off + d->len < off + len ? d->off + d->len : off + len;
        for (uint64_t p = a; p < b; p++) buf[p - off] ^= d->x[p - d->off];
    }
}

// The hash of one block as the tree stores it: a short last block hashed zero-padded or as it is, whichever
// the stored hash of the old block says (-1: the old block matches neither).
static int block_mode(const uint8_t *piece, size_t len, size_t bs, const uint8_t want[32]) {
    uint8_t got[32];
    fsha256(piece, len, got);
    if (!memcmp(got, want, 32)) return 0;
    if (len == bs) return -1;
    FastSha256 c;
    static const uint8_t zero[256];
    fsha256_init(&c);
    fsha256_update(&c, piece, len);
    for (size_t left = bs - len; left;) {
        size_t k = left < sizeof(zero) ? left : sizeof(zero);
        fsha256_update(&c, zero, k);
        left -= k;
    }
    fsha256_final(&c, got);
    return memcmp(got, want, 32) ? -1 : 1;
}

static void block_hash(const uint8_t *piece, size_t len, size_t bs, int mode, uint8_t out[32]) {
    if (!mode) {
        fsha256(piece, len, out);
        return;
    }
    FastSha256 c;
    static const uint8_t zero[256];
    fsha256_init(&c);
    fsha256_update(&c, piece, len);
    for (size_t left = bs - len; left;) {
        size_t k = left < sizeof(zero) ? left : sizeof(zero);
        fsha256_update(&c, zero, k);
        left -= k;
    }
    fsha256_final(&c, out);
}

// Control data's section 0: a RomFS under a hash tree, with its levels (the data level last). False for a layout
// this does not handle.
typedef struct {
    NcaSection s;
    int levels;
    uint64_t off[6], size[6], bs[6];
} Tree;

static bool tree_open(Nca *n, Tree *t) {
    NcaSection *s = &t->s;
    if (!nca_section(n, 0, 0, s) || s->sparse || (s->encryption != 1 && s->encryption != 3) || memcmp(s->fs + 8, "IVFC", 4))
        return false;
    uint32_t layers = rd32(s->fs + 0x14);
    if (rd32(s->fs + 0x10) != 0x20 || layers < 2 || layers > 7) return false;
    t->levels = (int)layers - 1;
    for (int i = 0; i < t->levels; i++) {
        const uint8_t *l = s->fs + 0x18 + 0x18 * i;
        uint32_t log2 = rd32(l + 0x10);
        t->off[i] = rd64(l);
        t->size[i] = rd64(l + 8);
        if (log2 < 9 || log2 > 24 || !t->size[i] || t->off[i] + t->size[i] > s->end - s->start) return false;
        t->bs[i] = (uint64_t)1 << log2;
    }
    return t->size[t->levels - 1] <= 64u * 1024 * 1024;
}

// The RomFS image (the data level), malloc'd; NULL when it can't be read.
static uint8_t *tree_data(Nca *n, const Tree *t) {
    int d = t->levels - 1;
    uint8_t *img = malloc((size_t)t->size[d]);
    if (img && !nca_section_read(n, &t->s, t->off[d], img, (size_t)t->size[d])) {
        free(img);
        return NULL;
    }
    return img;
}

// What a control.nacp (at least 0x4000 bytes) needs: CONTROL_NO_BCAT | CONTROL_SAVE | CONTROL_NAME | CONTROL_CLIPS
// (BCAT taken out, an account save given, made-up names spaced, clips allowed). name gets the new name when it
// has none yet (at least 0x200 bytes).
static int nacp_what(const uint8_t *nacp, char *name) {
    static const uint8_t zero[NACP_BCAT_PASS_LEN];
    int what = 0;
    if (rd64(nacp + NACP_BCAT_SIZE) || memcmp(nacp + NACP_BCAT_PASS, zero, NACP_BCAT_PASS_LEN)) what |= CONTROL_NO_BCAT;
    if (!rd64(nacp + NACP_SAVE_USER) && !rd64(nacp + NACP_SAVE_USER + 8) && !rd64(nacp + NACP_SAVE_DEVICE) &&
        !rd64(nacp + NACP_SAVE_USER_MAX) && !rd64(nacp + NACP_CACHE_SIZE))
        what |= CONTROL_SAVE;
    bool named = pkg_name_made_up(nacp);
    if ((what & CONTROL_SAVE || named) && !nacp[NACP_VIDEO_CAPTURE]) what |= CONTROL_CLIPS;
    if (named) {
        for (int i = 0; i < 16; i++) {
            char words[0x200];
            const char *e = (const char *)nacp + i * 0x300;
            pkg_name_words(e, 0x200, words, sizeof(words));
            if (words[0] && strncmp(words, e, 0x200)) {
                what |= CONTROL_NAME;
                if (!name[0]) memcpy(name, words, sizeof(words));
            }
        }
    }
    return what;
}

// Makes those changes in c, the NACP (only the bytes they touch need be there).
static void nacp_apply(uint8_t *c, int what) {
    if (what & CONTROL_NO_BCAT) {
        wr64(c + NACP_BCAT_SIZE, 0);
        memset(c + NACP_BCAT_PASS, 0, NACP_BCAT_PASS_LEN);
    }
    if (what & CONTROL_SAVE) {
        wr64(c + NACP_SAVE_USER, MADE_UP_SAVE);
        wr64(c + NACP_SAVE_USER + 8, MADE_UP_JOURNAL);
        if (!rd64(c + NACP_TEMP_SIZE)) wr64(c + NACP_TEMP_SIZE, MADE_UP_TEMP);
    }
    if (what & CONTROL_CLIPS) c[NACP_VIDEO_CAPTURE] = 2;
    if (what & CONTROL_NAME) {
        for (int i = 0; i < 16; i++) {
            char words[0x200];
            pkg_name_words((const char *)c + i * 0x300, 0x200, words, sizeof(words));
            if (!words[0]) continue;
            memset(c + i * 0x300, 0, 0x200);
            memcpy(c + i * 0x300, words, strlen(words));
        }
    }
}

// nacp_what's changes made in place, as deltas and the section's new master hash in h. Returns what they change;
// 0: nothing to change, or a layout this does not handle (the NCA is then copied as it is).
static int control_fix(Nca *n, uint8_t h[0xc00], Deltas *ds, char *name) {
    Tree t;
    if (!tree_open(n, &t)) return 0;
    NcaSection s = t.s;
    int data = t.levels - 1;
    const uint64_t *off = t.off, *size = t.size, *bs = t.bs;
    uint8_t *img = tree_data(n, &t);
    if (!img) return 0;
    size_t nacp_len = 0;
    const uint8_t *nacp = pkg_romfs_file(img, (size_t)size[data], "control.nacp", &nacp_len);
    int what = nacp && nacp_len >= 0x4000 ? nacp_what(nacp, name) : 0;
    if (!what) {
        free(img);
        return 0;
    }
    uint64_t at = (uint64_t)(nacp - img);
    uint64_t lo = at + (what & CONTROL_NAME ? 0 : what & CONTROL_CLIPS ? NACP_VIDEO_CAPTURE : NACP_SAVE_USER);
    uint64_t hi = at + (what & CONTROL_SAVE ? NACP_TEMP_SIZE + 8 : NACP_BCAT_PASS + NACP_BCAT_PASS_LEN);
    // level by level from the data up: the changed block range [b0, b1] of level i, old and new
    uint64_t b0 = lo / bs[data], b1 = (hi - 1) / bs[data];
    uint64_t start = b0 * bs[data], end = (b1 + 1) * bs[data] < size[data] ? (b1 + 1) * bs[data] : size[data];
    uint8_t *old = malloc((size_t)(end - start)), *cur = malloc((size_t)(end - start));
    bool ok = old && cur;
    if (ok) {
        memcpy(old, img + start, (size_t)(end - start));
        memcpy(cur, old, (size_t)(end - start));
        nacp_apply(cur + (at - start), what);   // control.nacp in cur (only [lo, hi) of it is inside)
    }
    free(img);
    uint8_t *fs = h + 0x400 + 0x200 * s.index;
    for (int i = data; ok; i--) {
        ok = delta_add(ds, s.start + off[i] + start, old, cur, (size_t)(end - start));
        if (!ok) break;
        // the parent's bytes that hold this range's hashes
        uint64_t hs = b0 * 32, he = (b1 + 1) * 32;
        uint8_t *pold = NULL, *pcur = NULL;
        uint64_t pstart = 0, pend = 0;
        if (i == 0) {
            if (b0 != 0 || b1 != 0) { ok = false; break; }
            pold = malloc(32);
            pcur = malloc(32);
            ok = pold && pcur;
            if (ok) memcpy(pold, fs + 0xc8, 32);
        } else {
            uint64_t pb0 = hs / bs[i - 1], pb1 = (he - 1) / bs[i - 1];
            pstart = pb0 * bs[i - 1];
            pend = (pb1 + 1) * bs[i - 1] < size[i - 1] ? (pb1 + 1) * bs[i - 1] : size[i - 1];
            ok = he <= size[i - 1] && (pold = malloc((size_t)(pend - pstart))) && (pcur = malloc((size_t)(pend - pstart))) &&
                 nca_section_read(n, &s, off[i - 1] + pstart, pold, (size_t)(pend - pstart));
        }
        if (ok) memcpy(pcur, pold, i == 0 ? 32 : (size_t)(pend - pstart));
        for (uint64_t b = b0; ok && b <= b1; b++) {
            uint64_t ps = b * bs[i] - start, pl = (b + 1) * bs[i] < size[i] ? bs[i] : size[i] - b * bs[i];
            uint8_t *slot_old = pold + (i == 0 ? 0 : b * 32 - pstart), *slot_new = pcur + (i == 0 ? 0 : b * 32 - pstart);
            int mode = block_mode(old + ps, (size_t)pl, (size_t)bs[i], slot_old);
            ok = mode >= 0;
            if (ok) block_hash(cur + ps, (size_t)pl, (size_t)bs[i], mode, slot_new);
        }
        free(old);
        free(cur);
        old = pold;
        cur = pcur;
        if (!ok) break;
        if (i == 0) {
            memcpy(fs + 0xc8, cur, 32);
            fsha256(fs, 0x200, h + 0x280 + 0x20 * s.index);
            break;
        }
        b0 = hs / bs[i - 1];
        b1 = (he - 1) / bs[i - 1];
        start = pstart;
        end = pend;
    }
    free(old);
    free(cur);
    if (!ok) {
        deltas_free(ds);
        app_log("HOME: %s: control data left as dumped (its hash tree is not as expected)", n->e->name);
        return 0;
    }
    return what;
}

#define CONTROL_FILES 32

// The control data made again in clear (nupkg_control_nca) with icon as each of its icon_<language>.dat, and its
// control.nacp changed as control_fix changes it (*what, name). NULL with why when it can't be: the dump's control
// data is used then.
static uint8_t *control_icon(Nca *n, const uint8_t *icon, size_t icon_n, size_t *size, int *what, char *name, char *why,
                             size_t whyn) {
    *what = 0;
    Tree t;
    if (!tree_open(n, &t)) {
        snprintf(why, whyn, "its control data is laid out in a way SeedSwap doesn't rebuild");
        return NULL;
    }
    size_t img_n = (size_t)t.size[t.levels - 1];
    uint8_t *img = tree_data(n, &t), *nacp = NULL, *out = NULL;
    StagePfsFile f[CONTROL_FILES];
    char names[CONTROL_FILES][64];
    int count = 0, icons = 0;
    uint64_t fmo = 0, fms = 0, fdo = 0;
    snprintf(why, whyn, "its control data can't be read");
    if (!img || img_n < 0x50 || rd64(img) != 0x50) goto done;
    fmo = rd64(img + 0x38);
    fms = rd64(img + 0x40);
    fdo = rd64(img + 0x48);
    if (fmo > img_n || fms > img_n - fmo || fdo > img_n) goto done;
    for (uint64_t pos = 0; pos + 0x20 <= fms;) {
        const uint8_t *m = img + fmo + pos;
        uint64_t at = rd64(m + 8), sz = rd64(m + 16);
        uint32_t nlen = rd32(m + 0x1c);
        if (nlen > fms - pos - 0x20 || at > img_n - fdo || sz > img_n - fdo - at) goto done;
        if (rd32(m) != 0 || nlen >= sizeof(names[0]) || count == CONTROL_FILES) {
            snprintf(why, whyn, "its control data holds files SeedSwap doesn't rebuild");
            goto done;
        }
        memcpy(names[count], m + 0x20, nlen);
        names[count][nlen] = 0;
        const char *fn = names[count];
        const uint8_t *data = img + fdo + at;
        size_t len = (size_t)sz;
        if (!strcmp(fn, "control.nacp") && !nacp) {
            if (len < 0x4000 || !(nacp = malloc(len))) goto done;
            memcpy(nacp, data, len);
            *what = nacp_what(nacp, name);
            nacp_apply(nacp, *what);
            data = nacp;
        } else if (nlen > 9 && !strncmp(fn, "icon_", 5) && !strcmp(fn + nlen - 4, ".dat")) {
            data = icon;
            len = icon_n;
            icons++;
        }
        f[count++] = (StagePfsFile){fn, data, len};
        pos += 0x20 + ((nlen + 3) & ~3u);
    }
    if (!nacp || !icons) {
        snprintf(why, whyn, "its control data has no %s", nacp ? "icon" : "control.nacp");
        goto done;
    }
    if (!nupkg_control_nca(f, count, rd64(n->header + 0x210), &out, size)) snprintf(why, whyn, "not enough memory");
done:
    free(nacp);
    free(img);
    if (!out) *what = 0;
    return out;
}

// The control data as home_install puts it on the card without a new icon (h: its header after fix_header), kept
// for home_set_icon.
static void control_keep(Nca *n, const uint8_t h[0xc00], const uint8_t header_key[32], uint64_t app,
                         const uint8_t id[16]) {
    char dir[SS_PATH_MAX + 32], path[SS_PATH_MAX + 80];
    kept_dir(app, dir, sizeof(dir));
    kept_path(app, id, path, sizeof(path));
    uint8_t *b = n->size <= CONTROL_MAX ? malloc((size_t)n->size) : NULL;
    bool ok = b && nca_read_raw(n, 0, b, (size_t)n->size);
    if (ok) {
        uint8_t hh[0xc00];
        Deltas ds = {0};
        char name[0x200] = "";
        memcpy(hh, h, sizeof(hh));
        control_fix(n, hh, &ds, name);
        deltas_apply(&ds, 0, b, (size_t)n->size);
        deltas_free(&ds);
        aes128_xts_encrypt(header_key, 0, hh, b, sizeof(hh));
        ok = mkdirs(VFS_SD, dir) && write_whole(path, b, (size_t)n->size);
    }
    free(b);
    if (!ok)
        app_log("ERROR HOME: %s: the dump's control data not kept in %s, so its icon can't be put back", n->e->name,
                path);
}

// ---- Switch 2 games stored in clear: a Switch 2 host's signature
// Loader starts a program only when the code data FS gives it (a PSS signature from 0, the header's hash at
// 0x180, flag 1 at 0x1a0) verifies under the key in the ACID of the program's main.npdm, and that ACID must be
// Nintendo's. A Switch 2 game dumped in clear has neither for this console: its header was never signed with
// the key its NPDM names. A Switch 2 host SeedSwap knows has both (its NPDM and code data, captured when it
// started; hosts.c), and a Switch 2 game ACID allows the whole 0x04 application range. So the installed game's
// main.npdm gets the host's ACID, keeping its own process fields (META, ACI0: program ID, saves, services),
// and the loader hands Loader the host's code data for it (codeinfo/<id>.bin). The game's ACI0 must lie inside
// the host's ACID (stage_policy). When the host's ACID is larger, donor_npdm rebuilds the NPDM with the host's
// ACID and the game's ACI0 packed after it; stage_image leaves STAGE_NPDM_PAD bytes after main.npdm for that.

static bool hex_id(const char *s, uint64_t *id) {
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        int d = nib(s[i]);
        if (d < 0) return false;
        v = v << 4 | (uint64_t)d;
    }
    if (s[16]) return false;
    *id = v;
    return true;
}

// A file in a Program NCA's ExeFS: its section, where its bytes are in that section and its size.
// room (optional): the bytes from `at` to the next file, or to the section's data end.
// size_at (optional): where the PFS0 entry's size field is.
static bool exefs_file(Nca *n, NcaSection *s, const char *name, uint64_t *at, uint64_t *size,
                       uint64_t *room, uint64_t *size_at) {
    if (!nca_section(n, 1, 0, s) || s->sparse || (s->encryption != 1 && s->encryption != 3) || s->hash_type != 2)
        return false;
    uint64_t pfs_off = rd64(s->fs + 0x40), pfs_size = rd64(s->fs + 0x48);
    uint8_t h[16];
    if (pfs_size < 16 || pfs_off + pfs_size > s->end - s->start || !nca_section_read(n, s, pfs_off, h, 16) ||
        memcmp(h, "PFS0", 4))
        return false;
    uint32_t count = rd32(h + 4), strs = rd32(h + 8);
    size_t tab = 24 * (size_t)count + strs;
    if (!count || count > 64 || tab > 0x10000 || 16 + tab > pfs_size) return false;
    uint8_t *t = malloc(tab);
    bool ok = t && nca_section_read(n, s, pfs_off + 16, t, tab), found = false;
    uint32_t target = 0;
    uint64_t data_off = pfs_off + 16 + tab, data_end = pfs_off + pfs_size;
    for (uint32_t i = 0; ok && i < count; i++) {
        const uint8_t *e = t + 24 * i;
        uint32_t no = rd32(e + 16);
        const char *nm = (const char *)t + 24 * (size_t)count + no;
        uint64_t off = rd64(e), sz = rd64(e + 8);
        if (no >= strs || !memchr(nm, 0, strs - no) || off > pfs_size - 16 - tab ||
            sz > pfs_size - 16 - tab - off) {
            ok = false;
            break;
        }
        if (strcmp(nm, name)) continue;
        *at = data_off + off;
        *size = sz;
        target = i;
        found = true;
    }
    if (ok && found && room) {
        uint64_t next = data_end;
        for (uint32_t i = 0; i < count; i++) {
            uint64_t abs = data_off + rd64(t + 24 * i);
            if (abs > *at && abs < next) next = abs;
        }
        *room = next > *at ? next - *at : 0;
    }
    if (ok && found && size_at) *size_at = pfs_off + 16 + 24 * (uint64_t)target + 8;
    free(t);
    return ok && found;
}

// room (optional): the bytes main.npdm may grow to.
static bool exefs_npdm(Nca *n, uint8_t **out, size_t *size, uint64_t *room) {
    NcaSection s;
    uint64_t at, sz;
    if (!exefs_file(n, &s, "main.npdm", &at, &sz, room, NULL) || sz < 0x80 || sz > 0x4000) return false;
    uint8_t *b = malloc((size_t)sz);
    if (!b || !nca_section_read(n, &s, at, b, (size_t)sz) || memcmp(b, "META", 4)) {
        free(b);
        return false;
    }
    *out = b;
    *size = (size_t)sz;
    return true;
}

// The ACID's place in an NPDM (META 0x78/0x7c), when it lies inside.
static bool acid_range(const uint8_t *npdm, size_t n, uint32_t *off, uint32_t *size) {
    if (n < 0x80) return false;
    *off = rd32(npdm + 0x78);
    *size = rd32(npdm + 0x7c);
    return *off >= 0x80 && *size && (uint64_t)*off + *size <= n;
}

// The ACI0's three sections packed tightly (4-byte aligned), so a larger host ACID still fits in the NPDM.
static uint32_t aci_pack(const uint8_t *aci, uint32_t n, uint8_t *out, uint32_t outn) {
    if (n < 0x40 || outn < 0x40 || memcmp(aci, "ACI0", 4)) return 0;
    uint32_t fo = rd32(aci + 0x20), fs = rd32(aci + 0x24);
    uint32_t so = rd32(aci + 0x28), ss = rd32(aci + 0x2c);
    uint32_t ko = rd32(aci + 0x30), ks = rd32(aci + 0x34);
    if ((uint64_t)fo + fs > n || (uint64_t)so + ss > n || (uint64_t)ko + ks > n) return 0;
    uint32_t o = 0x40;
    uint32_t nf = o;
    o = (o + fs + 3) & ~3u;
    uint32_t ns = o;
    o = (o + ss + 3) & ~3u;
    uint32_t nk = o;
    o = (o + ks + 3) & ~3u;
    if (o > outn) return 0;
    memset(out, 0, o);
    memcpy(out, aci, 0x40);
    if (fs) memcpy(out + nf, aci + fo, fs);
    if (ss) memcpy(out + ns, aci + so, ss);
    if (ks) memcpy(out + nk, aci + ko, ks);
    wr32(out + 0x20, nf);
    wr32(out + 0x24, fs);
    wr32(out + 0x28, ns);
    wr32(out + 0x2c, ss);
    wr32(out + 0x30, nk);
    wr32(out + 0x34, ks);
    return o;
}

// A Switch 2 host SeedSwap knows whose signed ACID covers the game's NPDM. The donor's ACID replaces the
// game's, so any size works: equal is a straight swap, smaller shortens the NPDM, larger needs room to grow
// (donor_npdm moves the game's ACI0 after it). False with a sentence in why.
static bool find_donor(const uint8_t *game, size_t gn, uint64_t room, Donor *d, char *why, size_t whyn) {
    memset(d, 0, sizeof(*d));
    VfsEntry *ents = NULL;
    int count = 0, seen = 0;
    uint32_t goff, gsize;
    if (!acid_range(game, gn, &goff, &gsize)) {
        snprintf(why, whyn, "The game's main.npdm is damaged.");
        return false;
    }
    if (vfs_list(VFS_SD, HOSTS_DIR, &ents, &count) != 0) count = 0;
    uint64_t aci_size = rd32(game + 0x74);
    for (int k = 0; k < 2 * count && !d->npdm; k++) {
        int i = k % count;
        bool same = k < count;
        uint64_t id;
        if (!ents[i].is_dir || !hex_id(ents[i].name, &id) || (id >> 56) != 0x04) continue;
        char p[160], w[200] = "", ry[240] = "";
        uint8_t *npdm = NULL, *info = NULL;
        size_t n = 0, in = 0;
        uint32_t off = 0, size = 0;
        snprintf(p, sizeof(p), "%s/%s/main.npdm", HOSTS_DIR, ents[i].name);
        bool ok = read_blob(VFS_SD, p, 0x4000, (void **)&npdm, &n);
        snprintf(p, sizeof(p), "%s/%s/codeinfo.bin", HOSTS_DIR, ents[i].name);
        ok = ok && read_blob(VFS_SD, p, 0x1000, (void **)&info, &in) && in == 0x1a4;
        if (ok && same) seen++;
        if (!ok) snprintf(ry, sizeof(ry), "its main.npdm or codeinfo.bin could not be read");
        else if (npdm_acid_key_bits(npdm, n) != 3072)
            snprintf(ry, sizeof(ry), "its ACID key is not RSA-3072 (%u bits)", npdm_acid_key_bits(npdm, n));
        else if (!npdm_host_ok(npdm, n, id, info, in, w, sizeof(w))) snprintf(ry, sizeof(ry), "%s", w);
        else if (!acid_range(npdm, n, &off, &size) || off != goff)
            snprintf(ry, sizeof(ry), "its ACID sits at 0x%x (size %u), the game's at 0x%x (size %u)", off, size, goff, gsize);
        else if (same ? size != gsize
                      : !(size < gsize ||
                          ((((uint64_t)off + size + 3) & ~3ull) + aci_size <= (uint64_t)gn + room &&
                           (((uint64_t)off + size + 3) & ~3ull) + aci_size <= 0x4000u + STAGE_NPDM_PAD)))
            snprintf(ry, sizeof(ry), "its ACID is %u bytes against the game's %u, in %llu bytes of room", size, gsize,
                     (unsigned long long)room);
        else {
            PolicyLine pol[12];
            int np = stage_policy(game, gn, npdm, n, 0, ents[i].name, pol, 12);
            for (int j2 = 0; j2 < np; j2++)
                if (pol[j2].level == POLICY_BLOCKER || strstr(pol[j2].text, "could not be read"))
                    snprintf(ry, sizeof(ry), "policy: %s", pol[j2].text);
        }
        if (ry[0] && !same) app_log("HOME: host %s not used: %s", ents[i].name, ry);
        ok = ry[0] == 0;
        if (ok) {
            d->id = id;
            d->npdm = npdm;
            d->n = n;
            memcpy(d->info, info, sizeof(d->info));
            npdm = NULL;
            snprintf(d->name, sizeof(d->name), "%s", ents[i].name);
            snprintf(p, sizeof(p), "%s/%s/host.ini", HOSTS_DIR, ents[i].name);
            char *ini = read_text(VFS_SD, p, 4096), *nm = ini ? strstr(ini, "name=") : NULL;
            if (nm && (nm == ini || nm[-1] == '\n')) {
                nm += 5;
                size_t k = strcspn(nm, "\r\n");
                if (k >= sizeof(d->name)) k = sizeof(d->name) - 1;
                if (k) snprintf(d->name, sizeof(d->name), "%.*s", (int)k, nm);
            }
            free(ini);
        }
        free(npdm);
        free(info);
    }
    free(ents);
    if (d->npdm) {
        uint64_t gid = npdm_program(game, gn);
        bool covers = npdm_acid_covers(d->npdm, d->n, gid);
        app_log("HOME: donor %s (%016llx): its ACID %s %016llx%s", d->name, (unsigned long long)d->id,
                covers ? "allows" : "does not allow", (unsigned long long)gid,
                covers ? "" : " -- Loader will refuse the launch");
        return true;
    }
    snprintf(why, whyn, seen ? "None of the Switch 2 hosts SeedSwap knows can sign for this game."
                             : "A Switch 2 game from a dump needs a Switch 2 host to start from HOME. Add one in Hosts (-). "
                               "If SeedSwap still can't read it, turn on signature patches by adding a Switch 1 game to "
                               "HOME, start the host once and try again.");
    return false;
}

// The game's main.npdm with the donor's ACID, in the installed NCA: the changed bytes go in as a delta, then
// the ExeFS hash table entries of their blocks, the section's master hash and the header's hash of the section
// header. When the donor ACID is larger, the NPDM grows into the room stage_image left after main.npdm: the
// game's ACI0 is packed tightly after the ACID and the PFS0 entry's size is updated.
// 1 = done, 0 = it is the donor's already, -1 = error (err).
static int donor_npdm(Nca *n, uint8_t h[0xc00], Deltas *ds, const Donor *d, char *err, size_t errn) {
    NcaSection s;
    uint64_t at, size, room = 0, size_at = 0;
    uint32_t off, len, doff, dlen;
    const char *layout = "The game's code section is laid out in a way SeedSwap can't change.";
    if (!exefs_file(n, &s, "main.npdm", &at, &size, &room, &size_at) || size < 0x80 || size > 0x4000) {
        snprintf(err, errn, "%s", layout);
        return -1;
    }
    uint8_t *old = malloc((size_t)size), *cur = NULL, *old_slot = NULL, *ht = NULL, *nt = NULL, *piece = NULL;
    int r = -1;
    if (!old || !nca_section_read(n, &s, at, old, (size_t)size) || memcmp(old, "META", 4) ||
        !acid_range(old, (size_t)size, &off, &len) || !acid_range(d->npdm, d->n, &doff, &dlen) ||
        off != doff) {
        snprintf(err, errn, "%s", layout);
        goto done;
    }
    uint32_t new_size = (uint32_t)size;
    if (dlen == len) {
        cur = malloc((size_t)size);
        if (!cur) {
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        memcpy(cur, old, (size_t)size);
        memcpy(cur + off, d->npdm + off, len);
        // The META header goes with the ACID: the host's, with the game's process fields and the game's own ACI0
        // and ACID places. A Switch 2 game keeps its own memory for graphics (0x10: Bananza 48 MiB, Pokopia 64), which
        // no ACID holds: Pokopia's and Bananza's are the same past the key (dumps/npdm-compare).
        uint8_t *meta = NULL;
        if (!npdm_for_game(d->npdm, d->n, old, (size_t)size, true, &meta)) {
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        memcpy(cur, meta, 0x70);
        free(meta);
        // The game's own ACI0 stays, but its kernel version and the like must match the new ACID (npdm_fit_acid)
        char fit[200];
        int fitted = npdm_fit_acid(cur, (size_t)size, fit, sizeof(fit));
        if (fitted < 0) {
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        if (fitted) app_log("HOME: main.npdm made to fit %s's signature: %s", d->name, fit);
        if (!memcmp(cur, old, (size_t)size)) {
            r = 0;
            goto done;
        }
        old_slot = old;
    } else if (dlen > len) {
        // The host's ACID is larger: pack the game's ACI0 after it. The META header is the host's, with the game's
        // process fields and the new ACI0 and ACID places.
        uint32_t aci = rd32(old + 0x70), aci_size = rd32(old + 0x74);
        if (aci < 0x40 || (uint64_t)aci + aci_size > size || memcmp(old + aci, "ACI0", 4)) {
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        uint8_t *aci_packed = malloc(aci_size ? (size_t)aci_size : 1);
        if (!aci_packed) {
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        uint32_t aci_new = aci_pack(old + aci, aci_size, aci_packed, aci_size);
        if (!aci_new) {
            free(aci_packed);
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        uint32_t aci_off = (off + dlen + 0xfu) & ~0xfu;
        new_size = aci_off + aci_new;
        uint64_t avail = size + room;
        if ((uint64_t)new_size > avail) {
            aci_off = (off + dlen + 3u) & ~3u;
            new_size = aci_off + aci_new;
        }
        if ((uint64_t)new_size > avail || new_size > 0x4000u + STAGE_NPDM_PAD) {
            free(aci_packed);
            snprintf(err, errn, "The game's main.npdm has no room for %s's larger signature (%u bytes needed, %llu "
                     "available).", d->name, (unsigned)new_size, (unsigned long long)avail);
            goto done;
        }
        cur = calloc(1, new_size);
        if (!cur) {
            free(aci_packed);
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        uint8_t *meta = NULL;
        if (!npdm_for_game(d->npdm, d->n, old, (size_t)size, true, &meta)) {
            free(aci_packed);
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        memcpy(cur, meta, 0x70);
        free(meta);
        wr32(cur + 0x70, aci_off);
        wr32(cur + 0x74, aci_new);
        wr32(cur + 0x78, off);
        wr32(cur + 0x7c, dlen);
        memcpy(cur + off, d->npdm + doff, dlen);
        memcpy(cur + aci_off, aci_packed, aci_new);
        free(aci_packed);
        char fit[200];
        int fitted = npdm_fit_acid(cur, (size_t)new_size, fit, sizeof(fit));
        if (fitted < 0) {
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        if (fitted) app_log("HOME: main.npdm made to fit %s's signature: %s", d->name, fit);
        old_slot = malloc((size_t)new_size);
        if (!old_slot || !nca_section_read(n, &s, at, old_slot, (size_t)new_size)) {
            snprintf(err, errn, "The game's code section can't be read.");
            goto done;
        }
    } else {
        // The host's ACID is smaller, so the game's own ACI0 (what it asks to be allowed) does not fit it:
        // take the host's ACI0 as well, with the game's program ID, exactly as running the game in place of the host
        // does. The META header is the host's, with the game's process fields and the new ACI0 and ACID places.
        uint32_t aci = rd32(old + 0x70), aci_size = rd32(old + 0x74);
        uint32_t daci = rd32(d->npdm + 0x70), daci_size = rd32(d->npdm + 0x74);
        if (aci < 0x40 || (uint64_t)aci + aci_size > size || memcmp(old + aci, "ACI0", 4) || daci < 0x40 ||
            (uint64_t)daci + daci_size > d->n || memcmp(d->npdm + daci, "ACI0", 4)) {
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        uint8_t *aci_buf = malloc(daci_size ? (size_t)daci_size : 1);
        uint8_t *aci_packed = malloc(daci_size ? (size_t)daci_size : 1);
        if (!aci_buf || !aci_packed) {
            free(aci_buf);
            free(aci_packed);
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        memcpy(aci_buf, d->npdm + daci, daci_size);
        wr64(aci_buf + 0x10, rd64(h + 0x210) ? rd64(h + 0x210) : rd64(old + aci + 0x10));
        uint32_t aci_new = aci_pack(aci_buf, daci_size, aci_packed, daci_size);
        free(aci_buf);
        if (!aci_new) {
            free(aci_packed);
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        uint32_t aci_off = (off + dlen + 0xfu) & ~0xfu;
        new_size = aci_off + aci_new;
        uint64_t avail = size + room;
        if (new_size > size && (uint64_t)new_size > avail) {
            aci_off = (off + dlen + 3u) & ~3u;
            new_size = aci_off + aci_new;
        }
        if ((new_size > size && (uint64_t)new_size > avail) || new_size > 0x4000u + STAGE_NPDM_PAD) {
            free(aci_packed);
            snprintf(err, errn, "The game's main.npdm has no room for %s's signature (%u bytes needed, %llu available).",
                     d->name, (unsigned)new_size, (unsigned long long)avail);
            goto done;
        }
        cur = calloc(1, new_size);
        if (!cur) {
            free(aci_packed);
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        uint8_t *meta = NULL;
        if (!npdm_for_game(d->npdm, d->n, old, (size_t)size, true, &meta)) {
            free(aci_packed);
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
        memcpy(cur, meta, 0x70);
        free(meta);
        wr32(cur + 0x70, aci_off);
        wr32(cur + 0x74, aci_new);
        wr32(cur + 0x78, off);
        wr32(cur + 0x7c, dlen);
        memcpy(cur + off, d->npdm + doff, dlen);
        memcpy(cur + aci_off, aci_packed, aci_new);
        free(aci_packed);
        char fit[200];
        int fitted = npdm_fit_acid(cur, (size_t)new_size, fit, sizeof(fit));
        if (fitted < 0) {
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        if (fitted) app_log("HOME: main.npdm made to fit %s's signature: %s", d->name, fit);
        old_slot = malloc((size_t)new_size);
        if (!old_slot || !nca_section_read(n, &s, at, old_slot, (size_t)new_size)) {
            snprintf(err, errn, "The game's code section can't be read.");
            goto done;
        }
    }
    uint8_t *fs = h + 0x400 + 0x200 * s.index;
    uint32_t bs = rd32(fs + 0x28), layers = rd32(fs + 0x2c);
    uint64_t ht_off = rd64(fs + 0x30), ht_size = rd64(fs + 0x38), pfs_off = rd64(fs + 0x40), pfs_size = rd64(fs + 0x48);
    uint64_t blocks = bs ? (pfs_size + bs - 1) / bs : 0;
    if (layers != 2 || bs < 0x200 || bs > (1u << 24) || (bs & (bs - 1)) || ht_size > (1u << 20) || ht_size < blocks * 32 ||
        ht_off + ht_size > s.end - s.start || at < pfs_off || at + new_size > pfs_off + pfs_size ||
        size_at < pfs_off || size_at + 8 > pfs_off + pfs_size) {
        snprintf(err, errn, "%s", layout);
        goto done;
    }
    ht = malloc((size_t)ht_size);
    nt = malloc((size_t)ht_size);
    piece = malloc(bs);
    uint8_t digest[32];
    if (!ht || !nt || !piece || !nca_section_read(n, &s, ht_off, ht, (size_t)ht_size)) {
        snprintf(err, errn, "The game's code section can't be read.");
        goto done;
    }
    fsha256(ht, (size_t)ht_size, digest);
    if (memcmp(digest, fs + 0x08, 32)) {
        snprintf(err, errn, "%s", layout);
        goto done;
    }
    memcpy(nt, ht, (size_t)ht_size);
    uint64_t b0 = (at - pfs_off) / bs, b1 = (at + new_size - 1 - pfs_off) / bs;
    bool size_changed = new_size != size;
    uint64_t pb = size_changed ? (size_at - pfs_off) / bs : 0;
    bool pb_in = size_changed && pb >= b0 && pb <= b1;
    for (uint64_t b = b0; b <= b1; b++) {
        size_t pl = (b + 1) * bs <= pfs_size ? bs : (size_t)(pfs_size - b * bs);
        if (!nca_section_read(n, &s, pfs_off + b * bs, piece, pl)) {
            snprintf(err, errn, "The game's code section can't be read.");
            goto done;
        }
        int mode = block_mode(piece, pl, bs, ht + 32 * b);
        if (mode < 0) {
            snprintf(err, errn, "The game's code section fails its own checksums.");
            goto done;
        }
        // this block's bytes of the new NPDM
        uint64_t bstart = pfs_off + b * bs, lo = at > bstart ? at : bstart;
        uint64_t hi = at + new_size < bstart + pl ? at + new_size : bstart + pl;
        if (lo < hi) memcpy(piece + (lo - bstart), cur + (lo - at), (size_t)(hi - lo));
        if (pb_in && b == pb) {
            if (size_at + 8 > bstart + pl) {
                snprintf(err, errn, "%s", layout);
                goto done;
            }
            wr64(piece + (size_at - bstart), new_size);
        }
        block_hash(piece, pl, bs, mode, nt + 32 * b);
    }
    if (size_changed && !pb_in) {
        size_t pl = (pb + 1) * bs <= pfs_size ? bs : (size_t)(pfs_size - pb * bs);
        if (!nca_section_read(n, &s, pfs_off + pb * bs, piece, pl)) {
            snprintf(err, errn, "The game's code section can't be read.");
            goto done;
        }
        int mode = block_mode(piece, pl, bs, ht + 32 * pb);
        if (mode < 0) {
            snprintf(err, errn, "The game's code section fails its own checksums.");
            goto done;
        }
        if (size_at + 8 > pfs_off + pb * bs + pl) {
            snprintf(err, errn, "%s", layout);
            goto done;
        }
        wr64(piece + (size_at - (pfs_off + pb * bs)), new_size);
        block_hash(piece, pl, bs, mode, nt + 32 * pb);
    }
    if (!delta_add(ds, s.start + at, old_slot, cur, (size_t)new_size) ||
        !delta_add(ds, s.start + ht_off + 32 * b0, ht + 32 * b0, nt + 32 * b0, (size_t)(32 * (b1 - b0 + 1))) ||
        (size_changed && !pb_in &&
         !delta_add(ds, s.start + ht_off + 32 * pb, ht + 32 * pb, nt + 32 * pb, 32))) {
        snprintf(err, errn, "Not enough memory.");
        goto done;
    }
    if (size_changed) {
        uint8_t o8[8], n8[8];
        wr64(o8, size);
        wr64(n8, new_size);
        if (!delta_add(ds, s.start + size_at, o8, n8, 8)) {
            snprintf(err, errn, "Not enough memory.");
            goto done;
        }
    }
    fsha256(nt, (size_t)ht_size, fs + 0x08);
    fsha256(fs, 0x200, h + 0x280 + 0x20 * s.index);
    r = 1;
done:
    if (old_slot && old_slot != old) free(old_slot);
    free(old);
    free(cur);
    free(ht);
    free(nt);
    free(piece);
    return r;
}

// Marks a program NCA's header for SeedSwap's plugin (sigcmd.h SIGCMD_CV_*): FS then hands Loader sig (0x100 or
// 0x180 bytes) and hash in place of the header's own second signature and hash. The signature goes where FS
// reads it: a 0x100-byte one in the second signature's place, a 0x180-byte one ending where that ends. The
// first signature, which FS's patched check no longer needs, makes room for the mark.
static void mark_header(uint8_t h[0xc00], const uint8_t *sig, uint32_t size, const uint8_t hash[32]) {
    uint32_t at = 0x200 - size;
    memmove(h + at, sig, size);
    memset(h, 0, at);
    memcpy(h, SIGCMD_CV_MAGIC, 8);
    wr32(h + SIGCMD_CV_PLACE, at);
    wr32(h + SIGCMD_CV_PLACE + 4, size);
    fsha256(h + 0x200, 0x200, h + SIGCMD_CV_BOUND);
    memcpy(h + SIGCMD_CV_HASH, hash, 32);
}

static int ph_write(void *placeholder, uint64_t off, const void *buf, size_t n) {
    return home_placeholder_write(placeholder, (int64_t)off, buf, n);
}

// A program's code info record and the plugin's header mark, then the header encrypted as FS reads it, into enc.
// h is the header as installed. True when enc replaces the stored header (SeedSwap changed it, or it was in clear).
static bool header_finish(Job *j, const Item *it, const Nca *n, uint8_t h[0xc00], bool changed, bool signed_by_donor,
                          uint8_t enc[0xc00]) {
    if (it->plain && h[0x205] == NCA_PROGRAM && j->info_count < MAX_CODEINFO) {
        CodeInfo *ci = &j->infos[j->info_count++];
        ci->program = rd64(h + 0x210);
        memset(ci->entry, 0, sizeof(ci->entry));
        fsha256(h + 0x200, 0x200, ci->entry);   // the hash FS computes for the header as installed
        if (signed_by_donor)
            memcpy(ci->entry + 0x20, j->donor.info, 0x1a4);   // the host's own code data, flag 1
        else
            fsha256(h + 0x200, 0x200, ci->entry + 0x20 + 0x180);
    }
    // What Loader checks the program with: the host's signature and header hash, or the dump's own header's
    // when SeedSwap changed the header. FS hands Loader the installed header's own, so the header is marked
    // when those differ (SeedSwap's plugin; the HEN of ouncebrew/kaihen#34 reads the code info file instead).
    if (h[0x205] == NCA_PROGRAM && (signed_by_donor || it->plain || changed)) {
        const uint8_t *sig = n->header + 0x100;
        uint32_t size = 0x100;
        uint8_t hash[32], now[32];
        if (signed_by_donor) {
            sig = j->donor.info;
            for (int k = 0x100; k < 0x180; k++)   // a 3072-bit key's signature fills 0x180 bytes
                if (j->donor.info[k]) size = 0x180;
            memcpy(hash, j->donor.info + 0x180, 32);
        } else {
            fsha256(n->header + 0x200, 0x200, hash);
        }
        fsha256(h + 0x200, 0x200, now);
        if (size != 0x100 || memcmp(hash, now, 32) || memcmp(sig, h + 0x100, 0x100)) {
            mark_header(h, sig, size, hash);
            app_log("HOME: %s: header marked for the plugin (%s signature, 0x%x bytes)", n->e->name,
                    signed_by_donor ? j->donor.name : "the dump's", size);
        }
    }
    if (it->plain) {
        changed = true;
        aes128_xts_encrypt(it->pkg->header_key, 0, h, enc, 0xc00);
    } else if (changed) {
        aes128_xts_encrypt(it->pkg->header_key, 0, h, enc, 0xc00);
        if (h[0x205] == NCA_PROGRAM && j->info_count < MAX_CODEINFO) {
            // Loader checks the original header's second signature against the game's NPDM key, using the hash
            // FS gives it. FS now hashes the changed header; the loader swaps in the original block.
            CodeInfo *ci = &j->infos[j->info_count++];
            ci->program = rd64(h + 0x210);
            uint8_t *e = ci->entry;
            memset(e, 0, sizeof(ci->entry));
            fsha256(h + 0x200, 0x200, e);
            memcpy(e + 0x20, n->header + 0x100, 0x100);
            fsha256(n->header + 0x200, 0x200, e + 0x20 + 0x180);
            e[0x20 + 0x1a0] = 1;
        }
    }
    return changed;
}

// ---- Program NCAs made again (HOME_FILES_STUB, HOME_FILES_LIBRARY), in clear: the code section first (the
// dump's ExeFS with SeedSwap's changes, or the library copy's code with the dump's main.npdm), then the RomFS
// section: one small file (the game's files come from its library copy on the SD card through kaiHEN), or the
// library copy's romfs.bin under a hash tree made while it is copied. The header keeps the dump's fields but
// its sections, and Loader checks the program with the dump's own signature (code info record, header mark).

// The files of a PFS0 image in memory (names and data point into it); -1 when it isn't one.
static int pfs_files(const uint8_t *p, size_t n, StagePfsFile *out, int max) {
    if (n < 16 || memcmp(p, "PFS0", 4)) return -1;
    uint32_t count = rd32(p + 4), strs = rd32(p + 8);
    size_t tab = 16 + 24 * (size_t)count + strs;
    if (!count || count > (uint32_t)max || tab > n) return -1;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = p + 16 + 24 * i;
        uint64_t off = rd64(e), sz = rd64(e + 8);
        uint32_t no = rd32(e + 16);
        const char *name = (const char *)p + 16 + 24 * (size_t)count + no;
        if (no >= strs || !memchr(name, 0, strs - no) || off > n - tab || sz > n - tab - off) return -1;
        out[i] = (StagePfsFile){name, p + tab + off, (size_t)sz};
    }
    return (int)count;
}

// The dump's ExeFS (a PFS0) as installed: decrypted, with SeedSwap's changes (deltas) in it.
static uint8_t *code_pfs(Nca *n, const Deltas *ds, size_t *size, char *err, size_t errn) {
    NcaSection s = {0};
    uint64_t at = 0, len = 0;
    uint8_t *p = NULL;
    if (nca_section(n, 1, 0, &s) && !s.sparse && s.hash_type == 2) {
        at = rd64(s.fs + 0x40);
        len = rd64(s.fs + 0x48);
    }
    if (len < 16 || len > STAGE_EXEFS_MAX || at + len > s.end - s.start) {
        snprintf(err, errn, "The game's code section is laid out in a way SeedSwap can't change.");
        return NULL;
    }
    if (!(p = malloc((size_t)len))) {
        snprintf(err, errn, "Not enough memory.");
        return NULL;
    }
    if (!nca_section_read(n, &s, at, p, (size_t)len)) {
        free(p);
        snprintf(err, errn, "The dump could not be read (%s).", n->err[0] ? n->err : vfs_last_error());
        return NULL;
    }
    deltas_apply(ds, s.start + at, p, (size_t)len);
    *size = (size_t)len;
    return p;
}

static uint8_t *read_all(const char *path, size_t max, size_t *size) {
    int64_t n = -1;
    if (vfs_stat(VFS_SD, path, NULL, &n) || n <= 0 || (uint64_t)n > max) return NULL;
    VfsFile *f = vfs_open(VFS_SD, path, false);
    uint8_t *b = f ? malloc((size_t)n) : NULL;
    size_t got = 0;
    bool ok = b && vfs_read(f, 0, b, (size_t)n, &got) == 0 && got == (size_t)n;
    if (f) vfs_close(f);
    if (!ok) {
        free(b);
        return NULL;
    }
    *size = (size_t)n;
    return b;
}

// The code section's PFS0: the dump's files (stub), or the library copy's modules with the dump's main.npdm.
static uint8_t *new_code(const Job *j, const uint8_t *dump, size_t dump_n, size_t *size, char *err, size_t errn) {
    StagePfsFile d[STAGE_MAX_FILES + 2], l[STAGE_MAX_FILES + 2], f[STAGE_MAX_FILES + 2];
    int dn = pfs_files(dump, dump_n, d, STAGE_MAX_FILES + 2), fn = 0;
    uint8_t *lib = NULL, *out = NULL;
    size_t lib_n = 0;
    if (dn < 0) {
        snprintf(err, errn, "The game's code section can't be read.");
        return NULL;
    }
    if (j->t.files == HOME_FILES_LIBRARY) {
        int ln = (lib = read_all(j->t.exefs, STAGE_EXEFS_MAX, &lib_n)) ? pfs_files(lib, lib_n, l, STAGE_MAX_FILES + 2) : -1;
        bool npdm = false;
        for (int i = 0; i < dn; i++)
            if (!strcmp(d[i].name, "main.npdm")) {
                f[fn++] = d[i];
                npdm = true;
            }
        for (int i = 0; i < ln; i++)
            if (strcmp(l[i].name, "main.npdm")) f[fn++] = l[i];
        if (ln < 0 || !npdm || fn < 2) {
            snprintf(err, errn, "The game's code in the library (%s) can't be read.", j->t.exefs);
            free(lib);
            return NULL;
        }
    } else {
        for (int i = 0; i < dn; i++) f[fn++] = d[i];
    }
    size_t head = stage_pfs0_header(f, fn, NULL), total = head;
    for (int i = 0; i < fn; i++) total += f[i].size;
    if ((out = malloc(total))) {
        stage_pfs0_header(f, fn, out);
        size_t at = head;
        for (int i = 0; i < fn; i++) {
            memcpy(out + at, f[i].data, f[i].size);
            at += f[i].size;
        }
        *size = total;
    } else {
        snprintf(err, errn, "Not enough memory.");
    }
    free(lib);
    return out;
}

typedef struct {
    const uint8_t *mem;   // the image in memory, or
    VfsFile *f;           // read from the card
} RomfsSource;

static bool program_rebuild(Job *j, int index, Nca *n, uint8_t h[0xc00], const Deltas *ds, bool signed_by_donor,
                            ProgressFn cb, int64_t *done, bool *stopped, char *err, size_t errn) {
    Item *it = &j->items[index];
    static const char NOTE[] = "The game's files are in SeedSwap's library copy.\n";
    StagePfsFile note = {"seedswap.txt", (const uint8_t *)NOTE, sizeof(NOTE) - 1};
    uint8_t *dump = NULL, *code = NULL, *head = NULL, *tiny = NULL, *lv[NUPKG_IVFC_LEVELS] = {0}, fs[0x200], master[32],
            enc[0xc00], ph[16];
    size_t dump_n = 0, code_n = 0, head_n = 0, tiny_n = 0;
    uint64_t code_sec = 0;
    bool ok = false, placed = false;
    Wb *w = NULL;
    RomfsSource src = {0};
    uint64_t romfs = 0;
    err[0] = 0;
    if (!(dump = code_pfs(n, ds, &dump_n, err, errn)) || !(code = new_code(j, dump, dump_n, &code_n, err, errn)))
        goto out;
    if (!nupkg_pfs_head(code, code_n, fs, &head, &head_n, &code_sec)) {
        snprintf(err, errn, "Not enough memory.");
        goto out;
    }
    if (j->t.files == HOME_FILES_LIBRARY) {
        if (!(src.f = vfs_open(VFS_SD, j->t.romfs, false))) {
            snprintf(err, errn, "The game's files in the library (%s) can't be opened (%s).", j->t.romfs, vfs_last_error());
            goto out;
        }
        romfs = (uint64_t)vfs_size(src.f);
    } else {
        if (!(tiny = nupkg_small_romfs(&note, 1, &tiny_n))) {
            snprintf(err, errn, "Not enough memory.");
            goto out;
        }
        src.mem = tiny;
        romfs = tiny_n;
    }
    NupkgTree tr;
    nupkg_tree(romfs, &tr);
    const uint64_t code_at = 0xc00, romfs_at = code_at + code_sec, total = romfs_at + tr.total;
    memcpy(h + 0x200, "NCA3", 4);
    memset(h + 0x230, 0, 16);   // no rights ID: nothing is encrypted
    memset(h + 0x240, 0, 0xc0);
    memset(h + 0x400, 0, 0x800);
    wr64(h + 0x208, total);
    wr32(h + 0x240, (uint32_t)(code_at / 0x200));
    wr32(h + 0x244, (uint32_t)(romfs_at / 0x200));
    wr32(h + 0x250, (uint32_t)(romfs_at / 0x200));
    wr32(h + 0x254, (uint32_t)(total / 0x200));
    memcpy(h + 0x400, fs, 0x200);
    for (int i = 0; i < NUPKG_IVFC_LEVELS - 1; i++) {
        size_t padded = (size_t)((tr.size[i] + NUPKG_IVFC_BLOCK - 1) / NUPKG_IVFC_BLOCK * NUPKG_IVFC_BLOCK);
        if (!(lv[i] = calloc(1, padded))) {
            snprintf(err, errn, "Not enough memory for the game's hash table.");
            goto out;
        }
    }
    if (home_placeholder_create(it->id, ph, (int64_t)total)) {
        snprintf(err, errn, "No room for the game data could be made (%s).", home_last_error());
        goto out;
    }
    placed = true;
    if (!(w = wb_start(ph_write, ph, home_last_error, CHUNK))) {
        snprintf(err, errn, "Not enough memory.");
        goto out;
    }
    char text[80];
    snprintf(text, sizeof(text), "Copying game data (%d of %d)", index + 1, j->item_count);
    uint64_t t0 = plat_ms();
    static const uint8_t zero[0x200];
    size_t pad = (size_t)(code_sec - head_n - code_n);
    ok = wb_write(w, code_at, head, head_n) && wb_write(w, code_at + head_n, code, code_n) &&
         (!pad || wb_write(w, code_at + head_n + code_n, zero, pad));
    // the files, block by block hashed into level 4 (the last block padded with zeros)
    for (uint64_t pos = 0; ok && pos < romfs;) {
        size_t k = romfs - pos < CHUNK ? (size_t)(romfs - pos) : CHUNK, got = 0;
        size_t kp = (k + NUPKG_IVFC_BLOCK - 1) / NUPKG_IVFC_BLOCK * NUPKG_IVFC_BLOCK;
        uint8_t *buf = wb_buf(w);
        if (src.mem) memcpy(buf, src.mem + pos, k);
        else if (vfs_read(src.f, (int64_t)pos, buf, k, &got) || got != k) {
            snprintf(err, errn, "The game's files in the library could not be read (%s).", vfs_last_error());
            ok = false;
            break;
        }
        memset(buf + k, 0, kp - k);
        for (size_t b = 0; b < kp; b += NUPKG_IVFC_BLOCK)
            fsha256(buf + b, NUPKG_IVFC_BLOCK, lv[NUPKG_IVFC_LEVELS - 2] + (pos + b) / NUPKG_IVFC_BLOCK * 32);
        if (!wb_put(w, romfs_at + tr.off[NUPKG_IVFC_LEVELS - 1] + pos, kp)) {
            snprintf(err, errn, "Writing the game data failed (%s).", wb_error(w));
            ok = false;
            break;
        }
        pos += k;
        *done += (int64_t)k;
        if (cb && !cb(j->info.bytes ? (float)((double)*done / (double)j->info.bytes) : -1.0f, text)) {
            *stopped = true;
            snprintf(err, errn, "Stopped.");
            ok = false;
        }
    }
    // the levels above, each from the one below, then the top block's hash in the section's header
    for (int i = NUPKG_IVFC_LEVELS - 2; ok && i > 0; i--)
        for (uint64_t o = 0; o < tr.size[i]; o += NUPKG_IVFC_BLOCK)
            fsha256(lv[i] + o, NUPKG_IVFC_BLOCK, lv[i - 1] + o / NUPKG_IVFC_BLOCK * 32);
    for (int i = 0; ok && i < NUPKG_IVFC_LEVELS - 1; i++)
        ok = wb_write(w, romfs_at + tr.off[i], lv[i], (size_t)((tr.size[i] + NUPKG_IVFC_BLOCK - 1) / NUPKG_IVFC_BLOCK *
                                                               NUPKG_IVFC_BLOCK));
    if (ok) {
        fsha256(lv[0], NUPKG_IVFC_BLOCK, master);
        nupkg_tree_fs(&tr, master, h + 0x600);
        fsha256(h + 0x400, 0x200, h + 0x280);
        fsha256(h + 0x600, 0x200, h + 0x2a0);
        header_finish(j, it, n, h, true, signed_by_donor, enc);
        ok = wb_write(w, 0, enc, sizeof(enc));
    }
    if (!ok && !err[0]) snprintf(err, errn, "Writing the game data failed (%s).", wb_error(w));
    if (ok && !wb_finish(w)) {
        snprintf(err, errn, "Writing the game data failed (%s).", wb_error(w));
        ok = false;
    }
    if (ok) {
        uint64_t ms = plat_ms() - t0;
        app_log("HOME: %s made again %s: code %zu bytes, files %llu bytes, %llu bytes in %.1f s", n->e->name,
                j->t.files == HOME_FILES_LIBRARY ? "from the library copy" : "with its code only", code_n,
                (unsigned long long)romfs, (unsigned long long)total, (double)ms / 1000);
        it->size = total;
    }
out:
    wb_free(w);
    if (ok && home_content_register(it->id, ph)) {
        snprintf(err, errn, "The game data could not be registered (%s).", home_last_error());
        ok = false;
    }
    if (!ok && placed) home_placeholder_delete(ph);
    if (src.f) vfs_close(src.f);
    for (int i = 0; i < NUPKG_IVFC_LEVELS - 1; i++) free(lv[i]);
    free(dump);
    free(code);
    free(head);
    free(tiny);
    return ok;
}

static bool install_item(Job *j, int index, ProgressFn cb, int64_t *done, bool *stopped, char *err, size_t errn) {
    Item *it = &j->items[index];
    Nca n;
    if (!nca_open(it->pkg, it->entry, &n, err, errn)) return false;
    uint8_t h[0xc00], enc[0xc00];
    memcpy(h, n.header, sizeof(h));
    int changed = fix_header(&n, h, err, errn);
    if (changed < 0) { nca_close(&n); return false; }
    Deltas ds = {0};
    char made_up_name[0x200] = "";
    int control = 0;
    uint8_t *built = NULL;
    size_t built_n = 0;
    if (h[0x205] == NCA_CONTROL && j->icon) {
        char why[160];
        if (!it->pkg->have_header_key) snprintf(why, sizeof(why), "prod.keys is needed for a new icon");
        else built = control_icon(&n, j->icon, j->icon_n, &built_n, &control, made_up_name, why, sizeof(why));
        if (built) {
            app_log("HOME: %s: control data made again with the chosen icon (%zu bytes)", n.e->name, j->icon_n);
            control_keep(&n, h, it->pkg->header_key, j->info.app_id, it->id);
            memcpy(h, built, sizeof(h));
            j->icon_used = true;
        } else {
            app_log("HOME: %s: the dump's icon kept: %s", n.e->name, why);
            j->icon_kept = true;
        }
    }
    if (h[0x205] == NCA_CONTROL && !built) control = control_fix(&n, h, &ds, made_up_name);
    if (control || built) changed = 1;
    if (control & CONTROL_NO_BCAT) app_log("HOME: %s: control data says the game has no BCAT", n.e->name);
    if (control & CONTROL_SAVE)
        app_log("HOME: %s: control data had no save sizes; account save 256 MiB, journal 128 MiB, temporary storage "
                "128 MiB", n.e->name);
    if (control & CONTROL_NAME) app_log("HOME: %s: made-up game name spaced: \"%s\"", n.e->name, made_up_name);
    if (control & CONTROL_CLIPS) app_log("HOME: %s: control data had video clips off; now on", n.e->name);
    bool signed_by_donor = false;
    if (it->plain && h[0x205] == NCA_PROGRAM && j->donor.npdm && it->donor_sig) {
        int r = donor_npdm(&n, h, &ds, &j->donor, err, errn);
        if (r < 0) {
            deltas_free(&ds);
            nca_close(&n);
            return false;
        }
        signed_by_donor = true;
        if (r) app_log("HOME: %s: main.npdm carries %s's signed ACID", n.e->name, j->donor.name);
    }
    if (h[0x205] == NCA_PROGRAM && j->t.files != HOME_FILES_DUMP) {
        bool ok = program_rebuild(j, index, &n, h, &ds, signed_by_donor, cb, done, stopped, err, errn);
        deltas_free(&ds);
        nca_close(&n);
        return ok;
    }
    changed = header_finish(j, it, &n, h, changed, signed_by_donor, enc);
    uint64_t total = built ? built_n : n.size;
    it->size = total;
    uint8_t ph[16];
    if (home_placeholder_create(it->id, ph, (int64_t)total)) {
        snprintf(err, errn, "No room for the game data could be made (%s).", home_last_error());
        free(built);
        deltas_free(&ds);
        nca_close(&n);
        return false;
    }
    // read (and changed) here, written into the placeholder by the writer thread meanwhile
    Wb *w = wb_start(ph_write, ph, home_last_error, CHUNK);
    bool ok = w != NULL;
    if (!ok) snprintf(err, errn, "Not enough memory.");
    char text[80];
    snprintf(text, sizeof(text), "Copying game data (%d of %d)", index + 1, j->item_count);
    uint64_t t0 = plat_ms();
    for (uint64_t off = 0; ok && off < total;) {
        size_t k = total - off < CHUNK ? (size_t)(total - off) : CHUNK;
        uint8_t *buf = wb_buf(w);
        if (built) {
            memcpy(buf, built + off, k);
        } else if (!nca_read_raw(&n, off, buf, k)) {
            snprintf(err, errn, "The dump could not be read (%s).", vfs_last_error());
            ok = false;
            break;
        }
        deltas_apply(&ds, off, buf, k);
        if (!off && changed) memcpy(buf, enc, k < sizeof(enc) ? k : sizeof(enc));
        if (!wb_put(w, off, k)) {
            snprintf(err, errn, "Writing the game data failed (%s).", wb_error(w));
            ok = false;
            break;
        }
        off += k;
        *done += (int64_t)k;
        if (cb && !cb(j->info.bytes ? (float)((double)*done / (double)j->info.bytes) : -1.0f, text)) {
            *stopped = true;
            snprintf(err, errn, "Stopped.");
            ok = false;
        }
    }
    if (ok && !wb_finish(w)) {
        snprintf(err, errn, "Writing the game data failed (%s).", wb_error(w));
        ok = false;
    }
    if (ok) {
        uint64_t ms = plat_ms() - t0;
        app_log("HOME: %s copied in %.1f s (%.0f MB/s), %s, waited %.1f s for the card", n.e->name, (double)ms / 1000,
                ms ? (double)total / 1e3 / (double)ms : 0.0, wb_threaded(w) ? "written behind" : "written in one thread",
                (double)wb_wait_ms(w) / 1000);
    }
    wb_free(w);   // the writer is done with the placeholder after this
    free(built);
    deltas_free(&ds);
    nca_close(&n);
    if (ok && home_content_register(it->id, ph)) {
        snprintf(err, errn, "The game data could not be registered (%s).", home_last_error());
        ok = false;
    }
    if (!ok) home_placeholder_delete(ph);
    return ok;
}

// Bytes of extended data a packaged content list carries after its content (meta) infos: an update's patch
// history, sized by its extended header (u32 at +0xc). 0 for other types.
static size_t extended_data_size(const uint8_t *c) {
    uint16_t ext = rd16(c + 0xe);
    return c[0xc] == META_PATCH && ext >= 0x10 ? rd32(c + 0x20 + 0xc) : 0;
}

// ncm's content meta, laid out as ncm's own converter does: header, the extended header as packaged, the Meta
// NCA's own info, the content infos (delta fragments left out: they are not installed), the content meta infos,
// then the extended data. The extended data must be there: the extended header gives its size, and the database
// entry is read by that size (an update without it failed with 2808-1226 "Unable to load data").
static uint8_t *meta_blob(const Job *j, const Meta *m, size_t *size) {
    const uint8_t *c = m->cnmt;
    uint16_t ext = rd16(c + 0xe), records = rd16(c + 0x10), metas = rd16(c + 0x12);
    size_t data_at = 0x20 + ext + 0x38 * (size_t)records + 0x10 * (size_t)metas, data = extended_data_size(c);
    if (data_at + data > m->cnmt_size) return NULL;
    int kept = 0;
    for (unsigned r = 0; r < records; r++) kept += c[0x20 + ext + 0x38 * r + 0x36] != 6;
    size_t n = 8 + ext + 0x18 * (size_t)(kept + 1) + 0x10 * (size_t)metas + data;
    uint8_t *b = calloc(1, n);
    if (!b) return NULL;
    wr16(b, ext);
    wr16(b + 2, (uint16_t)(kept + 1));
    wr16(b + 4, metas);
    b[6] = c[0x14];   // attributes
    // [17.0.0+] the platform: 0 Nx, 1 Ounce (Switch 2). Switch 2 dumps rebuilt from snapshots say 0 here too; a
    // Switch 2 title gets 1. Content attributes stay as dumped (Switch 2 containers 1, the meta NCA's own entry
    // then too). A Switch 2 game dumped in the Switch 1 format keeps 0: ns compares the platform with what FS
    // reports for the program (0 for attributes 0) and, as they differ, hands Loader the launch form that starts
    // it (console 2026-11-28; with attributes 1 on every content Loader refused it, 2009-0004). Loader then opens
    // the code with attributes 1, which the loader's NCA.Reader hook serves.
    bool s2 = (rd64(c) >> 56) == 0x04, s2_container = false;
    for (unsigned r = 0; r < records; r++) s2_container |= c[0x20 + ext + 0x38 * r + 0x20 + 0x15] != 0;
    b[7] = c[0xd] ? c[0xd] : s2 ? 1 : 0;
    memcpy(b + 8, c + 0x20, ext);
    uint8_t *info = b + 8 + ext;
    const Item *mi = &j->items[m->item];
    memcpy(info, mi->id, 16);
    wr32(info + 0x10, (uint32_t)mi->size);
    info[0x14] = (uint8_t)(mi->size >> 32);
    if (s2_container) info[0x15] = 1;
    info += 0x18;   // type (meta) and id offset stay 0
    for (unsigned r = 0; r < records; r++) {
        const uint8_t *rec = c + 0x20 + ext + 0x38 * r;
        if (rec[0x36] == 6) continue;
        memcpy(info, rec + 0x20, 0x18);
        for (int k = 0; k < j->item_count; k++)   // as installed: control data made again has another size
            if (!memcmp(j->items[k].id, rec + 0x20, 16)) {
                wr32(info + 0x10, (uint32_t)j->items[k].size);
                info[0x14] = (uint8_t)(j->items[k].size >> 32);
            }
        info += 0x18;
    }
    memcpy(info, c + 0x20 + ext + 0x38 * (size_t)records, 0x10 * (size_t)metas + data);
    *size = n;
    return b;
}

// kaiHEN's code_verification.bin (klfs.h) for each folder the programs run from: the records of every program
// in it, one after another.
static bool write_codeinfos(const Job *j, char *err, size_t errn) {
    for (int p = 0; p < j->program_count; p++) {
        const uint64_t folder = j->programs[p] & ~0xfffull;
        bool before = false;
        for (int k = 0; k < p; k++) before |= (j->programs[k] & ~0xfffull) == folder;
        if (before) continue;
        uint8_t data[MAX_CODEINFO * CODEINFO_ENTRY];
        int count = 0;
        for (int i = 0; i < j->info_count; i++)
            if ((j->infos[i].program & ~0xfffull) == folder)
                memcpy(data + CODEINFO_ENTRY * count++, j->infos[i].entry, CODEINFO_ENTRY);
        if (!count) continue;
        char path[128], dir[64];
        klfs_dir(folder, dir, sizeof(dir));
        klfs_code_verification_path(folder, path, sizeof(path));
        if (!mkdirs(VFS_SD, dir) || !write_whole(path, data, (size_t)count * CODEINFO_ENTRY)) {
            snprintf(err, errn, "%s cannot be written (%s).", path, vfs_last_error());
            return false;
        }
    }
    return true;
}

static bool g_adopted;   // every HOME entry of the old loader has its code_verification.bin

bool home_old_codeinfo_needed(void) { return !g_adopted; }

void home_adopt(void) {
    static bool done;
    if (done || klfs_level() < 3) return;
    done = true;
    bool failed = false;
    VfsEntry *e = NULL;
    int count = 0, installs = 0;
    if (vfs_list(VFS_SD, HOME_DIR, &e, &count)) {
        g_adopted = vfs_stat(VFS_SD, HOME_DIR, NULL, NULL) != 0;   // no HOME entries at all
        return;
    }
    for (int i = 0; i < count; i++) {
        if (e[i].is_dir || !ends_with(e[i].name, ".ini")) continue;
        char path[300];
        snprintf(path, sizeof(path), "%s/%s", HOME_DIR, e[i].name);
        char *t = read_text(VFS_SD, path, 64 * 1024);
        if (!t) continue;
        installs++;
        // the old loader's files: "SSCI", u8 2, u8 count, 2 zero bytes, then the same records
        uint8_t data[KLFS_VERIFICATION_MAX * CODEINFO_ENTRY];
        int records = 0;
        uint64_t first = 0;
        for (const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
            if (strncmp(l, "codeinfo=", 9)) continue;
            uint64_t program = strtoull(l + 9, NULL, 16);
            void *old = NULL;
            size_t on = 0;
            old_codeinfo_path(program, path, sizeof(path));
            if (!read_blob(VFS_SD, path, 8 + 4 * CODEINFO_ENTRY, &old, &on)) continue;
            const uint8_t *o = old;
            if (on >= 8 && !memcmp(o, "SSCI", 4) && o[4] == 2 && 8 + (size_t)o[5] * CODEINFO_ENTRY <= on) {
                if (!first) first = program;
                for (int k = 0; k < o[5] && records < KLFS_VERIFICATION_MAX; k++)
                    memcpy(data + CODEINFO_ENTRY * records++, o + 8 + CODEINFO_ENTRY * k, CODEINFO_ENTRY);
            }
            free(old);
        }
        free(t);
        if (!records) continue;
        char dir[64];
        klfs_dir(first, dir, sizeof(dir));
        klfs_code_verification_path(first, path, sizeof(path));
        if (vfs_stat(VFS_SD, path, NULL, NULL) == 0) continue;
        if (mkdirs(VFS_SD, dir) && write_whole(path, data, (size_t)records * CODEINFO_ENTRY))
            app_log("HOME: %s made from the old loader's files (%d record%s)", path, records, records == 1 ? "" : "s");
        else {
            app_log("ERROR HOME: %s could not be written: %s", path, vfs_last_error());
            failed = true;
        }
    }
    free(e);
    g_adopted = !failed;
    if (installs && plat_signature_patches() == 0) {
        int rc = plat_signature_patches_set(true);
        if (rc) app_log("ERROR HOME: signature patches could not be turned on (0x%x)", (unsigned)rc);
        else app_log("HOME: signature patches turned on for the games SeedSwap put on HOME");
    }
}

// Opens the console's title storage and checks the title is free (or SeedSwap's own). 1 = SeedSwap's own install
// is there, 0 = free, -1 = refused (err).
static int check_free(const Job *j, char *err, size_t errn) {
    uint64_t app = j->info.app_id;
    int exists = home_record_exists(app);
    if (exists < 0) {
        snprintf(err, errn, "The console's title list cannot be read (%s).", home_last_error());
        return -1;
    }
    bool ours = home_is_ours(app);
    if (exists && !ours) {
        snprintf(err, errn, "This game (%016llx) is already installed on the console. SeedSwap leaves it alone.",
                 (unsigned long long)app);
        return -1;
    }
    if (!ours)
        for (int i = 0; i < j->item_count; i++)
            if (home_content_has(j->items[i].id)) {
                snprintf(err, errn, "Some of this game's data is already %s from another install. "
                         "SeedSwap leaves it alone.", home_where_name(j->info.where));
                return -1;
            }
    return ours ? 1 : 0;
}

// The install's place and what its Program NCAs hold; with HOME_FILES_STUB or _LIBRARY their sizes as they will
// be made (the dump's code section stands in for the code), for the room check and the progress.
static bool job_target(Job *j, const HomeTarget *t, char *err, size_t errn) {
    j->t = *t;
    j->info.where = t->where;
    j->info.files_sd = t->files == HOME_FILES_STUB || (t->files == HOME_FILES_DUMP && t->stub_package);
    if (t->files == HOME_FILES_DUMP) return true;
    uint64_t files = 0x10000, extra = 0;
    if (t->files == HOME_FILES_LIBRARY) {
        int64_t rs = -1, es = -1;
        if (!t->exefs || !t->romfs || vfs_stat(VFS_SD, t->romfs, NULL, &rs) || vfs_stat(VFS_SD, t->exefs, NULL, &es) ||
            rs <= 0) {
            snprintf(err, errn, "The game's library copy can't be read (%s).", t->romfs ? t->romfs : "no files given");
            return false;
        }
        NupkgTree tr;
        nupkg_tree((uint64_t)rs, &tr);
        files = tr.total;
        extra = (uint64_t)es;
    }
    j->info.bytes = 0;
    for (int i = 0; i < j->item_count; i++) {
        Item *it = &j->items[i];
        if (it->program) {
            Nca n;
            NcaSection s;
            char e2[240];
            uint64_t code = 32u << 20;
            if (nca_open(it->pkg, it->entry, &n, e2, sizeof(e2))) {
                if (nca_section(&n, 1, 0, &s)) code = s.end - s.start;
                nca_close(&n);
            }
            it->size = 0xc00 + code + extra + files;
        }
        j->info.bytes += (int64_t)it->size;
    }
    return true;
}

bool home_check(const char *base_path, const char *update_path, const char *keys_path, const HomeTarget *t,
                HomeInstall *out, char *err, size_t errn) {
    if (!patches_ready(err, errn)) return false;
    Job *j = calloc(1, sizeof(Job));
    if (!j) { snprintf(err, errn, "Not enough memory."); return false; }
    HomeWhere where = t->where;
    bool opened = job_open(base_path, update_path, keys_path, j, err, errn), ok = opened && job_target(j, t, err, errn);
    int64_t room = -1;
    if (ok && home_open(where)) {
        int64_t unused;
        home_where_ready(where, &unused, err, errn);
        ok = false;
    } else if (ok) {
        ok = check_free(j, err, errn) >= 0;
        room = home_free_space();
        home_close();
    }
    // SeedSwap's own install there, about to be replaced, frees its room
    char path[96];
    ini_path(j->info.app_id, path, sizeof(path));
    char *old = ok ? read_text(VFS_SD, path, 64 * 1024) : NULL;
    HomeInstall was;
    if (old && room >= 0 && parse_install(old, &was) && was.where == where) room += was.bytes;
    free(old);
    if (ok && room >= 0 && room < j->info.bytes + HOME_SPARE) {
        char need[32], have[32];
        fmt_bytes(j->info.bytes, need, sizeof(need));
        fmt_bytes(room, have, sizeof(have));
        snprintf(err, errn, "The game needs %s %s; %s is free.", need, home_where_name(where), have);
        ok = false;
    }
    if (ok && out) *out = j->info;
    if (opened) job_close(j);
    free(j);
    return ok;
}

bool home_install(const char *base_path, const char *update_path, const char *keys_path, const HomeTarget *t,
                  const uint8_t *icon, size_t icon_n, ProgressFn cb, HomeInstall *out, char *err, size_t errn) {
    HomeWhere where = t->where;
    if (!home_check(base_path, update_path, keys_path, t, NULL, err, errn)) return false;
    if (plat_signature_patches() != 1) {
        int rc = plat_signature_patches_set(true);
        if (plat_signature_patches() != 1) {
            snprintf(err, errn, "Signature patches could not be turned on (0x%x). %s may say why.", (unsigned)rc,
                     plat_signature_source() == SIGSRC_HEN ? "SD:/kaihen/layeredfs/status.txt" : "SD:" SIGCMD_STATUS_FILE);
            return false;
        }
        app_log("HOME: signature patches turned on%s", rc ? ", but the choice could not be kept" : "");
    }
    Job *j = calloc(1, sizeof(Job));
    if (!j) { snprintf(err, errn, "Not enough memory."); return false; }
    if (!job_open(base_path, update_path, keys_path, j, err, errn)) { free(j); return false; }
    if (!job_target(j, t, err, errn)) {
        job_close(j);
        free(j);
        return false;
    }
    j->icon = icon && icon_n && icon_n <= HOME_ICON_MAX ? icon : NULL;
    j->icon_n = j->icon ? icon_n : 0;
    if (icon && !j->icon) app_log("HOME: the dump's icon kept: the chosen one is over %u KB", HOME_ICON_MAX / 1024);
    uint64_t app = j->info.app_id;
    bool ok = false, stopped = false, wrote = false;
    char path[96], e2[300];
    ini_path(app, path, sizeof(path));
    if (!open_where(where, err, errn)) goto done;
    int state = check_free(j, err, errn);
    if (state < 0) goto close;
    if (state == 1) {   // SeedSwap's own earlier install: replaced, also when it is in the other storage
        char *old = read_text(VFS_SD, path, 64 * 1024);
        HomeWhere at = old ? where_of(old) : where;
        bool gone = old && (at == where || open_where(at, e2, sizeof(e2))) && undo(app, old, true, e2, sizeof(e2));
        free(old);
        if (at != where && !open_where(where, err, errn)) goto close;
        if (!gone) {
            snprintf(err, errn, "The earlier install could not be removed: %s", old ? e2 : "its list cannot be read.");
            goto close;
        }
        if (at != where) app_log("HOME: the earlier install %s removed", home_where_name(at));
    }
    // the list first, so an install that stops part way (power, crash) can still be removed
    if (!write_ini(j, false)) {
        snprintf(err, errn, "%s cannot be written (%s).", path, vfs_last_error());
        goto close;
    }
    wrote = true;
    app_log("HOME: installing %016llx v%u %s: %d files, %lld bytes, %d with a title key", (unsigned long long)app,
            j->info.version, home_where_name(where), j->info.contents, (long long)j->info.bytes, j->info.converted);
    int64_t done = 0;
    for (int i = 0; i < j->item_count; i++)
        if (!install_item(j, i, cb, &done, &stopped, err, errn)) goto close;
    if (cb && !cb(1.0f, "Adding the game to HOME")) { stopped = true; snprintf(err, errn, "Stopped."); goto close; }
    if (!write_codeinfos(j, err, errn)) goto close;
    uint8_t keys[MAX_METAS][16];
    for (int i = 0; i < j->meta_count; i++) {
        size_t n = 0;
        uint8_t *blob = meta_blob(j, &j->metas[i], &n);
        int r = blob ? home_meta_set(j->metas[i].key, blob, n) : -1;
        free(blob);
        if (r) {
            snprintf(err, errn, "The content list could not be saved (%s).", blob ? home_last_error() : "it is cut short in the dump, or no memory");
            goto close;
        }
        memcpy(keys[i], j->metas[i].key, 16);
    }
    if (home_record_push(app, (const uint8_t (*)[16])keys, j->meta_count)) {
        snprintf(err, errn, "The HOME entry could not be added (%s).", home_last_error());
        goto close;
    }
    if (home_launch_version(app, j->info.version)) app_log("HOME: launch version not set (%s)", home_last_error());
    if (home_control_invalidate(app)) app_log("HOME: name cache not cleared (%s)", home_last_error());
    if (!write_ini(j, true)) app_log("HOME: %s not marked complete (%s)", path, vfs_last_error());
    j->info.complete = true;
    j->info.icon = !icon ? 0 : j->icon_used && !j->icon_kept ? 1 : -1;
    if (out) *out = j->info;
    // Direct HOME installs of Switch 2 titles get standin.nso as exefs/subsdk9 when present on SD
    // so services outside the donor's signed ACID (2021-0008) work cleanly.
    if ((app >> 56) == 0x04) {
        char ssrc[160], edir[128], sdst[160];
        snprintf(ssrc, sizeof(ssrc), "%s/system/standin.nso", SS_ROOT);
        void *sbuf = NULL;
        size_t slen = 0;
        if (!read_blob(VFS_SD, ssrc, 512 * 1024, &sbuf, &slen))
            read_blob(VFS_SD, "/nx2-flow/standin.nso", 512 * 1024, &sbuf, &slen);
        if (sbuf && slen) {
            snprintf(edir, sizeof(edir), "/kaihen/contents/%016llx/exefs", (unsigned long long)app);
            snprintf(sdst, sizeof(sdst), "%s/subsdk%d", edir, j->next_subsdk);
            mkdirs(VFS_SD, edir);
            if (vfs_stat(VFS_SD, sdst, NULL, NULL) == 0) vfs_delete(VFS_SD, sdst);
            if (vfs_create(VFS_SD, sdst, (int64_t)slen) == 0) {
                VfsFile *sf = vfs_open(VFS_SD, sdst, true);
                if (sf) {
                    if (vfs_write(sf, 0, sbuf, slen) == 0 && vfs_flush(sf) == 0)
                        app_log("HOME: %016llx: standin.nso -> exefs/subsdk%d (%zu bytes)", (unsigned long long)app, j->next_subsdk, slen);
                    vfs_close(sf);
                }
            }
            free(sbuf);
        }
    }
    app_log("HOME: installed %016llx", (unsigned long long)app);
    ok = true;
close:
    if (!ok && wrote) {
        char *t = read_text(VFS_SD, path, 64 * 1024);
        if (t && undo(app, t, true, e2, sizeof(e2))) vfs_delete(VFS_SD, path);
        else app_log("HOME: undo of %016llx incomplete: %s", (unsigned long long)app, t ? e2 : "list unreadable");
        free(t);
        app_log("HOME: install of %016llx %s: %s", (unsigned long long)app, stopped ? "stopped" : "failed", err);
    }
    home_close();
done:
    job_close(j);
    free(j);
    return ok;
}

// ---- another icon for a game on HOME

typedef struct {
    const uint8_t *p;
    size_t n;
} Mem;

static int mem_read(void *user, uint64_t off, void *buf, size_t n) {
    const Mem *m = user;
    if (off > m->n || n > m->n - off) return -1;
    memcpy(buf, m->p + off, n);
    return 0;
}

// A content written into a placeholder, then registered in place of the one with its ID.
static bool content_replace(const uint8_t id[16], const uint8_t *data, size_t n, char *err, size_t errn) {
    uint8_t ph[16];
    if (home_placeholder_create(id, ph, (int64_t)n)) {
        snprintf(err, errn, "No room for the new control data could be made (%s).", home_last_error());
        return false;
    }
    for (size_t at = 0; at < n; at += CHUNK)
        if (home_placeholder_write(ph, (int64_t)at, data + at, n - at < CHUNK ? n - at : CHUNK)) {
            snprintf(err, errn, "Writing the new control data failed (%s).", home_last_error());
            home_placeholder_delete(ph);
            return false;
        }
    if (home_content_register(id, ph)) {
        snprintf(err, errn, "The new control data could not be registered (%s).", home_last_error());
        home_placeholder_delete(ph);
        return false;
    }
    return true;
}

// One control content of the game: made again with icon, or (icon NULL) the kept one put back. 1 = replaced (*size:
// its new size), 0 = nothing to change, -1 = err.
static int control_set(uint64_t app, const uint8_t id[16], const char *keys, const uint8_t *icon, size_t icon_n,
                       uint64_t *size_out, char *err, size_t errn) {
    char path[SS_PATH_MAX + 80], dir[SS_PATH_MAX + 32], name[48], e2[300];
    kept_dir(app, dir, sizeof(dir));
    kept_path(app, id, path, sizeof(path));
    hex(id, 16, name);
    strcat(name, ".nca");
    bool have = vfs_stat(VFS_SD, path, NULL, NULL) == 0;
    int64_t size = 0;
    if (home_content_size(id, &size) || size <= 0 || (uint64_t)size > CONTROL_MAX) {
        snprintf(err, errn, "The game's control data can't be read (%s).", size > 0 ? "too large" : home_last_error());
        return -1;
    }
    // the installed content as a dump of one NCA, so pkg.c opens it
    StagePfsFile f = {name, NULL, (size_t)size};
    size_t hs = stage_pfs0_header(&f, 1, NULL);
    uint8_t *b = malloc(hs + (size_t)size), *data = NULL;
    void *kept = NULL;
    size_t dn = 0;
    Pkg *p = NULL;
    Nca n;
    memset(&n, 0, sizeof(n));
    int r = -1;
    if (!b) {
        snprintf(err, errn, "Not enough memory.");
        return -1;
    }
    stage_pfs0_header(&f, 1, b);
    const uint8_t *cur = b + hs;
    for (int64_t at = 0; at < size; at += 1 << 20) {
        size_t k = size - at < (1 << 20) ? (size_t)(size - at) : (size_t)1 << 20;
        if (home_content_read(id, at, b + hs + at, k)) {
            snprintf(err, errn, "The game's control data can't be read (%s).", home_last_error());
            goto done;
        }
    }
    Mem m = {b, hs + (size_t)size};
    if (!(p = pkg_open_loose(mem_read, &m, m.n, keys, e2, sizeof(e2))) || !nca_open(p, 0, &n, e2, sizeof(e2))) {
        snprintf(err, errn, "The game's control data can't be read: %s", e2);
        goto done;
    }
    NcaSection s;
    // a Switch 1 game's control data in clear with nothing kept: SeedSwap 1.4.0 put an icon in and kept no other
    bool clear = nca_section(&n, 0, 0, &s) && s.encryption == 1;
    bool lost = !have && clear && (rd64(n.header + 0x210) >> 56) != 0x04;
    if (!icon) {
        if (!have && !lost) {
            r = 0;
            goto done;
        }
        if (!have) {
            snprintf(err, errn, "The dump's icon wasn't kept for this game. Add it to HOME again to get it back.");
            goto done;
        }
        if (!read_blob(VFS_SD, path, CONTROL_MAX, &kept, &dn)) {
            snprintf(err, errn, "%s can't be read (%s).", path, vfs_last_error());
            goto done;
        }
        data = kept;
        kept = NULL;
    } else {
        int what = 0;
        char made_up[0x200] = "", why[160];
        if (!(data = control_icon(&n, icon, icon_n, &dn, &what, made_up, why, sizeof(why)))) {
            snprintf(err, errn, "The icon can't be put in: %s.", why);
            goto done;
        }
        uint8_t enc[0xc00];
        aes128_xts_encrypt(p->header_key, 0, data, enc, sizeof(enc));
        memcpy(data, enc, sizeof(enc));
        if (!have && !lost && !(mkdirs(VFS_SD, dir) && write_whole(path, cur, (size_t)size))) {
            snprintf(err, errn, "%s can't be written (%s).", path, vfs_last_error());
            goto done;
        }
    }
    if (!content_replace(id, data, dn, err, errn)) {
        if (!home_content_has(id) && !content_replace(id, cur, (size_t)size, e2, sizeof(e2)))
            app_log("ERROR HOME: %016llx: its control data %s is gone: %s", (unsigned long long)app, name, e2);
        else if (icon && !have && !lost) vfs_delete(VFS_SD, path);
        goto done;
    }
    if (!icon) vfs_delete(VFS_SD, path);
    app_log("HOME: %016llx: %s %s", (unsigned long long)app, name,
            icon ? "made again with the chosen icon" : "put back as dumped");
    *size_out = dn;
    r = 1;
done:
    nca_close(&n);
    if (p) pkg_close(p);
    free(kept);
    free(data);
    free(b);
    return r;
}

int home_set_icon(uint64_t app, const char *keys_path, const uint8_t *icon, size_t icon_n, char *err, size_t errn) {
    char path[96];
    ini_path(app, path, sizeof(path));
    char *t = read_text(VFS_SD, path, 64 * 1024);
    if (!t) {
        snprintf(err, errn, "SeedSwap didn't put %016llx on HOME.", (unsigned long long)app);
        return -1;
    }
    if (icon && icon_n > HOME_ICON_MAX) {
        free(t);
        snprintf(err, errn, "The icon is over %u KB.", HOME_ICON_MAX / 1024);
        return -1;
    }
    uint8_t keys[MAX_METAS][16], ids[MAX_ITEMS][16];
    uint64_t sizes[MAX_ITEMS];
    int kc = 0, ic = 0, changed = 0, r = -1;
    bool failed = false;
    for (const char *l = t; l && *l && kc < MAX_METAS; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, "key=", 4) && unhex(l + 4, keys[kc], 16)) kc++;
    HomeWhere where = where_of(t);
    free(t);
    uint8_t *m = malloc(META_MAX);
    char *kt = keys_read(keys_path);
    if (!m || !kt) {
        snprintf(err, errn, !m ? "Not enough memory." : "prod.keys is needed for the game's control data.");
        free(m);
        free(kt);
        return -1;
    }
    if (!open_where(where, err, errn)) goto out;
    // each control content of the game's content lists, once
    for (int k = 0; k < kc && !failed; k++) {
        size_t mn = 0;
        if (home_meta_get(keys[k], m, META_MAX, &mn) || mn < 8) {
            snprintf(err, errn, "The game's content list can't be read (%s).", home_last_error());
            goto close;
        }
        size_t at = 8 + rd16(m);
        for (unsigned i = 0; i < rd16(m + 2) && at + 0x18 * (i + 1) <= mn && !failed; i++) {
            const uint8_t *info = m + at + 0x18 * i;
            bool seen = false;
            for (int c = 0; c < ic; c++) seen |= !memcmp(ids[c], info, 16);
            if (info[0x16] != CONTENT_CONTROL || seen || ic == MAX_ITEMS) continue;
            memcpy(ids[ic], info, 16);
            sizes[ic] = 0;
            int got = control_set(app, ids[ic], kt, icon, icon_n, &sizes[ic], err, errn);
            failed = got < 0;
            changed += got > 0;
            ic += !failed;
        }
    }
    // the new sizes in every content list that names them, also for the ones done before a failure
    for (int k = 0; changed && k < kc; k++) {
        size_t mn = 0;
        if (home_meta_get(keys[k], m, META_MAX, &mn) || mn < 8) {
            if (!failed) snprintf(err, errn, "The game's content list can't be read (%s).", home_last_error());
            failed = true;
            goto close;
        }
        size_t at = 8 + rd16(m);
        bool patched = false;
        for (unsigned i = 0; i < rd16(m + 2) && at + 0x18 * (i + 1) <= mn; i++) {
            uint8_t *info = m + at + 0x18 * i;
            for (int c = 0; c < ic; c++)
                if (sizes[c] && !memcmp(ids[c], info, 16)) {
                    wr32(info + 0x10, (uint32_t)sizes[c]);
                    info[0x14] = (uint8_t)(sizes[c] >> 32);
                    patched = true;
                }
        }
        if (patched && home_meta_set(keys[k], m, mn)) {
            if (!failed) snprintf(err, errn, "The game's content list could not be saved (%s).", home_last_error());
            failed = true;
            goto close;
        }
    }
    if (changed && home_control_invalidate(app)) app_log("HOME: name cache not cleared (%s)", home_last_error());
    if (!ic && !failed) snprintf(err, errn, "The game has no control data on HOME.");
    r = failed || !ic ? -1 : changed > 0;
close:
    home_close();
out:
    memset(kt, 0, strlen(kt));
    free(kt);
    free(m);
    return r;
}

// ---- DLC for a game on HOME
// A game installed whole runs its own code, which finds DLC through the console: each dump's add-on content lists
// for the game go into the game's storage with their NCAs (title keys into the key area, as for the game), and the
// HOME entry is pushed again with every content list. The ini lists them, so Remove and Add again take them off.

// The "key=" lines of an ini, 16 bytes each, malloc'd.
static uint8_t *ini_keys(const char *t, int *n) {
    int cap = 0;
    for (const char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) cap += !strncmp(l, "key=", 4);
    uint8_t *k = malloc(16 * (size_t)(cap + 1));
    *n = 0;
    for (const char *l = t; k && l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, "key=", 4) && unhex(l + 4, k + 16 * *n, 16)) (*n)++;
    return k;
}

static bool key_listed(const uint8_t *keys, int n, uint64_t id, uint8_t type) {
    for (int i = 0; i < n; i++)
        if (rd64(keys + 16 * i) == id && keys[16 * i + 12] == type) return true;
    return false;
}

bool home_dlc_has(uint64_t app, uint64_t dlc) {
    char path[96];
    ini_path(app, path, sizeof(path));
    char *t = read_text(VFS_SD, path, 64 * 1024);
    int n = 0;
    uint8_t *k = t ? ini_keys(t, &n) : NULL;
    bool has = k && key_listed(k, n, dlc, META_AOC);
    free(k);
    free(t);
    return has;
}

typedef struct {
    uint8_t *keys, *ids;   // content lists and NCAs to install, 16 bytes each
    int nkeys, nids;
    int64_t bytes;
    char *installed;       // per content list: written (the install pass)
} DlcPlan;

static bool grow16(uint8_t **a, int n) {
    if (n & 15) return true;
    uint8_t *b = realloc(*a, 16 * (size_t)(n + 16));
    if (b) *a = b;
    return b != NULL;
}

static void job_clear(Job *j) {
    for (int i = 0; i < j->meta_count; i++) free(j->metas[i].cnmt);
    j->meta_count = j->item_count = j->info_count = 0;
}

// One add-on content list of a dump (in j's pkg) into the plan: its key, NCAs and size.
static bool dlc_plan_add(Job *j, const char *dump, const uint8_t key[16], DlcPlan *p, char *err, size_t errn) {
    for (int i = 0; i < j->item_count; i++) {
        if (home_content_has(j->items[i].id)) {
            snprintf(err, errn, "Some of %s is already on the console from another install. SeedSwap leaves it alone.",
                     base_name(dump));
            return false;
        }
        if (!grow16(&p->ids, p->nids)) {
            snprintf(err, errn, "Not enough memory.");
            return false;
        }
        memcpy(p->ids + 16 * p->nids++, j->items[i].id, 16);
        p->bytes += (int64_t)j->items[i].size;
    }
    if (!grow16(&p->keys, p->nkeys)) {
        snprintf(err, errn, "Not enough memory.");
        return false;
    }
    memcpy(p->keys + 16 * p->nkeys++, key, 16);
    return true;
}

// Each dump's add-on content lists for app (at version game) that aren't listed yet. install false: their keys,
// NCAs and size into p (one version of each DLC; the storage open, to find NCAs another install has; those for a
// newer game counted in info); true: those in p written to the open storage.
static bool dlc_pass(uint64_t app, uint32_t game, const char *const *paths, int npaths, const char *keys,
                     const uint8_t *listed, int nlisted, bool install, DlcPlan *p, HomeDlcInfo *info, ProgressFn cb,
                     int64_t *done, bool *stopped, char *err, size_t errn) {
    Job *j = calloc(1, sizeof(Job));
    if (!j) {
        snprintf(err, errn, "Not enough memory.");
        return false;
    }
    bool ok = true;
    for (int d = 0; ok && d < npaths; d++) {
        char e2[300];
        if (nup_is_name(paths[d])) {
            snprintf(err, errn, "%s is a .nup: its DLC can only go into the game's library copy.", base_name(paths[d]));
            ok = false;
            break;
        }
        memset(j, 0, sizeof(*j));
        j->info.bytes = p->bytes;
        if (!(j->f[0] = vfs_open(VFS_SD, paths[d], false))) {
            snprintf(err, errn, "%s cannot be opened (%s).", base_name(paths[d]), vfs_last_error());
            ok = false;
        } else if (!(j->pkg[0] = pkg_open(vfs_cb, j->f[0], (uint64_t)vfs_size(j->f[0]), keys, e2, sizeof(e2)))) {
            snprintf(err, errn, "%s: %s", base_name(paths[d]), e2);
            ok = false;
        }
        for (int k = 0; ok && pkg_meta(j->pkg[0], META_AOC, k); k++) {
            const PkgMeta *m = pkg_meta(j->pkg[0], META_AOC, k);
            if (m->other_id != app || key_listed(listed, nlisted, m->title_id, META_AOC)) continue;
            if (m->required > game) {
                if (!install) {
                    info->left_out++;
                    if (m->required > info->needs) info->needs = m->required;
                }
                continue;
            }
            uint8_t key[16] = {0};
            wr64(key, m->title_id);
            wr32(key + 8, m->version);
            key[12] = META_AOC;
            int at = -1;
            for (int i = 0; i < p->nkeys && at < 0; i++)
                if (install ? !memcmp(p->keys + 16 * i, key, 16) && !p->installed[i]
                            : rd64(p->keys + 16 * i) == m->title_id)
                    at = i;
            if (install != (at >= 0)) continue;
            job_clear(j);
            if (!add_meta(j, j->pkg[0], m, err, errn)) {
                ok = false;
                break;
            }
            if (!install) {
                ok = dlc_plan_add(j, paths[d], key, p, err, errn);
                continue;
            }
            for (int i = 0; ok && i < j->item_count; i++) ok = install_item(j, i, cb, done, stopped, err, errn);
            size_t n = 0;
            uint8_t *blob = ok ? meta_blob(j, &j->metas[0], &n) : NULL;
            if (ok && (!blob || home_meta_set(j->metas[0].key, blob, n))) {
                snprintf(err, errn, "The DLC's content list could not be saved (%s).",
                         blob ? home_last_error() : "it is cut short in the dump, or no memory");
                ok = false;
            }
            free(blob);
            if (ok) p->installed[at] = 1;
        }
        job_close(j);
    }
    free(j);
    return ok;
}

int home_dlc_add(uint64_t app, const char *const *paths, int npaths, const char *keys_path, bool check_only,
                 ProgressFn cb, HomeDlcInfo *info, char *err, size_t errn) {
    char path[96];
    ini_path(app, path, sizeof(path));
    err[0] = 0;
    memset(info, 0, sizeof(*info));
    char *t = read_text(VFS_SD, path, 64 * 1024), *nt = NULL, *keys = NULL;
    HomeInstall in;
    if (!t || !parse_install(t, &in)) {
        snprintf(err, errn, "SeedSwap didn't put %016llx on HOME.", (unsigned long long)app);
        free(t);
        return -1;
    }
    if (!in.complete) snprintf(err, errn, "Its install didn't finish. Add it to HOME again first.");
    else if (in.files_sd) snprintf(err, errn, "It runs from its library copy, so its DLC goes in there.");
    if (err[0] || !patches_ready(err, errn)) {
        free(t);
        return -1;
    }
    keys = keys_read(keys_path);
    int nl = 0, r = -1;
    uint8_t *listed = ini_keys(t, &nl), *all = NULL;
    DlcPlan p = {0};
    bool stopped = false, wrote = false, pushed = false;
    int64_t done = 0;
    if (!keys) snprintf(err, errn, "prod.keys is needed for DLC (SD:/switch/prod.keys).");
    else if (!listed) snprintf(err, errn, "Not enough memory.");
    if (err[0] || !open_where(in.where, err, errn)) goto out;
    if (!dlc_pass(app, in.version, paths, npaths, keys, listed, nl, false, &p, info, NULL, NULL, NULL, err, errn))
        goto close;
    info->bytes = p.bytes;
    int64_t room = home_free_space();
    if (room >= 0 && room < p.bytes + HOME_SPARE) {
        char need[32], have[32];
        fmt_bytes(p.bytes, need, sizeof(need));
        fmt_bytes(room, have, sizeof(have));
        snprintf(err, errn, "The DLC needs %s %s; %s is free.", need, home_where_name(in.where), have);
        goto close;
    }
    if (check_only || !p.nkeys) {
        r = p.nkeys;
        goto close;
    }
    if (plat_signature_patches() != 1) {
        plat_signature_patches_set(true);
        if (plat_signature_patches() != 1) {
            snprintf(err, errn, "Signature patches could not be turned on.");
            goto close;
        }
    }
    if (!(p.installed = calloc(1, (size_t)p.nkeys))) {
        snprintf(err, errn, "Not enough memory.");
        goto close;
    }
    // the list first, so DLC that stops part way can still be removed
    size_t cap = strlen(t) + 48 * (size_t)(p.nkeys + p.nids) + 64;
    if (!(nt = malloc(cap))) {
        snprintf(err, errn, "Not enough memory.");
        goto close;
    }
    strcpy(nt, t);
    if (nt[0] && nt[strlen(nt) - 1] != '\n') strcat(nt, "\n");
    for (int i = 0; i < p.nkeys + p.nids; i++) {
        char h[33], line[48];
        hex(i < p.nkeys ? p.keys + 16 * i : p.ids + 16 * (i - p.nkeys), 16, h);
        snprintf(line, sizeof(line), "%s=%s\n", i < p.nkeys ? "key" : "content", h);
        strcat(nt, line);
    }
    char num[32];
    snprintf(num, sizeof(num), "%d", in.contents + p.nids);
    ini_text_set(&nt, "contents", num);
    snprintf(num, sizeof(num), "%lld", (long long)(in.bytes + p.bytes));
    ini_text_set(&nt, "bytes", num);
    if (!nt || !write_text(VFS_SD, path, nt)) {
        snprintf(err, errn, "%s cannot be written (%s).", path, vfs_last_error());
        goto close;
    }
    wrote = true;
    app_log("HOME: %016llx: adding %d DLC %s, %d files, %lld bytes", (unsigned long long)app, p.nkeys,
            home_where_name(in.where), p.nids, (long long)p.bytes);
    if (!dlc_pass(app, in.version, paths, npaths, keys, listed, nl, true, &p, info, cb, &done, &stopped, err, errn))
        goto close;
    if (cb && !cb(1.0f, "Adding the DLC to HOME")) {
        stopped = true;
        snprintf(err, errn, "Stopped.");
        goto close;
    }
    // ns takes a record whole: the old one off, then one with every content list
    if (!(all = malloc(16 * (size_t)(nl + p.nkeys)))) {
        snprintf(err, errn, "Not enough memory.");
        goto close;
    }
    memcpy(all, listed, 16 * (size_t)nl);
    memcpy(all + 16 * nl, p.keys, 16 * (size_t)p.nkeys);
    if (home_record_exists(app) == 1 && home_record_delete(app)) {
        snprintf(err, errn, "The HOME entry could not be updated (%s).", home_last_error());
        goto close;
    }
    pushed = true;
    if (home_record_push(app, (const uint8_t (*)[16])all, nl + p.nkeys)) {
        snprintf(err, errn, "The HOME entry could not be updated (%s).", home_last_error());
        goto close;
    }
    if (home_control_invalidate(app)) app_log("HOME: name cache not cleared (%s)", home_last_error());
    app_log("HOME: %016llx: %d DLC added", (unsigned long long)app, p.nkeys);
    r = p.nkeys;
close:
    if (r < 0 && wrote) {   // the new NCAs and content lists off again, the list as it was
        bool gone = true;
        for (int i = 0; i < p.nkeys; i++)
            if (home_meta_remove(p.keys + 16 * i)) app_log("HOME: DLC content list not removed (%s)", home_last_error());
        for (int i = 0; i < p.nids; i++)
            if (home_content_has(p.ids + 16 * i) && home_content_delete(p.ids + 16 * i)) gone = false;
        if (pushed && home_record_push(app, (const uint8_t (*)[16])listed, nl))
            app_log("ERROR HOME: %016llx: its HOME entry could not be put back (%s)", (unsigned long long)app,
                    home_last_error());
        if (gone) write_text(VFS_SD, path, t);
        else app_log("ERROR HOME: %016llx: DLC files left (%s); the list keeps them", (unsigned long long)app,
                     home_last_error());
        app_log("HOME: DLC for %016llx %s: %s", (unsigned long long)app, stopped ? "stopped" : "failed", err);
    }
    home_close();
out:
    if (keys) memset(keys, 0, strlen(keys));
    free(keys);
    free(all);
    free(listed);
    free(p.keys);
    free(p.ids);
    free(p.installed);
    free(nt);
    free(t);
    return r;
}

// ---- the console's version list

#define VL_MAX 0x10000u
#define VL_MAGIC 0x31454c56u   // "VLE1", the backup format of version-list-editor.nro

static void vl_path(char *out, size_t n, const char *name) { snprintf(out, n, "%s/version-list/%s", SS_CONFIG, name); }

static bool vl_backup(const char *name, const VersionEntry *e, uint32_t count) {
    char p[SS_PATH_MAX + 64];
    vl_path(p, sizeof(p), "");
    mkdirs(VFS_SD, p);
    vl_path(p, sizeof(p), name);
    size_t n = 8 + (size_t)count * sizeof(*e);
    uint8_t *b = malloc(n);
    if (!b) return false;
    wr32(b, VL_MAGIC);
    wr32(b + 4, count);
    memcpy(b + 8, e, (size_t)count * sizeof(*e));
    bool ok = false;
    if (vfs_stat(VFS_SD, p, NULL, NULL) == 0) vfs_delete(VFS_SD, p);
    VfsFile *f = vfs_create(VFS_SD, p, (int64_t)n) == 0 ? vfs_open(VFS_SD, p, true) : NULL;
    if (f) {
        ok = vfs_write(f, 0, b, n) == 0 && vfs_flush(f) == 0;
        vfs_close(f);
    }
    free(b);
    return ok;
}

static VersionEntry *vl_read(uint32_t *count, char *err, size_t errn) {
    VersionEntry *list = malloc((size_t)VL_MAX * sizeof(*list));
    if (!list) {
        snprintf(err, errn, "Not enough memory.");
        return NULL;
    }
    if (home_version_list_read(list, VL_MAX, count) != 0) {
        snprintf(err, errn, "The console's version list can't be read: %s", home_last_error());
    } else if (*count >= VL_MAX) {
        snprintf(err, errn, "The console's version list is too long to change.");
    } else {
        char stamp[64];
        plat_now(stamp, sizeof(stamp), true);
        strcat(stamp, ".bin");
        char p[SS_PATH_MAX + 64];
        vl_path(p, sizeof(p), "original.bin");
        if ((vfs_stat(VFS_SD, p, NULL, NULL) == 0 || vl_backup("original.bin", list, *count)) &&
            vl_backup(stamp, list, *count))
            return list;
        snprintf(err, errn, "The version list couldn't be backed up. Nothing was changed.");
    }
    free(list);
    return NULL;
}

bool home_hide_update(uint64_t app, uint32_t version, char *err, size_t errn) {
    uint32_t count = 0;
    VersionEntry *list = vl_read(&count, err, errn);
    if (!list) return false;
    VersionEntry *hit = NULL;
    for (uint32_t i = 0; i < count && !hit; i++)
        if (list[i].app == app || list[i].app == (app | 0x800)) hit = &list[i];
    bool ok = true;
    if (hit && (hit->version > version || hit->required > version)) {
        char p[SS_PATH_MAX + 64], key[17], value[48];
        vl_path(p, sizeof(p), "changes.ini");
        char *rec = read_text(VFS_SD, p, 1 << 20);
        snprintf(key, sizeof(key), "%016llx", (unsigned long long)hit->app);
        snprintf(value, sizeof(value), "%u %u %u", hit->version, hit->required, version);
        ini_text_set(&rec, key, value);
        if (!rec || !write_text(VFS_SD, p, rec)) {
            snprintf(err, errn, "%s couldn't be written. Nothing was changed.", p);
            ok = false;
        } else {
            uint32_t was = hit->version, was_required = hit->required;
            hit->version = version;
            if (hit->required > version) hit->required = version;
            ok = home_version_list_write(list, count) == 0;
            if (!ok) snprintf(err, errn, "The console's version list can't be written: %s", home_last_error());
            else app_log("HOME: version list: %016llx newest %u (was %u, required %u)", (unsigned long long)hit->app,
                         version, was, was_required);
        }
        free(rec);
    }
    free(list);
    return ok;
}

int home_show_updates(char *err, size_t errn) {
    char p[SS_PATH_MAX + 64];
    vl_path(p, sizeof(p), "changes.ini");
    char *rec = read_text(VFS_SD, p, 1 << 20);
    if (!rec) return 0;
    uint32_t count = 0;
    VersionEntry *list = vl_read(&count, err, errn);
    if (!list) {
        free(rec);
        return -1;
    }
    int undone = 0;
    for (uint32_t i = 0; i < count; i++) {
        char key[17], v[48];
        unsigned was, was_required, set;
        snprintf(key, sizeof(key), "%016llx", (unsigned long long)list[i].app);
        if (!ini_get(rec, key, v, sizeof(v)) || sscanf(v, "%u %u %u", &was, &was_required, &set) != 3 ||
            list[i].version != set)
            continue;
        list[i].version = was;
        list[i].required = was_required;
        undone++;
    }
    free(rec);
    if (undone && home_version_list_write(list, count) != 0) {
        snprintf(err, errn, "The console's version list can't be written: %s", home_last_error());
        free(list);
        return -1;
    }
    free(list);
    vfs_delete(VFS_SD, p);
    app_log("HOME: version list: %d change%s undone", undone, undone == 1 ? "" : "s");
    return undone;
}

bool home_updates_hidden(void) {
    char p[SS_PATH_MAX + 64];
    vl_path(p, sizeof(p), "changes.ini");
    return vfs_stat(VFS_SD, p, NULL, NULL) == 0;
}

bool home_repair_record(uint64_t app, char *err, size_t errn) {
    char path[200];
    snprintf(path, sizeof(path), "%s/%016llx.ini", HOME_DIR, (unsigned long long)app);
    char *t = read_text(VFS_SD, path, 64 * 1024);
    HomeInstall in;
    if (!t || !parse_install(t, &in) || !in.complete) {
        free(t);
        snprintf(err, errn, "No completed SeedSwap HOME install for %016llx.", (unsigned long long)app);
        return false;
    }
    int nl = 0;
    uint8_t *listed = ini_keys(t, &nl);
    free(t);
    if (!listed || !nl) {
        free(listed);
        snprintf(err, errn, "No content list keys recorded for %016llx.", (unsigned long long)app);
        return false;
    }
    bool ok = open_where(in.where, err, errn);
    if (ok) {
        if (home_record_exists(app) == 1 && home_record_delete(app)) {
            snprintf(err, errn, "The old HOME entry could not be removed (%s).", home_last_error());
            ok = false;
        } else if (home_record_push(app, (const uint8_t (*)[16])listed, nl)) {
            snprintf(err, errn, "The HOME entry could not be added again (%s).", home_last_error());
            ok = false;
        } else {
            home_launch_version(app, in.version);
            home_control_invalidate(app);
            app_log("HOME: repaired record for %016llx (%d meta key(s))", (unsigned long long)app, nl);
        }
        home_close();
    }
    free(listed);
    return ok;
}
