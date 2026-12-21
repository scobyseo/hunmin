/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion.c - the shared C writer: session lifecycle, key/ring orchestration,
 * write/settle/select and ingest enumeration (design §3-§4).
 */
#include "suggestion.h"

#include "suggestion_atomic.h"
#include "suggestion_crypto.h"
#include "suggestion_nf.h"
#include "../session/hunmin_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct pending_suggestion {
    uint64_t seq;
    uint64_t suggestion_us;
    int selected;
    uint64_t sd;
} pending_suggestion;

typedef struct suggestion_rwlock {
    h_atomic32 writer;
    h_atomic32 readers;
} suggestion_rwlock;

static void rw_init(suggestion_rwlock *l) {
    h_atomic32_init(&l->writer, 0);
    h_atomic32_init(&l->readers, 0);
}
/* Store-load rwlock: both sides use seq_cst operations so a concurrent
 * reader and writer cannot both miss each other's store (Dekker hazard). */
static void rw_read_lock(suggestion_rwlock *l) {
    for (;;) {
        while (h_atomic32_load(&l->writer, H_MO_SEQ_CST) != 0) h_cpu_relax();
        h_atomic32_fetch_add(&l->readers, 1, H_MO_SEQ_CST);
        if (h_atomic32_load(&l->writer, H_MO_SEQ_CST) == 0) return;
        h_atomic32_fetch_add(&l->readers, -1, H_MO_SEQ_CST);
        h_cpu_relax();
    }
}
static void rw_read_unlock(suggestion_rwlock *l) {
    h_atomic32_fetch_add(&l->readers, -1, H_MO_SEQ_CST);
}
static void rw_write_lock(suggestion_rwlock *l) {
    int32_t exp = 0;
    while (!h_atomic32_cas(&l->writer, &exp, 1, H_MO_SEQ_CST)) {
        exp = 0;
        h_cpu_relax();
    }
    while (h_atomic32_load(&l->readers, H_MO_SEQ_CST) != 0) h_cpu_relax();
}
static void rw_write_unlock(suggestion_rwlock *l) {
    h_atomic32_store(&l->writer, 0, H_MO_SEQ_CST);
}

struct hunmin_suggestion_session {
    char dir[2048];
    int has_dir;
    int enabled;
    int secure;
    int newer_schema;
    uint8_t key[32];
    int key_valid;
    h_atomic64 key_generation;
    suggestion_rwlock key_lock;
    hunmin_suggestion_key_source key_source;
    uint8_t key_id[8];
    char key_id_hex[17];
    uint32_t skipped_locked;
    int lock_timeout_ms;
    pending_suggestion pend[8];
    int npend;
    uint64_t pend_sid;
    uint64_t epoch;
};

static void key_source_install(hunmin_suggestion_session *s);
static void session_clear_key_locked(hunmin_suggestion_session *s);
static int session_install_key_locked(hunmin_suggestion_session *s,
                                      const uint8_t key[32]);
static int session_key_load_existing_locked(hunmin_suggestion_session *s,
                                            const char *dir);

static int source_acquire(void *user, hunmin_suggestion_key_lease *out) {
    hunmin_suggestion_session *s = (hunmin_suggestion_session *)user;
    if (!s || !out) return -1;
    rw_read_lock(&s->key_lock);
    if (!s->key_valid) {
        rw_read_unlock(&s->key_lock);
        return -1;
    }
    out->key = s->key;
    out->generation =
        (uint64_t)h_atomic64_load(&s->key_generation, H_MO_ACQUIRE);
    return 0;
}
static void source_release(void *user,
                           const hunmin_suggestion_key_lease *lease) {
    hunmin_suggestion_session *s = (hunmin_suggestion_session *)user;
    (void)lease;
    if (s) rw_read_unlock(&s->key_lock);
}

static void key_source_install(hunmin_suggestion_session *s) {
    s->key_source.user = s;
    s->key_source.acquire = source_acquire;
    s->key_source.release = source_release;
}

static void bump_generation(hunmin_suggestion_session *s) {
    uint64_t g = (uint64_t)h_atomic64_fetch_add(&s->key_generation, 1,
                                                H_MO_ACQ_REL) + 1;
    if (g == 0) {
        h_atomic64_store(&s->key_generation, 1, H_MO_RELEASE);
    }
}

static int session_install_key_locked(hunmin_suggestion_session *s,
                                      const uint8_t key[32]) {
    int changed = 0;
    rw_write_lock(&s->key_lock);
    if (!s->key_valid || memcmp(s->key, key, 32) != 0) {
        memcpy(s->key, key, 32);
        s->key_valid = 1;
        bump_generation(s);
        changed = 1;
    }
    suggestion_key_id(s->key, s->key_id);
    suggestion_hex_lower(s->key_id, 8, s->key_id_hex);
    rw_write_unlock(&s->key_lock);
    return changed;
}

static void session_clear_key_locked(hunmin_suggestion_session *s) {
    rw_write_lock(&s->key_lock);
    suggestion_secure_zero(s->key, sizeof s->key);
    s->key_valid = 0;
    memset(s->key_id, 0, sizeof s->key_id);
    memset(s->key_id_hex, 0, sizeof s->key_id_hex);
    bump_generation(s);
    rw_write_unlock(&s->key_lock);
}

