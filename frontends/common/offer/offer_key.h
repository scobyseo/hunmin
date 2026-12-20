/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_key.h - key lifecycle, private directory and installation lock (FE25).
 */
#ifndef HUNMIN_OFFER_KEY_H
#define HUNMIN_OFFER_KEY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_OFFER_KEY_BYTES 32
#define HUNMIN_OFFER_KEY_FILE "offer-key"
#define HUNMIN_OFFER_RING_FILE "offer-ring"
#define HUNMIN_OFFER_LOCK_FILE "offer.lock"
#define HUNMIN_OFFER_STATE_A "offer-state-a"
#define HUNMIN_OFFER_STATE_B "offer-state-b"

typedef struct hunmin_offer_lock {
    intptr_t handle;
    int valid;
} hunmin_offer_lock;

/* Resolve the platform's private directory into out. Returns 0 / -1. */
int hunmin_offer_default_dir(char *out, size_t cap);

/* Create (mode 0700) and/or repair permissions of a private directory. */
int offer_private_dir_ensure(const char *dir);

/* Acquire the one installation lock (`offer.lock`) with a timeout.
 * exclusive=1 for writers/ingest/state, 0 for reader snapshots. */
int offer_lock_acquire(const char *dir, int exclusive, int timeout_ms,
                       hunmin_offer_lock *out);
void offer_lock_release(hunmin_offer_lock *lock);

/* Load a valid 32-byte key without creating anything. Returns 0 valid,
 * -1 missing/invalid (permissions are repaired when readable). */
int offer_key_load(const char *dir, uint8_t key[HUNMIN_OFFER_KEY_BYTES]);

/* Ensure a valid key under the lock; creates atomically when missing. */
int offer_key_ensure(const char *dir, uint8_t key[HUNMIN_OFFER_KEY_BYTES],
                     int *created);

/* Reset/delete ordering: key first (rename away, fsync, unlink), then ring
 * and both state snapshots. Caller holds the lock; no directory is created
 * if it is absent. */
int offer_reset_locked(const char *dir);
int offer_reset_directory(const char *dir);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_KEY_H */
