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

/* One owner's open round (FE25 2027-01-01 amendment): bounded concurrent
 * owner-scoped pending rounds; a global queue with one owner would still be
 * single-owner, but concurrent frontend editors hold distinct owners. */
#define PENDING_ROUNDS_MAX 8
#define PENDING_SEQS_MAX 8
typedef struct pending_round {
    uint64_t owner;
    uint64_t sid;
    int n;
    pending_suggestion entries[PENDING_SEQS_MAX];
} pending_round;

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
    pending_round pend[PENDING_ROUNDS_MAX];
    int npend; /* count of owner-scoped pending rounds */
    char record_s[21];
    uint64_t session_start_wall_ms;
    int startup_reconciled;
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
    s->session_start_wall_ms = hunmin_session_wall_ms();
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
    remove_suggestion_file(dir, HUNMIN_SUGGESTION_RING_FILE ".tmp");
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

static pending_round *pending_find_owner(hunmin_suggestion_session *s,
                                        uint64_t owner) {
    for (int i = 0; i < s->npend; i++)
        if (s->pend[i].owner == owner) return &s->pend[i];
    return NULL;
}

static void pending_remove_round(hunmin_suggestion_session *s, int idx) {
    if (idx < 0 || idx >= s->npend) return;
    for (int j = idx + 1; j < s->npend; j++)
        s->pend[j - 1] = s->pend[j];
    s->npend--;
    if (s->npend >= 0 && s->npend < PENDING_ROUNDS_MAX)
        memset(&s->pend[s->npend], 0, sizeof s->pend[s->npend]);
}

static void pending_clear_all(hunmin_suggestion_session *s) {
    s->npend = 0;
    memset(s->pend, 0, sizeof s->pend);
}

static void forget_pending(hunmin_suggestion_session *s, uint64_t seq) {
    for (int i = 0; i < s->npend; i++) {
        pending_round *r = &s->pend[i];
        for (int j = 0; j < r->n; j++) {
            if (r->entries[j].seq == seq) {
                for (int k = j + 1; k < r->n; k++)
                    r->entries[k - 1] = r->entries[k];
                r->n--;
                if (r->n == 0) pending_remove_round(s, i);
                return;
            }
        }
    }
}

/* A pending row is owned by this process only while its seq is in the
 * in-memory pending set. Rows from another session id (or a same-second
 * restart of this process before this session was created) are stale records
 * of a dead/previous session (FE27 E9). Expired rows stay for the ingest
 * expiry walk so dropped_expired keeps its documented basis. */
static int pending_seq_owned(const hunmin_suggestion_session *s, uint64_t seq) {
    for (int i = 0; i < s->npend; i++)
        for (int j = 0; j < s->pend[i].n; j++)
            if (s->pend[i].entries[j].seq == seq) return 1;
    return 0;
}

static int pending_row_stale(const hunmin_suggestion_session *s,
                             const hunmin_suggestion_record *rec,
                             const char *current_s, uint64_t effective_now) {
    if (!rec || strcmp(rec->oc, "pending") != 0) return 0;
    if (pending_seq_owned(s, rec->seq)) return 0;
    if (effective_now >= rec->wt &&
        effective_now - rec->wt > SUGGESTION_RING_MAX_AGE_MS)
        return 0;
    if (current_s && *current_s && strcmp(rec->s, current_s) != 0) return 1;
    const char *proc = hunmin_session_started(NULL);
    if (proc && *proc && current_s && *current_s &&
        strcmp(rec->s, proc) == 0 && strcmp(current_s, proc) == 0 &&
        s->session_start_wall_ms > 0 &&
        rec->wt < s->session_start_wall_ms)
        return 1;
    return 0;
}

static const char *session_record_id(const hunmin_suggestion_session *s) {
    if (s->record_s[0]) return s->record_s;
    return hunmin_session_started(NULL);
}

/* Settle stale pending rows of dead/previous sessions as unknown (preserving
 * sd for a selected-uncommitted member, and settling unselected siblings of a
 * selected carrier as not-chosen so a recovered round stays ingest-valid).
 * Owned pending rows and expired rows are left untouched. Caller holds the
 * installation lock, the key lock and a valid ring header. */
static int reconcile_stale_pending_locked(hunmin_suggestion_session *s,
                                          suggestion_ring_file *rf,
                                          suggestion_ring_header *h,
                                          const uint8_t key[32],
                                          const char *current_s,
                                          uint64_t effective_now) {
    if (!current_s || !*current_s) return 0;
    if (h->write_seq < 1 || h->ingest_seq >= h->write_seq) return 0;
    uint64_t cursor = h->ingest_seq + 1;
    while (cursor <= h->write_seq) {
        int index = (int)((cursor - 1) % SUGGESTION_RING_SLOTS);
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_ring_file_read_at(rf, 256ull + (uint64_t)index * 1024ull,
                                         slot, sizeof slot) != 0)
            return -1;
        hunmin_suggestion_record_v2 first;
        int dec = suggestion_ring_slot_decode_any(slot, index, s->key_id, &first);
        if (dec != 1 || first.v1.seq != cursor ||
            strcmp(first.v1.oc, "pending") != 0) {
            if (cursor == UINT64_MAX) break;
            cursor++;
            continue;
        }
        if (first.v1.rk == 0 && first.v1.on >= 1 && first.v1.on <= 8) {
            hunmin_suggestion_record_v2 members[8];
            uint64_t member_seqs[8];
            int count = 0;
            int wanted = first.v1.on;
            uint64_t scan = cursor;
            while (scan <= h->write_seq && count < wanted) {
                int idx2 = (int)((scan - 1) % SUGGESTION_RING_SLOTS);
                uint8_t sl2[SUGGESTION_RING_SLOT_BYTES];
                if (suggestion_ring_file_read_at(
                        rf, 256ull + (uint64_t)idx2 * 1024ull, sl2,
                        sizeof sl2) != 0)
                    return -1;
                hunmin_suggestion_record_v2 m;
                if (suggestion_ring_slot_decode_any(sl2, idx2, s->key_id, &m) != 1)
                    break;
                if (m.v1.sid != first.v1.sid || m.v1.on != wanted ||
                    m.v1.rk != (uint8_t)count || m.v1.v != first.v1.v)
                    break;
                if (m.v1.shown == 0 || strcmp(m.v1.oc, "not-shown") == 0) break;
                members[count] = m;
                member_seqs[count] = scan;
                count++;
                scan++;
            }
            int has_pending = 0, all_stale = 1;
            const hunmin_suggestion_record_v2 *carrier = NULL;
            for (int i = 0; i < count; i++) {
                if (members[i].v1.has_sd) carrier = &members[i];
                if (strcmp(members[i].v1.oc, "pending") == 0) {
                    has_pending = 1;
                    if (!pending_row_stale(s, &members[i].v1, current_s,
                                           effective_now))
                        all_stale = 0;
                }
            }
            if (has_pending && all_stale) {
                for (int i = 0; i < count; i++) {
                    if (strcmp(members[i].v1.oc, "pending") != 0) continue;
                    int outcome = HUNMIN_SUGGESTION_OUTCOME_UNKNOWN;
                    uint64_t dt = UINT64_MAX;
                    if (carrier && !members[i].v1.has_sd) {
                        outcome = HUNMIN_SUGGESTION_OUTCOME_NOT_CHOSEN;
                        dt = carrier->v1.has_sd ? carrier->v1.sd : 0;
                    }
                    int st = 0;
                    int src = suggestion_ring_settle_any(
                        rf, s->key_id, member_seqs[i], h, outcome, dt,
                        UINT64_MAX, NULL, key, NULL, &st);
                    if (src != 0 && src != 1) return src < 0 ? src : -1;
                }
            }
            if (count > 0) {
                uint64_t last = member_seqs[count - 1];
                if (last == UINT64_MAX) break;
                cursor = last + 1;
                continue;
            }
        } else if (pending_row_stale(s, &first.v1, current_s, effective_now)) {
            int st = 0;
            int src = suggestion_ring_settle_any(
                rf, s->key_id, cursor, h, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN,
                UINT64_MAX, UINT64_MAX, NULL, key, NULL, &st);
            if (src != 0 && src != 1) return src < 0 ? src : -1;
        }
        if (cursor == UINT64_MAX) break;
        cursor++;
    }
    return 0;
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

