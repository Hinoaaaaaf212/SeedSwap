/* Host-side virtual test for zero-intermediate-file HOME streaming of bundled-DLC NUPs.
 *
 * Links the REAL SeedSwap nup.c / aoc.c / crypto.c / wb.c / home_prebuild.c and stubs only
 * the Switch platform / VFS / HOME-content layers.  No .nup is modified and no gigabytes are
 * written to an SD card.
 *
 * Build (in nx2-devkit Docker, host gcc):
 *   gcc -O2 -std=gnu11 -D_FILE_OFFSET_BITS=64 -I../source -I<zstd include> \
 *       virtual_dlc_test.c ../seedswap/source/nup.c ../seedswap/source/aoc.c ../seedswap/source/crypto.c \
 *       ../seedswap/source/wb.c ../seedswap/source/home_prebuild.c \
 *       /usr/lib/x86_64-linux-gnu/libzstd.so.1 -lpthread -o virtual_dlc_test
 *
 * Usage:
 *   virtual_dlc_test toc  <file.nup> [...]   # TOC-only exact write-sequence replay
 *   virtual_dlc_test full <file.nup> [...]   # full payload, old vs new bit-for-bit compare
 */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../seedswap/source/nup.c"
#include "../seedswap/source/nup_stream.c"
#include "../seedswap/source/aoc.h"
#include "../seedswap/source/home_prebuild.h"
#include "../seedswap/source/wb.h"

/* ------------------------------------------------------------------ platform stubs */
char SS_ROOT[SS_PATH_MAX] = "/switch/seedswap", SS_CONFIG[SS_PATH_MAX] = "/config/seedswap";
char NSP_DIR[SS_PATH_MAX], HOME_DIR[SS_PATH_MAX], HOSTS_DIR[SS_PATH_MAX], MODS_DIR[SS_PATH_MAX];
char NUPKG_DIR[SS_PATH_MAX], KLFS_HOSTS_INI[SS_PATH_MAX], COMPAT_PATCHER[SS_PATH_MAX], COMPAT_PATCHER_TRY[SS_PATH_MAX];
char LEGACY_HOST_NPDM[SS_PATH_MAX], CONFIG_INI[SS_PATH_MAX], LOG_PATH[SS_PATH_MAX], GAMES_DIR[SS_PATH_MAX];
char SAVES_DIR[SS_PATH_MAX], BACKUPS_DIR[SS_PATH_MAX], SYSTEM_DIR[SS_PATH_MAX], STATE_INI[SS_PATH_MAX];
char JOURNAL_INI[SS_PATH_MAX];

#define align16u(v) (((v) + 15ull) & ~15ull)
static int g_verbose = 0, g_reorder_mode = 0;
static uint64_t g_probe_read_off = 0, g_probe_read_len = 0;
void app_log(const char *fmt, ...) {
    if (!g_verbose) return;
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap);
}
uint64_t plat_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
int vfs_stat(VfsRoot r, const char *path, bool *is_dir, int64_t *size) { (void)r; (void)path; (void)is_dir; (void)size; return -1; }
int vfs_list(VfsRoot r, const char *dir, VfsEntry **out, int *count) { (void)r; (void)dir; (void)out; (void)count; return -1; }
int vfs_create(VfsRoot r, const char *path, int64_t size) { (void)r; (void)path; (void)size; return -1; }
VfsFile *vfs_open(VfsRoot r, const char *path, bool write) { (void)r; (void)path; (void)write; return NULL; }
int vfs_read(VfsFile *f, int64_t off, void *buf, size_t n, size_t *got) { (void)f; (void)off; (void)buf; (void)n; (void)got; return -1; }
int vfs_write(VfsFile *f, int64_t off, const void *buf, size_t n) { (void)f; (void)off; (void)buf; (void)n; return -1; }
int vfs_flush(VfsFile *f) { (void)f; return -1; }
int64_t vfs_size(VfsFile *f) { (void)f; return -1; }
void vfs_close(VfsFile *f) { (void)f; }
int vfs_mkdir(VfsRoot r, const char *path) { (void)r; (void)path; return -1; }
int vfs_delete(VfsRoot r, const char *path) { (void)r; (void)path; return -1; }
int vfs_rmtree(VfsRoot r, const char *path) { (void)r; (void)path; return -1; }
int vfs_rename(VfsRoot r, const char *from, const char *to) { (void)r; (void)from; (void)to; return -1; }
int64_t vfs_free_space(VfsRoot r) { (void)r; return -1; }
const char *vfs_last_error(void) { return "virtual"; }
bool mkdirs(VfsRoot r, const char *path) { (void)r; (void)path; return true; }
char *read_text(VfsRoot r, const char *path, size_t max) { (void)r; (void)path; (void)max; return NULL; }
bool write_text(VfsRoot r, const char *path, const char *text) { (void)r; (void)path; (void)text; return true; }

typedef struct PlatSem PlatSem; typedef struct PlatThread PlatThread;
struct PlatSem { int v; };
PlatSem *plat_sem_new(int count) { PlatSem *s = calloc(1, sizeof(*s)); s->v = count; return s; }
void plat_sem_wait(PlatSem *s) { (void)s; }
void plat_sem_post(PlatSem *s) { (void)s; }
void plat_sem_free(PlatSem *s) { free(s); }
PlatThread *plat_thread_start(void (*fn)(void *), void *arg) { (void)fn; (void)arg; return NULL; }
void plat_thread_join(PlatThread *t) { (void)t; }

