/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate_confidence.h - provisional #308 trial relative-confidence
 * presentation shared by the C/C++ candidate surfaces (TSF and the shared
 * Linux frontend). This is a display helper, not model scoring and not a
 * calibrated probability; Kotlin carries the mirror in CandidateConfidence.
 *
 * Definition (docs/DESIGN-AUTOSWITCH-CANDIDATES.md §4.4, FE25 v2 `cv`):
 *   formula = relative-shown-softmax-v2
 *   sc_i = round_half_away_from_zero(score_i * 1000000) saturated int32
 *   p_i  = exp((sc_i - max sc) / 1000000) / sum_j exp((sc_j - max sc) / 1000000)
 *   pct_i = round_half_away_from_zero(p_i * 100), clamped 0..100
 * With a single shown candidate the percentage is 100; 0 shown is unavailable.
 * Percentages are relative among the shown candidates only and may not sum to
 * exactly 100.
 */
#ifndef HUNMIN_CANDIDATE_CONFIDENCE_H
#define HUNMIN_CANDIDATE_CONFIDENCE_H

#include <math.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_CANDIDATE_CONFIDENCE_FORMULA "relative-shown-softmax-v2"

/* Same scalar as FE25 `sc`: round half away from zero, saturated int32.
 * Non-finite input maps to 0 (callers fail closed before display). */
static inline int32_t hunmin_candidate_score_to_sc(double score) {
    if (!(score == score) || score > 1e308 || score < -1e308) return 0;
    double x = score * 1000000.0;
    if (x >= 2147483646.5) return INT32_MAX;
    if (x <= -2147483647.5) return INT32_MIN;
    double r = x >= 0.0 ? floor(x + 0.5) : ceil(x - 0.5);
    return (int32_t)r;
}

/* Relative shown-candidate confidence from already-quantised FE25 `sc`
 * values. n must be 1..8; n==1 yields 100. Returns 1 and fills out_pct,
 * or 0 when no percentage should be shown (n == 0 or n > 8). */
static inline int hunmin_candidate_relative_confidence_sc(const int32_t *sc,
                                                          int n, int *out_pct) {
    if (!sc || !out_pct || n < 1 || n > 8) return 0;
    if (n == 1) {
        out_pct[0] = 100;
        return 1;
    }
    int32_t mx = sc[0];
    for (int i = 1; i < n; i++)
        if (sc[i] > mx) mx = sc[i];
    double sum = 0.0;
    for (int i = 0; i < n; i++) {
        int64_t d = (int64_t)sc[i] - (int64_t)mx;
        sum += exp((double)d / 1000000.0);
    }
    if (!(sum > 0.0) || !(sum <= 1e308)) return 0;
    for (int i = 0; i < n; i++) {
        int64_t d = (int64_t)sc[i] - (int64_t)mx;
        double e = exp((double)d / 1000000.0);
        double p = e / sum;
        double r = floor(p * 100.0 + 0.5);
        int pct = (int)r;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        out_pct[i] = pct;
    }
    return 1;
}

/* Convenience wrapper over engine score doubles: converts every score with
 * the same FE25 scalar first, failing closed on non-finite input or n outside
 * 1..8. */
static inline int hunmin_candidate_relative_confidence(const double *scores,
                                                       int n, int *out_pct) {
    if (!scores || !out_pct || n < 1 || n > 8) return 0;
    int32_t sc[8];
    for (int i = 0; i < n; i++) {
        if (!isfinite(scores[i])) return 0;
        sc[i] = hunmin_candidate_score_to_sc(scores[i]);
    }
    return hunmin_candidate_relative_confidence_sc(sc, n, out_pct);
}

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_CANDIDATE_CONFIDENCE_H */