static int make_record_base(const uint8_t key[32],
                            const hunmin_suggestion_input *in,
                            int version, hunmin_suggestion_record *out) {
    if (!key || !in || !out) return -1;
    memset(out, 0, sizeof *out);
    int field_count = version == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2
                          ? HUNMIN_SUGGESTION_FIELD_COUNT_V2
                          : HUNMIN_SUGGESTION_FIELD_COUNT;
    const uint64_t all_bits = (1ull << field_count) - 1ull;
    const uint64_t required = all_bits & ~(SUGGESTION_BIT(SD) | SUGGESTION_BIT(LLAY) |
                                           SUGGESTION_BIT(KH) | SUGGESTION_BIT(PH) |
                                           SUGGESTION_BIT(FH));
    out->present = required;
    out->v = (uint16_t)version;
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
    if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION &&
        suggestion_validate_record(out) != 0)
        return -1;
    return 0;
}

int hunmin_suggestion_make_record(const uint8_t key[32],
                             const hunmin_suggestion_input *in,
                             hunmin_suggestion_record *out) {
    return make_record_base(key, in, HUNMIN_SUGGESTION_SCHEMA_VERSION, out);
}

int hunmin_suggestion_make_record_v2(const uint8_t key[32],
                                     const hunmin_suggestion_input_v2 *in,
                                     hunmin_suggestion_record_v2 *out) {
    if (!key || !in || !out) return -1;
    memset(out, 0, sizeof *out);
    if (make_record_base(key, &in->v1, HUNMIN_SUGGESTION_SCHEMA_VERSION_V2,
                         &out->v1) != 0)
        return -1;
    if (!in->cl || !in->ck || !in->cv || !in->mc) return -1;
    if (copy_field(out->cl, sizeof out->cl, in->cl) != 0) return -1;
    out->co = in->co;
    if (copy_field(out->ck, sizeof out->ck, in->ck) != 0) return -1;
    out->cf = in->cf;
    if (copy_field(out->cv, sizeof out->cv, in->cv) != 0) return -1;
    if (copy_field(out->mc, sizeof out->mc, in->mc) != 0) return -1;
    if (suggestion_validate_record_v2(out) != 0) return -1;
    return 0;
}

static int settle_pending_filtered(hunmin_suggestion_session *s, int all,
                                   uint64_t owner, uint64_t sid,
                                   int selected_outcome,
                                   const char *final_word_utf8,
                                   int classify_unselected, uint64_t event_us);
static int settle_pending_at(hunmin_suggestion_session *s, int selected_outcome,
                             const char *final_word_utf8, int classify_unselected,
                             uint64_t event_us) {
    return settle_pending_filtered(s, 1, 0, 0, selected_outcome,
                                   final_word_utf8, classify_unselected, event_us);
}
static int settle_owner_round_at(hunmin_suggestion_session *s, uint64_t owner,
                                 uint64_t sid, int selected_outcome,
                                 const char *final_word_utf8,
                                 int classify_unselected, uint64_t event_us) {
    return settle_pending_filtered(s, 0, owner, sid, selected_outcome,
                                   final_word_utf8, classify_unselected, event_us);
}
/* Keep the in-memory owner table bounded: when a new owner needs a slot and
 * the table is full, settle the oldest owner's round unknown (eviction). */
static int pending_ensure_slot(hunmin_suggestion_session *s, uint64_t owner,
                               uint64_t event_us) {
    if (pending_find_owner(s, owner)) return 0;
    while (s->npend >= PENDING_ROUNDS_MAX) {
        uint64_t eo = s->pend[0].owner;
        uint64_t es = s->pend[0].sid;
        int rc = settle_owner_round_at(s, eo, es, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN,
                                       NULL, 0, event_us);
        if (rc < 0) return rc;
        if (s->npend > 0 && s->pend[0].owner == eo && s->pend[0].sid == es)
            pending_remove_round(s, 0);
    }
    return 0;
}