/* HOME prebuild stubs: content storage is replaced by a virtual placeholder file. */
static FILE *g_ph = NULL;
static char g_ph_path[512];
static uint64_t g_ph_size = 0, g_ph_writes = 0, g_ph_bytes = 0;
static const char *g_vfs_err = "ok";
int home_open(HomeWhere w) { (void)w; return 0; }
void home_close(void) {}
const char *home_last_error(void) { return g_vfs_err; }
int home_placeholder_create(const uint8_t id[16], uint8_t ph[16], int64_t size) {
    (void)id; memset(ph, 0, 16);
    snprintf(g_ph_path, sizeof(g_ph_path), "virtual_home.bin");
    g_ph = fopen(g_ph_path, "w+b");
    if (!g_ph) return -1;
    if (ftruncate(fileno(g_ph), (off_t)size)) { fclose(g_ph); g_ph = NULL; return -1; }
    g_ph_size = (uint64_t)size; g_ph_writes = 0; g_ph_bytes = 0;
    return 0;
}
int home_placeholder_write(const uint8_t ph[16], int64_t off, const void *buf, size_t n) {
    (void)ph;
    if (!g_ph || off < 0 || (uint64_t)off + n > g_ph_size) return -1;
    if (fseeko(g_ph, (off_t)off, SEEK_SET)) return -1;
    if (fwrite(buf, 1, n, g_ph) != n) return -1;
    g_ph_writes++; g_ph_bytes += n;
    return 0;
}
int home_placeholder_delete(const uint8_t ph[16]) { (void)ph; if (g_ph) { fclose(g_ph); g_ph = NULL; } unlink(g_ph_path); return 0; }
int home_placeholder_has(const uint8_t ph[16]) { (void)ph; return 0; }
bool home_content_has(const uint8_t id[16]) { (void)id; return false; }
int home_content_delete(const uint8_t id[16]) { (void)id; return 0; }
bool stage_lz4_block(const uint8_t *src, size_t src_n, uint8_t *dst, size_t dst_n) {
    (void)src; (void)src_n; (void)dst; (void)dst_n; return false;
}
bool ini_get(const char *text, const char *key, char *out, size_t n) {
    (void)text; (void)key; (void)out; (void)n; return false;
}
bool nupkg_pfs_section_size(size_t size, uint64_t *section_size) {
    *section_size = ((uint64_t)size + 0x1ff) & ~0x1ffull;
    return true;
}
void nupkg_tree(uint64_t size, NupkgTree *t) {
    uint64_t at = 0;
    t->size[NUPKG_IVFC_LEVELS - 1] = size;
    for (int i = NUPKG_IVFC_LEVELS - 2; i >= 0; i--)
        t->size[i] = 32 * ((t->size[i + 1] + NUPKG_IVFC_BLOCK - 1) / NUPKG_IVFC_BLOCK);
    for (int i = 0; i < NUPKG_IVFC_LEVELS; i++) {
        t->off[i] = at;
        at = align_up(at + t->size[i], NUPKG_IVFC_BLOCK);
    }
    t->total = at;
}

/* ------------------------------------------------------------------ real NUP reader */
typedef struct { FILE *f; uint64_t size; uint64_t calls, bytes; } FileCtx;
static int nup_file_read(void *user, uint64_t off, void *buf, size_t n) {
    FileCtx *c = user;
    c->calls++; c->bytes += n;
    if (off + n > c->size) return -1;
    if (fseeko(c->f, (off_t)off, SEEK_SET)) return -1;
    return fread(buf, 1, n, c->f) == n ? 0 : -1;
}

/* ------------------------------------------------------------------ RomFS table reader over build_plan tail */
typedef struct { const uint8_t *header, *tail; uint64_t tables_at, tail_size; } TailCtx;
static int tail_read(void *user, uint64_t off, void *buf, size_t n) {
    TailCtx *c = user;
    uint64_t end = c->tables_at + c->tail_size;
    if (off < c->tables_at || off + n > end) return -1;
    memcpy(buf, c->tail + (off - c->tables_at), n);
    return 0;
}

/* ------------------------------------------------------------------ replay of write_image_multi offsets */
typedef struct {
    uint64_t at;
    const uint8_t *data;
    size_t n;
} PendingDesc;

typedef struct {
    uint64_t off, end;
} RbInterval;

typedef struct {
    RbInterval *h;
    size_t hn, hcap;
    uint64_t out_next, inserted, peak_buf, peak_span, max_end;
    uint64_t stage_total, stage_drained;
    uint64_t events, back_events, first_back_off, first_back_next;
    int has_back;
} ReorderBuf;

static void rb_push(ReorderBuf *r, uint64_t off, uint64_t end) {
    if (end <= off) return;
    if (r->hn == r->hcap) {
        r->hcap = r->hcap ? r->hcap * 2 : 4096;
        r->h = realloc(r->h, r->hcap * sizeof(*r->h));
        if (!r->h) { r->hcap = 0; return; }
    }
    size_t i = r->hn++;
    r->h[i] = (RbInterval){off, end};
    while (i) {
        size_t p = (i - 1) / 2;
        if (r->h[p].off <= r->h[i].off) break;
        RbInterval t = r->h[p]; r->h[p] = r->h[i]; r->h[i] = t;
        i = p;
    }
}

static RbInterval rb_pop(ReorderBuf *r) {
    RbInterval top = r->h[0];
    r->h[0] = r->h[--r->hn];
    size_t i = 0;
    for (;;) {
        size_t l = 2 * i + 1, rr = l + 1, m = i;
        if (l < r->hn && r->h[l].off < r->h[m].off) m = l;
        if (rr < r->hn && r->h[rr].off < r->h[m].off) m = rr;
        if (m == i) break;
        RbInterval t = r->h[m]; r->h[m] = r->h[i]; r->h[i] = t;
        i = m;
    }
    return top;
}

typedef struct MonotonicSink MonotonicSink;
typedef int (*SinkEmitFn)(MonotonicSink *, uint64_t, const void *, size_t);

struct MonotonicSink {
    uint64_t next, limit;
    uint64_t writes, bad_off, bad_next, total_bytes, max_off, gaps_filled;
    int violations;
    size_t nouts, desc_next, desc_count;
    const uint64_t *to;
    PendingDesc *desc; /* sorted by at: header0, tail0, header1, tail1, ... */
    SinkEmitFn emit;   /* NULL = raw_write; set for reorder-buffer analysis */
    ReorderBuf *rb;
    int in_gap;        /* mono_sink is emitting zero padding, not payload */
};

static void desc_sort(PendingDesc *d, size_t n) {
    for (size_t i = 1; i < n; i++) {
        PendingDesc key = d[i]; size_t j = i;
        while (j && d[j - 1].at > key.at) { d[j] = d[j - 1]; j--; }
        d[j] = key;
    }
}

