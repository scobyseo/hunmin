/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_state.c - engine-owned personal state, digest and snapshot I/O
 * (FE25 / #428, design §5). No raw text is stored: only keyed 16-byte hashes,
 * 8-byte layout digests and bounded numeric tables.
 */
#include "suggestion_state.h"

#include "suggestion_crypto.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define STATE_TMP_A "suggestion-state-a.tmp"
#define STATE_TMP_B "suggestion-state-b.tmp"

typedef struct st_word {
    uint8_t hash[16];
    int32_t weight;
    uint64_t last_seq;
    uint16_t hits;
    uint16_t flags;
} st_word;
typedef struct st_prefix {
    uint8_t hash[16];
    int32_t weight;
    uint64_t last_seq;
} st_prefix;
typedef struct st_mru {
    uint8_t hash[16];
    uint64_t last_seq;
} st_mru;
typedef struct st_key {
    uint8_t layout[8];
    uint16_t code;
    uint16_t flags;
    int32_t weight;
    uint64_t last_seq;
} st_key;
typedef struct st_calib {
    int32_t w[3]; /* shown, kept, undo */
} st_calib;

struct suggestion_state {
    char dir[2048];
    char model[49];
    uint8_t key_id[8];
    uint8_t model_digest[8];
    suggestion_state_config cfg;
    int loaded;
    int newer;
    int current_slot; /* 0=A, 1=B, -1 none */
    uint64_t state_version;
    uint64_t consumed_seq;
    uint64_t word_event_seq;
    uint64_t key_press_seq;
    uint64_t updated_wall_ms;
    uint32_t win_head;
    uint32_t win_count;
    uint32_t rollback_latch;
    uint64_t rolled_back_from;
    st_word words[SUGGESTION_STATE_WORDS];
    st_prefix prefixes[SUGGESTION_STATE_PREFIXES];
    st_mru mru[SUGGESTION_STATE_MRU];
    /* Cached sorted view of the MRU table (not persisted; invalidated on
     * mutation). Keeps provider enumeration O(1) after the first query. */
    int mru_cache_valid;
    uint32_t mru_cache_n;
    st_mru mru_sorted[SUGGESTION_STATE_MRU];
    st_key keys[SUGGESTION_STATE_KEYS];
    st_calib cal[SUGGESTION_STATE_CALIBRATION];
    uint8_t window[SUGGESTION_STATE_WINDOW][SUGGESTION_STATE_WINDOW_BYTES];
};

/* --- little-endian and fixed-point helpers ------------------------------- */
static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t get32(const uint8_t *p) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)p[i] << (8 * i);
    return v;
}
static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static int32_t sat_add(int32_t a, int64_t b) {
    int64_t v = (int64_t)a + b;
    if (v > INT32_MAX) return INT32_MAX;
    if (v < INT32_MIN) return INT32_MIN;
    return (int32_t)v;
}

static uint64_t isqrt64(uint64_t n) {
    uint64_t res = 0;
    uint64_t bit = 1ull << 62;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/* 2^(-delta_ms / 7 days) in Q30, using only integer arithmetic. */
static uint64_t decay_factor_q30(uint64_t delta_ms) {
    const uint64_t period = 7ull * 24ull * 3600ull * 1000ull;
    uint64_t whole = delta_ms / period;
    uint64_t rem = delta_ms % period;
    if (whole >= 31) return 0;
    uint64_t factor = 1ull << 30;
    /* c[1] = 2^(-1/2) in Q30; c[i] = sqrt(c[i-1]) = 2^(-1/2^i). */
    uint64_t c = isqrt64((1ull << 29) << 30);
    for (int i = 1; i <= 31; i++) {
        rem <<= 1;
        if (rem >= period) {
            rem -= period;
            factor = (factor * c + (1ull << 29)) >> 30;
        }
        if (i < 31 && c > 1)
            c = isqrt64(c << 30);
    }
    if (whole) factor >>= whole;
    return factor;
}

static int32_t decay_weight(int32_t w, uint64_t factor_q30) {
    if (w == 0 || factor_q30 == 0) return 0;
    int64_t prod = (int64_t)w * (int64_t)factor_q30;
    if (prod >= 0) {
        int64_t r = (prod + (1ll << 29)) >> 30;
        if (r > INT32_MAX) r = INT32_MAX;
        return (int32_t)r;
    }
    uint64_t mag = (uint64_t)(-prod);
    uint64_t r = (mag + (1ull << 29)) >> 30;
    if (r >= 2147483648ull) return INT32_MIN;
    return (int32_t)(-(int64_t)r);
}

/* --- path / file helpers ------------------------------------------------- */
static int join_path(char *out, size_t cap, const char *dir, const char *name) {
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static const char *slot_name(int slot) {
    return slot == 0 ? "suggestion-state-a" : "suggestion-state-b";
}

static int write_all_file(const char *path, const uint8_t *buf, size_t len) {
#if defined(_WIN32)
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)len, &wrote, NULL) && wrote == len &&
              FlushFileBuffers(h);
    CloseHandle(h);
    return ok ? 0 : -1;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    size_t done = 0;
    int ok = 1;
    while (done < len) {
        ssize_t n = write(fd, buf + done, len - done);
        if (n <= 0) { ok = 0; break; }
        done += (size_t)n;
    }
    if (ok && fsync(fd) != 0) ok = 0;
    fchmod(fd, 0600);
    close(fd);
    return ok ? 0 : -1;
#endif
}

static int replace_file(const char *temp, const char *target) {
#if defined(_WIN32)
    return MoveFileExA(temp, target,
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
               ? 0 : -1;
#else
    return rename(temp, target) == 0 ? 0 : -1;
#endif
}

static void fsync_dir_path(const char *dir) {
#if !defined(_WIN32)
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) {
        fsync(fd);
        close(fd);
    }
#else
    (void)dir;
#endif
}

static int read_snapshot(const char *dir, int slot, uint8_t *out) {
    char path[2048];
    if (join_path(path, sizeof path, dir, slot_name(slot)) != 0) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
#if !defined(_WIN32)
    fchmod(fileno(f), 0600);
#endif
    size_t got = fread(out, 1, SUGGESTION_STATE_FILE_BYTES, f);
    int extra = fgetc(f);
    fclose(f);
    return (got == SUGGESTION_STATE_FILE_BYTES && extra == EOF) ? 0 : -1;
}

/* Read up to 256 header bytes; returns 0 when handled (present or absent),
 * -1 on a read error. A truncated header is reported present=1, header_ok=0. */
static int read_header_only(const char *dir, int slot, uint8_t out[256],
                            int *present, int *header_ok) {
    *present = 0;
    *header_ok = 0;
    char path[2048];
    if (join_path(path, sizeof path, dir, slot_name(slot)) != 0) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    *present = 1;
    size_t got = fread(out, 1, 256, f);
    int err = ferror(f);
    fclose(f);
    if (err) return -1;
    if (got == 256) *header_ok = 1;
    return 0;
}