static int write_internal(hunmin_suggestion_session *s, uint64_t owner,
                          const hunmin_suggestion_input *in1,
                          const hunmin_suggestion_input_v2 *in2,
                          uint64_t suggestion_us, uint64_t wall_ms,
                          int legacy_fields, uint64_t *out_seq,
                          hunmin_suggestion_write_result *result) {
    const hunmin_suggestion_input *in = in2 ? &in2->v1 : in1;
    int version = in2 ? HUNMIN_SUGGESTION_SCHEMA_VERSION_V2
                      : HUNMIN_SUGGESTION_SCHEMA_VERSION;
    hunmin_suggestion_write_result z = {-1, 0, s ? s->epoch : 0};
    if (result) *result = z;
    if (out_seq) *out_seq = 0;
    if (!s || !in) return -1;
    if (!s->enabled || s->secure || s->newer_schema) {
        if (result) { result->rc = 0; result->seq = 0; result->epoch = s->epoch; }
        return 0;
    }
    pending_round *own = pending_find_owner(s, owner);
    if (own && own->sid != in->sid) {
        /* Implicit new-round boundary (§467.2) for THIS owner only:
         * selected-uncommitted is unknown (sd preserved), never kept;
         * unselected is unknown too. Another owner's pending round is never
         * settled here (FE25 2027-01-01 amendment). */
        int brc = settle_owner_round_at(s, owner, own->sid,
                                        HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, NULL, 0,
                                        suggestion_us);
        if (brc < 0) {
            if (result) { result->rc = brc; result->epoch = s->epoch; }
            return brc;
        }
    }
    int erc = pending_ensure_slot(s, owner, suggestion_us);
    if (erc < 0) {
        if (result) { result->rc = erc; result->epoch = s->epoch; }
        return erc;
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
    uint64_t wall_now = legacy_fields ? local.wt : wall_ms;
    if (!s->startup_reconciled) {
        uint64_t eff_now = h.last_wall_ms;
        if (wall_now > eff_now) eff_now = wall_now;
        rc = reconcile_stale_pending_locked(s, &rf, &h, session_key, local.s,
                                            eff_now);
        if (rc != 0) goto done;
        s->startup_reconciled = 1;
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
    hunmin_suggestion_record_v2 rec2;
    uint64_t seq = 0;
    if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2) {
        hunmin_suggestion_input_v2 local2 = *in2;
        local2.v1 = local;
        if (strcmp(local.oc, "pending") == 0 ||
            strcmp(local.oc, "not-shown") == 0)
            local2.mc = "none";
        if (hunmin_suggestion_make_record_v2(session_key, &local2, &rec2) != 0) {
            rc = -1;
            goto done;
        }
        rc = suggestion_ring_append_v2(&rf, session_key, s->key_id, &h,
                                       &primary_pos, &rec2, wall_now, &seq);
    } else {
        if (hunmin_suggestion_make_record(session_key, &local, &rec) != 0) {
            rc = -1;
            goto done;
        }
        rc = suggestion_ring_append(&rf, session_key, s->key_id, &h, &primary_pos,
                                    &rec, wall_now, &seq);
    }
    if (rc != 0) goto done;
    snprintf(s->record_s, sizeof s->record_s, "%s", local.s);
    if (out_seq) *out_seq = seq;
    if (result) { result->rc = 0; result->seq = seq; result->epoch = s->epoch; }
    if (strcmp(local.oc, "pending") == 0) {
        pending_round *r = pending_find_owner(s, owner);
        if (!r && s->npend < PENDING_ROUNDS_MAX) {
            r = &s->pend[s->npend++];
            memset(r, 0, sizeof *r);
            r->owner = owner;
            r->sid = local.sid;
        }
        if (r && r->sid == local.sid && r->n < PENDING_SEQS_MAX) {
            r->entries[r->n].seq = seq;
            r->entries[r->n].suggestion_us = suggestion_us;
            r->entries[r->n].selected = 0;
            r->entries[r->n].sd = 0;
            r->n++;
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
    return write_internal(s, 0, in, NULL, suggestion_us, wall_ms, 0, NULL, out);
}

int hunmin_suggestion_write_at_v2(hunmin_suggestion_session *s,
                                  const hunmin_suggestion_input_v2 *in,
                                  uint64_t suggestion_us, uint64_t wall_ms,
                                  hunmin_suggestion_write_result *out) {
    return write_internal(s, 0, NULL, in, suggestion_us, wall_ms, 0, NULL, out);
}

int hunmin_suggestion_write_at_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner,
    const hunmin_suggestion_input_v2 *in, uint64_t suggestion_us,
    uint64_t wall_ms, hunmin_suggestion_write_result *out) {
    return write_internal(s, owner, NULL, in, suggestion_us, wall_ms, 0, NULL, out);
}

int hunmin_suggestion_write_v2(hunmin_suggestion_session *s,
                               const hunmin_suggestion_input_v2 *in,
                               uint64_t *out_seq) {
    if (out_seq) *out_seq = 0;
    if (!s || !in) return -1;
    hunmin_suggestion_write_result r;
    return write_internal(s, 0, NULL, in, in->v1.t * 1000ull, in->v1.wt, 1,
                          out_seq, &r);
}

static int write_round_owner_internal(
    hunmin_suggestion_session *s, uint64_t owner,
    const hunmin_suggestion_input_v2 *inputs, int on, uint64_t suggestion_us,
    uint64_t wall_ms, hunmin_suggestion_round_handle *handle_out,
    int refuse_if_any) {
    if (!s || !inputs || on < 1 || on > 8) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 1;
    if (refuse_if_any) {
        if (s->npend > 0) return 1; /* caller must settle the previous round first */
    } else {
        pending_round *own = pending_find_owner(s, owner);
        if (own) {
            if (own->sid == inputs[0].v1.sid) return 1;
            int brc = settle_owner_round_at(s, owner, own->sid,
                                            HUNMIN_SUGGESTION_OUTCOME_UNKNOWN,
                                            NULL, 0, suggestion_us);
            if (brc < 0) return brc;
        }
        int erc = pending_ensure_slot(s, owner, suggestion_us);
        if (erc < 0) return erc;
    }
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    if (suggestion_private_dir_ensure(dir) != 0) return -1;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = -1;
    int key_locked = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (session_key_locked(s, dir) != 0) goto done;
    rw_read_lock(&s->key_lock);
    key_locked = 1;
    if (!s->key_valid) goto done;
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = open_ring_epoch(s, dir, &rf, &h, &primary_pos, &recovered);
    if (rc != 0) goto done;
    rc = -1;
    if (h.write_seq == UINT64_MAX) goto done;
    char started_buf[21];
    snprintf(started_buf, sizeof started_buf, "%s", hunmin_session_started(NULL));
    const char *effective_s = (inputs[0].v1.s && *inputs[0].v1.s)
                                  ? inputs[0].v1.s : started_buf;
    if (!s->startup_reconciled) {
        uint64_t eff_now = h.last_wall_ms;
        if (wall_ms > eff_now) eff_now = wall_ms;
        rc = reconcile_stale_pending_locked(s, &rf, &h, s->key, effective_s,
                                            eff_now);
        if (rc != 0) goto done;
        s->startup_reconciled = 1;
    }
    rc = -1;
    suggestion_ring_header oldh = h;
    uint64_t base_seq = h.write_seq + 1;
    uint64_t sid = inputs[0].v1.sid;
    if (sid == 0) goto done;
    hunmin_suggestion_record_v2 recs[8];
    char lines[8][HUNMIN_SUGGESTION_MAX_LINE + 1];
    uint8_t oldslots[8][SUGGESTION_RING_SLOT_BYTES];
    int have_old[8];
    memset(recs, 0, sizeof recs);
    memset(have_old, 0, sizeof have_old);
    for (int i = 0; i < on; i++) {
        if (inputs[i].v1.sid != sid) goto done;
        hunmin_suggestion_input_v2 local = inputs[i];
        local.v1.s = local.v1.s && *local.v1.s ? local.v1.s : started_buf;
        local.v1.seq = base_seq + (uint64_t)i;
        local.v1.t = suggestion_us / 1000ull;
        local.v1.wt = wall_ms;
        local.v1.dt = UINT64_MAX;
        local.v1.has_dt = 1;
        local.v1.has_sd = 0;
        local.v1.sd = 0;
        local.v1.rk = (uint8_t)i;
        local.v1.on = (uint8_t)on;
        local.v1.shown = 1;
        local.v1.oc = "pending";
        local.v1.final_word = NULL;
        local.mc = "none";
        if (hunmin_suggestion_make_record_v2(s->key, &local, &recs[i]) != 0)
            goto done;
        if (suggestion_render_record_v2(&recs[i], lines[i], sizeof lines[i]) != 0)
            goto done;
        if (strlen(lines[i]) > SUGGESTION_RING_SLOT_DATA) goto done;
    }
    /* Validate/save any slots about to be overwritten (ring wrap). */
    for (int i = 0; i < on; i++) {
        uint64_t seq = base_seq + (uint64_t)i;
        int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint64_t off = 256ull + (uint64_t)index * 1024ull;
        if (suggestion_ring_file_read_at(&rf, off, oldslots[i],
                                         SUGGESTION_RING_SLOT_BYTES) == 0)
            have_old[i] = 1;
    }
    int wrote_slots = 0;
    for (int i = 0; i < on; i++) {
        uint64_t seq = base_seq + (uint64_t)i;
        int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        suggestion_ring_slot_encode(lines[i], strlen(lines[i]), slot);
        if (suggestion_ring_file_write_at(&rf, 256ull + (uint64_t)index * 1024ull,
                                          slot, sizeof slot) != 0)
            goto rollback;
        wrote_slots++;
    }
    if (suggestion_ring_file_flush(&rf) != 0) goto rollback;
    h.write_seq = base_seq + (uint64_t)on - 1;
    if (wall_ms > h.last_wall_ms) h.last_wall_ms = wall_ms;
    h.generation++;
    if (h.generation == 0) h.generation = 1;
    int new_pos = primary_pos < 0 ? 0 : 1 - primary_pos;
    if (suggestion_ring_write_header(&rf, &h, new_pos, 1) != 0) goto rollback;
    if (suggestion_ring_file_flush(&rf) != 0) goto rollback;
    /* Success: install owner-scoped pending tracking and handle result. */
    snprintf(s->record_s, sizeof s->record_s, "%s", effective_s);
    pending_round *pr = pending_find_owner(s, owner);
    if (!pr && s->npend < PENDING_ROUNDS_MAX) {
        pr = &s->pend[s->npend++];
        memset(pr, 0, sizeof *pr);
        pr->owner = owner;
    }
    if (pr) {
        pr->sid = sid;
        pr->n = 0;
        for (int i = 0; i < on && pr->n < PENDING_SEQS_MAX; i++) {
            pr->entries[pr->n].seq = base_seq + (uint64_t)i;
            pr->entries[pr->n].suggestion_us = suggestion_us;
            pr->entries[pr->n].selected = 0;
            pr->entries[pr->n].sd = 0;
            pr->n++;
        }
    }
    if (handle_out) {
        memset(handle_out, 0, sizeof *handle_out);
        handle_out->sid = sid;
        handle_out->suggestion_us = suggestion_us;
        handle_out->wall_ms = wall_ms;
        handle_out->nseq = on;
        for (int i = 0; i < on; i++)
            handle_out->seq[i] = base_seq + (uint64_t)i;
    }
    rc = 0;
    goto done;

rollback:
    for (int i = 0; i < wrote_slots; i++) {
        uint64_t seq = base_seq + (uint64_t)i;
        int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint64_t off = 256ull + (uint64_t)index * 1024ull;
        if (have_old[i]) {
            (void)suggestion_ring_file_write_at(&rf, off, oldslots[i],
                                                SUGGESTION_RING_SLOT_BYTES);
        } else {
            uint8_t zero[SUGGESTION_RING_SLOT_BYTES];
            memset(zero, 0, sizeof zero);
            (void)suggestion_ring_file_write_at(&rf, off, zero, sizeof zero);
        }
    }
    /* Restore both header copies to the exact pre-write header so a partial
     * new header can never be selected by a later loader. */
    (void)suggestion_ring_write_header(&rf, &oldh, 0, 1);
    (void)suggestion_ring_write_header(&rf, &oldh, 1, 1);
    (void)suggestion_ring_file_flush(&rf);
    rc = -1;

done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_write_round_at_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_input_v2 *inputs,
    int on, uint64_t suggestion_us, uint64_t wall_ms,
    hunmin_suggestion_round_handle *handle_out) {
    return write_round_owner_internal(s, 0, inputs, on, suggestion_us, wall_ms,
                                      handle_out, 1);
}

int hunmin_suggestion_write_round_at_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner,
    const hunmin_suggestion_input_v2 *inputs, int on,
    uint64_t suggestion_us, uint64_t wall_ms,
    hunmin_suggestion_round_handle *handle_out) {
    return write_round_owner_internal(s, owner, inputs, on, suggestion_us,
                                      wall_ms, handle_out, 0);
}

static int replace_write_v2_slot(suggestion_ring_file *f, uint64_t seq,
                                 const hunmin_suggestion_record_v2 *rec) {
    char line[HUNMIN_SUGGESTION_MAX_LINE + 1];
    if (suggestion_render_record_v2(rec, line, sizeof line) != 0) return -1;
    size_t len = strlen(line);
    if (len > SUGGESTION_RING_SLOT_DATA) return -1;
    uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
    suggestion_ring_slot_encode(line, len, slot);
    int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
    return suggestion_ring_file_write_at(
        f, 256ull + (uint64_t)index * 1024ull, slot, sizeof slot);
}

int hunmin_suggestion_replace_shown_round_at_v2(
    hunmin_suggestion_session *s, hunmin_suggestion_round_handle *handle,
    const hunmin_suggestion_input_v2 *new_inputs, int on, uint64_t event_us) {
    if (!s || !handle || !new_inputs || on < 1 || on > 8 || handle->nseq < 1 ||
        handle->nseq > 8)
        return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 1;
    uint64_t owner = 0;
    pending_round *pr0 = NULL;
    for (int ri = 0; ri < s->npend && !pr0; ri++) {
        pending_round *r = &s->pend[ri];
        for (int ei = 0; ei < r->n; ei++) {
            if (r->entries[ei].seq == handle->seq[0]) {
                pr0 = r;
                owner = r->owner;
                break;
            }
        }
    }
    if (!pr0) {
        for (int ri = 0; ri < s->npend; ri++) {
            if (s->pend[ri].sid == handle->sid) {
                pr0 = &s->pend[ri];
                owner = s->pend[ri].owner;
                break;
            }
        }
    }
    if (!pr0) {
        int erc = pending_ensure_slot(s, owner, event_us);
        if (erc < 0) return erc;
    }
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = 1;
    int key_locked = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    suggestion_ring_file tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.handle = -1;
    char tmp_path[2048];
    tmp_path[0] = 0;
    if (session_key_load_existing_locked(s, dir) != 1) goto done;
    rw_read_lock(&s->key_lock);
    key_locked = 1;
    if (!s->key_valid) goto done;
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) goto done;
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = suggestion_ring_load(&rf, s->key_id, &h, &primary_pos, &recovered);
    if (rc != 0) goto done;
    rc = 1;
    suggestion_ring_header oldh = h;
    hunmin_suggestion_record_v2 oldrec[8];
    int nold = handle->nseq;
    for (int i = 0; i < nold; i++) {
        uint64_t seq = handle->seq[i];
        if (seq == 0 || seq <= h.ingest_seq || seq > h.write_seq) goto done;
        int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        if (suggestion_ring_file_read_at(&rf,
                256ull + (uint64_t)index * 1024ull, slot, sizeof slot) != 0)
            goto done;
        if (suggestion_ring_slot_decode_any(slot, index, s->key_id,
                                            &oldrec[i]) != 1) goto done;
        if (oldrec[i].v1.seq != seq ||
            strcmp(oldrec[i].v1.oc, "pending") != 0 ||
            oldrec[i].v1.has_sd != 0 ||
            oldrec[i].v1.sid != handle->sid) goto done;
    }
    /* All old members must belong to one coherent pending round. */
    for (int i = 1; i < nold; i++) {
        if (oldrec[i].v1.sid != oldrec[0].v1.sid ||
            oldrec[i].v1.th[0] != oldrec[0].v1.th[0] ||
            strcmp(oldrec[i].v1.th, oldrec[0].v1.th) != 0 ||
            oldrec[i].v1.t != oldrec[0].v1.t ||
            oldrec[i].v1.ew != oldrec[0].v1.ew ||
            strcmp(oldrec[i].v1.mv, oldrec[0].v1.mv) != 0 ||
            strcmp(oldrec[i].v1.mode, oldrec[0].v1.mode) != 0 ||
            strcmp(oldrec[i].v1.lay, oldrec[0].v1.lay) != 0)
            goto done;
    }
    const hunmin_suggestion_record_v2 *t0 = &oldrec[0];
    hunmin_suggestion_record_v2 newrec[8];
    memset(newrec, 0, sizeof newrec);
    for (int i = 0; i < on; i++) {
        hunmin_suggestion_input_v2 local = new_inputs[i];
        local.v1.sid = handle->sid;
        local.v1.s = t0->v1.s;
        local.v1.t = t0->v1.t;
        local.v1.wt = t0->v1.wt;
        local.v1.seq = (uint64_t)(i + 1); /* valid temp; overwritten below */
        local.v1.oc = "pending";
        local.v1.dt = UINT64_MAX;
        local.v1.has_dt = 1;
        local.v1.has_sd = 0;
        local.v1.sd = 0;
        local.v1.shown = 1;
        local.v1.rk = (uint8_t)i;
        local.v1.on = (uint8_t)on;
        local.v1.lat = event_us >= handle->suggestion_us
                           ? event_us - handle->suggestion_us : 0;
        local.v1.final_word = NULL;
        local.mc = "none";
        if (hunmin_suggestion_make_record_v2(s->key, &local, &newrec[i]) != 0)
            goto done;
        /* The typed key/word log is unchanged: same typed-word hash/ew, model,
         * layout, mode and session identity as the pending round. */
        if (strcmp(newrec[i].v1.th, t0->v1.th) != 0 ||
            newrec[i].v1.ew != t0->v1.ew ||
            newrec[i].v1.sid != t0->v1.sid ||
            strcmp(newrec[i].v1.mv, t0->v1.mv) != 0 ||
            strcmp(newrec[i].v1.mode, t0->v1.mode) != 0 ||
            strcmp(newrec[i].v1.lay, t0->v1.lay) != 0)
            goto done;
    }
    /* Pending round is the tail of the committed ring sequence; shrinking
     * write_seq below an unrelated newer row would drop it. */
    uint64_t old_max_seq = 0;
    for (int i = 0; i < nold; i++)
        if (handle->seq[i] > old_max_seq) old_max_seq = handle->seq[i];
    if (old_max_seq != oldh.write_seq) goto done;
    /* Crash-safe staged replacement: apply all slot/header changes to a
     * sibling temp copy of the ring, fsync it, then atomically rename it over
     * the ring. A crash before rename leaves the old file untouched; a crash
     * after rename leaves the new file complete (old or new, never a mix). */
    if (suggestion_ring_replace_begin(dir, &rf, &tmp, tmp_path,
                                      sizeof tmp_path) != 0) {
        rc = -1;
        goto done;
    }
    int reuse = nold < on ? nold : on;
    uint64_t newseq[8];
    memset(newseq, 0, sizeof newseq);
    for (int i = 0; i < reuse; i++) {
        newseq[i] = handle->seq[i];
        newrec[i].v1.seq = newseq[i];
        snprintf(newrec[i].v1.ki, sizeof newrec[i].v1.ki, "%s",
                 t0->v1.ki);
        if (replace_write_v2_slot(&tmp, newseq[i], &newrec[i]) != 0)
            goto temp_fail;
    }
    suggestion_ring_header th = oldh;
    int tpos = primary_pos;
    for (int i = reuse; i < on; i++) {
        uint64_t seq = 0;
        if (suggestion_ring_append_v2(&tmp, s->key, s->key_id, &th,
                                      &tpos, &newrec[i], handle->wall_ms,
                                      &seq) != 0)
            goto temp_fail;
        newseq[i] = seq;
    }
    if (on < nold) {
        /* Superseded pending rows are dropped as pending (not final). Keep
         * sequence numbers contiguous before the new write_seq by shrinking
         * the committed write_seq onto the last kept row; trailing old slots
         * are zeroed and out of range. */
        for (int i = on; i < nold; i++) {
            int index = (int)((handle->seq[i] - 1) % SUGGESTION_RING_SLOTS);
            uint8_t zero[SUGGESTION_RING_SLOT_BYTES];
            memset(zero, 0, sizeof zero);
            if (suggestion_ring_file_write_at(
                    &tmp, 256ull + (uint64_t)index * 1024ull,
                    zero, sizeof zero) != 0)
                goto temp_fail;
        }
        th.write_seq = newseq[on - 1];
        th.generation++;
        if (th.generation == 0) th.generation = 1;
        int new_pos = (primary_pos < 0) ? 0 : (1 - primary_pos);
        if (suggestion_ring_write_header(&tmp, &th, new_pos, 0) != 0)
            goto temp_fail;
        tpos = new_pos;
    }
    if (suggestion_ring_file_flush(&tmp) != 0) goto temp_fail;
    suggestion_ring_file_close(&tmp);
    suggestion_ring_file_close(&rf);
    if (suggestion_ring_replace_commit(dir, tmp_path) != 0) {
        suggestion_ring_temp_remove(tmp_path);
        rc = -1;
        goto done;
    }
    tmp_path[0] = 0;
    /* Success: update session pending bookkeeping and the caller handle. */
    snprintf(s->record_s, sizeof s->record_s, "%s", t0->v1.s);
    for (int i = 0; i < nold; i++) forget_pending(s, handle->seq[i]);
    pending_round *pr = pending_find_owner(s, owner);
    if (!pr && s->npend < PENDING_ROUNDS_MAX) {
        pr = &s->pend[s->npend++];
        memset(pr, 0, sizeof *pr);
        pr->owner = owner;
    }
    if (pr) {
        pr->sid = handle->sid;
        pr->n = 0;
        for (int i = 0; i < on && pr->n < PENDING_SEQS_MAX; i++) {
            pr->entries[pr->n].seq = newseq[i];
            pr->entries[pr->n].suggestion_us = handle->suggestion_us;
            pr->entries[pr->n].selected = 0;
            pr->entries[pr->n].sd = 0;
            pr->n++;
        }
    }
    handle->nseq = on;
    for (int i = 0; i < on; i++) handle->seq[i] = newseq[i];
    rc = 0;
    goto done;

temp_fail:
    if (tmp.valid) suggestion_ring_file_close(&tmp);
    suggestion_ring_temp_remove(tmp_path);
    rc = -1;

done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    if (rf.valid) suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_write(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                       uint64_t *out_seq) {
    if (out_seq) *out_seq = 0;
    if (!s || !in) return -1;
    /* Legacy wrapper: keeps in->t/in->wt and records suggestion_us = t*1000. */
    hunmin_suggestion_write_result r;
    int rc = write_internal(s, 0, in, NULL, in->t * 1000ull, in->wt, 1,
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
    /* Never select another session's stale pending row. */
    if (!pending_seq_owned(s, seq)) {
        int check_index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint8_t check_slot[SUGGESTION_RING_SLOT_BYTES];
        hunmin_suggestion_record_v2 check_rec;
        uint64_t check_now = hunmin_session_wall_ms();
        if (suggestion_ring_file_read_at(
                &rf, 256ull + (uint64_t)check_index * 1024ull,
                check_slot, sizeof check_slot) == 0 &&
            suggestion_ring_slot_decode_any(check_slot, check_index,
                                            s->key_id, &check_rec) == 1 &&
            check_rec.v1.seq == seq &&
            strcmp(check_rec.v1.oc, "pending") == 0 &&
            pending_row_stale(s, &check_rec.v1, session_record_id(s),
                              check_now > h.last_wall_ms ? check_now
                                                         : h.last_wall_ms)) {
            rc = 1;
            goto done;
        }
    }
    /* Determine the selected record's suggestion_us (in-memory, else stored t)
     * and its owning pending round (other members settled not-chosen are only
     * this round's members). */
    uint64_t suggestion_us = 0;
    int have_suggestion = 0;
    int target_round = -1;
    for (int r = 0; r < s->npend && target_round < 0; r++) {
        for (int i = 0; i < s->pend[r].n; i++) {
            if (s->pend[r].entries[i].seq == seq) {
                suggestion_us = s->pend[r].entries[i].suggestion_us;
                have_suggestion = 1;
                target_round = r;
                break;
            }
        }
    }
    if (!have_suggestion) {
        int index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint8_t slot[SUGGESTION_RING_SLOT_BYTES];
        hunmin_suggestion_record_v2 rec;
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull,
                                    slot, sizeof slot) == 0 &&
            suggestion_ring_slot_decode_any(slot, index, s->key_id, &rec) == 1)
            suggestion_us = rec.v1.t * 1000ull;
    }
    uint64_t effective_sd = sd_ms;
    if (sd_ms == UINT64_MAX)
        effective_sd = event_us >= suggestion_us ? (event_us - suggestion_us) / 1000ull : 0;
    int stale = 0;
    rc = suggestion_ring_select_any(&rf, s->key_id, &h, seq, effective_sd, &stale);
    if (rc == 0) {
        uint64_t others[8], dts[8];
        int no = 0;
        if (target_round >= 0 && target_round < s->npend) {
            pending_round *pr = &s->pend[target_round];
            for (int i = 0; i < pr->n; i++) {
                if (pr->entries[i].seq == seq) {
                    pr->entries[i].selected = 1;
                    pr->entries[i].sd = effective_sd;
                } else if (no < 8) {
                    others[no] = pr->entries[i].seq;
                    dts[no] = event_us >= pr->entries[i].suggestion_us
                                  ? (event_us - pr->entries[i].suggestion_us) / 1000ull : 0;
                    no++;
                }
            }
        }
        /* Design §1.2: every other shown member of this owner's round becomes
         * not-chosen at selection (dt = event->selection). Another owner's
         * pending round is never touched. */
        for (int i = 0; i < no; i++) {
            int st2 = 0;
            if (suggestion_ring_settle_any(&rf, s->key_id, others[i], &h,
                                  HUNMIN_SUGGESTION_OUTCOME_NOT_CHOSEN, dts[i],
                                  UINT64_MAX, NULL, s->key, NULL, &st2) == 0)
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

int hunmin_suggestion_select_at_v2(hunmin_suggestion_session *s, uint64_t seq,
                                   uint64_t sd_ms, uint64_t event_us) {
    return hunmin_suggestion_select_at(s, seq, sd_ms, event_us);
}

int hunmin_suggestion_select_v2(hunmin_suggestion_session *s, uint64_t seq,
                                uint64_t sd_ms) {
    return hunmin_suggestion_select_at(s, seq, sd_ms, hunmin_session_now_us(NULL));
}

static int settle_one_at(hunmin_suggestion_session *s, uint64_t seq, int outcome,
                         uint64_t dt_ms, uint64_t sd_ms,
                         const char *final_word_utf8, const char *mc) {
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
    if (!pending_seq_owned(s, seq)) {
        int check_index = (int)((seq - 1) % SUGGESTION_RING_SLOTS);
        uint8_t check_slot[SUGGESTION_RING_SLOT_BYTES];
        hunmin_suggestion_record_v2 check_rec;
        uint64_t check_now = hunmin_session_wall_ms();
        if (suggestion_ring_file_read_at(
                &rf, 256ull + (uint64_t)check_index * 1024ull,
                check_slot, sizeof check_slot) == 0 &&
            suggestion_ring_slot_decode_any(check_slot, check_index,
                                            s->key_id, &check_rec) == 1 &&
            check_rec.v1.seq == seq &&
            strcmp(check_rec.v1.oc, "pending") == 0 &&
            pending_row_stale(s, &check_rec.v1, session_record_id(s),
                              check_now > h.last_wall_ms ? check_now
                                                         : h.last_wall_ms)) {
            rc = 1;
            goto done;
        }
    }
    rc = suggestion_ring_settle_any(&rf, s->key_id, seq, &h, outcome, dt_ms, sd_ms,
                                    final_word_utf8, s->key, mc, &stale);
    if (rc == 0) forget_pending(s, seq);
done:
    if (key_locked) rw_read_unlock(&s->key_lock);
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    return rc;
}

int hunmin_suggestion_settle(hunmin_suggestion_session *s, uint64_t seq, int outcome,
                        uint64_t dt_ms, uint64_t sd_ms,
                        const char *final_word_utf8) {
    return settle_one_at(s, seq, outcome, dt_ms, sd_ms, final_word_utf8, NULL);
}

int hunmin_suggestion_settle_v2(hunmin_suggestion_session *s, uint64_t seq,
                                int outcome, uint64_t dt_ms, uint64_t sd_ms,
                                const char *final_word_utf8, const char *mc) {
    return settle_one_at(s, seq, outcome, dt_ms, sd_ms, final_word_utf8, mc);
}

static int settle_pending_filtered(hunmin_suggestion_session *s, int all,
                                   uint64_t owner, uint64_t sid,
                                   int selected_outcome,
                                   const char *final_word_utf8,
                                   int classify_unselected, uint64_t event_us) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    enum {
        PENDING_FLAT_MAX = PENDING_ROUNDS_MAX * PENDING_SEQS_MAX
    };
    uint64_t seqs[PENDING_FLAT_MAX], suggestions[PENDING_FLAT_MAX],
        sds[PENDING_FLAT_MAX];
    int selected[PENDING_FLAT_MAX];
    int count = 0;
    for (int r = 0; r < s->npend; r++) {
        pending_round *pr = &s->pend[r];
        if (!all && (pr->owner != owner || pr->sid != sid)) continue;
        for (int i = 0; i < pr->n && count < PENDING_FLAT_MAX; i++) {
            seqs[count] = pr->entries[i].seq;
            suggestions[count] = pr->entries[i].suggestion_us;
            sds[count] = pr->entries[i].sd;
            selected[count] = pr->entries[i].selected;
            count++;
        }
    }
    if (count == 0) return 0;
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
    for (int i = 0; i < count; i++) {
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
            hunmin_suggestion_record_v2 rec;
            int same = 0;
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)index * 1024ull,
                                        slot, sizeof slot) == 0 &&
                suggestion_ring_slot_decode_any(slot, index, s->key_id, &rec) == 1 &&
                strcmp(rec.v1.th, fh_prefix) == 0)
                same = 1;
            outcome = same ? HUNMIN_SUGGESTION_OUTCOME_DISMISSED
                           : HUNMIN_SUGGESTION_OUTCOME_RETYPED;
            fw = same ? NULL : final_word_utf8;
        } else {
            outcome = HUNMIN_SUGGESTION_OUTCOME_UNKNOWN;
        }
        int st = 0;
        int rc2 = suggestion_ring_settle_any(&rf, s->key_id, seqs[i], &h, outcome, dt,
                                    sd, fw, s->key, NULL, &st);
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

