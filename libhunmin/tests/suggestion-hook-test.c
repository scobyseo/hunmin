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
#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
#include "candidate_frontend.h"
#include "suggestion_key.h"
#include "hunmin.h"
#endif

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static char g_base[1024];
static char g_dir[1024];
#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
static char g_last_mv[49];
#endif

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
static void remove_file_in_dir(const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    remove(p);
}
#endif

static int state_exists_for_default(void) {
    return file_exists("suggestion-state-a") || file_exists("suggestion-state-b");
}

static void test_opt_in_reset_truth_table(void) {
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_set_opt_in(0);
    CHECK(!hunmin_suggestion_frontend_enabled(), "unset env + stored0 is OFF");
    hunmin_suggestion_frontend_set_opt_in(1);
    CHECK(hunmin_suggestion_frontend_enabled(), "unset env + stored1 is ON");
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    hunmin_suggestion_frontend_set_opt_in(1);
    CHECK(!hunmin_suggestion_frontend_enabled(), "env=0 forces OFF over stored1");
    CHECK(hunmin_suggestion_frontend_bind_engine_sink("fixture/1") == 0,
          "bind while OFF records desired only");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "bind while OFF creates no engine handle");
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(0);
    CHECK(hunmin_suggestion_frontend_enabled(), "env=1 forces ON over stored0");
    hunmin_suggestion_session *s = hunmin_suggestion_frontend_session();
    hunmin_suggestion_input in;
    fill_input(&in, 71);
    in.wt = hunmin_session_wall_ms();
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "truth table write creates files");
    CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"),
          "truth table key/ring exist");
    CHECK(hunmin_suggestion_frontend_reset_files_only() == 0,
          "reset_files_only succeeds");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring") &&
              !state_exists_for_default(), "reset_files_only deleted files");
    hunmin_suggestion_frontend_shutdown();
    cleanup();

    /* Reset works while OFF and while secure. */
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_start();
    s = hunmin_suggestion_frontend_session();
    fill_input(&in, 72);
    in.wt = hunmin_session_wall_ms();
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "OFF reset seed write");
    hunmin_suggestion_frontend_shutdown();
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    hunmin_suggestion_frontend_start();
    HUNMIN_SUGGESTION_HOOK_RESET();
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
          "reset while OFF deletes files");
    hunmin_suggestion_frontend_shutdown();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_start();
    s = hunmin_suggestion_frontend_session();
    fill_input(&in, 73);
    in.wt = hunmin_session_wall_ms();
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "secure reset seed write");
    hunmin_suggestion_frontend_set_secure(1);
    HUNMIN_SUGGESTION_HOOK_RESET();
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
          "reset while secure deletes files");
    hunmin_suggestion_frontend_set_secure(0);
    hunmin_suggestion_frontend_shutdown();
    cleanup();
}

#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
static uint64_t state_header_version(const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    uint8_t h[32];
    size_t got = fread(h, 1, sizeof h, f);
    fclose(f);
    if (got < 24) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)h[16 + i] << (8 * i);
    return v;
}
static uint64_t state_version_max(void) {
    uint64_t a = state_header_version("suggestion-state-a");
    uint64_t b = state_header_version("suggestion-state-b");
    return a > b ? a : b;
}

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
    /* Fixture first: libhunmin/data now carries the committed candidate
     * artifact, which would otherwise shadow the synthetic fixture. */
    hunmin_ctx *c = hunmin_ctx_new((const char *[]){"libhunmin/tests/fixtures/candidate",
        "libhunmin/data"}, 2);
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

    /* Keys-only flush through the hook with no ring file: sync before flush
     * and the engine sink flush_state must commit live keys anyway. */
    cleanup();
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_shutdown();
    CHECK(hunmin_suggestion_frontend_bind_engine_sink("fixture/1") == 0,
          "flush-noring bind");
    s = hunmin_suggestion_frontend_session();
    fill_input(&in, 9);
    in.wt = hunmin_session_wall_ms();
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "flush-noring creates key+ring");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 1,
          "flush-noring sync binds");
    hunmin_suggestion_ingest_state *h2 = hunmin_suggestion_frontend_ingest_handle();
    CHECK(h2 != NULL, "flush-noring handle");
    CHECK(hunmin_suggestion_ingest_prepare_layout(h2, "dubeolsik") == 0 &&
              hunmin_suggestion_ingest_live_key(h2, "dubeolsik", 'q') == 0,
          "flush-noring queues live key");
    remove_file_in_dir("suggestion-ring");
    CHECK(!file_exists("suggestion-ring"), "flush-noring ring removed");
    uint64_t v_before = state_version_max();
    CHECK(hunmin_suggestion_frontend_flush_state() == 0,
          "hook flush_state succeeds with no ring");
    CHECK(state_version_max() > v_before,
          "keys-only hook flush committed a snapshot (%llu -> %llu)",
          (unsigned long long)v_before,
          (unsigned long long)state_version_max());
    hunmin_suggestion_frontend_set_enabled(0);
    hunmin_suggestion_frontend_shutdown();
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    cleanup();
}
#endif