static int header_probe_only(const uint8_t *buf, int *out_newer,
                             uint64_t *out_version, uint8_t key_id[8],
                             uint8_t model_dig[8], int *out_ok) {
    if (out_newer) *out_newer = 0;
    if (out_ok) *out_ok = 0;
    if (memcmp(buf, SUGGESTION_STATE_MAGIC, 8) != 0) return -1;
    uint16_t schema = get16(buf + 8);
    if (schema > SUGGESTION_STATE_SCHEMA) {
        if (out_newer) *out_newer = 1;
        return 1;
    }
    if (schema < SUGGESTION_STATE_SCHEMA) return -1;
    if (get16(buf + 10) != SUGGESTION_STATE_HEADER_BYTES) return -1;
    if (get32(buf + 12) != 0) return -1;
    if (get32(buf + 252) != suggestion_crc32(buf, 252)) return -1;
    for (int i = 80; i < 92; i++)
        if (buf[i]) return -1;
    for (int i = 108; i < 252; i++)
        if (buf[i]) return -1;
    uint32_t head = get32(buf + 72), count = get32(buf + 76);
    if (head >= SUGGESTION_STATE_WINDOW || count > SUGGESTION_STATE_WINDOW)
        return -1;
    if (out_version) *out_version = get64(buf + 16);
    if (key_id) memcpy(key_id, buf + 48, 8);
    if (model_dig) memcpy(model_dig, buf + 56, 8);
    if (out_ok) *out_ok = 1;
    return 0;
}

int suggestion_state_probe_dir(const char *dir,
                               suggestion_state_probe_info *out) {
    if (!dir || !out) return -1;
    memset(out, 0, sizeof *out);
    out->current_slot = -1;
    uint8_t buf[256];
    for (int i = 0; i < 2; i++) {
        int present = 0, header_ok = 0;
        if (read_header_only(dir, i, buf, &present, &header_ok) != 0)
            return -1;
        out->file_present[i] = present;
        if (!present || !header_ok) continue;
        int newer = 0, ok = 0;
        uint64_t ver = 0;
        uint8_t kid[8], mod[8];
        memset(kid, 0, sizeof kid);
        memset(mod, 0, sizeof mod);
        int rc = header_probe_only(buf, &newer, &ver, kid, mod, &ok);
        if (newer) out->newer_schema = 1;
        if (rc == 0 && ok) {
            out->header_ok[i] = 1;
            out->version[i] = ver;
            memcpy(out->key_id[i], kid, 8);
            memcpy(out->model_digest[i], mod, 8);
        }
    }
    if (out->header_ok[0] && out->header_ok[1])
        out->current_slot = out->version[0] >= out->version[1] ? 0 : 1;
    else if (out->header_ok[0]) out->current_slot = 0;
    else if (out->header_ok[1]) out->current_slot = 1;
    return 0;
}

int suggestion_state_body_valid(const char *dir, int slot) {
    if (!dir || slot < 0 || slot > 1) return 0;
    char path[2048];
    if (join_path(path, sizeof path, dir, slot_name(slot)) != 0) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *raw = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    if (!raw) { fclose(f); return -1; }
    size_t got = fread(raw, 1, SUGGESTION_STATE_FILE_BYTES, f);
    int extra = fgetc(f);
    int err = ferror(f);
    fclose(f);
    if (err) { free(raw); return -1; }
    if (got != SUGGESTION_STATE_FILE_BYTES || extra != EOF) {
        free(raw);
        return 0;
    }
    suggestion_state *tmp = (suggestion_state *)calloc(1, sizeof *tmp);
    if (!tmp) { free(raw); return -1; }
    int sc = 0;
    int rc = suggestion_state_decode(raw, tmp, &sc);
    free(tmp);
    free(raw);
    return rc == 0 ? 1 : 0;
}

static int write_snapshot_atomic(suggestion_state *st, int slot,
                                 const uint8_t *bytes) {
    char temp[2048], target[2048];
    const char *tmpname = slot == 0 ? STATE_TMP_A : STATE_TMP_B;
    if (join_path(temp, sizeof temp, st->dir, tmpname) != 0 ||
        join_path(target, sizeof target, st->dir, slot_name(slot)) != 0)
        return -1;
    remove(temp);
    if (write_all_file(temp, bytes, SUGGESTION_STATE_FILE_BYTES) != 0) {
        remove(temp);
        return -1;
    }
    if (replace_file(temp, target) != 0) {
        remove(temp);
        return -1;
    }
    fsync_dir_path(st->dir);
    return 0;
}

/* --- encode / decode exact 265,616-byte layout --------------------------- */
void suggestion_state_encode(const suggestion_state *st,
                               uint8_t out[SUGGESTION_STATE_FILE_BYTES]) {
    memset(out, 0, SUGGESTION_STATE_FILE_BYTES);
    memcpy(out, SUGGESTION_STATE_MAGIC, 8);
    put16(out + 8, SUGGESTION_STATE_SCHEMA);
    put16(out + 10, SUGGESTION_STATE_HEADER_BYTES);
    put32(out + 12, 0);
    put64(out + 16, st->state_version);
    put64(out + 24, st->consumed_seq);
    put64(out + 32, st->word_event_seq);
    put64(out + 40, st->key_press_seq);
    memcpy(out + 48, st->key_id, 8);
    memcpy(out + 56, st->model_digest, 8);
    put64(out + 64, st->updated_wall_ms);
    put32(out + 72, st->win_head);
    put32(out + 76, st->win_count);
    put32(out + 92, st->rollback_latch);
    put64(out + 96, st->rolled_back_from);
    /* words at 256 */
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
        uint8_t *p = out + 256 + (size_t)i * 32;
        memcpy(p, st->words[i].hash, 16);
        put32(p + 16, (uint32_t)st->words[i].weight);
        put64(p + 20, st->words[i].last_seq);
        put16(p + 28, st->words[i].hits);
        put16(p + 30, st->words[i].flags);
    }
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        uint8_t *p = out + 131328 + (size_t)i * 28;
        memcpy(p, st->prefixes[i].hash, 16);
        put32(p + 16, (uint32_t)st->prefixes[i].weight);
        put64(p + 20, st->prefixes[i].last_seq);
    }
    for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
        uint8_t *p = out + 246016 + (size_t)i * 24;
        memcpy(p, st->mru[i].hash, 16);
        put64(p + 16, st->mru[i].last_seq);
    }
    for (int i = 0; i < SUGGESTION_STATE_KEYS; i++) {
        uint8_t *p = out + 258304 + (size_t)i * 24;
        memcpy(p, st->keys[i].layout, 8);
        put16(p + 8, st->keys[i].code);
        put16(p + 10, st->keys[i].flags);
        put32(p + 12, (uint32_t)st->keys[i].weight);
        put64(p + 16, st->keys[i].last_seq);
    }
    for (int i = 0; i < SUGGESTION_STATE_CALIBRATION; i++) {
        uint8_t *p = out + 264448 + (size_t)i * 12;
        put32(p, (uint32_t)st->cal[i].w[0]);
        put32(p + 4, (uint32_t)st->cal[i].w[1]);
        put32(p + 8, (uint32_t)st->cal[i].w[2]);
    }
    for (int i = 0; i < SUGGESTION_STATE_WINDOW; i++)
        memcpy(out + 265216 + (size_t)i * 8, st->window[i], 8);
    put32(out + 104, suggestion_crc32(out + 256, SUGGESTION_STATE_FILE_BYTES - 256));
    put32(out + 252, suggestion_crc32(out, 252));
}

