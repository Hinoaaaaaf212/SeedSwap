// SPDX-License-Identifier: GPL-2.0-only
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <dwmapi.h>
#include <fcntl.h>
#include <io.h>
#include <math.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#undef RGB
#include "gfx.h"
#include "vendor/stb_image_write.h"
#include "pc_main.h"

extern const unsigned char font_regular[], font_medium[], font_bold[];
extern const size_t font_regular_size, font_medium_size, font_bold_size;

#define VIEW_W 640
#define VIEW_H 600
#define WM_LINE (WM_APP + 1)
#define WM_FINISHED (WM_APP + 2)

enum { ST_IDLE, ST_RUN, ST_DONE, ST_ERR };
enum { B_NONE, B_GAME, B_UPD, B_UPD_CLEAR, B_KEYS, B_OUT, B_GO, B_CANCEL, B_OPEN, B_AGAIN, B_BACK };
enum { F_BODY, F_MED, F_LABEL, F_TITLE, F_BTN, F_SUB, F_BIG, F_N };

#define ACCENT 0x3ddc97
#define ACCENT_HOT 0x5aeab0
#define INK 0x0b2a1d
#define MUTED 0x9aa1a5
#define DIM 0x6b7073
#define BAD 0xff8a80

static HINSTANCE g_inst;
static HWND g_hwnd;
static int g_dpi = 96;
static int g_state, g_hot, g_down;
static HFONT g_font[F_N];
static wchar_t g_base[1024], g_upd[1024], g_keys[1024], g_out[1024];
static wchar_t g_game_dir[1024];
static wchar_t g_err[1024], g_info_name[160], g_info_ver[64], g_info_id[40], g_info_app[40], g_size_text[160];
static wchar_t g_step_text[160], g_detail[260];
static int g_step, g_steps, g_target = -1;
static float g_shown, g_phase;
static unsigned g_gen;
static HANDLE g_proc;
static bool g_got_done;
static Image g_orb, g_game_icon;
static ITaskbarList3 *g_tb;

#define S(v) MulDiv((v), g_dpi, 96)
#define SR(x, y, w, h) ((Rect){S(x), S(y), S(w), S(h)})

typedef struct {
    int id;
    Rect r;
} Btn;
typedef struct {
    int font;
    RECT r;
    COLORREF c;
    UINT fmt;
    wchar_t s[300];
} Txt;
static Btn g_btn[16];
static int g_nbtn;
static Txt g_txt[64];
static int g_ntxt;

static COLORREF cref(unsigned hex) { return ((hex & 0xff) << 16) | (hex & 0xff00) | ((hex >> 16) & 0xff); }

static void txt(int font, int x, int y, int w, int h, unsigned hex, UINT fmt, const wchar_t *s) {
    if (g_ntxt >= 64) return;
    Txt *t = &g_txt[g_ntxt++];
    t->font = font;
    t->r = (RECT){S(x), S(y), S(x + w), S(y + h)};
    t->c = cref(hex);
    t->fmt = fmt | DT_NOPREFIX;
    wcsncpy(t->s, s, 299);
    t->s[299] = 0;
}
#define TL (DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS)
#define TC (DT_SINGLELINE | DT_VCENTER | DT_CENTER)
#define TP (DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS)

static void add_btn(int id, Rect r) {
    if (g_nbtn < 16) g_btn[g_nbtn++] = (Btn){id, r};
}
static int hit(int x, int y) {
    for (int i = g_nbtn - 1; i >= 0; i--) {
        Rect r = g_btn[i].r;
        if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) return g_btn[i].id;
    }
    return B_NONE;
}

static void card(Rect r, int rad, int fill_a, int line_a) {
    gfx_round(r, S(rad), RGBA(255, 255, 255, fill_a));
    gfx_round_outline(r, S(rad), 1, RGBA(255, 255, 255, line_a));
}

static void button(int id, int x, int y, int w, int h, int font, const wchar_t *label, int style) {
    bool hot = id && g_hot == id && style != 2;
    Rect r = SR(x, y, w, h);
    unsigned ink = INK;
    if (style == 0) {
        if (hot) gfx_round((Rect){r.x - S(2), r.y - S(2), r.w + S(4), r.h + S(4)}, S(14), RGBA(61, 220, 151, 40));
        gfx_round(r, S(12), HEX(hot ? ACCENT_HOT : ACCENT));
    } else if (style == 1) {
        gfx_round(r, S(10), RGBA(255, 255, 255, hot ? 40 : 22));
        gfx_round_outline(r, S(10), 1, RGBA(255, 255, 255, hot ? 60 : 30));
        ink = 0xffffff;
    } else {
        gfx_round(r, S(12), RGBA(255, 255, 255, 10));
        ink = DIM;
    }
    txt(font, x, y, w, h, ink, TC, label);
    if (id && style != 2) add_btn(id, r);
}

static void row(int id, int y, const wchar_t *label, const wchar_t *value, const wchar_t *hint, const wchar_t *bad,
                bool disabled, bool clearable) {
    bool hot = (g_hot == id || (id == B_UPD && g_hot == B_UPD_CLEAR)) && !disabled;
    Rect r = SR(32, y, 576, 64);
    card(r, 14, disabled ? 6 : hot ? 20 : 12, hot ? 52 : 26);
    bool set = value && value[0];
    gfx_circle(S(52), S(y + 19), S(4), HEX(bad ? BAD : set ? ACCENT : DIM));
    txt(F_LABEL, 64, y + 10, 400, 18, disabled ? DIM : MUTED, TL, label);
    int right = clearable ? 468 : 508;
    if (bad) txt(F_BODY, 52, y + 30, right - 64, 24, BAD, TL, bad);
    else if (set) txt(F_MED, 52, y + 30, right - 64, 24, disabled ? DIM : 0xffffff, TP, value);
    else txt(F_BODY, 52, y + 30, right - 64, 24, DIM, TL, hint);
    if (!disabled) {
        Rect b = SR(right, y + 16, 84, 32);
        gfx_round(b, S(9), RGBA(255, 255, 255, hot ? 40 : 22));
        txt(F_LABEL, right, y + 16, 84, 32, 0xffffff, TC, L"Browse");
        add_btn(id, r);
        if (clearable) {
            Rect c = SR(560, y + 16, 32, 32);
            bool ch = g_hot == B_UPD_CLEAR;
            gfx_round(c, S(9), RGBA(255, 255, 255, ch ? 44 : 22));
            txt(F_BTN, 560, y + 16, 32, 32, ch ? BAD : MUTED, TC, L"\x00d7");
            add_btn(B_UPD_CLEAR, c);
        }
    }
}

