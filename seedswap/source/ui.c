// SPDX-License-Identifier: GPL-2.0-only
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "convert.h"
#include "home.h"
#include "gfx.h"
#include "model.h"
#include "mtp_install.h"
#include "nsp.h"
#include "nsdpkg.h"
#include "nup.h"
#include "nup_home.h"
#include "nupkg.h"
#include "titleinfo.h"
#include "update.h"
#include "users.h"
#include "util.h"

#define C_BG_TOP HEX(0x1d2022)
#define C_BG HEX(0x17191a)
#define C_PANEL RGBA(255, 255, 255, 9)
#define C_PANEL2 RGBA(255, 255, 255, 18)
#define C_LINE HEX(0x3a3e40)
#define C_RULE HEX(0x4a4f52)
#define C_SEL HEX(0x1f2a27)
#define C_SEL_DLG HEX(0x2f3a37)
#define C_DLG HEX(0x26292b)
#define C_ACCENT HEX(0x3ddc97)
#define C_ACCENT_DK HEX(0x0b2a1d)
#define C_GOOD HEX(0x3ddc97)
#define C_TEXT HEX(0xffffff)
#define C_DIM HEX(0xa4a4a6)
#define C_FAINT HEX(0x76767a)
#define C_WARN HEX(0xffb84a)
#define C_BAD HEX(0xff6b6b)
#define C_INFO HEX(0x9aa7ff)
#define C_DARK HEX(0x17191a)
#define C_SCROLL HEX(0x5c6266)

static const Color SEL_RING[] = {HEX(0x3ddc97), HEX(0x40d9c6), HEX(0x4cc3ff), HEX(0x7ea6ff), HEX(0x4cc3ff),
                                 HEX(0x40d9c6)};
#define SEL_RING_N ((int)(sizeof(SEL_RING) / sizeof(*SEL_RING)))

enum { TAB_LIBRARY, TAB_CONVERT, TAB_HOME, TAB_SAVES, TAB_MODS, TAB_MTP, TAB_LOG, TAB_COUNT };
static const char *TAB_NAMES[TAB_COUNT] = {"Library", "Convert", "HOME", "Saves", "Mods", "USB", "Log"};
typedef enum { DLG_NONE, DLG_CONFIRM, DLG_MESSAGE, DLG_PROGRESS, DLG_CHOOSE, DLG_USERS, DLG_HOSTS, DLG_SIGNATURES, DLG_HOMESTYLE,
               DLG_ICONS, DLG_HOME_PICK, DLG_HOME_ACTION, DLG_LINK, DLG_DLC_PICK, DLG_UPDATE, DLG_APP_PICK } DlgKind;
#define APP_PICK_MAX 16
typedef struct {
    uint64_t title_id;
    uint32_t version;
    int programs;
    char name[128];
} AppPickRow;
enum { APP_PICK_CONVERT, APP_PICK_HOME };
typedef struct { int game; uint64_t home; } DlcPlace;
typedef enum {
    ACT_NONE, ACT_SWITCH, ACT_BACKUP, ACT_RESTORE, ACT_COMPAT, ACT_COMPAT_REVERT, ACT_DLC_ADD, ACT_DLC_REMOVE, ACT_CONVERT,
    ACT_DELETE_DUMPS, ACT_SET_USER, ACT_ADD_HOST, ACT_REMOVE_HOST, ACT_REMOVE_SIGNATURE, ACT_PICK_SIGNATURE, ACT_MOVE, ACT_HOME_ADD, ACT_HOME_REMOVE,
    ACT_HOME_MOVE,
    ACT_HOME_CLEAN, ACT_HOME_DLC, ACT_HOME_UPDATE_PROMPT, ACT_HOME_RESTORE_LIST, ACT_HOME_REPAIR, ACT_MODS_APPLY,
    ACT_DELETE_GAME, ACT_ADOPT, ACT_LINK, ACT_MTP_STOP
} Action;


typedef struct { bool app; int i, problems; } HostRow;
typedef struct { int game, mod; } ModRow;
typedef char PathText[320];

#define HEAD_Y 86
#define FOOT_Y 648
#define EDGE_X 30
#define EDGE_W 1220
#define SIDE_X 44
#define SIDE_W 206
#define LIST_Y 100
#define LIST_H 540
#define LEFT_X 280
#define LEFT_W 430
#define RIGHT_X 730
#define RIGHT_W 520
#define INFO_H 38
#define UPDATE_NOTES_LINES 13

static struct {
    Library lib;
    NspInfo *nsps;
    int nsp_count, nsp_cap, nsp_room;
    const char **nsp_paths, **nsp_sibs;
    int tab, sel[TAB_COUNT], scroll[TAB_COUNT];
    DlgKind dlg;
    Action act;
    int act_arg;
    char act_path[320];
    int dlc_all_n;
    bool dlc_all;
    char dlg_title[128], dlg_body[8192];
    Color dlg_color;
    float prog;
    char prog_text[200];
    uint64_t prog_last;
    char *log;
    int log_lines, log_scroll;
    UpdateInfo update;
    int update_scroll;
    char updated[32];
    bool start_pick;
    char keys_path[48];
    const char *title_keys;
    bool auto_compat;
    bool compat_auto_run;
    ConvertPlan plan;
    int plan_prog, choose_sel;
    bool allow_older;
    int home_app_idx;
    AppPickRow app_rows[APP_PICK_MAX];
    int app_pick_n, app_sel, app_top, app_pick_ctx, app_pick_total;
    char app_base[320], app_update[320];
    bool app_pick_usb;
    UsbItem app_pick_usb_item;
    int conv_queue[APP_PICK_MAX], conv_queue_n, conv_queue_i;
    bool conv_queue_active;
    char conv_used_updates[APP_PICK_MAX][320];
    int conv_used_updates_n;
    char conv_failures[APP_PICK_MAX * 220];
    char conv_successes[APP_PICK_MAX * 200];
    int conv_success_n;
    int home_queue[APP_PICK_MAX], home_queue_n, home_queue_i, home_ok_n;
    bool home_queue_active, home_queue_in_style, home_queue_waiting;
    uint64_t home_queue_app;
    char home_queue_name[128];
    bool home_queue_pending_ok;
    char home_queue_pending_why[400];
    char home_results[APP_PICK_MAX * 420];
    bool home_all_usb;
    char home_base[320], home_update[320];
    HomeInstall home;
    bool home_ours;
    char home_stub[96];
    char home_nup[320];
    int hs_nsp, hs_sel, hs_pick_app;
    bool home_style_first;
    bool hs_icon_only;
    uint64_t hs_id;
    uint64_t hs_app;
    char hs_dump_name[128];
    char hs_name[128];
    bool hs_name_typed;
    uint32_t hs_store_languages;
    char hs_publisher[96];
    uint8_t *hs_icon;
    size_t hs_icon_n;
    char hs_icon_from[128];
    Image hs_preview;
    bool hs_has_dump_icon;
    Image hs_dump_preview;
    char hs_status[300];
    HomeInstall *home_installs;
    Image *home_icons;
    int home_count, home_cap, home_icons_cap;
    int *home_pick, home_pick_count, home_pick_sel, home_pick_top;
    bool *home_pick_partial;
    int *link, link_cap, link_rows, link_sel, link_top, link_unknown, link_game;
    uint64_t link_program;
    bool *home_pick_added;
    int home_action_sel;
    int *home_dlc, home_dlc_n;
    DlcPlace *places;
    int place_cap, place_n, place_sel, place_top;
    bool home_remove_prompt;
    HomeWhere home_where;
    bool home_where_ok[2];
    int64_t home_where_free[2];
    char home_where_why[2][200];
    bool home_direct[2];
    int64_t home_direct_bytes;
    bool home_ok[2];
    char home_why[2][400];
    char home_what[2][400], home_free[2][48];
    HomeInstall home_info[2];
    bool vl_hidden;
    VfsEntry *icons;
    int icon_count, icon_sel, icon_top;
    PathText *del_paths;
    uint64_t *del_ids;
    int del_n, del_cap, del_ids_cap;
    bool del_dlc;
    int64_t del_bytes;
    bool del_saves_offer;
    bool del_saves;
    bool del_lib;
    int del_lib_game;
    UserRow users[USERS_MAX];
    int user_count, user_sel;
    HostRow *host_rows;
    int host_row_count, host_row_cap, host_sel, host_top, host_best, host_game;
    Signature *sigs;
    int sig_count, sig_cap, sig_s1, sig_sel, sig_top;
    AppEntry *apps;
    int app_count;
    ModSet *mod_sets;
    int mod_set_count, mod_set_cap, mod_kbase;
    ModRow *mod_rows;
    int mod_row_count, mod_row_cap;
    bool mods_loaded;
    KaihenTitle *ktitles;
    Game *kgames;
    int ktitle_count, kgame_cap;
} U;

static void list_append(char *dst, size_t n, const char *line) {
    if (!dst[0]) {
        snprintf(dst, n, "%s", line);
        return;
    }
    size_t used = strlen(dst);
    if (used + 1 >= n) {
        app_log("result list is full; dropping: %s", line);
        return;
    }
    strncat(dst, line, n - used - 1);
}

static void message(Color c, const char *title, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void conv_queue_summary(void);
static bool home_added_title(uint64_t id);
static int dump_app_count(NspInfo *n);
static bool dump_all_added(NspInfo *n);
static bool dump_some_added(NspInfo *n);
static void home_queue_next(void);
static void home_queue_skip(void);

static void conv_queue_clear(void) {
    U.conv_queue_active = false;
    U.conv_queue_i = 0;
    U.conv_failures[0] = 0;
    U.conv_successes[0] = 0;
    U.conv_success_n = 0;
}

static bool dump_update_only(const NspInfo *o) {
    return o->ok && o->kind == NSP_UPDATE && !o->with_update && o->cnmts < 2 && strcmp(o->container, ".xci") &&
           strcmp(o->container, ".xcz");
}

static bool path_update_only(const char *path) {
    if (!path || !path[0]) return false;
    for (int i = 0; i < U.nsp_count; i++) {
        if (!strcmp(U.nsps[i].path, path)) {
            NspInfo *o = &U.nsps[i];
            bool only = !o->inspected ? nsp_inspect(o) && dump_update_only(o) : dump_update_only(o);
            if (!only) app_log("USB: %s may hold a base game; keeping it", path);
            return only;
        }
    }
    return false;
}

static void conv_used_update_add(const char *path) {
    if (!path || !path[0]) return;
    for (int i = 0; i < U.conv_used_updates_n; i++)
        if (!strcmp(U.conv_used_updates[i], path)) return;
    const NspInfo *o = NULL;
    for (int i = 0; i < U.nsp_count; i++)
        if (!strcmp(U.nsps[i].path, path)) {
            o = &U.nsps[i];
            break;
        }
    if (!o || (!o->inspected && !nsp_inspect((NspInfo *)o)) || !dump_update_only(o)) {
        if (o) app_log("convert: %s was used as an update but may hold a base game; not offered for deletion", path);
        return;
    }
    if (U.conv_used_updates_n < APP_PICK_MAX)
        snprintf(U.conv_used_updates[U.conv_used_updates_n++], sizeof(U.conv_used_updates[0]), "%s", path);
}

static bool conv_queue_finish(char *failures, size_t failures_n, char *successes, size_t successes_n) {
    bool had = U.conv_failures[0] != 0;
    if (failures_n) snprintf(failures, failures_n, "%s", U.conv_failures);
    if (successes_n) snprintf(successes, successes_n, "%s", U.conv_successes);
    conv_queue_clear();
    return had;
}

static void conv_queue_summary(void) {
    if (!U.conv_queue_active && !U.conv_failures[0] && !U.conv_successes[0]) return;
    char failures[sizeof(U.conv_failures)], successes[sizeof(U.conv_successes)];
    bool had_failures = conv_queue_finish(failures, sizeof(failures), successes, sizeof(successes));
    if (successes[0] && had_failures)
        message(C_WARN, "Some games converted", "Converted:\n%s\n\nSome games not converted:\n%s", successes, failures);
    else if (had_failures)
        message(C_WARN, "Some games not converted", "%s", failures);
    else if (successes[0])
        message(C_ACCENT, "Converted", "%s", successes);
}

static int hs_rows(void) { return U.hs_icon_only ? 3 : 4; }
static int hs_row(int i) { return U.hs_icon_only && i ? i + 1 : i; }

static int text_h(int font, int w, const char *s) {
    gfx_clip((Rect){0, 0, 0, 0});
    int h = gfx_text_wrap(font, 0, 0, w, 0, 0, s);
    gfx_unclip();
    return h;
}

static void text_center(int font, Rect r, Color c, const char *s) {
    gfx_text(font, r.x + (r.w - gfx_text_width(font, s)) / 2, r.y + (r.h - gfx_line_height(font)) / 2, c, s);
}

static Color tint(Color c, unsigned a) { return (c & 0x00ffffffu) | ((Color)a << 24); }

static bool face_button(const char *btn) { return strlen(btn) == 1 && btn[0] != 'L' && btn[0] != 'R'; }

static int glyph_w(const char *btn) {
    if (!strcmp(btn, "LR")) return 2 * glyph_w("L") + 6;
    return face_button(btn) ? 30 : 18 + gfx_text_width(FONT_BODY_BOLD, btn);
}

static int button_glyph(int x, int y, const char *btn, Color bg, Color fg) {
    if (!strcmp(btn, "LR")) {
        int w = button_glyph(x, y, "L", bg, fg);
        return w + 6 + button_glyph(x + w + 6, y, "R", bg, fg);
    }
    int w = glyph_w(btn);
    Rect r = {x, y, w, 30};
    gfx_round(r, face_button(btn) ? 15 : 8, bg);
    text_center(FONT_BODY_BOLD, (Rect){r.x, r.y - 1, r.w, r.h}, fg, btn);
    return w;
}

static int hint_w(const char *btn, const char *label) { return glyph_w(btn) + 10 + gfx_text_width(FONT_BODY, label); }

static int hint(int x, int y, const char *btn, const char *label) {
    int w = button_glyph(x, y, btn, C_TEXT, C_DARK);
    gfx_text(FONT_BODY, x + w + 10, y + (30 - gfx_line_height(FONT_BODY)) / 2, C_TEXT, label);
    return hint_w(btn, label);
}

static int pill(int x, int y, const char *text, Color bg, Color fg) {
    int w = gfx_text_width(FONT_SMALL, text) + 22;
    gfx_round((Rect){x, y, w, 28}, 14, bg);
    gfx_text(FONT_SMALL, x + 11, y + 2, fg, text);
    return w;
}

static void sel_frame(Rect r, Color fill) {
    for (int d = 3; d >= 1; d--) {
        Color glow[SEL_RING_N];
        for (int i = 0; i < SEL_RING_N; i++) glow[i] = tint(SEL_RING[i], (unsigned)(16 * (4 - d)));
        gfx_round_outline_conic((Rect){r.x - d, r.y - d, r.w + 2 * d, r.h + 2 * d}, 14 + d, 1, glow, SEL_RING_N);
    }
    gfx_round(r, 14, fill);
    gfx_round_outline_conic(r, 14, 3, SEL_RING, SEL_RING_N);
}

static void card_row(Rect r, bool sel, bool off) {
    if (!sel) gfx_round(r, 14, C_PANEL2);
    else if (off) {
        gfx_round(r, 14, C_SEL_DLG);
        gfx_round_outline(r, 14, 2, C_FAINT);
    } else sel_frame(r, C_SEL_DLG);
}

static void list_rows(Rect area, int rowh, int first, int count, int per, int sel) {
    int n = count - first < per ? count - first : per;
    for (int k = 0; k + 1 < n; k++)
        if (first + k != sel && first + k + 1 != sel)
            gfx_fill((Rect){area.x + 14, area.y + (k + 1) * rowh - 1, area.w - 28, 1}, C_LINE);
    if (sel >= first && sel < first + n) sel_frame((Rect){area.x, area.y + (sel - first) * rowh, area.w, rowh}, C_SEL);
}

static uint32_t hash_str(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

static void initials(const char *name, char out[4]) {
    int n = 0;
    bool start = true;
    for (const char *p = name; *p && n < 2; p++) {
        bool alnum = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9');
        if (alnum && start) out[n++] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 32) : *p;
        start = !alnum;
    }
    out[n] = 0;
}

static void game_icon(const Game *g, Rect r, bool big) {
    const Image *img = big ? &g->icon_big : &g->icon_small;
    int rad = big ? 16 : 10;
    if (img->px) { gfx_image(img, r, rad, 255); return; }
    static const Color tones[] = {HEX(0x3f6b55), HEX(0x4d5b8a), HEX(0x7a4e6b), HEX(0x80643a), HEX(0x3d6f7a), HEX(0x6a4f8c)};
    Color c = g->builtin ? HEX(0x2f6b45) : tones[hash_str(g->id) % (sizeof(tones) / sizeof(*tones))];
    gfx_round(r, rad, c);
    char ini[4];
    initials(g->name, ini);
    text_center(big ? FONT_HERO : FONT_BODY_BOLD, r, RGBA(255, 255, 255, 230), ini);
}

static void status_style(const Game *g, const char **label, Color *c) {
    if (g->builtin) { *label = "Host game"; *c = C_GOOD; return; }
    if (g->unknown) { *label = "Unrecognised"; *c = C_WARN; return; }
    const char *s = g->status;
    if (!strcmp(s, "plays")) { *label = "Plays"; *c = C_GOOD; }
    else if (!strcmp(s, "partial")) { *label = "Partly works"; *c = C_WARN; }
    else if (!strcmp(s, "crashes") || !strcmp(s, "broken")) { *label = "Does not work"; *c = C_BAD; }
    else { *label = "Not tested yet"; *c = C_INFO; }
}

static void ensure_visible(int tab, int count, int per_page) {
    int *sel = &U.sel[tab], *top = &U.scroll[tab];
    if (*sel >= count) *sel = count - 1;
    if (*sel < 0) *sel = 0;
    if (*sel < *top) *top = *sel;
    if (*sel >= *top + per_page) *top = *sel - per_page + 1;
    if (*top < 0) *top = 0;
}

static void scrollbar(Rect area, int top, int count, int per_page) {
    if (count <= per_page) return;
    int h = area.h * per_page / count, y = area.y + (area.h - h) * top / (count - per_page);
    gfx_round((Rect){area.x + area.w + 6, y, 4, h}, 2, C_SCROLL);
}

static void panel(Rect r) { gfx_round(r, 16, C_PANEL); }

static int home_whole(uint64_t app) {
    for (int i = 0; i < U.home_count; i++)
        if (nsp_base_id(U.home_installs[i].app_id) == nsp_base_id(app) && !U.home_installs[i].files_sd) return i;
    return -1;
}

static int dlc_count(const Game *g) {
    int n = g->dlc && g->dlc[0] ? 1 : 0;
    for (const char *p = g->dlc; p && *p; p++) n += *p == ',';
    return n;
}

static void info_row(int x, int y, int w, const char *key, const char *val, Color vc) {
    gfx_text(FONT_SMALL, x, y + (INFO_H - gfx_line_height(FONT_SMALL)) / 2, C_DIM, key);
    int vy = y + (INFO_H - gfx_line_height(FONT_BODY)) / 2, room = w - 140, vw = gfx_text_width(FONT_BODY, val);
    if (vw > room) gfx_text_ellipsis(FONT_BODY, x + 140, vy, room, vc, val);
    else gfx_text(FONT_BODY, x + w - vw, vy, vc, val);
    gfx_fill((Rect){x, y + INFO_H - 1, w, 1}, C_LINE);
}

static void notice(Rect r, Color accent, const char *title, const char *body) {
    gfx_round(r, 12, tint(accent, 30));
    gfx_round((Rect){r.x, r.y + 12, 4, r.h - 24}, 2, accent);
    int y = r.y + 12;
    if (title) {
        gfx_text(FONT_BODY_BOLD, r.x + 20, y, accent, title);
        y += gfx_line_height(FONT_BODY_BOLD) + 2;
    }
    int lines = (r.y + r.h - y - 8) / gfx_line_height(FONT_SMALL);
    gfx_text_wrap(FONT_SMALL, r.x + 20, y, r.w - 36, lines < 1 ? 1 : lines, C_DIM, body);
}

static int notice_height(int w, const char *title, const char *body) {
    return 26 + (title ? gfx_line_height(FONT_BODY_BOLD) + 2 : 0) + text_h(FONT_SMALL, w - 36, body);
}
static void notice_bottom(int x, int bottom, int w, Color accent, const char *title, const char *body) {
    int h = notice_height(w, title, body);
    notice((Rect){x, bottom - h, w, h}, accent, title, body);
}

static int mods_on(const ModSet *s) {
    int n = 0;
    for (int i = 0; i < s->count; i++) n += s->mods[i].on && !s->mods[i].problem[0];
    return n;
}

static const KaihenTitle *row_kaihen(int game) {
    return game >= U.mod_kbase && game - U.mod_kbase < U.ktitle_count ? &U.ktitles[game - U.mod_kbase] : NULL;
}
static const Game *row_game(int game) { return row_kaihen(game) ? &U.kgames[game - U.mod_kbase] : &U.lib.games[game]; }
static const char *row_blocker(int game) {
    return row_kaihen(game) ? lib_kaihen_blocker(&U.lib, row_kaihen(game)) : lib_mods_blocker(&U.lib, game);
}

static void compat_text(const Game *g, char *out, size_t n, Color *c) {
    const CompatInfo *ci = &g->compat;
    switch (ci->state) {
    case COMPAT_ST_APPLIED:
        snprintf(out, n, "%d applied (system %s)", ci->changes, ci->version);
        *c = C_GOOD;
        break;
    case COMPAT_ST_NONE: snprintf(out, n, "None needed"); *c = C_TEXT; break;
    case COMPAT_ST_PENDING:
        snprintf(out, n, "%d not applied yet: press X", ci->changes);
        *c = C_WARN;
        break;
    case COMPAT_ST_NO_PATCHER: snprintf(out, n, "Patcher not copied yet: press X"); *c = C_WARN; break;
    case COMPAT_ST_FAILED:
        if (!strncmp(ci->note, "You stopped", 11)) { snprintf(out, n, "Stopped: press X to run again"); *c = C_WARN; }
        else { snprintf(out, n, "Failed: %s", ci->note); *c = C_BAD; }
        break;
    default: snprintf(out, n, "Not checked yet: press X"); *c = C_DIM; break;
    }
}

static int find_game(const char *id) {
    for (int i = 0; i < U.lib.count; i++)
        if (!strcmp(U.lib.games[i].id, id)) return i;
    return -1;
}

static bool nsp_room(int need) {
    if (need <= U.nsp_room) return true;
    int *pick = realloc(U.home_pick, (size_t)need * sizeof(int));
    if (pick) U.home_pick = pick;
    bool *added = realloc(U.home_pick_added, (size_t)need * sizeof(bool));
    if (added) U.home_pick_added = added;
    bool *partial = realloc(U.home_pick_partial, (size_t)need * sizeof(bool));
    if (partial) U.home_pick_partial = partial;
    int *dlc = realloc(U.home_dlc, (size_t)need * sizeof(int));
    if (dlc) U.home_dlc = dlc;
    const char **paths = realloc(U.nsp_paths, (size_t)need * sizeof(char *));
    if (paths) U.nsp_paths = paths;
    const char **sibs = realloc(U.nsp_sibs, (size_t)need * sizeof(char *));
    if (sibs) U.nsp_sibs = sibs;
    if (!pick || !added || !partial || !dlc || !paths || !sibs) return false;
    U.nsp_room = need;
    return true;
}

static bool del_add(const char *path) {
    if (!grow(&U.del_paths, &U.del_cap, U.del_n + 1, sizeof(*U.del_paths))) return false;
    snprintf(U.del_paths[U.del_n++], sizeof(*U.del_paths), "%s", path);
    return true;
}

static int file_dlc(const char *path, uint64_t app) {
    for (int i = 0; path && i < U.nsp_count; i++) {
        NspInfo *n = &U.nsps[i];
        if (strcmp(n->path, path)) continue;
        int count = nsp_app_ids(n, U.keys_path);
        for (int k = 0; k < count; k++)
            if (nsp_base_id(n->app_ids[k]) == nsp_base_id(app)) return n->app_dlc[k];
        return 0;
    }
    return 0;
}

static int ui_nup_read(void *user, uint64_t off, void *buf, size_t n);
static int game_by_title(uint64_t id);
static bool home_code_only(const HomeInstall *h);

static bool nsd_has_missing_addon(const char *path, const Game *g) {
    VfsFile *f = g ? vfs_open(VFS_SD, path, false) : NULL;
    char e2[300];
    Pkg *p = f ? pkg_open(ui_nup_read, f, (uint64_t)vfs_size(f), NULL, e2, sizeof(e2)) : NULL;
    bool missing = !p;
    const PkgMeta *m;
    for (int i = 0; !missing && (m = pkg_meta(p, META_AOC, i)); i++) missing = !lib_dlc_built_in(g, m->title_id);
    if (p) pkg_close(p);
    if (f) vfs_close(f);
    return missing;
}

static bool lib_has_file_dlc(const Game *g, const char *path, uint64_t dlc) {
    return lib_dlc_built_in(g, dlc) && !(nsd_is_name(path) && nsd_has_missing_addon(path, g));
}

static bool file_dlc_left(const char *path, uint64_t app) {
    HomeDlcInfo in;
    char err[400];
    if (!file_dlc(path, app)) return false;
    for (int i = 0; nsd_is_name(path) && i < U.home_count; i++) {
        int gi = U.home_installs[i].app_id == app && home_code_only(&U.home_installs[i]) ? game_by_title(app) : -1;
        if (gi >= 0) return nsd_has_missing_addon(path, &U.lib.games[gi]);
    }
    return home_dlc_add(app, &path, 1, U.keys_path, true, NULL, &in, err, sizeof(err)) || in.left_out;
}

static bool file_any_dlc_left(const char *path) {
    for (int i = 0; i < U.nsp_count; i++) {
        NspInfo *n = &U.nsps[i];
        if (strcmp(n->path, path)) continue;
        int count = nsp_app_ids(n, U.keys_path);
        for (int k = 0; k < count; k++)
            if (n->app_dlc[k] && file_dlc_left(path, n->app_ids[k])) return true;
        return false;
    }
    return false;
}

static void dlc_needs_text(const HomeDlcInfo *in, char *out, size_t n) {
    out[0] = 0;
    if (in->left_out)
        snprintf(out, n, "%s DLC needs version %u or later of the game. Add the game to HOME again with its update first.",
                 in->left_out == 1 ? "One" : "Some", in->needs);
}

static void home_icons_load(void);

static void reload(void) {
    char keep[24] = {0};
    if (U.lib.count) snprintf(keep, sizeof(keep), "%s", U.lib.games[U.sel[TAB_LIBRARY]].id);
    lib_load(&U.lib);
    U.mods_loaded = false;
    int i = keep[0] ? find_game(keep) : -1;
    U.sel[TAB_LIBRARY] = i >= 0 ? i : (lib_active(&U.lib) >= 0 ? lib_active(&U.lib) : 0);
    U.nsp_count = nsp_scan(&U.nsps, &U.nsp_cap);
    if (!nsp_room(U.nsp_count + 1)) U.nsp_count = U.nsp_room ? U.nsp_room - 1 : 0;
    U.home_count = home_list(&U.home_installs, &U.home_cap);
    home_icons_load();
    U.vl_hidden = home_updates_hidden();
    if (U.sel[TAB_HOME] >= U.home_count + 1) U.sel[TAB_HOME] = U.home_count ? U.home_count - 1 : 0;
    bool named = false;
    for (int i = 0; i < U.nsp_count; i++) {
        NspInfo *n = &U.nsps[i];
        if (n->name[0] || n->kind == NSP_DLC || !n->title_id) continue;
        snprintf(n->name, sizeof(n->name), "%s", lib_console_name(nsp_base_id(n->title_id)));
        named |= n->name[0] != 0;
    }
    if (named) nsp_sort(U.nsps, U.nsp_count);
    char own_keys[SS_PATH_MAX + 12];
    snprintf(own_keys, sizeof(own_keys), "%s/prod.keys", SS_ROOT);
    const char *KEYS[] = {"/switch/prod.keys", own_keys};
    U.keys_path[0] = 0;
    for (size_t k = 0; k < sizeof(KEYS) / sizeof(*KEYS); k++) {
        bool d;
        if (vfs_stat(VFS_SD, KEYS[k], &d, NULL) == 0 && !d) { snprintf(U.keys_path, sizeof(U.keys_path), "%s", KEYS[k]); break; }
    }
    U.title_keys = title_keys_path();
}

static void load_log(void) {
    free(U.log);
    U.log = NULL;
    VfsFile *f = vfs_open(VFS_SD, LOG_PATH, false);
    int64_t size = f ? vfs_size(f) : -1;
    if (f && size > 0) {
        int64_t want = size > 24576 ? 24576 : size;
        U.log = malloc((size_t)want + 1);
        size_t got = 0;
        if (U.log && vfs_read(f, size - want, U.log, (size_t)want, &got) == 0) {
            U.log[got] = 0;
            if (want < size) {
                char *nl = strchr(U.log, '\n');
                if (nl) memmove(U.log, nl + 1, strlen(nl + 1) + 1);
            }
        }
    }
    vfs_close(f);
    if (!U.log) U.log = strdup(app_log_tail());
    U.log_lines = 0;
    for (char *p = U.log; *p; p++)
        if (*p == '\n') U.log_lines++;
    U.log_scroll = 0;
}

static void open_users(void);
static void open_hosts(void);

Library *ui_library(void) { return &U.lib; }
const char *ui_keys_path(void) { return U.keys_path; }

static void start_pick(void) {
    U.start_pick = false;
    if (!U.lib.play_user_set) {
        U.tab = TAB_SAVES;
        open_users();
    } else if (!U.lib.host_chosen) open_hosts();
}

void ui_init(void) {
    memset(&U, 0, sizeof(U));
    reload();
    U.auto_compat = true;
    char names[400];
    bool signature;
    int dropped = lib_hosts_drop_gone(&U.lib, names, sizeof(names), &signature);
    if (!dropped) {
        start_pick();
        return;
    }
    reload();
    U.start_pick = true;
    if (dropped == 1)
        message(C_ACCENT, "Host removed", "%s is no longer on the console, so it's off the host list.%s", names,
                signature ? " Add to HOME can still use its signature." : "");
    else
        message(C_ACCENT, "Hosts removed", "These are no longer on the console, so they're off the host list: %s.%s", names,
                signature ? "\n\nAdd to HOME can still use their signatures." : "");
}

static void home_icons_free(void) {
    if (U.home_icons) {
        for (int i = 0; i < U.home_icons_cap; i++) img_free(&U.home_icons[i]);
        free(U.home_icons);
    }
    U.home_icons = NULL;
    U.home_icons_cap = 0;
}

void ui_exit(void) {
    mtp_install_stop();
    home_icons_free();
    lib_free(&U.lib);
    free(U.hs_icon);
    img_free(&U.hs_preview);
    img_free(&U.hs_dump_preview);
    free(U.icons);
    free(U.log);
    update_free(&U.update);
}

#include <stdarg.h>
static void message(Color c, const char *title, const char *fmt, ...) {
    U.dlg = DLG_MESSAGE;
    U.dlg_color = c;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "%s", title);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(U.dlg_body, sizeof(U.dlg_body), fmt, ap);
    va_end(ap);
}

static int user_pitch(void) { return U.user_count > 5 ? 50 : 58; }

#define HOST_ROWS 6

static void host_line(int i, char *out, size_t n) {
    const Library *L = &U.lib;
    const Host *h = &L->hs.list[i];
    const char *game = "Itself";
    for (int k = 0; k < L->count; k++)
        if (!L->games[k].builtin && L->games[k].host == i) game = L->games[k].name;
    const char *edition = h->edition == EDITION_S2      ? "  \xe2\x80\xa2  Switch 2 Edition"
                          : h->edition == EDITION_ASK   ? "  \xe2\x80\xa2  open SeedSwap from it once"
                          : h->edition == EDITION_STUCK ? "  \xe2\x80\xa2  this game never runs"
                                                        : "";
    snprintf(out, n, "%s%s%s%s%s", game, lib_host_gone(h->id) ? "  \xe2\x80\xa2  not on the console" : "", edition,
             !h->klfs ? (L->hs.klfs_on ? "  \xe2\x80\xa2  needs a newer kaiHEN" : "  \xe2\x80\xa2  needs kaiHEN's LayeredFS") : "",
             L->play_user_set && !h->user_save ? "  \xe2\x80\xa2  no save for the play user yet" : "");
}

static int sig_row(int i) { return i + (i < U.sig_s1 ? 1 : 2); }

static void sig_header(Rect row, bool s2) {
    int n = s2 ? U.sig_count - U.sig_s1 : U.sig_s1;
    gfx_text(FONT_BODY_BOLD, row.x, row.y + 4, C_ACCENT, s2 ? "Switch 2" : "Switch 1");
    gfx_text_ellipsis(FONT_SMALL, row.x, row.y + 28, row.w, C_DIM,
                      n ? (s2 ? "These can sign Switch 2 games." : "These can sign Switch 1 games.")
                      : "None yet. SeedSwap reads them from your installed games when it needs one.");
}

static void sig_card(Rect row, int i) {
    static const char *const FROM[] = {"From an installed game", "From a dump", "From a game on HOME"};
    static const char *const COVERS[] = {"Only itself", "Under its ID", "Some games", "Most games"};
    const Signature *s = &U.sigs[i];
    Color c = s->covers == COVERS_MOST ? C_ACCENT : s->covers == COVERS_ITSELF ? C_FAINT : C_TEXT;
    int tw = gfx_text_width(FONT_SMALL, COVERS[s->covers]) + 22, pw = s->picked ? gfx_text_width(FONT_SMALL, "Picked") + 30 : 0;
    char sub[160];
    card_row(row, i == U.sig_sel, false);
    gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - tw - pw - 40, C_TEXT, s->name);
    snprintf(sub, sizeof(sub), "%s%s%s", s->covers == COVERS_MOST ? "Recommended  \xe2\x80\xa2  " : "", FROM[s->from], s->host[0] ? "  \xe2\x80\xa2  used by a host" : "");
    gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - tw - pw - 40, C_DIM, sub);
    if (pw) pill(row.x + row.w - tw - pw - 12, row.y + 12, "Picked", tint(C_GOOD, 40), C_GOOD);
    pill(row.x + row.w - tw - 12, row.y + 12, COVERS[s->covers], tint(c, 40), c);
}

static bool home_code_only(const HomeInstall *h);
static bool dlc_place_has(const DlcPlace *p, uint64_t dlc);
static const char *dlc_place_name(const DlcPlace *p);
static bool home_broken(const HomeInstall *h);

static int home_choice(HomeWhere w, Rect r, bool draw) {
    bool ok = U.home_ok[w];
    int in = r.w - 36, y = r.y + 14, lh = gfx_line_height(FONT_SMALL);
    if (draw) {
        gfx_round(r, 14, ok ? tint(C_ACCENT, 24) : C_PANEL2);
        if (ok) gfx_round_outline(r, 14, 2, tint(C_ACCENT, 120));
        int bw = button_glyph(r.x + 18, y, w == HOME_SD ? "X" : "A", ok ? C_TEXT : C_FAINT, C_DARK);
        gfx_text(FONT_BODY_BOLD, r.x + 18 + bw + 12, y + (30 - gfx_line_height(FONT_BODY_BOLD)) / 2,
                 ok ? C_ACCENT : C_FAINT, w == HOME_SD ? "SD card" : "System memory");
        if (ok && U.home_free[w][0])
            gfx_text(FONT_SMALL, r.x + r.w - 18 - gfx_text_width(FONT_SMALL, U.home_free[w]), y + (30 - lh) / 2, C_DIM,
                     U.home_free[w]);
    }
    y += 40;
    if (draw) gfx_text_wrap(FONT_SMALL, r.x + 18, y, in, 0, ok ? C_TEXT : C_WARN, U.home_what[w]);
    return y + text_h(FONT_SMALL, in, U.home_what[w]) + 14 - r.y;
}

