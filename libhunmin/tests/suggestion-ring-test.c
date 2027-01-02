/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion-ring-test.c - ring/key/lock/crash/opt-out behaviour of the shared C
 * writer (FE25 / #428, design §2-§4).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <process.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "suggestion.h"
#include "hunmin_session.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static unsigned long g_counter;
static char g_dirs[32][1024];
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
    snprintf(buf, sizeof buf, "%s/hunmin-suggestion-test-%lu-%lu-%d", tmp_base(),
             (unsigned long)g_counter++, (unsigned long)time(NULL), pid);
    mkdir_one(buf);
    if (g_ndirs < 32) snprintf(g_dirs[g_ndirs++], 1024, "%s", buf);
    return buf;
}

static void cleanup_dirs(void) {
    static const char *names[] = {
        "suggestion-key", "suggestion-ring", "suggestion.lock", "suggestion-state-a",
        "suggestion-state-b", "suggestion-key.deleted", "suggestion-key.tmp"
    };
    for (int i = 0; i < g_ndirs; i++) {
        for (size_t j = 0; j < sizeof names / sizeof names[0]; j++)
            remove_file_in(g_dirs[i], names[j]);
        rmdir_one(g_dirs[i]);
    }
}

static void fill_input(hunmin_suggestion_input *in) {
    memset(in, 0, sizeof *in);
    in->s = "2026-12-20T12:00:00Z";
    in->wt = hunmin_session_wall_ms();
    in->t = 100;
    in->lat = 800;
    in->mv = "rules-1";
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
    in->gm = 0;
    in->fm = 0;
    in->fq = 0;
    in->mr = 0xFFFFFFFFu;
    in->cx = 0;
    in->ec = 0;
    in->kf = 0;
    in->kr = 0xFFFFFFFFu;
    in->sc = 0;
    in->rk = 0;
    in->on = 1;
    in->sid = 1;
    in->shown = 1;
    in->suggested_word = "\xEC\x95\x88\xEB\x85\x95"; /* 안녕, synthetic */
    in->typed_word = "\xEC\x95\x88\xEB\x85\x95";
}

typedef struct capture {
    int calls;
    int records;
    hunmin_suggestion_record last[8];
} capture;

static int capture_sink(void *user, const hunmin_suggestion_record *recs, int n) {
    capture *c = (capture *)user;
    c->calls++;
    c->records += n;
    for (int i = 0; i < n && i < 8; i++) c->last[i] = recs[i];
    return 0;
}

static int capture_sink_v2(void *user, const hunmin_suggestion_record_v2 *recs,
                           int n) {
    capture *c = (capture *)user;
    c->calls++;
    c->records += n;
    for (int i = 0; i < n && i < 8; i++) c->last[i] = recs[i].v1;
    return 0;
}

typedef struct capture_all {
    int calls;
    int n;
    char oc[16][16];
    int has_sd[16];
    uint64_t sd[16];
} capture_all;

static int capture_all_sink(void *user, const hunmin_suggestion_record *recs,
                            int n) {
    capture_all *c = (capture_all *)user;
    c->calls++;
    for (int i = 0; i < n && c->n < 16; i++) {
        snprintf(c->oc[c->n], sizeof c->oc[0], "%s", recs[i].oc);
        c->has_sd[c->n] = recs[i].has_sd;
        c->sd[c->n] = recs[i].sd;
        c->n++;
    }
    return 0;
}

static int reject_second_sink(void *user, const hunmin_suggestion_record *recs,
                              int n) {
    capture *c = (capture *)user;
    c->calls++;
    c->records += n;
    for (int i = 0; i < n && i < 8; i++) c->last[i] = recs[i];
    return c->calls == 2 ? 7 : 0;
}

static int file_size(const char *dir, const char *name) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fclose(f);
    return (int)sz;
}

static int read_header(const char *dir, const uint8_t key[32],
                       suggestion_ring_header *out, int *pos_out) {
    char p[2048];
    snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) return -1;
    uint8_t kid[8];
    suggestion_key_id(key, kid);
    int pos = -1, recov = 0;
    int rc = suggestion_ring_load(&rf, kid, out, &pos, &recov);
    if (pos_out) *pos_out = pos;
    suggestion_ring_file_close(&rf);
    return rc;
}

static int read_slot_ring(const char *dir, uint64_t seq,
                          hunmin_suggestion_record_v2 *out) {
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    if (suggestion_key_load(dir, key) != 0) return 0;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) return 0;
    int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
    int ok = suggestion_ring_file_read_at(
                 &rf, 256ull + (uint64_t)index * 1024ull, slot, sizeof slot) == 0;
    suggestion_ring_file_close(&rf);
    return ok && suggestion_ring_slot_decode_any(slot, index, kid, out) == 1;
}

static void test_opt_out_and_secure_no_files(void) {
    char d1[1024], d2[1024];
    snprintf(d1, sizeof d1, "%s/hunmin-off-none-%lu", tmp_base(),
             (unsigned long)g_counter++);
    mkdir_one(d1); rmdir_one(d1); /* path must not exist */
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(d1, 0);
    hunmin_suggestion_input in;
    fill_input(&in);
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 0,
          "disabled write must be a no-op");
    CHECK(hunmin_suggestion_ingest(s, NULL) == 0, "disabled ingest");
    CHECK(file_size(d1, HUNMIN_SUGGESTION_KEY_FILE) < 0,
          "disabled session must create no key");
    hunmin_suggestion_session_free(s);

    snprintf(d2, sizeof d2, "%s/hunmin-off-sec-%lu", tmp_base(),
             (unsigned long)g_counter++);
    mkdir_one(d2); rmdir_one(d2);
    s = hunmin_suggestion_session_new(d2, 1);
    hunmin_suggestion_session_set_secure(s, 1);
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 0,
          "secure write must be a no-op");
    CHECK(hunmin_suggestion_ingest(s, NULL) == 0, "secure ingest no-op");
    CHECK(file_size(d2, HUNMIN_SUGGESTION_KEY_FILE) < 0,
          "secure field must create no key/file");
    hunmin_suggestion_session_free(s);
}

static void test_lifecycle_and_rounds(void) {
    const char *dir = new_dir();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
    hunmin_suggestion_input in;
    fill_input(&in);
    in.sid = 10;
    uint64_t seq = 0;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1, "write pending");
    CHECK(file_size(dir, HUNMIN_SUGGESTION_KEY_FILE) == 32, "key is 32 bytes");
    CHECK(file_size(dir, HUNMIN_SUGGESTION_RING_FILE) == SUGGESTION_RING_FILE_BYTES,
          "ring is fixed size");
#if !defined(_WIN32)
    {
        struct stat st;
        char p[2048];
        CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700,
              "private dir mode 0700, got %o", st.st_mode & 0777);
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_KEY_FILE);
        CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600,
              "key file mode 0600, got %o", st.st_mode & 0777);
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
        CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600,
              "ring file mode 0600, got %o", st.st_mode & 0777);
    }
