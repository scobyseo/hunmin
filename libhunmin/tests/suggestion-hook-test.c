/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion-hook-test.c - the shared frontend secure-field/timer seam used by
 * TSF, fcitx5 and IBus (FE25 / #428): OFF creates no files/timer, secure entry
 * settles selected-uncommitted unknown preserving sd and ingests, timer tick is
 * suppressed OFF/secure, and shutdown never consumes the ring with no sink.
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

#include "suggestion_hook.h"
#include "suggestion_ring.h"
#include "hunmin_session.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static char g_base[1024];
static char g_dir[1024];

static void set_env(const char *name, const char *value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

static const char *tmp_base(void) {
    const char *t = getenv("TEMP");
    if (!t || !*t) t = getenv("TMPDIR");
    if (!t || !*t) t = "/tmp";
    return t;
}

static void reset_env(void) {
#if defined(_WIN32)
    int pid = _getpid();
#else
    int pid = (int)getpid();
#endif
    snprintf(g_base, sizeof g_base, "%s/hunmin-hook-test-%lu-%ld-%d",
             tmp_base(), (unsigned long)clock(), (long)time(NULL), pid);
#if defined(_WIN32)
    _mkdir(g_base);
    set_env("LOCALAPPDATA", g_base);
#else
    mkdir(g_base, 0700);
    set_env("XDG_STATE_HOME", g_base);
#endif
    snprintf(g_dir, sizeof g_dir, "%s/hunmin", g_base);
}

static int file_exists(const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
static int state_exists(void) {
    return file_exists("suggestion-state-a") || file_exists("suggestion-state-b");
}
#endif

static void cleanup(void) {
    static const char *names[] = {
        "suggestion-key", "suggestion-key.deleted", "suggestion-ring",
        "suggestion.lock", "suggestion-state-a", "suggestion-state-b",
        "suggestion-state-a.tmp", "suggestion-state-b.tmp"
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char p[2048];
        snprintf(p, sizeof p, "%s/%s", g_dir, names[i]);
        remove(p);
    }
#if defined(_WIN32)
    _rmdir(g_dir);
    _rmdir(g_base);
#else
    rmdir(g_dir);
    rmdir(g_base);
#endif
}

static void fill_input(hunmin_suggestion_input *in, uint64_t sid) {
    memset(in, 0, sizeof *in);
    in->wt = hunmin_session_wall_ms();
    in->t = 100;
    in->lat = 800;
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
    in->mr = 0xFFFFFFFFu;
    in->kr = 0xFFFFFFFFu;
    in->rk = 0;
    in->on = 1;
    in->sid = sid;
    in->shown = 1;
    in->suggested_word = "TESTWORD";
    in->typed_word = "TESTWORD";
}

typedef struct cap { int calls; int records; char ocs[4][24]; } cap;
static int sink_cb(void *u, const hunmin_suggestion_record *rs, int n) {
    cap *c = (cap *)u;
    c->calls++;
    for (int i = 0; i < n && c->records < 4; i++) {
        snprintf(c->ocs[c->records], sizeof c->ocs[0], "%s", rs[i].oc);
        c->records++;
    }
    return 0;
}

#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
/* Flagged engine-sink lifecycle: keyless startup/pending attach detach hook,
 * first-write sync, ingest flush, reset/disable/fresh-seq-1, shutdown. */
static void test_engine_sink_lifecycle(void) {
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_shutdown();
    CHECK(hunmin_suggestion_frontend_bind_engine_sink("fixture/1/none") == 0,
          "bind base model without key");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring") &&
              !state_exists(), "keyless bind created no files");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 0,
          "sync waits while no key exists");
    hunmin_suggestion_ingest_state *h = hunmin_suggestion_frontend_ingest_handle();
    CHECK(h != NULL, "keyless bind still exposes handle for pending attach");
    hunmin_ctx *c = hunmin_ctx_new((const char *[]){"libhunmin/data",
        "libhunmin/tests/fixtures/candidate"}, 2);
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(c, "dubeolsik", NULL, HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(c != NULL && l != NULL, "layer for pending attach");
    if (h && l) {
        CHECK(hunmin_suggestion_ingest_attach_layer(h, l) == 0,
              "pending attach keyless");
        CHECK(hunmin_buffered_preedit_candidate_prepare(l) >= 0,
              "pending layer prepares public-only");
        CHECK(strcmp(hunmin_buffered_preedit_candidate_model_version(l),
                     "fixture/1/none") == 0,
              "pending layer model version /none");
        hunmin_buffered_preedit_reset(l);
        hunmin_buffered_preedit_free(l);
        l = NULL;
    }
    if (c) hunmin_ctx_free(c);

    hunmin_suggestion_session *s = hunmin_suggestion_frontend_session();
    CHECK(s != NULL, "enabled hook session");
    hunmin_suggestion_input in;
    fill_input(&in, 1);
    in.wt = hunmin_session_wall_ms();
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "first write creates key");
    CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"),
          "key and ring exist");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 1,
          "sync binds after first write key");
    CHECK(hunmin_suggestion_select(s, seq, 50) == 0, "select pending");
    CHECK(hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                   10, 50, NULL) == 0, "settle kept");
    CHECK(HUNMIN_SUGGESTION_HOOK_INGEST() == 1, "hook trigger ingests");
    CHECK(state_exists(), "ingest wrote engine state snapshot");

    uint64_t epoch0 = hunmin_suggestion_session_epoch(s);
    HUNMIN_SUGGESTION_HOOK_RESET();
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring") &&
              !state_exists(), "reset deleted key/ring/state");
    CHECK(hunmin_suggestion_session_epoch(s) == epoch0 + 1,
          "reset advanced session epoch");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "reset detached engine handle");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 0,
          "sync after reset waits for new key");

    fill_input(&in, 2);
    in.wt = hunmin_session_wall_ms();
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "fresh seq-1 after reset");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 1,
          "sync binds fresh handle after reset");
    CHECK(hunmin_suggestion_select(s, seq, 20) == 0, "select fresh pending");
    CHECK(hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                   10, 20, NULL) == 0, "settle fresh kept");
    CHECK(HUNMIN_SUGGESTION_HOOK_INGEST() == 1, "ingest fresh seq-1");
    CHECK(state_exists(), "fresh seq-1 round not skipped as consumed");

    CHECK(hunmin_suggestion_frontend_set_enabled(0) == 0, "disable settles");
    CHECK(!file_exists("suggestion-key") ? 0 : 1, "disable keeps key file");
    CHECK(file_exists("suggestion-ring"), "disable keeps ring file");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "disable detached engine handle");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 0,
          "sync disabled returns 0");
    CHECK(hunmin_suggestion_frontend_set_enabled(1) == 0, "re-enable");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 1,
          "re-enable sync reloads existing key");

    HUNMIN_SUGGESTION_HOOK_SHUTDOWN();
    CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"),
          "shutdown keeps key/ring files");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "shutdown freed engine handle");
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    cleanup();
}
#endif