int suggestion_state_decode(const uint8_t in[SUGGESTION_STATE_FILE_BYTES],
                              suggestion_state *st, int *out_schema) {
    if (!in || !st) return -1;
    if (memcmp(in, SUGGESTION_STATE_MAGIC, 8) != 0) return -1;
    uint16_t schema = get16(in + 8);
    if (out_schema) *out_schema = schema;
    if (schema > SUGGESTION_STATE_SCHEMA) return 1;
    if (schema < SUGGESTION_STATE_SCHEMA) return -1;
    if (get16(in + 10) != SUGGESTION_STATE_HEADER_BYTES) return -1;
    if (get32(in + 12) != 0) return -1;
    if (get32(in + 252) != suggestion_crc32(in, 252)) return -1;
    if (get32(in + 104) != suggestion_crc32(in + 256, SUGGESTION_STATE_FILE_BYTES - 256))
        return -1;
    /* reserved bytes must stay zero in schema 1 */
    for (int i = 80; i < 92; i++)
        if (in[i]) return -1;
    for (int i = 108; i < 252; i++)
        if (in[i]) return -1;
    st->state_version = get64(in + 16);
    st->consumed_seq = get64(in + 24);
    st->word_event_seq = get64(in + 32);
    st->key_press_seq = get64(in + 40);
    memcpy(st->key_id, in + 48, 8);
    memcpy(st->model_digest, in + 56, 8);
    st->updated_wall_ms = get64(in + 64);
    st->win_head = get32(in + 72);
    st->win_count = get32(in + 76);
    if (st->win_head >= SUGGESTION_STATE_WINDOW ||
        st->win_count > SUGGESTION_STATE_WINDOW)
        return -1;
    st->rollback_latch = get32(in + 92);
    st->rolled_back_from = get64(in + 96);
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
        const uint8_t *p = in + 256 + (size_t)i * 32;
        memcpy(st->words[i].hash, p, 16);
        st->words[i].weight = (int32_t)get32(p + 16);
        st->words[i].last_seq = get64(p + 20);
        st->words[i].hits = get16(p + 28);
        st->words[i].flags = get16(p + 30);
    }
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        const uint8_t *p = in + 131328 + (size_t)i * 28;
        memcpy(st->prefixes[i].hash, p, 16);
        st->prefixes[i].weight = (int32_t)get32(p + 16);
        st->prefixes[i].last_seq = get64(p + 20);
    }
    for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
        const uint8_t *p = in + 246016 + (size_t)i * 24;
        memcpy(st->mru[i].hash, p, 16);
        st->mru[i].last_seq = get64(p + 16);
    }
    for (int i = 0; i < SUGGESTION_STATE_KEYS; i++) {
        const uint8_t *p = in + 258304 + (size_t)i * 24;
        memcpy(st->keys[i].layout, p, 8);
        st->keys[i].code = get16(p + 8);
        st->keys[i].flags = get16(p + 10);
        st->keys[i].weight = (int32_t)get32(p + 12);
        st->keys[i].last_seq = get64(p + 16);
    }
    for (int i = 0; i < SUGGESTION_STATE_CALIBRATION; i++) {
        const uint8_t *p = in + 264448 + (size_t)i * 12;
        st->cal[i].w[0] = (int32_t)get32(p);
        st->cal[i].w[1] = (int32_t)get32(p + 4);
        st->cal[i].w[2] = (int32_t)get32(p + 8);
    }
    for (int i = 0; i < SUGGESTION_STATE_WINDOW; i++)
        memcpy(st->window[i], in + 265216 + (size_t)i * 8, 8);
    st->mru_cache_valid = 0;
    st->mru_cache_n = 0;
    return 0;
}

/* --- in-memory helpers --------------------------------------------------- */
static void clear_tables(suggestion_state *st) {
    memset(st->words, 0, sizeof st->words);
    memset(st->prefixes, 0, sizeof st->prefixes);
    memset(st->mru, 0, sizeof st->mru);
    st->mru_cache_valid = 0;
    st->mru_cache_n = 0;
    memset(st->keys, 0, sizeof st->keys);
    memset(st->cal, 0, sizeof st->cal);
    memset(st->window, 0, sizeof st->window);
}

static int bytes_all_zero(const uint8_t *p, size_t n) {
    uint8_t acc = 0;
    for (size_t i = 0; i < n; i++) acc |= p[i];
    return acc == 0;
}

int suggestion_state_validate_config(const suggestion_state_config *cfg) {
    if (!cfg) return -1;
    if (!(cfg->automatic_rollback == 0 || cfg->automatic_rollback == 1))
        return -1;
    if (cfg->min_selected_rounds < 1 || cfg->min_selected_rounds > 50) return -1;
    if (cfg->precision_limit_permille < 1 ||
        cfg->precision_limit_permille > 1000)
        return -1;
    if (cfg->undo_limit > 50) return -1;
    return 0;
}

suggestion_state *suggestion_state_new_digests(const char *dir,
                                               const uint8_t key_id[8],
                                               const uint8_t model_digest[8],
                                               const char *model) {
    suggestion_state *st = (suggestion_state *)calloc(1, sizeof *st);
    if (!st) return NULL;
    if (dir) snprintf(st->dir, sizeof st->dir, "%s", dir);
    snprintf(st->model, sizeof st->model, "%s", model ? model : "");
    if (key_id) memcpy(st->key_id, key_id, 8);
    if (model_digest) memcpy(st->model_digest, model_digest, 8);
    st->cfg.automatic_rollback = 0;
    st->cfg.min_selected_rounds = 20;
    st->cfg.precision_limit_permille = 900;
    st->cfg.undo_limit = 0;
    st->current_slot = -1;
    return st;
}

suggestion_state *suggestion_state_new(const char *dir,
                                       const uint8_t key32[32],
                                       const char *model) {
    if (!key32) return NULL;
    const char *m = model ? model : "";
    uint8_t kid16[16];
    suggestion_hmac16(key32, "suggestion1:key-id", "", 0, kid16);
    uint8_t mod16[16];
    suggestion_hmac16(key32, "suggestion1:model", m, strlen(m), mod16);
    return suggestion_state_new_digests(dir, kid16, mod16, m);
}

void suggestion_state_free(suggestion_state *st) {
    if (!st) return;
    memset(st, 0, sizeof *st);
    free(st);
}

int suggestion_state_configure(suggestion_state *st,
                               const suggestion_state_config *cfg) {
    if (!st || suggestion_state_validate_config(cfg) != 0) return -1;
    st->cfg = *cfg;
    return 0;
}

void suggestion_state_get_config(const suggestion_state *st,
                                 suggestion_state_config *out) {
    if (st && out) *out = st->cfg;
}

static void init_fresh_state(suggestion_state *st, uint64_t now_wall_ms) {
    clear_tables(st);
    st->state_version = 0;
    st->consumed_seq = 0;
    st->word_event_seq = 0;
    st->key_press_seq = 0;
    st->updated_wall_ms = now_wall_ms;
    st->win_head = 0;
    st->win_count = 0;
    st->rollback_latch = 0;
    st->rolled_back_from = 0;
    st->current_slot = -1;
    st->loaded = 1;
    st->newer = 0;
}