/* Append-only staging model matching a HOME temporary placeholder: chunks that arrive
 * ahead of out_next + 4096 are appended to stage; ready chunks are replayed in dst order.
 * Zero padding for alignment holes (<= 4096 B) is synthesized on demand and not staged.
 * stage_total is the placeholder size required; peak_buf is the max live staged bytes. */
static int reorder_emit(MonotonicSink *s, uint64_t off, const void *buf, size_t n) {
    (void)buf;
    ReorderBuf *r = s->rb;
    if (s->in_gap) return 0;
    r->events++;
    if (off < r->out_next) {
        r->back_events++;
        if (!r->has_back) { r->has_back = 1; r->first_back_off = off; r->first_back_next = r->out_next; }
    }
    if (off + n > r->max_end) r->max_end = off + n;
    for (;;) {
        while (r->hn && r->h[0].off <= r->out_next) {
            RbInterval t = rb_pop(r);
            if (t.end > r->out_next) r->out_next = t.end;
            r->stage_drained += t.end - t.off;
        }
        /* synthesize small alignment holes between already-staged intervals */
        if (r->hn && r->h[0].off > r->out_next && r->h[0].off - r->out_next <= 4096)
            r->out_next = r->h[0].off;
        else
            break;
    }
    if (off > r->out_next + 4096) {
        rb_push(r, off, off + n);
        r->stage_total += n;
    } else {
        if (off + n > r->out_next) r->out_next = off + n;
    }
    uint64_t buffered = r->stage_total >= r->stage_drained ? r->stage_total - r->stage_drained : 0;
    if (buffered > r->peak_buf) r->peak_buf = buffered;
    uint64_t span = r->max_end > r->out_next ? r->max_end - r->out_next : 0;
    if (span > r->peak_span) r->peak_span = span;
    s->next = r->out_next;
    return 0;
}

static int raw_write(MonotonicSink *s, uint64_t off, const void *buf, size_t n) {
    if (s->emit && s->emit != raw_write) {
        s->writes++;
        return s->emit(s, off, buf, n);
    }
    (void)buf;
    s->writes++;
    s->total_bytes += n;
    if (off > s->max_off) s->max_off = off;
    if (off < s->next || off + n > s->limit) {
        if (!s->violations) { s->bad_off = off; s->bad_next = s->next; }
        s->violations++;
        return -1;
    }
    s->gaps_filled += off - s->next;
    s->next = off + n;
    return 0;
}

/* Ordered sink: emits each output's 0x50-byte RomFS header lazily, exactly when the
 * sequential HOME frontier reaches its offset, filling gaps with zeros. */
static int raw_gap(MonotonicSink *s, uint64_t off, const void *buf, size_t n) {
    if (g_reorder_mode) { (void)buf; s->next = off + n; return 0; }
    s->in_gap = 1;
    int r = raw_write(s, off, buf, n);
    s->in_gap = 0;
    return r;
}

static int mono_sink(void *user, uint64_t off, const void *buf, size_t n) {
    MonotonicSink *s = user;
    static const uint8_t zero[4096];
#define GAP_TO(target) do { \
        while (s->next < (target)) { \
            size_t g = g_reorder_mode ? (size_t)((target) - s->next) \
                                      : ((target) - s->next < sizeof(zero) ? (size_t)((target) - s->next) : sizeof(zero)); \
            if (raw_gap(s, s->next, zero, g)) return -1; \
        } \
    } while (0)
    while (s->desc_next < s->desc_count && s->desc[s->desc_next].at <= off) {
        PendingDesc d = s->desc[s->desc_next++];
        GAP_TO(d.at);
        if (d.n && raw_write(s, d.at, d.data, d.n)) return -1;
    }
    GAP_TO(off);
    return raw_write(s, off, buf, n);
#undef GAP_TO
}

typedef struct {
    MultiOut *out;
    uint32_t index;
    const uint8_t *e;
} VirtualRef;
static MultiOut *g_v_outs;
static int cmp_vref(const void *a, const void *b) {
    const VirtualRef *x = a, *y = b;
    uint64_t xo = rd64(x->e + 16), yo = rd64(y->e + 16), xs = rd64(x->e + 8), ys = rd64(y->e + 8);
    if (xo != yo) return xo < yo ? -1 : 1;
    if (xs != ys) return xs < ys ? -1 : 1;
    ptrdiff_t xi = x->out - g_v_outs, yi = y->out - g_v_outs;
    if (xi != yi) return xi < yi ? -1 : 1;
    uint64_t xf = x->out->b.file_off[x->index], yf = y->out->b.file_off[y->index];
    return xf < yf ? -1 : xf > yf;
}

typedef struct {
    uint64_t *dsts;
    MonotonicSink *sink;
    uint64_t *next;      /* relative to writer->to, same as Writer.next */
    const uint64_t *to;  /* absolute base offset of each output */
    size_t nouts;
    int rc;
} VGroup;

static void emit_vgroup(VGroup *g, uint64_t rel, size_t n) {
    static const uint8_t zero[4096];
    for (size_t i = 0; i < g->nouts; i++) {
        if (g->dsts[i] == UINT64_MAX) continue;
        uint64_t abs_cur = g->to[i] + g->next[i];
        uint64_t dst = g->dsts[i] + rel; /* already absolute (to + DATA_START + file_off) */
        if (dst < abs_cur) { g->rc = -1; return; }
        while (abs_cur < dst) {
            size_t gap = dst - abs_cur < sizeof(zero) ? (size_t)(dst - abs_cur) : sizeof(zero);
            if (mono_sink(g->sink, abs_cur, zero, gap)) { g->rc = -1; return; }
            abs_cur += gap;
        }
        if (mono_sink(g->sink, dst, zero, n)) { g->rc = -1; return; } /* payload byte content irrelevant */
        g->next[i] = (dst + n) - g->to[i];
    }
}

