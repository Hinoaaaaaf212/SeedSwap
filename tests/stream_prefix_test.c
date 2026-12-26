/* Host-side concurrency test for nup_stream_read() partial-span reads.
 * Build (Linux/Docker): gcc -O2 -Wall -Wextra -I../source stream_prefix_test.c ../source/nup_stream.c -lpthread -o stream_prefix_test
 */
#include "nup_stream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TOTAL (150ull * 1024 * 1024)
#define GAP 5ull
#define SPAN0_OFF 1328ull
#define SPAN0_SIZE 83409547ull
#define SPAN1_OFF (SPAN0_OFF + SPAN0_SIZE + GAP)
#define SPAN1_SIZE 1052ull
#define SPAN2_OFF (SPAN1_OFF + SPAN1_SIZE + GAP)
#define SPAN2_SIZE 7831751ull
#define SPAN3_OFF (SPAN2_OFF + SPAN2_SIZE + GAP)
#define SPAN3_SIZE 42361428ull

static uint8_t byte_at(uint64_t off) { return (uint8_t)((off * 31ull + 7ull) & 0xff); }

/* Stubs for symbols referenced by nup_stream.c but unused in this test. */
void app_log(const char *fmt, ...) { (void)fmt; }
const NupTitle *nup_newest(const Nup *n) { (void)n; return NULL; }
const NupTitle *nup_base(const Nup *n) { (void)n; return NULL; }
uint32_t nup_exefs_span_count(const Nup *n, const NupTitle *t) { (void)n; (void)t; return 0; }
bool nup_exefs_span(const Nup *n, const NupTitle *t, uint32_t i, uint64_t *off, uint64_t *stored) {
    (void)n; (void)t; (void)i; (void)off; (void)stored; return false;
}

typedef struct { NupStream *s; } Writer;

static void *writer_fn(void *arg) {
    Writer *w = arg;
    uint8_t *buf = malloc(1u << 20);
    if (!buf) exit(2);
    for (uint64_t off = 0; off < TOTAL; off += (1u << 20)) {
        size_t n = (size_t)((TOTAL - off < (1u << 20)) ? (TOTAL - off) : (1u << 20));
        for (size_t i = 0; i < n; i++) buf[i] = byte_at(off + i);
        if (nup_stream_write(w->s, off, buf, n)) { fprintf(stderr, "write failed at %llu: %s\n",
            (unsigned long long)off, nup_stream_error(w->s) ? nup_stream_error(w->s) : "?"); exit(3); }
        usleep(200);
    }
    nup_stream_finish(w->s);
    free(buf);
    return NULL;
}

static int check_range(NupStream *s, uint64_t off, size_t n) {
    uint8_t *buf = malloc(n);
    if (!buf) return -1;
    if (nup_stream_read(s, off, buf, n)) {
        fprintf(stderr, "read failed off=%llu n=%zu: %s\n", (unsigned long long)off, n,
                nup_stream_error(s) ? nup_stream_error(s) : "?");
        free(buf);
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        if (buf[i] != byte_at(off + i)) {
            fprintf(stderr, "data mismatch at %llu: got %02x want %02x\n",
                    (unsigned long long)(off + i), buf[i], byte_at(off + i));
            free(buf);
            return -1;
        }
    }
    free(buf);
    return 0;
}

int main(void) {
    NupStream s;
    nup_stream_init(&s, "test.nup", TOTAL);
    s.spans = calloc(4, sizeof(*s.spans));
    s.span_count = 4;
    s.prepared = true;
    s.spans[0].off = SPAN0_OFF; s.spans[0].size = SPAN0_SIZE; s.spans[0].data = malloc(SPAN0_SIZE);
    s.spans[1].off = SPAN1_OFF; s.spans[1].size = SPAN1_SIZE; s.spans[1].data = malloc(SPAN1_SIZE);
    s.spans[2].off = SPAN2_OFF; s.spans[2].size = SPAN2_SIZE; s.spans[2].data = malloc(SPAN2_SIZE);
    s.spans[3].off = SPAN3_OFF; s.spans[3].size = SPAN3_SIZE; s.spans[3].data = malloc(SPAN3_SIZE);
    if (!s.spans[0].data || !s.spans[1].data || !s.spans[2].data || !s.spans[3].data) return 2;

    pthread_t th;
    Writer w = {&s};
    pthread_create(&th, NULL, writer_fn, &w);

    /* Plan phase: read only the first 0x100 bytes of each large span while the stream is arriving. */
    while (s.write_pos < SPAN0_OFF + 0x1000) usleep(100);
    if (check_range(&s, SPAN0_OFF, 0x100)) return 1;
    printf("prefix span0 ok (write_pos=%llu read_pos=%llu)\n",
           (unsigned long long)s.write_pos, (unsigned long long)s.read_pos);
    if (check_range(&s, SPAN1_OFF, SPAN1_SIZE)) return 1;
    if (check_range(&s, SPAN2_OFF, 0x100)) return 1;
    if (check_range(&s, SPAN3_OFF, 0x100)) return 1;
    printf("prefix span1/span2/span3 ok (write_pos=%llu read_pos=%llu)\n",
           (unsigned long long)s.write_pos, (unsigned long long)s.read_pos);

    /* Convert phase: full spans must still be readable and correct. */
    if (check_range(&s, SPAN0_OFF, SPAN0_SIZE)) return 1;
    if (check_range(&s, SPAN2_OFF, SPAN2_SIZE)) return 1;
    if (check_range(&s, SPAN3_OFF, SPAN3_SIZE)) return 1;
    printf("full spans ok\n");

    /* Simulate the converter draining the non-span RomFS tail so the writer can finish. */
    uint8_t *tail = malloc(1u << 20);
    while (!s.eof || s.read_pos < TOTAL) {
        if (s.failed) break;
        uint64_t off = s.read_pos;
        size_t n = (size_t)((TOTAL - off < (1u << 20)) ? (TOTAL - off) : (1u << 20));
        if (nup_stream_read(&s, off, tail, n)) break;
    }
    free(tail);

    pthread_join(th, NULL);
    if (s.failed || s.error[0]) { fprintf(stderr, "stream failed: %s\n", s.error); return 1; }
    printf("PASS\n");
    nup_stream_destroy(&s);
    return 0;
}
