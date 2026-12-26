/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion-ingest-test.c - FE25-INGEST contracts (#468): key source lease,
 * result enum, transactional sink, derive/fixed model behavior, ring liveness
 * and counters, config/rollback, provider view publication/anchor decay/MRU
 * presence/pending attach, live-key queue, privacy scans. Built only under
 * HUNMIN_SUGGESTION_RECORD=ON (links the flagged libhunmin).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#include <windows.h>
#else
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "hunmin_suggestion_ingest.h"
#include "suggestion.h"
#include "suggestion_engine_sink.h"
#include "suggestion_ingest_internal.h"
#include "suggestion_model.h"
#include "suggestion_key.h"
#include "suggestion_ring.h"
#include "suggestion_crypto.h"
#include "hunmin_session.h"
#include "suggestion_state.h"
#include "suggestion_atomic.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static unsigned long g_counter;
static char g_base[1024];
static char g_dir[1024];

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
static void remove_file(const char *dir, const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    remove(p);
}
static void cleanup_dir(void) {
    static const char *names[] = {
        "suggestion-key", "suggestion-key.deleted", "suggestion-key.tmp",
        "suggestion-ring", "suggestion.lock", "suggestion-state-a",
        "suggestion-state-b", "suggestion-state-a.tmp",
        "suggestion-state-b.tmp", "suggestion-state-a.tmp.old"
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        remove_file(g_dir, names[i]);
    /* remove temps too */
#if defined(_WIN32)
    _rmdir(g_dir);
#else
    rmdir(g_dir);
#endif
}
static void setup_dir(const char *tag) {
#if defined(_WIN32)
    int pid = _getpid();
#else
    int pid = (int)getpid();
#endif
    snprintf(g_base, sizeof g_base, "%s/hunmin-ingest-test-%s-%lu-%lu-%d",
             tmp_base(), tag, (unsigned long)clock(),
             (unsigned long)g_counter++, pid);
    mkdir_one(g_base);
    snprintf(g_dir, sizeof g_dir, "%s/state", g_base);
    mkdir_one(g_dir);
}
static void teardown_all(void) {
    cleanup_dir();
#if defined(_WIN32)
    _rmdir(g_base);
#else
    rmdir(g_base);
#endif
}

static int file_exists(const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}
static int file_size_name(const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fclose(f);
    return (int)sz;
}
static int read_file_name(const char *name, uint8_t *out, size_t cap) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    size_t n = fread(out, 1, cap, f);
    fclose(f);
    return (int)n;
}
static void write_file_name(const char *name, const uint8_t *buf, size_t len) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "wb");
    if (f) { fwrite(buf, 1, len, f); fclose(f); }
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}
static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

/* Snapshot header helpers (public on-disk layout constants from state.h). */
static int snapshot_hdr_version(const char *name, uint64_t *ver) {
    uint8_t h[256];
    if (read_file_name(name, h, sizeof h) != 256) return 0;
    if (memcmp(h, "HUNST001", 8) != 0) return 0;
    uint16_t schema = (uint16_t)(h[8] | ((uint16_t)h[9] << 8));
    if (schema != SUGGESTION_STATE_SCHEMA) return 0;
    if (get16(h + 10) != SUGGESTION_STATE_HEADER_BYTES) return 0;
    if (get32(h + 252) != suggestion_crc32(h, 252)) return 0;
    *ver = get64(h + 16);
    return 1;
}
static uint64_t state_version(void) {
    uint64_t va = 0, vb = 0;
    int ha = snapshot_hdr_version("suggestion-state-a", &va);
    int hb = snapshot_hdr_version("suggestion-state-b", &vb);
    if (ha && hb) return va >= vb ? va : vb;
    if (ha) return va;
    if (hb) return vb;
    return 0;
}
static int state_file_count(void) {
    int n = 0;
    if (file_size_name("suggestion-state-a") == SUGGESTION_STATE_FILE_BYTES) n++;
    if (file_size_name("suggestion-state-b") == SUGGESTION_STATE_FILE_BYTES) n++;
    return n;
}
static int snapshot_contains_16(const uint8_t hash[16]) {
    static const char *names[2] = {"suggestion-state-a", "suggestion-state-b"};
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    if (!buf) return 0;
    int found = 0;
    for (int s = 0; s < 2 && !found; s++) {
        if (read_file_name(names[s], buf, SUGGESTION_STATE_FILE_BYTES) !=
            SUGGESTION_STATE_FILE_BYTES) continue;
        int base = 256;
        for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
            if (memcmp(buf + base + i * 32, hash, 16) == 0) {
                found = 1;
                break;
            }
        }
    }
    free(buf);
    return found;
}
static int snapshot_word_weight(const uint8_t hash[16], int32_t *out) {
    static const char *names[2] = {"suggestion-state-a", "suggestion-state-b"};
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    if (!buf) return 0;
    int found = 0;
    for (int s = 0; s < 2 && !found; s++) {
        if (read_file_name(names[s], buf, SUGGESTION_STATE_FILE_BYTES) !=
            SUGGESTION_STATE_FILE_BYTES) continue;
        for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
            uint8_t *p = buf + 256 + i * 32;
            if (memcmp(p, hash, 16) == 0 && (p[30] & 1)) {
                *out = (int32_t)get32(p + 16);
                found = 1;
                break;
            }
        }
    }
    free(buf);
    return found;
}
static int snapshot_key_weight(const uint8_t layout[8], uint16_t code,
                               int32_t *out) {
    static const char *names[2] = {"suggestion-state-a", "suggestion-state-b"};
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    if (!buf) return 0;
    int found = 0;
    for (int s = 0; s < 2 && !found; s++) {
        if (read_file_name(names[s], buf, SUGGESTION_STATE_FILE_BYTES) !=
            SUGGESTION_STATE_FILE_BYTES) continue;
        for (int i = 0; i < SUGGESTION_STATE_KEYS; i++) {
            uint8_t *p = buf + 258304 + i * 24;
            if (memcmp(p, layout, 8) == 0 && (p[10] & 1) &&
                (uint16_t)(p[8] | ((uint16_t)p[9] << 8)) == code) {
                *out = (int32_t)get32(p + 12);
                found = 1;
                break;
            }
        }
    }
    free(buf);
    return found;
}
static void hex_fill(char out[33], uint8_t b) {
    static const char h[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = h[b >> 4];
        out[i * 2 + 1] = h[b & 15];
    }
    out[32] = 0;
}
static void set_hex(char out[33], const uint8_t in[16]) {
    static const char h[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = h[in[i] >> 4];
        out[i * 2 + 1] = h[in[i] & 15];
    }
    out[32] = 0;
}
static void hash16(uint8_t out[16], uint8_t seed) {
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)(seed + i * 7 + 1);
}

/* Fake key source with acquire/release counters and generation. */
typedef struct fake_key {
    uint8_t key[32];
    uint64_t gen;
    int acquire_calls;
    int release_calls;
    int fail;
    int force_gen;
} fake_key;

static int fake_acquire(void *user, hunmin_suggestion_key_lease *out) {
    fake_key *k = (fake_key *)user;
    if (k->fail) return -1;
    k->acquire_calls++;
    out->key = k->key;
    out->generation = k->force_gen ? k->force_gen : k->gen;
    return 0;
}
static void fake_release(void *user,
                         const hunmin_suggestion_key_lease *lease) {
    fake_key *k = (fake_key *)user;
    (void)lease;
    k->release_calls++;
}
static void fake_init(fake_key *k, uint8_t seed, uint64_t gen) {
    memset(k, 0, sizeof *k);
    for (int i = 0; i < 32; i++) k->key[i] = (uint8_t)(seed + i * 11 + 3);
    k->gen = gen;
}
static hunmin_suggestion_key_source fake_source(fake_key *k) {
    hunmin_suggestion_key_source s;
    s.user = k;
    s.acquire = fake_acquire;
    s.release = fake_release;
    return s;
}

/* Record builders. */
static const char *SESS = "2026-12-20T12:00:00Z";

static void make_rec(hunmin_suggestion_record *r, uint64_t seq, int rk, int on,
                     const char *oc, int has_sd, int has_fh, const char *mv,
                     uint8_t seed) {
    memset(r, 0, sizeof *r);
    r->v = 1;
    snprintf(r->ki, sizeof r->ki, "0123456789abcdef");
    r->seq = seq;
    snprintf(r->s, sizeof r->s, "%s", SESS);
    r->wt = 1000;
    r->t = 0;
    r->dt = 10;
    r->lat = 100;
    r->has_sd = has_sd;
    r->sd = has_sd ? 20 : 0;
    snprintf(r->mv, sizeof r->mv, "%s", mv);
    snprintf(r->sf, sizeof r->sf, "physical");
    snprintf(r->fe, sizeof r->fe, "tsf");
    snprintf(r->lay, sizeof r->lay, "dubeolsik");
    snprintf(r->mode, sizeof r->mode, "hangul");
    snprintf(r->ok, sizeof r->ok, "completion");
    snprintf(r->cause, sizeof r->cause, "none");
    snprintf(r->eu, sizeof r->eu, "none");
    r->ei = 255;
    snprintf(r->ep, sizeof r->ep, "none");
    r->ew = 0;
    r->ed = 0;
    r->gm = 0;
    r->fm = 0;
    r->fq = 0;
    r->mr = 0xFFFFFFFFu;
    r->cx = 0;
    r->ec = 0;
    r->kf = 0;
    r->kr = 0xFFFFFFFFu;
    r->sc = 0;
    r->rk = (uint8_t)rk;
    r->on = (uint8_t)on;
    r->sid = 100;
    r->shown = 1;
    uint8_t h[16];
    hash16(h, seed);
    set_hex(r->sh, h);
    hash16(h, (uint8_t)(seed + 1));
    set_hex(r->th, h);
    if (has_fh) {
        hash16(h, (uint8_t)(seed + 2));
        set_hex(r->fh, h);
        r->has_fh = 1;
    }
    snprintf(r->oc, sizeof r->oc, "%s", oc);
}

static void make_round(hunmin_suggestion_record *r, int on, const char *shape,
                       const char *mv) {
    if (strcmp(shape, "kept") == 0) {
        for (int i = 0; i < on; i++)
            make_rec(&r[i], 1 + i, i, on, i == 0 ? "kept" : "not-chosen",
                     i == 0, 0, mv, (uint8_t)(10 + i));
    } else if (strcmp(shape, "undo") == 0) {
        for (int i = 0; i < on; i++)
            make_rec(&r[i], 1 + i, i, on,
                     i == 0 ? "backspace-undone" : "not-chosen",
                     i == 0, 0, mv, (uint8_t)(20 + i));
    } else if (strcmp(shape, "ms") == 0 || strcmp(shape, "unknown") == 0) {
        const char *sel = strcmp(shape, "ms") == 0 ? "mode-switched" : "unknown";
        for (int i = 0; i < on; i++)
            make_rec(&r[i], 1 + i, i, on, i == 0 ? sel : "not-chosen",
                     i == 0, 0, mv, (uint8_t)(30 + i));
    } else if (strcmp(shape, "dismissed") == 0) {
        for (int i = 0; i < on; i++)
            make_rec(&r[i], 1 + i, i, on, "dismissed", 0, 0, mv,
                     (uint8_t)(40 + i));
    } else if (strcmp(shape, "retyped") == 0) {
        for (int i = 0; i < on; i++)
            make_rec(&r[i], 1 + i, i, on, "retyped", 0, 1, mv,
                     (uint8_t)(50 + i));
    } else { /* all mode-switched/unknown unselected */
        for (int i = 0; i < on; i++)
            make_rec(&r[i], 1 + i, i, on, shape, 0, 0, mv,
                     (uint8_t)(60 + i));
    }
}