/* Reproduce write_image_multi()'s exact sequence of wb_write(off,n) calls without reading payload. */
static int replay_write_multi(Nup *n, MultiOut *outs, Writer *writers, size_t nouts, MonotonicSink *sink) {
    size_t ref_count = 0, ref_cap = 0;
    for (size_t i = 0; i < nouts; i++) ref_cap += outs[i].b.nu;
    VirtualRef *refs = calloc(ref_cap ? ref_cap : 1, sizeof(*refs));
    if (!refs) return -2;
    for (size_t i = 0; i < nouts; i++)
        for (uint32_t k = 0; k < outs[i].b.nu; k++)
            refs[ref_count++] = (VirtualRef){&outs[i], outs[i].b.order[k],
                                             file_at(n, outs[i].b.file[outs[i].b.order[k]])};
    g_v_outs = outs;
    qsort(refs, ref_count, sizeof(*refs), cmp_vref);
    uint64_t *next = calloc(nouts, sizeof(*next));
    uint64_t *dsts = malloc(nouts * sizeof(*dsts));
    if (!next || !dsts) { free(refs); free(next); free(dsts); return -2; }
    int rc = 0;
    /* all headers and tails are emitted lazily by mono_sink in ascending offset order */
    for (size_t i = 0; i < nouts; i++) next[i] = DATA_START;
    for (size_t first = 0; first < ref_count; ) {
        size_t last = first + 1;
        const uint8_t *e = refs[first].e;
        uint64_t off = rd64(e + 16), size = rd64(e + 8);
        while (last < ref_count && rd64(refs[last].e + 16) == off && rd64(refs[last].e + 8) == size) last++;
        for (size_t i = 0; i < nouts; i++) dsts[i] = UINT64_MAX;
        for (size_t k = first; k < last; k++) {
            MultiOut *o = refs[k].out;
            size_t idx = (size_t)(o - outs);
            dsts[idx] = writers[idx].to + DATA_START + o->b.file_off[refs[k].index];
        }
        if (size) {
            VGroup g = {dsts, sink, next, sink->to, nouts, 0};
            /* put_group_at() writes in 1 MiB chunks for big files, offsets stay identical */
            emit_vgroup(&g, 0, size < CHUNK ? (size_t)size : CHUNK);
            if (g.rc || sink->violations) { rc = -1; goto done_h; }
        }
        first = last;
    }
done_h:
    free(refs); free(next); free(dsts);
    return rc;
}

/* ------------------------------------------------------------------ shared planning */
typedef struct {
    uint8_t *base_header, *base_tail;
    uint64_t base_tables_at, base_tail_size, base_size, payload_end;
    int addon_count, *index;
    uint64_t *size, *offset;
    const NupTitle *base;
    const NupTitle **title;
    RomfsPlan rp;
    RomfsNewFile *files;
} VirtualPlan;

static void vplan_free(VirtualPlan *p) {
    romfs_plan_free(&p->rp);
    free(p->base_header); free(p->base_tail); free(p->index); free(p->size);
    free(p->offset); free(p->title);
    for (int i = 0; i < p->addon_count; i++) free((void *)p->files[i].name);
    free(p->files);
    memset(p, 0, sizeof(*p));
}

static bool vplan_build(Nup *n, VirtualPlan *p, char *err, size_t errn) {
    memset(p, 0, sizeof(*p));
    const NupTitle *nt = nup_newest(n);
    int addons = nup_addon_count(n);
    if (!nt || addons < 1) { snprintf(err, errn, "no base or no add-ons"); return false; }
    p->base = nt;
    p->addon_count = addons;
    p->index = calloc((size_t)addons, sizeof(*p->index));
    p->size = calloc((size_t)addons, sizeof(*p->size));
    p->offset = calloc((size_t)addons, sizeof(*p->offset));
    p->title = calloc((size_t)addons, sizeof(*p->title));
    p->files = calloc((size_t)addons, sizeof(*p->files));
    if (!p->index || !p->size || !p->offset || !p->title || !p->files) { snprintf(err, errn, "nomem"); return false; }
    Build b;
    if (!build_plan(n, nt, &b, err, errn)) return false;
    p->base_header = malloc(0x50);
    p->base_tail = malloc(b.tail_size);
    if (!p->base_header || !p->base_tail) { build_free(&b); snprintf(err, errn, "nomem"); return false; }
    memcpy(p->base_header, b.header, 0x50);
    memcpy(p->base_tail, b.tail, b.tail_size);
    p->base_tables_at = b.tables_at;
    p->base_tail_size = b.tail_size;
    p->base_size = b.total;
    build_free(&b);

    for (int i = 0; i < addons; i++) {
        const NupTitle *t = nup_addon(n, i);
        uint64_t low = t ? t->title_id & 0xFFFull : 0;
        uint64_t application = (t->title_id & ~0xFFFull) - 0x1000;
        int idx = (int)((int64_t)t->title_id - (int64_t)(application + 0x1000));
        if (!t || !low || low == 0x800 || t->title_id < 0x1000 || idx < 0 || idx > AOC_MAX_INDEX) {
            snprintf(err, errn, "bad add-on id %016" PRIx64, t ? t->title_id : 0); return false;
        }
        p->title[i] = t; p->index[i] = idx;
        if (!nup_romfs_size(n, t, &p->size[i], err, errn)) return false;
    }
    for (int i = 1; i < addons; i++)
        for (int j = i; j > 0 && p->index[j] < p->index[j - 1]; j--) {
            int ti = p->index[j]; p->index[j] = p->index[j - 1]; p->index[j - 1] = ti;
            const NupTitle *tt = p->title[j]; p->title[j] = p->title[j - 1]; p->title[j - 1] = tt;
            uint64_t ts = p->size[j]; p->size[j] = p->size[j - 1]; p->size[j - 1] = ts;
        }
    uint64_t cursor = align16u(p->base_size);
    for (int i = 0; i < addons; i++) {
        cursor = align16u(cursor);
        p->offset[i] = cursor;
        char nm[16]; aoc_image_name(p->index[i], nm); p->files[i].name = strdup(nm);
        p->files[i].data = NULL; p->files[i].at = 0; p->files[i].size = (size_t)p->size[i];
        cursor += p->size[i];
    }
    p->payload_end = cursor;
    TailCtx tc = {p->base_header, p->base_tail, p->base_tables_at, p->base_tail_size};
    if (!romfs_plan(tail_read, &tc, p->base_header, p->base_size, AOC_DIRECTORY, p->files, addons,
                    &p->rp, err, errn)) return false;
    return true;
}

