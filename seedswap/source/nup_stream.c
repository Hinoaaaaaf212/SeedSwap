// SPDX-License-Identifier: GPL-2.0-only
#include "nup_stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void app_log(const char *fmt, ...);

#ifndef __SWITCH__
static void mutexInit(Mutex *m) { pthread_mutex_init(m, NULL); }
static void mutexLock(Mutex *m) { pthread_mutex_lock(m); }
static void mutexUnlock(Mutex *m) { pthread_mutex_unlock(m); }
static void condvarInit(CondVar *c) { pthread_cond_init(c, NULL); }
static void condvarWait(CondVar *c, Mutex *m) { pthread_cond_wait(c, m); }
static void condvarWakeAll(CondVar *c) { pthread_cond_broadcast(c); }
#endif

static void wake(NupStream *s) { condvarWakeAll(&s->cv); }

void nup_stream_init(NupStream *s, const char *name, uint64_t size) {
    memset(s, 0, sizeof(*s));
    mutexInit(&s->mutex);
    condvarInit(&s->cv);
    snprintf(s->name, sizeof(s->name), "%s", name ? name : "stream.nup");
    s->size = size;
    s->ring = malloc(NUP_STREAM_RING_SIZE);
    s->history = malloc(NUP_STREAM_HISTORY_SIZE);
    if (!s->ring || !s->history) nup_stream_fail(s, "Not enough memory for the NUP stream buffer.");
}

void nup_stream_destroy(NupStream *s) {
    if (!s) return;
    free(s->ring);
    free(s->history);
    free(s->toc_data);
    for (size_t i = 0; i < s->span_count; i++) free(s->spans[i].data);
    free(s->spans);
    memset(s, 0, sizeof(*s));
}

static void fail_locked(NupStream *s, const char *reason) {
    if (!s->error[0]) snprintf(s->error, sizeof(s->error), "%s", reason ? reason : "NUP stream failed.");
    s->failed = true;
    s->eof = true;
    wake(s);
}

void nup_stream_fail(NupStream *s, const char *reason) {
    mutexLock(&s->mutex);
    fail_locked(s, reason);
    mutexUnlock(&s->mutex);
}

void nup_stream_finish(NupStream *s) {
    mutexLock(&s->mutex);
    s->eof = true;
    if (s->write_pos != s->size && !s->error[0])
        snprintf(s->error, sizeof(s->error), "The NUP ended at %llu of %llu bytes.",
                 (unsigned long long)s->write_pos, (unsigned long long)s->size);
    s->failed = s->write_pos != s->size;
    wake(s);
    mutexUnlock(&s->mutex);
}

static void cache_overlap(NupStream *s, uint64_t write_at, const uint8_t *data, size_t n) {
    for (size_t i = 0; i < s->span_count; i++) {
        NupStreamSpan *sp = &s->spans[i];
        if (sp->filled == sp->size || write_at >= sp->off + sp->size || write_at + n <= sp->off) continue;
        uint64_t begin = write_at > sp->off ? write_at : sp->off;
        uint64_t end = write_at + n < sp->off + sp->size ? write_at + n : sp->off + sp->size;
        size_t take = (size_t)(end - begin);
        memcpy(sp->data + (begin - sp->off), data + (begin - write_at), take);
        sp->filled += take;
        if (sp->filled == sp->size) s->spans_ready++;
    }
}

static bool prepare_span(NupStream *s, size_t index, uint64_t off, uint64_t size) {
    NupStreamSpan *sp = &s->spans[index];
    sp->off = off;
    sp->size = size;
    sp->data = malloc(size ? (size_t)size : 1);
    if (!sp->data) {
        fail_locked(s, "Not enough memory for the NUP code/control cache.");
        return false;
    }
    if (off + size <= s->read_pos) {
        fail_locked(s, "A code/control range was read before the stream cache was ready.");
        return false;
    }
    uint64_t begin = s->read_pos > off ? s->read_pos : off;
    uint64_t available = s->write_pos > begin ? s->write_pos - begin : 0;
    if (begin < off + size && available) {
        uint64_t end = off + size;
        if (end > s->write_pos) end = s->write_pos;
        size_t take = (size_t)(end - begin);
        size_t ring_at = (size_t)((s->ring_head + (begin - s->read_pos)) % NUP_STREAM_RING_SIZE);
        size_t first = take < NUP_STREAM_RING_SIZE - ring_at ? take : NUP_STREAM_RING_SIZE - ring_at;
        memcpy(sp->data + (begin - off), s->ring + ring_at, first);
        if (take > first) memcpy(sp->data + (begin - off) + first, s->ring, take - first);
        sp->filled += take;
        if (sp->filled == sp->size) s->spans_ready++;
    }
    return true;
}