int hunmin_suggestion_session_round_boundary_at_v2(hunmin_suggestion_session *s,
                                                  const char *final_word_utf8,
                                                  uint64_t event_us) {
    return hunmin_suggestion_session_round_boundary_at(s, final_word_utf8,
                                                     event_us);
}

int hunmin_suggestion_session_round_boundary_v2(hunmin_suggestion_session *s,
                                                const char *final_word_utf8) {
    return hunmin_suggestion_session_round_boundary_at(s, final_word_utf8,
                                                     hunmin_session_now_us(NULL));
}

int hunmin_suggestion_round_boundary_at_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner, uint64_t sid,
    const char *final_word_utf8, uint64_t event_us) {
    return settle_owner_round_at(s, owner, sid, HUNMIN_SUGGESTION_OUTCOME_KEPT,
                                 final_word_utf8, 1, event_us);
}

int hunmin_suggestion_round_boundary_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner, uint64_t sid,
    const char *final_word_utf8) {
    return hunmin_suggestion_round_boundary_at_v2_owner(
        s, owner, sid, final_word_utf8, hunmin_session_now_us(NULL));
}

static int session_end_impl(hunmin_suggestion_session *s,
                            const hunmin_suggestion_engine_sink *sink1,
                            const hunmin_suggestion_engine_sink_v2 *sink2,
                            uint64_t event_us) {
    if (!s) return -1;
    int rc = 0;
    if (s->enabled && !s->newer_schema) {
        int was_secure = s->secure;
        s->secure = 0; /* pending suggestions still belong to the non-secure field */
        int sr = settle_pending_at(s, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, NULL, 0,
                                   event_us);
        if (sr < 0) rc = sr;
        if (sink1 && sink1->ingest_round) {
            int ir = hunmin_suggestion_ingest(s, sink1);
            if (rc == 0 && ir < 0) rc = ir;
        } else if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round)) {
            int ir = hunmin_suggestion_ingest_v2(s, sink2);
            if (rc == 0 && ir < 0) rc = ir;
        }
        s->secure = was_secure;
    }
    return rc;
}

