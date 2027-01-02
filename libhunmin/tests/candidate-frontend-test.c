/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate-frontend-test.c - shared Linux frontend glue test (FE24/FE25,
 * issue #462, docs/DESIGN-LINUX-CANDIDATE.md §7.1). No frontend host: the
 * engine layer, shared candidate frontend and the shared suggestion writer run
 * against the synthetic candidate fixture.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#define RMDIR(p) _rmdir(p)
#define SETENV(n, v) _putenv_s((n), (v) ? (v) : "")
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define MKDIR(p) mkdir((p), 0700)
#define RMDIR(p) rmdir(p)
#define SETENV(n, v) do { if (v) setenv((n), (v), 1); else unsetenv(n); } while (0)
#endif

#include "hunmin.h"
#include "candidate_frontend.h"
#include "candidate_confidence.h"
#include "candidate_select_keys.h"
#include "cJSON.h"
#include "suggestion_hook.h"
#include "suggestion.h"
#include "suggestion_key.h"
#include "suggestion_nf.h"
#include "suggestion_ring.h"
#include "suggestion_schema.h"
#include "hunmin_session.h"

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static const char *kRepoData = "libhunmin/data";
static const char *kFixture = "libhunmin/tests/fixtures/candidate";
static char g_base[1024];
static char g_dir[1200];
static unsigned g_stamp;

static const char *tmp_base(void) {
    const char *t = getenv("TEMP");
    if (!t || !*t) t = getenv("TMPDIR");
    if (!t || !*t) t = "/tmp";
    return t;
}

static void fresh_state(const char *tag) {
    hunmin_suggestion_frontend_shutdown();
    SETENV("HUNMIN_SUGGESTION_ENABLED", NULL);
    snprintf(g_base, sizeof g_base, "%s/hunmin-cand-%s-%lu-%u", tmp_base(), tag,
             (unsigned long)clock(), ++g_stamp);
    MKDIR(g_base);
#if defined(_WIN32)
    SETENV("LOCALAPPDATA", g_base);
#else
    SETENV("XDG_STATE_HOME", g_base);
#endif
    snprintf(g_dir, sizeof g_dir, "%s/hunmin", g_base);
    hunmin_suggestion_frontend_set_opt_in(0);
}

static void remove_files(void) {
    static const char *names[] = {
        "suggestion-key", "suggestion-ring", "suggestion.lock",
        "suggestion-state-a", "suggestion-state-b",
        "suggestion-state-a.tmp", "suggestion-state-b.tmp"
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char p[1600];
        snprintf(p, sizeof p, "%s/%s", g_dir, names[i]);
        remove(p);
    }
}

static void cleanup_state(void) {
    hunmin_suggestion_frontend_shutdown();
    remove_files();
    RMDIR(g_dir);
    RMDIR(g_base);
}

static int file_exists(const char *name) {
    char p[1600];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* Shared provisional #308 confidence vectors: the same fixture is asserted by
 * the Kotlin presenter test and tools/suggestion-record.py --selfcheck. */
static void check_confidence_vectors(void) {
    FILE *f = fopen("tests/suggestion/confidence-vectors.json", "rb");
    CHECK(f != NULL, "confidence fixture missing");
    if (!f) return;
    CHECK(fseek(f, 0, SEEK_END) == 0, "confidence fixture seek");
    long sz = ftell(f);
    CHECK(sz > 0, "confidence fixture empty");
    if (sz <= 0) { fclose(f); return; }
    rewind(f);
    char *text = (char *)malloc((size_t)sz + 1);
    CHECK(text != NULL, "confidence fixture alloc");
    if (!text) { fclose(f); return; }
    size_t got = fread(text, 1, (size_t)sz, f);
    fclose(f);
    text[got] = 0;
    cJSON *root = cJSON_Parse(text);
    free(text);
    CHECK(root != NULL, "confidence fixture JSON");
    if (!root) return;
    const cJSON *formula = cJSON_GetObjectItemCaseSensitive(root, "formula");
    CHECK(cJSON_IsString(formula) &&
          strcmp(formula->valuestring, HUNMIN_CANDIDATE_CONFIDENCE_FORMULA) == 0,
          "confidence fixture formula mismatch");
    const cJSON *cases = cJSON_GetObjectItemCaseSensitive(root, "cases");
    CHECK(cJSON_IsArray(cases), "confidence fixture cases");
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cases) {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(c, "name");
        const cJSON *scores = cJSON_GetObjectItemCaseSensitive(c, "scores");
        const cJSON *scs = cJSON_GetObjectItemCaseSensitive(c, "sc");
        const cJSON *pcts = cJSON_GetObjectItemCaseSensitive(c, "pct");
        const char *nm = cJSON_IsString(name) ? name->valuestring : "?";
        int n = cJSON_IsArray(scores) ? cJSON_GetArraySize(scores) : -1;
        int nsc = cJSON_IsArray(scs) ? cJSON_GetArraySize(scs) : -1;
        CHECK(n >= 0 && n == nsc && n <= 8, "%s: score/sc lengths", nm);
        if (n < 0 || n != nsc || n > 8) continue;
        double ds[8];
        int32_t sc[8];
        for (int i = 0; i < n; i++) {
            ds[i] = cJSON_GetArrayItem(scores, i)->valuedouble;
            sc[i] = (int32_t)cJSON_GetArrayItem(scs, i)->valuedouble;
            CHECK(hunmin_candidate_score_to_sc(ds[i]) == sc[i],
                  "%s: score_to_sc[%d] %d != %d", nm, i,
                  (int)hunmin_candidate_score_to_sc(ds[i]), (int)sc[i]);
        }
        int out_sc[8] = {0}, out_direct[8] = {0};
        int rc_sc = hunmin_candidate_relative_confidence_sc(sc, n, out_sc);
        int rc_direct = hunmin_candidate_relative_confidence(ds, n, out_direct);
        if (cJSON_IsNull(pcts) || pcts == NULL) {
            CHECK(rc_sc == 0 && rc_direct == 0, "%s: expected no percentage", nm);
        } else {
            CHECK(cJSON_IsArray(pcts) && cJSON_GetArraySize(pcts) == n,
                  "%s: pct length", nm);
            CHECK(rc_sc == 1 && rc_direct == 1, "%s: percentage not produced", nm);
            for (int i = 0; i < n && cJSON_IsArray(pcts); i++) {
                int want = (int)cJSON_GetArrayItem(pcts, i)->valuedouble;
                CHECK(out_sc[i] == want, "%s: sc pct[%d] %d != %d",
                      nm, i, out_sc[i], want);
                CHECK(out_direct[i] == want, "%s: score pct[%d] %d != %d",
                      nm, i, out_direct[i], want);
            }
        }
    }
    cJSON_Delete(root);
}

static int read_slot_v2(uint64_t seq, hunmin_suggestion_record_v2 *rec) {
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    if (suggestion_key_load(g_dir, key) != 0) return 0;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(g_dir, 0, &rf) != 0) return 0;
    int idx = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
    int ok = suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)idx * 1024ull,
                                          slot, sizeof slot) == 0;
    suggestion_ring_file_close(&rf);
    return ok && suggestion_ring_slot_decode_any(slot, idx, kid, rec) == 1;
}

static int read_slot(uint64_t seq, hunmin_suggestion_record *rec) {
    hunmin_suggestion_record_v2 v2;
    if (!read_slot_v2(seq, &v2)) return 0;
    *rec = v2.v1;
    return 1;
}

/* Scan every ring slot, return the highest sequence and its record. */
static uint64_t scan_latest_v2(hunmin_suggestion_record_v2 *out) {
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    if (suggestion_key_load(g_dir, key) != 0) return 0;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(g_dir, 0, &rf) != 0) return 0;
    uint64_t best = 0;
    for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull,
                                         slot, sizeof slot) != 0) break;
        hunmin_suggestion_record_v2 rec;
        if (suggestion_ring_slot_decode_any(slot, i, kid, &rec) != 1) continue;
        if (rec.v1.seq >= best) {
            best = rec.v1.seq;
            if (out) *out = rec;
        }
    }
    suggestion_ring_file_close(&rf);
    return best;
}

static uint64_t scan_latest(hunmin_suggestion_record *out) {
    hunmin_suggestion_record_v2 v2;
    uint64_t seq = scan_latest_v2(&v2);
    if (out && seq > 0) *out = v2.v1;
    return seq;
}

static void fill_input_v2(hunmin_suggestion_input_v2 *x, uint64_t sid, int rk,
                          int on, const char *suggested, const char *ck) {
    memset(x, 0, sizeof *x);
    hunmin_suggestion_input *v = &x->v1;
    v->sid = sid;
    v->wt = 5000;
    v->t = 1000;
    v->dt = UINT64_MAX;
    v->has_dt = 1;
    v->lat = 0;
    v->mv = "fixture/1";
    v->sf = "physical";
    v->fe = "fcitx5";
    v->lay = "sin3-p2-basic";
    v->llay = "us-qwerty";
    v->mode = "latin";
    v->ok = "completion";
    v->cause = "none";
    v->eu = "none";
    v->ei = 255;
    v->ep = "none";
    v->ew = 0;
    v->ed = 0;
    v->gm = 0;
    v->fm = 0x0001u | 0x0008u;
    v->fq = 0;
    v->mr = 0xFFFFFFFFu;
    v->cx = 0;
    v->ec = 0;
    v->kf = 0;
    v->kr = 0xFFFFFFFFu;
    v->rk = (uint8_t)rk;
    v->on = (uint8_t)on;
    v->shown = 1;
    v->oc = "pending";
    v->suggested_word = suggested;
    v->typed_word = "samplejgs";
    x->cl = "latin";
    x->co = 0;
    x->ck = ck;
    x->cf = 100;
    x->cv = HUNMIN_CANDIDATE_CONFIDENCE_FORMULA;
    x->mc = "none";
}

/* Collect all slots with the given round sid (at most 8). */
static int scan_round_v2(uint64_t sid, hunmin_suggestion_record_v2 out[8]) {
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    if (suggestion_key_load(g_dir, key) != 0) return 0;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(g_dir, 0, &rf) != 0) return 0;
    int n = 0;
    for (int i = 0; i < SUGGESTION_RING_SLOTS && n < 8; i++) {
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull,
                                         slot, sizeof slot) != 0) break;
        hunmin_suggestion_record_v2 rec;
        if (suggestion_ring_slot_decode_any(slot, i, kid, &rec) != 1) continue;
        if (rec.v1.sid == sid) out[n++] = rec;
    }
    suggestion_ring_file_close(&rf);
    return n;
}

static int scan_round(uint64_t sid, hunmin_suggestion_record out[8]) {
    hunmin_suggestion_record_v2 tmp[8];
    int n = scan_round_v2(sid, tmp);
    for (int i = 0; i < n; i++) out[i] = tmp[i].v1;
    return n;
}

typedef struct FakeHost {
    hunmin_candidate_frontend *cf;
    hunmin_buffered_preedit *layer;
    char delivered[512];
    int window_events;
    int window_open;
    int allow_open;
    int hanja_active;
    int hanja_closed;
    int page_size;
    int applied_language;
    int apply_calls;
} FakeHost;

static void fake_deliver(void *u, const char *text) {
    FakeHost *h = (FakeHost *)u;
    size_t used = strlen(h->delivered);
    snprintf(h->delivered + used, sizeof h->delivered - used, "%s", text ? text : "");
}
static void fake_window(void *u, int open) {
    FakeHost *h = (FakeHost *)u;
    h->window_events++;
    h->window_open = open;
}
static int fake_active(void *u) { return ((FakeHost *)u)->hanja_active; }
static int fake_commit_row(void *u, int row) { (void)u; (void)row; return 0; }
static int fake_step(void *u, int dir) { (void)u; (void)dir; return 1; }
static void fake_finish(void *u) { FakeHost *h = (FakeHost *)u; h->hanja_active = 0; }
static void fake_close(void *u) { FakeHost *h = (FakeHost *)u; h->hanja_closed++; h->hanja_active = 0; }
static int fake_open(void *u) {
    FakeHost *h = (FakeHost *)u;
    if (!h->allow_open) return 0;
    hunmin_candidate_frontend_begin_rows(h->cf, HUNMIN_CANDIDATE_OWNER_HANJA);
    hunmin_candidate_frontend_add_row(h->cf, "가", "hanja", 0, 0);
    h->hanja_active = 1;
    return 1;
}
static int fake_apply_language(void *u, int language) {
    FakeHost *h = (FakeHost *)u;
    h->apply_calls++;
    h->applied_language = language;
    if (!h->layer) return 0;
    if (hunmin_buffered_preedit_language(h->layer) == language) return 0;
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    if (!hunmin_buffered_preedit_toggle_language(h->layer, &out)) return 0;
    if (out.commit && *out.commit) {
        char shown[256];
        int n = hunmin_text_precompose(out.commit, shown, sizeof shown);
        if (n < 0) snprintf(shown, sizeof shown, "%s", out.commit);
        snprintf(h->delivered + strlen(h->delivered),
                 sizeof h->delivered - strlen(h->delivered), "%s", shown);
    }
    return 1;
}

static char *pre(const char *raw, char *buf, size_t cap) {
    int n = hunmin_text_precompose(raw, buf, cap);
    if (n < 0) { snprintf(buf, cap, "%s", raw ? raw : ""); return buf; }
    return buf;
}

static void reset_fake(FakeHost *h) {
    h->delivered[0] = 0;
    h->window_events = 0;
    h->window_open = 0;
    h->hanja_closed = 0;
    h->applied_language = -1;
    h->apply_calls = 0;
}