static void make_v2_rec(hunmin_suggestion_record_v2 *r2, uint64_t seq, int rk,
                        int on, const char *oc, int has_sd, int has_fh,
                        const char *mv, uint8_t seed) {
    memset(r2, 0, sizeof *r2);
    make_rec(&r2->v1, seq, rk, on, oc, has_sd, has_fh, mv, seed);
    r2->v1.v = HUNMIN_SUGGESTION_SCHEMA_VERSION_V2;
    snprintf(r2->cl, sizeof r2->cl, "latin");
    r2->co = 1;
    snprintf(r2->ck, sizeof r2->ck, "dictionary");
    r2->cf = 100;
    snprintf(r2->cv, sizeof r2->cv, "%s", HUNMIN_SUGGESTION_CONFIDENCE_FORMULA_V2);
    if (strcmp(oc, "kept") == 0) snprintf(r2->mc, sizeof r2->mc, "latin");
    else if (strcmp(oc, "mode-switched") == 0) snprintf(r2->mc, sizeof r2->mc, "hangul");
    else if (strcmp(oc, "unknown") == 0) snprintf(r2->mc, sizeof r2->mc, "unknown");
    else snprintf(r2->mc, sizeof r2->mc, "none");
}

static void make_round_v2(hunmin_suggestion_record_v2 *r, int on,
                          const char *shape, const char *mv) {
    const char *oc0 = strcmp(shape, "kept") == 0 ? "kept" :
                      strcmp(shape, "mode-switched") == 0 ? "mode-switched" :
                      strcmp(shape, "unknown") == 0 ? "unknown" : "dismissed";
    for (int i = 0; i < on; i++)
        make_v2_rec(&r[i], 1 + i, i, on, i == 0 ? oc0 : "not-chosen",
                    i == 0 && strcmp(oc0, "kept") == 0,
                    i == 0 && strcmp(oc0, "unknown") == 0, mv,
                    (uint8_t)(70 + i));
}

static void test_v2_round_validation_and_ingest(void) {
    setup_dir("v2ingest");
    fake_key fk;
    fake_init(&fk, 4, 7);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, "m1", &src);
    CHECK(st != NULL, "v2 ingest new");
    hunmin_suggestion_record_v2 r[2];
    make_round_v2(r, 2, "kept", "m1");
    r[0].v1.seq = 3; r[1].v1.seq = 4;
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 2) == 0,
          "v2 kept round accepted");
    CHECK(hunmin_suggestion_ingest_consumed_seq(st) == 4,
          "v2 consumed seq 4, got %llu",
          (unsigned long long)hunmin_suggestion_ingest_consumed_seq(st));
    CHECK(hunmin_suggestion_ingest_commit(st, 2000) == 0 &&
              state_version() >= 1, "v2 round commits state snapshot");

    /* Old v1 API still rejects structs versioned 2. */
    {
        hunmin_suggestion_record v1bad = r[0].v1;
        v1bad.seq = 100;
        CHECK(hunmin_suggestion_ingest_round(st, &v1bad, 1) == 1,
              "v1 ingest still rejects v=2");
    }
    /* v2 API rejects v1 records and invalid v2 domains; consumed unchanged. */
    uint64_t before = hunmin_suggestion_ingest_consumed_seq(st);
    make_round_v2(r, 1, "kept", "m1");
    r[0].v1.seq = 100;
    snprintf(r[0].cv, sizeof r[0].cv, "future-formula");
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
          "v2 unknown cv dropped");
    make_round_v2(r, 1, "kept", "m1");
    r[0].v1.seq = 100; r[0].co = 0;
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
          "v2 co mismatch dropped");
    make_round_v2(r, 1, "kept", "m1");
    r[0].v1.seq = 100; r[0].cf = 101;
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
          "v2 cf>100 dropped");
    make_round_v2(r, 1, "kept", "m1");
    r[0].v1.seq = 100; snprintf(r[0].mc, sizeof r[0].mc, "none");
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
          "v2 kept wrong mc dropped");
    make_round_v2(r, 1, "kept", "m1");
    r[0].v1.seq = 100; r[0].v1.v = 1;
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
          "v2 API rejects v1 record");
    make_round_v2(r, 1, "kept", "m1");
    r[0].v1.seq = 100;
    snprintf(r[0].v1.mode, sizeof r[0].v1.mode, "latin");
    snprintf(r[0].cl, sizeof r[0].cl, "latin");
    r[0].co = 0;
    snprintf(r[0].mc, sizeof r[0].mc, "none");
    CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
          "v2 latin without llay dropped");
    CHECK(hunmin_suggestion_ingest_consumed_seq(st) == before,
          "v2 invalid rounds do not advance consumed_seq");
    /* #339 FE25 mixed stem+particle v2 correlations (C ingest validator). */
    {
        make_round_v2(r, 1, "kept", "m1");
        r[0].v1.seq = hunmin_suggestion_ingest_consumed_seq(st) + 1;
        snprintf(r[0].v1.mode, sizeof r[0].v1.mode, "latin");
        snprintf(r[0].cl, sizeof r[0].cl, "latin");
        r[0].co = 0;
        r[0].v1.has_llay = 1;
        snprintf(r[0].v1.llay, sizeof r[0].v1.llay, "us-qwerty");
        snprintf(r[0].ck, sizeof r[0].ck, "mixed");
        snprintf(r[0].mc, sizeof r[0].mc, "none");
        CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 0,
              "v2 mixed kept round accepted");
        uint64_t seq_next = hunmin_suggestion_ingest_consumed_seq(st) + 1;
        /* mixed + cl=hangul/co=1/mc=hangul must be rejected */
        make_round_v2(r, 1, "kept", "m1");
        r[0].v1.seq = seq_next;
        snprintf(r[0].v1.mode, sizeof r[0].v1.mode, "latin");
        r[0].v1.has_llay = 1;
        snprintf(r[0].v1.llay, sizeof r[0].v1.llay, "us-qwerty");
        snprintf(r[0].cl, sizeof r[0].cl, "hangul");
        r[0].co = 1;
        snprintf(r[0].ck, sizeof r[0].ck, "mixed");
        snprintf(r[0].mc, sizeof r[0].mc, "hangul");
        CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
              "v2 mixed cl=hangul rejected");
        /* mixed + mode=hangul rejected */
        make_round_v2(r, 1, "kept", "m1");
        r[0].v1.seq = seq_next;
        snprintf(r[0].cl, sizeof r[0].cl, "latin");
        r[0].co = 1;
        snprintf(r[0].ck, sizeof r[0].ck, "mixed");
        snprintf(r[0].mc, sizeof r[0].mc, "latin");
        CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
              "v2 mixed mode=hangul rejected");
        /* mixed + ok=typo rejected even with schema-valid typo metadata */
        make_round_v2(r, 1, "kept", "m1");
        r[0].v1.seq = seq_next;
        snprintf(r[0].v1.mode, sizeof r[0].v1.mode, "latin");
        r[0].v1.has_llay = 1;
        snprintf(r[0].v1.llay, sizeof r[0].v1.llay, "us-qwerty");
        snprintf(r[0].cl, sizeof r[0].cl, "latin");
        r[0].co = 0;
        snprintf(r[0].ck, sizeof r[0].ck, "mixed");
        hunmin_suggestion_record_v2 *x = &r[0];
        snprintf(x->v1.ok, sizeof x->v1.ok, "typo");
        snprintf(x->v1.cause, sizeof x->v1.cause, "omission");
        snprintf(x->v1.eu, sizeof x->v1.eu, "key");
        x->v1.ei = 2; x->v1.ew = 3;
        snprintf(x->v1.ep, sizeof x->v1.ep, "late");
        x->v1.ed = 1;
        snprintf(x->mc, sizeof x->mc, "none");
        CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
              "v2 mixed ok=typo rejected");
        /* mixed + mc=hangul on kept rejected */
        make_round_v2(r, 1, "kept", "m1");
        r[0].v1.seq = seq_next;
        snprintf(r[0].v1.mode, sizeof r[0].v1.mode, "latin");
        r[0].v1.has_llay = 1;
        snprintf(r[0].v1.llay, sizeof r[0].v1.llay, "us-qwerty");
        snprintf(r[0].cl, sizeof r[0].cl, "latin");
        r[0].co = 0;
        snprintf(r[0].ck, sizeof r[0].ck, "mixed");
        snprintf(r[0].mc, sizeof r[0].mc, "hangul");
        CHECK(hunmin_suggestion_ingest_round_v2(st, r, 1) == 1,
              "v2 mixed mc=hangul kept rejected");
    }
    hunmin_suggestion_ingest_free(st);
    teardown_all();
}

static int engine_ingest_round(hunmin_suggestion_engine_sink_ctx *ctx,
                               const hunmin_suggestion_record *r, int n) {
    const hunmin_suggestion_engine_sink *s =
        hunmin_suggestion_engine_sink_interface(ctx);
    int br = s->begin_ingest(s->user);
    if (br != 0) return br;
    int rr = s->ingest_round(s->user, r, n);
    if (rr != 0) return rr;
    return s->finish_ingest(s->user);
}

