/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * offer_ring.c - bounded ring byte layout, header recovery, slot framing,
 * stale-safe settlement and selection (design §3).
 */
#include "offer_ring.h"

#include "offer_crypto.h"
#include "offer_nf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (i * 8));
}
static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
}
static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t get32(const uint8_t *p) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)p[i] << (i * 8);
    return v;
}
static uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)p[i] << (i * 8);
    return v;
}

static int is_all_zero(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; i++)
        if (b[i]) return 0;
    return 1;
}

static int ring_path(char *out, size_t cap, const char *dir) {
    int n = snprintf(out, cap, "%s/%s", dir, HUNMIN_OFFER_RING_FILE);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int offer_ring_file_open(const char *dir, int create, offer_ring_file *f) {
    if (!dir || !f) return -1;
    f->handle = -1;
    f->valid = 0;
    char path[2048];
    if (ring_path(path, sizeof path, dir) != 0) return -1;
#if defined(_WIN32)
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           create ? OPEN_ALWAYS : OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return -1; }
    if (sz.QuadPart == 0) {
        if (!create) { CloseHandle(h); return -1; }
        LARGE_INTEGER want;
        want.QuadPart = OFFER_RING_FILE_BYTES;
        if (!SetFilePointerEx(h, want, NULL, FILE_BEGIN) || !SetEndOfFile(h)) {
            CloseHandle(h);
            return -1;
        }
        sz.QuadPart = OFFER_RING_FILE_BYTES;
    }
    f->handle = (intptr_t)h;
    f->valid = 1;
    f->size = (uint64_t)sz.QuadPart;
    return 0;
#else
    int flags = O_RDWR | (create ? O_CREAT : 0);
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags, 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return -1; }
    if (st.st_size == 0) {
        if (!create) { close(fd); return -1; }
        if (ftruncate(fd, OFFER_RING_FILE_BYTES) != 0) { close(fd); return -1; }
        st.st_size = OFFER_RING_FILE_BYTES;
    }
#if !defined(_WIN32)
    fchmod(fd, 0600);
#endif
    f->handle = fd;
    f->valid = 1;
    f->size = (uint64_t)st.st_size;
    return 0;
#endif
}

void offer_ring_file_close(offer_ring_file *f) {
    if (!f || !f->valid) return;
#if defined(_WIN32)
    CloseHandle((HANDLE)f->handle);
#else
    close((int)f->handle);
#endif
    f->valid = 0;
    f->handle = -1;
}

int offer_ring_file_read_at(offer_ring_file *f, uint64_t offset, void *buf,
                            size_t len) {
    if (!f || !f->valid || !buf) return -1;
#if defined(_WIN32)
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)(offset & 0xFFFFFFFFull);
    ov.OffsetHigh = (DWORD)(offset >> 32);
    DWORD got = 0;
    if (!ReadFile((HANDLE)f->handle, buf, (DWORD)len, &got, &ov) || got != len)
        return -1;
    return 0;
#else
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread((int)f->handle, p + done, len - done,
                          (off_t)(offset + done));
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
#endif
}

int offer_ring_file_write_at(offer_ring_file *f, uint64_t offset,
                             const void *buf, size_t len) {
    if (!f || !f->valid || !buf) return -1;
#if defined(_WIN32)
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)(offset & 0xFFFFFFFFull);
    ov.OffsetHigh = (DWORD)(offset >> 32);
    DWORD wrote = 0;
    if (!WriteFile((HANDLE)f->handle, buf, (DWORD)len, &wrote, &ov) ||
        wrote != len)
        return -1;
    return 0;
#else
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite((int)f->handle, p + done, len - done,
                           (off_t)(offset + done));
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
#endif
}

int offer_ring_file_set_size(offer_ring_file *f, uint64_t size) {
    if (!f || !f->valid) return -1;
#if defined(_WIN32)
    LARGE_INTEGER want;
    want.QuadPart = (LONGLONG)size;
    if (!SetFilePointerEx((HANDLE)f->handle, want, NULL, FILE_BEGIN) ||
        !SetEndOfFile((HANDLE)f->handle))
        return -1;
    return 0;
#else
    return ftruncate((int)f->handle, (off_t)size) == 0 ? 0 : -1;
#endif
}

