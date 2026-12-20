/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin_session.h - the one shared C runtime session (issue #428, design §4).
 *
 * Owns a 20-char UTC `started` id (YYYY-MM-DDTHH:MM:SSZ) and one 64-bit
 * monotonic microsecond origin per process, independent of HUNMIN_TRACE.
 * trace_session and suggestion_session both adopt this object, so a key log that
 * opens after a suggestion round still carries the same id and timeline.
 */
#ifndef HUNMIN_SESSION_H
#define HUNMIN_SESSION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hunmin_session {
    char started[21];
    uint64_t origin_us;
    int initialized;
} hunmin_session;

/* The process-wide session, created lazily on first use. */
hunmin_session *hunmin_session_get(void);

/* The 20-char session id; never NULL (may be empty before init failure). */
const char *hunmin_session_started(hunmin_session *s);

/* Monotonic microseconds since the session origin (floor for ms). */
uint64_t hunmin_session_now_us(const hunmin_session *s);
uint64_t hunmin_session_now_ms(const hunmin_session *s);

/* UTC wall clock milliseconds since the Unix epoch (floor). */
uint64_t hunmin_session_wall_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SESSION_H */
