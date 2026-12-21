/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion-state-test.c - engine-owned personal state (FE25 / #428, design §5):
 * exact 265,616-byte layout, ingest labels, sliding window, decay,
 * eviction, rollback, invalid-state cases and the provider seam.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "suggestion_state.h"
#include "suggestion_crypto.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static unsigned long g_counter;
static char g_dirs[16][1024];
static int g_ndirs;

static const char *tmp_base(void) {
    const char *t = getenv("TEMP");
    if (!t || !*t) t = getenv("TMPDIR");
    if (!t || !*t) t = "/tmp";
    return t;
}

static void mkdir_one(const char *p) {
#if defined(_WIN32)
    _mkdir(p);
#else
    mkdir(p, 0700);
#endif
}
static void rmdir_one(const char *p) {
#if defined(_WIN32)
    _rmdir(p);
#else
    rmdir(p);
#endif
}
static void remove_file_in(const char *dir, const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    remove(p);
}
static const char *new_dir(void) {
    static char buf[1024];
#if defined(_WIN32)
    int pid = _getpid();
#else
    int pid = (int)getpid();
#endif
    snprintf(buf, sizeof buf, "%s/hunmin-state-test-%lu-%lu-%d", tmp_base(),
             (unsigned long)g_counter++, (unsigned long)time(NULL), pid);
    mkdir_one(buf);
    if (g_ndirs < 16) snprintf(g_dirs[g_ndirs++], 1024, "%s", buf);
    return buf;
}
static void cleanup_dirs(void) {
    static const char *names[] = {
        "suggestion-state-a", "suggestion-state-b", "suggestion-state-a.tmp",
        "suggestion-state-b.tmp", "suggestion-ring", "suggestion.lock"
    };
    for (int i = 0; i < g_ndirs; i++) {
        for (size_t j = 0; j < sizeof names / sizeof names[0]; j++)
            remove_file_in(g_dirs[i], names[j]);
        rmdir_one(g_dirs[i]);
    }
}

static int file_size_path(const char *dir, const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fclose(f);
    return (int)sz;
}
static int read_file_path(const char *dir, const char *name, uint8_t *out,
                          size_t cap) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    size_t n = fread(out, 1, cap, f);
    fclose(f);
    return (int)n;
}
static void write_file_path(const char *dir, const char *name,
                            const uint8_t *buf, size_t len) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (f) { fwrite(buf, 1, len, f); fclose(f); }
}
static void write_header_crcs(uint8_t *buf) {
    uint32_t body = suggestion_crc32(buf + 256, SUGGESTION_STATE_FILE_BYTES - 256);
    buf[104] = (uint8_t)(body);
    buf[105] = (uint8_t)(body >> 8);
    buf[106] = (uint8_t)(body >> 16);
    buf[107] = (uint8_t)(body >> 24);
    uint32_t head = suggestion_crc32(buf, 252);
    buf[252] = (uint8_t)(head);
    buf[253] = (uint8_t)(head >> 8);
    buf[254] = (uint8_t)(head >> 16);
    buf[255] = (uint8_t)(head >> 24);
}

static void hex_fill(char out[33], uint8_t b) {
    static const char h[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = h[b >> 4];
        out[i * 2 + 1] = h[b & 15];
    }
    out[32] = '\0';
}

static void make_rec(hunmin_suggestion_record *r, uint64_t seq, const char *oc,
                     uint8_t word, int has_fh, uint8_t fhword) {
    memset(r, 0, sizeof *r);
    r->seq = seq;
    snprintf(r->oc, sizeof r->oc, "%s", oc);
    r->shown = strcmp(oc, "not-shown") == 0 ? 0 : 1;
    snprintf(r->mv, sizeof r->mv, "m1");
    snprintf(r->sf, sizeof r->sf, "physical");
    snprintf(r->ok, sizeof r->ok, "completion");
    snprintf(r->cause, sizeof r->cause, "none");
    hex_fill(r->sh, word);
    hex_fill(r->th, (uint8_t)(word ^ 0x55));
    if (has_fh) {
        hex_fill(r->fh, fhword);
        r->has_fh = 1;
    }
    r->present = 0;
}

static void hash_bytes(uint8_t out[16], uint8_t b) {
    memset(out, b, 16);
}

static void test_layout_and_no_raw_text(void) {
    const char *dir = new_dir();
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 1);
    suggestion_state *st = suggestion_state_new(dir, key, "rules-secret-model");
    CHECK(st != NULL, "state new");
    CHECK(suggestion_state_load(st, 1000) == HUNMIN_SUGGESTION_STATE_FRESH,
          "fresh load");
    /* Synthetic raw word and layout: state must store hashes only. */
    const char *word = "\xEB\xB9\x84\xEB\xB0\x80\xEB\x8B\xA8\xEC\x96\xB4"; /* 비밀단어 */
    uint8_t word_h[16], pref_h[16];
    suggestion_hmac16(key, "suggestion1:word", word, strlen(word), word_h);
    suggestion_hmac16(key, "suggestion1:prefix", word, strlen(word), pref_h);
    hunmin_suggestion_record r;
    make_rec(&r, 1, "kept", 0, 0, 0);
    snprintf(r.mv, sizeof r.mv, "rules-secret-model");
    for (int i = 0; i < 16; i++) {
        snprintf(r.sh + i * 2, 3, "%02x", word_h[i]);
        snprintf(r.th + i * 2, 3, "%02x", pref_h[i]);
    }
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "ingest kept");
    CHECK(suggestion_state_commit(st, 1000) == 0, "commit v1");
    CHECK(suggestion_state_state_version(st) == 1, "version 1");
    CHECK(file_size_path(dir, "suggestion-state-a") == SUGGESTION_STATE_FILE_BYTES,
          "snapshot size %d", file_size_path(dir, "suggestion-state-a"));
    CHECK(file_size_path(dir, "suggestion-state-b") < 0,
          "second snapshot not written yet");
