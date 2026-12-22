// SPDX-License-Identifier: GPL-2.0-only
#include "update.h"

#include <ctype.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "crypto.h"

#define ANSWER_MAX (1024u * 1024)
#define NRO_MAX (64 * 1024 * 1024)
#define STEP (256u * 1024)
#define DOWNLOAD_START "https://github.com/"

static bool version_read(const char *s, unsigned v[3], const char **rest) {
    if (*s == 'v' || *s == 'V') s++;
    for (int i = 0; i < 3; i++) {
        if (!isdigit((unsigned char)*s)) return false;
        char *end;
        v[i] = (unsigned)strtoul(s, &end, 10);
        s = end;
        if (i < 2 && *s++ != '.') return false;
    }
    *rest = s;
    return !*s || *s == '-' || *s == '+';
}

int update_compare(const char *a, const char *b) {
    unsigned va[3], vb[3];
    const char *ra = "", *rb = "";
    bool oa = version_read(a, va, &ra), ob = version_read(b, vb, &rb);
    if (!oa || !ob) return (int)oa - (int)ob;
    for (int i = 0; i < 3; i++)
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return (*ra != '-') - (*rb != '-');
}

static char *plain_notes(const char *md) {
    char *out = malloc(strlen(md) * 2 + 8);
    if (!out) return NULL;
    size_t o = 0;
    for (const char *p = md; *p;) {
        const char *end = strchr(p, '\n');
        const char *stop = end ? end : p + strlen(p);
        if (!strncmp(p, "Updating from ", 14) || !strncmp(p, "Copy " UPDATE_FILE, 5 + strlen(UPDATE_FILE))) break;
        while (*p == '#') p++;
        while (p < stop && *p == ' ') p++;
        if (stop - p > 2 && (*p == '-' || *p == '*') && p[1] == ' ') {
            memcpy(out + o, "\xe2\x80\xa2 ", 4);
            o += 4;
            p += 2;
        }
        while (p < stop) {
            if (*p == '`' || *p == '\r') {
                p++;
            } else if (stop - p > 1 && p[0] == '*' && p[1] == '*') {
                p += 2;
            } else if (*p == '[') {
                const char *close = memchr(p, ']', (size_t)(stop - p));
                const char *paren = close && close + 1 < stop && close[1] == '('
                                        ? memchr(close, ')', (size_t)(stop - close)) : NULL;
                if (!paren) {
                    out[o++] = *p++;
                    continue;
                }
                for (p++; p < close; p++)
                    if (*p != '`') out[o++] = *p;
                p = paren + 1;
            } else {
                out[o++] = *p++;
            }
        }
        if (!end) break;
        out[o++] = '\n';
        p = end + 1;
    }
    while (o && isspace((unsigned char)out[o - 1])) o--;
    out[o] = 0;
    return out;
}

static const char *text_of(json_object *o, const char *key) {
    json_object *v = NULL;
    return json_object_object_get_ex(o, key, &v) && json_object_is_type(v, json_type_string)
               ? json_object_get_string(v) : "";
}

static bool digest_read(const char *s, uint8_t out[32]) {
    if (strncmp(s, "sha256:", 7) || strlen(s) != 7 + 64) return false;
    for (int i = 0; i < 64; i++) {
        int c = tolower((unsigned char)s[7 + i]);
        if (!isxdigit(c)) return false;
        int d = c <= '9' ? c - '0' : c - 'a' + 10;
        out[i / 2] = i % 2 ? (uint8_t)(out[i / 2] | d) : (uint8_t)(d << 4);
    }
    return true;
}

void update_free(UpdateInfo *u) {
    free(u->notes);
    memset(u, 0, sizeof(*u));
}

