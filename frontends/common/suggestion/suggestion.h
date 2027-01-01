/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion.h - the shared C writer's session, record input and ingest sink
 * (FE25 / #428, design §4). Compiled under HUNMIN_SUGGESTION_RECORD in shipped
 * frontends; the test targets compile it directly.
 */
#ifndef HUNMIN_SUGGESTION_H
#define HUNMIN_SUGGESTION_H

#include <stdint.h>

#include "suggestion_key.h"
#include "suggestion_ring.h"
#include "suggestion_schema.h"
#include "hunmin_suggestion_ingest.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_suggestion_session hunmin_suggestion_session;

/* Every logical field the frontend/engine supplies for one candidate suggestion.
 * Raw words are passed transiently for hashing and never stored. */
typedef struct hunmin_suggestion_input {
    uint64_t seq;          /* 0 when the ring assigns it */
    const char *s;         /* NULL -> shared session started */
    uint64_t wt, t;
    uint64_t dt;
    int has_dt;
    int has_sd;
    uint64_t sd;
    uint64_t lat;
    const char *mv;
    const char *sf;
    const char *fe;
    const char *lay;
    const char *llay;      /* NULL omits */
    const char *mode;
    const char *ok;
    const char *cause;
    const char *eu;
    uint16_t ei, ew, ed;
    const char *ep;
    uint16_t gm, fm;
    int32_t fq, cx, kf, sc;
    uint32_t mr, ec, kr;
    const char *key_layout; /* NULL -> lay */
    uint16_t key_code;
    uint8_t rk, on;
    uint64_t sid;
    uint8_t shown;
    const char *oc;        /* NULL -> pending (shown=1) / not-shown (0) */
    const char *suggested_word; /* raw transient; hashed into sh */
    const char *typed_word;   /* raw transient; hashed into th */
    const char *prev_word;    /* optional raw; hashed into ph */
    const char *final_word;   /* optional raw; hashed into fh */
} hunmin_suggestion_input;

typedef struct hunmin_suggestion_input_v2 {
    hunmin_suggestion_input v1; /* unchanged v1 fields */
    const char *cl;             /* hangul | latin */
    uint8_t co;                 /* opposite-language flag 0/1 */
    const char *ck;             /* candidate source kind */
    uint8_t cf;                 /* displayed confidence percent / 255 */
    const char *cv;             /* closed confidence formula id */
    const char *mc;             /* mode-switch result */
} hunmin_suggestion_input_v2;

/* Result of a timestamped write: rc 0 ok, 1 stale/newer schema, -1 error,
 * -2 lock skipped; seq is the assigned ring sequence when rc==0, else 0;
 * epoch is the session's writer epoch at the call. */
typedef struct hunmin_suggestion_write_result {
    int rc;
    uint64_t seq;
    uint64_t epoch;
} hunmin_suggestion_write_result;

/* Opaque-ish handle for one pending shown round (#339 deferred-publish
 * replacement). Holds the round sid, its key-event timestamp and the row seqs
 * returned by the single-round writer. */
typedef struct hunmin_suggestion_round_handle {
    uint64_t sid;
    uint64_t suggestion_us;
    uint64_t wall_ms;
    int nseq;
    uint64_t seq[8];
} hunmin_suggestion_round_handle;

/* Create a session. No file, directory, key or timer is created until an
 * enabled write/ingest needs it (design §2 opt-in). */
hunmin_suggestion_session *hunmin_suggestion_session_new(const char *private_dir,
                                               int enabled);
void hunmin_suggestion_session_free(hunmin_suggestion_session *s);
/* Legacy wrapper: captures one now and delegates to set_enabled_at. */
void hunmin_suggestion_session_set_enabled(hunmin_suggestion_session *s, int enabled);
int hunmin_suggestion_session_enabled(const hunmin_suggestion_session *s);
uint32_t hunmin_suggestion_session_skipped_locked(const hunmin_suggestion_session *s);
void hunmin_suggestion_session_set_secure(hunmin_suggestion_session *s, int secure);
int hunmin_suggestion_session_is_secure(const hunmin_suggestion_session *s);
/* Enter/leave a secure field: on entry settle any pending non-secure suggestion as
 * unknown (preserving sd), ingest earlier settled rounds, then suppress. */
int hunmin_suggestion_session_enter_secure(hunmin_suggestion_session *s,
                                      const hunmin_suggestion_engine_sink *sink);
void hunmin_suggestion_session_leave_secure(hunmin_suggestion_session *s);
int hunmin_suggestion_session_reset(hunmin_suggestion_session *s);

/* Build a full canonical record from an input (hashes raw words with key,
 * computes key_id, ph, fh, kh and presence bits). Does no I/O. */
int hunmin_suggestion_make_record(const uint8_t key[32],
                             const hunmin_suggestion_input *in,
                             hunmin_suggestion_record *out);
int hunmin_suggestion_make_record_v2(const uint8_t key[32],
                                     const hunmin_suggestion_input_v2 *in,
                                     hunmin_suggestion_record_v2 *out);

/* Writer API proposed in docs/DESIGN-SUGGESTION-RECORD.md §4. */
int hunmin_suggestion_write(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                       uint64_t *out_seq);
int hunmin_suggestion_select(hunmin_suggestion_session *s, uint64_t seq, uint64_t sd_ms);
int hunmin_suggestion_settle(hunmin_suggestion_session *s, uint64_t seq, int outcome,
                        uint64_t dt_ms, uint64_t sd_ms,
                        const char *final_word_utf8);
/* Explicit word boundary for the pending round: selected-uncommitted becomes
 * kept (sd preserved); unselected becomes retyped when `final_word_utf8`
 * differs from the suggested typed word, else dismissed. Passing NULL treats an
 * unobserved final word as unknown (never dismissed). Automatic new-round /
 * session-end settlement uses unknown for both selected and unselected (see
 * DESIGN-SUGGESTION-RECORD §467.2), never kept. */
int hunmin_suggestion_session_round_boundary(hunmin_suggestion_session *s,
                                        const char *final_word_utf8);
/* Session end/unload (trigger 7): settle any pending current round as unknown
 * (selected-uncommitted keeps sd, never kept), then ingest earlier/final rounds
 * when a sink is supplied. With a NULL sink the settled records stay in the
 * ring for the next reader; nothing remains pending to stall it. */
int hunmin_suggestion_session_end(hunmin_suggestion_session *s,
                             const hunmin_suggestion_engine_sink *sink);
int hunmin_suggestion_ingest(hunmin_suggestion_session *s,
                        const hunmin_suggestion_engine_sink *sink);
int hunmin_suggestion_hash(const uint8_t key[32], const char *domain,
                      const char *utf8, uint8_t out[16]);

/* Timestamped shared-writer API (#467.2): every derived time comes from the
 * service-captured session monotonic microseconds and explicit wall ms; no
 * clock is read inside these calls. Existing functions are wrappers capturing
 * one now/wall at entry. */
int hunmin_suggestion_write_at(hunmin_suggestion_session *s, const hunmin_suggestion_input *in,
                          uint64_t suggestion_us, uint64_t wall_ms,
                          hunmin_suggestion_write_result *out);
/* FE25 v2 writers (#482): new writes are v2; existing v1 write APIs stay v1. */
int hunmin_suggestion_write_at_v2(hunmin_suggestion_session *s,
                                  const hunmin_suggestion_input_v2 *in,
                                  uint64_t suggestion_us, uint64_t wall_ms,
                                  hunmin_suggestion_write_result *out);
int hunmin_suggestion_write_v2(hunmin_suggestion_session *s,
                               const hunmin_suggestion_input_v2 *in,
                               uint64_t *out_seq);
/* Atomically replace a pending, unselected shown round with the staged rows
 * (same sid/t/th, new rk/on/candidate fields, lat from suggestion->precommit).
 * Returns 0 on success (updates handle seqs), nonzero on stale/failure/lock;
 * on failure the old pending round is left readable and no new rows exist. */
int hunmin_suggestion_replace_shown_round_at_v2(
    hunmin_suggestion_session *s, hunmin_suggestion_round_handle *handle,
    const hunmin_suggestion_input_v2 *new_inputs, int on, uint64_t event_us);
/* Atomically write one new pending shown round (all on rows or none) for the
 * deferred pre-publish-empty precommit path. Returns 0 on success and fills
 * handle; nonzero on failure with no new ring rows recorded. */
int hunmin_suggestion_write_round_at_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_input_v2 *inputs,
    int on, uint64_t suggestion_us, uint64_t wall_ms,
    hunmin_suggestion_round_handle *handle_out);