static int home_add_body(int x, int y, int w, bool draw) {
    int top = y, half = (w - 16) / 2;
    if (draw) gfx_text_wrap(FONT_SMALL, x, y, w, 0, C_DIM, U.dlg_body);
    y += text_h(FONT_SMALL, w, U.dlg_body) + 14;
    if (U.home_ours) {
        const char *again = "SeedSwap added it before. Adding it again replaces that.";
        if (draw) gfx_text_wrap(FONT_SMALL, x, y, w, 0, C_WARN, again);
        y += text_h(FONT_SMALL, w, again) + 14;
    }
    Rect sd = {x, y, half, 0}, nand = {x + half + 16, y, half, 0};
    int a = home_choice(HOME_SD, sd, false), b = home_choice(HOME_NAND, nand, false);
    sd.h = nand.h = a > b ? a : b;
    if (draw) {
        home_choice(HOME_SD, sd, true);
        home_choice(HOME_NAND, nand, true);
    }
    y += sd.h + 16;
    if (draw) {
        int lh = gfx_line_height(FONT_BODY);
        bool on = U.home_remove_prompt;
        const char *state = on ? "On" : "Off";
        int bw = button_glyph(x + 18, y + 12, "Y", C_TEXT, C_DARK), pw = gfx_text_width(FONT_SMALL, state) + 22;
        gfx_text(FONT_BODY, x + 18 + bw + 12, y, C_TEXT, "Hide its update notice");
        gfx_text(FONT_SMALL, x + 18 + bw + 12, y + lh, C_DIM, "Turn it on when this isn't the newest update.");
        pill(x + w - 18 - pw, y + 13, state, tint(on ? C_ACCENT : C_FAINT, 40), on ? C_ACCENT : C_DIM);
    }
    return y + 54 - top;
}

static int update_notes_h(void) {
    int h = text_h(FONT_SMALL, 760 - 36 * 2 - 16, U.update.notes);
    int most = UPDATE_NOTES_LINES * gfx_line_height(FONT_SMALL);
    return h < most ? h : most;
}

static void draw_dialog(void) {
    if (U.dlg == DLG_NONE) return;
    gfx_fill((Rect){0, 0, SCREEN_W, SCREEN_H}, RGBA(0, 0, 0, 165));
    bool home_add = U.dlg == DLG_CONFIRM && U.act == ACT_HOME_ADD;
    int w = home_add ? 880 : 760, pad = 36;
    int body_h = U.dlg == DLG_PROGRESS ? 96 : U.dlg == DLG_CHOOSE ? 58 * U.plan.count + 40
               : U.dlg == DLG_USERS ? user_pitch() * U.user_count + 40 + 66
               : U.dlg == DLG_HOSTS ? 58 * (U.host_row_count < HOST_ROWS ? U.host_row_count : HOST_ROWS) + 40
               : U.dlg == DLG_SIGNATURES ? 58 * (U.sig_count + 2 < HOST_ROWS ? U.sig_count + 2 : HOST_ROWS) + 40
               : U.dlg == DLG_HOMESTYLE ? 58 * hs_rows() + 40
               : U.dlg == DLG_ICONS ? 58 * (U.icon_count < HOST_ROWS ? U.icon_count : HOST_ROWS) + 40
               : U.dlg == DLG_HOME_PICK ? 58 * (U.home_pick_count < HOST_ROWS ? U.home_pick_count : HOST_ROWS) + 40
               : U.dlg == DLG_HOME_ACTION ? 58 * 7 + 40
               : U.dlg == DLG_UPDATE ? update_notes_h() + 40
               : home_add ? home_add_body(0, 0, w - pad * 2, false) + 16
               : U.dlg == DLG_LINK ? 58 * (U.link_rows < HOST_ROWS ? U.link_rows : HOST_ROWS) + 40
               : U.dlg == DLG_DLC_PICK ? 58 * (U.place_n < HOST_ROWS ? U.place_n : HOST_ROWS) + 40
               : U.dlg == DLG_APP_PICK ? 58 * (U.app_pick_n + 1 < HOST_ROWS ? U.app_pick_n + 1 : HOST_ROWS) + 40
               : text_h(FONT_BODY, w - pad * 2, U.dlg_body);
    if (body_h > 400 && U.dlg != DLG_USERS && U.dlg != DLG_HOME_ACTION && !home_add) body_h = 400;
    int h = pad + 44 + body_h + (U.dlg == DLG_PROGRESS ? 24 : 100);
    Rect r = {(SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h};
    gfx_round((Rect){r.x - 1, r.y - 1, r.w + 2, r.h + 2}, 20, RGBA(255, 255, 255, 28));
    gfx_round(r, 20, C_DLG);
    Color tc = U.dlg_color == C_WARN || U.dlg_color == C_BAD ? U.dlg_color : C_TEXT;
    gfx_text_ellipsis(FONT_TITLE, r.x + pad, r.y + pad + 2, w - pad * 2, tc, U.dlg_title);
    int y = r.y + pad + 52;
    if (U.dlg == DLG_PROGRESS) {
        Rect bar = {r.x + pad, y + 8, w - pad * 2, 14};
        gfx_round(bar, 7, C_PANEL2);
        if (U.prog >= 0) {
            int fw = (int)((float)bar.w * (U.prog > 1 ? 1 : U.prog));
            if (fw > 14) gfx_round((Rect){bar.x, bar.y, fw, bar.h}, 7, U.dlg_color);
            char pct[16];
            snprintf(pct, sizeof(pct), "%d%%", (int)(U.prog * 100 + 0.5f));
            gfx_text(FONT_BODY_BOLD, bar.x + bar.w - gfx_text_width(FONT_BODY_BOLD, pct), y + 34, C_TEXT, pct);
        }
        gfx_text_ellipsis(FONT_SMALL, bar.x, y + 38, bar.w - 90, C_DIM, U.prog_text);
        gfx_text(FONT_SMALL, bar.x, y + 70, C_FAINT, "Don't turn off the console or close SeedSwap.");
        return;
    }
    int by = r.y + h - pad - 30, bx = r.x + w - pad;
    gfx_fill((Rect){r.x + pad, by - 16, w - pad * 2, 1}, C_LINE);
    if (U.dlg == DLG_CHOOSE) {
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, "This dump holds several games. Pick one.");
        for (int i = 0; i < U.plan.count; i++) {
            const ConvertProgram *p = &U.plan.programs[i];
            Rect row = {r.x + pad, y + 32 + 58 * i, w - pad * 2, 52};
            card_row(row, i == U.choose_sel, false);
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, C_TEXT, p->name);
            char sub[200];
            snprintf(sub, sizeof(sub), "%016llX%s%s", (unsigned long long)p->program_id,
                     p->note[0] ? "  \xe2\x80\xa2  " : "", p->note);
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_DIM, sub);
        }
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_APP_PICK) {
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, "This dump holds several games. Pick one, or all of them.");
        int rows = U.app_pick_n + 1 < HOST_ROWS ? U.app_pick_n + 1 : HOST_ROWS;
        for (int k = 0; k < rows && U.app_top + k < U.app_pick_n + 1; k++) {
            int i = U.app_top + k;
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            card_row(row, i == U.app_sel, false);
            char title[160], sub[200];
            bool added = false;
            if (!i) {
                int have = 0;
                for (int q = 0; q < U.app_pick_n; q++) have += home_added_title(U.app_rows[q].title_id);
                if (U.app_pick_ctx != APP_PICK_HOME) have = 0;
                added = have == U.app_pick_n;
                snprintf(title, sizeof(title), "All games (%d)", U.app_pick_n);
                if (U.app_pick_total > U.app_pick_n)
                    snprintf(sub, sizeof(sub), "First %d of %d games in this dump", U.app_pick_n, U.app_pick_total);
                else if (added)
                    snprintf(sub, sizeof(sub), "All %d games already on HOME", U.app_pick_n);
                else if (have)
                    snprintf(sub, sizeof(sub), "%d already on HOME. Adds the other %d.", have, U.app_pick_n - have);
                else
                    snprintf(sub, sizeof(sub), "Each one is added separately");
            } else {
                const AppPickRow *a = &U.app_rows[i - 1];
                added = U.app_pick_ctx == APP_PICK_HOME && home_added_title(a->title_id);
                snprintf(title, sizeof(title), "%s", a->name[0] ? a->name : "Game");
                snprintf(sub, sizeof(sub), "%016llX  v%u%s%s", (unsigned long long)a->title_id, a->version,
                         a->programs > 1 ? "  \xe2\x80\xa2  several programs" : "",
                         added ? "  \xe2\x80\xa2  Already on HOME" : "");
            }
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, added ? C_FAINT : C_TEXT, title);
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, added ? C_FAINT : C_DIM, sub);
        }
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_HOMESTYLE) {
        int rw = w - pad * 2 - 140;
        char title[4][200], sub[4][220];
        bool only = U.hs_icon_only, dump_icon = only || U.hs_has_dump_icon;
        snprintf(title[0], sizeof(title[0]), "%s",
                 only || U.hs_name_typed ? "Download the icon" : "Download the name and icon");
        snprintf(sub[0], sizeof(sub[0]), only ? "From Nintendo's US store page"
                 : U.hs_name_typed ? "Icon and languages from Nintendo's US store page"
                 : "Name from switchbrew.org; icon and languages from Nintendo's store");
        snprintf(title[1], sizeof(title[1]), "Name: %s", U.hs_name[0] ? U.hs_name : U.hs_dump_name);
        bool s2e_replace = !U.hs_name_typed && U.hs_name[0] && (U.hs_id >> 56) == 0x04 &&
                           strstr(U.hs_name, "Switch 2") && !strstr(U.hs_dump_name, "Switch 2");
        snprintf(sub[1], sizeof(sub[1]), "%s", U.hs_name_typed ? "Typed in, for every language"
                 : s2e_replace ? "Downloaded, replaces the Switch 1 name"
                 : U.hs_name[0] ? "Downloaded, for languages the dump has no name in"
                 : "From the dump. A: type a name");
        snprintf(title[2], sizeof(title[2]), "Icon: %s", U.hs_icon ? U.hs_icon_from
                 : U.hs_app ? "The one it was added with" : dump_icon ? "The dump's own" : "The dump's, else SeedSwap's");
        snprintf(sub[2], sizeof(sub[2]), "A: a picture from SD:%s/" TITLEINFO_ICON_DIR_NAME, SS_ROOT);
        snprintf(title[3], sizeof(title[3]), "Continue");
        if (U.hs_app)
            snprintf(sub[3], sizeof(sub[3]), "%s",
                     U.hs_icon ? "Put this icon on HOME" : "Put back the icon it was added with");
        else snprintf(sub[3], sizeof(sub[3]), "Add the game to HOME with this %s", only ? "icon" : "name and icon");
        for (int i = 0; i < hs_rows(); i++) {
            Rect row = {r.x + pad, y + 32 + 58 * i, rw, 52};
            card_row(row, i == U.hs_sel, false);
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, C_TEXT, title[hs_row(i)]);
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_DIM, sub[hs_row(i)]);
        }
        Rect pv = {r.x + w - pad - 120, y + 32, 120, 120};
        const Image *pv_img = U.hs_preview.px ? &U.hs_preview : U.hs_dump_preview.px ? &U.hs_dump_preview : NULL;
        if (pv_img) gfx_image(pv_img, pv, 16, 255);
        else {
            gfx_round(pv, 16, C_PANEL2);
            gfx_text_ellipsis(FONT_SMALL, pv.x + 12, pv.y + 48, pv.w - 24, C_FAINT,
                              U.hs_app ? "As added" : dump_icon ? "The dump's icon" : "Default icon");
        }
        if (U.hs_status[0])
            gfx_text_wrap(FONT_SMALL, r.x + pad, y + 32 + 58 * hs_rows() + 2, w - pad * 2, 2, C_WARN, U.hs_status);
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        if ((hs_row(U.hs_sel) == 1 && U.hs_name[0]) || (hs_row(U.hs_sel) == 2 && U.hs_icon)) {
            bx -= 28 + hint_w("X", "Default");
            hint(bx, by, "X", "Default");
        }
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_ICONS) {
        char where[160];
        snprintf(where, sizeof(where), "Pictures in SD:%s/" TITLEINFO_ICON_DIR_NAME " (made square, 384 x 384)",
                 SS_ROOT);
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, where);
        for (int k = 0; k < HOST_ROWS && U.icon_top + k < U.icon_count; k++) {
            int i = U.icon_top + k;
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            card_row(row, i == U.icon_sel, false);
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, C_TEXT, U.icons[i].name);
            char sz[32];
            fmt_bytes(U.icons[i].size, sz, sizeof(sz));
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_DIM, sz);
        }
        bx -= hint_w("B", "Back");
        hint(bx, by, "B", "Back");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_HOME_PICK) {
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, "Pick a game dump to put on the HOME menu.");
        for (int k = 0; k < HOST_ROWS && U.home_pick_top + k < U.home_pick_count; k++) {
            int i = U.home_pick_top + k;
            const NspInfo *n = &U.nsps[U.home_pick[i]];
            bool added = U.home_pick_added[i], partial = U.home_pick_partial[i];
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            card_row(row, i == U.home_pick_sel, added);
            if (added && i != U.home_pick_sel) gfx_round(row, 14, RGBA(0, 0, 0, 75));
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, added ? C_FAINT : partial ? C_DIM : C_TEXT,
                              n->name[0] ? n->name : n->file);
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, added ? C_FAINT : C_DIM,
                              partial ? "Some games in this dump are already on HOME" : n->path);
        }
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_LINK) {
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, "Pick the game it is, or add it as a new one.");
        for (int k = 0; k < HOST_ROWS && U.link_top + k < U.link_rows; k++) {
            int i = U.link_top + k;
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            card_row(row, i == U.link_sel, false);
            const char *title = "A game that isn't in the library", *sub = "Add it as a new game, as it is.";
            char st[120];
            if (i > 0) {
                const Game *x = &U.lib.games[U.link[i - 1]];
                bool same = U.link_program && x->title_id == U.link_program;
                snprintf(st, sizeof(st), "%s%s", same ? "Same game. " : "",
                         x->parked ? "Its own copy in the library gets deleted." : "Its files are missing.");
                title = x->name, sub = st;
            }
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, C_TEXT, title);
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_DIM, sub);
        }
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_DLC_PICK) {
        const NspInfo *n = &U.nsps[U.sel[TAB_CONVERT]];
        gfx_text_ellipsis(FONT_SMALL, r.x + pad, y, w - pad * 2, C_DIM, n->name[0] ? n->name : n->file);
        for (int k = 0; k < HOST_ROWS && U.place_top + k < U.place_n; k++) {
            int i = U.place_top + k;
            const DlcPlace *p = &U.places[i];
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            char st[120];
            uint64_t id = p->home ? p->home : U.lib.games[p->game].title_id;
            card_row(row, i == U.place_sel, false);
            snprintf(st, sizeof(st), "%s, %s%s", id >> 56 == 0x04 ? "Switch 2 version" : "Switch 1 version",
                     p->home ? "installed on HOME" : "in the library",
                     dlc_place_has(p, n->title_id) ? ". Has this DLC." : "");
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, C_TEXT, dlc_place_name(p));
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_DIM, st);
        }
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_HOME_ACTION) {
        char dlc[80];
        if (U.home_dlc_n) snprintf(dlc, sizeof(dlc), "%d new DLC dump%s on the SD card.", U.home_dlc_n,
                                   U.home_dlc_n == 1 ? "" : "s");
        else snprintf(dlc, sizeof(dlc), "No new DLC for it on the SD card.");
        bool to_nand = U.home.where == HOME_SD, code_only = home_code_only(&U.home), broken = home_broken(&U.home);
        char move_sub[200];
        if (broken)
            snprintf(move_sub, sizeof(move_sub), "Reinstalls it in system memory with its host's signature.");
        else if (code_only && to_nand)
            snprintf(move_sub, sizeof(move_sub), "Installs the whole game in system memory from its library copy.");
        else if (code_only)
            snprintf(move_sub, sizeof(move_sub), "Only the part on HOME moves; its game files stay in the library.");
        else
            snprintf(move_sub, sizeof(move_sub), "Its installed files are copied there, then removed from the other storage.");
        const char *labels[7] = {"Repair the HOME entry", "Hide the update notice", "Change the icon", "Add DLC",
                                 broken ? "Repair the install" : to_nand ? "Move to system memory" : "Move to the SD card",
                                 "Delete the leftover files", "Remove from HOME"};
        const char *subs[7] = {"For when HOME says its data is corrupted or needs an update.", "HOME stops asking to update it.",
                               "Download one or pick a picture.", dlc, move_sub,
                               "The dump files and library copy this install doesn't need.",
                               "Its save there is kept."};
        for (int i = 0; i < 7; i++) {
            Rect row = {r.x + pad, y + 32 + 58 * i, w - pad * 2, 52};
            card_row(row, i == U.home_action_sel, false);
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 32, C_TEXT, labels[i]);
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_DIM, subs[i]);
        }
        bx -= hint_w("B", "Cancel");
        hint(bx, by, "B", "Cancel");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_UPDATE) {
        char size[32], have[160];
        fmt_bytes(U.update.size, size, sizeof(size));
        snprintf(have, sizeof(have), "You have %s. The download is %s.", SEEDSWAP_VERSION, size);
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, have);
        Rect box = {r.x + pad, y + 36, w - pad * 2 - 16, update_notes_h()};
        int full = text_h(FONT_SMALL, box.w, U.update.notes), most = full > box.h ? full - box.h : 0;
        if (U.update_scroll > most) U.update_scroll = most;
        gfx_clip(box);
        gfx_text_wrap(FONT_SMALL, box.x, box.y - U.update_scroll, box.w, 0, C_TEXT, U.update.notes);
        gfx_unclip();
        scrollbar((Rect){box.x + box.w + 8, box.y, 8, box.h}, U.update_scroll, full, box.h);
        bx -= hint_w("B", "Not now");
        hint(bx, by, "B", "Not now");
        bx -= 28 + hint_w("A", "Update");
        hint(bx, by, "A", "Update");
        return;
    }
    if (U.dlg == DLG_HOSTS) {
        const Library *L = &U.lib;
        char fit[200] = "Library games run as the host you pick. Add to HOME doesn't need one.";
        if (U.host_best >= 0) snprintf(fit, sizeof(fit), "Best fit is for %s. Add to HOME doesn't need a host.", L->games[U.host_game].name);
        gfx_text_ellipsis(FONT_SMALL, r.x + pad, y, w - pad * 2, C_DIM, fit);
        for (int k = 0; k < HOST_ROWS && U.host_top + k < U.host_row_count; k++) {
            int i = U.host_top + k;
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            card_row(row, i == U.host_sel, false);
            char sub[200], hex[17];
            bool shown = !U.host_rows[i].app && U.host_rows[i].i == L->host && L->host_chosen;
            int problems = U.host_rows[i].problems, right = shown ? gfx_text_width(FONT_SMALL, "Shown") + 42 : 12;
            if (problems >= HOST_WONT_RUN || (problems >= 0 && problems == U.host_best)) {
                bool bad = problems >= HOST_WONT_RUN;
                const char *t = bad ? "Can't run it" : "Best fit";
                int tw = gfx_text_width(FONT_SMALL, t) + 22;
                right += tw;
                pill(row.x + row.w - right, row.y + 12, t, tint(bad ? C_WARN : C_GOOD, 40), bad ? C_WARN : C_GOOD);
            }
            if (U.host_rows[i].app) {
                const AppEntry *a = &U.apps[U.host_rows[i].i];
                hosts_hex(a->id, hex);
                gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - right - 24, C_TEXT, a->name[0] ? a->name : hex);
                snprintf(sub, sizeof(sub), "%s  \xe2\x80\xa2  %s", a->id >> 56 == 0x04 ? "Switch 2"
                         : a->edition ? "Switch 2 Edition" : "Switch 1", a->ours ? "Added with SeedSwap" : "Not set up yet");
                gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - 32, C_FAINT, sub);
                continue;
            }
            int hi = U.host_rows[i].i;
            const Host *h = &L->hs.list[hi];
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - right - 24, C_TEXT, h->name);
            host_line(hi, sub, sizeof(sub));
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + 28, row.w - right - 24, C_DIM, sub);
            if (shown) {
                int tw = gfx_text_width(FONT_SMALL, "Shown") + 22;
                pill(row.x + row.w - tw - 12, row.y + 12, "Shown", tint(C_ACCENT, 40), C_ACCENT);
            }
        }
        bx -= hint_w("B", "Close");
        hint(bx, by, "B", "Close");
        if (U.host_row_count && !U.host_rows[U.host_sel].app) {
            bx -= 28 + hint_w("X", "Remove");
            hint(bx, by, "X", "Remove");
        }
        bx -= 28 + hint_w("Y", "Signatures");
        hint(bx, by, "Y", "Signatures");
        bx -= 28 + hint_w("A", "Choose");
        hint(bx, by, "A", "Choose");
        return;
    }
    if (U.dlg == DLG_SIGNATURES) {
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, "Add to HOME uses the one you pick. Without a pick, it finds one itself.");
        for (int k = 0; k < HOST_ROWS && U.sig_top + k < U.sig_count + 2; k++) {
            int at = U.sig_top + k;
            Rect row = {r.x + pad, y + 32 + 58 * k, w - pad * 2, 52};
            if (!at || at == U.sig_s1 + 1) sig_header(row, at > 0);
            else sig_card(row, at - (at <= U.sig_s1 ? 1 : 2));
        }
        bx -= hint_w("B", "Back");
        hint(bx, by, "B", "Back");
        if (U.sig_count) {
            const char *pick = U.sigs[U.sig_sel].picked ? "Unpick" : "Pick";
            bx -= 28 + hint_w("X", "Remove");
            hint(bx, by, "X", "Remove");
            bx -= 28 + hint_w("A", pick);
            hint(bx, by, "A", pick);
        }
        return;
    }
    if (U.dlg == DLG_USERS) {
        gfx_text(FONT_SMALL, r.x + pad, y, C_DIM, "Games run on this user, each with its own save.");
        for (int i = 0; i < U.user_count; i++) {
            const UserRow *u = &U.users[i];
            Rect row = {r.x + pad, y + 32 + user_pitch() * i, w - pad * 2, user_pitch() - 6};
            bool off = u->exploit || u->kept_out;
            card_row(row, i == U.user_sel, off);
            gfx_text_ellipsis(FONT_BODY_BOLD, row.x + 16, row.y + 4, row.w - 200, off ? C_FAINT : C_TEXT, u->name);
            char sub[200];
            snprintf(sub, sizeof(sub), "%.8s\xe2\x80\xa6%s%s%s", u->hex, u->hex + 24,
                     u->exploit ? "  \xe2\x80\xa2  has the exploit save" : "",
                     u->no_save && !u->exploit ? "  \xe2\x80\xa2  no save yet" : "");
            gfx_text_ellipsis(FONT_SMALL, row.x + 16, row.y + row.h - 24, row.w - 32, C_DIM, sub);
            const char *tag = u->play ? "Play user" : u->exploit ? "Never" : u->kept_out ? "Kept out" : NULL;
            if (tag) {
                Color tc = u->play ? C_ACCENT : C_FAINT;
                int tw = gfx_text_width(FONT_SMALL, tag) + 22;
                pill(row.x + row.w - tw - 12, row.y + (row.h - 28) / 2, tag, tint(tc, 40), tc);

            }
        }
        const char *why = U.user_count ? users_change_blocker(&U.lib, &U.users[U.user_sel]) : NULL;
        int wy = y + 32 + user_pitch() * U.user_count + 6;
        if (why && !U.users[U.user_sel].play)
            gfx_text_wrap(FONT_SMALL, r.x + pad, wy, w - pad * 2, 3, C_WARN, why);
        else if (users_exploit_unknown())
            gfx_text_wrap(FONT_SMALL, r.x + pad, wy, w - pad * 2, 3, C_WARN,
                          "Don't pick the user whose Seedsow save has the exploit: SeedSwap writes to the play user's save.");
        else if (!U.lib.play_user_set)
            gfx_text_wrap(FONT_SMALL, r.x + pad, wy, w - pad * 2, 3, C_DIM, "Other users are never touched.");
        bx -= hint_w("B", "Close");
        hint(bx, by, "B", "Close");
        const UserRow *cur = U.user_count ? &U.users[U.user_sel] : NULL;
        if (cur && !cur->exploit && !cur->play) {
            const char *yl = cur->kept_out ? "Let in" : "Keep out";
            bx -= 28 + hint_w("Y", yl);
            hint(bx, by, "Y", yl);
        }
        if (cur && !why) {
            bx -= 28 + hint_w("A", "Choose");
            hint(bx, by, "A", "Choose");
        }
        return;
    }
    if (home_add) home_add_body(r.x + pad, y, w - pad * 2, true);
    else gfx_text_wrap(FONT_BODY, r.x + pad, y, w - pad * 2, body_h / gfx_line_height(FONT_BODY), C_DIM, U.dlg_body);
    if (U.dlg == DLG_CONFIRM) {
        const char *ok = U.act == ACT_SWITCH ? "Switch" : U.act == ACT_RESTORE ? "Restore" : U.act == ACT_DLC_ADD ? "Add"
                       : U.act == ACT_DLC_REMOVE ? "Remove" : U.act == ACT_COMPAT_REVERT ? "Remove"
                       : U.act == ACT_CONVERT ? (U.plan.programs[U.plan_prog].library >= 0 ? "Update" : "Convert")
                       : U.act == ACT_ADOPT ? "Add" : U.act == ACT_LINK ? "Yes"
                       : U.act == ACT_HOME_REMOVE ? "Remove" : U.act == ACT_HOME_DLC ? "Add"
                       : U.act == ACT_HOME_UPDATE_PROMPT ? "Hide"
                       : U.act == ACT_HOME_RESTORE_LIST ? "Undo"
                       : U.act == ACT_HOME_REPAIR ? "Repair"
                       : U.act == ACT_MTP_STOP ? "Stop"
                       : U.act == ACT_DELETE_DUMPS || U.act == ACT_DELETE_GAME || U.act == ACT_HOME_CLEAN ? "Delete"
                       : U.act == ACT_SET_USER ? "Choose"
                       : U.act == ACT_REMOVE_HOST || U.act == ACT_REMOVE_SIGNATURE ? "Remove"
                       : U.act == ACT_PICK_SIGNATURE ? "Pick"
                       : U.act == ACT_ADD_HOST ? "Set up" : U.act == ACT_MOVE ? "Move"
                       : U.act == ACT_MODS_APPLY ? (mods_on(&U.mod_sets[U.act_arg])
                                                        ? (row_kaihen(U.act_arg) ? "Copy" : "Build in") : "Take off")
                       : "Back up";
        const char *no = U.act == ACT_DELETE_DUMPS || U.act == ACT_HOME_CLEAN ? "Keep" : "Cancel";
        bx -= hint_w("B", no);
        hint(bx, by, "B", no);
        if (U.act == ACT_HOME_ADD) {
            if (U.home_ok[HOME_NAND]) {
                bx -= 28 + hint_w("A", "System memory");
                hint(bx, by, "A", "System memory");
            }
            if (U.home_ok[HOME_SD]) {
                bx -= 28 + hint_w("X", "SD card");
                hint(bx, by, "X", "SD card");
            }
        } else {
            bx -= 28 + hint_w("A", ok);
            hint(bx, by, "A", ok);
        }
        if (U.act == ACT_DLC_ADD && U.dlc_all_n > 1) {
            char all[32];
            snprintf(all, sizeof(all), "Add all %d", U.dlc_all_n);
            bx -= 28 + hint_w("X", all);
            hint(bx, by, "X", all);
        }
        if (U.act == ACT_DELETE_GAME && U.del_saves_offer) {
            bx -= 28 + hint_w("X", "Delete with saves");
            hint(bx, by, "X", "Delete with saves");
        }
    } else {
        bx -= hint_w("A", "OK");
        hint(bx, by, "A", "OK");
    }
}

static void redraw(void);
static const char *when_text(void);
static const char *when_text_for(bool hosted);
static bool progress_cb(float frac, const char *text);

#ifndef ADD_TO_HOME
#define ADD_TO_HOME 1
#endif

static void home_stub_drop(void) {
    char sidecar[112];
    if (U.home_stub[0] && snprintf(sidecar, sizeof(sidecar), "%s.codeinfo", U.home_stub) > 0) vfs_delete(VFS_SD, sidecar);
    if (U.home_stub[0]) vfs_delete(VFS_SD, U.home_stub);
    U.home_stub[0] = 0;
}

static bool home_progress(float frac, const char *text) {
    progress_cb(frac, text);
    return !plat_poll_stop();
}

static bool progress_cb(float frac, const char *text) {
    uint64_t now = plat_ms();
    U.prog = frac;
    snprintf(U.prog_text, sizeof(U.prog_text), "%s", text ? text : "");
    if (now - U.prog_last < 150 && frac < 1.f && U.prog_last) return true;
    U.prog_last = now;
    redraw();
    return true;
}

static void begin_progress(const char *title) {
    U.dlg = DLG_PROGRESS;
    U.dlg_color = C_ACCENT;
    U.prog = -1;
    U.prog_last = 0;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "%s", title);
    snprintf(U.prog_text, sizeof(U.prog_text), "Starting…");
    redraw();
}

static int game_by_title(uint64_t id) {
    for (int i = 0; i < U.lib.count; i++)
        if (!U.lib.games[i].builtin && U.lib.games[i].title_id == id) return i;
    if ((id >> 56) == 0x04) {
        uint64_t base = id & ~0xFFFull;
        for (int i = 0; i < U.lib.count; i++)
            if (!U.lib.games[i].builtin && U.lib.games[i].title_id && (U.lib.games[i].title_id & ~0xFFFull) == base)
                return i;
    }
    return -1;
}

static void home_icons_load(void) {
    home_icons_free();
    if (!U.home_count) return;
    U.home_icons = calloc((size_t)U.home_count, sizeof(Image));
    if (!U.home_icons) return;
    U.home_icons_cap = U.home_count;
    for (int i = 0; i < U.home_count; i++) {
        if (game_by_title(U.home_installs[i].app_id) >= 0) continue;
        void *blob = NULL;
        size_t len = 0;
        if (!home_kept_icon(U.home_installs[i].app_id, &blob, &len)) continue;
        Image full;
        if (img_decode_jpeg(blob, (int)len, &full)) {
            img_scale(&full, 72, 72, &U.home_icons[i]);
            img_free(&full);
        }
        free(blob);
    }
}

static bool game_has_files(const Game *g) { return g->parked || g->active || g->host >= 0; }

static bool home_code_only(const HomeInstall *h) {
    if (h->files_sd) return true;
    int gi = game_by_title(h->app_id);
    if (gi < 0) return false;
    const Game *g = &U.lib.games[gi];
    return g->romfs_size > 0 && h->bytes > 0 && h->bytes < g->romfs_size / 4;
}

static bool home_broken(const HomeInstall *h) {
    return h->where == HOME_NAND && !h->files_sd && (h->app_id >> 56) == 0x04 && !h->signer[0] && h->code_infos == 0;
}

static const char *home_nup_blocker(uint64_t app) {
    static char why[200];
    const Library *L = &U.lib;
    int gi = game_by_title(app);
    if (L->journal_pending) return "The last switch didn't finish. Check the Log tab first.";
    if (gi >= 0 && L->games[gi].host >= 0 && L->hs.list[L->games[gi].host].id != app) {
        snprintf(why, sizeof(why), "It's in %s now. Choose that host (-) and switch it to another game first.",
                 L->hs.list[L->games[gi].host].name);
        return why;
    }
    return NULL;
}

static const char *home_start_note(void) {
    return plat_signature_source() == SIGSRC_HEN ? "It starts only while kaiHEN is running."
        : "It starts only while kaiHEN is running. If it won't start after a kaiHEN start, open SeedSwap once.";
}

static void hide_notice(const HomeInstall *res, char *out, size_t n) {
    char e2[300];
    bool changed = false;
    out[0] = 0;
    if (res->entry_version != res->version) {
        snprintf(out, n, "\n\nThe firmware blocks version %u of it. Its files are newer (%s), so its HOME entry says "
                 "version %u.", res->version, res->display_version, res->entry_version);
        size_t used = strlen(out);
        out += used;
        n -= used;
    }
    if (!U.home_remove_prompt) return;
    if (home_hide_update(res->app_id, res->entry_version, &changed, e2, sizeof(e2))) {
        if (changed) snprintf(out, n, " Its update notice is hidden.");
    } else {
        app_log("ERROR HOME: the update notice of %016llx is not hidden: %s", (unsigned long long)res->app_id, e2);
        snprintf(out, n, "\n\nIts update notice is not hidden: %s", e2);
    }
}

static float g_step_from, g_step_to;
static bool step_progress(float frac, const char *text) {
    return home_progress(frac < 0 ? -1.0f : g_step_from + (g_step_to - g_step_from) * frac, text);
}

static bool home_plan(HomeWhere w, HomeTarget *t) {
    bool nup = U.home_nup[0] != 0;
    memset(t, 0, sizeof(*t));
    t->where = w;
    t->store_languages = U.hs_store_languages;
    if (U.home_direct[w]) {
        t->files = HOME_FILES_LIBRARY;
        return false;
    }
    if (w == HOME_NAND) {
        t->files = nup ? HOME_FILES_LIBRARY : HOME_FILES_DUMP;
        return false;
    }
    if (nup) {
        t->where = U.home_where_ok[HOME_SD] ? HOME_SD : HOME_NAND;
        t->stub_package = true;
        return true;
    }
    if (U.home_where_ok[HOME_SD]) return false;
    t->where = HOME_NAND;
    t->files = HOME_FILES_STUB;
    return true;
}

static const char *home_update_path(void) { return U.home_nup[0] || !U.home_update[0] ? NULL : U.home_update; }

static bool home_unhost(uint64_t app, char *err, size_t errn) {
    Library *L = &U.lib;
    int hi = hosts_find(&L->hs, app);
    if (hi < 0) return true;
    uint64_t shown = L->host_chosen ? lib_host(L)->id : 0;
    lib_set_host(L, hi);
    int bi = -1;
    for (int i = 0; i < L->count; i++)
        if (L->games[i].builtin) bi = i;
    if (bi >= 0 && !L->games[bi].active && !lib_switch(L, bi, progress_cb, err, errn)) return false;
    char e2[300];
    if (!lib_host_remove(L, app, e2, sizeof(e2))) app_log("ERROR %s", e2);
    int back = shown && shown != app ? hosts_find(&L->hs, shown) : -1;
    if (back >= 0) lib_set_host(L, back);
    return true;
}

static int ui_nup_read(void *user, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read((VfsFile *)user, (int64_t)off, buf, n, &got) != 0 || got != n;
}

static int plan_preferred_program(const ConvertPlan *plan, uint64_t app_id) {
    for (int i = 0; i < plan->count; i++)
        if (plan->programs[i].program_id == app_id) return i;
    if ((app_id >> 56) == 0x04) {
        uint64_t base = app_id & ~0xFFFull;
        for (int i = 0; i < plan->count; i++)
            if ((plan->programs[i].program_id & ~0xFFFull) == base) return i;
    }
    return 0;
}

static bool nup_has_missing_addon(const char *path, const Game *g) {
    if (!path || !path[0] || !nup_is_name(path) || !g) return false;
    VfsFile *f = vfs_open(VFS_SD, path, false);
    if (!f) return false;
    char e2[128];
    Nup *n = nup_open(ui_nup_read, f, (uint64_t)vfs_size(f), e2, sizeof(e2));
    bool missing = false;
    if (n) {
        int na = nup_addon_count(n);
        for (int i = 0; i < na && !missing; i++) {
            const NupTitle *a = nup_addon(n, i);
            if (a && !lib_dlc_built_in(g, a->title_id)) missing = true;
        }
        nup_close(n);
    }
    vfs_close(f);
    return missing;
}

static bool name_is_publisher(const char *name, const char *publisher) {
    size_t n = strlen(name);
    const char *tail = strstr(name, " (program ");
    if (tail && name[n - 1] == ')') n = (size_t)(tail - name);
    while (n && name[n - 1] == ' ') n--;
    return !n || (publisher[0] && strlen(publisher) == n && !strncasecmp(name, publisher, n));
}