#endif

    capture cap;
    memset(&cap, 0, sizeof cap);
    hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest pending");
    CHECK(cap.calls == 0, "pending round must not ingest");
    CHECK(hunmin_suggestion_select(s, seq, 50) == 0, "select pending");
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest selected-uncommitted");
    CHECK(cap.calls == 0, "selected-uncommitted still pending");
    CHECK(hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_KEPT, 200, 50,
                              NULL) == 0,
          "kept at boundary");
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest kept");
    CHECK(cap.calls == 1 && cap.records == 1, "kept round ingested once");
    CHECK(strcmp(cap.last[0].oc, "kept") == 0 &&
              cap.last[0].dt == 200 && cap.last[0].sd == 50,
          "kept dt/sd preserved");
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0 && cap.calls == 1,
          "second ingest sees nothing");
    CHECK(hunmin_suggestion_settle(s, seq, HUNMIN_SUGGESTION_OUTCOME_BACKSPACE_UNDONE,
                              10, 50, NULL) == 1,
          "stale settle rejected");
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0 && cap.calls == 1,
          "stale settle did not re-add the record");

    /* multi-candidate: not-chosen settled at selection; whole round waits
     * for the selected-uncommitted member */
    hunmin_suggestion_input a, b;
    fill_input(&a);
    fill_input(&b);
    a.sid = 11; a.rk = 0; a.on = 2; a.t = 300;
    b.sid = 11; b.rk = 1; b.on = 2; b.t = 300;
    uint64_t sa = 0, sb = 0;
    CHECK(hunmin_suggestion_write(s, &a, &sa) == 0, "write candidate a");
    CHECK(hunmin_suggestion_write(s, &b, &sb) == 0, "write candidate b");
    CHECK(hunmin_suggestion_select(s, sa, 20) == 0, "select a");
    CHECK(hunmin_suggestion_settle(s, sb, HUNMIN_SUGGESTION_OUTCOME_NOT_CHOSEN, 20,
                              UINT64_MAX, NULL) == 1,
          "select already settled other member not-chosen");
    /* verify b's slot is not-chosen before the round completes */
    {
        uint8_t keyb[32], kidb[10], sl[SUGGESTION_RING_SLOT_BYTES];
        suggestion_ring_file rfb;
        suggestion_ring_header hb;
        CHECK(suggestion_key_load(dir, keyb) == 0, "key b");
        suggestion_key_id(keyb, kidb);
        CHECK(suggestion_ring_file_open(dir, 0, &rfb) == 0, "open ring b");
        suggestion_ring_file_read_at(&rfb,
            256ull + (uint64_t)((sb - 1) % SUGGESTION_RING_SLOTS) * 1024ull, sl,
            sizeof sl);
        suggestion_ring_file_close(&rfb);
        hunmin_suggestion_record rb;
        CHECK(suggestion_ring_slot_decode(sl, (int)((sb - 1) % SUGGESTION_RING_SLOTS),
                                     kidb, &rb) == 1 &&
                  strcmp(rb.oc, "not-chosen") == 0,
              "other member became not-chosen at selection");
        (void)hb;
    }
    memset(&cap, 0, sizeof cap);
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest multi pending");
    CHECK(cap.calls == 0, "multi round waits for pending member");
    CHECK(hunmin_suggestion_settle(s, sa, HUNMIN_SUGGESTION_OUTCOME_KEPT, 120, 20,
                              NULL) == 0,
          "kept selects member a");
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest multi final");
    CHECK(cap.calls == 1 && cap.records == 2, "multi round has two records");
    int saw_kept = 0, saw_nc = 0;
    for (int i = 0; i < 2; i++) {
        if (strcmp(cap.last[i].oc, "kept") == 0) saw_kept = 1;
        if (strcmp(cap.last[i].oc, "not-chosen") == 0) saw_nc = 1;
    }
    CHECK(saw_kept && saw_nc, "round has kept + not-chosen");

    /* stale settle after final must not change the ring bytes */
    char ringpath[2048];
    snprintf(ringpath, sizeof ringpath, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
    FILE *f = fopen(ringpath, "rb");
    uint8_t *before = (uint8_t *)malloc(SUGGESTION_RING_FILE_BYTES);
    if (f) { size_t n = fread(before, 1, SUGGESTION_RING_FILE_BYTES, f); (void)n; fclose(f); }
    CHECK(hunmin_suggestion_settle(s, sa, HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 1,
                              UINT64_MAX, NULL) == 1,
          "stale settle after final");
    uint8_t *after = (uint8_t *)malloc(SUGGESTION_RING_FILE_BYTES);
    f = fopen(ringpath, "rb");
    if (f) { size_t n = fread(after, 1, SUGGESTION_RING_FILE_BYTES, f); (void)n; fclose(f); }
    CHECK(memcmp(before, after, SUGGESTION_RING_FILE_BYTES) == 0,
          "stale settle changed nothing");
    free(before); free(after);
    hunmin_suggestion_session_free(s);
}

static void test_boundary_secure_selected_and_transactions(void) {
    /* New sid boundary settles selected-uncommitted kept; explicit boundary
     * classifies unselected dismissed vs retyped from the final word. */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t a = 0, b = 0;
        CHECK(hunmin_suggestion_write(s, &in, &a) == 0, "write round a");
        CHECK(hunmin_suggestion_select(s, a, 30) == 0, "select round a");
        fill_input(&in);
        in.sid = 2;
        CHECK(hunmin_suggestion_write(s, &in, &b) == 0, "write new round boundary");
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        suggestion_ring_file rf;
        CHECK(suggestion_key_load(dir, key) == 0, "boundary key");
        suggestion_key_id(key, kid);
        CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "boundary ring");
        suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot);
        suggestion_ring_file_close(&rf);
        hunmin_suggestion_record rec;
        CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 1 &&
                  strcmp(rec.oc, "unknown") == 0 && rec.sd == 30,
              "previous selected round became unknown with sd preserved");
        /* Explicit boundary on the now-unselected pending round: same final
         * word => dismissed; a different final word => retyped. */
        CHECK(hunmin_suggestion_session_round_boundary(s, NULL) == 0,
              "boundary without final word");
        suggestion_ring_file_open(dir, 0, &rf);
        suggestion_ring_file_read_at(&rf, 256 + 1024, slot, sizeof slot);
        suggestion_ring_file_close(&rf);
        CHECK(suggestion_ring_slot_decode(slot, 1, kid, &rec) == 1 &&
                  strcmp(rec.oc, "unknown") == 0,
              "unobserved unselected boundary unknown");
        uint64_t c = 0;
        fill_input(&in);
        in.sid = 3;
        CHECK(hunmin_suggestion_write(s, &in, &c) == 0, "write round c");
        /* here in.typed_word is 안녕; same final word -> dismissed */
        CHECK(hunmin_suggestion_session_round_boundary(s, in.typed_word) == 0,
              "boundary same final word");
        suggestion_ring_file_open(dir, 0, &rf);
        suggestion_ring_file_read_at(&rf, 256 + 2 * 1024, slot, sizeof slot);
        suggestion_ring_file_close(&rf);
        CHECK(suggestion_ring_slot_decode(slot, 2, kid, &rec) == 1 &&
                  strcmp(rec.oc, "dismissed") == 0,
              "same final word is dismissed");
        uint64_t dseq = 0;
        fill_input(&in);
        in.sid = 4;
        CHECK(hunmin_suggestion_write(s, &in, &dseq) == 0, "write round d");
        CHECK(hunmin_suggestion_session_round_boundary(s, "\xEB\x8B\xA4\xB8\xB8") == 0,
              "boundary different final word");
        suggestion_ring_file_open(dir, 0, &rf);
        suggestion_ring_file_read_at(&rf, 256 + 3 * 1024, slot, sizeof slot);
        suggestion_ring_file_close(&rf);
        CHECK(suggestion_ring_slot_decode(slot, 3, kid, &rec) == 1 &&
                  strcmp(rec.oc, "retyped") == 0 && rec.has_fh,
              "different final word is retyped with fh");
        hunmin_suggestion_session_free(s);
    }
    /* Secure entry settles selected-uncommitted as unknown preserving sd and
     * ingests earlier settled rounds; NULL sink consumes nothing. */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t a = 0, b = 0;
        CHECK(hunmin_suggestion_write(s, &in, &a) == 0, "secure write a");
        CHECK(hunmin_suggestion_select(s, a, 20) == 0, "secure select a");
        CHECK(hunmin_suggestion_settle(s, a, HUNMIN_SUGGESTION_OUTCOME_KEPT, 100, 20,
                                  NULL) == 0, "secure settle a kept");
        fill_input(&in);
        in.sid = 2;
        CHECK(hunmin_suggestion_write(s, &in, &b) == 0, "secure write b");
        CHECK(hunmin_suggestion_select(s, b, 55) == 0, "secure select b");
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_session_enter_secure(s, &sink) == 0,
              "enter secure with sink");
        CHECK(cap.calls == 2 && cap.records == 2,
              "secure entry ingested earlier and settled selected round: %d/%d",
              cap.calls, cap.records);
        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        suggestion_ring_file rf;
        CHECK(suggestion_key_load(dir, key) == 0, "secure key");
        suggestion_key_id(key, kid);
        /* b was seq2 at slot1; its settled unknown was consumed by ingest, so
         * verify it through a fresh pending selected round instead. */
        hunmin_suggestion_session_leave_secure(s);
        fill_input(&in);
        in.sid = 3;
        uint64_t c = 0;
        CHECK(hunmin_suggestion_write(s, &in, &c) == 0, "secure write c");
        CHECK(hunmin_suggestion_select(s, c, 66) == 0, "secure select c");
        CHECK(hunmin_suggestion_session_enter_secure(s, NULL) == 0,
              "enter secure null sink");
        CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "secure ring read");
        suggestion_ring_file_read_at(&rf,
            256ull + (uint64_t)((c - 1) % SUGGESTION_RING_SLOTS) * 1024ull, slot,
            sizeof slot);
        suggestion_ring_file_close(&rf);
        hunmin_suggestion_record rec;
        CHECK(suggestion_ring_slot_decode(slot, (int)((c - 1) % SUGGESTION_RING_SLOTS),
                                     kid, &rec) == 1 &&
                  strcmp(rec.oc, "unknown") == 0 && rec.sd == 66,
              "selected-uncommitted became unknown with sd preserved");
        hunmin_suggestion_session_free(s);
    }
    /* Sink rejection is transactional; not-shown reaches no sink; NULL sink
     * leaves a final round for the next consumer. */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t a = 0, b = 0;
        CHECK(hunmin_suggestion_write(s, &in, &a) == 0, "txn write a");
        fill_input(&in);
        in.sid = 2;
        CHECK(hunmin_suggestion_write(s, &in, &b) == 0, "txn write b");
        /* a dismissed at new-sid boundary; settle b dismissed */
        CHECK(hunmin_suggestion_settle(s, b, HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 10,
                                  UINT64_MAX, NULL) == 0, "txn settle b");
        CHECK(hunmin_suggestion_ingest(s, NULL) == 0, "NULL sink no-op");
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_ingest(s, &sink) == 0 && cap.calls == 2 &&
                  cap.records == 2, "both final rounds delivered");
        /* reset for rejection test */
        hunmin_suggestion_session_free(s);
        const char *d2 = new_dir();
        s = hunmin_suggestion_session_new(d2, 1);
        fill_input(&in);
        in.sid = 10;
        uint64_t r1 = 0, r2 = 0;
        CHECK(hunmin_suggestion_write(s, &in, &r1) == 0, "rej write r1");
        fill_input(&in);
        in.sid = 11;
        CHECK(hunmin_suggestion_write(s, &in, &r2) == 0, "rej write r2");
        CHECK(hunmin_suggestion_settle(s, r2, HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 10,
                                  UINT64_MAX, NULL) == 0, "rej settle r2");
        capture rc2;
        memset(&rc2, 0, sizeof rc2);
        hunmin_suggestion_engine_sink rej = {&rc2, reject_second_sink};
        CHECK(hunmin_suggestion_ingest(s, &rej) == 7 && rc2.calls == 2,
              "second sink rejection returned");
        capture replay;
        memset(&replay, 0, sizeof replay);
        hunmin_suggestion_engine_sink sink2 = {&replay, capture_sink};
        CHECK(hunmin_suggestion_ingest(s, &sink2) == 0 && replay.calls == 2 &&
                  replay.records == 2,
              "rejected call consumed nothing; replay delivered both rounds");
        hunmin_suggestion_session_free(s);
    }
    /* not-shown does not reach sink */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        in.shown = 0;
        uint64_t ns = 0;
        CHECK(hunmin_suggestion_write(s, &in, &ns) == 0, "write not-shown");
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_ingest(s, &sink) == 0 && cap.calls == 0,
              "not-shown filtered from engine sink");
        hunmin_suggestion_session_free(s);
    }
}