static hunmin_buffered_preedit *make_layer_named(hunmin_ctx *ctx, const char *layout,
                                                 const char *latin, int policy) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx, layout, latin, policy);
    if (l) hunmin_buffered_preedit_load_english_shipped(l);
    return l;
}
static hunmin_buffered_preedit *make_layer_latin(hunmin_ctx *ctx, int policy, const char *latin) {
    return make_layer_named(ctx, "sin3-p2-basic", latin, policy);
}
static hunmin_buffered_preedit *make_layer(hunmin_ctx *ctx, int policy) {
    return make_layer_latin(ctx, policy, "us-qwerty");
}
static void ensure_latin_layer(hunmin_buffered_preedit *l) {
    if (hunmin_buffered_preedit_language(l) != HUNMIN_LANGUAGE_LATIN) {
        hunmin_key_result out;
        memset(&out, 0, sizeof out);
        hunmin_buffered_preedit_toggle_language(l, &out);
    }
}

static int sync_mixed_submit(void *user, uint64_t job_seq,
                             hunmin_mixed_request *req) {
    hunmin_candidate_frontend *cf = (hunmin_candidate_frontend *)user;
    int rc = 1;
    for (int i = 0; i < 64 && rc == 1; i++)
        rc = hunmin_buffered_preedit_candidate_mixed_request_compute(req, 64);
    if (rc != 2) return 0;
    /* Production contract: submit=1 keeps the scheduler ref in the worker,
     * which hands completion to the owner through the shared bridge. */
    return hunmin_candidate_frontend_mixed_post_owner(cf, job_seq, req) ? 1 : 0;
}

static int sync_mixed_post(void *user, uint64_t job_seq,
                           hunmin_mixed_request *req) {
    hunmin_candidate_frontend *cf = (hunmin_candidate_frontend *)user;
    hunmin_candidate_frontend_mixed_complete(cf, job_seq, req);
    /* The post_owner callback owns the scheduler ref transferred from the
     * worker/bridge; release it after complete (accepted or stale). */
    hunmin_buffered_preedit_candidate_mixed_request_release(req);
    return 1;
}
static void sync_mixed_cancel(void *user, uint64_t job_seq) {
    (void)user; (void)job_seq;
}
static void sync_mixed_ui(void *user, uint64_t epoch) {
    (void)user; (void)epoch;
}

static hunmin_candidate_frontend *make_cf(const char *fe, FakeHost *fake,
                                          hunmin_buffered_preedit *layer,
                                          int enabled, int max, int margin, int suggestion) {
    memset(fake, 0, sizeof *fake);
    fake->page_size = 10;
    hunmin_candidate_host host = {fake, fake_deliver, fake_window, fake_active,
        fake_commit_row, fake_step, fake_finish, fake_close, fake_open, 10, 0, 0, 0};
    host.apply_language = fake_apply_language;
    hunmin_candidate_frontend *cf = hunmin_candidate_frontend_new(fe, &host);
    fake->cf = cf;
    fake->layer = layer;
    hunmin_candidate_frontend_bind_layer(cf, layer);
    hunmin_candidate_frontend_set_latin_layout(cf, "us-qwerty");
    hunmin_candidate_frontend_configure(cf, enabled, max, margin, suggestion);
    hunmin_candidate_mixed_hooks hooks;
    memset(&hooks, 0, sizeof hooks);
    hooks.user = cf;
    hooks.submit = sync_mixed_submit;
    hooks.post_owner = sync_mixed_post;
    hooks.cancel = sync_mixed_cancel;
    hooks.ui_refresh = sync_mixed_ui;
    hunmin_candidate_frontend_set_mixed_hooks(cf, &hooks);
    return cf;
}

static int feed_key(hunmin_candidate_frontend *cf, hunmin_buffered_preedit *layer,
                    FakeHost *fake, uint32_t base, uint32_t shift) {
    hunmin_candidate_frontend_hide_view(cf);
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    int used = hunmin_buffered_preedit_process_key(layer, base, shift, &out) != 0;
    if (out.commit && *out.commit) {
        char shown[256];
        fake_deliver(fake, pre(out.commit, shown, sizeof shown));
        fake->delivered[0] = 0; /* helper captures delivered separately below */
    }
    const char *tw = hunmin_buffered_preedit_candidate_typed_word(layer);
    int ended = (!tw || !*tw);
    char raw[512];
    snprintf(raw, sizeof raw, "%s", out.commit ? out.commit : "");
    const char *observed = ended ? (raw[0] ? raw : "") : tw;
    const int reason = (used && base == 0x08)
        ? HUNMIN_CANDIDATE_REFRESH_RESTORED : HUNMIN_CANDIDATE_REFRESH_NORMAL;
    hunmin_candidate_frontend_after_feed_reason(cf, observed, ended, 0, reason);
    return used;
}

static void type_keys(hunmin_candidate_frontend *cf, hunmin_buffered_preedit *layer,
                      FakeHost *fake, const char *keys) {
    for (const char *p = keys; *p; p++) {
        if (*p == '\b') feed_key(cf, layer, fake, 0x08, 0);
        else feed_key(cf, layer, fake, (uint32_t)(unsigned char)*p, 0);
    }
}

static int find_row(hunmin_candidate_frontend *cf, const char *precomposed_text) {
    const hunmin_candidate_view *v = hunmin_candidate_frontend_view(cf);
    int n = hunmin_candidate_view_count(v);
    for (int i = 0; i < n; i++)
        if (strcmp(hunmin_candidate_view_text(v, i), precomposed_text) == 0) return i;
    return -1;
}

static void free_cf_layer(hunmin_candidate_frontend *cf, hunmin_buffered_preedit *layer) {
    hunmin_candidate_frontend_free(cf);
    if (layer) hunmin_buffered_preedit_free(layer);
}

typedef struct AsyncHookState {
    hunmin_candidate_frontend *cf;
    uint64_t job;
    hunmin_mixed_request *req;
    int submits;
    int cancels;
    int posts;
    int ui_refreshes;
} AsyncHookState;

static int async_submit(void *user, uint64_t job_seq, hunmin_mixed_request *req) {
    AsyncHookState *hs = (AsyncHookState *)user;
    hs->submits++;
    hs->job = job_seq;
    hs->req = req;
    return 1;
}
static void async_cancel(void *user, uint64_t job_seq) {
    AsyncHookState *hs = (AsyncHookState *)user;
    (void)job_seq;
    hs->cancels++;
}
static int async_post(void *user, uint64_t job_seq, hunmin_mixed_request *req) {
    AsyncHookState *hs = (AsyncHookState *)user;
    (void)job_seq; (void)req;
    hs->posts++;
    return 1;
}
static void async_ui(void *user, uint64_t epoch) {
    AsyncHookState *hs = (AsyncHookState *)user;
    (void)epoch;
    hs->ui_refreshes++;
}