static bool home_to_library(bool unhosted, bool *converted, char *warn, size_t warn_n) {
    Library *L = &U.lib;
    char err[400] = "";
    const char *src = U.home_nup[0] ? U.home_nup : U.home_base;
    int gi = game_by_title(U.home.app_id);
    *converted = false;
    if (warn && warn_n) warn[0] = 0;
    const char *tail = unhosted ? "Its files were moved back from its own host to the library. Nothing was put on HOME."
                                : "Nothing was put on HOME.";
    bool have = gi >= 0 && game_has_files(&L->games[gi]);
    bool planned = convert_plan(L, src, home_update_path(), U.keys_path, U.home_app_idx, &U.plan, err, sizeof(err));
    if (!planned) {
        if (have) return true;
        message(C_BAD, "Not added", "The game couldn't be added to the library: %s\n\n%s", err, tail);
        return false;
    }
    int pi = plan_preferred_program(&U.plan, U.home.app_id);
    if (have) {
        const ConvertProgram *cp = &U.plan.programs[pi];
        bool need = cp->relation == VER_NEWER ||
                    (cp->program_id && cp->program_id != L->games[gi].title_id) ||
                    nup_has_missing_addon(U.home_nup, &L->games[gi]) ||
                    (nsd_is_name(src) && nsd_has_missing_addon(src, &L->games[gi]));
        if (!need) return true;
    }
    ConvertProgram *cp = &U.plan.programs[pi];
    if (U.hs_id == (U.home.app_id & ~0xfffull)) {
        if (U.hs_name[0] && name_is_publisher(cp->name, U.hs_publisher))
            snprintf(cp->name, sizeof(cp->name), "%s", U.hs_name);
        snprintf(cp->publisher, sizeof(cp->publisher), "%s", U.hs_publisher);
    }
    ConvertResult cres;
    memset(&cres, 0, sizeof(cres));
    const char *why = convert_blocker(L, &U.plan, pi, false);
    bool ok = !why && convert_run(L, &U.plan, pi, false, U.keys_path, step_progress, &cres, err, sizeof(err));
    reload();
    if (!ok)
        message(C_BAD, "Not added", "The game couldn't be added to the library: %s\n\n%s", why ? why : err, tail);
    else if (warn && warn_n && cres.warnings[0])
        snprintf(warn, warn_n, "\n\n%s", cres.warnings);
    *converted = ok;
    return ok;
}

static void home_add_ownhost(const HomeTarget *t) {
    Library *L = &U.lib;
    char err[400] = "", title[200], name[128], conv_warn[640] = "";
    uint64_t app = U.home.app_id;
    bool nup = U.home_nup[0] != 0, converted = false, ok;
    snprintf(name, sizeof(name), "%s", U.home.name);
    snprintf(title, sizeof(title), "Adding %s to HOME", name);
    begin_progress(title);
    plat_keep_awake(true);
    const char *why = home_nup_blocker(app);
    if (why) {
        message(C_BAD, "Not added", "%s\n\nNothing was changed.", why);
        goto out;
    }
    bool unhosted = hosts_find(&L->hs, app) >= 0;
    if (!home_unhost(app, err, sizeof(err))) {
        reload();
        message(C_BAD, "Not added", "Its files couldn't be moved back to the library from its own host: %s\n\nNothing "
                "was put on HOME.", err);
        goto out;
    }
    reload();
    g_step_from = 0;
    g_step_to = 0.9f;
    if (!home_to_library(unhosted, &converted, conv_warn, sizeof(conv_warn))) goto out;
    HomeInstall res;
    g_step_from = converted ? 0.9f : 0;
    g_step_to = 0.97f;
    if (!home_install(U.home_base, home_update_path(), U.keys_path, U.home_app_idx, t, nup ? NULL : U.hs_icon,
                      nup ? 0 : U.hs_icon_n,
                      step_progress, &res, err, sizeof(err))) {
        message(C_BAD, "Not added", "It couldn't be put on HOME: %s%s%s", err,
                converted ? "\n\nThe game is in the library." : "",
                unhosted ? "\n\nIts files were moved back from its own host to the library." : "");
        goto out;
    }
    char hidden[400];
    hide_notice(&res, hidden, sizeof(hidden));
    progress_cb(0.98f, "Switching the game in");
    int hi = hosts_find(&L->hs, app);
    if (hi >= 0) {
        bool same = (hi == L->host && L->host_chosen);
        lib_set_host(L, hi);
        if (same) lib_load(L);
    } else if (!lib_host_add(L, app, name, err, sizeof(err))) {
        reload();
        message(C_WARN, "On HOME, not ready", "%s is on HOME, but couldn't be made a host: %s\n\nMake it a host (-) and "
                "switch the game in.", name, err);
        goto out;
    }
    int gi = game_by_title(app);
    if (gi < 0) snprintf(err, sizeof(err), "The game isn't in the library.");
    ok = gi >= 0 && (L->games[gi].active || lib_switch(L, gi, progress_cb, err, sizeof(err)));
    reload();
    if (ok) message(conv_warn[0] ? C_WARN : C_ACCENT, "Added to HOME",
                    "%s is on the HOME menu. Its files run off the SD card from the library%s. %s%s%s%s", name,
                    res.where == HOME_NAND ? ", and a small part of it is in system memory" : "",
                    home_start_note(), !nsd_is_name(U.home_base) && file_dlc(U.home_base, app) ? "\n\nIts DLC wasn't added. DLC in the same file as "
                    "its game only works when the whole game is on HOME." : "", hidden, conv_warn);
    else message(C_WARN, "On HOME, not ready", "%s is on HOME, but its files couldn't be switched in: %s\n\nChoose it in "
                 "Hosts (-) and switch the game in.", name, err);
out:
    plat_keep_awake(false);
    home_stub_drop();
    U.home_nup[0] = 0;
}

static void home_direct_probe(void) {
    char err[400];
    memset(U.home_direct, 0, sizeof(U.home_direct));
    U.home_direct_bytes = 0;
    if (!U.home_nup[0] || !convert_plan(&U.lib, U.home_nup, NULL, U.keys_path, 0, &U.plan, err, sizeof(err))) return;
    uint64_t app = U.plan.app_id & ~0xFFFull;
    if (!nup_home_can(&U.plan) || game_by_title(U.plan.app_id) >= 0 || hosts_find(&U.lib.hs, app) >= 0) return;
    U.plan.direct = true;
    if (convert_blocker(&U.lib, &U.plan, 0, false)) return;
    U.home_direct_bytes = (int64_t)nup_home_bytes(&U.plan);
    for (int w = HOME_SD; w <= HOME_NAND; w++)
        U.home_direct[w] = U.home_where_ok[w] &&
                           (U.home_where_free[w] < 0 || U.home_where_free[w] >= U.home_direct_bytes + HOME_SPARE);
}

static void home_add_direct(HomeWhere where) {
    char err[400] = "", title[200], name[128], hidden[400] = "";
    snprintf(name, sizeof(name), "%s", U.home.name);
    snprintf(title, sizeof(title), "Adding %s to HOME", name);
    begin_progress(title);
    plat_keep_awake(true);
    NupHomeStyle style = {
        .name = U.hs_name, .name_typed = U.hs_name_typed,
        .publisher = U.hs_publisher, .icon = U.hs_icon, .icon_size = U.hs_icon_n,
        .lookup_id = U.hs_id, .store_languages = U.hs_store_languages,
    };
    HomeInstall res;
    bool ok = convert_plan(&U.lib, U.home_nup, NULL, U.keys_path, 0, &U.plan, err, sizeof(err)) &&
              nup_home_install(&U.lib, &U.plan, where, U.keys_path, &style, home_progress, &res, err, sizeof(err));
    if (ok) hide_notice(&res, hidden, sizeof(hidden));
    reload();
    if (!ok) message(C_BAD, "Not added", "%s", err);
    else message(C_ACCENT, "Added to HOME",
                 "%s is on the HOME menu, all of it %s. %s\n\nIt has its own save there, separate from SeedSwap's.%s",
                 res.name, home_where_name(res.where), home_start_note(), hidden);
    plat_keep_awake(false);
    home_stub_drop();
    U.home_nup[0] = 0;
}

static void home_add_full(const HomeTarget *t0) {
    Library *L = &U.lib;
    HomeTarget t = *t0;
    char err[400] = "", title[200], name[128], exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80], conv_warn[640] = "";
    uint64_t app = U.home.app_id;
    bool nup = U.home_nup[0] != 0, converted = false;
    snprintf(name, sizeof(name), "%s", U.home.name);
    snprintf(title, sizeof(title), "Adding %s to HOME", name);
    begin_progress(title);
    plat_keep_awake(true);
    bool unhosted = hosts_find(&L->hs, app) >= 0;
    if (!home_unhost(app, err, sizeof(err))) {
        reload();
        message(C_BAD, "Not added", "Its files couldn't be moved back to the library from its own host: %s\n\nNothing "
                "was put on HOME.", err);
        goto out;
    }
    reload();
    g_step_from = 0;
    g_step_to = t.files == HOME_FILES_LIBRARY ? 0.4f : 0;
    if (t.files == HOME_FILES_LIBRARY && !home_to_library(unhosted, &converted, conv_warn, sizeof(conv_warn))) goto out;
    if (t.files == HOME_FILES_LIBRARY) {
        int gi = game_by_title(app);
        if (gi < 0 || !lib_game_files(L, gi, exefs, sizeof(exefs), romfs, sizeof(romfs))) {
            message(C_BAD, "Not added", "The game isn't in the library.%s",
                    unhosted ? "\n\nIts files were moved back from its own host to the library." : "");
            goto out;
        }
        t.exefs = exefs;
        t.romfs = romfs;
    }
    HomeInstall res;
    g_step_from = converted ? 0.4f : 0;
    g_step_to = 1;
    bool ok = home_install(U.home_base, home_update_path(), U.keys_path, U.home_app_idx, &t, nup ? NULL : U.hs_icon,
                           nup ? 0 : U.hs_icon_n, step_progress, &res, err, sizeof(err));
    char hidden[400] = "", addons[720] = "";
    if (ok) hide_notice(&res, hidden, sizeof(hidden));
    if (ok && file_dlc(U.home_base, app)) {
        const char *path = U.home_base;
        HomeDlcInfo in;
        int r = home_dlc_add(app, &path, 1, U.keys_path, false, progress_cb, &in, err, sizeof(err));
        if (r > 0) snprintf(addons, sizeof(addons), "\n\n%d DLC in the same file went with it.", r);
        else if (r < 0) snprintf(addons, sizeof(addons), "\n\nThe DLC in the same file wasn't added: %s", err);
        if (r >= 0 && in.left_out) {
            char needs[200];
            dlc_needs_text(&in, needs, sizeof(needs));
            snprintf(addons + strlen(addons), sizeof(addons) - strlen(addons), "\n\nLeft out: %s", needs);
        }
    }
    reload();
    if (!ok) message(C_BAD, "Not added", "%s%s%s", err, converted ? "\n\nThe game is in the library." : "",
                     unhosted ? "\n\nIts files were moved back from its own host to the library." : "");
    else message(conv_warn[0] ? C_WARN : C_ACCENT, "Added to HOME",
                 "%s is on the HOME menu, all of it %s. %s\n\nIt has its own save there, "
                 "separate from SeedSwap's.%s%s%s%s%s", res.name, home_where_name(res.where), home_start_note(), addons, hidden,
                 res.icon < 0 ? "\n\nIt has the dump's icon: the new one couldn't be put in." : "",
                 nup ? "\n\nIts copy in the library isn't needed for this (Library, Y deletes it)." : "", conv_warn);
out:
    plat_keep_awake(false);
    home_stub_drop();
    U.home_nup[0] = 0;
}

static void home_remove_nup(void) {
    char err[400] = "", name[128];
    uint64_t app = U.home.app_id;
    snprintf(name, sizeof(name), "%s", U.home.name);
    U.home_nup[0] = 0;
    begin_progress("Removing from HOME");
    progress_cb(-1, name);
    if (!home_unhost(app, err, sizeof(err))) {
        reload();
        message(C_BAD, "Not removed", "The game's files couldn't be moved back to the library: %s\n\nIt is still on "
                "HOME.", err);
        return;
    }
    if (!home_remove(app, err, sizeof(err))) {
        reload();
        message(C_BAD, "Not removed", "%s", err);
        return;
    }
    reload();
    message(C_ACCENT, "Removed from HOME", "%s is no longer on the HOME menu. Its save there is kept, and the game stays "
            "in the library.", name);
}

static void convert_queue_next(void);
static void conv_fail(const char *why);
static void home_add_dispatch(HomeWhere w);
static void signature_pick_set(void);

static void run_action(void) {
    char err[400] = {0};
    Library *L = &U.lib;
    switch (U.act) {
    case ACT_SWITCH: {
        Game *to = &L->games[U.act_arg];
        char name[128];
        snprintf(name, sizeof(name), "%s", to->name);
        begin_progress("Switching games");
        bool ok = lib_switch(L, U.act_arg, progress_cb, err, sizeof(err));
        char note[260];
        snprintf(note, sizeof(note), "%s%s", L->switch_note[0] ? "\n\n" : "", L->switch_note);
        bool backed_up = L->switch_backed_up;
        reload();
        if (ok)
            message(C_ACCENT, "Switched", "%s is ready. %s\n\nThe other game's save is kept for when you switch "
                    "back.%s", name, when_text(), note);
        else
            message(C_BAD, "Switch failed", "%s\n\n%s", err,
                    backed_up ? "Your save was backed up first (Saves tab)." : "Nothing was changed.");
        break;
    }
    case ACT_LINK: {
        char name[96];
        snprintf(name, sizeof(name), "%s", L->games[U.link_game].name);
        bool ok = lib_link_unknown(L, U.act_arg, U.link_game, err, sizeof(err));
        reload();
        if (ok) message(C_ACCENT, "Linked", "%s is the active game. You can switch games again.", name);
        else message(C_BAD, "Not linked", "%s", err);
        break;
    }
    case ACT_ADOPT: {
        bool ok = lib_adopt_unknown(L, U.act_arg, err, sizeof(err));
        reload();
        int a = lib_active(L);
        if (ok)
            message(C_ACCENT, "Added to the library", "%s is in the library now, as the active game. You can switch "
                    "games again.", a >= 0 ? L->games[a].name : "The game");
        else message(C_BAD, "Not added", "%s", err);
        break;
    }
    case ACT_BACKUP: {
        begin_progress("Backing up the save");
        bool ok = saves_backup_now(L, "by hand", progress_cb, err, sizeof(err));
        reload();
        if (ok) message(C_ACCENT, "Backed up", "Saved to SD:%s.", BACKUPS_DIR);
        else message(C_BAD, "Backup failed", "%s", err);
        break;
    }
    case ACT_RESTORE: {
        begin_progress("Restoring the save");
        bool ok = saves_restore(L, U.act_arg, progress_cb, err, sizeof(err));
        reload();
        if (ok) message(C_ACCENT, "Restored", "Backup restored. The save it replaced was backed up too.");
        else message(C_BAD, "Restore failed", "%s\n\nYour save is unchanged.", err);
        break;
    }
    case ACT_COMPAT: {
        char name[128];
        bool automatic = U.compat_auto_run;
        U.compat_auto_run = false;
        snprintf(name, sizeof(name), "%s", L->games[U.act_arg].name);
        begin_progress("Applying Nintendo's patches");
        bool ok = lib_compat(L, U.act_arg, true, progress_cb, err, sizeof(err));
        CompatInfo info = L->games[U.act_arg].compat;
        reload();
        if (!ok)
            message(C_BAD, "Patches not applied", "%s\n\n%s is unchanged.", err, name);
        else if (info.state == COMPAT_ST_APPLIED)
            message(C_ACCENT, "Patches applied", "Applied Nintendo's %d patch%s for %s (system %s).%s", info.changes,
                    info.changes == 1 ? "" : "es", name, info.version,
                    automatic ? " This is done once for every new game." : "");
        else if (!automatic)
            message(C_INFO, "Nothing to patch", "Nintendo has no patches for %s (system %s).", name, info.version);
        else
            U.dlg = DLG_NONE;
        break;
    }
    case ACT_COMPAT_REVERT: {
        char name[128];
        snprintf(name, sizeof(name), "%s", L->games[U.act_arg].name);
        bool ok = lib_compat_revert(L, U.act_arg, err, sizeof(err));
        reload();
        if (ok) message(C_ACCENT, "Patches removed", "%s is back to its unpatched files. Press X to patch it again.", name);
        else message(C_BAD, "Not removed", "%s", err);
        break;
    }
    case ACT_DLC_ADD: {
        char name[128];
        snprintf(name, sizeof(name), "%s", L->games[U.act_arg].name);
        begin_progress("Adding DLC");
        DlcResult res;
        const char **siblings = U.nsp_sibs;
        int nsib = 0;
        uint64_t game = 0;
        for (int i = 0; i < U.nsp_count; i++)
            if (!strcmp(U.nsps[i].path, U.act_path)) game = nsp_base_id(U.nsps[i].title_id);
        for (int i = 0; game && i < U.nsp_count; i++)
            if (U.nsps[i].kind == NSP_DLC && nsp_base_id(U.nsps[i].title_id) == game && strcmp(U.nsps[i].path, U.act_path))
                siblings[nsib++] = U.nsps[i].path;
        bool all = U.dlc_all;
        U.dlc_all = false;
        bool ok;
        if (all) {
            const char **paths = U.nsp_paths;
            int np = 0;
            paths[np++] = U.act_path;
            for (int i = 0; game && i < U.nsp_count; i++)
                if (U.nsps[i].kind == NSP_DLC && nsp_base_id(U.nsps[i].title_id) == game &&
                    strcmp(U.nsps[i].path, U.act_path) &&
                    !lib_has_file_dlc(&L->games[U.act_arg], U.nsps[i].path, U.nsps[i].title_id))
                    paths[np++] = U.nsps[i].path;
            ok = lib_dlc_add_many(L, U.act_arg, paths, np, U.keys_path, siblings, nsib, progress_cb, &res, err,
                                  sizeof(err));
        } else
            ok = lib_dlc_add(L, U.act_arg, U.act_path, U.keys_path, siblings, nsib, progress_cb, &res, err, sizeof(err));
        bool active = L->games[U.act_arg].active;
        int ntried = 0;
        U.del_n = 0;
        for (int i = 0; game && i < U.nsp_count; i++)
            if (U.nsps[i].kind == NSP_DLC && nsp_base_id(U.nsps[i].title_id) == game &&
                (all || !strcmp(U.nsps[i].path, U.act_path)) &&
                grow(&U.del_ids, &U.del_ids_cap, ntried + 1, sizeof(*U.del_ids)) && del_add(U.nsps[i].path))
                U.del_ids[ntried++] = U.nsps[i].title_id;
        U.del_n = 0;
        char gid[24];
        snprintf(gid, sizeof(gid), "%s", L->games[U.act_arg].id);
        reload();
        if (!ok) {
            message(C_BAD, "Not added", "%s\n\n%s wasn't changed.", err, name);
            break;
        }
        char body[1100];
        bool warn = res.warning[0] || res.skipped[0];
        if (warn)
            snprintf(body, sizeof(body), "Added %s to %s.%s%s%s%s", res.name, name, res.warning[0] ? "\n\n" : "",
                     res.warning, res.skipped[0] ? "\n\nLeft out: " : "", res.skipped);
        else
            snprintf(body, sizeof(body), "Added %s to %s. %s", res.name, name,
                     active ? when_text() : "It's there next time you switch to the game.");
        int gi = find_game(gid);
        U.del_bytes = 0;
        U.del_n = 0;
        U.del_dlc = true;
        for (int t = 0; gi >= 0 && t < ntried; t++) {
            int64_t sz = 0;
            bool d = false;
            if (lib_has_file_dlc(&L->games[gi], U.del_paths[t], U.del_ids[t]) && vfs_stat(VFS_SD, U.del_paths[t], &d, &sz) == 0 && !d) {
                if (t != U.del_n) memcpy(U.del_paths[U.del_n], U.del_paths[t], sizeof(*U.del_paths));
                U.del_n++;
                U.del_bytes += sz;
            }
        }
        if (!U.del_n) {
            message(warn ? C_WARN : C_ACCENT, warn ? "Added, but check it" : "DLC added", "%s", body);
            break;
        }
        char freed[32];
        fmt_bytes(U.del_bytes, freed, sizeof(freed));
        U.dlg = DLG_CONFIRM;
        U.act = ACT_DELETE_DUMPS;
        U.dlg_color = warn ? C_WARN : C_ACCENT;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "%s", warn ? "Added, but check it" : "DLC added");
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%s\n\nDelete the %s to free %s? Keep %s if you'll update the game here "
                 "later: its DLC is added back from %s.", body, U.del_n == 1 ? "dump" : "dumps", freed,
                 U.del_n == 1 ? "it" : "them", U.del_n == 1 ? "that file" : "these files");
        return;
    }
    case ACT_DELETE_GAME: {
        char name[128];
        snprintf(name, sizeof(name), "%s", L->games[U.act_arg].name);
        bool saves = U.del_saves;
        U.del_saves = false;
        int at = U.act_arg;
        begin_progress("Deleting");
        bool ok = lib_delete(L, at, saves, err, sizeof(err));
        reload();
        if (ok) U.sel[TAB_LIBRARY] = at < L->count ? at : L->count ? L->count - 1 : 0;
        if (!ok) message(C_BAD, "Not deleted", "%s", err);
        else if (err[0]) message(C_WARN, "Deleted", "%s is deleted. %s", name, err);
        else if (saves) message(C_ACCENT, "Deleted", "%s and its saves are deleted.", name);
        else message(C_ACCENT, "Deleted", "%s is deleted.", name);
        break;
    }
    case ACT_DLC_REMOVE: {
        char name[128];
        snprintf(name, sizeof(name), "%s", L->games[U.act_arg].name);
        bool ok = lib_dlc_remove(L, U.act_arg, err, sizeof(err));
        reload();
        if (ok) message(C_ACCENT, "DLC removed", "%s no longer has its DLC.", name);
        else message(C_BAD, "Not removed", "%s", err);
        break;
    }
    case ACT_HOME_ADD: {
        HomeTarget t;
        if (!U.home_ok[U.home_where]) {
            message(C_BAD, "Can't add to HOME", "%s", U.home_why[U.home_where]);
            home_stub_drop();
            U.home_nup[0] = 0;
        } else {
            (void)t;
            home_add_dispatch(U.home_where);
        }
        break;
    }
    case ACT_HOME_REMOVE: {
        home_stub_drop();
        if (U.home_nup[0] || hosts_find(&U.lib.hs, U.home.app_id) >= 0) {
            home_remove_nup();
            break;
        }
        begin_progress("Removing from HOME");
        progress_cb(-1, U.home.name);
        bool removed = home_remove(U.home.app_id, err, sizeof(err));
        reload();
        if (!removed) message(C_BAD, "Not removed", "%s", err);
        else message(C_ACCENT, "Removed from HOME", "%s is no longer on the HOME menu. Its save there is kept.", U.home.name);
        break;
    }
    case ACT_HOME_MOVE: {
        bool broken = home_broken(&U.home);
        HomeWhere to = broken ? HOME_NAND : U.home.where == HOME_NAND ? HOME_SD : HOME_NAND;
        HomeInstall res;
        bool full = broken || (home_code_only(&U.home) && to == HOME_NAND);
        int had_dlc = home_code_only(&U.home) ? 0 : U.home.dlc;
        begin_progress(to == HOME_NAND ? "Moving the game to system memory" : "Moving the game to the SD card");
        plat_keep_awake(true);
        progress_cb(-1, U.home.name);
        bool ok;
        if (full) {
            char exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80];
            int gi = game_by_title(U.home.app_id);
            int64_t rs = -1;
            if (gi < 0 || !lib_game_files(&U.lib, gi, exefs, sizeof(exefs), romfs, sizeof(romfs)) ||
                vfs_stat(VFS_SD, exefs, NULL, NULL) || vfs_stat(VFS_SD, romfs, NULL, &rs) || rs <= 0) {
                snprintf(err, sizeof(err), "Its game files aren't in SeedSwap's library copy. Add it to HOME again "
                         "from its dump.");
                ok = false;
            } else if (!home_unhost(U.home.app_id, err, sizeof(err))) {
                ok = false;
            } else {
                reload();
                gi = game_by_title(U.home.app_id);
                if (gi < 0 || !lib_game_files(&U.lib, gi, exefs, sizeof(exefs), romfs, sizeof(romfs))) {
                    snprintf(err, sizeof(err), "Its game files aren't in SeedSwap's library copy. Add it to HOME "
                             "again from its dump.");
                    ok = false;
                } else {
                    ok = home_move_full(U.home.app_id, to, exefs, romfs, U.keys_path, broken, home_progress, &res,
                                        err, sizeof(err));
                }
            }
        } else {
            ok = home_move(U.home.app_id, to, home_progress, &res, err, sizeof(err));
        }
        plat_keep_awake(false);
        reload();
        if (!ok) message(C_BAD, broken ? "Not repaired" : "Not moved", "%s", err);
        else if (broken) {
            int gi = game_by_title(U.home.app_id);
            message(C_ACCENT, "Repaired", "%s is in system memory now, with its host's signature.%s", res.name,
                    had_dlc > (gi >= 0 ? dlc_count(&U.lib.games[gi]) : 0) ? " Add its DLC again." : "");
        }
        else if (full) message(C_ACCENT, "Moved", "%s is in system memory now, with its save. Its library copy on "
                             "the SD card isn't needed for it any more.", res.name);
        else message(C_ACCENT, "Moved", "%s is %s now, with its save. %s", res.name, home_where_name(res.where),
                     home_start_note());
        break;
    }
    case ACT_HOME_CLEAN: {
        char name[128];
        snprintf(name, sizeof(name), "%s", U.home.name);
        bool had_lib = U.del_lib;
        int done = 0;
        for (int k = 0; k < U.del_n; k++)
            if (U.del_paths[k][0] && vfs_delete(VFS_SD, U.del_paths[k]) == 0) {
                app_log("HOME: deleted the leftover dump %s", U.del_paths[k]);
                done++;
            }
        bool lib_ok = true;
        char e2[300] = "";
        if (had_lib && U.del_lib_game >= 0) {
            lib_ok = lib_delete(L, U.del_lib_game, false, e2, sizeof(e2));
            if (!lib_ok) app_log("ERROR HOME: %016llx: its library copy not deleted: %s",
                                 (unsigned long long)U.home.app_id, e2);
        }
        U.del_lib = false;
        U.del_lib_game = -1;
        reload();
        if (had_lib && !lib_ok)
            message(C_WARN, "Dumps deleted", "Deleted %d dump file%s. Its library copy wasn't deleted: %s", done,
                    done == 1 ? "" : "s", e2);
        else if (had_lib && done)
            message(C_ACCENT, "Leftovers deleted", "Deleted %d dump file%s and the library copy. %s stays on HOME.",
                    done, done == 1 ? "" : "s", name);
        else if (had_lib)
            message(C_ACCENT, "Leftovers deleted", "Deleted the library copy. %s stays on HOME.", name);
        else
            message(C_ACCENT, "Leftovers deleted", "Deleted %d dump file%s. Its library copy is still needed, so it "
                    "stays. %s stays on HOME.", done, done == 1 ? "" : "s", name);
        break;
    }
    case ACT_HOME_DLC: {
        char name[128];
        snprintf(name, sizeof(name), "%s", U.home.name);
        const char **paths = U.nsp_paths, **sib = U.nsp_sibs;
        int nsib = 0;
        for (int i = 0; i < U.home_dlc_n; i++) paths[i] = U.nsps[U.home_dlc[i]].path;
        for (int i = 0; i < U.nsp_count; i++)
            if (U.nsps[i].kind == NSP_DLC && dlc_for_game(nsp_base_id(U.nsps[i].title_id), U.home.app_id))
                sib[nsib++] = U.nsps[i].path;
        begin_progress("Adding DLC");
        if (home_code_only(&U.home)) {
            int gi = game_by_title(U.home.app_id);
            DlcResult res;
            bool ok = gi >= 0 && lib_dlc_add_many(L, gi, paths, U.home_dlc_n, U.keys_path, sib, nsib, progress_cb, &res,
                                                   err, sizeof(err));
            if (gi < 0) snprintf(err, sizeof(err), "The game isn't in the library.");
            reload();
            if (!ok) message(C_BAD, "DLC not added", "%s\n\n%s wasn't changed.", err, name);
            else if (res.warning[0] || res.skipped[0])
                message(C_WARN, "Added, but check it", "Added %s to %s.%s%s%s%s", res.name, name,
                        res.warning[0] ? "\n\n" : "", res.warning, res.skipped[0] ? "\n\nLeft out: " : "", res.skipped);
            else message(C_ACCENT, "DLC added", "Added %s to %s. It's there next time you start the game.", res.name,
                         name);
        } else {
            HomeDlcInfo in;
            int r = home_dlc_add(U.home.app_id, paths, U.home_dlc_n, U.keys_path, false, progress_cb, &in, err,
                                 sizeof(err));
            reload();
            if (r < 0) message(C_BAD, "DLC not added", "%s\n\n%s wasn't changed.", err, name);
            else if (in.beside)
                message(C_ACCENT, "DLC added", "%d DLC added to %s on HOME. It's there next time you start the game.", r,
                        name);
            else message(C_ACCENT, "DLC added", "%d DLC installed with %s. It's there next time you start the game.", r,
                         name);
        }
        break;
    }
    case ACT_HOME_UPDATE_PROMPT: {
        begin_progress("Hiding the update notice");
        bool changed = false;
        bool blocked = false;
        bool ok = home_hide_update(U.home.app_id, U.home.entry_version, &changed, err, sizeof(err));
        uint32_t needs = ok ? home_launch_needs(&U.home, &blocked) : 0;
        reload();
        if (blocked)
            message(C_WARN, needs ? "Repair it instead" : "It needs a real update", "The console's firmware won't start "
                    "version %u of %s. Hiding the notice doesn't change that.\n\n%s", U.home.entry_version, U.home.name,
                    needs ? "Its files are newer than that number. Choose Repair the HOME entry."
                          : "Add it again together with a newer update.");
        else if (ok && !changed)
            message(C_WARN, "Nothing to hide", "The console's version list asks for no newer version of %s. If HOME still "
                    "wants an update, that comes from somewhere else.", U.home.name);
        else if (ok) message(C_ACCENT, "Update notice hidden", "No update notice for %s now.", U.home.name);
        else message(C_BAD, "Not hidden", "%s", err);
        break;
    }
    case ACT_HOME_RESTORE_LIST: {
        begin_progress("Showing update notices again");
        int undone = home_show_updates(err, sizeof(err));
        reload();
        if (undone >= 0) message(C_ACCENT, "Update notices back", "HOME offers updates again for the games "
                                 "SeedSwap hid them for (%d).", undone);
        else message(C_BAD, "Not changed", "%s", err);
        break;
    }
    case ACT_MTP_STOP:
        mtp_install_stop();
        reload();
        U.dlg = DLG_NONE;
        break;
    case ACT_HOME_REPAIR: {
        begin_progress("Repairing the HOME entry");
        uint32_t raised = 0;
        bool ok = home_repair_record(U.home.app_id, &raised, err, sizeof(err));
        reload();
        if (ok && raised)
            message(C_GOOD, "HOME entry repaired", "The firmware blocks version %u of %s. Its files are newer, so its HOME "
                    "entry says version %u now. Its files weren't touched.", U.home.version, U.home.name, raised);
        else if (ok) message(C_GOOD, "HOME entry repaired", "%s's HOME record was refreshed without touching its files.",
                        U.home.name);
        else message(C_BAD, "Not repaired", "%s", err);
        break;
    }
    case ACT_MODS_APPLY: if (row_kaihen(U.act_arg)) {
        const KaihenTitle kt = *row_kaihen(U.act_arg);
        static ModSet set;
        mods_set_free(&set);
        mods_set_copy(&set, &U.mod_sets[U.act_arg]);
        int on = mods_on(&set);
        begin_progress(on ? "Copying mods" : "Taking the mods out");
        ModResult res;
        plat_keep_awake(true);
        bool ok = on ? mods_kaihen_apply(kt.dir, kt.rec, kt.id, &set, home_progress, &res, err, sizeof(err))
                     : mods_kaihen_remove(kt.rec, kt.id, err, sizeof(err));
        plat_keep_awake(false);
        reload();
        if (!ok) message(C_BAD, on ? "Mods not copied" : "Mods not taken out", "%s\n\nNone of SeedSwap's copies are in "
                         "kaiHEN's folder now.", err);
        else if (!on) message(C_ACCENT, "Mods taken out", "%s runs without them from its next start.", kt.name);
        else {
            char size[32];
            fmt_bytes(res.bytes, size, sizeof(size));
            message(res.note[0] ? C_WARN : C_ACCENT, "Mods copied", "%d mod%s for %s: %d file%s (%s), %d code file%s, "
                    "%d patch%s. They load when the game starts.%s%s", on, on == 1 ? "" : "s", kt.name, res.added,
                    res.added == 1 ? "" : "s", size, res.modules, res.modules == 1 ? "" : "s", res.patches,
                    res.patches == 1 ? "" : "es", res.note[0] ? "\n\n" : "", res.note);
        }
        break;
    } else {
        int gi = U.act_arg;
        static ModSet set;
        mods_set_free(&set);
        mods_set_copy(&set, &U.mod_sets[gi]);
        char name[128], gid[24];
        snprintf(name, sizeof(name), "%s", L->games[gi].name);
        snprintf(gid, sizeof(gid), "%s", L->games[gi].id);
        int on = mods_on(&set);
        bool active = L->games[gi].active;
        begin_progress(on ? "Building in mods" : "Taking the mods off");
        ModResult res;
        plat_keep_awake(true);
        bool ok = lib_mods_apply(L, gi, &set, home_progress, &res, err, sizeof(err));
        plat_keep_awake(false);
        reload();
        if (!ok) {
            int now = find_game(gid);
            static ModSet after;
            mods_set_free(&after);
            bool none = now < 0 || lib_mods_scan(L, now, &after) < 0 || !after.applied;
            message(C_BAD, on ? "Mods not built in" : "Mods not taken off", "%s\n\n%s", err,
                    none ? "No mods are built in now." : "The game's files are as they were.");
            break;
        }
        if (!on) {
            message(C_ACCENT, "Mods taken off", "%s is back to its own files.", name);
            break;
        }
        char size[32], body[900];
        fmt_bytes(res.bytes, size, sizeof(size));
        snprintf(body, sizeof(body), "%d mod%s in %s.", on, on == 1 ? "" : "s", name);
        if (res.replaced || res.added)
            snprintf(body + strlen(body), sizeof(body) - strlen(body), " Game files: %d replaced, %d added (%s).",
                     res.replaced, res.added, size);
        if (res.modules)
            snprintf(body + strlen(body), sizeof(body) - strlen(body), " Code: %d module%s changed.", res.modules,
                     res.modules == 1 ? "" : "s");
        snprintf(body + strlen(body), sizeof(body) - strlen(body), "%s%s\n\n%s", res.note[0] ? "\n\n" : "", res.note,
                 active ? when_text() : "It's there next time you switch to the game.");
        message(res.note[0] ? C_WARN : C_ACCENT, "Mods built in", "%s", body);
        break;
    }
    case ACT_CONVERT: {
        const ConvertProgram *p = &U.plan.programs[U.plan_prog];
        char title[160];
        snprintf(title, sizeof(title), "Converting %s", p->name);
        begin_progress(title);
        ConvertResult res;
        plat_keep_awake(true);
        bool ok = convert_run(L, &U.plan, U.plan_prog, U.allow_older, U.keys_path, progress_cb, &res, err, sizeof(err));
        plat_keep_awake(false);
        reload();
        if (!ok) {
            if (U.conv_queue_active && U.conv_queue_i < U.conv_queue_n) {
                conv_fail(err);
                U.act = ACT_NONE;
                convert_queue_next();
                return;
            }
            {
                char failures[sizeof(U.conv_failures)], successes[sizeof(U.conv_successes)];
                bool had_failures = conv_queue_finish(failures, sizeof(failures), successes, sizeof(successes));
                if (successes[0]) {
                    if (had_failures)
                        message(C_WARN, "Some games converted", "Converted:\n%s\n\nNot converted: %s\n\nSome games not converted:\n%s",
                                successes, err, failures);
                    else
                        message(C_WARN, "Some games converted", "Converted:\n%s\n\nNot converted: %s\n\n%s", successes, err,
                                p->library >= 0 ? "The game in the library wasn't changed." : "Nothing was added to the library.");
                } else if (had_failures)
                    message(C_BAD, "Not converted", "%s\n\n%s\n\nSome games not converted:\n%s", err,
                            p->library >= 0 ? "The game in the library wasn't changed." : "Nothing was added to the library.", failures);
                else
                    message(C_BAD, "Not converted", "%s\n\n%s", err,
                            p->library >= 0 ? "The game in the library wasn't changed." : "Nothing was added to the library.");
            }
            break;
        }
        if (U.plan.update_path[0] && strcmp(U.plan.update_path, U.plan.base_path)) conv_used_update_add(U.plan.update_path);
        if (U.conv_queue_active) {
            char line[200];
            snprintf(line, sizeof(line), "%s %s%s\n", res.name, res.version,
                     U.plan.has_update && p->with_update ? " (with update)" : "");
            list_append(U.conv_successes, sizeof(U.conv_successes), line);
            U.conv_success_n++;
        }
        if (U.conv_queue_active && U.conv_queue_i < U.conv_queue_n) {
            U.act = ACT_NONE;
            convert_queue_next();
            return;
        }
        int n_successes = U.conv_success_n;
        int queue_n = U.conv_queue_n;
        bool queue_active = U.conv_queue_active;
        char queue_failures[sizeof(U.conv_failures)], queue_successes[sizeof(U.conv_successes)];
        bool had_queue_failures = conv_queue_finish(queue_failures, sizeof(queue_failures), queue_successes, sizeof(queue_successes));
        bool truncated = U.app_pick_total > U.app_pick_n && U.app_pick_n > 1 && !strcmp(U.app_base, U.plan.base_path);
        bool incomplete = U.app_pick_total > 1 && !strcmp(U.app_base, U.plan.base_path) && queue_active &&
                          (queue_n < U.app_pick_total || had_queue_failures || n_successes < U.app_pick_total);
        char head[600], extra[sizeof(U.conv_failures) + sizeof(U.conv_successes) + 1024] = "", place[64] = "";
        if (n_successes > 1) {
            snprintf(head, sizeof(head), "%d games are in the library.", n_successes);
            snprintf(extra, sizeof(extra), "%s", queue_successes);
            if (had_queue_failures)
                snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra), "\n\nSome games not converted:\n%s", queue_failures);
            snprintf(U.dlg_title, sizeof(U.dlg_title), "Converted %d games", n_successes);
        } else {
            char size[32];
            fmt_bytes((int64_t)res.romfs_size, size, sizeof(size));
            int gi = find_game(res.id);
            bool active = gi >= 0 && U.lib.games[gi].active;
            snprintf(extra, sizeof(extra), "%s%s%sNintendo's patches: %s.%s%s%s%s", res.fixes[0] ? "Fixes: " : "", res.fixes,
                     res.fixes[0] ? ".\n" : "", res.compat, res.dlc[0] ? "\nDLC: " : "", res.dlc,
                     res.warnings[0] ? "\n\n" : "", res.warnings);
            if (had_queue_failures)
                snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra), "\n\nSome games not converted:\n%s", queue_failures);
            if (res.replaced) snprintf(place, sizeof(place), ", replacing %s (save kept)", res.replaced_version);
            snprintf(head, sizeof(head), "%s %s is in the library%s (%s, took %d:%02d). %s", res.name, res.version, place,
                     size, res.seconds / 60, res.seconds % 60, active ? when_text() : "Switch to it in the Library.");
            snprintf(U.dlg_title, sizeof(U.dlg_title), "%s %s", res.replaced ? "Updated:" : "Converted:", res.name);
        }
        if (truncated)
            snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra),
                     "\n\nOnly the first %d of the %d games in this dump can be added.",
                     U.app_pick_n, U.app_pick_total);
        else if (incomplete)
            snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra),
                     "\n\nThis dump holds %d games and %d %s converted, so it stays on the SD card.", U.app_pick_total,
                     n_successes, n_successes == 1 ? "was" : "were");
        U.del_bytes = 0;
        U.del_dlc = false;
        U.del_n = 0;
        int at = nsd_is_name(U.plan.base_path) ? find_game(res.id) : -1;
        bool keep = at >= 0 && nsd_has_missing_addon(U.plan.base_path, &U.lib.games[at]);
        if (keep) snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra), "\n\nThe .nsd stays on the SD card.");
        for (int k = -1; k < U.conv_used_updates_n; k++) {
            const char *path = k >= 0 ? U.conv_used_updates[k] : keep ? "" : U.plan.base_path;
            int64_t sz = 0;
            bool d = false;
            if (path[0] && vfs_stat(VFS_SD, path, &d, &sz) == 0 && del_add(path)) U.del_bytes += sz;
        }
        int ndel = U.del_n;
        char freed[32];
        fmt_bytes(U.del_bytes, freed, sizeof(freed));
        if (!ndel || had_queue_failures || incomplete) {
            char done[sizeof(U.dlg_title)];
            snprintf(done, sizeof(done), "%s", U.dlg_title);
            message(had_queue_failures || incomplete ? C_WARN : C_ACCENT, done, "%s\n\n%s", head, extra);
            break;
        }
        U.dlg = DLG_CONFIRM;
        U.act = ACT_DELETE_DUMPS;
        U.dlg_color = C_ACCENT;
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%s\n\n%s\n\nDelete the dump%s to free %s?", head, extra,
                 ndel == 1 ? "" : "s", freed);
        return;
    }
    case ACT_DELETE_DUMPS: {
        int done = 0;
        for (int k = 0; k < U.del_n; k++)
            if (U.del_paths[k][0] && vfs_delete(VFS_SD, U.del_paths[k]) == 0) {
                app_log("deleted the dump %s after %s", U.del_paths[k], U.del_dlc ? "adding it" : "converting it");
                done++;
            }
        reload();
        if (U.sel[TAB_CONVERT] >= U.nsp_count) U.sel[TAB_CONVERT] = U.nsp_count ? U.nsp_count - 1 : 0;
        message(C_ACCENT, "Dumps deleted", "Deleted %d file%s. %s", done, done == 1 ? "" : "s",
                U.del_dlc ? "The DLC stays in the game." : "The game stays in the library.");
        break;
    }
    case ACT_ADD_HOST: {
        AppEntry app = U.apps[U.act_arg];
        char name[64];
        snprintf(name, sizeof(name), "%s", app.name[0] ? app.name : "The game");
        bool ok = lib_host_add(L, app.id, app.name, err, sizeof(err));
        reload();
        if (ok) {
            int hi = hosts_find(&L->hs, app.id);
            if (hi >= 0 && !L->hs.list[hi].npdm)
                message(C_WARN, "Host added", "%s is a host now, but its permissions couldn't be read from the "
                        "console. If it's on a game card, put the card in. If it's archived, download it again. Then "
                        "close SeedSwap and open it again.", name);
            else
                message(C_ACCENT, "Host added", "%s is a host now. If the play user has no save in it yet, start it once "
                        "first.", name);
        } else {
            message(C_BAD, "Not set up", "%s", err);
        }
        break;
    }
    case ACT_REMOVE_HOST: {
        char name[64];
        snprintf(name, sizeof(name), "%s", L->hs.list[U.act_arg].name);
        bool ok = lib_host_forget(L, U.act_arg, err, sizeof(err));
        reload();
        if (ok) message(C_ACCENT, "Host removed", "%s is no longer a host.", name);
        else message(C_BAD, "Not removed", "%s", err);
        break;
    }
    case ACT_PICK_SIGNATURE:
        signature_pick_set();
        break;
    case ACT_REMOVE_SIGNATURE: {
        const Signature *s = &U.sigs[U.act_arg];
        if (hosts_signature_remove(s, err, sizeof(err)))
            message(C_ACCENT, "Signature removed", "SeedSwap deleted the signature of %s.", s->name);
        else message(C_BAD, "Not removed", "%s", err);
        break;
    }
    case ACT_MOVE: {
        char name[128], host[64];
        snprintf(name, sizeof(name), "%s", L->games[U.act_arg].name);
        snprintf(host, sizeof(host), "%s", lib_host(L)->name);
        begin_progress("Moving the game");
        bool ok = lib_move(L, U.act_arg, progress_cb, err, sizeof(err));
        char note[260];
        snprintf(note, sizeof(note), "%s%s", L->switch_note[0] ? "\n\n" : "", L->switch_note);
        reload();
        if (ok) message(C_ACCENT, "Moved", "%s is in %s now, with its save. %s%s", name, host, when_text(), note);
        else message(C_BAD, "Move failed", "%s", err);
        break;
    }
    case ACT_SET_USER: {
        UserRow row = U.users[U.act_arg];
        bool ok = users_set_play(L, &row, err, sizeof(err));
        reload();
        if (ok)
            message(C_ACCENT, "Play user set", "Games now run on %s.%s", row.name,
                    U.lib.play_user_has_save ? "" : "\n\nStart the host game on this user once before switching games. "
                                                     "Don't have it? Pick another host in Library (-).");
        else message(C_BAD, "Not changed", "%s", err);
        break;
    }
    default: U.dlg = DLG_NONE;
    }
    U.act = ACT_NONE;
}

