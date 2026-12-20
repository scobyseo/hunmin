/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion-ingest-test.c - opt-in FE25 ingest handle, provider mapping and the
 * durable shared sink adapter (docs/DESIGN-SUGGESTION-RECORD.md §467.3). Built only
 * when HUNMIN_SUGGESTION_RECORD=ON (it links the flagged libhunmin).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "hunmin_suggestion_ingest.h"
#include "suggestion.h"
#include "suggestion_engine_sink.h"
#include "suggestion_state.h"
#include "suggestion_crypto.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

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

static void setup_dir(const char *tag) {
    snprintf(g_base, sizeof g_base, "%s/hunmin-ingest-test-%s-%lu", tmp_base(),
             tag, (unsigned long)clock());
    mkdir_one(g_base);
    snprintf(g_dir, sizeof g_dir, "%s/state", g_base);
    mkdir_one(g_dir);
}

static void cleanup_dir(void) {
    static const char *names[] = {
        "suggestion-state-a", "suggestion-state-b", "suggestion-state-a.tmp",
        "suggestion-state-b.tmp", "suggestion-state-a.tmp.old"
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char p[2048];
        snprintf(p, sizeof p, "%s/%s", g_dir, names[i]);
        remove(p);
#if defined(_WIN32)
        _rmdir(p);
#else
        rmdir(p);
#endif
    }
#if defined(_WIN32)
    _rmdir(g_dir);
    _rmdir(g_base);
#else
    rmdir(g_dir);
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

static int file_contains_hash(const char *name, const uint8_t hash[16]) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    uint8_t buf[SUGGESTION_STATE_FILE_BYTES];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    for (size_t i = 0; i + 16 <= n; i++)
        if (memcmp(buf + i, hash, 16) == 0) return 1;
    return 0;
}

static void set_hex(char out[33], const uint8_t in[16]) {
    static const char h[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i * 2] = h[in[i] >> 4];
        out[i * 2 + 1] = h[in[i] & 15];
    }
    out[32] = 0;
}

static void fill_rec(hunmin_suggestion_record *r, uint64_t seq, const char *oc,
                     const char *mv) {
    memset(r, 0, sizeof *r);
    r->seq = seq;
    r->shown = strcmp(oc, "not-shown") == 0 ? 0 : 1;
    snprintf(r->oc, sizeof r->oc, "%s", oc);
    snprintf(r->mv, sizeof r->mv, "%s", mv);
    snprintf(r->sf, sizeof r->sf, "physical");
    snprintf(r->ok, sizeof r->ok, "completion");
    snprintf(r->cause, sizeof r->cause, "none");
    memset(r->th, 'a', 32);
    r->th[32] = 0;
    memset(r->sh, 'b', 32);
    r->sh[32] = 0;
}

static void test_sink_durable_commit_and_retry(void) {
    const char *dir = g_dir;
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 5 + 1);
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(dir, "m1", key);
    CHECK(ctx != NULL, "sink ctx new");
    const hunmin_suggestion_engine_sink *sink =
        hunmin_suggestion_engine_sink_interface(ctx);
    CHECK(sink && sink->ingest_round, "sink interface");
    hunmin_suggestion_record r;
    fill_rec(&r, 1, "kept", "m1");
    /* Force the first commit to fail by occupying its temp path with a dir. */
    char tmpdir[2048];
    char obstacle[2048];
    snprintf(tmpdir, sizeof tmpdir, "%s/suggestion-state-a.tmp", dir);
    snprintf(obstacle, sizeof obstacle, "%s/blocker", tmpdir);
    mkdir_one(tmpdir);
    /* A NON-EMPTY directory is not removed by POSIX remove(), so the commit
     * temp path stays blocked on every platform. */
    FILE *bf = fopen(obstacle, "wb");
    if (bf) fclose(bf);
    CHECK(sink->ingest_round(sink->user, &r, 1) != 0,
          "failed commit returns nonzero");
    CHECK(!file_exists("suggestion-state-a") && !file_exists("suggestion-state-b"),
          "failed commit wrote no snapshot");
    /* Ring would replay the same round; remove the obstacle and retry. */
    remove(obstacle);
    remove(tmpdir);
#if defined(_WIN32)
    _rmdir(tmpdir);
#else
    rmdir(tmpdir);
#endif
    CHECK(sink->ingest_round(sink->user, &r, 1) == 0,
          "retry commits pending round");
    CHECK(file_exists("suggestion-state-a") || file_exists("suggestion-state-b"),
          "snapshot written after retry");
    /* Idempotent replay: same seq is skipped and still returns 0. */
    CHECK(sink->ingest_round(sink->user, &r, 1) == 0,
          "idempotent re-ingest ok");
    hunmin_suggestion_engine_sink_free(ctx);
}

