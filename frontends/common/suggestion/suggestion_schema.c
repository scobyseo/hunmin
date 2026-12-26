/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_schema.c - canonical record renderer, validator and strict parser.
 */
#include "suggestion_schema.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Field names in canonical order (also parsed by tools/suggestion_schema.py). */
const char *const SUGGESTION_FIELD_ORDER[] = {
    "crc", "v", "ki", "seq", "s", "wt", "t", "dt", "sd", "lat", "mv", "sf",
    "fe", "lay", "llay", "mode", "ok", "cause", "eu", "ei", "ep", "ew", "ed",
    "gm", "fm", "fq", "mr", "cx", "ec", "kf", "kr", "kh", "sc", "rk", "on",
    "sid", "shown", "sh", "th", "ph", "fh", "oc"
};
const char *const SUGGESTION_FIELD_ORDER_V2[] = {
    "crc", "v", "ki", "seq", "s", "wt", "t", "dt", "sd", "lat", "mv", "sf",
    "fe", "lay", "llay", "mode", "ok", "cause", "eu", "ei", "ep", "ew", "ed",
    "gm", "fm", "fq", "mr", "cx", "ec", "kf", "kr", "kh", "sc", "rk", "on",
    "sid", "shown", "sh", "th", "ph", "fh", "oc",
    "cl", "co", "ck", "cf", "cv", "mc"
};

static const char *const SF_VALUES[] = {"physical", "onscreen", NULL};
static const char *const FE_VALUES[] = {"tsf", "fcitx5", "ibus", "android", NULL};
static const char *const MODE_VALUES[] = {"hangul", "latin", NULL};
static const char *const OK_VALUES[] = {"completion", "typo", NULL};
static const char *const CAUSE_VALUES[] = {
    "none", "physical-neighbour", "transposition-rollover",
    "rare-key-recall", "omission", "doubling", "onscreen-neighbour",
    "digit-in-word", "space-in-word", "unknown", "insertion", NULL
};
static const char *const EU_VALUES[] = {"none", "key", "syllable", NULL};
static const char *const EP_VALUES[] = {"none", "start", "middle", "late", NULL};
static const char *const OC_VALUES[] = {
    "pending", "kept", "dismissed", "retyped", "backspace-undone",
    "not-chosen", "mode-switched", "unknown", "not-shown", NULL
};
static const char *const CL_VALUES[] = {"hangul", "latin", NULL};
static const char *const CK_VALUES[] = {
    "lexicon", "dictionary", "command", "compound", "ending", "user",
    "mixed", "other", NULL
};
static const char *const MC_VALUES[] = {"none", "hangul", "latin", "unknown", NULL};
static const char *const CV_VALUES[] = {
    HUNMIN_SUGGESTION_CONFIDENCE_FORMULA_V2, NULL
};

static int str_in(const char *s, const char *const *list);

unsigned suggestion_map_guard_bits(unsigned entry_guard, unsigned list_guard) {
    unsigned gm = 0;
    if ((entry_guard & 2u) || (list_guard & 1u)) gm |= 0x0001u;
    if (list_guard & 4u) gm |= 0x0002u;
    return gm;
}

int suggestion_confidence_formula_known(const char *cv) {
    return cv && *cv && strlen(cv) <= 32 && str_in(cv, CV_VALUES);
}

static int str_in(const char *s, const char *const *list) {
    if (!s || !*s) return 0;
    for (int i = 0; list[i]; i++)
        if (strcmp(s, list[i]) == 0) return 1;
    return 0;
}

static int is_hex_lower(const char *s, size_t want) {
    if (!s) return 0;
    size_t n = strlen(s);
    if (want && n != want) return 0;
    if (n == 0) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static int is_allowed(const char *s, size_t max_len) {
    if (!s || !*s) return 0;
    size_t n = strlen(s);
    if (n > max_len) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
              c == '/' || c == '%' || c == '+' || c == '-'))
            return 0;
    }
    return 1;
}

