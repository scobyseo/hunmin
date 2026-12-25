/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Issue #509 snapshot-stack measurement probe (docs/DESIGN-BACKSPACE-SNAPSHOT.md §3).
 * Measures sizeof(hm_snapshot), effective cap, capacity growth/realloc transient,
 * steady high-water stack bytes and process_key push/pop timing.
 *
 * Host example (MinGW):
 *   cc -O2 -Ilibhunmin/include -Ilibhunmin/src -Ithird_party/cJSON \
 *      tools/backspace-snapshot-measure.c build-mingw/libhunmin_static.a -lstdc++ \
 *      -o build-mingw/backspace-snapshot-measure
 *   HUNMIN_DATA_PATH=libhunmin/data build-mingw/backspace-snapshot-measure
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hunmin_internal.h"
#ifdef _WIN32
#include <windows.h>
static double now_us(void) {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1e6 / (double)f.QuadPart;
}
#else
#include <time.h>
static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1000.0;
}
#endif

int main(int argc, char **argv) {
    const char *dirs[1] = {(argc > 1) ? argv[1] : "libhunmin/data"};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 1);
    if (!ctx) { fprintf(stderr, "cannot load data from %s\n", dirs[0]); return 1; }
    const size_t bytes = 96u * 1024u - 32u;
    size_t by_bytes = bytes / sizeof(hm_snapshot);
    size_t eff = by_bytes < 512u ? by_bytes : 512u;
    printf("sizeof(hm_snapshot)=%zu\n", sizeof(hm_snapshot));
    printf("effective_max_entries=%zu\n", eff);
    printf("snapshot_array_bytes_at_cap=%zu\n", eff * sizeof(hm_snapshot));
    printf("sizeof(hunmin_buffered_preedit)=%zu\n", sizeof(hunmin_buffered_preedit));

    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    if (!l) return 1;
    hunmin_buffered_preedit_set_option(l, "word_cap", 0);
    size_t prev_cap = 0, peak_alloc = 0, peak_transient = 0;
    for (int i = 0; i < 513; i++) {
        hunmin_key_result out = {0};
        hunmin_buffered_preedit_process_key(l, (uint32_t)'r', 0, &out);
        if (l->snapcap != prev_cap) {
            size_t alloc = l->snapcap * sizeof(hm_snapshot) + 32u;
            size_t prev_alloc = prev_cap ? prev_cap * sizeof(hm_snapshot) + 32u : 0u;
            if (alloc > peak_alloc) peak_alloc = alloc;
            if (alloc + prev_alloc > peak_transient) peak_transient = alloc + prev_alloc;
            printf("cap_growth %zu -> %zu alloc=%zu transient=%zu depth=%zu\n",
                   prev_cap, l->snapcap, alloc, alloc + prev_alloc, l->nsnaplen);
            prev_cap = l->snapcap;
        }
    }
    printf("after_513 depth=%zu snapcap=%zu history_lost=%d live_snapshot_bytes=%zu peak_alloc=%zu peak_realloc_transient=%zu\n",
           l->nsnaplen, l->snapcap, (int)l->history_lost,
           l->snapcap * sizeof(hm_snapshot), peak_alloc, peak_transient);
    hunmin_buffered_preedit_free(l);

    const int rounds = 20, keys = 512;
    double push_total = 0, pop_total = 0;
    for (int r = 0; r < rounds; r++) {
        hunmin_buffered_preedit *t = hunmin_buffered_preedit_new(ctx, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
        if (!t) return 1;
        hunmin_buffered_preedit_set_option(t, "word_cap", 0);
        double a = now_us();
        for (int i = 0; i < keys; i++) {
            hunmin_key_result out = {0};
            hunmin_buffered_preedit_process_key(t, (uint32_t)'r', 0, &out);
        }
        double b = now_us();
        for (int i = 0; i < keys; i++) {
            hunmin_key_result out = {0};
            hunmin_buffered_preedit_process_key(t, 0x08, 0, &out);
        }
        double c = now_us();
        push_total += b - a;
        pop_total += c - b;
        hunmin_buffered_preedit_free(t);
    }
    printf("push_avg_us_per_key=%.4f\n", push_total / (rounds * keys));
    printf("pop_avg_us_per_key=%.4f\n", pop_total / (rounds * keys));
    hunmin_ctx_free(ctx);
    return 0;
}