#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
typedef struct FrontHost {
    hunmin_candidate_frontend *cf;
    hunmin_buffered_preedit *layer;
    char delivered[256];
    int window_open;
} FrontHost;

static void front_deliver(void *u, const char *text) {
    FrontHost *h = (FrontHost *)u;
    snprintf(h->delivered + strlen(h->delivered),
             sizeof h->delivered - strlen(h->delivered), "%s", text ? text : "");
}
static void front_window(void *u, int open) { ((FrontHost *)u)->window_open = open; }
static int front_active(void *u) { (void)u; return 0; }
static int front_commit_row(void *u, int row) { (void)u; (void)row; return 0; }
static int front_step(void *u, int dir) { (void)u; (void)dir; return 0; }
static void front_finish(void *u) { (void)u; }
static void front_close(void *u) { (void)u; }
static int front_open(void *u) { (void)u; return 0; }

static void front_feed_key(hunmin_candidate_frontend *cf,
                           hunmin_buffered_preedit *l, char ch) {
    hunmin_candidate_frontend_hide_view(cf);
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    (void)hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)ch, 0,
                                              &out);
    const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
    int ended = (!tw || !*tw);
    char raw[256];
    snprintf(raw, sizeof raw, "%s", out.commit ? out.commit : "");
    const char *observed = ended ? (raw[0] ? raw : "") : tw;
    hunmin_candidate_frontend_after_feed(cf, observed, ended, 0);
}

static uint64_t latest_ring_seq(void) {
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    if (suggestion_key_load(g_dir, key) != 0) return 0;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(g_dir, 0, &rf) != 0) return 0;
    uint64_t best = 0;
    for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull,
                                         slot, sizeof slot) != 0)
            break;
        hunmin_suggestion_record_v2 rec;
        if (suggestion_ring_slot_decode_any(slot, i, kid, &rec) == 1 &&
            rec.v1.seq >= best) {
            best = rec.v1.seq;
            snprintf(g_last_mv, sizeof g_last_mv, "%s", rec.v1.mv);
        }
    }
    suggestion_ring_file_close(&rf);
    return best;
}

static uint64_t ring_write_seq(void) {
    uint8_t key[32], kid[8];
    if (suggestion_key_load(g_dir, key) != 0) return 0;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(g_dir, 0, &rf) != 0) return 0;
    suggestion_ring_header h;
    int pos = -1, recov = 0;
    uint64_t seq = suggestion_ring_load(&rf, kid, &h, &pos, &recov) == 0
                       ? h.write_seq : 0;
    suggestion_ring_file_close(&rf);
    return seq;
}