static int is_session(const char *s) {
    if (!s || strlen(s) != 20) return 0;
    for (int i = 0; i < 20; i++) {
        if (i == 4 || i == 7) { if (s[i] != '-') return 0; }
        else if (i == 10) { if (s[i] != 'T') return 0; }
        else if (i == 13 || i == 16) { if (s[i] != ':') return 0; }
        else if (i == 19) { if (s[i] != 'Z') return 0; }
        else if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

static const char *derived_ep(uint32_t ei, uint32_t ew) {
    if (ei == 0) return "start";
    if (ei > 0 && (ew == 0 || ei >= ew - 1)) return "late";
    return "middle";
}

static int validate_core(const hunmin_suggestion_record *r0, int version,
                         int field_count) {
    if (!r0) return -1;
    hunmin_suggestion_record r = *r0;
    /* Required fields must be present. */
    const uint64_t all_bits = (1ull << field_count) - 1ull;
    const uint64_t required = all_bits & ~(SUGGESTION_BIT(SD) | SUGGESTION_BIT(LLAY) |
                                           SUGGESTION_BIT(KH) | SUGGESTION_BIT(PH) |
                                           SUGGESTION_BIT(FH));
    if ((r.present & required) != required) return -1;
    if (r.present & ~all_bits) return -1;
    if ((r.present & SUGGESTION_BIT(SD)) != (r.has_sd ? SUGGESTION_BIT(SD) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(LLAY)) != (r.has_llay ? SUGGESTION_BIT(LLAY) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(KH)) != (r.has_kh ? SUGGESTION_BIT(KH) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(PH)) != (r.has_ph ? SUGGESTION_BIT(PH) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(FH)) != (r.has_fh ? SUGGESTION_BIT(FH) : 0)) return -1;
    if (r.v != version) return -1;
    if (!is_hex_lower(r.crc, 8) || !is_hex_lower(r.ki, 16)) return -1;
    if (!is_session(r.s)) return -1;
    if (r.seq < 1) return -1;
    if (!is_allowed(r.mv, 48) || !is_allowed(r.lay, 31)) return -1;
    if (r.has_llay && !is_allowed(r.llay, 31)) return -1;
    if (!str_in(r.sf, SF_VALUES) || !str_in(r.fe, FE_VALUES) ||
        !str_in(r.mode, MODE_VALUES) || !str_in(r.ok, OK_VALUES) ||
        !str_in(r.cause, CAUSE_VALUES) || !str_in(r.eu, EU_VALUES) ||
        !str_in(r.ep, EP_VALUES) || !str_in(r.oc, OC_VALUES))
        return -1;
    if (r.ei > 255 || r.ew > 255 || r.ed > 255) return -1;
    if (r.gm & ~HUNMIN_SUGGESTION_GM_BITS) return -1;
    if (r.fm & ~0x003Fu) return -1;
    if (!(r.fm & 0x0001u) && r.fq != 0) return -1;
    if (!(r.fm & 0x0004u) && r.cx != 0) return -1;
    if (!(r.fm & 0x0008u) && r.ec != 0) return -1;
    if (!(r.fm & 0x0010u) && r.kf != 0) return -1;
    if (!(r.fm & 0x0002u)) { if (r.mr != 0xFFFFFFFFu) return -1; }
    else if (r.mr > 499) return -1;
    if (!(r.fm & 0x0020u)) { if (r.kr != 0xFFFFFFFFu) return -1; }
    else if (r.kr > 4294967294u) return -1;
    int kh_present = (r.fm & 0x0030u) != 0;
    if (kh_present != (r.has_kh != 0)) return -1;
    if (r.has_kh && !is_hex_lower(r.kh, 32)) return -1;
    if (r.has_ph && !is_hex_lower(r.ph, 32)) return -1;
    if (r.has_fh && !is_hex_lower(r.fh, 32)) return -1;
    if (!is_hex_lower(r.sh, 32) || !is_hex_lower(r.th, 32)) return -1;
    if (r.rk > 7 || r.on < 1 || r.on > 8 || r.rk >= r.on) return -1;
    if (r.shown > 1) return -1;

    if (strcmp(r.ok, "completion") == 0) {
        if (strcmp(r.cause, "none") != 0 || strcmp(r.eu, "none") != 0 ||
            r.ei != 255 || strcmp(r.ep, "none") != 0 || r.ew != 0 || r.ed != 0)
            return -1;
    } else {
        if (strcmp(r.cause, "none") == 0) return -1;
        if (!(r.ed == 1 || r.ed == 2 || r.ed == 255)) return -1;
        int end_ok = (strcmp(r.cause, "omission") == 0 ||
                      strcmp(r.cause, "doubling") == 0);
        if (strcmp(r.eu, "none") == 0) {
            if (r.ei != 255 || r.ew != 0 || strcmp(r.ep, "none") != 0) return -1;
        } else {
            /* §467.1: ei==255 iff eu==none; end position ei==ew allowed only
             * for omission/doubling with ew<=254. */
            if (r.ew == 0 || r.ei > 254 || r.ei > r.ew) return -1;
            if (r.ei == r.ew && (!end_ok || r.ew > 254)) return -1;
            if (strcmp(r.ep, derived_ep(r.ei, r.ew)) != 0) return -1;
        }
        int known = strcmp(r.cause, "unknown") != 0;
        if (known) {
            if (strcmp(r.eu, "none") == 0) return -1;
            if (!(r.ed == 1 || r.ed == 2)) return -1;
        }
        if (strcmp(r.cause, "digit-in-word") == 0 || strcmp(r.cause, "physical-neighbour") == 0 ||
            strcmp(r.cause, "transposition-rollover") == 0 || strcmp(r.cause, "rare-key-recall") == 0 ||
            strcmp(r.cause, "omission") == 0 || strcmp(r.cause, "doubling") == 0 ||
            strcmp(r.cause, "onscreen-neighbour") == 0 ||
            strcmp(r.cause, "insertion") == 0) {
            if (strcmp(r.eu, "key") != 0) return -1;
        }
        if (strcmp(r.cause, "space-in-word") == 0 && strcmp(r.eu, "syllable") != 0)
            return -1;
    }

    const char *oc = r.oc;
    if (strcmp(oc, "not-shown") == 0) {
        if (r.shown != 0 || r.dt != 0 || r.has_sd || r.has_fh) return -1;
    } else if (r.shown == 0) {
        return -1;
    } else if (strcmp(oc, "pending") == 0) {
        if (r.dt != UINT64_MAX || r.has_fh) return -1;
    } else if (strcmp(oc, "kept") == 0) {
        if (r.dt == UINT64_MAX || !r.has_sd || r.has_fh) return -1;
    } else if (strcmp(oc, "dismissed") == 0) {
        if (r.dt == UINT64_MAX || r.has_sd || r.has_fh) return -1;
    } else if (strcmp(oc, "retyped") == 0) {
        if (r.dt == UINT64_MAX || r.has_sd || !r.has_fh) return -1;
        if (strcmp(r.fh, r.th) == 0) return -1;
    } else if (strcmp(oc, "backspace-undone") == 0) {
        if (r.dt == UINT64_MAX || !r.has_sd) return -1;
    } else if (strcmp(oc, "not-chosen") == 0) {
        if (r.dt == UINT64_MAX || r.has_sd || r.has_fh) return -1;
    } else if (strcmp(oc, "mode-switched") == 0) {
        if (r.dt == UINT64_MAX || r.has_fh) return -1;
    } else if (strcmp(oc, "unknown") == 0) {
        if (r.has_fh) return -1;
    } else {
        return -1;
    }
    return 0;
}

int suggestion_validate_record(const hunmin_suggestion_record *r) {
    return validate_core(r, HUNMIN_SUGGESTION_SCHEMA_VERSION,
                         HUNMIN_SUGGESTION_FIELD_COUNT);
}

int suggestion_validate_record_v2(const hunmin_suggestion_record_v2 *r0) {
    if (!r0) return -1;
    hunmin_suggestion_record_v2 r = *r0;
    if (validate_core(&r.v1, HUNMIN_SUGGESTION_SCHEMA_VERSION_V2,
                      HUNMIN_SUGGESTION_FIELD_COUNT_V2) != 0)
        return -1;
    if (!is_allowed(r.cl, 15) || !str_in(r.cl, CL_VALUES)) return -1;
    if (r.co > 1) return -1;
    if (!is_allowed(r.ck, 23) || !str_in(r.ck, CK_VALUES)) return -1;
    if (!is_allowed(r.cv, 32) || !suggestion_confidence_formula_known(r.cv))
        return -1;
    if (!is_allowed(r.mc, 15) || !str_in(r.mc, MC_VALUES)) return -1;
    if (strcmp(r.v1.mode, "latin") == 0) {
        /* llay is required in Latin rounds and must name a distinct Latin
         * layout id (never a duplicate of lay). */
        if (!r.v1.has_llay || !r.v1.llay[0] ||
            strcmp(r.v1.llay, r.v1.lay) == 0)
            return -1;
    }
    int expected_co = strcmp(r.cl, r.v1.mode) != 0 ? 1 : 0;
    if ((int)r.co != expected_co) return -1;
    if (r.v1.shown == 1) {
        if (r.cf > 100) return -1;
    } else {
        if (r.cf != 255) return -1;
    }
    const char *oc = r.v1.oc;
    if (strcmp(oc, "pending") == 0) {
        if (strcmp(r.mc, "none") != 0) return -1;
    } else if (strcmp(oc, "kept") == 0) {
        const char *want = r.co ? r.cl : "none";
        if (strcmp(r.mc, want) != 0) return -1;
    } else if (strcmp(oc, "backspace-undone") == 0 ||
               strcmp(oc, "dismissed") == 0 || strcmp(oc, "retyped") == 0 ||
               strcmp(oc, "not-chosen") == 0 || strcmp(oc, "not-shown") == 0) {
        if (strcmp(r.mc, "none") != 0) return -1;
    } else if (strcmp(oc, "mode-switched") == 0) {
        if (strcmp(r.mc, "hangul") != 0 && strcmp(r.mc, "latin") != 0 &&
            strcmp(r.mc, "unknown") != 0)
            return -1;
    } else if (strcmp(oc, "unknown") == 0) {
        if (strcmp(r.mc, "none") != 0 && strcmp(r.mc, "unknown") != 0)
            return -1;
    } else {
        return -1;
    }
    if (strcmp(r.v1.mode, "latin") == 0 && strcmp(r.v1.ok, "typo") == 0) {
        /* digit-in-word/space-in-word/eu=syllable stay Korean dubeolsik
         * word-split cases and are not emitted for Latin corrections. */
        if (strcmp(r.v1.cause, "digit-in-word") == 0 ||
            strcmp(r.v1.cause, "space-in-word") == 0 ||
            strcmp(r.v1.eu, "syllable") == 0)
            return -1;
    }
    if (strcmp(r.ck, "mixed") == 0) {
        /* FE25 2026-12-26 (#339): mixed stem+particle correlations. */
        if (strcmp(r.v1.mode, "latin") != 0) return -1;
        if (strcmp(r.cl, "latin") != 0) return -1;
        if (r.co != 0) return -1;
        if (strcmp(r.v1.ok, "completion") != 0) return -1;
        if (strcmp(r.v1.cause, "none") != 0 ||
            strcmp(r.v1.eu, "none") != 0 || r.v1.ei != 255 ||
            strcmp(r.v1.ep, "none") != 0 || r.v1.ew != 0 || r.v1.ed != 0)
            return -1;
        if (strcmp(r.v1.oc, "mode-switched") == 0) {
            if (strcmp(r.mc, "hangul") != 0 && strcmp(r.mc, "latin") != 0 &&
                strcmp(r.mc, "unknown") != 0)
                return -1;
        } else if (strcmp(r.v1.oc, "unknown") == 0) {
            if (strcmp(r.mc, "none") != 0 && strcmp(r.mc, "unknown") != 0)
                return -1;
        } else if (strcmp(r.mc, "none") != 0) {
            return -1;
        }
    }
    return 0;
}

static int render_impl(const hunmin_suggestion_record_v2 *r, int version,
                       char *out, size_t cap) {
    if (!r || !out || cap == 0) return -1;
    if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION) {
        if (suggestion_validate_record(&r->v1) != 0) return -1;
    } else if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2) {
        if (suggestion_validate_record_v2(r) != 0) return -1;
    } else {
        return -1;
    }
    const char *const *order = version == 2 ? SUGGESTION_FIELD_ORDER_V2
                                            : SUGGESTION_FIELD_ORDER;
    int count = version == 2 ? HUNMIN_SUGGESTION_FIELD_COUNT_V2
                             : HUNMIN_SUGGESTION_FIELD_COUNT;
    char body[2048];
    size_t used = 0;
    int first = 1;
#define APPEND(...)                                                              \
    do {                                                                          \
        int n_ = snprintf(body + used, sizeof body - used, __VA_ARGS__);          \
        if (n_ < 0 || (size_t)n_ >= sizeof body - used) return -1;                \
        used += (size_t)n_;                                                       \
    } while (0)
    for (int i = 1; i < count; i++) {
        const char *name = order[i];
        if (i == SUGGESTION_F_SD && !r->v1.has_sd) continue;
        if (i == SUGGESTION_F_LLAY && !r->v1.has_llay) continue;
        if (i == SUGGESTION_F_KH && !r->v1.has_kh) continue;
        if (i == SUGGESTION_F_PH && !r->v1.has_ph) continue;
        if (i == SUGGESTION_F_FH && !r->v1.has_fh) continue;
        APPEND("%s\"%s\":", first ? "" : ",", name);
        first = 0;
        switch (i) {
        case SUGGESTION_F_V: APPEND("%u", (unsigned)r->v1.v); break;
        case SUGGESTION_F_SEQ: APPEND("%llu", (unsigned long long)r->v1.seq); break;
        case SUGGESTION_F_WT: APPEND("%llu", (unsigned long long)r->v1.wt); break;
        case SUGGESTION_F_T: APPEND("%llu", (unsigned long long)r->v1.t); break;
        case SUGGESTION_F_DT: APPEND("%llu", (unsigned long long)r->v1.dt); break;
        case SUGGESTION_F_SD: APPEND("%llu", (unsigned long long)r->v1.sd); break;
        case SUGGESTION_F_LAT: APPEND("%llu", (unsigned long long)r->v1.lat); break;
        case SUGGESTION_F_EI: APPEND("%u", (unsigned)r->v1.ei); break;
        case SUGGESTION_F_EW: APPEND("%u", (unsigned)r->v1.ew); break;
        case SUGGESTION_F_ED: APPEND("%u", (unsigned)r->v1.ed); break;
        case SUGGESTION_F_GM: APPEND("%u", (unsigned)r->v1.gm); break;
        case SUGGESTION_F_FM: APPEND("%u", (unsigned)r->v1.fm); break;
        case SUGGESTION_F_FQ: APPEND("%d", (int)r->v1.fq); break;
        case SUGGESTION_F_MR: APPEND("%u", (unsigned)r->v1.mr); break;
        case SUGGESTION_F_CX: APPEND("%d", (int)r->v1.cx); break;
        case SUGGESTION_F_EC: APPEND("%u", (unsigned)r->v1.ec); break;
        case SUGGESTION_F_KF: APPEND("%d", (int)r->v1.kf); break;
        case SUGGESTION_F_KR: APPEND("%u", (unsigned)r->v1.kr); break;
        case SUGGESTION_F_SC: APPEND("%d", (int)r->v1.sc); break;
        case SUGGESTION_F_RK: APPEND("%u", (unsigned)r->v1.rk); break;
        case SUGGESTION_F_ON: APPEND("%u", (unsigned)r->v1.on); break;
        case SUGGESTION_F_SID: APPEND("%llu", (unsigned long long)r->v1.sid); break;
        case SUGGESTION_F_SHOWN: APPEND("%u", (unsigned)r->v1.shown); break;
        case SUGGESTION_F_KI: APPEND("\"%s\"", r->v1.ki); break;
        case SUGGESTION_F_S: APPEND("\"%s\"", r->v1.s); break;
        case SUGGESTION_F_MV: APPEND("\"%s\"", r->v1.mv); break;
        case SUGGESTION_F_SF: APPEND("\"%s\"", r->v1.sf); break;
        case SUGGESTION_F_FE: APPEND("\"%s\"", r->v1.fe); break;
        case SUGGESTION_F_LAY: APPEND("\"%s\"", r->v1.lay); break;
        case SUGGESTION_F_LLAY: APPEND("\"%s\"", r->v1.llay); break;
        case SUGGESTION_F_MODE: APPEND("\"%s\"", r->v1.mode); break;
        case SUGGESTION_F_OK: APPEND("\"%s\"", r->v1.ok); break;
        case SUGGESTION_F_CAUSE: APPEND("\"%s\"", r->v1.cause); break;
        case SUGGESTION_F_EU: APPEND("\"%s\"", r->v1.eu); break;
        case SUGGESTION_F_EP: APPEND("\"%s\"", r->v1.ep); break;
        case SUGGESTION_F_KH: APPEND("\"%s\"", r->v1.kh); break;
        case SUGGESTION_F_SH: APPEND("\"%s\"", r->v1.sh); break;
        case SUGGESTION_F_TH: APPEND("\"%s\"", r->v1.th); break;
        case SUGGESTION_F_PH: APPEND("\"%s\"", r->v1.ph); break;
        case SUGGESTION_F_FH: APPEND("\"%s\"", r->v1.fh); break;
        case SUGGESTION_F_OC: APPEND("\"%s\"", r->v1.oc); break;
        case SUGGESTION_F_CL: APPEND("\"%s\"", r->cl); break;
        case SUGGESTION_F_CO: APPEND("%u", (unsigned)r->co); break;
        case SUGGESTION_F_CK: APPEND("\"%s\"", r->ck); break;
        case SUGGESTION_F_CF: APPEND("%u", (unsigned)r->cf); break;
        case SUGGESTION_F_CV: APPEND("\"%s\"", r->cv); break;
        case SUGGESTION_F_MC: APPEND("\"%s\"", r->mc); break;
        default: return -1;
        }
    }
#undef APPEND
    char tail[2100];
    int tn = snprintf(tail, sizeof tail, ",%s}", body);
    if (tn < 0 || (size_t)tn >= sizeof tail) return -1;
    uint32_t crc = suggestion_crc32(tail, (size_t)tn);
    int n = snprintf(out, cap, "{\"crc\":\"%08x\"%s", (unsigned)crc, tail);
    if (n < 0 || (size_t)n >= cap) return -1;
    if ((size_t)n > HUNMIN_SUGGESTION_MAX_LINE) return -1;
    return 0;
}

