/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_ingest.c - opt-in FE25 ingest handle wrapping the engine-owned state
 * and the read-only candidate-model provider bridge (§467.3). No raw text is
 * retained: only keyed 16-byte word hashes and an in-memory reverse map from
 * those hashes back to lexicon word ids.
 */
#include "hunmin_suggestion_ingest.h"

#include "hunmin_internal.h"
#include "suggestion_crypto.h"
#include "suggestion_state.h"

#include <stdlib.h>
#include <string.h>

typedef struct provider_rev {
    uint8_t hash[16];
    uint32_t wid;
    int valid;
} provider_rev;

typedef struct provider_map {
    uint32_t nwords;
    uint32_t nvalid;
    uint8_t *fwd;
    provider_rev *rev;
} provider_map;

typedef struct provider_ctx {
    struct hunmin_suggestion_ingest_state *st;
    provider_map map;
    int view_valid;
    uint32_t nrecent;
    uint32_t recent_ids[SUGGESTION_STATE_MRU];
} provider_ctx;

typedef struct attach_entry {
    hunmin_buffered_preedit *layer;
    provider_ctx *pctx;
} attach_entry;

struct hunmin_suggestion_ingest_state {
    const uint8_t *key; /* borrowed from the platform writer */
    suggestion_state *state;
    attach_entry *att;
    int natt, capatt;
};

