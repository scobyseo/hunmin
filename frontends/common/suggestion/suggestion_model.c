/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_model.c - base candidate model version derivation (FE25-INGEST-SINK).
 */
#include "suggestion_model.h"

#include <string.h>

static int schema_allowed(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
           c == '/' || c == '%' || c == '+' || c == '-';
}

static int valid_base(const char *s, size_t n) {
    if (n < 1 || n > 48) return 0;
    for (size_t i = 0; i < n; i++)
        if (!schema_allowed(s[i])) return 0;
    return 1;
}

int hunmin_suggestion_base_model_version(const char *candidate_model_version,
                                         char out[49]) {
    if (!out) return 0;
    out[0] = '\0';
    if (!candidate_model_version || !*candidate_model_version) return 0;
    size_t n = strlen(candidate_model_version);
    if (n > 192) return 0;
    const char *end = candidate_model_version + n;
    size_t cut = n;
    if (n >= 5 && memcmp(end - 5, "/none", 5) == 0) {
        cut = n - 5;
    } else {
        const char *tag = "/fe25-personal/";
        const size_t taglen = strlen(tag);
        const char *last = NULL;
        for (const char *p = candidate_model_version;
             p + taglen <= end; p++) {
            if (memcmp(p, tag, taglen) == 0) last = p;
        }
        if (last) {
            const char *schema = last + taglen;
            size_t slen = (size_t)(end - schema);
            if (slen == 0 || !valid_base(schema, slen)) return 0;
            cut = (size_t)(last - candidate_model_version);
        }
    }
    if (!valid_base(candidate_model_version, cut)) return 0;
    memcpy(out, candidate_model_version, cut);
    out[cut] = '\0';
    return 1;
}