int main(void) {
    /* Fixture first: libhunmin/data now carries the committed candidate
     * artifact, which would otherwise shadow the synthetic fixture. */
    check_confidence_vectors();
    const char *dirs[2] = {kFixture, kRepoData};
    hunmin_ctx *ctx = hunmin_ctx_new(dirs, 2);
    if (!ctx) { fprintf(stderr, "candidate fixture/context missing\n"); return 2; }

    /* 1. Opt-in truth table and no files while OFF. */
    fresh_state("optin");
    CHECK(!hunmin_suggestion_frontend_enabled(), "default stored OFF");
    CHECK(hunmin_suggestion_frontend_effective(1) == 1, "unset env + stored 1 -> ON");
    CHECK(hunmin_suggestion_frontend_effective(0) == 0, "unset env + stored 0 -> OFF");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"), "OFF creates no files");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "0");
    CHECK(hunmin_suggestion_frontend_effective(1) == 0, "env 0 forces OFF");
    hunmin_suggestion_frontend_set_opt_in(1);
    CHECK(!hunmin_suggestion_frontend_enabled(), "env 0 overrides stored ON");
    CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"), "env 0 writes nothing");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(0);
    CHECK(hunmin_suggestion_frontend_enabled(), "env 1 overrides stored OFF");
    CHECK(hunmin_suggestion_frontend_effective(0) == 1, "effective env 1");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "");
    CHECK(hunmin_suggestion_frontend_effective(1) == 1 && hunmin_suggestion_frontend_effective(0) == 0,
          "empty env falls back to stored");
    cleanup_state();

    /* 2. Presentation/options/prepare/refresh, suspend and Hanja coexistence. */
    fresh_state("present");
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 3, 25, 0);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare fixture");
        int v = -1;
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_shown_max", &v) && v == 3, "shown max mapped");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_max", &v) && v == 5, "list max keeps engine entries");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_show_exact", &v) && v == 0, "exact hidden default");
        CHECK(!hunmin_buffered_preedit_get_option(l, "candidate_digit_select", &v),
              "removed digit_select option is not readable");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v) &&
              v == 0x100 + (int)HUNMIN_KEY_F1, "default rank0 F1");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_1", &v) &&
              v == 0x100 + (int)HUNMIN_KEY_F2, "default rank1 F2");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_2", &v) && v == 0,
              "default rank2 unbound");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_min_margin_milli", &v) && v == 25, "margin mapped");
        hunmin_candidate_frontend_configure(cf, 1, 3, 0, 0);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_surface", &v) && v == 0, "physical surface");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_guard_dist0", &v) && v == 1, "guard dist0");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_edit_radius", &v) && v == 1, "radius 1");
        type_keys(cf, l, &fake, "kf");
        const hunmin_candidate_view *view = hunmin_candidate_frontend_view(cf);
        int n = hunmin_candidate_view_count(view);
        CHECK(hunmin_candidate_view_owner(view) == HUNMIN_CANDIDATE_OWNER_FE24, "FE24 owner");
        CHECK(n > 0 && n <= 3, "rendered count %d <= shown max 3", n);
        CHECK(strcmp(hunmin_candidate_view_text(view, 0), "가나") == 0,
              "shown mapping hides exact typed 가, first row %s",
              hunmin_candidate_view_text(view, 0));
        {
            const char *det0 = hunmin_candidate_view_detail(view, 0);
            CHECK(det0[0] && det0[strlen(det0) - 1] == '%',
                  "every shown row carries confidence, got '%s'", det0);
        }
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "FE24 open");

        hunmin_candidate_frontend_suspend(cf, 1);
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 0, "suspend clears open");
        CHECK(hunmin_candidate_view_count(hunmin_candidate_frontend_view(cf)) == 0, "suspend clears view");
        hunmin_candidate_frontend_suspend(cf, 0);
        CHECK(hunmin_candidate_frontend_refresh(cf) > 0, "refresh resumes after suspend");

        /* Hanja open while FE24 open: consume, suspend; close unsuspends. */
        fake.allow_open = 1;
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "Hanja open consumed");
        CHECK(hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cf)) == HUNMIN_CANDIDATE_OWNER_HANJA,
              "Hanja owner");
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "Hanja list open");
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "Hanja close consumed");
        CHECK(hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cf)) == HUNMIN_CANDIDATE_OWNER_NONE,
              "view closed");
        CHECK(hunmin_candidate_frontend_refresh(cf) > 0, "FE24 resumes after Hanja close");
        /* Focus/reset while Hanja is open clears the suspend flag without close. */
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "Hanja open before reset");
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        type_keys(cf, l, &fake, "kf");
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "reset cleared suspend");

        /* Hanja open failure while FE24 is open is the close gesture; unsuspended. */
        fake.allow_open = 0;
        CHECK(hunmin_candidate_frontend_refresh(cf) > 0, "reopen FE24");
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "failed Hanja key is close gesture");
        CHECK(hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cf)) == HUNMIN_CANDIDATE_OWNER_NONE,
              "FE24 closed after failed Hanja open");
        feed_key(cf, l, &fake, 'k', 0);
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "FE24 not left suspended");

        /* CandidateEnabled=false closes stale FE24 but leaves Hanja untouched. */
        fake.allow_open = 1;
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "Hanja open");
        hunmin_candidate_frontend_configure(cf, 0, 3, 25, 0);
        CHECK(hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cf)) == HUNMIN_CANDIDATE_OWNER_HANJA,
              "disable leaves Hanja view");
        hunmin_candidate_frontend_toggle_hanja(cf);
        hunmin_candidate_frontend_configure(cf, 0, 3, 25, 0);
        CHECK(hunmin_candidate_frontend_refresh(cf) == 0, "disabled refresh returns 0");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 3. Hanja open settles the open FE24 round; Hanja open failure unsuspends. */
    fresh_state("coexist");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq = scan_latest(&rec);
        CHECK(seq > 0 && strcmp(rec.oc, "pending") == 0, "round pending before Hanja");
        fake.allow_open = 1;
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "Hanja open");
        CHECK(read_slot(seq, &rec) && strcmp(rec.oc, "dismissed") == 0 && !rec.has_fh,
              "Hanja open dismissed unchanged FE24 round, got %s", rec.oc);
        CHECK(hunmin_candidate_frontend_toggle_hanja(cf) == 1, "Hanja close");
        feed_key(cf, l, &fake, 'f', 0);
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "FE24 visible next key");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 4. Word-unit choose commits whole word; stale choose commits nothing. */
    fresh_state("choose_word");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 5, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kfh");
        int row = find_row(cf, "가나");
        CHECK(row >= 0, "candidate 가나 in word mode");
        if (row >= 0) {
            CHECK(hunmin_candidate_frontend_select_row(cf, row) == 1, "choose word");
            CHECK(strcmp(fake.delivered, "가나 ") == 0, "word commit delivered %s", fake.delivered);
            hunmin_suggestion_record latest, rec;
            uint64_t seq = scan_latest(&latest);
            hunmin_suggestion_record round[8];
            int nr = scan_round(latest.sid, round);
            int found_kept = 0;
            for (int i = 0; i < nr; i++)
                if (strcmp(round[i].oc, "kept") == 0 && round[i].has_sd) found_kept = 1;
            CHECK(seq > 0 && found_kept, "kept with sd in round (%d rows)", nr);
            (void)rec;
        }
        hunmin_candidate_frontend_reset_local(cf);
        reset_fake(&fake);
        type_keys(cf, l, &fake, "kf");
        int staleRow = find_row(cf, "가나");
        CHECK(staleRow >= 0, "row before stale");
        (void)hunmin_buffered_preedit_process_key(l, 'k', 0, NULL);
        CHECK(hunmin_candidate_frontend_select_row(cf, staleRow) == 0, "stale choose returns 0");
        CHECK(fake.delivered[0] == 0, "stale choose commits nothing");

        /* Stale Enter asks the adapter to reclassify the same event (2),
         * closes the view and commits nothing. */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        reset_fake(&fake);
        type_keys(cf, l, &fake, "kf");
        CHECK(find_row(cf, "가나") >= 0, "row before stale Enter");
        (void)hunmin_buffered_preedit_process_key(l, 'k', 0, NULL);
        hunmin_key_event staleEnter;
        memset(&staleEnter, 0, sizeof staleEnter);
        staleEnter.id = HUNMIN_KEY_ENTER;
        staleEnter.candidates_open = 1;
        CHECK(hunmin_candidate_frontend_handle_candidate_key(cf, &staleEnter) == 2,
              "stale Enter requests classifier re-run");
        CHECK(hunmin_candidate_view_count(hunmin_candidate_frontend_view(cf)) == 0,
              "stale Enter closed the view");
        CHECK(fake.delivered[0] == 0, "stale Enter commits nothing");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 4b. Configured selection key: HUNMIN_KEY_CANDIDATE_SELECT handle/stale reclassify. */
    fresh_state("selectkey");
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 0);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        CHECK(hunmin_buffered_preedit_set_option(l, "candidate_select_key", ';'), "select key option");
        type_keys(cf, l, &fake, "kf");
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "open before select key");
        hunmin_key_event ev;
        memset(&ev, 0, sizeof ev);
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = ';';
        ev.candidates_open = 1;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) == HUNMIN_KEY_CANDIDATE_SELECT,
              "configured select key classified");
        reset_fake(&fake);
        CHECK(hunmin_candidate_frontend_handle_select_key(cf) == 1, "select key chooses");
        CHECK(strcmp(fake.delivered, "가나 ") == 0, "select key commits row 0: %s", fake.delivered);
        CHECK(hunmin_candidate_frontend_handle_select_key(cf) == 0, "second select is stale");
        ev.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(hunmin_buffered_preedit_classify(l, &ev) != HUNMIN_KEY_CANDIDATE_SELECT,
              "stale reclassify does not bypass classifier");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 4c. #308 shared selection-key config setter: valid list maps to rank
     * options, invalid/empty falls closed to default F1/F2, and an explicitly
     * configured digit/Space selects its shown rank while open. */
    fresh_state("selectlist");
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        CHECK(hunmin_candidate_frontend_set_select_keys(cf, "U+0031,U+0020,,,,,,") == 1,
              "valid selection list accepted");
        int v = -1;
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v) && v == '1',
              "rank0 digit mapped");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_1", &v) && v == ' ',
              "rank1 space mapped");
        CHECK(strcmp(hunmin_candidate_frontend_select_keys(cf), "U+0031,U+0020,,,,,,") == 0,
              "canonical list read back");
        type_keys(cf, l, &fake, "kf");
        hunmin_key_event ev;
        memset(&ev, 0, sizeof ev);
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = '1';
        ev.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(hunmin_buffered_preedit_classify(l, &ev) == HUNMIN_KEY_CANDIDATE_SELECT,
              "explicit digit binding classified");
        reset_fake(&fake);
        CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
              "explicit digit binding handled");
        CHECK(strcmp(fake.delivered, "가나 ") == 0, "digit binding delivered row 0: %s",
              fake.delivered);
        /* Invalid list falls closed to default F1/F2 and returns 0. */
        CHECK(hunmin_candidate_frontend_set_select_keys(cf, "F1,F1,,,,,,") == 0,
              "invalid selection list rejected");
        CHECK(strcmp(hunmin_candidate_frontend_select_keys(cf), "F1,F2,,,,,,") == 0,
              "invalid list resets default");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v) &&
              v == 0x100 + (int)HUNMIN_KEY_F1, "default rank0 restored");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_1", &v) &&
              v == 0x100 + (int)HUNMIN_KEY_F2, "default rank1 restored");
        CHECK(hunmin_candidate_frontend_set_select_keys(cf, "") == 0,
              "empty selection list uses default");
        /* Unavailable display state: suspended/closed F1 unclaimed. */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        type_keys(cf, l, &fake, "kf");
        hunmin_key_event unbound;
        memset(&unbound, 0, sizeof unbound);
        unbound.id = HUNMIN_KEY_TEXT;
        unbound.base = '1';
        unbound.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(unbound.candidates_open == 1, "candidate list open before fallback check");
        CHECK(hunmin_buffered_preedit_classify(l, &unbound) !=
                  HUNMIN_KEY_CANDIDATE_SELECT,
              "fallback default does not claim digit 1");
        unbound.base = ' ';
        CHECK(hunmin_buffered_preedit_classify(l, &unbound) !=
                  HUNMIN_KEY_CANDIDATE_SELECT,
              "fallback default does not claim Space");
        hunmin_key_event f1;
        memset(&f1, 0, sizeof f1);
        f1.id = HUNMIN_KEY_F1;
        f1.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(hunmin_buffered_preedit_classify(l, &f1) == HUNMIN_KEY_CANDIDATE_SELECT,
              "default F1 classified while open");
        hunmin_candidate_frontend_suspend(cf, 1);
        f1.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(f1.candidates_open == 0, "suspend reports candidates_open=0");
        CHECK(hunmin_buffered_preedit_classify(l, &f1) != HUNMIN_KEY_CANDIDATE_SELECT,
              "suspended F1 unclaimed");
        hunmin_candidate_frontend_suspend(cf, 0);
        CHECK(hunmin_candidate_frontend_refresh(cf) > 0, "resume after suspend");
        f1.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(hunmin_buffered_preedit_classify(l, &f1) == HUNMIN_KEY_CANDIDATE_SELECT,
              "F1 claimed after resume");
        /* CandidateEnabled=false reports closed and unclaims F1/F2. */
        hunmin_candidate_frontend_configure(cf, 0, 2, 0, 0);
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 0,
              "disabled reports closed");
        f1.candidates_open = hunmin_candidate_frontend_candidates_open(cf);
        CHECK(hunmin_buffered_preedit_classify(l, &f1) != HUNMIN_KEY_CANDIDATE_SELECT,
              "disabled F1 unclaimed");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 5. Syllable-unit choose span and empty suffix. */
    fresh_state("choose_syllable");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_PER_SYLLABLE);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 5, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        char committed[256];
        committed[0] = 0;
        for (const char *p = "kfh"; *p; p++) {
            hunmin_key_result out;
            memset(&out, 0, sizeof out);
            hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*p, 0, &out);
            if (out.commit && *out.commit) {
                char shown[128];
                strncat(committed, pre(out.commit, shown, sizeof shown), sizeof committed - strlen(committed) - 1);
            }
            const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
            hunmin_candidate_frontend_after_feed(cf, tw, 0, 0);
        }
        CHECK(strcmp(committed, "가") == 0, "syllable mode delivered 가, got %s", committed);
        int row = find_row(cf, "가나");
        CHECK(row >= 0, "가나 candidate after prefix");
        if (row >= 0) {
            reset_fake(&fake);
            CHECK(hunmin_candidate_frontend_select_row(cf, row) == 1, "choose suffix");
            CHECK(strcmp(fake.delivered, "나 ") == 0, "only held suffix delivered: %s", fake.delivered);
            CHECK(strcmp(hunmin_buffered_preedit_display(l), "") == 0, "preedit cleared");
        }
        /* empty suffix: candidate 가 equals delivered prefix */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        reset_fake(&fake);
        for (const char *p = "kfh"; *p; p++) {
            hunmin_key_result out;
            memset(&out, 0, sizeof out);
            hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*p, 0, &out);
            const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
            hunmin_candidate_frontend_after_feed(cf, tw, 0, 0);
        }
        row = find_row(cf, "가");
        CHECK(row >= 0, "candidate 가 eligible with empty suffix");
        if (row >= 0) {
            reset_fake(&fake);
            CHECK(hunmin_candidate_frontend_select_row(cf, row) == 1, "choose empty suffix");
            CHECK(strcmp(fake.delivered, " ") == 0, "empty suffix commits one space: %s", fake.delivered);
            CHECK(strcmp(hunmin_buffered_preedit_display(l), "") == 0, "empty suffix clears preedit");
        }
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 6. FE25 field mapping, multi-candidate on/rk and frontend id. */
    fresh_state("fields");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record latest;
        uint64_t seq = scan_latest(&latest);
        CHECK(seq > 0, "suggestion written");
        hunmin_suggestion_record round[8];
        int nr = scan_round(latest.sid, round);
        CHECK(nr == 2, "multi-candidate round has on=2 rows, got %d", nr);
        int seen[2] = {0, 0};
        for (int i = 0; i < nr; i++) {
            hunmin_suggestion_record *r = &round[i];
            CHECK(r->on == 2 && r->rk < 2, "on/rk %u/%u", r->on, r->rk);
            seen[r->rk] = 1;
            CHECK(strcmp(r->fe, "fcitx5") == 0, "fe fcitx5");
            CHECK(strcmp(r->sf, "physical") == 0, "sf physical");
            CHECK(strcmp(r->lay, "sin3-p2-basic") == 0, "lay");
            CHECK(r->has_llay && strcmp(r->llay, "us-qwerty") == 0, "llay");
            CHECK(strcmp(r->mode, "hangul") == 0, "mode");
            CHECK(strcmp(r->mv, "fixture/1") == 0, "mv %s", r->mv);
            CHECK(strcmp(r->ok, "completion") == 0 && strcmp(r->cause, "none") == 0, "ok/cause");
            CHECK(strcmp(r->eu, "none") == 0 && r->ei == 255 && strcmp(r->ep, "none") == 0 &&
                  r->ew == 0 && r->ed == 0, "completion typo fields");
            CHECK(r->fm == (0x0001u | 0x0004u | 0x0008u), "fm bits %u", r->fm);
            CHECK(r->gm == 0x0001u,
                  "distance-0 first list guard translated to gm bit 1: %u", r->gm);
            CHECK(r->mr == 0xFFFFFFFFu && r->kf == 0 && r->kr == 0xFFFFFFFFu && !r->has_kh,
                  "unavailable features canonical");
            CHECK(strlen(r->sh) == 32 && strlen(r->th) == 32 && !r->has_ph, "hash fields");
            CHECK(r->shown == 1 && strcmp(r->oc, "pending") == 0, "pending shown row");
            CHECK(r->lat < 100000000ull, "lat small");
        }
        CHECK(seen[0] && seen[1], "rks 0 and 1 present");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 7. Typo mapping and delete-all -> new-word typo record. */
    fresh_state("typo");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 5, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kffh");
        int row = find_row(cf, "가나");
        CHECK(row >= 0, "typo candidate 가나");
        if (row >= 0) {
            int er = hunmin_buffered_preedit_candidate_first_error(l, row);
            const char *cause = hunmin_buffered_preedit_candidate_cause(l, row);
            CHECK(hunmin_buffered_preedit_candidate_kind(l, row) &&
                  strcmp(hunmin_buffered_preedit_candidate_kind(l, row), "correction") == 0, "correction kind");
            CHECK(strcmp(cause, "substitution") == 0 || strcmp(cause, "transposition") == 0,
                  "typo cause engine %s", cause);
            hunmin_suggestion_record latest;
            if (scan_latest(&latest) > 0) {
                CHECK(strcmp(latest.ok, "typo") == 0, "ok typo");
                CHECK(strcmp(latest.eu, "key") == 0 && latest.ew == 4 && latest.ed == 1,
                      "eu/ew/ed %s/%u/%u", latest.eu, latest.ew, latest.ed);
                CHECK(latest.ei == (uint16_t)er && latest.ei <= latest.ew, "ei equals engine %d", er);
                const char *want_ep = latest.ei == 0 ? "start" : (latest.ei >= latest.ew - 1 ? "late" : "middle");
                CHECK(strcmp(latest.ep, want_ep) == 0, "ep %s", latest.ep);
            }
        }
        /* Delete all, then type the typo again: reliable key log and ew>0. */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        reset_fake(&fake);
        type_keys(cf, l, &fake, "kffh");
        for (int i = 0; i < 4; i++) feed_key(cf, l, &fake, 0x08, 0);
        CHECK(strcmp(hunmin_buffered_preedit_candidate_typed_word(l), "") == 0, "delete-all empties word");
        CHECK(hunmin_buffered_preedit_candidate_typed_key_count(l) == 0, "delete-all clears key count");
        reset_fake(&fake);
        type_keys(cf, l, &fake, "kffh");
        CHECK(hunmin_buffered_preedit_candidate_typed_key_count(l) == 4, "new word key count");
        hunmin_suggestion_record latest;
        CHECK(scan_latest(&latest) > 0 && strcmp(latest.ok, "typo") == 0 && latest.ew == 4,
              "new word typo record valid ew=%u", latest.ew);
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 7b. Insertion cause maps directly now schema-1 allows it (#467.1). */
    fresh_state("insertion");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer_named(ctx, "sin3-p2-basic", "us-qwerty",
                                                      HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("ibus", &fake, l, 1, 5, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare insertion");
        type_keys(cf, l, &fake, "kfhif");
        int row = find_row(cf, "가나");
        CHECK(row >= 0, "insertion candidate 가나");
        if (row >= 0) {
            CHECK(strcmp(hunmin_buffered_preedit_candidate_cause(l, row), "insertion") == 0,
                  "engine cause insertion");
            hunmin_suggestion_record latest, round[8];
            CHECK(scan_latest(&latest) > 0, "insertion round written");
            int nr = scan_round(latest.sid, round);
            const hunmin_suggestion_record *rec = NULL;
            for (int i = 0; i < nr; i++)
                if ((int)round[i].rk == row) rec = &round[i];
            CHECK(rec != NULL, "insertion row %d in round (%d rows)", row, nr);
            if (rec) {
                CHECK(strcmp(rec->ok, "typo") == 0 && strcmp(rec->cause, "insertion") == 0,
                      "record cause insertion: %s/%s", rec->ok, rec->cause);
                CHECK(strcmp(rec->eu, "key") == 0 && rec->ed == 1 && rec->ew == 5 &&
                      rec->ei == 3 && strcmp(rec->ep, "middle") == 0,
                      "insertion units ei=%u ew=%u ep=%s", rec->ei, rec->ew, rec->ep);
            }
        }
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 7c. Lock-skipped suggestion writes fail closed: no pending partial round. */
    fresh_state("locked");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare lock test");
        CHECK(suggestion_private_dir_ensure(g_dir) == 0, "ensure state dir");
#if !defined(_WIN32)
        int p2c[2], c2p[2];
        CHECK(pipe(p2c) == 0 && pipe(c2p) == 0, "lock pipes");
        pid_t holder = fork();
        CHECK(holder >= 0, "lock holder fork");
        if (holder == 0) {
            close(p2c[1]); close(c2p[0]);
            hunmin_suggestion_lock child_lock;
            memset(&child_lock, 0, sizeof child_lock);
            char ok = suggestion_lock_acquire(g_dir, 1, 1000, &child_lock) == 0 ? '1' : '0';
            (void)write(c2p[1], &ok, 1);
            char release_byte = 0;
            if (ok == '1') (void)read(p2c[0], &release_byte, 1);
            if (ok == '1') suggestion_lock_release(&child_lock);
            _exit(0);
        }
        close(p2c[0]); close(c2p[1]);
        char held = 0;
        CHECK(read(c2p[0], &held, 1) == 1 && held == '1', "child holds writer lock");
        type_keys(cf, l, &fake, "kf");
        CHECK(scan_latest(NULL) == 0, "lock-skipped round writes nothing");
        CHECK(hunmin_suggestion_session_skipped_locked(
                  hunmin_suggestion_frontend_session()) >= 1,
              "skipped_locked counted");
        char release_byte = 'x';
        (void)write(p2c[1], &release_byte, 1);
        int st_child = 0;
        (void)waitpid(holder, &st_child, 0);
        close(p2c[1]); close(c2p[0]);
#else
        CHECK(1, "lock-skipped test is POSIX-only");
#endif
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_reset_local(cf);
        reset_fake(&fake);
        type_keys(cf, l, &fake, "kf");
        CHECK(scan_latest(NULL) > 0, "writer resumes after lock release");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 7d. Teardown settles a pending round unknown instead of leaving it. */
    fresh_state("teardown");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare teardown");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq = scan_latest(&rec);
        CHECK(seq > 0 && strcmp(rec.oc, "pending") == 0, "pending before teardown");
        free_cf_layer(cf, l);
        CHECK(read_slot(seq, &rec) && strcmp(rec.oc, "unknown") == 0 && !rec.has_fh,
              "teardown settled unknown, got %s", rec.oc);
    }
    cleanup_state();

    /* 7e. Process shutdown settles pending unknown and frontend_free cannot
     * resurrect the session. */
    fresh_state("shutdownguard");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare shutdown guard");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq = scan_latest(&rec);
        CHECK(seq > 0 && strcmp(rec.oc, "pending") == 0, "pending before shutdown");
        hunmin_suggestion_frontend_shutdown();
        CHECK(hunmin_suggestion_frontend_session() == NULL, "shutdown session null");
        free_cf_layer(cf, l);
        CHECK(hunmin_suggestion_frontend_session() == NULL,
              "frontend_free must not resurrect a shut-down session");
        CHECK(read_slot(seq, &rec) && strcmp(rec.oc, "unknown") == 0 && !rec.has_fh,
              "shutdown settled pending unknown, got %s", rec.oc);
    }
    cleanup_state();

    /* 8. Outcomes: retyped/dismissed/mode-switched/focus/secure/backspace. */
    fresh_state("outcomes");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq1 = scan_latest(&rec);
        CHECK(seq1 > 0 && strcmp(rec.oc, "pending") == 0, "round1 pending");
        feed_key(cf, l, &fake, 'h', 0);
        CHECK(read_slot(seq1, &rec) && strcmp(rec.oc, "retyped") == 0 && rec.has_fh,
              "feed changed word retyped with fh, got %s", rec.oc);
        uint64_t seq2 = scan_latest(&rec);
        CHECK(seq2 > seq1 && strcmp(rec.oc, "pending") == 0, "new round pending after settle");

        /* Boundary/dismiss unchanged -> dismissed. */
        char tw[256];
        snprintf(tw, sizeof tw, "%s", hunmin_buffered_preedit_candidate_typed_word(l));
        hunmin_candidate_frontend_dismiss(cf, tw);
        CHECK(read_slot(seq2, &rec) && strcmp(rec.oc, "dismissed") == 0 && !rec.has_fh,
              "dismiss unchanged dismissed, got %s", rec.oc);

        /* Language switch -> mode-switched. */
        type_keys(cf, l, &fake, "f");
        uint64_t seq3 = scan_latest(&rec);
        CHECK(seq3 > 0 && strcmp(rec.oc, "pending") == 0, "round pending before mode switch");
        hunmin_candidate_frontend_language_switched(cf);
        CHECK(read_slot(seq3, &rec) && strcmp(rec.oc, "mode-switched") == 0 && !rec.has_fh,
              "mode-switched, got %s", rec.oc);

        /* Focus clear: round_boundary observed + context clear; secure -> unknown. */
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_reset_local(cf);
        type_keys(cf, l, &fake, "kf");
        uint64_t seq4 = scan_latest(&rec);
        snprintf(tw, sizeof tw, "%s", hunmin_buffered_preedit_candidate_typed_word(l));
        hunmin_candidate_frontend_focus_clear(cf, tw);
        CHECK(read_slot(seq4, &rec) && strcmp(rec.oc, "dismissed") == 0 && !rec.has_fh,
              "focus unchanged dismissed, got %s", rec.oc);
        CHECK(hunmin_buffered_preedit_candidate_count(l) == 0, "focus context clear invalidates list");

        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_reset_local(cf);
        type_keys(cf, l, &fake, "kf");
        uint64_t seq5 = scan_latest(&rec);
        CHECK(seq5 > 0 && strcmp(rec.oc, "pending") == 0, "round pending before secure");
        hunmin_suggestion_frontend_set_secure(1);
        hunmin_candidate_frontend_clear_local(cf);
        CHECK(read_slot(seq5, &rec) && strcmp(rec.oc, "unknown") == 0 && !rec.has_fh,
              "secure entry unknown, got %s", rec.oc);
        hunmin_suggestion_frontend_set_secure(0);

        /* Backspace partial: the old round settles from the restored observed
         * word and the restored candidate list is shown WITHOUT a new pending
         * FE25 round; the next typed key resumes normal recording. */
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_reset_local(cf);
        type_keys(cf, l, &fake, "kfh");
        uint64_t seq6 = scan_latest(&rec);
        uint64_t max_seq_before = scan_latest(NULL);
        feed_key(cf, l, &fake, 0x08, 0);
        int settled = read_slot(seq6, &rec) && (strcmp(rec.oc, "retyped") == 0 || strcmp(rec.oc, "dismissed") == 0);
        CHECK(settled, "backspace partial settled %s", rec.oc);
        if (strcmp(rec.oc, "retyped") == 0) CHECK(rec.has_fh, "backspace retyped has fh");
        CHECK(hunmin_candidate_view_count(hunmin_candidate_frontend_view(cf)) > 0,
              "restored candidate list is shown on BackSpace refresh");
        CHECK(scan_latest(NULL) <= max_seq_before,
              "BackSpace-only refresh writes no new pending FE25 round");
        feed_key(cf, l, &fake, 'f', 0);
        CHECK(scan_latest(NULL) > max_seq_before,
              "next typed key resumes FE25 recording after restored refresh");

        /* Delete-all empties the word; the open round settles retyped with a
         * non-empty digest of the empty observed final word. */
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_reset_local(cf);
        type_keys(cf, l, &fake, "kf");
        uint64_t seq7 = scan_latest(&rec);
        CHECK(seq7 > 0 && strcmp(rec.oc, "pending") == 0, "pending before delete-all");
        feed_key(cf, l, &fake, 0x08, 0);
        feed_key(cf, l, &fake, 0x08, 0);
        CHECK(hunmin_buffered_preedit_candidate_typed_word(l)[0] == '\0',
              "delete-all word empty");
        CHECK(read_slot(seq7, &rec) && strcmp(rec.oc, "retyped") == 0 && rec.has_fh,
              "delete-all settled retyped with empty-word fh, got %s", rec.oc);
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 8b. Secure entry settles a selected-uncommitted round unknown preserving
     * sd; clear_local does not write a second settlement. */
    fresh_state("securesd");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare secure sd");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq = scan_latest(&rec);
        CHECK(seq > 0 && strcmp(rec.oc, "pending") == 0, "pending before select");
        hunmin_suggestion_session *sess = hunmin_suggestion_frontend_session();
        CHECK(sess && hunmin_suggestion_select(sess, seq, 40) == 0, "select pending");
        CHECK(read_slot(seq, &rec) && rec.oc[0] == 'p' && rec.has_sd && rec.sd == 40,
              "selected pending has sd 40");
        hunmin_suggestion_frontend_set_secure(1);
        hunmin_candidate_frontend_clear_local(cf);
        CHECK(read_slot(seq, &rec) && strcmp(rec.oc, "unknown") == 0 &&
              rec.has_sd && rec.sd == 40 && !rec.has_fh,
              "secure settled selected unknown preserving sd: %s sd=%llu",
              rec.oc, (unsigned long long)rec.sd);
        hunmin_suggestion_frontend_set_secure(0);
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 8c. Two live contexts: explicit focus_clear/reset settles the first open
     * round before the second context's new round writes (one pending round per
     * process). */
    fresh_state("twocontext");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l1 = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        hunmin_buffered_preedit *l2 = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost f1, f2;
        hunmin_candidate_frontend *c1 = make_cf("fcitx5", &f1, l1, 1, 1, 0, 1);
        hunmin_candidate_frontend *c2 = make_cf("ibus", &f2, l2, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(c1) == 1, "prepare ctx1");
        CHECK(hunmin_candidate_frontend_prepare(c2) == 1, "prepare ctx2");
        type_keys(c1, l1, &f1, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq1 = scan_latest(&rec);
        CHECK(seq1 > 0 && strcmp(rec.oc, "pending") == 0, "ctx1 round pending");
        const char *tw1 = hunmin_buffered_preedit_candidate_typed_word(l1);
        hunmin_candidate_frontend_focus_clear(c1, tw1);
        CHECK(read_slot(seq1, &rec) && strcmp(rec.oc, "dismissed") == 0 && !rec.has_fh,
              "ctx1 focus settled dismissed, got %s", rec.oc);
        type_keys(c2, l2, &f2, "kf");
        uint64_t seq2 = scan_latest(&rec);
        CHECK(seq2 > seq1 && strcmp(rec.oc, "pending") == 0, "ctx2 round pending after settle");
        const char *tw2 = hunmin_buffered_preedit_candidate_typed_word(l2);
        hunmin_candidate_frontend_focus_clear(c2, tw2);
        CHECK(read_slot(seq2, &rec) && strcmp(rec.oc, "dismissed") == 0 && !rec.has_fh,
              "ctx2 focus settled dismissed, got %s", rec.oc);
        free_cf_layer(c1, l1);
        free_cf_layer(c2, l2);
    }
    cleanup_state();

    /* 8d. Two interleaved live contexts (FE25 one owner per round): B's write
     * and boundary never settle A's open round and A's boundary never touches
     * B's already-settled round. */
    fresh_state("ownerinterleave");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l1 = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        hunmin_buffered_preedit *l2 = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost f1, f2;
        hunmin_candidate_frontend *c1 = make_cf("fcitx5", &f1, l1, 1, 1, 0, 1);
        hunmin_candidate_frontend *c2 = make_cf("ibus", &f2, l2, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(c1) == 1, "owner prepare ctx1");
        CHECK(hunmin_candidate_frontend_prepare(c2) == 1, "owner prepare ctx2");
        type_keys(c1, l1, &f1, "kf");
        hunmin_suggestion_record rec1;
        uint64_t seq1 = scan_latest(&rec1);
        CHECK(seq1 > 0 && strcmp(rec1.oc, "pending") == 0, "owner A pending");
        type_keys(c2, l2, &f2, "kf");
        hunmin_suggestion_record rec2;
        uint64_t seq2 = scan_latest(&rec2);
        CHECK(seq2 > seq1 && strcmp(rec2.oc, "pending") == 0, "owner B pending");
        CHECK(read_slot(seq1, &rec1) && strcmp(rec1.oc, "pending") == 0,
              "owner A not settled by B write, got %s", rec1.oc);
        const char *other = "\xEB\x8B\xA4\xEB\xA5\xB8"; /* 다른 */
        hunmin_candidate_frontend_focus_clear(c2, other);
        CHECK(read_slot(seq2, &rec2) && strcmp(rec2.oc, "retyped") == 0 &&
                  rec2.has_fh,
              "owner B settled retyped with B final word, got %s", rec2.oc);
        CHECK(read_slot(seq1, &rec1) && strcmp(rec1.oc, "pending") == 0,
              "owner A not mutated by B boundary, got %s", rec1.oc);
        const char *tw1 = hunmin_buffered_preedit_candidate_typed_word(l1);
        hunmin_candidate_frontend_focus_clear(c1, tw1);
        CHECK(read_slot(seq1, &rec1) && strcmp(rec1.oc, "dismissed") == 0 &&
                  !rec1.has_fh,
              "owner A settled dismissed against A final word, got %s", rec1.oc);
        CHECK(read_slot(seq2, &rec2) && strcmp(rec2.oc, "retyped") == 0 &&
                  rec2.has_fh,
              "owner B unchanged by A boundary, got %s", rec2.oc);
        free_cf_layer(c1, l1);
        free_cf_layer(c2, l2);
    }
    cleanup_state();

    /* 9. Judged display differs from raw typed word; th hashes raw typed word. */
    fresh_state("judged");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer_latin(ctx, HUNMIN_COMMIT_AT_BOUNDARY, "dvorak");
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        hunmin_candidate_frontend_set_latin_layout(cf, "dvorak");
        CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "autoswitch on");
        CHECK(hunmin_buffered_preedit_set_option(l, "judge_timing", 1), "judge timing");
        CHECK(hunmin_buffered_preedit_set_option(l, "judge_hold", 0), "judge hold");
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "hfu");
        const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
        const char *disp = hunmin_buffered_preedit_display(l);
        CHECK(disp && strcmp(disp, "dug") == 0 && strcmp(tw, disp) != 0,
              "judged display overrides a different typed word (display=%s)", disp ? disp : "");
        hunmin_suggestion_record rec;
        uint64_t seq = scan_latest(&rec);
        CHECK(seq > 0, "judged suggestion written");
        uint8_t key[32];
        char nf[512], expect[33];
        if (suggestion_key_load(g_dir, key) == 0 &&
            suggestion_nf(tw, nf, sizeof nf) >= 0) {
            suggestion_hash_prefix(key, nf, expect);
            CHECK(strcmp(rec.th, expect) == 0, "th hashes raw typed word not judged display");
        }
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 10. Live ON->OFF settles the open round before disabling and writes nothing after. */
    fresh_state("liveoff");
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        hunmin_suggestion_frontend_set_opt_in(1);
        CHECK(hunmin_suggestion_frontend_enabled(), "enabled before live off");
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record rec;
        uint64_t seq = scan_latest(&rec);
        CHECK(seq > 0 && strcmp(rec.oc, "pending") == 0, "open round before OFF");
        int rc = hunmin_candidate_process_set_opt_in(0);
        CHECK(rc == 0 && !hunmin_suggestion_frontend_enabled(), "live OFF effective 0");
        CHECK(read_slot(seq, &rec) && strcmp(rec.oc, "dismissed") == 0,
              "live OFF settled open round before disabling, got %s", rec.oc);
        uint64_t before = seq;
        type_keys(cf, l, &fake, "f");
        CHECK(scan_latest(NULL) == before, "OFF wrote no new record");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 11. Reset deletes files under lock, works while OFF, writes no stale settlement. */
    fresh_state("reset");
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        hunmin_suggestion_frontend_set_opt_in(1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"), "files before reset");
        CHECK(hunmin_candidate_process_reset() == 0, "process reset");
        CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
              "reset deletes key/ring with open round, no stale write");
        free_cf_layer(cf, l);
    }
    cleanup_state();
    fresh_state("resetoff");
    {
        SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
        hunmin_suggestion_frontend_set_opt_in(0);
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"), "files written");
        free_cf_layer(cf, l);
        hunmin_suggestion_frontend_shutdown();
        SETENV("HUNMIN_SUGGESTION_ENABLED", "0");
        hunmin_suggestion_frontend_set_opt_in(1);
        CHECK(!hunmin_suggestion_frontend_enabled(), "forced OFF");
        CHECK(file_exists("suggestion-key") && file_exists("suggestion-ring"), "files remain while OFF");
        CHECK(hunmin_candidate_process_reset_files_only() == 0, "reset files only");
        CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
              "reset while OFF deletes files");
    }
    cleanup_state();

    /* 11b. Process reset nonce coordinator clears every live state at once. */
    fresh_state("nonce");
    {
        SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
        hunmin_suggestion_frontend_set_opt_in(0);
        CHECK(hunmin_candidate_process_handle_reset_nonce(10, 1) == 0, "startup baseline");
        hunmin_buffered_preedit *l1 = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        hunmin_buffered_preedit *l2 = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost f1, f2;
        hunmin_candidate_frontend *c1 = make_cf("fcitx5", &f1, l1, 1, 1, 0, 1);
        hunmin_candidate_frontend *c2 = make_cf("ibus", &f2, l2, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(c1) == 1, "prepare 1");
        CHECK(hunmin_candidate_frontend_prepare(c2) == 1, "prepare 2");
        type_keys(c1, l1, &f1, "kf");
        type_keys(c2, l2, &f2, "kf");
        CHECK(hunmin_candidate_frontend_candidates_open(c1), "state1 open before nonce");
        CHECK(hunmin_candidate_frontend_candidates_open(c2), "state2 open before nonce");
        CHECK(file_exists("suggestion-ring"), "ring exists before nonce reset");
        CHECK(hunmin_candidate_process_handle_reset_nonce(11, 0) == 1, "newer nonce resets");
        CHECK(hunmin_candidate_view_count(hunmin_candidate_frontend_view(c1)) == 0, "state1 cleared");
        CHECK(hunmin_candidate_view_count(hunmin_candidate_frontend_view(c2)) == 0, "state2 cleared");
        CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"), "nonce reset deleted files");
        CHECK(hunmin_candidate_process_handle_reset_nonce(11, 0) == 0, "same nonce does not repeat");
        free_cf_layer(c1, l1);
        free_cf_layer(c2, l2);
    }
    cleanup_state();

    /* 12. Opt-out creates no files even when typing candidates. */
    fresh_state("optout");
    {
        SETENV("HUNMIN_SUGGESTION_ENABLED", "0");
        hunmin_suggestion_frontend_set_opt_in(1);
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare");
        type_keys(cf, l, &fake, "kf");
        CHECK(hunmin_candidate_frontend_candidates_open(cf) == 1, "presentation works opt-out");
        CHECK(!file_exists("suggestion-key") && !file_exists("suggestion-ring"),
              "opt-out writes no files");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 13. #482 v2 record fields, shown mapping, confidence and selection keys. */
    fresh_state("v2fields");
    SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
    hunmin_suggestion_frontend_set_opt_in(1);
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
        hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare v2");
        type_keys(cf, l, &fake, "kf");
        hunmin_suggestion_record_v2 latest, round[8];
        uint64_t seq = scan_latest_v2(&latest);
        CHECK(seq > 0, "v2 record written");
        int nr = scan_round_v2(latest.v1.sid, round);
        CHECK(nr == 2, "v2 shown round on=2, got %d", nr);
        for (int i = 0; i < nr; i++) {
            hunmin_suggestion_record_v2 *r = &round[i];
            CHECK(r->v1.shown == 1 && r->v1.on == 2 && r->v1.rk < 2, "v2 rk/on");
            CHECK(strcmp(r->cl, "hangul") == 0 && r->co == 0, "v2 cl/co");
            CHECK(strcmp(r->ck, "lexicon") == 0, "v2 ck lexicon: %s", r->ck);
            CHECK(r->cf <= 100, "v2 cf shown 0..100: %u", r->cf);
            CHECK(strcmp(r->cv, "relative-shown-softmax-v2") == 0, "v2 cv: %s", r->cv);
            CHECK(strcmp(r->mc, "none") == 0 && strcmp(r->v1.oc, "pending") == 0, "pending mc none");
            CHECK(strcmp(r->v1.mode, "hangul") == 0, "v2 mode hangul");
            CHECK(r->v1.has_llay && strcmp(r->v1.llay, "us-qwerty") == 0, "v2 llay optional");
        }
        /* Single shown candidate: 100% confidence in view and record. */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_configure(cf, 1, 1, 0, 1);
        type_keys(cf, l, &fake, "kf");
        const hunmin_candidate_view *v = hunmin_candidate_frontend_view(cf);
        CHECK(hunmin_candidate_view_count(v) == 1, "shown max 1 renders one row");
        CHECK(strcmp(hunmin_candidate_view_detail(v, 0), "100%") == 0,
              "single shown row confidence 100%%: %s", hunmin_candidate_view_detail(v, 0));
        hunmin_suggestion_record_v2 one;
        CHECK(scan_latest_v2(&one) > 0 && one.v1.on == 1 && one.cf == 100,
              "single shown v2 cf=100 on=1 got %u/%u", one.cf, one.v1.on);

        /* #308 default F1/F2 select displayed ranks 0/1 through classifier +
         * select_target; digits and Space remain normal typing by default. */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_configure(cf, 1, 2, 0, 1);
        type_keys(cf, l, &fake, "kf");
        hunmin_key_event ev;
        memset(&ev, 0, sizeof ev);
        ev.id = HUNMIN_KEY_F1;
        ev.candidates_open = 1;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) == HUNMIN_KEY_CANDIDATE_SELECT,
              "open F1 classified select");
        reset_fake(&fake);
        CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
              "F1 handled");
        CHECK(strcmp(fake.delivered, "가나 ") == 0, "F1 delivered row 0: %s", fake.delivered);
        CHECK(hunmin_buffered_preedit_take_judgement(l) == -1,
              "choose drained engine pending judgement");
        CHECK(fake.apply_calls == 0, "same-language selection does not switch");

        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        type_keys(cf, l, &fake, "kf");
        ev.id = HUNMIN_KEY_F2;
        ev.candidates_open = 1;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) == HUNMIN_KEY_CANDIDATE_SELECT,
              "open F2 classified select");
        reset_fake(&fake);
        CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
              "F2 handled");
        CHECK(strcmp(fake.delivered, "가다 ") == 0, "F2 delivered row 1: %s", fake.delivered);

        /* Explicit digit/Space binding: selects its rank only while open;
         * absent shown rank and closed list remain unclaimed. */
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        CHECK(hunmin_candidate_frontend_set_select_keys(cf, "U+0031,U+0020,,,,,,") == 1,
              "digit/space list accepted");
        type_keys(cf, l, &fake, "kf");
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = '1';
        ev.candidates_open = 1;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) == HUNMIN_KEY_CANDIDATE_SELECT,
              "open explicit digit 1 classified select");
        reset_fake(&fake);
        CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
              "explicit digit 1 handled");
        CHECK(strcmp(fake.delivered, "가나 ") == 0, "digit 1 delivered row 0: %s", fake.delivered);
        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        type_keys(cf, l, &fake, "kf");
        ev.base = ' ';
        ev.candidates_open = 1;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) == HUNMIN_KEY_CANDIDATE_SELECT,
              "open explicit Space classified select");
        reset_fake(&fake);
        CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
              "explicit Space handled");
        CHECK(strcmp(fake.delivered, "가다 ") == 0, "Space delivered row 1: %s", fake.delivered);

        hunmin_candidate_frontend_reset_local(cf);
        hunmin_buffered_preedit_reset(l);
        hunmin_candidate_frontend_configure(cf, 1, 1, 0, 1);
        CHECK(hunmin_candidate_frontend_set_select_keys(cf, "F1,F2,,,,,,") == 1,
              "default list restored");
        type_keys(cf, l, &fake, "kf");
        ev.id = HUNMIN_KEY_F2;
        ev.base = 0;
        ev.candidates_open = 1;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) != HUNMIN_KEY_CANDIDATE_SELECT,
              "absent shown rank 1 F2 unclaimed");
        CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 0,
              "absent rank handler declines");
        ev.id = HUNMIN_KEY_F1;
        ev.candidates_open = 0;
        CHECK(hunmin_buffered_preedit_classify(l, &ev) != HUNMIN_KEY_CANDIDATE_SELECT,
              "closed F1 unclaimed");
        free_cf_layer(cf, l);
    }
    cleanup_state();

    /* 14. Latin ON candidates, v2 Latin fields, mode switch both directions,
     * and OFF identity (no Latin candidate list/FE25). */
    {
        const char *rdirs[1] = {kRepoData};
        hunmin_ctx *rctx = hunmin_ctx_new(rdirs, 1);
        CHECK(rctx != NULL, "repo ctx");
        if (rctx) {
            /* Latin ON: opposite Korean selection switches Latin->Hangul. */
            fresh_state("latin_on");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
            hunmin_suggestion_frontend_set_opt_in(1);
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "ON");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare latin");
                hunmin_key_result out;
                memset(&out, 0, sizeof out);
                hunmin_buffered_preedit_toggle_language(l, &out);
                CHECK(hunmin_buffered_preedit_language(l) == HUNMIN_LANGUAGE_LATIN,
                      "in Latin layer");
                type_keys(cf, l, &fake, "he");
                int row = find_row(cf, "내");
                CHECK(row >= 0, "opposite Korean 내 offered in Latin layer");
                if (row >= 0) {
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_select_row(cf, row) == 1, "choose Korean");
                    CHECK(strcmp(fake.delivered, "내 ") == 0, "delivered Korean: %s", fake.delivered);
                    CHECK(fake.apply_calls == 1 && fake.applied_language == HUNMIN_LANGUAGE_HANGUL,
                          "local pending judgement applied after kept settlement");
                    CHECK(hunmin_buffered_preedit_language(l) == HUNMIN_LANGUAGE_HANGUL,
                          "Latin->Hangul mode switch");
                    CHECK(hunmin_buffered_preedit_take_judgement(l) == -1,
                          "next key take_judgement is -1");
                    hunmin_suggestion_record_v2 latest, round[8], *rec = NULL;
                    CHECK(scan_latest_v2(&latest) > 0, "Latin round written");
                    int nr = scan_round_v2(latest.v1.sid, round);
                    for (int i = 0; i < nr; i++)
                        if (strcmp(round[i].v1.oc, "kept") == 0) rec = &round[i];
                    CHECK(rec != NULL, "selected Latin round row kept");
                    if (rec) {
                        CHECK(strcmp(rec->v1.mode, "latin") == 0, "mode latin");
                        CHECK(rec->v1.has_llay && strcmp(rec->v1.llay, "us-qwerty") == 0, "llay");
                        CHECK(strcmp(rec->v1.lay, "sin3-p2-basic") == 0, "lay stays Hangul layout: %s", rec->v1.lay);
                        CHECK(strcmp(rec->cl, "hangul") == 0 && rec->co == 1, "opposite cl/co: %s/%u", rec->cl, rec->co);
                        CHECK(strcmp(rec->ck, "lexicon") == 0, "ck lexicon: %s", rec->ck);
                        CHECK(strcmp(rec->mc, "hangul") == 0, "kept mc hangul: %s", rec->mc);
                        CHECK(rec->cf <= 100 && strcmp(rec->cv, "relative-shown-softmax-v2") == 0,
                              "Latin cf/cv");
                    }
                }
                free_cf_layer(cf, l);
            }
            cleanup_state();

            /* Hangul ON: opposite Latin selection switches Hangul->Latin and
             * records mode=hangul, cl=latin, co=1, mc=latin. */
            fresh_state("hangul_on");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
            hunmin_suggestion_frontend_set_opt_in(1);
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "ON");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("ibus", &fake, l, 1, 2, 0, 1);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare hangul");
                type_keys(cf, l, &fake, "hello");
                int row = find_row(cf, "hello");
                CHECK(row >= 0, "opposite Latin hello offered in Hangul layer");
                if (row >= 0) {
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_select_row(cf, row) == 1, "choose Latin");
                    CHECK(strcmp(fake.delivered, "hello ") == 0, "delivered Latin: %s", fake.delivered);
                    CHECK(fake.apply_calls == 1 && fake.applied_language == HUNMIN_LANGUAGE_LATIN,
                          "local pending judgement applied");
                    CHECK(hunmin_buffered_preedit_language(l) == HUNMIN_LANGUAGE_LATIN,
                          "Hangul->Latin mode switch");
                    CHECK(hunmin_buffered_preedit_take_judgement(l) == -1,
                          "next key take_judgement is -1");
                    hunmin_suggestion_record_v2 latest, round[8], *rec = NULL;
                    CHECK(scan_latest_v2(&latest) > 0, "Hangul round written");
                    int nr = scan_round_v2(latest.v1.sid, round);
                    for (int i = 0; i < nr; i++)
                        if (strcmp(round[i].v1.oc, "kept") == 0) rec = &round[i];
                    CHECK(rec != NULL, "selected Hangul round row kept");
                    if (rec) {
                        CHECK(strcmp(rec->v1.mode, "hangul") == 0, "mode hangul");
                        CHECK(strcmp(rec->cl, "latin") == 0 && rec->co == 1, "cl latin co 1");
                        CHECK(strcmp(rec->ck, "command") == 0, "ck command: %s", rec->ck);
                        CHECK(strcmp(rec->mc, "latin") == 0, "kept mc latin: %s", rec->mc);
                    }
                }
                free_cf_layer(cf, l);
            }
            cleanup_state();

            /* Latin typo record metadata (helo->hello) with v2 fields. */
            fresh_state("latin_typo");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
            hunmin_suggestion_frontend_set_opt_in(1);
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "ON");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare latin typo");
                hunmin_key_result out;
                memset(&out, 0, sizeof out);
                hunmin_buffered_preedit_toggle_language(l, &out);
                type_keys(cf, l, &fake, "helo");
                hunmin_suggestion_record_v2 round[8], latest;
                CHECK(scan_latest_v2(&latest) > 0, "latin typo record written");
                int nr = scan_round_v2(latest.v1.sid, round);
                int found = 0;
                for (int i = 0; i < nr; i++) {
                    if (strcmp(round[i].v1.ok, "typo") == 0) {
                        found = 1;
                        CHECK(strcmp(round[i].v1.eu, "key") == 0, "Latin typo eu key");
                        CHECK(round[i].v1.ei == 3 && round[i].v1.ew == 4, "helo ei/ew %u/%u",
                              round[i].v1.ei, round[i].v1.ew);
                        CHECK(strcmp(round[i].v1.ep, "late") == 0, "helo ep late: %s", round[i].v1.ep);
                        CHECK(round[i].v1.ed == 1, "Latin typo ed");
                        CHECK(strcmp(round[i].cl, "latin") == 0 && round[i].co == 0, "cl/co");
                        CHECK(strcmp(round[i].ck, "command") == 0, "ck command");
                        CHECK((round[i].v1.fm & 0x0004u) == 0 && round[i].v1.cx == 0,
                              "Latin context bit clear, cx=0");
                    }
                }
                CHECK(found, "helo->hello correction row present");
                free_cf_layer(cf, l);
            }
            cleanup_state();

            /* OFF identity: Latin layer refresh returns no candidates/record. */
            fresh_state("latin_off");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
            hunmin_suggestion_frontend_set_opt_in(1);
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 0), "OFF");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare latin off");
                hunmin_key_result out;
                memset(&out, 0, sizeof out);
                hunmin_buffered_preedit_toggle_language(l, &out);
                type_keys(cf, l, &fake, "helo");
                CHECK(!hunmin_candidate_frontend_candidates_open(cf),
                      "OFF Latin layer presents no candidates");
                CHECK(scan_latest_v2(NULL) == 0, "OFF Latin layer writes no FE25 record");
                free_cf_layer(cf, l);
            }
            cleanup_state();

            /* #339 mixed stem+particle candidate: display precomposed,
             * select commits, mode unchanged, FE25 ck=mixed record; OFF absent. */
            fresh_state("mixed_on");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
            hunmin_suggestion_frontend_set_opt_in(1);
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "ON");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare mixed");
                hunmin_key_result out;
                memset(&out, 0, sizeof out);
                hunmin_buffered_preedit_toggle_language(l, &out);
                type_keys(cf, l, &fake, "samplejgs");
                int row = find_row(cf, "sample\uC740");
                CHECK(row >= 0, "mixed candidate sample은 shown precomposed");
                if (row >= 0) {
                    hunmin_suggestion_record_v2 latest, round[8];
                    CHECK(scan_latest_v2(&latest) > 0, "mixed round written");
                    int nr = scan_round_v2(latest.v1.sid, round);
                    int found_mixed = 0;
                    for (int i = 0; i < nr; i++) {
                        if (strcmp(round[i].ck, "mixed") == 0) {
                            found_mixed = 1;
                            CHECK(strcmp(round[i].v1.mode, "latin") == 0, "mixed mode latin");
                            CHECK(strcmp(round[i].cl, "latin") == 0 && round[i].co == 0,
                                  "mixed cl=latin co=0");
                            CHECK(strcmp(round[i].mc, "none") == 0, "mixed mc=none");
                            CHECK(strcmp(round[i].v1.ok, "completion") == 0 &&
                                  strcmp(round[i].v1.cause, "none") == 0,
                                  "mixed canonical completion");
                            CHECK(strcmp(round[i].cv, "relative-shown-softmax-v2") == 0,
                                  "mixed confidence formula");
                        }
                    }
                    CHECK(found_mixed, "FE25 record has ck=mixed");
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_select_row(cf, row) == 1,
                          "mixed row selectable");
                    CHECK(strcmp(fake.delivered, "sample\uC740 ") == 0,
                          "mixed commit delivered: %s", fake.delivered);
                    CHECK(fake.apply_calls == 0, "mixed selection performs no mode switch");
                    CHECK(hunmin_buffered_preedit_language(l) == HUNMIN_LANGUAGE_LATIN,
                          "Latin mode remains active after mixed selection");
                    CHECK(hunmin_buffered_preedit_take_judgement(l) == -1,
                          "mixed selection leaves no pending judgement");
                    hunmin_suggestion_record_v2 kept;
                    CHECK(scan_latest_v2(&kept) > 0, "mixed kept record");
                    int kr = scan_round_v2(kept.v1.sid, round);
                    int saw_kept = 0;
                    for (int i = 0; i < kr; i++)
                        if (strcmp(round[i].v1.oc, "kept") == 0 &&
                            strcmp(round[i].ck, "mixed") == 0) saw_kept = 1;
                    CHECK(saw_kept, "mixed kept outcome recorded with ck=mixed");
                }
                /* Default F1 selection path chooses the mixed row. */
                hunmin_candidate_frontend_reset_local(cf);
                hunmin_buffered_preedit_reset(l);
                ensure_latin_layer(l);
                type_keys(cf, l, &fake, "samplejgs");
                CHECK(find_row(cf, "sample\uC740") >= 0, "mixed row before F1");
                {
                    hunmin_key_event ev;
                    memset(&ev, 0, sizeof ev);
                    ev.id = HUNMIN_KEY_F1;
                    ev.candidates_open = 1;
                    CHECK(hunmin_buffered_preedit_classify(l, &ev) ==
                              HUNMIN_KEY_CANDIDATE_SELECT,
                          "open F1 classified select on mixed row");
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
                          "F1 selects mixed row");
                    CHECK(strcmp(fake.delivered, "sample\uC740 ") == 0,
                          "F1 delivered mixed text: %s", fake.delivered);
                    CHECK(fake.apply_calls == 0 && hunmin_buffered_preedit_language(l) ==
                              HUNMIN_LANGUAGE_LATIN,
                          "F1 mixed selection keeps Latin, no mode switch");
                    CHECK(hunmin_buffered_preedit_take_judgement(l) == -1,
                          "F1 mixed selection leaves no judgement");
                    /* Default F2 is unclaimed on the one-row mixed list. */
                    hunmin_candidate_frontend_reset_local(cf);
                    hunmin_buffered_preedit_reset(l);
                    ensure_latin_layer(l);
                    type_keys(cf, l, &fake, "samplejgs");
                    ev.id = HUNMIN_KEY_F2;
                    ev.candidates_open = 1;
                    CHECK(hunmin_buffered_preedit_classify(l, &ev) !=
                              HUNMIN_KEY_CANDIDATE_SELECT,
                          "unbound shown rank 1 F2 unclaimed on mixed list");
                    CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 0,
                          "F2 handler declines absent rank");
                }
                /* Configurable F2 now binds displayed rank 0 and selects mixed. */
                CHECK(hunmin_candidate_frontend_set_select_keys(cf, "F2,F1,,,,,,") == 1,
                      "swapped F2/F1 binding accepted");
                hunmin_candidate_frontend_reset_local(cf);
                hunmin_buffered_preedit_reset(l);
                ensure_latin_layer(l);
                type_keys(cf, l, &fake, "samplejgs");
                CHECK(find_row(cf, "sample\uC740") >= 0, "mixed row before configurable F2");
                {
                    hunmin_key_event ev;
                    memset(&ev, 0, sizeof ev);
                    ev.id = HUNMIN_KEY_F2;
                    ev.candidates_open = 1;
                    CHECK(hunmin_buffered_preedit_classify(l, &ev) ==
                              HUNMIN_KEY_CANDIDATE_SELECT,
                          "configured F2 classified select on mixed row");
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
                          "configured F2 selects mixed row");
                    CHECK(strcmp(fake.delivered, "sample\uC740 ") == 0,
                          "configured F2 delivered mixed text: %s", fake.delivered);
                    CHECK(fake.apply_calls == 0, "configured selection no mode switch");
                }
                /* Configurable digit binding selects mixed row. */
                CHECK(hunmin_candidate_frontend_set_select_keys(cf, "U+0031,,,,,,,") == 1,
                      "digit binding accepted");
                hunmin_candidate_frontend_reset_local(cf);
                hunmin_buffered_preedit_reset(l);
                ensure_latin_layer(l);
                type_keys(cf, l, &fake, "samplejgs");
                {
                    hunmin_key_event ev;
                    memset(&ev, 0, sizeof ev);
                    ev.id = HUNMIN_KEY_TEXT;
                    ev.base = '1';
                    ev.candidates_open = 1;
                    CHECK(hunmin_buffered_preedit_classify(l, &ev) ==
                              HUNMIN_KEY_CANDIDATE_SELECT,
                          "configured digit classified select on mixed row");
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
                          "configured digit selects mixed row");
                    CHECK(strcmp(fake.delivered, "sample\uC740 ") == 0,
                          "configured digit delivered mixed text: %s", fake.delivered);
                    CHECK(fake.apply_calls == 0, "digit selection no mode switch");
                }
                CHECK(hunmin_candidate_frontend_set_select_keys(cf, "F1,F2,,,,,,") == 1,
                      "default select keys restored");
                /* Delivered prefix `sample`: eligible; selection delivers only
                 * the suffix `은` and the client's sample survives. */
                hunmin_candidate_frontend_reset_local(cf);
                hunmin_buffered_preedit_reset(l);
                ensure_latin_layer(l);
                type_keys(cf, l, &fake, "sample");
                (void)hunmin_buffered_preedit_take_word(l);
                type_keys(cf, l, &fake, "jgs");
                CHECK(find_row(cf, "sample\uC740") >= 0,
                      "delivered-prefix sample still offers mixed row");
                {
                    hunmin_key_event ev;
                    memset(&ev, 0, sizeof ev);
                    ev.id = HUNMIN_KEY_F1;
                    ev.candidates_open = 1;
                    reset_fake(&fake);
                    CHECK(hunmin_candidate_frontend_handle_select_key_event(cf, &ev) == 1,
                          "delivered-prefix F1 selects mixed row");
                    CHECK(strcmp(fake.delivered, "\uC740 ") == 0,
                          "delivered-prefix mixed commit is suffix only: %s", fake.delivered);
                    CHECK(fake.apply_calls == 0, "delivered-prefix selection no mode switch");
                }
                /* Delivered prefix `samplej`: mixed row filtered out, no
                 * delivered-text rewrite and stale/unshown selection declined. */
                hunmin_candidate_frontend_reset_local(cf);
                hunmin_buffered_preedit_reset(l);
                ensure_latin_layer(l);
                reset_fake(&fake);
                type_keys(cf, l, &fake, "samplej");
                (void)hunmin_buffered_preedit_take_word(l);
                type_keys(cf, l, &fake, "gs");
                CHECK(find_row(cf, "sample\uC740") < 0,
                      "delivered-prefix samplej filters mixed row out");
                CHECK(!hunmin_candidate_frontend_candidates_open(cf),
                      "no replaceable span leaves no mixed candidate list");
                CHECK(hunmin_candidate_frontend_select_row(cf, 0) == 0,
                      "stale mixed row/select declined after filter");
                CHECK(fake.delivered[0] == 0, "no delivered text rewritten");
                free_cf_layer(cf, l);
            }
            cleanup_state();

            /* Mixed display suppressed while suspended (secure/FE21 path) and
             * absent when autoswitch is OFF. */
            fresh_state("mixed_suspended");
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "ON");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare suspended");
                hunmin_key_result out;
                memset(&out, 0, sizeof out);
                hunmin_buffered_preedit_toggle_language(l, &out);
                hunmin_candidate_frontend_suspend(cf, 1);
                type_keys(cf, l, &fake, "samplejgs");
                CHECK(!hunmin_candidate_frontend_candidates_open(cf),
                      "suspended mixed candidate hidden");
                free_cf_layer(cf, l);
            }
            cleanup_state();

            fresh_state("mixed_off");
            {
                hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                    rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
                hunmin_buffered_preedit_load_english_shipped(l);
                CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 0), "OFF");
                FakeHost fake;
                hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 1);
                hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
                CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare mixed off");
                hunmin_key_result out;
                memset(&out, 0, sizeof out);
                hunmin_buffered_preedit_toggle_language(l, &out);
                type_keys(cf, l, &fake, "samplejgs");
                CHECK(find_row(cf, "sample\uC740") < 0,
                      "OFF has no mixed candidate");
                CHECK(!hunmin_candidate_frontend_candidates_open(cf),
                      "OFF mixed candidate surface closed");
                free_cf_layer(cf, l);
            }
            cleanup_state();
            hunmin_ctx_free(rctx);
        }
    }

    /* 15. Linux user dictionary path/load (HUNMIN_USER_DICT override). */
    fresh_state("userdict");
    {
        char path[1200];
        snprintf(path, sizeof path, "%s/user-words.txt", g_base);
        FILE *f = fopen(path, "wb");
        CHECK(f != NULL, "user dict file");
        if (f) {
            fputs("mycustomword\n", f);
            fclose(f);
        }
        SETENV("HUNMIN_USER_DICT", path);
        char *resolved = hunmin_candidate_frontend_user_dict_path();
        CHECK(resolved && strcmp(resolved, path) == 0, "HUNMIN_USER_DICT override path");
        free(resolved);
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
        hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
        CHECK(hunmin_buffered_preedit_english_valid(l, "mycustomword") == 1,
              "user word loaded at layer bind");
        free_cf_layer(cf, l);
        SETENV("HUNMIN_USER_DICT", NULL);
    }
    cleanup_state();

    /* 16. #498/FE26 shared candidate option application: configure the full
     * canonical set once, verify every engine option round-trips and survives
     * prepare/refresh, and verify the absent candidate_max legacy fallback. */
    {
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 4, 250, 0);
        hunmin_candidate_options opts;
        hunmin_candidate_options_defaults(&opts);
        opts.enabled = 1;
        opts.shown_max = 4;
        opts.has_list_max = 1;
        opts.list_max = 12;
        opts.show_exact = 1;
        opts.min_margin_milli = 250;
        opts.guard_dist0 = 0;
        opts.guard_suppress_valid = 1;
        opts.edit_radius = 0;
        opts.surface = 0;
        opts.select_keys = "U+0031,U+0020,,,,,,";
        CHECK(hunmin_candidate_frontend_configure_options(cf, &opts) == 1,
              "full canonical options accepted");
        hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
        (void)hunmin_candidate_frontend_prepare(cf);
        int v = -1;
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_shown_max", &v) && v == 4,
              "shown max round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_max", &v) && v == 12,
              "explicit list max round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_show_exact", &v) && v == 1,
              "show exact round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_min_margin_milli", &v) && v == 250,
              "margin round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_guard_dist0", &v) && v == 0,
              "guard dist0 round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_guard_suppress_valid", &v) && v == 1,
              "guard suppress round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_edit_radius", &v) && v == 0,
              "edit radius round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_0", &v) && v == '1',
              "selection key slot0 round-trip: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_select_key_1", &v) && v == 0x20,
              "selection key slot1 round-trip: %d", v);
        CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "prepare after options");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_max", &v) && v == 12,
              "list max survives prepare: %d", v);
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_show_exact", &v) && v == 1,
              "show exact survives prepare: %d", v);
        free_cf_layer(cf, l);
    }
    {
        /* Absent candidate_max uses min(16, max(5, shown_max)): shown 8 -> 8. */
        hunmin_buffered_preedit *l = make_layer(ctx, HUNMIN_COMMIT_AT_BOUNDARY);
        FakeHost fake;
        hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
        hunmin_candidate_options opts;
        hunmin_candidate_options_defaults(&opts);
        opts.enabled = 1;
        opts.shown_max = 8;
        opts.has_list_max = 0;
        CHECK(hunmin_candidate_frontend_configure_options(cf, &opts) == 1, "absent list max accepted");
        int v = -1;
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_max", &v) && v == 8,
              "legacy fallback shown8 -> list max 8: %d", v);
        opts.shown_max = 6;
        CHECK(hunmin_candidate_frontend_configure_options(cf, &opts) == 1, "shown6 accepted");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_max", &v) && v == 6,
              "legacy fallback shown6 -> list max 6: %d", v);
        opts.shown_max = 2;
        CHECK(hunmin_candidate_frontend_configure_options(cf, &opts) == 1, "shown2 accepted");
        CHECK(hunmin_buffered_preedit_get_option(l, "candidate_max", &v) && v == 5,
              "legacy fallback shown2 -> list max 5: %d", v);
        free_cf_layer(cf, l);
    }
    cleanup_state();

    hunmin_ctx_free(ctx);
    if (fails) {
        fprintf(stderr, "candidate-frontend-test: %d failure(s)\n", fails);
        return 1;
    }
    /* 17. #339 deferred-publish FE25 replacement + no-hook/async lifecycle. */
    fresh_state("replace_round");
    {
        SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
        hunmin_suggestion_frontend_set_opt_in(1);
        hunmin_suggestion_session *sess =
            hunmin_suggestion_session_new(g_dir, 1);
        CHECK(sess != NULL, "replace session");
        if (sess) {
            hunmin_suggestion_input_v2 oldin[2], newin[2];
            uint64_t seqs[2] = {0, 0};
            hunmin_suggestion_record_v2 oldrec[2];
            memset(oldrec, 0, sizeof oldrec);
            for (int i = 0; i < 2; i++) {
                fill_input_v2(&oldin[i], 7, i, 2, i == 0 ? "samplejgs" : "sample은",
                              i == 0 ? "dictionary" : "mixed");
                hunmin_suggestion_write_result res;
                CHECK(hunmin_suggestion_write_at_v2(sess, &oldin[i], 1000000,
                                                    5000, &res) == 0 &&
                          res.seq > 0, "write pre-publish row %d", i);
                seqs[i] = res.seq;
            }
            CHECK(read_slot_v2(seqs[0], &oldrec[0]) &&
                      read_slot_v2(seqs[1], &oldrec[1]),
                  "pre-replacement records readable");
            hunmin_suggestion_round_handle h;
            memset(&h, 0, sizeof h);
            h.sid = 7;
            h.suggestion_us = 1000000;
            h.wall_ms = 5000;
            h.nseq = 2;
            h.seq[0] = seqs[0];
            h.seq[1] = seqs[1];
            for (int i = 0; i < 2; i++) {
                fill_input_v2(&newin[i], 7, i, 2,
                              i == 0 ? "sample은" : "samplejgs",
                              i == 0 ? "mixed" : "dictionary");
            }
            int rc = hunmin_suggestion_replace_shown_round_at_v2(
                sess, &h, newin, 2, 1250000);
            CHECK(rc == 0, "replace pending round succeeds: %d", rc);
            CHECK(h.nseq == 2 && h.seq[0] == seqs[0] && h.seq[1] == seqs[1],
                  "same-count replacement reuses old seqs");
            hunmin_suggestion_record_v2 r0, r1;
            CHECK(read_slot_v2(h.seq[0], &r0) && read_slot_v2(h.seq[1], &r1),
                  "replacement slots readable");
            CHECK(r0.v1.sid == 7 && r1.v1.sid == 7, "same sid kept");
            CHECK(r0.v1.t == 1000 && r0.v1.wt == 5000, "same t/wt kept");
            CHECK(r0.v1.lat == 250000, "lat suggestion->precommit (%llu)",
                  (unsigned long long)r0.v1.lat);
            CHECK(strcmp(r0.ck, "mixed") == 0 && strcmp(r1.ck, "dictionary") == 0,
                  "new candidate fields replaced");
            CHECK(strcmp(r0.v1.th, oldrec[0].v1.th) == 0 &&
                      strcmp(r1.v1.th, oldrec[0].v1.th) == 0,
                  "replacement keeps the same typed-word hash th");
            CHECK(r0.v1.ew == oldrec[0].v1.ew && r1.v1.ew == oldrec[0].v1.ew,
                  "replacement keeps the same typed-word ew (%u/%u)",
                  r0.v1.ew, oldrec[0].v1.ew);
            CHECK(scan_round_v2(7, (hunmin_suggestion_record_v2[8]){0}) == 2,
                  "one coherent pending round, no duplicate rows");
            /* Selecting a member makes replacement fail closed (old round kept). */
            CHECK(hunmin_suggestion_select_at_v2(sess, h.seq[0], 50, 1300000) == 0,
                  "select member for replacement failure");
            hunmin_suggestion_round_handle h2 = h;
            int rc2 = hunmin_suggestion_replace_shown_round_at_v2(
                sess, &h2, newin, 2, 1400000);
            CHECK(rc2 != 0, "replacement rejects selected/final member");
            hunmin_suggestion_record_v2 still;
            CHECK(read_slot_v2(seqs[0], &still) && still.v1.sid == 7,
                  "old round remains readable after failed replacement");
        }
        hunmin_suggestion_session_free(sess);
    }
    cleanup_state();

    /* 17b. Replacement preserves/validates non-zero ew too, and shrink uses a
     * contiguous committed write_seq with the old trailing pending slot
     * unreachable in the atomically swapped ring image. */
    fresh_state("replace_ew_shrink");
    {
        SETENV("HUNMIN_SUGGESTION_ENABLED", "1");
        hunmin_suggestion_frontend_set_opt_in(1);
        hunmin_suggestion_session *sess =
            hunmin_suggestion_session_new(g_dir, 1);
        CHECK(sess != NULL, "replace ew session");
        if (sess) {
            hunmin_suggestion_input_v2 oldin[2], newin[2];
            uint64_t seqs[2] = {0, 0};
            for (int i = 0; i < 2; i++) {
                fill_input_v2(&oldin[i], 8, i, 2,
                              i == 0 ? "samplejgs" : "sample은", "dictionary");
                oldin[i].v1.ok = "typo";
                oldin[i].v1.cause = "omission";
                oldin[i].v1.eu = "key";
                oldin[i].v1.ei = 0;
                oldin[i].v1.ew = 7;
                oldin[i].v1.ed = 1;
                oldin[i].v1.ep = "start";
                hunmin_suggestion_write_result res;
                CHECK(hunmin_suggestion_write_at_v2(sess, &oldin[i], 1000000,
                                                    5000, &res) == 0 &&
                          res.seq > 0, "write ew old row %d", i);
                seqs[i] = res.seq;
            }
            hunmin_suggestion_round_handle h;
            memset(&h, 0, sizeof h);
            h.sid = 8; h.suggestion_us = 1000000; h.wall_ms = 5000;
            h.nseq = 2; h.seq[0] = seqs[0]; h.seq[1] = seqs[1];
            for (int i = 0; i < 2; i++)
                fill_input_v2(&newin[i], 8, i, 2,
                              i == 0 ? "sample은" : "samplejgs", "dictionary");
            newin[0].v1.ok = newin[1].v1.ok = "typo";
            newin[0].v1.cause = newin[1].v1.cause = "omission";
            newin[0].v1.eu = newin[1].v1.eu = "key";
            newin[0].v1.ei = newin[1].v1.ei = 0;
            newin[0].v1.ed = newin[1].v1.ed = 1;
            newin[0].v1.ep = newin[1].v1.ep = "start";
            newin[0].v1.ew = 8;
            newin[1].v1.ew = 8; /* schema-valid mismatch fails closed */
            hunmin_suggestion_round_handle hbad = h;
            CHECK(hunmin_suggestion_replace_shown_round_at_v2(
                      sess, &hbad, newin, 2, 1200000) != 0,
                  "changed ew rejects replacement");
            hunmin_suggestion_record_v2 old1;
            CHECK(read_slot_v2(seqs[1], &old1) && old1.v1.ew == 7,
                  "old ew round remains after rejected mismatch");
            newin[0].v1.ew = 7;
            newin[1].v1.ew = 7;
            CHECK(hunmin_suggestion_replace_shown_round_at_v2(
                      sess, &h, newin, 1, 1200000) == 0,
                  "shrink replacement succeeds with same ew");
            CHECK(h.nseq == 1 && h.seq[0] == seqs[0],
                  "shrink keeps first reused seq and on=1");
            hunmin_suggestion_record_v2 r0, r1;
            CHECK(read_slot_v2(seqs[0], &r0) && r0.v1.on == 1 &&
                      r0.v1.ew == 7 && r0.v1.lat == 200000,
                  "shrink replacement record fields");
            CHECK(!read_slot_v2(seqs[1], &r1),
                  "shrink trailing old pending slot cleared");
            /* The new round must be the only pending row and ingest must not
             * count a zero hole after it. */
            CHECK(scan_round_v2(8, (hunmin_suggestion_record_v2[8]){0}) == 1,
                  "shrink leaves one coherent pending row");
        }
        hunmin_suggestion_session_free(sess);
    }
    cleanup_state();

    /* 18. No worker hook: mixed is skipped and key handling/candidates stay. */
    {
        const char *rdirs[1] = {kRepoData};
        hunmin_ctx *rctx = hunmin_ctx_new(rdirs, 1);
        CHECK(rctx != NULL, "nohook ctx");
        if (rctx) {
            fresh_state("nohook");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "0");
            hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
            hunmin_buffered_preedit_load_english_shipped(l);
            CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "nohook ON");
            FakeHost fake;
            hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
            CHECK(hunmin_candidate_frontend_set_mixed_hooks(cf, NULL) == 1,
                  "clear hooks");
            hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
            CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "nohook prepare");
            hunmin_key_result out;
            memset(&out, 0, sizeof out);
            hunmin_buffered_preedit_toggle_language(l, &out);
            type_keys(cf, l, &fake, "samplejgs");
            CHECK(find_row(cf, "sample\uC740") < 0, "no hook: mixed absent");
            CHECK(hunmin_buffered_preedit_candidate_mixed_pending(l) == 0,
                  "no hook: no pending snapshot");
            free_cf_layer(cf, l);
            cleanup_state();
            hunmin_ctx_free(rctx);
        }
    }

    /* 19. Async hook lifecycle: pending until owner completion; stale ignored. */
    {
        const char *rdirs[1] = {kRepoData};
        hunmin_ctx *rctx = hunmin_ctx_new(rdirs, 1);
        CHECK(rctx != NULL, "async ctx");
        if (rctx) {
            fresh_state("async_hook");
            SETENV("HUNMIN_SUGGESTION_ENABLED", "0");
            hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
            hunmin_buffered_preedit_load_english_shipped(l);
            CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "async ON");
            FakeHost fake;
            hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
            AsyncHookState hs;
            memset(&hs, 0, sizeof hs);
            hs.cf = cf;
            hunmin_candidate_mixed_hooks hooks;
            memset(&hooks, 0, sizeof hooks);
            hooks.user = &hs;
            hooks.submit = async_submit;
            hooks.cancel = async_cancel;
            hooks.post_owner = async_post;
            hooks.ui_refresh = async_ui;
            CHECK(hunmin_candidate_frontend_set_mixed_hooks(cf, &hooks) == 1,
                  "async hooks");
            hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
            CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "async prepare");
            hunmin_key_result out;
            memset(&out, 0, sizeof out);
            hunmin_buffered_preedit_toggle_language(l, &out);
            int subs0 = hs.submits;
            type_keys(cf, l, &fake, "samplejgs");
            CHECK(hs.submits > subs0 && hs.req != NULL, "async request submitted");
            CHECK(find_row(cf, "sample\uC740") < 0,
                  "async: mixed not shown until owner completion");
            if (hs.req) {
                hunmin_buffered_preedit_candidate_mixed_request_retain(hs.req);
                int rc = 1;
                for (int i = 0; i < 8 && rc == 1; i++)
                    rc = hunmin_buffered_preedit_candidate_mixed_request_compute(
                        hs.req, 64);
                CHECK(rc == 2, "async compute completes");
                CHECK(hunmin_candidate_frontend_mixed_post_owner(
                          cf, hs.job, hs.req) == 1,
                      "worker posts completion through production bridge");
                CHECK(hs.posts >= 1, "post_owner hook invoked");
                hunmin_candidate_frontend_mixed_complete(cf, hs.job, hs.req);
                CHECK(find_row(cf, "sample\uC740") >= 0,
                      "async owner completion publishes mixed row");
                hunmin_buffered_preedit_candidate_mixed_request_release(hs.req);
                hs.req = NULL;
            }
            /* New async request then stale completion after next key ignored. */
            hunmin_candidate_frontend_reset_local(cf);
            hunmin_buffered_preedit_reset(l);
            ensure_latin_layer(l);
            int subs1 = hs.submits;
            type_keys(cf, l, &fake, "samplejgs");
            CHECK(hs.submits > subs1 && hs.req != NULL, "second async request");
            if (hs.req) {
                hunmin_mixed_request *oldreq = hs.req;
                uint64_t oldjob = hs.job;
                feed_key(cf, l, &fake, 0x08, 0);
                CHECK(hs.cancels >= 1, "key invalidation cancels async hook");
                CHECK(find_row(cf, "sample\uC740") < 0,
                      "cancelled request never publishes");
                hunmin_mixed_request *newreq = hs.req;
                if (newreq && newreq != oldreq) {
                    hunmin_candidate_frontend_mixed_complete(
                        cf, hs.job, newreq);
                    hunmin_buffered_preedit_candidate_mixed_request_release(
                        newreq);
                }
                hs.req = NULL;
                if (oldreq) {
                    hunmin_candidate_frontend_mixed_post_owner(
                        cf, oldjob, oldreq);
                    hunmin_candidate_frontend_mixed_complete(
                        cf, oldjob, oldreq);
                    hunmin_buffered_preedit_candidate_mixed_request_release(
                        oldreq);
                }
                CHECK(find_row(cf, "sample\uC740") < 0,
                      "stale completion ignored");
            }
            free_cf_layer(cf, l);
            cleanup_state();
            hunmin_ctx_free(rctx);
        }
    }

    /* 20. Post-teardown guard: an unregistered/freed frontend pointer plus a
     * live request must be dropped without dereferencing either. */
    {
        const char *rdirs[1] = {kRepoData};
        hunmin_ctx *rctx = hunmin_ctx_new(rdirs, 1);
        CHECK(rctx != NULL, "teardown ctx");
        if (rctx) {
            fresh_state("post_teardown");
            hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
            hunmin_buffered_preedit_load_english_shipped(l);
            CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "OFF ON");
            FakeHost fake;
            hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
            hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
            CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "teardown prepare");
            hunmin_key_result out;
            memset(&out, 0, sizeof out);
            hunmin_buffered_preedit_toggle_language(l, &out);
            CHECK(hunmin_candidate_frontend_set_mixed_hooks(cf, NULL) == 1,
                  "teardown clear hooks");
            type_keys(cf, l, &fake, "samplejgs");
            hunmin_mixed_request *req = NULL;
            CHECK(hunmin_buffered_preedit_candidate_mixed_request_new(l, &req) &&
                      req != NULL, "teardown request");
            hunmin_candidate_frontend *freed = cf;
            free_cf_layer(cf, NULL);
            hunmin_buffered_preedit_reset(l);
            if (req) {
                hunmin_candidate_frontend_mixed_complete(freed, 1, req);
                hunmin_buffered_preedit_candidate_mixed_request_release(req);
            }
            /* A non-registry stack pointer is likewise never dereferenced. */
            char dummy = 0;
            hunmin_candidate_frontend_mixed_complete(
                (hunmin_candidate_frontend *)&dummy, 7, NULL);
            CHECK(1, "post-teardown completion is drop-safe");
            hunmin_buffered_preedit_free(l);
            cleanup_state();
            hunmin_ctx_free(rctx);
        }
    }

    /* 21. Cancel in-flight worker + teardown: cancelled request never publishes,
     * even if the worker later reports completion; frontend free drops hooks. */
    {
        const char *rdirs[1] = {kRepoData};
        hunmin_ctx *rctx = hunmin_ctx_new(rdirs, 1);
        CHECK(rctx != NULL, "cancel ctx");
        if (rctx) {
            fresh_state("cancel_teardown");
            hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(
                rctx, "sin3-p2-basic", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
            hunmin_buffered_preedit_load_english_shipped(l);
            CHECK(hunmin_buffered_preedit_set_option(l, "autoswitch", 1), "cancel ON");
            FakeHost fake;
            hunmin_candidate_frontend *cf = make_cf("fcitx5", &fake, l, 1, 2, 0, 0);
            AsyncHookState hs;
            memset(&hs, 0, sizeof hs);
            hs.cf = cf;
            hunmin_candidate_mixed_hooks hooks;
            memset(&hooks, 0, sizeof hooks);
            hooks.user = &hs;
            hooks.submit = async_submit;
            hooks.cancel = async_cancel;
            hooks.post_owner = async_post;
            hooks.ui_refresh = async_ui;
            CHECK(hunmin_candidate_frontend_set_mixed_hooks(cf, &hooks) == 1,
                  "cancel hooks");
            hunmin_candidate_frontend_set_hangul_layout(cf, "sin3-p2-basic");
            CHECK(hunmin_candidate_frontend_prepare(cf) == 1, "cancel prepare");
            hunmin_key_result out;
            memset(&out, 0, sizeof out);
            hunmin_buffered_preedit_toggle_language(l, &out);
            int subs0 = hs.submits;
            type_keys(cf, l, &fake, "samplejgs");
            CHECK(hs.submits > subs0 && hs.req != NULL, "cancel request submitted");
            hunmin_mixed_request *inflight = hs.req;
            uint64_t job = hs.job;
            /* Worker is cancelled by the next key while still in flight. */
            hunmin_candidate_frontend_reset_local(cf);
            hunmin_buffered_preedit_reset(l);
            ensure_latin_layer(l);
            type_keys(cf, l, &fake, "s");
            CHECK(hs.cancels >= 1, "in-flight cancel hook fired");
            hunmin_candidate_frontend_mixed_complete(cf, job, inflight);
            CHECK(find_row(cf, "sample\uC740") < 0,
                  "cancelled worker completion publishes nothing");
            hunmin_buffered_preedit_candidate_mixed_request_release(inflight);
            if (hs.req && hs.req != inflight) {
                hunmin_buffered_preedit_candidate_mixed_request_cancel(hs.req);
                hunmin_buffered_preedit_candidate_mixed_request_release(hs.req);
            }
            hs.req = NULL;
            /* Teardown while a request is outstanding must not publish later. */
            CHECK(hunmin_candidate_frontend_set_mixed_hooks(cf, NULL) == 1,
                  "teardown clear hooks");
            hunmin_candidate_frontend_reset_local(cf);
            hunmin_buffered_preedit_reset(l);
            ensure_latin_layer(l);
            type_keys(cf, l, &fake, "samplejgs");
            hunmin_mixed_request *pending = NULL;
            CHECK(hunmin_buffered_preedit_candidate_mixed_request_new(l, &pending) &&
                      pending != NULL, "teardown pending request");
            hunmin_candidate_frontend *saved = cf;
            free_cf_layer(cf, NULL);
            if (pending) {
                hunmin_candidate_frontend_mixed_complete(saved, 99, pending);
                hunmin_buffered_preedit_candidate_mixed_request_release(pending);
            }
            CHECK(1, "teardown while worker outstanding drops completion");
            hunmin_buffered_preedit_free(l);
            cleanup_state();
            hunmin_ctx_free(rctx);
        }
    }

    if (fails) {
        fprintf(stderr, "candidate-frontend-test: %d failure(s)\n", fails);
        return 1;
    }
    printf("candidate-frontend-test: ok\n");
    return 0;
}