static bool ext_is(const wchar_t *p, const wchar_t *ext) {
    const wchar_t *d = wcsrchr(p, L'.');
    return d && !_wcsicmp(d, ext);
}
static const wchar_t *outdir(void) {
    static wchar_t b[1024];
    wcscpy(b, g_out);
    size_t n = wcslen(b);
    if (n && b[n - 1] == L'\\') b[n - 1] = 0;
    return b;
}
static bool is_nup(void) { return g_base[0] && ext_is(g_base, L".nup"); }
static bool has_file(const wchar_t *dir, const wchar_t *name) {
    wchar_t p[1200];
    _snwprintf(p, 1200, L"%ls\\%ls", dir, name);
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool is_dir(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool file_ok(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static const wchar_t *not_ready(void) {
    if (!g_base[0]) return L"Choose the game to begin.";
    if (!file_ok(g_base)) return L"The game file can't be found.";
    if (g_upd[0] && !file_ok(g_upd)) return L"The update file can't be found.";
    if (!g_keys[0]) return L"Choose the folder with your prod.keys.";
    if (!has_file(g_keys, L"prod.keys")) return L"There's no prod.keys in the keys folder.";
    if (!g_out[0]) return L"Choose where the prepared files should go.";
    return NULL;
}

static void fmt_size(unsigned long long b, wchar_t *o, size_t n) {
    if (b >= 1000ull * 1000 * 1000) _snwprintf(o, n, L"%.2f GB", (double)b / 1e9);
    else _snwprintf(o, n, L"%.0f MB", (double)b / 1e6);
}

static void draw_header(const wchar_t *sub) {
    int cx = S(60), cy = S(58);
    for (int i = 0; i < 10; i++) gfx_circle(cx, cy, S(53) - i * S(3), RGBA(61, 220, 151, 5));
    if (g_orb.px) gfx_image(&g_orb, SR(32, 30, 56, 56), S(28), 255);
    else gfx_circle(cx, cy, S(28), HEX(ACCENT));
    txt(F_TITLE, 104, 32, 500, 36, 0xffffff, TL, L"SeedSwap Prepare");
    txt(F_SUB, 104, 68, 504, 22, MUTED, TL, sub);
}

static void draw_idle(void) {
    draw_header(L"Convert a game here, then copy it to your Switch 2's SD card.");
    bool nup = is_nup();
    wchar_t keys_bad[80] = L"";
    bool kb = g_keys[0] && !has_file(g_keys, L"prod.keys");
    if (kb) wcscpy(keys_bad, L"No prod.keys in this folder");
    row(B_GAME, 112, L"GAME", g_base, L"Drop a .nsp, .nsz, .xci, .xcz or .nup here, or click to browse", NULL, false, false);
    row(B_UPD, 188, nup ? L"UPDATE  \x00b7  INCLUDED IN THE .NUP" : L"UPDATE  \x00b7  OPTIONAL", nup ? L"" : g_upd,
        L"Found automatically when it sits next to the game", NULL, nup, !nup && g_upd[0]);
    row(B_KEYS, 264, L"KEYS FOLDER", g_keys, L"The folder that holds prod.keys", kb ? keys_bad : NULL, false, false);
    row(B_OUT, 340, L"OUTPUT FOLDER", g_out, L"Your SD card, or any folder to copy over later", NULL, false, false);
    const wchar_t *why = not_ready();
    button(B_GO, 32, 432, 576, 54, F_BIG, L"Prepare game", why ? 2 : 0);
    txt(F_SUB, 32, 496, 576, 22, why ? MUTED : DIM, TC,
        why ? why : L"Big games take a few minutes. Nothing is installed on this PC.");
}

static void draw_run(void) {
    draw_header(L"Working on it. You can leave this window open and do something else.");
    row(B_NONE, 112, L"GAME", g_base, L"", NULL, true, false);
    row(B_NONE, 188, L"UPDATE", g_upd[0] ? g_upd : L"None", L"", NULL, true, false);
    row(B_NONE, 264, L"KEYS FOLDER", g_keys, L"", NULL, true, false);
    row(B_NONE, 340, L"OUTPUT FOLDER", g_out, L"", NULL, true, false);
    Rect c = SR(32, 424, 576, 132);
    card(c, 16, 14, 34);
    wchar_t buf[64];
    _snwprintf(buf, 64, L"STEP %d OF %d", g_step ? g_step : 1, g_steps ? g_steps : 1);
    txt(F_LABEL, 52, 438, 300, 18, ACCENT, TL, buf);
    txt(F_BIG, 52, 458, 400, 28, 0xffffff, TL, g_step_text[0] ? g_step_text : L"Starting\x2026");
    if (g_target >= 0) {
        _snwprintf(buf, 64, L"%d%%", (int)(g_shown + 0.5f));
        txt(F_BIG, 508, 458, 80, 28, 0xffffff, DT_SINGLELINE | DT_VCENTER | DT_RIGHT, buf);
    }
    Rect tr = SR(52, 498, 536, 10);
    gfx_round(tr, S(5), RGBA(255, 255, 255, 22));
    if (g_target >= 0) {
        int fw = (int)((float)tr.w * g_shown / 100.f);
        if (fw < tr.h) fw = g_shown > 0.5f ? tr.h : 0;
        if (fw > 0) {
            gfx_round((Rect){tr.x - S(2), tr.y - S(3), fw + S(4), tr.h + S(6)}, S(8), RGBA(61, 220, 151, 28));
            gfx_round((Rect){tr.x, tr.y, fw, tr.h}, S(5), HEX(ACCENT));
        }
    } else {
        int sw = tr.w * 3 / 10, x = (int)((float)(tr.w - sw) * (0.5f - 0.5f * cosf(g_phase)));
        gfx_round((Rect){tr.x + x, tr.y, sw, tr.h}, S(5), HEX(ACCENT));
    }
    txt(F_SUB, 52, 518, 400, 24, MUTED, TL, g_detail);
    button(B_CANCEL, 496, 514, 92, 32, F_LABEL, L"Cancel", 1);
}

static void draw_done(void) {
    draw_header(L"Done. One more step: put it on your SD card.");
    int ix = 272;
    for (int i = 0; i < 8; i++) gfx_round(SR(ix - 6 - i * 3, 118 - 6 - i * 3, 108 + i * 6, 108 + i * 6), S(26 + i * 3), RGBA(61, 220, 151, 4));
    const Image *ic = g_game_icon.px ? &g_game_icon : &g_orb;
    if (ic->px) gfx_image(ic, SR(ix, 118, 96, 96), S(22), 255);
    gfx_circle(S(ix + 92), S(118 + 92), S(15), HEX(0x17191a));
    gfx_circle(S(ix + 92), S(118 + 92), S(12), HEX(ACCENT));
    txt(F_BTN, ix + 80, 118 + 80, 24, 24, INK, TC, L"\x2713");
    txt(F_TITLE, 32, 228, 576, 36, 0xffffff, TC, g_info_name);
    wchar_t sub[160];
    _snwprintf(sub, 160, L"%ls  \x00b7  %ls", g_info_ver, g_info_id);
    txt(F_SUB, 32, 264, 576, 22, MUTED, TC, sub);
    Rect c = SR(32, 306, 576, 168);
    card(c, 16, 12, 28);
    wchar_t path[1100];
    _snwprintf(path, 1100, L"%ls\\switch\\seedswap", outdir());
    txt(F_LABEL, 52, 320, 540, 18, MUTED, TL, L"READY IN");
    txt(F_MED, 52, 340, 536, 24, 0xffffff, TP, path);
    txt(F_LABEL, 52, 374, 540, 18, MUTED, TL, L"TO COPY");
    txt(F_MED, 52, 394, 536, 24, 0xffffff, TL, g_size_text);
    DWORD t = GetDriveTypeW((wchar_t[]){g_out[0], L':', L'\\', 0});
    bool sd = g_out[1] == L':' && t == DRIVE_REMOVABLE;
    txt(F_SUB, 52, 426, 536, 40, ACCENT, DT_WORDBREAK,
        sd ? L"It's already on the card. Eject it, put it in your Switch 2 and open SeedSwap: it will offer to add the game to HOME."
           : L"Copy the switch folder onto the root of your SD card, then open SeedSwap on the console: it will offer to add the game to HOME.");
    button(B_OPEN, 32, 494, 282, 52, F_BTN, L"Open output folder", 0);
    button(B_AGAIN, 326, 494, 282, 52, F_BTN, L"Prepare another", 1);
}

static void draw_err(void) {
    draw_header(L"This one didn't work.");
    for (int i = 0; i < 8; i++) gfx_circle(S(320), S(160), S(46 + i * 4), RGBA(255, 107, 107, 5));
    gfx_circle(S(320), S(160), S(40), RGBA(255, 107, 107, 60));
    gfx_circle(S(320), S(160), S(34), HEX(0x2a1a1c));
    txt(F_TITLE, 290, 135, 60, 50, BAD, TC, L"!");
    txt(F_TITLE, 32, 222, 576, 36, 0xffffff, TC, L"Something went wrong");
    Rect c = SR(32, 274, 576, 150);
    card(c, 16, 12, 28);
    txt(F_BODY, 52, 290, 536, 160, 0xdfe3e5, DT_WORDBREAK | DT_END_ELLIPSIS, g_err);
    button(B_BACK, 32, 494, 576, 52, F_BTN, L"Back", 0);
}

static void draw_ui(void) {
    g_nbtn = g_ntxt = 0;
    gfx_clear_gradient(HEX(0x1f2325), HEX(0x131516));
    switch (g_state) {
    case ST_RUN: draw_run(); break;
    case ST_DONE: draw_done(); break;
    case ST_ERR: draw_err(); break;
    default: draw_idle();
    }
    txt(F_LABEL, 32, 570, 576, 20, DIM, TC, L"Your keys never leave this PC: they're copied to a temporary folder while working, then deleted.");
}

typedef struct {
    HDC dc;
    HBITMAP bmp, old;
    uint32_t *bits, *canvas;
    int w, h;
} Surface;

static void surf_free(Surface *s) {
    if (s->dc) { SelectObject(s->dc, s->old); DeleteDC(s->dc); }
    if (s->bmp) DeleteObject(s->bmp);
    free(s->canvas);
    memset(s, 0, sizeof(*s));
}

static bool surf_make(Surface *s, HDC like, int w, int h) {
    surf_free(s);
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0}}};
    s->dc = CreateCompatibleDC(like);
    s->bmp = CreateDIBSection(s->dc, &bi, DIB_RGB_COLORS, (void **)&s->bits, NULL, 0);
    s->canvas = malloc((size_t)w * (size_t)h * 4);
    if (!s->dc || !s->bmp || !s->canvas) return false;
    s->old = SelectObject(s->dc, s->bmp);
    SetBkMode(s->dc, TRANSPARENT);
    s->w = w;
    s->h = h;
    return true;
}