/* Owner-scoped writer/boundary API (FE25 2027-01-01 amendment: a suggestion
 * round has one owner and one round token). Each owner (frontend editor or
 * context) has at most one pending round; different owners may hold pending
 * rounds concurrently (bounded) and these calls act only on the named owner's
 * round / sequences. The owner-less APIs above remain legacy single-owner
 * wrappers using owner 0. */
int hunmin_suggestion_write_at_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner,
    const hunmin_suggestion_input_v2 *in, uint64_t suggestion_us,
    uint64_t wall_ms, hunmin_suggestion_write_result *out);
int hunmin_suggestion_write_round_at_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner,
    const hunmin_suggestion_input_v2 *inputs, int on,
    uint64_t suggestion_us, uint64_t wall_ms,
    hunmin_suggestion_round_handle *handle_out);
int hunmin_suggestion_round_boundary_at_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner, uint64_t sid,
    const char *final_word_utf8, uint64_t event_us);
int hunmin_suggestion_round_boundary_v2_owner(
    hunmin_suggestion_session *s, uint64_t owner, uint64_t sid,
    const char *final_word_utf8);
int hunmin_suggestion_select_at(hunmin_suggestion_session *s, uint64_t seq,
                           uint64_t sd_ms, uint64_t event_us);