/* Lightweight header/CRC probe for snapshot selection (no table copy). */
static int snapshot_probe(const uint8_t *buf, int *out_schema,
                          uint64_t *out_version, uint8_t key_id[8],
                          uint8_t model_dig[8], int *out_slot_ok) {
    if (out_slot_ok) *out_slot_ok = 0;
    if (memcmp(buf, SUGGESTION_STATE_MAGIC, 8) != 0) return -1;
    uint16_t schema = get16(buf + 8);
    if (out_schema) *out_schema = schema;
    if (schema > SUGGESTION_STATE_SCHEMA) return 1;
    if (schema < SUGGESTION_STATE_SCHEMA) return -1;
    if (get16(buf + 10) != SUGGESTION_STATE_HEADER_BYTES) return -1;
    if (get32(buf + 12) != 0) return -1;
    if (get32(buf + 252) != suggestion_crc32(buf, 252)) return -1;
    /* Record header identity before the body CRC check so a corrupt current
     * snapshot still reports its version/key/model to load(). */
    if (out_version) *out_version = get64(buf + 16);
    if (key_id) memcpy(key_id, buf + 48, 8);
    if (model_dig) memcpy(model_dig, buf + 56, 8);
    if (get32(buf + 104) != suggestion_crc32(buf + 256, SUGGESTION_STATE_FILE_BYTES - 256))
        return -1;
    for (int i = 80; i < 92; i++)
        if (buf[i]) return -1;
    for (int i = 108; i < 252; i++)
        if (buf[i]) return -1;
    uint32_t head = get32(buf + 72), count = get32(buf + 76);
    if (head >= SUGGESTION_STATE_WINDOW || count > SUGGESTION_STATE_WINDOW) return -1;
    if (out_slot_ok) *out_slot_ok = 1;
    return 0;
}

int suggestion_state_load(suggestion_state *st, uint64_t now_wall_ms) {
    if (!st) return HUNMIN_SUGGESTION_STATE_ERROR;
    uint8_t *raw = (uint8_t *)malloc((size_t)2 * SUGGESTION_STATE_FILE_BYTES);
    if (!raw) return HUNMIN_SUGGESTION_STATE_ERROR;
    int have[2] = {0, 0};
    int probe[2] = {-1, -1};
    uint64_t ver[2] = {0, 0};
    uint8_t kid[2][8], mod[2][8];
    memset(kid, 0, sizeof kid);
    memset(mod, 0, sizeof mod);
    int newer = 0;
    for (int i = 0; i < 2; i++) {
        /* Header-only newer-schema probe first: a short/unreadable body must
         * not hide a newer snapshot schema from the caller. */
        uint8_t hdr[256];
        int hpresent = 0, hok = 0, hnew = 0;
        if (read_header_only(st->dir, i, hdr, &hpresent, &hok) == 0 &&
            hpresent && hok) {
            (void)header_probe_only(hdr, &hnew, NULL, NULL, NULL, NULL);
            if (hnew) newer = 1;
        }
        uint8_t *buf = raw + (size_t)i * SUGGESTION_STATE_FILE_BYTES;
        if (read_snapshot(st->dir, i, buf) != 0) continue;
        have[i] = 1;
        probe[i] = snapshot_probe(buf, NULL, &ver[i], kid[i], mod[i], NULL);
        if (probe[i] == 1) newer = 1;
    }
    if (newer) {
        free(raw);
        st->newer = 1;
        st->loaded = 1;
        return HUNMIN_SUGGESTION_STATE_NEWER_SCHEMA;
    }
    int valid[2] = {probe[0] == 0, probe[1] == 0};
    /* key mismatch on any valid snapshot: discard snapshots+ring, fresh */
    for (int i = 0; i < 2; i++) {
        if (!valid[i]) continue;
        if (memcmp(kid[i], st->key_id, 8) != 0) {
            char p[2048];
            if (join_path(p, sizeof p, st->dir, "suggestion-state-a") == 0) remove(p);
            if (join_path(p, sizeof p, st->dir, "suggestion-state-b") == 0) remove(p);
            /* Key mismatch deletes ONLY both state snapshots; the ring epoch
             * belongs to the writer open path/reset. */
            free(raw);
            st->rollback_latch = 0;
            st->rolled_back_from = 0;
            init_fresh_state(st, now_wall_ms);
            return HUNMIN_SUGGESTION_STATE_FRESH;
        }
    }
    /* Model mismatch on the newest valid snapshot: replace both snapshots
     * with one fresh snapshot for the new model (no rollback across models). */
    int highest = -1;
    if (valid[0] && valid[1]) highest = ver[0] >= ver[1] ? 0 : 1;
    else if (valid[0]) highest = 0;
    else if (valid[1]) highest = 1;
    if (highest >= 0 && memcmp(mod[highest], st->model_digest, 8) != 0) {
        uint64_t old_ver = ver[highest];
        char p[2048];
        if (join_path(p, sizeof p, st->dir, "suggestion-state-a") == 0) remove(p);
        if (join_path(p, sizeof p, st->dir, "suggestion-state-b") == 0) remove(p);
        free(raw);
        init_fresh_state(st, now_wall_ms);
        st->state_version = old_ver + 1;
        uint8_t *enc = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        if (enc) {
            suggestion_state_encode(st, enc);
            if (write_snapshot_atomic(st, 0, enc) == 0) st->current_slot = 0;
            free(enc);
        }
        st->loaded = 1;
        return HUNMIN_SUGGESTION_STATE_FRESH;
    }
    if (highest < 0) {
        uint64_t max_ver = 0;
        if (valid[0] && ver[0] > max_ver) max_ver = ver[0];
        if (valid[1] && ver[1] > max_ver) max_ver = ver[1];
        free(raw);
        init_fresh_state(st, now_wall_ms);
        st->state_version = max_ver;
        return HUNMIN_SUGGESTION_STATE_FRESH;
    }
    /* Exactly one valid and the other exists but is corrupt: if the corrupt
     * header names a higher version (or is unreadable), roll the valid one
     * forward as a new version in the corrupt slot, leaving it as previous. */
    int other = 1 - highest;
    int roll_forward = 0;
    uint64_t other_ver = 0;
    if (valid[highest] && have[other] && !valid[other]) {
        (void)snapshot_probe(raw + (size_t)other * SUGGESTION_STATE_FILE_BYTES,
                             NULL, &other_ver, NULL, NULL, NULL);
        if (other_ver == 0 || other_ver > ver[highest]) roll_forward = 1;
    }
    int sc = 0;
    if (suggestion_state_decode(raw + (size_t)highest * SUGGESTION_STATE_FILE_BYTES,
                                  st, &sc) != 0) {
        free(raw);
        init_fresh_state(st, now_wall_ms);
        return HUNMIN_SUGGESTION_STATE_FRESH;
    }
    st->current_slot = highest;
    st->loaded = 1;
    st->newer = 0;
    if (roll_forward) {
        uint64_t old_ver = st->state_version;
        uint64_t base_ver = other_ver > old_ver ? other_ver : old_ver;
        st->state_version = base_ver + 1;
        uint8_t *enc = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        if (enc) {
            suggestion_state_encode(st, enc);
            if (write_snapshot_atomic(st, other, enc) == 0)
                st->current_slot = other;
            else
                st->state_version = old_ver;
            free(enc);
        } else {
            st->state_version = old_ver;
        }
    }
    free(raw);
    return HUNMIN_SUGGESTION_STATE_OK;
}

/* Special load path: when exactly one snapshot is valid and the other file
 * exists but failed decode, roll the valid one forward into the corrupt slot
 * as a new version. Called by tests via load?  Our load above already loads
 * the valid one as current; the next commit will write the other slot and
 * leave the valid one as previous. */