static void render(Surface *s) {
    Canvas c = {s->canvas, s->w, s->h, s->w};
    gfx_begin(&c);
    draw_ui();
    size_t n = (size_t)s->w * (size_t)s->h;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = s->canvas[i];
        s->bits[i] = ((p & 0xff) << 16) | (p & 0xff00) | ((p >> 16) & 0xff);
    }
    for (int i = 0; i < g_ntxt; i++) {
        Txt *t = &g_txt[i];
        SelectObject(s->dc, g_font[t->font]);
        SetTextColor(s->dc, t->c);
        DrawTextW(s->dc, t->s, -1, &t->r, t->fmt);
    }
}

static void make_fonts(void) {
    static const struct { const wchar_t *fam; int px; } F[F_N] = {
        {L"SeedSwap Ubuntu Regular", 15}, {L"SeedSwap Ubuntu Medium", 15}, {L"SeedSwap Ubuntu Bold", 11},
        {L"SeedSwap Ubuntu Bold", 26},    {L"SeedSwap Ubuntu Bold", 16},   {L"SeedSwap Ubuntu Regular", 14},
        {L"SeedSwap Ubuntu Bold", 19},
    };
    for (int i = 0; i < F_N; i++) {
        if (g_font[i]) DeleteObject(g_font[i]);
        g_font[i] = CreateFontW(-S(F[i].px), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, F[i].fam);
    }
}

