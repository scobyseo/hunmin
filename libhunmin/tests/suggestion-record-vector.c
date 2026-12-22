/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion-record-vector.c - assert the shared C writer reproduces the one
 * schema fixture (tests/suggestion/vector.json): canonical lines, HMAC vectors,
 * ring header/slot bytes, recovery and every negative rejection.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "cJSON.h"
#include "suggestion.h"
#include "suggestion_nf.h"
#include "hunmin_suggestion_ingest.h"

static int hex_to_bytes(const char *hex, uint8_t *out, size_t cap) {
    size_t n = strlen(hex);
    if (n % 2 != 0 || n / 2 > cap) return -1;
    for (size_t i = 0; i < n / 2; i++) {
        unsigned v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) return -1;
        out[i] = (uint8_t)v;
    }
    return (int)(n / 2);
}

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[sz] = 0;
    fclose(f);
    return buf;
}

static const char *jstr(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}
static int jhas(const cJSON *o, const char *k) {
    return cJSON_GetObjectItemCaseSensitive(o, k) != NULL;
}
static uint64_t jnum(const cJSON *o, const char *k, uint64_t def) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsNumber(v)) return def;
    /* cJSON carries numbers as double; the UINT64_MAX sentinel is the only
     * fixture value above 2^53. */
    if (v->valuedouble >= 9000000000000000000.0) return UINT64_MAX;
    return (uint64_t)v->valuedouble;
}
static int32_t jint32(const cJSON *o, const char *k, int32_t def) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? (int32_t)v->valuedouble : def;
}

static void fill_input_common(const cJSON *inp, hunmin_suggestion_input *in) {
    memset(in, 0, sizeof *in);
    in->seq = jnum(inp, "seq", 0);
    in->s = jstr(inp, "s");
    in->wt = jnum(inp, "wt", 0);
    in->t = jnum(inp, "t", 0);
    if (jhas(inp, "dt")) {
        in->dt = jnum(inp, "dt", 0);
        in->has_dt = 1;
    }
    if (jhas(inp, "sd")) {
        in->sd = jnum(inp, "sd", 0);
        in->has_sd = 1;
    }
    in->lat = jnum(inp, "lat", 0);
    in->mv = jstr(inp, "mv");
    in->sf = jstr(inp, "sf");
    in->fe = jstr(inp, "fe");
    in->lay = jstr(inp, "lay");
    in->llay = jstr(inp, "llay");
    in->mode = jstr(inp, "mode");
    in->ok = jstr(inp, "ok");
    in->cause = jstr(inp, "cause");
    in->eu = jstr(inp, "eu");
    in->ei = (uint16_t)jnum(inp, "ei", 0);
    in->ep = jstr(inp, "ep");
    in->ew = (uint16_t)jnum(inp, "ew", 0);
    in->ed = (uint16_t)jnum(inp, "ed", 0);
    in->gm = (uint16_t)jnum(inp, "gm", 0);
    in->fm = (uint16_t)jnum(inp, "fm", 0);
    in->fq = jint32(inp, "fq", 0);
    in->mr = (uint32_t)jnum(inp, "mr", 0);
    in->cx = jint32(inp, "cx", 0);
    in->ec = (uint32_t)jnum(inp, "ec", 0);
    in->kf = jint32(inp, "kf", 0);
    in->kr = (uint32_t)jnum(inp, "kr", 0);
    in->key_layout = jstr(inp, "key_layout");
    in->key_code = (uint16_t)jnum(inp, "key_code", 0);
    in->sc = jint32(inp, "sc", 0);
    in->rk = (uint8_t)jnum(inp, "rk", 0);
    in->on = (uint8_t)jnum(inp, "on", 1);
    in->sid = jnum(inp, "sid", 0);
    in->shown = (uint8_t)jnum(inp, "shown", 0);
    in->oc = jstr(inp, "oc");
    in->suggested_word = jstr(inp, "suggested_word");
    in->typed_word = jstr(inp, "typed_word");
    in->prev_word = jstr(inp, "prev_word");
    in->final_word = jstr(inp, "final_word");
}

static int build_from_fixture(const cJSON *inp, const uint8_t key[32],
                              hunmin_suggestion_record *rec) {
    hunmin_suggestion_input in;
    fill_input_common(inp, &in);
    return hunmin_suggestion_make_record(key, &in, rec);
}