static int run_toc(const char *path) {
    char err[300] = "";
    struct stat st;
    if (stat(path, &st)) { printf("  ERROR stat: %s\n", strerror(errno)); return 1; }
    FILE *f = fopen(path, "rb");
    if (!f) { printf("  ERROR open: %s\n", strerror(errno)); return 1; }
    FileCtx ctx = {f, (uint64_t)st.st_size, 0, 0};
    Nup *n = nup_open(nup_file_read, &ctx, ctx.size, err, sizeof(err));
    if (!n) { printf("  ERROR nup_open: %s\n", err); fclose(f); return 1; }
    VirtualPlan p;
    if (!vplan_build(n, &p, err, sizeof(err))) {
        printf("  addons=%d  PLAN-ERROR: %s\n", nup_addon_count(n), err);
        nup_close(n); fclose(f); return 1;
    }
    MultiOut *outs = calloc((size_t)p.addon_count + 1, sizeof(*outs));
    Writer *writers = calloc((size_t)p.addon_count + 1, sizeof(*writers));
    uint64_t base_sha[4] = {0};
    for (int i = 0; i <= p.addon_count; i++) {
        const NupTitle *t = i ? p.title[i - 1] : p.base;
        writers[i] = (Writer){NULL, NULL, i ? p.offset[i - 1] : 0, 0, NULL};
        outs[i].pub = NULL; outs[i].w = &writers[i];
        if (!build_plan(n, t, &outs[i].b, err, sizeof(err))) {
            printf("  ERROR build_plan[%d]: %s\n", i, err);
            for (int j = 0; j <= i; j++) build_free(&outs[j].b);
            free(outs); free(writers); vplan_free(&p); nup_close(n); fclose(f); return 1;
        }
    }
    (void)base_sha;
    size_t nouts = (size_t)p.addon_count + 1;
    uint64_t tos[64];
    PendingDesc desc[130];
    size_t nd = 0;
    for (size_t i = 0; i < nouts; i++) {
        tos[i] = writers[i].to;
        desc[nd++] = (PendingDesc){tos[i], outs[i].b.header, DATA_START};
        desc[nd++] = (PendingDesc){tos[i] + DATA_START + outs[i].b.data_size,
                                   outs[i].b.tail, outs[i].b.tail_size};
    }
    desc[nd++] = (PendingDesc){p.rp.tail_at, p.rp.tail, p.rp.tail_size};
    desc_sort(desc, nd);
    ReorderBuf rb = {0};
    MonotonicSink sink = {.limit = p.rp.new_size, .nouts = nouts, .desc_next = 0,
                          .desc_count = nd, .to = tos, .desc = desc,
                          .emit = g_reorder_mode ? reorder_emit : NULL,
                          .rb = g_reorder_mode ? &rb : NULL};
    int rc = replay_write_multi(n, outs, writers, nouts, &sink);
    /* flush any remaining descriptors (final /addon/ tables etc.) */
    while (!sink.violations && sink.desc_next < sink.desc_count) {
        PendingDesc d = sink.desc[sink.desc_next++];
        if (mono_sink(&sink, d.at, d.data, d.n)) { rc = -1; break; }
    }
    if (g_reorder_mode) {
        /* replay remaining staged intervals in destination order, synthesizing any trailing gap */
        while (rb.hn) {
            RbInterval t = rb_pop(&rb);
            if (t.end > rb.out_next) rb.out_next = t.end;
            rb.stage_drained += t.end - t.off;
        }
        if (rb.out_next < p.rp.new_size) rb.out_next = p.rp.new_size;
        sink.next = rb.out_next;
    }
    int plan_match = 1;
    for (int i = 0; i < p.addon_count; i++)
        if (p.rp.file_offset[i] != p.offset[i]) plan_match = 0;
    uint64_t tail_ok = (sink.next == p.rp.new_size);
    printf("addons=%2d base=%" PRIu64 " payload=%" PRIu64 " tail_at=%" PRIu64 " tail=%zu new=%" PRIu64
           " refs=%zu writes=%" PRIu64 " backwards=%d plan_match=%d final=%s  %s\n",
           p.addon_count, p.base_size, p.payload_end, p.rp.tail_at, p.rp.tail_size, p.rp.new_size,
           (size_t)(ctx.calls), sink.writes, sink.violations, plan_match,
           (sink.next == p.rp.new_size && tail_ok) ? "EXACT" : "SHORT",
           (rc == 0 && !sink.violations && plan_match && sink.next == p.rp.new_size) ? "DIRECT_OK" : "NEEDS_PART");
    if (sink.violations)
        printf("    first violation: off=%" PRIu64 " < next=%" PRIu64 " (limit=%" PRIu64 ")\n",
               sink.bad_off, sink.bad_next, sink.limit);
    if (!plan_match)
        for (int i = 0; i < p.addon_count; i++)
            if (p.rp.file_offset[i] != p.offset[i])
                printf("    addon %d: rp.file_offset=%" PRIu64 " sd.offset=%" PRIu64 "\n",
                       i, p.rp.file_offset[i], p.offset[i]);
    NupRomfsOutput *pm = calloc(nouts, sizeof(*pm));
    if (pm) {
        for (size_t i = 0; i < nouts; i++)
            pm[i] = (NupRomfsOutput){i ? p.title[i - 1] : p.base, NULL, NULL,
                                     i ? p.offset[i - 1] : 0, NULL};
        char serr[300] = "";
        bool pok = nup_romfs_multi_monotonic(n, pm, nouts, p.rp.new_header,
                                             p.rp.tail, p.rp.tail_at, p.rp.tail_size,
                                             serr, sizeof(serr));
        printf("    MONOTONIC_PLAN ok=%d %s\n", (int)pok, serr);
        free(pm);
    }
    if (g_reorder_mode)
        printf("    REORDER stage_total=%.2f MiB peak_buf=%.2f MiB (%.3f%% of romfs) peak_window=%.2f MiB back_events=%" PRIu64
               " first_back=%" PRIu64 "<%" PRIu64 " emitted=%" PRIu64 "/%" PRIu64 "\n",
               (double)rb.stage_total / 1048576.0, (double)rb.peak_buf / 1048576.0,
               100.0 * (double)rb.peak_buf / (double)p.rp.new_size,
               (double)rb.peak_span / 1048576.0, rb.back_events,
               rb.first_back_off, rb.first_back_next, rb.out_next, p.rp.new_size);
    free(rb.h);
    for (size_t i = 0; i <= (size_t)p.addon_count; i++) build_free(&outs[i].b);
    free(outs); free(writers); vplan_free(&p); nup_close(n); fclose(f);
    return (rc == 0 && !sink.violations && plan_match) ? 0 : 2;
}

