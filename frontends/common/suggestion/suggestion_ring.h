/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_ring.h - bounded ring layout, slot framing, header recovery and
 * stale-safe settlement (FE25 / #428, design §3).
 */
#ifndef HUNMIN_SUGGESTION_RING_H
#define HUNMIN_SUGGESTION_RING_H

#include <stddef.h>
#include <stdint.h>

#include "suggestion_key.h"
#include "suggestion_schema.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SUGGESTION_RING_MAGIC "HUNSUG01"
#define SUGGESTION_RING_SCHEMA 2
#define SUGGESTION_RING_HEADER_BYTES 128
#define SUGGESTION_RING_SLOTS 1024
#define SUGGESTION_RING_SLOT_BYTES 1024
#define SUGGESTION_RING_SLOT_DATA 1023
#define SUGGESTION_RING_FILE_BYTES (256 + SUGGESTION_RING_SLOTS * SUGGESTION_RING_SLOT_BYTES)
#define SUGGESTION_RING_LEGACY_SCHEMA 1
#define SUGGESTION_RING_LEGACY_SLOTS 512
#define SUGGESTION_RING_LEGACY_FILE_BYTES 524544
#define SUGGESTION_RING_MAX_AGE_MS 3600000ull
#define SUGGESTION_INGEST_TIMER_MS 15000

typedef struct suggestion_ring_header {
    uint16_t schema;
    uint32_t generation;
    uint64_t write_seq;
    uint64_t ingest_seq;
    uint32_t dropped_overflow;
    uint32_t dropped_expired;
    uint32_t dropped_encode;
    uint32_t dropped_corrupt;
    uint8_t key_id[8];
    uint64_t last_wall_ms;
    uint32_t dropped_old_schema;
} suggestion_ring_header;

/* An opened ring file handle (intptr_t holds HANDLE or fd). */
typedef struct suggestion_ring_file {
    intptr_t handle;
    int valid;
    uint64_t size;
} suggestion_ring_file;

int suggestion_ring_file_open(const char *dir, int create, suggestion_ring_file *f);
void suggestion_ring_file_close(suggestion_ring_file *f);
int suggestion_ring_file_read_at(suggestion_ring_file *f, uint64_t offset, void *buf,
                            size_t len);
int suggestion_ring_file_write_at(suggestion_ring_file *f, uint64_t offset,
                             const void *buf, size_t len);
int suggestion_ring_file_set_size(suggestion_ring_file *f, uint64_t size);
int suggestion_ring_file_flush(suggestion_ring_file *f);
/* Crash-safe whole-ring replacement support (#339): copy the current ring
 * into a sibling temp file under the same lock, let the caller edit the temp
 * image, then fsync/close and atomically rename it over the ring so a crash
 * leaves either the old or the new complete ring, never a mixed header/slots.
 * `src` and `tmp` must be closed by the caller before commit; on any failure
 * remove the temp path and the original ring is untouched. */
int suggestion_ring_replace_begin(const char *dir, suggestion_ring_file *src,
                                  suggestion_ring_file *tmp, char *tmp_path,
                                  size_t tmp_path_cap);
int suggestion_ring_replace_commit(const char *dir, const char *tmp_path);
void suggestion_ring_temp_remove(const char *tmp_path);

void suggestion_ring_header_init(suggestion_ring_header *h, const uint8_t key_id[8]);
void suggestion_ring_header_encode(const suggestion_ring_header *h,
                              uint8_t out[SUGGESTION_RING_HEADER_BYTES]);
/* 0 valid schema-2 header, 1 newer schema, -2 older schema, -1 invalid. */
int suggestion_ring_header_decode(const uint8_t in[SUGGESTION_RING_HEADER_BYTES],
                             suggestion_ring_header *out);
/* Read/scan headers; returns 0 ok, 1 newer schema (leave file untouched),
 * 2 key mismatch (stale epoch), -3 legacy schema-1 ring image (distinct, left
 * for the writer open path to drop/replace), -1 error. On both-headers-fail,
 * scans slots and writes a recovered schema-2 header. */
int suggestion_ring_load(suggestion_ring_file *f, const uint8_t key_id[8],
                    suggestion_ring_header *h, int *primary_pos, int *recovered);
/* Write header at `pos` (0 or 128), fsync optional. */
int suggestion_ring_write_header(suggestion_ring_file *f, const suggestion_ring_header *h,
                            int pos, int flush);

void suggestion_ring_slot_encode(const char *line, size_t len,
                            uint8_t out[SUGGESTION_RING_SLOT_BYTES]);
/* 1 valid, 0 unused (all zero), -1 torn/stale/foreign/wrong index. */
int suggestion_ring_slot_decode(const uint8_t in[SUGGESTION_RING_SLOT_BYTES], int index,
                           const uint8_t key_id[8],
                           hunmin_suggestion_record *rec);
/* Version-aware decode (#482): accepts v1 or v2 slots; rec.v1.v reports the
 * slot's version. v1 slot_decode stays v1-only and rejects v2 fail-closed. */
int suggestion_ring_slot_decode_any(const uint8_t in[SUGGESTION_RING_SLOT_BYTES],
                                    int index, const uint8_t key_id[8],
                                    hunmin_suggestion_record_v2 *rec);

/* Append one record, assigning seq and ki from the session key. The caller
 * holds the installation lock. Returns 0 ok, 1 newer schema, -1 error. */
int suggestion_ring_append(suggestion_ring_file *f, const uint8_t key[32],
                      const uint8_t key_id[8], suggestion_ring_header *h,
                      int *primary_pos, hunmin_suggestion_record *rec,
                      uint64_t wall_ms_now, uint64_t *out_seq);
/* Append one v2 record into the schema-2 ring (seq/ki assigned). */
int suggestion_ring_append_v2(suggestion_ring_file *f, const uint8_t key[32],
                      const uint8_t key_id[8], suggestion_ring_header *h,
                      int *primary_pos, hunmin_suggestion_record_v2 *rec,
                      uint64_t wall_ms_now, uint64_t *out_seq);

/* Rewrite a pending record's slot at the same seq. `allow_selected` controls
 * the selected-uncommitted transition rules. Caller holds the lock. */
int suggestion_ring_update_slot(suggestion_ring_file *f, const uint8_t key_id[8],
                           uint64_t seq, const hunmin_suggestion_record *rec);
/* Version-aware slot update: preserves the record's own version (v1 stays v1,
 * v2 renders v2). */
int suggestion_ring_update_slot_any(suggestion_ring_file *f, const uint8_t key_id[8],
                                    uint64_t seq,
                                    const hunmin_suggestion_record_v2 *rec);
int suggestion_ring_settle(suggestion_ring_file *f, const uint8_t key_id[8], uint64_t seq,
                      const suggestion_ring_header *h, int outcome,
                      uint64_t dt_ms, uint64_t sd_ms, const char *final_word_utf8,
                      const uint8_t key[32], int *was_stale);
/* Version-aware settle/select for mixed v1/v2 rings (#482). A v1 slot stays
 * v1; a v2 slot updates mc per the outcome matrix (mc_hint may name an
 * observed mode switch for outcome=mode-switched, else derived). */
int suggestion_ring_settle_any(suggestion_ring_file *f, const uint8_t key_id[8],
                               uint64_t seq, const suggestion_ring_header *h,
                               int outcome, uint64_t dt_ms, uint64_t sd_ms,
                               const char *final_word_utf8, const uint8_t key[32],
                               const char *mc_hint, int *was_stale);
int suggestion_ring_select(suggestion_ring_file *f, const uint8_t key_id[8],
                      const suggestion_ring_header *h, uint64_t seq, uint64_t sd_ms,
                      int *was_stale);
int suggestion_ring_select_any(suggestion_ring_file *f, const uint8_t key_id[8],
                               const suggestion_ring_header *h, uint64_t seq,
                               uint64_t sd_ms, int *was_stale);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_RING_H */