static void test_frontend_production_wiring(void) {
    /* OFF: preparation/typing/live-key/timer create no files/handle/state. */
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    hunmin_suggestion_frontend_shutdown();
    hunmin_ctx *ctx = hunmin_ctx_new((const char *[]){"libhunmin/tests/fixtures/candidate",
                                                      "libhunmin/data"}, 2);
    CHECK(ctx != NULL, "wiring ctx");
    if (!ctx) return;
    hunmin_buffered_preedit *l =
        hunmin_buffered_preedit_new(ctx, "sin3-p2-basic", "us-qwerty",
                                    HUNMIN_COMMIT_AT_BOUNDARY);
    CHECK(l != NULL, "wiring layer");
    FrontHost host;
    memset(&host, 0, sizeof host);
    host.layer = l;
    hunmin_candidate_host ch = {&host, front_deliver, front_window, front_active,
        front_commit_row, front_step, front_finish, front_close, front_open, 10,
        0, 0, 0};
    hunmin_candidate_frontend *cf = hunmin_candidate_frontend_new("fcitx5", &ch);
    host.cf = cf;
    hunmin_candidate_frontend_bind_layer(cf, l);
    hunmin_candidate_frontend_set_latin_layout(cf, "us-qwerty");
    hunmin_candidate_frontend_configure(cf, 1, 2, 0, 1);
    CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "OFF prepare still presents");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "OFF exposes no engine handle");
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    hunmin_candidate_frontend_live_key(cf, 'k');
    CHECK(hunmin_suggestion_frontend_timer_tick() == 0, "OFF timer no-op");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring") &&
              !state_exists(), "OFF production glue creates no files/state");
    hunmin_candidate_frontend_free(cf);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
    cleanup();

    /* Enabled keyless startup: bind/sync/keyless pending attach, first write
     * creates key, prepare/attach provider, base mv, selection/boundary/mode/
     * focus/secure triggers, live-key and timer. */
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_shutdown();
    ctx = hunmin_ctx_new((const char *[]){"libhunmin/tests/fixtures/candidate",
                                          "libhunmin/data"}, 2);
    CHECK(ctx != NULL, "enabled wiring ctx");
    l = hunmin_buffered_preedit_new(ctx, "sin3-p2-basic", "us-qwerty",
                                    HUNMIN_COMMIT_AT_BOUNDARY);
    memset(&host, 0, sizeof host);
    host.layer = l;
    cf = hunmin_candidate_frontend_new("fcitx5", &ch);
    host.cf = cf;
    hunmin_candidate_frontend_bind_layer(cf, l);
    hunmin_candidate_frontend_set_latin_layout(cf, "us-qwerty");
    hunmin_candidate_frontend_configure(cf, 1, 2, 0, 1);
    CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "enabled prepare");
    CHECK(hunmin_suggestion_frontend_ingest_handle() != NULL,
          "enabled startup binds the engine sink while keyless");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring") &&
              !state_exists(), "keyless enabled startup creates no files");
    CHECK(strstr(hunmin_buffered_preedit_candidate_model_version(l),
                 "/fe25-personal/") == NULL,
          "keyless pending layer stays public-only");

    g_last_mv[0] = 0;
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    uint64_t seq = latest_ring_seq();
    CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"),
          "first non-secure write creates key/ring");
    CHECK(seq > 0 && strcmp(g_last_mv, "fixture/1") == 0,
          "record mv is base model (seq=%llu got '%s')",
          (unsigned long long)seq, g_last_mv);
    CHECK(strstr(hunmin_buffered_preedit_candidate_model_version(l),
                 "/fe25-personal/1") != NULL,
          "sync after first write publishes provider on attached layer");

    /* live-key queues without file I/O; selection trigger ingests and writes
     * the engine state snapshot. */
    CHECK(seq > 0, "pending round seq");
    hunmin_candidate_frontend_live_key(cf, 'k');
    hunmin_candidate_frontend_live_key(cf, 'f');
    CHECK(hunmin_candidate_frontend_select_row(cf, 0) == 1,
          "select row triggers kept settlement");
    CHECK(state_exists(), "selection trigger wrote engine state snapshot");
    CHECK(hunmin_suggestion_frontend_timer_tick() == 1,
          "enabled timer tick attempts ingest when key exists");

    /* Word-boundary (after_feed word_ended), mode-switch and focus triggers. */
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    seq = latest_ring_seq();
    hunmin_suggestion_session *s = hunmin_suggestion_frontend_session();
    CHECK(seq > 0 && s, "boundary round");
    CHECK(hunmin_suggestion_select(s, seq, 10) == 0 &&
              hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                       10, 10, NULL) == 0,
          "settle boundary round");
    uint64_t v0 = state_version_max();
    hunmin_candidate_frontend_after_feed(cf, "", 1, 0);
    CHECK(state_version_max() > v0, "word-end after_feed trigger ingested");

    hunmin_buffered_preedit_reset(l);
    hunmin_candidate_frontend_reset_local(cf);
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    seq = latest_ring_seq();
    CHECK(seq > 0 &&
              hunmin_suggestion_select(s, seq, 10) == 0 &&
              hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                       10, 10, NULL) == 0,
          "settle mode round");
    v0 = state_version_max();
    hunmin_candidate_frontend_language_switched(cf);
    CHECK(state_version_max() > v0, "mode-switch trigger ingested");

    hunmin_buffered_preedit_reset(l);
    hunmin_candidate_frontend_reset_local(cf);
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    seq = latest_ring_seq();
    CHECK(seq > 0 &&
              hunmin_suggestion_select(s, seq, 10) == 0 &&
              hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                       10, 10, NULL) == 0,
          "settle focus round");
    v0 = state_version_max();
    const char *observed = hunmin_buffered_preedit_candidate_typed_word(l);
    hunmin_candidate_frontend_focus_clear(cf, observed);
    CHECK(state_version_max() > v0, "focus trigger ingested");

    /* Secure entry: hook settles/ingests earlier rounds, then suppresses
     * writes, timer ticks, live-key and file creation. */
    hunmin_buffered_preedit_reset(l);
    hunmin_candidate_frontend_reset_local(cf);
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    seq = latest_ring_seq();
    CHECK(seq > 0 &&
              hunmin_suggestion_select(s, seq, 10) == 0 &&
              hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                       10, 10, NULL) == 0,
          "settle before secure");
    v0 = state_version_max();
    uint64_t w0 = ring_write_seq();
    hunmin_suggestion_frontend_set_secure(1);
    CHECK(state_version_max() > v0, "secure entry ingested settled round");
    w0 = ring_write_seq();
    uint64_t v_secure = state_version_max();
    hunmin_buffered_preedit_reset(l);
    hunmin_candidate_frontend_reset_local(cf);
    front_feed_key(cf, l, 'k');
    front_feed_key(cf, l, 'f');
    hunmin_candidate_frontend_live_key(cf, 'k');
    (void)hunmin_suggestion_frontend_timer_tick();
    CHECK(ring_write_seq() == w0, "secure writes no ring record");
    CHECK(state_version_max() == v_secure, "secure writes no state");
    hunmin_suggestion_frontend_set_secure(0);

    /* Disable/OFF detaches provider and leaves files; no further files. */
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    CHECK(hunmin_candidate_process_set_opt_in(0) == 0, "live OFF");
    CHECK(strstr(hunmin_buffered_preedit_candidate_model_version(l),
                 "/fe25-personal/") == NULL,
          "OFF detaches provider overlay");
    CHECK(!file_exists("suggestion-key") ? 0 : 1, "OFF keeps existing key file");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "OFF frees/detaches engine handle");

    hunmin_candidate_frontend_free(cf);
    hunmin_buffered_preedit_free(l);
    hunmin_ctx_free(ctx);
    hunmin_suggestion_frontend_shutdown();
    cleanup();
}
#endif