#if !defined(_WIN32)
    {
        struct stat st;
        char sp[2048];
        snprintf(sp, sizeof sp, "%s/%s", dir, "suggestion-state-a");
        CHECK(stat(sp, &st) == 0 && (st.st_mode & 0777) == 0600,
              "state snapshot mode 0600, got %o", st.st_mode & 0777);
    }
#endif

    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    CHECK(read_file_path(dir, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES) ==
              SUGGESTION_STATE_FILE_BYTES, "read snapshot");
    CHECK(memcmp(buf, "HUNST001", 8) == 0, "magic");
    CHECK(buf[8] == 1 && buf[9] == 0, "state_schema=1");
    CHECK(buf[10] == 0 && buf[11] == 1, "header_bytes=256");
    /* offsets: words at 256, first entry weight/hash/flags; window at 265216 */
    uint32_t w = (uint32_t)buf[256 + 16] | ((uint32_t)buf[256 + 17] << 8) |
                 ((uint32_t)buf[256 + 18] << 16) |
                 ((uint32_t)buf[256 + 19] << 24);
    CHECK(w == 65536, "word weight Q16.16 1.0, got %u", w);
    CHECK((buf[256 + 30] & 1) == 1, "word occupied flag");
    CHECK(buf[265216] == 1, "window first entry kept");
    /* calibration[surface0 kind0 cause0]: shown=1.0, kept=1.0, undo=0 */
    uint32_t cs = (uint32_t)buf[264448] | ((uint32_t)buf[264449] << 8) |
                  ((uint32_t)buf[264450] << 16) | ((uint32_t)buf[264451] << 24);
    uint32_t ck = (uint32_t)buf[264452] | ((uint32_t)buf[264453] << 8) |
                  ((uint32_t)buf[264454] << 16) | ((uint32_t)buf[264455] << 24);
    CHECK(cs == 65536 && ck == 65536, "calibration shown/kept");
    /* no raw text/layout/model strings anywhere in the snapshot */
    const char *needles[] = {word, "sin3-p2-basic", "rules-secret-model"};
    for (int n = 0; n < 3; n++) {
        size_t nl = strlen(needles[n]);
        for (size_t i = 0; i + nl <= SUGGESTION_STATE_FILE_BYTES; i++) {
            if (memcmp(buf + i, needles[n], nl) == 0) {
                CHECK(0, "snapshot contains raw string");
                break;
            }
        }
    }
    /* decode path */
    suggestion_state *st2 = suggestion_state_new(dir, key, "rules-secret-model");
    int sc = 0;
    CHECK(suggestion_state_decode(buf, st2, &sc) == 0 && sc == 1,
          "decode snapshot");
    int present = 0;
    uint32_t age = 999;
    int32_t ww = suggestion_state_word_weight(st2, word_h, 1000, &present, &age);
    CHECK(present && ww == 65536 && age == 0,
          "decoded word weight/age %d/%u", present, age);
    int ppresent = 0;
    CHECK(suggestion_state_prefix_weight(st2, pref_h, 1000, &ppresent) == 65536 &&
              ppresent, "decoded prefix weight");
    suggestion_state_free(st2);
    suggestion_state_free(st);
    free(buf);
}

static void test_ingest_labels_and_window(void) {
    const char *dir = new_dir();
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 11);
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    CHECK(suggestion_state_load(st, 1000) == HUNMIN_SUGGESTION_STATE_FRESH,
          "fresh labels");
    hunmin_suggestion_record r;
    /* kept A */
    make_rec(&r, 1, "kept", 0x11, 0, 0);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "kept ingest");
    uint8_t hA[16];
    hash_bytes(hA, 0x11);
    int pr = 0; uint32_t age = 999;
    int32_t wA = suggestion_state_word_weight(st, hA, 1000, &pr, &age);
    CHECK(pr && wA == 65536 && age == 0, "kept +1.0 and MRU age 0");
    uint32_t d = 0, k = 0, u = 0, dis = 0, re = 0;
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 1 && k == 1, "window kept");
    /* dismissed B */
    make_rec(&r, 2, "dismissed", 0x22, 0, 0);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "dismissed ingest");
    uint8_t hB[16]; hash_bytes(hB, 0x22); pr = 0;
    int32_t wB = suggestion_state_word_weight(st, hB, 1000, &pr, &age);
    CHECK(pr && wB == -16384, "dismissed -0.25, got %d", wB);
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 2 && dis == 1, "window dismissed");
    /* retyped C -> D */
    make_rec(&r, 3, "retyped", 0x33, 1, 0x44);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "retyped ingest");
    uint8_t hC[16], hD[16];
    hash_bytes(hC, 0x33); hash_bytes(hD, 0x44);
    pr = 0;
    int32_t wC = suggestion_state_word_weight(st, hC, 1000, &pr, &age);
    int32_t wD = suggestion_state_word_weight(st, hD, 1000, &pr, &age);
    CHECK(wC == -32768 && wD == 65536, "retyped -0.5 sh / +1.0 fh: %d/%d", wC, wD);
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 3 && re == 1, "window retyped");
    /* backspace-undone E -> F */
    make_rec(&r, 4, "backspace-undone", 0x45, 1, 0x46);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "undo ingest");
    uint8_t hE[16], hF[16];
    hash_bytes(hE, 0x45); hash_bytes(hF, 0x46);
    CHECK(suggestion_state_word_weight(st, hE, 1000, &pr, &age) == -32768 &&
              suggestion_state_word_weight(st, hF, 1000, &pr, &age) == 65536,
          "backspace-undone labels");
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 4 && u == 1, "window selected-undone");
    /* not-chosen / mode-switched / unknown / not-shown update nothing */
    make_rec(&r, 5, "not-chosen", 0x55, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, 6, "mode-switched", 0x66, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, 7, "unknown", 0x77, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, 8, "not-shown", 0x88, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    uint8_t hx[16];
    uint8_t skip[] = {0x55, 0x66, 0x77, 0x88};
    for (int i = 0; i < 4; i++) {
        hash_bytes(hx, skip[i]);
        pr = 0;
        CHECK(suggestion_state_word_weight(st, hx, 1000, &pr, &age) == 0 && !pr,
              "non-training outcome updated no word");
    }
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 4 && k == 1 && u == 1 && dis == 1 && re == 1,
          "non-decided rounds did not enter window");
    /* multi-candidate round: kept + not-chosen => one window entry */
    hunmin_suggestion_record round[2];
    make_rec(&round[0], 9, "kept", 0x91, 0, 0);
    make_rec(&round[1], 10, "not-chosen", 0x92, 0, 0);
    CHECK(suggestion_state_ingest_round(st, round, 2) == 0, "multi ingest");
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 5 && k == 2, "multi-candidate round adds one window entry");
    suggestion_state_free(st);

    /* circular window overwrite: 60 dismissed rounds keep 50 */
    const char *d2 = new_dir();
    st = suggestion_state_new(d2, key, "m1");
    suggestion_state_load(st, 1000);
    for (int i = 0; i < 60; i++) {
        make_rec(&r, (uint64_t)(i + 1), "dismissed", (uint8_t)(0x20 + i), 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
    }
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 50 && dis == 50, "window capped at 50");
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    suggestion_state_encode(st, buf);
    uint32_t head = (uint32_t)buf[72] | ((uint32_t)buf[73] << 8) |
                    ((uint32_t)buf[74] << 16) | ((uint32_t)buf[75] << 24);
    uint32_t count = (uint32_t)buf[76] | ((uint32_t)buf[77] << 8) |
                     ((uint32_t)buf[78] << 16) | ((uint32_t)buf[79] << 24);
    CHECK(head == 10 && count == 50, "win_head=%u win_count=%u", head, count);
    free(buf);
    suggestion_state_free(st);
}