int offer_ring_file_flush(offer_ring_file *f) {
    if (!f || !f->valid) return -1;
#if defined(_WIN32)
    return FlushFileBuffers((HANDLE)f->handle) ? 0 : -1;
#else
    return fsync((int)f->handle) == 0 ? 0 : -1;
#endif
}

void offer_ring_header_init(offer_ring_header *h, const uint8_t key_id[8]) {
    memset(h, 0, sizeof *h);
    h->schema = OFFER_RING_SCHEMA;
    if (key_id) memcpy(h->key_id, key_id, 8);
}

void offer_ring_header_encode(const offer_ring_header *h,
                              uint8_t out[OFFER_RING_HEADER_BYTES]) {
    memset(out, 0, OFFER_RING_HEADER_BYTES);
    memcpy(out, OFFER_RING_MAGIC, 8);
    uint16_t schema = h->schema ? h->schema : OFFER_RING_SCHEMA;
    uint16_t slots = schema == OFFER_RING_LEGACY_SCHEMA
                         ? OFFER_RING_LEGACY_SLOTS : OFFER_RING_SLOTS;
    put16(out + 8, schema);
    put16(out + 10, OFFER_RING_HEADER_BYTES);
    put16(out + 12, slots);
    put16(out + 14, OFFER_RING_SLOT_BYTES);
    put32(out + 16, h->generation);
    put64(out + 20, h->write_seq);
    put64(out + 28, h->ingest_seq);
    put32(out + 36, h->dropped_overflow);
    put32(out + 40, h->dropped_expired);
    put32(out + 44, h->dropped_encode);
    put32(out + 48, h->dropped_corrupt);
    memcpy(out + 52, h->key_id, 8);
    put64(out + 60, h->last_wall_ms);
    put32(out + 68, h->dropped_old_schema);
    /* bytes 72..123 reserved zero */
    put32(out + 124, offer_crc32(out, 124));
}

int offer_ring_header_decode(const uint8_t in[OFFER_RING_HEADER_BYTES],
                             offer_ring_header *out) {
    if (!in) return -1;
    if (memcmp(in, OFFER_RING_MAGIC, 8) != 0) return -1;
    if (get32(in + 124) != offer_crc32(in, 124)) return -1;
    uint16_t schema = get16(in + 8);
    if (schema > OFFER_RING_SCHEMA) return 1;
    if (schema < OFFER_RING_SCHEMA) return -2;
    if (get16(in + 10) != OFFER_RING_HEADER_BYTES ||
        get16(in + 12) != OFFER_RING_SLOTS ||
        get16(in + 14) != OFFER_RING_SLOT_BYTES)
        return -1;
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    out->schema = schema;
    out->generation = get32(in + 16);
    out->write_seq = get64(in + 20);
    out->ingest_seq = get64(in + 28);
    out->dropped_overflow = get32(in + 36);
    out->dropped_expired = get32(in + 40);
    out->dropped_encode = get32(in + 44);
    out->dropped_corrupt = get32(in + 48);
    memcpy(out->key_id, in + 52, 8);
    out->last_wall_ms = get64(in + 60);
    out->dropped_old_schema = get32(in + 68);
    return 0;
}

void offer_ring_slot_encode(const char *line, size_t len,
                            uint8_t out[OFFER_RING_SLOT_BYTES]) {
    memset(out, 0x20, OFFER_RING_SLOT_BYTES);
    if (len > OFFER_RING_SLOT_DATA) len = OFFER_RING_SLOT_DATA;
    memcpy(out, line, len);
    out[OFFER_RING_SLOT_DATA] = '\n';
}