int suggestion_render_record(const hunmin_suggestion_record *r, char *out, size_t cap) {
    if (!r) return -1;
    hunmin_suggestion_record_v2 tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.v1 = *r;
    return render_impl(&tmp, HUNMIN_SUGGESTION_SCHEMA_VERSION, out, cap);
}

int suggestion_render_record_v2(const hunmin_suggestion_record_v2 *r, char *out,
                                size_t cap) {
    return render_impl(r, HUNMIN_SUGGESTION_SCHEMA_VERSION_V2, out, cap);
}

int suggestion_render_record_any(const hunmin_suggestion_record_v2 *r, char *out,
                                 size_t cap) {
    if (!r) return -1;
    if (r->v1.v == HUNMIN_SUGGESTION_SCHEMA_VERSION)
        return render_impl(r, HUNMIN_SUGGESTION_SCHEMA_VERSION, out, cap);
    if (r->v1.v == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2)
        return render_impl(r, HUNMIN_SUGGESTION_SCHEMA_VERSION_V2, out, cap);
    return -1;
}

/* --- strict canonical parser -------------------------------------------- */
static int field_index(const char *name, size_t len) {
    for (int i = 0; i < HUNMIN_SUGGESTION_FIELD_COUNT_V2; i++) {
        if (strlen(SUGGESTION_FIELD_ORDER_V2[i]) == len &&
            memcmp(SUGGESTION_FIELD_ORDER_V2[i], name, len) == 0)
            return i;
    }
    return -1;
}