static void test_overflow_expiry_torn(void) {
    /* overflow: fake header write_seq=512 so the next seq wraps onto slot 0 */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1, "overflow seed");
        uint8_t key[32];
        suggestion_ring_file rf;
        suggestion_ring_header h;
        int pos = -1, recov = 0;
        CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "open overflow ring");
        CHECK(suggestion_key_load(dir, key) == 0, "load key");
        uint8_t kid[8];
        suggestion_key_id(key, kid);
        CHECK(suggestion_ring_load(&rf, kid, &h, &pos, &recov) == 0, "load hdr");
        h.write_seq = SUGGESTION_RING_SLOTS;
        h.generation++;
        int npos = pos == 0 ? 1 : 0;
        CHECK(suggestion_ring_write_header(&rf, &h, npos, 1) == 0, "fake hdr");
        suggestion_ring_file_close(&rf);
        hunmin_suggestion_session_free(s);
        s = hunmin_suggestion_session_new(dir, 1);
        fill_input(&in);
        in.sid = 2;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == SUGGESTION_RING_SLOTS + 1,
              "write wraps to seq slots+1");
        CHECK(read_header(dir, key, &h, NULL) == 0, "read hdr after overflow");
        CHECK(h.write_seq == SUGGESTION_RING_SLOTS + 1 && h.dropped_overflow == 1 &&
                  h.ingest_seq == 1,
              "overflow counted %u ingest %llu", h.dropped_overflow,
              (unsigned long long)h.ingest_seq);
        hunmin_suggestion_session_free(s);
    }
    /* expiry of a pending record */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        in.wt = hunmin_session_wall_ms() - 2ull * 3600ull * 1000ull;
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "write expired");
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest expired");
        CHECK(cap.calls == 0, "expired record not ingested");
        uint8_t key[32];
        CHECK(suggestion_key_load(dir, key) == 0, "key");
        suggestion_ring_header h;
        CHECK(read_header(dir, key, &h, NULL) == 0, "expired hdr");
        CHECK(h.dropped_expired >= 1 && h.ingest_seq == 1,
              "expired counted %u ingest %llu", h.dropped_expired,
              (unsigned long long)h.ingest_seq);
        hunmin_suggestion_session_free(s);
    }
    /* torn slot ignored and counted */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "write torn");
        char p[2048];
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
        FILE *f = fopen(p, "r+b");
        CHECK(f != NULL, "open ring r+w");
        if (f) {
            fseek(f, 256 + 5, SEEK_SET);
            int c = fgetc(f);
            fseek(f, 256 + 5, SEEK_SET);
            fputc(c ^ 0x5A, f);
            fclose(f);
        }
        uint8_t key[32];
        CHECK(suggestion_key_load(dir, key) == 0, "key2");
        suggestion_ring_header h0, h1;
        CHECK(read_header(dir, key, &h0, NULL) == 0, "h0");
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_ingest(s, &sink) == 0, "ingest torn");
        CHECK(cap.calls == 0, "torn slot not ingested");
        CHECK(read_header(dir, key, &h1, NULL) == 0, "h1");
        CHECK(h1.dropped_corrupt > h0.dropped_corrupt, "torn counted");
        hunmin_suggestion_session_free(s);
    }
}