int offer_ring_slot_decode(const uint8_t in[OFFER_RING_SLOT_BYTES], int index,
                           const uint8_t key_id[8],
                           hunmin_offer_record *rec) {
    if (!in || !key_id || !rec) return -1;
    if (is_all_zero(in, OFFER_RING_SLOT_BYTES)) return 0;
    if (in[0] != '{' || in[OFFER_RING_SLOT_DATA] != '\n') return -1;
    hunmin_offer_record tmp;
    if (offer_parse_record((const char *)in, OFFER_RING_SLOT_DATA, &tmp) != 0)
        return -1;
    char key_hex[17];
    offer_hex_lower(key_id, 8, key_hex);
    if (!offer_ct_equal(tmp.ki, key_hex, 16)) return -1;
    if (tmp.seq < 1) return -1;
    if ((int)((tmp.seq - 1) % OFFER_RING_SLOTS) != index) return -1;
    char rebuilt[HUNMIN_OFFER_MAX_LINE + 1];
    if (offer_render_record(&tmp, rebuilt, sizeof rebuilt) != 0) return -1;
    size_t rlen = strlen(rebuilt);
    if (rlen > OFFER_RING_SLOT_DATA) return -1;
    if (memcmp(in, rebuilt, rlen) != 0) return -1;
    for (size_t i = rlen; i < OFFER_RING_SLOT_DATA; i++)
        if (in[i] != 0x20) return -1;
    *rec = tmp;
    return 1;
}

int offer_ring_write_header(offer_ring_file *f, const offer_ring_header *h,
                            int pos, int flush) {
    uint8_t buf[OFFER_RING_HEADER_BYTES];
    offer_ring_header_encode(h, buf);
    if (offer_ring_file_write_at(f, (uint64_t)pos * 128u, buf, sizeof buf) != 0)
        return -1;
    if (flush && offer_ring_file_flush(f) != 0) return -1;
    return 0;
}

static int legacy_schema1_header(const uint8_t raw[OFFER_RING_HEADER_BYTES]) {
    if (memcmp(raw, OFFER_RING_MAGIC, 8) != 0) return 0;
    return get16(raw + 8) == OFFER_RING_LEGACY_SCHEMA &&
           get16(raw + 10) == OFFER_RING_HEADER_BYTES &&
           get16(raw + 12) == OFFER_RING_LEGACY_SLOTS &&
           get16(raw + 14) == OFFER_RING_SLOT_BYTES;
}

int offer_ring_load(offer_ring_file *f, const uint8_t key_id[8],
                    offer_ring_header *h, int *primary_pos, int *recovered) {
    if (!f || !f->valid || !key_id || !h) return -1;
    if (primary_pos) *primary_pos = -1;
    if (recovered) *recovered = 0;
    uint8_t raw[2][OFFER_RING_HEADER_BYTES];
    int valid[2] = {0, 0};
    offer_ring_header hdr[2];
    memset(hdr, 0, sizeof hdr);
    int saw_newer = 0;
    int saw_old = 0;
    for (int i = 0; i < 2; i++) {
        if (offer_ring_file_read_at(f, (uint64_t)i * 128u, raw[i], 128) != 0)
            return -1;
    }
    if (f->size == OFFER_RING_LEGACY_FILE_BYTES &&
        (legacy_schema1_header(raw[0]) || legacy_schema1_header(raw[1])))
        return -3;
    for (int i = 0; i < 2; i++) {
        int rc = offer_ring_header_decode(raw[i], &hdr[i]);
        if (rc == 1) saw_newer = 1;
        else if (rc == -2) saw_old = 1;
        else if (rc == 0) valid[i] = 1;
    }
    if (saw_newer) return 1;
    int win = -1;
    if (valid[0] && valid[1])
        win = (hdr[1].generation > hdr[0].generation) ? 1 :
              (hdr[1].generation < hdr[0].generation) ? 0 : 1;
    else if (valid[0]) win = 0;
    else if (valid[1]) win = 1;
    if (win >= 0) {
        if (!offer_ct_equal(hdr[win].key_id, key_id, 8)) {
            *h = hdr[win];
            if (primary_pos) *primary_pos = win;
            return 2; /* key mismatch: stale epoch */
        }
        *h = hdr[win];
        if (primary_pos) *primary_pos = win;
        return 0;
    }

    /* Both headers failed: scan valid slots for recovery. */
    int fresh = is_all_zero(raw[0], 128) && is_all_zero(raw[1], 128);
    char key_hex[17];
    offer_hex_lower(key_id, 8, key_hex);
    uint64_t max_seq = 0;
    int any_slot = 0;
    uint8_t slot[OFFER_RING_SLOT_BYTES];
    uint64_t max_slots = f->size > 256 ? (f->size - 256) / OFFER_RING_SLOT_BYTES : 0;
    if (max_slots > OFFER_RING_SLOTS) max_slots = OFFER_RING_SLOTS;
    if (f->size != OFFER_RING_FILE_BYTES) {
        if (offer_ring_file_set_size(f, OFFER_RING_FILE_BYTES) != 0) return -1;
        f->size = OFFER_RING_FILE_BYTES;
    }
    for (uint64_t i = 0; i < max_slots; i++) {
        if (offer_ring_file_read_at(f, 256ull + i * 1024ull, slot,
                                    1024) != 0)
            return -1;
        if (is_all_zero(slot, sizeof slot)) continue;
        any_slot = 1;
        hunmin_offer_record rec;
        if (offer_ring_slot_decode(slot, (int)i, key_id, &rec) == 1) {
            if (rec.seq > max_seq) max_seq = rec.seq;
        }
    }
    offer_ring_header_init(h, key_id);
    h->generation = 1;
    if (fresh && !any_slot) {
        h->dropped_corrupt = 0;
    } else {
        h->write_seq = max_seq;
        h->ingest_seq = max_seq > OFFER_RING_SLOTS ? max_seq - OFFER_RING_SLOTS : 0;
        h->dropped_corrupt = 1;
        if (saw_old) h->dropped_corrupt++;
        if (recovered) *recovered = 1;
    }
    if (offer_ring_write_header(f, h, 0, 1) != 0) return -1;
    if (primary_pos) *primary_pos = 0;
    return 0;
}