static void open_users_at(const char *keep) {
    U.user_count = users_rows(&U.lib, U.users, USERS_MAX);
    if (!U.user_count) {
        message(C_WARN, "No users to pick from", "Start %s once on the user you want to play on, then come back here.",
                lib_host(&U.lib)->name);
        return;
    }
    U.user_sel = -1;
    for (int i = 0; i < U.user_count && U.user_sel < 0; i++)
        if (keep[0] ? !strcmp(U.users[i].hex, keep) : U.users[i].play) U.user_sel = i;
    for (int i = 0; i < U.user_count && U.user_sel < 0; i++)
        if (!users_change_blocker(&U.lib, &U.users[i])) U.user_sel = i;
    if (U.user_sel < 0) U.user_sel = 0;
    U.dlg = DLG_USERS;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Play user");
}

static void open_users(void) { open_users_at(""); }

static void users_choose(void) {
    const UserRow *u = &U.users[U.user_sel];
    if (users_change_blocker(&U.lib, u)) return;
    U.act = ACT_SET_USER;
    U.act_arg = U.user_sel;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Play on %s?", u->name);
    snprintf(U.dlg_body, sizeof(U.dlg_body), "Games will run on %s, each with its own save. Its save is backed up "
             "before every switch.", u->name);
}

static void users_keep_out(void) {
    char err[400], keep[33];
    UserRow row = U.users[U.user_sel];
    snprintf(keep, sizeof(keep), "%s", row.hex);
    if (!users_toggle_kept_out(&U.lib, &row, err, sizeof(err))) {
        message(C_WARN, "Not changed", "%s", err);
        return;
    }
    reload();
    open_users_at(keep);
}

static void draw_header(void) {
    Library *L = &U.lib;
    int ty = (HEAD_Y - gfx_line_height(FONT_HEAD)) / 2 + 2, cy = HEAD_Y / 2 + 1;
    gfx_circle(66, cy, 14, C_ACCENT);
    gfx_circle(61, cy - 5, 5, RGBA(255, 255, 255, 90));
    int x = 92 + gfx_text(FONT_HEAD, 92, ty, C_TEXT, "SeedSwap");
    gfx_text(FONT_SMALL, x + 12, ty + font_faces[FONT_HEAD].ascent - font_faces[FONT_SMALL].ascent, C_FAINT,
             "v" SEEDSWAP_VERSION);
    const char *who = L->play_user_set ? L->play_user_name : "No play user";
    int nw = gfx_text_width(FONT_BODY, who), nx = EDGE_X + EDGE_W - 14 - nw;
    gfx_text(FONT_BODY, nx, (HEAD_Y - gfx_line_height(FONT_BODY)) / 2 + 2, L->play_user_set ? C_TEXT : C_WARN, who);
    static const Color tones[] = {HEX(0x3d6f7a), HEX(0x4d5b8a), HEX(0x7a4e6b), HEX(0x80643a), HEX(0x3f6b55), HEX(0x6a4f8c)};
    Rect av = {nx - 54, (HEAD_Y - 42) / 2 + 2, 42, 42};
    gfx_round(av, 21, !L->play_user_set || !L->play_user_has_save ? C_FAINT
                      : tones[hash_str(L->play_user_hex) % (sizeof(tones) / sizeof(*tones))]);
    char ini[4];
    initials(L->play_user_set ? who : "?", ini);
    text_center(FONT_BODY_BOLD, av, C_TEXT, ini);
    gfx_fill((Rect){EDGE_X, HEAD_Y, EDGE_W, 1}, C_RULE);
}

static void draw_sidebar(const char *status, Color sc) {
    const Library *L = &U.lib;
    int y = LIST_Y + 8;
    for (int i = 0; i < TAB_COUNT; i++, y += 64) {
        bool on = i == U.tab;
        if (on) {
            gfx_round((Rect){SIDE_X, y + 4, SIDE_W, 48}, 24, tint(C_ACCENT, 26));
            gfx_circle(SIDE_X + 20, y + 28, 4, C_ACCENT);
        }
        gfx_text(FONT_BODY, SIDE_X + 36, y + (56 - gfx_line_height(FONT_BODY)) / 2, on ? C_ACCENT : C_TEXT, TAB_NAMES[i]);
    }
    y += 6;
    gfx_fill((Rect){SIDE_X, y, SIDE_W, 1}, C_LINE);
    y += 18;
    gfx_text(FONT_SMALL, SIDE_X + 20, y, C_DIM, "Host");
    y += gfx_line_height(FONT_SMALL);
    y += gfx_text_wrap(FONT_BODY, SIDE_X + 20, y, SIDE_W - 22, 2, L->host_chosen ? C_TEXT : C_WARN,

                       L->host_chosen ? lib_host(L)->name : "None yet");
    if (status) {
        int w = SIDE_W - 8, h = notice_height(w, NULL, status), top = y + 18;
        if (top + h > LIST_Y + LIST_H - 8) h = LIST_Y + LIST_H - 8 - top;
        notice((Rect){SIDE_X + 8, top, w, h}, sc, NULL, status);
    }
}

static const char *clock_text(void) {
    static char hm[8];
    static uint64_t last;
    static bool asked;
    uint64_t now = plat_ms();
    if (!asked || now - last >= 1000) {
        char t[40];
        asked = true;
        last = now;
        if (plat_now(t, sizeof(t), false) && strlen(t) >= 16) snprintf(hm, sizeof(hm), "%.5s", t + 11);
        else hm[0] = 0;
    }
    return hm;
}

static void sd_icon(int x, int y) {
    gfx_round((Rect){x, y, 18, 22}, 3, C_TEXT);
    for (int k = 0; k < 6; k++) gfx_fill((Rect){x + 12 + k, y + k, 6 - k, 1}, C_BG);
    for (int k = 0; k < 3; k++) gfx_fill((Rect){x + 3 + k * 3, y + 3, 2, 5}, C_BG);
}

typedef struct { const char *btn, *label; } Hint;

static void draw_footer(const Hint *h, int n) {
    gfx_fill((Rect){EDGE_X, FOOT_Y, EDGE_W, 1}, C_RULE);
    int cy = FOOT_Y + (SCREEN_H - FOOT_Y) / 2, ty = cy - gfx_line_height(FONT_BODY) / 2;
    char free_s[32], line[48];
    fmt_bytes(U.lib.sd_free, free_s, sizeof(free_s));
    snprintf(line, sizeof(line), "%s free", free_s);
    sd_icon(58, cy - 11);
    int x = 86 + gfx_text(FONT_BODY, 86, ty, C_TEXT, line);
    int hints = 0;
    for (int i = 0; i < n; i++) hints += hint_w(h[i].btn, h[i].label) + (i ? 32 : 0);
    const char *clock = clock_text();
    if (clock[0] && x + 30 + gfx_text_width(FONT_BODY, clock) + 32 <= EDGE_X + EDGE_W - 14 - hints)
        gfx_text(FONT_BODY, x + 30, ty, C_TEXT, clock);
    x = EDGE_X + EDGE_W - 14;
    for (int i = n - 1; i >= 0; i--) {
        x -= hint_w(h[i].btn, h[i].label);
        hint(x, cy - 15, h[i].btn, h[i].label);
        x -= 32;
    }
}


static void loader_status(const char **text, Color *c) {
    const Library *L = &U.lib;
    *text = NULL;
    *c = C_DIM;
    if (L->journal_pending) { *text = "The last switch didn't finish. See the Log tab."; *c = C_BAD; }
    else if (!L->hs.klfs_on && L->old_loader_gone) { *text = "Old loader removed. Restart the console."; *c = C_WARN; }
    else if (!L->hs.klfs_on && L->old_loader) { *text = "Delete SD:/kaihen/s2_ml.lua and restart."; *c = C_WARN; }
    else if (!L->hs.klfs_on) { *text = "kaiHEN's LayeredFS isn't on."; *c = C_WARN; }
}

static const char *when_text(void) { return when_text_for(true); }

static const char *when_text_for(bool hosted) {
    static char buf[200];
    const Library *L = &U.lib;
    if (!L->play_user_set)
        snprintf(buf, sizeof(buf), "Choose who plays first: Saves tab, Y.");
    else if (hosted && lib_host_unguarded(L))
        snprintf(buf, sizeof(buf), "Start %s on %s to play. Never on the launcher's user: the game would use its "
                 "save.", lib_host(L)->name, L->play_user_name);
    else
        snprintf(buf, sizeof(buf), "Start %s on %s to play.", lib_host(L)->name, L->play_user_name);
    return buf;
}

static void draw_library(void) {
    Library *L = &U.lib;
    const int rowh = 88, per = LIST_H / rowh;
    ensure_visible(TAB_LIBRARY, L->count, per);
    Rect area = {LEFT_X, LIST_Y, LEFT_W, per * rowh};
    list_rows(area, rowh, U.scroll[TAB_LIBRARY], L->count, per, U.sel[TAB_LIBRARY]);
    for (int k = 0; k < per && U.scroll[TAB_LIBRARY] + k < L->count; k++) {
        int i = U.scroll[TAB_LIBRARY] + k;
        const Game *g = &L->games[i];
        Rect r = {area.x, area.y + k * rowh, area.w, rowh};
        game_icon(g, (Rect){r.x + 14, r.y + 12, 64, 64}, false);
        int bx = r.x + r.w - 16;
        const char *tag = g->active ? "Active" : !g->builtin && g->host >= 0 ? "Other host"
                        : !g->builtin && !g->parked ? "No files" : NULL;
        if (tag) {
            bx -= gfx_text_width(FONT_SMALL, tag) + 22;
            pill(bx, r.y + 14, tag, g->active ? C_ACCENT : g->host >= 0 ? C_PANEL2 : tint(C_BAD, 50),
                 g->active ? C_ACCENT_DK : g->host >= 0 ? C_DIM : C_BAD);
            bx -= 8;
        }
        gfx_text_ellipsis(FONT_BODY, r.x + 94, r.y + 14, bx - (r.x + 94) - 8, C_TEXT, g->name);
        char sub[200];
        const char *st;
        Color sc;
        status_style(g, &st, &sc);
        snprintf(sub, sizeof(sub), "%s%s%s", g->publisher[0] ? g->publisher : (g->builtin ? "" : "Unknown publisher"),
                 g->version[0] ? "  \xe2\x80\xa2  " : "", g->version);
        gfx_circle(r.x + 99, r.y + 60, 5, sc);
        gfx_text_ellipsis(FONT_SMALL, r.x + 112, r.y + 48, r.w - 128, C_DIM, sub[0] ? sub : st);
    }
    scrollbar(area, U.scroll[TAB_LIBRARY], L->count, per);

    Rect d = {RIGHT_X, LIST_Y, RIGHT_W, LIST_H - 8};
    panel(d);
    if (!L->count) {
        if (!L->host_chosen) {
            gfx_text(FONT_BODY_BOLD, d.x + 28, d.y + 28, C_TEXT, "No host yet");
            gfx_text_wrap(FONT_SMALL, d.x + 28, d.y + 64, d.w - 56, 6, C_DIM,
                          "Your games run as an installed game, the host. Press - to pick one.");
        }
        return;
    }
    const Game *g = &L->games[U.sel[TAB_LIBRARY]];
    game_icon(g, (Rect){d.x + 20, d.y + 20, 128, 128}, true);
    int tx = d.x + 168, tw = d.w - 188;
    int y = d.y + 20;
    y += gfx_text_wrap(FONT_TITLE, tx, y, tw, 2, C_TEXT, g->name);
    gfx_text_ellipsis(FONT_BODY, tx, y + 2, tw, C_DIM, g->publisher[0] ? g->publisher : "Publisher unknown");
    y += gfx_line_height(FONT_BODY) + 12;
    const char *st;
    Color sc;
    status_style(g, &st, &sc);
    int px = tx;
    px += pill(px, y, st, tint(sc, 45), sc) + 8;
    const Host *gh = lib_game_host(L, g);
    if (g->active) pill(px, y, "Active", C_ACCENT, C_ACCENT_DK);
    else if (gh && !g->builtin) {
        char in[80];
        snprintf(in, sizeof(in), "In %s", gh->name);
        pill(px, y, in, C_PANEL2, C_DIM);
    } else if (g->parked) pill(px, y, "On SD card", C_PANEL2, C_DIM);

    char v[160], a[32], b[32];
    int fy = y + 28 + 18 > d.y + 166 ? y + 28 + 18 : d.y + 166, fx = d.x + 20, fw = d.w - 40;
    if (g->builtin) snprintf(v, sizeof(v), "Installed on the console");
    else if (g->romfs_size >= 0) {
        fmt_bytes(g->romfs_size + (g->exefs_size > 0 ? g->exefs_size : 0), a, sizeof(a));
        snprintf(v, sizeof(v), "%s", a);
    } else snprintf(v, sizeof(v), "Files not on the SD card");
    info_row(fx, fy, fw, "Game files", v, g->builtin || gh || g->parked ? C_TEXT : C_BAD);
    fy += INFO_H;
    if (g->active || (gh && !g->builtin)) snprintf(v, sizeof(v), "In use by %s", L->play_user_name);
    else if (g->slot) {
        fmt_bytes(g->slot_stats.bytes, b, sizeof(b));
        snprintf(v, sizeof(v), "Kept (%s)", b);
    } else snprintf(v, sizeof(v), "None yet");
    info_row(fx, fy, fw, "Save", v, g->slot || g->active || gh ? C_TEXT : C_DIM);
    fy += INFO_H;
    if (g->title_id) {
        char num[40] = "";
        if (g->version_code > 0 && version_code_from_text(g->version) != g->version_code)
            snprintf(num, sizeof(num), " (%lld)", (long long)g->version_code);
        snprintf(v, sizeof(v), "%016llX%s%s%s", (unsigned long long)g->title_id, g->version[0] ? "  \xe2\x80\xa2  " : "",
                 g->version, g->version[0] ? num : "");
        info_row(fx, fy, fw, "Title ID", v, C_TEXT);
        fy += INFO_H;
    }
    if (g->added[0]) {
        if (g->prev_version[0])
            snprintf(v, sizeof(v), "%s, was %s%s%s", g->added, g->prev_version, g->source[0] ? ", from " : "", g->source);
        else snprintf(v, sizeof(v), "%s%s%s", g->added, g->source[0] ? " from " : "", g->source);
        info_row(fx, fy, fw, g->prev_version[0] ? "Updated" : "Added", v, C_TEXT);
        fy += INFO_H;
    }
    if (!g->builtin && !g->unknown && (gh || g->parked)) {
        Color cc = C_DIM;
        compat_text(g, v, sizeof(v), &cc);
        info_row(fx, fy, fw, "Patches", v, cc);
        fy += INFO_H;
    }
    if (g->dlc && g->dlc[0]) {
        if (dlc_count(g) > 3) snprintf(v, sizeof(v), "%d add-ons built in", dlc_count(g));
        else snprintf(v, sizeof(v), "%s built in", g->dlc_names[0] ? g->dlc_names : g->dlc);
        info_row(fx, fy, fw, "DLC", v, C_GOOD);
        fy += INFO_H;
    }
    if (g->has_compat_words) {
        info_row(fx, fy, fw, "Settings", "Nintendo's for this game", C_TEXT);
        fy += INFO_H;
    }
    Rect act = {d.x + 20, d.y + d.h - 80, d.w - 40, 60};
    const char *why = lib_switch_blocker(L, U.sel[TAB_LIBRARY]);
    const char *ntitle = NULL, *nbody = NULL;
    Color ncol = C_ACCENT;
    char nb[200], mt[96];
    bool elsewhere = gh && !g->builtin && L->host_chosen && g->host != L->host;
    const char *mwhy = elsewhere ? lib_move_blocker(L, U.sel[TAB_LIBRARY]) : NULL;
    if (g->unknown) {
        ntitle = "Not in the library", nbody = "Press A to say which game it is, or add it as a new one.";
        ncol = C_WARN;
    } else if (g->active) {
        snprintf(nb, sizeof(nb), "%s", when_text());
        ntitle = "Active game", nbody = nb;
    } else if (elsewhere) {
        snprintf(mt, sizeof(mt), "In %s", gh->name);
        snprintf(nb, sizeof(nb), "%s", mwhy ? mwhy : "Press A to move it here, with its save.");
        ntitle = mt, nbody = nb, ncol = mwhy ? C_WARN : C_INFO;
    } else if (why) {
        ntitle = "Can't switch yet", nbody = why, ncol = C_WARN;
    }
    int act_top = nbody ? act.y + act.h - notice_height(act.w, ntitle, nbody) : act.y;
    int note_lines = (act_top - 10 - (fy + 6)) / gfx_line_height(FONT_SMALL);
    if (g->notes[0] && note_lines > 0) gfx_text_wrap(FONT_SMALL, fx, fy + 6, fw, note_lines > 2 ? 2 : note_lines, C_DIM, g->notes);
    if (nbody) {
        notice_bottom(act.x, act.y + act.h, act.w, ncol, ntitle, nbody);
    } else {
        gfx_round(act, act.h / 2, C_ACCENT);
        snprintf(v, sizeof(v), "Switch to %s", g->name);
        int w = glyph_w("A") + 12 + gfx_text_width(FONT_BODY_BOLD, v);
        if (w > act.w - 40) w = act.w - 40;
        int x = act.x + (act.w - w) / 2;
        button_glyph(x, act.y + (act.h - 30) / 2, "A", C_ACCENT_DK, C_ACCENT);
        gfx_text_ellipsis(FONT_BODY_BOLD, x + glyph_w("A") + 12, act.y + (act.h - gfx_line_height(FONT_BODY_BOLD)) / 2,
                          w - glyph_w("A") - 12, C_ACCENT_DK, v);
    }

}

static void library_compat(void) {
    Library *L = &U.lib;
    if (!L->count) return;
    int i = U.sel[TAB_LIBRARY];
    Game *g = &L->games[i];
    if (g->builtin) { message(C_INFO, g->name, "The host game doesn't need patches."); return; }
    if (g->unknown || !(g->host >= 0 || g->parked)) {
        message(C_WARN, "No files to patch", "%s's files aren't on the SD card.", g->name);
        return;
    }
    if (g->compat.state == COMPAT_ST_APPLIED && g->compat.have_original) {
        U.dlg = DLG_CONFIRM;
        U.act = ACT_COMPAT_REVERT;
        U.act_arg = i;
        U.dlg_color = C_WARN;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Remove Nintendo's patches from %s?", g->name);
        snprintf(U.dlg_body, sizeof(U.dlg_body), "This puts back %s's files without its %d patch%s. Only useful for "
                 "testing.", g->name, g->compat.changes, g->compat.changes == 1 ? "" : "es");
        return;
    }
    if (!L->patcher_present) {
        char err[200];
        if (!compat_ensure_patcher(false, err, sizeof(err))) {
            message(C_WARN, "Can't get Nintendo's patcher", "SeedSwap copies it from the console's system. %s", err);
            return;
        }
        L->patcher_present = true;
    }
    U.act = ACT_COMPAT;
    U.act_arg = i;
    run_action();
}

static void library_delete(void) {
    Library *L = &U.lib;
    if (!L->count) return;
    int i = U.sel[TAB_LIBRARY];
    const Game *g = &L->games[i];
    const char *why = lib_delete_blocker(L, i);
    if (why) { message(C_WARN, "Can't delete it", "%s", why); return; }
    int64_t gb, sb;
    lib_delete_sizes(L, i, &gb, &sb);
    char gs[32], ss[32];
    fmt_bytes(gb, gs, sizeof(gs));
    U.dlg = DLG_CONFIRM;
    U.act = ACT_DELETE_GAME;
    U.act_arg = i;
    U.del_saves_offer = sb >= 0;
    U.del_saves = false;
    U.dlg_color = C_WARN;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Delete %s?", g->name);
    if (sb >= 0) {
        fmt_bytes(sb, ss, sizeof(ss));
        snprintf(U.dlg_body, sizeof(U.dlg_body), "Its files (%s) are deleted from the SD card. A keeps its saves (%s), "
                 "X deletes them too.", gs, ss);
    } else {
        snprintf(U.dlg_body, sizeof(U.dlg_body), "Its files (%s) are deleted from the SD card.", gs);
    }
}

static void hosts_compare(void) {
    Library *L = &U.lib;
    uint8_t *npdm;
    size_t n;
    U.host_best = -1;
    U.host_game = U.sel[TAB_LIBRARY];
    if (!lib_game_npdm(L, U.host_game, &npdm, &n)) return;
    for (int i = 0; i < U.host_row_count; i++) {
        HostRow *row = &U.host_rows[i];
        Host h = {0};
        if (row->app) {
            h.id = h.run = U.apps[row->i].id;
            hosts_hex(h.id, h.hex);
            snprintf(h.name, sizeof(h.name), "%s", U.apps[row->i].name);
        } else {
            h = L->hs.list[row->i];
            if (lib_host_gone(h.id) || h.edition == EDITION_STUCK || h.edition == EDITION_ASK) continue;
        }
        row->problems = lib_host_problems(npdm, n, &h);
        if (row->problems >= 0 && row->problems < HOST_WONT_RUN && (U.host_best < 0 || row->problems < U.host_best))
            U.host_best = row->problems;
    }
    free(npdm);
}

static void open_hosts(void) {
    Library *L = &U.lib;
    U.host_row_count = 0;
    free(U.apps);
    U.app_count = lib_host_candidates(L, &U.apps);
    lib_console_refresh();
    if (grow(&U.host_rows, &U.host_row_cap, L->hs.count + (U.app_count > 0 ? U.app_count : 0), sizeof(HostRow))) {
        for (int i = 0; i < L->hs.count; i++) U.host_rows[U.host_row_count++] = (HostRow){false, i, -1};
        for (int i = 0; i < U.app_count; i++) U.host_rows[U.host_row_count++] = (HostRow){true, i, -1};
    }
    hosts_compare();
    U.host_sel = L->host_chosen ? L->host : 0;
    U.host_top = U.host_sel >= HOST_ROWS ? U.host_sel - HOST_ROWS + 1 : 0;
    U.dlg = DLG_HOSTS;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Hosts");
}

static void add_host_confirm(int app) {
    const AppEntry *a = &U.apps[app];
    char hex[17];
    hosts_hex(a->id, hex);
    U.act = ACT_ADD_HOST;
    U.act_arg = app;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Use %s as a host?", a->name[0] ? a->name : hex);
    snprintf(U.dlg_body, sizeof(U.dlg_body), "It still plays as itself until you put a game in it. No restart is "
             "needed.%s", a->edition ? " It has a Switch 2 Edition: hold R while you start it and open SeedSwap from "
             "there once, so SeedSwap knows which games it runs." : "");
}

static void remove_host_confirm(void) {
    if (!U.host_row_count || U.host_rows[U.host_sel].app) return;
    int i = U.host_rows[U.host_sel].i;
    const char *why = lib_host_forget_blocker(&U.lib, i);
    if (why) { message(C_WARN, "Can't remove it", "%s", why); return; }
    U.act = ACT_REMOVE_HOST;
    U.act_arg = i;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_WARN;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Remove this host?");
    snprintf(U.dlg_body, sizeof(U.dlg_body), "%s\n\nThe game itself, its save and your library stay.\n\n"
             "You can add it again while the game is on the console. If it's on a game card, put the card in first.", U.lib.hs.list[i].name);
}

static void sigs_scroll(void) {
    int at = U.sig_count ? sig_row(U.sig_sel) : 0;
    if (U.sig_sel == 0 || U.sig_sel == U.sig_s1) at--;
    if (at < 0) at = 0;
    if (at < U.sig_top) U.sig_top = at;
    if (U.sig_count && sig_row(U.sig_sel) >= U.sig_top + HOST_ROWS) U.sig_top = sig_row(U.sig_sel) - HOST_ROWS + 1;
}

static void open_signatures(int sel) {
    U.sig_count = hosts_signatures(&U.lib.hs, &U.sigs, &U.sig_cap);
    U.sig_s1 = 0;
    while (U.sig_s1 < U.sig_count && !U.sigs[U.sig_s1].s2) U.sig_s1++;
    U.sig_sel = sel < U.sig_count ? sel : 0;
    U.sig_top = 0;
    sigs_scroll();
    U.dlg = DLG_SIGNATURES;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Signatures");
}

static void hosts_show(void) {
    const Library *L = &U.lib;
    int i = U.sel[TAB_LIBRARY];
    if (i < L->count && !L->games[i].builtin && !L->games[i].unknown && L->games[i].title_id) {
        begin_progress("Reading your installed games");
        lib_learn_installed(L->games[i].title_id >> 56 != 0x04);
    }
    open_hosts();
}

static void signatures_read(void) {
    begin_progress("Reading your installed games");
    lib_learn_installed(false);
    lib_learn_installed(true);
    open_signatures(0);
}

static void signature_pick_set(void) {
    const Signature *s = &U.sigs[U.sig_sel];
    int top = U.sig_top;
    if (!hosts_signature_pick(s, !s->picked)) {
        message(C_BAD, "Not picked", "SD:%s couldn't be written: %s", CONFIG_INI, vfs_last_error());
        return;
    }
    open_signatures(U.sig_sel);
    U.sig_top = top;
}

static void signature_pick(void) {
    if (!U.sig_count) return;
    const Signature *s = &U.sigs[U.sig_sel], *best = NULL;
    for (int i = 0; i < U.sig_count && !best; i++)
        if (U.sigs[i].s2 == s->s2 && U.sigs[i].covers == COVERS_MOST) best = &U.sigs[i];
    if (s->picked || s->covers == COVERS_MOST || !best) {
        signature_pick_set();
        return;
    }
    U.act = ACT_PICK_SIGNATURE;
    U.act_arg = U.sig_sel;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_WARN;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Pick %s?", s->name);
    snprintf(U.dlg_body, sizeof(U.dlg_body), "%s\n\n%s is a better choice. It allows most games as they are.",
             s->covers == COVERS_ITSELF ? "Its signature only allows that game itself."
             : s->covers == COVERS_SOME ? "Its signature only allows some games."
             : "Games it signs have to run under its ID. They start with a new save, mods for them don't load, and they "
               "can't run from the library.", best->name);
}

static void remove_signature_confirm(void) {
    if (!U.sig_count) return;
    const Signature *s = &U.sigs[U.sig_sel];
    if (s->host[0]) {
        message(C_WARN, "Can't remove it", "%s is a host and uses this signature. Remove the host first.", s->host);
        return;
    }
    U.act = ACT_REMOVE_SIGNATURE;
    U.act_arg = U.sig_sel;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_WARN;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Remove this signature?");
    snprintf(U.dlg_body, sizeof(U.dlg_body), "%s\n\nGames already on HOME keep working.\n\nIf this game is still installed, "
             "SeedSwap reads its signature again the next time you open Signatures.", s->name);
}

static void hosts_choose(void) {
    Library *L = &U.lib;
    if (!U.host_row_count) return;
    int i = U.host_rows[U.host_sel].i;
    if (U.host_rows[U.host_sel].app) { add_host_confirm(i); return; }
    U.dlg = DLG_NONE;
    if (i != L->host || !L->host_chosen) {
        lib_set_host(L, i);
        reload();
        U.sel[TAB_LIBRARY] = lib_active(L) >= 0 ? lib_active(L) : 0;
    }
}

static void settings_note(const Game *g, const Host *H, const char *extra, char *out, size_t n) {
    snprintf(out, n, "%s has Nintendo settings that %s doesn't (%s). %s gets them too. If it acts up, try another "
             "host.\n\n", H->name, g->name, extra, g->name);
}

static void adopt_offer(int i) {
    Library *L = &U.lib;
    Game *g = &L->games[i];
    U.dlg = DLG_CONFIRM;
    U.act = ACT_ADOPT;
    U.act_arg = i;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Add this game to the library?");
    snprintf(U.dlg_body, sizeof(U.dlg_body), "SeedSwap doesn't know the game in %s's folder. This adds it to the "
             "library as it is, with the save it has now, so you can switch games again.",
             g->host >= 0 && g->host < L->hs.count ? L->hs.list[g->host].name : "the host");
}

static void link_offer(int i) {
    Library *L = &U.lib;
    U.link_unknown = i;
    U.link_program = lib_unknown_program(L, i);
    U.link_rows = 1;
    if (!grow(&U.link, &U.link_cap, L->count + 1, sizeof(int))) return;
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < L->count; k++) {
            const Game *x = &L->games[k];
            if (x->builtin || x->unknown || x->host >= 0) continue;
            bool same = U.link_program && x->title_id == U.link_program;
            if (same == (pass == 0)) U.link[U.link_rows++ - 1] = k;
        }
    if (U.link_rows == 1) {
        adopt_offer(i);
        return;
    }
    U.link_sel = U.link_program && L->games[U.link[0]].title_id == U.link_program ? 1 : 0;
    U.link_top = 0;
    U.dlg = DLG_LINK;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Which game is this?");
}

