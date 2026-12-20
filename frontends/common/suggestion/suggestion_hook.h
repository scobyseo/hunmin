/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_hook.h - the thin frontend seam for the shared suggestion record (FE25).
 *
 * Frontends call only the secure-field transition and shutdown here; the
 * writer/session owns encoding, key, ring and ingest. The runtime switch is
 * the frontend preference/env gate (default OFF): HUNMIN_SUGGESTION_ENABLED unset
 * or "0" creates no directory, key, ring or state.
 */
#ifndef HUNMIN_SUGGESTION_HOOK_H
#define HUNMIN_SUGGESTION_HOOK_H

#ifdef HUNMIN_SUGGESTION_RECORD
#include "suggestion.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef HUNMIN_SUGGESTION_RECORD
/* Secure-field transition (must be called on every secure-field change). */
void hunmin_suggestion_frontend_set_secure(int secure);
/* Process-level shutdown (session end/unload): does not consume the ring;
 * pending rounds remain for the next process's ingest. */
void hunmin_suggestion_frontend_shutdown(void);
/* The process session when the runtime switch is enabled (or NULL). */
hunmin_suggestion_session *hunmin_suggestion_frontend_session(void);
/* Runtime switch state (false when HUNMIN_SUGGESTION_ENABLED is unset/0). */
int hunmin_suggestion_frontend_enabled(void);
/* Register the engine state sink used by the runtime timer and ingest triggers. */
void hunmin_suggestion_frontend_set_sink(const hunmin_suggestion_engine_sink *sink);
/* Explicit ingest trigger (boundary/space, focus, close, mode switch,
 * selection of earlier settled rounds): attempts ingest only when enabled, not
 * secure, and a sink exists. Returns 1 when attempted, 0 suppressed/no sink. */
int hunmin_suggestion_frontend_ingest(void);
/* 15 s timer tick: ingest only when enabled, not secure, and a sink exists;
 * OFF or a secure field suppresses it without creating files. Returns nonzero
 * when an ingest was attempted. */
#define HUNMIN_SUGGESTION_FRONTEND_TIMER_MS 15000
int hunmin_suggestion_frontend_timer_tick(void);
#define HUNMIN_SUGGESTION_HOOK_SECURE(v) hunmin_suggestion_frontend_set_secure(v)
#define HUNMIN_SUGGESTION_HOOK_SHUTDOWN() hunmin_suggestion_frontend_shutdown()
#define HUNMIN_SUGGESTION_HOOK_TIMER_TICK() hunmin_suggestion_frontend_timer_tick()
#define HUNMIN_SUGGESTION_HOOK_INGEST() hunmin_suggestion_frontend_ingest()
#else
#define HUNMIN_SUGGESTION_HOOK_SECURE(v) ((void)0)
#define HUNMIN_SUGGESTION_HOOK_SHUTDOWN() ((void)0)
#define HUNMIN_SUGGESTION_FRONTEND_TIMER_MS 15000
#define HUNMIN_SUGGESTION_HOOK_TIMER_TICK() ((void)0)
#define HUNMIN_SUGGESTION_HOOK_INGEST() ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_HOOK_H */
