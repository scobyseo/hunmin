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

unsigned suggestion_map_guard_bits(unsigned entry_guard, unsigned list_guard) {
    unsigned gm = 0;
    if ((entry_guard & 2u) || (list_guard & 1u)) gm |= 0x0001u;
    if (list_guard & 4u) gm |= 0x0002u;
    return gm;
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

int suggestion_validate_record(const hunmin_suggestion_record *r0) {
    if (!r0) return -1;
    hunmin_suggestion_record r = *r0;
    /* Required fields must be present. */
    const uint64_t all_bits = (1ull << HUNMIN_SUGGESTION_FIELD_COUNT) - 1ull;
    const uint64_t required = all_bits & ~(SUGGESTION_BIT(SD) | SUGGESTION_BIT(LLAY) |
                                           SUGGESTION_BIT(KH) | SUGGESTION_BIT(PH) |
                                           SUGGESTION_BIT(FH));
    if ((r.present & required) != required) return -1;
    if ((r.present & SUGGESTION_BIT(SD)) != (r.has_sd ? SUGGESTION_BIT(SD) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(LLAY)) != (r.has_llay ? SUGGESTION_BIT(LLAY) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(KH)) != (r.has_kh ? SUGGESTION_BIT(KH) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(PH)) != (r.has_ph ? SUGGESTION_BIT(PH) : 0)) return -1;
    if ((r.present & SUGGESTION_BIT(FH)) != (r.has_fh ? SUGGESTION_BIT(FH) : 0)) return -1;
    if (r.v != HUNMIN_SUGGESTION_SCHEMA_VERSION) return -1;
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

int suggestion_render_record(const hunmin_suggestion_record *r, char *out, size_t cap) {
    if (!r || !out || cap == 0) return -1;
    if (suggestion_validate_record(r) != 0) return -1;
    char body[2048];
    size_t used = 0;
    int first = 1;
#define APPEND(...)                                                              \
    do {                                                                          \
        int n_ = snprintf(body + used, sizeof body - used, __VA_ARGS__);          \
        if (n_ < 0 || (size_t)n_ >= sizeof body - used) return -1;                \
        used += (size_t)n_;                                                       \
    } while (0)
    for (int i = 1; i < HUNMIN_SUGGESTION_FIELD_COUNT; i++) {
        const char *name = SUGGESTION_FIELD_ORDER[i];
        if (i == SUGGESTION_F_SD && !r->has_sd) continue;
        if (i == SUGGESTION_F_LLAY && !r->has_llay) continue;
        if (i == SUGGESTION_F_KH && !r->has_kh) continue;
        if (i == SUGGESTION_F_PH && !r->has_ph) continue;
        if (i == SUGGESTION_F_FH && !r->has_fh) continue;
        APPEND("%s\"%s\":", first ? "" : ",", name);
        first = 0;
        switch (i) {
        case SUGGESTION_F_V: APPEND("%u", (unsigned)r->v); break;
        case SUGGESTION_F_SEQ: APPEND("%llu", (unsigned long long)r->seq); break;
        case SUGGESTION_F_WT: APPEND("%llu", (unsigned long long)r->wt); break;
        case SUGGESTION_F_T: APPEND("%llu", (unsigned long long)r->t); break;
        case SUGGESTION_F_DT: APPEND("%llu", (unsigned long long)r->dt); break;
        case SUGGESTION_F_SD: APPEND("%llu", (unsigned long long)r->sd); break;
        case SUGGESTION_F_LAT: APPEND("%llu", (unsigned long long)r->lat); break;
        case SUGGESTION_F_EI: APPEND("%u", (unsigned)r->ei); break;
        case SUGGESTION_F_EW: APPEND("%u", (unsigned)r->ew); break;
        case SUGGESTION_F_ED: APPEND("%u", (unsigned)r->ed); break;
        case SUGGESTION_F_GM: APPEND("%u", (unsigned)r->gm); break;
        case SUGGESTION_F_FM: APPEND("%u", (unsigned)r->fm); break;
        case SUGGESTION_F_FQ: APPEND("%d", (int)r->fq); break;
        case SUGGESTION_F_MR: APPEND("%u", (unsigned)r->mr); break;
        case SUGGESTION_F_CX: APPEND("%d", (int)r->cx); break;
        case SUGGESTION_F_EC: APPEND("%u", (unsigned)r->ec); break;
        case SUGGESTION_F_KF: APPEND("%d", (int)r->kf); break;
        case SUGGESTION_F_KR: APPEND("%u", (unsigned)r->kr); break;
        case SUGGESTION_F_SC: APPEND("%d", (int)r->sc); break;
        case SUGGESTION_F_RK: APPEND("%u", (unsigned)r->rk); break;
        case SUGGESTION_F_ON: APPEND("%u", (unsigned)r->on); break;
        case SUGGESTION_F_SID: APPEND("%llu", (unsigned long long)r->sid); break;
        case SUGGESTION_F_SHOWN: APPEND("%u", (unsigned)r->shown); break;
        case SUGGESTION_F_KI: APPEND("\"%s\"", r->ki); break;
        case SUGGESTION_F_S: APPEND("\"%s\"", r->s); break;
        case SUGGESTION_F_MV: APPEND("\"%s\"", r->mv); break;
        case SUGGESTION_F_SF: APPEND("\"%s\"", r->sf); break;
        case SUGGESTION_F_FE: APPEND("\"%s\"", r->fe); break;
        case SUGGESTION_F_LAY: APPEND("\"%s\"", r->lay); break;
        case SUGGESTION_F_LLAY: APPEND("\"%s\"", r->llay); break;
        case SUGGESTION_F_MODE: APPEND("\"%s\"", r->mode); break;
        case SUGGESTION_F_OK: APPEND("\"%s\"", r->ok); break;
        case SUGGESTION_F_CAUSE: APPEND("\"%s\"", r->cause); break;
        case SUGGESTION_F_EU: APPEND("\"%s\"", r->eu); break;
        case SUGGESTION_F_EP: APPEND("\"%s\"", r->ep); break;
        case SUGGESTION_F_KH: APPEND("\"%s\"", r->kh); break;
        case SUGGESTION_F_SH: APPEND("\"%s\"", r->sh); break;
        case SUGGESTION_F_TH: APPEND("\"%s\"", r->th); break;
        case SUGGESTION_F_PH: APPEND("\"%s\"", r->ph); break;
        case SUGGESTION_F_FH: APPEND("\"%s\"", r->fh); break;
        case SUGGESTION_F_OC: APPEND("\"%s\"", r->oc); break;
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

/* --- strict canonical parser -------------------------------------------- */
static int field_index(const char *name, size_t len) {
    for (int i = 0; i < HUNMIN_SUGGESTION_FIELD_COUNT; i++) {
        if (strlen(SUGGESTION_FIELD_ORDER[i]) == len &&
            memcmp(SUGGESTION_FIELD_ORDER[i], name, len) == 0)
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

static int assign_string(hunmin_suggestion_record *r, int idx, const char *val,
                         size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)val[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ':' ||
              c == '/' || c == '%' || c == '+' || c == '-'))
            return -1;
    }
    switch (idx) {
    case SUGGESTION_F_CRC: if (len != 8) return -1; memcpy(r->crc, val, len); r->crc[len] = 0; break;
    case SUGGESTION_F_KI: if (len != 16) return -1; memcpy(r->ki, val, len); r->ki[len] = 0; break;
    case SUGGESTION_F_S: if (len != 20) return -1; memcpy(r->s, val, len); r->s[len] = 0; break;
    case SUGGESTION_F_MV: if (len < 1 || len > 48) return -1; memcpy(r->mv, val, len); r->mv[len] = 0; break;
    case SUGGESTION_F_SF: if (len > 15) return -1; memcpy(r->sf, val, len); r->sf[len] = 0; break;
    case SUGGESTION_F_FE: if (len > 15) return -1; memcpy(r->fe, val, len); r->fe[len] = 0; break;
    case SUGGESTION_F_LAY: if (len < 1 || len > 31) return -1; memcpy(r->lay, val, len); r->lay[len] = 0; break;
    case SUGGESTION_F_LLAY: if (len < 1 || len > 31) return -1; memcpy(r->llay, val, len); r->llay[len] = 0; r->has_llay = 1; break;
    case SUGGESTION_F_MODE: if (len > 15) return -1; memcpy(r->mode, val, len); r->mode[len] = 0; break;
    case SUGGESTION_F_OK: if (len > 15) return -1; memcpy(r->ok, val, len); r->ok[len] = 0; break;
    case SUGGESTION_F_CAUSE: if (len > 31) return -1; memcpy(r->cause, val, len); r->cause[len] = 0; break;
    case SUGGESTION_F_EU: if (len > 15) return -1; memcpy(r->eu, val, len); r->eu[len] = 0; break;
    case SUGGESTION_F_EP: if (len > 15) return -1; memcpy(r->ep, val, len); r->ep[len] = 0; break;
    case SUGGESTION_F_KH: if (len != 32) return -1; memcpy(r->kh, val, len); r->kh[len] = 0; r->has_kh = 1; break;
    case SUGGESTION_F_SH: if (len != 32) return -1; memcpy(r->sh, val, len); r->sh[len] = 0; break;
    case SUGGESTION_F_TH: if (len != 32) return -1; memcpy(r->th, val, len); r->th[len] = 0; break;
    case SUGGESTION_F_PH: if (len != 32) return -1; memcpy(r->ph, val, len); r->ph[len] = 0; r->has_ph = 1; break;
    case SUGGESTION_F_FH: if (len != 32) return -1; memcpy(r->fh, val, len); r->fh[len] = 0; r->has_fh = 1; break;
    case SUGGESTION_F_OC: if (len > 23) return -1; memcpy(r->oc, val, len); r->oc[len] = 0; break;
    default: return -1;
    }
    return 0;
}

static int assign_number(hunmin_suggestion_record *r, int idx, const char *tok,
                         size_t len) {
    if (idx == SUGGESTION_F_FQ || idx == SUGGESTION_F_CX ||
        idx == SUGGESTION_F_KF || idx == SUGGESTION_F_SC) {
        int32_t v;
        if (parse_int32_token(tok, len, &v) != 0) return -1;
        if (idx == SUGGESTION_F_FQ) r->fq = v;
        else if (idx == SUGGESTION_F_CX) r->cx = v;
        else if (idx == SUGGESTION_F_KF) r->kf = v;
        else r->sc = v;
        return 0;
    }
    if (len > 0 && (tok[0] == '-' || tok[0] == '+')) return -1;
    uint64_t v;
    if (parse_uint64_token(tok, len, &v) != 0) return -1;
    switch (idx) {
    case SUGGESTION_F_V: if (v > 65535) return -1; r->v = (uint16_t)v; break;
    case SUGGESTION_F_SEQ: r->seq = v; break;
    case SUGGESTION_F_WT: r->wt = v; break;
    case SUGGESTION_F_T: r->t = v; break;
    case SUGGESTION_F_DT: r->dt = v; break;
    case SUGGESTION_F_SD: r->sd = v; r->has_sd = 1; break;
    case SUGGESTION_F_LAT: r->lat = v; break;
    case SUGGESTION_F_EI: if (v > 65535) return -1; r->ei = (uint16_t)v; break;
    case SUGGESTION_F_EW: if (v > 65535) return -1; r->ew = (uint16_t)v; break;
    case SUGGESTION_F_ED: if (v > 65535) return -1; r->ed = (uint16_t)v; break;
    case SUGGESTION_F_GM: if (v > 65535) return -1; r->gm = (uint16_t)v; break;
    case SUGGESTION_F_FM: if (v > 65535) return -1; r->fm = (uint16_t)v; break;
    case SUGGESTION_F_MR: if (v > UINT32_MAX) return -1; r->mr = (uint32_t)v; break;
    case SUGGESTION_F_EC: if (v > UINT32_MAX) return -1; r->ec = (uint32_t)v; break;
    case SUGGESTION_F_KR: if (v > UINT32_MAX) return -1; r->kr = (uint32_t)v; break;
    case SUGGESTION_F_RK: if (v > 255) return -1; r->rk = (uint8_t)v; break;
    case SUGGESTION_F_ON: if (v > 255) return -1; r->on = (uint8_t)v; break;
    case SUGGESTION_F_SID: r->sid = v; break;
    case SUGGESTION_F_SHOWN: if (v > 1) return -1; r->shown = (uint8_t)v; break;
    default: return -1;
    }
    return 0;
}

int suggestion_parse_record(const char *line, size_t len, hunmin_suggestion_record *out) {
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
        if ((out->present & (1ull << idx)) != 0) return -1;
        last_idx = idx;
        pos++;
        if (pos >= len - 1 || line[pos] != ':') return -1;
        pos++;
        if (idx == SUGGESTION_F_CRC) saw_crc = 1;
        if (pos >= len - 1) return -1;
        if (idx == SUGGESTION_F_V || idx == SUGGESTION_F_SEQ || idx == SUGGESTION_F_WT ||
            idx == SUGGESTION_F_T || idx == SUGGESTION_F_DT || idx == SUGGESTION_F_SD ||
            idx == SUGGESTION_F_LAT || idx == SUGGESTION_F_EI || idx == SUGGESTION_F_EW ||
            idx == SUGGESTION_F_ED || idx == SUGGESTION_F_GM || idx == SUGGESTION_F_FM ||
            idx == SUGGESTION_F_FQ || idx == SUGGESTION_F_MR || idx == SUGGESTION_F_CX ||
            idx == SUGGESTION_F_EC || idx == SUGGESTION_F_KF || idx == SUGGESTION_F_KR ||
            idx == SUGGESTION_F_SC || idx == SUGGESTION_F_RK || idx == SUGGESTION_F_ON ||
            idx == SUGGESTION_F_SID || idx == SUGGESTION_F_SHOWN) {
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
        out->present |= (1ull << idx);
        if (pos < len - 1) {
            if (line[pos] != ',') return -1;
            if (idx == SUGGESTION_F_CRC) crc_tail = line + pos;
            pos++;
        } else {
            if (idx == SUGGESTION_F_CRC) crc_tail = line + len - 1;
        }
    }
    if (!saw_crc || !crc_tail) return -1;
    if (out->present & ~((1ull << HUNMIN_SUGGESTION_FIELD_COUNT) - 1ull)) return -1;
    /* CRC covers from the comma after crc through the closing brace. */
    const char *end = line + len;
    if (crc_tail == line + len - 1) {
        /* malformed: crc was the only field, required checks catch it */
    }
    if (suggestion_validate_record(out) != 0) return -1;
    uint32_t want = suggestion_crc32(crc_tail, (size_t)(end - crc_tail));
    char crc_hex[9];
    snprintf(crc_hex, sizeof crc_hex, "%08x", (unsigned)want);
    if (strcmp(out->crc, crc_hex) != 0) return -1;
    /* Round-trip canonical bytes. */
    char rebuilt[HUNMIN_SUGGESTION_MAX_LINE + 1];
    if (suggestion_render_record(out, rebuilt, sizeof rebuilt) != 0) return -1;
    if (strlen(rebuilt) != len || memcmp(rebuilt, line, len) != 0) return -1;
    return 0;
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