/* ------------------------------------------------------------------ full payload mode */
static int file_wb_write(void *user, uint64_t off, const void *buf, size_t n) {
    FILE *f = user;
    if (fseeko(f, (off_t)off, SEEK_SET)) { fprintf(stderr, "file_wb_write seek %llu: %s\n", (unsigned long long)off, strerror(errno)); return -1; }
    if (fwrite(buf, 1, n, f) != n) { fprintf(stderr, "file_wb_write write %llu+%zu: %s\n", (unsigned long long)off, n, strerror(errno)); return -1; }
    return 0;
}
static int g_sink_fails = 0;
static int wb_file_sink(void *user, uint64_t off, const void *buf, size_t n) {
    if (!wb_write((Wb *)user, off, buf, n)) {
        if (!g_sink_fails++) fprintf(stderr, "DBG wb_file_sink FAIL off=%llu n=%zu err=%s\n",
                                    (unsigned long long)off, n, wb_error((Wb *)user));
        return -1;
    }
    return 0;
}
static int direct_home_sink(void *user, uint64_t off, const void *buf, size_t n) {
    int r = home_prebuild_write(user, off, buf, n);
    if (r && !g_sink_fails++) fprintf(stderr, "DBG home_sink FAIL off=%llu n=%zu err=%s\n",
                                     (unsigned long long)off, n, home_prebuild_error(user));
    return r;
}
static bool sha256_file_range(const char *path, uint64_t off, uint64_t size, uint8_t out[32]) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    FastSha256 h;
    fsha256_init(&h);
    uint8_t *buf = malloc(1u << 20);
    bool ok = buf != NULL;
    for (uint64_t at = 0; ok && at < size;) {
        size_t want = size - at < (1u << 20) ? (size_t)(size - at) : (1u << 20);
        ok = !fseeko(f, (off_t)(off + at), SEEK_SET) && fread(buf, 1, want, f) == want;
        if (ok) fsha256_update(&h, buf, want);
        at += want;
    }
    if (ok) fsha256_final(&h, out);
    free(buf);
    fclose(f);
    return ok;
}
static void hex32(const uint8_t b[32], char out[65]) {
    for (int i = 0; i < 32; i++) sprintf(out + 2 * i, "%02x", b[i]);
    out[64] = 0;
}