static int prov_recent_probe(hunmin_buffered_preedit *l, const char *word,
                             double *recent, double *freq) {
    int n = hunmin_buffered_preedit_candidate_refresh(l);
    char buf[256];
    int pre = hunmin_text_precompose(word, buf, sizeof buf);
    for (int i = 0; i < n; i++) {
        const char *t = hunmin_buffered_preedit_candidate_text(l, i);
        char tb[256];
        int pn = hunmin_text_precompose(t, tb, sizeof tb);
        if (pn >= 0 && pre >= 0 && strcmp(tb, buf) == 0) {
            *recent = hunmin_buffered_preedit_candidate_feature(l, i, "recent");
            *freq = hunmin_buffered_preedit_candidate_feature(l, i, "frequency");
            return i;
        }
    }
    return -1;
}

static void type_keys(hunmin_buffered_preedit *l, const char *keys) {
    for (; *keys; keys++)
        hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*keys, 0,
                                            NULL);
}

static void test_provider_attach_mapping_and_detach(void) {
    const char *dir = g_dir;
    const char *dirs[2] = {"libhunmin/data", "libhunmin/tests/fixtures/candidate"};
    hunmin_ctx *c = hunmin_ctx_new(dirs, 2);
    CHECK(c != NULL, "ctx new");
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 3 + 7);
    hunmin_suggestion_ingest_state *ing = hunmin_suggestion_ingest_new(dir, "rules-9", key);
    CHECK(ing != NULL, "ingest new");
    CHECK(hunmin_suggestion_ingest_load(ing, 1000) == 0, "ingest load fresh");
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(l != NULL, "layer new");
    CHECK(hunmin_buffered_preedit_set_option(l, "candidate_surface", 1),
          "surface 1");
    CHECK(hunmin_buffered_preedit_candidate_prepare(l) == 1, "prepare");
    /* public baseline */
    type_keys(l, "rk");
    double base_recent = 0, base_freq = 0;
    CHECK(prov_recent_probe(l, "가나", &base_recent, &base_freq) >= 0,
          "public candidate");
    CHECK(base_recent == 0.0, "public recent 0");
    /* ingest a kept word event for 가나 (word-domain HMAC of NF word) */
    hunmin_suggestion_record r;
    fill_rec(&r, 1, "kept", "rules-9");
    snprintf(r.sf, sizeof r.sf, "onscreen");
    uint8_t sh[16], th[16];
    suggestion_hmac16(key, "suggestion1:word", "가나", strlen("가나"), sh);
    suggestion_hmac16(key, "suggestion1:prefix", "가나", strlen("가나"), th);
    set_hex(r.sh, sh);
    set_hex(r.th, th);
    CHECK(hunmin_suggestion_ingest_round(ing, &r, 1) == 0, "ingest kept round");
    CHECK(hunmin_suggestion_ingest_round(ing, &r, 1) == 0, "idempotent round");
    CHECK(hunmin_suggestion_ingest_consumed_seq(ing) == 1, "consumed_seq 1");
    CHECK(hunmin_suggestion_ingest_commit(ing, 1000) == 0, "ingest commit");
    CHECK(hunmin_suggestion_ingest_attach_layer(ing, l) == 0, "attach layer");
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/fe25-personal/1") == 0,
          "provider version");
    double recent = 0, freq = 0;
    CHECK(prov_recent_probe(l, "가나", &recent, &freq) >= 0,
          "provider candidate");
    CHECK(recent == 1.0, "provider recent 1.0, got %g", recent);
    CHECK(freq > base_freq, "provider personal count raises frequency");
    /* Attach before candidate_prepare works: the map is built when attached
     * (loads the active lexicon off the key path). */
    {
        hunmin_buffered_preedit *l2 =
            hunmin_buffered_preedit_new(c, "dubeolsik", NULL,
                                        HUNMIN_COMMIT_AT_BOUNDARY);
        CHECK(l2 != NULL, "layer2 new");
        CHECK(hunmin_buffered_preedit_set_option(l2, "candidate_surface", 1),
              "surface 1b");
        CHECK(hunmin_suggestion_ingest_attach_layer(ing, l2) == 0,
              "attach before prepare");
        type_keys(l2, "rk");
        double r2 = 0, f2 = 0;
        CHECK(prov_recent_probe(l2, "가나", &r2, &f2) >= 0 &&
                  r2 == 1.0, "provider works attached before prepare");
        hunmin_suggestion_ingest_detach_layer(ing, l2);
        hunmin_buffered_preedit_free(l2);
    }
    /* detach reverts to public-only */
    hunmin_suggestion_ingest_detach_layer(ing, l);
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "detached version");
    hunmin_buffered_preedit_reset(l);
    type_keys(l, "rk");
    recent = 0; freq = 0;
    CHECK(prov_recent_probe(l, "가나", &recent, &freq) >= 0,
          "detached candidate");
    CHECK(recent == 0.0, "detached recent 0");
    CHECK(freq == base_freq, "detached frequency equals public");
    /* attach then layer reset detaches (no dangling provider); handle free is safe */
    CHECK(hunmin_suggestion_ingest_attach_layer(ing, l) == 0, "reattach");
    hunmin_buffered_preedit_reset(l);
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "layer reset detached provider");
    /* attach then handle free clears the provider before freeing */
    CHECK(hunmin_suggestion_ingest_attach_layer(ing, l) == 0, "attach before free");
    hunmin_suggestion_ingest_free(ing);
    CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                 "fixture/1/none") == 0,
          "handle free cleared provider");
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(c);
}