int offer_ring_append(offer_ring_file *f, const uint8_t key[32],
                      const uint8_t key_id[8], offer_ring_header *h,
                      int *primary_pos, hunmin_offer_record *rec,
                      uint64_t wall_ms_now, uint64_t *out_seq) {
    if (!f || !key || !key_id || !h || !rec) return -1;
    uint64_t seq = h->write_seq + 1;
    if (seq == 0) return -1;
    char key_hex[17];
    offer_hex_lower(key_id, 8, key_hex);
    rec->seq = seq;
    snprintf(rec->ki, sizeof rec->ki, "%s", key_hex);
    rec->present |= OFFER_BIT(SEQ) | OFFER_BIT(KI);
    char line[HUNMIN_OFFER_MAX_LINE + 1];
    if (offer_render_record(rec, line, sizeof line) != 0) {
        h->dropped_encode++;
        int np = (*primary_pos < 0) ? 0 : (*primary_pos == 0 ? 1 : 0);
        h->generation++;
        if (h->generation == 0) h->generation = 1;
        offer_ring_write_header(f, h, np, 0);
        *primary_pos = np;
        return -1;
    }
    size_t len = strlen(line);
    if (len > OFFER_RING_SLOT_DATA) {
        h->dropped_encode++;
        int np = (*primary_pos < 0) ? 0 : (*primary_pos == 0 ? 1 : 0);
        h->generation++;
        if (h->generation == 0) h->generation = 1;
        offer_ring_write_header(f, h, np, 0);
        *primary_pos = np;
        return -1;
    }
    int index = (int)((seq - 1) % OFFER_RING_SLOTS);
    uint64_t offset = 256ull + (uint64_t)index * 1024ull;
    uint8_t existing[OFFER_RING_SLOT_BYTES];
    if (offer_ring_file_read_at(f, offset, existing, sizeof existing) != 0)
        return -1;
    if (!is_all_zero(existing, sizeof existing)) {
        hunmin_offer_record old;
        if (offer_ring_slot_decode(existing, index, key_id, &old) == 1) {
            uint64_t old_expected = seq > OFFER_RING_SLOTS
                                        ? seq - OFFER_RING_SLOTS : 0;
            if (old.seq == old_expected && old.seq > h->ingest_seq) {
                h->dropped_overflow++;
                h->ingest_seq = old.seq;
            }
        } else {
            /* A torn/stale slot overwritten by a new record: count the
             * corrupt slot at the next header update. */
            h->dropped_corrupt++;
        }
    }
    uint8_t slot[OFFER_RING_SLOT_BYTES];
    offer_ring_slot_encode(line, len, slot);
    if (offer_ring_file_write_at(f, offset, slot, sizeof slot) != 0) return -1;
    h->write_seq = seq;
    if (wall_ms_now > h->last_wall_ms) h->last_wall_ms = wall_ms_now;
    int new_pos = (*primary_pos < 0) ? 0 : (*primary_pos == 0 ? 1 : 0);
    h->generation++;
    if (h->generation == 0) h->generation = 1;
    if (offer_ring_write_header(f, h, new_pos, 0) != 0) return -1;
    *primary_pos = new_pos;
    if (out_seq) *out_seq = seq;
    return 0;
}