bool nup_stream_prepare(NupStream *s, Nup *n, char *err, size_t errn) {
    if (!s || !n) return false;
    mutexLock(&s->mutex);
    if (s->prepared) { mutexUnlock(&s->mutex); return true; }
    const NupTitle *t = nup_newest(n), *base = nup_base(n);
    size_t count = t ? nup_exefs_span_count(n, t) : 0;
    size_t records = 0;
    if (t && t->record_size) records++;
    if (base && base != t && base->record_size) records++;
    s->spans = calloc(count + records, sizeof(*s->spans));
    if (!s->spans) {
        fail_locked(s, "Not enough memory for the NUP stream index.");
        mutexUnlock(&s->mutex);
        return false;
    }
    s->span_count = count + records;
    bool ok = true;
    for (size_t i = 0; i < count && ok; i++) {
        uint64_t off = 0, stored = 0;
        if (!nup_exefs_span(n, t, i, &off, &stored)) {
            snprintf(err, errn, "The NUP's code index is damaged.");
            ok = false;
            break;
        }
        ok = prepare_span(s, i, off, stored);
    }
    size_t at = count;
    if (ok && t && t->record_size) ok = prepare_span(s, at++, t->record_offset, t->record_size);
    if (ok && base && base != t && base->record_size) ok = prepare_span(s, at++, base->record_offset, base->record_size);
    if (ok) s->prepared = true;
    mutexUnlock(&s->mutex);
    return ok;
}

static NupStreamSpan *find_span(NupStream *s, uint64_t off, size_t n) {
    for (size_t i = 0; i < s->span_count; i++) {
        NupStreamSpan *sp = &s->spans[i];
        if (off >= sp->off && off + n <= sp->off + sp->size) return sp;
    }
    return NULL;
}

/* How far past read_pos the stream data is already safely held in the TOC cache or in spans.
 * Small alignment gaps between cached spans are crossed as well; their bytes go into the history
 * buffer when dropped so they remain readable if anything asks for them later. */
#define NUP_STREAM_GAP_MAX 4096u

static uint64_t cached_frontier_locked(NupStream *s) {
    uint64_t at = s->read_pos, limit = s->write_pos;
    bool progressed = true;
    while (progressed && at < limit) {
        progressed = false;
        if (s->toc_data && at < s->toc_filled) {
            uint64_t to = s->toc_filled < limit ? s->toc_filled : limit;
            at = to;
            progressed = true;
            continue;
        }
        uint64_t best = at;
        for (size_t i = 0; i < s->span_count; i++) {
            NupStreamSpan *sp = &s->spans[i];
            uint64_t end = sp->off + sp->filled;
            if (end <= at || end > limit) continue;
            uint64_t start = sp->off > at ? sp->off : at;
            if (start - at <= NUP_STREAM_GAP_MAX && end > best) best = end;
        }
        if (best > at) { at = best; progressed = true; }
    }
    return at;
}

static void drop_locked(NupStream *s, uint64_t to) {
    uint64_t take = to - s->read_pos;
    s->ring_head = (s->ring_head + (size_t)take) % NUP_STREAM_RING_SIZE;
    s->ring_used -= (size_t)take;
    s->read_pos = to;
}