static void load_fonts_once(void) {
    DWORD n;
    AddFontMemResourceEx((PVOID)font_regular, (DWORD)font_regular_size, NULL, &n);
    AddFontMemResourceEx((PVOID)font_medium, (DWORD)font_medium_size, NULL, &n);
    AddFontMemResourceEx((PVOID)font_bold, (DWORD)font_bold_size, NULL, &n);
}

static void load_orb(void) {
    HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(2), (LPCWSTR)RT_RCDATA);
    HGLOBAL h = r ? LoadResource(g_inst, r) : NULL;
    Image full = {0};
    if (!h || !img_decode_jpeg(LockResource(h), (int)SizeofResource(g_inst, r), &full)) return;
    Image crop = {160, 160, malloc(160 * 160 * 4)};
    if (crop.px)
        for (int y = 0; y < 160; y++)
            memcpy(crop.px + y * 160, full.px + (12 + y) * full.w + 48, 160 * 4);
    img_free(&full);
    if (crop.px) {
        img_scale(&crop, 160, 160, &g_orb);
        free(crop.px);
    }
}

static void set_path(wchar_t *dst, const wchar_t *src) {
    wcsncpy(dst, src, 1023);
    dst[1023] = 0;
    size_t n = wcslen(dst);
    while (n > 3 && (dst[n - 1] == L'\\' || dst[n - 1] == L'/')) dst[--n] = 0;
    if (n == 2 && dst[1] == L':') wcscat(dst, L"\\");
}

static void parent_of(const wchar_t *p, wchar_t *o) {
    wcscpy(o, p);
    wchar_t *s = wcsrchr(o, L'\\');
    if (s && s > o + 2) *s = 0;
    else if (s) s[1] = 0;
}

static bool game_ext(const wchar_t *n) {
    return ext_is(n, L".nsp") || ext_is(n, L".nsz") || ext_is(n, L".xci") || ext_is(n, L".xcz") || ext_is(n, L".nup");
}

static bool istr(const wchar_t *h, const wchar_t *n) {
    size_t l = wcslen(n);
    for (; *h; h++)
        if (!_wcsnicmp(h, n, l)) return true;
    return false;
}

static bool title_id_of(const wchar_t *path, wchar_t id[17]) {
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    for (const wchar_t *p = name; *p; p++) {
        if (*p != L'[') continue;
        int i = 0;
        while (i < 16 && iswxdigit(p[1 + i])) i++;
        if (i == 16 && p[17] == L']') {
            wmemcpy(id, p + 1, 16);
            id[16] = 0;
            return true;
        }
    }
    return false;
}

static void find_game_file(const wchar_t *dir, const wchar_t *id, bool recurse, wchar_t *best) {
    wchar_t pat[1200];
    _snwprintf(pat, 1200, L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == L'.') continue;
        wchar_t full[1200];
        _snwprintf(full, 1200, L"%ls\\%ls", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recurse) find_game_file(full, id, false, best);
        } else if (game_ext(fd.cFileName) && istr(fd.cFileName, id) && (!best[0] || _wcsicmp(full, best) > 0)) {
            wcsncpy(best, full, 1023);
            best[1023] = 0;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void guess_update(void) {
    g_upd[0] = 0;
    wchar_t id[17];
    if (!g_base[0] || is_nup() || !title_id_of(g_base, id) || wcscmp(id + 13, L"000")) return;
    wcscpy(id + 13, L"800");
    wchar_t dir[1024], up[1024], best[1024] = L"";
    parent_of(g_base, dir);
    find_game_file(dir, id, true, best);
    parent_of(dir, up);
    if (!best[0] && wcscmp(up, dir)) find_game_file(up, id, true, best);
    if (best[0] && _wcsicmp(best, g_base)) wcscpy(g_upd, best);
}

static void guess_keys(void) {
    wchar_t d[3][1024];
    parent_of(g_base, d[0]);
    parent_of(d[0], d[1]);
    parent_of(d[1], d[2]);
    static const wchar_t *sub[] = {L"", L"\\Keys", L"\\keys"};
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) {
            wchar_t p[1100];
            _snwprintf(p, 1100, L"%ls%ls", d[i], sub[k]);
            if (has_file(p, L"prod.keys")) { set_path(g_keys, p); return; }
        }
    wchar_t home[MAX_PATH];
    if (GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH)) {
        wcscat(home, L"\\.switch");
        if (has_file(home, L"prod.keys")) set_path(g_keys, home);
    }
}

static void guess_out(void) {
    wchar_t drives[256];
    DWORD n = GetLogicalDriveStringsW(255, drives);
    wchar_t first[8] = L"";
    for (wchar_t *d = drives; n && *d; d += wcslen(d) + 1) {
        if (GetDriveTypeW(d) != DRIVE_REMOVABLE) continue;
        wchar_t sw[16];
        _snwprintf(sw, 16, L"%ls", d);
        if (!first[0]) wcscpy(first, d);
        if (is_dir((wchar_t[]){d[0], L':', L'\\', L's', L'w', L'i', L't', L'c', L'h', 0})) {
            set_path(g_out, sw);
            return;
        }
    }
    if (first[0]) set_path(g_out, first);
}