static int session_key_load_existing_locked(hunmin_suggestion_session *s,
                                            const char *dir) {
    if (!s || !dir) return -1;
    uint8_t k[32];
    if (suggestion_key_load(dir, k) == 0) {
        session_install_key_locked(s, k);
        suggestion_secure_zero(k, sizeof k);
        return 1;
    }
    suggestion_secure_zero(k, sizeof k);
    char path[2048];
    int n = snprintf(path, sizeof path, "%s/%s", dir,
                     HUNMIN_SUGGESTION_KEY_FILE);
    if (n <= 0 || (size_t)n >= sizeof path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0; /* absent key file */
    fclose(f);
    return -1; /* present but invalid */
}

static int copy_field(char *dst, size_t cap, const char *src) {
    if (!src) { dst[0] = '\0'; return 0; }
    int n = snprintf(dst, cap, "%s", src);
    return (n >= 0 && (size_t)n < cap) ? 0 : -1;
}

hunmin_suggestion_session *hunmin_suggestion_session_new(const char *private_dir,
                                               int enabled) {
    hunmin_suggestion_session *s = (hunmin_suggestion_session *)calloc(1, sizeof *s);
    if (!s) return NULL;
    if (private_dir && *private_dir) {
        if (copy_field(s->dir, sizeof s->dir, private_dir) == 0)
            s->has_dir = 1;
    }
    s->enabled = enabled ? 1 : 0;
    s->lock_timeout_ms = 200;
    s->epoch = 1;
    rw_init(&s->key_lock);
    h_atomic64_init(&s->key_generation, 1);
    key_source_install(s);
    return s;
}

void hunmin_suggestion_session_free(hunmin_suggestion_session *s) {
    if (!s) return;
    /* Session end/unload settles pending suggestions in the ring before freeing. */
    hunmin_suggestion_session_end(s, NULL);
    suggestion_secure_zero(s, sizeof *s);
    free(s);
}

/* set_enabled wrapper is defined after the timestamped implementation. */

int hunmin_suggestion_session_enabled(const hunmin_suggestion_session *s) {
    return s ? s->enabled : 0;
}

uint32_t hunmin_suggestion_session_skipped_locked(const hunmin_suggestion_session *s) {
    return s ? s->skipped_locked : 0;
}

void hunmin_suggestion_session_set_secure(hunmin_suggestion_session *s, int secure) {
    if (s) s->secure = secure ? 1 : 0;
}

int hunmin_suggestion_session_is_secure(const hunmin_suggestion_session *s) {
    return s ? s->secure : 0;
}

static int resolve_dir(hunmin_suggestion_session *s, char *out, size_t cap) {
    if (!s) return -1;
    if (!s->has_dir) {
        if (hunmin_suggestion_default_dir(s->dir, sizeof s->dir) != 0) return -1;
        s->has_dir = 1;
    }
    if (copy_field(out, cap, s->dir) != 0) return -1;
    return 0;
}

static int join_path(char *out, size_t cap, const char *dir, const char *name) {
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static void remove_suggestion_file(const char *dir, const char *name) {
    char p[2048];
    if (join_path(p, sizeof p, dir, name) == 0) remove(p);
}

static void discard_stale_files(const char *dir) {
    remove_suggestion_file(dir, HUNMIN_SUGGESTION_RING_FILE);
    remove_suggestion_file(dir, HUNMIN_SUGGESTION_STATE_A);
    remove_suggestion_file(dir, HUNMIN_SUGGESTION_STATE_B);
}

static int session_key_locked(hunmin_suggestion_session *s, const char *dir) {
    uint8_t k[32];
    int existed = suggestion_key_load(dir, k) == 0;
    if (!existed) {
        int created = 0;
        if (suggestion_key_ensure(dir, k, &created) != 0) {
            suggestion_secure_zero(k, sizeof k);
            session_clear_key_locked(s);
            return -1;
        }
        if (created) discard_stale_files(dir);
    }
    session_install_key_locked(s, k);
    suggestion_secure_zero(k, sizeof k);
    return 0;
}

static int open_ring_epoch(hunmin_suggestion_session *s, const char *dir,
                           suggestion_ring_file *rf, suggestion_ring_header *h,
                           int *primary_pos, int *recovered) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (suggestion_ring_file_open(dir, 1, rf) != 0) return -1;
        int rc = suggestion_ring_load(rf, s->key_id, h, primary_pos, recovered);
        if (rc == 0) return 0;
        if (rc == 1) {
            suggestion_ring_file_close(rf);
            s->newer_schema = 1;
            return 1;
        }
        if (rc == 2) {
            /* key_id mismatch: stale epoch, discard ring/state and start fresh */
            suggestion_ring_file_close(rf);
            discard_stale_files(dir);
            continue;
        }
        if (rc == -3) {
            /* Legacy schema-1 ring: drop/replace it under the lock, keep the
             * schema-1 state snapshots untouched, and count the one-time loss. */
            suggestion_ring_file_close(rf);
            remove_suggestion_file(dir, HUNMIN_SUGGESTION_RING_FILE);
            if (suggestion_ring_file_open(dir, 1, rf) != 0) return -1;
            memset(h, 0, sizeof *h);
            suggestion_ring_header_init(h, s->key_id);
            h->generation = 1;
            h->dropped_old_schema = 1;
            if (suggestion_ring_write_header(rf, h, 0, 1) != 0) {
                suggestion_ring_file_close(rf);
                return -1;
            }
            if (primary_pos) *primary_pos = 0;
            if (recovered) *recovered = 0;
            return 0;
        }
        suggestion_ring_file_close(rf);
        return -1;
    }
    return -1;
}

static void forget_pending(hunmin_suggestion_session *s, uint64_t seq) {
    for (int i = 0; i < s->npend; i++) {
        if (s->pend[i].seq == seq) {
            for (int j = i + 1; j < s->npend; j++)
                s->pend[j - 1] = s->pend[j];
            s->npend--;
            return;
        }
    }
}