static void link_choose(void) {
    Library *L = &U.lib;
    int i = U.link_unknown;
    if (U.link_sel == 0) {
        adopt_offer(i);
        return;
    }
    const Game *g = &L->games[i], *x = &L->games[U.link[U.link_sel - 1]];
    const char *hn = g->host >= 0 && g->host < L->hs.count ? L->hs.list[g->host].name : "the host";
    U.link_game = U.link[U.link_sel - 1];
    U.dlg = DLG_CONFIRM;
    U.act = ACT_LINK;
    U.act_arg = i;
    U.dlg_color = x->parked ? C_WARN : C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Is it %s?", x->name);
    char size[24];
    fmt_bytes(x->romfs_size + x->exefs_size, size, sizeof(size));
    if (x->parked)
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%s has its own copy in the library too (%s). SeedSwap keeps the "
                 "game in %s's folder as %s, with the save it has now, and deletes the copy in the library.%s", x->name,
                 size, hn, x->name, x->slot ? " Its save in the library goes to the backups (Saves tab)." : "");
    else
        snprintf(U.dlg_body, sizeof(U.dlg_body), "SeedSwap takes the game in %s's folder as %s, with the save it has "
                 "now, so you can switch games again.%s", hn, x->name,
                 x->slot ? " Its save in the library goes to the backups (Saves tab)." : "");
}

static void library_activate(void) {
    Library *L = &U.lib;
    if (!L->count) return;
    int i = U.sel[TAB_LIBRARY];
    Game *g = &L->games[i];
    const char *why = lib_switch_blocker(L, i);
    if (g->unknown) {
        link_offer(i);
        return;
    }
    if (g->active) { message(C_ACCENT, g->name, "%s", when_text_for(!g->builtin)); return; }
    const Host *other = !g->builtin ? lib_game_host(L, g) : NULL;
    if (other && L->host_chosen && g->host != L->host) {
        const char *mwhy = lib_move_blocker(L, i);
        if (mwhy) { message(C_WARN, "Can't move it yet", "%s", mwhy); return; }
        U.dlg = DLG_CONFIRM;
        U.act = ACT_MOVE;
        U.act_arg = i;
        char extra[120], note[300] = "";
        if (lib_host_adds_settings(g, lib_host(L), extra, sizeof(extra))) settings_note(g, lib_host(L), extra, note, sizeof(note));
        U.dlg_color = note[0] ? C_WARN : C_ACCENT;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Move %s to %s?", g->name, lib_host(L)->name);
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%sIts save moves with it. %s plays as itself again. Close both games "
                 "first.", note, other->name);
        return;
    }
    if (why) { message(C_WARN, "Can't switch yet", "%s", why); return; }
    int a = lib_active(L);
    const char *from = a >= 0 ? L->games[a].name : "the current game";
    char warn[820] = "", extra[120];
    if (!strcmp(g->status, "crashes") || !strcmp(g->status, "broken") || !strcmp(g->status, "partial")) {
        size_t nl = strlen(g->notes);
        bool dot = nl && (g->notes[nl - 1] == '.' || g->notes[nl - 1] == '!');
        snprintf(warn, sizeof(warn), "%s %s on Seedsow. %s%s\n\n", g->name,
                 g->status[0] == 'p' ? "only partly works" : "doesn't work", g->notes, nl && !dot ? "." : "");
    }
    if (lib_host_adds_settings(g, lib_host(L), extra, sizeof(extra)))
        settings_note(g, lib_host(L), extra, warn + strlen(warn), sizeof(warn) - strlen(warn));
    uint8_t *npdm;
    size_t npdm_n;
    if (lib_game_npdm(L, i, &npdm, &npdm_n)) {
        if (lib_host_problems(npdm, npdm_n, lib_host(L)) >= HOST_WONT_RUN)
            snprintf(warn + strlen(warn), sizeof(warn) - strlen(warn), "%s doesn't have the permissions this game needs to "
                     "start. Hosts (-) shows the best fit.\n\n", lib_host(L)->name);
        free(npdm);
    }
    U.dlg = DLG_CONFIRM;
    U.act = ACT_SWITCH;
    U.act_arg = i;
    U.dlg_color = warn[0] ? C_WARN : C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Switch to %s?", g->name);
    if ((g->builtin || lib_self_hosted(L, g)) && (a < 0 || L->games[a].builtin || lib_self_hosted(L, &L->games[a])))
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%sBoth are %s, so the save stays as it is. %s", warn,
                 lib_host(L)->name, when_text_for(!g->builtin));
    else
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%sYour save for %s is kept, and %s %s. %s", warn, from, g->name,
                 g->slot ? "picks up where you left off" : "starts with a new save", when_text_for(!g->builtin));
}

static int find_by_title(uint64_t tid) {
    for (int i = 0; i < U.lib.count; i++)
        if (U.lib.games[i].title_id && U.lib.games[i].title_id == tid) return i;
    if ((tid >> 56) == 0x04) {
        uint64_t base = tid & ~0xFFFull;
        for (int i = 0; i < U.lib.count; i++)
            if (U.lib.games[i].title_id && (U.lib.games[i].title_id & ~0xFFFull) == base) return i;
    }
    return -1;
}

static bool dlc_place_has(const DlcPlace *p, uint64_t dlc) {
    return p->home ? home_dlc_has(p->home, dlc) : lib_dlc_built_in(&U.lib.games[p->game], dlc);
}

static const char *dlc_place_name(const DlcPlace *p) {
    int hi = p->home ? home_whole(p->home) : -1;
    return p->home ? hi >= 0 ? U.home_installs[hi].name : "" : U.lib.games[p->game].name;
}

static void dlc_place_add(int game, uint64_t home) {
    if (!grow(&U.places, &U.place_cap, U.place_n + 1, sizeof(DlcPlace))) return;
    U.places[U.place_n++] = (DlcPlace){game, home};
}

static void dlc_places(const NspInfo *n) {
    uint64_t base = n->title_id ? nsp_base_id(n->title_id) : 0;
    U.place_n = 0;
    for (int i = 0; base && i < U.lib.count; i++) {
        const Game *g = &U.lib.games[i];
        if (g->title_id && !g->unknown && (g->title_id == base || dlc_for_game(base, g->title_id))) dlc_place_add(i, 0);
    }
    for (int i = 0; base && i < U.home_count; i++) {
        const HomeInstall *h = &U.home_installs[i];
        if (!h->complete || !dlc_for_game(base, h->app_id) || home_code_only(h)) continue;
        if (nup_is_name(n->path) && h->app_id >> 56 != 0x04) continue;
        dlc_place_add(-1, h->app_id);
    }
}

static const char *dump_kind(const NspInfo *n) {
    return n->with_update ? "Base game + update" : nsp_kind_name(n->kind);
}

static void draw_convert(void) {
    const int rowh = 88, per = LIST_H / rowh;
    ensure_visible(TAB_CONVERT, U.nsp_count, per);
    Rect area = {LEFT_X, LIST_Y, LEFT_W, per * rowh};
    if (!U.nsp_count) {
        panel((Rect){area.x, area.y, area.w, LIST_H - 8});
        gfx_text(FONT_BODY_BOLD, area.x + 28, area.y + 28, C_TEXT, "No game dumps found");
        char hint[220];
        snprintf(hint, sizeof(hint), "Put your dumps (.nsp, .nsz, .xci, .xcz, .nup or .nsd) in SD:%s or the root of the SD "
                 "card, then press Y.", NSP_DIR);
        gfx_text_wrap(FONT_SMALL, area.x + 28, area.y + 64, area.w - 56, 6, C_DIM, hint);
    }
    list_rows(area, rowh, U.scroll[TAB_CONVERT], U.nsp_count, per, U.sel[TAB_CONVERT]);
    for (int k = 0; k < per && U.scroll[TAB_CONVERT] + k < U.nsp_count; k++) {
        int i = U.scroll[TAB_CONVERT] + k;
        NspInfo *n = &U.nsps[i];
        Rect r = {area.x, area.y + k * rowh, area.w, rowh};
        Color kc = n->kind == NSP_BASE ? C_GOOD : n->kind == NSP_UPDATE ? C_INFO : n->kind == NSP_DLC ? C_WARN : C_FAINT;
        Rect badge = {r.x + 14, r.y + 14, 60, 60};
        gfx_round(badge, 12, tint(kc, 45));
        text_center(FONT_TITLE, badge, kc, n->kind == NSP_BASE ? "G" : n->kind == NSP_UPDATE ? "U" : n->kind == NSP_DLC ? "D" : "?");
        gfx_text_ellipsis(FONT_BODY, r.x + 92, r.y + 14, r.w - 108, C_TEXT, n->name[0] ? n->name : n->file);
        char sub[96], sz[32];
        fmt_bytes(n->size, sz, sizeof(sz));
        snprintf(sub, sizeof(sub), "%s%s%s  \xe2\x80\xa2  %s", dump_kind(n), n->version[0] ? "  \xe2\x80\xa2  " : "",
                 n->version, sz);
        gfx_text_ellipsis(FONT_SMALL, r.x + 92, r.y + 48, r.w - 108, C_DIM, sub);
    }
    scrollbar(area, U.scroll[TAB_CONVERT], U.nsp_count, per);

    Rect d = {RIGHT_X, LIST_Y, RIGHT_W, LIST_H - 8};
    panel(d);
    int x = d.x + 20, w = d.w - 40, y = d.y + 20;
    char v[200], sz[32];
    if (U.nsp_count) {
        NspInfo *n = &U.nsps[U.sel[TAB_CONVERT]];
        if (!n->inspected) nsp_inspect(n);
        y += gfx_text_wrap(FONT_TITLE, x, y, w, 2, C_TEXT, n->name[0] ? n->name : n->file) + 6;
        gfx_text_ellipsis(FONT_SMALL, x, y, w, C_FAINT, n->path);
        y += 36;
        snprintf(v, sizeof(v), "%s (%s)", dump_kind(n), n->container);
        info_row(x, y, w, "Content", v, C_TEXT);
        y += INFO_H;
        int app_count = n->ok && n->kind != NSP_DLC ? dump_app_count(n) : 0;
        if (app_count > 1) {
            snprintf(v, sizeof(v), app_count < NSP_APP_MAX ? "%d in this dump" : "%d or more in this dump", app_count);
            info_row(x, y, w, "Games", v, C_TEXT);
        } else {
            if (app_count == 1) snprintf(v, sizeof(v), "%016llX", (unsigned long long)n->app_ids[0]);
            else if (n->title_id) snprintf(v, sizeof(v), "%016llX", (unsigned long long)n->title_id);
            else snprintf(v, sizeof(v), "unknown");
            info_row(x, y, w, "Title ID", v, C_TEXT);
        }
        y += INFO_H;
        fmt_bytes(n->size, sz, sizeof(sz));
        if (n->ok && nup_is_name(n->path)) snprintf(v, sizeof(v), "%s, game files", sz);
        else if (n->ok && nsd_is_name(n->path)) snprintf(v, sizeof(v), "%s, %d contents", sz, n->ncas);
        else if (n->ok && !n->files) snprintf(v, sizeof(v), "%s, cartridge image", sz);
        else if (n->ok) snprintf(v, sizeof(v), "%s, %d NCA%s%s%s", sz, n->ncas, n->ncas == 1 ? "" : "s", n->ticket ? ", ticket" : ", no ticket",
                            n->cnmt ? "" : ", no CNMT");
        else snprintf(v, sizeof(v), "%s: %s", sz, n->err[0] ? n->err : "not read");
        info_row(x, y, w, "Package", v, n->ok ? C_TEXT : C_BAD);
        y += INFO_H;
        int gi = n->title_id && n->kind != NSP_DLC ? find_by_title(nsp_base_id(n->title_id)) : -1;
        Color lc = gi >= 0 ? C_GOOD : C_DIM;
        if (n->kind == NSP_DLC) {
            int has = 0;
            dlc_places(n);
            for (int i = 0; i < U.place_n; i++) has += dlc_place_has(&U.places[i], n->title_id);
            lc = has ? C_GOOD : C_DIM;
            if (!U.place_n) snprintf(v, sizeof(v), "Its game isn't in the library");
            else if (U.place_n == 1)
                snprintf(v, sizeof(v), "%s: %s", dlc_place_name(&U.places[0]), has ? "added" : "not added yet");
            else if (has) snprintf(v, sizeof(v), "Added to %d of its %d copies", has, U.place_n);
            else snprintf(v, sizeof(v), "Not added yet (%d copies)", U.place_n);
        } else if (gi >= 0) {
            const Game *lg = &U.lib.games[gi];
            const char *have = lg->version[0] ? lg->version : "version unknown";
            switch (lib_version_relation(lg, version_code_from_text(n->version))) {
            case VER_NEWER: snprintf(v, sizeof(v), "Newer than your %s", have); break;
            case VER_SAME: snprintf(v, sizeof(v), "Same as your %s", have); break;
            case VER_OLDER:
                snprintf(v, sizeof(v), "Older than your %s", have);
                lc = C_WARN;
                break;
            default: snprintf(v, sizeof(v), "In the library (%s)", have); break;
            }
        } else if (n->kind == NSP_BASE) snprintf(v, sizeof(v), "Not in the library yet");
        else snprintf(v, sizeof(v), "Its game isn't in the library");
        info_row(x, y, w, "Library", v, lc);
        y += INFO_H;
    } else {
        gfx_text(FONT_TITLE, x, y, C_TEXT, "Add games");
        y += 60;
    }
    snprintf(v, sizeof(v), "%s", U.keys_path[0] ? U.keys_path : "not found (SD:/switch/prod.keys)");
    info_row(x, y, w, "prod.keys", v, U.keys_path[0] ? C_GOOD : C_WARN);
    y += INFO_H;
    info_row(x, y, w, "title.keys", U.title_keys ? U.title_keys : "not found (SD:/switch/title.keys)",
             U.title_keys ? C_GOOD : C_DIM);
    const NspInfo *sel = U.nsp_count ? &U.nsps[U.sel[TAB_CONVERT]] : NULL;
    if (sel && sel->kind == NSP_DLC)
        notice_bottom(d.x + 20, d.y + d.h - 20, d.w - 40, C_WARN, "DLC",
               "Press A to add this DLC to its game. Press A again to remove it.");
    else if (sel && sel->kind == NSP_UPDATE)
        notice_bottom(d.x + 20, d.y + d.h - 20, d.w - 40, C_INFO, "Update",
               "Press A to update the game. The base game's dump has to be on the SD card too. Your save is kept.");
    else if (sel && sel->addons)
        notice_bottom(d.x + 20, d.y + d.h - 20, d.w - 40, C_GOOD, "Game with DLC",
               sel->with_update ? "Press A to add this game to the library. The update and DLC in the file are included."
                                : "Press A to add this game to the library. The DLC in the file is included.");
    else if (sel && (nup_is_name(sel->path) || nsd_is_name(sel->path)))
        notice_bottom(d.x + 20, d.y + d.h - 20, d.w - 40, C_GOOD, "Game",
               sel->with_update ? "Press A to add this game to the library. The update in the file is included."
                                : "Press A to add this game to the library.");
    else
        notice_bottom(d.x + 20, d.y + d.h - 20, d.w - 40, C_GOOD, "Game",
               "Press A to add this game to the library. An update for it on the SD card is included.");
}

static void convert_confirm(int k);

static bool pick_dumps(const NspInfo *n, const NspInfo **base, const NspInfo **update) {
    *base = *update = NULL;
    if (nsd_is_name(n->path)) {
        *base = n;
        return true;
    }
    uint64_t game = n->title_id ? nsp_base_id(n->title_id) : 0;
    if (n->kind == NSP_UPDATE) *update = n;
    else *base = n;
    int64_t best = n->with_update ? version_code_from_text(n->version) : -1;
    for (int i = 0; game && i < U.nsp_count; i++) {
        const NspInfo *o = &U.nsps[i];
        if (!o->title_id || nsp_base_id(o->title_id) != game) continue;
        if (o->kind == NSP_BASE && !*base) *base = o;
        if (o->kind == NSP_UPDATE && n->kind != NSP_UPDATE && version_code_from_text(o->version) > best) {
            best = version_code_from_text(o->version);
            *update = o;
        }
        if (o->kind == NSP_UPDATE && n->kind != NSP_UPDATE && !*update && !n->with_update) *update = o;
    }
    return *base != NULL;
}

static bool title_unknown(const NspInfo *o) { return o->ok && !o->title_id && o->kind != NSP_UPDATE && o->kind != NSP_DLC; }

static bool base_capable(const NspInfo *o) {
    return o->ok && (title_unknown(o) || o->with_update || o->cnmts >= 2 || !strcmp(o->container, ".xci") ||
                     !strcmp(o->container, ".xcz"));
}

static int app_pick_read(void *user, uint64_t off, void *buf, size_t n);

#define PATCH_CACHE_MAX 128
typedef struct {
    char path[320];
    uint64_t app_id;
    int result;
    uint32_t version;
    char err[400];
} PatchCacheEntry;
static PatchCacheEntry patch_cache[PATCH_CACHE_MAX];
static int patch_cache_n;

static void patch_cache_clear(void) { patch_cache_n = 0; }

static int pkg_patch_for_app(const char *path, uint64_t app_id, uint32_t *version, char *err, size_t errn) {
    if (!path || !path[0] || !app_id || !U.keys_path[0] || nup_is_name(path)) return 0;
    for (int i = 0; i < patch_cache_n; i++) {
        if (!strcmp(patch_cache[i].path, path) && patch_cache[i].app_id == app_id) {
            if (patch_cache[i].result > 0 && version) *version = patch_cache[i].version;
            if (patch_cache[i].result < 0 && errn) snprintf(err, errn, "%s", patch_cache[i].err);
            return patch_cache[i].result;
        }
    }
    int r;
    uint32_t found_version = 0;
    char computed_err[400] = "";
    char *keys = keys_read(U.keys_path);
    if (!keys) {
        snprintf(computed_err, sizeof(computed_err), "prod.keys is missing: %s cannot be read.", path);
        r = -1;
    } else {
        VfsFile *f = vfs_open(VFS_SD, path, false);
        if (!f) {
            snprintf(computed_err, sizeof(computed_err), "%s cannot be opened (%s).", path, vfs_last_error());
            r = -1;
        } else {
            char e[300];
            Pkg *p = pkg_open(app_pick_read, f, (uint64_t)vfs_size(f), keys, e, sizeof(e));
            if (p) {
                r = pkg_patch_version(p, app_id, &found_version) ? 1 : 0;
                pkg_close(p);
            } else {
                snprintf(computed_err, sizeof(computed_err), "%s: %s", path, e);
                r = -1;
            }
            vfs_close(f);
        }
        memset(keys, 0, strlen(keys));
        free(keys);
    }
    if (patch_cache_n < PATCH_CACHE_MAX) {
        PatchCacheEntry *c = &patch_cache[patch_cache_n++];
        snprintf(c->path, sizeof(c->path), "%s", path);
        c->app_id = app_id;
        c->result = r;
        c->version = found_version;
        snprintf(c->err, sizeof(c->err), "%s", computed_err);
    }
    if (r > 0 && version) *version = found_version;
    if (r < 0 && errn) snprintf(err, errn, "%s", computed_err);
    return r;
}

static bool same_game(const NspInfo *o, uint64_t app_id) {
    return o->title_id && nsp_base_id(o->title_id) == nsp_base_id(app_id);
}

static bool update_candidate(const NspInfo *o, uint64_t app_id, const char *base) {
    if (!o->ok || nup_is_name(o->path) || nsd_is_name(o->path)) return false;
    if (!strcmp(o->path, base)) return true;
    if (o->title_id && !same_game(o, app_id) && o->cnmts < 2 && o->app_n < 2) return false;
    return o->kind == NSP_UPDATE || o->with_update || title_unknown(o) || !strcmp(o->container, ".xci") ||
           !strcmp(o->container, ".xcz");
}

static void plan_newer_update(const NspInfo *base, int app_idx) {
    static ConvertPlan alt;
    bool unreadable = false;
    char first_err[400] = "";
    for (int i = 0; i < U.nsp_count; i++) {
        NspInfo *o = &U.nsps[i];
        if (o != base && !o->inspected) nsp_inspect(o);
        if (!strcmp(o->path, base->path) || !update_candidate(o, U.plan.app_id, base->path)) continue;
        if (U.plan.has_update && !strcmp(o->path, U.plan.update_path)) continue;
        uint32_t pv;
        char pe[400];
        int pr = pkg_patch_for_app(o->path, U.plan.app_id, &pv, pe, sizeof(pe));
        if (pr < 0) {
            if (!unreadable) {
                unreadable = true;
                snprintf(first_err, sizeof(first_err), "%s", pe);
            }
            continue;
        }
        if (!pr) continue;
        if (U.plan.has_update && pv <= U.plan.update_version) continue;
        char e[400];
        progress_cb(-1, "Looking at another update on the card");
        if (convert_plan(&U.lib, base->path, o->path, U.keys_path, app_idx, &alt, e, sizeof(e)) && alt.has_update &&
            (!U.plan.has_update || alt.update_version > U.plan.update_version))
            U.plan = alt;
    }
    if (unreadable)
        app_log("convert: an update dump could not be read, so the best readable update was used: %s", first_err);
}

static int app_pick_read(void *user, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    return vfs_read((VfsFile *)user, (int64_t)off, buf, n, &got) != 0 || got != n;
}

static int app_scan(const char *base_path, const char *update_path, AppPickRow *rows, int max) {
    U.app_pick_total = 0;
    char *keys = keys_read(U.keys_path);
    if (!keys) return 0;
    VfsFile *bf = vfs_open(VFS_SD, base_path, false);
    char e2[300];
    Pkg *base = bf ? pkg_open(app_pick_read, bf, (uint64_t)vfs_size(bf), keys, e2, sizeof(e2)) : NULL;
    Pkg *upd = NULL;
    VfsFile *uf = NULL;
    if (base && update_path && update_path[0] && strcmp(update_path, base_path)) {
        uf = vfs_open(VFS_SD, update_path, false);
        if (uf) upd = pkg_open(app_pick_read, uf, (uint64_t)vfs_size(uf), keys, e2, sizeof(e2));
    }
    memset(keys, 0, strlen(keys));
    free(keys);
    if (!base) {
        if (uf) vfs_close(uf);
        if (bf) vfs_close(bf);
        return 0;
    }
    int total = 0;
    while (pkg_meta(base, META_APPLICATION, total)) total++;
    U.app_pick_total = total;
    PkgAppInfo infos[APP_PICK_MAX];
    int n = pkg_apps(base, infos, max);
    for (int i = 0; i < n; i++) {
        rows[i].title_id = infos[i].title_id;
        rows[i].version = infos[i].version;
        rows[i].programs = infos[i].programs;
        rows[i].name[0] = 0;
        PkgControl ctl;
        int ctl_index = 0;
        PkgProgram progs[64];
        int np = pkg_programs(base, upd, i, progs, 64);
        for (int k = 0; k < np; k++)
            if ((progs[k].program_id >> 56) == 0x04 && (progs[k].program_id & 0xfff) > 0) ctl_index = 1;
        if (pkg_control(base, upd, i, ctl_index, &ctl)) {
            snprintf(rows[i].name, sizeof(rows[i].name), "%s", ctl.name);
            pkg_control_free(&ctl);
        }
    }
    if (upd) pkg_close(upd);
    pkg_close(base);
    if (uf) vfs_close(uf);
    if (bf) vfs_close(bf);
    return n;
}

static int update_path_for_app(uint64_t app_id, const char *base, char *out, size_t outn, char *err, size_t errn) {
    out[0] = 0;
    if (!app_id) return 0;
    uint32_t best = 0;
    bool have = false, unreadable = false;
    char first_err[400] = "";
    for (int i = 0; i < U.nsp_count; i++) {
        NspInfo *o = &U.nsps[i];
        if (!o->inspected) nsp_inspect(o);
        if (!update_candidate(o, app_id, base)) continue;
        uint32_t v;
        char pe[400];
        int pr = pkg_patch_for_app(o->path, app_id, &v, pe, sizeof(pe));
        if (pr < 0) {
            app_log("update: %s", pe);
            if (!unreadable && same_game(o, app_id) && strcmp(o->path, base)) {
                unreadable = true;
                snprintf(first_err, sizeof(first_err), "%s", pe);
            }
            continue;
        }
        if (!pr) continue;
        if (!have || v > best) {
            best = v;
            have = true;
            snprintf(out, outn, "%s", o->path);
        }
    }
    if (unreadable && !have && errn) snprintf(err, errn, "Its update can't be read: %s", first_err);
    return have ? 1 : unreadable ? -1 : 0;
}

static bool app_pick_maybe(int ctx, const char *base_path, const char *update_path) {
    U.app_pick_n = U.app_pick_total = 0;
    if (nsd_is_name(base_path)) return false;
    U.app_pick_n = app_scan(base_path, update_path, U.app_rows, APP_PICK_MAX);
    if (U.app_pick_total > U.app_pick_n)
        app_log("dump holds %d applications; only the first %d can be picked", U.app_pick_total, U.app_pick_n);
    if (U.app_pick_n <= 1) return false;
    snprintf(U.app_base, sizeof(U.app_base), "%s", base_path);
    snprintf(U.app_update, sizeof(U.app_update), "%s", update_path ? update_path : "");
    U.app_pick_ctx = ctx;
    U.app_sel = 0;
    U.app_top = 0;
    U.dlg = DLG_APP_PICK;
    U.dlg_color = C_ACCENT;
    if (U.app_pick_total > U.app_pick_n)
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Which game? (first %d of %d)", U.app_pick_n, U.app_pick_total);
    else
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Which game?");
    return true;
}

static void convert_queue_next(void);

static void conv_fail(const char *why) {
    int k = U.conv_queue_i > 0 ? U.conv_queue[U.conv_queue_i - 1] : -1;
    const AppPickRow *a = k >= 0 && k < U.app_pick_n ? &U.app_rows[k] : NULL;
    char line[220], id[24];
    snprintf(id, sizeof(id), "%016llX", (unsigned long long)(a ? a->title_id : U.plan.app_id));
    snprintf(line, sizeof(line), "%.80s: %.130s\n", a && a->name[0] ? a->name : id, why);
    list_append(U.conv_failures, sizeof(U.conv_failures), line);
    app_log("convert: %s: %s", id, why);
}

static void conv_queue_skip(void) {
    if (!U.conv_queue_active || U.conv_queue_i == 0) return;
    if (U.conv_queue_n == 1) {
        conv_queue_clear();
        return;
    }
    conv_fail("skipped");
    convert_queue_next();
}

static void convert_queue_next(void) {
    if (!U.conv_queue_active || U.conv_queue_i >= U.conv_queue_n) {
        conv_queue_summary();
        return;
    }
    if (U.conv_queue_i == 0) U.conv_used_updates_n = 0;
    int app_idx = U.conv_queue[U.conv_queue_i++];
    const NspInfo *base_nsp = NULL;
    for (int i = 0; i < U.nsp_count; i++)
        if (!strcmp(U.nsps[i].path, U.app_base)) { base_nsp = &U.nsps[i]; break; }
    char err[400] = "";
    const char *upd = U.app_update[0] ? U.app_update : NULL;
    if (app_idx < U.app_pick_n) {
        char per_app[320], scan_err[400] = "";
        int scan = update_path_for_app(U.app_rows[app_idx].title_id, U.app_base, per_app, sizeof(per_app), scan_err, sizeof(scan_err));
        if (scan > 0)
            upd = per_app;
        else if (scan < 0) {
            U.dlg = DLG_NONE;
            conv_fail(scan_err);
            convert_queue_next();
            return;
        }
    }
    begin_progress("Reading the dumps");
    bool ok = convert_plan(&U.lib, U.app_base, upd, U.keys_path, app_idx, &U.plan, err, sizeof(err));
    if (!ok && upd && convert_update_mismatch() && !convert_update_unreadable()) {
        app_log("convert: application %d update %s could not be used; retrying base only", app_idx, upd);
        ok = convert_plan(&U.lib, U.app_base, NULL, U.keys_path, app_idx, &U.plan, err, sizeof(err));
    }
    if (ok && base_nsp) plan_newer_update(base_nsp, app_idx);
    U.dlg = DLG_NONE;
    if (!ok) {
        conv_fail(err);
        convert_queue_next();
        return;
    }
    U.allow_older = false;
    if (U.plan.count > 1) {
        U.dlg = DLG_CHOOSE;
        U.dlg_color = C_ACCENT;
        U.choose_sel = 0;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Which game?");
        return;
    }
    convert_confirm(0);
}

static bool find_base_dump(const NspInfo *n, const NspInfo **base_out) {
    uint64_t want = nsp_base_id(n->title_id);
    bool found = false;
    begin_progress("Looking for the base game");
    for (int i = 0; i < U.nsp_count && !found; i++) {
        NspInfo *o = &U.nsps[i];
        if (!o->inspected) nsp_inspect(o);
        if (o == n ? o->cnmts < 2 : !base_capable(o)) continue;
        progress_cb(-1, o->name[0] ? o->name : o->file);
        int count = nsp_app_ids(o, U.keys_path);
        found = o == n && count > 0;
        for (int k = 0; k < count && !found; k++) found = nsp_base_id(o->app_ids[k]) == want;
        if (found) *base_out = o;
    }
    U.dlg = DLG_NONE;
    return found;
}

static void convert_dumps(const NspInfo *n) {
    patch_cache_clear();
    if (nup_is_name(n->path)) {
        char err[400];
        U.conv_used_updates_n = 0;
        begin_progress("Reading the dump");
        progress_cb(-1, n->name[0] ? n->name : n->file);
        bool ok = convert_plan(&U.lib, n->path, NULL, U.keys_path, 0, &U.plan, err, sizeof(err));
        U.dlg = DLG_NONE;
        if (!ok) {
            message(C_BAD, "The dump cannot be used", "%s", err);
            return;
        }
        U.allow_older = false;
        convert_confirm(0);
        return;
    }
    if (!U.keys_path[0]) {
        message(C_WARN, "prod.keys is missing", "Put your console's prod.keys at SD:/switch/prod.keys.");
        return;
    }
    const NspInfo *base, *update;
    char err[400];
    if (!pick_dumps(n, &base, &update)) {
        if (!U.keys_path[0] || !find_base_dump(n, &base)) {
            message(C_WARN, "Base game needed", "%s is an update. Put the base game's dump (%016llX) on the SD card "
                    "too.", n->name, (unsigned long long)nsp_base_id(n->title_id));
            return;
        }
        update = base == n ? NULL : n;
    }
    begin_progress("Reading the dumps");
    progress_cb(-1, update ? "The base game and its update" : "The base game");
    U.conv_used_updates_n = 0;
    if (app_pick_maybe(APP_PICK_CONVERT, base->path, update ? update->path : NULL)) return;
    bool ok = convert_plan(&U.lib, base->path, update ? update->path : NULL, U.keys_path, 0, &U.plan, err, sizeof(err));
    if (ok && (!base->title_id || !strcmp(U.plan.update_path, U.plan.base_path)))
        plan_newer_update(base, 0);
    U.dlg = DLG_NONE;
    if (!ok) {
        message(C_BAD, "The dump cannot be used", "%s", err);
        return;
    }
    U.allow_older = false;
    if (U.plan.count > 1) {
        U.dlg = DLG_CHOOSE;
        U.dlg_color = C_ACCENT;
        U.choose_sel = 0;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Which game?");
        return;
    }
    convert_confirm(0);
}

static void convert_confirm(int k) {
    const ConvertProgram *p = &U.plan.programs[k];
    U.plan_prog = k;
    const char *why = convert_blocker(&U.lib, &U.plan, k, true);
    if (why) {
        if (U.conv_queue_active && U.conv_queue_i < U.conv_queue_n) {
            conv_fail(why);
            convert_queue_next();
            return;
        }
        {
            char failures[sizeof(U.conv_failures)], successes[sizeof(U.conv_successes)];
            bool had_failures = conv_queue_finish(failures, sizeof(failures), successes, sizeof(successes));
            if (successes[0] && had_failures)
                message(C_WARN, "Some games converted", "Converted:\n%s\n\nNot possible right now: %s\n\nSome games not converted:\n%s",
                        successes, why, failures);
            else if (successes[0])
                message(C_WARN, "Some games converted", "Converted:\n%s\n\nNot possible right now: %s", successes, why);
            else if (had_failures)
                message(C_WARN, "Not possible right now", "%s\n\nSome games not converted:\n%s", why, failures);
            else
                message(C_WARN, "Not possible right now", "%s", why);
        }
        return;
    }
    char size[32], ver[96], lib[560] = "";
    fmt_bytes((int64_t)p->romfs_size, size, sizeof(size));
    bool upd = (U.plan.has_update && p->with_update) || (nsd_is_name(U.plan.base_path) && U.plan.base_version);
    unsigned code = U.plan.has_update && p->with_update ? U.plan.update_version : U.plan.base_version;
    if (U.plan.display_version[0])
        snprintf(ver, sizeof(ver), "v%s (%s v%u)", U.plan.display_version, upd ? "update" : "base game", code);
    else snprintf(ver, sizeof(ver), "%s v%u", upd ? "Update" : "Base game", code);
    bool older = false;
    if (p->library >= 0) {
        const Game *g = &U.lib.games[p->library];
        older = p->relation == VER_OLDER;
        const char *have = g->version[0] ? g->version : "(version unknown)";
        if (older)
            snprintf(lib, sizeof(lib), "\n\nThis is older than your %s. Your save might not work with it.", have);
        else if (p->relation == VER_SAME)
            snprintf(lib, sizeof(lib), "\n\nYou already have %s. It will be rebuilt.", have);
        else snprintf(lib, sizeof(lib), "\n\nThis replaces your %s. Your save is kept.", have);
        if (g->active) snprintf(lib + strlen(lib), sizeof(lib) - strlen(lib), " It's backed up first.");
        if (g->dlc && g->dlc[0]) snprintf(lib + strlen(lib), sizeof(lib) - strlen(lib), " Its DLC is added again.");
    }
    U.allow_older = older;
    U.act = ACT_CONVERT;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = older ? C_WARN : C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "%s %s?", p->library >= 0 ? "Update" : "Convert", p->name);
    snprintf(U.dlg_body, sizeof(U.dlg_body), "%s, from %s%s (%s). This takes a few minutes for a big game.%s%s%s", ver,
             U.plan.base_file, U.plan.has_update && strcmp(U.plan.update_path, U.plan.base_path) ? " and its update" : "",
             size, p->note[0] ? "\n\nNote: " : "", p->note, lib);
}

static void hs_icon_clear(void) {
    free(U.hs_icon);
    U.hs_icon = NULL;
    U.hs_icon_n = 0;
    U.hs_icon_from[0] = 0;
    img_free(&U.hs_preview);
}

static void hs_icon_set(uint8_t *jpeg, size_t n, const char *from) {
    hs_icon_clear();
    U.hs_icon = jpeg;
    U.hs_icon_n = n;
    snprintf(U.hs_icon_from, sizeof(U.hs_icon_from), "%s", from);
    if (!img_decode_jpeg(jpeg, (int)n, &U.hs_preview)) memset(&U.hs_preview, 0, sizeof(U.hs_preview));
}

static void home_style_show(void) {
    U.dlg = DLG_HOMESTYLE;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "%s on HOME", U.hs_dump_name);
}

static void home_style_open(int nsp, int app_idx) {
    const NspInfo *n = &U.nsps[nsp];
    hs_icon_clear();
    img_free(&U.hs_dump_preview);
    U.hs_has_dump_icon = false;
    U.hs_nsp = nsp;
    U.hs_app = 0;
    U.hs_sel = 0;
    U.hs_icon_only = !nup_is_name(n->path);
    U.hs_pick_app = app_idx >= 0 && app_idx < U.app_pick_n ? app_idx : -1;
    U.hs_id = U.hs_pick_app >= 0 ? U.app_rows[U.hs_pick_app].title_id & ~0xfffull : n->title_id & ~0xfffull;
    U.hs_name[0] = U.hs_publisher[0] = U.hs_status[0] = 0;
    U.hs_name_typed = false;
    U.hs_store_languages = 0;
    if (U.hs_pick_app >= 0 && U.app_rows[U.hs_pick_app].name[0])
        snprintf(U.hs_dump_name, sizeof(U.hs_dump_name), "%s", U.app_rows[U.hs_pick_app].name);
    else
        snprintf(U.hs_dump_name, sizeof(U.hs_dump_name), "%s", n->name[0] ? n->name : n->file);
    if (!U.hs_icon_only && nup_is_name(n->path)) {
        VfsFile *f = vfs_open(VFS_SD, n->path, false);
        if (f) {
            char e2[128];
            Nup *nup = nup_open(ui_nup_read, f, (uint64_t)vfs_size(f), e2, sizeof(e2));
            if (nup) {
                uint8_t *jpg = NULL;
                size_t jn = 0;
                if (nup_icon(nup, &jpg, &jn)) {
                    U.hs_has_dump_icon = true;
                    if (!img_decode_jpeg(jpg, (int)jn, &U.hs_dump_preview))
                        memset(&U.hs_dump_preview, 0, sizeof(U.hs_dump_preview));
                    free(jpg);
                }
                nup_close(nup);
            }
            vfs_close(f);
        }
    }
    home_style_show();
}