static void decay_tables(suggestion_state *st, uint64_t factor) {
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
        if (st->words[i].flags & 1u)
            st->words[i].weight = decay_weight(st->words[i].weight, factor);
    }
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        if (!bytes_all_zero(st->prefixes[i].hash, 16) ||
            st->prefixes[i].weight != 0)
            st->prefixes[i].weight = decay_weight(st->prefixes[i].weight, factor);
    }
    for (int i = 0; i < SUGGESTION_STATE_KEYS; i++) {
        if (st->keys[i].flags & 1u)
            st->keys[i].weight = decay_weight(st->keys[i].weight, factor);
    }
    for (int i = 0; i < SUGGESTION_STATE_CALIBRATION; i++)
        for (int j = 0; j < 3; j++)
            st->cal[i].w[j] = decay_weight(st->cal[i].w[j], factor);
}

/* Find or insert a word entry. */
static void update_word(suggestion_state *st, const uint8_t hash[16],
                        int64_t delta, int positive, uint64_t seq) {
    int found = -1, free_idx = -1;
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
        if (!(st->words[i].flags & 1u)) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        if (memcmp(st->words[i].hash, hash, 16) == 0) { found = i; break; }
    }
    if (found >= 0) {
        st->words[found].weight =
            sat_add(st->words[found].weight, delta);
        if (positive) {
            st->words[found].last_seq = seq;
            if (st->words[found].hits < 65535) st->words[found].hits++;
        }
        return;
    }
    int idx = free_idx;
    if (idx < 0) {
        /* full: evict smallest weight, tie lexicographically smallest hash */
        idx = 0;
        for (int i = 1; i < SUGGESTION_STATE_WORDS; i++) {
            if (!(st->words[i].flags & 1u)) { idx = i; break; }
            if (st->words[i].weight < st->words[idx].weight ||
                (st->words[i].weight == st->words[idx].weight &&
                 memcmp(st->words[i].hash, st->words[idx].hash, 16) < 0))
                idx = i;
        }
    }
    memset(&st->words[idx], 0, sizeof st->words[idx]);
    memcpy(st->words[idx].hash, hash, 16);
    st->words[idx].weight = sat_add(0, delta);
    st->words[idx].last_seq = positive ? seq : 0;
    st->words[idx].hits = positive ? 1 : 0;
    st->words[idx].flags = 1;
}

static void update_prefix(suggestion_state *st, const uint8_t hash[16],
                          int64_t delta, uint64_t seq) {
    int found = -1, free_idx = -1;
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        int used = !bytes_all_zero(st->prefixes[i].hash, 16) ||
                   st->prefixes[i].weight != 0 ||
                   st->prefixes[i].last_seq != 0;
        if (!used) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        if (memcmp(st->prefixes[i].hash, hash, 16) == 0) { found = i; break; }
    }
    if (found >= 0) {
        st->prefixes[found].weight =
            sat_add(st->prefixes[found].weight, delta);
        if (seq) st->prefixes[found].last_seq = seq;
        return;
    }
    int idx = free_idx;
    if (idx < 0) {
        idx = 0;
        for (int i = 1; i < SUGGESTION_STATE_PREFIXES; i++) {
            int used = !bytes_all_zero(st->prefixes[i].hash, 16) ||
                       st->prefixes[i].weight != 0;
            if (!used) { idx = i; break; }
            if (st->prefixes[i].weight < st->prefixes[idx].weight ||
                (st->prefixes[i].weight == st->prefixes[idx].weight &&
                 memcmp(st->prefixes[i].hash, st->prefixes[idx].hash, 16) < 0))
                idx = i;
        }
    }
    memset(&st->prefixes[idx], 0, sizeof st->prefixes[idx]);
    memcpy(st->prefixes[idx].hash, hash, 16);
    st->prefixes[idx].weight = sat_add(0, delta);
    st->prefixes[idx].last_seq = seq;
}

static void push_mru(suggestion_state *st, const uint8_t hash[16],
                     uint64_t seq) {
    st->mru_cache_valid = 0;
    int free_idx = -1;
    for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
        if (memcmp(st->mru[i].hash, hash, 16) == 0 && st->mru[i].last_seq != 0) {
            st->mru[i].last_seq = seq;
            return;
        }
        if (free_idx < 0 && st->mru[i].last_seq == 0 &&
            bytes_all_zero(st->mru[i].hash, 16))
            free_idx = i;
    }
    int idx = free_idx;
    if (idx < 0) {
        idx = 0;
        for (int i = 1; i < SUGGESTION_STATE_MRU; i++)
            if (st->mru[i].last_seq < st->mru[idx].last_seq) idx = i;
    }
    memcpy(st->mru[idx].hash, hash, 16);
    st->mru[idx].last_seq = seq;
}

static void update_key_table(suggestion_state *st,
                             const uint8_t layout[8], uint16_t code,
                             uint64_t seq) {
    int found = -1, free_idx = -1;
    for (int i = 0; i < SUGGESTION_STATE_KEYS; i++) {
        if (!(st->keys[i].flags & 1u)) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        if (st->keys[i].code == code &&
            memcmp(st->keys[i].layout, layout, 8) == 0) {
            found = i;
            break;
        }
    }
    if (found >= 0) {
        st->keys[found].weight = sat_add(st->keys[found].weight, 65536);
        if (seq > st->keys[found].last_seq)
            st->keys[found].last_seq = seq;
        return;
    }
    int idx = free_idx;
    if (idx < 0) {
        idx = 0;
        for (int i = 1; i < SUGGESTION_STATE_KEYS; i++) {
            if (!(st->keys[i].flags & 1u)) { idx = i; break; }
            int cmp = memcmp(st->keys[i].layout, st->keys[idx].layout, 8);
            if (st->keys[i].weight < st->keys[idx].weight ||
                (st->keys[i].weight == st->keys[idx].weight &&
                 (cmp < 0 || (cmp == 0 && st->keys[i].code < st->keys[idx].code))))
                idx = i;
        }
    }
    memset(&st->keys[idx], 0, sizeof st->keys[idx]);
    memcpy(st->keys[idx].layout, layout, 8);
    st->keys[idx].code = code;
    st->keys[idx].flags = 1;
    st->keys[idx].weight = 65536;
    st->keys[idx].last_seq = seq;
}

static int cause_index(const char *cause) {
    static const char *names[] = {
        "none", "physical-neighbour", "transposition-rollover",
        "rare-key-recall", "omission", "doubling", "onscreen-neighbour",
        "digit-in-word", "space-in-word", "unknown", "insertion"
    };
    for (int i = 0; i < 11; i++)
        if (strcmp(cause, names[i]) == 0) return i;
    return -1;
}

/* §467.1 calibration index: causes 0..9 keep surface*20 + kind*10 + cause;
 * insertion (10) uses the formerly unused tail 40 + surface*2 + kind. Slots
 * 44..63 stay zero. */
static int calibration_index(int surface, int kind, int cause) {
    if (surface < 0 || surface > 1 || kind < 0 || kind > 1) return -1;
    if (cause >= 0 && cause <= 9) {
        int idx = surface * 20 + kind * 10 + cause;
        return idx < SUGGESTION_STATE_CALIBRATION ? idx : -1;
    }
    if (cause == 10) {
        int idx = 40 + surface * 2 + kind;
        return idx < SUGGESTION_STATE_CALIBRATION ? idx : -1;
    }
    return -1;
}

