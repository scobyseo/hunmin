/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_ring.h - bounded ring layout, slot framing, header recovery and
 * stale-safe settlement (FE25 / #428, design §3).
 */
#ifndef HUNMIN_OFFER_RING_H
#define HUNMIN_OFFER_RING_H

#include <stddef.h>
#include <stdint.h>

#include "offer_key.h"
#include "offer_schema.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OFFER_RING_MAGIC "HUNROF01"
#define OFFER_RING_SCHEMA 2
#define OFFER_RING_HEADER_BYTES 128
#define OFFER_RING_SLOTS 1024
#define OFFER_RING_SLOT_BYTES 1024
#define OFFER_RING_SLOT_DATA 1023
#define OFFER_RING_FILE_BYTES (256 + OFFER_RING_SLOTS * OFFER_RING_SLOT_BYTES)
#define OFFER_RING_LEGACY_SCHEMA 1
#define OFFER_RING_LEGACY_SLOTS 512
#define OFFER_RING_LEGACY_FILE_BYTES 524544
#define OFFER_RING_MAX_AGE_MS 3600000ull
#define OFFER_INGEST_TIMER_MS 15000

typedef struct offer_ring_header {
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
} offer_ring_header;

/* An opened ring file handle (intptr_t holds HANDLE or fd). */
typedef struct offer_ring_file {
    intptr_t handle;
    int valid;
    uint64_t size;
} offer_ring_file;

int offer_ring_file_open(const char *dir, int create, offer_ring_file *f);
void offer_ring_file_close(offer_ring_file *f);
int offer_ring_file_read_at(offer_ring_file *f, uint64_t offset, void *buf,
                            size_t len);
int offer_ring_file_write_at(offer_ring_file *f, uint64_t offset,
                             const void *buf, size_t len);
int offer_ring_file_set_size(offer_ring_file *f, uint64_t size);
int offer_ring_file_flush(offer_ring_file *f);

void offer_ring_header_init(offer_ring_header *h, const uint8_t key_id[8]);
void offer_ring_header_encode(const offer_ring_header *h,
                              uint8_t out[OFFER_RING_HEADER_BYTES]);
/* 0 valid schema-2 header, 1 newer schema, -2 older schema, -1 invalid. */
int offer_ring_header_decode(const uint8_t in[OFFER_RING_HEADER_BYTES],
                             offer_ring_header *out);
/* Read/scan headers; returns 0 ok, 1 newer schema (leave file untouched),
 * 2 key mismatch (stale epoch), -3 legacy schema-1 ring image (distinct, left
 * for the writer open path to drop/replace), -1 error. On both-headers-fail,
 * scans slots and writes a recovered schema-2 header. */
int offer_ring_load(offer_ring_file *f, const uint8_t key_id[8],
                    offer_ring_header *h, int *primary_pos, int *recovered);
/* Write header at `pos` (0 or 128), fsync optional. */
int offer_ring_write_header(offer_ring_file *f, const offer_ring_header *h,
                            int pos, int flush);

void offer_ring_slot_encode(const char *line, size_t len,
                            uint8_t out[OFFER_RING_SLOT_BYTES]);
/* 1 valid, 0 unused (all zero), -1 torn/stale/foreign/wrong index. */
int offer_ring_slot_decode(const uint8_t in[OFFER_RING_SLOT_BYTES], int index,
                           const uint8_t key_id[8],
                           hunmin_offer_record *rec);

/* Append one record, assigning seq and ki from the session key. The caller
 * holds the installation lock. Returns 0 ok, 1 newer schema, -1 error. */
int offer_ring_append(offer_ring_file *f, const uint8_t key[32],
                      const uint8_t key_id[8], offer_ring_header *h,
                      int *primary_pos, hunmin_offer_record *rec,
                      uint64_t wall_ms_now, uint64_t *out_seq);

/* Rewrite a pending record's slot at the same seq. `allow_selected` controls
 * the selected-uncommitted transition rules. Caller holds the lock. */
int offer_ring_update_slot(offer_ring_file *f, const uint8_t key_id[8],
                           uint64_t seq, const hunmin_offer_record *rec);
int offer_ring_settle(offer_ring_file *f, const uint8_t key_id[8], uint64_t seq,
                      const offer_ring_header *h, int outcome,
                      uint64_t dt_ms, uint64_t sd_ms, const char *final_word_utf8,
                      const uint8_t key[32], int *was_stale);
int offer_ring_select(offer_ring_file *f, const uint8_t key_id[8],
                      const offer_ring_header *h, uint64_t seq, uint64_t sd_ms,
                      int *was_stale);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_RING_H */
