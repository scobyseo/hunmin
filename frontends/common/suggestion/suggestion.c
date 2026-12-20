/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion.c - the shared C writer: session lifecycle, key/ring orchestration,
 * write/settle/select and ingest enumeration (design §3-§4).
 */
#include "suggestion.h"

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

struct hunmin_suggestion_session {
    char dir[2048];
    int has_dir;
    int enabled;
    int secure;
    int newer_schema;
    uint8_t key[32];
    int key_valid;
    uint8_t key_id[8];
    char key_id_hex[17];
    uint32_t skipped_locked;
    int lock_timeout_ms;
    pending_suggestion pend[8];
    int npend;
    uint64_t pend_sid;
    uint64_t epoch;
};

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
    int existed = suggestion_key_load(dir, s->key) == 0;
    if (!existed) {
        int created = 0;
        if (suggestion_key_ensure(dir, s->key, &created) != 0) {
            suggestion_secure_zero(s->key, sizeof s->key);
            s->key_valid = 0;
            return -1;
        }
        if (created) discard_stale_files(dir);
    }
    suggestion_key_id(s->key, s->key_id);
    suggestion_hex_lower(s->key_id, 8, s->key_id_hex);
    s->key_valid = 1;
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
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (session_key_locked(s, dir) != 0) { rc = -1; goto done; }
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
    if (hunmin_suggestion_make_record(s->key, &local, &rec) != 0) {
        rc = -1;
        goto done;
    }
    uint64_t seq = 0;
    uint64_t wall_now = legacy_fields ? local.wt : wall_ms;
    rc = suggestion_ring_append(&rf, s->key, s->key_id, &h, &primary_pos, &rec,
                           wall_now, &seq);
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
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (suggestion_key_load(dir, s->key) != 0) { rc = 1; goto done; }
    suggestion_key_id(s->key, s->key_id);
    suggestion_hex_lower(s->key_id, 8, s->key_id_hex);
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
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (suggestion_key_load(dir, s->key) != 0) { rc = 1; goto done; }
    suggestion_key_id(s->key, s->key_id);
    suggestion_hex_lower(s->key_id, 8, s->key_id_hex);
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
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (suggestion_key_load(dir, s->key) != 0) { rc = 1; goto done; }
    suggestion_key_id(s->key, s->key_id);
    suggestion_hex_lower(s->key_id, 8, s->key_id_hex);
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