int hunmin_suggestion_session_round_boundary_at(hunmin_suggestion_session *s,
                                           const char *final_word_utf8,
                                           uint64_t event_us);
int hunmin_suggestion_session_end_at(hunmin_suggestion_session *s,
                                const hunmin_suggestion_engine_sink *sink,
                                uint64_t event_us);
int hunmin_suggestion_session_enter_secure_at(hunmin_suggestion_session *s,
                                         const hunmin_suggestion_engine_sink *sink,
                                         uint64_t event_us);
int hunmin_suggestion_session_set_enabled_at(hunmin_suggestion_session *s, int enabled,
                                        uint64_t event_us);
int hunmin_suggestion_session_reset_at(hunmin_suggestion_session *s, uint64_t event_us);
uint64_t hunmin_suggestion_session_epoch(const hunmin_suggestion_session *s);

/* Key-source lifecycle (FE25-INGEST-KEY-LIFECYCLE): the session owns the
 * key+generation and exposes a borrowed key source to the engine handle.
 * load_existing never creates (1 loaded, 0 absent, -1 error) and runs under
 * the installation lock; retire takes the exclusive key lock, bumps the
 * generation and zeroizes; flush_state drives sink flush_state under the lock
 * when no ring was opened. */
int hunmin_suggestion_session_key_load_existing(hunmin_suggestion_session *s);
int hunmin_suggestion_session_key_source(hunmin_suggestion_session *s,
                                         hunmin_suggestion_key_source *out);
int hunmin_suggestion_session_key_retire(hunmin_suggestion_session *s);
int hunmin_suggestion_flush_state(hunmin_suggestion_session *s,
                                  const hunmin_suggestion_engine_sink *sink);

/* v2-aware session/ingest path (#482). Settlement/select preserve each
 * slot's original version (v1 stays v1; v2 updates mc per §6.1); the v2 sink
 * interface routes v2 rounds to ingest_round_v2 and old v1 rounds to the
 * optional v1 callback. */
int hunmin_suggestion_select_at_v2(hunmin_suggestion_session *s, uint64_t seq,
                                   uint64_t sd_ms, uint64_t event_us);
int hunmin_suggestion_select_v2(hunmin_suggestion_session *s, uint64_t seq,
                                uint64_t sd_ms);
int hunmin_suggestion_settle_v2(hunmin_suggestion_session *s, uint64_t seq,
                                int outcome, uint64_t dt_ms, uint64_t sd_ms,
                                const char *final_word_utf8, const char *mc);
int hunmin_suggestion_session_round_boundary_at_v2(hunmin_suggestion_session *s,
                                                  const char *final_word_utf8,
                                                  uint64_t event_us);
int hunmin_suggestion_session_round_boundary_v2(hunmin_suggestion_session *s,
                                                const char *final_word_utf8);
int hunmin_suggestion_session_end_at_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink,
    uint64_t event_us);
int hunmin_suggestion_session_end_v2(hunmin_suggestion_session *s,
                                     const hunmin_suggestion_engine_sink_v2 *sink);
int hunmin_suggestion_ingest_v2(hunmin_suggestion_session *s,
                                const hunmin_suggestion_engine_sink_v2 *sink);
int hunmin_suggestion_flush_state_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink);
int hunmin_suggestion_session_enter_secure_at_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink,
    uint64_t event_us);
int hunmin_suggestion_session_enter_secure_v2(
    hunmin_suggestion_session *s, const hunmin_suggestion_engine_sink_v2 *sink);
int hunmin_suggestion_session_set_enabled_at_v2(hunmin_suggestion_session *s,
                                                int enabled, uint64_t event_us);
int hunmin_suggestion_session_set_enabled_v2(hunmin_suggestion_session *s,
                                             int enabled);
int hunmin_suggestion_session_reset_at_v2(hunmin_suggestion_session *s,
                                          uint64_t event_us);
int hunmin_suggestion_session_reset_v2(hunmin_suggestion_session *s);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_H */