static int build_from_fixture_v2(const cJSON *inp, const uint8_t key[32],
                                 hunmin_suggestion_record_v2 *rec) {
    hunmin_suggestion_input_v2 in;
    memset(&in, 0, sizeof in);
    fill_input_common(inp, &in.v1);
    in.cl = jstr(inp, "cl");
    in.co = (uint8_t)jnum(inp, "co", 0);
    in.ck = jstr(inp, "ck");
    in.cf = (uint8_t)jnum(inp, "cf", 0);
    in.cv = jstr(inp, "cv");
    in.mc = jstr(inp, "mc");
    return hunmin_suggestion_make_record_v2(key, &in, rec);
}

#define FAIL(...) do { fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } while (0)

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: suggestion-record-vector tests/suggestion/vector.json\n");
        return 2;
    }
    char *text = slurp(argv[1]);
    if (!text) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }
    cJSON *root = cJSON_Parse(text);
    free(text);
    if (!root) {
        fprintf(stderr, "fixture is not JSON\n");
        return 2;
    }
    int fails = 0;
    const char *key_hex = jstr(root, "test_key_hex");
    const char *key_id_hex = jstr(root, "key_id_hex");
    uint8_t key[32];
    if (!key_hex || hex_to_bytes(key_hex, key, sizeof key) != 32) {
        fprintf(stderr, "bad test_key_hex\n");
        return 2;
    }
    char kid[17];
    suggestion_key_id_hex(key, kid);
    if (!key_id_hex || strcmp(kid, key_id_hex) != 0)
        FAIL("key_id mismatch: %s vs %s", kid, key_id_hex ? key_id_hex : "(null)");

    /* Producer guard mapping: engine bits 1/2/4 -> record 0/1/2/3, never raw 4. */
    {
        struct { unsigned eg, lg, want; } gm_cases[] = {
            {0, 0, 0}, {0, 1, 1}, {2, 0, 1}, {2, 1, 1},
            {0, 4, 2}, {0, 5, 3}, {2, 4, 3}, {0xFF, 0xFF, 3},
            {4, 0, 0}, {4, 4, 2}, {6, 0, 1}, {6, 4, 3},
        };
        for (size_t i = 0; i < sizeof gm_cases / sizeof gm_cases[0]; i++) {
            unsigned got = suggestion_map_guard_bits(gm_cases[i].eg, gm_cases[i].lg);
            if (got != gm_cases[i].want)
                FAIL("guard mapping %u/%u -> %u != %u", gm_cases[i].eg,
                     gm_cases[i].lg, got, gm_cases[i].want);
            if (got & ~0x0003u)
                FAIL("guard mapping produced a rejected record bit");
        }
    }
    /* HMAC vectors */
    const cJSON *hv = cJSON_GetObjectItemCaseSensitive(root, "hmac_vectors");
    const cJSON *it;
    cJSON_ArrayForEach(it, hv) {
        const char *domain = jstr(it, "domain");
        const char *payload_hex = jstr(it, "payload_hex");
        const char *payload = jstr(it, "payload");
        const char *tag = jstr(it, "tag");
        uint8_t payload_buf[512];
        size_t plen = 0;
        if (payload_hex) {
            int n = hex_to_bytes(payload_hex, payload_buf, sizeof payload_buf);
            if (n < 0) { FAIL("bad payload_hex"); continue; }
            plen = (size_t)n;
        } else if (payload) {
            plen = strlen(payload);
            memcpy(payload_buf, payload, plen);
        }
        uint8_t d[16];
        suggestion_hmac16(key, domain, payload_buf, plen, d);
        char got[33];
        suggestion_hex_lower(d, 16, got);
        if (!tag || strcmp(got, tag) != 0)
            FAIL("hmac vector %s/%s: %s vs %s", domain,
                 payload ? payload : payload_hex, got, tag ? tag : "(null)");
    }
    const cJSON *hrv = cJSON_GetObjectItemCaseSensitive(root, "hmac_raw_vectors");
    cJSON_ArrayForEach(it, hrv) {
        uint8_t k[64], m[256], d[16];
        int kn = hex_to_bytes(jstr(it, "key_hex"), k, sizeof k);
        int mn = hex_to_bytes(jstr(it, "message_hex"), m, sizeof m);
        const char *tag = jstr(it, "tag");
        if (kn < 0 || mn < 0) { FAIL("bad raw hmac vector"); continue; }
        suggestion_hmac16_raw(k, (size_t)kn, m, (size_t)mn, d);
        char got[33];
        suggestion_hex_lower(d, 16, got);
        if (strcmp(got, tag) != 0)
            FAIL("raw hmac %s: %s vs %s", jstr(it, "name"), got, tag);
    }

    /* NF vectors: suggestion_nf output and idempotence on every fixture vector. */
    const cJSON *nfv = cJSON_GetObjectItemCaseSensitive(root, "nf_vectors");
    cJSON_ArrayForEach(it, nfv) {
        const char *ih = jstr(it, "input_hex");
        const char *eh = jstr(it, "expected_hex");
        uint8_t inb[512], expb[512];
        int in_n = ih ? hex_to_bytes(ih, inb, sizeof inb - 1) : -1;
        int exp_n = eh ? hex_to_bytes(eh, expb, sizeof expb - 1) : -1;
        if (in_n < 0 || exp_n < 0) { FAIL("nf %s: bad hex", jstr(it, "name")); continue; }
        inb[in_n] = 0;
        char nf[600];
        int got = suggestion_nf((const char *)inb, nf, sizeof nf);
        if (got != exp_n || memcmp(nf, expb, (size_t)exp_n) != 0 ||
            nf[exp_n] != 0)
            FAIL("nf %s: bytes differ", jstr(it, "name"));
        /* idempotence: NF(NF(x)) == NF(x) */
        char nf2[600];
        int got2 = suggestion_nf(nf, nf2, sizeof nf2);
        if (got2 != got || memcmp(nf, nf2, (size_t)got) != 0)
            FAIL("nf %s: not idempotent", jstr(it, "name"));
    }

    /* Canonical record cases */
    const cJSON *cases = cJSON_GetObjectItemCaseSensitive(root, "cases");
    size_t max_len = 0;
    cJSON_ArrayForEach(it, cases) {
        const char *name = jstr(it, "name");
        const char *expect = jstr(it, "expect");
        const cJSON *inp = cJSON_GetObjectItemCaseSensitive(it, "input");
        hunmin_suggestion_record rec;
        if (build_from_fixture(inp, key, &rec) != 0) {
            FAIL("case %s: make_record failed", name);
            continue;
        }
        char line[HUNMIN_SUGGESTION_MAX_LINE + 1];
        if (suggestion_render_record(&rec, line, sizeof line) != 0) {
            FAIL("case %s: render failed", name);
            continue;
        }
        if (!expect || strcmp(line, expect) != 0)
            FAIL("case %s: bytes differ\n  got:  %s\n  want: %s", name, line,
                 expect ? expect : "(null)");
        size_t len = strlen(line);
        if (len > max_len) max_len = len;
        hunmin_suggestion_record parsed;
        if (suggestion_parse_record(expect, expect ? strlen(expect) : 0, &parsed) != 0)
            FAIL("case %s: parse rejected canonical line", name);
    }
    const cJSON *pair = cJSON_GetObjectItemCaseSensitive(root, "nf_record_pair");
    if (pair) {
        const char *nfc_name = jstr(pair, "nfc_case");
        const char *nfd_name = jstr(pair, "nfd_case");
        const char *nfc_exp = NULL, *nfd_exp = NULL;
        cJSON_ArrayForEach(it, cases) {
            const char *nm = jstr(it, "name");
            if (nfc_name && nm && strcmp(nm, nfc_name) == 0)
                nfc_exp = jstr(it, "expect");
            if (nfd_name && nm && strcmp(nm, nfd_name) == 0)
                nfd_exp = jstr(it, "expect");
        }
        if (!nfc_exp || !nfd_exp || strcmp(nfc_exp, nfd_exp) != 0)
            FAIL("nf_record_pair: NFD/NFC canonical lines differ");
    }
    uint64_t claimed_max = jnum(root, "max_line_bytes", 0);
    if (claimed_max && max_len != claimed_max)
        FAIL("max_line_bytes: measured %llu vs fixture %llu",
             (unsigned long long)max_len, (unsigned long long)claimed_max);
    if (max_len > HUNMIN_SUGGESTION_MAX_LINE)
        FAIL("max line exceeds 1023 bytes");

    /* Negative cases */
    const cJSON *neg = cJSON_GetObjectItemCaseSensitive(root, "negative_cases");
    cJSON_ArrayForEach(it, neg) {
        const char *name = jstr(it, "name");
        const char *line = jstr(it, "line");
        hunmin_suggestion_record parsed;
        if (suggestion_parse_record(line, line ? strlen(line) : 0, &parsed) == 0)
            FAIL("negative case %s was accepted", name);
    }

    /* Ring header/slot vectors and recovery */
    const cJSON *rc = cJSON_GetObjectItemCaseSensitive(root, "ring_cases");
    cJSON_ArrayForEach(it, rc) {
        const char *name = jstr(it, "name");
        const char *hhex = jstr(it, "header_hex");
        const cJSON *hf0 = cJSON_GetObjectItemCaseSensitive(it, "header_fields");
        if (hhex && hf0) {
            const cJSON *hf = hf0;
            suggestion_ring_header h;
            memset(&h, 0, sizeof h);
            h.schema = (uint16_t)jnum(hf, "schema", 2);
            h.generation = (uint32_t)jnum(hf, "generation", 0);
            h.write_seq = jnum(hf, "write_seq", 0);
            h.ingest_seq = jnum(hf, "ingest_seq", 0);
            h.dropped_overflow = (uint32_t)jnum(hf, "dropped_overflow", 0);
            h.dropped_expired = (uint32_t)jnum(hf, "dropped_expired", 0);
            h.dropped_encode = (uint32_t)jnum(hf, "dropped_encode", 0);
            h.dropped_corrupt = (uint32_t)jnum(hf, "dropped_corrupt", 0);
            h.last_wall_ms = jnum(hf, "last_wall_ms", 0);
            h.dropped_old_schema = (uint32_t)jnum(hf, "dropped_old_schema", 0);
            uint8_t kbytes[8];
            if (hex_to_bytes(jstr(hf, "key_id"), kbytes, 8) != 8)
                FAIL("ring header %s: bad key_id", name);
            else {
                memcpy(h.key_id, kbytes, 8);
                uint8_t enc[128];
                suggestion_ring_header_encode(&h, enc);
                char got[257];
                suggestion_hex_lower(enc, 128, got);
                if (strcmp(got, hhex) != 0)
                    FAIL("ring header %s bytes differ", name);
            }
        }
        if (strstr(name, "legacy-schema1-ring")) {
            /* A legacy 524544-byte schema-1 image is a distinct -3 result, not
             * a header failure; it never enters the schema-2 recovery scan. */
            char dir[1024];
            const char *tbase = getenv("TEMP");
            if (!tbase || !*tbase) tbase = getenv("TMPDIR");
            if (!tbase || !*tbase) tbase = "/tmp";
            snprintf(dir, sizeof dir, "%s/hunmin-legacy-test-%lu-%lu", tbase,
                     (unsigned long)rand(), (unsigned long)clock());
#if defined(_WIN32)
            _mkdir(dir);
#else
            mkdir(dir, 0700);
#endif
            char path[1200];
            snprintf(path, sizeof path, "%s/suggestion-ring", dir);
            FILE *f = fopen(path, "wb");
            uint8_t *zeros = (uint8_t *)calloc(1, SUGGESTION_RING_LEGACY_FILE_BYTES);
            if (f && zeros) {
                fwrite(zeros, 1, SUGGESTION_RING_LEGACY_FILE_BYTES, f);
                fclose(f);
                uint8_t hdr[128];
                if (hex_to_bytes(hhex, hdr, 128) == 128) {
                    FILE *rf = fopen(path, "r+b");
                    if (rf) {
                        fseek(rf, 0, SEEK_SET); fwrite(hdr, 1, 128, rf);
                        fseek(rf, 128, SEEK_SET); fwrite(hdr, 1, 128, rf);
                        fclose(rf);
                    }
                }
                suggestion_ring_file ringf;
                if (suggestion_ring_file_open(dir, 0, &ringf) == 0) {
                    uint8_t keyid[8];
                    hex_to_bytes(key_id_hex, keyid, 8);
                    suggestion_ring_header h;
                    int pos = -1, recov = 0;
                    int r = suggestion_ring_load(&ringf, keyid, &h, &pos, &recov);
                    if (r != -3)
                        FAIL("legacy ring %s: expected -3, got %d", name, r);
                    suggestion_ring_file_close(&ringf);
                } else {
                    FAIL("legacy ring %s: cannot open", name);
                }
            }
            free(zeros);
            remove(path);
#if defined(_WIN32)
            _rmdir(dir);
#else
            rmdir(dir);
#endif
        }
        const char *lhex = jstr(it, "slot_hex");
        const char *sline = jstr(it, "slot_line");
        if (lhex && sline && strstr(name, "slot-padded")) {
            uint8_t enc[SUGGESTION_RING_SLOT_BYTES];
            suggestion_ring_slot_encode(sline, strlen(sline), enc);
            char got[SUGGESTION_RING_SLOT_BYTES * 2 + 1];
            suggestion_hex_lower(enc, sizeof enc, got);
            if (strcmp(got, lhex) != 0)
                FAIL("ring slot %s bytes differ", name);
            uint8_t keyid[8];
            hex_to_bytes(key_id_hex, keyid, 8);
            hunmin_suggestion_record rec;
            if (suggestion_ring_slot_decode(enc, (int)jnum(it, "slot_index", 0), keyid,
                                       &rec) != 1)
                FAIL("ring slot %s did not decode", name);
        }
        const char *thex = jstr(it, "torn_slot_hex");
        if (thex) {
            uint8_t torn[SUGGESTION_RING_SLOT_BYTES];
            uint8_t keyid[8];
            hex_to_bytes(key_id_hex, keyid, 8);
            if (hex_to_bytes(thex, torn, sizeof torn) != SUGGESTION_RING_SLOT_BYTES ||
                suggestion_ring_slot_decode(torn, (int)jnum(it, "slot_index", 0),
                                       keyid, &(hunmin_suggestion_record){0}) != -1)
                FAIL("torn slot %s was not rejected", name);
        }
        if (strstr(name, "both-headers-fail-recovery")) {
            char dir[1024];
            const char *tbase = getenv("TEMP");
            if (!tbase || !*tbase) tbase = getenv("TMPDIR");
            if (!tbase || !*tbase) tbase = "/tmp";
            snprintf(dir, sizeof dir, "%s/hunmin-recovery-test-%lu-%lu", tbase,
                     (unsigned long)rand(), (unsigned long)clock());
#if defined(_WIN32)
            _mkdir(dir);
#else
            mkdir(dir, 0700);
#endif
            char path[1200];
            snprintf(path, sizeof path, "%s/suggestion-ring", dir);
            FILE *f = fopen(path, "wb");
            uint8_t *zeros = (uint8_t *)calloc(1, SUGGESTION_RING_FILE_BYTES);
            if (f && zeros) {
                fwrite(zeros, 1, SUGGESTION_RING_FILE_BYTES, f);
                fclose(f);
                uint8_t bad[128];
                hex_to_bytes(hhex, bad, 128);
                uint8_t slot[1024];
                hex_to_bytes(lhex, slot, 1024);
                int idx = (int)jnum(it, "slot_index", 0);
                FILE *rf = fopen(path, "r+b");
                if (rf) {
                    fseek(rf, 0, SEEK_SET);
                    fwrite(bad, 1, 128, rf);
                    fseek(rf, 128, SEEK_SET);
                    fwrite(bad, 1, 128, rf);
                    fseek(rf, 256 + idx * 1024, SEEK_SET);
                    fwrite(slot, 1, 1024, rf);
                    fclose(rf);
                }
                suggestion_ring_file rf2;
                if (suggestion_ring_file_open(dir, 0, &rf2) == 0) {
                    uint8_t keyid[8];
                    hex_to_bytes(key_id_hex, keyid, 8);
                    suggestion_ring_header h;
                    int pos = -1, recov = 0;
                    int r = suggestion_ring_load(&rf2, keyid, &h, &pos, &recov);
                    if (r != 0 || !recov ||
                        h.write_seq != jnum(it, "recovery_write_seq", 0) ||
                        h.ingest_seq != jnum(it, "recovery_ingest_seq", 0) ||
                        h.dropped_corrupt !=
                            jnum(it, "recovery_dropped_corrupt", 0))
                        FAIL("recovery case %s: rc=%d recov=%d write=%llu ingest=%llu corrupt=%u",
                             name, r, recov, (unsigned long long)h.write_seq,
                             (unsigned long long)h.ingest_seq, h.dropped_corrupt);
                    suggestion_ring_file_close(&rf2);
                } else {
                    FAIL("recovery case: cannot reopen ring");
                }
            }
            free(zeros);
            remove(path);
#if defined(_WIN32)
            _rmdir(dir);
#else
            rmdir(dir);
#endif
        }
    }

    /* v2 cases (#482): build/render/parse, old-v1 rejection, mixed-ring slot
     * decode any preserving each slot's version. */
    const cJSON *v2cases = cJSON_GetObjectItemCaseSensitive(root, "v2_cases");
    const char *first_v1_line = NULL, *first_v2_line = NULL;
    cJSON_ArrayForEach(it, cases) {
        if (!first_v1_line) first_v1_line = jstr(it, "expect");
    }
    size_t max_len_v2 = 0;
    cJSON_ArrayForEach(it, v2cases) {
        const char *name = jstr(it, "name");
        const char *expect = jstr(it, "expect");
        const cJSON *inp = cJSON_GetObjectItemCaseSensitive(it, "input");
        if (!first_v2_line) first_v2_line = expect;
        hunmin_suggestion_record_v2 rec;
        if (build_from_fixture_v2(inp, key, &rec) != 0) {
            FAIL("v2 case %s: make_record_v2 failed", name);
            continue;
        }
        char line[HUNMIN_SUGGESTION_MAX_LINE + 1];
        if (suggestion_render_record_v2(&rec, line, sizeof line) != 0) {
            FAIL("v2 case %s: render failed", name);
            continue;
        }
        if (!expect || strcmp(line, expect) != 0)
            FAIL("v2 case %s: bytes differ\n  got:  %s\n  want: %s", name, line,
                 expect ? expect : "(null)");
        size_t len = strlen(line);
        if (len > max_len_v2) max_len_v2 = len;
        hunmin_suggestion_record_v2 parsed;
        if (suggestion_parse_record_v2(expect, expect ? strlen(expect) : 0,
                                       &parsed) != 0)
            FAIL("v2 case %s: v2 parse rejected canonical line", name);
        hunmin_suggestion_record_v2 any;
        if (suggestion_parse_record_any(expect, expect ? strlen(expect) : 0,
                                        &any) != 0 || any.v1.v != 2)
            FAIL("v2 case %s: parse any rejected v2", name);
        hunmin_suggestion_record v1only;
        if (suggestion_parse_record(expect, expect ? strlen(expect) : 0,
                                    &v1only) == 0)
            FAIL("v2 case %s: old v1 parser accepted v2", name);
    }
    uint64_t claimed_max_v2 = jnum(root, "max_line_bytes_v2", 0);
    if (claimed_max_v2 && max_len_v2 != claimed_max_v2)
        FAIL("max_line_bytes_v2: measured %llu vs fixture %llu",
             (unsigned long long)max_len_v2,
             (unsigned long long)claimed_max_v2);
    if (max_len_v2 > HUNMIN_SUGGESTION_MAX_LINE)
        FAIL("v2 max line exceeds 1023 bytes");
    const cJSON *v2neg = cJSON_GetObjectItemCaseSensitive(root, "v2_negative_cases");
    cJSON_ArrayForEach(it, v2neg) {
        const char *name = jstr(it, "name");
        const char *line = jstr(it, "line");
        hunmin_suggestion_record_v2 parsed;
        hunmin_suggestion_record v1parsed;
        if (suggestion_parse_record_v2(line, line ? strlen(line) : 0, &parsed) == 0 ||
            suggestion_parse_record_any(line, line ? strlen(line) : 0, &parsed) == 0 ||
            suggestion_parse_record(line, line ? strlen(line) : 0, &v1parsed) == 0)
            FAIL("v2 negative case %s was accepted", name);
    }
    if (first_v1_line && first_v2_line) {
        uint8_t keyid[8];
        if (hex_to_bytes(key_id_hex, keyid, 8) == 8) {
            uint8_t s1[SUGGESTION_RING_SLOT_BYTES], s2[SUGGESTION_RING_SLOT_BYTES];
            suggestion_ring_slot_encode(first_v1_line, strlen(first_v1_line), s1);
            suggestion_ring_slot_encode(first_v2_line, strlen(first_v2_line), s2);
            hunmin_suggestion_record_v2 r1, r2;
            hunmin_suggestion_record v1rec;
            if (suggestion_ring_slot_decode_any(s1, 0, keyid, &r1) != 1 ||
                r1.v1.v != 1 ||
                suggestion_ring_slot_decode_any(s2, 0, keyid, &r2) != 1 ||
                r2.v1.v != 2)
                FAIL("mixed v1/v2 slot decode any failed");
            if (suggestion_ring_slot_decode(s2, 0, keyid, &v1rec) != -1)
                FAIL("old v1 slot decode accepted a v2 slot");
        }
    }

    cJSON_Delete(root);
    if (fails) {
        fprintf(stderr, "suggestion-record-vector: %d failure(s)\n", fails);
        return 1;
    }
    printf("suggestion-record-vector: fixture reproduced (C)\n");
    return 0;
}