/* Single NF application point inside record building (§467.1): callers pass
 * raw UTF-8; the raw hash primitives never normalize. */
static int hash_word_nf(const uint8_t key[32], int prefix_domain,
                        const char *word, char out[33]) {
    size_t n = strlen(word) + 1;
    char *nf = malloc(n);
    if (!nf) return -1;
    if (suggestion_nf(word, nf, n) < 0) { free(nf); return -1; }
    if (prefix_domain) suggestion_hash_prefix(key, nf, out);
    else suggestion_hash_word(key, nf, out);
    free(nf);
    return 0;
}

static char *nf_dup(const char *s) {
    size_t n = strlen(s) + 1;
    char *nf = malloc(n);
    if (!nf) return NULL;
    if (suggestion_nf(s, nf, n) < 0) { free(nf); return NULL; }
    return nf;
}

int hunmin_suggestion_make_record(const uint8_t key[32],
                             const hunmin_suggestion_input *in,
                             hunmin_suggestion_record *out) {
    if (!key || !in || !out) return -1;
    memset(out, 0, sizeof *out);
    const uint64_t all_bits = (1ull << HUNMIN_SUGGESTION_FIELD_COUNT) - 1ull;
    const uint64_t required = all_bits & ~(SUGGESTION_BIT(SD) | SUGGESTION_BIT(LLAY) |
                                           SUGGESTION_BIT(KH) | SUGGESTION_BIT(PH) |
                                           SUGGESTION_BIT(FH));
    out->present = required;
    out->v = 1;
    snprintf(out->crc, sizeof out->crc, "00000000");
    suggestion_key_id_hex(key, out->ki);
    out->seq = in->seq;
    if (copy_field(out->s, sizeof out->s, in->s) != 0) return -1;
    out->wt = in->wt;
    out->t = in->t;
    out->dt = in->has_dt ? in->dt : 0;
    if (in->has_sd) {
        out->sd = in->sd;
        out->has_sd = 1;
        out->present |= SUGGESTION_BIT(SD);
    }
    out->lat = in->lat;
    if (copy_field(out->mv, sizeof out->mv, in->mv) != 0) return -1;
    if (copy_field(out->sf, sizeof out->sf, in->sf) != 0) return -1;
    if (copy_field(out->fe, sizeof out->fe, in->fe) != 0) return -1;
    if (copy_field(out->lay, sizeof out->lay, in->lay) != 0) return -1;
    if (in->llay) {
        if (copy_field(out->llay, sizeof out->llay, in->llay) != 0) return -1;
        out->has_llay = 1;
        out->present |= SUGGESTION_BIT(LLAY);
    }
    if (copy_field(out->mode, sizeof out->mode, in->mode) != 0) return -1;
    if (copy_field(out->ok, sizeof out->ok, in->ok) != 0) return -1;
    if (copy_field(out->cause, sizeof out->cause, in->cause) != 0) return -1;
    if (copy_field(out->eu, sizeof out->eu, in->eu) != 0) return -1;
    out->ei = in->ei;
    if (copy_field(out->ep, sizeof out->ep, in->ep) != 0) return -1;
    out->ew = in->ew;
    out->ed = in->ed;
    out->gm = in->gm;
    out->fm = in->fm;
    out->fq = in->fq;
    out->mr = in->mr;
    out->cx = in->cx;
    out->ec = in->ec;
    out->kf = in->kf;
    out->kr = in->kr;
    if (in->fm & 0x0030u) {
        const char *layout = in->key_layout ? in->key_layout : in->lay;
        suggestion_hash_key(key, layout, in->key_code, out->kh);
        out->has_kh = 1;
        out->present |= SUGGESTION_BIT(KH);
    }
    out->sc = in->sc;
    out->rk = in->rk;
    out->on = in->on;
    out->sid = in->sid;
    out->shown = in->shown;
    if (!in->suggested_word || !in->typed_word) return -1;
    if (hash_word_nf(key, 0, in->suggested_word, out->sh) != 0) return -1;
    if (hash_word_nf(key, 1, in->typed_word, out->th) != 0) return -1;
    if (in->prev_word) {
        if (hash_word_nf(key, 0, in->prev_word, out->ph) != 0) return -1;
        out->has_ph = 1;
        out->present |= SUGGESTION_BIT(PH);
    }
    if (in->final_word) {
        if (hash_word_nf(key, 0, in->final_word, out->fh) != 0) return -1;
        out->has_fh = 1;
        out->present |= SUGGESTION_BIT(FH);
    }
    const char *oc = in->oc;
    if (!oc || !*oc) oc = in->shown ? "pending" : "not-shown";
    if (copy_field(out->oc, sizeof out->oc, oc) != 0) return -1;
    if (suggestion_validate_record(out) != 0) return -1;
    return 0;
}

static int settle_pending_at(hunmin_suggestion_session *s, int selected_outcome,
                             const char *final_word_utf8, int classify_unselected,
                             uint64_t event_us);