static int parse_uint64_token(const char *tok, size_t len, uint64_t *out) {
    if (len == 0) return -1;
    if (len > 1 && tok[0] == '0') return -1;
    uint64_t v = 0;
    for (size_t i = 0; i < len; i++) {
        if (tok[i] < '0' || tok[i] > '9') return -1;
        unsigned d = (unsigned)(tok[i] - '0');
        if (v > (UINT64_MAX - d) / 10ull) return -1;
        v = v * 10ull + d;
    }
    *out = v;
    return 0;
}

static int parse_int32_token(const char *tok, size_t len, int32_t *out) {
    int neg = 0;
    if (len > 0 && tok[0] == '-') {
        neg = 1;
        tok++;
        len--;
        if (len == 0) return -1;
    }
    if (len > 1 && tok[0] == '0') return -1;
    uint64_t mag;
    if (parse_uint64_token(tok, len, &mag) != 0) return -1;
    if (neg) {
        if (mag > 2147483648ull) return -1;
        *out = (int32_t)(-(int64_t)mag);
    } else {
        if (mag > 2147483647ull) return -1;
        *out = (int32_t)mag;
    }
    return 0;
}

static int assign_string(hunmin_suggestion_record_v2 *r, int idx, const char *val,
                         size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)val[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
              c == '/' || c == '%' || c == '+' || c == '-'))
            return -1;
    }
    switch (idx) {
    case SUGGESTION_F_CRC: if (len != 8) return -1; memcpy(r->v1.crc, val, len); r->v1.crc[len] = 0; break;
    case SUGGESTION_F_KI: if (len != 16) return -1; memcpy(r->v1.ki, val, len); r->v1.ki[len] = 0; break;
    case SUGGESTION_F_S: if (len != 20) return -1; memcpy(r->v1.s, val, len); r->v1.s[len] = 0; break;
    case SUGGESTION_F_MV: if (len < 1 || len > 48) return -1; memcpy(r->v1.mv, val, len); r->v1.mv[len] = 0; break;
    case SUGGESTION_F_SF: if (len > 15) return -1; memcpy(r->v1.sf, val, len); r->v1.sf[len] = 0; break;
    case SUGGESTION_F_FE: if (len > 15) return -1; memcpy(r->v1.fe, val, len); r->v1.fe[len] = 0; break;
    case SUGGESTION_F_LAY: if (len < 1 || len > 31) return -1; memcpy(r->v1.lay, val, len); r->v1.lay[len] = 0; break;
    case SUGGESTION_F_LLAY: if (len < 1 || len > 31) return -1; memcpy(r->v1.llay, val, len); r->v1.llay[len] = 0; r->v1.has_llay = 1; break;
    case SUGGESTION_F_MODE: if (len > 15) return -1; memcpy(r->v1.mode, val, len); r->v1.mode[len] = 0; break;
    case SUGGESTION_F_OK: if (len > 15) return -1; memcpy(r->v1.ok, val, len); r->v1.ok[len] = 0; break;
    case SUGGESTION_F_CAUSE: if (len > 31) return -1; memcpy(r->v1.cause, val, len); r->v1.cause[len] = 0; break;
    case SUGGESTION_F_EU: if (len > 15) return -1; memcpy(r->v1.eu, val, len); r->v1.eu[len] = 0; break;
    case SUGGESTION_F_EP: if (len > 15) return -1; memcpy(r->v1.ep, val, len); r->v1.ep[len] = 0; break;
    case SUGGESTION_F_KH: if (len != 32) return -1; memcpy(r->v1.kh, val, len); r->v1.kh[len] = 0; r->v1.has_kh = 1; break;
    case SUGGESTION_F_SH: if (len != 32) return -1; memcpy(r->v1.sh, val, len); r->v1.sh[len] = 0; break;
    case SUGGESTION_F_TH: if (len != 32) return -1; memcpy(r->v1.th, val, len); r->v1.th[len] = 0; break;
    case SUGGESTION_F_PH: if (len != 32) return -1; memcpy(r->v1.ph, val, len); r->v1.ph[len] = 0; r->v1.has_ph = 1; break;
    case SUGGESTION_F_FH: if (len != 32) return -1; memcpy(r->v1.fh, val, len); r->v1.fh[len] = 0; r->v1.has_fh = 1; break;
    case SUGGESTION_F_OC: if (len > 23) return -1; memcpy(r->v1.oc, val, len); r->v1.oc[len] = 0; break;
    case SUGGESTION_F_CL: if (len < 1 || len > 15) return -1; memcpy(r->cl, val, len); r->cl[len] = 0; break;
    case SUGGESTION_F_CK: if (len < 1 || len > 23) return -1; memcpy(r->ck, val, len); r->ck[len] = 0; break;
    case SUGGESTION_F_CV: if (len < 1 || len > 32) return -1; memcpy(r->cv, val, len); r->cv[len] = 0; break;
    case SUGGESTION_F_MC: if (len < 1 || len > 15) return -1; memcpy(r->mc, val, len); r->mc[len] = 0; break;
    default: return -1;
    }
    return 0;
}