static int run_full(const char *path) {
    char err[400] = "";
    struct stat st;
    if (stat(path, &st)) { printf("  ERROR stat: %s\n", strerror(errno)); return 1; }
    FILE *f = fopen(path, "rb");
    if (!f) { printf("  ERROR open: %s\n", strerror(errno)); return 1; }
    FileCtx ctx = {f, (uint64_t)st.st_size, 0, 0};
    Nup *n = nup_open(nup_file_read, &ctx, ctx.size, err, sizeof(err));
    if (!n) { printf("  ERROR nup_open: %s\n", err); fclose(f); return 1; }
    VirtualPlan p;
    if (!vplan_build(n, &p, err, sizeof(err))) {
        printf("  PLAN-ERROR: %s\n", err); nup_close(n); fclose(f); return 1;
    }
    size_t nouts = (size_t)p.addon_count + 1;
    NupRomfsOutput *outs = calloc(nouts, sizeof(*outs));
    uint8_t (*old_sha)[32] = calloc(nouts, sizeof(*old_sha));
    uint8_t (*new_sha)[32] = calloc(nouts, sizeof(*new_sha));
    if (!outs || !old_sha || !new_sha) { printf("  NOMEM\n"); return 1; }
    const char *old_path = "virtual_old_romfs.bin";
    FILE *of = fopen(old_path, "w+b");
    if (!of) { printf("  ERROR create %s\n", old_path); return 1; }
    if (ftruncate(fileno(of), (off_t)p.payload_end)) { printf("  ERROR ftruncate\n"); return 1; }
    Wb *wb = wb_start(file_wb_write, of, NULL, 1u << 20);
    uint64_t t0 = plat_ms();
    for (size_t i = 0; i < nouts; i++)
        outs[i] = (NupRomfsOutput){i ? p.title[i - 1] : p.base, wb_file_sink, wb,
                                   i ? p.offset[i - 1] : 0, NULL};
    char old_err[400] = "";
    bool old_ok = nup_romfs_write_multi(n, outs, nouts, NULL, NULL, old_err, sizeof(old_err));
    if (old_ok) old_ok = wb_finish(wb);
    if (!old_ok) snprintf(old_err, sizeof(old_err), "%s%s", old_err, wb_error(wb));
    uint64_t old_ms = plat_ms() - t0;
    wb_free(wb);
    if (old_ok) {
        /* combined_dlc_write(): patch base header and append /addon/ tables */
        if (fseeko(of, 8, SEEK_SET) || fwrite(p.rp.new_header + 8, 1, 0x48, of) != 0x48 ||
            fseeko(of, (off_t)p.rp.tail_at, SEEK_SET) || fwrite(p.rp.tail, 1, p.rp.tail_size, of) != p.rp.tail_size ||
            fflush(of)) { old_ok = false; snprintf(old_err, sizeof(old_err), "final table patch failed"); }
    }
    struct stat ost;
    if (old_ok) {
        if (stat(old_path, &ost) || (uint64_t)ost.st_size != p.rp.new_size) {
            old_ok = false;
            snprintf(old_err, sizeof(old_err), "size mismatch: got %lld want %llu",
                     stat(old_path, &ost) ? -1ll : (long long)ost.st_size, (unsigned long long)p.rp.new_size);
        }
    }
    fclose(of);
    if (old_ok)
        for (size_t i = 0; i < nouts; i++) {
            /* Expected per-output SHA is the final image slice: base includes the
             * patched header and /addon/ tables, add-ons are their own RomFS image. */
            uint64_t to = i ? p.offset[i - 1] : 0;
            uint64_t sz = i ? p.size[i - 1] : p.rp.new_size;
            if (!sha256_file_range(old_path, to, sz, old_sha[i])) { printf("  ERROR expected sha\n"); return 1; }
        }

    /* production TOC-only monotonicity check */
    NupRomfsOutput *mouts = calloc(nouts, sizeof(*mouts));
    for (size_t i = 0; i < nouts; i++)
        mouts[i] = (NupRomfsOutput){i ? p.title[i - 1] : p.base, NULL, NULL, i ? p.offset[i - 1] : 0, NULL};
    char mono_err[400] = "";
    bool mono = nup_romfs_multi_monotonic(n, mouts, nouts, p.rp.new_header,
                                          p.rp.tail, p.rp.tail_at, p.rp.tail_size,
                                          mono_err, sizeof(mono_err));
    printf("      production_monotonic_plan=%s  %s\n", mono ? "PASS" : "FAIL", mono ? "" : mono_err);
    free(mouts);
    if (!mono) { printf("      NEEDS_PART (physical order is not monotonic)\n"); return 1; }

    /* new path: real nup_romfs_write_multi_seq -> real home_prebuild_write */
    uint64_t code_cap = 0;
    nupkg_pfs_section_size(140u << 20, &code_cap);
    char pb_err[240] = "";
    HomePrebuild *pb = home_prebuild_start(HOME_SD, p.base->title_id & ~0x800ull, p.rp.new_size,
                                           code_cap, pb_err, sizeof(pb_err));
    bool new_ok = pb != NULL;
    uint64_t ph_writes_before = g_ph_writes;
    if (new_ok) {
        for (size_t i = 0; i < nouts; i++)
            outs[i] = (NupRomfsOutput){i ? p.title[i - 1] : p.base, direct_home_sink, pb,
                                       i ? p.offset[i - 1] : 0, new_sha[i]};
        t0 = plat_ms();
        new_ok = nup_romfs_write_multi_seq(n, outs, nouts, direct_home_sink, pb,
                                           p.rp.new_header, p.rp.tail, p.rp.tail_at, p.rp.tail_size,
                                           NULL, NULL, err, sizeof(err));
        if (new_ok) new_ok = home_prebuild_finish_data(pb, pb_err, sizeof(pb_err));
        new_ok = new_ok && !strcmp(home_prebuild_error(pb), "");
    }
    uint64_t new_ms = pb ? plat_ms() - t0 : 0;
    /* home_prebuild_romfs_at() already includes 0xc00 + code_sec; the RomFS
       payload starts after the IVFC hash tree, not at romfs_at. */
    uint64_t data_at = 0;
    if (pb) {
        const NupkgTree *tr = home_prebuild_tree(pb);
        data_at = home_prebuild_romfs_at(pb) + tr->off[NUPKG_IVFC_LEVELS - 1];
    }
    uint8_t old_file_sha[32] = {0}, new_file_sha[32] = {0};
    bool sha_ok = old_ok && new_ok &&
                  sha256_file_range(old_path, 0, p.rp.new_size, old_file_sha) &&
                  sha256_file_range(g_ph_path, data_at, p.rp.new_size, new_file_sha);
    bool sha_equal = sha_ok && !memcmp(old_file_sha, new_file_sha, 32);
    bool per_pkg_sha = true;
    for (size_t i = 0; i < nouts; i++) per_pkg_sha &= !memcmp(old_sha[i], new_sha[i], 32);
    char h_old[65] = "", h_new[65] = "", h_master[65] = "";
    strncpy(h_old, "", 1);
    if (sha_ok) { hex32(old_file_sha, h_old); hex32(new_file_sha, h_new); }
    if (pb) hex32(home_prebuild_master(pb), h_master);
    printf("full: addons=%d old=%s(%.1fs) new=%s(%.1fs, %llu sink writes) romfs=%llu B\n",
           p.addon_count, old_ok ? "OK" : old_err, (double)old_ms / 1000,
           new_ok ? "OK" : (pb_err[0] ? pb_err : err), (double)new_ms / 1000,
           (unsigned long long)(g_ph_writes - ph_writes_before), (unsigned long long)p.rp.new_size);
    printf("      final_romfs_sha256 old=%s\n                          new=%s  %s\n",
           h_old, h_new, sha_equal ? "IDENTICAL" : "MISMATCH");
    printf("      per_package_sha256=%s  IVFC_master=%s\n", per_pkg_sha ? "IDENTICAL" : "MISMATCH", h_master);
    for (size_t i = 0; i < nouts; i++) {
        char ho[65], hn[65], hs[65] = "";
        hex32(old_sha[i], ho); hex32(new_sha[i], hn);
        uint8_t slice[32];
        uint64_t to = i ? p.offset[i - 1] : 0;
        uint64_t sz = i ? p.size[i - 1] : p.rp.new_size;
        if (pb && sha256_file_range(g_ph_path, data_at + to, sz, slice)) hex32(slice, hs);
        printf("        pkg%zu old=%s new=%s home_slice=%s %s\n", i, ho, hn, hs,
               memcmp(old_sha[i], new_sha[i], 32) ? "DIFF" : "same");
    }
    if (old_ok && new_ok && !sha_equal) {
        FILE *a = fopen(old_path, "rb"), *b = fopen(g_ph_path, "rb");
        uint8_t ba[65536], bb[65536];
        uint64_t at = 0, diff_start = UINT64_MAX, diff_end = 0, diff_bytes = 0;
        int ranges = 0;
        while (a && b && at < p.rp.new_size) {
            size_t k = p.rp.new_size - at < sizeof(ba) ? (size_t)(p.rp.new_size - at) : sizeof(ba);
            if (fseeko(a, (off_t)at, SEEK_SET) || fseeko(b, (off_t)(data_at + at), SEEK_SET) ||
                fread(ba, 1, k, a) != k || fread(bb, 1, k, b) != k) break;
            for (size_t j = 0; j < k; j++) {
                if (ba[j] != bb[j]) {
                    if (diff_start == UINT64_MAX) diff_start = at + j;
                    diff_end = at + j + 1;
                    diff_bytes++;
                } else if (diff_start != UINT64_MAX && at + j >= diff_end + 65536) {
                    if (ranges < 16)
                        printf("      DIFF range [%llu, %llu) len=%llu\n",
                               (unsigned long long)diff_start, (unsigned long long)diff_end,
                               (unsigned long long)(diff_end - diff_start));
                    ranges++;
                    diff_start = UINT64_MAX;
                }
            }
            at += k;
        }
        if (diff_start != UINT64_MAX) {
            if (ranges < 16)
                printf("      DIFF range [%llu, %llu) len=%llu\n",
                       (unsigned long long)diff_start, (unsigned long long)diff_end,
                       (unsigned long long)(diff_end - diff_start));
            ranges++;
        }
        printf("      DIFF summary: ranges=%d differing_bytes=%llu / %llu\n",
               ranges, (unsigned long long)diff_bytes, (unsigned long long)p.rp.new_size);
        if (a) fclose(a); if (b) fclose(b);
    }
    int rc = (old_ok && new_ok && sha_equal) ? 0 : 1;
    home_prebuild_destroy(pb, true);
    free(outs); free(old_sha); free(new_sha);
    vplan_free(&p); nup_close(n); fclose(f);
    unlink(old_path);
    return rc;
}