static uint64_t stream_rd64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static void cache_toc(NupStream *s, uint64_t off, const void *buf, size_t n) {
    if (off < 0x80) {
        size_t take = n < 0x80 - off ? n : (size_t)(0x80 - off);
        memcpy(s->head + off, buf, take);
        if (off + take > s->head_filled) s->head_filled = (size_t)(off + take);
    }
    if (!s->toc_data && s->head_filled >= 0x18) {
        uint64_t toc_off = stream_rd64(s->head + 8), toc_bytes = stream_rd64(s->head + 0x10);
        if (toc_off == 0x80 && toc_bytes && toc_bytes <= s->size - toc_off && toc_off + toc_bytes <= NUP_STREAM_TOC_MAX) {
            s->toc_size = (size_t)(toc_off + toc_bytes);
            s->toc_data = malloc(s->toc_size);
            if (s->toc_data) memcpy(s->toc_data, s->head, s->head_filled < s->toc_size ? s->head_filled : s->toc_size);
        }
    }
    if (s->toc_data && off < s->toc_size) {
        size_t take = n < s->toc_size - off ? n : s->toc_size - (size_t)off;
        memcpy(s->toc_data + off, buf, take);
        if (off + take > s->toc_filled) s->toc_filled = (size_t)(off + take);
    }
}

static size_t history_read(NupStream *s, uint64_t off, void *buf, size_t n) {
    if (!s->history_len || off < s->history_start || off >= s->read_pos) return 0;
    uint64_t available64 = s->history_start + s->history_len - off;
    size_t take = n;
    if (available64 < take) take = (size_t)available64;
    if (s->read_pos - off < take) take = (size_t)(s->read_pos - off);
    if (!take) return 0;
    size_t at = (size_t)((s->history_head + (off - s->history_start)) % NUP_STREAM_HISTORY_SIZE);
    size_t first = take < NUP_STREAM_HISTORY_SIZE - at ? take : NUP_STREAM_HISTORY_SIZE - at;
    memcpy(buf, s->history + at, first);
    if (take > first) memcpy((uint8_t *)buf + first, s->history, take - first);
    return take;
}

/* Bytes already consumed may be served from the retained TOC cache or the history ring.
 * Combining both closes the small gap at the TOC tail where the two caches meet. */
static size_t cached_prefix(NupStream *s, uint64_t off, void *buf, size_t n) {
    size_t got = 0;
    if (s->toc_data && off < s->toc_filled && off < s->read_pos) {
        uint64_t avail = s->toc_filled - off;
        if (avail > s->read_pos - off) avail = s->read_pos - off;
        size_t take = n < avail ? (size_t)n : (size_t)avail;
        memcpy(buf, s->toc_data + off, take);
        got += take;
    }
    if (got < n && off + got < s->read_pos)
        got += history_read(s, off + got, (uint8_t *)buf + got, n - got);
    return got;
}

static void history_push(NupStream *s, uint64_t off, const void *buf, size_t n) {
    if (!s->history || !n) return;
    if (n >= NUP_STREAM_HISTORY_SIZE) {
        s->history_start = off + n - NUP_STREAM_HISTORY_SIZE;
        s->history_head = 0;
        s->history_len = NUP_STREAM_HISTORY_SIZE;
        memcpy(s->history, (const uint8_t *)buf + n - NUP_STREAM_HISTORY_SIZE, NUP_STREAM_HISTORY_SIZE);
        return;
    }
    if (!s->history_len || off != s->history_start + s->history_len) {
        s->history_start = off;
        s->history_head = 0;
        s->history_len = 0;
    }
    size_t overflow = s->history_len + n > NUP_STREAM_HISTORY_SIZE ? s->history_len + n - NUP_STREAM_HISTORY_SIZE : 0;
    if (overflow) {
        s->history_head = (s->history_head + overflow) % NUP_STREAM_HISTORY_SIZE;
        s->history_start += overflow;
        s->history_len -= overflow;
    }
    size_t at = (s->history_head + s->history_len) % NUP_STREAM_HISTORY_SIZE;
    size_t first = n < NUP_STREAM_HISTORY_SIZE - at ? n : NUP_STREAM_HISTORY_SIZE - at;
    memcpy(s->history + at, buf, first);
    if (n > first) memcpy(s->history, (const uint8_t *)buf + first, n - first);
    s->history_len += n;
}