int offer_ring_update_slot(offer_ring_file *f, const uint8_t key_id[8],
                           uint64_t seq, const hunmin_offer_record *rec) {
    if (!f || !key_id || !rec || seq < 1) return -1;
    char line[HUNMIN_OFFER_MAX_LINE + 1];
    if (offer_render_record(rec, line, sizeof line) != 0) return -1;
    size_t len = strlen(line);
    if (len > OFFER_RING_SLOT_DATA) return -1;
    int index = (int)((seq - 1) % OFFER_RING_SLOTS);
    uint8_t slot[OFFER_RING_SLOT_BYTES];
    offer_ring_slot_encode(line, len, slot);
    if (offer_ring_file_write_at(f, 256ull + (uint64_t)index * 1024ull, slot,
                                 sizeof slot) != 0)
        return -1;
    if (offer_ring_file_flush(f) != 0) return -1;
    (void)key_id;
    return 0;
}

static const char *outcome_word(int outcome) {
    switch (outcome) {
    case HUNMIN_OFFER_OUTCOME_KEPT: return "kept";
    case HUNMIN_OFFER_OUTCOME_DISMISSED: return "dismissed";
    case HUNMIN_OFFER_OUTCOME_RETYPED: return "retyped";
    case HUNMIN_OFFER_OUTCOME_BACKSPACE_UNDONE: return "backspace-undone";
    case HUNMIN_OFFER_OUTCOME_NOT_CHOSEN: return "not-chosen";
    case HUNMIN_OFFER_OUTCOME_MODE_SWITCHED: return "mode-switched";
    case HUNMIN_OFFER_OUTCOME_UNKNOWN: return "unknown";
    case HUNMIN_OFFER_OUTCOME_NOT_SHOWN: return "not-shown";
    default: return NULL;
    }
}