static int write_internal(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                          uint64_t suggestion_us, uint64_t wall_ms,
                          int legacy_fields, uint64_t *out_seq,
                          hunmin_suggestion_write_result *result) {
    hunmin_suggestion_write_result z = {-1, 0, s ? s->epoch : 0};
    if (result) *result = z;
    if (out_seq) *out_seq = 0;
    if (!s || !in) return -1;
    if (!s->enabled || s->secure || s->newer_schema) {
        if (result) { result->rc = 0; result->seq = 0; result->epoch = s->epoch; }
        return 0;
    }
    if (s->npend > 0 && s->pend_sid != in->sid) {
        /* Implicit new-round boundary (§467.2): selected-uncommitted is
         * unknown (sd preserved), never kept; unselected is unknown too. */
        int brc = settle_pending_at(s, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, NULL, 0,
                                    suggestion_us);
        if (brc < 0) {
            if (result) { result->rc = brc; result->epoch = s->epoch; }
            return brc;
        }
    }
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) {
        if (result) { result->rc = -1; result->epoch = s->epoch; }
        return -1;
    }
    if (suggestion_private_dir_ensure(dir) != 0) {
        if (result) { result->rc = -1; result->epoch = s->epoch; }
        return -1;
    }
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        if (result) { result->rc = -2; result->epoch = s->epoch; }
        return -2;
    }
    int rc = 0;
    int key_locked = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (session_key_locked(s, dir) != 0) { rc = -1; goto done; }
    rw_read_lock(&s->key_lock);
    key_locked = 1;
    if (!s->key_valid) { rc = -1; goto done; }
    const uint8_t *session_key = s->key;
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = open_ring_epoch(s, dir, &rf, &h, &primary_pos, &recovered);
    if (rc != 0) goto done;
    hunmin_suggestion_input local = *in;
    char started_buf[21];
    if (!local.s || !*local.s) {
        snprintf(started_buf, sizeof started_buf, "%s",
                 hunmin_session_started(NULL));
        local.s = started_buf;
    }
    if (!local.oc || !*local.oc)
        local.oc = local.shown ? "pending" : "not-shown";
    if (strcmp(local.oc, "pending") != 0 &&
        strcmp(local.oc, "not-shown") != 0) {
        rc = -1;
        goto done;
    }
    local.seq = h.write_seq + 1;
    local.has_sd = 0;
    local.final_word = NULL;
    local.has_dt = 1;
    if (legacy_fields) {
        local.t = in->t;
        local.wt = in->wt;
    } else {
        local.t = suggestion_us / 1000ull;
        local.wt = wall_ms;
    }
    if (strcmp(local.oc, "pending") == 0)
        local.dt = UINT64_MAX;
    else
        local.dt = 0;
    hunmin_suggestion_record rec;
    if (hunmin_suggestion_make_record(session_key, &local, &rec) != 0) {
        rc = -1;
        goto done;
    }
    uint64_t seq = 0;
    uint64_t wall_now = legacy_fields ? local.wt : wall_ms;
    rc = suggestion_ring_append(&rf, session_key, s->key_id, &h, &primary_pos,
                           &rec, wall_now, &seq);
    if (rc != 0) goto done;
    if (out_seq) *out_seq = seq;
    if (result) { result->rc = 0; result->seq = seq; result->epoch = s->epoch; }
    if (strcmp(local.oc, "pending") == 0) {
        if (s->npend == 0 || s->pend_sid != local.sid) {
            s->npend = 0;
            s->pend_sid = local.sid;
        }
        if (s->npend < 8) {
            s->pend[s->npend].seq = seq;
            s->pend[s->npend].suggestion_us = suggestion_us;
            s->pend[s->npend].selected = 0;
            s->pend[s->npend].sd = 0;
            s->npend++;
        }
    }
done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    if (result && rc != 0) {
        result->rc = rc;
        result->seq = 0;
        result->epoch = s->epoch;
    }
    return rc;
}

int hunmin_suggestion_write_at(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                          uint64_t suggestion_us, uint64_t wall_ms,
                          hunmin_suggestion_write_result *out) {
    return write_internal(s, in, suggestion_us, wall_ms, 0, NULL, out);
}

int hunmin_suggestion_write(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                       uint64_t *out_seq) {
    if (out_seq) *out_seq = 0;
    if (!s || !in) return -1;
    /* Legacy wrapper: keeps in->t/in->wt and records suggestion_us = t*1000. */
    hunmin_suggestion_write_result r;
    int rc = write_internal(s, in, in->t * 1000ull, in->wt, 1,
                            out_seq, &r);
    return rc;
}

int hunmin_suggestion_select_at(hunmin_suggestion_session *s, uint64_t seq,
                           uint64_t sd_ms, uint64_t event_us) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = 0;
    int key_locked = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (session_key_load_existing_locked(s, dir) != 1) { rc = 1; goto done; }
    rw_read_lock(&s->key_lock);
    key_locked = 1;
    if (!s->key_valid) { rc = 1; goto done; }
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) { rc = 1; goto done; }
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = suggestion_ring_load(&rf, s->key_id, &h, &primary_pos, &recovered);
    if (rc != 0) goto done;
    /* Determine the selected record's suggestion_us (in-memory, else stored t). */
    uint64_t suggestion_us = 0;
    int have_suggestion = 0;
    for (int i = 0; i < s->npend; i++) {
        if (s->pend[i].seq == seq) {
            suggestion_us = s->pend[i].suggestion_us;
            have_suggestion = 1;
        }
    }
    if (!have_suggestion) {
        int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        hunmin_suggestion_record rec;
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull,
                                    slot, sizeof slot) == 0 &&
            suggestion_ring_slot_decode(slot, index, s->key_id, &rec) == 1)
            suggestion_us = rec.t * 1000ull;
    }
    uint64_t effective_sd = sd_ms;
    if (sd_ms == UINT64_MAX)
        effective_sd = event_us >= suggestion_us ? (event_us - suggestion_us) / 1000ull : 0;
    int stale = 0;
    rc = suggestion_ring_select(&rf, s->key_id, &h, seq, effective_sd, &stale);
    if (rc == 0) {
        uint64_t others[8], dts[8];
        int no = 0;
        for (int i = 0; i < s->npend; i++) {
            if (s->pend[i].seq == seq) {
                s->pend[i].selected = 1;
                s->pend[i].sd = effective_sd;
            } else if (no < 8) {
                others[no] = s->pend[i].seq;
                dts[no] = event_us >= s->pend[i].suggestion_us
                              ? (event_us - s->pend[i].suggestion_us) / 1000ull : 0;
                no++;
            }
        }
        /* Design §1.2: every other shown member becomes not-chosen at
         * selection (dt = event->selection). */
        for (int i = 0; i < no; i++) {
            int st2 = 0;
            if (suggestion_ring_settle(&rf, s->key_id, others[i], &h,
                                  HUNMIN_SUGGESTION_OUTCOME_NOT_CHOSEN, dts[i],
                                  UINT64_MAX, NULL, s->key, &st2) == 0)
                forget_pending(s, others[i]);
        }
    }