static void settings_path(wchar_t *o) {
    wchar_t a[MAX_PATH];
    if (!GetEnvironmentVariableW(L"APPDATA", a, MAX_PATH)) a[0] = 0;
    _snwprintf(o, 1000, L"%ls\\SeedSwap Prepare", a);
    CreateDirectoryW(o, NULL);
    wcscat(o, L"\\settings.ini");
}

static void settings_load(void) {
    wchar_t p[1024], v[1024];
    settings_path(p);
    GetPrivateProfileStringW(L"prepare", L"keys", L"", v, 1024, p);
    if (v[0] && has_file(v, L"prod.keys")) set_path(g_keys, v);
    GetPrivateProfileStringW(L"prepare", L"out", L"", v, 1024, p);
    if (v[0] && is_dir(v)) set_path(g_out, v);
}

static void settings_save(void) {
    wchar_t p[1024];
    settings_path(p);
    if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) {
        HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            WORD bom = 0xfeff;
            DWORD w;
            WriteFile(h, &bom, 2, &w, NULL);
            CloseHandle(h);
        }
    }
    WritePrivateProfileStringW(L"prepare", L"keys", g_keys, p);
    WritePrivateProfileStringW(L"prepare", L"out", g_out, p);
}

static bool pick(bool folder, const wchar_t *title, const wchar_t *start, wchar_t *out) {
    IFileOpenDialog *d = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return false;
    DWORD o = 0;
    d->lpVtbl->GetOptions(d, &o);
    d->lpVtbl->SetOptions(d, o | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
    d->lpVtbl->SetTitle(d, title);
    if (!folder) {
        COMDLG_FILTERSPEC f[2] = {{L"Switch game dumps", L"*.nsp;*.nsz;*.xci;*.xcz;*.nup"}, {L"All files", L"*.*"}};
        d->lpVtbl->SetFileTypes(d, 2, f);
    }
    if (start && start[0]) {
        IShellItem *si = NULL;
        if (SUCCEEDED(SHCreateItemFromParsingName(start, NULL, &IID_IShellItem, (void **)&si))) {
            d->lpVtbl->SetFolder(d, si);
            si->lpVtbl->Release(si);
        }
    }
    bool ok = false;
    if (SUCCEEDED(d->lpVtbl->Show(d, g_hwnd))) {
        IShellItem *it = NULL;
        if (SUCCEEDED(d->lpVtbl->GetResult(d, &it))) {
            wchar_t *p = NULL;
            if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &p))) {
                set_path(out, p);
                CoTaskMemFree(p);
                ok = true;
            }
            it->lpVtbl->Release(it);
        }
    }
    d->lpVtbl->Release(d);
    return ok;
}

static void set_game(const wchar_t *p) {
    set_path(g_base, p);
    parent_of(g_base, g_game_dir);
    guess_update();
    if (!g_keys[0] || !has_file(g_keys, L"prod.keys")) guess_keys();
    if (!g_out[0]) guess_out();
}

typedef struct {
    HANDLE h;
    char kind;
    unsigned gen;
} Reader;

static void post_line(const Reader *r, const char *line) {
    char *m;
    if (line[0] == '@' && line[1]) m = _strdup(line + 1);
    else if (r->kind == 'e' && line[0]) {
        m = malloc(strlen(line) + 3);
        if (m) sprintf(m, "L %s", line);
    } else return;
    if (m && !PostMessageW(g_hwnd, WM_LINE, r->gen, (LPARAM)m)) free(m);
}

static DWORD WINAPI reader_main(LPVOID p) {
    Reader *r = p;
    char buf[4096], line[2048];
    size_t n = 0;
    DWORD got;
    while (ReadFile(r->h, buf, sizeof(buf), &got, NULL) && got) {
        for (DWORD i = 0; i < got; i++) {
            if (buf[i] == '\n' || buf[i] == '\r') {
                if (n) { line[n] = 0; post_line(r, line); n = 0; }
            } else if (n < sizeof(line) - 1) line[n++] = buf[i];
        }
    }
    if (n) { line[n] = 0; post_line(r, line); }
    CloseHandle(r->h);
    return 0;
}

typedef struct {
    HANDLE proc, rd[2];
    unsigned gen;
} Waiter;

static DWORD WINAPI waiter_main(LPVOID p) {
    Waiter *w = p;
    WaitForSingleObject(w->proc, INFINITE);
    WaitForMultipleObjects(2, w->rd, TRUE, 5000);
    CloseHandle(w->rd[0]);
    CloseHandle(w->rd[1]);
    PostMessageW(g_hwnd, WM_FINISHED, w->gen, (LPARAM)w->proc);
    free(w);
    return 0;
}

static void slashes(wchar_t *d, size_t n, const wchar_t *s) {
    wcsncpy(d, s, n - 1);
    d[n - 1] = 0;
    for (wchar_t *p = d; *p; p++)
        if (*p == L'\\') *p = L'/';
}

static void tb_state(TBPFLAG f, int pct) {
    if (!g_tb) return;
    g_tb->lpVtbl->SetProgressState(g_tb, g_hwnd, f);
    if (f == TBPF_NORMAL) g_tb->lpVtbl->SetProgressValue(g_tb, g_hwnd, (ULONGLONG)pct, 100);
}