int offer_ring_settle(offer_ring_file *f, const uint8_t key_id[8], uint64_t seq,
                      const offer_ring_header *h, int outcome,
                      uint64_t dt_ms, uint64_t sd_ms, const char *final_word_utf8,
                      const uint8_t key[32], int *was_stale) {
    if (was_stale) *was_stale = 0;
    if (!f || !key_id || !h || !key) return -1;
    if (seq < 1 || seq <= h->ingest_seq || seq > h->write_seq) {
        if (was_stale) *was_stale = 1;
        return 1;
    }
    int index = (int)((seq - 1) % OFFER_RING_SLOTS);
    uint8_t slot[OFFER_RING_SLOT_BYTES];
    if (offer_ring_file_read_at(f, 256ull + (uint64_t)index * 1024ull, slot,
                                sizeof slot) != 0)
        return -1;
    hunmin_offer_record rec;
    if (offer_ring_slot_decode(slot, index, key_id, &rec) != 1 ||
        rec.seq != seq || strcmp(rec.oc, "pending") != 0) {
        if (was_stale) *was_stale = 1;
        return 1;
    }
    int selected = rec.has_sd != 0;
    if (selected) {
        if (!(outcome == HUNMIN_OFFER_OUTCOME_KEPT ||
              outcome == HUNMIN_OFFER_OUTCOME_BACKSPACE_UNDONE ||
              outcome == HUNMIN_OFFER_OUTCOME_MODE_SWITCHED ||
              outcome == HUNMIN_OFFER_OUTCOME_UNKNOWN))
            return -1;
    } else {
        if (!(outcome == HUNMIN_OFFER_OUTCOME_DISMISSED ||
              outcome == HUNMIN_OFFER_OUTCOME_RETYPED ||
              outcome == HUNMIN_OFFER_OUTCOME_NOT_CHOSEN ||
              outcome == HUNMIN_OFFER_OUTCOME_MODE_SWITCHED ||
              outcome == HUNMIN_OFFER_OUTCOME_UNKNOWN))
            return -1;
    }
    const char *word = outcome_word(outcome);
    if (!word) return -1;
    snprintf(rec.oc, sizeof rec.oc, "%s", word);
    rec.dt = dt_ms;
    rec.present &= ~(OFFER_BIT(FH) | OFFER_BIT(SD));
    rec.has_fh = 0;
    rec.has_sd = 0;
    switch (outcome) {
    case HUNMIN_OFFER_OUTCOME_KEPT:
        rec.sd = (sd_ms != UINT64_MAX) ? sd_ms : rec.sd;
        rec.has_sd = 1;
        rec.present |= OFFER_BIT(SD);
        break;
    case HUNMIN_OFFER_OUTCOME_BACKSPACE_UNDONE:
        rec.sd = (sd_ms != UINT64_MAX) ? sd_ms : rec.sd;
        rec.has_sd = 1;
        rec.present |= OFFER_BIT(SD);
        if (final_word_utf8) {
            size_t n = strlen(final_word_utf8) + 1;
            char *nf = malloc(n);
            if (!nf) return -1;
            if (offer_nf(final_word_utf8, nf, n) < 0) { free(nf); return -1; }
            offer_hash_word(key, nf, rec.fh);
            free(nf);
            rec.has_fh = 1;
            rec.present |= OFFER_BIT(FH);
        }
        break;
    case HUNMIN_OFFER_OUTCOME_RETYPED: {
        if (!final_word_utf8) return -1;
        size_t n = strlen(final_word_utf8) + 1;
        char *nf = malloc(n);
        if (!nf) return -1;
        if (offer_nf(final_word_utf8, nf, n) < 0) { free(nf); return -1; }
        char prefix_hash[33];
        offer_hash_prefix(key, nf, prefix_hash);
        if (strcmp(prefix_hash, rec.th) == 0) { free(nf); return -1; }
        offer_hash_word(key, nf, rec.fh);
        free(nf);
        rec.has_fh = 1;
        rec.present |= OFFER_BIT(FH);
        break;
    }
    case HUNMIN_OFFER_OUTCOME_MODE_SWITCHED:
    case HUNMIN_OFFER_OUTCOME_UNKNOWN:
        if (selected) {
            rec.sd = (sd_ms != UINT64_MAX) ? sd_ms : rec.sd;
            rec.has_sd = 1;
            rec.present |= OFFER_BIT(SD);
        }
        break;
    case HUNMIN_OFFER_OUTCOME_DISMISSED:
    case HUNMIN_OFFER_OUTCOME_NOT_CHOSEN:
    default:
        break;
    }
    if (offer_validate_record(&rec) != 0) return -1;
    if (offer_ring_update_slot(f, key_id, seq, &rec) != 0) return -1;
    return 0;
}

int offer_ring_select(offer_ring_file *f, const uint8_t key_id[8],
                      const offer_ring_header *h, uint64_t seq, uint64_t sd_ms,
                      int *was_stale) {
    if (was_stale) *was_stale = 0;
    if (!f || !key_id || !h) return -1;
    if (seq < 1 || seq <= h->ingest_seq || seq > h->write_seq) {
        if (was_stale) *was_stale = 1;
        return 1;
    }
    int index = (int)((seq - 1) % OFFER_RING_SLOTS);
    uint8_t slot[OFFER_RING_SLOT_BYTES];
    if (offer_ring_file_read_at(f, 256ull + (uint64_t)index * 1024ull, slot,
                                sizeof slot) != 0)
        return -1;
    hunmin_offer_record rec;
    if (offer_ring_slot_decode(slot, index, key_id, &rec) != 1 ||
        rec.seq != seq || strcmp(rec.oc, "pending") != 0 || rec.shown != 1) {
        if (was_stale) *was_stale = 1;
        return 1;
    }
    rec.sd = sd_ms;
    rec.has_sd = 1;
    rec.present |= OFFER_BIT(SD);
    if (offer_validate_record(&rec) != 0) return -1;
    if (offer_ring_update_slot(f, key_id, seq, &rec) != 0) return -1;
    return 0;
}