done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_select(hunmin_suggestion_session *s, uint64_t seq, uint64_t sd_ms) {
    return hunmin_suggestion_select_at(s, seq, sd_ms, hunmin_session_now_us(NULL));
}

int hunmin_suggestion_settle(hunmin_suggestion_session *s, uint64_t seq, int outcome,
                        uint64_t dt_ms, uint64_t sd_ms,
                        const char *final_word_utf8) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = 0;
    int key_locked = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (session_key_load_existing_locked(s, dir) != 1) { rc = 1; goto done; }
    rw_read_lock(&s->key_lock);
    key_locked = 1;
    if (!s->key_valid) { rc = 1; goto done; }
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) { rc = 1; goto done; }
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = suggestion_ring_load(&rf, s->key_id, &h, &primary_pos, &recovered);
    if (rc != 0) goto done;
    int stale = 0;
    rc = suggestion_ring_settle(&rf, s->key_id, seq, &h, outcome, dt_ms, sd_ms,
                           final_word_utf8, s->key, &stale);
    if (rc == 0) forget_pending(s, seq);
done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

static int settle_pending_at(hunmin_suggestion_session *s, int selected_outcome,
                             const char *final_word_utf8, int classify_unselected,
                             uint64_t event_us) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    if (s->npend == 0) return 0;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = 0;
    int key_locked = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (session_key_load_existing_locked(s, dir) != 1) { rc = 1; goto done; }
    rw_read_lock(&s->key_lock);
    key_locked = 1;
    if (!s->key_valid) { rc = 1; goto done; }
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) { rc = 1; goto done; }
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = suggestion_ring_load(&rf, s->key_id, &h, &primary_pos, &recovered);
    if (rc != 0) goto done;
    char *nf = NULL;
    if (classify_unselected && final_word_utf8) {
        nf = nf_dup(final_word_utf8);
        if (!nf) { rc = -1; goto done; }
    }
    int count = s->npend;
    uint64_t seqs[8], suggestions[8], sds[8];
    int selected[8];
    for (int i = 0; i < count && i < 8; i++) {
        seqs[i] = s->pend[i].seq;
        suggestions[i] = s->pend[i].suggestion_us;
        sds[i] = s->pend[i].sd;
        selected[i] = s->pend[i].selected;
    }
    for (int i = 0; i < count && i < 8; i++) {
        uint64_t dt = event_us >= suggestions[i] ? (event_us - suggestions[i]) / 1000ull : 0;
        int outcome;
        uint64_t sd = UINT64_MAX;
        const char *fw = NULL;
        if (selected[i]) {
            outcome = selected_outcome;
            sd = sds[i];
        } else if (classify_unselected && final_word_utf8 && nf) {
            char fh_prefix[33];
            suggestion_hash_prefix(s->key, nf, fh_prefix);
            int index = (int)((seqs[i] - 1) % SUGGESTION_RING_SLOTS);
            uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
            hunmin_suggestion_record rec;
            int same = 0;
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull,
                                        slot, sizeof slot) == 0 &&
                suggestion_ring_slot_decode(slot, index, s->key_id, &rec) == 1 &&
                strcmp(rec.th, fh_prefix) == 0)
                same = 1;
            outcome = same ? HUNMIN_SUGGESTION_OUTCOME_DISMISSED
                           : HUNMIN_SUGGESTION_OUTCOME_RETYPED;
            fw = same ? NULL : final_word_utf8;
        } else {
            outcome = HUNMIN_SUGGESTION_OUTCOME_UNKNOWN;
        }
        int st = 0;
        int rc2 = suggestion_ring_settle(&rf, s->key_id, seqs[i], &h, outcome, dt,
                                    sd, fw, s->key, &st);
        if (rc2 == 0 || rc2 == 1) forget_pending(s, seqs[i]);
        if (rc2 < 0) rc = rc2;
    }
    free(nf);
done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_session_round_boundary_at(hunmin_suggestion_session *s,
                                           const char *final_word_utf8,
                                           uint64_t event_us) {
    return settle_pending_at(s, HUNMIN_SUGGESTION_OUTCOME_KEPT, final_word_utf8, 1,
                             event_us);
}

int hunmin_suggestion_session_round_boundary(hunmin_suggestion_session *s,
                                        const char *final_word_utf8) {
    return hunmin_suggestion_session_round_boundary_at(s, final_word_utf8,
                                                  hunmin_session_now_us(NULL));
}