static bool https_progress(size_t bytes, size_t total, void *user) {
    const char *what = user ? (const char *)user : "Downloading";
    char text[128];
    if (total) snprintf(text, sizeof(text), "%s: %zu%%", what, bytes * 100 / total);
    else snprintf(text, sizeof(text), "%s: %zu KB", what, bytes / 1024);
    return home_progress(total ? (float)bytes / (float)total : -1.0f, text);
}

static void update_ask(void) {
    char err[400] = "";
    if (U.updated[0]) {
        message(C_ACCENT, "Already updated", "SeedSwap %s is on the SD card. Close SeedSwap and open it again to use it.",
                U.updated);
        return;
    }
    begin_progress("Checking for updates");
    update_free(&U.update);
    if (!update_check(&U.update, https_progress, "The newest version", err, sizeof(err))) {
        app_log("update check: %s", err);
        if (!strcmp(err, "Stopped.")) U.dlg = DLG_NONE;
        else message(C_WARN, "Couldn't check for updates", "%s", err);
        return;
    }
    app_log("update check: newest is %s", U.update.version);
    if (update_compare(U.update.version, SEEDSWAP_VERSION) <= 0) {
        message(C_ACCENT, "No update", "You have the newest version, %s.", SEEDSWAP_VERSION);
        return;
    }
    U.update_scroll = 0;
    U.dlg = DLG_UPDATE;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Update to SeedSwap %s?", U.update.version);
}

static void update_go(void) {
    char err[600] = "", path[512];
    update_path(path, sizeof(path));
    begin_progress("Updating SeedSwap");
    plat_keep_awake(true);
    bool ok = update_install(&U.update, path, https_progress, "Downloading", home_progress, err, sizeof(err));
    plat_keep_awake(false);
    if (ok) {
        snprintf(U.updated, sizeof(U.updated), "%s", U.update.version);
        app_log("updated SD:%s from %s to %s", path, SEEDSWAP_VERSION, U.updated);
        message(C_ACCENT, "Updated", "Close SeedSwap and open it again to use %s.\n\nThe old version is kept as "
                "SD:%s.bak.", U.updated, path);
    } else {
        app_log("ERROR update to %s: %s", U.update.version, err);
        message(C_BAD, "Not updated", "%s", err);
    }
}

static void home_style_download(void) {
    char name[128] = "", store_name[128] = "", publisher[96] = "", nerr[200] = "", ierr[200] = "";
    bool only = U.hs_icon_only, get_name = !only && !U.hs_name_typed, got_name = false;
    uint64_t s1 = (U.hs_id >> 56) == 0x04 ? (U.hs_id & 0x00fffffffffff000ull) | 0x0100000000000000ull : 0;
    begin_progress(get_name ? "Downloading the name and icon" : "Downloading the icon");
    if (get_name) {
        progress_cb(0.0f, "The name, from switchbrew.org");
        got_name = titleinfo_fetch_name(U.hs_id, name, sizeof(name), https_progress, "The name", nerr, sizeof(nerr));
    }
    progress_cb(get_name ? 0.5f : 0.0f, only ? "The icon, from Nintendo's US store page"
                                         : "The icon and languages, from Nintendo's US store page");
    uint8_t *jpeg = NULL;
    size_t jn = 0;
    uint32_t languages = 0;
    bool got_icon = titleinfo_fetch_icon(U.hs_id, &jpeg, &jn, store_name, sizeof(store_name), publisher,
                                         sizeof(publisher), &languages, https_progress, "The icon", ierr, sizeof(ierr));
    if (get_name && !got_name) {
        if (store_name[0]) {
            snprintf(name, sizeof(name), "%s", store_name);
            got_name = true;
        } else if (s1 && strcmp(nerr, "Stopped.") != 0 && strcmp(ierr, "Stopped.") != 0) {
            progress_cb(0.9f, "The name, from switchbrew.org");
            got_name = titleinfo_fetch_name(s1, name, sizeof(name), https_progress, "The name", nerr, sizeof(nerr));
        }
    }
    if (languages) U.hs_store_languages = languages;
    if (got_name) snprintf(U.hs_name, sizeof(U.hs_name), "%s", name);
    if (publisher[0]) snprintf(U.hs_publisher, sizeof(U.hs_publisher), "%s", publisher);
    if (got_icon) hs_icon_set(jpeg, jn, "from Nintendo's store");
    if (only) {
        if (got_icon) U.hs_status[0] = 0;
        else snprintf(U.hs_status, sizeof(U.hs_status), "No icon: %s", ierr);
        app_log("HOME icon for %016llx: %s", (unsigned long long)U.hs_id, got_icon ? "downloaded" : ierr);
        home_style_show();
        return;
    }
    if ((got_name || !get_name) && got_icon) U.hs_status[0] = 0;
    else if (got_name || !get_name) snprintf(U.hs_status, sizeof(U.hs_status), "No icon: %s", ierr);
    else if (got_icon) snprintf(U.hs_status, sizeof(U.hs_status), "No name: %s", nerr);
    else if (languages) snprintf(U.hs_status, sizeof(U.hs_status), "Only the languages: %s", nerr);
    else snprintf(U.hs_status, sizeof(U.hs_status), "Nothing downloaded: %s", nerr);
    app_log("HOME name and icon for %016llx: name %s, icon %s", (unsigned long long)U.hs_id,
            get_name && !got_name ? nerr : U.hs_name, got_icon ? "downloaded" : ierr);
    home_style_show();
}

static void home_style_type_name(void) {
    char out[128] = "";
    if (plat_keyboard("The game's name on HOME", U.hs_name[0] ? U.hs_name : U.hs_dump_name, out, sizeof(out))) {
        snprintf(U.hs_name, sizeof(U.hs_name), "%s", out);
        U.hs_name_typed = U.hs_name[0] != 0;
        U.hs_status[0] = 0;
    }
}

static bool picture_name(const char *s) {
    const char *dot = strrchr(s, '.');
    return dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png"));
}

static int cmp_entry_name(const void *a, const void *b) {
    return strcasecmp(((const VfsEntry *)a)->name, ((const VfsEntry *)b)->name);
}

static void home_style_icons_open(void) {
    char dir[160];
    snprintf(dir, sizeof(dir), "%s/" TITLEINFO_ICON_DIR_NAME, SS_ROOT);
    vfs_mkdir(VFS_SD, dir);
    free(U.icons);
    U.icons = NULL;
    U.icon_count = 0;
    VfsEntry *e = NULL;
    int c = 0;
    if (vfs_list(VFS_SD, dir, &e, &c) != 0) c = 0;
    for (int i = 0; i < c; i++)
        if (!e[i].is_dir && picture_name(e[i].name)) e[U.icon_count++] = e[i];
    if (!U.icon_count) {
        free(e);
        snprintf(U.hs_status, sizeof(U.hs_status), "No pictures in SD:%s yet. Put .jpg or .png files there.", dir);
        return;
    }
    U.icons = e;
    qsort(U.icons, (size_t)U.icon_count, sizeof(VfsEntry), cmp_entry_name);
    U.icon_sel = U.icon_top = 0;
    U.dlg = DLG_ICONS;
}

static void home_style_icon_pick(void) {
    char path[512];
    snprintf(path, sizeof(path), "%s/" TITLEINFO_ICON_DIR_NAME "/%s", SS_ROOT, U.icons[U.icon_sel].name);
    void *data = NULL;
    size_t len = 0;
    uint8_t *jpeg = NULL;
    size_t jn = 0;
    if (read_blob(VFS_SD, path, 32u * 1024 * 1024, &data, &len) && titleinfo_icon_from_image(data, len, &jpeg, &jn)) {
        hs_icon_set(jpeg, jn, U.icons[U.icon_sel].name);
        U.hs_status[0] = 0;
    } else {
        snprintf(U.hs_status, sizeof(U.hs_status), "%s could not be read as a JPEG or PNG picture.",
                 U.icons[U.icon_sel].name);
    }
    free(data);
    home_style_show();
}

static void home_offer_go(void);
static void home_offer_go_app(const NspInfo *n, int app_idx);
static void home_all_run(void);
static void app_pick_choose(void);

static int64_t home_where_reused(uint64_t app, HomeWhere w) {
    for (int i = 0; i < U.home_count; i++)
        if (U.home_installs[i].app_id == app && U.home_installs[i].where == w) return U.home_installs[i].bytes;
    return 0;
}

static void home_where_text(HomeWhere w, bool convert) {
    HomeTarget t;
    bool own = home_plan(w, &t);
    char *what = U.home_what[w], *fr = U.home_free[w], size[32];
    size_t n = sizeof(U.home_what[w]);
    fr[0] = 0;
    if (!U.home_ok[w]) {
        memcpy(what, U.home_why[w], n);
        return;
    }
    if (t.where == w && U.home_where_free[w] >= 0) {
        fmt_bytes(U.home_where_free[w], size, sizeof(size));
        snprintf(fr, sizeof(U.home_free[w]), "%s free", size);
    }
    fmt_bytes(U.home_info[w].bytes, size, sizeof(size));
    if (own)
        snprintf(what, n, "%s%s%s", convert ? "Goes into the library and runs from there." : "Runs from the library.",
                 t.where == HOME_NAND ? " A small part goes in system memory." : "",
                 !nsd_is_name(U.home_base) && file_dlc(U.home_base, U.home_info[w].app_id) ? " Without its DLC." : "");
    else
        snprintf(what, n, "The whole game, %s.%s", size,
                 t.files == HOME_FILES_LIBRARY && convert && !U.home_direct[w] ? " It goes into the library first." : "");
}

static void home_add_text(void) {
    const HomeInstall *in = &U.home;
    int gi = game_by_title(in->app_id);
    bool convert = gi < 0 || !game_has_files(&U.lib.games[gi]);
    bool direct = U.home_direct[HOME_SD] || U.home_direct[HOME_NAND];
    char ver[48], signer[420] = "";
    if (in->display_version[0]) snprintf(ver, sizeof(ver), "v%s", in->display_version);
    else snprintf(ver, sizeof(ver), "Version %u", in->version);
    if (in->signer[0]) snprintf(signer, sizeof(signer), " It starts with the signature of %s%s.", in->signer,
                                in->under_signer ? " and runs under that game's ID, so mods for it don't load" : "");
    if (in->signer[0] && in->better_signer[0])
        snprintf(signer + strlen(signer), sizeof(signer) - strlen(signer), " %s would be a better signature for it: pick "
                 "that one in Hosts (-), Signatures (Y).", in->better_signer);
    home_where_text(HOME_SD, convert);
    home_where_text(HOME_NAND, convert);
    snprintf(U.dlg_body, sizeof(U.dlg_body), "%s, with its own icon and save. It starts only while kaiHEN is running.%s%s",
             ver, signer, direct || convert ? " A big game takes a while to add." : "");
}

static void home_where_probe(void) {
    for (int w = HOME_SD; w <= HOME_NAND; w++)
        U.home_where_ok[w] = home_where_ready((HomeWhere)w, &U.home_where_free[w], U.home_where_why[w],
                                              sizeof(U.home_where_why[w]));
}

static void home_choice_check(HomeWhere w, const NspInfo *dump, int app_idx) {
    HomeTarget t, c;
    bool own = home_plan(w, &t);
    char *why = U.home_why[w];
    size_t wn = sizeof(U.home_why[w]);
    HomeInstall *in = &U.home_info[w];
    c = t;
    if (c.files == HOME_FILES_LIBRARY) {
        c.files = HOME_FILES_DUMP;
        c.stub_package = true;
    }
    bool ok = home_check(U.home_base, home_update_path(), U.keys_path, app_idx, &c, in, why, wn);
    if (ok && U.home_direct[w]) {
        in->bytes += U.home_direct_bytes;
        in->files_sd = false;
    } else if (ok && t.files == HOME_FILES_LIBRARY) {
        char exefs[SS_PATH_MAX + 80], romfs[SS_PATH_MAX + 80];
        int64_t files = dump->size;
        int gi = game_by_title(in->app_id);
        if (gi >= 0 && lib_game_files(&U.lib, gi, exefs, sizeof(exefs), romfs, sizeof(romfs)))
            vfs_stat(VFS_SD, romfs, NULL, &files);
        in->bytes += files;
        in->files_sd = false;
        int64_t room = U.home_where_free[HOME_NAND] + home_where_reused(in->app_id, HOME_NAND);
        if (U.home_where_free[HOME_NAND] >= 0 && room < in->bytes + HOME_SPARE) {
            char a[32], b[32];
            fmt_bytes(in->bytes, a, sizeof(a));
            fmt_bytes(U.home_where_free[HOME_NAND], b, sizeof(b));
            snprintf(why, wn, "The game needs %s in system memory; %s is free.", a, b);
            ok = false;
        }
    }
    if (ok && !U.home_direct[w] && (own || t.files == HOME_FILES_LIBRARY)) {
        const char *b = own ? home_nup_blocker(in->app_id)
                      : U.lib.journal_pending ? "The last switch didn't finish. Check the Log tab first." : NULL;
        int gi = game_by_title(in->app_id);
        char e2[400];
        if (!b) {
            const char *src = U.home_nup[0] ? U.home_nup : U.home_base;
            bool need = gi < 0 || !game_has_files(&U.lib.games[gi]);
            bool planned = convert_plan(&U.lib, src, home_update_path(), U.keys_path, U.home_app_idx, &U.plan, e2, sizeof(e2));
            if (planned) {
                int pi = plan_preferred_program(&U.plan, in->app_id);
                if (!need && gi >= 0) {
                    const ConvertProgram *cp = &U.plan.programs[pi];
                    need = cp->relation == VER_NEWER ||
                           (cp->program_id && cp->program_id != U.lib.games[gi].title_id) ||
                           nup_has_missing_addon(U.home_nup, &U.lib.games[gi]) ||
                           (nsd_is_name(src) && nsd_has_missing_addon(src, &U.lib.games[gi]));
                }
                if (need) {
                    int lib_i = U.plan.programs[pi].library;
                    bool in_own = lib_i >= 0 && !U.lib.games[lib_i].active && U.lib.games[lib_i].host >= 0 &&
                                  U.lib.hs.list[U.lib.games[lib_i].host].id == in->app_id;
                    if (in_own) U.lib.games[lib_i].active = true;
                    b = convert_blocker(&U.lib, &U.plan, pi, false);
                    if (in_own) U.lib.games[lib_i].active = false;
                }
            } else if (need) {
                b = e2;
            }
        }
        if (b) {
            snprintf(why, wn, "%s", b);
            ok = false;
        }
    }
    U.home_ok[w] = ok;
}

static void home_offer(void) {
    const NspInfo *n = &U.nsps[U.sel[TAB_CONVERT]];
    if (!n->inspected) nsp_inspect(&U.nsps[U.sel[TAB_CONVERT]]);
    if (!n->ok || n->kind == NSP_DLC) {
        message(C_WARN, "Not a game", "Only a base game (with or without its update) can go on HOME.");
        return;
    }
    U.home_style_first = true;
    home_offer_go();
}

static void home_offer_go(void) {
    patch_cache_clear();
    const NspInfo *n = &U.nsps[U.sel[TAB_CONVERT]];
    const NspInfo *base = n, *update = NULL;
    const char *base_path = n->path;
    char err[400];
    home_stub_drop();
    U.home_nup[0] = 0;
    if (nup_is_name(n->path) && U.home_style_first) {
        home_style_open(U.sel[TAB_CONVERT], -1);
        return;
    }
    if (nup_is_name(n->path)) {
        snprintf(U.home_nup, sizeof(U.home_nup), "%s", n->path);
        begin_progress("Reading the dump");
        NupHomeStyle style = {
            .name = U.hs_name, .name_typed = U.hs_name_typed,
            .publisher = U.hs_publisher, .icon = U.hs_icon, .icon_size = U.hs_icon_n,
            .lookup_id = U.hs_id, .store_languages = U.hs_store_languages,
        };
        if (!nupkg_build(n->path, &style, U.home_stub, sizeof(U.home_stub), home_progress, err, sizeof(err))) {
            message(C_BAD, "Can't add to HOME", "%s", err);
            return;
        }
        base_path = U.home_stub;
    } else if (!pick_dumps(n, &base, &update)) {
        if (!U.keys_path[0] || !find_base_dump(n, &base)) {
            message(C_WARN, "Base game needed", "%s is an update. Put the base game's dump on the SD card too.", n->name);
            return;
        }
        update = base == n ? NULL : n;
        base_path = base->path;
    } else base_path = base->path;
    begin_progress("Reading the dumps");
    progress_cb(-1, update ? "The base game and its update" : "The base game");
    snprintf(U.home_base, sizeof(U.home_base), "%s", base_path);
    snprintf(U.home_update, sizeof(U.home_update), "%s", update ? update->path : "");
    home_where_probe();
    home_direct_probe();
    U.app_pick_n = 0;
    U.app_pick_total = 0;
    if (!nup_is_name(base_path) && U.keys_path[0] &&
        app_pick_maybe(APP_PICK_HOME, base_path, update ? update->path : NULL)) {
        if (U.home_style_first) {
            hs_icon_clear();
            U.hs_id = 0;
            U.hs_name[0] = U.hs_publisher[0] = U.hs_status[0] = 0;
            U.hs_name_typed = false;
            U.hs_store_languages = 0;
        }
        return;
    }
    if (U.home_style_first) {
        home_style_open(U.sel[TAB_CONVERT], -1);
        return;
    }
    home_offer_go_app(n, 0);
}

static int home_update_for_app(int app_idx, char *err, size_t errn) {
    if (U.home_nup[0] || app_idx < 0 || app_idx >= U.app_pick_n || !U.app_rows[app_idx].title_id) return 0;
    if (U.app_pick_total < 2 && U.home_update[0]) return 0;
    char per_app[320];
    int pr = update_path_for_app(U.app_rows[app_idx].title_id, U.home_base, per_app, sizeof(per_app), err, errn);
    if (pr > 0) {
        snprintf(U.home_update, sizeof(U.home_update), "%s", per_app);
        return 1;
    }
    if (U.home_update[0] && strcmp(U.home_update, U.home_base)) {
        uint32_t v;
        char pe[400];
        int r = pkg_patch_for_app(U.home_update, U.app_rows[app_idx].title_id, &v, pe, sizeof(pe));
        if (r < 0) {
            if (errn) snprintf(err, errn, "Its update can't be read: %s", pe);
            return -1;
        }
        if (!r) {
            U.home_update[0] = 0;
            return pr < 0 ? -1 : 0;
        }
        return 1;
    }
    return pr < 0 ? -1 : 0;
}

static void home_style_for_app(int app_idx) {
    if (app_idx < 0 || app_idx >= U.app_pick_n || U.app_pick_total < 2) return;
    uint64_t id = U.app_rows[app_idx].title_id & ~0xfffull;
    if (U.hs_id == id) return;
    U.hs_id = id;
    hs_icon_clear();
    U.hs_name[0] = U.hs_publisher[0] = U.hs_status[0] = 0;
    U.hs_name_typed = false;
    U.hs_store_languages = 0;
}

static void home_offer_go_app(const NspInfo *n, int app_idx) {
    char err[400];
    U.home_app_idx = app_idx;
    home_style_for_app(app_idx);
    if (home_update_for_app(app_idx, err, sizeof(err)) < 0) {
        message(C_BAD, "Can't add to HOME", "%s", err);
        return;
    }
    for (int w = HOME_SD; w <= HOME_NAND; w++) home_choice_check((HomeWhere)w, n, app_idx);
    U.dlg = DLG_NONE;
    if (!U.home_ok[HOME_SD] && !U.home_ok[HOME_NAND]) {
        home_stub_drop();
        if (!strcmp(U.home_why[HOME_SD], U.home_why[HOME_NAND]))
            message(C_BAD, "Can't add to HOME", "%s", U.home_why[HOME_SD]);
        else
            message(C_BAD, "Can't add to HOME", "SD card: %s\n\nSystem memory: %s", U.home_why[HOME_SD],
                    U.home_why[HOME_NAND]);
        return;
    }
    if (!U.home_ok[HOME_SD]) app_log("HOME: not on the SD card (%s), system memory offered", U.home_why[HOME_SD]);
    U.home_where = U.home_ok[HOME_SD] ? HOME_SD : HOME_NAND;
    U.home = U.home_info[U.home_where];
    U.home_ours = home_is_ours(U.home.app_id);
    U.act = ACT_HOME_ADD;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Add %s to HOME?", U.home.name);
    home_add_text();
}

static bool home_added_title(uint64_t id) {
    uint64_t base = nsp_base_id(id);
    for (int i = 0; i < U.home_count; i++)
        if (nsp_base_id(U.home_installs[i].app_id) == base) return true;
    return false;
}

static int dump_app_count(NspInfo *n) { return nsp_app_ids(n, U.keys_path); }

static bool dump_unread(const NspInfo *n) {
    return !n->inspected || (!n->app_ids_tried && (n->cnmts > 1 || n->with_update || strstr(n->container, ".xc")));
}

static bool dump_all_added(NspInfo *n) {
    int count = dump_app_count(n);
    if (count > 0) {
        for (int i = 0; i < count; i++)
            if (!home_added_title(n->app_ids[i])) return false;
        return true;
    }
    return n->title_id && home_added_title(n->title_id);
}

static bool dump_some_added(NspInfo *n) {
    int count = dump_app_count(n);
    if (count <= 1) return false;
    bool any = false, all = true;
    for (int i = 0; i < count; i++) {
        bool added = home_added_title(n->app_ids[i]);
        any |= added;
        all &= added;
    }
    return any && !all;
}

static void usb_delete(const char *path);
static void usb_kept(void);
static bool usb_drop(const char *path);

static void home_add_dispatch(HomeWhere w) {
    HomeTarget t;
    if (home_plan(w, &t)) home_add_ownhost(&t);
    else if (U.home_direct[w]) home_add_direct(w);
    else home_add_full(&t);
}

static const NspInfo *home_base_nsp(void) {
    for (int i = 0; i < U.nsp_count; i++)
        if (!strcmp(U.nsps[i].path, U.home_base)) return &U.nsps[i];
    static NspInfo missing;
    if (U.sel[TAB_CONVERT] >= 0 && U.sel[TAB_CONVERT] < U.nsp_count) return &U.nsps[U.sel[TAB_CONVERT]];
    return &missing;
}

static const char *home_queue_name_for(int app_idx) {
    return app_idx >= 0 && app_idx < U.app_pick_n && U.app_rows[app_idx].name[0] ? U.app_rows[app_idx].name : "Game";
}

static bool app_rows_added(void) {
    if (U.app_pick_total < 2) return true;
    bool all = U.app_pick_total == U.app_pick_n;
    for (int i = 0; i < U.app_pick_n; i++) all &= home_added_title(U.app_rows[i].title_id);
    return all;
}

static void home_results_limit(void) {
    char line[200];
    if (U.app_pick_total <= U.app_pick_n) return;
    snprintf(line, sizeof(line), "This dump holds %d games. Only the first %d can be added.\n", U.app_pick_total,
             U.app_pick_n);
    list_append(U.home_results, sizeof(U.home_results), line);
}

static bool home_all_space_ok(void) {
    int64_t sum_sd = 0, sum_nand = 0;
    HomeWhere usb_where = U.app_pick_usb_item.where == HOME_NAND ? HOME_NAND : HOME_SD;
    home_where_probe();
    for (int qi = 0; qi < U.home_queue_n; qi++) {
        const NspInfo *n = home_base_nsp();
        int app_idx = U.home_queue[qi];
        U.home_app_idx = app_idx;
        char ue[400];
        if (home_update_for_app(app_idx, ue, sizeof(ue)) < 0)
            app_log("HOME: %s", ue);
        for (HomeWhere w = HOME_SD; w <= HOME_NAND; w++) {
            if (U.home_all_usb && w != usb_where) continue;
            home_choice_check(w, n, app_idx);
        }
        HomeWhere w = U.home_all_usb ? usb_where : U.home_ok[HOME_SD] ? HOME_SD : U.home_ok[HOME_NAND] ? HOME_NAND : HOME_SD;
        if (!U.home_ok[w]) continue;
        HomeTarget t;
        HomeWhere target = home_plan(w, &t) ? t.where : w;
        if (target == HOME_SD) sum_sd += U.home_info[w].bytes;
        else sum_nand += U.home_info[w].bytes;
    }
    app_log("HOME: bundle of %d games needs %lld bytes on SD and %lld on system memory", U.home_queue_n,
            (long long)sum_sd, (long long)sum_nand);
    if ((U.home_where_free[HOME_SD] >= 0 && sum_sd > U.home_where_free[HOME_SD]) ||
        (U.home_where_free[HOME_NAND] >= 0 && sum_nand > U.home_where_free[HOME_NAND])) {
        char need[32], free_txt[32], body[400] = "";
        if (U.home_where_free[HOME_SD] >= 0 && sum_sd > U.home_where_free[HOME_SD]) {
            fmt_bytes(sum_sd, need, sizeof(need));
            fmt_bytes(U.home_where_free[HOME_SD], free_txt, sizeof(free_txt));
            snprintf(body + strlen(body), sizeof(body) - strlen(body), "The SD card needs %s; %s is free.", need, free_txt);
        }
        if (U.home_where_free[HOME_NAND] >= 0 && sum_nand > U.home_where_free[HOME_NAND]) {
            fmt_bytes(sum_nand, need, sizeof(need));
            fmt_bytes(U.home_where_free[HOME_NAND], free_txt, sizeof(free_txt));
            snprintf(body + strlen(body), sizeof(body) - strlen(body), "%sSystem memory needs %s; %s is free.",
                     body[0] ? "\n" : "", need, free_txt);
        }
        bool usb = U.home_all_usb;
        U.app_pick_usb = false;
        U.home_all_usb = false;
        message(C_WARN, "Not enough free space", "The %d games don't fit:\n%s\n\nNothing was added. Pick them one "
                "at a time, or free up space first.", U.home_queue_n, body);
        if (usb) usb_kept();
        return false;
    }
    return true;
}

static void home_all_run(void) {
    char updates[APP_PICK_MAX][320];
    int nu = 0, n_ok = 0;
    HomeWhere w = U.app_pick_usb_item.where == HOME_NAND ? HOME_NAND : HOME_SD;
    if (!home_all_space_ok()) return;
    U.home_results[0] = 0;
    for (int qi = 0; qi < U.home_queue_n; qi++) {
        int app_idx = U.home_queue[qi];
        char why[400] = "", line[420];
        U.home_app_idx = app_idx;
        home_where_probe();
        bool ok = home_update_for_app(app_idx, why, sizeof(why)) >= 0;
        if (ok) {
            home_choice_check(w, home_base_nsp(), app_idx);
            ok = U.home_ok[w];
            if (!ok) snprintf(why, sizeof(why), "%s", U.home_why[w]);
        }
        if (ok) {
            bool seen = !U.home_update[0] || !strcmp(U.home_update, U.home_base);
            for (int k = 0; k < nu; k++) seen |= !strcmp(updates[k], U.home_update);
            if (!seen && nu < APP_PICK_MAX) snprintf(updates[nu++], sizeof(updates[0]), "%s", U.home_update);
            U.home_where = w;
            U.home = U.home_info[w];
            U.home_ours = home_is_ours(U.home.app_id);
            uint64_t app = U.home.app_id;
            home_style_for_app(app_idx);
            home_add_dispatch(w);
            ok = U.dlg_color != C_BAD;
            if (!ok) snprintf(why, sizeof(why), "%.*s", (int)strcspn(U.dlg_body, "\n"), U.dlg_body);
            reload();
            ok = ok && home_added_title(app);
        }
        n_ok += ok;
        bool no_dlc = ok && file_dlc_left(U.home_base, U.home_info[w].app_id);
        if (ok) snprintf(line, sizeof(line), "%s: on HOME%s.\n", home_queue_name_for(app_idx), no_dlc ? ", without all its DLC" : "");
        else snprintf(line, sizeof(line), "%.100s: not added. %.300s\n", home_queue_name_for(app_idx), why);
        list_append(U.home_results, sizeof(U.home_results), line);
    }
    bool all = n_ok == U.home_queue_n && app_rows_added();
    home_results_limit();
    size_t end = strlen(U.home_results);
    if (end && U.home_results[end - 1] == '\n') U.home_results[end - 1] = 0;
    bool keep = !all || file_any_dlc_left(U.app_pick_usb_item.path);
    if (!keep) usb_delete(U.app_pick_usb_item.path);
    if (all) {
        for (int k = 0; k < nu; k++)
            if (path_update_only(updates[k]) && usb_drop(updates[k])) usb_delete(updates[k]);
        reload();
    }
    message(!keep ? C_ACCENT : n_ok ? C_WARN : C_BAD, all ? "Added to HOME" : "Some games not added", "%s", U.home_results);
    if (keep) usb_kept();
    U.app_pick_usb = false;
    U.home_all_usb = false;
}

static int home_base_nsp_index(void) {
    for (int i = 0; i < U.nsp_count; i++)
        if (!strcmp(U.nsps[i].path, U.home_base)) return i;
    return U.sel[TAB_CONVERT] >= 0 && U.sel[TAB_CONVERT] < U.nsp_count ? U.sel[TAB_CONVERT] : 0;
}

static void home_queue_finish(void) {
    U.home_queue_active = false;
    U.home_queue_in_style = false;
    U.home_queue_waiting = false;
    bool truncated = U.app_pick_total > U.app_pick_n;
    home_results_limit();
    bool all_done = U.home_ok_n == U.home_queue_n && !truncated;
    message(all_done ? C_ACCENT : U.home_ok_n ? C_WARN : C_BAD, all_done ? "Added to HOME" : "Some games not added",
            "%s", U.home_results);
}

static void home_queue_record_dispatch(void) {
    char line[420];
    if (U.home_queue_pending_ok) {
        U.home_ok_n++;
        snprintf(line, sizeof(line), "%s: on HOME.\n", U.home_queue_name);
    } else if (U.home_queue_pending_why[0])
        snprintf(line, sizeof(line), "%s: not added (%s).\n", U.home_queue_name, U.home_queue_pending_why);
    else
        snprintf(line, sizeof(line), "%s: not added.\n", U.home_queue_name);
    list_append(U.home_results, sizeof(U.home_results), line);
}

static void home_queue_next(void) {
    if (!U.home_queue_active || U.home_queue_i >= U.home_queue_n) {
        home_queue_finish();
        return;
    }
    int app_idx = U.home_queue[U.home_queue_i++];
    U.home_app_idx = app_idx;
    const NspInfo *n = home_base_nsp();
    home_where_probe();
    char ue[400];
    if (home_update_for_app(app_idx, ue, sizeof(ue)) < 0) {
        char line[260];
        snprintf(line, sizeof(line), "%s: not added (%s).\n", home_queue_name_for(app_idx), ue);
        list_append(U.home_results, sizeof(U.home_results), line);
        home_queue_next();
        return;
    }
    for (HomeWhere w = HOME_SD; w <= HOME_NAND; w++) home_choice_check(w, n, app_idx);
    if (!U.home_ok[HOME_SD] && !U.home_ok[HOME_NAND]) {
        char line[260];
        snprintf(line, sizeof(line), "%s: not added (%s).\n", home_queue_name_for(app_idx), U.home_why[HOME_SD]);
        list_append(U.home_results, sizeof(U.home_results), line);
        home_queue_next();
        return;
    }
    snprintf(U.home_queue_name, sizeof(U.home_queue_name), "%s", home_queue_name_for(app_idx));
    U.home_queue_app = app_idx < U.app_pick_n ? U.app_rows[app_idx].title_id : 0;
    U.home_queue_in_style = true;
    U.home_queue_waiting = false;
    home_style_open(home_base_nsp_index(), app_idx);
}

static void home_queue_skip(void) {
    if (!U.home_queue_active || U.home_queue_i == 0) return;
    int app_idx = U.home_queue[U.home_queue_i - 1];
    char line[260];
    snprintf(line, sizeof(line), "%s: skipped.\n", home_queue_name_for(app_idx));
    list_append(U.home_results, sizeof(U.home_results), line);
    U.home_queue_in_style = false;
    U.home_queue_waiting = false;
    home_queue_next();
}

static void home_queue_start(void) {
    U.home_queue_i = 0;
    U.home_ok_n = 0;
    U.home_results[0] = 0;
    U.home_queue_active = true;
    U.home_queue_in_style = false;
    U.home_queue_waiting = false;
    if (!home_all_space_ok()) {
        U.home_queue_active = false;
        return;
    }
    home_queue_next();
}

static void home_add_open(void) {
    U.home_pick_count = 0;
    int unread = 0;
    for (int i = 0; i < U.nsp_count; i++) {
        const NspInfo *n = &U.nsps[i];
        unread += dump_unread(n);
    }
    if (unread > 4) begin_progress("Reading the dumps");
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < U.nsp_count && U.home_pick_count < U.nsp_room; i++) {
            NspInfo *n = &U.nsps[i];
            if (unread > 4 && !pass) progress_cb((float)i / (float)U.nsp_count, n->file);
            if (!n->inspected) nsp_inspect(n);
            if (!n->ok || n->kind == NSP_DLC) continue;
            bool added = dump_all_added(n);
            if (added != (pass == 1)) continue;
            U.home_pick[U.home_pick_count] = i;
            U.home_pick_added[U.home_pick_count] = added;
            U.home_pick_partial[U.home_pick_count] = dump_some_added(n);
            U.home_pick_count++;
        }
    if (!U.home_pick_count) {
        message(C_WARN, "No games to add", "Put a game dump (.nsp, .xci, .nup or .nsd) on the SD card first.");
        return;
    }
    U.home_pick_sel = U.home_pick_top = 0;
    U.dlg = DLG_HOME_PICK;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Add a game to HOME");
}

static void usb_game_resume(void);

static void app_pick_choose(void) {
    int sel = U.app_sel;
    bool usb = U.app_pick_usb;
    patch_cache_clear();
    U.dlg = DLG_NONE;
    if (U.app_pick_ctx == APP_PICK_CONVERT) {
        U.conv_queue_n = 0;
        if (!sel) {
            for (int i = 0; i < U.app_pick_n; i++) U.conv_queue[U.conv_queue_n++] = i;
        } else if (sel - 1 < U.app_pick_n) {
            U.conv_queue[U.conv_queue_n++] = sel - 1;
        }
        U.conv_queue_i = 0;
        U.conv_queue_active = U.conv_queue_n > 0;
        U.conv_failures[0] = 0;
        U.conv_successes[0] = 0;
        U.conv_success_n = 0;
        convert_queue_next();
        return;
    }
    if (!sel) {
        U.home_queue_n = 0;
        for (int i = 0; i < U.app_pick_n; i++)
            if (!home_added_title(U.app_rows[i].title_id)) U.home_queue[U.home_queue_n++] = i;
        bool again = !U.home_queue_n;
        for (int i = 0; again && i < U.app_pick_n; i++) U.home_queue[U.home_queue_n++] = i;
        U.home_all_usb = usb;
        if (usb) home_all_run();
        else home_queue_start();
        return;
    }
    U.home_app_idx = sel - 1;
    if (U.home_style_first && !usb) {
        home_style_open(U.sel[TAB_CONVERT], sel - 1);
        return;
    }
    home_offer_go_app(home_base_nsp(), sel - 1);
    if (usb) usb_game_resume();
}

static void home_dlc_find(void) {
    const HomeInstall *h = &U.home;
    bool code_only = home_code_only(h);
    int gi = game_by_title(h->app_id), unread = 0;
    const Game *g = gi >= 0 ? &U.lib.games[gi] : NULL;
    for (int i = 0; i < U.nsp_count; i++) unread += dump_unread(&U.nsps[i]);
    if (unread > 4) begin_progress("Reading the dumps");
    U.home_dlc_n = 0;
    for (int i = 0; i < U.nsp_count; i++) {
        NspInfo *n = &U.nsps[i];
        if (unread > 4 && dump_unread(n)) progress_cb((float)i / (float)U.nsp_count, n->file);
        if (!n->inspected) nsp_inspect(n);
        bool base_ok = dlc_for_game(nsp_base_id(n->title_id), h->app_id);
        if ((!code_only || nsd_is_name(n->path)) && n->ok && n->kind != NSP_DLC && file_dlc_left(n->path, h->app_id)) {
            U.home_dlc[U.home_dlc_n++] = i;
            continue;
        }
        if (!n->ok || n->kind != NSP_DLC || !base_ok) continue;
        if (code_only ? !g || lib_has_file_dlc(g, n->path, n->title_id)
                      : (nup_is_name(n->path) && h->app_id >> 56 != 0x04) || home_dlc_has(h->app_id, n->title_id))
            continue;
        U.home_dlc[U.home_dlc_n++] = i;
    }
    if (unread > 4) U.dlg = DLG_NONE;
}