static void test_key_recovery_newer_schema_secure_enter_reset(void) {
    /* key missing/partial invalid: new key epoch discards ring/state */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "seed key epoch");
        uint8_t key1[32], kid1[8];
        CHECK(suggestion_key_load(dir, key1) == 0, "key1");
        suggestion_key_id(key1, kid1);
        /* create stale snapshots; missing key must discard them and the ring */
        char p[2048];
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_STATE_A);
        FILE *f = fopen(p, "wb"); if (f) { fputc(1, f); fclose(f); }
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_STATE_B);
        f = fopen(p, "wb"); if (f) { fputc(1, f); fclose(f); }
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_KEY_FILE);
        remove(p);
        hunmin_suggestion_session_free(s);
        s = hunmin_suggestion_session_new(dir, 1);
        fill_input(&in);
        in.sid = 2;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
              "fresh key epoch starts seq 1");
        uint8_t key2[32], kid2[8];
        CHECK(suggestion_key_load(dir, key2) == 0, "key2");
        suggestion_key_id(key2, kid2);
        CHECK(memcmp(kid1, kid2, 8) != 0, "new key differs");
        CHECK(file_size(dir, HUNMIN_SUGGESTION_STATE_A) < 0 &&
                  file_size(dir, HUNMIN_SUGGESTION_STATE_B) < 0,
              "stale snapshots discarded");
        suggestion_ring_header h;
        CHECK(read_header(dir, key2, &h, NULL) == 0 && h.write_seq == 1,
              "fresh ring write_seq 1");
        hunmin_suggestion_session_free(s);
        /* partial key file is invalid too */
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_KEY_FILE);
        f = fopen(p, "wb"); if (f) { fwrite("abcde", 1, 5, f); fclose(f); }
        s = hunmin_suggestion_session_new(dir, 1);
        fill_input(&in);
        in.sid = 3;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
              "partial key replaced fresh");
        uint8_t key3[32];
        CHECK(suggestion_key_load(dir, key3) == 0 &&
                  file_size(dir, HUNMIN_SUGGESTION_KEY_FILE) == 32,
              "valid 32-byte key after repair");
        hunmin_suggestion_session_free(s);
    }
    /* secure field entry settles pending unknown then suppresses */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        in.t = 100;
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "secure seed");
        CHECK(hunmin_suggestion_session_enter_secure(s, NULL) == 0, "enter secure");
        uint8_t key[32];
        CHECK(suggestion_key_load(dir, key) == 0, "secure key");
        suggestion_ring_header h;
        CHECK(read_header(dir, key, &h, NULL) == 0, "secure hdr");
        CHECK(h.write_seq == 1, "secure settled, no new record");
        suggestion_ring_file rf;
        uint8_t kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        suggestion_key_id(key, kid);
        suggestion_ring_file_open(dir, 0, &rf);
        suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot);
        suggestion_ring_file_close(&rf);
        hunmin_suggestion_record rec;
        CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 1 &&
                  strcmp(rec.oc, "unknown") == 0,
              "pending settled unknown on secure entry");
        uint64_t seq2 = 0;
        fill_input(&in);
        in.sid = 2;
        CHECK(hunmin_suggestion_write(s, &in, &seq2) == 0 && seq2 == 0,
              "write suppressed in secure field");
        hunmin_suggestion_session_leave_secure(s);
        CHECK(hunmin_suggestion_write(s, &in, &seq2) == 0 && seq2 == 2,
              "write resumes after secure field");
        hunmin_suggestion_session_free(s);
    }
    /* newer schema: leave untouched and disable */
    {
        const char *dir = new_dir();
        char p[2048];
        uint8_t testkey[32];
        for (int i = 0; i < 32; i++) testkey[i] = (uint8_t)(i * 3 + 1);
        uint8_t kid[8];
        suggestion_key_id(testkey, kid);
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_KEY_FILE);
        FILE *kf = fopen(p, "wb");
        if (kf) { fwrite(testkey, 1, 32, kf); fclose(kf); }
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
        uint8_t *img = (uint8_t *)calloc(1, SUGGESTION_RING_FILE_BYTES);
        suggestion_ring_header h;
        suggestion_ring_header_init(&h, kid);
        h.schema = 3; /* newer than current schema 2 */
        h.generation = 1;
        uint8_t hdr[128];
        suggestion_ring_header_encode(&h, hdr);
        memcpy(img, hdr, 128);
        memcpy(img + 128, hdr, 128);
        FILE *f = fopen(p, "wb");
        if (f) { fwrite(img, 1, SUGGESTION_RING_FILE_BYTES, f); fclose(f); }
        free(img);
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 1, "newer schema refused");
        uint8_t *after = (uint8_t *)calloc(1, SUGGESTION_RING_FILE_BYTES);
        f = fopen(p, "rb");
        if (f) { size_t n = fread(after, 1, SUGGESTION_RING_FILE_BYTES, f); (void)n; fclose(f); }
        CHECK(memcmp(after, hdr, 128) == 0, "newer header untouched");
        free(after);
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "newer schema writer disabled");
        CHECK(hunmin_suggestion_ingest(s, NULL) == 0, "newer schema ingest disabled");
        hunmin_suggestion_session_free(s);
    }
    /* reset deletes key+ring+snapshots and returns to base */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "reset seed");
        char p[2048];
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_STATE_A);
        FILE *f = fopen(p, "wb"); if (f) { fputc(1, f); fclose(f); }
        snprintf(p, sizeof p, "%s/%s", dir, HUNMIN_SUGGESTION_STATE_B);
        f = fopen(p, "wb"); if (f) { fputc(1, f); fclose(f); }
        CHECK(hunmin_suggestion_session_reset(s) == 0, "reset");
        CHECK(file_size(dir, HUNMIN_SUGGESTION_KEY_FILE) < 0 &&
                  file_size(dir, HUNMIN_SUGGESTION_RING_FILE) < 0 &&
                  file_size(dir, HUNMIN_SUGGESTION_STATE_A) < 0 &&
                  file_size(dir, HUNMIN_SUGGESTION_STATE_B) < 0,
              "reset removed key/ring/snapshots");
        CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
              "write after reset is fresh");
        hunmin_suggestion_session_free(s);
    }
}

static void test_selected_pending_lifecycle_and_retyped_domain(void) {
    /* Same-word RETYPED settle is rejected (prefix-domain th comparison) and
     * leaves the pending slot unchanged; round_boundary(same) writes dismissed
     * with no fh. */
    const char *dir = new_dir();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
    hunmin_suggestion_input in;
    fill_input(&in);
    uint64_t a = 0;
    CHECK(hunmin_suggestion_write(s, &in, &a) == 0, "domain write a");
    char ringpath[2048];
    snprintf(ringpath, sizeof ringpath, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
    FILE *f = fopen(ringpath, "rb");
    uint8_t before[SUGGESTION_RING_SLOT_BYTES];
    if (f) { size_t n = fread(before, 1, sizeof before, f); (void)n; fclose(f); }
    CHECK(hunmin_suggestion_settle(s, a, HUNMIN_SUGGESTION_OUTCOME_RETYPED, 10, UINT64_MAX,
                              in.typed_word) == -1,
          "retyped same word rejected in prefix domain");
    uint8_t after[SUGGESTION_RING_SLOT_BYTES];
    f = fopen(ringpath, "rb");
    if (f) { size_t n = fread(after, 1, sizeof after, f); (void)n; fclose(f); }
    CHECK(memcmp(before, after, sizeof before) == 0,
          "rejected retyped changed nothing");
    CHECK(hunmin_suggestion_session_round_boundary(s, in.typed_word) == 0,
          "boundary same word");
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    suggestion_ring_file rf;
    CHECK(suggestion_key_load(dir, key) == 0, "domain key");
    suggestion_key_id(key, kid);
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "domain ring");
    suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot);
    suggestion_ring_file_close(&rf);
    hunmin_suggestion_record rec;
    CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 1 &&
              strcmp(rec.oc, "dismissed") == 0 && !rec.has_fh,
          "same word boundary writes dismissed with no fh");
    /* Session end settles selected-uncommitted unknown preserving sd. */
    fill_input(&in);
    in.sid = 2;
    uint64_t b = 0;
    CHECK(hunmin_suggestion_write(s, &in, &b) == 0, "end write b");
    CHECK(hunmin_suggestion_select(s, b, 33) == 0, "end select b");
    CHECK(hunmin_suggestion_session_end(s, NULL) == 0, "session end");
    CHECK(suggestion_key_load(dir, key) == 0, "end key");
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "end ring");
    suggestion_ring_file_read_at(&rf,
        256ull + (uint64_t)((b - 1) % SUGGESTION_RING_SLOTS) * 1024ull, slot,
        sizeof slot);
    suggestion_ring_file_close(&rf);
    CHECK(suggestion_ring_slot_decode(slot, (int)((b - 1) % SUGGESTION_RING_SLOTS),
                                 kid, &rec) == 1 &&
              strcmp(rec.oc, "unknown") == 0 && rec.has_sd && rec.sd == 33,
          "session end selected unknown sd preserved");
    hunmin_suggestion_session_free(s);
}

