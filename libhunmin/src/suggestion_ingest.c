/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_ingest.c - opt-in FE25 ingest handle wrapping the engine-owned
 * state, the key-source lease boundary, the bounded live-key queue and the
 * read-only candidate-model provider view (docs/DESIGN-SUGGESTION-RECORD.md
 * FE25-INGEST-*). The handle stores no key pointer and no key bytes.
 */
#include "hunmin_suggestion_ingest.h"
#include "suggestion_ingest_internal.h"

#include "hunmin_internal.h"
#include "suggestion_atomic.h"
#include "suggestion_crypto.h"
#include "suggestion_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

#define INGEST_QUEUE_CAP 4096
#define INGEST_MAX_LAYOUTS 8
#define INGEST_LAYOUT_LEN 63
#define INGEST_DIRTY_KEYS_MAX 4096
#define VIEW_WORD_TABLE 8192
#define VIEW_MRU_TABLE 1024

typedef struct key_event {
    uint8_t digest[8];
    uint16_t code;
    uint64_t seq;
} key_event;

typedef struct queue_slot {
    h_atomic_u32 state;
    uint8_t digest[8];
    uint16_t code;
    uint64_t seq;
} queue_slot;

typedef struct layout_entry {
    char layout[INGEST_LAYOUT_LEN + 1];
    uint8_t digest[8];
    uint64_t generation;
} layout_entry;

typedef struct layout_cache {
    h_spinlock lock;
    layout_entry entries[INGEST_MAX_LAYOUTS];
    int count;
    int next_evict;
} layout_cache;

/* ---------------------------------------------------------------- time/util */
/* Wall-clock timestamp for the state decay anchor (schema §5 updated_wall_ms).
 * Never used for durations or latency: those use the caller's explicit event
 * times from the shared monotonic session clock (FE27 E11). */
static uint64_t ingest_now_wall_ms(void) {
#if defined(_WIN32)
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    const uint64_t epoch = 116444736000000000ull;
    if (u.QuadPart < epoch) return 0;
    return (u.QuadPart - epoch) / 10000ull;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
#endif
}

static int schema_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
           c == '/' || c == '%' || c == '+' || c == '-';
}

static int schema_allowed(const char *s, size_t maxlen) {
    if (!s || !*s) return 0;
    size_t n = strlen(s);
    if (n > maxlen) return 0;
    for (size_t i = 0; i < n; i++)
        if (!schema_char(s[i])) return 0;
    return 1;
}