bool update_parse(const void *json, size_t n, UpdateInfo *u, char *err, size_t errn) {
    memset(u, 0, sizeof(*u));
    json_tokener *tok = json_tokener_new();
    json_object *root = tok ? json_tokener_parse_ex(tok, json, (int)n) : NULL, *list = NULL;
    if (tok) json_tokener_free(tok);
    bool ok = false;
    unsigned v[3];
    const char *rest, *tag = root && json_object_is_type(root, json_type_object) ? text_of(root, "tag_name") : "";
    if (!version_read(tag, v, &rest) || strlen(tag) >= sizeof(u->version)) {
        snprintf(err, errn, "GitHub's answer has no version in it.");
        goto done;
    }
    snprintf(u->version, sizeof(u->version), "%s", *tag == 'v' || *tag == 'V' ? tag + 1 : tag);
    size_t count = json_object_object_get_ex(root, "assets", &list) && json_object_is_type(list, json_type_array)
                       ? json_object_array_length(list) : 0;
    json_object *file = NULL;
    for (size_t i = 0; i < count && !file; i++) {
        json_object *a = json_object_array_get_idx(list, i);
        if (json_object_is_type(a, json_type_object) && !strcmp(text_of(a, "name"), UPDATE_FILE)) file = a;
    }
    if (!file) {
        snprintf(err, errn, "SeedSwap %s has no " UPDATE_FILE " to download yet. Try again later.", u->version);
        goto done;
    }
    json_object *size = NULL;
    if (json_object_object_get_ex(file, "size", &size)) u->size = json_object_get_int64(size);
    const char *url = text_of(file, "browser_download_url");
    if (u->size <= 0 || u->size > NRO_MAX || strncmp(url, DOWNLOAD_START, strlen(DOWNLOAD_START)) ||
        strlen(url) >= sizeof(u->url) || !digest_read(text_of(file, "digest"), u->sha256)) {
        snprintf(err, errn, "GitHub's answer has no usable size, address or SHA-256 for SeedSwap %s.", u->version);
        goto done;
    }
    snprintf(u->url, sizeof(u->url), "%s", url);
    u->notes = plain_notes(text_of(root, "body"));
    if (!u->notes) {
        snprintf(err, errn, "Not enough memory.");
        goto done;
    }
    ok = true;
done:
    if (root) json_object_put(root);
    if (!ok) update_free(u);
    return ok;
}

bool update_check(UpdateInfo *u, HttpsProgressFn progress, void *user, char *err, size_t errn) {
    uint8_t *b = NULL;
    size_t n = 0;
    memset(u, 0, sizeof(*u));
    if (!plat_https_get(UPDATE_URL, &b, &n, ANSWER_MAX, progress, user, err, errn)) return false;
    bool ok = update_parse(b, n, u, err, errn);
    free(b);
    return ok;
}

static bool is_file(const char *path) {
    bool dir = false;
    return vfs_stat(VFS_SD, path, &dir, NULL) == 0 && !dir;
}

void update_path(char *out, size_t n) {
    const char *p = plat_program_path();
    if (!strncasecmp(p, "sdmc:/", 6)) p += 5;
    size_t len = strlen(p);
    bool use = *p == '/' && len > 4 && len + 5 < n && !strcasecmp(p + len - 4, ".nro") && is_file(p);
    snprintf(out, n, "%s", use ? p : UPDATE_DEFAULT_PATH);
}

static bool nro_ok(const uint8_t *b, size_t n) {
    if (n < 0x80 || memcmp(b + 0x10, "NRO0", 4)) return false;
    uint32_t size = (uint32_t)b[0x18] | (uint32_t)b[0x19] << 8 | (uint32_t)b[0x1a] << 16 | (uint32_t)b[0x1b] << 24;
    return size >= 0x80 && size <= n;
}

