/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_key.h - key lifecycle, private directory and installation lock (FE25).
 */
#ifndef HUNMIN_SUGGESTION_KEY_H
#define HUNMIN_SUGGESTION_KEY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_SUGGESTION_KEY_BYTES 32
#define HUNMIN_SUGGESTION_KEY_FILE "suggestion-key"
#define HUNMIN_SUGGESTION_RING_FILE "suggestion-ring"
#define HUNMIN_SUGGESTION_LOCK_FILE "suggestion.lock"
#define HUNMIN_SUGGESTION_STATE_A "suggestion-state-a"
#define HUNMIN_SUGGESTION_STATE_B "suggestion-state-b"

typedef struct hunmin_suggestion_lock {
    intptr_t handle;
    int valid;
} hunmin_suggestion_lock;

/* Resolve the platform's private directory into out. Returns 0 / -1. */
int hunmin_suggestion_default_dir(char *out, size_t cap);

/* Create (mode 0700) and/or repair permissions of a private directory. */
int suggestion_private_dir_ensure(const char *dir);

/* Acquire the one installation lock (`suggestion.lock`) with a timeout.
 * exclusive=1 for writers/ingest/state, 0 for reader snapshots. */
int suggestion_lock_acquire(const char *dir, int exclusive, int timeout_ms,
                       hunmin_suggestion_lock *out);
void suggestion_lock_release(hunmin_suggestion_lock *lock);

/* Load a valid 32-byte key without creating anything. Returns 0 valid,
 * -1 missing/invalid (permissions are repaired when readable). */
int suggestion_key_load(const char *dir, uint8_t key[HUNMIN_SUGGESTION_KEY_BYTES]);

/* Ensure a valid key under the lock; creates atomically when missing. */
int suggestion_key_ensure(const char *dir, uint8_t key[HUNMIN_SUGGESTION_KEY_BYTES],
                     int *created);

/* Reset/delete ordering: key first (rename away, fsync, unlink), then ring
 * and both state snapshots. Caller holds the lock; no directory is created
 * if it is absent. */
int suggestion_reset_locked(const char *dir);
int suggestion_reset_directory(const char *dir);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_KEY_H */