int hunmin_suggestion_ingest(hunmin_suggestion_session *s,
                        const hunmin_suggestion_engine_sink *sink) {
    if (!s) return -1;
    if (!s->enabled || s->secure || s->newer_schema) return 0;
    /* A NULL sink has no consumer: leave the ring untouched (shutdown/OFF
     * must never silently consume rounds). */
    if (!sink || !sink->ingest_round) return 0;
    char dir[2048];
    if (resolve_dir(s, dir, sizeof dir) != 0) return -1;
    /* Ingest never creates key/ring/state when they do not exist. */
    uint8_t key[32];
    if (suggestion_key_load(dir, key) != 0) return 0;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, s->lock_timeout_ms, &lock) != 0) {
        s->skipped_locked++;
        return -2;
    }
    int rc = 0;
    suggestion_ring_file rf;
    memset(&rf, 0, sizeof rf);
    rf.handle = -1;
    if (suggestion_ring_file_open(dir, 0, &rf) != 0) {
        suggestion_lock_release(&lock);
        suggestion_secure_zero(key, sizeof key);
        return 0; /* nothing to ingest, no file created */
    }
    suggestion_key_id(key, s->key_id);
    suggestion_hex_lower(s->key_id, 8, s->key_id_hex);
    suggestion_ring_header h;
    int primary_pos = -1, recovered = 0;
    rc = suggestion_ring_load(&rf, s->key_id, &h, &primary_pos, &recovered);
    if (rc == 1) { s->newer_schema = 1; goto done; }
    if (rc == -3) { rc = 0; goto done; } /* ingest-only path leaves legacy ring */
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
    uint64_t zero_list[SUGGESTION_RING_SLOTS + 8];
    int nzero = 0;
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
            /* gap or torn slot: count once and skip; clear it after success */
            add_corrupt++;
            if (nzero < (int)(sizeof zero_list / sizeof zero_list[0]))
                zero_list[nzero++] = cursor;
            last_processed = cursor;
            cursor++;
            continue;
        }
        if (first.rk != 0) {
            /* Remaining members of a round whose oldest member was overwritten:
             * skip/zero all contiguous members of that sid and count one gap. */
            add_corrupt++;
            uint64_t end = cursor;
            for (uint64_t s2 = cursor; s2 <= h.write_seq; s2++) {
                int i2 = (int)((s2 - 1) % SUGGESTION_RING_SLOTS);
                uint8_t sl2[SUGGESTION_RING_SLOT_BYTES];
                if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i2 * 1024ull,
                                            sl2, sizeof sl2) != 0)
                    break;
                hunmin_suggestion_record m2;
                if (suggestion_ring_slot_decode(sl2, i2, s->key_id, &m2) != 1 ||
                    m2.sid != first.sid)
                    break;
                if (nzero < (int)(sizeof zero_list / sizeof zero_list[0]))
                    zero_list[nzero++] = s2;
                end = s2;
                if ((int)m2.rk + 1 >= m2.on) break;
            }
            last_processed = end;
            cursor = end + 1;
            continue;
        }
        hunmin_suggestion_record members[8];
        uint64_t member_seqs[8];
        int count = 0;
        int expired_members = 0;
        uint64_t round_sid = first.sid;
        int wanted_on = first.on;
        if (wanted_on < 1 || wanted_on > 8) wanted_on = 1;
        uint64_t scan = cursor;
        while (scan <= h.write_seq && count < wanted_on) {
            int idx2 = (int)((scan - 1) % SUGGESTION_RING_SLOTS);
            uint8_t sl2[SUGGESTION_RING_SLOT_BYTES];
            if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)idx2 * 1024ull,
                                        sl2, sizeof sl2) != 0) {
                rc = -1;
                goto done;
            }
            hunmin_suggestion_record m;
            if (suggestion_ring_slot_decode(sl2, idx2, s->key_id, &m) != 1 ||
                m.sid != round_sid)
                break;
            if (count > 0 && m.rk != count) break;
            uint64_t age = (effective_now >= m.wt) ? effective_now - m.wt : 0;
            if (age > SUGGESTION_RING_MAX_AGE_MS) expired_members++;
            members[count] = m;
            member_seqs[count] = scan;
            count++;
            scan++;
        }
        if (expired_members > 0) {
            for (int i = 0; i < count; i++)
                if (nzero < (int)(sizeof zero_list / sizeof zero_list[0]))
                    zero_list[nzero++] = member_seqs[i];
            add_expired += (uint32_t)expired_members;
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        if (count != wanted_on) {
            for (int i = 0; i < count; i++)
                if (nzero < (int)(sizeof zero_list / sizeof zero_list[0]))
                    zero_list[nzero++] = member_seqs[i];
            add_corrupt++;
            last_processed = member_seqs[count - 1];
            cursor = last_processed + 1;
            continue;
        }
        int any_pending = 0;
        for (int i = 0; i < count; i++)
            if (strcmp(members[i].oc, "pending") == 0) any_pending = 1;
        if (any_pending) {
            /* whole round waits before its first seq */
            break;
        }
        /* not-shown is excluded from every sink/count/state group. */
        hunmin_suggestion_record shown[8];
        int nshown = 0;
        for (int i = 0; i < count; i++)
            if (strcmp(members[i].oc, "not-shown") != 0)
                shown[nshown++] = members[i];
        if (nshown > 0) {
            int sr = sink->ingest_round(sink->user, shown, nshown);
            if (sr != 0) {
                /* Rejected: no slot is zeroed and the header is not advanced;
                 * the rounds replay after the sink commits or recovers. */
                rc = sr;
                goto done;
            }
        }
        for (int i = 0; i < count; i++)
            if (nzero < (int)(sizeof zero_list / sizeof zero_list[0]))
                zero_list[nzero++] = member_seqs[i];
        last_processed = member_seqs[count - 1];
        cursor = last_processed + 1;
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
        for (int i = 0; i < nzero; i++) zero_slot(&rf, zero_list[i]);
        int new_pos = (primary_pos < 0) ? 0 : (primary_pos == 0 ? 1 : 0);
        h.generation++;
        if (h.generation == 0) h.generation = 1;
        if (suggestion_ring_write_header(&rf, &h, new_pos, 1) != 0) rc = -1;
    }
done:
    suggestion_ring_file_close(&rf);
    suggestion_lock_release(&lock);
    suggestion_secure_zero(key, sizeof key);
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
    /* Trigger (6): secure-field entry settles pending, then ingests earlier
     * settled rounds whenever a consumer is supplied. */
    if (sink && sink->ingest_round)
        hunmin_suggestion_ingest(s, sink);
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
    suggestion_secure_zero(s->key, sizeof s->key);
    s->key_valid = 0;
    memset(s->key_id, 0, sizeof s->key_id);
    memset(s->key_id_hex, 0, sizeof s->key_id_hex);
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
    int rc = suggestion_reset_directory(dir);
    suggestion_secure_zero(s->key, sizeof s->key);
    s->key_valid = 0;
    memset(s->key_id, 0, sizeof s->key_id);
    memset(s->key_id_hex, 0, sizeof s->key_id_hex);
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