static int hex_lower(const char *s, size_t want) {
    if (!s || strlen(s) != want) return 0;
    for (size_t i = 0; i < want; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static int valid_session(const char *s) {
    if (!s || strlen(s) != 20) return 0;
    for (int i = 0; i < 20; i++) {
        if (i == 4 || i == 7) { if (s[i] != '-') return 0; }
        else if (i == 10) { if (s[i] != 'T') return 0; }
        else if (i == 13 || i == 16) { if (s[i] != ':') return 0; }
        else if (i == 19) { if (s[i] != 'Z') return 0; }
        else if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

static int str_one_of(const char *s, const char *const *list) {
    if (!s || !*s) return 0;
    for (int i = 0; list[i]; i++)
        if (strcmp(s, list[i]) == 0) return 1;
    return 0;
}

/* Same derivation as frontends/common/suggestion/suggestion_model.c, kept
 * local because libhunmin cannot depend on frontend code. */
static int ingest_base_model(const char *raw, char out[49]) {
    if (!out) return 0;
    out[0] = 0;
    if (!raw || !*raw) return 0;
    size_t n = strlen(raw);
    if (n > 192) return 0;
    const char *end = raw + n;
    size_t cut = n;
    if (n >= 5 && memcmp(end - 5, "/none", 5) == 0) {
        cut = n - 5;
    } else {
        const char *tag = "/fe25-personal/";
        const size_t taglen = strlen(tag);
        const char *last = NULL;
        for (const char *p = raw; p + taglen <= end; p++)
            if (memcmp(p, tag, taglen) == 0) last = p;
        if (last) {
            const char *schema = last + taglen;
            size_t slen = (size_t)(end - schema);
            if (slen == 0 || slen > 48 ||
                !schema_allowed(schema, slen))
                return 0;
            cut = (size_t)(last - raw);
        }
    }
    if (cut < 1 || cut > 48) return 0;
    for (size_t i = 0; i < cut; i++)
        if (!schema_char(raw[i])) return 0;
    memcpy(out, raw, cut);
    out[cut] = 0;
    return 1;
}

/* ------------------------------------------------------------ raw key source */
typedef struct static_key_source {
    uint8_t key[32];
} static_key_source;

static int static_source_acquire(void *user, hunmin_suggestion_key_lease *out) {
    static_key_source *s = (static_key_source *)user;
    if (!s || !out) return -1;
    out->key = s->key;
    out->generation = 1;
    return 0;
}
static void static_source_release(void *user,
                                  const hunmin_suggestion_key_lease *lease) {
    (void)user;
    (void)lease;
}

/* ------------------------------------------------------------- provider map */
typedef struct provider_rev {
    uint8_t hash[16];
    uint32_t wid;
    int valid;
} provider_rev;

typedef struct provider_map {
    h_atomic32 refs;
    uint32_t nwords;
    uint32_t nvalid;
    uint8_t *fwd;
    provider_rev *rev;
} provider_map;

typedef struct provider_view {
    h_atomic32 refs;
    /* open-addressed word table */
    uint8_t (*word_used)[1];
    uint8_t *word_hash; /* 16 * VIEW_WORD_TABLE */
    int32_t *word_weight;
    uint64_t *word_last_seq;
    /* MRU set and ordered list (most recent first) */
    uint8_t *mru_used;
    uint8_t *mru_hash; /* 16 * VIEW_MRU_TABLE */
    uint64_t *mru_last_seq;
    suggestion_state_mru_entry mru_order[SUGGESTION_STATE_MRU];
    uint32_t nmru;
    uint64_t word_event_seq;
    /* key table + calibration snapshot */
    suggestion_state_key_entry keys[SUGGESTION_STATE_KEYS];
    uint32_t nkeys;
    int32_t cal[SUGGESTION_STATE_CALIBRATION][3];
    uint64_t updated_wall_ms;
} provider_view;

typedef struct provider_hub {
    h_atomic32 refs;
    h_spinlock lock;
    int active;
    provider_view *view;
} provider_hub;

typedef struct provider_ctx {
    provider_hub *hub;
    h_spinlock map_lock;
    provider_map *map; /* immutable, refcounted; swapped under map_lock */
    uint64_t map_generation;
    int surface;
    struct provider_ctx *retired_next; /* kept alive until handle free */
} provider_ctx;

typedef struct attach_entry {
    hunmin_buffered_preedit *layer;
    provider_ctx *pctx;
    int pending;
} attach_entry;

struct hunmin_suggestion_ingest_state {
    char dir[2048];
    char fixed_model[49];
    int fixed;
    char model[49];
    int model_set;
    int model_ready; /* provider view may be published / model active */
    uint8_t key_id[8];
    uint8_t model_digest[8];
    int digests_valid;
    h_atomic_u64 observed_gen;
    int gen_seen;
    hunmin_suggestion_key_source source;
    int has_source;
    static_key_source *raw_source;
    suggestion_state *state;
    int loaded;
    int newer;
    suggestion_state_config cfg;
    int dirty;
    uint64_t dirty_base_version;
    key_event *dirty_keys;
    int ndirty_keys;
    int capdirty_keys;
    /* live-key queue (lock-free single producer fast path) */
    h_atomic32 accepting;
    h_atomic_u32 inflight;
    h_atomic_u64 claim_seq;
    h_atomic_u64 dropped_watermark;
    h_atomic_u64 key_dropped;
    h_atomic_u32 head;
    h_atomic_u32 tail;
    queue_slot *slots;
    layout_cache cache;
    /* lifecycle / attached layers */
    h_spinlock attach_lock;
    attach_entry *att;
    int natt;
    int capatt;
    provider_hub *hub;
    provider_ctx *retired;
};

/* ------------------------------------------------------------- view helpers */
static void view_unref(provider_view *v) {
    if (!v) return;
    if (h_atomic32_fetch_add(&v->refs, -1, H_MO_ACQ_REL) == 1) {
        free(v->word_used);
        free(v->word_hash);
        free(v->word_weight);
        free(v->word_last_seq);
        free(v->mru_used);
        free(v->mru_hash);
        free(v->mru_last_seq);
        memset(v, 0, sizeof *v);
        free(v);
    }
}

static provider_view *view_ref(provider_view *v) {
    if (v) h_atomic32_fetch_add(&v->refs, 1, H_MO_RELAXED);
    return v;
}

static void hub_unref(provider_hub *h) {
    if (!h) return;
    if (h_atomic32_fetch_add(&h->refs, -1, H_MO_ACQ_REL) == 1) {
        provider_view *v = h->view;
        h->view = NULL;
        if (v) view_unref(v);
        free(h);
    }
}

static provider_hub *hub_new(void) {
    provider_hub *h = (provider_hub *)calloc(1, sizeof *h);
    if (!h) return NULL;
    h_atomic32_init(&h->refs, 1);
    h_spin_init(&h->lock);
    return h;
}

static void hub_swap_view(provider_hub *h, provider_view *nv) {
    if (!h) return;
    h_spin_lock(&h->lock);
    provider_view *old = h->view;
    h->view = nv;
    h->active = nv != NULL;
    h_spin_unlock(&h->lock);
    if (old) view_unref(old);
}

static provider_view *hub_acquire_view(provider_hub *h) {
    if (!h) return NULL;
    provider_view *v = NULL;
    h_spin_lock(&h->lock);
    if (h->active && h->view) v = view_ref(h->view);
    h_spin_unlock(&h->lock);
    return v;
}

static uint32_t view_hash_index(const uint8_t hash[16], uint32_t mask) {
    uint32_t x = (uint32_t)hash[0] | ((uint32_t)hash[1] << 8) |
                 ((uint32_t)hash[2] << 16) | ((uint32_t)hash[3] << 24);
    x ^= x >> 16;
    return x & mask;
}

static int view_word_find(const provider_view *v, const uint8_t hash[16],
                          int32_t *weight) {
    if (!v || !v->word_hash) return 0;
    uint32_t mask = VIEW_WORD_TABLE - 1;
    uint32_t idx = view_hash_index(hash, mask);
    for (uint32_t n = 0; n < VIEW_WORD_TABLE; n++) {
        uint32_t i = (idx + n) & mask;
        if (!v->word_used[i][0]) return 0;
        if (memcmp(v->word_hash + (size_t)i * 16, hash, 16) == 0) {
            if (weight) *weight = v->word_weight[i];
            return 1;
        }
    }
    return 0;
}

static int view_mru_contains(const provider_view *v, const uint8_t hash[16],
                             uint64_t *last_seq) {
    if (!v || !v->mru_hash || !v->mru_last_seq) return 0;
    uint32_t mask = VIEW_MRU_TABLE - 1;
    uint32_t idx = view_hash_index(hash, mask);
    for (uint32_t n = 0; n < VIEW_MRU_TABLE; n++) {
        uint32_t i = (idx + n) & mask;
        if (!v->mru_used[i]) return 0;
        if (memcmp(v->mru_hash + (size_t)i * 16, hash, 16) == 0) {
            if (last_seq) *last_seq = v->mru_last_seq[i];
            return 1;
        }
    }
    return 0;
}

static void provider_map_unref(provider_map *m) {
    if (!m) return;
    if (h_atomic32_fetch_add(&m->refs, -1, H_MO_ACQ_REL) == 1) {
        if (m->fwd) suggestion_secure_zero(m->fwd, (size_t)m->nwords * 16);
        free(m->fwd);
        free(m->rev);
        memset(m, 0, sizeof *m);
        free(m);
    }
}
static provider_map *provider_map_ref(provider_map *m) {
    if (m) h_atomic32_fetch_add(&m->refs, 1, H_MO_RELAXED);
    return m;
}
static provider_map *pctx_acquire_map(provider_ctx *p) {
    if (!p) return NULL;
    h_spin_lock(&p->map_lock);
    provider_map *m = provider_map_ref(p->map);
    h_spin_unlock(&p->map_lock);
    return m;
}
static void pctx_swap_map(provider_ctx *p, provider_map *nm) {
    if (!p) { provider_map_unref(nm); return; }
    h_spin_lock(&p->map_lock);
    provider_map *old = p->map;
    p->map = nm;
    h_spin_unlock(&p->map_lock);
    if (old) provider_map_unref(old);
}

static int rev_cmp(const void *A, const void *B) {
    const provider_rev *a = (const provider_rev *)A;
    const provider_rev *b = (const provider_rev *)B;
    if (a->valid != b->valid) return b->valid - a->valid;
    return memcmp(a->hash, b->hash, 16);
}

static int rev_lookup(const provider_map *m, const uint8_t hash[16],
                      uint32_t *wid_out) {
    if (!m || !m->rev || !m->nvalid) return 0;
    uint32_t lo = 0, hi = m->nvalid;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = memcmp(m->rev[mid].hash, hash, 16);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid;
        else {
            *wid_out = m->rev[mid].wid;
            return 1;
        }
    }
    return 0;
}

/* Caller already triggered lexicon loading (hm_cand_lexicon_count) before any
 * key lease; this loop only reads loaded entries and hashes. */
/* Build an immutable refcounted map from the already-loaded lexicon only;
 * never triggers lazy lexicon I/O off the layer-owning thread. */
static provider_map *provider_map_build(hunmin_buffered_preedit *l,
                                        const uint8_t key[32]) {
    provider_map *m = (provider_map *)calloc(1, sizeof *m);
    if (!m) return NULL;
    h_atomic32_init(&m->refs, 1);
    uint32_t n = hm_cand_lexicon_count_loaded(l);
    if (n == 0) return m;
    m->fwd = (uint8_t *)calloc((size_t)n, 16);
    m->rev = (provider_rev *)calloc((size_t)n, sizeof *m->rev);
    if (!m->fwd || !m->rev) {
        provider_map_unref(m);
        return NULL;
    }
    m->nwords = n;
    for (uint32_t wid = 0; wid < n; wid++) {
        const char *w = hm_cand_lexicon_word_loaded(l, wid);
        if (!w) continue;
        size_t cap = strlen(w) + 1;
        char *nf = (char *)malloc(cap);
        if (!nf) {
            provider_map_unref(m);
            return NULL;
        }
        int nn = hunmin_text_precompose(w, nf, cap);
        if (nn < 0) {
            free(nf);
            continue;
        }
        uint8_t d[16];
        suggestion_hmac16(key, "suggestion1:word", nf, (size_t)nn, d);
        free(nf);
        memcpy(m->fwd + (size_t)wid * 16, d, 16);
        memcpy(m->rev[wid].hash, d, 16);
        m->rev[wid].wid = wid;
        m->rev[wid].valid = 1;
    }
    if (n > 1) qsort(m->rev, n, sizeof *m->rev, rev_cmp);
    uint32_t nv = 0;
    while (nv < n && m->rev[nv].valid) nv++;
    m->nvalid = nv;
    return m;
}

/* Build an immutable view from the current state (off key path). */
static provider_view *view_build(const suggestion_state *state) {
    provider_view *v = (provider_view *)calloc(1, sizeof *v);
    if (!v) return NULL;
    h_atomic32_init(&v->refs, 1);
    v->word_used = (uint8_t (*)[1])calloc(VIEW_WORD_TABLE, sizeof *v->word_used);
    v->word_hash = (uint8_t *)calloc(VIEW_WORD_TABLE, 16);
    v->word_weight = (int32_t *)calloc(VIEW_WORD_TABLE, sizeof(int32_t));
    v->word_last_seq = (uint64_t *)calloc(VIEW_WORD_TABLE, sizeof(uint64_t));
    v->mru_used = (uint8_t *)calloc(VIEW_MRU_TABLE, 1);
    v->mru_hash = (uint8_t *)calloc(VIEW_MRU_TABLE, 16);
    v->mru_last_seq = (uint64_t *)calloc(VIEW_MRU_TABLE, sizeof(uint64_t));
    if (!v->word_used || !v->word_hash || !v->word_weight ||
        !v->word_last_seq || !v->mru_used || !v->mru_hash ||
        !v->mru_last_seq) {
        view_unref(v);
        return NULL;
    }
    if (!state) return v; /* empty view (inactive/public-only) */
    suggestion_state_word_entry *words = (suggestion_state_word_entry *)
        calloc(SUGGESTION_STATE_WORDS, sizeof *words);
    if (!words) { view_unref(v); return NULL; }
    uint32_t nwords = suggestion_state_word_snapshot(state, words,
                                                     SUGGESTION_STATE_WORDS);
    for (uint32_t k = 0; k < nwords; k++) {
        uint32_t mask = VIEW_WORD_TABLE - 1;
        uint32_t idx = view_hash_index(words[k].hash, mask);
        for (uint32_t n = 0; n < VIEW_WORD_TABLE; n++) {
            uint32_t i = (idx + n) & mask;
            if (!v->word_used[i][0]) {
                v->word_used[i][0] = 1;
                memcpy(v->word_hash + (size_t)i * 16, words[k].hash, 16);
                v->word_weight[i] = words[k].weight;
                v->word_last_seq[i] = words[k].last_seq;
                break;
            }
        }
    }
    free(words);
    uint32_t nmru = suggestion_state_mru_snapshot(state, v->mru_order,
                                                  SUGGESTION_STATE_MRU);
    v->nmru = nmru;
    for (uint32_t k = 0; k < nmru; k++) {
        uint32_t mask = VIEW_MRU_TABLE - 1;
        uint32_t idx = view_hash_index(v->mru_order[k].hash, mask);
        for (uint32_t n = 0; n < VIEW_MRU_TABLE; n++) {
            uint32_t i = (idx + n) & mask;
            if (!v->mru_used[i]) {
                v->mru_used[i] = 1;
                memcpy(v->mru_hash + (size_t)i * 16,
                       v->mru_order[k].hash, 16);
                v->mru_last_seq[i] = v->mru_order[k].last_seq;
                break;
            }
        }
    }
    v->word_event_seq = suggestion_state_word_event_seq(state);
    v->updated_wall_ms = suggestion_state_updated_wall_ms(state);
    v->nkeys = suggestion_state_key_snapshot(state, v->keys,
                                             SUGGESTION_STATE_KEYS);
    for (int sface = 0; sface < 2; sface++)
        for (int kind = 0; kind < 2; kind++)
            for (int cause = 0; cause < 11; cause++) {
                int idx;
                if (cause <= 9) idx = sface * 20 + kind * 10 + cause;
                else idx = 40 + sface * 2 + kind;
                if (idx < 0 || idx >= SUGGESTION_STATE_CALIBRATION) continue;
                for (int w = 0; w < 3; w++)
                    v->cal[idx][w] = suggestion_state_calibration(
                        state, sface, kind, cause, w, v->updated_wall_ms);
            }
    return v;
}

/* Provider callbacks: read only the immutable view; never state/key I/O. */
static int cb_word_metrics(void *user, uint32_t word_id, double *recent,
                           double *personal_count) {
    provider_ctx *p = (provider_ctx *)user;
    if (!p || !recent || !personal_count) return -1;
    *recent = 0.0;
    *personal_count = 0.0;
    provider_map *m = pctx_acquire_map(p);
    if (!m) return 0;
    if (word_id >= m->nwords || !m->fwd) {
        provider_map_unref(m);
        return 0;
    }
    uint8_t hash[16];
    memcpy(hash, m->fwd + (size_t)word_id * 16, 16);
    provider_map_unref(m);
    provider_view *v = hub_acquire_view(p->hub);
    if (!v) return 0;
    int32_t w = 0;
    if (view_word_find(v, hash, &w) && w > 0)
        *personal_count = (double)w / 65536.0;
    uint64_t last_seq = 0;
    if (view_mru_contains(v, hash, &last_seq) && last_seq != 0 &&
        v->word_event_seq >= last_seq &&
        v->word_event_seq - last_seq < 500)
        *recent = 1.0;
    view_unref(v);
    return 0;
}

static int cb_recent_ids(void *user,
                         void (*emit)(void *ctx, uint32_t word_id), void *ctx) {
    provider_ctx *p = (provider_ctx *)user;
    if (!p || !emit) return -1;
    provider_map *m = pctx_acquire_map(p);
    if (!m) return 0;
    provider_view *v = hub_acquire_view(p->hub);
    if (!v) { provider_map_unref(m); return 0; }
    uint32_t emitted[SUGGESTION_STATE_MRU];
    uint32_t nemitted = 0;
    for (uint32_t i = 0; i < v->nmru; i++) {
        const suggestion_state_mru_entry *e = &v->mru_order[i];
        if (e->last_seq == 0) continue;
        int nz = 0;
        for (int b = 0; b < 16; b++) nz |= e->hash[b];
        if (!nz) continue;
        if (v->word_event_seq < e->last_seq) continue;
        if (v->word_event_seq - e->last_seq >= 500) continue;
        uint32_t wid = 0;
        if (!rev_lookup(m, e->hash, &wid)) continue;
        int dup = 0;
        for (uint32_t j = 0; j < nemitted; j++)
            if (emitted[j] == wid) { dup = 1; break; }
        if (dup) continue;
        if (nemitted < SUGGESTION_STATE_MRU) emitted[nemitted++] = wid;
        emit(ctx, wid);
    }
    view_unref(v);
    provider_map_unref(m);
    return 0;
}

/* Internal physical mapping helper (key_recency callback stays NULL until the
 * #308/#464 rule; exposed only to direct tests through a non-hunmin name). */
static void provider_fill(hunmin_candidate_personal_state *prov,
                          provider_ctx *pctx) {
    memset(prov, 0, sizeof *prov);
    prov->user = pctx;
    prov->schema_version = HUNMIN_CANDIDATE_PERSONAL_SCHEMA;
    prov->word_metrics = cb_word_metrics;
    prov->recent_word_ids = cb_recent_ids;
    prov->key_recency = NULL;
    prov->calibration = NULL;
}

/* ---------------------------------------------------------- key lease helpers */
static void layout_cache_invalidate(hunmin_suggestion_ingest_state *st);

static int key_acquire(hunmin_suggestion_ingest_state *st,
                       hunmin_suggestion_key_lease *lease) {
    if (!st || !lease || !st->has_source || !st->source.acquire) return -1;
    memset(lease, 0, sizeof *lease);
    if (st->source.acquire(st->source.user, lease) != 0) return -1;
    if (!lease->key || lease->generation == 0) {
        if (st->source.release)
            st->source.release(st->source.user, lease);
        memset(lease, 0, sizeof *lease);
        return -1;
    }
    if (st->gen_seen &&
        lease->generation != h_atomic_u64_load(&st->observed_gen, H_MO_ACQUIRE)) {
        if (st->source.release)
            st->source.release(st->source.user, lease);
        memset(lease, 0, sizeof *lease);
        layout_cache_invalidate(st); /* retired/rotated key: drop cached digests */
        return -1;
    }
    return 0;
}

static void key_release(hunmin_suggestion_ingest_state *st,
                        hunmin_suggestion_key_lease *lease) {
    if (st && lease && lease->key && st->source.release)
        st->source.release(st->source.user, lease);
    if (lease) memset(lease, 0, sizeof *lease);
}

/* Acquire/release once to validate the owner's key lease/generation (no key
 * bytes retained). Returns 0 ok, -1 absent/disabled/retired/error. */
static int check_key_generation(hunmin_suggestion_ingest_state *st) {
    hunmin_suggestion_key_lease lease;
    if (key_acquire(st, &lease) != 0) return -1;
    if (!st->gen_seen) {
        st->gen_seen = 1;
        h_atomic_u64_store(&st->observed_gen, lease.generation, H_MO_RELEASE);
    }
    key_release(st, &lease);
    return 0;
}

static int compute_digests(hunmin_suggestion_ingest_state *st,
                           const char *model, uint8_t kid[8],
                           uint8_t mod[8]) {
    hunmin_suggestion_key_lease lease;
    if (key_acquire(st, &lease) != 0) return -1;
    if (!st->gen_seen) {
        st->gen_seen = 1;
        h_atomic_u64_store(&st->observed_gen, lease.generation, H_MO_RELEASE);
    }
    uint8_t d[16];
    suggestion_hmac16(lease.key, "suggestion1:key-id", "", 0, d);
    memcpy(kid, d, 8);
    suggestion_hmac16(lease.key, "suggestion1:model", model, strlen(model), d);
    memcpy(mod, d, 8);
    key_release(st, &lease);
    return 0;
}

/* ------------------------------------------------------------- config helpers */
static void cfg_defaults(suggestion_state_config *c) {
    c->automatic_rollback = 0;
    c->min_selected_rounds = 20;
    c->precision_limit_permille = 900;
    c->undo_limit = 0;
}

/* --------------------------------------------------------------- provider ops */
static void pctx_free(provider_ctx *p) {
    if (!p) return;
    if (p->map) provider_map_unref(p->map);
    if (p->hub) hub_unref(p->hub);
    memset(p, 0, sizeof *p);
    free(p);
}

/* Keep detached provider contexts alive until handle free: a concurrent input
 * thread may still be inside a provider callback holding a map ref. */
static void retire_pctx_locked(hunmin_suggestion_ingest_state *st,
                               provider_ctx *p) {
    if (!st || !p) return;
    p->retired_next = st->retired;
    st->retired = p;
}

static void remove_att_index_locked(hunmin_suggestion_ingest_state *st, int idx,
                                    int touch_layer) {
    if (!st || idx < 0 || idx >= st->natt) return;
    attach_entry e = st->att[idx];
    for (int j = idx + 1; j < st->natt; j++) st->att[j - 1] = st->att[j];
    st->natt--;
    if (touch_layer && e.layer) {
        hm_cand_set_provider_detach(e.layer, NULL, NULL);
        if (e.pctx)
            hunmin_buffered_preedit_candidate_set_personal_state(e.layer, NULL);
    }
    if (e.pctx) retire_pctx_locked(st, e.pctx);
}

static void on_layer_detach(void *user, hunmin_buffered_preedit *l) {
    hunmin_suggestion_ingest_state *st = (hunmin_suggestion_ingest_state *)user;
    if (!st || !l) return;
    h_spin_lock(&st->attach_lock);
    for (int i = 0; i < st->natt; i++) {
        if (st->att[i].layer == l) {
            attach_entry e = st->att[i];
            for (int j = i + 1; j < st->natt; j++) st->att[j - 1] = st->att[j];
            st->natt--;
            retire_pctx_locked(st, e.pctx);
            h_spin_unlock(&st->attach_lock);
            /* Layer reset/free already cleared its detach hook; clear the
             * provider binding if this was a bound layer. Do not touch hook. */
            if (e.pctx)
                hunmin_buffered_preedit_candidate_set_personal_state(l, NULL);
            return;
        }
    }
    h_spin_unlock(&st->attach_lock);
}

static int entry_install_provider(hunmin_suggestion_ingest_state *st,
                                  attach_entry *e, const uint8_t *key,
                                  uint64_t generation) {
    provider_ctx *p = (provider_ctx *)calloc(1, sizeof *p);
    if (!p) return -1;
    h_spin_init(&p->map_lock);
    p->hub = st->hub;
    if (p->hub) h_atomic32_fetch_add(&p->hub->refs, 1, H_MO_RELAXED);
    p->map_generation = generation;
    if (key) {
        p->map = provider_map_build(e->layer, key);
        if (!p->map) {
            pctx_free(p);
            return -1;
        }
    }
    hunmin_candidate_personal_state prov;
    provider_fill(&prov, p);
    e->pctx = p;
    e->pending = 0;
    hunmin_buffered_preedit_candidate_set_personal_state(e->layer, &prov);
    hm_cand_set_provider_detach(e->layer, on_layer_detach, st);
    return 0;
}

/* Publish a new immutable view and 1) install pending layers, 2) rebuild maps
 * for attached layers when requested or key generation changed. Runs under
 * writer serialization (off key path). */
static int publish_view_and_maps(hunmin_suggestion_ingest_state *st,
                                 int rebuild_existing, int swap_view) {
    if (!st || !st->hub) return -1;
    if (swap_view) {
        provider_view *nv = NULL;
        if (st->state && st->model_set && st->model_ready && !st->newer) {
            nv = view_build(st->state);
            if (!nv) return -1;
        }
        hub_swap_view(st->hub, nv);
    }
    h_spin_lock(&st->attach_lock);
    int need_any = 0;
    for (int i = 0; i < st->natt; i++) {
        attach_entry *e = &st->att[i];
        if (e->pending) need_any = 1;
        if (e->pctx && (rebuild_existing ||
                        e->pctx->map_generation !=
                            h_atomic_u64_load(&st->observed_gen, H_MO_ACQUIRE)))
            need_any = 1;
    }
    if (!need_any || !st->state || !st->model_set || !st->model_ready) {
        h_spin_unlock(&st->attach_lock);
        return 0;
    }
    /* attach_layer already triggered lazy lexicon loading on the layer-owning
     * thread; map builds below only read already-loaded lexicon entries. */
    hunmin_suggestion_key_lease lease;
    int lease_ok = key_acquire(st, &lease) == 0;
    uint64_t gen = lease_ok ? lease.generation
                            : h_atomic_u64_load(&st->observed_gen, H_MO_ACQUIRE);
    for (int i = 0; i < st->natt; i++) {
        attach_entry *e = &st->att[i];
        if (!e->layer) continue;
        if (!lease_ok) {
            if (e->pctx) {
                hunmin_buffered_preedit_candidate_set_personal_state(e->layer, NULL);
                retire_pctx_locked(st, e->pctx);
            }
            e->pctx = NULL;
            e->pending = 1;
            continue;
        }
        if (e->pctx) {
            if (!rebuild_existing && e->pctx->map_generation == gen) continue;
            provider_map *nm = provider_map_build(e->layer, lease.key);
            if (nm) {
                pctx_swap_map(e->pctx, nm);
                e->pctx->map_generation = gen;
            }
        } else {
            if (entry_install_provider(st, e, lease.key, gen) != 0) {
                e->pctx = NULL;
                e->pending = 1;
            }
        }
    }
    if (lease_ok) key_release(st, &lease);
    h_spin_unlock(&st->attach_lock);
    return 0;
}

static int ensure_state_open(hunmin_suggestion_ingest_state *st,
                             const char *model, uint64_t now_wall_ms,
                             int do_load) {
    if (!st) return -1;
    if (!st->state || strcmp(st->model, model) != 0) {
        uint8_t kid[8], mod[8];
        if (compute_digests(st, model, kid, mod) != 0) return -1;
        if (st->state) suggestion_state_free(st->state);
        st->state = suggestion_state_new_digests(st->dir, kid, mod, model);
        if (!st->state) return -1;
        memcpy(st->key_id, kid, 8);
        memcpy(st->model_digest, mod, 8);
        st->digests_valid = 1;
        snprintf(st->model, sizeof st->model, "%s", model);
        st->model_set = 1;
        suggestion_state_configure(st->state, &st->cfg);
        st->loaded = 0;
        st->dirty = 0;
        st->dirty_base_version = 0;
        st->ndirty_keys = 0;
    } else if (!st->digests_valid) {
        uint8_t kid[8], mod[8];
        if (compute_digests(st, model, kid, mod) != 0) return -1;
        suggestion_state_free(st->state);
        st->state = suggestion_state_new_digests(st->dir, kid, mod, model);
        if (!st->state) return -1;
        memcpy(st->key_id, kid, 8);
        memcpy(st->model_digest, mod, 8);
        st->digests_valid = 1;
        suggestion_state_configure(st->state, &st->cfg);
        st->loaded = 0;
        st->dirty = 0;
        st->dirty_base_version = 0;
        st->ndirty_keys = 0;
    }
    if (do_load && st->state) {
        int rc = suggestion_state_load(st->state, now_wall_ms);
        if (rc == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) {
            st->newer = 1;
            return 2;
        }
        if (rc < 0) return -1;
        st->loaded = 1;
        st->dirty = 0;
        st->dirty_base_version = suggestion_state_state_version(st->state);
        st->ndirty_keys = 0;
    }
    return 0;
}

/* ----------------------------------------------------- live-key queue helpers */
static void queue_init(hunmin_suggestion_ingest_state *st) {
    h_atomic32_init(&st->accepting, 1);
    h_atomic_u32_init(&st->inflight, 0);
    h_atomic_u64_init(&st->claim_seq, 0);
    h_atomic_u64_init(&st->dropped_watermark, 0);
    h_atomic_u64_init(&st->key_dropped, 0);
    h_atomic_u32_init(&st->head, 0);
    h_atomic_u32_init(&st->tail, 0);
    for (int i = 0; i < INGEST_QUEUE_CAP; i++) {
        h_atomic_u32_init(&st->slots[i].state, 0);
        memset(st->slots[i].digest, 0, 8);
        st->slots[i].code = 0;
        st->slots[i].seq = 0;
    }
}

static void queue_raise_watermark(hunmin_suggestion_ingest_state *st,
                                  uint64_t seq) {
    uint64_t cur = h_atomic_u64_load(&st->dropped_watermark, H_MO_ACQUIRE);
    while (seq > cur) {
        uint64_t exp = cur;
        if (h_atomic_u64_cas(&st->dropped_watermark, &exp, seq, H_MO_ACQ_REL))
            break;
        cur = exp;
    }
}

static void queue_count_drop(hunmin_suggestion_ingest_state *st, uint64_t seq) {
    h_atomic_u64_fetch_add(&st->key_dropped, 1, H_MO_RELAXED);
    queue_raise_watermark(st, seq);
}

/* Reserve and publish one event with a given sequence (preserved on requeue).
 * Returns 1 published, 0 full (drop counted). */
static int queue_push_with_seq(hunmin_suggestion_ingest_state *st,
                               const uint8_t digest[8], uint16_t code,
                               uint64_t seq) {
    uint32_t head = h_atomic_u32_load(&st->head, H_MO_ACQUIRE);
    uint32_t tail = h_atomic_u32_load(&st->tail, H_MO_ACQUIRE);
    for (;;) {
        if ((uint32_t)(tail - head) >= INGEST_QUEUE_CAP) {
            queue_count_drop(st, seq);
            return 0;
        }
        uint32_t exp = tail;
        if (h_atomic_u32_cas(&st->tail, &exp, tail + 1, H_MO_ACQ_REL))
            break;
        tail = exp;
        head = h_atomic_u32_load(&st->head, H_MO_ACQUIRE);
    }
    uint32_t idx = tail % INGEST_QUEUE_CAP;
    queue_slot *s = &st->slots[idx];
    h_atomic_u32_store(&s->state, 1, H_MO_RELAXED);
    memcpy(s->digest, digest, 8);
    s->code = code;
    s->seq = seq;
    h_atomic_u32_store(&s->state, 2, H_MO_RELEASE);
    return 1;
}

static int layout_cache_lookup(hunmin_suggestion_ingest_state *st,
                               const char *layout, uint8_t out[8]) {
    int ok = 0;
    uint64_t observed = h_atomic_u64_load(&st->observed_gen, H_MO_ACQUIRE);
    h_spin_lock(&st->cache.lock);
    for (int i = 0; i < st->cache.count; i++) {
        layout_entry *e = &st->cache.entries[i];
        if (e->generation == observed && strcmp(e->layout, layout) == 0) {
            memcpy(out, e->digest, 8);
            ok = 1;
            break;
        }
    }
    h_spin_unlock(&st->cache.lock);
    return ok;
}

static void layout_cache_invalidate(hunmin_suggestion_ingest_state *st) {
    h_spin_lock(&st->cache.lock);
    st->cache.count = 0;
    st->cache.next_evict = 0;
    memset(st->cache.entries, 0, sizeof st->cache.entries);
    h_spin_unlock(&st->cache.lock);
}

/* Drain every ready queue entry into out (oldest first). Writer thread only. */
static int queue_drain_all(hunmin_suggestion_ingest_state *st, key_event *out,
                           int cap) {
    int n = 0;
    for (;;) {
        uint32_t head = h_atomic_u32_load(&st->head, H_MO_ACQUIRE);
        uint32_t tail = h_atomic_u32_load(&st->tail, H_MO_ACQUIRE);
        if (head == tail) break;
        uint32_t idx = head % INGEST_QUEUE_CAP;
        queue_slot *s = &st->slots[idx];
        uint32_t state = h_atomic_u32_load(&s->state, H_MO_ACQUIRE);
        if (state != 2) {
            /* Reserved by a producer that has not published yet; spin briefly. */
            int spins = 0;
            while ((state = h_atomic_u32_load(&s->state, H_MO_ACQUIRE)) != 2) {
                if (++spins > 100000) break;
                h_cpu_relax();
            }
            if (state != 2) break;
        }
        key_event e;
        memcpy(e.digest, s->digest, 8);
        e.code = s->code;
        e.seq = s->seq;
        h_atomic_u32_store(&s->state, 3, H_MO_RELAXED);
        h_atomic_u32_store(&s->state, 0, H_MO_RELEASE);
        h_atomic_u32_store(&st->head, head + 1, H_MO_RELEASE);
        if (n < cap) out[n++] = e;
    }
    return n;
}

static void queue_clear_for_reset(hunmin_suggestion_ingest_state *st) {
    h_atomic32_store(&st->accepting, 0, H_MO_RELEASE);
    while (h_atomic_u32_load(&st->inflight, H_MO_ACQUIRE) != 0)
        h_cpu_relax();
    h_atomic_u32_store(&st->head, 0, H_MO_RELEASE);
    h_atomic_u32_store(&st->tail, 0, H_MO_RELEASE);
    h_atomic_u64_store(&st->claim_seq, 0, H_MO_RELEASE);
    h_atomic_u64_store(&st->dropped_watermark, 0, H_MO_RELEASE);
    h_atomic_u64_store(&st->key_dropped, 0, H_MO_RELEASE);
    for (int i = 0; i < INGEST_QUEUE_CAP; i++)
        h_atomic_u32_store(&st->slots[i].state, 0, H_MO_RELEASE);
    layout_cache_invalidate(st);
}

static int dirty_keys_append(hunmin_suggestion_ingest_state *st,
                             const key_event *events, int n) {
    if (n <= 0) return 0;
    if (st->ndirty_keys + n > st->capdirty_keys) {
        int nc = st->capdirty_keys ? st->capdirty_keys : 256;
        while (nc < st->ndirty_keys + n) nc *= 2;
        if (nc > INGEST_DIRTY_KEYS_MAX) nc = INGEST_DIRTY_KEYS_MAX;
        if (st->ndirty_keys + n > nc) return -1;
        key_event *p = (key_event *)realloc(st->dirty_keys,
                                            (size_t)nc * sizeof *p);
        if (!p) return -1;
        st->dirty_keys = p;
        st->capdirty_keys = nc;
    }
    memcpy(st->dirty_keys + st->ndirty_keys, events,
           (size_t)n * sizeof *events);
    st->ndirty_keys += n;
    return 0;
}

/* Drain queued keys into dirty state and retain them for commit-failure
 * retry/requeue. Returns 1 if state changed, 0 nothing, -1 error. */
static int drain_live_keys_locked(hunmin_suggestion_ingest_state *st) {
    if (!st || !st->state || !st->model_set) return 0;
    key_event *events = (key_event *)calloc(INGEST_QUEUE_CAP, sizeof *events);
    if (!events) return -1;
    int n = queue_drain_all(st, events, INGEST_QUEUE_CAP);
    uint64_t prev_seq = suggestion_state_key_press_seq(st->state);
    int changed = 0;
    if (n > 0) {
        if (dirty_keys_append(st, events, n) != 0) {
            /* Requeue what we could not retain (bounded capacity). */
            for (int i = 0; i < n; i++)
                queue_push_with_seq(st, events[i].digest, events[i].code,
                                    events[i].seq);
            suggestion_secure_zero(events, (size_t)INGEST_QUEUE_CAP * sizeof *events);
            free(events);
            return -1;
        }
        for (int i = 0; i < n; i++) {
            suggestion_state_apply_live_key(st->state, events[i].digest,
                                            events[i].code, events[i].seq);
        }
        changed = 1;
    }
    suggestion_secure_zero(events, (size_t)INGEST_QUEUE_CAP * sizeof *events);
    free(events);
    uint64_t wm = h_atomic_u64_load(&st->dropped_watermark, H_MO_ACQUIRE);
    if (wm > prev_seq) {
        suggestion_state_advance_key_press_seq(st->state, wm);
        changed = 1;
    } else if (n > 0 && suggestion_state_key_press_seq(st->state) != prev_seq) {
        changed = 1;
    }
    if (changed) st->dirty = 1;
    return changed;
}

/* Re-queue dirty drained keys ahead of newer events under bounded capacity. */
static void requeue_dirty_keys(hunmin_suggestion_ingest_state *st) {
    if (!st || st->ndirty_keys <= 0) return;
    key_event *old = (key_event *)malloc((size_t)INGEST_QUEUE_CAP *
                                         sizeof *old);
    if (!old) {
        for (int i = 0; i < st->ndirty_keys; i++)
            queue_count_drop(st, st->dirty_keys[i].seq);
        st->ndirty_keys = 0;
        return;
    }
    int nold = queue_drain_all(st, old, INGEST_QUEUE_CAP);
    for (int i = 0; i < st->ndirty_keys; i++) {
        key_event *e = &st->dirty_keys[i];
        (void)queue_push_with_seq(st, e->digest, e->code, e->seq);
    }
    for (int i = 0; i < nold; i++)
        (void)queue_push_with_seq(st, old[i].digest, old[i].code, old[i].seq);
    free(old);
    st->ndirty_keys = 0;
}

/* ------------------------------------------------------- transaction preparation */
static uint64_t view_current_version(const hunmin_suggestion_ingest_state *st) {
    return st && st->state ? suggestion_state_state_version(st->state) : 0;
}

static int retry_commit_locked(hunmin_suggestion_ingest_state *st,
                               uint64_t now_wall_ms) {
    if (!st || !st->state) return -1;
    int rc = suggestion_state_commit(st->state, now_wall_ms);
    if (rc != 0) return rc;
    st->dirty = 0;
    st->ndirty_keys = 0;
    st->dirty_base_version = suggestion_state_state_version(st->state);
    st->loaded = 1;
    st->model_ready = 1;
    if (publish_view_and_maps(st, 0, 1) != 0) return -1;
    return 0;
}

static int reload_state_locked(hunmin_suggestion_ingest_state *st,
                               uint64_t now_wall_ms) {
    if (!st || !st->state) return -1;
    int rc = suggestion_state_load(st->state, now_wall_ms);
    if (rc == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) {
        st->newer = 1;
        hub_swap_view(st->hub, NULL);
        return 2;
    }
    if (rc < 0) return -1;
    st->loaded = 1;
    st->dirty = 0;
    st->dirty_base_version = suggestion_state_state_version(st->state);
    st->model_ready = 1;
    if (publish_view_and_maps(st, 0, 1) != 0) return -1;
    return 0;
}

static int discard_dirty_and_reload(hunmin_suggestion_ingest_state *st,
                                    uint64_t now_wall_ms) {
    requeue_dirty_keys(st);
    st->dirty = 0;
    return reload_state_locked(st, now_wall_ms);
}

/* Common begin ordering: key check, header probe, dirty retry/requeue,
 * reload/newer. Derive-before-model is a key-only no-op. */
static int prepare_tx_locked(hunmin_suggestion_ingest_state *st,
                             uint64_t now_wall_ms) {
    if (!st) return -1;
    if (st->newer) return 2;
    if (!st->model_set) return 0; /* derive pre-model: no state I/O */
    if (!st->digests_valid || !st->state) {
        int er = ensure_state_open(st, st->fixed ? st->fixed_model : st->model,
                                   now_wall_ms, 0);
        if (er != 0) return er;
    }
    suggestion_state_probe_info info;
    if (suggestion_state_probe_dir(st->dir, &info) != 0) return -1;
    if (info.newer_schema) {
        st->newer = 1;
        hub_swap_view(st->hub, NULL);
        return 2;
    }
    int cur = info.current_slot;
    if (st->dirty) {
        if (cur < 0) {
            int any_file = info.file_present[0] || info.file_present[1];
            if (!any_file) {
                /* Fresh state never committed: retry the dirty commit. */
                return retry_commit_locked(st, now_wall_ms);
            }
            /* Snapshot files exist but headers are unusable: discard dirty
             * rounds/requeue keys and follow the normal corrupt-state load. */
            return discard_dirty_and_reload(st, now_wall_ms);
        }
        int key_mismatch = memcmp(info.key_id[cur], st->key_id, 8) != 0;
        int model_mismatch = memcmp(info.model_digest[cur], st->model_digest, 8) != 0;
        if (key_mismatch || model_mismatch) {
            return discard_dirty_and_reload(st, now_wall_ms);
        }
        if (info.version[cur] == st->dirty_base_version) {
            int bv = suggestion_state_body_valid(st->dir, cur);
            if (bv < 0) return -1;
            if (bv == 1) {
                /* Retry committing dirty state first. */
                return retry_commit_locked(st, now_wall_ms);
            }
            /* Corrupt body: never overwrite it with dirty state; discard dirty
             * rounds, requeue drained keys, then normal corrupt-state load. */
            return discard_dirty_and_reload(st, now_wall_ms);
        }
        if (info.version[cur] > st->dirty_base_version) {
            /* Another frontend committed newer state: discard dirty rounds,
             * requeue drained keys and reload the newer snapshot. */
            return discard_dirty_and_reload(st, now_wall_ms);
        }
        return -1;
    }
    uint64_t cached = view_current_version(st);
    int need_reload = !st->loaded || !st->state;
    if (cur >= 0) {
        if (memcmp(info.key_id[cur], st->key_id, 8) != 0 ||
            memcmp(info.model_digest[cur], st->model_digest, 8) != 0)
            need_reload = 1;
        if (info.version[cur] > cached) need_reload = 1;
    }
    if (need_reload) return reload_state_locked(st, now_wall_ms);
    if (!st->loaded) return reload_state_locked(st, now_wall_ms);
    return 0;
}

int suggestion_ingest_tx_begin(hunmin_suggestion_ingest_state *st) {
    if (!st) return -1;
    if (st->newer) return 2;
    if (check_key_generation(st) != 0) return -1;
    uint64_t now = ingest_now_wall_ms();
    if (!st->model_set) return 0;
    return prepare_tx_locked(st, now);
}

int suggestion_ingest_tx_finish(hunmin_suggestion_ingest_state *st,
                                uint64_t now_wall_ms) {
    if (!st) return -1;
    if (st->newer) return 2;
    if (!st->model_set || !st->state) return 0;
    if (drain_live_keys_locked(st) < 0) return -1;
    if (!st->dirty) return 0;
    return retry_commit_locked(st, now_wall_ms);
}

int suggestion_ingest_tx_flush(hunmin_suggestion_ingest_state *st,
                               uint64_t now_wall_ms) {
    if (!st) return -1;
    if (st->newer) return 2;
    /* Derive pre-model flush is a 0 no-op without key access or files. */
    if (!st->model_set) return 0; /* queued keys stay intact */
    if (check_key_generation(st) != 0) return -1;
    int pr = prepare_tx_locked(st, now_wall_ms);
    if (pr != 0) return pr;
    if (drain_live_keys_locked(st) < 0) return -1;
    if (!st->dirty) return 0;
    return retry_commit_locked(st, now_wall_ms);
}

/* -------------------------------------------------------- round validation */
static const char *const INGEST_SF[] = {"physical", "onscreen", NULL};
static const char *const INGEST_FE[] = {"tsf", "fcitx5", "ibus", "android", NULL};
static const char *const INGEST_MODE[] = {"hangul", "latin", NULL};
static const char *const INGEST_OK[] = {"completion", "typo", NULL};
static const char *const INGEST_CAUSE[] = {
    "none", "physical-neighbour", "transposition-rollover",
    "rare-key-recall", "omission", "doubling", "onscreen-neighbour",
    "digit-in-word", "space-in-word", "unknown", "insertion", NULL
};
static const char *const INGEST_EU[] = {"none", "key", "syllable", NULL};
static const char *const INGEST_EP[] = {"none", "start", "middle", "late", NULL};

static const char *ingest_derived_ep(uint32_t ei, uint32_t ew) {
    if (ei == 0) return "start";
    if (ei > 0 && (ew == 0 || ei >= ew - 1)) return "late";
    return "middle";
}

static int validate_one_final(const hunmin_suggestion_record *r) {
    if (!r) return -1;
    if (r->v != HUNMIN_SUGGESTION_SCHEMA_VERSION) return -1;
    if (r->shown != 1) return -1;
    if (!hex_lower(r->ki, 16)) return -1;
    if (!valid_session(r->s)) return -1;
    if (r->seq < 1) return -1;
    if (!schema_allowed(r->mv, 48)) return -1;
    if (!schema_allowed(r->lay, 31)) return -1;
    if (r->has_llay && !schema_allowed(r->llay, 31)) return -1;
    if (!str_one_of(r->sf, INGEST_SF) || !str_one_of(r->fe, INGEST_FE) ||
        !str_one_of(r->mode, INGEST_MODE) || !str_one_of(r->ok, INGEST_OK) ||
        !str_one_of(r->cause, INGEST_CAUSE) || !str_one_of(r->eu, INGEST_EU) ||
        !str_one_of(r->ep, INGEST_EP))
        return -1;
    if (r->ei > 255 || r->ew > 255 || r->ed > 255) return -1;
    if (r->gm & ~HUNMIN_SUGGESTION_GM_BITS) return -1;
    if (r->fm & ~0x003Fu) return -1;
    if (!(r->fm & 0x0001u) && r->fq != 0) return -1;
    if (!(r->fm & 0x0004u) && r->cx != 0) return -1;
    if (!(r->fm & 0x0008u) && r->ec != 0) return -1;
    if (!(r->fm & 0x0010u) && r->kf != 0) return -1;
    if (!(r->fm & 0x0002u)) { if (r->mr != 0xFFFFFFFFu) return -1; }
    else if (r->mr > 499) return -1;
    if (!(r->fm & 0x0020u)) { if (r->kr != 0xFFFFFFFFu) return -1; }
    else if (r->kr > 4294967294u) return -1;
    int kh_present = (r->fm & 0x0030u) != 0;
    if (kh_present != (r->has_kh != 0)) return -1;
    if (r->has_kh && !hex_lower(r->kh, 32)) return -1;
    if (r->has_ph && !hex_lower(r->ph, 32)) return -1;
    if (r->has_fh && !hex_lower(r->fh, 32)) return -1;
    if (!hex_lower(r->sh, 32) || !hex_lower(r->th, 32)) return -1;
    if (r->rk > 7 || r->on < 1 || r->on > 8 || r->rk >= r->on) return -1;
    if (strcmp(r->ok, "completion") == 0) {
        if (strcmp(r->cause, "none") != 0 || strcmp(r->eu, "none") != 0 ||
            r->ei != 255 || strcmp(r->ep, "none") != 0 || r->ew != 0 ||
            r->ed != 0)
            return -1;
    } else {
        if (strcmp(r->cause, "none") == 0) return -1;
        if (!(r->ed == 1 || r->ed == 2 || r->ed == 255)) return -1;
        int end_ok = strcmp(r->cause, "omission") == 0 ||
                     strcmp(r->cause, "doubling") == 0;
        if (strcmp(r->eu, "none") == 0) {
            if (r->ei != 255 || r->ew != 0 || strcmp(r->ep, "none") != 0)
                return -1;
        } else {
            if (r->ew == 0 || r->ei > 254 || r->ei > r->ew) return -1;
            if (r->ei == r->ew && (!end_ok || r->ew > 254)) return -1;
            if (strcmp(r->ep, ingest_derived_ep(r->ei, r->ew)) != 0)
                return -1;
        }
        int known = strcmp(r->cause, "unknown") != 0;
        if (known) {
            if (strcmp(r->eu, "none") == 0) return -1;
            if (!(r->ed == 1 || r->ed == 2)) return -1;
        }
        if (strcmp(r->cause, "space-in-word") == 0 &&
            strcmp(r->eu, "syllable") != 0)
            return -1;
        if (strcmp(r->cause, "physical-neighbour") == 0 ||
            strcmp(r->cause, "transposition-rollover") == 0 ||
            strcmp(r->cause, "rare-key-recall") == 0 ||
            strcmp(r->cause, "omission") == 0 ||
            strcmp(r->cause, "doubling") == 0 ||
            strcmp(r->cause, "onscreen-neighbour") == 0 ||
            strcmp(r->cause, "digit-in-word") == 0 ||
            strcmp(r->cause, "insertion") == 0) {
            if (strcmp(r->eu, "key") != 0) return -1;
        }
    }
    const char *oc = r->oc;
    if (strcmp(oc, "kept") == 0) {
        if (r->dt == UINT64_MAX || !r->has_sd || r->has_fh) return -1;
    } else if (strcmp(oc, "dismissed") == 0) {
        if (r->dt == UINT64_MAX || r->has_sd || r->has_fh) return -1;
    } else if (strcmp(oc, "retyped") == 0) {
        if (r->dt == UINT64_MAX || r->has_sd || !r->has_fh) return -1;
        if (strcmp(r->fh, r->th) == 0) return -1;
    } else if (strcmp(oc, "backspace-undone") == 0) {
        if (r->dt == UINT64_MAX || !r->has_sd) return -1;
    } else if (strcmp(oc, "not-chosen") == 0) {
        if (r->dt == UINT64_MAX || r->has_sd || r->has_fh) return -1;
    } else if (strcmp(oc, "mode-switched") == 0) {
        if (r->dt == UINT64_MAX || r->has_fh) return -1;
    } else if (strcmp(oc, "unknown") == 0) {
        if (r->has_fh) return -1;
    } else {
        return -1; /* pending / not-shown / unknown word */
    }
    return 0;
}

static int validate_round_records(const hunmin_suggestion_record *records,
                                  int count, char base_out[49]) {
    if (!records || count < 1 || count > 8) return -1;
    if (!valid_session(records[0].s)) return -1;
    if (!hex_lower(records[0].ki, 16)) return -1;
    if (!records[0].mv[0] || !schema_allowed(records[0].mv, 48)) return -1;
    if (records[0].sid == 0) { /* sid may be 0? schema permits any u64 */ }
    if (records[0].on != count) return -1;
    for (int i = 0; i < count; i++) {
        const hunmin_suggestion_record *r = &records[i];
        if (validate_one_final(r) != 0) return -1;
        if (strcmp(r->s, records[0].s) != 0) return -1;
        if (strcmp(r->ki, records[0].ki) != 0) return -1;
        if (strcmp(r->mv, records[0].mv) != 0) return -1;
        if (r->sid != records[0].sid) return -1;
        if (r->on != count) return -1;
        if (r->rk != (uint8_t)i) return -1;
        if (records[0].seq > UINT64_MAX - (uint64_t)i) return -1;
        if (r->seq != records[0].seq + (uint64_t)i) return -1;
    }
    /* Outcome matrix: selected carrier = unique has_sd record. */
    int carriers = 0, carrier_oc_idx = -1;
    for (int i = 0; i < count; i++)
        if (records[i].has_sd) { carriers++; carrier_oc_idx = i; }
    if (carriers > 1) return -1;
    if (carriers == 0) {
        int all_dismissed = 1, all_retyped = 1;
        int all_ms = 1, all_unknown = 1;
        for (int i = 0; i < count; i++) {
            const char *oc = records[i].oc;
            if (strcmp(oc, "dismissed") != 0) all_dismissed = 0;
            if (strcmp(oc, "retyped") != 0) all_retyped = 0;
            if (strcmp(oc, "mode-switched") != 0) {
                all_ms = 0;
                if (strcmp(oc, "unknown") != 0) all_unknown = 0;
            } else {
                all_unknown = 0;
            }
            if (strcmp(oc, "not-chosen") == 0) return -1;
        }
        if (!all_dismissed && !all_retyped && !all_ms && !all_unknown)
            return -1;
    } else {
        const hunmin_suggestion_record *car = &records[carrier_oc_idx];
        const char *coc = car->oc;
        int carrier_ok = strcmp(coc, "kept") == 0 ||
                         strcmp(coc, "backspace-undone") == 0 ||
                         strcmp(coc, "mode-switched") == 0 ||
                         strcmp(coc, "unknown") == 0;
        if (!carrier_ok) return -1;
        for (int i = 0; i < count; i++) {
            if (i == carrier_oc_idx) continue;
            if (strcmp(records[i].oc, "not-chosen") != 0) return -1;
            if (records[i].has_sd) return -1;
        }
    }
    if (!ingest_base_model(records[0].mv, base_out)) return -1;
    return 0;
}

static const char *const INGEST_CL[] = {"hangul", "latin", NULL};
static const char *const INGEST_CK[] = {
    "lexicon", "dictionary", "command", "compound", "ending", "user",
    "mixed", "other", NULL
};
static const char *const INGEST_MC[] = {"none", "hangul", "latin", "unknown", NULL};

static int validate_one_final_v2(const hunmin_suggestion_record_v2 *r) {
    if (!r) return -1;
    if (r->v1.v != HUNMIN_SUGGESTION_SCHEMA_VERSION_V2) return -1;
    /* Same shared-field validation as v1 (copy with v=1). */
    hunmin_suggestion_record base = r->v1;
    base.v = HUNMIN_SUGGESTION_SCHEMA_VERSION;
    if (validate_one_final(&base) != 0) return -1;
    if (!schema_allowed(r->cl, 15) || !str_one_of(r->cl, INGEST_CL)) return -1;
    if (r->co > 1) return -1;
    if (!schema_allowed(r->ck, 23) || !str_one_of(r->ck, INGEST_CK)) return -1;
    if (!schema_allowed(r->cv, 32) ||
        strcmp(r->cv, HUNMIN_SUGGESTION_CONFIDENCE_FORMULA_V2) != 0)
        return -1;
    if (!schema_allowed(r->mc, 15) || !str_one_of(r->mc, INGEST_MC)) return -1;
    if (strcmp(r->v1.mode, "latin") == 0) {
        if (!r->v1.has_llay || !r->v1.llay[0] ||
            strcmp(r->v1.llay, r->v1.lay) == 0)
            return -1;
    }
    int expected_co = strcmp(r->cl, r->v1.mode) != 0 ? 1 : 0;
    if ((int)r->co != expected_co) return -1;
    if (r->cf > 100) return -1;
    const char *oc = r->v1.oc;
    if (strcmp(oc, "kept") == 0) {
        const char *want = r->co ? r->cl : "none";
        if (strcmp(r->mc, want) != 0) return -1;
    } else if (strcmp(oc, "backspace-undone") == 0 ||
               strcmp(oc, "dismissed") == 0 ||
               strcmp(oc, "retyped") == 0 ||
               strcmp(oc, "not-chosen") == 0) {
        if (strcmp(r->mc, "none") != 0) return -1;
    } else if (strcmp(oc, "mode-switched") == 0) {
        if (strcmp(r->mc, "hangul") != 0 && strcmp(r->mc, "latin") != 0 &&
            strcmp(r->mc, "unknown") != 0)
            return -1;
    } else if (strcmp(oc, "unknown") == 0) {
        if (strcmp(r->mc, "none") != 0 && strcmp(r->mc, "unknown") != 0)
            return -1;
    } else {
        return -1;
    }
    if (strcmp(r->v1.mode, "latin") == 0 && strcmp(r->v1.ok, "typo") == 0) {
        if (strcmp(r->v1.cause, "digit-in-word") == 0 ||
            strcmp(r->v1.cause, "space-in-word") == 0 ||
            strcmp(r->v1.eu, "syllable") == 0)
            return -1;
    }
    if (strcmp(r->ck, "mixed") == 0) {
        /* FE25 2026-12-26 (#339): mixed stem+particle correlations. */
        if (strcmp(r->v1.mode, "latin") != 0) return -1;
        if (strcmp(r->cl, "latin") != 0) return -1;
        if (r->co != 0) return -1;
        if (strcmp(r->v1.ok, "completion") != 0) return -1;
        if (strcmp(r->v1.cause, "none") != 0 ||
            strcmp(r->v1.eu, "none") != 0 || r->v1.ei != 255 ||
            strcmp(r->v1.ep, "none") != 0 || r->v1.ew != 0 || r->v1.ed != 0)
            return -1;
        if (strcmp(r->v1.oc, "mode-switched") == 0) {
            if (strcmp(r->mc, "hangul") != 0 && strcmp(r->mc, "latin") != 0 &&
                strcmp(r->mc, "unknown") != 0)
                return -1;
        } else if (strcmp(r->v1.oc, "unknown") == 0) {
            if (strcmp(r->mc, "none") != 0 && strcmp(r->mc, "unknown") != 0)
                return -1;
        } else if (strcmp(r->mc, "none") != 0) {
            return -1;
        }
    }
    return 0;
}

static int validate_round_records_v2(const hunmin_suggestion_record_v2 *records,
                                     int count, char base_out[49]) {
    if (!records || count < 1 || count > 8) return -1;
    hunmin_suggestion_record v1s[8];
    for (int i = 0; i < count; i++) {
        if (validate_one_final_v2(&records[i]) != 0) return -1;
        v1s[i] = records[i].v1;
        v1s[i].v = HUNMIN_SUGGESTION_SCHEMA_VERSION;
    }
    return validate_round_records(v1s, count, base_out);
}

/* ------------------------------------------------------------- public API */
static hunmin_suggestion_ingest_state *ingest_alloc(void) {
    hunmin_suggestion_ingest_state *st =
        (hunmin_suggestion_ingest_state *)calloc(1, sizeof *st);
    if (!st) return NULL;
    st->slots = (queue_slot *)calloc(INGEST_QUEUE_CAP, sizeof *st->slots);
    if (!st->slots) { free(st); return NULL; }
    cfg_defaults(&st->cfg);
    h_spin_init(&st->cache.lock);
    h_spin_init(&st->attach_lock);
    h_atomic_u64_init(&st->observed_gen, 0);
    st->hub = hub_new();
    if (!st->hub) { free(st->slots); free(st); return NULL; }
    queue_init(st);
    return st;
}

hunmin_suggestion_ingest_state *hunmin_suggestion_ingest_new_with_key_source(
    const char *private_dir, const char *model_version,
    const hunmin_suggestion_key_source *source) {
    if (!source || !source->acquire || !source->release) return NULL;
    char base[49];
    int fixed = 0;
    if (model_version && *model_version) {
        if (!ingest_base_model(model_version, base)) return NULL;
        fixed = 1;
    } else {
        base[0] = 0;
    }
    hunmin_suggestion_ingest_state *st = ingest_alloc();
    if (!st) return NULL;
    if (private_dir) snprintf(st->dir, sizeof st->dir, "%s", private_dir);
    st->source = *source;
    st->has_source = 1;
    st->fixed = fixed;
    if (fixed) {
        snprintf(st->fixed_model, sizeof st->fixed_model, "%s", base);
        snprintf(st->model, sizeof st->model, "%s", base);
        st->model_set = 1;
        /* Digests/state are opened lazily under the key lease (no I/O here). */
    }
    return st;
}

hunmin_suggestion_ingest_state *hunmin_suggestion_ingest_new(
    const char *private_dir, const char *model_version, const uint8_t key[32]) {
    if (!key) return NULL;
    static_key_source *ks = (static_key_source *)calloc(1, sizeof *ks);
    if (!ks) return NULL;
    memcpy(ks->key, key, 32);
    hunmin_suggestion_key_source src;
    src.user = ks;
    src.acquire = static_source_acquire;
    src.release = static_source_release;
    hunmin_suggestion_ingest_state *st =
        hunmin_suggestion_ingest_new_with_key_source(private_dir, model_version,
                                                     &src);
    if (!st) {
        memset(ks, 0, sizeof *ks);
        free(ks);
        return NULL;
    }
    st->raw_source = ks;
    return st;
}

int hunmin_suggestion_ingest_load(hunmin_suggestion_ingest_state *st,
                                  uint64_t now_wall_ms) {
    if (!st) return -1;
    if (st->newer) return 2;
    if (!st->model_set) return 0; /* derive pre-model: no-op, no I/O */
    const char *model = st->fixed ? st->fixed_model : st->model;
    if (!st->state || !st->digests_valid || strcmp(st->model, model) != 0) {
        int er = ensure_state_open(st, model, now_wall_ms, 0);
        if (er != 0) return er;
    } else if (check_key_generation(st) != 0) {
        return -1; /* retired/rotated key generation */
    }
    if (st->dirty) {
        /* Loading snapshots discards uncommitted state; re-queue drained keys
         * so the next commit re-applies them once. */
        requeue_dirty_keys(st);
        st->dirty = 0;
    }
    int rc = suggestion_state_load(st->state, now_wall_ms);
    if (rc == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) {
        st->newer = 1;
        st->model_ready = 0;
        hub_swap_view(st->hub, NULL);
        return 2;
    }
    if (rc < 0) return -1;
    st->loaded = 1;
    st->dirty = 0;
    st->dirty_base_version = suggestion_state_state_version(st->state);
    st->ndirty_keys = 0;
    st->model_ready = 1;
    if (publish_view_and_maps(st, 0, 1) != 0) return -1;
    return 0;
}

static int ingest_round_impl(hunmin_suggestion_ingest_state *st,
                             const hunmin_suggestion_record *records,
                             const hunmin_suggestion_record_v2 *records2,
                             int count) {
    if (!st) return -1;
    if (!records && !records2) return count == 0 ? 0 : -1;
    if (count < 0) return -1;
    if (count == 0) return 0;
    if (count > 8) return HUNMIN_SUGGESTION_INGEST_DROP;
    if (st->newer) return HUNMIN_SUGGESTION_INGEST_DISABLED_NEWER;
    char base[49];
    hunmin_suggestion_record normalized[8];
    const hunmin_suggestion_record *inrecs = records;
    if (records2) {
        if (validate_round_records_v2(records2, count, base) != 0)
            return HUNMIN_SUGGESTION_INGEST_DROP;
        for (int i = 0; i < count; i++) {
            normalized[i] = records2[i].v1;
            normalized[i].v = HUNMIN_SUGGESTION_SCHEMA_VERSION;
        }
        inrecs = normalized;
    } else {
        if (validate_round_records(records, count, base) != 0)
            return HUNMIN_SUGGESTION_INGEST_DROP;
    }
    /* Missing/retired/rotated key lease is RETRY; no key bytes are read. */
    if (check_key_generation(st) != 0)
        return HUNMIN_SUGGESTION_INGEST_RETRY;
    uint64_t now = ingest_now_wall_ms();
    int der = 0;
    if (!st->fixed) {
        if (!st->model_set) {
            /* Derive-on-first-round: validate first, then open/load state. */
            uint8_t kid[8], mod[8];
            if (compute_digests(st, base, kid, mod) != 0)
                return HUNMIN_SUGGESTION_INGEST_RETRY;
            st->state = suggestion_state_new_digests(st->dir, kid, mod, base);
            if (!st->state) return HUNMIN_SUGGESTION_INGEST_RETRY;
            memcpy(st->key_id, kid, 8);
            memcpy(st->model_digest, mod, 8);
            st->digests_valid = 1;
            snprintf(st->model, sizeof st->model, "%s", base);
            st->model_set = 1;
            suggestion_state_configure(st->state, &st->cfg);
            int lr = suggestion_state_load(st->state, now);
            if (lr == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) {
                st->newer = 1;
                hub_swap_view(st->hub, NULL);
                return HUNMIN_SUGGESTION_INGEST_DISABLED_NEWER;
            }
            if (lr < 0) return HUNMIN_SUGGESTION_INGEST_RETRY;
            st->loaded = 1;
            st->dirty = 0;
            st->model_ready = 0;
            st->dirty_base_version =
                suggestion_state_state_version(st->state);
            der = 1;
        } else if (strcmp(st->model, base) != 0) {
            /* Derive mode model change: discard uncommitted old-model dirty
             * state and reopen under the model-mismatch fresh rule. */
            if (st->dirty) requeue_dirty_keys(st);
            st->dirty = 0;
            st->ndirty_keys = 0;
            uint8_t kid[8], mod[8];
            if (compute_digests(st, base, kid, mod) != 0)
                return HUNMIN_SUGGESTION_INGEST_RETRY;
            if (st->state) suggestion_state_free(st->state);
            st->state = suggestion_state_new_digests(st->dir, kid, mod, base);
            if (!st->state) return HUNMIN_SUGGESTION_INGEST_RETRY;
            memcpy(st->key_id, kid, 8);
            memcpy(st->model_digest, mod, 8);
            st->digests_valid = 1;
            snprintf(st->model, sizeof st->model, "%s", base);
            suggestion_state_configure(st->state, &st->cfg);
            int lr = suggestion_state_load(st->state, now);
            if (lr == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) {
                st->newer = 1;
                hub_swap_view(st->hub, NULL);
                return HUNMIN_SUGGESTION_INGEST_DISABLED_NEWER;
            }
            if (lr < 0) return HUNMIN_SUGGESTION_INGEST_RETRY;
            st->loaded = 1;
            st->dirty = 0;
            st->model_ready = 0;
            st->dirty_base_version =
                suggestion_state_state_version(st->state);
            der = 1;
        }
    } else {
        if (!st->digests_valid || !st->state) {
            int er = ensure_state_open(st, st->fixed_model, now, 0);
            if (er != 0) return er;
        }
    }
    (void)der;
    /* Idempotent skip when every member is already consumed. */
    uint64_t max_seq = inrecs[count - 1].seq;
    if (st->state &&
        max_seq <= suggestion_state_consumed_seq(st->state))
        return HUNMIN_SUGGESTION_INGEST_OK;
    /* Normalize mv to the derived base for state model matching. */
    hunmin_suggestion_record norm[8];
    for (int i = 0; i < count; i++) {
        norm[i] = inrecs[i];
        snprintf(norm[i].mv, sizeof norm[i].mv, "%s", base);
    }
    int rc = suggestion_state_ingest_round(st->state, norm, count);
    if (rc != 0) return HUNMIN_SUGGESTION_INGEST_RETRY;
    st->dirty = 1;
    return HUNMIN_SUGGESTION_INGEST_OK;
}

int hunmin_suggestion_ingest_round(hunmin_suggestion_ingest_state *st,
                                   const hunmin_suggestion_record *records,
                                   int count) {
    return ingest_round_impl(st, records, NULL, count);
}

int hunmin_suggestion_ingest_round_v2(hunmin_suggestion_ingest_state *st,
                                      const hunmin_suggestion_record_v2 *records,
                                      int count) {
    return ingest_round_impl(st, NULL, records, count);
}

int hunmin_suggestion_ingest_commit(hunmin_suggestion_ingest_state *st,
                                    uint64_t now_wall_ms) {
    if (!st) return -1;
    if (st->newer) return 2;
    if (!st->model_set) return 0; /* derive pre-model no-op */
    /* Missing/retired/rotated key lease is RETRY; no key bytes are read. */
    if (check_key_generation(st) != 0) return HUNMIN_SUGGESTION_INGEST_RETRY;
    if (!st->digests_valid || !st->state) {
        int er = ensure_state_open(st, st->fixed ? st->fixed_model : st->model,
                                   now_wall_ms, 0);
        if (er != 0) return er;
    }
    if (!st->dirty) {
        /* Clean commit: follow the shared begin ordering so a stale handle
         * reloads newer or key-mismatched disk state before writing. */
        int pr = prepare_tx_locked(st, now_wall_ms);
        if (pr != 0) return pr;
    }
    /* Never clobber a newer or body-corrupt snapshot written by another
     * process. The probe checks headers only; a dirty retry verifies the body
     * when the disk version equals the dirty base. */
    suggestion_state_probe_info info;
    if (suggestion_state_probe_dir(st->dir, &info) != 0) return -1;
    if (info.newer_schema) {
        st->newer = 1;
        st->model_ready = 0;
        hub_swap_view(st->hub, NULL);
        return 2;
    }
    int cur = info.current_slot;
    int dirty_discarded = 0;
    if (st->dirty) {
        int same_identity = cur >= 0 &&
            memcmp(info.key_id[cur], st->key_id, 8) == 0 &&
            memcmp(info.model_digest[cur], st->model_digest, 8) == 0;
        int any_file = info.file_present[0] || info.file_present[1];
        if ((cur < 0 && any_file) ||
            (same_identity && info.version[cur] > st->dirty_base_version) ||
            (same_identity && info.version[cur] == st->dirty_base_version &&
             suggestion_state_body_valid(st->dir, cur) == 0) ||
            (cur >= 0 && !same_identity)) {
            requeue_dirty_keys(st);
            st->dirty = 0;
            int rr = reload_state_locked(st, now_wall_ms);
            if (rr != 0) return rr;
            return 0; /* dirty rounds discarded; queued keys flush next */
        }
        if (same_identity && info.version[cur] < st->dirty_base_version)
            return -1; /* disk went backwards of the dirty base: fail closed */
        if (same_identity && info.version[cur] == st->dirty_base_version) {
            int bv = suggestion_state_body_valid(st->dir, cur);
            if (bv < 0) return -1;
            if (bv == 0) {
                requeue_dirty_keys(st);
                st->dirty = 0;
                int rr = reload_state_locked(st, now_wall_ms);
                if (rr != 0) return rr;
                return 0;
            }
        }
        (void)dirty_discarded;
    }
    if (drain_live_keys_locked(st) < 0) return -1;
    int rc = suggestion_state_commit(st->state, now_wall_ms);
    if (rc != 0) return -1;
    st->loaded = 1;
    st->dirty = 0;
    st->ndirty_keys = 0;
    st->model_ready = 1;
    st->dirty_base_version = suggestion_state_state_version(st->state);
    if (publish_view_and_maps(st, 0, 1) != 0) return -1;
    return 0;
}

uint64_t hunmin_suggestion_ingest_consumed_seq(
    const hunmin_suggestion_ingest_state *st) {
    return st && st->state ? suggestion_state_consumed_seq(st->state) : 0;
}

void hunmin_suggestion_ingest_free(hunmin_suggestion_ingest_state *st) {
    if (!st) return;
    /* Mark inactive and clear provider + detach hook on every layer. */
    if (st->hub) {
        h_spin_lock(&st->hub->lock);
        st->hub->active = 0;
        h_spin_unlock(&st->hub->lock);
    }
    h_spin_lock(&st->attach_lock);
    for (int i = 0; i < st->natt; i++) {
        attach_entry *e = &st->att[i];
        if (e->layer) {
            hm_cand_set_provider_detach(e->layer, NULL, NULL);
            hunmin_buffered_preedit_candidate_set_personal_state(e->layer,
                                                                 NULL);
        }
        if (e->pctx) retire_pctx_locked(st, e->pctx);
    }
    free(st->att);
    st->att = NULL;
    st->natt = 0;
    provider_ctx *rp = st->retired;
    st->retired = NULL;
    h_spin_unlock(&st->attach_lock);
    while (rp) {
        provider_ctx *next = rp->retired_next;
        pctx_free(rp);
        rp = next;
    }
    queue_clear_for_reset(st);
    if (st->state) suggestion_state_free(st->state);
    if (st->dirty_keys) {
        suggestion_secure_zero(st->dirty_keys,
                               (size_t)st->capdirty_keys * sizeof *st->dirty_keys);
        free(st->dirty_keys);
    }
    if (st->slots) {
        suggestion_secure_zero(st->slots,
                               (size_t)INGEST_QUEUE_CAP * sizeof *st->slots);
        free(st->slots);
    }
    if (st->hub) hub_unref(st->hub);
    if (st->raw_source) {
        suggestion_secure_zero(st->raw_source, sizeof *st->raw_source);
        free(st->raw_source);
    }
    suggestion_secure_zero(st, sizeof *st);
    free(st);
}

int hunmin_suggestion_ingest_attach_layer(hunmin_suggestion_ingest_state *st,
                                          hunmin_buffered_preedit *l) {
    if (!st || !l) return -1;
    /* Remove any existing binding for this layer first. */
    hunmin_suggestion_ingest_detach_layer(st, l);
    int did_load = 0;
    if (st->model_set && !st->loaded && !st->dirty && !st->newer) {
        /* Fixed model: load lazily at initial attach (off key path). */
        uint64_t now = ingest_now_wall_ms();
        int er = ensure_state_open(st, st->fixed ? st->fixed_model : st->model,
                                   now, 0);
        if (er == 0) {
            int lr = suggestion_state_load(st->state, now);
            if (lr == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) {
                st->newer = 1;
                st->model_ready = 0;
                hub_swap_view(st->hub, NULL);
            } else if (lr >= 0) {
                st->loaded = 1;
                st->dirty = 0;
                st->model_ready = 1;
                did_load = 1;
                st->dirty_base_version =
                    suggestion_state_state_version(st->state);
            }
        }
    }
    int can_bind = st->model_set && st->state && st->model_ready && !st->newer;
    if (can_bind) {
        /* Initial attach after load publishes the first view; an attach during
         * an uncommitted transaction reuses the last committed view unchanged.
         * Pending layers are installed by the shared map/install pass. */
        if (publish_view_and_maps(st, 0, did_load) != 0)
            return -1;
    }
    h_spin_lock(&st->attach_lock);
    if (st->natt == st->capatt) {
        int nc = st->capatt ? st->capatt * 2 : 2;
        attach_entry *p = (attach_entry *)realloc(st->att,
                                                  (size_t)nc * sizeof *p);
        if (!p) { h_spin_unlock(&st->attach_lock); return -1; }
        st->att = p;
        st->capatt = nc;
    }
    attach_entry *e = &st->att[st->natt];
    memset(e, 0, sizeof *e);
    e->layer = l;
    e->pending = 1;
    st->natt++;
    /* Prefetch lexicon (lazy I/O) before any key lease; the attach lock
     * prevents a concurrent detach/free of this layer. */
    (void)hm_cand_lexicon_count(l);
    hunmin_suggestion_key_lease lease;
    int lease_ok = can_bind && key_acquire(st, &lease) == 0;
    if (!lease_ok) {
        hm_cand_set_provider_detach(l, on_layer_detach, st);
        h_spin_unlock(&st->attach_lock);
        return 0;
    }
    if (entry_install_provider(st, e, lease.key, lease.generation) != 0) {
        e->pending = 1;
        hm_cand_set_provider_detach(l, on_layer_detach, st);
    }
    key_release(st, &lease);
    h_spin_unlock(&st->attach_lock);
    return 0;
}
void hunmin_suggestion_ingest_detach_layer(hunmin_suggestion_ingest_state *st,
                                           hunmin_buffered_preedit *l) {
    if (!st || !l) return;
    h_spin_lock(&st->attach_lock);
    for (int i = 0; i < st->natt; i++) {
        if (st->att[i].layer == l) {
            /* Clear provider + detach hook explicitly, then remove. */
            hm_cand_set_provider_detach(l, NULL, NULL);
            if (st->att[i].pctx)
                hunmin_buffered_preedit_candidate_set_personal_state(l, NULL);
            remove_att_index_locked(st, i, 0);
            break;
        }
    }
    h_spin_unlock(&st->attach_lock);
}

int hunmin_suggestion_ingest_prepare_layout(hunmin_suggestion_ingest_state *st,
                                            const char *layout) {
    if (!st || !layout || !*layout || strlen(layout) > INGEST_LAYOUT_LEN)
        return -1;
    if (st->newer) return -1;
    hunmin_suggestion_key_lease lease;
    if (key_acquire(st, &lease) != 0) return -1;
    if (!st->gen_seen) {
        st->gen_seen = 1;
        h_atomic_u64_store(&st->observed_gen, lease.generation, H_MO_RELEASE);
    }
    uint8_t d[16];
    suggestion_hmac16(lease.key, "suggestion1:layout", layout, strlen(layout),
                      d);
    uint64_t gen = lease.generation;
    key_release(st, &lease);
    h_spin_lock(&st->cache.lock);
    int found = -1;
    for (int i = 0; i < st->cache.count; i++) {
        if (strcmp(st->cache.entries[i].layout, layout) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        if (st->cache.count < INGEST_MAX_LAYOUTS) {
            found = st->cache.count++;
        } else {
            found = st->cache.next_evict % INGEST_MAX_LAYOUTS;
            st->cache.next_evict++;
        }
    }
    if (found >= 0) {
        layout_entry *e = &st->cache.entries[found];
        snprintf(e->layout, sizeof e->layout, "%s", layout);
        memcpy(e->digest, d, 8);
        e->generation = gen;
    }
    h_spin_unlock(&st->cache.lock);
    return 0;
}

int hunmin_suggestion_ingest_live_key(hunmin_suggestion_ingest_state *st,
                                      const char *layout, uint16_t key_code) {
    if (!st || !layout) return -1;
    if (h_atomic32_load(&st->accepting, H_MO_ACQUIRE) == 0) return 0;
    h_atomic_u32_fetch_add(&st->inflight, 1, H_MO_ACQUIRE);
    if (h_atomic32_load(&st->accepting, H_MO_ACQUIRE) == 0) {
        h_atomic_u32_fetch_add(&st->inflight, (uint32_t)-1, H_MO_RELEASE);
        return 0;
    }
    uint8_t digest[8];
    int hit = layout_cache_lookup(st, layout, digest);
    if (!hit) {
        h_atomic_u32_fetch_add(&st->inflight, (uint32_t)-1, H_MO_RELEASE);
        return 0;
    }
    uint64_t seq = h_atomic_u64_fetch_add(&st->claim_seq, 1, H_MO_RELAXED) + 1;
    (void)queue_push_with_seq(st, digest, key_code, seq);
    h_atomic_u32_fetch_add(&st->inflight, (uint32_t)-1, H_MO_RELEASE);
    return 0;
}

int hunmin_suggestion_ingest_flush(hunmin_suggestion_ingest_state *st,
                                   uint64_t now_wall_ms) {
    return suggestion_ingest_tx_flush(st, now_wall_ms);
}

uint64_t hunmin_suggestion_ingest_dropped_keys(
    const hunmin_suggestion_ingest_state *st) {
    if (!st) return 0;
    return h_atomic_u64_load((h_atomic_u64 *)&st->key_dropped, H_MO_ACQUIRE);
}

int hunmin_suggestion_ingest_configure(
    hunmin_suggestion_ingest_state *st,
    const hunmin_suggestion_personal_config *cfg) {
    if (!st || !cfg) return -1;
    suggestion_state_config sc;
    sc.automatic_rollback = cfg->automatic_rollback;
    sc.min_selected_rounds = cfg->min_selected_rounds;
    sc.precision_limit_permille = cfg->precision_limit_permille;
    sc.undo_limit = cfg->undo_limit;
    if (suggestion_state_validate_config(&sc) != 0) return -1;
    st->cfg = sc;
    if (st->state) suggestion_state_configure(st->state, &st->cfg);
    return 0;
}

int hunmin_suggestion_ingest_get_config(
    const hunmin_suggestion_ingest_state *st,
    hunmin_suggestion_personal_config *out) {
    if (!st || !out) return -1;
    out->automatic_rollback = st->cfg.automatic_rollback;
    out->min_selected_rounds = st->cfg.min_selected_rounds;
    out->precision_limit_permille = st->cfg.precision_limit_permille;
    out->undo_limit = st->cfg.undo_limit;
    return 0;
}

int hunmin_suggestion_ingest_rollback(hunmin_suggestion_ingest_state *st,
                                      uint64_t now_wall_ms) {
    if (!st) return -1;
    if (st->newer) return 2;
    if (!st->model_set) return -1;
    if (!st->loaded || !st->state) {
        int lr = hunmin_suggestion_ingest_load(st, now_wall_ms);
        if (lr == 2) return 2;
        if (lr < 0 || !st->loaded || !st->state) return -1;
    }
    if (st->dirty) {
        /* Manual rollback requires the previous snapshot; discard uncommitted
         * dirty state first so the restore does not mix vintages. */
        requeue_dirty_keys(st);
        st->dirty = 0;
    }
    int rc = suggestion_state_manual_rollback(st->state, now_wall_ms);
    if (rc != 0) return -1;
    st->loaded = 1;
    st->ndirty_keys = 0;
    st->model_ready = 1;
    st->dirty_base_version = suggestion_state_state_version(st->state);
    if (publish_view_and_maps(st, 0, 1) != 0) return -1;
    return 0;
}


int suggestion_ingest_test_key_present(hunmin_suggestion_ingest_state *st,
                                       const char *layout, uint8_t token,
                                       int onscreen_surface) {
    if (!st || !layout) return 0;
    if (onscreen_surface) return 0; /* deferred identity until #463/#464 */
    uint8_t digest[8];
    if (!layout_cache_lookup(st, layout, digest)) return 0;
    uint16_t code = (uint16_t)(token & 0x7fu);
    provider_view *v = hub_acquire_view(st->hub);
    if (!v) return 0;
    int found = 0;
    for (uint32_t i = 0; i < v->nkeys; i++) {
        if (v->keys[i].code == code &&
            memcmp(v->keys[i].layout, digest, 8) == 0) {
            found = 1;
            break;
        }
    }
    view_unref(v);
    return found;
}