int main(void) {
    reset_env();
    /* Runtime switch OFF: no key/ring/state/timer, timer tick no-op. */
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_set_secure(0);
    CHECK(!hunmin_suggestion_frontend_enabled(), "runtime OFF reports disabled");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
          "OFF created no key/ring");
    CHECK(hunmin_suggestion_frontend_timer_tick() == 0, "OFF timer tick suppressed");
    {
        hunmin_suggestion_input in;
        fill_input(&in, 1);
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(hunmin_suggestion_frontend_session(), &in, &seq) == 0 &&
                  seq == 0, "OFF write is a no-op");
    }
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
          "OFF still created no key/ring");
    CHECK(HUNMIN_SUGGESTION_FRONTEND_TIMER_MS == 15000, "15 s timer constant");

    /* Enabled: selected-uncommitted settle on secure entry preserves sd and
     * triggers ingest; secure suppresses writes/timer; leave resumes. */
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_set_secure(0);
    hunmin_suggestion_session *s = hunmin_suggestion_frontend_session();
    CHECK(s && hunmin_suggestion_frontend_enabled(), "enabled session");
    cap c;
    memset(&c, 0, sizeof c);
    hunmin_suggestion_engine_sink sink = {&c, sink_cb};
    hunmin_suggestion_frontend_set_sink(&sink);
    hunmin_suggestion_input in;
    fill_input(&in, 1);
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1, "write pending");
    CHECK(hunmin_suggestion_select(s, seq, 50) == 0, "select pending");
    hunmin_suggestion_frontend_set_secure(1);
    CHECK(c.calls == 1 && c.records == 1 && strcmp(c.ocs[0], "unknown") == 0,
          "secure entry settled selected unknown and ingested");
    {
        uint8_t key[32];
        suggestion_ring_header h;
        uint8_t kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        suggestion_ring_file rf;
        CHECK(suggestion_key_load(g_dir, key) == 0, "load hook key");
        suggestion_key_id(key, kid);
        CHECK(suggestion_ring_file_open(g_dir, 0, &rf) == 0, "open hook ring");
        suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot);
        suggestion_ring_file_close(&rf);
        hunmin_suggestion_record rec;
        CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 0,
              "ingested slot zeroed after state sink accepted");
        (void)h;
    }
    CHECK(hunmin_suggestion_frontend_timer_tick() == 0, "secure timer suppressed");
    fill_input(&in, 2);
    uint64_t seq2 = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq2) == 0 && seq2 == 0,
          "secure write suppressed");
    hunmin_suggestion_frontend_set_secure(0);
    CHECK(hunmin_suggestion_write(s, &in, &seq2) == 0 && seq2 == 2,
          "write resumes after secure field");
    CHECK(hunmin_suggestion_select(s, seq2, 20) == 0, "select after secure field");
    CHECK(hunmin_suggestion_settle(s, seq2, HUNMIN_SUGGESTION_OUTCOME_KEPT, 100, 20,
                              NULL) == 0, "settle kept");
    CHECK(hunmin_suggestion_frontend_timer_tick() == 1, "timer tick ingests when enabled");
    CHECK(c.calls == 2 && c.records == 2 && strcmp(c.ocs[1], "kept") == 0,
          "timer tick delivered kept round");

    /* Explicit ingest trigger attempts once a sink exists. */
    CHECK(hunmin_suggestion_frontend_ingest() == 1, "explicit ingest attempted");
    /* Shutdown without a sink settles pending suggestions unknown (selected keeps
     * sd; never kept) and leaves the final records for the next session. */
    hunmin_suggestion_frontend_set_sink(NULL);
    fill_input(&in, 3);
    uint64_t seq3 = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq3) == 0 && seq3 == 3,
          "write selected pending round");
    CHECK(hunmin_suggestion_select(s, seq3, 20) == 0, "select pending round");
    fill_input(&in, 4);
    uint64_t seq4 = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq4) == 0 && seq4 == 4,
          "write unselected pending round (settles seq3 unknown)");
    CHECK(hunmin_suggestion_frontend_timer_tick() == 0, "no sink means timer no-op");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_session *s2 = hunmin_suggestion_session_new(g_dir, 1);
    cap c2;
    memset(&c2, 0, sizeof c2);
    hunmin_suggestion_engine_sink sink2 = {&c2, sink_cb};
    CHECK(hunmin_suggestion_ingest(s2, &sink2) == 0 && c2.calls == 2 &&
              c2.records == 2,
          "shutdown-settled pending rounds ingested by next session: %d/%d",
          c2.calls, c2.records);
    int saw_kept = 0, saw_unknown = 0;
    for (int i = 0; i < c2.records && i < 4; i++) {
        if (strcmp(c2.ocs[i], "kept") == 0) saw_kept = 1;
        if (strcmp(c2.ocs[i], "unknown") == 0) saw_unknown = 1;
    }
    CHECK(!saw_kept && saw_unknown,
          "shutdown settled selected and unselected unknown (never kept)");
    hunmin_suggestion_session_free(s2);
    hunmin_suggestion_frontend_shutdown();
#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
    test_engine_sink_lifecycle();
#endif
    cleanup();
    if (fails) {
        fprintf(stderr, "suggestion-hook-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-hook-test: ok\n");
    return 0;
}