static void provider_map_free(provider_map *m) {
    free(m->fwd);
    free(m->rev);
    memset(m, 0, sizeof *m);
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

static int provider_map_build(provider_map *m, hunmin_buffered_preedit *l,
                              const uint8_t key[32]) {
    provider_map_free(m);
    uint32_t n = hm_cand_lexicon_count(l);
    if (n == 0) return 0;
    m->fwd = (uint8_t *)calloc((size_t)n, 16);
    m->rev = (provider_rev *)calloc((size_t)n, sizeof *m->rev);
    if (!m->fwd || !m->rev) {
        provider_map_free(m);
        return -1;
    }
    m->nwords = n;
    for (uint32_t wid = 0; wid < n; wid++) {
        const char *w = hm_cand_lexicon_word(l, wid);
        if (!w) continue;
        size_t cap = strlen(w) + 1;
        char *nf = (char *)malloc(cap);
        if (!nf) {
            provider_map_free(m);
            return -1;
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
    return 0;
}

static void provider_refresh_view(provider_ctx *p) {
    if (!p) return;
    p->nrecent = 0;
    p->view_valid = 1;
    if (!p->st || !p->st->state) return;
    suggestion_state_mru_entry entries[SUGGESTION_STATE_MRU];
    uint32_t n = suggestion_state_mru_snapshot(p->st->state, entries,
                                          SUGGESTION_STATE_MRU);
    uint64_t wordseq = suggestion_state_word_event_seq(p->st->state);
    for (uint32_t i = 0; i < n && p->nrecent < SUGGESTION_STATE_MRU; i++) {
        if (wordseq < entries[i].last_seq ||
            wordseq - entries[i].last_seq >= 500)
            continue;
        uint32_t wid = 0;
        if (rev_lookup(&p->map, entries[i].hash, &wid))
            p->recent_ids[p->nrecent++] = wid;
    }
}

static int cb_word_metrics(void *user, uint32_t word_id, double *recent,
                           double *personal_count) {
    provider_ctx *p = (provider_ctx *)user;
    if (!p || !recent || !personal_count) return -1;
    *recent = 0.0;
    *personal_count = 0.0;
    if (!p->st || !p->st->state) return 0;
    if (word_id >= p->map.nwords || !p->map.fwd) return 0;
    const uint8_t *hash = p->map.fwd + (size_t)word_id * 16;
    int present = 0;
    uint32_t age = UINT32_MAX;
    uint64_t now = suggestion_state_updated_wall_ms(p->st->state);
    int32_t w = suggestion_state_word_weight(p->st->state, hash, now, &present,
                                        &age);
    if (present && age < 500) *recent = 1.0;
    if (w > 0) *personal_count = (double)w / 65536.0;
    return 0;
}

static int cb_recent_ids(void *user,
                         void (*emit)(void *ctx, uint32_t word_id), void *ctx) {
    provider_ctx *p = (provider_ctx *)user;
    if (!p || !emit) return -1;
    if (!p->view_valid) provider_refresh_view(p);
    for (uint32_t i = 0; i < p->nrecent; i++) emit(ctx, p->recent_ids[i]);
    return 0;
}

static void detach_index(hunmin_suggestion_ingest_state *st, int idx) {
    if (!st || idx < 0 || idx >= st->natt) return;
    attach_entry e = st->att[idx];
    if (e.layer) {
        hm_cand_set_provider_detach(e.layer, NULL, NULL);
        hunmin_buffered_preedit_candidate_set_personal_state(e.layer, NULL);
    }
    if (e.pctx) {
        provider_map_free(&e.pctx->map);
        memset(e.pctx, 0, sizeof *e.pctx);
        free(e.pctx);
    }
    for (int j = idx + 1; j < st->natt; j++) st->att[j - 1] = st->att[j];
    st->natt--;
}

static void on_layer_detach(void *user, hunmin_buffered_preedit *l) {
    hunmin_suggestion_ingest_state *st = (hunmin_suggestion_ingest_state *)user;
    if (!st || !l) return;
    for (int i = 0; i < st->natt; i++) {
        if (st->att[i].layer == l) {
            detach_index(st, i);
            return;
        }
    }
}

hunmin_suggestion_ingest_state *hunmin_suggestion_ingest_new(const char *private_dir,
                                             const char *model_version,
                                             const uint8_t key[32]) {
    if (!model_version) model_version = "";
    if (!key) return NULL;
    hunmin_suggestion_ingest_state *st = (hunmin_suggestion_ingest_state *)calloc(1, sizeof *st);
    if (!st) return NULL;
    st->key = key;
    st->state = suggestion_state_new(private_dir, key, model_version);
    if (!st->state) {
        free(st);
        return NULL;
    }
    return st;
}

int hunmin_suggestion_ingest_load(hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms) {
    if (!st || !st->state) return -1;
    int r = suggestion_state_load(st->state, now_wall_ms);
    for (int i = 0; i < st->natt; i++) {
        provider_ctx *p = st->att[i].pctx;
        if (!p) continue;
        if (provider_map_build(&p->map, st->att[i].layer, st->key) != 0)
            provider_map_free(&p->map);
        provider_refresh_view(p);
    }
    if (r == HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA) return 1;
    if (r < 0) return -1;
    return 0;
}

static int known_ingest_oc(const char *oc) {
    static const char *const oc_words[] = {
        "pending", "kept", "dismissed", "retyped", "backspace-undone",
        "not-chosen", "mode-switched", "unknown", "not-shown", NULL
    };
    if (!oc || !*oc) return 0;
    for (int i = 0; oc_words[i]; i++)
        if (strcmp(oc, oc_words[i]) == 0) return 1;
    return 0;
}

int hunmin_suggestion_ingest_round(hunmin_suggestion_ingest_state *st,
                              const hunmin_suggestion_record *records, int count) {
    if (!st || !st->state || !records || count < 0) return -1;
    for (int i = 0; i < count; i++) {
        if (records[i].seq < 1) return -1;
        if (!known_ingest_oc(records[i].oc)) return -1;
        if (records[i].shown > 1) return -1;
        if (strcmp(records[i].oc, "not-shown") == 0) {
            if (records[i].shown != 0) return -1;
        } else if (records[i].shown == 0) {
            return -1;
        }
        if (!records[i].mv[0]) return -1;
    }
    if (count == 0) return 0;
    int rc = suggestion_state_ingest_round(st->state, records, count);
    if (rc == 0) {
        for (int i = 0; i < st->natt; i++)
            if (st->att[i].pctx)
                provider_refresh_view(st->att[i].pctx);
    }
    return rc;
}

int hunmin_suggestion_ingest_commit(hunmin_suggestion_ingest_state *st, uint64_t now_wall_ms) {
    if (!st || !st->state) return -1;
    int rc = suggestion_state_commit(st->state, now_wall_ms);
    if (rc == 0) {
        for (int i = 0; i < st->natt; i++)
            if (st->att[i].pctx)
                provider_refresh_view(st->att[i].pctx);
    }
    return rc;
}

uint64_t hunmin_suggestion_ingest_consumed_seq(const hunmin_suggestion_ingest_state *st) {
    return st && st->state ? suggestion_state_consumed_seq(st->state) : 0;
}

void hunmin_suggestion_ingest_free(hunmin_suggestion_ingest_state *st) {
    if (!st) return;
    while (st->natt > 0) detach_index(st, 0);
    free(st->att);
    if (st->state) suggestion_state_free(st->state);
    memset(st, 0, sizeof *st);
    free(st);
}

int hunmin_suggestion_ingest_attach_layer(hunmin_suggestion_ingest_state *st,
                                     hunmin_buffered_preedit *l) {
    if (!st || !l || !st->key) return -1;
    for (int i = 0; i < st->natt; i++)
        if (st->att[i].layer == l) detach_index(st, i--);
    if (st->natt == st->capatt) {
        int nc = st->capatt ? st->capatt * 2 : 2;
        attach_entry *p = (attach_entry *)realloc(st->att,
                                                  (size_t)nc * sizeof *p);
        if (!p) return -1;
        st->att = p;
        st->capatt = nc;
    }
    provider_ctx *pctx = (provider_ctx *)calloc(1, sizeof *pctx);
    if (!pctx) return -1;
    pctx->st = st;
    if (provider_map_build(&pctx->map, l, st->key) != 0) {
        free(pctx);
        return -1;
    }
    pctx->st = st;
    provider_refresh_view(pctx);
    hunmin_candidate_personal_state prov;
    memset(&prov, 0, sizeof prov);
    prov.user = pctx;
    prov.schema_version = HUNMIN_CANDIDATE_PERSONAL_SCHEMA;
    prov.word_metrics = cb_word_metrics;
    prov.recent_word_ids = cb_recent_ids;
    /* key_recency and calibration explicitly deferred (#464/#308): NULL keeps
     * the engine defaults (multiplier 1.0, score scale 1.0, margin offset 0). */
    prov.key_recency = NULL;
    prov.calibration = NULL;
    st->att[st->natt].layer = l;
    st->att[st->natt].pctx = pctx;
    st->natt++;
    hunmin_buffered_preedit_candidate_set_personal_state(l, &prov);
    hm_cand_set_provider_detach(l, on_layer_detach, st);
    return 0;
}

void hunmin_suggestion_ingest_detach_layer(hunmin_suggestion_ingest_state *st,
                                      hunmin_buffered_preedit *l) {
    if (!st || !l) return;
    for (int i = 0; i < st->natt; i++) {
        if (st->att[i].layer == l) {
            detach_index(st, i);
            return;
        }
    }
}