static int assign_number(hunmin_suggestion_record_v2 *r, int idx, const char *tok,
                         size_t len) {
    if (idx == SUGGESTION_F_FQ || idx == SUGGESTION_F_CX ||
        idx == SUGGESTION_F_KF || idx == SUGGESTION_F_SC) {
        int32_t v;
        if (parse_int32_token(tok, len, &v) != 0) return -1;
        if (idx == SUGGESTION_F_FQ) r->v1.fq = v;
        else if (idx == SUGGESTION_F_CX) r->v1.cx = v;
        else if (idx == SUGGESTION_F_KF) r->v1.kf = v;
        else r->v1.sc = v;
        return 0;
    }
    if (len > 0 && (tok[0] == '-' || tok[0] == '+')) return -1;
    uint64_t v;
    if (parse_uint64_token(tok, len, &v) != 0) return -1;
    switch (idx) {
    case SUGGESTION_F_V: if (v > 65535) return -1; r->v1.v = (uint16_t)v; break;
    case SUGGESTION_F_SEQ: r->v1.seq = v; break;
    case SUGGESTION_F_WT: r->v1.wt = v; break;
    case SUGGESTION_F_T: r->v1.t = v; break;
    case SUGGESTION_F_DT: r->v1.dt = v; break;
    case SUGGESTION_F_SD: r->v1.sd = v; r->v1.has_sd = 1; break;
    case SUGGESTION_F_LAT: r->v1.lat = v; break;
    case SUGGESTION_F_EI: if (v > 65535) return -1; r->v1.ei = (uint16_t)v; break;
    case SUGGESTION_F_EW: if (v > 65535) return -1; r->v1.ew = (uint16_t)v; break;
    case SUGGESTION_F_ED: if (v > 65535) return -1; r->v1.ed = (uint16_t)v; break;
    case SUGGESTION_F_GM: if (v > 65535) return -1; r->v1.gm = (uint16_t)v; break;
    case SUGGESTION_F_FM: if (v > 65535) return -1; r->v1.fm = (uint16_t)v; break;
    case SUGGESTION_F_MR: if (v > UINT32_MAX) return -1; r->v1.mr = (uint32_t)v; break;
    case SUGGESTION_F_EC: if (v > UINT32_MAX) return -1; r->v1.ec = (uint32_t)v; break;
    case SUGGESTION_F_KR: if (v > UINT32_MAX) return -1; r->v1.kr = (uint32_t)v; break;
    case SUGGESTION_F_RK: if (v > 255) return -1; r->v1.rk = (uint8_t)v; break;
    case SUGGESTION_F_ON: if (v > 255) return -1; r->v1.on = (uint8_t)v; break;
    case SUGGESTION_F_SID: r->v1.sid = v; break;
    case SUGGESTION_F_SHOWN: if (v > 1) return -1; r->v1.shown = (uint8_t)v; break;
    case SUGGESTION_F_CO: if (v > 1) return -1; r->co = (uint8_t)v; break;
    case SUGGESTION_F_CF: if (v > 255) return -1; r->cf = (uint8_t)v; break;
    default: return -1;
    }
    return 0;
}

