/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer.h - the shared C writer's session, record input and ingest sink
 * (FE25 / #428, design §4). Compiled under HUNMIN_OFFER_RECORD in shipped
 * frontends; the test targets compile it directly.
 */
#ifndef HUNMIN_OFFER_H
#define HUNMIN_OFFER_H

#include <stdint.h>

#include "offer_key.h"
#include "offer_ring.h"
#include "offer_schema.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_offer_session hunmin_offer_session;

/* Every logical field the frontend/engine supplies for one candidate offer.
 * Raw words are passed transiently for hashing and never stored. */
typedef struct hunmin_offer_input {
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
    uint64_t oid;
    uint8_t shown;
    const char *oc;        /* NULL -> pending (shown=1) / not-shown (0) */
    const char *offered_word; /* raw transient; hashed into oh */
    const char *typed_word;   /* raw transient; hashed into th */
    const char *prev_word;    /* optional raw; hashed into ph */
    const char *final_word;   /* optional raw; hashed into fh */
} hunmin_offer_input;

/* Result of a timestamped write: rc 0 ok, 1 stale/newer schema, -1 error,
 * -2 lock skipped; seq is the assigned ring sequence when rc==0, else 0;
 * epoch is the session's writer epoch at the call. */
typedef struct hunmin_offer_write_result {
    int rc;
    uint64_t seq;
    uint64_t epoch;
} hunmin_offer_write_result;

/* Create a session. No file, directory, key or timer is created until an
 * enabled write/ingest needs it (design §2 opt-in). */
hunmin_offer_session *hunmin_offer_session_new(const char *private_dir,
                                               int enabled);
void hunmin_offer_session_free(hunmin_offer_session *s);
/* Legacy wrapper: captures one now and delegates to set_enabled_at. */
void hunmin_offer_session_set_enabled(hunmin_offer_session *s, int enabled);
int hunmin_offer_session_enabled(const hunmin_offer_session *s);
uint32_t hunmin_offer_session_skipped_locked(const hunmin_offer_session *s);
void hunmin_offer_session_set_secure(hunmin_offer_session *s, int secure);
int hunmin_offer_session_is_secure(const hunmin_offer_session *s);
/* Enter/leave a secure field: on entry settle any pending non-secure offer as
 * unknown (preserving sd), ingest earlier settled rounds, then suppress. */
int hunmin_offer_session_enter_secure(hunmin_offer_session *s,
                                      const hunmin_offer_engine_sink *sink);
void hunmin_offer_session_leave_secure(hunmin_offer_session *s);
int hunmin_offer_session_reset(hunmin_offer_session *s);

/* Build a full canonical record from an input (hashes raw words with key,
 * computes key_id, ph, fh, kh and presence bits). Does no I/O. */
int hunmin_offer_make_record(const uint8_t key[32],
                             const hunmin_offer_input *in,
                             hunmin_offer_record *out);

/* Writer API proposed in docs/DESIGN-OFFER-RECORD.md §4. */
int hunmin_offer_write(hunmin_offer_session *s, const hunmin_offer_input *in,
                       uint64_t *out_seq);
int hunmin_offer_select(hunmin_offer_session *s, uint64_t seq, uint64_t sd_ms);
int hunmin_offer_settle(hunmin_offer_session *s, uint64_t seq, int outcome,
                        uint64_t dt_ms, uint64_t sd_ms,
                        const char *final_word_utf8);
/* Explicit word boundary for the pending round: selected-uncommitted becomes
 * kept (sd preserved); unselected becomes retyped when `final_word_utf8`
 * differs from the offered typed word, else dismissed. Passing NULL treats an
 * unobserved final word as unknown (never dismissed). Automatic new-round /
 * session-end settlement uses unknown for both selected and unselected (see
 * DESIGN-OFFER-RECORD §467.2), never kept. */
int hunmin_offer_session_round_boundary(hunmin_offer_session *s,
                                        const char *final_word_utf8);
/* Session end/unload (trigger 7): settle any pending current round as unknown
 * (selected-uncommitted keeps sd, never kept), then ingest earlier/final rounds
 * when a sink is supplied. With a NULL sink the settled records stay in the
 * ring for the next reader; nothing remains pending to stall it. */
int hunmin_offer_session_end(hunmin_offer_session *s,
                             const hunmin_offer_engine_sink *sink);
int hunmin_offer_ingest(hunmin_offer_session *s,
                        const hunmin_offer_engine_sink *sink);
int hunmin_offer_hash(const uint8_t key[32], const char *domain,
                      const char *utf8, uint8_t out[16]);

/* Timestamped shared-writer API (#467.2): every derived time comes from the
 * service-captured session monotonic microseconds and explicit wall ms; no
 * clock is read inside these calls. Existing functions are wrappers capturing
 * one now/wall at entry. */
int hunmin_offer_write_at(hunmin_offer_session *s, const hunmin_offer_input *in,
                          uint64_t offer_us, uint64_t wall_ms,
                          hunmin_offer_write_result *out);
int hunmin_offer_select_at(hunmin_offer_session *s, uint64_t seq,
                           uint64_t sd_ms, uint64_t event_us);
int hunmin_offer_session_round_boundary_at(hunmin_offer_session *s,
                                           const char *final_word_utf8,
                                           uint64_t event_us);
int hunmin_offer_session_end_at(hunmin_offer_session *s,
                                const hunmin_offer_engine_sink *sink,
                                uint64_t event_us);
int hunmin_offer_session_enter_secure_at(hunmin_offer_session *s,
                                         const hunmin_offer_engine_sink *sink,
                                         uint64_t event_us);
int hunmin_offer_session_set_enabled_at(hunmin_offer_session *s, int enabled,
                                        uint64_t event_us);
int hunmin_offer_session_reset_at(hunmin_offer_session *s, uint64_t event_us);
uint64_t hunmin_offer_session_epoch(const hunmin_offer_session *s);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_H */