static void home_dlc_offer(void) {
    const HomeInstall *h = &U.home;
    char err[400];
    if (!U.home_dlc_n) {
        message(C_INFO, "No DLC to add", "There's no DLC for %s on the SD card that it doesn't have yet. Put its DLC "
                "dumps in SD:%s.", h->name, NSP_DIR);
        return;
    }
    bool keys = false;
    for (int i = 0; i < U.home_dlc_n; i++) {
        const char *path = U.nsps[U.home_dlc[i]].path;
        keys |= !nup_is_name(path) && !(home_code_only(h) && nsd_is_name(path));
    }
    if (keys && !U.keys_path[0]) {
        message(C_WARN, "prod.keys is missing", "Put your console's prod.keys at SD:/switch/prod.keys.");
        return;
    }
    if (home_code_only(h)) {
        int gi = game_by_title(h->app_id);
        const char *why = gi < 0 ? "The game isn't in the library." : lib_dlc_blocker(&U.lib, gi);
        if (why) {
            message(C_WARN, "Not possible right now", "%s", why);
            return;
        }
        snprintf(U.dlg_body, sizeof(U.dlg_body), "Adds %s to its library copy, which it runs from. You can remove it "
                 "again in the Convert tab.", U.home_dlc_n == 1 ? U.nsps[U.home_dlc[0]].name : "its DLC on the SD card");
    } else {
        const char **paths = U.nsp_paths;
        for (int i = 0; i < U.home_dlc_n; i++) paths[i] = U.nsps[U.home_dlc[i]].path;
        HomeDlcInfo in;
        begin_progress("Reading the DLC");
        progress_cb(-1, h->name);
        int r = home_dlc_add(h->app_id, paths, U.home_dlc_n, U.keys_path, true, NULL, &in, err, sizeof(err));
        char newer[200];
        dlc_needs_text(&in, newer, sizeof(newer));
        if (r < 0) {
            message(C_BAD, "Can't add DLC", "%s", err);
            return;
        }
        if (!r) {
            if (in.left_out) message(C_WARN, "No DLC to add", "%s", newer);
            else message(C_INFO, "No DLC to add", "%s already has the DLC in these dumps.", h->name);
            return;
        }
        char size[32];
        fmt_bytes(in.bytes, size, sizeof(size));
        if (in.beside)
            snprintf(U.dlg_body, sizeof(U.dlg_body), "Adds %d DLC (%s) to the game on HOME. Its files go in kaiHEN's "
                     "folder on the SD card. Removing the game from HOME removes it too.%s%s", r, size,
                     newer[0] ? "\n\nLeft out: " : "", newer);
        else
            snprintf(U.dlg_body, sizeof(U.dlg_body), "Installs %d DLC (%s) %s, with the game. Removing the game from HOME "
                     "removes it too.%s%s", r, size, home_where_name(h->where), newer[0] ? "\n\nLeft out: " : "", newer);
    }
    U.act = ACT_HOME_DLC;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Add DLC to %s?", h->name);
}

static void home_clean_open(void) {
    uint64_t app = U.home.app_id;
    int gi = game_by_title(app);
    bool code_only = home_code_only(&U.home);
    int64_t dumps_bytes = 0, lib_bytes = 0;
    U.del_n = 0;
    U.del_dlc = false;
    U.del_lib = false;
    U.del_lib_game = -1;
    for (int i = 0; i < U.nsp_count; i++) {
        NspInfo *n = &U.nsps[i];
        if (!n->inspected) nsp_inspect(n);
        if (!n->ok) continue;
        bool base_ok = n->kind == NSP_DLC ? dlc_for_game(nsp_base_id(n->title_id), app)
                                          : nsp_base_id(n->title_id) == app;
        if (!base_ok) continue;
        bool take = false;
        if (n->kind == NSP_BASE)
            take = code_only && !nsd_is_name(n->path) ? !file_dlc(n->path, app) : !file_dlc_left(n->path, app);
        else if (n->kind == NSP_UPDATE) {
            int64_t v = version_code_from_text(n->version);
            take = v >= 0 && (uint64_t)v <= U.home.version;
        } else if (n->kind == NSP_DLC) {
            take = code_only ? gi >= 0 && lib_has_file_dlc(&U.lib.games[gi], n->path, n->title_id) : home_dlc_has(app, n->title_id);
        }
        if (!take) continue;
        bool d = false;
        int64_t sz = 0;
        if (vfs_stat(VFS_SD, n->path, &d, &sz) != 0 || d || !del_add(n->path)) continue;
        dumps_bytes += sz;
    }
    bool lib_blocked = !code_only && gi >= 0 && lib_delete_blocker(&U.lib, gi) != NULL;
    if (!code_only && gi >= 0 && !lib_blocked) {
        int64_t save_bytes = 0;
        lib_delete_sizes(&U.lib, gi, &lib_bytes, &save_bytes);
        U.del_lib = lib_bytes > 0;
        U.del_lib_game = gi;
    }
    if (!U.del_n && !U.del_lib) {
        message(C_INFO, "Nothing to delete", (code_only || lib_blocked)
                ? "Its dump files are already gone. Its library copy is still needed, so it stays."
                : "Its dump files are already gone, and it has no library copy to delete.");
        return;
    }
    char dumps[32], lib[32];
    fmt_bytes(dumps_bytes, dumps, sizeof(dumps));
    fmt_bytes(lib_bytes, lib, sizeof(lib));
    U.del_bytes = dumps_bytes + lib_bytes;
    U.act = ACT_HOME_CLEAN;
    U.dlg = DLG_CONFIRM;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Delete the leftover files?");
    if (U.del_n && U.del_lib)
        snprintf(U.dlg_body, sizeof(U.dlg_body), "This deletes %d dump file%s (%s) and the library copy (%s) that this "
                 "HOME install doesn't need. The game stays on HOME, and its save stays.", U.del_n,
                 U.del_n == 1 ? "" : "s", dumps, lib);
    else if (U.del_n)
        snprintf(U.dlg_body, sizeof(U.dlg_body), "This deletes %d dump file%s (%s). Its library copy is still needed, "
                 "so it stays. The game stays on HOME, and its save stays.", U.del_n, U.del_n == 1 ? "" : "s", dumps);
    else
        snprintf(U.dlg_body, sizeof(U.dlg_body), "This deletes the library copy (%s) that this HOME install doesn't "
                 "need. The game stays on HOME, and its save stays.", lib);
    snprintf(U.dlg_body + strlen(U.dlg_body), sizeof(U.dlg_body) - strlen(U.dlg_body),
             "\n\nKeep the dump if you might reinstall or update the game later.");
}

static void home_choose(void) {
    if (U.sel[TAB_HOME] >= U.home_count) {
        home_add_open();
        return;
    }
    U.home = U.home_installs[U.sel[TAB_HOME]];
    U.home_nup[0] = 0;
    home_dlc_find();
    U.home_action_sel = 0;
    U.dlg = DLG_HOME_ACTION;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "%s", U.home.name);
}

static void home_icon_open(void) {
    hs_icon_clear();
    img_free(&U.hs_dump_preview);
    U.hs_has_dump_icon = false;
    U.hs_app = U.home.app_id;
    U.hs_sel = 0;
    U.hs_icon_only = true;
    U.hs_id = U.home.app_id & ~0xfffull;
    U.hs_name[0] = U.hs_publisher[0] = U.hs_status[0] = 0;
    U.hs_name_typed = false;
    U.hs_store_languages = 0;
    snprintf(U.hs_dump_name, sizeof(U.hs_dump_name), "%s", U.home.name);
    home_style_show();
}

static void home_icon_go(void) {
    char err[400];
    if (U.hs_icon && !titleinfo_icon_fit(&U.hs_icon, &U.hs_icon_n, HOME_ICON_MAX)) {
        snprintf(U.hs_status, sizeof(U.hs_status), "The icon is over %u KB even saved smaller. Pick another.",
                 HOME_ICON_MAX / 1024);
        return;
    }
    bool chosen = U.hs_icon != NULL;
    begin_progress("Changing the icon");
    progress_cb(-1, U.home.name);
    int r = home_set_icon(U.hs_app, U.keys_path, U.hs_icon, U.hs_icon_n, err, sizeof(err));
    hs_icon_clear();
    U.hs_app = 0;
    reload();
    if (r < 0) message(C_BAD, "Icon not changed", "%s", err);
    else if (!r) message(C_ACCENT, "Nothing to change", "%s already has the icon it was added with.", U.home.name);
    else if (chosen) message(C_ACCENT, "Icon changed", "%s has its new icon on HOME.", U.home.name);
    else message(C_ACCENT, "Icon changed", "%s has the icon it was added with again.", U.home.name);
}

static void draw_home(void) {
    const int rowh = 88, per = LIST_H / rowh;
    int rows = U.home_count + 1;
    ensure_visible(TAB_HOME, rows, per);
    Rect area = {LEFT_X, LIST_Y, LEFT_W, per * rowh};
    list_rows(area, rowh, U.scroll[TAB_HOME], rows, per, U.sel[TAB_HOME]);
    for (int k = 0; k < per && U.scroll[TAB_HOME] + k < rows; k++) {
        int i = U.scroll[TAB_HOME] + k;
        Rect r = {area.x, area.y + k * rowh, area.w, rowh};
        if (i == U.home_count) {
            gfx_round((Rect){r.x + 14, r.y + 12, 64, 64}, 12, tint(C_ACCENT, 38));
            gfx_fill((Rect){r.x + 42, r.y + 27, 8, 34}, C_ACCENT);
            gfx_fill((Rect){r.x + 29, r.y + 40, 34, 8}, C_ACCENT);
            gfx_text(FONT_BODY_BOLD, r.x + 94, r.y + 16, C_TEXT, "Add a game to HOME");
            gfx_text(FONT_SMALL, r.x + 94, r.y + 46, C_DIM, "Pick a dump on the SD card");
            continue;
        }
        const HomeInstall *h = &U.home_installs[i];
        int gi = game_by_title(h->app_id);
        if (gi >= 0) game_icon(&U.lib.games[gi], (Rect){r.x + 14, r.y + 12, 64, 64}, false);
        else if (U.home_icons && i < U.home_icons_cap && U.home_icons[i].px)
            gfx_image(&U.home_icons[i], (Rect){r.x + 14, r.y + 12, 64, 64}, 10, 255);
        else {
            gfx_round((Rect){r.x + 14, r.y + 12, 64, 64}, 12, tint(C_ACCENT, 28));
            char ini[4];
            initials(h->name, ini);
            text_center(FONT_HERO, (Rect){r.x + 14, r.y + 12, 64, 64}, C_TEXT, ini);
        }
        const char *ver = h->display_version[0] ? h->display_version
                          : gi >= 0 && U.lib.games[gi].version[0] ? U.lib.games[gi].version : "version ?";
        char sub[200];
        snprintf(sub, sizeof(sub), "%s%s%s", ver, h->signer[0] ? "  |  " : "", h->signer[0] ? h->signer : "");
        gfx_text_ellipsis(FONT_BODY_BOLD, r.x + 94, r.y + 14, r.w - 112, C_TEXT, h->name[0] ? h->name : "Unnamed");
        gfx_text_ellipsis(FONT_SMALL, r.x + 94, r.y + 48, r.w - 112, h->complete ? C_DIM : C_BAD,
                          h->complete ? sub : "Its install didn't finish");
    }
    scrollbar(area, U.scroll[TAB_HOME], rows, per);

    Rect d = {RIGHT_X, LIST_Y, RIGHT_W, LIST_H - 8};
    panel(d);
    int x = d.x + 20, y = d.y + 20, w = d.w - 40;
    if (U.sel[TAB_HOME] >= U.home_count) {
        gfx_text(FONT_TITLE, x, y, C_TEXT, "HOME");
        gfx_text_wrap(FONT_BODY, x, y + 54, w, 6, C_DIM, "Games SeedSwap put on the HOME menu.");
        return;
    }
    const HomeInstall *h = &U.home_installs[U.sel[TAB_HOME]];
    y += gfx_text_wrap(FONT_TITLE, x, y, w, 2, C_TEXT, h->name);
    int gi = game_by_title(h->app_id);
    const char *ver = h->display_version[0] ? h->display_version
                      : gi >= 0 && U.lib.games[gi].version[0] ? U.lib.games[gi].version : "";
    char v[200];
    if (ver[0]) snprintf(v, sizeof(v), "%s (version %u)", ver, h->version);
    else snprintf(v, sizeof(v), "version %u", h->version);
    info_row(x, y + 8, w, "Version", v, C_TEXT);
    y += INFO_H;
    snprintf(v, sizeof(v), "%016llX", (unsigned long long)h->app_id);
    info_row(x, y, w, "Title ID", v, C_DIM);
    y += INFO_H;
    snprintf(v, sizeof(v), "%d file%s", h->contents, h->contents == 1 ? "" : "s");
    info_row(x, y, w, "Contents", v, C_TEXT);
    y += INFO_H;
    info_row(x, y, w, "Installed in", h->where == HOME_NAND
             ? home_code_only(h) ? "System memory, files on SD card" : "System memory" : "SD card", C_TEXT);
    y += INFO_H;
    int dlc = home_code_only(h) ? gi >= 0 ? dlc_count(&U.lib.games[gi]) : 0 : h->dlc;
    if (dlc) {
        snprintf(v, sizeof(v), "%d", dlc);
        info_row(x, y, w, "DLC", v, C_TEXT);
        y += INFO_H;
    }
    if (h->signer[0]) {
        info_row(x, y, w, "Signature", h->signer, C_TEXT);
        y += INFO_H;
    }
    if (!h->complete)
        gfx_text_wrap(FONT_BODY, x, y + 14, w, 4, C_BAD, "Its install didn't finish. Remove it from HOME, then add it "
                                                         "again.");
}

static void convert_dlc(const DlcPlace *p) {
    NspInfo *n = &U.nsps[U.sel[TAB_CONVERT]];
    int gi = p->game;
    if (p->home) {
        U.home = U.home_installs[home_whole(p->home)];
        if (home_dlc_has(U.home.app_id, n->title_id)) {
            message(C_INFO, "Already added", "%s has this DLC on HOME. Removing the game from HOME removes it too.",
                    U.home.name);
            return;
        }
        U.home_dlc_n = 0;
        U.home_dlc[U.home_dlc_n++] = U.sel[TAB_CONVERT];
        home_dlc_offer();
        return;
    }
    Game *g = &U.lib.games[gi];
    const char *why = lib_dlc_blocker(&U.lib, gi);
    if (why) { message(C_WARN, "Not possible right now", "%s", why); return; }
    U.act_arg = gi;
    snprintf(U.act_path, sizeof(U.act_path), "%s", n->path);
    U.dlg = DLG_CONFIRM;
    if (lib_has_file_dlc(g, n->path, n->title_id)) {
        if (!g->dlc_removable) {
            message(C_INFO, "Already added", "%s is part of %s and can't be removed here: there's no copy of the game "
                    "without it on the SD card.", n->name, g->name);
            return;
        }
        U.act = ACT_DLC_REMOVE;
        U.dlg_color = C_WARN;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Remove DLC from %s?", g->name);
        if (dlc_count(g) > 3)
            snprintf(U.dlg_body, sizeof(U.dlg_body), "This removes all of %s's DLC (%d add-ons). Your save isn't touched.",
                     g->name, dlc_count(g));
        else
            snprintf(U.dlg_body, sizeof(U.dlg_body), "This removes all of %s's DLC (%s). Your save isn't touched.", g->name,
                     g->dlc_names[0] ? g->dlc_names : n->name);
        return;
    }
    if (!U.keys_path[0] && !nup_is_name(n->path) && !nsd_is_name(n->path)) {
        U.dlg = DLG_NONE;
        message(C_WARN, "prod.keys is missing", "Put your console's prod.keys at SD:/switch/prod.keys.");
        return;
    }
    U.act = ACT_DLC_ADD;
    U.dlg_color = C_ACCENT;
    U.dlc_all = false;
    U.dlc_all_n = 0;
    for (int i = 0; i < U.nsp_count; i++)
        if (U.nsps[i].kind == NSP_DLC && nsp_base_id(U.nsps[i].title_id) == nsp_base_id(n->title_id) &&
            !lib_has_file_dlc(g, U.nsps[i].path, U.nsps[i].title_id))
            U.dlc_all_n++;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Add DLC to %s?", g->name);
    snprintf(U.dlg_body, sizeof(U.dlg_body), "%s will be added to %s. You can remove it again later.", n->name, g->name);
    if (U.dlc_all_n > 1)
        snprintf(U.dlg_body + strlen(U.dlg_body), sizeof(U.dlg_body) - strlen(U.dlg_body),
                 "\n\nOr press X to add all %d of its DLC on the SD card at once.", U.dlc_all_n);
    if (g->host >= 0)
        snprintf(U.dlg_body + strlen(U.dlg_body), sizeof(U.dlg_body) - strlen(U.dlg_body),
                 "\n\nDon't do this while its host game is running.");
}

static void convert_activate(void) {
    NspInfo *n = &U.nsps[U.sel[TAB_CONVERT]];
    if (!n->inspected) nsp_inspect(n);
    if (n->kind != NSP_DLC) {
        if (!n->ok) { message(C_BAD, "The dump cannot be used", "%s: %s", n->file, n->err); return; }
        convert_dumps(n);
        return;
    }
    if (!n->ok) { message(C_BAD, "The dump cannot be used", "%s: %s", n->file, n->err); return; }
    dlc_places(n);
    if (!U.place_n) {
        message(C_WARN, "Game not in the library", "Add the game (%016llX) to the library first.",
                (unsigned long long)nsp_base_id(n->title_id));
        return;
    }
    if (U.place_n == 1) {
        convert_dlc(&U.places[0]);
        return;
    }
    U.place_sel = U.place_top = 0;
    for (int i = U.place_n - 1; i >= 0; i--)
        if (!dlc_place_has(&U.places[i], n->title_id)) U.place_sel = i;
    U.dlg = DLG_DLC_PICK;
    U.dlg_color = C_ACCENT;
    snprintf(U.dlg_title, sizeof(U.dlg_title), "Which game is this DLC for?");
}

static void draw_saves(void) {
    Library *L = &U.lib;
    Rect c = {LEFT_X, LIST_Y, LEFT_W, LIST_H - 8};
    panel(c);
    int x = c.x + 20, w = c.w - 40, y = c.y + 20;
    char v[160], b[32];
    snprintf(v, sizeof(v), "%s save", lib_host(L)->name);
    gfx_text_ellipsis(FONT_TITLE, x, y, w, C_TEXT, v);
    y += 50;
    info_row(x, y, w, "Play user", L->play_user_set ? L->play_user_name : "Not chosen (press Y)",
             L->play_user_set ? C_TEXT : C_WARN);
    y += INFO_H;
    if (L->play_user_set)
        snprintf(v, sizeof(v), "%.8s\xe2\x80\xa6%s", L->play_user_hex, L->play_user_hex + 24);
    else snprintf(v, sizeof(v), "-");
    info_row(x, y, w, "User ID", v, C_DIM);
    y += INFO_H;
    if (!L->play_user_has_save) snprintf(v, sizeof(v), "No save yet");
    else if (!L->current_save_ok) snprintf(v, sizeof(v), "Could not read it");
    else {
        fmt_bytes(L->current_save.bytes, b, sizeof(b));
        snprintf(v, sizeof(v), "%d file%s, %s", L->current_save.files, L->current_save.files == 1 ? "" : "s", b);
    }
    info_row(x, y, w, "Now holds", v, L->current_save_ok ? C_TEXT : C_WARN);
    y += INFO_H;
    int a = lib_active(L);
    info_row(x, y, w, "Belongs to", a >= 0 ? L->games[a].name : "-", C_TEXT);
    y += INFO_H + 18;
    gfx_text(FONT_BODY_BOLD, x, y, C_TEXT, "Kept game saves");
    y += 38;
    int shown = 0;
    for (int i = 0; i < L->count && y < c.y + c.h - 120; i++) {
        const Game *g = &L->games[i];
        if (!g->slot) continue;
        fmt_bytes(g->slot_stats.bytes, b, sizeof(b));
        snprintf(v, sizeof(v), "%d file%s, %s", g->slot_stats.files, g->slot_stats.files == 1 ? "" : "s", b);
        int vw = gfx_text_width(FONT_SMALL, v);
        gfx_circle(x + 5, y + 15, 4, C_ACCENT);
        gfx_text_ellipsis(FONT_BODY, x + 20, y, w - 20 - vw - 16, C_TEXT, g->name);
        gfx_text(FONT_SMALL, x + w - vw, y + 3, C_DIM, v);
        y += 34;
        shown++;
    }
    if (!shown) gfx_text(FONT_SMALL, x, y, C_DIM, "None yet.");
    if (!L->play_user_set)
        notice_bottom(c.x + 20, c.y + c.h - 20, c.w - 40, C_WARN, NULL, "Press Y to choose who plays.");

    Rect d = {RIGHT_X, LIST_Y, RIGHT_W, LIST_H - 8};
    panel(d);
    snprintf(v, sizeof(v), "Backups (%d)", L->backup_count);
    gfx_text(FONT_TITLE, d.x + 20, d.y + 20, C_TEXT, v);
    gfx_text(FONT_SMALL, d.x + 20, d.y + 60, C_DIM, "Made before every switch. The last 30 are kept.");
    const int rowh = 72, per = (d.h - 112) / rowh;
    ensure_visible(TAB_SAVES, L->backup_count, per);
    Rect area = {d.x + 10, d.y + 96, d.w - 20 - 10, per * rowh};
    if (!L->backup_count) gfx_text_wrap(FONT_BODY, area.x + 10, area.y + 8, area.w - 16, 3, C_DIM, "No backups yet. Press X to make one now.");
    list_rows(area, rowh, U.scroll[TAB_SAVES], L->backup_count, per, U.sel[TAB_SAVES]);
    for (int k = 0; k < per && U.scroll[TAB_SAVES] + k < L->backup_count; k++) {
        int i = U.scroll[TAB_SAVES] + k;
        const Backup *bk = &L->backups[i];
        Rect r = {area.x, area.y + k * rowh, area.w, rowh};
        int gi = find_game(bk->game);
        gfx_text(FONT_BODY, r.x + 18, r.y + 10, C_TEXT, bk->when);
        fmt_bytes(bk->st.bytes, b, sizeof(b));
        snprintf(v, sizeof(v), "%s  \xe2\x80\xa2  %d file%s, %s", gi >= 0 ? L->games[gi].name : bk->game, bk->st.files,
                 bk->st.files == 1 ? "" : "s", b);
        gfx_text_ellipsis(FONT_SMALL, r.x + 18, r.y + 42, r.w - 36, C_DIM, v);

    }
    scrollbar(area, U.scroll[TAB_SAVES], L->backup_count, per);
}

static void mod_row(int game, int mod) {
    if (grow(&U.mod_rows, &U.mod_row_cap, U.mod_row_count + 1, sizeof(ModRow))) U.mod_rows[U.mod_row_count++] = (ModRow){game, mod};
}

static void load_mods(void) {
    Library *L = &U.lib;
    U.mod_row_count = 0;
    for (int i = 0; i < U.mod_set_count; i++) mods_set_free(&U.mod_sets[i]);
    U.mod_set_count = 0;
    free(U.ktitles);
    U.ktitle_count = lib_kaihen_titles(L, &U.ktitles);
    if (!grow(&U.kgames, &U.kgame_cap, U.ktitle_count, sizeof(Game))) U.ktitle_count = 0;
    U.mod_kbase = L->count;
    if (!grow(&U.mod_sets, &U.mod_set_cap, L->count + U.ktitle_count, sizeof(ModSet))) {
        U.ktitle_count = 0;
        U.mods_loaded = true;
        return;
    }
    U.mod_set_count = L->count + U.ktitle_count;
    for (int i = 0; i < L->count; i++) {
        ModSet *s = &U.mod_sets[i];
        if (lib_mods_scan(L, i, s) < 0) continue;
        for (int k = 0; k < s->count; k++) mod_row(i, k);
        if (!s->count && (s->applied || s->partial)) mod_row(i, -1);
    }
    for (int i = 0; i < U.ktitle_count; i++) {
        const KaihenTitle *t = &U.ktitles[i];
        ModSet *s = &U.mod_sets[U.mod_kbase + i];
        Game *g = &U.kgames[i];
        memset(g, 0, sizeof(*g));
        snprintf(g->id, sizeof(g->id), "%016llx", (unsigned long long)t->id);
        snprintf(g->name, sizeof(g->name), "%s", t->name);
        g->title_id = t->id;
        mods_scan(t->id, t->rec, s);
        for (int k = 0; k < s->count; k++) mod_row(U.mod_kbase + i, k);
        if (!s->count && s->applied) mod_row(U.mod_kbase + i, -1);
    }
    U.mods_loaded = true;
}

static void mod_state(const ModSet *s, int k, const char **tag, Color *c, const char **line) {
    if (k < 0) { *tag = "Built in"; *c = C_WARN; *line = "Its folder is gone. Press X to take it off."; return; }
    const ModInfo *m = &s->mods[k];
    if (m->problem[0]) { *tag = "Can't use"; *c = C_BAD; *line = m->problem; }
    else if (m->on && m->applied) { *tag = "Built in"; *c = C_GOOD; *line = NULL; }
    else if (m->on) { *tag = "On"; *c = C_WARN; *line = "Not built in yet. Press X."; }
    else if (m->applied) { *tag = "Off"; *c = C_WARN; *line = "Still built in. Press X to take it out."; }
    else { *tag = "Off"; *c = C_FAINT; *line = NULL; }
}

static void draw_mods(void) {
    Library *L = &U.lib;
    if (!U.mods_loaded) load_mods();
    Rect d = {RIGHT_X, LIST_Y, RIGHT_W, LIST_H - 8};
    if (!U.mod_row_count) {
        Rect c = {LEFT_X, LIST_Y, EDGE_X + EDGE_W - LEFT_X, LIST_H - 8};
        panel(c);
        int x = c.x + 28, w = c.w - 56, y = c.y + 28;
        gfx_text(FONT_TITLE, x, y, C_TEXT, "No mods yet");
        y += 56;
        char where[320];
        snprintf(where, sizeof(where), "Put each mod in its own folder under SD:%s/<title ID>/, laid out as for "
                 "LayeredFS: romfs/ for game files, exefs/ for code, exefs_patches/ for IPS and pchtxt patches.", MODS_DIR);
        y += gfx_text_wrap(FONT_BODY, x, y, w, 4, C_DIM, where) + 18;
        gfx_text_wrap(FONT_BODY, x, y, w, 4, C_DIM,
                      "SeedSwap builds them into the game's files, so they work in any host, for Switch 1 and "
                      "Switch 2 games. The title ID is on the game's Library page.");
        return;
    }
    const int rowh = 76, per = LIST_H / rowh;
    ensure_visible(TAB_MODS, U.mod_row_count, per);
    Rect area = {LEFT_X, LIST_Y, LEFT_W, per * rowh};
    list_rows(area, rowh, U.scroll[TAB_MODS], U.mod_row_count, per, U.sel[TAB_MODS]);
    for (int k = 0; k < per && U.scroll[TAB_MODS] + k < U.mod_row_count; k++) {
        const ModRow *mr = &U.mod_rows[U.scroll[TAB_MODS] + k];
        const Game *g = row_game(mr->game);
        const ModSet *s = &U.mod_sets[mr->game];
        Rect r = {area.x, area.y + k * rowh, area.w, rowh};
        game_icon(g, (Rect){r.x + 14, r.y + 14, 48, 48}, false);
        const char *tag, *line;
        Color c;
        mod_state(s, mr->mod, &tag, &c, &line);
        int tw = gfx_text_width(FONT_SMALL, tag) + 22, bx = r.x + r.w - 16 - tw;
        pill(bx, r.y + 12, tag, tint(c, 45), c);
        gfx_text_ellipsis(FONT_BODY, r.x + 78, r.y + 12, bx - (r.x + 78) - 10, C_TEXT,
                          mr->mod >= 0 ? s->mods[mr->mod].name : "Mods built in");
        gfx_text_ellipsis(FONT_SMALL, r.x + 78, r.y + 44, r.w - 94, C_DIM, g->name);
    }
    scrollbar(area, U.scroll[TAB_MODS], U.mod_row_count, per);

    panel(d);
    const ModRow *mr = &U.mod_rows[U.sel[TAB_MODS]];
    const Game *g = row_game(mr->game);
    const ModSet *s = &U.mod_sets[mr->game];
    const ModInfo *m = mr->mod >= 0 ? &s->mods[mr->mod] : NULL;
    bool kai = row_kaihen(mr->game) != NULL;
    int x = d.x + 20, w = d.w - 40, y = d.y + 20;
    y += gfx_text_wrap(FONT_TITLE, x, y, w, 2, C_TEXT, m ? m->name : "Mods built in");
    gfx_text_ellipsis(FONT_BODY, x, y + 2, w, C_DIM, g->name);
    y += gfx_line_height(FONT_BODY) + 12;
    const char *tag, *line;
    Color c;
    mod_state(s, mr->mod, &tag, &c, &line);
    pill(x, y, tag, tint(c, 45), c);
    y += 28 + 18;
    char v[200], a[32];
    if (m) {
        if (m->romfs_files) {
            fmt_bytes(m->romfs_bytes, a, sizeof(a));
            snprintf(v, sizeof(v), "%d file%s, %s", m->romfs_files, m->romfs_files == 1 ? "" : "s", a);
        } else snprintf(v, sizeof(v), "None");
        info_row(x, y, w, "Game files", v, m->romfs_files ? C_TEXT : C_DIM);
        y += INFO_H;
        v[0] = 0;
        if (m->patches) snprintf(v, sizeof(v), "%d patch%s", m->patches, m->patches == 1 ? "" : "es");
        if (m->modules)
            snprintf(v + strlen(v), sizeof(v) - strlen(v), "%s%d module%s", v[0] ? ", " : "", m->modules,
                     m->modules == 1 ? "" : "s");
        info_row(x, y, w, "Code", v[0] ? v : "None", v[0] ? C_TEXT : C_DIM);
        y += INFO_H;
    }
    int usable = 0;
    for (int i = 0; i < s->count; i++) usable += !s->mods[i].problem[0];
    snprintf(v, sizeof(v), "%d of %d %s", s->applied, usable, kai ? "in kaiHEN's folder" : "built in");
    info_row(x, y, w, "This game", v, C_TEXT);
    y += INFO_H;
    snprintf(v, sizeof(v), "%016llX", (unsigned long long)g->title_id);
    info_row(x, y, w, "Folder", v, C_DIM);
    y += INFO_H;
    const char *why = row_blocker(mr->game), *nt = NULL, *nb = NULL;
    char body[300];
    Color nc = C_INFO;
    int on = mods_on(s);
    if (why) nt = kai ? "Can't copy yet" : "Can't build in yet", nb = why, nc = C_WARN;
    else if (s->partial) nt = "Stopped part way", nb = "Press X to build the mods in again.", nc = C_WARN;
    else if (m && m->problem[0]) nt = "Can't use this mod", nb = m->problem, nc = C_BAD;
    else if (s->pending) {
        if (on && kai)
            snprintf(body, sizeof(body), "Press X to copy %d mod%s into kaiHEN's folder for %s.", on, on == 1 ? "" : "s",
                     g->name);
        else if (on) snprintf(body, sizeof(body), "Press X to build %d mod%s into %s.", on, on == 1 ? "" : "s", g->name);
        else snprintf(body, sizeof(body), "Press X to take the mods off %s.", g->name);
        nt = "Changes waiting", nb = body;
    }
    int note_bottom = d.y + d.h - 20;
    if (nb) {
        notice_bottom(x, note_bottom, w, nc, nt, nb);
        note_bottom -= notice_height(w, nt, nb) + 12;
    }
    if (line && !nb && note_bottom - y > 30)
        gfx_text_wrap(FONT_SMALL, x, y + 8, w, 2, c == C_FAINT ? C_DIM : c, line);
    else if (kai && !nb && note_bottom - y > 60)
        gfx_text_wrap(FONT_SMALL, x, y + 8, w, 3, C_DIM,
                      "This game runs as itself: kaiHEN reads its mods when it starts. kaiHEN can't patch code "
                      "stored with ZBIC, as most Switch 2 games have it.");
    else if (ADD_TO_HOME && !kai && !lib_self_hosted(L, g) && home_is_ours(g->title_id) && note_bottom - y > 60)
        gfx_text_wrap(FONT_SMALL, x, y + 8, w, 3, C_DIM,
                      "From HOME the game reads its installed files. For mods there, make it a host (-) and switch "
                      "this copy into it.");
}

static void mods_toggle(void) {
    if (!U.mod_row_count) return;
    const ModRow *mr = &U.mod_rows[U.sel[TAB_MODS]];
    if (mr->mod < 0) return;
    ModSet *s = &U.mod_sets[mr->game];
    ModInfo *m = &s->mods[mr->mod];
    if (m->problem[0]) { message(C_WARN, m->name, "%s", m->problem); return; }
    const KaihenTitle *kt = row_kaihen(mr->game);
    if (kt ? !mods_set_on(kt->rec, m->name, !m->on) : !lib_mods_set_on(&U.lib, mr->game, m->name, !m->on)) {
        message(C_BAD, "Not changed", "mods.ini could not be written.");
        return;
    }
    m->on = !m->on;
    mods_update_pending(s);
}

static void mods_confirm(void) {
    if (!U.mod_row_count) return;
    Library *L = &U.lib;
    int gi = U.mod_rows[U.sel[TAB_MODS]].game;
    const Game *g = row_game(gi);
    const ModSet *s = &U.mod_sets[gi];
    const char *why = row_blocker(gi);
    bool kai = row_kaihen(gi) != NULL;
    (void)L;
    if (why) { message(C_WARN, kai ? "Can't copy yet" : "Can't build in yet", "%s", why); return; }
    int on = mods_on(s);
    if (!on && !s->applied && !s->partial) {
        message(C_INFO, "Nothing to build in", "Turn a mod on with A first.");
        return;
    }
    int64_t bytes = 0;
    for (int i = 0; i < s->count; i++)
        if (s->mods[i].on && !s->mods[i].problem[0]) bytes += s->mods[i].romfs_bytes;
    char size[32];
    fmt_bytes(bytes, size, sizeof(size));
    U.dlg = DLG_CONFIRM;
    U.act = ACT_MODS_APPLY;
    U.act_arg = gi;
    U.dlg_color = C_ACCENT;
    if (on && kai) {
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Copy mods for %s?", g->name);
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%d mod%s go%s into kaiHEN's folder for the game%s%s%s. kaiHEN loads "
                 "them when the game starts. Mods that are off come out again.\n\nB stops it.", on, on == 1 ? "" : "s",
                 on == 1 ? "es" : "", bytes ? " (" : "", bytes ? size : "", bytes ? " to copy)" : "");
    } else if (on) {
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Build mods into %s?", g->name);
        snprintf(U.dlg_body, sizeof(U.dlg_body), "%d mod%s go%s into the game's files on the SD card%s%s%s. Mods that "
                 "are off come out again.\n\nB stops it.", on, on == 1 ? "" : "s", on == 1 ? "es" : "",
                 bytes ? " (" : "", bytes ? size : "", bytes ? " to copy)" : "");
    } else {
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Take the mods off %s?", g->name);
        snprintf(U.dlg_body, sizeof(U.dlg_body), kai ? "SeedSwap's copies come out of kaiHEN's folder."
                                                     : "The game goes back to its own files.");
    }
}

