/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_hook.h - the thin frontend seam for the shared suggestion record (FE25).
 *
 * Frontends call only the trigger/secure/lifecycle helpers here; the
 * writer/session owns encoding, key, ring, ingest and provider attachment.
 * The runtime switch is OFF by default: HUNMIN_SUGGESTION_ENABLED=0 forces OFF,
 * a non-empty value other than "0" forces ON, unset/empty uses the stored
 * opt-in (set_opt_in). OFF creates no directory/key/ring/state/timer.
 */
#ifndef HUNMIN_SUGGESTION_HOOK_H
#define HUNMIN_SUGGESTION_HOOK_H

#ifdef HUNMIN_SUGGESTION_RECORD
#include "suggestion.h"
#include "suggestion_engine_sink.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef HUNMIN_SUGGESTION_RECORD
/* Secure-field transition (call before the first key in a secure field). */
void hunmin_suggestion_frontend_set_secure(int secure);
/* Process-level shutdown (session end/unload): settle pending unknown
 * preserving sd, ingest/flush once, detach the engine sink and free the
 * session. Shutdown is terminal: no accessor creates or resurrects a session
 * until an explicit start/config apply. */
void hunmin_suggestion_frontend_shutdown(void);
/* Explicit process/addon start: clears the shutdown guard and ensures a
 * session from the current env/stored opt-in without creating files while OFF. */
void hunmin_suggestion_frontend_start(void);
/* The process session when enabled and started (NULL while OFF or shut down). */
hunmin_suggestion_session *hunmin_suggestion_frontend_session(void);
/* Runtime switch state after the env/stored truth table. */
int hunmin_suggestion_frontend_enabled(void);
/* Secure-field state last reported to the hook (false when not secure). */
int hunmin_suggestion_frontend_is_secure(void);
/* Effective enabled state for a stored per-frontend opt-in under the env
 * truth table; pure and creates no session or file. */
int hunmin_suggestion_frontend_effective(int stored_opt_in);
/* Stored opt-in preference (env overrides per the truth table); an explicit
 * config/startup apply clears the shutdown guard. */
int hunmin_suggestion_frontend_set_opt_in(int stored);
/* Enable/disable lifecycle: disable settles pending unknown, runs one
 * ingest/flush while bound and non-secure, detaches/unbinds/frees the engine
 * handle and retires the key keeping files. */
int hunmin_suggestion_frontend_set_enabled(int enabled);
/* Reset: clear helper state without writes, detach/unbind engine sink, delete
 * key first then ring/state under the lock, increment epoch. Works while OFF
 * and secure. reset_files_only is for another process without a session. */
int hunmin_suggestion_frontend_reset(void);
int hunmin_suggestion_frontend_reset_files_only(void);
/* Register the engine state sink used by triggers/timer (engine binding). */
int hunmin_suggestion_frontend_bind_engine_sink(const char *base_model_version);
int hunmin_suggestion_frontend_sync_engine_sink(void);
hunmin_suggestion_ingest_state *hunmin_suggestion_frontend_ingest_handle(void);
void hunmin_suggestion_frontend_detach_engine_sink(void);
int hunmin_suggestion_frontend_flush_state(void);
/* Low-level custom/test adapter sink (kept for tests/custom adapters). */
void hunmin_suggestion_frontend_set_sink(const hunmin_suggestion_engine_sink *sink);
/* Explicit ingest trigger (boundary/space, focus, close, mode switch,
 * selection): runs ring ingest then flush when enabled, not secure, sink
 * bound and key/ring exist. Returns 1 attempted, 0 suppressed/no sink. */
int hunmin_suggestion_frontend_ingest(void);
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