static void apply_calibration(suggestion_state *st,
                              const hunmin_suggestion_record *r) {
    if (!r->shown) return;
    int surface = strcmp(r->sf, "onscreen") == 0 ? 1 : 0;
    int kind = strcmp(r->ok, "typo") == 0 ? 1 : 0;
    int ci = cause_index(r->cause);
    if (ci < 0) return;
    int idx = calibration_index(surface, kind, ci);
    if (idx < 0 || idx >= 64) return;
    st->cal[idx].w[0] = sat_add(st->cal[idx].w[0], 65536);
    if (strcmp(r->oc, "kept") == 0)
        st->cal[idx].w[1] = sat_add(st->cal[idx].w[1], 65536);
    if (strcmp(r->oc, "backspace-undone") == 0)
        st->cal[idx].w[2] = sat_add(st->cal[idx].w[2], 65536);
}

static void append_window(suggestion_state *st, uint8_t code) {
    uint32_t idx = st->win_head % SUGGESTION_STATE_WINDOW;
    memset(st->window[idx], 0, SUGGESTION_STATE_WINDOW_BYTES);
    st->window[idx][0] = code;
    st->win_head = (idx + 1) % SUGGESTION_STATE_WINDOW;
    if (st->win_count < SUGGESTION_STATE_WINDOW) st->win_count++;
}