typedef struct {
    NupStream *st;
    FILE *f;
    uint64_t off, size;
} ProbeFeed;

static void *probe_feed(void *arg) {
    ProbeFeed *p = arg;
    uint8_t *buf = malloc(1u << 20);
    while (p->off < p->size) {
        size_t want = p->size - p->off < (1u << 20) ? (size_t)(p->size - p->off) : (1u << 20);
        if (fread(buf, 1, want, p->f) != want || nup_stream_write(p->st, p->off, buf, want)) break;
        p->off += want;
    }
    free(buf);
    return NULL;
}

/* Simulate planning-phase capacity detection while the MTP transport keeps feeding
 * the NUP concurrently, with `prefix` bytes already received before planning starts. */
static int run_probe(const char *path, uint64_t prefix) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("  OPEN FAIL\n"); return 1; }
    fseeko(f, 0, SEEK_END);
    uint64_t sz = (uint64_t)ftello(f);
    if (prefix > sz) prefix = sz;
    uint8_t *buf = malloc((size_t)prefix ? (size_t)prefix : 1);
    fseeko(f, 0, SEEK_SET);
    if (fread(buf, 1, (size_t)prefix, f) != (size_t)prefix) { printf("  READ FAIL\n"); return 1; }

    NupStream st;
    nup_stream_init(&st, path, sz);
    if (prefix) nup_stream_write(&st, 0, buf, (size_t)prefix);
    free(buf);

    ProbeFeed feed = {&st, f, prefix, sz};
    pthread_t tid;
    pthread_create(&tid, NULL, probe_feed, &feed);

    char err[300] = "";
    Nup *n = nup_open(nup_stream_read, &st, sz, err, sizeof(err));
    bool prep = n && nup_stream_prepare(&st, n, err, sizeof(err));
    uint64_t cap = 0;
    bool ok = false;
    if (prep) {
        Nup *pn = nup_open(nup_stream_read, &st, sz, err, sizeof(err));
        if (pn) {
            nup_set_try_reader(pn, nup_stream_read_try);
            ok = nup_exefs_image_capacity(pn, nup_newest(pn), &cap, err, sizeof(err));
            nup_close(pn);
        }
    }
    const char *serr = nup_stream_error(&st);
    printf("  prefix=%llu prepared=%d capacity_ok=%d code_capacity=%llu stream_err=%s err=%s\n",
           (unsigned long long)prefix, (int)prep, (int)ok, (unsigned long long)cap,
           serr ? serr : "(none)", err);
    int rc = (prep && ok && !serr) ? 0 : 1;
    if (g_probe_read_len && !serr) {
        uint8_t *rb = malloc((size_t)g_probe_read_len);
        int rr = nup_stream_read(&st, g_probe_read_off, rb, (size_t)g_probe_read_len);
        printf("  extra read off=%llu len=%llu rc=%d stream_err=%s\n",
               (unsigned long long)g_probe_read_off, (unsigned long long)g_probe_read_len,
               rr, nup_stream_error(&st) ? nup_stream_error(&st) : "(none)");
        if (rr) rc = 1;
        free(rb);
    }
    fflush(stdout);
    nup_stream_fail(&st, "probe done");
    pthread_join(tid, NULL);
    fclose(f);
    if (n) nup_close(n);
    nup_stream_destroy(&st);
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s toc|reorder|full|probe <file.nup> [...]\n", argv[0]);
        return 2;
    }
    if (!strcmp(argv[1], "probe")) {
        uint64_t prefix = 2097152;
        int start = 2;
        if (argc > 3 && !strncmp(argv[2], "prefix=", 7)) {
            prefix = strtoull(argv[2] + 7, NULL, 10);
            start = 3;
        }
        if (start < argc && !strncmp(argv[start], "read=", 5)) {
            sscanf(argv[start] + 5, "%llu:%llu", (unsigned long long *)&g_probe_read_off,
                   (unsigned long long *)&g_probe_read_len);
            start++;
        }
        if (g_probe_read_len) g_verbose = 1;
        int bad = 0;
        for (int i = start; i < argc; i++) {
            printf("=== %s ===\n", argv[i]);
            if (run_probe(argv[i], prefix)) bad++;
        }
        return bad ? 1 : 0;
    }
    if (!strcmp(argv[1], "reorder")) g_reorder_mode = 1;
    if (!strcmp(argv[1], "toc") || g_reorder_mode) {
        int bad = 0, ok = 0;
        for (int i = 2; i < argc; i++) {
            printf("=== %s ===\n", argv[i]);
            int r = run_toc(argv[i]);
            if (r == 0) ok++; else bad++;
        }
        printf("SUMMARY toc: DIRECT_OK=%d  NEEDS_PART/ERROR=%d\n", ok, bad);
        return 0;
    }
    if (!strcmp(argv[1], "full")) {
        int bad = 0, ok = 0;
        for (int i = 2; i < argc; i++) {
            printf("=== %s ===\n", argv[i]);
            int r = run_full(argv[i]);
            if (r == 0) ok++; else bad++;
        }
        printf("SUMMARY full: IDENTICAL=%d  FAIL=%d\n", ok, bad);
        return bad ? 1 : 0;
    }
    return 2;
}