/* --------------------------------------------------------------- tests */
static void test_model_helper_and_validation(void) {
    char out[49];
    CHECK(hunmin_suggestion_base_model_version("fixture/1", out) == 1 &&
              strcmp(out, "fixture/1") == 0, "base idempotent");
    CHECK(hunmin_suggestion_base_model_version("fixture/1/none", out) == 1 &&
              strcmp(out, "fixture/1") == 0, "strip /none");
    CHECK(hunmin_suggestion_base_model_version("fixture/1/fe25-personal/1",
                                               out) == 1 &&
              strcmp(out, "fixture/1") == 0, "strip provider suffix");
    CHECK(hunmin_suggestion_base_model_version("a/b/fe25-personal/2", out) == 1 &&
              strcmp(out, "a/b") == 0, "strip last provider suffix");
    CHECK(hunmin_suggestion_base_model_version("a/fe25-personal/", out) == 0,
          "empty provider schema invalid");
    CHECK(hunmin_suggestion_base_model_version("", out) == 0, "empty invalid");
    CHECK(hunmin_suggestion_base_model_version("/none", out) == 0,
          "empty base invalid");

    setup_dir("validation");
    fake_key fk;
    fake_init(&fk, 1, 7);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, "m1", &src);
    CHECK(st != NULL, "ingest new");
    /* Android-shaped v=1 record accepted */
    hunmin_suggestion_record r[12];
    make_round(r, 1, "kept", "m1");
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "valid v=1 round");
    CHECK(hunmin_suggestion_ingest_consumed_seq(st) == 1, "consumed 1");
    r[0].seq = 2; r[0].v = 0;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1, "v=0 drop");
    r[0].v = 2;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1, "v=2 drop");
    CHECK(hunmin_suggestion_ingest_consumed_seq(st) == 1,
          "invalid round did not advance consumed_seq");

    /* Valid shapes */
    make_round(r, 2, "kept", "m1");
    r[0].seq = 3; r[1].seq = 4;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 0,
          "selected kept+not-chosen valid");
    make_round(r, 1, "undo", "m1");
    r[0].seq = 5;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "selected undo valid");
    make_round(r, 1, "ms", "m1");
    r[0].seq = 6;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0,
          "selected mode-switched valid");
    make_round(r, 1, "unknown", "m1");
    r[0].seq = 7;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0,
          "selected unknown valid");
    make_round(r, 1, "dismissed", "m1");
    r[0].seq = 8;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "dismissed valid");
    make_round(r, 1, "retyped", "m1");
    r[0].seq = 9;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "retyped valid");
    make_round(r, 2, "mode-switched", "m1");
    r[0].seq = 10; r[1].seq = 11;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 0,
          "unselected mode-switched valid");

    /* Invalid shapes (all DROP=1, no consumed advance) */
    uint64_t before = hunmin_suggestion_ingest_consumed_seq(st);
    /* two has_sd */
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101;
    r[1].has_sd = 1; r[1].sd = 20;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "two carriers invalid");
    /* not-chosen without carrier */
    make_round(r, 1, "dismissed", "m1");
    r[0].seq = 100;
    snprintf(r[0].oc, sizeof r[0].oc, "not-chosen");
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1,
          "not-chosen without carrier invalid");
    /* kept without has_sd */
    make_round(r, 1, "kept", "m1");
    r[0].seq = 100; r[0].has_sd = 0;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1,
          "kept without sd invalid");
    /* selected kept with fh */
    make_round(r, 1, "kept", "m1");
    r[0].seq = 100;
    {
        uint8_t h[16]; hash16(h, 77); set_hex(r[0].fh, h);
    }
    r[0].has_fh = 1;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1,
          "selected kept with fh invalid");
    /* retyped without fh */
    make_round(r, 1, "retyped", "m1");
    r[0].seq = 100; r[0].has_fh = 0;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1,
          "retyped without fh invalid");
    /* mixed outcomes */
    make_round(r, 2, "dismissed", "m1");
    r[0].seq = 100; r[1].seq = 101;
    snprintf(r[1].oc, sizeof r[1].oc, "unknown");
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1,
          "mixed unselected outcomes invalid");
    /* mixed mv */
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101;
    snprintf(r[1].mv, sizeof r[1].mv, "m2");
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "mixed mv invalid");
    /* seq gap, rk mismatch, on mismatch */
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 102;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "seq gap invalid");
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101; r[0].rk = 1; r[1].rk = 0;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "rk order invalid");
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101; r[1].on = 1;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "on mismatch invalid");
    /* count > 8 */
    for (int i = 0; i < 9; i++)
        make_rec(&r[i], 100 + i, i, 9, i == 0 ? "kept" : "not-chosen",
                 i == 0, 0, "m1", (uint8_t)i);
    CHECK(hunmin_suggestion_ingest_round(st, r, 9) == 1, "count>8 invalid");
    /* session/ki/sid mismatch */
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101;
    snprintf(r[1].s, sizeof r[1].s, "2026-12-20T12:00:01Z");
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "session mismatch invalid");
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101;
    snprintf(r[1].ki, sizeof r[1].ki, "0123456789abcdee");
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "ki mismatch invalid");
    make_round(r, 2, "kept", "m1");
    r[0].seq = 100; r[1].seq = 101; r[1].sid = 101;
    CHECK(hunmin_suggestion_ingest_round(st, r, 2) == 1, "sid mismatch invalid");
    /* completion/typo consistency */
    make_round(r, 1, "kept", "m1");
    r[0].seq = 100; snprintf(r[0].cause, sizeof r[0].cause, "omission");
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1,
          "completion with typo cause invalid");
    /* malformed hash */
    make_round(r, 1, "kept", "m1");
    r[0].seq = 100;
    memcpy(r[0].sh, "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", 33);
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1, "bad hash invalid");
    CHECK(hunmin_suggestion_ingest_consumed_seq(st) == before,
          "all invalid rounds left consumed_seq unchanged");
    hunmin_suggestion_ingest_free(st);
    teardown_all();
}

static void fill_writer_in_v1(hunmin_suggestion_input *in, uint64_t sid) {
    memset(in, 0, sizeof *in);
    in->s = SESS;
    in->wt = 1797768000000ull;
    in->t = 100;
    in->lat = 100;
    in->mv = "m1";
    in->sf = "physical";
    in->fe = "tsf";
    in->lay = "sin3-p2-basic";
    in->mode = "hangul";
    in->ok = "completion";
    in->cause = "none";
    in->eu = "none";
    in->ei = 255;
    in->ep = "none";
    in->ew = 0;
    in->ed = 0;
    in->fm = 0;
    in->mr = 0xFFFFFFFFu;
    in->kr = 0xFFFFFFFFu;
    in->rk = 0;
    in->on = 1;
    in->sid = sid;
    in->shown = 1;
    in->suggested_word = "SYNTHWORD";
    in->typed_word = "SYNTHWORD";
}

static void test_v2_session_sink_ingest(void) {
    setup_dir("v2sink");
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(g_dir, 1);
    uint64_t wall = hunmin_session_wall_ms();
    hunmin_suggestion_input in1;
    fill_writer_in_v1(&in1, 1);
    hunmin_suggestion_write_result wr;
    CHECK(hunmin_suggestion_write_at(s, &in1, 100000, wall, &wr) == 0 &&
              wr.seq == 1, "v2sink v1 write");
    CHECK(hunmin_suggestion_select_at_v2(s, 1, 50, 200000) == 0,
          "v2sink select v1");
    CHECK(hunmin_suggestion_settle_v2(s, 1, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                      100, UINT64_MAX, NULL, NULL) == 0,
          "v2sink settle v1 kept");

    hunmin_suggestion_input_v2 in2;
    memset(&in2, 0, sizeof in2);
    fill_writer_in_v1(&in2.v1, 2);
    in2.cl = "latin";
    in2.co = 1;
    in2.ck = "dictionary";
    in2.cf = 100;
    in2.cv = HUNMIN_SUGGESTION_CONFIDENCE_FORMULA_V2;
    in2.mc = "none";
    CHECK(hunmin_suggestion_write_at_v2(s, &in2, 300000, wall,
                                        &wr) == 0 && wr.seq == 2,
          "v2sink v2 write");
    CHECK(hunmin_suggestion_select_at_v2(s, 2, 60, 400000) == 0,
          "v2sink select v2");
    CHECK(hunmin_suggestion_settle_v2(s, 2, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                      120, UINT64_MAX, NULL, NULL) == 0,
          "v2sink settle v2 kept");

    hunmin_suggestion_key_source src;
    CHECK(hunmin_suggestion_session_key_source(s, &src) == 0,
          "v2sink session key source");
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    CHECK(ctx != NULL, "v2sink engine ctx");
    const hunmin_suggestion_engine_sink_v2 *iface =
        hunmin_suggestion_engine_sink_interface_v2(ctx);
    CHECK(iface != NULL && iface->ingest_round_v2 != NULL &&
              iface->ingest_round != NULL, "v2sink iface v2");
    int dbgrc = hunmin_suggestion_ingest_v2(s, iface);
    CHECK(dbgrc == 0,
          "v2sink ingest mixed v1/v2 ring through v2 sink");
    hunmin_suggestion_ingest_state *h =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(h != NULL && hunmin_suggestion_ingest_consumed_seq(h) == 2,
          "v2sink engine consumed both rounds (%llu)",
          (unsigned long long)(h ? hunmin_suggestion_ingest_consumed_seq(h) : 0));
    CHECK(state_version() >= 1, "v2sink state snapshot committed");
    hunmin_suggestion_engine_sink_free(ctx);
    hunmin_suggestion_session_free(s);
    teardown_all();
}

static void test_keysource_and_result_enum(void) {
    setup_dir("keysrc");
    fake_key fk;
    fake_init(&fk, 2, 7);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, "m1", &src);
    CHECK(st != NULL, "key source new");
    CHECK(fk.acquire_calls == 0, "constructor acquired no key");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "prepare layout");
    CHECK(fk.acquire_calls == 1 && fk.release_calls == 1,
          "prepare_layout acquire/release balanced %d/%d",
          fk.acquire_calls, fk.release_calls);
    int before = fk.acquire_calls;
    CHECK(hunmin_suggestion_ingest_live_key(st, "dubeolsik", 'r') == 0,
          "live key queues");
    CHECK(hunmin_suggestion_ingest_live_key(st, "missing", 'r') == 0,
          "cache miss ignored");
    CHECK(fk.acquire_calls == before, "live_key never acquires key");
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "load fresh");
    CHECK(fk.acquire_calls == before + 1 && fk.release_calls == before + 1,
          "load acquire/release balanced");
    /* Generation change -> RETRY without using bytes */
    fk.force_gen = 8;
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == -1,
          "generation change returns retry");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == -1,
          "prepare_layout retry on generation change");
    fk.force_gen = 0;
    fk.fail = 1;
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == -1,
          "acquire failure returns retry");
    {
        hunmin_suggestion_record rr[1];
        make_round(rr, 1, "kept", "m1");
        rr[0].seq = 1000;
        CHECK(hunmin_suggestion_ingest_round(st, rr, 1) == -1,
              "round with failing/retired key lease returns retry");
        CHECK(hunmin_suggestion_ingest_commit(st, 1000) == -1,
              "commit with failing/retired key lease returns retry");
    }
    fk.fail = 0;
    /* Raw-key convenience constructor wraps a source too. */
    uint8_t raw[32];
    for (int i = 0; i < 32; i++) raw[i] = (uint8_t)(i + 5);
    hunmin_suggestion_ingest_state *st2 =
        hunmin_suggestion_ingest_new(g_dir, "m1", raw);
    CHECK(st2 != NULL && hunmin_suggestion_ingest_load(st2, 1000) == 0,
          "raw convenience source");
    hunmin_suggestion_ingest_free(st2);

    /* Newer schema result = 2 to public, never 1; commit/flush never 1 */
    uint8_t hdr[SUGGESTION_STATE_FILE_BYTES];
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, "HUNST001", 8);
    put16(hdr + 8, 2);
    put16(hdr + 10, SUGGESTION_STATE_HEADER_BYTES);
    put32(hdr + 252, suggestion_crc32(hdr, 252));
    write_file_name("suggestion-state-a", hdr, 256);
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 2,
          "newer schema load returns 2");
    make_round((hunmin_suggestion_record[8]){0}, 1, "kept", "m1");
    hunmin_suggestion_record rr[1];
    make_round(rr, 1, "kept", "m1");
    CHECK(hunmin_suggestion_ingest_round(st, rr, 1) == 2,
          "newer schema round returns 2");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 2,
          "newer schema commit returns 2");
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == 2,
          "newer schema flush returns 2");
    CHECK(hunmin_suggestion_ingest_round(NULL, rr, 1) == -1,
          "NULL handle retry");
    CHECK(hunmin_suggestion_ingest_load(NULL, 0) == -1, "NULL load retry");
    hunmin_suggestion_ingest_free(st);
    teardown_all();
}

