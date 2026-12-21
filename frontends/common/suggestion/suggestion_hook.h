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
/* Process-level shutdown (session end/unload): settles pending rounds unknown
 * preserving sd and does not consume the ring; pending/now-final records remain
 * for the next process's ingest. Until an explicit start/config apply no
 * accessor creates or resurrects a session. */
void hunmin_suggestion_frontend_shutdown(void);
/* Explicit process/addon start: clears the shutdown guard and ensures a session
 * from the current env/stored opt-in without creating files while OFF. */
void hunmin_suggestion_frontend_start(void);
/* The process session when enabled and started (NULL while OFF or shut down). */
hunmin_suggestion_session *hunmin_suggestion_frontend_session(void);
/* Runtime switch state (false when the effective switch is OFF). */
int hunmin_suggestion_frontend_enabled(void);
/* Secure-field state last reported to the hook (false when not secure). */
int hunmin_suggestion_frontend_is_secure(void);
/* Effective enabled state for a stored per-frontend opt-in under the env
 * truth table: HUNMIN_SUGGESTION_ENABLED=0 -> OFF; nonempty not "0" -> ON;
 * unset/empty -> stored. Pure: creates no session or file. */
int hunmin_suggestion_frontend_effective(int stored_opt_in);
/* Update the stored per-frontend switch and recompute effective state; OFF
 * creates no file/directory and lets the session settle any pending round. */
void hunmin_suggestion_frontend_set_opt_in(int stored_opt_in);
/* In-process reset: clear pending session state and delete key/ring/state
 * under the installation lock. Works while OFF and while secure. */
int hunmin_suggestion_frontend_reset(void);
/* Delete key/ring/state under the lock from any process (no session needed). */
int hunmin_suggestion_frontend_reset_files_only(void);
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
#define HUNMIN_SUGGESTION_HOOK_START() hunmin_suggestion_frontend_start()
#define HUNMIN_SUGGESTION_HOOK_TIMER_TICK() hunmin_suggestion_frontend_timer_tick()
#define HUNMIN_SUGGESTION_HOOK_INGEST() hunmin_suggestion_frontend_ingest()
#define HUNMIN_SUGGESTION_HOOK_SET_OPT_IN(v) hunmin_suggestion_frontend_set_opt_in(v)
#define HUNMIN_SUGGESTION_HOOK_RESET() hunmin_suggestion_frontend_reset()
#define HUNMIN_SUGGESTION_HOOK_RESET_FILES_ONLY() hunmin_suggestion_frontend_reset_files_only()
#else
#define hunmin_suggestion_frontend_is_secure() 0
#define HUNMIN_SUGGESTION_HOOK_SECURE(v) ((void)0)
#define HUNMIN_SUGGESTION_HOOK_SHUTDOWN() ((void)0)
#define HUNMIN_SUGGESTION_HOOK_START() ((void)0)
#define HUNMIN_SUGGESTION_FRONTEND_TIMER_MS 15000
#define HUNMIN_SUGGESTION_HOOK_TIMER_TICK() ((void)0)
#define HUNMIN_SUGGESTION_HOOK_INGEST() ((void)0)
#define HUNMIN_SUGGESTION_HOOK_SET_OPT_IN(v) ((void)0)
#define HUNMIN_SUGGESTION_HOOK_RESET() ((void)0)
#define HUNMIN_SUGGESTION_HOOK_RESET_FILES_ONLY() ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_HOOK_H */