static bool write_checked(const char *path, const uint8_t *b, size_t n, const uint8_t want[32], ProgressFn cb,
                          char *err, size_t errn) {
    if (is_file(path) && vfs_delete(VFS_SD, path) != 0) {
        snprintf(err, errn, "The old temporary file can't be deleted: %s", vfs_last_error());
        return false;
    }
    if (vfs_create(VFS_SD, path, (int64_t)n) != 0) {
        snprintf(err, errn, "The SD card can't be written: %s", vfs_last_error());
        return false;
    }
    VfsFile *f = vfs_open(VFS_SD, path, true);
    bool ok = f != NULL;
    for (size_t at = 0; ok && at < n; at += STEP) {
        size_t k = n - at < STEP ? n - at : STEP;
        ok = vfs_write(f, (int64_t)at, b + at, k) == 0;
        if (ok && cb && !cb((float)at / (float)n / 2, "Writing it to the SD card")) {
            vfs_close(f);
            snprintf(err, errn, "Stopped.");
            return false;
        }
    }
    if (ok) ok = vfs_flush(f) == 0;
    if (!ok) snprintf(err, errn, "The SD card can't be written: %s", vfs_last_error());
    if (f) vfs_close(f);
    if (!ok) return false;

    uint8_t *back = malloc(STEP), got[32];
    f = back ? vfs_open(VFS_SD, path, false) : NULL;
    ok = f && vfs_size(f) == (int64_t)n;
    FastSha256 h;
    fsha256_init(&h);
    for (size_t at = 0; ok && at < n; at += STEP) {
        size_t k = n - at < STEP ? n - at : STEP, r = 0;
        ok = vfs_read(f, (int64_t)at, back, k, &r) == 0 && r == k;
        if (ok) fsha256_update(&h, back, k);
        if (ok && cb && !cb(0.5f + (float)at / (float)n / 2, "Checking it on the SD card")) {
            vfs_close(f);
            free(back);
            snprintf(err, errn, "Stopped.");
            return false;
        }
    }
    fsha256_final(&h, got);
    if (f) vfs_close(f);
    free(back);
    if (!ok || memcmp(got, want, 32)) {
        snprintf(err, errn, "The file on the SD card is not what was written. The card may be failing.");
        return false;
    }
    return true;
}

static bool swap_in(const char *path, const char *tmp, char *err, size_t errn) {
    char bak[600];
    snprintf(bak, sizeof(bak), "%s.bak", path);
    bool had = is_file(path);
    if (had) {
        if (is_file(bak) && vfs_delete(VFS_SD, bak) != 0) {
            snprintf(err, errn, "SD:%s can't be replaced: %s", bak, vfs_last_error());
            return false;
        }
        if (vfs_rename(VFS_SD, path, bak) != 0) {
            snprintf(err, errn, "SD:%s can't be renamed: %s", path, vfs_last_error());
            return false;
        }
    }
    if (vfs_rename(VFS_SD, tmp, path) == 0) return true;
    snprintf(err, errn, "The new file can't be put in place: %s", vfs_last_error());
    if (had && vfs_rename(VFS_SD, bak, path) != 0) {
        size_t len = strlen(err);
        snprintf(err + len, errn - len, "\n\nThe old SeedSwap is now SD:%s. Rename it back to " UPDATE_FILE ".", bak);
    }
    return false;
}

bool update_install(const UpdateInfo *u, const char *path, HttpsProgressFn progress, void *user, ProgressFn write,
                    char *err, size_t errn) {
    uint8_t *b = NULL, got[32];
    size_t n = 0;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int64_t room = vfs_free_space(VFS_SD);
    if (room >= 0 && room < u->size + 1024 * 1024) {
        snprintf(err, errn, "The SD card is full.");
        return false;
    }
    if (!plat_https_get(u->url, &b, &n, (size_t)u->size, progress, user, err, errn)) return false;
    fsha256(b, n, got);
    bool ok = (int64_t)n == u->size && !memcmp(got, u->sha256, 32);
    if (!ok) snprintf(err, errn, "The download is damaged. Try again.");
    else if (!nro_ok(b, n)) {
        ok = false;
        snprintf(err, errn, "The download is not a homebrew app.");
    }
    if (ok) {
        char dir[600];
        snprintf(dir, sizeof(dir), "%s", path);
        char *slash = strrchr(dir, '/');
        if (slash && slash != dir) {
            *slash = 0;
            mkdirs(VFS_SD, dir);
        }
        ok = write_checked(tmp, b, n, u->sha256, write, err, errn) && swap_in(path, tmp, err, errn);
        if (!ok && is_file(tmp)) vfs_delete(VFS_SD, tmp);
    }
    free(b);
    return ok;
}