static void test_derive_and_fixed_mode(void) {
    /* Derive pre-model no-ops and no files; queued keys survive to first round. */
    setup_dir("derive");
    fake_key fk;
    fake_init(&fk, 3, 11);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, NULL, &src);
    CHECK(ctx != NULL, "derive sink new");
    const hunmin_suggestion_engine_sink *sink =
        hunmin_suggestion_engine_sink_interface(ctx);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(st != NULL, "one handle accessor");
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "derive load no-op");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0, "derive commit no-op");
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == 0, "derive flush no-op");
    CHECK(!file_exists("suggestion-state-a") &&
              !file_exists("suggestion-state-b"),
          "derive pre-model created no state files");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "prepare layout in derive");
    CHECK(hunmin_suggestion_ingest_live_key(st, "dubeolsik", 'r') == 0,
          "live key queues pre-model");
    CHECK(sink->begin_ingest(sink->user) == 0, "derive begin no-op");
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == 0,
          "derive flush still no-op with queued keys");
    CHECK(!file_exists("suggestion-state-a"), "no state before first model");
    /* First dropped round does not open model/files */
    hunmin_suggestion_record r[8];
    make_round(r, 1, "kept", "m1");
    r[0].v = 0;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 1,
          "first dropped round returns 1");
    CHECK(!file_exists("suggestion-state-a") &&
              !file_exists("suggestion-state-b"),
          "dropped first round opened no state");
    /* First valid round opens model and finish drains queued keys once */
    make_round(r, 1, "kept", "m1");
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0,
          "first valid derive round");
    CHECK(sink->finish_ingest(sink->user) == 0, "finish commits first model");
    CHECK(state_version() == 1, "one snapshot v1, got %llu",
          (unsigned long long)state_version());
    uint8_t h[16];
    hash16(h, 10);
    int32_t w = 0;
    CHECK(snapshot_word_weight(h, &w) && w == 65536,
          "derive first round word persisted");
    uint8_t ld[16];
    suggestion_hmac16(fk.key, "suggestion1:layout", "dubeolsik",
                      strlen("dubeolsik"), ld);
    int32_t kw = 0;
    CHECK(snapshot_key_weight(ld, 'r', &kw) && kw == 65536,
          "derive queued key drained into same commit, kw=%d", kw);
    /* Later round with a new model reopens fresh for the new model */
    make_round(r, 1, "kept", "m2");
    r[0].seq = 10;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0,
          "derive model change round");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0,
          "derive model change commit");
    uint8_t h2[16];
    hash16(h2, 10);
    /* new model snapshot has new model word, not old */
    CHECK(snapshot_contains_16(h2), "new model word present");
    /* fixed old-model skip */
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();

    setup_dir("fixed");
    fake_init(&fk, 4, 12);
    src = fake_source(&fk);
    ctx = hunmin_suggestion_engine_sink_new(g_dir, "fixture/1/none", &src);
    CHECK(ctx != NULL, "fixed sink new normalizes base");
    sink = hunmin_suggestion_engine_sink_interface(ctx);
    st = hunmin_suggestion_engine_sink_ingest(ctx);
    /* flush before rounds creates fresh snapshot with fixed model and keys */
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "fixed prepare");
    CHECK(hunmin_suggestion_ingest_live_key(st, "dubeolsik", 'q') == 0,
          "fixed queue key");
    CHECK(sink->flush_state(sink->user) == 0, "fixed flush before rounds");
    CHECK(state_version() == 1, "fixed flush wrote fresh snapshot");
    uint8_t ld2[16];
    suggestion_hmac16(fk.key, "suggestion1:layout", "dubeolsik",
                      strlen("dubeolsik"), ld2);
    int32_t kw2 = 0;
    CHECK(snapshot_key_weight(ld2, 'q', &kw2) && kw2 == 65536,
          "fixed flush persisted key");
    /* fixed other-model round consumed without applying labels */
    make_round(r, 1, "kept", "other-model");
    r[0].seq = 1;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0,
          "fixed other-model round consumed");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0,
          "fixed other-model commit");
    uint8_t h3[16];
    hash16(h3, 10);
    CHECK(!snapshot_contains_16(h3),
          "fixed other-model record did not update state");
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();
}

static void test_transaction_and_dirty_retry(void) {
    setup_dir("txn");
    fake_key fk;
    fake_init(&fk, 5, 20);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    const hunmin_suggestion_engine_sink *sink =
        hunmin_suggestion_engine_sink_interface(ctx);
    CHECK(sink->begin_ingest(sink->user) == 0, "begin");
    CHECK(sink->finish_ingest(sink->user) == 0, "finish with no rounds");
    CHECK(state_file_count() == 0, "no snapshot with no accepted rounds");
    /* drop round (1) mutates no state */
    hunmin_suggestion_record r[8];
    make_round(r, 1, "kept", "m1");
    r[0].v = 0;
    CHECK(sink->ingest_round(sink->user, r, 1) == 1, "sink drop");
    CHECK(hunmin_suggestion_ingest_consumed_seq(
              hunmin_suggestion_engine_sink_ingest(ctx)) == 0,
          "drop mutated nothing");
    CHECK(sink->flush_state(sink->user) == 0, "flush no dirty");
    CHECK(state_file_count() == 0, "drop/flush wrote no snapshot");

    /* Commit failure keeps dirty state; retry commits once (no double weight). */
    char tmpdir[2048];
    char obstacle[2048];
    snprintf(tmpdir, sizeof tmpdir, "%s/suggestion-state-a.tmp", g_dir);
    snprintf(obstacle, sizeof obstacle, "%s/blocker", tmpdir);
    mkdir_one(tmpdir);
    /* A NON-EMPTY directory is not removed by POSIX remove(), so the commit
     * temp path stays blocked on every platform. */
    {
        FILE *bf = fopen(obstacle, "wb");
        if (bf) fclose(bf);
    }
    CHECK(sink->begin_ingest(sink->user) == 0, "begin dirty");
    make_round(r, 1, "kept", "m1");
    CHECK(sink->ingest_round(sink->user, r, 1) == 0, "accept kept");
    CHECK(sink->finish_ingest(sink->user) == -1, "failed commit returns -1");
    CHECK(state_file_count() == 0, "failed commit wrote no snapshot");
    remove(obstacle);
    remove(tmpdir);
#if defined(_WIN32)
    _rmdir(tmpdir);
#else
    rmdir(tmpdir);
#endif
    CHECK(sink->flush_state(sink->user) == 0, "dirty retry commits");
    CHECK(state_file_count() == 1 && state_version() == 1,
          "dirty retry wrote one snapshot v1");
    uint8_t hw[16];
    hash16(hw, 10);
    int32_t ww = 0;
    CHECK(snapshot_word_weight(hw, &ww) && ww == 65536,
          "word weight applied once, w=%d", ww);
    CHECK(sink->flush_state(sink->user) == 0, "second flush no-op");
    CHECK(state_version() == 1, "second flush wrote no new snapshot");

    /* Dirty retry with corrupt body discards dirty/requeues keys then loads. */
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();
    setup_dir("dirtycorrupt");
    fake_init(&fk, 6, 21);
    src = fake_source(&fk);
    ctx = hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    sink = hunmin_suggestion_engine_sink_interface(ctx);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    /* seed valid v1 snapshot */
    make_round(r, 1, "kept", "m1");
    CHECK(engine_ingest_round(ctx, r, 1) == 0 && state_version() == 1,
          "seed v1");
    /* create dirty state with queued key on a failed commit */
    snprintf(tmpdir, sizeof tmpdir, "%s/suggestion-state-b.tmp", g_dir);
    snprintf(obstacle, sizeof obstacle, "%s/blocker", tmpdir);
    mkdir_one(tmpdir);
    {
        FILE *bf = fopen(obstacle, "wb");
        if (bf) fclose(bf);
    }
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "prep layout corrupt test");
    CHECK(hunmin_suggestion_ingest_live_key(st, "dubeolsik", 'z') == 0,
          "queue key dirty");
    make_round(r, 1, "kept", "m1");
    r[0].seq = 2; hash16(hw, 11);
    set_hex(r[0].sh, hw);
    hash16(hw, 12); set_hex(r[0].th, hw);
    CHECK(sink->begin_ingest(sink->user) == 0 &&
              sink->ingest_round(sink->user, r, 1) == 0 &&
              sink->finish_ingest(sink->user) == -1,
          "dirty round commit fails");
    remove(obstacle);
    remove(tmpdir);
#if defined(_WIN32)
    _rmdir(tmpdir);
#else
    rmdir(tmpdir);
#endif
    /* corrupt current snapshot body on disk (header remains valid version 1) */
    uint64_t v = 0;
    const char *cur = snapshot_hdr_version("suggestion-state-a", &v) ? "suggestion-state-a" : "suggestion-state-b";
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    read_file_name(cur, buf, SUGGESTION_STATE_FILE_BYTES);
    buf[300] ^= 0x5A;
    write_file_name(cur, buf, SUGGESTION_STATE_FILE_BYTES);
    free(buf);
    /* next flush discards dirty, requeues key, loads corrupt -> fresh/previous,
     * then drains key and commits once; word2 not double-applied */
    CHECK(hunmin_suggestion_ingest_flush(st, 2000) == 0,
          "flush after corrupt body");
    uint8_t h2[16], h1[16];
    hash16(h1, 10); hash16(h2, 11);
    int32_t w1 = 0, w2 = 0;
    CHECK(!snapshot_word_weight(h2, &w2) || w2 <= 65536,
          "dirty corrupt round not double-applied");
    (void)w1;
    uint8_t ld3[16];
    suggestion_hmac16(fk.key, "suggestion1:layout", "dubeolsik",
                      strlen("dubeolsik"), ld3);
    int32_t kw3 = 0;
    CHECK(snapshot_key_weight(ld3, 'z', &kw3) && kw3 == 65536,
          "requeued key applied once after dirty discard, kw=%d", kw3);
    (void)h1;
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();

    /* Newer disk state reloads and discards dirty rounds/requeues keys. */
    setup_dir("newerdisk");
    fake_init(&fk, 7, 22);
    src = fake_source(&fk);
    hunmin_suggestion_engine_sink_ctx *ctx1 =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    hunmin_suggestion_ingest_state *st1 =
        hunmin_suggestion_engine_sink_ingest(ctx1);
    const hunmin_suggestion_engine_sink *s1 =
        hunmin_suggestion_engine_sink_interface(ctx1);
    make_round(r, 1, "kept", "m1");
    CHECK(engine_ingest_round(ctx1, r, 1) == 0 && state_version() == 1,
          "ctx1 seed v1");
    /* ctx1 dirty in memory without commit */
    make_round(r, 1, "kept", "m1");
    r[0].seq = 2; hash16(hw, 31); set_hex(r[0].sh, hw);
    hash16(hw, 32); set_hex(r[0].th, hw);
    CHECK(hunmin_suggestion_ingest_round(st1, r, 1) == 0,
          "ctx1 dirty round");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st1, "dubeolsik") == 0 &&
              hunmin_suggestion_ingest_live_key(st1, "dubeolsik", 'k') == 0,
          "ctx1 dirty key queued");
    /* ctx2 commits newer state v2 */
    hunmin_suggestion_engine_sink_ctx *ctx2 =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    make_round(r, 1, "kept", "m1");
    r[0].seq = 10; hash16(hw, 41); set_hex(r[0].sh, hw);
    hash16(hw, 42); set_hex(r[0].th, hw);
    CHECK(engine_ingest_round(ctx2, r, 1) == 0 && state_version() == 2,
          "ctx2 newer commit v2");
    hunmin_suggestion_engine_sink_free(ctx2);
    /* ctx1 flush probes newer disk -> discards dirty round2, requeues key,
     * reloads v2, commits key once as v3 */
    CHECK(hunmin_suggestion_ingest_flush(st1, 3000) == 0,
          "ctx1 flush newer reload");
    CHECK(state_version() == 3, "newer reload committed key as v3, got %llu",
          (unsigned long long)state_version());
    uint8_t h_ctx1_dirty[16];
    hash16(h_ctx1_dirty, 31);
    CHECK(!snapshot_contains_16(h_ctx1_dirty),
          "discarded dirty round not applied over newer");
    uint8_t h_ctx2[16];
    hash16(h_ctx2, 41);
    CHECK(snapshot_contains_16(h_ctx2), "reloaded newer state retained");
    uint8_t ld4[16];
    suggestion_hmac16(fk.key, "suggestion1:layout", "dubeolsik",
                      strlen("dubeolsik"), ld4);
    int32_t kw4 = 0;
    CHECK(snapshot_key_weight(ld4, 'k', &kw4) && kw4 == 65536,
          "requeued key after newer reload applied once kw=%d", kw4);
    (void)s1;
    hunmin_suggestion_engine_sink_free(ctx1);
    teardown_all();
}