static int is_numeric_index(int idx) {
    switch (idx) {
    case SUGGESTION_F_V: case SUGGESTION_F_SEQ: case SUGGESTION_F_WT:
    case SUGGESTION_F_T: case SUGGESTION_F_DT: case SUGGESTION_F_SD:
    case SUGGESTION_F_LAT: case SUGGESTION_F_EI: case SUGGESTION_F_EW:
    case SUGGESTION_F_ED: case SUGGESTION_F_GM: case SUGGESTION_F_FM:
    case SUGGESTION_F_FQ: case SUGGESTION_F_MR: case SUGGESTION_F_CX:
    case SUGGESTION_F_EC: case SUGGESTION_F_KF: case SUGGESTION_F_KR:
    case SUGGESTION_F_SC: case SUGGESTION_F_RK: case SUGGESTION_F_ON:
    case SUGGESTION_F_SID: case SUGGESTION_F_SHOWN:
    case SUGGESTION_F_CO: case SUGGESTION_F_CF:
        return 1;
    default:
        return 0;
    }
}

static int parse_impl(const char *line, size_t len, hunmin_suggestion_record_v2 *out,
                      int require_version) {
    if (!line || !out) return -1;
    while (len > 0 && line[len - 1] == ' ') len--;
    if (len < 2 || len > HUNMIN_SUGGESTION_MAX_LINE || line[0] != '{' ||
        line[len - 1] != '}')
        return -1;
    memset(out, 0, sizeof *out);
    size_t pos = 1;
    int last_idx = -1;
    const char *crc_tail = NULL;
    int saw_crc = 0;
    while (pos < len - 1) {
        /* name */
        if (line[pos] != '"') return -1;
        pos++;
        size_t name_start = pos;
        while (pos < len - 1 && line[pos] != '"') pos++;
        if (pos >= len - 1) return -1;
        size_t name_len = pos - name_start;
        int idx = field_index(line + name_start, name_len);
        if (idx < 0 || idx <= last_idx) return -1;
        if ((out->v1.present & (1ull << idx)) != 0) return -1;
        last_idx = idx;
        pos++;
        if (pos >= len - 1 || line[pos] != ':') return -1;
        pos++;
        if (idx == SUGGESTION_F_CRC) saw_crc = 1;
        if (pos >= len - 1) return -1;
        if (is_numeric_index(idx)) {
            size_t start = pos;
            while (pos < len - 1 && line[pos] != ',' && line[pos] != '}') pos++;
            if (assign_number(out, idx, line + start, pos - start) != 0) return -1;
        } else {
            if (line[pos] != '"') return -1;
            pos++;
            size_t start = pos;
            while (pos < len - 1 && line[pos] != '"') pos++;
            if (pos >= len - 1) return -1;
            if (assign_string(out, idx, line + start, pos - start) != 0) return -1;
            pos++;
        }
        out->v1.present |= (1ull << idx);
        if (pos < len - 1) {
            if (line[pos] != ',') return -1;
            if (idx == SUGGESTION_F_CRC) crc_tail = line + pos;
            pos++;
        } else {
            if (idx == SUGGESTION_F_CRC) crc_tail = line + len - 1;
        }
    }
    if (!saw_crc || !crc_tail) return -1;
    int version = out->v1.v;
    if (require_version && version != require_version) return -1;
    if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION) {
        if (out->v1.present & ~((1ull << HUNMIN_SUGGESTION_FIELD_COUNT) - 1ull))
            return -1;
        if (suggestion_validate_record(&out->v1) != 0) return -1;
    } else if (version == HUNMIN_SUGGESTION_SCHEMA_VERSION_V2) {
        if (suggestion_validate_record_v2(out) != 0) return -1;
    } else {
        return -1;
    }
    const char *end = line + len;
    uint32_t want = suggestion_crc32(crc_tail, (size_t)(end - crc_tail));
    char crc_hex[9];
    snprintf(crc_hex, sizeof crc_hex, "%08x", (unsigned)want);
    if (strcmp(out->v1.crc, crc_hex) != 0) return -1;
    /* Round-trip canonical bytes for the record's own version. */
    char rebuilt[HUNMIN_SUGGESTION_MAX_LINE + 1];
    if (render_impl(out, version, rebuilt, sizeof rebuilt) != 0) return -1;
    if (strlen(rebuilt) != len || memcmp(rebuilt, line, len) != 0) return -1;
    return 0;
}