static void draw_log(void) {
    Rect d = {LEFT_X, LIST_Y, EDGE_X + EDGE_W - LEFT_X, LIST_H - 8};
    panel(d);
    if (!U.log) load_log();
    char where[SS_PATH_MAX + 4];
    snprintf(where, sizeof(where), "SD:%s", LOG_PATH);
    gfx_text(FONT_SMALL, d.x + 24, d.y + 14, C_FAINT, where);
    const char *kai = lib_kaihen_text();
    gfx_text(FONT_SMALL, d.x + d.w - 24 - gfx_text_width(FONT_SMALL, kai), d.y + 14, C_DIM, kai);
    gfx_fill((Rect){d.x + 24, d.y + 44, d.w - 48, 1}, C_LINE);
    int lh = gfx_line_height(FONT_SMALL), per = (d.h - 74) / lh;
    int max_scroll = U.log_lines > per ? U.log_lines - per : 0;
    if (U.log_scroll > max_scroll) U.log_scroll = max_scroll;
    int first = U.log_lines - per - U.log_scroll;
    if (first < 0) first = 0;
    int line = 0, y = d.y + 54;
    for (char *p = U.log; *p && y < d.y + d.h - lh;) {
        char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (line >= first) {
            char buf[300];
            snprintf(buf, sizeof(buf), "%.*s", (int)(len < 299 ? len : 299), p);
            Color c = strstr(buf, "ERROR") ? C_BAD : strstr(buf, "] switch") ? C_ACCENT : C_DIM;
            gfx_text_ellipsis(FONT_SMALL, d.x + 24, y, d.w - 48, c, buf);
            y += lh;
        }
        line++;
        if (!nl) break;
        p = nl + 1;
    }
    if (!U.log_lines) gfx_text(FONT_BODY, d.x + 24, d.y + 24, C_DIM, "Nothing logged yet.");
    scrollbar((Rect){d.x + d.w - 20, d.y + 54, 0, d.h - 74}, max_scroll - U.log_scroll, U.log_lines, per);
}

static void redraw(void) {
    Canvas *c = plat_frame_begin();
    gfx_begin(c);
    ui_draw();
    plat_frame_end();
}

static void usb_page_draw(void);

void ui_draw(void) {
    if (U.dlg == DLG_NONE && lib_cleanup_note()[0]) {
        message(C_ACCENT, "Old loader cleaned up", "%s%s", lib_cleanup_note(),
                U.lib.old_loader_gone ? "\n\nRestart the console to turn kaiHEN's LayeredFS on." : "");
        lib_cleanup_note_clear();
    }
    gfx_clear_gradient(C_BG_TOP, C_BG);

    draw_header();
    const char *st;
    Color sc;
    loader_status(&st, &sc);
    draw_sidebar(st, sc);
    switch (U.tab) {
    case TAB_LIBRARY: {
        draw_library();
        bool add = U.lib.count && U.lib.games[U.sel[TAB_LIBRARY]].unknown;
        Hint h[] = {{"A", add ? "Choose" : "Switch"}, {"X", "Patches"}, {"Y", "Delete"}, {"-", "Hosts"}, {"LR", "Pages"},
                    {"+", "Exit"}};
        draw_footer(h, 6);
        break;
    }
    case TAB_CONVERT: {
        draw_convert();
        bool dlc = U.nsp_count && U.nsps[U.sel[TAB_CONVERT]].kind == NSP_DLC;
        Hint h[] = {{"A", dlc ? "Add / remove DLC" : "Convert"}, {"Y", "Refresh"}, {"LR", "Pages"}, {"+", "Exit"}};
        draw_footer(U.nsp_count ? h : h + 1, U.nsp_count ? 4 : 3);
        break;
    }
    case TAB_HOME: {
        draw_home();
        const char *a = U.sel[TAB_HOME] >= U.home_count ? "Add to HOME" : "Choose";
        if (U.vl_hidden) {
            Hint h[] = {{"A", a}, {"Y", "Show update notices"}, {"LR", "Pages"}, {"+", "Exit"}};
            draw_footer(h, 4);
        } else {
            Hint h[] = {{"A", a}, {"LR", "Pages"}, {"+", "Exit"}};
            draw_footer(h, 3);
        }
        break;
    }
    case TAB_SAVES: {
        draw_saves();
        Hint h[] = {{"A", "Restore"}, {"X", "Back up now"}, {"Y", "Play user"}, {"LR", "Pages"}, {"+", "Exit"}};
        draw_footer(h, 5);
        break;
    }
    case TAB_MODS: {
        draw_mods();
        const ModRow *mr = U.mod_row_count ? &U.mod_rows[U.sel[TAB_MODS]] : NULL;
        bool on = mr && mr->mod >= 0 && U.mod_sets[mr->game].mods[mr->mod].on;
        Hint h[] = {{"A", on ? "Turn off" : "Turn on"}, {"X", mr && row_kaihen(mr->game) ? "Copy" : "Build in"},
                    {"Y", "Refresh"}, {"LR", "Pages"},
                    {"+", "Exit"}};
        bool a = mr && mr->mod >= 0 && !U.mod_sets[mr->game].mods[mr->mod].problem[0];
        draw_footer(!mr ? h + 2 : a ? h : h + 1, !mr ? 3 : a ? 5 : 4);
        break;
    }
    case TAB_MTP: {
        usb_page_draw();
        Hint h[] = {{"A", mtp_install_running() ? "Stop" : "Start"}, {"LR", "Pages"}, {"+", "Exit"}};
        draw_footer(h, mtp_install_busy() ? 1 : 3);
        break;
    }
    case TAB_LOG: {
        draw_log();
        Hint h[] = {{"X", "Check for updates"}, {"Y", "Reload"}, {"LR", "Pages"}, {"+", "Exit"}};
        draw_footer(h, 4);
        break;
    }
    }

    draw_dialog();
}

static void usb_page_draw(void) {
    Rect d = {280, 100, 970, 532};
    gfx_round(d, 16, RGBA(255, 255, 255, 9));
    int x = d.x + 28, y = d.y + 24, w = d.w - 56;
    gfx_text(FONT_TITLE, x, y, HEX(0xffffff), "Install over USB");
    y += 54;
    if (!mtp_install_running()) {
        gfx_text_wrap(FONT_BODY, x, y, w, 3, HEX(0xa4a4a6), "Connect the console to a computer with a USB cable and press A.");
        return;
    }
    bool slow = mtp_install_slow_sd();
    const char *sd = slow ? "Add Home (SD, slower)" : "Add Home (SD)";
    char text[400];
    snprintf(text, sizeof(text), "On the computer, copy a game into %s or Add Home (Internal): .nup, .nsd, .nsp, .nsz, .xci "
             "or .xcz. Send its update and DLC with it. A .nup goes on HOME as it arrives; the others are copied to the SD "
             "card first.", sd);
    y += gfx_text_wrap(FONT_BODY, x, y, w, 4, HEX(0xa4a4a6), text) + 12;
    if (slow) {
        snprintf(text, sizeof(text), "This SD card isn't a microSD Express card. Games sent to %s are copied to the card, "
                 "go into the library and run from there. That takes longer.", sd);
        y += gfx_text_wrap(FONT_BODY, x, y, w, 3, HEX(0xffcc66), text) + 12;
    }
    if (!U.keys_path[0])
        y += gfx_text_wrap(FONT_BODY, x, y, w, 2, HEX(0xffcc66),
                           ".nsp, .nsz, .xci and .xcz need prod.keys at SD:/switch/prod.keys.") + 12;
    char status[1200];
    mtp_install_status(status, sizeof(status));
    gfx_text_wrap(FONT_BODY, x, y, w, 6, HEX(0xffffff), status);
}

static UsbItem g_usb[64];
static int g_usb_n;

static int usb_nsp(const char *path) {
    for (int i = 0; i < U.nsp_count; i++)
        if (!strcmp(U.nsps[i].path, path)) return i;
    return -1;
}

static int usb_home(uint64_t app);

static bool usb_drop(const char *path) {
    for (int i = 0; i < g_usb_n; i++)
        if (!strcmp(g_usb[i].path, path)) {
            memmove(&g_usb[i], &g_usb[i + 1], (size_t)(g_usb_n - i - 1) * sizeof(*g_usb));
            g_usb_n--;
            return true;
        }
    return false;
}

static void usb_kept(void) {
    size_t n = strlen(U.dlg_body);
    snprintf(U.dlg_body + n, sizeof(U.dlg_body) - n, "\n\nThe file you sent stays in SD:%s.", NSP_DIR);
}

static void usb_delete(const char *path) {
    if (vfs_delete(VFS_SD, path) != 0) app_log("ERROR USB: %s couldn't be deleted: %s", path, vfs_last_error());
    else app_log("USB: %s deleted, it is on HOME", path);
}

static void usb_game(int idx, const UsbItem *it) {
    NspInfo *n = &U.nsps[idx];
    if (!nup_is_name(n->path) && !U.keys_path[0]) {
        message(C_WARN, "prod.keys is missing", "%s can't go on HOME without your console's prod.keys at "
                "SD:/switch/prod.keys.", it->name);
        usb_kept();
        return;
    }
    hs_icon_clear();
    img_free(&U.hs_dump_preview);
    U.hs_has_dump_icon = false;
    U.hs_nsp = idx;
    U.hs_app = 0;
    U.hs_sel = 0;
    U.hs_icon_only = !nup_is_name(n->path);
    U.hs_id = n->title_id & ~0xfffull;
    U.hs_name[0] = U.hs_publisher[0] = U.hs_status[0] = 0;
    U.hs_name_typed = false;
    U.hs_store_languages = 0;
    U.sel[TAB_CONVERT] = idx;
    U.app_pick_usb = true;
    U.home_style_first = false;
    U.app_pick_usb_item = *it;
    home_offer_go();
    if (U.dlg == DLG_APP_PICK) return;
    U.app_pick_usb = false;
    usb_game_resume();
}

static void usb_game_resume(void) {
    const UsbItem *it = &U.app_pick_usb_item;
    if (U.dlg != DLG_CONFIRM || U.act != ACT_HOME_ADD) {
        if (U.dlg != DLG_MESSAGE) message(C_BAD, "Not added", "%s couldn't be put on HOME.", it->name);
        usb_kept();
        U.app_pick_usb = false;
        return;
    }
    HomeWhere w = it->where == HOME_NAND ? HOME_NAND : HOME_SD;
    U.dlg = DLG_NONE;
    if (!U.home_ok[w]) {
        home_stub_drop();
        U.home_nup[0] = 0;
        message(C_BAD, "Not added", "%s can't go on HOME %s: %s", U.home_info[w].name[0] ? U.home_info[w].name : it->name,
                w == HOME_NAND ? "in system memory" : "from the SD card", U.home_why[w]);
        usb_kept();
        U.app_pick_usb = false;
        return;
    }
    U.home_where = w;
    U.home = U.home_info[w];
    U.home_ours = home_is_ours(U.home.app_id);
    uint64_t app = U.home.app_id;
    char update[320];
    snprintf(update, sizeof(update), "%s", home_update_path() ? home_update_path() : "");
    U.act = ACT_HOME_ADD;
    run_action();
    reload();
    if (U.dlg_color == C_BAD || !home_added_title(app)) {
        usb_kept();
        U.app_pick_usb = false;
        return;
    }
    if (!app_rows_added()) {
        size_t n = strlen(U.dlg_body);
        snprintf(U.dlg_body + n, sizeof(U.dlg_body) - n, "\n\nThe file holds other games too, so it stays in SD:%s.", NSP_DIR);
    } else if (file_any_dlc_left(it->path)) usb_kept();
    else usb_delete(it->path);
    if (update[0] && strcmp(update, it->path) && path_update_only(update) && usb_drop(update)) usb_delete(update);
    U.app_pick_usb = false;
    reload();
}

static bool usb_dlc_for(const HomeInstall *h, uint64_t dlc) {
    return dlc_for_game(nsp_base_id(dlc), h->app_id);
}

static bool usb_dlc_in(const HomeInstall *h, const NspInfo *n) {
    if (!home_code_only(h)) return home_dlc_has(h->app_id, n->title_id);
    int gi = game_by_title(h->app_id);
    return gi >= 0 && lib_has_file_dlc(&U.lib.games[gi], n->path, n->title_id);
}

static int usb_home(uint64_t app) {
    for (int i = 0; i < U.home_count; i++)
        if (nsp_base_id(U.home_installs[i].app_id) == nsp_base_id(app)) return i;
    return -1;
}

static void usb_dlc(int idx, const UsbItem *first) {
    uint64_t dlc = U.nsps[idx].title_id, to[4];
    int nto = 0;
    for (int i = 0; i < U.home_count && nto < 4; i++)
        if (usb_dlc_for(&U.home_installs[i], dlc)) to[nto++] = U.home_installs[i].app_id;
    if (!nto) {
        message(C_WARN, "DLC not added", "%s needs its game on HOME first. Send the game with it, or add the game to "
                "HOME and send the DLC again.", first->name);
        usb_kept();
        return;
    }
    char sent[64][320];
    int ns = 0;
    snprintf(sent[ns++], sizeof(sent[0]), "%s", first->path);
    for (int i = 0; i < g_usb_n;) {
        int k = usb_nsp(g_usb[i].path);
        if (k >= 0 && !U.nsps[k].inspected) nsp_inspect(&U.nsps[k]);
        bool take = false;
        for (int t = 0; k >= 0 && t < nto && !take; t++) {
            int hi = usb_home(to[t]);
            take = U.nsps[k].ok && U.nsps[k].kind == NSP_DLC && hi >= 0 &&
                   usb_dlc_for(&U.home_installs[hi], U.nsps[k].title_id);
        }
        if (ns < 64 && take) {
            snprintf(sent[ns++], sizeof(sent[0]), "%s", g_usb[i].path);
            usb_drop(g_usb[i].path);
            continue;
        }
        i++;
    }
    bool bad = false;
    char title[sizeof(U.dlg_title)] = "", body[sizeof(U.dlg_body)] = "";
    for (int t = 0; t < nto; t++) {
        int hi = usb_home(to[t]);
        if (hi < 0) continue;
        U.home = U.home_installs[hi];
        U.home_dlc_n = 0;
        for (int i = 0; i < ns; i++) {
            int k = usb_nsp(sent[i]);
            if (k >= 0 && usb_dlc_for(&U.home, U.nsps[k].title_id) && !usb_dlc_in(&U.home, &U.nsps[k]))
                U.home_dlc[U.home_dlc_n++] = k;
        }
        bool tried = U.home_dlc_n > 0;
        if (tried) {
            home_dlc_offer();
            if (U.dlg == DLG_CONFIRM && U.act == ACT_HOME_DLC) {
                U.dlg = DLG_NONE;
                run_action();
            }
        } else {
            message(C_INFO, "No DLC to add", "%s already has this DLC.", U.home.name);
        }
        reload();
        bool failed = tried && U.dlg_color != C_ACCENT;
        if (failed && !bad) {
            bad = true;
            snprintf(title, sizeof(title), "%s", U.dlg_title);
            snprintf(body, sizeof(body), "%s", U.dlg_body);
        }
    }
    if (bad) message(C_BAD, title, "%s", body);
    int kept = 0;
    for (int i = 0; i < ns; i++) {
        int k = usb_nsp(sent[i]);
        if (k < 0) continue;
        bool all = true;
        for (int t = 0; t < nto && all; t++) {
            int hi = usb_home(to[t]);
            all = hi < 0 || !usb_dlc_for(&U.home_installs[hi], U.nsps[k].title_id) ||
                  usb_dlc_in(&U.home_installs[hi], &U.nsps[k]);
        }
        if (all) usb_delete(sent[i]);
        else kept++;
    }
    if (kept) {
        size_t n = strlen(U.dlg_body);
        snprintf(U.dlg_body + n, sizeof(U.dlg_body) - n, "\n\nDLC that wasn't added stays in SD:%s.", NSP_DIR);
    }
    reload();
}

static int usb_rank(const UsbItem *it) {
    int k = usb_nsp(it->path);
    if (k < 0) return 0;
    if (!U.nsps[k].inspected) nsp_inspect(&U.nsps[k]);
    return U.nsps[k].kind == NSP_DLC ? 2 : U.nsps[k].kind == NSP_UPDATE ? 1 : 0;
}

static bool usb_next(void) {
    if (!g_usb_n) {
        g_usb_n = mtp_install_take(g_usb, (int)(sizeof(g_usb) / sizeof(*g_usb)));
        if (!g_usb_n) return false;
        mtp_install_ui_busy(true);
        begin_progress("Reading what was sent");
        reload();
        int rank[64];
        for (int i = 0; i < g_usb_n; i++) rank[i] = usb_rank(&g_usb[i]);
        for (int i = 1; i < g_usb_n; i++)
            for (int j = i; j > 0 && rank[j - 1] > rank[j]; j--) {
                UsbItem t = g_usb[j];
                g_usb[j] = g_usb[j - 1];
                g_usb[j - 1] = t;
                int r = rank[j];
                rank[j] = rank[j - 1];
                rank[j - 1] = r;
            }
        U.dlg = DLG_NONE;
    }
    UsbItem it = g_usb[0];
    usb_drop(it.path);
    mtp_install_ui_busy(true);
    reload();
    int k = usb_nsp(it.path);
    if (k < 0) {
        message(C_BAD, "Not added", "%s isn't on the SD card any more.", it.name);
    } else {
        NspInfo *n = &U.nsps[k];
        if (!n->inspected) nsp_inspect(n);
        if (!n->ok) {
            message(C_BAD, "Not added", "%s can't be read: %s", it.name, n->err);
            usb_kept();
        } else if (n->kind == NSP_DLC) {
            usb_dlc(k, &it);
        } else {
            usb_game(k, &it);
        }
    }
    mtp_install_ui_busy(false);
    return true;
}

bool ui_input(uint64_t b) {
    if (U.tab == TAB_MTP && !mtp_install_busy() && mtp_install_take_changed()) reload();
    if (U.dlg == DLG_NONE && !mtp_install_busy() && usb_next()) return true;
    if (U.dlg == DLG_MESSAGE) {
        if (b & (BTN_A | BTN_B)) {
            U.dlg = DLG_NONE;
            if (U.home_queue_waiting) {
                U.home_queue_waiting = false;
                home_queue_record_dispatch();
                home_queue_next();
            } else if (U.start_pick) start_pick();
        }
        return true;
    }
    if (U.dlg == DLG_CHOOSE) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy && U.plan.count) U.choose_sel = (U.choose_sel + dy + U.plan.count) % U.plan.count;
        if (b & BTN_A) {
            U.dlg = DLG_NONE;
            convert_confirm(U.choose_sel);
        } else if (b & BTN_B) { U.dlg = DLG_NONE; conv_queue_skip(); }
        return true;
    }
    if (U.dlg == DLG_APP_PICK) {
        int rows = U.app_pick_n + 1;
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy && rows) U.app_sel = (U.app_sel + dy + rows) % rows;
        if (U.app_sel < U.app_top) U.app_top = U.app_sel;
        if (U.app_sel >= U.app_top + HOST_ROWS) U.app_top = U.app_sel - HOST_ROWS + 1;
        if (b & BTN_A) app_pick_choose();
        else if (b & BTN_B) {
            if (U.app_pick_usb) {
                message(C_WARN, "Cancelled", "%s was not added.", U.app_pick_usb_item.name);
                usb_kept();
                U.app_pick_usb = false;
            } else U.dlg = DLG_NONE;
        }
        return true;
    }
    if (U.dlg == DLG_HOMESTYLE) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy) U.hs_sel = (U.hs_sel + dy + hs_rows()) % hs_rows();
        int row = hs_row(U.hs_sel);
        if (b & BTN_A) {
            if (row == 0) home_style_download();
            else if (row == 1) home_style_type_name();
            else if (row == 2) home_style_icons_open();
            else if (U.hs_app) home_icon_go();
            else {
                if (U.hs_icon_only && U.hs_icon && !titleinfo_icon_fit(&U.hs_icon, &U.hs_icon_n, HOME_ICON_MAX)) {
                    app_log("HOME: the chosen icon is over %u KB even saved smaller; the dump's is used",
                            HOME_ICON_MAX / 1024);
                    hs_icon_clear();
                }
                U.dlg = DLG_NONE;
                U.sel[TAB_CONVERT] = U.hs_nsp;
                bool queued = U.home_queue_active && U.home_queue_in_style;
                U.home_queue_in_style = false;
                if (nup_is_name(U.nsps[U.hs_nsp].path)) {
                    U.home_style_first = false;
                    home_offer_go();
                } else
                    home_offer_go_app(&U.nsps[U.hs_nsp], U.hs_pick_app >= 0 ? U.hs_pick_app : 0);
                if (queued && U.dlg == DLG_MESSAGE) {
                    U.home_queue_pending_ok = U.dlg_color != C_BAD && U.home_queue_app && home_added_title(U.home_queue_app);
                    U.home_queue_pending_why[0] = 0;
                    if (U.dlg_color == C_BAD && U.dlg_body[0]) {
                        const char *nl = strchr(U.dlg_body, '\n');
                        size_t n = nl ? (size_t)(nl - U.dlg_body) : strlen(U.dlg_body);
                        if (n >= sizeof(U.home_queue_pending_why)) n = sizeof(U.home_queue_pending_why) - 1;
                        memcpy(U.home_queue_pending_why, U.dlg_body, n);
                        U.home_queue_pending_why[n] = 0;
                    }
                    U.home_queue_waiting = true;
                }
            }
        } else if (b & BTN_X) {
            if (row == 1) {
                U.hs_name[0] = 0;
                U.hs_publisher[0] = 0;
                U.hs_name_typed = false;
            }
            if (row == 2) hs_icon_clear();
        } else if (b & BTN_B) {
            if (U.home_queue_active && U.home_queue_in_style) home_queue_skip();
            else U.dlg = DLG_NONE;
        }
        return true;
    }
    if (U.dlg == DLG_ICONS) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy && U.icon_count) U.icon_sel = (U.icon_sel + dy + U.icon_count) % U.icon_count;
        if (U.icon_sel < U.icon_top) U.icon_top = U.icon_sel;
        if (U.icon_sel >= U.icon_top + HOST_ROWS) U.icon_top = U.icon_sel - HOST_ROWS + 1;
        if ((b & BTN_A) && U.icon_count) home_style_icon_pick();
        else if (b & BTN_B) home_style_show();
        return true;
    }
    if (U.dlg == DLG_HOSTS) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0), rows = U.host_row_count;
        if (dy && rows) U.host_sel = (U.host_sel + dy + rows) % rows;
        if (U.host_sel < U.host_top) U.host_top = U.host_sel;
        if (U.host_sel >= U.host_top + HOST_ROWS) U.host_top = U.host_sel - HOST_ROWS + 1;
        if (b & BTN_A) hosts_choose();
        else if (b & BTN_X) remove_host_confirm();
        else if (b & BTN_Y) signatures_read();
        else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_SIGNATURES) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy && U.sig_count) U.sig_sel = (U.sig_sel + dy + U.sig_count) % U.sig_count;
        if (dy) sigs_scroll();
        if (b & BTN_A) signature_pick();
        else if (b & BTN_X) remove_signature_confirm();
        else if (b & BTN_B) open_hosts();
        return true;
    }
    if (U.dlg == DLG_USERS) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy && U.user_count) U.user_sel = (U.user_sel + dy + U.user_count) % U.user_count;
        if (b & BTN_A) users_choose();
        else if (b & BTN_Y) users_keep_out();
        else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_HOME_PICK) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy && U.home_pick_count) U.home_pick_sel = (U.home_pick_sel + dy + U.home_pick_count) % U.home_pick_count;
        if (U.home_pick_sel < U.home_pick_top) U.home_pick_top = U.home_pick_sel;
        if (U.home_pick_sel >= U.home_pick_top + HOST_ROWS) U.home_pick_top = U.home_pick_sel - HOST_ROWS + 1;
        if ((b & BTN_A) && U.home_pick_count) {
            U.dlg = DLG_NONE;
            U.sel[TAB_CONVERT] = U.home_pick[U.home_pick_sel];
            home_offer();
        } else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_LINK) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy) U.link_sel = (U.link_sel + dy + U.link_rows) % U.link_rows;
        if (U.link_sel < U.link_top) U.link_top = U.link_sel;
        if (U.link_sel >= U.link_top + HOST_ROWS) U.link_top = U.link_sel - HOST_ROWS + 1;
        if (b & BTN_A) link_choose();
        else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_DLC_PICK) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy) U.place_sel = (U.place_sel + dy + U.place_n) % U.place_n;
        if (U.place_sel < U.place_top) U.place_top = U.place_sel;
        if (U.place_sel >= U.place_top + HOST_ROWS) U.place_top = U.place_sel - HOST_ROWS + 1;
        if (b & BTN_A) {
            DlcPlace p = U.places[U.place_sel];
            U.dlg = DLG_NONE;
            convert_dlc(&p);
        } else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_UPDATE) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        U.update_scroll += dy * 3 * gfx_line_height(FONT_SMALL);
        if (U.update_scroll < 0) U.update_scroll = 0;
        if (b & BTN_A) update_go();
        else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_HOME_ACTION) {
        int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
        if (dy) U.home_action_sel = (U.home_action_sel + dy + 7) % 7;
        if ((b & BTN_A) && U.home_action_sel == 2) home_icon_open();
        else if ((b & BTN_A) && U.home_action_sel == 3) home_dlc_offer();
        else if ((b & BTN_A) && U.home_action_sel == 5) home_clean_open();
        else if ((b & BTN_A) && U.home_action_sel == 0) {
            U.act = ACT_HOME_REPAIR;
            U.dlg = DLG_CONFIRM;
            U.dlg_color = C_ACCENT;
            snprintf(U.dlg_title, sizeof(U.dlg_title), "Repair %s on HOME?", U.home.name);
            snprintf(U.dlg_body, sizeof(U.dlg_body), "Its HOME entry is made again. Its files and save "
                     "stay. Use this when HOME says the game's data is corrupted.");
        }
        else if ((b & BTN_A) && U.home_action_sel == 4) {
            bool broken = home_broken(&U.home), code_only = home_code_only(&U.home);
            HomeWhere to = broken ? HOME_NAND : U.home.where == HOME_NAND ? HOME_SD : HOME_NAND;
            U.act = ACT_HOME_MOVE;
            U.dlg = DLG_CONFIRM;
            U.dlg_color = C_ACCENT;
            if (broken) {
                snprintf(U.dlg_title, sizeof(U.dlg_title), "Repair %s?", U.home.name);
                snprintf(U.dlg_body, sizeof(U.dlg_body), "This reinstalls the whole game in system memory from its "
                         "library copy, with its host's signature. Its save and HOME entry stay.");
            } else {
                snprintf(U.dlg_title, sizeof(U.dlg_title), "Move %s to %s?", U.home.name,
                         to == HOME_NAND ? "system memory" : "the SD card");
                if (code_only && to == HOME_NAND)
                    snprintf(U.dlg_body, sizeof(U.dlg_body), "This installs the whole game in system memory from its "
                             "library copy, then removes its old HOME install. Its save and HOME entry stay. Its library "
                             "copy on the SD card isn't needed afterwards.");
                else
                    snprintf(U.dlg_body, sizeof(U.dlg_body), "Its installed files are copied to %s, then removed from %s. "
                             "Its save and HOME entry stay.%s", to == HOME_NAND ? "system memory" : "the SD card",
                             U.home.where == HOME_NAND ? "system memory" : "the SD card",
                             code_only ? "\n\nIts game files stay in its library copy on the SD card." : "");
            }
        } else if (b & BTN_A) {
            bool rm = U.home_action_sel == 6;
            U.act = rm ? ACT_HOME_REMOVE : ACT_HOME_UPDATE_PROMPT;
            U.dlg = DLG_CONFIRM;
            U.dlg_color = rm ? C_WARN : C_ACCENT;
            if (rm) {
                snprintf(U.dlg_title, sizeof(U.dlg_title), "Remove %s from HOME?", U.home.name);
                snprintf(U.dlg_body, sizeof(U.dlg_body), "Its save there is kept.%s",
                         hosts_find(&U.lib.hs, U.home.app_id) >= 0 ? " Its files go back to the library." : "");
            } else {
                snprintf(U.dlg_title, sizeof(U.dlg_title), "Hide the update notice of %s?", U.home.name);
                snprintf(U.dlg_body, sizeof(U.dlg_body), "The console then takes version %u as the newest, so HOME "
                         "stops asking to update it. Y on the HOME page undoes it.", U.home.entry_version);
            }
        } else if (b & BTN_B) U.dlg = DLG_NONE;
        return true;
    }
    if (U.dlg == DLG_CONFIRM) {
        if (U.act == ACT_HOME_ADD && (b & (BTN_A | BTN_X))) {
            HomeWhere w = b & BTN_X ? HOME_SD : HOME_NAND;
            if (U.home_ok[w]) {
                bool queued = U.home_queue_active;
                uint64_t qapp = U.home_info[w].app_id;
                char qname[128];
                snprintf(qname, sizeof(qname), "%s", U.home_info[w].name[0] ? U.home_info[w].name : U.home_queue_name);
                U.home_where = w;
                U.home = U.home_info[w];
                run_action();
                if (queued) {
                    snprintf(U.home_queue_name, sizeof(U.home_queue_name), "%s", qname);
                    U.home_queue_app = qapp;
                    U.home_queue_pending_ok = U.dlg_color != C_BAD && home_added_title(qapp);
                    U.home_queue_pending_why[0] = 0;
                    if (U.dlg_color == C_BAD && U.dlg_body[0]) {
                        const char *nl = strchr(U.dlg_body, '\n');
                        size_t n = nl ? (size_t)(nl - U.dlg_body) : strlen(U.dlg_body);
                        if (n >= sizeof(U.home_queue_pending_why)) n = sizeof(U.home_queue_pending_why) - 1;
                        memcpy(U.home_queue_pending_why, U.dlg_body, n);
                        U.home_queue_pending_why[n] = 0;
                    }
                    if (U.dlg == DLG_MESSAGE) U.home_queue_waiting = true;
                    else {
                        home_queue_record_dispatch();
                        home_queue_next();
                    }
                }
            }
        } else if (b & BTN_A) run_action();
        else if ((b & BTN_X) && U.act == ACT_DLC_ADD && U.dlc_all_n > 1) {
            U.dlc_all = true;
            run_action();
        } else if ((b & BTN_X) && U.act == ACT_DELETE_GAME && U.del_saves_offer) {
            U.del_saves = true;
            run_action();
        } else if ((b & BTN_Y) && U.act == ACT_HOME_ADD) {
            U.home_remove_prompt = !U.home_remove_prompt;
            home_add_text();
        } else if (b & BTN_B) {
            bool back = U.act == ACT_SET_USER, back_hosts = U.act == ACT_ADD_HOST || U.act == ACT_REMOVE_HOST;
            bool back_sigs = U.act == ACT_REMOVE_SIGNATURE || U.act == ACT_PICK_SIGNATURE;
            bool was_convert = U.act == ACT_CONVERT;
            int sel = U.host_sel, top = U.host_top;
            U.dlg = DLG_NONE;
            if (U.act == ACT_HOME_ADD) {
                home_stub_drop();
                U.home_nup[0] = 0;
            }
            bool queued = U.act == ACT_HOME_ADD && U.home_queue_active;
            U.act = ACT_NONE;
            if (was_convert) conv_queue_skip();
            if (queued) home_queue_skip();
            if (back) open_users_at(U.users[U.user_sel].hex);
            if (back_hosts) { open_hosts(); U.host_sel = sel; U.host_top = top; }
            if (back_sigs) open_signatures(U.act_arg);
        }
        return true;
    }
    if (U.auto_compat) {
        U.auto_compat = false;
        int a = lib_active(&U.lib);
        if (a >= 0 && lib_compat_wanted(&U.lib, a)) {
            U.act = ACT_COMPAT;
            U.act_arg = a;
            U.compat_auto_run = true;
            run_action();
            return true;
        }
    }
    if (U.tab == TAB_MTP && (b & BTN_A)) {
        if (mtp_install_busy()) {
            U.act = ACT_MTP_STOP;
            U.dlg = DLG_CONFIRM;
            U.dlg_color = C_BAD;
            snprintf(U.dlg_title, sizeof(U.dlg_title), "Stop the install?");
            snprintf(U.dlg_body, sizeof(U.dlg_body), "The game isn't on HOME yet. Whatever was copied so far is "
                     "deleted.");
        } else if (mtp_install_running()) {
            mtp_install_stop();
            reload();
        } else {
            char err[300];
            if (!mtp_install_start(err, sizeof(err))) message(C_BAD, "USB install could not start", "%s", err);
        }
        return true;
    }
    if (U.tab == TAB_MTP && mtp_install_busy()) return true;
    if (b & BTN_PLUS) return false;
    if ((b & (BTN_L | BTN_ZL | BTN_R | BTN_ZR)) && U.tab == TAB_MTP && mtp_install_running()) {
        mtp_install_stop();
        reload();
    }
    if (b & (BTN_L | BTN_ZL)) {
        U.tab = (U.tab + TAB_COUNT - 1) % TAB_COUNT;
        if (!ADD_TO_HOME && U.tab == TAB_HOME) U.tab--;
        if (U.tab == TAB_LOG) load_log();
    }
    if (b & (BTN_R | BTN_ZR)) {
        U.tab = (U.tab + 1) % TAB_COUNT;
        if (!ADD_TO_HOME && U.tab == TAB_HOME) U.tab++;
        if (U.tab == TAB_LOG) load_log();
    }
    if ((b & (BTN_L | BTN_ZL | BTN_R | BTN_ZR)) && U.tab == TAB_MODS) U.mods_loaded = false;
    int dy = (b & BTN_DOWN ? 1 : 0) - (b & BTN_UP ? 1 : 0);
    if (U.tab == TAB_LOG) {
        U.log_scroll -= dy * 3;
        if (U.log_scroll < 0) U.log_scroll = 0;
        if (b & BTN_Y) load_log();
        else if (b & BTN_X) update_ask();
        return true;
    }
    if (U.tab == TAB_MTP) return true;
    int count = U.tab == TAB_LIBRARY ? U.lib.count : U.tab == TAB_CONVERT ? U.nsp_count
              : U.tab == TAB_HOME ? U.home_count + 1
              : U.tab == TAB_MODS ? U.mod_row_count : U.lib.backup_count;
    if (dy && count) U.sel[U.tab] = (U.sel[U.tab] + dy + count) % count;
    if ((b & BTN_Y) && U.tab == TAB_SAVES) {
        reload();
        open_users();
        return true;
    }
    if ((b & BTN_Y) && U.tab == TAB_LIBRARY) {
        library_delete();
        return true;
    }
    if (b & BTN_Y) reload();
    if (U.tab == TAB_LIBRARY && (b & BTN_A)) library_activate();
    else if (U.tab == TAB_LIBRARY && (b & BTN_X)) library_compat();
    else if (U.tab == TAB_LIBRARY && (b & BTN_MINUS)) hosts_show();
    if (U.tab == TAB_CONVERT && (b & BTN_A) && U.nsp_count) convert_activate();
    if (U.tab == TAB_HOME && (b & BTN_A)) home_choose();
    if (U.tab == TAB_HOME && (b & BTN_Y) && U.vl_hidden) {
        U.dlg = DLG_CONFIRM;
        U.act = ACT_HOME_RESTORE_LIST;
        U.dlg_color = C_WARN;
        snprintf(U.dlg_title, sizeof(U.dlg_title), "Show update notices again?");
        snprintf(U.dlg_body, sizeof(U.dlg_body), "HOME offers updates again for the games SeedSwap hid them for.");
        return true;
    }
    if (U.tab == TAB_MODS && (b & BTN_A)) mods_toggle();
    else if (U.tab == TAB_MODS && (b & BTN_X)) mods_confirm();
    if (U.tab == TAB_SAVES) {
        if ((b & BTN_X) && U.lib.play_user_has_save) {
            U.act = ACT_BACKUP;
            run_action();
        } else if ((b & BTN_X) && !U.lib.play_user_set) {
            message(C_WARN, "No play user", "Press Y to choose who plays first.");
        } else if ((b & BTN_X)) {
            message(C_WARN, "Nothing to back up", "%s has no %s save yet.", U.lib.play_user_name, lib_host(&U.lib)->name);
        } else if ((b & BTN_A) && U.lib.backup_count && !U.lib.play_user_set) {
            message(C_WARN, "No play user", "Press Y to choose who plays first.");
        } else if ((b & BTN_A) && U.lib.backup_count) {
            const Backup *bk = &U.lib.backups[U.sel[TAB_SAVES]];
            U.dlg = DLG_CONFIRM;
            U.act = ACT_RESTORE;
            U.act_arg = U.sel[TAB_SAVES];
            U.dlg_color = C_WARN;
            snprintf(U.dlg_title, sizeof(U.dlg_title), "Restore the backup from %s?", bk->when);
            snprintf(U.dlg_body, sizeof(U.dlg_body), "This replaces the current save with the backup (%d file%s). The "
                     "current save is backed up first.\n\nOnly restore a backup of the game that's active now.",
                     bk->st.files, bk->st.files == 1 ? "" : "s");
        }
    }
    return true;
}