int hunmin_suggestion_session_end_at(hunmin_suggestion_session *s,
                                const hunmin_suggestion_engine_sink *sink,
                                uint64_t event_us) {
    return session_end_impl(s, sink, NULL, event_us);
}

int hunmin_suggestion_session_end(hunmin_suggestion_session *s,
                             const hunmin_suggestion_engine_sink *sink) {
    return hunmin_suggestion_session_end_at(s, sink, hunmin_session_now_us(NULL));
}

int hunmin_suggestion_session_end_at_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink,
    uint64_t event_us) {
    return session_end_impl(s, NULL, sink, event_us);
}

int hunmin_suggestion_session_end_v2(hunmin_suggestion_session *s,
                                     const hunmin_suggestion_engine_sink_v2 *sink) {
    return hunmin_suggestion_session_end_at_v2(s, sink, hunmin_session_now_us(NULL));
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

static int ingest_begin_once_any(const hunmin_suggestion_engine_sink *s1,
                                 const hunmin_suggestion_engine_sink_v2 *s2,
                                 int *begun) {
    if (*begun) return 0;
    int (*cb)(void *) = s1 ? s1->begin_ingest
                           : (s2 ? s2->begin_ingest : NULL);
    void *user = s1 ? s1->user : (s2 ? s2->user : NULL);
    if (!cb) {
        *begun = 1;
        return 0;
    }
    int rc = cb(user);
    if (rc == 0) *begun = 1;
    return rc;
}

static int ingest_impl(hunmin_suggestion_session *s,
                       const hunmin_suggestion_engine_sink *sink1,
                       const hunmin_suggestion_engine_sink_v2 *sink2) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    if (!sink1 && !sink2) return 0;
    if (sink1 && !sink1->ingest_round) return 0;
    if (sink2 && !sink2->ingest_round_v2 && !sink2->ingest_round) return 0;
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
        hunmin_suggestion_record_v2 first2;
        int dec = suggestion_ring_slot_decode_any(slot, index, s->key_id, &first2);
        int version = dec == 1 ? first2.v1.v : 0;
        /* Old v1 sink cannot represent v2 slots (fail closed as corrupt). */
        if (dec == 1 && (
                (sink1 && !sink2 && version != HUNMIN_SUGGESTION_SCHEMA_VERSION) ||
                (!sink1 && version == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2 &&
                 !sink2->ingest_round_v2) ||
                (!sink1 && version == HUNMIN_SUGGESTION_SCHEMA_VERSION &&
                 !sink2->ingest_round)))
            dec = -1;
        const hunmin_suggestion_record *first = &first2.v1;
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
        if (first->oc[0] == 'n' && strcmp(first->oc, "not-shown") == 0) {
            if (first->shown == 0 && first->rk == 0 && first->on == 1) {
                uint64_t age = effective_now >= first->wt
                                   ? effective_now - first->wt : 0;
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
        if (first->rk != 0) {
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
                hunmin_suggestion_record_v2 m2;
                if (suggestion_ring_slot_decode_any(sl2, i2, s->key_id, &m2) != 1)
                    break;
                if (m2.v1.sid != first->sid || m2.v1.v != version) break;
                add_corrupt++;
                zero_list_push(&zero, scan);
                end = scan;
                if ((int)m2.v1.rk + 1 >= m2.v1.on) break;
                scan++;
            }
            last_processed = end;
            cursor = end + 1;
            continue;
        }
        hunmin_suggestion_record_v2 members[8];
        uint64_t member_seqs[8];
        int count = 0;
        uint64_t round_sid = first->sid;
        int wanted_on = first->on;
        if (wanted_on < 1 || wanted_on > 8) wanted_on = 1;
        uint64_t sc = cursor;
        while (sc <= h.write_seq && count < wanted_on) {
            int idx2 = (int)((sc - 1) % SUGGESTION_RING_SLOTS);
            uint8_t sl2[SUGGESTION_RING_SLOT_BYTES];
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)idx2 * 1024ull,
                                             sl2, sizeof sl2) != 0) {
                rc = -1;
                goto done;
            }
            hunmin_suggestion_record_v2 m;
            if (suggestion_ring_slot_decode_any(sl2, idx2, s->key_id, &m) != 1)
                break;
            if (m.v1.v != version) break;
            if (m.v1.sid != round_sid) break;
            if (count > 0 && m.v1.rk != count) break;
            if (m.v1.on != wanted_on) break;
            if (m.v1.shown == 0 || strcmp(m.v1.oc, "not-shown") == 0) break;
            members[count] = m;
            member_seqs[count] = sc;
            count++;
            sc++;
        }
        int any_expired = 0;
        for (int i = 0; i < count; i++) {
            uint64_t age = effective_now >= members[i].v1.wt
                               ? effective_now - members[i].v1.wt : 0;
            if (age > SUGGESTION_RING_MAX_AGE_MS) any_expired = 1;
        }
        if (count < wanted_on) {
            for (int i = 0; i < count; i++) {
                uint64_t age = effective_now >= members[i].v1.wt
                                   ? effective_now - members[i].v1.wt : 0;
                if (age > SUGGESTION_RING_MAX_AGE_MS) add_expired++;
                else add_corrupt++;
                zero_list_push(&zero, member_seqs[i]);
            }
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        if (any_expired) {
            for (int i = 0; i < count; i++) zero_list_push(&zero, member_seqs[i]);
            add_expired += (uint32_t)wanted_on;
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        int any_pending = 0, all_pending_stale = 1;
        const char *cur_session = session_record_id(s);
        for (int i = 0; i < count; i++)
            if (strcmp(members[i].v1.oc, "pending") == 0) {
                any_pending = 1;
                if (!pending_row_stale(s, &members[i].v1, cur_session,
                                       effective_now))
                    all_pending_stale = 0;
            }
        if (any_pending) {
            if (!all_pending_stale) break;
            const hunmin_suggestion_record_v2 *carrier = NULL;
            for (int i = 0; i < count; i++)
                if (members[i].v1.has_sd) carrier = &members[i];
            for (int i = 0; i < count; i++) {
                if (strcmp(members[i].v1.oc, "pending") != 0) continue;
                int outcome = HUNMIN_SUGGESTION_OUTCOME_UNKNOWN;
                uint64_t dt = UINT64_MAX;
                if (carrier && !members[i].v1.has_sd) {
                    outcome = HUNMIN_SUGGESTION_OUTCOME_NOT_CHOSEN;
                    dt = carrier->v1.has_sd ? carrier->v1.sd : 0;
                }
                int st = 0;
                int src = suggestion_ring_settle_any(
                    &rf, s->key_id, member_seqs[i], &h, outcome, dt,
                    UINT64_MAX, NULL, NULL, NULL, &st);
                if (src < 0) { rc = src; goto done; }
                if (src != 0) { rc = -1; goto done; }
                int idx3 = (int)((member_seqs[i] - 1) % SUGGESTION_RING_SLOTS);
                uint8_t sl3[SUGGESTION_RING_SLOT_BYTES];
                if (suggestion_ring_file_read_at(
                        &rf, 256ull + (uint64_t)idx3 * 1024ull, sl3,
                        sizeof sl3) != 0 ||
                    suggestion_ring_slot_decode_any(sl3, idx3, s->key_id,
                                                    &members[i]) != 1) {
                    rc = -1;
                    goto done;
                }
            }
            for (int i = 0; i < count; i++)
                if (strcmp(members[i].v1.oc, "pending") == 0) {
                    rc = -1;
                    goto done;
                }
        }
        int brc = ingest_begin_once_any(sink1, sink2, &begun);
        if (brc == 2) { disable_newer = 1; rc = 2; goto done; }
        if (brc != 0) { rc = brc < 0 ? brc : -1; goto done; }
        int sr = 0;
        if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2) {
            sr = sink2->ingest_round_v2(sink2->user, members, count);
        } else {
            hunmin_suggestion_record v1members[8];
            for (int i = 0; i < count; i++) v1members[i] = members[i].v1;
            if (sink1) sr = sink1->ingest_round(sink1->user, v1members, count);
            else sr = sink2->ingest_round(sink2->user, v1members, count);
        }
        if (sr == 0) {
            accepted++;
            for (int i = 0; i < count; i++)
                zero_list_push(&zero, member_seqs[i]);
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        if (sr == 1) {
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

    int (*finish_cb)(void *) = sink1 ? sink1->finish_ingest
                                     : (sink2 ? sink2->finish_ingest : NULL);
    int (*flush_cb)(void *) = sink1 ? sink1->flush_state
                                    : (sink2 ? sink2->flush_state : NULL);
    void *cb_user = sink1 ? sink1->user : (sink2 ? sink2->user : NULL);
    if (accepted > 0 && finish_cb) {
        int fr = finish_cb(cb_user);
        if (fr == 2) { disable_newer = 1; rc = 2; goto done; }
        if (fr != 0) { rc = fr < 0 ? fr : -1; goto done; }
    }
    if (accepted == 0 && flush_cb) {
        int fr = flush_cb(cb_user);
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

int hunmin_suggestion_ingest(hunmin_suggestion_session *s,
                        const hunmin_suggestion_engine_sink *sink) {
    return ingest_impl(s, sink, NULL);
}

int hunmin_suggestion_ingest_v2(hunmin_suggestion_session *s,
                                const hunmin_suggestion_engine_sink_v2 *sink) {
    return ingest_impl(s, NULL, sink);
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

int hunmin_suggestion_flush_state_v2(hunmin_suggestion_session *s,
                                     const hunmin_suggestion_engine_sink_v2 *sink) {
    if (!s || !sink || !sink->flush_state) return 0;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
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
    int rc = 0;
    if (session_key_load_existing_locked(s, dir) != 1) rc = 0;
    else rc = sink->flush_state(sink->user);
    suggestion_lock_release(&lock);
    return rc;
}

static int enter_secure_impl(hunmin_suggestion_session *s,
                             const hunmin_suggestion_engine_sink *sink1,
                             const hunmin_suggestion_engine_sink_v2 *sink2,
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
    if (sink1 && sink1->ingest_round) {
        hunmin_suggestion_ingest(s, sink1);
        hunmin_suggestion_flush_state(s, sink1);
    } else if (sink2 && (sink2->ingest_round_v2 || sink2->ingest_round)) {
        hunmin_suggestion_ingest_v2(s, sink2);
        hunmin_suggestion_flush_state_v2(s, sink2);
    }
    s->secure = 1;
    (void)was_secure;
    return sr < 0 ? sr : 0;
}

int hunmin_suggestion_session_enter_secure_at(hunmin_suggestion_session *s,
                                         const hunmin_suggestion_engine_sink *sink,
                                         uint64_t event_us) {
    return enter_secure_impl(s, sink, NULL, event_us);
}

int hunmin_suggestion_session_enter_secure(hunmin_suggestion_session *s,
                                      const hunmin_suggestion_engine_sink *sink) {
    return hunmin_suggestion_session_enter_secure_at(s, sink,
                                                hunmin_session_now_us(NULL));
}

int hunmin_suggestion_session_enter_secure_at_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink,
    uint64_t event_us) {
    return enter_secure_impl(s, NULL, sink, event_us);
}

int hunmin_suggestion_session_enter_secure_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink) {
    return hunmin_suggestion_session_enter_secure_at_v2(
        s, sink, hunmin_session_now_us(NULL));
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
    pending_clear_all(s);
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

int hunmin_suggestion_session_set_enabled_at_v2(hunmin_suggestion_session *s,
                                                int enabled, uint64_t event_us) {
    return hunmin_suggestion_session_set_enabled_at(s, enabled, event_us);
}

int hunmin_suggestion_session_set_enabled_v2(hunmin_suggestion_session *s,
                                             int enabled) {
    return hunmin_suggestion_session_set_enabled_at(s, enabled,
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
    pending_clear_all(s);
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

int hunmin_suggestion_session_reset_at_v2(hunmin_suggestion_session *s,
                                          uint64_t event_us) {
    return hunmin_suggestion_session_reset_at(s, event_us);
}

int hunmin_suggestion_session_reset_v2(hunmin_suggestion_session *s) {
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