static void history_drop_locked(NupStream *s, uint64_t to) {
    uint64_t from = s->read_pos, take = to - from;
    if (!take) return;
    size_t at = (size_t)(from % NUP_STREAM_RING_SIZE);
    size_t first = take < NUP_STREAM_RING_SIZE - at ? (size_t)take : NUP_STREAM_RING_SIZE - at;
    history_push(s, from, s->ring + at, first);
    if (take > first) history_push(s, from + first, s->ring, (size_t)(take - first));
    drop_locked(s, to);
}

static int nup_stream_read_impl(void *user, uint64_t off, void *buf, size_t n, bool may_wait) {
    NupStream *s = user;
    if (!s || off + n > s->size) return -1;
    mutexLock(&s->mutex);
    if (s->toc_data && off + n <= s->toc_filled) {
        memcpy(buf, s->toc_data + off, n);
        mutexUnlock(&s->mutex);
        return 0;
    }
    NupStreamSpan *sp = find_span(s, off, n);
    if (!sp && off < s->read_pos) {
        size_t prefix = cached_prefix(s, off, buf, n);
        if (prefix == n) {
            mutexUnlock(&s->mutex);
            return 0;
        }
        if (prefix) {
            off += prefix;
            buf = (uint8_t *)buf + prefix;
            n -= prefix;
        }
    }
    if (sp) {
        /* A caller may only need a prefix of a cached span (e.g. the NSO header when sizing the HOME
         * prebuild). Wait for just that prefix, then release the ring bytes it occupied so the transport
         * can keep filling later spans; the full span remains available in sp->data for the converter. */
        uint64_t need = off + n - sp->off;
        if (sp->filled < need)
            app_log("MTP stream: waiting span off=%llu filled=%llu need=%llu size=%llu read=%llu write=%llu",
                    (unsigned long long)sp->off, (unsigned long long)sp->filled, (unsigned long long)need,
                    (unsigned long long)sp->size, (unsigned long long)s->read_pos, (unsigned long long)s->write_pos);
        while (sp->filled < need && !s->failed) {
            /* While waiting for a later span, release ring bytes already copied into the TOC cache or earlier
             * spans, otherwise a small ring can stall before the transport reaches this span. */
            uint64_t frontier = cached_frontier_locked(s);
            if (frontier > s->read_pos && frontier <= s->write_pos) {
                history_drop_locked(s, frontier);
                wake(s);
            }
            if (!may_wait && (s->eof || sp->off + need > s->read_pos + NUP_STREAM_RING_SIZE)) {
                /* Planning probe only: the code span sits beyond the ring, so don't block the
                 * transport or fail the install just to learn a ZBIC header we can live without. */
                mutexUnlock(&s->mutex);
                return -1;
            }
            if (s->ring_used == NUP_STREAM_RING_SIZE && sp->off + sp->filled >= s->write_pos) {
                if (!may_wait) {
                    mutexUnlock(&s->mutex);
                    return -1;
                }
                fail_locked(s, "The .nup keeps part of its code too far from the rest to install it while it arrives. "
                               "Copy it to the SD card and convert it there.");
                break;
            }
            condvarWait(&s->cv, &s->mutex);
        }
        if (sp->filled >= need) {
            memcpy(buf, sp->data + (off - sp->off), n);
            uint64_t consumed = sp->off + need;
            if (consumed > s->read_pos) {
                if (consumed <= s->write_pos) history_drop_locked(s, consumed);
                else drop_locked(s, consumed);
            }
            wake(s);
            mutexUnlock(&s->mutex);
            return 0;
        }
    } else {
        if (!may_wait) {
            mutexUnlock(&s->mutex);
            return -1;
        }
        if (off < s->read_pos) {
            char backward[220];
            snprintf(backward, sizeof(backward), "The NUP converter asked for an uncached backward read (off=%llu, read=%llu, len=%zu); the stream was stopped instead of risking corrupt output.",
                     (unsigned long long)off, (unsigned long long)s->read_pos, n);
            app_log("MTP stream: %s (history=%llu+%llu toc_filled=%zu)", backward,
                    (unsigned long long)s->history_start, (unsigned long long)s->history_len, s->toc_filled);
            fail_locked(s, "This .nup's files are in an order that can't be installed while it arrives. Copy it to the "
                           "SD card and convert it there.");
        } else {
            size_t done = 0;
            while (done < n && !s->failed) {
                uint64_t target = off + done;
                while (s->read_pos < target && !s->failed) {
                    uint64_t skip_to = target < s->write_pos ? target : s->write_pos;
                    history_drop_locked(s, skip_to);
                    wake(s);
                    if (s->read_pos < target && !s->eof) condvarWait(&s->cv, &s->mutex);
                    else if (s->read_pos < target) break;
                }
                while (s->read_pos == s->write_pos && !s->failed && !s->eof) condvarWait(&s->cv, &s->mutex);
                if (s->failed || s->read_pos > target) break;
                if (s->read_pos < target || s->read_pos == s->write_pos) break;
                size_t available = (size_t)(s->write_pos - s->read_pos);
                size_t take = n - done < available ? n - done : available;
                size_t ring_at = (size_t)(s->read_pos % NUP_STREAM_RING_SIZE);
                size_t first = take < NUP_STREAM_RING_SIZE - ring_at ? take : NUP_STREAM_RING_SIZE - ring_at;
                memcpy((uint8_t *)buf + done, s->ring + ring_at, first);
                if (take > first) memcpy((uint8_t *)buf + done + first, s->ring, take - first);
                cache_toc(s, target, (uint8_t *)buf + done, take);
                history_push(s, target, (uint8_t *)buf + done, take);
                drop_locked(s, target + take);
                wake(s);
                done += take;
            }
            if (done == n) {
                mutexUnlock(&s->mutex);
                return 0;
            }
            if (!s->error[0]) fail_locked(s, "The NUP stream ended before the requested data arrived.");
        }
    }
    mutexUnlock(&s->mutex);
    return -1;
}

