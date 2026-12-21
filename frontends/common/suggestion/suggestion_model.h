/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_model.h - base candidate model version helper shared by the C
 * frontends and the engine sink adapter (FE25-INGEST-SINK / #468).
 */
#ifndef HUNMIN_SUGGESTION_MODEL_H
#define HUNMIN_SUGGESTION_MODEL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Derive the base candidate model version from the presentation string
 * `hunmin_buffered_preedit_candidate_model_version` returns:
 *   - strip a trailing "/none"
 *   - else strip from the last "/fe25-personal/" followed by non-empty
 *     allowed schema ASCII
 * The result must be 1..48 allowed schema ASCII bytes. Idempotent on an
 * already-base string. Returns 1 when `out` holds a valid base, 0 invalid. */
int hunmin_suggestion_base_model_version(const char *candidate_model_version,
                                         char out[49]);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_MODEL_H */