int suggestion_parse_record(const char *line, size_t len, hunmin_suggestion_record *out) {
    if (!out) return -1;
    hunmin_suggestion_record_v2 tmp;
    if (parse_impl(line, len, &tmp, HUNMIN_SUGGESTION_SCHEMA_VERSION) != 0)
        return -1;
    *out = tmp.v1;
    return 0;
}

int suggestion_parse_record_v2(const char *line, size_t len,
                               hunmin_suggestion_record_v2 *out) {
    return parse_impl(line, len, out, HUNMIN_SUGGESTION_SCHEMA_VERSION_V2);
}

int suggestion_parse_record_any(const char *line, size_t len,
                                hunmin_suggestion_record_v2 *out) {
    return parse_impl(line, len, out, 0);
}

void suggestion_hash_word(const uint8_t key[32], const char *word_utf8, char out[33]) {
    uint8_t d[16];
    suggestion_hmac16(key, "suggestion1:word", word_utf8 ? word_utf8 : "",
                 word_utf8 ? strlen(word_utf8) : 0, d);
    suggestion_hex_lower(d, 16, out);
}

void suggestion_hash_prefix(const uint8_t key[32], const char *word_utf8, char out[33]) {
    uint8_t d[16];
    suggestion_hmac16(key, "suggestion1:prefix", word_utf8 ? word_utf8 : "",
                 word_utf8 ? strlen(word_utf8) : 0, d);
    suggestion_hex_lower(d, 16, out);
}