int hunmin_suggestion_session_end_at(hunmin_suggestion_session *s,
                                const hunmin_suggestion_engine_sink *sink,
                                uint64_t event_us) {
    if (!s) return -1;
    int rc = 0;
    if (s->enabled && !s->newer_schema) {
        int was_secure = s->secure;
        s->secure = 0; /* pending suggestions still belong to the non-secure field */
        int sr = settle_pending_at(s, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, NULL, 0,
                                   event_us);
        if (sr < 0) rc = sr;
        if (sink && sink->ingest_round) {
            int ir = hunmin_suggestion_ingest(s, sink);
            if (rc == 0 && ir < 0) rc = ir;
        }
        s->secure = was_secure;
    }
    return rc;
}

int hunmin_suggestion_session_end(hunmin_suggestion_session *s,
                             const hunmin_suggestion_engine_sink *sink) {
    return hunmin_suggestion_session_end_at(s, sink, hunmin_session_now_us(NULL));
}

static int safe_u32_add(uint32_t a, uint32_t b, uint32_t *out) {
    uint64_t v = (uint64_t)a + b;
    *out = v > UINT32_MAX ? UINT32_MAX : (uint32_t)v;
    return 0;
}

static void zero_slot(suggestion_ring_file *rf, uint64_t seq) {
    int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
    uint8_t zero[SUGGESTION_RING_SLOT_BYTES];
    memset(zero, 0, sizeof zero);
    suggestion_ring_file_write_at(rf, 256ull + (uint64_t)index * 1024ull, zero,
                             sizeof zero);
}

typedef struct ingest_zero_list {
    uint64_t *seqs;
    int n;
    int cap;
} ingest_zero_list;

static void zero_list_push(ingest_zero_list *zl, uint64_t seq) {
    if (zl->n == zl->cap) {
        int nc = zl->cap ? zl->cap * 2 : 2048;
        uint64_t *p = (uint64_t *)realloc(zl->seqs, (size_t)nc * sizeof *p);
        if (!p) return;
        zl->seqs = p;
        zl->cap = nc;
    }
    if (zl->seqs) zl->seqs[zl->n++] = seq;
}

static int ingest_begin_once(const hunmin_suggestion_engine_sink *sink,
                             int *begun) {
    if (*begun) return 0;
    if (!sink->begin_ingest) {
        *begun = 1;
        return 0;
    }
    int rc = sink->begin_ingest(sink->user);
    if (rc == 0) *begun = 1;
    return rc;
}