static void test_timestamped_writer_and_epoch(void) {
    const char *dir = new_dir();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
    CHECK(hunmin_suggestion_session_epoch(s) == 1, "initial epoch 1");
    hunmin_suggestion_input in;
    fill_input(&in);
    {
        hunmin_suggestion_write_result bad = {7, 7, 7};
        CHECK(hunmin_suggestion_write_at(s, NULL, 0, 0, &bad) == -1 &&
                  bad.rc == -1, "write_at NULL input reports -1 in result");
        bad.rc = 7;
        CHECK(hunmin_suggestion_write_at(NULL, &in, 0, 0, &bad) == -1 &&
                  bad.rc == -1, "write_at NULL session reports -1 in result");
    }
    in.sid = 1;
    hunmin_suggestion_write_result r1;
    CHECK(hunmin_suggestion_write_at(s, &in, 5000000ull, 1797768000000ull,
                                &r1) == 0 && r1.rc == 0 && r1.seq == 1 &&
              r1.epoch == 1, "write_at result");
    CHECK(hunmin_suggestion_select_at(s, r1.seq, UINT64_MAX, 5050000ull) == 0,
          "select_at derives sd");
    /* Implicit new-round boundary uses new suggestion_us for previous dt and
     * selected-uncommitted becomes unknown with sd preserved. */
    fill_input(&in);
    in.sid = 2;
    hunmin_suggestion_write_result r2;
    CHECK(hunmin_suggestion_write_at(s, &in, 5250000ull, 1797768001000ull,
                                &r2) == 0 && r2.seq == 2,
          "second write_at");
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    suggestion_ring_file rf;
    CHECK(suggestion_key_load(dir, key) == 0, "ts key");
    suggestion_key_id(key, kid);
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "ts ring");
    suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot);
    suggestion_ring_file_close(&rf);
    hunmin_suggestion_record rec;
    CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 1 &&
              strcmp(rec.oc, "unknown") == 0 && rec.has_sd &&
              rec.sd == 50 && rec.dt == 250,
          "implicit boundary dt/sd from explicit suggestion_us: oc=%s dt=%llu sd=%llu",
          rec.oc, (unsigned long long)rec.dt, (unsigned long long)rec.sd);
    /* round_boundary_at uses event_us, no clock; typed word same -> dismissed. */
    CHECK(hunmin_suggestion_session_round_boundary_at(s, in.typed_word,
                                                 5300000ull) == 0,
          "round_boundary_at");
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "ts ring2");
    suggestion_ring_file_read_at(&rf, 256 + 1024, slot, sizeof slot);
    suggestion_ring_file_close(&rf);
    CHECK(suggestion_ring_slot_decode(slot, 1, kid, &rec) == 1 &&
              strcmp(rec.oc, "dismissed") == 0 && rec.dt == 50,
          "round_boundary_at dt 50 got %llu", (unsigned long long)rec.dt);
    /* set_enabled(false) settles pending unknown, keeps files, advances epoch;
     * enable true does not advance. */
    fill_input(&in);
    in.sid = 3;
    CHECK(hunmin_suggestion_write_at(s, &in, 5400000ull, 1797768002000ull,
                                &r1) == 0 && r1.seq == 3,
          "write c");
    CHECK(hunmin_suggestion_select_at(s, r1.seq, UINT64_MAX, 5410000ull) == 0,
          "select c");
    CHECK(hunmin_suggestion_session_set_enabled_at(s, 0, 5500000ull) == 0,
          "disable");
    CHECK(hunmin_suggestion_session_epoch(s) == 2, "disable advances epoch to 2");
    CHECK(file_size(dir, HUNMIN_SUGGESTION_KEY_FILE) == 32, "disable keeps files");
    uint64_t seq_after = 99;
    CHECK(hunmin_suggestion_write(s, &in, &seq_after) == 0 && seq_after == 0,
          "disabled write no-op");
    CHECK(hunmin_suggestion_session_set_enabled_at(s, 1, 5600000ull) == 0 &&
              hunmin_suggestion_session_epoch(s) == 2, "enable does not advance");
    CHECK(hunmin_suggestion_session_set_enabled_at(s, 0, 5700000ull) == 0,
          "second disable");
    CHECK(hunmin_suggestion_session_epoch(s) == 3, "second disable advances epoch");
    CHECK(hunmin_suggestion_session_set_enabled_at(s, 0, 5800000ull) == 0 &&
              hunmin_suggestion_session_epoch(s) == 3,
          "duplicate disable does not advance");
    /* reset advances epoch even when called again / files absent */
    CHECK(hunmin_suggestion_session_reset_at(s, 5900000ull) == 0, "reset_at");
    CHECK(hunmin_suggestion_session_epoch(s) == 4, "reset advances epoch to 4");
    CHECK(hunmin_suggestion_session_reset_at(s, 5950000ull) == 0,
          "reset repeat");
    CHECK(hunmin_suggestion_session_epoch(s) == 5, "every reset advances epoch");
    hunmin_suggestion_session_free(s);
}

static void test_legacy_schema1_ring_drop(void) {
    const char *dir = new_dir();
    hunmin_suggestion_input in;
    fill_input(&in);
    uint64_t seq = 0;
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0, "legacy seed");
    uint8_t key[32], kid[8];
    CHECK(suggestion_key_load(dir, key) == 0, "legacy key");
    suggestion_key_id(key, kid);
    hunmin_suggestion_session_free(s);
    /* Keep a state snapshot to prove the legacy drop preserves it. */
    char statep[2048];
    snprintf(statep, sizeof statep, "%s/%s", dir, HUNMIN_SUGGESTION_STATE_A);
    FILE *sf = fopen(statep, "wb");
    if (sf) { fputc(0x5A, sf); fclose(sf); }
    /* Replace the ring with a schema-1 (512-slot) image. */
    char ringp[2048];
    snprintf(ringp, sizeof ringp, "%s/%s", dir, HUNMIN_SUGGESTION_RING_FILE);
    remove(ringp);
    uint8_t *legacy = (uint8_t *)calloc(1, SUGGESTION_RING_LEGACY_FILE_BYTES);
    suggestion_ring_header h;
    suggestion_ring_header_init(&h, kid);
    h.schema = SUGGESTION_RING_LEGACY_SCHEMA;
    uint8_t hdr[SUGGESTION_RING_HEADER_BYTES];
    suggestion_ring_header_encode(&h, hdr);
    memcpy(legacy, hdr, SUGGESTION_RING_HEADER_BYTES);
    memcpy(legacy + 128, hdr, SUGGESTION_RING_HEADER_BYTES);
    FILE *lf = fopen(ringp, "wb");
    if (lf) { fwrite(legacy, 1, SUGGESTION_RING_LEGACY_FILE_BYTES, lf); fclose(lf); }
    free(legacy);
    /* Ingest-only path leaves the legacy ring untouched. */
    s = hunmin_suggestion_session_new(dir, 1);
    capture cap;
    memset(&cap, 0, sizeof cap);
    hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
    CHECK(hunmin_suggestion_ingest(s, &sink) == 0 && cap.calls == 0,
          "ingest leaves legacy ring untouched");
    CHECK(file_size(dir, HUNMIN_SUGGESTION_RING_FILE) == SUGGESTION_RING_LEGACY_FILE_BYTES,
          "legacy size unchanged by ingest");
    /* Writer open drops/replaces legacy ring, counts it, keeps state. */
    fill_input(&in);
    in.sid = 2;
    CHECK(hunmin_suggestion_write(s, &in, &seq) == 0 && seq == 1,
          "writer drops legacy ring and starts fresh");
    CHECK(file_size(dir, HUNMIN_SUGGESTION_RING_FILE) == SUGGESTION_RING_FILE_BYTES,
          "fresh schema-2 ring size");
    CHECK(read_header(dir, key, &h, NULL) == 0 && h.schema == 2 &&
              h.dropped_old_schema == 1 && h.write_seq == 1,
          "dropped_old_schema=1 schema=%u write=%llu",
          h.schema, (unsigned long long)h.write_seq);
    CHECK(file_size(dir, HUNMIN_SUGGESTION_STATE_A) == 1,
          "state snapshot kept across legacy drop");
    hunmin_suggestion_session_free(s);
}

static void fill_v2_input(hunmin_suggestion_input_v2 *in2, const char *cl,
                          int co, const char *ck, uint8_t cf, const char *mc) {
    memset(in2, 0, sizeof *in2);
    fill_input(&in2->v1);
    in2->cl = cl;
    in2->co = (uint8_t)co;
    in2->ck = ck;
    in2->cf = cf;
    in2->cv = "relative-shown-softmax-v2";
    in2->mc = mc;
}