void suggestion_hash_key(const uint8_t key[32], const char *layout, uint16_t code,
                    char out[33]) {
    uint8_t payload[256];
    size_t llen = layout ? strlen(layout) : 0;
    if (llen > sizeof payload - 3) llen = sizeof payload - 3;
    if (llen) memcpy(payload, layout, llen);
    payload[llen] = 0;
    payload[llen + 1] = (uint8_t)(code & 0xFF);
    payload[llen + 2] = (uint8_t)(code >> 8);
    uint8_t d[16];
    suggestion_hmac16(key, "suggestion1:key", payload, llen + 3, d);
    suggestion_hex_lower(d, 16, out);
    suggestion_secure_zero(payload, sizeof payload);
}

void suggestion_hash_layout(const uint8_t key[32], const char *layout,
                       uint8_t out8[8]) {
    uint8_t d[16];
    suggestion_hmac16(key, "suggestion1:layout", layout ? layout : "",
                 layout ? strlen(layout) : 0, d);
    memcpy(out8, d, 8);
}

void suggestion_hash_model(const uint8_t key[32], const char *model, uint8_t out8[8]) {
    uint8_t d[16];
    suggestion_hmac16(key, "suggestion1:model", model ? model : "",
                 model ? strlen(model) : 0, d);
    memcpy(out8, d, 8);
}

void suggestion_key_id(const uint8_t key[32], uint8_t out8[8]) {
    uint8_t d[16];
    suggestion_hmac16(key, "suggestion1:key-id", "", 0, d);
    memcpy(out8, d, 8);
}

void suggestion_key_id_hex(const uint8_t key[32], char out[17]) {
    uint8_t d[8];
    suggestion_key_id(key, d);
    suggestion_hex_lower(d, 8, out);
}