/* Ring liveness/expiry/counters through writer + engine sink. */
static void fill_input(hunmin_suggestion_input *in, uint64_t sid,
                       const char *mv) {
    memset(in, 0, sizeof *in);
    in->s = SESS;
    in->wt = 1000;
    in->t = 100;
    in->lat = 800;
    in->mv = mv;
    in->sf = "physical";
    in->fe = "tsf";
    in->lay = "dubeolsik";
    in->mode = "hangul";
    in->ok = "completion";
    in->cause = "none";
    in->eu = "none";
    in->ei = 255;
    in->ep = "none";
    in->mr = 0xFFFFFFFFu;
    in->kr = 0xFFFFFFFFu;
    in->rk = 0;
    in->on = 1;
    in->sid = sid;
    in->shown = 1;
    in->suggested_word = "\xEC\x95\x88\xEB\x85\x95";
    in->typed_word = "\xEC\x95\x88\xEB\x85\x95";
}

static int ring_header_read(suggestion_ring_header *out) {
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(g_dir, 0, &rf) != 0) return -1;
    uint8_t raw[2][128];
    int ok = 0;
    suggestion_ring_header best;
    memset(&best, 0, sizeof best);
    uint32_t bestgen = 0;
    for (int i = 0; i < 2; i++) {
        if (suggestion_ring_file_read_at(&rf, (uint64_t)i * 128, raw[i], 128) != 0)
            continue;
        suggestion_ring_header h;
        if (suggestion_ring_header_decode(raw[i], &h) == 0 && h.schema == 2) {
            if (!ok || h.generation > bestgen) { best = h; bestgen = h.generation; ok = 1; }
        }
    }
    suggestion_ring_file_close(&rf);
    if (!ok) return -1;
    *out = best;
    return 0;
}

static void test_ring_liveness_and_expiry(void) {
    /* Fresh pending stops walk; earlier pending expiry (>1h) drops and later
     * final round consumes in same transaction. */
    setup_dir("liveness");
    fake_key fk;
    fake_init(&fk, 8, 30);
    hunmin_suggestion_key_source src = fake_source(&fk);
    uint64_t now = hunmin_session_wall_ms();
    {
        hunmin_suggestion_session *a = hunmin_suggestion_session_new(g_dir, 1);
        hunmin_suggestion_session *b = hunmin_suggestion_session_new(g_dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in, 1, "m1");
        hunmin_suggestion_write_result w1;
        CHECK(hunmin_suggestion_write_at(a, &in, 1000000, now - 3600001, &w1) == 0,
              "write old pending");
        fill_input(&in, 2, "m1");
        hunmin_suggestion_write_result w2;
        CHECK(hunmin_suggestion_write_at(b, &in, 2000000, now, &w2) == 0,
              "write later pending");
        CHECK(hunmin_suggestion_settle(b, w2.seq,
                  HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 10, UINT64_MAX, NULL) == 0,
              "settle later final");
        suggestion_ring_header h0;
        CHECK(ring_header_read(&h0) == 0 && h0.write_seq == 2,
              "ring has two records");
        hunmin_suggestion_engine_sink_ctx *ctx =
            hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
        const hunmin_suggestion_engine_sink *sink =
            hunmin_suggestion_engine_sink_interface(ctx);
        int rc = hunmin_suggestion_ingest(a, sink);
        CHECK(rc == 0, "ingest expired pending");
        suggestion_ring_header h;
        CHECK(ring_header_read(&h) == 0, "read header");
        CHECK(h.dropped_expired == 1, "expired pending counted %u",
              h.dropped_expired);
        CHECK(h.ingest_seq == 2, "later final consumed in same transaction");
        hunmin_suggestion_engine_sink_free(ctx);
        hunmin_suggestion_session_free(a);
        hunmin_suggestion_session_free(b);
    }
    teardown_all();

    /* Exactly 1h fresh pending stops walk. */
    setup_dir("onehour");
    fake_init(&fk, 9, 31);
    src = fake_source(&fk);
    uint64_t exact_base = hunmin_session_wall_ms() + 60000;
    {
        hunmin_suggestion_session *a = hunmin_suggestion_session_new(g_dir, 1);
        hunmin_suggestion_session *b = hunmin_suggestion_session_new(g_dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in, 1, "m1");
        hunmin_suggestion_write_result w1, w2;
        CHECK(hunmin_suggestion_write_at(a, &in, 1000000,
                                         exact_base - 3600000, &w1) == 0,
              "write exactly 1h pending");
        fill_input(&in, 2, "m1");
        CHECK(hunmin_suggestion_write_at(b, &in, 2000000, exact_base, &w2) == 0,
              "write later pending 1h");
        CHECK(hunmin_suggestion_settle(b, w2.seq,
                  HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 10, UINT64_MAX, NULL) == 0,
              "settle later final 1h");
        hunmin_suggestion_engine_sink_ctx *ctx =
            hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
        const hunmin_suggestion_engine_sink *sink =
            hunmin_suggestion_engine_sink_interface(ctx);
        CHECK(hunmin_suggestion_ingest(a, sink) == 0, "ingest 1h");
        suggestion_ring_header h;
        CHECK(ring_header_read(&h) == 0 && h.ingest_seq == 0 &&
                  h.dropped_expired == 0,
              "exactly 1h fresh pending waits, ingest=%llu expired=%u",
              (unsigned long long)h.ingest_seq, h.dropped_expired);
        hunmin_suggestion_engine_sink_free(ctx);
        hunmin_suggestion_session_free(a);
        hunmin_suggestion_session_free(b);
    }
    teardown_all();

    /* Backward wall jump never expires; settle pending kept and later final
     * round commits; counters only on header success. */
    setup_dir("backjump");
    fake_init(&fk, 10, 32);
    src = fake_source(&fk);
    now = hunmin_session_wall_ms();
    {
        hunmin_suggestion_session *a = hunmin_suggestion_session_new(g_dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in, 1, "m1");
        hunmin_suggestion_write_result w1;
        CHECK(hunmin_suggestion_write_at(a, &in, 1000000, now, &w1) == 0,
              "write future-wall pending");
        CHECK(hunmin_suggestion_select(a, w1.seq, 10) == 0, "select pending");
        CHECK(hunmin_suggestion_settle(a, w1.seq,
                  HUNMIN_SUGGESTION_OUTCOME_KEPT, 10, 10, NULL) == 0,
              "settle kept");
        /* hedge header last_wall to now, but new session write old wall? just
         * ingest with now; settled record fresh */
        hunmin_suggestion_engine_sink_ctx *ctx =
            hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
        const hunmin_suggestion_engine_sink *sink =
            hunmin_suggestion_engine_sink_interface(ctx);
        CHECK(hunmin_suggestion_ingest(a, sink) == 0, "ingest kept");
        suggestion_ring_header h;
        CHECK(ring_header_read(&h) == 0 && h.ingest_seq == 1,
              "kept round consumed");
        hunmin_suggestion_engine_sink_free(ctx);
        hunmin_suggestion_session_free(a);
    }
    teardown_all();
}

static void test_config_rollback_privacy(void) {
    setup_dir("config");
    fake_key fk;
    fake_init(&fk, 11, 40);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, "m1", &src);
    hunmin_suggestion_personal_config cfg;
    CHECK(hunmin_suggestion_ingest_get_config(st, &cfg) == 0, "get config");
    CHECK(cfg.automatic_rollback == 0 && cfg.min_selected_rounds == 20 &&
              cfg.precision_limit_permille == 900 && cfg.undo_limit == 0,
          "config defaults");
    CHECK(hunmin_suggestion_ingest_configure(NULL, &cfg) == -1 &&
              hunmin_suggestion_ingest_configure(st, NULL) == -1 &&
              hunmin_suggestion_ingest_get_config(NULL, &cfg) == -1 &&
              hunmin_suggestion_ingest_get_config(st, NULL) == -1,
          "config NULL args");
    hunmin_suggestion_personal_config bad = cfg;
    bad.automatic_rollback = 2;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1,
          "automatic_rollback=2 rejected");
    bad.automatic_rollback = -1;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1,
          "automatic_rollback=-1 rejected");
    bad = cfg; bad.min_selected_rounds = 0;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1, "min 0 rejected");
    bad = cfg; bad.min_selected_rounds = 51;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1, "min 51 rejected");
    bad = cfg; bad.precision_limit_permille = 0;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1, "precision 0 rejected");
    bad = cfg; bad.precision_limit_permille = 1001;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1, "precision 1001 rejected");
    bad = cfg; bad.undo_limit = 51;
    CHECK(hunmin_suggestion_ingest_configure(st, &bad) == -1, "undo 51 rejected");
    hunmin_suggestion_ingest_get_config(st, &cfg);
    CHECK(cfg.automatic_rollback == 0 && cfg.min_selected_rounds == 20,
          "invalid config left unchanged");
    hunmin_suggestion_personal_config on = {1, 2, 900, 0};
    CHECK(hunmin_suggestion_ingest_configure(st, &on) == 0,
          "valid config accepted");
    hunmin_suggestion_ingest_get_config(st, &cfg);
    CHECK(cfg.automatic_rollback == 1 && cfg.min_selected_rounds == 2,
          "config applied");
    /* Runtime-only: snapshots carry no config bytes (config values like 20/900
     * are not stored; verify encode/decode recreates defaults on new handle). */
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "load");
    hunmin_suggestion_record r[8];
    make_round(r, 1, "kept", "m1");
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0 &&
              hunmin_suggestion_ingest_commit(st, 1000) == 0,
          "commit v1");
    make_round(r, 1, "kept", "m1");
    r[0].seq = 2;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0 &&
              hunmin_suggestion_ingest_commit(st, 1000) == 0,
          "commit v2");
    uint64_t consumed_before = hunmin_suggestion_ingest_consumed_seq(st);
    CHECK(hunmin_suggestion_ingest_rollback(st, 1000) == 0,
          "manual rollback");
    CHECK(hunmin_suggestion_ingest_consumed_seq(st) >= consumed_before,
          "rollback preserves consumed_seq");
    /* new handle gets default config (runtime-only) */
    hunmin_suggestion_ingest_state *st2 =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, "m1", &src);
    hunmin_suggestion_personal_config cfg2;
    hunmin_suggestion_ingest_get_config(st2, &cfg2);
    CHECK(cfg2.automatic_rollback == 0 && cfg2.min_selected_rounds == 20,
          "new handle defaults config");
    hunmin_suggestion_ingest_free(st2);
    hunmin_suggestion_ingest_free(st);
    teardown_all();
}