static void test_v2_mixed_ring_and_session(void) {
    const char *dir = new_dir();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);

    /* v1 pending settled by the v2-aware path stays v1. */
    hunmin_suggestion_input in1;
    fill_input(&in1);
    in1.sid = 1;
    hunmin_suggestion_write_result wr;
    CHECK(hunmin_suggestion_write_at(s, &in1, 100000ull, 1797768000000ull,
                                     &wr) == 0 && wr.seq == 1,
          "v1 write seed");
    CHECK(hunmin_suggestion_select_at_v2(s, 1, 100, 200000ull) == 0,
          "v2 select v1 slot");
    CHECK(hunmin_suggestion_settle_v2(s, 1, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                      200, UINT64_MAX, NULL, NULL) == 0,
          "v2 settle v1 slot kept");

    /* v2 pending selected/settled kept with candidate-language switch. */
    hunmin_suggestion_input_v2 in2;
    fill_v2_input(&in2, "latin", 1, "dictionary", 100, "none");
    in2.v1.sid = 2;
    in2.v1.suggested_word = "hello";
    in2.v1.typed_word = "hello";
    CHECK(hunmin_suggestion_write_at_v2(s, &in2, 300000ull, 1797768000000ull,
                                        &wr) == 0 && wr.seq == 2,
          "v2 write pending");
    CHECK(hunmin_suggestion_select_at_v2(s, 2, 120, 400000ull) == 0,
          "v2 select");
    CHECK(hunmin_suggestion_settle_v2(s, 2, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                      220, UINT64_MAX, NULL, NULL) == 0,
          "v2 settle kept");

    /* v2 pending settled mode-switched with observed hangul mode switch. */
    hunmin_suggestion_input_v2 in3;
    fill_v2_input(&in3, "latin", 1, "command", 100, "none");
    in3.v1.sid = 3;
    in3.v1.suggested_word = "/quit";
    in3.v1.typed_word = "/quit";
    CHECK(hunmin_suggestion_write_at_v2(s, &in3, 500000ull, 1797768001000ull,
                                        &wr) == 0 && wr.seq == 3,
          "v2 write pending 2");
    CHECK(hunmin_suggestion_settle_v2(s, 3, HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED,
                                      90, UINT64_MAX, NULL, "hangul") == 0,
          "v2 settle mode-switched");

    /* v2 not-shown standalone record (cf=255). */
    hunmin_suggestion_input_v2 in4;
    fill_v2_input(&in4, "latin", 1, "other", 255, "none");
    in4.v1.sid = 4;
    in4.v1.shown = 0;
    in4.v1.rk = 0;
    in4.v1.on = 1;
    in4.v1.oc = "not-shown";
    CHECK(hunmin_suggestion_write_at_v2(s, &in4, 600000ull, 1797768002000ull,
                                        &wr) == 0 && wr.seq == 4,
          "v2 write not-shown");

    /* Decode the mixed ring: v1 slot stayed v1, v2 slots kept/scanned. */
    uint8_t key[32];
    CHECK(suggestion_key_load(dir, key) == 0, "v2 key");
    uint8_t kid[8];
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "open mixed ring");
    suggestion_ring_header h;
    int pos = -1, recov = 0;
    CHECK(suggestion_ring_load(&rf, kid, &h, &pos, &recov) == 0, "load mixed");
    uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
    hunmin_suggestion_record_v2 rec;
    CHECK(suggestion_ring_file_read_at(&rf, 256ull, slot, sizeof slot) == 0 &&
              suggestion_ring_slot_decode_any(slot, 0, kid, &rec) == 1,
          "decode v1 slot");
    CHECK(rec.v1.v == 1 && strcmp(rec.v1.oc, "kept") == 0 && rec.v1.has_sd,
          "v1 slot preserved v1 after v2 settle");
    CHECK(suggestion_ring_file_read_at(&rf, 256ull + 1024ull, slot, sizeof slot) == 0 &&
              suggestion_ring_slot_decode_any(slot, 1, kid, &rec) == 1,
          "decode v2 kept slot");
    CHECK(rec.v1.v == 2 && strcmp(rec.v1.oc, "kept") == 0 &&
              strcmp(rec.cl, "latin") == 0 && rec.co == 1 &&
              strcmp(rec.mc, "latin") == 0,
          "v2 kept switch mc=latin (got cl=%s co=%u mc=%s v=%u)",
          rec.cl, (unsigned)rec.co, rec.mc, (unsigned)rec.v1.v);
    CHECK(suggestion_ring_file_read_at(&rf, 256ull + 2048ull, slot, sizeof slot) == 0 &&
              suggestion_ring_slot_decode_any(slot, 2, kid, &rec) == 1,
          "decode v2 mode-switched slot");
    CHECK(rec.v1.v == 2 && strcmp(rec.v1.oc, "mode-switched") == 0 &&
              strcmp(rec.mc, "hangul") == 0,
          "v2 mode-switched mc=hangul (got %s/%s)", rec.v1.oc, rec.mc);
    CHECK(suggestion_ring_file_read_at(&rf, 256ull + 3ull * 1024ull, slot,
                                        sizeof slot) == 0 &&
              suggestion_ring_slot_decode_any(slot, 3, kid, &rec) == 1,
          "decode v2 not-shown slot");
    CHECK(rec.v1.v == 2 && strcmp(rec.v1.oc, "not-shown") == 0 &&
              rec.v1.shown == 0 && rec.cf == 255,
          "v2 not-shown cf=255");
    /* Old v1 slot decode rejects every v2 slot fail-closed. */
    hunmin_suggestion_record v1only;
    CHECK(suggestion_ring_slot_decode(slot, 3, kid, &v1only) == -1,
          "old v1 slot decode rejects v2");
    suggestion_ring_file_close(&rf);
    hunmin_suggestion_session_free(s);
}

static void test_owner_scoped_rounds(void) {
    /* FE25 2027-01-01 amendment: two owners hold interleaved open rounds; a
     * boundary settles only the owner/round token it names, never the other. */
    const char *dir = new_dir();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
    if (!s) { CHECK(0, "owner session"); return; }
    hunmin_suggestion_input_v2 a, b;
    fill_v2_input(&a, "hangul", 0, "lexicon", 100, "none");
    a.v1.sid = 101;
    a.v1.suggested_word = "\xEC\x95\x88\xEB\x85\x95"; /* 안녕 */
    a.v1.typed_word = "\xEC\x95\x88\xEB\x85\x95";
    a.v1.wt = hunmin_session_wall_ms();
    fill_v2_input(&b, "hangul", 0, "lexicon", 100, "none");
    b.v1.sid = 202;
    b.v1.suggested_word = "\xEA\xB0\x80\xEB\x82\x98"; /* 가나 */
    b.v1.typed_word = "\xEA\xB0\x80\xEB\x82\x98";
    b.v1.wt = a.v1.wt;
    uint64_t wall = hunmin_session_wall_ms();
    hunmin_suggestion_write_result wa, wb;
    CHECK(hunmin_suggestion_write_at_v2_owner(s, 11, &a, 1000000, wall, &wa) == 0 &&
              wa.seq == 1,
          "owner A open round");
    CHECK(hunmin_suggestion_write_at_v2_owner(s, 22, &b, 2000000, wall, &wb) == 0 &&
              wb.seq == 2,
          "owner B open round without settling A");
    hunmin_suggestion_record_v2 ra, rb;
    CHECK(read_slot_ring(dir, wa.seq, &ra) && strcmp(ra.v1.oc, "pending") == 0,
          "A pending after B write, got %s", ra.v1.oc);
    CHECK(read_slot_ring(dir, wb.seq, &rb) && strcmp(rb.v1.oc, "pending") == 0,
          "B pending after B write, got %s", rb.v1.oc);

    /* B boundary settles B against B's final word; A stays pending. */
    CHECK(hunmin_suggestion_round_boundary_at_v2_owner(
              s, 22, 202, b.v1.typed_word, 2500000) == 0, "B boundary");
    CHECK(read_slot_ring(dir, wb.seq, &rb) && strcmp(rb.v1.oc, "dismissed") == 0 &&
              !rb.v1.has_fh,
          "B settled dismissed against B final word, got %s", rb.v1.oc);
    CHECK(read_slot_ring(dir, wa.seq, &ra) && strcmp(ra.v1.oc, "pending") == 0,
          "A not mutated by B boundary, got %s", ra.v1.oc);

    /* A boundary naming the wrong owner/round token is a no-op. */
    CHECK(hunmin_suggestion_round_boundary_at_v2_owner(
              s, 22, 101, b.v1.typed_word, 2600000) == 0, "trespass boundary no-op");
    CHECK(read_slot_ring(dir, wa.seq, &ra) && strcmp(ra.v1.oc, "pending") == 0,
          "owner-mismatched boundary did not settle A, got %s", ra.v1.oc);

    /* A boundary later settles A against A's final word; B stays unchanged. */
    const char *other = "\xEB\x8B\xA4\xEB\xA5\xB8"; /* 다른 */
    CHECK(hunmin_suggestion_round_boundary_at_v2_owner(
              s, 11, 101, other, 3000000) == 0, "A boundary");
    CHECK(read_slot_ring(dir, wa.seq, &ra) && strcmp(ra.v1.oc, "retyped") == 0 &&
              ra.v1.has_fh,
          "A settled retyped against A final word, got %s", ra.v1.oc);
    CHECK(read_slot_ring(dir, wb.seq, &rb) && strcmp(rb.v1.oc, "dismissed") == 0,
          "B unchanged by A boundary, got %s", rb.v1.oc);

    capture cap;
    memset(&cap, 0, sizeof cap);
    hunmin_suggestion_engine_sink_v2 sink = {&cap, capture_sink, capture_sink_v2,
                                             NULL, NULL, NULL};
    CHECK(hunmin_suggestion_ingest_v2(s, &sink) == 0 && cap.calls == 2 &&
              cap.records == 2,
          "both owner rounds ingested separately: %d/%d", cap.calls, cap.records);
    hunmin_suggestion_session_free(s);

    /* Selection settles only same-round members, never another open owner. */
    const char *dir2 = new_dir();
    s = hunmin_suggestion_session_new(dir2, 1);
    if (!s) { CHECK(0, "owner select session"); return; }
    hunmin_suggestion_input_v2 a0, a1, c;
    fill_v2_input(&a0, "hangul", 0, "lexicon", 100, "none");
    a0.v1.sid = 303;
    a0.v1.rk = 0;
    a0.v1.on = 2;
    a0.v1.suggested_word = "\xEC\x95\x88\xEB\x85\x95";
    a0.v1.typed_word = "\xEC\x95\x88\xEB\x85\x95";
    a0.v1.wt = hunmin_session_wall_ms();
    a1 = a0;
    a1.v1.rk = 1;
    a1.v1.suggested_word = "\xEC\x95\x84\xEB\x8B\x88"; /* 않니 */
    fill_v2_input(&c, "hangul", 0, "lexicon", 100, "none");
    c.v1.sid = 404;
    c.v1.suggested_word = "\xEA\xB0\x80\xEB\x82\x98";
    c.v1.typed_word = "\xEA\xB0\x80\xEB\x82\x98";
    c.v1.wt = a0.v1.wt;
    uint64_t wall2 = hunmin_session_wall_ms();
    hunmin_suggestion_write_result r0, r1, rcw;
    CHECK(hunmin_suggestion_write_at_v2_owner(s, 33, &a0, 1000000, wall2, &r0) == 0 &&
              r0.seq > 0, "owner A row0");
    CHECK(hunmin_suggestion_write_at_v2_owner(s, 33, &a1, 1000000, wall2, &r1) == 0 &&
              r1.seq > 0, "owner A row1");
    CHECK(hunmin_suggestion_write_at_v2_owner(s, 44, &c, 2000000, wall2, &rcw) == 0 &&
              rcw.seq > 0, "owner C open");
    CHECK(hunmin_suggestion_select_at_v2(s, r0.seq, 50, 1300000) == 0, "select A row0");
    CHECK(read_slot_ring(dir2, r1.seq, &ra) && strcmp(ra.v1.oc, "not-chosen") == 0,
          "A sibling settled not-chosen, got %s", ra.v1.oc);
    CHECK(read_slot_ring(dir2, rcw.seq, &ra) && strcmp(ra.v1.oc, "pending") == 0,
          "other owner's round not settled by A select, got %s", ra.v1.oc);
    CHECK(hunmin_suggestion_settle_v2(s, r0.seq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                      300, 50, NULL, NULL) == 0,
          "settle selected kept");
    CHECK(read_slot_ring(dir2, rcw.seq, &ra) && strcmp(ra.v1.oc, "pending") == 0,
          "other owner still pending after A settle, got %s", ra.v1.oc);
    CHECK(hunmin_suggestion_round_boundary_at_v2_owner(
              s, 44, 404, c.v1.typed_word, 2600000) == 0, "C boundary");
    CHECK(read_slot_ring(dir2, rcw.seq, &ra) && strcmp(ra.v1.oc, "dismissed") == 0,
          "C boundary settled C, got %s", ra.v1.oc);
    hunmin_suggestion_session_free(s);
}