static void to_state(int st) {
    g_state = st;
    g_hot = 0;
    if (st == ST_RUN) SetTimer(g_hwnd, 1, 16, NULL);
    else KillTimer(g_hwnd, 1);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void start_run(void) {
    wchar_t exe[1024], a[5][1100], cmd[6000];
    GetModuleFileNameW(NULL, exe, 1024);
    slashes(a[0], 1100, g_out);
    slashes(a[1], 1100, g_keys);
    slashes(a[2], 1100, g_base);
    slashes(a[3], 1100, g_upd);
    if (is_nup()) a[3][0] = 0;
    _snwprintf(cmd, 6000, L"\"%ls\" prepare --out \"%ls\" --keys \"%ls\" \"%ls\" %ls%ls%ls--machine", exe, a[0], a[1], a[2],
               a[3][0] ? L"\"" : L"", a[3][0] ? a[3] : L"", a[3][0] ? L"\" " : L"");
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE rd[2], wr[2];
    if (!CreatePipe(&rd[0], &wr[0], &sa, 0) || !CreatePipe(&rd[1], &wr[1], &sa, 0)) return;
    SetHandleInformation(rd[0], HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(rd[1], HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr[0];
    si.hStdError = wr[1];
    si.hStdInput = NULL;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(wr[0]);
    CloseHandle(wr[1]);
    if (!ok) {
        CloseHandle(rd[0]);
        CloseHandle(rd[1]);
        wcscpy(g_err, L"The converter couldn't be started.");
        to_state(ST_ERR);
        return;
    }
    CloseHandle(pi.hThread);
    settings_save();
    g_gen++;
    g_proc = pi.hProcess;
    g_step = 1;
    g_steps = 2;
    g_step_text[0] = g_detail[0] = g_err[0] = 0;
    g_target = -1;
    g_shown = 0;
    g_got_done = false;
    if (g_game_icon.px) { img_free(&g_game_icon); memset(&g_game_icon, 0, sizeof(g_game_icon)); }
    static Reader rds[2];
    rds[0] = (Reader){rd[0], 'o', g_gen};
    rds[1] = (Reader){rd[1], 'e', g_gen};
    Waiter *w = calloc(1, sizeof(*w));
    w->proc = pi.hProcess;
    w->gen = g_gen;
    w->rd[0] = CreateThread(NULL, 0, reader_main, &rds[0], 0, NULL);
    w->rd[1] = CreateThread(NULL, 0, reader_main, &rds[1], 0, NULL);
    CloseHandle(CreateThread(NULL, 0, waiter_main, w, 0, NULL));
    tb_state(TBPF_INDETERMINATE, 0);
    to_state(ST_RUN);
}

static void remove_staging(void) {
    wchar_t p[1200] = {0};
    _snwprintf(p, 1100, L"%ls\\.seedswap-staging", outdir());
    p[wcslen(p) + 1] = 0;
    SHFILEOPSTRUCTW op = {0};
    op.wFunc = FO_DELETE;
    op.pFrom = p;
    op.fFlags = FOF_NO_UI | FOF_NOCONFIRMATION | FOF_SILENT;
    SHFileOperationW(&op);
}

static void cancel_run(void) {
    if (!g_proc) return;
    g_gen++;
    TerminateProcess(g_proc, 1);
    WaitForSingleObject(g_proc, 5000);
    g_proc = NULL;
    remove_staging();
}

static unsigned long long dir_size(const wchar_t *dir) {
    unsigned long long total = 0;
    wchar_t pat[1300];
    _snwprintf(pat, 1300, L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.cFileName[0] == L'.' && (!fd.cFileName[1] || (fd.cFileName[1] == L'.' && !fd.cFileName[2]))) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            wchar_t sub[1300];
            _snwprintf(sub, 1300, L"%ls\\%ls", dir, fd.cFileName);
            total += dir_size(sub);
        } else total += ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

static void load_game_icon(void) {
    wchar_t p[1300];
    _snwprintf(p, 1300, L"%ls\\switch\\seedswap\\games\\%ls\\icon.jpg", outdir(), g_info_id);
    FILE *f = _wfopen(p, L"rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = n > 0 && n < (8 << 20) ? malloc((size_t)n) : NULL;
    if (d && fread(d, 1, (size_t)n, f) == (size_t)n) img_decode_jpeg(d, (int)n, &g_game_icon);
    free(d);
    fclose(f);
}

static void wide(const char *u, wchar_t *o, int n) {
    if (!MultiByteToWideChar(CP_UTF8, 0, u, -1, o, n)) o[0] = 0;
    o[n - 1] = 0;
}

static void on_line(char *m) {
    char kind = m[0];
    const char *p = m[1] ? m + 2 : m + 1;
    if (kind == 'S') {
        int a = 0, b = 0, k = 0;
        if (sscanf(p, "%d %d %n", &a, &b, &k) >= 2) {
            g_step = a;
            g_steps = b;
            wide(p + k, g_step_text, 160);
            g_target = -1;
            g_shown = 0;
            g_detail[0] = 0;
        }
    } else if (kind == 'P') {
        char *e;
        long pct = strtol(p, &e, 10);
        g_target = (int)pct < 0 ? -1 : (int)pct;
        wide(*e == ' ' ? e + 1 : e, g_detail, 260);
        tb_state(pct < 0 ? TBPF_INDETERMINATE : TBPF_NORMAL, (int)pct);
    } else if (kind == 'E') {
        wide(p, g_err, 1024);
    } else if (kind == 'L') {
        if (!g_err[0]) wide(p, g_err, 1024);
    } else if (kind == 'D') {
        wchar_t w[600];
        wide(p, w, 600);
        wchar_t *f[4] = {w, NULL, NULL, NULL};
        int k = 0;
        for (wchar_t *c = w; *c && k < 3; c++)
            if (*c == L'|') { *c = 0; f[++k] = c + 1; }
        if (k == 3) {
            wcsncpy(g_info_id, f[0], 39);
            wcsncpy(g_info_app, f[1], 39);
            wcsncpy(g_info_name, f[2], 159);
            wcsncpy(g_info_ver, f[3], 63);
            g_got_done = true;
        }
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void on_finished(unsigned gen, HANDLE proc) {
    DWORD code = 1;
    GetExitCodeProcess(proc, &code);
    CloseHandle(proc);
    if (gen != g_gen || g_state != ST_RUN) return;
    g_proc = NULL;
    if (code == 0 && g_got_done) {
        wchar_t a[40], b[40], d[1300];
        _snwprintf(d, 1300, L"%ls\\switch\\seedswap\\games\\%ls", outdir(), g_info_id);
        unsigned long long gs = dir_size(d);
        _snwprintf(d, 1300, L"%ls\\switch\\seedswap\\prepared\\%ls", outdir(), g_info_app);
        unsigned long long ps = dir_size(d);
        fmt_size(gs + ps, a, 40);
        fmt_size(gs, b, 40);
        wchar_t c[40];
        fmt_size(ps, c, 40);
        _snwprintf(g_size_text, 160, L"%ls   (%ls game files, %ls for HOME)", a, b, c);
        load_game_icon();
        tb_state(TBPF_NOPROGRESS, 0);
        to_state(ST_DONE);
        FLASHWINFO fw = {sizeof(fw), g_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0};
        FlashWindowEx(&fw);
    } else {
        if (!g_err[0]) _snwprintf(g_err, 1024, L"The converter stopped unexpectedly (exit code %lu).", (unsigned long)code);
        remove_staging();
        tb_state(TBPF_ERROR, 100);
        to_state(ST_ERR);
    }
}

static Surface g_surf;

static void click(int id) {
    wchar_t p[1024];
    switch (id) {
    case B_GAME:
        if (pick(false, L"Choose the game", g_game_dir, p)) set_game(p);
        break;
    case B_UPD:
        if (pick(false, L"Choose the update", g_game_dir, p)) set_path(g_upd, p);
        break;
    case B_UPD_CLEAR: g_upd[0] = 0; break;
    case B_KEYS:
        if (pick(true, L"Choose the folder that holds prod.keys", g_keys, p)) set_path(g_keys, p);
        break;
    case B_OUT:
        if (pick(true, L"Choose where to put the prepared files (your SD card, or any folder)", g_out, p)) set_path(g_out, p);
        break;
    case B_GO:
        if (!not_ready()) start_run();
        break;
    case B_CANCEL:
        cancel_run();
        tb_state(TBPF_NOPROGRESS, 0);
        to_state(ST_IDLE);
        break;
    case B_OPEN: ShellExecuteW(g_hwnd, L"open", g_out, NULL, NULL, SW_SHOWNORMAL); break;
    case B_AGAIN:
        g_base[0] = g_upd[0] = 0;
        if (g_game_icon.px) { img_free(&g_game_icon); memset(&g_game_icon, 0, sizeof(g_game_icon)); }
        to_state(ST_IDLE);
        break;
    case B_BACK:
        tb_state(TBPF_NOPROGRESS, 0);
        to_state(ST_IDLE);
        break;
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void on_drop(HDROP d) {
    UINT n = DragQueryFileW(d, 0xffffffff, NULL, 0);
    for (UINT i = 0; i < n; i++) {
        wchar_t p[1024];
        if (!DragQueryFileW(d, i, p, 1024)) continue;
        if (g_state != ST_IDLE) break;
        if (is_dir(p)) {
            if (has_file(p, L"prod.keys")) set_path(g_keys, p);
            else set_path(g_out, p);
        } else if (ext_is(p, L".keys")) {
            parent_of(p, g_keys);
        } else if (game_ext(p)) {
            wchar_t id[17];
            bool upd = g_base[0] && !is_nup() && title_id_of(p, id) && !wcscmp(id + 13, L"800");
            if (upd) set_path(g_upd, p);
            else set_game(p);
        }
    }
    DragFinish(d);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void dark_title(HWND h) {
    BOOL on = TRUE;
    DwmSetWindowAttribute(h, 20, &on, sizeof(on));
    COLORREF cap = cref(0x1f2325), txtc = cref(0xe8ecee);
    DwmSetWindowAttribute(h, 35, &cap, sizeof(cap));
    DwmSetWindowAttribute(h, 36, &txtc, sizeof(txtc));
}

static void fit_window(HWND h, RECT *suggested) {
    DWORD style = (DWORD)GetWindowLongPtrW(h, GWL_STYLE);
    RECT r = {0, 0, S(VIEW_W), S(VIEW_H)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, (UINT)g_dpi);
    if (suggested) SetWindowPos(h, NULL, suggested->left, suggested->top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    else SetWindowPos(h, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE:
        g_hwnd = h;
        g_dpi = (int)GetDpiForWindow(h);
        dark_title(h);
        DragAcceptFiles(h, TRUE);
        ChangeWindowMessageFilterEx(h, WM_DROPFILES, MSGFLT_ALLOW, NULL);
        ChangeWindowMessageFilterEx(h, 0x0049 /* WM_COPYGLOBALDATA */, MSGFLT_ALLOW, NULL);
        make_fonts();
        CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, &IID_ITaskbarList3, (void **)&g_tb);
        if (g_tb) g_tb->lpVtbl->HrInit(g_tb);
        return 0;
    case WM_DPICHANGED:
        g_dpi = HIWORD(wp);
        make_fonts();
        fit_window(h, (RECT *)lp);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        if (cr.right > 0 && cr.bottom > 0) {
            if (g_surf.w != cr.right || g_surf.h != cr.bottom) surf_make(&g_surf, dc, cr.right, cr.bottom);
            if (g_surf.dc) {
                render(&g_surf);
                BitBlt(dc, 0, 0, cr.right, cr.bottom, g_surf.dc, 0, 0, SRCCOPY);
            }
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER:
        if (g_state == ST_RUN) {
            float t = g_target < 0 ? 0 : (float)g_target;
            g_shown += (t - g_shown) * 0.16f;
            g_phase += 0.07f;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        int id = hit((short)LOWORD(lp), (short)HIWORD(lp));
        if (id != g_hot) {
            g_hot = id;
            InvalidateRect(h, NULL, FALSE);
        }
        TRACKMOUSEEVENT te = {sizeof(te), TME_LEAVE, h, 0};
        TrackMouseEvent(&te);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_hot = 0;
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && g_hot) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
        break;
    case WM_LBUTTONDOWN:
        g_down = hit((short)LOWORD(lp), (short)HIWORD(lp));
        SetCapture(h);
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        int id = hit((short)LOWORD(lp), (short)HIWORD(lp));
        if (id && id == g_down) click(id);
        g_down = 0;
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_RETURN && g_state == ST_IDLE && !not_ready()) click(B_GO);
        else if (wp == VK_ESCAPE && g_state == ST_RUN) click(B_CANCEL);
        return 0;
    case WM_DROPFILES: on_drop((HDROP)wp); return 0;
    case WM_LINE:
        if ((unsigned)wp == g_gen && g_state == ST_RUN) on_line((char *)lp);
        free((char *)lp);
        return 0;
    case WM_APP + 9: click(B_GO); return 0;
    case WM_FINISHED: on_finished((unsigned)wp, (HANDLE)lp); return 0;
    case WM_CLOSE:
        if (g_state == ST_RUN) cancel_run();
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void png_out(void *ctx, void *data, int size) { fwrite(data, 1, (size_t)size, ctx); }

static int shot(const wchar_t *file, const wchar_t *what, int dpi) {
    g_dpi = dpi;
    load_fonts_once();
    make_fonts();
    load_orb();
    if (!wcscmp(what, L"filled") || !wcscmp(what, L"run") || !wcscmp(what, L"done") || !wcscmp(what, L"error")) {
        wcscpy(g_base, L"D:\\Dumps\\Sonic Mania [01009AA000FAA000][v0][Base]\\Sonic Mania [01009AA000FAA000][v0][Base].nsp");
        wcscpy(g_upd, L"D:\\Dumps\\Sonic Mania [01009AA000FAA800][v131072][1.04][UPD]\\Sonic Mania [01009AA000FAA800][v131072][1.04][UPD].nsp");
        wcscpy(g_keys, L"D:\\Keys");
        wcscpy(g_out, L"E:\\");
    }
    if (!wcscmp(what, L"run")) {
        g_state = ST_RUN;
        g_step = 1;
        g_steps = 3;
        g_target = 62;
        g_shown = 62;
        wcscpy(g_step_text, L"Converting the game");
        wcscpy(g_detail, L"Copying the game's files (romfs)");
    }
    if (!wcscmp(what, L"done")) {
        g_state = ST_DONE;
        wcscpy(g_info_name, L"Sonic Mania");
        wcscpy(g_info_ver, L"v1.04");
        wcscpy(g_info_id, L"01009aa000faa000");
        wcscpy(g_size_text, L"230.6 MB   (208.8 MB game files, 21.8 MB for HOME)");
    }
    if (!wcscmp(what, L"error")) {
        g_state = ST_ERR;
        wcscpy(g_err, L"prod.keys doesn't have the key needed for this game (master_key_0f). Dump the keys again from a console on a recent firmware.");
    }
    HDC sd = GetDC(NULL);
    Surface s = {0};
    bool ok = surf_make(&s, sd, S(VIEW_W), S(VIEW_H));
    ReleaseDC(NULL, sd);
    if (!ok) return 1;
    render(&s);
    size_t n = (size_t)s.w * (size_t)s.h;
    unsigned char *rgb = malloc(n * 3);
    for (size_t i = 0; i < n; i++) {
        uint32_t p = s.bits[i];
        rgb[i * 3] = (unsigned char)(p >> 16);
        rgb[i * 3 + 1] = (unsigned char)(p >> 8);
        rgb[i * 3 + 2] = (unsigned char)p;
    }
    FILE *f = _wfopen(file, L"wb");
    int r = f && stbi_write_png_to_func(png_out, f, s.w, s.h, 3, rgb, s.w * 3) ? 0 : 1;
    if (f) fclose(f);
    free(rgb);
    return r;
}

static void std_handle(int fd, DWORD which, bool *attached) {
    HANDLE h = GetStdHandle(which);
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) {
        if ((HANDLE)_get_osfhandle(fd) == h) { _setmode(fd, _O_BINARY); return; }
        int f = _open_osfhandle((intptr_t)h, _O_BINARY);
        if (f >= 0) { _dup2(f, fd); return; }
    }
    if (!*attached) *attached = AttachConsole(ATTACH_PARENT_PROCESS);
    if (*attached) freopen("CONOUT$", "w", fd == 1 ? stdout : stderr);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev;
    (void)cmd;
    g_inst = inst;
    int argc = 0;
    wchar_t **argw = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argw && argc >= 3 && !wcscmp(argw[1], L"--shot")) return shot(argw[2], argc > 3 ? argw[3] : L"idle", argc > 4 ? _wtoi(argw[4]) : 96);
    if (argw && argc > 1) {
        bool attached = false;
        std_handle(1, STD_OUTPUT_HANDLE, &attached);
        std_handle(2, STD_ERROR_HANDLE, &attached);
        char **argv = calloc((size_t)argc + 1, sizeof(char *));
        for (int i = 0; i < argc; i++) {
            int n = WideCharToMultiByte(CP_UTF8, 0, argw[i], -1, NULL, 0, NULL, NULL);
            argv[i] = malloc((size_t)n);
            WideCharToMultiByte(CP_UTF8, 0, argw[i], -1, argv[i], n, NULL, NULL);
        }
        int rc = pc_main(argc, argv);
        fflush(stdout);
        fflush(stderr);
        return rc;
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    load_fonts_once();
    load_orb();
    settings_load();
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = L"SeedSwapPrepare";
    RegisterClassExW(&wc);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"SeedSwap Prepare", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, NULL, NULL, inst, NULL);
    if (!h) return 1;
    fit_window(h, NULL);
    RECT wr, wa;
    GetWindowRect(h, &wr);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(h, NULL, wa.left + ((wa.right - wa.left) - (wr.right - wr.left)) / 2,
                 wa.top + ((wa.bottom - wa.top) - (wr.bottom - wr.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ShowWindow(h, show);
    {
        wchar_t tb[1024], tk[1024], to[1024];
        if (GetEnvironmentVariableW(L"SEEDSWAP_GUI_TEST_BASE", tb, 1024) && GetEnvironmentVariableW(L"SEEDSWAP_GUI_TEST_KEYS", tk, 1024) &&
            GetEnvironmentVariableW(L"SEEDSWAP_GUI_TEST_OUT", to, 1024)) {
            set_game(tb);
            set_path(g_keys, tk);
            set_path(g_out, to);
            PostMessageW(h, WM_APP + 9, 0, 0);
        }
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