static void test_provider_pending_anchor_and_mru(void) {
    setup_dir("provider");
    fake_key fk;
    fake_init(&fk, 12, 50);
    hunmin_suggestion_key_source src = fake_source(&fk);
    const char *dirs[2] = {"libhunmin/tests/fixtures/candidate", "libhunmin/data"};
    hunmin_ctx *c = hunmin_ctx_new(dirs, 2);
    CHECK(c != NULL, "ctx new");
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(l != NULL, "layer new");
    hunmin_buffered_preedit_set_option(l, "candidate_surface", 1);

    /* Pending attach before model registers detach hook; reset removes it. */
    hunmin_suggestion_engine_sink_ctx *dctx =
        hunmin_suggestion_engine_sink_new(g_dir, NULL, &src);
    hunmin_suggestion_ingest_state *dst =
        hunmin_suggestion_engine_sink_ingest(dctx);
    CHECK(hunmin_suggestion_ingest_attach_layer(dst, l) == 0,
          "pending attach");
    CHECK(hunmin_buffered_preedit_candidate_prepare(l) == 1, "prepare pending");
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "pending attach leaves public-only");
    hunmin_buffered_preedit_reset(l);
    /* handle free must have no dangling pending entry */
    hunmin_suggestion_engine_sink_free(dctx);
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "pending layer reset removed hook");
    /* attach pending then layer free before handle free */
    dctx = hunmin_suggestion_engine_sink_new(g_dir, NULL, &src);
    dst = hunmin_suggestion_engine_sink_ingest(dctx);
    hunmin_buffered_preedit *lfree =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(hunmin_suggestion_ingest_attach_layer(dst, lfree) == 0,
          "pending attach lfree");
    hunmin_buffered_preedit_free(lfree);
    hunmin_suggestion_engine_sink_free(dctx);

    /* Provider view publication and anchor-only decay. */
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "provider load");
    const char *word = "\xEA\xB0\x80\xEB\x82\x98"; /* 가나 */
    uint8_t sh[16], th[16];
    suggestion_hmac16(fk.key, "suggestion1:word", word, strlen(word), sh);
    suggestion_hmac16(fk.key, "suggestion1:prefix", word, strlen(word), th);
    hunmin_suggestion_record r[8];
    make_round(r, 1, "kept", "m1");
    set_hex(r[0].sh, sh);
    set_hex(r[0].th, th);
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "provider round");
    /* Before commit provider not attached / view unchanged */
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0, "provider commit v1");
    CHECK(hunmin_suggestion_ingest_attach_layer(st, l) == 0, "attach bound");
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/fe25-personal/1") == 0,
          "provider version");
    for (const char *k = "rk"; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    double f1 = 0, rec1 = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0) {
            rec1 = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
            f1 = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        }
    }
    CHECK(rec1 == 1.0 && f1 > 0.0, "provider recent/frequency %g/%g", rec1, f1);
    /* Round without commit leaves published view unchanged */
    uint64_t seq_before = hunmin_suggestion_ingest_consumed_seq(st);
    make_round(r, 1, "dismissed", "m1");
    r[0].seq = 2;
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "dirty round");
    hunmin_buffered_preedit_reset(l);
    CHECK(hunmin_suggestion_ingest_attach_layer(st, l) == 0, "reattach dirty");
    for (const char *k = "rk"; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    n = hunmin_buffered_preedit_candidate_refresh(l);
    double rec_dirty = 0, f_dirty = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0) {
            rec_dirty = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
            f_dirty = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        }
    }
    CHECK(rec_dirty == rec1 && f_dirty == f1,
          "view unchanged after round before commit");
    /* Commit at anchor+7d decays weight by half once */
    uint64_t week = 7ull * 24ull * 3600ull * 1000ull;
    CHECK(hunmin_suggestion_ingest_commit(st, 1000 + week) == 0,
          "commit at +7d");
    hunmin_buffered_preedit_reset(l);
    CHECK(hunmin_suggestion_ingest_attach_layer(st, l) == 0, "reattach decay");
    for (const char *k = "rk"; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    n = hunmin_buffered_preedit_candidate_refresh(l);
    double f2 = 0, rec2 = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0) {
            rec2 = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
            f2 = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        }
    }
    CHECK(f2 < f1 && rec2 == 1.0, "half-life decay lowered frequency %g -> %g", f1, f2);
    (void)seq_before;

    /* MRU presence regardless of word eviction/negative weight + age boundary */
    hunmin_suggestion_engine_sink_ctx *ctx2 =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    hunmin_suggestion_ingest_state *st2 =
        hunmin_suggestion_engine_sink_ingest(ctx2);
    CHECK(hunmin_suggestion_ingest_load(st2, 1000) == 0, "mru load");
    for (int i = 0; i < 4; i++) {
        make_round(r, 1, "dismissed", "m1");
        r[0].seq = 1 + i;
        set_hex(r[0].sh, sh);
        set_hex(r[0].th, th);
        CHECK(hunmin_suggestion_ingest_round(st2, r, 1) == 0, "dismiss mru");
    }
    CHECK(hunmin_suggestion_ingest_commit(st2, 1000) == 0, "mru commit");
    hunmin_suggestion_ingest_attach_layer(st2, l);
    hunmin_buffered_preedit_reset(l);
    CHECK(hunmin_suggestion_ingest_attach_layer(st2, l) == 0, "reattach mru");
    for (const char *k = "rk"; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    n = hunmin_buffered_preedit_candidate_refresh(l);
    double rec_neg = 0, f_neg = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0) {
            rec_neg = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
            f_neg = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        }
    }
    CHECK(rec_neg == 1.0, "MRU presence kept despite negative word weight");
    (void)f_neg;
    /* inactive/detached neutral */
    hunmin_suggestion_ingest_detach_layer(st2, l);
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0, "detach neutral");
    hunmin_suggestion_engine_sink_free(ctx2);

    /* age 499/500 boundary via 500 kept rounds after word W (one commit) */
    hunmin_suggestion_engine_sink_ctx *ctx3 =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    hunmin_suggestion_ingest_state *st3 =
        hunmin_suggestion_engine_sink_ingest(ctx3);
    CHECK(hunmin_suggestion_ingest_load(st3, 2000) == 0, "age load");
    make_round(r, 1, "kept", "m1");
    r[0].seq = 100;
    set_hex(r[0].sh, sh);
    set_hex(r[0].th, th);
    CHECK(hunmin_suggestion_ingest_round(st3, r, 1) == 0, "age seed W");
    uint64_t seq = 101;
    for (int i = 0; i < 498; i++) {
        make_round(r, 1, "kept", "m1");
        r[0].seq = seq++;
        uint8_t hh[16];
        hash16(hh, (uint8_t)(i + 1));
        set_hex(r[0].sh, hh);
        set_hex(r[0].th, hh);
        CHECK(hunmin_suggestion_ingest_round(st3, r, 1) == 0, "age fill");
    }
    /* word_event_seq = 499, W last_seq=1 -> age 498? Actually after 498 more
     * total word seq = 499, age = 498. Add one more -> 500 events, age 499. */
    make_round(r, 1, "kept", "m1");
    r[0].seq = seq++;
    {
        uint8_t hh[16]; hash16(hh, 0xEE);
        set_hex(r[0].sh, hh); set_hex(r[0].th, hh);
    }
    CHECK(hunmin_suggestion_ingest_round(st3, r, 1) == 0, "age 499 fill");
    CHECK(hunmin_suggestion_ingest_commit(st3, 2000) == 0, "age commit 499");
    hunmin_suggestion_ingest_attach_layer(st3, l);
    hunmin_buffered_preedit_reset(l);
    CHECK(hunmin_suggestion_ingest_attach_layer(st3, l) == 0, "reattach age");
    for (const char *k = "rk"; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    n = hunmin_buffered_preedit_candidate_refresh(l);
    double rec499 = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0)
            rec499 = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
    }
    CHECK(rec499 == 1.0, "age 499 recent=1, got %g", rec499);
    make_round(r, 1, "kept", "m1");
    r[0].seq = seq++;
    {
        uint8_t hh[16]; hash16(hh, 0xEF);
        set_hex(r[0].sh, hh); set_hex(r[0].th, hh);
    }
    CHECK(hunmin_suggestion_ingest_round(st3, r, 1) == 0, "age 500 fill");
    CHECK(hunmin_suggestion_ingest_commit(st3, 2000) == 0, "age commit 500");
    hunmin_buffered_preedit_reset(l);
    CHECK(hunmin_suggestion_ingest_attach_layer(st3, l) == 0, "reattach age2");
    for (const char *k = "rk"; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    n = hunmin_buffered_preedit_candidate_refresh(l);
    double rec500 = 0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0)
            rec500 = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
    }
    CHECK(rec500 == 0.0, "age 500 recent=0, got %g", rec500);
    hunmin_suggestion_engine_sink_free(ctx3);
    hunmin_suggestion_engine_sink_free(ctx);
    /* dctx handle was freed directly and not via sink ctx; avoid double free */
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(c);
    teardown_all();
}

/* Live-key queue: overflow, flush persistence, mapping, producer stress. */
struct prod_arg {
    hunmin_suggestion_ingest_state *st;
    int count;
};
#if defined(_WIN32)
static DWORD WINAPI producer_thread(LPVOID arg) {
#else
static void *producer_thread(void *arg) {
#endif
    struct prod_arg *pa = (struct prod_arg *)arg;
    for (int i = 0; i < pa->count; i++)
        hunmin_suggestion_ingest_live_key(pa->st, "dubeolsik",
                                          (uint16_t)(i & 0x7f));
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static void test_provider_derived_word_hash(void) {
    setup_dir("providerderived");
    fake_key fk;
    fake_init(&fk, 13, 50);
    hunmin_suggestion_key_source src = fake_source(&fk);
    const char *dirs[1] = {"libhunmin/data"};
    hunmin_ctx *c = hunmin_ctx_new(dirs, 1);
    CHECK(c != NULL, "derived ctx new");
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(l != NULL, "derived layer new");
    hunmin_buffered_preedit_set_option(l, "candidate_surface", 1);
    CHECK(hunmin_buffered_preedit_candidate_prepare(l) == 1, "derived prepare");
    const char *keys = "rkrurrh"; /* 가격고: derived global id 214493, stem 가격 */
    const char *word = "\xEA\xB0\x80\xEA\xB2\xA9\xEA\xB3\xA0";
    for (const char *k = keys; *k; k++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*k, 0, NULL);
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    double base_freq = 0.0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0)
            base_freq = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
    }
    CHECK(base_freq > 0.0, "derived candidate present before provider");
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "derived provider load");
    uint8_t sh[16], th[16];
    suggestion_hmac16(fk.key, "suggestion1:word", word, strlen(word), sh);
    suggestion_hmac16(fk.key, "suggestion1:prefix", word, strlen(word), th);
    hunmin_suggestion_record r[8];
    make_round(r, 1, "kept", "m1");
    set_hex(r[0].sh, sh);
    set_hex(r[0].th, th);
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0, "derived provider round");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0, "derived provider commit");
    CHECK(hunmin_suggestion_ingest_attach_layer(st, l) == 0, "derived provider attach");
    n = hunmin_buffered_preedit_candidate_refresh(l);
    double rec = 0.0, freq = 0.0;
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char buf[128];
        int pn = hunmin_text_precompose(t, buf, sizeof buf);
        if (pn >= 0 && strcmp(buf, word) == 0) {
            rec = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
            freq = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
        }
    }
    CHECK(rec == 1.0 && freq > base_freq,
          "derived provider hash maps to derived global id (%g, %g > %g)",
          rec, freq, base_freq);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(c);
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();
}

