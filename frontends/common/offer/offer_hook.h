/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_hook.h - the thin frontend seam for the shared offer record (FE25).
 *
 * Frontends call only the secure-field transition and shutdown here; the
 * writer/session owns encoding, key, ring and ingest. The runtime switch is
 * the frontend preference/env gate (default OFF): HUNMIN_OFFER_ENABLED unset
 * or "0" creates no directory, key, ring or state.
 */
#ifndef HUNMIN_OFFER_HOOK_H
#define HUNMIN_OFFER_HOOK_H

#ifdef HUNMIN_OFFER_RECORD
#include "offer.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef HUNMIN_OFFER_RECORD
/* Secure-field transition (must be called on every secure-field change). */
void hunmin_offer_frontend_set_secure(int secure);
/* Process-level shutdown (session end/unload): attempts ingest, then frees. */
void hunmin_offer_frontend_shutdown(void);
/* The process session when the runtime switch is enabled (or NULL). */
hunmin_offer_session *hunmin_offer_frontend_session(void);
#define HUNMIN_OFFER_HOOK_SECURE(v) hunmin_offer_frontend_set_secure(v)
#define HUNMIN_OFFER_HOOK_SHUTDOWN() hunmin_offer_frontend_shutdown()
#else
#define HUNMIN_OFFER_HOOK_SECURE(v) ((void)0)
#define HUNMIN_OFFER_HOOK_SHUTDOWN() ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_OFFER_HOOK_H */