#if !defined(_WIN32)
static void test_two_process_shared_key_ring(void) {
    const char *dir = new_dir();
    pid_t pids[2];
    for (int c = 0; c < 2; c++) {
        pid_t pid = fork();
        if (pid == 0) {
            hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
            hunmin_suggestion_input in;
            for (int i = 0; i < 20; i++) {
                fill_input(&in);
                in.sid = (uint64_t)(c * 100 + i + 1);
                in.t = (uint64_t)(i * 10);
                uint64_t seq = 0;
                if (hunmin_suggestion_write(s, &in, &seq) != 0) _exit(1);
            }
            hunmin_suggestion_session_free(s);
            _exit(0);
        }
        pids[c] = pid;
    }
    int ok = 1;
    for (int c = 0; c < 2; c++) {
        int st = 0;
        waitpid(pids[c], &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) ok = 0;
    }
    CHECK(ok, "both processes wrote under the shared lock");
    uint8_t key[32];
    CHECK(suggestion_key_load(dir, key) == 0, "shared key valid");
    suggestion_ring_header h;
    CHECK(read_header(dir, key, &h, NULL) == 0, "shared header");
    CHECK(h.write_seq == 40, "40 records issued, got %llu",
          (unsigned long long)h.write_seq);
    /* scan valid live slots: all keyed by the one key_id */
    suggestion_ring_file rf;
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "open shared ring");
    uint8_t kid[8];
    suggestion_key_id(key, kid);
    int valid = 0;
    uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
    for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull, slot,
                                    1024) != 0)
            break;
        hunmin_suggestion_record rec;
        int d = suggestion_ring_slot_decode(slot, i, kid, &rec);
        if (d == 1) valid++;
        else if (d != 0) CHECK(0, "slot %d invalid after concurrent writes", i);
    }
    suggestion_ring_file_close(&rf);
    CHECK(valid == 40, "all 40 records valid, got %d", valid);
}
#endif