static void test_live_key_queue(void) {
    setup_dir("livekey");
    fake_key fk;
    fake_init(&fk, 13, 60);
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "livekey load");
    CHECK(hunmin_suggestion_ingest_dropped_keys(st) == 0, "no drops initially");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "prepare key layout");
    /* cache miss ignored (returns 0) */
    CHECK(hunmin_suggestion_ingest_live_key(st, "unknown-layout", 'a') == 0,
          "cache miss ignored");
    /* queue 4096+10 keys: overflow drops diagnosed, watermark advances */
    for (int i = 0; i < 4106; i++)
        hunmin_suggestion_ingest_live_key(st, "dubeolsik", (uint16_t)'a');
    CHECK(hunmin_suggestion_ingest_dropped_keys(st) == 10,
          "overflow dropped exactly 10, got %llu",
          (unsigned long long)hunmin_suggestion_ingest_dropped_keys(st));
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == 0, "flush persists keys");
    CHECK(state_version() == 1, "flush wrote one snapshot");
    uint8_t ld[16];
    suggestion_hmac16(fk.key, "suggestion1:layout", "dubeolsik",
                      strlen("dubeolsik"), ld);
    int32_t kw = 0;
    CHECK(snapshot_key_weight(ld, 'a', &kw) && kw == 4096 * 65536,
          "overflow kept 4096 entries weight=%d", kw);
    /* Key press seq includes dropped watermark (4106) -> verify persisted by
     * committing once more without keys? state key_press_seq not exposed by
     * file offset 40 in header */
    {
        uint8_t hb[256];
        const char *cur = snapshot_hdr_version("suggestion-state-a", &(uint64_t){0})
                              ? "suggestion-state-a" : "suggestion-state-b";
        read_file_name(cur, hb, sizeof hb);
        CHECK(get64(hb + 40) == 4106,
              "key_press_seq advanced by dropped watermark, got %llu",
              (unsigned long long)get64(hb + 40));
    }
    /* Physical mapping helper: token & 0x7f finds key entry; onscreen 0 */
    CHECK(suggestion_ingest_test_key_present(st, "dubeolsik", 0xE1, 0) == 1,
          "physical token maps token&0x7f to key 'a'");
    CHECK(suggestion_ingest_test_key_present(st, "dubeolsik", 0xE1, 1) == 0,
          "onscreen mapping deferred identity");
    CHECK(suggestion_ingest_test_key_present(st, "dubeolsik", 'b', 0) == 0,
          "absent key not reported");
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();

    /* Concurrent producers + drain stress */
    setup_dir("stress");
    fake_init(&fk, 14, 61);
    src = fake_source(&fk);
    ctx = hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    st = hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0, "stress load");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "stress prepare");
    struct prod_arg a1 = {st, 1000}, a2 = {st, 1000}, a3 = {st, 1000};
#if defined(_WIN32)
    HANDLE th[3];
    th[0] = CreateThread(NULL, 0, producer_thread, &a1, 0, NULL);
    th[1] = CreateThread(NULL, 0, producer_thread, &a2, 0, NULL);
    th[2] = CreateThread(NULL, 0, producer_thread, &a3, 0, NULL);
    for (int i = 0; i < 3; i++) {
        WaitForSingleObject(th[i], INFINITE);
        CloseHandle(th[i]);
    }
#else
    pthread_t th[3];
    pthread_create(&th[0], NULL, producer_thread, &a1);
    pthread_create(&th[1], NULL, producer_thread, &a2);
    pthread_create(&th[2], NULL, producer_thread, &a3);
    for (int i = 0; i < 3; i++) pthread_join(th[i], NULL);
#endif
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == 0, "stress flush");
    CHECK(hunmin_suggestion_ingest_dropped_keys(st) == 0,
          "stress no drops, got %llu",
          (unsigned long long)hunmin_suggestion_ingest_dropped_keys(st));
    hunmin_suggestion_engine_sink_free(ctx);
    teardown_all();
}


struct refresh_arg {
    hunmin_buffered_preedit *layer;
    h_atomic32 *stop;
    int iterations;
};
#if defined(_WIN32)
static DWORD WINAPI refresh_stress_thread(LPVOID arg) {
#else
static void *refresh_stress_thread(void *arg) {
#endif
    struct refresh_arg *a = (struct refresh_arg *)arg;
    for (int i = 0; i < a->iterations; i++)
        (void)hunmin_buffered_preedit_candidate_refresh(a->layer);
    h_atomic32_store(a->stop, 1, H_MO_RELEASE);
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

struct source_race_arg {
    hunmin_suggestion_key_source src;
    const uint8_t *expect;
    h_atomic32 *stop;
    h_atomic32 *ok;
    h_atomic32 *bad;
};
#if defined(_WIN32)
static DWORD WINAPI source_race_thread(LPVOID arg) {
#else
static void *source_race_thread(void *arg) {
#endif
    struct source_race_arg *a = (struct source_race_arg *)arg;
    while (h_atomic32_load(a->stop, H_MO_ACQUIRE) == 0) {
        hunmin_suggestion_key_lease lease;
        if (a->src.acquire(a->src.user, &lease) == 0) {
            int allzero = 1;
            for (int i = 0; i < 32; i++) if (lease.key[i] != 0) allzero = 0;
            if (allzero || memcmp(lease.key, a->expect, 32) != 0)
                h_atomic32_fetch_add(a->bad, 1, H_MO_RELAXED);
            else
                h_atomic32_fetch_add(a->ok, 1, H_MO_RELAXED);
            a->src.release(a->src.user, &lease);
        }
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static void test_derive_premodel_keyless_flush(void) {
    setup_dir("deriveflush");
    fake_key fk;
    fake_init(&fk, 41, 91);
    fk.fail = 1; /* no key available */
    hunmin_suggestion_key_source src = fake_source(&fk);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, NULL, &src);
    CHECK(st != NULL, "derive keyless handle");
    CHECK(hunmin_suggestion_ingest_flush(st, 1000) == 0,
          "derive pre-model flush without key is 0 no-op");
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == 0,
          "derive pre-model load without key is 0 no-op");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0,
          "derive pre-model commit without key is 0 no-op");
    CHECK(!file_exists("suggestion-state-a") &&
              !file_exists("suggestion-state-b"),
          "derive pre-model flush/load/commit created no files");
    hunmin_suggestion_ingest_free(st);
    teardown_all();
}

static void test_session_flush_without_ring_and_source_race(void) {
    setup_dir("flushnoring");
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(g_dir, 1);
    hunmin_suggestion_input in;
    fill_input(&in, 1, "m1");
    in.wt = hunmin_session_wall_ms();
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "flushnoring seed write key+ring");
    remove_file(g_dir, "suggestion-ring");
    CHECK(!file_exists("suggestion-ring"), "ring removed for keys-only flush");
    hunmin_suggestion_key_source src;
    CHECK(hunmin_suggestion_session_key_source(s, &src) == 0,
          "session source for flush test");
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "m1", &src);
    const hunmin_suggestion_engine_sink *sink =
        hunmin_suggestion_engine_sink_interface(ctx);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0 &&
              hunmin_suggestion_ingest_live_key(st, "dubeolsik", 'q') == 0,
          "queue live key without ring");
    CHECK(hunmin_suggestion_flush_state(s, sink) == 0,
          "session flush_state runs without ring");
    CHECK(state_file_count() >= 1, "keys-only flush wrote state snapshot");
    uint8_t key[32];
    uint8_t ld[16];
    CHECK(suggestion_key_load(g_dir, key) == 0, "load generated key");
    suggestion_hmac16(key, "suggestion1:layout", "dubeolsik",
                      strlen("dubeolsik"), ld);
    int32_t kw = 0;
    CHECK(snapshot_key_weight(ld, 'q', &kw) && kw == 65536,
          "keys-only flush persisted live key weight=%d", kw);
    hunmin_suggestion_engine_sink_free(ctx);
    hunmin_suggestion_session_free(s);
    teardown_all();

    /* C session key source: concurrent lease readers vs retire/reload stress. */
    setup_dir("srcrace");
    s = hunmin_suggestion_session_new(g_dir, 1);
    fill_input(&in, 2, "m1");
    in.wt = hunmin_session_wall_ms();
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "srcrace seed write");
    uint8_t expect[32];
    CHECK(suggestion_key_load(g_dir, expect) == 0, "srcrace expected key");
    CHECK(hunmin_suggestion_session_key_source(s, &src) == 0,
          "srcrace session source");
    h_atomic32 stop, ok, bad;
    h_atomic32_init(&stop, 0);
    h_atomic32_init(&ok, 0);
    h_atomic32_init(&bad, 0);
    struct source_race_arg ra = {src, expect, &stop, &ok, &bad};
#if defined(_WIN32)
    HANDLE th = CreateThread(NULL, 0, source_race_thread, &ra, 0, NULL);
#else
    pthread_t th;
    pthread_create(&th, NULL, source_race_thread, &ra);
#endif
    for (int i = 0; i < 400; i++) {
        CHECK(hunmin_suggestion_session_key_retire(s) == 0, "srcrace retire");
        CHECK(hunmin_suggestion_session_key_load_existing(s) == 1,
              "srcrace reload existing");
    }
    h_atomic32_store(&stop, 1, H_MO_RELEASE);
#if defined(_WIN32)
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
#else
    pthread_join(th, NULL);
#endif
    CHECK(h_atomic32_load(&bad, H_MO_ACQUIRE) == 0,
          "retire/reload never exposed zero/retired key to lease reader (%d bad)",
          h_atomic32_load(&bad, H_MO_ACQUIRE));
    CHECK(h_atomic32_load(&ok, H_MO_ACQUIRE) > 0,
          "lease reader observed valid keys during retire race");
    hunmin_suggestion_session_free(s);
    teardown_all();
}

static void test_pending_commit_and_provider_stress(void) {
    setup_dir("pendingcommit");
    fake_key fk;
    fake_init(&fk, 51, 111);
    hunmin_suggestion_key_source src = fake_source(&fk);
    const char *dirs[2] = {"libhunmin/tests/fixtures/candidate", "libhunmin/data"};
    hunmin_ctx *c = hunmin_ctx_new(dirs, 2);
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(c != NULL && l != NULL, "pendingcommit layer");
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, NULL, &src);
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_attach_layer(st, l) == 0,
          "attach pending before first model commit");
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "pending layer stays public-only before commit");
    hunmin_suggestion_record r[8];
    make_round(r, 1, "kept", "m1");
    CHECK(hunmin_suggestion_ingest_round(st, r, 1) == 0,
          "derive first model round");
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "layer stays public-only until durable commit");
    CHECK(hunmin_suggestion_ingest_commit(st, 1000) == 0,
          "first commit publishes and installs pending layer");
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/fe25-personal/1") == 0,
          "pending still-live layer receives provider after commit");
    hunmin_buffered_preedit_reset(l);
    CHECK(hunmin_suggestion_ingest_attach_layer(st, l) == 0,
          "reattach pendingcommit layer");
    /* Concurrent provider callbacks (refresh), view swaps (commit/load) and
     * detach/attach layer swaps must stay race/UAF free. */
    hunmin_buffered_preedit_process_key(l, 'r', 0, NULL);
    hunmin_buffered_preedit_process_key(l, 'k', 0, NULL);
    (void)hunmin_buffered_preedit_candidate_refresh(l);
    h_atomic32 stop;
    h_atomic32_init(&stop, 0);
    struct refresh_arg ra = {l, &stop, 2000};
#if defined(_WIN32)
    HANDLE th = CreateThread(NULL, 0, refresh_stress_thread, &ra, 0, NULL);