int nup_stream_read(void *user, uint64_t off, void *buf, size_t n) {
    return nup_stream_read_impl(user, off, buf, n, true);
}

int nup_stream_read_try(void *user, uint64_t off, void *buf, size_t n) {
    return nup_stream_read_impl(user, off, buf, n, false);
}

int nup_stream_write(NupStream *s, uint64_t off, const void *buf, size_t n) {
    if (!s || !n) return 0;
    mutexLock(&s->mutex);
    if (off != s->write_pos) {
        fail_locked(s, "The NUP transport wrote data out of order.");
        mutexUnlock(&s->mutex);
        return -1;
    }
    const uint8_t *in = buf;
    size_t left = n;
    while (left && !s->failed) {
        size_t free_bytes = NUP_STREAM_RING_SIZE - s->ring_used;
        while (!free_bytes && !s->failed) {
            condvarWait(&s->cv, &s->mutex);
            free_bytes = NUP_STREAM_RING_SIZE - s->ring_used;
        }
        if (s->failed) break;
        size_t tail = NUP_STREAM_RING_SIZE - ((s->write_pos) % NUP_STREAM_RING_SIZE);
        size_t take = left < free_bytes ? left : free_bytes;
        if (take > tail) take = tail;
        size_t ring_at = (size_t)(s->write_pos % NUP_STREAM_RING_SIZE);
        memcpy(s->ring + ring_at, in, take);
        cache_overlap(s, off, in, take);
        s->write_pos += take;
        s->ring_used += take;
        off += take;
        in += take;
        left -= take;
        wake(s);
    }
    mutexUnlock(&s->mutex);
    return left ? -1 : 0;
}

bool nup_stream_is_ready(const NupStream *s) { return s && s->eof && !s->failed && s->write_pos == s->size; }
uint64_t nup_stream_received(const NupStream *s) { return s ? s->write_pos : 0; }
const char *nup_stream_error(const NupStream *s) { return s && s->error[0] ? s->error : NULL; }