#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
static void test_unbound_capture_mode(void);
#endif

int main(void) {
    reset_env();
    /* Runtime switch OFF: no key/ring/state/timer, timer tick no-op. */
    set_env("HUNMIN_SUGGESTION_ENABLED", "0");
    hunmin_suggestion_frontend_shutdown();
    hunmin_suggestion_frontend_start();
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
    hunmin_suggestion_frontend_start();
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
    /* Shutdown is terminal: no accessor resurrects a session until an explicit
     * start/config apply; a new start creates a fresh session. */
    hunmin_suggestion_frontend_set_secure(0);
    CHECK(hunmin_suggestion_frontend_session() == NULL,
          "shutdown guard: session accessor must not resurrect");
    CHECK(!hunmin_suggestion_frontend_enabled(), "shutdown reports disabled");
    CHECK(hunmin_suggestion_frontend_timer_tick() == 0, "shutdown timer is a no-op");
    CHECK(hunmin_suggestion_frontend_reset() == -1, "shutdown reset needs a live process");
    hunmin_suggestion_frontend_start();
    CHECK(hunmin_suggestion_frontend_enabled(), "explicit start resumes a fresh process session");
    hunmin_suggestion_frontend_shutdown();
    test_opt_in_reset_truth_table();
#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
    test_engine_sink_lifecycle();
    test_frontend_production_wiring();
    test_unbound_capture_mode();
#endif
    cleanup();
    if (fails) {
        fprintf(stderr, "suggestion-hook-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-hook-test: ok\n");
    return 0;
}

#ifdef HUNMIN_SUGGESTION_ENGINE_TEST
static void test_unbound_capture_mode(void) {
    reset_env();
    set_env("HUNMIN_SUGGESTION_ENABLED", "1");
    set_env("HUNMIN_SUGGESTION_INGEST", "0");
    hunmin_suggestion_frontend_shutdown();
    CHECK(hunmin_suggestion_frontend_bind_engine_sink("fixture/1") == 0,
          "unbound bind returns 0");
    CHECK(hunmin_suggestion_frontend_ingest_handle() == NULL,
          "unbound mode exposes no engine handle");
    hunmin_suggestion_session *s = hunmin_suggestion_frontend_session();
    CHECK(s != NULL, "unbound mode keeps the writer session");
    hunmin_suggestion_input in;
    fill_input(&in, 41);
    in.wt = hunmin_session_wall_ms();
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "unbound mode writes the ring");
    CHECK(hunmin_suggestion_select(s, seq, 30) == 0 &&
              hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                       10, 30, NULL) == 0,
          "unbound mode settles the round");
    CHECK(hunmin_suggestion_frontend_sync_engine_sink() == 0,
          "unbound mode sync stays unbound");
    CHECK(HUNMIN_SUGGESTION_HOOK_INGEST() == 0,
          "unbound mode trigger does not ingest");
    CHECK(hunmin_suggestion_frontend_timer_tick() == 0,
          "unbound mode timer is a no-op");
    CHECK(!state_exists_for_default(), "unbound mode writes no state snapshot");
    CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"),
          "unbound mode keeps key and ring files");
    hunmin_suggestion_frontend_shutdown();
    set_env("HUNMIN_SUGGESTION_INGEST", "");
    cleanup();
}
#endif