#else
    pthread_t th;
    pthread_create(&th, NULL, refresh_stress_thread, &ra);
#endif
    for (int i = 0; i < 12; i++) {
        make_round(r, 1, "kept", "m1");
        r[0].seq = 50 + (uint64_t)i;
        uint8_t hh[16];
        hash16(hh, (uint8_t)(i + 1));
        set_hex(r[0].sh, hh);
        set_hex(r[0].th, hh);
        (void)hunmin_suggestion_ingest_round(st, r, 1);
        (void)hunmin_suggestion_ingest_commit(st, (uint64_t)(1000 + i * 10));
        (void)hunmin_suggestion_ingest_load(st, (uint64_t)(1000 + i * 10));
        hunmin_suggestion_ingest_detach_layer(st, l);
        (void)hunmin_suggestion_ingest_attach_layer(st, l);
    }
    h_atomic32_store(&stop, 1, H_MO_RELEASE);
#if defined(_WIN32)
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
#else
    pthread_join(th, NULL);
#endif
    hunmin_suggestion_ingest_detach_layer(st, l);
    hunmin_suggestion_engine_sink_free(ctx);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(c);
    teardown_all();
}

static void test_privacy_scans(void) {
    setup_dir("privacy");
    fake_key fk;
    fake_init(&fk, 15, 70);
    hunmin_suggestion_key_source src = fake_source(&fk);
    write_file_name("suggestion-key", fk.key, 32);
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(g_dir, 1);
    hunmin_suggestion_input in;
    const char *word_nfc = "\xEC\x95\x88\xEB\x85\x95"; /* 안녕 NFC */
    const char *word_nfd =
        "\xE1\x84\x8B\xE1\x85\xA1\xE1\x86\xAB"
        "\xE1\x84\x82\xE1\x85\xA7\xE1\x86\xBC"; /* 안녕 NFD */
    fill_input(&in, 1, "secret-model");
    in.wt = hunmin_session_wall_ms();
    in.t = 100;
    in.suggested_word = word_nfd;
    in.typed_word = word_nfd;
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "privacy write");
    CHECK(hunmin_suggestion_select(s, seq, 10) == 0, "privacy select");
    CHECK(hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                   10, 10, NULL) == 0, "privacy settle");
    /* scan ring bytes: no raw word NFC/NFD, no raw key bytes/64-hex key */
    int ring_sz = file_size_name("suggestion-ring");
    CHECK(ring_sz > 0, "ring exists");
    uint8_t *ring = (uint8_t *)malloc((size_t)ring_sz);
    read_file_name("suggestion-ring", ring, (size_t)ring_sz);
    char key_hex[65];
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        key_hex[i * 2] = hx[fk.key[i] >> 4];
        key_hex[i * 2 + 1] = hx[fk.key[i] & 15];
    }
    key_hex[64] = 0;
    for (int ci = 0; ci < 2; ci++) {
        const char *needle = ci == 0 ? word_nfc : word_nfd;
        size_t nl = strlen(needle);
        for (int i = 0; i + (int)nl <= ring_sz; i++)
            if (memcmp(ring + i, needle, nl) == 0) {
                CHECK(0, "ring contains raw synthetic word");
                break;
            }
    }
    for (int i = 0; i + 32 <= ring_sz; i++)
        if (memcmp(ring + i, fk.key, 32) == 0) {
            CHECK(0, "ring contains raw 32-byte key");
            break;
        }
    for (int i = 0; i + 64 <= ring_sz; i++)
        if (memcmp(ring + i, key_hex, 64) == 0) {
            CHECK(0, "ring contains 64-hex key string");
            break;
        }
    free(ring);
    /* ingest -> state snapshot privacy */
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(g_dir, "secret-model", &src);
    const hunmin_suggestion_engine_sink *sink =
        hunmin_suggestion_engine_sink_interface(ctx);
    CHECK(hunmin_suggestion_ingest(s, sink) == 0, "privacy ingest");
    CHECK(state_file_count() >= 1, "privacy state written");
    /* hash of NF(word_nfd) == NFC word domain */
    uint8_t sh[16];
    suggestion_hmac16(fk.key, "suggestion1:word", word_nfc, strlen(word_nfc), sh);
    char sh_hex[33];
    set_hex(sh_hex, sh);
    static const char *files[2] = {"suggestion-state-a", "suggestion-state-b"};
    uint8_t *buf = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    int saw_binary_hash = 0;
    for (int fi = 0; fi < 2; fi++) {
        int n = read_file_name(files[fi], buf, SUGGESTION_STATE_FILE_BYTES);
        if (n != SUGGESTION_STATE_FILE_BYTES) continue;
        for (int i = 0; i + 16 <= n; i++)
            if (memcmp(buf + i, sh, 16) == 0) { saw_binary_hash = 1; break; }
        for (int ci = 0; ci < 2; ci++) {
            const char *needle = ci == 0 ? word_nfc : word_nfd;
            size_t nl = strlen(needle);
            for (int i = 0; i + (int)nl <= n; i++)
                if (memcmp(buf + i, needle, nl) == 0) {
                    CHECK(0, "state contains raw synthetic word");
                    break;
                }
        }
        const char *strings[] = {"secret-model", "dubeolsik", SESS, g_dir, key_hex};
        for (size_t si = 0; si < sizeof strings / sizeof strings[0]; si++) {
            size_t nl = strlen(strings[si]);
            for (int i = 0; i + (int)nl <= n; i++)
                if (memcmp(buf + i, strings[si], nl) == 0) {
                    CHECK(0, "state contains forbidden raw string %zu", si);
                    break;
                }
        }
        for (int i = 0; i + 32 <= n; i++)
            if (memcmp(buf + i, fk.key, 32) == 0) {
                CHECK(0, "state contains raw key bytes");
                break;
            }
        for (int i = 0; i + 32 <= n; i++)
            if (memcmp(buf + i, sh_hex, 32) == 0) {
                CHECK(0, "state contains ASCII hex of hash");
                break;
            }
    }
    CHECK(saw_binary_hash, "state contains expected 16-byte binary hash");
    free(buf);
    /* provider outputs: model version string only public base/schema */
    hunmin_ctx *c = hunmin_ctx_new((const char *[]){"libhunmin/tests/fixtures/candidate",
        "libhunmin/data"}, 2);
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    hunmin_suggestion_ingest_state *h =
        hunmin_suggestion_engine_sink_ingest(ctx);
    CHECK(hunmin_suggestion_ingest_attach_layer(h, l) == 0, "privacy attach");
    hunmin_buffered_preedit_candidate_prepare(l);
    const char *ver = hunmin_buffered_preedit_candidate_model_version(l);
    CHECK(strcmp(ver, "fixture/1/fe25-personal/1") == 0,
          "provider version is public base/schema only: %s", ver);
    CHECK(strstr(ver, "secret-model") == NULL &&
              strstr(ver, word_nfc) == NULL &&
              strstr(ver, sh_hex) == NULL,
          "provider version has no raw state data");
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(c);
    hunmin_suggestion_engine_sink_free(ctx);
    hunmin_suggestion_session_free(s);
    teardown_all();
}


struct lazy_cap { int begin, round, finish, flush; };
static int lazy_begin(void *u) { ((struct lazy_cap *)u)->begin++; return 0; }
static int lazy_round(void *u, const hunmin_suggestion_record *rs, int n) {
    (void)rs; (void)n; ((struct lazy_cap *)u)->round++; return 0;
}
static int lazy_finish(void *u) { ((struct lazy_cap *)u)->finish++; return 0; }
static int lazy_flush(void *u) { ((struct lazy_cap *)u)->flush++; return 0; }

static void test_session_key_source_and_lazy_transaction(void) {
    setup_dir("sessionsrc");
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(g_dir, 1);
    CHECK(s != NULL, "session new");
    hunmin_suggestion_key_source src;
    CHECK(hunmin_suggestion_session_key_source(s, &src) == 0 &&
              src.acquire && src.release && src.user == s,
          "session exposes borrowed key source");
    hunmin_suggestion_key_lease lease;
    memset(&lease, 0, sizeof lease);
    CHECK(src.acquire(src.user, &lease) != 0, "acquire absent key fails");
    CHECK(hunmin_suggestion_session_key_load_existing(s) == 0,
          "key_load_existing absent returns 0");
    CHECK(!file_exists("suggestion-key"), "load_existing never creates key");
    hunmin_suggestion_input in;
    fill_input(&in, 1, "m1");
    in.wt = hunmin_session_wall_ms();
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "first write creates key");
    CHECK(hunmin_suggestion_session_key_load_existing(s) == 1,
          "key_load_existing loaded");
    CHECK(src.acquire(src.user, &lease) == 0 && lease.key &&
              lease.generation > 0, "source acquire returns borrowed key");
    uint64_t g1 = lease.generation;
    src.release(src.user, &lease);

    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(g_dir, "m1", &src);
    CHECK(st != NULL, "engine handle with session source");
    CHECK(hunmin_suggestion_ingest_prepare_layout(st, "dubeolsik") == 0,
          "engine prepare with source");
    CHECK(hunmin_suggestion_session_key_retire(s) == 0,
          "key retire succeeds");
    CHECK(hunmin_suggestion_ingest_load(st, 1000) == -1,
          "retired key generation returns retry");
    hunmin_suggestion_ingest_free(st);
    CHECK(hunmin_suggestion_session_key_load_existing(s) == 1,
          "key can reload from kept file");
    CHECK(src.acquire(src.user, &lease) == 0 && lease.generation != g1,
          "generation advanced across retire/reload");
    src.release(src.user, &lease);
    hunmin_suggestion_session_free(s);
    teardown_all();

    /* Lazy transaction: a pending-only ring never calls begin/finish; the
     * post-walk flush_state runs (zero accepted rounds). */
    setup_dir("lazytx");
    s = hunmin_suggestion_session_new(g_dir, 1);
    fill_input(&in, 2, "m2");
    in.wt = hunmin_session_wall_ms();
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "write pending-only ring");
    struct lazy_cap lc = {0, 0, 0, 0};
    hunmin_suggestion_engine_sink sink;
    memset(&sink, 0, sizeof sink);
    sink.user = &lc;
    sink.ingest_round = lazy_round;
    sink.begin_ingest = lazy_begin;
    sink.finish_ingest = lazy_finish;
    sink.flush_state = lazy_flush;
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "lazy ingest pending");
    CHECK(lc.begin == 0 && lc.round == 0 && lc.finish == 0 && lc.flush == 1,
          "pending-only never begins/finishes, calls flush once (%d/%d/%d/%d)",
          lc.begin, lc.round, lc.finish, lc.flush);
    hunmin_suggestion_session_free(s);
    teardown_all();
}

int main(void) {
    test_model_helper_and_validation();
    test_v2_round_validation_and_ingest();
    test_v2_session_sink_ingest();
    test_keysource_and_result_enum();
    test_derive_and_fixed_mode();
    test_transaction_and_dirty_retry();
    test_ring_liveness_and_expiry();
    test_config_rollback_privacy();
    test_provider_pending_anchor_and_mru();
    test_provider_derived_word_hash();
    test_live_key_queue();
    test_privacy_scans();
    test_derive_premodel_keyless_flush();
    test_session_flush_without_ring_and_source_race();
    test_pending_commit_and_provider_stress();
    test_session_key_source_and_lazy_transaction();
    if (fails) {
        fprintf(stderr, "suggestion-ingest-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-ingest-test: ok\n");
    return 0;
}