static void test_decay_commit_and_rounding(void) {
    const char *dir = new_dir();
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 31);
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    suggestion_state_load(st, 1000);
    hunmin_suggestion_record r;
    make_rec(&r, 1, "kept", 0x31, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    CHECK(suggestion_state_commit(st, 1000) == 0, "commit 1");
    uint8_t h[16]; hash_bytes(h, 0x31);
    int pr = 0; uint32_t age = 0;
    const uint64_t week = 7ull * 24ull * 3600ull * 1000ull;
    CHECK(suggestion_state_word_weight(st, h, 1000 + week, &pr, &age) == 32768,
          "query decay at 7d = half");
    CHECK(suggestion_state_commit(st, 1000 + week) == 0, "commit at 7d");
    CHECK(suggestion_state_updated_wall_ms(st) == 1000 + week, "anchor advanced");
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    read_file_path(dir, "suggestion-state-b", buf, SUGGESTION_STATE_FILE_BYTES);
    uint32_t w = (uint32_t)buf[256 + 16] | ((uint32_t)buf[256 + 17] << 8) |
                 ((uint32_t)buf[256 + 18] << 16) |
                 ((uint32_t)buf[256 + 19] << 24);
    CHECK((int32_t)w == 32768, "stored decayed weight %d", (int)w);
    /* backward wall jump: delta=0 and anchor resets, no decay */
    uint64_t back = 1000 + week - 5000;
    CHECK(suggestion_state_commit(st, back) == 0, "commit back jump");
    CHECK(suggestion_state_updated_wall_ms(st) == back, "anchor reset to now");
    CHECK(suggestion_state_word_weight(st, h, back, &pr, &age) == 32768,
          "backward jump decays nothing");
    suggestion_state_free(st);
    free(buf);

    /* rounding half away from zero: weight +1 and -1 after one half-life */
    const char *d2 = new_dir();
    st = suggestion_state_new(d2, key, "m1");
    suggestion_state_load(st, 1000);
    make_rec(&r, 1, "kept", 0x32, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    suggestion_state_commit(st, 1000);
    buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    read_file_path(d2, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
    /* patch word0 weight = 1, word1 weight = -1, both occupied */
    buf[256 + 16] = 1; buf[256 + 17] = 0; buf[256 + 18] = 0; buf[256 + 19] = 0;
    memset(buf + 256 + 32, 0, 32);
    buf[256 + 32 + 16] = 0xFF; buf[256 + 32 + 17] = 0xFF;
    buf[256 + 32 + 18] = 0xFF; buf[256 + 32 + 19] = 0xFF;
    buf[256 + 32 + 30] = 1;
    /* header updated_wall_ms = 1000, version 1 already; rewrite CRCs */
    write_header_crcs(buf);
    write_file_path(d2, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
    remove_file_in(d2, "suggestion-state-b");
    suggestion_state_free(st);
    st = suggestion_state_new(d2, key, "m1");
    CHECK(suggestion_state_load(st, 1000) == HUNMIN_SUGGESTION_STATE_OK,
          "load patched snapshot");
    CHECK(suggestion_state_commit(st, 1000 + week) == 0, "commit half-life");
    read_file_path(d2, "suggestion-state-b", buf, SUGGESTION_STATE_FILE_BYTES);
    int32_t w0 = (int32_t)((uint32_t)buf[256 + 16] | ((uint32_t)buf[256 + 17] << 8) |
                           ((uint32_t)buf[256 + 18] << 16) | ((uint32_t)buf[256 + 19] << 24));
    int32_t w1 = (int32_t)((uint32_t)buf[256 + 32 + 16] | ((uint32_t)buf[256 + 32 + 17] << 8) |
                           ((uint32_t)buf[256 + 32 + 18] << 16) | ((uint32_t)buf[256 + 32 + 19] << 24));
    CHECK(w0 == 1 && w1 == -1, "half away from zero: %d/%d", w0, w1);
    free(buf);
    suggestion_state_free(st);
}

static void test_rollback_and_auto_rollback(void) {
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 41);
    const char *dir = new_dir();
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    suggestion_state_config cfg;
    suggestion_state_get_config(st, &cfg);
    CHECK(cfg.automatic_rollback == 0, "automatic rollback default OFF");
    suggestion_state_load(st, 0);
    hunmin_suggestion_record r;
    make_rec(&r, 1, "kept", 0x51, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    CHECK(suggestion_state_commit(st, 0) == 0, "v1");
    make_rec(&r, 2, "kept", 0x52, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    CHECK(suggestion_state_commit(st, 0) == 0, "v2");
    CHECK(suggestion_state_state_version(st) == 2, "version2");
    CHECK(suggestion_state_manual_rollback(st, 0) == 0, "manual rollback");
    CHECK(suggestion_state_state_version(st) == 3 &&
              suggestion_state_rolled_back_from(st) == 2,
          "manual rollback monotonic version 3 from 2");
    uint8_t h1[16], h2[16];
    hash_bytes(h1, 0x51); hash_bytes(h2, 0x52);
    int pr = 0; uint32_t age = 0;
    CHECK(suggestion_state_word_weight(st, h1, 0, &pr, &age) == 65536,
          "rolled back state has v1 word");
    CHECK(suggestion_state_word_weight(st, h2, 0, &pr, &age) == 0,
          "v2 word removed by rollback");
    CHECK(suggestion_state_manual_rollback(st, 0) == 0 &&
              suggestion_state_state_version(st) == 4 &&
              suggestion_state_word_weight(st, h2, 0, &pr, &age) == 65536,
          "second rollback returns to v2 contents");
    suggestion_state_free(st);

    /* automatic rollback: full 50-decided window + min selected sample */
    const char *d2 = new_dir();
    st = suggestion_state_new(d2, key, "m1");
    suggestion_state_config on = {1, 2, 900, 0};
    suggestion_state_configure(st, &on);
    suggestion_state_load(st, 0);
    make_rec(&r, 1, "kept", 0x61, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    CHECK(suggestion_state_commit(st, 0) == 0, "auto v1");
    make_rec(&r, 2, "kept", 0x62, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    CHECK(suggestion_state_commit(st, 0) == 0, "auto v2");
    uint64_t seq = 3;
    make_rec(&r, seq++, "kept", 0x63, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, seq++, "kept", 0x64, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, seq++, "backspace-undone", 0x65, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    for (int i = 0; i < 47; i++) {
        make_rec(&r, seq++, "dismissed", (uint8_t)(0x70 + i), 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
    }
    CHECK(suggestion_state_commit(st, 0) == 0, "auto trigger commit");
    CHECK(suggestion_state_state_version(st) == 3 &&
              suggestion_state_rollback_latch(st) == 1 &&
              suggestion_state_rolled_back_from(st) == 2,
          "automatic rollback restored previous as v3, latch/from %u/%llu",
          suggestion_state_rollback_latch(st),
          (unsigned long long)suggestion_state_rolled_back_from(st));
    uint32_t d = 0, k = 0, u = 0, dis = 0, re = 0;
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 0, "automatic rollback cleared the window");
    CHECK(suggestion_state_consumed_seq(st) == 52,
          "rolled-back consumed_seq preserved %llu",
          (unsigned long long)suggestion_state_consumed_seq(st));
    /* A fresh full window + minimum sample permits a second automatic cycle;
     * the latch records that automatic rollback has been used. */
    seq = 53;
    make_rec(&r, seq++, "kept", 0x71, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, seq++, "backspace-undone", 0x72, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    for (int i = 0; i < 48; i++) {
        make_rec(&r, seq++, "dismissed", (uint8_t)(0x80 + (i & 15)), 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
    }
    CHECK(suggestion_state_commit(st, 0) == 0, "second auto trigger commit");
    CHECK(suggestion_state_state_version(st) == 4 &&
              suggestion_state_rollback_latch(st) == 1 &&
              suggestion_state_rolled_back_from(st) == 3,
          "second automatic rollback monotonic/latch/from %llu/%u/%llu",
          (unsigned long long)suggestion_state_state_version(st),
          suggestion_state_rollback_latch(st),
          (unsigned long long)suggestion_state_rolled_back_from(st));
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 0, "second automatic rollback cleared the window");
    suggestion_state_free(st);

    /* automatic rollback OFF default keeps the full window */
    const char *d3 = new_dir();
    st = suggestion_state_new(d3, key, "m1");
    suggestion_state_load(st, 0);
    make_rec(&r, 1, "kept", 0x81, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    suggestion_state_commit(st, 0);
    make_rec(&r, 2, "kept", 0x82, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    suggestion_state_commit(st, 0);
    seq = 3;
    for (int i = 0; i < 50; i++) {
        make_rec(&r, seq++, "dismissed", (uint8_t)(0x90 + (i & 31)), 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
    }
    suggestion_state_commit(st, 0);
    CHECK(suggestion_state_state_version(st) == 3 &&
              suggestion_state_rollback_latch(st) == 0,
          "auto off leaves state v3 latch 0");
    suggestion_state_window_counts(st, &d, &k, &u, &dis, &re);
    CHECK(d == 50 && dis == 50, "auto off keeps full window");
    suggestion_state_free(st);

    /* Automatic rollback with no valid previous snapshot resets sequences. */
    const char *d4 = new_dir();
    st = suggestion_state_new(d4, key, "m1");
    suggestion_state_config on2 = {1, 2, 900, 0};
    suggestion_state_configure(st, &on2);
    suggestion_state_load(st, 0);
    make_rec(&r, 1, "kept", 0x41, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    CHECK(suggestion_state_commit(st, 0) == 0, "no-prev v1");
    seq = 2;
    make_rec(&r, seq++, "kept", 0x42, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    make_rec(&r, seq++, "backspace-undone", 0x43, 0, 0);
    suggestion_state_ingest_round(st, &r, 1);
    for (int i = 0; i < 48; i++) {
        make_rec(&r, seq++, "dismissed", (uint8_t)(0x50 + (i & 15)), 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
    }
    CHECK(suggestion_state_commit(st, 0) == 0, "no-prev auto commit");
    CHECK(suggestion_state_rollback_latch(st) == 1 &&
              suggestion_state_consumed_seq(st) == 51 &&
              suggestion_state_word_event_seq(st) == 0 &&
              suggestion_state_key_press_seq(st) == 0,
          "no-previous auto rollback preserved consumed_seq, reset sequences (%llu)",
          (unsigned long long)suggestion_state_consumed_seq(st));
    suggestion_state_free(st);
}

static void st_put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void st_put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void test_caps_eviction_and_keys(void) {
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 51);
    const char *dir = new_dir();
    /* Build a valid snapshot with all 4096 words, 4096 prefixes and 512 MRU
     * entries occupied, then ingest one more kept record and assert the caps
     * and eviction happen. This tests the same table limits without paying
     * 4096 * O(table) ingests. */
    uint8_t *buf = (uint8_t *)calloc(1, SUGGESTION_STATE_FILE_BYTES);
    memcpy(buf, "HUNST001", 8);
    buf[8] = 1; buf[9] = 0;
    buf[10] = 0; buf[11] = 1;
    st_put64(buf + 16, 1);       /* state_version */
    st_put64(buf + 32, 100);     /* word_event_seq */
    uint8_t kid14[16];
    suggestion_hmac16(key, "suggestion1:key-id", "", 0, kid14);
    memcpy(buf + 48, kid14, 8);
    suggestion_hmac16(key, "suggestion1:model", "m1", 2, kid14);
    memcpy(buf + 56, kid14, 8);
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
        uint8_t *p = buf + 256 + (size_t)i * 32;
        p[0] = (uint8_t)(i & 0xFF);
        p[1] = (uint8_t)((i >> 8) & 0xFF);
        p[2] = 0xA1; p[3] = 0xB2;
        st_put32(p + 16, 65536);
        st_put64(p + 20, (uint64_t)(i + 1));
        p[30] = 1;
    }
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        uint8_t *p = buf + 131328 + (size_t)i * 28;
        p[0] = (uint8_t)(i & 0xFF);
        p[1] = (uint8_t)((i >> 8) & 0xFF);
        p[2] = 0xC3; p[3] = 0xD4;
        st_put32(p + 16, 65536);
        st_put64(p + 20, (uint64_t)(i + 1));
    }
    for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
        uint8_t *p = buf + 246016 + (size_t)i * 24;
        p[0] = (uint8_t)(i & 0xFF);
        p[1] = (uint8_t)((i >> 8) & 0xFF);
        p[2] = 0xE5; p[3] = 0xF6;
        st_put64(p + 16, (uint64_t)(i + 1));
    }
    write_header_crcs(buf);
    write_file_path(dir, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    CHECK(suggestion_state_load(st, 0) == HUNMIN_SUGGESTION_STATE_OK,
          "load full-table snapshot");
    hunmin_suggestion_record r;
    make_rec(&r, 5000, "kept", 0xAA, 0, 0);
    for (int k = 0; k < 16; k++) {
        snprintf(r.sh + k * 2, 3, "%02x", (unsigned)(0xF0 + (k & 3)));
        snprintf(r.th + k * 2, 3, "%02x", (unsigned)(0xE0 + (k & 3)));
    }
    r.sh[0] = 'f'; r.sh[1] = 'e'; r.th[0] = 'd'; r.th[1] = 'e';
    suggestion_state_ingest_round(st, &r, 1);
    suggestion_state_encode(st, buf);
    int words_used = 0, pref_used = 0, mru_used = 0;
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++)
        if (buf[256 + i * 32 + 30] & 1) words_used++;
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        int nz = 0;
        for (int k = 0; k < 28; k++) nz |= buf[131328 + i * 28 + k];
        if (nz) pref_used++;
    }
    for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
        int nz = 0;
        for (int k = 0; k < 24; k++) nz |= buf[246016 + i * 24 + k];
        if (nz) mru_used++;
    }
    CHECK(words_used == SUGGESTION_STATE_WORDS, "word table capped 4096, got %d", words_used);
    CHECK(pref_used == SUGGESTION_STATE_PREFIXES, "prefix table capped 4096, got %d", pref_used);
    CHECK(mru_used == SUGGESTION_STATE_MRU, "MRU table capped 512, got %d", mru_used);
    free(buf);

    /* keys table cap 256 + live recency persisted on commit */
    for (int i = 0; i < SUGGESTION_STATE_KEYS + 1; i++) {
        char lay[32];
        uint8_t d16[16];
        snprintf(lay, sizeof lay, "layout-%03d", i);
        suggestion_hmac16(key, "suggestion1:layout", lay, strlen(lay), d16);
        CHECK(suggestion_state_live_key(st, d16, (uint16_t)i) == 0, "live key");
    }
    CHECK(suggestion_state_key_press_seq(st) == SUGGESTION_STATE_KEYS + 1,
          "key_press_seq increments per key");
    uint8_t ld[8];
    uint8_t d16[16];
    suggestion_hmac16(key, "suggestion1:layout", "layout-256", strlen("layout-256"), d16);
    memcpy(ld, d16, 8);
    int kp = 0; uint32_t recency = 999;
    int32_t kw = suggestion_state_key_weight(st, ld, 256, 0, &kp, &recency);
    CHECK(kp && kw == 65536 && recency == 0,
          "last key weight/recency %d/%d/%u", kp, kw, recency);
    suggestion_hmac16(key, "suggestion1:layout", "layout-255", strlen("layout-255"), d16);
    memcpy(ld, d16, 8);
    int kp0 = 0;
    suggestion_state_key_weight(st, ld, 255, 0, &kp0, &recency);
    CHECK(kp0 && recency == 1, "older key recency 1, got %u/%d", recency, kp0);
    CHECK(suggestion_state_commit(st, 100) == 0, "commit keys");
    buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    suggestion_state_encode(st, buf);
    int keys_used = 0;
    for (int i = 0; i < SUGGESTION_STATE_KEYS; i++)
        if (buf[258304 + i * 24 + 10] & 1) keys_used++;
    CHECK(keys_used == SUGGESTION_STATE_KEYS, "key table capped 256, got %d", keys_used);
    free(buf);
    suggestion_state_free(st);
}

static void test_invalid_newer_key_model_corrupt(void) {
    uint8_t key1[32], key2[32];
    for (int i = 0; i < 32; i++) { key1[i] = (uint8_t)(i + 61); key2[i] = (uint8_t)(i + 91); }
    /* newer schema leaves file untouched and disables commits/ingest */
    {
        const char *dir = new_dir();
        suggestion_state *st = suggestion_state_new(dir, key1, "m1");
        suggestion_state_load(st, 0);
        hunmin_suggestion_record r;
        make_rec(&r, 1, "kept", 0x01, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        suggestion_state_free(st);
        uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        read_file_path(dir, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
        buf[8] = 2; buf[9] = 0;
        write_header_crcs(buf);
        write_file_path(dir, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
        st = suggestion_state_new(dir, key1, "m1");
        CHECK(suggestion_state_load(st, 0) == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA,
              "newer state schema refused");
        uint8_t *after = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        read_file_path(dir, "suggestion-state-a", after, SUGGESTION_STATE_FILE_BYTES);
        CHECK(memcmp(buf, after, SUGGESTION_STATE_FILE_BYTES) == 0,
              "newer schema snapshot untouched");
        make_rec(&r, 2, "kept", 0x02, 0, 0);
        CHECK(suggestion_state_ingest_round(st, &r, 1) != 0 &&
                  suggestion_state_commit(st, 1) != 0,
              "newer schema disables ingest/commit");
        free(buf); free(after);
        suggestion_state_free(st);
    }
    /* key mismatch discards snapshots and ring, fresh epoch */
    {
        const char *dir = new_dir();
        suggestion_state *st = suggestion_state_new(dir, key1, "m1");
        suggestion_state_load(st, 0);
        hunmin_suggestion_record r;
        make_rec(&r, 1, "kept", 0x11, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        suggestion_state_free(st);
        uint8_t dummy[16] = {0};
        write_file_path(dir, "suggestion-ring", dummy, sizeof dummy);
        st = suggestion_state_new(dir, key2, "m1");
        CHECK(suggestion_state_load(st, 0) == HUNMIN_SUGGESTION_STATE_FRESH,
              "key mismatch starts fresh");
        CHECK(file_size_path(dir, "suggestion-state-a") < 0 &&
                  file_size_path(dir, "suggestion-state-b") < 0 &&
                  file_size_path(dir, "suggestion-ring") > 0,
              "key mismatch discarded state snapshots only, ring retained");
        suggestion_state_free(st);
    }
    /* model digest mismatch: replace both with one fresh snapshot */
    {
        const char *dir = new_dir();
        suggestion_state *st = suggestion_state_new(dir, key1, "m1");
        suggestion_state_load(st, 0);
        hunmin_suggestion_record r;
        make_rec(&r, 1, "kept", 0x21, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        suggestion_state_free(st);
        st = suggestion_state_new(dir, key1, "m2");
        CHECK(suggestion_state_load(st, 10) == HUNMIN_SUGGESTION_STATE_FRESH,
              "model mismatch fresh");
        CHECK(file_size_path(dir, "suggestion-state-a") == SUGGESTION_STATE_FILE_BYTES &&
                  file_size_path(dir, "suggestion-state-b") < 0,
              "model mismatch leaves one fresh snapshot");
        CHECK(suggestion_state_state_version(st) == 2,
              "model fresh version %llu",
              (unsigned long long)suggestion_state_state_version(st));
        CHECK(suggestion_state_manual_rollback(st, 10) != 0,
              "rollback across model change invalid");
        /* Old-model ring records are consumed without changing new state. */
        hunmin_suggestion_record old_model;
        make_rec(&old_model, 50, "kept", 0x77, 0, 0);
        CHECK(suggestion_state_ingest_round(st, &old_model, 1) == 0,
              "old model record consumed");
        uint8_t old_h[16];
        hash_bytes(old_h, 0x77);
        int op = 0; uint32_t oage = 0;
        CHECK(suggestion_state_word_weight(st, old_h, 10, &op, &oage) == 0,
              "old-model record did not update new model state");
        suggestion_state_free(st);
    }
    /* corrupt current rolls previous forward; corrupt previous loads current */
    {
        const char *dir = new_dir();
        suggestion_state *st = suggestion_state_new(dir, key1, "m1");
        suggestion_state_load(st, 0);
        hunmin_suggestion_record r;
        make_rec(&r, 1, "kept", 0x31, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        make_rec(&r, 2, "kept", 0x32, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        suggestion_state_free(st);
        /* corrupt current snapshot b (body byte); previous a stays valid */
        uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        read_file_path(dir, "suggestion-state-b", buf, SUGGESTION_STATE_FILE_BYTES);
        buf[300] ^= 0x5A;
        write_file_path(dir, "suggestion-state-b", buf, SUGGESTION_STATE_FILE_BYTES);
        st = suggestion_state_new(dir, key1, "m1");
        int rc = suggestion_state_load(st, 0);
        CHECK(rc == HUNMIN_SUGGESTION_STATE_OK &&
                  suggestion_state_state_version(st) == 3,
              "corrupt current rolled previous forward as v3, rc=%d ver=%llu",
              rc, (unsigned long long)suggestion_state_state_version(st));
        uint8_t h1[16], h2[16];
        hash_bytes(h1, 0x31); hash_bytes(h2, 0x32);
        int pr = 0; uint32_t age = 0;
        CHECK(suggestion_state_word_weight(st, h1, 0, &pr, &age) == 65536 &&
                  suggestion_state_word_weight(st, h2, 0, &pr, &age) == 0,
              "rolled-forward state has previous contents");
        suggestion_state_free(st);

        /* corrupt previous (a) while current b valid: load current normally */
        const char *dir2 = new_dir();
        st = suggestion_state_new(dir2, key1, "m1");
        suggestion_state_load(st, 0);
        make_rec(&r, 1, "kept", 0x41, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        make_rec(&r, 2, "kept", 0x42, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        suggestion_state_free(st);
        read_file_path(dir2, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
        buf[300] ^= 0x5A;
        write_file_path(dir2, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
        st = suggestion_state_new(dir2, key1, "m1");
        rc = suggestion_state_load(st, 0);
        CHECK(rc == HUNMIN_SUGGESTION_STATE_OK &&
                  suggestion_state_state_version(st) == 2,
              "corrupt previous keeps current v2, rc=%d ver=%llu",
              rc, (unsigned long long)suggestion_state_state_version(st));
        suggestion_state_free(st);

        /* both corrupt: fresh, ring retained */
        const char *dir3 = new_dir();
        st = suggestion_state_new(dir3, key1, "m1");
        suggestion_state_load(st, 0);
        make_rec(&r, 1, "kept", 0x51, 0, 0);
        suggestion_state_ingest_round(st, &r, 1);
        suggestion_state_commit(st, 0);
        suggestion_state_free(st);
        read_file_path(dir3, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
        buf[300] ^= 0x5A;
        write_file_path(dir3, "suggestion-state-a", buf, SUGGESTION_STATE_FILE_BYTES);
        write_file_path(dir3, "suggestion-state-b", buf, SUGGESTION_STATE_FILE_BYTES);
        uint8_t dummy[16] = {1};
        write_file_path(dir3, "suggestion-ring", dummy, sizeof dummy);
        st = suggestion_state_new(dir3, key1, "m1");
        CHECK(suggestion_state_load(st, 0) == HUNMIN_SUGGESTION_STATE_FRESH,
              "both corrupt starts fresh");
        CHECK(file_size_path(dir3, "suggestion-ring") == (int)sizeof dummy,
              "ring retained under matching key");
        suggestion_state_free(st);
        free(buf);
    }
}

static void test_insertion_calibration_and_mru_enumeration(void) {
    const char *dir = new_dir();
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 71);
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    CHECK(suggestion_state_load(st, 1000) == HUNMIN_SUGGESTION_STATE_FRESH,
          "fresh insertion calibration");
    hunmin_suggestion_record r;
    make_rec(&r, 1, "kept", 0x11, 0, 0);
    snprintf(r.ok, sizeof r.ok, "typo");
    snprintf(r.cause, sizeof r.cause, "insertion");
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "ingest physical insertion");
    /* insertion maps to slot 40 + surface*2 + kind: physical typo = 41. */
    CHECK(suggestion_state_calibration(st, 0, 1, 10, 0, 1000) == 65536 &&
              suggestion_state_calibration(st, 0, 1, 10, 1, 1000) == 65536,
          "physical typo insertion slot 41 shown/kept");
    for (int srf = 0; srf < 2; srf++)
        for (int knd = 0; knd < 2; knd++)
            for (int ci = 0; ci < 11; ci++) {
                if (srf == 0 && knd == 1 && ci == 10) continue;
                int32_t v = suggestion_state_calibration(st, srf, knd, ci, 0, 1000);
                if (v != 0) {
                    CHECK(0, "unexpected calibration slot s=%d k=%d c=%d: %d",
                          srf, knd, ci, v);
                }
            }
    make_rec(&r, 2, "backspace-undone", 0x22, 0, 0);
    snprintf(r.ok, sizeof r.ok, "typo");
    snprintf(r.sf, sizeof r.sf, "onscreen");
    snprintf(r.cause, sizeof r.cause, "insertion");
    r.has_sd = 1; r.sd = 10; /* not validated by state ingest */
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "ingest onscreen insertion");
    /* onscreen typo insertion = 40 + 1*2 + 1 = 43; shown + undo. */
    CHECK(suggestion_state_calibration(st, 1, 1, 10, 0, 1000) == 65536 &&
              suggestion_state_calibration(st, 1, 1, 10, 2, 1000) == 65536,
          "onscreen typo insertion slot 43 shown/undo");
    /* Old indices 0..39 were not written by insertion. */
    CHECK(suggestion_state_calibration(st, 0, 0, 0, 0, 1000) == 0,
          "insertion never writes old slot 0");
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    suggestion_state_encode(st, buf);
    /* slot 41 starts at 264448 + 41*12; slots 40/42/44..63 stay zero. */
    for (int slot = 0; slot < 64; slot++) {
        int any = 0;
        for (int b = 0; b < 12; b++) any |= buf[264448 + slot * 12 + b];
        int expect_any = (slot == 41 || slot == 43);
        if ((any != 0) != expect_any)
            CHECK(0, "snapshot calibration slot %d any=%d", slot, any);
    }
    /* Old snapshot bytes decode and query unchanged: slot 41 decoded. */
    suggestion_state *st2 = suggestion_state_new(dir, key, "m1");
    int sc = 0;
    CHECK(suggestion_state_decode(buf, st2, &sc) == 0 && sc == 1,
          "decode insertion snapshot");
    CHECK(suggestion_state_calibration(st2, 0, 1, 10, 1, 1000) == 65536,
          "decoded insertion slot query");
    suggestion_state_free(st2);
    suggestion_state_free(st);
    free(buf);

    /* MRU enumeration: most recent first, occupied entries only. */
    const char *d2 = new_dir();
    st = suggestion_state_new(d2, key, "m1");
    suggestion_state_load(st, 1000);
    make_rec(&r, 1, "kept", 0x31, 0, 0);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "mru ingest A");
    make_rec(&r, 2, "kept", 0x32, 0, 0);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "mru ingest B");
    CHECK(suggestion_state_mru_count(st) == 2, "mru count 2");
    uint8_t h[16], hA[16], hB[16];
    uint64_t last = 0;
    hash_bytes(hA, 0x31);
    hash_bytes(hB, 0x32);
    CHECK(suggestion_state_mru_at(st, 0, h, &last) == 1 && last == 2 &&
              memcmp(h, hB, 16) == 0, "mru at 0 most recent B");
    CHECK(suggestion_state_mru_at(st, 1, h, &last) == 1 && last == 1 &&
              memcmp(h, hA, 16) == 0, "mru at 1 A");
    CHECK(suggestion_state_mru_at(st, 2, h, &last) == 0, "mru at out of range");
    suggestion_state_free(st);
}


static void test_mru_enumeration_latency_and_snapshot(void) {
    const char *dir = new_dir();
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 91);
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    CHECK(suggestion_state_load(st, 1000) == HUNMIN_SUGGESTION_STATE_FRESH,
          "fresh mru latency state");
    hunmin_suggestion_record r;
    for (int i = 0; i < 512; i++) {
        make_rec(&r, (uint64_t)(i + 1), "kept", 0, 0, 0);
        /* distinct 16-byte hash per word */
        uint8_t h[16];
        memset(h, 0, sizeof h);
        h[0] = (uint8_t)i;
        h[1] = (uint8_t)(i >> 8);
        h[2] = 0xA5;
        hex_fill(r.sh, 0);
        for (int b = 0; b < 16; b++)
            snprintf(r.sh + b * 2, 3, "%02x", h[b]);
        hex_fill(r.th, (uint8_t)(i ^ 0x55));
        CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "mru ingest %d", i);
    }
    CHECK(suggestion_state_mru_count(st) == 512, "mru count 512");
    clock_t t0 = clock();
    uint8_t h[16];
    uint64_t last_seq = 0;
    for (int i = 0; i < 512; i++)
        CHECK(suggestion_state_mru_at(st, (uint32_t)i, h, &last_seq) == 1,
              "mru at %d", i);
    double ms = (double)(clock() - t0) * 1000.0 / (double)CLOCKS_PER_SEC;
    CHECK(ms < 5.0, "mru_at 512-loop took %.2f ms (cached O(1) expected)", ms);
    suggestion_state_mru_entry entries[4];
    CHECK(suggestion_state_mru_snapshot(st, entries, 4) == 4, "mru snapshot cap");
    CHECK(entries[0].last_seq == 512 && entries[3].last_seq == 509,
          "mru snapshot recent-first %llu/%llu",
          (unsigned long long)entries[0].last_seq,
          (unsigned long long)entries[3].last_seq);
    CHECK(suggestion_state_mru_at(st, 512, h, &last_seq) == 0, "mru out of range");
    suggestion_state_free(st);
}


static void test_rollback_preserves_anchor_at_advanced_wall(void) {
    const char *dir = new_dir();
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i + 21);
    suggestion_state *st = suggestion_state_new(dir, key, "m1");
    CHECK(st != NULL, "rollback anchor state new");
    CHECK(suggestion_state_load(st, 1000) == HUNMIN_SUGGESTION_STATE_FRESH,
          "rollback anchor fresh");
    uint8_t hA[16];
    hash_bytes(hA, 0xA1);
    hunmin_suggestion_record r;
    char hex[33];
    hex_fill(hex, 0xA1);
    make_rec(&r, 1, "kept", 0, 0, 0);
    memcpy(r.sh, hex, 33);
    memcpy(r.th, hex, 33);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "anchor kept A");
    CHECK(suggestion_state_commit(st, 1000) == 0, "anchor v1 at 1000");
    /* v2 at 2000 has a different table (and a later anchor). */
    make_rec(&r, 2, "dismissed", 0xA2, 0, 0);
    CHECK(suggestion_state_ingest_round(st, &r, 1) == 0, "anchor dismissed B");
    CHECK(suggestion_state_commit(st, 2000) == 0, "anchor v2 at 2000");
    uint64_t week = 7ull * 24ull * 3600ull * 1000ull;
    CHECK(suggestion_state_manual_rollback(st, 1000 + week) == 0,
          "anchor manual rollback at +7d");
    CHECK(suggestion_state_updated_wall_ms(st) == 1000,
          "rollback restores previous anchor, got %llu",
          (unsigned long long)suggestion_state_updated_wall_ms(st));
    int pr = 0; uint32_t age = 0;
    int32_t at_now = suggestion_state_word_weight(st, hA, 1000 + week, &pr, &age);
    CHECK(pr && at_now >= 32766 && at_now <= 32770,
          "restored weight decays from restored anchor to query wall: %d", at_now);
    CHECK(suggestion_state_word_weight(st, hA, 1000, &pr, &age) == 65536,
          "restored weight at its anchor is undecayed");
    /* A commit at the advanced wall preserves decay continuity. */
    CHECK(suggestion_state_commit(st, 1000 + week) == 0, "anchor commit at +7d");
    CHECK(suggestion_state_updated_wall_ms(st) == 1000 + week,
          "next commit advances anchor");
    int32_t after = suggestion_state_word_weight(st, hA, 1000 + week, &pr, &age);
    CHECK(after == at_now, "commit did not double-decay restored word: %d/%d",
          after, at_now);
    suggestion_state_free(st);
}

int main(void) {
    test_layout_and_no_raw_text();
    test_ingest_labels_and_window();
    test_decay_commit_and_rounding();
    test_rollback_and_auto_rollback();
    test_caps_eviction_and_keys();
    test_invalid_newer_key_model_corrupt();
    test_insertion_calibration_and_mru_enumeration();
    test_mru_enumeration_latency_and_snapshot();
    test_rollback_preserves_anchor_at_advanced_wall();
    cleanup_dirs();
    if (fails) {
        fprintf(stderr, "suggestion-state-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-state-test: ok\n");
    return 0;
}