static void test_stale_pending_startup_reconciliation(void) {
    /* Previous-process pending selected row: settled unknown (sd preserved,
     * dt sentinel) on the first write of the new session, cannot be
     * mis-settled, and no longer blocks ingest of the new round. */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *old = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        in.s = "2026-12-20T11:59:59Z";
        in.sid = 7;
        in.wt = hunmin_session_wall_ms();
        uint64_t oldseq = 0;
        CHECK(hunmin_suggestion_write(old, &in, &oldseq) == 0 && oldseq == 1,
              "stale seed pending");
        CHECK(hunmin_suggestion_select(old, oldseq, 25) == 0, "stale seed select");

        hunmin_suggestion_session *fresh = hunmin_suggestion_session_new(dir, 1);
        fill_input(&in);
        in.s = "2026-12-20T12:00:00Z";
        in.sid = 8;
        in.wt = hunmin_session_wall_ms();
        uint64_t newseq = 0;
        CHECK(hunmin_suggestion_write(fresh, &in, &newseq) == 0 && newseq == 2,
              "new session first write after stale pending");

        uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
        suggestion_ring_file rf;
        CHECK(suggestion_key_load(dir, key) == 0, "stale stale key");
        suggestion_key_id(key, kid);
        CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "stale open ring");
        CHECK(suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot) == 0,
              "stale read slot0");
        hunmin_suggestion_record rec;
        CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 1 &&
                  strcmp(rec.oc, "unknown") == 0 && rec.has_sd && rec.sd == 25 &&
                  !rec.has_fh && rec.dt == UINT64_MAX &&
                  strcmp(rec.s, "2026-12-20T11:59:59Z") == 0,
              "stale selected pending -> unknown sd=25 dt=sentinel (oc=%s sd=%llu dt=%llu)",
              rec.oc, (unsigned long long)rec.sd,
              (unsigned long long)rec.dt);
        CHECK(suggestion_ring_file_read_at(&rf, 256 + 1024, slot, sizeof slot) == 0,
              "stale read slot1");
        CHECK(suggestion_ring_slot_decode(slot, 1, kid, &rec) == 1 &&
                  strcmp(rec.oc, "pending") == 0 && rec.sid == 8,
              "new round written pending after reconcile");
        suggestion_ring_file_close(&rf);

        CHECK(hunmin_suggestion_settle(fresh, oldseq, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                      10, UINT64_MAX, NULL) == 1,
              "reconciled stale row rejects later settle");
        CHECK(hunmin_suggestion_settle(fresh, newseq,
                                      HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 15,
                                      UINT64_MAX, NULL) == 0,
              "new round settles");
        capture_all cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_all_sink};
        CHECK(hunmin_suggestion_ingest(fresh, &sink) == 0 && cap.calls == 2 &&
                  cap.n == 2,
              "reconciled stale round + new round ingest: %d/%d",
              cap.calls, cap.n);
        int saw_unknown = 0, saw_dismissed = 0;
        for (int i = 0; i < cap.n; i++) {
            if (strcmp(cap.oc[i], "unknown") == 0 && cap.has_sd[i] &&
                cap.sd[i] == 25)
                saw_unknown = 1;
            if (strcmp(cap.oc[i], "dismissed") == 0) saw_dismissed = 1;
        }
        CHECK(saw_unknown && saw_dismissed, "stale unknown and new dismissed ingested");
        hunmin_suggestion_session_free(fresh);
        hunmin_suggestion_session_free(old);
    }

    /* Crash between selection sd write and sibling not-chosen settlement:
     * recovered round settles selected unknown (sd) and sibling not-chosen
     * with dt=sd, staying ingest-valid. */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *old = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input a, b;
        fill_input(&a);
        fill_input(&b);
        a.s = b.s = "2026-12-20T11:58:00Z";
        a.sid = b.sid = 22;
        a.rk = 0; a.on = 2;
        b.rk = 1; b.on = 2;
        a.wt = b.wt = hunmin_session_wall_ms();
        uint64_t sa = 0, sb = 0;
        CHECK(hunmin_suggestion_write(old, &a, &sa) == 0 && sa == 1,
              "multi stale seed a");
        CHECK(hunmin_suggestion_write(old, &b, &sb) == 0 && sb == 2,
              "multi stale seed b");
        /* Simulate crash mid-select: selected sd on rank 0 only. */
        uint8_t key[32], kid[8];
        CHECK(suggestion_key_load(dir, key) == 0, "multi stale key");
        suggestion_key_id(key, kid);
        suggestion_ring_file rf;
        suggestion_ring_header h;
        int pos = -1, recov = 0;
        CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "multi stale open");
        CHECK(suggestion_ring_load(&rf, kid, &h, &pos, &recov) == 0,
              "multi stale load");
        int st = 0;
        CHECK(suggestion_ring_select_any(&rf, kid, &h, sa, 40, &st) == 0 &&
                  st == 0, "manual select sd only");
        suggestion_ring_file_close(&rf);

        hunmin_suggestion_session *fresh = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input nx;
        fill_input(&nx);
        nx.s = "2026-12-20T12:01:00Z";
        nx.sid = 23;
        nx.wt = hunmin_session_wall_ms();
        uint64_t nseq = 0;
        CHECK(hunmin_suggestion_write(fresh, &nx, &nseq) == 0 && nseq == 3,
              "new write reconciles crashed multi round");
        CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "multi stale reopen");
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        hunmin_suggestion_record r0, r1;
        CHECK(suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot) == 0 &&
                  suggestion_ring_slot_decode(slot, 0, kid, &r0) == 1,
              "multi stale decode a");
        CHECK(suggestion_ring_file_read_at(&rf, 256 + 1024, slot, sizeof slot) == 0 &&
                  suggestion_ring_slot_decode(slot, 1, kid, &r1) == 1,
              "multi stale decode b");
        suggestion_ring_file_close(&rf);
        CHECK(strcmp(r0.oc, "unknown") == 0 && r0.has_sd && r0.sd == 40,
              "crashed selected carrier unknown sd=40 (oc=%s sd=%llu)",
              r0.oc, (unsigned long long)r0.sd);
        CHECK(strcmp(r1.oc, "not-chosen") == 0 && !r1.has_sd && r1.dt == 40,
              "crashed sibling not-chosen dt=40 (oc=%s dt=%llu)",
              r1.oc, (unsigned long long)r1.dt);
        CHECK(hunmin_suggestion_settle(fresh, nseq,
                                      HUNMIN_SUGGESTION_OUTCOME_DISMISSED, 5,
                                      UINT64_MAX, NULL) == 0,
              "multi stale new round settle");
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_ingest(fresh, &sink) == 0 && cap.calls == 2 &&
                  cap.records == 3,
              "recovered multi round ingests: %d/%d", cap.calls, cap.records);
        hunmin_suggestion_session_free(fresh);
        hunmin_suggestion_session_free(old);
    }

    /* Ingest-only open (no new write) reconciles a stale pending row and
     * consumes it as unknown instead of blocking the walk. */
    {
        const char *dir = new_dir();
        hunmin_suggestion_session *old = hunmin_suggestion_session_new(dir, 1);
        hunmin_suggestion_input in;
        fill_input(&in);
        in.s = "2026-12-20T11:00:00Z";
        in.sid = 31;
        in.wt = hunmin_session_wall_ms();
        uint64_t seq = 0;
        CHECK(hunmin_suggestion_write(old, &in, &seq) == 0 && seq == 1,
              "ingest stale seed write");
        CHECK(hunmin_suggestion_select(old, seq, 12) == 0,
              "ingest stale seed select");
        hunmin_suggestion_session *fresh = hunmin_suggestion_session_new(dir, 1);
        capture cap;
        memset(&cap, 0, sizeof cap);
        hunmin_suggestion_engine_sink sink = {&cap, capture_sink};
        CHECK(hunmin_suggestion_ingest(fresh, &sink) == 0 && cap.calls == 1 &&
                  cap.records == 1 && strcmp(cap.last[0].oc, "unknown") == 0 &&
                  cap.last[0].has_sd && cap.last[0].sd == 12,
              "ingest-only stale pending became unknown and was consumed");
        uint8_t key[32];
        CHECK(suggestion_key_load(dir, key) == 0, "ingest stale key");
        suggestion_ring_header h;
        CHECK(read_header(dir, key, &h, NULL) == 0 && h.ingest_seq == 1,
              "ingest stale advanced ingest_seq (got %llu)",
              (unsigned long long)h.ingest_seq);
        hunmin_suggestion_session_free(fresh);
        hunmin_suggestion_session_free(old);
    }
}

static void test_durations_ignore_wall_clock_jumps(void) {
    const char *dir = new_dir();
    hunmin_suggestion_session *s = hunmin_suggestion_session_new(dir, 1);
    hunmin_suggestion_input in;
    fill_input(&in);
    in.sid = 61;
    hunmin_suggestion_write_result r1;
    CHECK(hunmin_suggestion_write_at(s, &in, 1000000ull, 2000000000000ull, &r1) == 0 &&
              r1.seq == 1, "walljump write 1");
    CHECK(hunmin_suggestion_select_at(s, r1.seq, UINT64_MAX, 1250000ull) == 0,
          "walljump select");
    /* Huge backward wall jump on the next suggestion: dt/sd remain monotonic
     * differences (2000 ms / 250 ms), never wall-clock differences; the
     * header expiry anchor stays monotonicised. */
    fill_input(&in);
    in.sid = 62;
    hunmin_suggestion_write_result r2;
    CHECK(hunmin_suggestion_write_at(s, &in, 3000000ull, 1000ull, &r2) == 0 &&
              r2.seq == 2, "walljump write 2");
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    suggestion_key_load(dir, key);
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    CHECK(suggestion_ring_file_open(dir, 0, &rf) == 0, "walljump open");
    CHECK(suggestion_ring_file_read_at(&rf, 256, slot, sizeof slot) == 0,
          "walljump read slot0");
    hunmin_suggestion_record rec;
    CHECK(suggestion_ring_slot_decode(slot, 0, kid, &rec) == 1 &&
              strcmp(rec.oc, "unknown") == 0 && rec.dt == 2000 && rec.has_sd &&
              rec.sd == 250,
          "monotonic dt/sd despite backward wall jump (oc=%s dt=%llu sd=%llu)",
          rec.oc, (unsigned long long)rec.dt, (unsigned long long)rec.sd);
    suggestion_ring_file_close(&rf);
    suggestion_ring_header h;
    CHECK(read_header(dir, key, &h, NULL) == 0 && h.last_wall_ms == 2000000000000ull,
          "backward wall jump does not reduce last_wall_ms (%llu)",
          (unsigned long long)h.last_wall_ms);
    hunmin_suggestion_session_free(s);
}

int main(void) {
    test_opt_out_and_secure_no_files();
    test_lifecycle_and_rounds();
    test_boundary_secure_selected_and_transactions();
    test_overflow_expiry_torn();
    test_key_recovery_newer_schema_secure_enter_reset();
    test_selected_pending_lifecycle_and_retyped_domain();
    test_timestamped_writer_and_epoch();
    test_legacy_schema1_ring_drop();
    test_v2_mixed_ring_and_session();
    test_owner_scoped_rounds();
    test_stale_pending_startup_reconciliation();
    test_durations_ignore_wall_clock_jumps();
#if !defined(_WIN32)
    test_two_process_shared_key_ring();
#endif
    cleanup_dirs();
    if (fails) {
        fprintf(stderr, "suggestion-ring-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-ring-test: ok\n");
    return 0;
}