static int parse_hex16(const char *hex, uint8_t out[16]) {
    if (!hex || strlen(hex) != 32) return -1;
    for (int i = 0; i < 16; i++) {
        int hi = -1, lo = -1;
        char a = hex[i * 2], b = hex[i * 2 + 1];
        if (a >= '0' && a <= '9') hi = a - '0';
        else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10;
        if (b >= '0' && b <= '9') lo = b - '0';
        else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10;
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static int validate_round_records(const hunmin_suggestion_record *records, int count) {
    for (int i = 0; i < count; i++) {
        uint8_t tmp[16];
        if (parse_hex16(records[i].sh, tmp) != 0 ||
            parse_hex16(records[i].th, tmp) != 0)
            return -1;
        if (records[i].has_fh && parse_hex16(records[i].fh, tmp) != 0)
            return -1;
    }
    return 0;
}

static void apply_round_labels(suggestion_state *st,
                               const hunmin_suggestion_record *records, int count) {
    int kept = 0, undone = 0, dismissed = 0, retyped = 0;
    for (int i = 0; i < count; i++) {
        const hunmin_suggestion_record *r = &records[i];
        /* Old-model ring records are never applied to a new model state. */
        if (strcmp(r->mv, st->model) != 0) continue;
        apply_calibration(st, r);
        uint8_t sh[16], th[16], fh[16];
        if (parse_hex16(r->sh, sh) != 0 || parse_hex16(r->th, th) != 0) continue;
        int has_fh = r->has_fh && parse_hex16(r->fh, fh) == 0;
        if (strcmp(r->oc, "kept") == 0) {
            st->word_event_seq++;
            uint64_t seq = st->word_event_seq;
            update_word(st, sh, 65536, 1, seq);
            update_prefix(st, th, 65536, seq);
            push_mru(st, sh, seq);
            kept = 1;
        } else if (strcmp(r->oc, "dismissed") == 0) {
            update_word(st, sh, -16384, 0, 0);
            dismissed = 1;
        } else if (strcmp(r->oc, "retyped") == 0 ||
                   strcmp(r->oc, "backspace-undone") == 0) {
            update_word(st, sh, -32768, 0, 0);
            if (has_fh) {
                st->word_event_seq++;
                update_word(st, fh, 65536, 1, st->word_event_seq);
            }
            if (strcmp(r->oc, "backspace-undone") == 0) undone = 1;
            else retyped = 1;
        }
    }
    if (kept) append_window(st, 1);
    else if (undone) append_window(st, 2);
    else if (dismissed) append_window(st, 3);
    else if (retyped) append_window(st, 4);
}

int suggestion_state_ingest_round(suggestion_state *st,
                                    const hunmin_suggestion_record *records,
                                    int count) {
    if (!st || st->newer) return -1;
    if (!records || count <= 0) return 0;
    if (!st->loaded) st->loaded = 1;
    uint64_t max_seq = 0;
    for (int i = 0; i < count; i++)
        if (records[i].seq > max_seq) max_seq = records[i].seq;
    if (max_seq == 0 || max_seq <= st->consumed_seq) return 0;
    /* Apply only members not already baked into consumed_seq. */
    hunmin_suggestion_record *fresh = (hunmin_suggestion_record *)malloc(
        (size_t)count * sizeof *fresh);
    if (!fresh) return -1;
    int n = 0;
    for (int i = 0; i < count; i++)
        if (records[i].seq > st->consumed_seq) fresh[n++] = records[i];
    if (n == 0) { free(fresh); return 0; }
    if (validate_round_records(fresh, n) != 0) { free(fresh); return -1; }
    apply_round_labels(st, fresh, n);
    st->consumed_seq = max_seq;
    free(fresh);
    return 0;
}

void suggestion_state_window_counts(const suggestion_state *st,
                                      uint32_t *decided, uint32_t *kept,
                                      uint32_t *selected_undone,
                                      uint32_t *dismissed, uint32_t *retyped) {
    uint32_t d = 0, k = 0, u = 0, dis = 0, re = 0;
    if (st) {
        for (uint32_t i = 0; i < st->win_count && i < SUGGESTION_STATE_WINDOW; i++) {
            uint8_t code = st->window[i][0];
            if (code >= 1 && code <= 4) d++;
            if (code == 1) k++;
            else if (code == 2) u++;
            else if (code == 3) dis++;
            else if (code == 4) re++;
        }
    }
    if (decided) *decided = d;
    if (kept) *kept = k;
    if (selected_undone) *selected_undone = u;
    if (dismissed) *dismissed = dis;
    if (retyped) *retyped = re;
}

static int read_previous_valid(suggestion_state *st, uint8_t *out_raw) {
    if (st->current_slot < 0) return -1;
    int prev_slot = 1 - st->current_slot;
    if (read_snapshot(st->dir, prev_slot, out_raw) != 0) return -1;
    int sc = 0;
    suggestion_state *tmp =
        (suggestion_state *)calloc(1, sizeof *tmp);
    if (!tmp) return -1;
    int rc = suggestion_state_decode(out_raw, tmp, &sc);
    int ok = rc == 0 &&
             memcmp(tmp->key_id, st->key_id, 8) == 0 &&
             memcmp(tmp->model_digest, st->model_digest, 8) == 0;
    free(tmp);
    return ok ? prev_slot : -1;
}

static int restore_from_raw(suggestion_state *st, const uint8_t *raw,
                            uint64_t old_version, uint32_t latch,
                            int clear_window, int prev_slot) {
    suggestion_state *tmp = (suggestion_state *)calloc(1, sizeof *tmp);
    if (!tmp) return -1;
    snprintf(tmp->dir, sizeof tmp->dir, "%s", st->dir);
    snprintf(tmp->model, sizeof tmp->model, "%s", st->model);
    int sc = 0;
    if (suggestion_state_decode(raw, tmp, &sc) != 0) {
        free(tmp);
        return -1;
    }
    /* Replace the state contents, preserving the writer handle. consumed_seq
     * is never rolled back: consumed rounds must not replay/double-apply. */
    char saved_dir[2048];
    uint8_t saved_key_id[8];
    uint8_t saved_model_digest[8];
    char saved_model[49];
    suggestion_state_config saved_cfg = st->cfg;
    uint64_t saved_consumed = st->consumed_seq;
    uint32_t saved_latch = st->rollback_latch;
    snprintf(saved_dir, sizeof saved_dir, "%s", st->dir);
    snprintf(saved_model, sizeof saved_model, "%s", st->model);
    memcpy(saved_key_id, st->key_id, 8);
    memcpy(saved_model_digest, st->model_digest, 8);
    *st = *tmp;
    snprintf(st->dir, sizeof st->dir, "%s", saved_dir);
    memcpy(st->key_id, saved_key_id, 8);
    memcpy(st->model_digest, saved_model_digest, 8);
    snprintf(st->model, sizeof st->model, "%s", saved_model);
    st->cfg = saved_cfg;
    if (tmp->consumed_seq > saved_consumed)
        st->consumed_seq = tmp->consumed_seq;
    else
        st->consumed_seq = saved_consumed;
    (void)saved_latch;
    st->state_version = old_version + 1;
    st->rolled_back_from = old_version;
    st->rollback_latch = latch;
    if (clear_window) {
        memset(st->window, 0, sizeof st->window);
        st->win_head = 0;
        st->win_count = 0;
    }
    st->current_slot = prev_slot;
    st->loaded = 1;
    free(tmp);
    return 0;
}

int suggestion_state_commit(suggestion_state *st, uint64_t now_wall_ms) {
    if (!st || st->newer) return -1;
    if (!st->loaded) {
        init_fresh_state(st, now_wall_ms);
    }
    /* Global decay: wall backward jump -> delta=0 and reset anchor. */
    uint64_t delta = 0;
    if (now_wall_ms > st->updated_wall_ms)
        delta = now_wall_ms - st->updated_wall_ms;
    uint64_t factor = decay_factor_q30(delta);
    if (delta > 0) decay_tables(st, factor);
    st->updated_wall_ms = now_wall_ms;

    /* Automatic rollback (off by default; maintainer-gated). */
    int auto_rollback = 0;
    if (st->cfg.automatic_rollback && st->win_count == SUGGESTION_STATE_WINDOW) {
        uint32_t decided = 0, kept = 0, undone = 0, dismissed = 0, retyped = 0;
        suggestion_state_window_counts(st, &decided, &kept, &undone,
                                         &dismissed, &retyped);
        uint32_t selected = kept + undone;
        if (selected >= st->cfg.min_selected_rounds && selected > 0) {
            int low_precision =
                (uint64_t)kept * 1000ull <
                (uint64_t)st->cfg.precision_limit_permille * selected;
            int too_many_undo = undone > st->cfg.undo_limit;
            if (low_precision || too_many_undo) auto_rollback = 1;
        }
    }
    if (auto_rollback) {
        uint8_t *prev_raw = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        uint8_t *aout = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
        if (!prev_raw || !aout) { free(prev_raw); free(aout); return -1; }
        int prev_slot = read_previous_valid(st, prev_raw);
        uint64_t old_version = st->state_version;
        if (prev_slot >= 0) {
            if (restore_from_raw(st, prev_raw, old_version, 1, 1, prev_slot) != 0) {
                free(prev_raw); free(aout); return -1;
            }
            /* Keep the restored snapshot's decay anchor: its weights are at
             * that anchor and read-only queries/next commit decay from there. */
            suggestion_state_encode(st, aout);
            int target = prev_slot; /* overwrite source, old current becomes previous */
            int wr = write_snapshot_atomic(st, target, aout);
            free(prev_raw); free(aout);
            if (wr != 0) return -1;
            st->current_slot = target;
            return 0;
        }
        free(prev_raw); free(aout);
        /* No valid previous: keep a fresh state with latch and cleared window;
         * consumed_seq is preserved so consumed rounds never replay. */
        clear_tables(st);
        st->word_event_seq = 0;
        st->key_press_seq = 0;
        st->win_head = st->win_count = 0;
        st->rollback_latch = 1;
        st->rolled_back_from = old_version;
        st->state_version = old_version;
    }
    uint64_t version_before = st->state_version;
    int slot_before = st->current_slot;
    st->state_version++;
    if (st->state_version == 0) st->state_version = 1;
    int target = st->current_slot < 0 ? 0 : 1 - st->current_slot;
    uint8_t *out = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    if (!out) {
        st->state_version = version_before;
        st->current_slot = slot_before;
        return -1;
    }
    suggestion_state_encode(st, out);
    int wr = write_snapshot_atomic(st, target, out);
    free(out);
    if (wr != 0) {
        st->state_version = version_before;
        st->current_slot = slot_before;
        return -1;
    }
    st->current_slot = target;
    return 0;
}

int suggestion_state_manual_rollback(suggestion_state *st,
                                       uint64_t now_wall_ms) {
    if (!st || st->newer) return -1;
    uint8_t *prev_raw = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    uint8_t *out = (uint8_t *)malloc(SUGGESTION_STATE_FILE_BYTES);
    if (!prev_raw || !out) { free(prev_raw); free(out); return -1; }
    int prev_slot = read_previous_valid(st, prev_raw);
    if (prev_slot < 0) { free(prev_raw); free(out); return -1; }
    uint64_t old_version = st->state_version;
    (void)now_wall_ms;
    if (restore_from_raw(st, prev_raw, old_version, st->rollback_latch, 0,
                         prev_slot) != 0) {
        free(prev_raw); free(out); return -1;
    }
    /* Preserve the restored snapshot's anchor with its tables (FE25-INGEST-STATE). */
    suggestion_state_encode(st, out);
    int wr = write_snapshot_atomic(st, prev_slot, out);
    free(prev_raw); free(out);
    if (wr != 0) return -1;
    st->current_slot = prev_slot;
    return 0;
}

int suggestion_state_reset_files(const char *dir) {
    if (!dir) return -1;
    char p[2048];
    if (join_path(p, sizeof p, dir, "suggestion-state-a") == 0) remove(p);
    if (join_path(p, sizeof p, dir, "suggestion-state-b") == 0) remove(p);
    return 0;
}

int suggestion_state_apply_live_key(suggestion_state *st,
                                    const uint8_t layout_digest[8],
                                    uint16_t key_code, uint64_t event_seq) {
    if (!st || !layout_digest) return -1;
    if (st->newer) return 0;
    if (!st->loaded) {
        st->loaded = 1;
        st->current_slot = -1;
    }
    if (event_seq > st->key_press_seq) st->key_press_seq = event_seq;
    update_key_table(st, layout_digest, key_code, event_seq);
    return 0;
}

int suggestion_state_live_key(suggestion_state *st,
                              const uint8_t layout_digest[8],
                              uint16_t key_code) {
    if (!st || !layout_digest) return -1;
    if (st->newer) return 0;
    return suggestion_state_apply_live_key(st, layout_digest, key_code,
                                           st->key_press_seq + 1);
}

void suggestion_state_advance_key_press_seq(suggestion_state *st,
                                            uint64_t event_seq) {
    if (!st || st->newer) return;
    if (event_seq > st->key_press_seq) st->key_press_seq = event_seq;
}

/* --- query view (read-only, decayed to query time) ----------------------- */
static int32_t decayed_weight(int32_t w, uint64_t updated, uint64_t now) {
    if (now <= updated) return w;
    return decay_weight(w, decay_factor_q30(now - updated));
}

int32_t suggestion_state_word_weight(const suggestion_state *st,
                                       const uint8_t hash[16],
                                       uint64_t now_wall_ms, int *present,
                                       uint32_t *mru_age) {
    if (present) *present = 0;
    if (mru_age) *mru_age = UINT32_MAX;
    if (!st) return 0;
    int32_t w = 0;
    for (int i = 0; i < SUGGESTION_STATE_WORDS; i++) {
        if ((st->words[i].flags & 1u) &&
            memcmp(st->words[i].hash, hash, 16) == 0) {
            w = decayed_weight(st->words[i].weight, st->updated_wall_ms,
                               now_wall_ms);
            if (present) *present = 1;
            break;
        }
    }
    if (mru_age) {
        for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
            if (memcmp(st->mru[i].hash, hash, 16) == 0 &&
                st->mru[i].last_seq != 0) {
                if (st->word_event_seq >= st->mru[i].last_seq) {
                    uint64_t age = st->word_event_seq - st->mru[i].last_seq;
                    if (age <= 499) *mru_age = (uint32_t)age;
                }
                break;
            }
        }
    }
    return w;
}

int32_t suggestion_state_prefix_weight(const suggestion_state *st,
                                         const uint8_t hash[16],
                                         uint64_t now_wall_ms, int *present) {
    if (present) *present = 0;
    if (!st) return 0;
    for (int i = 0; i < SUGGESTION_STATE_PREFIXES; i++) {
        if (memcmp(st->prefixes[i].hash, hash, 16) == 0 &&
            (!bytes_all_zero(st->prefixes[i].hash, 16) ||
             st->prefixes[i].weight != 0)) {
            if (present) *present = 1;
            return decayed_weight(st->prefixes[i].weight,
                                  st->updated_wall_ms, now_wall_ms);
        }
    }
    return 0;
}

int32_t suggestion_state_key_weight(const suggestion_state *st,
                                      const uint8_t layout_digest[8],
                                      uint16_t key_code,
                                      uint64_t now_wall_ms, int *present,
                                      uint32_t *key_recency) {
    if (present) *present = 0;
    if (key_recency) *key_recency = UINT32_MAX;
    if (!st) return 0;
    for (int i = 0; i < SUGGESTION_STATE_KEYS; i++) {
        if ((st->keys[i].flags & 1u) && st->keys[i].code == key_code &&
            memcmp(st->keys[i].layout, layout_digest, 8) == 0) {
            if (present) *present = 1;
            if (key_recency && st->key_press_seq >= st->keys[i].last_seq) {
                uint64_t r = st->key_press_seq - st->keys[i].last_seq;
                if (r > 4294967294ull) r = 4294967294ull;
                *key_recency = (uint32_t)r;
            }
            return decayed_weight(st->keys[i].weight, st->updated_wall_ms,
                                  now_wall_ms);
        }
    }
    return 0;
}

int32_t suggestion_state_calibration(const suggestion_state *st,
                                       int surface, int kind, int cause,
                                       int which, uint64_t now_wall_ms) {
    if (!st || which < 0 || which > 2) return 0;
    int idx = calibration_index(surface, kind, cause);
    if (idx < 0 || idx >= SUGGESTION_STATE_CALIBRATION) return 0;
    return decayed_weight(st->cal[idx].w[which], st->updated_wall_ms,
                          now_wall_ms);
}

static void ensure_mru_cache(suggestion_state *st) {
    if (!st || st->mru_cache_valid) return;
    uint32_t n = 0;
    for (int i = 0; i < SUGGESTION_STATE_MRU; i++) {
        if (st->mru[i].last_seq != 0 && !bytes_all_zero(st->mru[i].hash, 16))
            st->mru_sorted[n++] = st->mru[i];
    }
    /* Most recent first; ties retain table order (stable). */
    for (uint32_t a = 1; a < n; a++) {
        st_mru key = st->mru_sorted[a];
        uint32_t b = a;
        while (b > 0 && st->mru_sorted[b - 1].last_seq < key.last_seq) {
            st->mru_sorted[b] = st->mru_sorted[b - 1];
            b--;
        }
        st->mru_sorted[b] = key;
    }
    st->mru_cache_n = n;
    st->mru_cache_valid = 1;
}

uint32_t suggestion_state_mru_count(const suggestion_state *st) {
    if (!st) return 0;
    ensure_mru_cache((suggestion_state *)st);
    return st->mru_cache_n;
}

int suggestion_state_mru_at(const suggestion_state *st, uint32_t i,
                       uint8_t hash[16], uint64_t *last_seq) {
    if (!st || !hash) return 0;
    ensure_mru_cache((suggestion_state *)st);
    if (i >= st->mru_cache_n) return 0;
    memcpy(hash, st->mru_sorted[i].hash, 16);
    if (last_seq) *last_seq = st->mru_sorted[i].last_seq;
    return 1;
}

uint32_t suggestion_state_mru_snapshot(const suggestion_state *st,
                                  suggestion_state_mru_entry *out, uint32_t cap) {
    if (!st) return 0;
    ensure_mru_cache((suggestion_state *)st);
    if (!out || cap == 0) return 0;
    uint32_t n = st->mru_cache_n < cap ? st->mru_cache_n : cap;
    for (uint32_t i = 0; i < n; i++) {
        memcpy(out[i].hash, st->mru_sorted[i].hash, 16);
        out[i].last_seq = st->mru_sorted[i].last_seq;
    }
    return n;
}

uint64_t suggestion_state_state_version(const suggestion_state *st) {
    return st ? st->state_version : 0;
}
uint64_t suggestion_state_consumed_seq(const suggestion_state *st) {
    return st ? st->consumed_seq : 0;
}
uint32_t suggestion_state_rollback_latch(const suggestion_state *st) {
    return st ? st->rollback_latch : 0;
}
uint64_t suggestion_state_rolled_back_from(const suggestion_state *st) {
    return st ? st->rolled_back_from : 0;
}
uint64_t suggestion_state_word_event_seq(const suggestion_state *st) {
    return st ? st->word_event_seq : 0;
}
uint64_t suggestion_state_key_press_seq(const suggestion_state *st) {
    return st ? st->key_press_seq : 0;
}
uint64_t suggestion_state_updated_wall_ms(const suggestion_state *st) {
    return st ? st->updated_wall_ms : 0;
}
const char *suggestion_state_model(const suggestion_state *st) {
    return st ? st->model : "";
}

uint32_t suggestion_state_word_snapshot(const suggestion_state *st,
                                        suggestion_state_word_entry *out,
                                        uint32_t cap) {
    if (!st || !out || cap == 0) return 0;
    uint32_t n = 0;
    for (int i = 0; i < SUGGESTION_STATE_WORDS && n < cap; i++) {
        if (!(st->words[i].flags & 1u)) continue;
        memcpy(out[n].hash, st->words[i].hash, 16);
        out[n].weight = st->words[i].weight;
        out[n].last_seq = st->words[i].last_seq;
        n++;
    }
    return n;
}

uint32_t suggestion_state_key_snapshot(const suggestion_state *st,
                                       suggestion_state_key_entry *out,
                                       uint32_t cap) {
    if (!st || !out || cap == 0) return 0;
    uint32_t n = 0;
    for (int i = 0; i < SUGGESTION_STATE_KEYS && n < cap; i++) {
        if (!(st->keys[i].flags & 1u)) continue;
        memcpy(out[n].layout, st->keys[i].layout, 8);
        out[n].code = st->keys[i].code;
        out[n].flags = st->keys[i].flags;
        out[n].weight = st->keys[i].weight;
        out[n].last_seq = st->keys[i].last_seq;
        n++;
    }
    return n;
}