int hunmin_suggestion_ingest(hunmin_suggestion_session *s,
                        const hunmin_suggestion_engine_sink *sink) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    if (!sink || !sink->ingest_round) return 0;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    /* Ingest never creates key/ring/state when they do not exist. */
    char keypath[2048];
    int kn = snprintf(keypath, sizeof keypath, "%s/%s", dir,
                      HUNMIN_SUGGESTION_KEY_FILE);
    if (kn <= 0 || (size_t)kn >= sizeof keypath) return 0;
    FILE *kf = fopen(keypath, "rb");
    if (!kf) return 0;
    fclose(kf);
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = 0;
    int accepted = 0;
    int begun = 0;
    int disable_newer = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    ingest_zero_list zero = {NULL, 0, 0};
    if (session_key_load_existing_locked(s, dir) != 1) {
        rc = 0;
        goto done;
    }
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) {
        rc = 0; /* nothing to ingest, no file created */
        goto done;
    }
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = suggestion_ring_load(&rf, s->key_id, &h, &primary_pos, &recovered);
    if (rc == 1) { s->newer_schema = 1; goto done; }
    if (rc == -3) { rc = 0; goto done; } /* ingest-only leaves legacy ring */
    if (rc != 0) goto done;

    uint64_t now_wall = hunmin_session_wall_ms();
    uint64_t effective_now = h.last_wall_ms;
    if (now_wall > effective_now) effective_now = now_wall;
    int header_changed = 0;
    if (effective_now != h.last_wall_ms) {
        h.last_wall_ms = effective_now;
        header_changed = 1;
    }
    uint64_t cursor = h.ingest_seq + 1;
    uint64_t last_processed = h.ingest_seq;
    uint32_t add_expired = 0, add_corrupt = 0;

    while (cursor <= h.write_seq) {
        int index = (int)((cursor - 1) % SUGGESTION_RING_SLOTS);
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull,
                                         slot, sizeof slot) != 0) {
            rc = -1;
            goto done;
        }
        hunmin_suggestion_record first;
        int dec = suggestion_ring_slot_decode(slot, index, s->key_id, &first);
        if (dec != 1) {
            /* Missing/torn/wrong-key/wrong-index/unused slot at cursor. */
            add_corrupt++;
            zero_list_push(&zero, cursor);
            last_processed = cursor;
            cursor++;
            continue;
        }
        /* Standalone not-shown row (own sid, rk=0, on=1): drop without sink;
         * expired counts expired, otherwise no counter. Any other not-shown
         * row sharing a shown round is malformed. */
        if (first.oc[0] == 'n' && strcmp(first.oc, "not-shown") == 0) {
            if (first.shown == 0 && first.rk == 0 && first.on == 1) {
                uint64_t age = effective_now >= first.wt
                                   ? effective_now - first.wt : 0;
                if (age > SUGGESTION_RING_MAX_AGE_MS) add_expired++;
                zero_list_push(&zero, cursor);
                last_processed = cursor;
                cursor++;
                continue;
            }
            add_corrupt++;
            zero_list_push(&zero, cursor);
            last_processed = cursor;
            cursor++;
            continue;
        }
        if (first.rk != 0) {
            /* Remaining members of a round whose oldest member was
             * overwritten: zero contiguous same-sid members, count corrupt
             * once per remaining record. Head overflow already counted. */
            uint64_t end = cursor;
            add_corrupt++;
            zero_list_push(&zero, cursor);
            uint64_t scan = cursor + 1;
            while (scan <= h.write_seq) {
                int i2 = (int)((scan - 1) % SUGGESTION_RING_SLOTS);
                uint8_t sl2[SUGGESTION_RING_SLOT_BYTES];
                if (suggestion_ring_file_read_at(&rf,
                                                 256ull + (uint64_t)i2 * 1024ull,
                                                 sl2, sizeof sl2) != 0)
                    break;
                hunmin_suggestion_record m2;
                if (suggestion_ring_slot_decode(sl2, i2, s->key_id, &m2) != 1)
                    break;
                if (m2.sid != first.sid) break;
                add_corrupt++;
                zero_list_push(&zero, scan);
                end = scan;
                if ((int)m2.rk + 1 >= m2.on) break;
                scan++;
            }
            last_processed = end;
            cursor = end + 1;
            continue;
        }
        hunmin_suggestion_record members[8];
        uint64_t member_seqs[8];
        int count = 0;
        uint64_t round_sid = first.sid;
        int wanted_on = first.on;
        if (wanted_on < 1 || wanted_on > 8) wanted_on = 1;
        int scan = 0;
        uint64_t sc = cursor;
        while (sc <= h.write_seq && count < wanted_on) {
            int idx2 = (int)((sc - 1) % SUGGESTION_RING_SLOTS);
            uint8_t sl2[SUGGESTION_RING_SLOT_BYTES];
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)idx2 * 1024ull,
                                             sl2, sizeof sl2) != 0) {
                rc = -1;
                goto done;
            }
            hunmin_suggestion_record m;
            if (suggestion_ring_slot_decode(sl2, idx2, s->key_id, &m) != 1)
                break;
            if (m.sid != round_sid) break;
            if (count > 0 && m.rk != count) break;
            if (m.on != wanted_on) break;
            if (m.shown == 0 || strcmp(m.oc, "not-shown") == 0) break;
            members[count] = m;
            member_seqs[count] = sc;
            count++;
            sc++;
            (void)scan;
        }
        int any_expired = 0;
        for (int i = 0; i < count; i++) {
            uint64_t age = effective_now >= members[i].wt
                               ? effective_now - members[i].wt : 0;
            if (age > SUGGESTION_RING_MAX_AGE_MS) any_expired = 1;
        }
        if (count < wanted_on) {
            /* Partial round: never waits for pending. Present expired members
             * count expired, remaining present count corrupt; advance past
             * present (missing seq slots count corrupt when reached). */
            for (int i = 0; i < count; i++) {
                uint64_t age = effective_now >= members[i].wt
                                   ? effective_now - members[i].wt : 0;
                if (age > SUGGESTION_RING_MAX_AGE_MS) add_expired++;
                else add_corrupt++;
                zero_list_push(&zero, member_seqs[i]);
            }
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        if (any_expired) {
            /* Expiry is checked before pending: drop the entire round. */
            for (int i = 0; i < count; i++) zero_list_push(&zero, member_seqs[i]);
            add_expired += (uint32_t)wanted_on;
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        int any_pending = 0;
        for (int i = 0; i < count; i++)
            if (strcmp(members[i].oc, "pending") == 0) any_pending = 1;
        if (any_pending) {
            /* Fresh pending stops the walk before the round's first seq. */
            break;
        }
        int brc = ingest_begin_once(sink, &begun);
        if (brc == 2) { disable_newer = 1; rc = 2; goto done; }
        if (brc != 0) { rc = brc < 0 ? brc : -1; goto done; }
        int sr = sink->ingest_round(sink->user, members, count);
        if (sr == 0) {
            accepted++;
            for (int i = 0; i < count; i++)
                zero_list_push(&zero, member_seqs[i]);
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        if (sr == 1) {
            /* Permanent invalid round: drop it, zero all members, continue. */
            add_corrupt += (uint32_t)wanted_on;
            for (int i = 0; i < count; i++)
                zero_list_push(&zero, member_seqs[i]);
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        if (sr == 2) { disable_newer = 1; rc = 2; goto done; }
        rc = sr;
        goto done;
    }

    if (accepted > 0 && sink->finish_ingest) {
        int fr = sink->finish_ingest(sink->user);
        if (fr == 2) { disable_newer = 1; rc = 2; goto done; }
        if (fr != 0) { rc = fr < 0 ? fr : -1; goto done; }
    }
    if (accepted == 0 && sink->flush_state) {
        int fr = sink->flush_state(sink->user);
        if (fr == 2) { disable_newer = 1; rc = 2; goto done; }
        if (fr != 0) { rc = fr < 0 ? fr : -1; goto done; }
    }

    if (last_processed > h.ingest_seq) {
        h.ingest_seq = last_processed;
        header_changed = 1;
    }
    if (add_expired) {
        safe_u32_add(h.dropped_expired, add_expired, &h.dropped_expired);
        header_changed = 1;
    }
    if (add_corrupt) {
        safe_u32_add(h.dropped_corrupt, add_corrupt, &h.dropped_corrupt);
        header_changed = 1;
    }
    if (header_changed) {
        /* Header advance is the ring commit point; zero processed slots after
         * the durable header write (best effort). */
        int new_pos = (primary_pos < 0) ? 0 : (primary_pos == 0 ? 1 : 0);
        h.generation++;
        if (h.generation == 0) h.generation = 1;
        if (suggestion_ring_write_header(&rf, &h, new_pos, 1) != 0) {
            rc = -1;
            goto done;
        }
        for (int i = 0; i < zero.n; i++) zero_slot(&rf, zero.seqs[i]);
        if (zero.n > 0) suggestion_ring_file_flush(&rf);
    }
    rc = 0;
    if (disable_newer) {
        s->newer_schema = 1;
        rc = 2;
    }
done:
    if (disable_newer) s->newer_schema = 1;
    free(zero.seqs);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_session_key_load_existing(hunmin_suggestion_session *s) {
    if (!s) return -1;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    char path[2048];
    int n = snprintf(path, sizeof path, "%s/%s", dir,
                     HUNMIN_SUGGESTION_KEY_FILE);
    if (n <= 0 || (size_t)n >= sizeof path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0)
        return -1;
    int rc = session_key_load_existing_locked(s, dir);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_session_key_source(hunmin_suggestion_session *s,
                                         hunmin_suggestion_key_source *out) {
    if (!s || !out) return -1;
    *out = s->key_source;
    return 0;
}

int hunmin_suggestion_session_key_retire(hunmin_suggestion_session *s) {
    if (!s) return -1;
    session_clear_key_locked(s);
    return 0;
}

int hunmin_suggestion_flush_state(hunmin_suggestion_session *s,
                                  const hunmin_suggestion_engine_sink *sink) {
    if (!s || !sink || !sink->flush_state) return 0;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    char path[2048];
    int n = snprintf(path, sizeof path, "%s/%s", dir,
                     HUNMIN_SUGGESTION_KEY_FILE);
    if (n <= 0 || (size_t)n >= sizeof path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0; /* no key: no-op, never creates files */
    fclose(f);
    /* A ring is not required: live-key flush_state must also run when only
     * the key exists (FE25-INGEST-SINK / FE25-INGEST-KEY-LIFECYCLE). */
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0)
        return -1;
    int rc = 0;
    if (session_key_load_existing_locked(s, dir) != 1) {
        rc = 0;
    } else {
        rc = sink->flush_state(sink->user);
    }
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_session_enter_secure_at(hunmin_suggestion_session *s,
                                         const hunmin_suggestion_engine_sink *sink,
                                         uint64_t event_us) {
    if (!s) return -1;
    if (!s->enabled) {
        s->secure = 1;
        return 0;
    }
    int was_secure = s->secure;
    s->secure = 0;
    int sr = settle_pending_at(s, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, NULL, 0,
                               event_us);
    /* Trigger (6): secure-field entry settles pending, then ingests/flushes
     * earlier settled rounds and live keys once whenever a consumer is
     * supplied, then suppresses. */
    if (sink && sink->ingest_round) {
        hunmin_suggestion_ingest(s, sink);
        hunmin_suggestion_flush_state(s, sink);
    }
    s->secure = 1;
    (void)was_secure;
    return sr < 0 ? sr : 0;
}

int hunmin_suggestion_session_enter_secure(hunmin_suggestion_session *s,
                                      const hunmin_suggestion_engine_sink *sink) {
    return hunmin_suggestion_session_enter_secure_at(s, sink,
                                                hunmin_session_now_us(NULL));
}

void hunmin_suggestion_session_leave_secure(hunmin_suggestion_session *s) {
    if (s) s->secure = 0;
}

int hunmin_suggestion_session_set_enabled_at(hunmin_suggestion_session *s, int enabled,
                                        uint64_t event_us) {
    if (!s) return -1;
    if (enabled) {
        s->enabled = 1;
        return 0;
    }
    if (!s->enabled) return 0; /* duplicate disable does not advance epoch */
    int was_secure = s->secure;
    s->secure = 0;
    int rc = 0;
    if (!s->newer_schema) {
        int sr = settle_pending_at(s, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, NULL, 0,
                                   event_us);
        if (sr < 0) rc = sr;
    }
    s->npend = 0;
    s->pend_sid = 0;
    session_clear_key_locked(s);
    s->enabled = 0;
    s->secure = was_secure;
    s->epoch++;
    if (s->epoch == 0) s->epoch = 1;
    return rc;
}

void hunmin_suggestion_session_set_enabled(hunmin_suggestion_session *s, int enabled) {
    if (!s) return;
    (void)hunmin_suggestion_session_set_enabled_at(s, enabled,
                                              hunmin_session_now_us(NULL));
}

int hunmin_suggestion_session_reset_at(hunmin_suggestion_session *s, uint64_t event_us) {
    (void)event_us;
    if (!s) return -1;
    char dir[2048];
    if (!s->has_dir) {
        if (hunmin_suggestion_default_dir(dir, sizeof dir) != 0) return -1;
    } else if (copy_field(dir, sizeof dir, s->dir) != 0) {
        return -1;
    }
    /* Retire the in-memory key first (exclusive guard, generation++, zeroize),
     * then delete key file first followed by ring/snapshots under the lock. */
    session_clear_key_locked(s);
    int rc = suggestion_reset_directory(dir);
    s->npend = 0;
    s->pend_sid = 0;
    s->newer_schema = 0;
    /* Every reset request advances the epoch even if files were missing or
     * disabled, so stale handles can never alias a later epoch. */
    s->epoch++;
    if (s->epoch == 0) s->epoch = 1;
    return rc;
}

int hunmin_suggestion_session_reset(hunmin_suggestion_session *s) {
    return hunmin_suggestion_session_reset_at(s, hunmin_session_now_us(NULL));
}

uint64_t hunmin_suggestion_session_epoch(const hunmin_suggestion_session *s) {
    return s ? s->epoch : 0;
}

int hunmin_suggestion_hash(const uint8_t key[32], const char *domain,
                      const char *utf8, uint8_t out[16]) {
    if (!key || !domain || !out) return -1;
    suggestion_hmac16(key, domain, utf8 ? utf8 : "",
                 utf8 ? strlen(utf8) : 0, out);
    return 0;
}