static void test_sink_reset_reloads_fresh_state(void) {
    const char *dir = g_dir;
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 3);
    hunmin_suggestion_engine_sink_ctx *ctx =
        hunmin_suggestion_engine_sink_new(dir, "rules-9", key);
    CHECK(ctx != NULL, "reset sink ctx");
    const hunmin_suggestion_engine_sink *sink =
        hunmin_suggestion_engine_sink_interface(ctx);
    uint8_t oh_a[16], th_a[16], oh_b[16], th_b[16];
    suggestion_hmac16(key, "suggestion1:word", "OLDWORD", 7, oh_a);
    suggestion_hmac16(key, "suggestion1:prefix", "OLDWORD", 7, th_a);
    suggestion_hmac16(key, "suggestion1:word", "NEWWORD", 7, oh_b);
    suggestion_hmac16(key, "suggestion1:prefix", "NEWWORD", 7, th_b);
    hunmin_suggestion_record r;
    fill_rec(&r, 1, "kept", "rules-9");
    set_hex(r.sh, oh_a);
    set_hex(r.th, th_a);
    CHECK(sink->ingest_round(sink->user, &r, 1) == 0, "sink first round");
    CHECK(file_exists("suggestion-state-a") || file_exists("suggestion-state-b"),
          "first snapshot written");
    /* Simulate session reset deleting persisted state, then reset the sink
     * handle before a fresh seq-1 round is ingested. */
    char p[2048];
    snprintf(p, sizeof p, "%s/suggestion-state-a", dir); remove(p);
    snprintf(p, sizeof p, "%s/suggestion-state-b", dir); remove(p);
    CHECK(hunmin_suggestion_engine_sink_reset(ctx) == 0, "sink reset hook");
    fill_rec(&r, 1, "kept", "rules-9");
    set_hex(r.sh, oh_b);
    set_hex(r.th, th_b);
    CHECK(sink->ingest_round(sink->user, &r, 1) == 0,
          "fresh seq-1 round after reset");
    int has_b = file_contains_hash("suggestion-state-a", oh_b) ||
                file_contains_hash("suggestion-state-b", oh_b);
    int has_a = file_contains_hash("suggestion-state-a", oh_a) ||
                file_contains_hash("suggestion-state-b", oh_a);
    CHECK(has_b && !has_a,
          "reset reload applied new word and dropped old state (b=%d a=%d)",
          has_b, has_a);
    /* Invalid rounds are rejected before advancing consumed_seq. */
    fill_rec(&r, 0, "kept", "rules-9");
    CHECK(hunmin_suggestion_ingest_round(NULL, &r, 1) != 0, "NULL handle");
    hunmin_suggestion_ingest_state *ing =
        hunmin_suggestion_ingest_new(dir, "rules-9", key);
    CHECK(ing != NULL, "neg ingest new");
    set_hex(r.sh, oh_b);
    set_hex(r.th, th_b);
    r.seq = 0;
    CHECK(hunmin_suggestion_ingest_round(ing, &r, 1) != 0, "seq 0 rejected");
    r.seq = 2;
    snprintf(r.oc, sizeof r.oc, "bogus");
    CHECK(hunmin_suggestion_ingest_round(ing, &r, 1) != 0, "unknown oc rejected");
    snprintf(r.oc, sizeof r.oc, "not-shown");
    r.shown = 1;
    CHECK(hunmin_suggestion_ingest_round(ing, &r, 1) != 0,
          "not-shown with shown=1 rejected");
    snprintf(r.oc, sizeof r.oc, "kept");
    r.shown = 1;
    memcpy(r.sh, "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", 33);
    CHECK(hunmin_suggestion_ingest_round(ing, &r, 1) != 0,
          "malformed sh hash rejected");
    hunmin_suggestion_ingest_free(ing);
    hunmin_suggestion_engine_sink_free(ctx);
}

int main(void) {
    setup_dir("sink");
    test_sink_durable_commit_and_retry();
    cleanup_dir();
    setup_dir("sinkreset");
    test_sink_reset_reloads_fresh_state();
    cleanup_dir();
    setup_dir("provider");
    test_provider_attach_mapping_and_detach();
    cleanup_dir();
    if (fails) {
        fprintf(stderr, "suggestion-ingest-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-ingest-test: ok\n");
    return 0;
}
