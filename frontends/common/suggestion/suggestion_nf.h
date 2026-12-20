/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_nf.h - the single C hash normal form NF for FE25 word payloads
 * (docs/DESIGN-SUGGESTION-RECORD.md §467.1). Not a public ABI symbol.
 */
#ifndef HUNMIN_SUGGESTION_NF_H
#define HUNMIN_SUGGESTION_NF_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Compose complete modern L+V(+T) conjoining jamo to precomposed Hangul
 * syllables (NFC for Hangul); incomplete/archaic/compatibility jamo, fillers,
 * non-Hangul and malformed bytes are copied unchanged. Never decomposes;
 * idempotent; output is never longer than input with modern jamo, so
 * cap = strlen(in) + 1 always fits. Returns output bytes or -1 when in/out is
 * NULL, cap is 0, or cap is too small. Mirrors hunmin_text_precompose. */
int suggestion_nf(const char *in, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_SUGGESTION_NF_H */
