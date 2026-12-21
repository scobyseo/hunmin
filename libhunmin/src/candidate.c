/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * candidate.c - shared engine candidate model for word completion and typo
 * correction (FE24, issue #456; docs/DESIGN-CANDIDATE-MODEL.md).
 *
 * Layout behaviour is data: the active layout is a string id and the surface an
 * option; key sequences come from layouts/<id>.json, the sorted key index and
 * the per-surface error model. No layout id appears in code.
 */
#include "hunmin_internal.h"
#include "cJSON.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

/* Tiny spinlock for provider state copied between a writer/executor thread
 * and the layer-owning input thread (FE25-INGEST-PROVIDER / #468). */
typedef struct hm_prov_lock { volatile int v; } hm_prov_lock;
static void hm_prov_lock_acquire(hm_prov_lock *l) {
#if defined(_MSC_VER) && !defined(__clang__)
    while (_InterlockedCompareExchange((volatile long *)&l->v, 1, 0) != 0) {}
#else
    while (__atomic_exchange_n(&l->v, 1, __ATOMIC_ACQUIRE) != 0) {}
#endif
}
static void hm_prov_lock_release(hm_prov_lock *l) {
#if defined(_MSC_VER) && !defined(__clang__)
    _InterlockedExchange((volatile long *)&l->v, 0);
#else
    __atomic_store_n(&l->v, 0, __ATOMIC_RELEASE);
#endif
}

#define CAND_MAX_WORD_KEYS_DEFAULT 64
#define CAND_MAX_VARIANTS_DEFAULT 4096
#define CAND_SHORT_PREFIX_KEYS_DEFAULT 2
#define CAND_PREFIX_TOP_M_DEFAULT 64
#define CAND_PREFIX_HEAP_EXTRA_DEFAULT 8
#define CAND_PREFIX_SCAN_CAP_DEFAULT 4096
#define CAND_CONTEXT_TOP_K_DEFAULT 32
#define CAND_CORRECTION_POOL_CAP_DEFAULT 1024
#define CAND_EXTRA_KEY_COST_DEFAULT 1.0
#define CAND_ABS_DISCOUNT 0.75
#define CAND_CONTEXT_WORD_CAP 256

enum { SURF_PHYSICAL = 0, SURF_ONSCREEN = 1 };
enum { KIND_COMPLETION = 0, KIND_CORRECTION = 1 };
enum {
    CAUSE_NONE = 0,
    CAUSE_SUBSTITUTION,
    CAUSE_OMISSION,
    CAUSE_INSERTION,
    CAUSE_DOUBLING,
    CAUSE_TRANSPOSITION,
    CAUSE_RARE_KEY_RECALL
};
enum {
    CLS_SUBSTITUTION = 0,
    CLS_TRANSPOSITION,
    CLS_OMISSION,
    CLS_DOUBLING,
    CLS_RARE,
    CLS_BOUNDARY_LITERAL,
    CLS_COUNT
};

/* ------------------------------------------------------------ small buffers */
typedef struct {
    char *p;
    size_t n, cap;
} sbuf;

static void sbuf_free(sbuf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }
static bool sbuf_reserve(sbuf *b, size_t need) {
    if (need <= b->cap) return true;
    size_t n = b->cap ? b->cap : 64;
    while (n < need) n *= 2;
    char *p = realloc(b->p, n);
    if (!p) return false;
    b->p = p; b->cap = n;
    return true;
}
static bool sbuf_append_n(sbuf *b, const char *s, size_t n) {
    if (!sbuf_reserve(b, b->n + n + 1)) return false;
    memcpy(b->p + b->n, s, n);
    b->n += n; b->p[b->n] = 0;
    return true;
}
static bool sbuf_append(sbuf *b, const char *s) { return s ? sbuf_append_n(b, s, strlen(s)) : true; }
static char *strdup0(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* ------------------------------------------------------------- UTF-8/Hangul */
static size_t utf8_decode(const char *s, size_t len, size_t i, uint32_t *cp) {
    if (i >= len) return 0;
    unsigned char c = (unsigned char)s[i];
    size_t n;
    uint32_t v;
    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xe0) == 0xc0) { n = 2; v = c & 0x1f; }
    else if ((c & 0xf0) == 0xe0) { n = 3; v = c & 0x0f; }
    else if ((c & 0xf8) == 0xf0) { n = 4; v = c & 0x07; }
    else return 0;
    if (i + n > len) return 0;
    for (size_t k = 1; k < n; k++) {
        unsigned char x = (unsigned char)s[i + k];
        if ((x & 0xc0) != 0x80) return 0;
        v = (v << 6) | (x & 0x3f);
    }
    if ((n == 2 && v < 0x80) || (n == 3 && v < 0x800) || (n == 4 && v < 0x10000)) return 0;
    if (v >= 0xd800 && v <= 0xdfff) return 0;
    *cp = v;
    return n;
}
static size_t utf8_put(char *out, size_t cap, uint32_t cp) {
    char b[4];
    size_t n;
    if (cp < 0x80) { b[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xc0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 0x3f)); n = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xe0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 0x3f)); b[2] = (char)(0x80 | (cp & 0x3f)); n = 3; }
    else { b[0] = (char)(0xf0 | (cp >> 18)); b[1] = (char)(0x80 | ((cp >> 12) & 0x3f)); b[2] = (char)(0x80 | ((cp >> 6) & 0x3f)); b[3] = (char)(0x80 | (cp & 0x3f)); n = 4; }
    if (cap < n) return 0;
    for (size_t k = 0; k < n; k++) out[k] = b[k];
    return n;
}
static bool cp_is_cho(uint32_t c) { return c >= 0x1100 && c <= 0x1112; }
static bool cp_is_jung(uint32_t c) { return c >= 0x1161 && c <= 0x1175; }
static bool cp_is_jong(uint32_t c) { return c >= 0x11a8 && c <= 0x11c2; }
static uint32_t syl_compose(uint32_t cho, uint32_t jung, uint32_t jong) {
    return 0xac00 + ((cho - 0x1100) * 21 + (jung - 0x1161)) * 28 + (jong ? (jong - 0x11a7) : 0);
}

/* Normalise a UTF-8 string of modern Hangul (precomposed or conjoining jamo)
 * into a sequence of precomposed syllable code points. Returns false for any
 * incomplete syllable, filler, archaic jamo, non-Hangul text or bad UTF-8. */
static bool normalize_syllables(const char *s, uint32_t **out, size_t *n_out) {
    *out = NULL; *n_out = 0;
    if (!s || !*s) return true;
    size_t len = strlen(s);
    uint32_t *arr = malloc(sizeof *arr * (len + 1));
    if (!arr) return false;
    size_t n = 0, i = 0;
    while (i < len) {
        uint32_t c; size_t cl = utf8_decode(s, len, i, &c);
        if (!cl) { free(arr); return false; }
        i += cl;
        if (c >= 0xac00 && c <= 0xd7a3) { arr[n++] = c; continue; }
        if (!cp_is_cho(c)) { free(arr); return false; }
        uint32_t cho = c, jung = 0, jong = 0;
        if (i >= len) { free(arr); return false; }
        cl = utf8_decode(s, len, i, &c);
        if (!cl || !cp_is_jung(c)) { free(arr); return false; }
        jung = c; i += cl;
        if (i < len) {
            size_t save = i;
            cl = utf8_decode(s, len, i, &c);
            if (cl && cp_is_jong(c)) { jong = c; i += cl; }
            else i = save;
        }
        arr[n++] = syl_compose(cho, jung, jong);
    }
    *out = arr; *n_out = n;
    return true;
}

/* Convert an NFC Hangul word to the engine commitment normal form (NFD
 * conjoining jamo). Caller frees. NULL when the text is not complete modern
 * Hangul syllables. */
static char *word_to_nfd(const char *word) {
    uint32_t *cps = NULL; size_t n = 0;
    if (!normalize_syllables(word, &cps, &n) || n == 0) { free(cps); return NULL; }
    char *out = malloc(n * 12 + 1);
    if (!out) { free(cps); return NULL; }
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t x = cps[i] - 0xac00;
        uint32_t cho = 0x1100 + x / 588;
        uint32_t jung = 0x1161 + (x % 588) / 28;
        uint32_t jong = x % 28;
        o += utf8_put(out + o, 12, cho);
        o += utf8_put(out + o, 12, jung);
        if (jong) o += utf8_put(out + o, 12, 0x11a7 + jong);
    }
    out[o] = 0;
    free(cps);
    return out;
}

/* Normalise any modern Hangul text to an NFC syllable string. */
static char *normalize_nfc(const char *s) {
    uint32_t *cps = NULL; size_t n = 0;
    if (!normalize_syllables(s, &cps, &n) || n == 0) { free(cps); return NULL; }
    char *out = malloc(n * 4 + 1);
    if (!out) { free(cps); return NULL; }
    size_t o = 0;
    for (size_t i = 0; i < n; i++) o += utf8_put(out + o, 4, cps[i]);
    out[o] = 0;
    free(cps);
    return out;
}

/* Syllable code points of a lexicon word; caller frees. */
static bool word_syllables(const char *word, uint32_t **out, size_t *n) {
    return normalize_syllables(word, out, n);
}

/* ------------------------------------------------------------------- files */
static unsigned char *read_file_all(const char *path, size_t *sz_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || sz > (long)(256 * 1024 * 1024)) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    unsigned char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[got] = 0;
    *sz_out = got;
    return buf;
}

typedef struct {
    const unsigned char *p;
    size_t n, off;
    int ok;
} rd;
static uint32_t rd_u32(rd *r) {
    if (!r->ok || r->off + 4 > r->n) { r->ok = 0; return 0; }
    const unsigned char *q = r->p + r->off;
    r->off += 4;
    return (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
}
static uint64_t rd_u64(rd *r) {
    uint64_t lo = rd_u32(r), hi = rd_u32(r);
    return lo | (hi << 32);
}
static uint8_t rd_u8(rd *r) {
    if (!r->ok || r->off + 1 > r->n) { r->ok = 0; return 0; }
    return r->p[r->off++];
}
static const unsigned char *rd_bytes(rd *r, size_t len) {
    if (!r->ok || r->off + len > r->n) { r->ok = 0; return NULL; }
    const unsigned char *q = r->p + r->off;
    r->off += len;
    return q;
}

/* ------------------------------------------------------------ loaded model */
typedef struct {
    char *text;
    uint32_t len;
    uint32_t freq;
} lex_word;

typedef struct {
    uint32_t word_id;
    uint32_t count;
} ctx_pair;

typedef struct {
    uint32_t prev;
    uint32_t total;
    uint32_t distinct;
    ctx_pair *pairs;
} bi_ctx;

typedef struct {
    uint32_t a, b;
    uint32_t total;
    uint32_t distinct;
    ctx_pair *pairs;
} tri_ctx;

typedef struct {
    uint8_t *key;
    uint8_t len;
    uint32_t word_id;
} key_entry;

typedef struct {
    uint8_t plen;
    uint8_t *prefix;
    uint32_t count;
    uint32_t *indices;
} short_list;

typedef struct {
    int state; /* 0 untried, 1 loaded, -1 failed */
    char layout[64];
    uint32_t nentries;
    key_entry *entries;
    int32_t *word_to_entry;
    uint32_t nshort;
    short_list *short_lists;
} key_index;

typedef struct {
    uint8_t tok;
    double cost;
} adj_item;

typedef struct {
    bool enabled;
    double cost;
    double prior;
} err_class;

typedef struct {
    int state; /* 0 untried, 1 loaded, -1 failed */
    char surface[16];
    char layout[64];
    char model_version[64];
    double threshold;
    err_class classes[CLS_COUNT];
    adj_item *adj[256];
    size_t nadj[256];
    uint8_t alphabet[128];
    size_t nalphabet;
    uint8_t rare[64];
    size_t nrare;
} err_model;

typedef struct {
    double a, b, d, g;   /* context, frequency, recent, edit_cost */
    double pa, pb, pd, pg; /* provider weights */
    double max_word_keys, max_variants, short_prefix_keys, prefix_top_m;
    double prefix_heap_extra, prefix_scan_cap, context_top_k;
    double correction_pool_cap, extra_key_cost;
} rank_profile;

typedef struct {
    int surface;
    char layout[64];
    int has[2];
    rank_profile prof[2];
} rank_entry;

typedef struct hm_cand_data hm_cand_data;
struct hm_cand_data {
    int state; /* 0 untried, 1 loaded, -1 failed */
    char dir[1024];
    char meta_version[64];
    lex_word *words;
    uint32_t nwords;
    uint64_t total_freq;
    uint32_t *unigram_top;
    uint32_t ntop;
    bi_ctx *bi;
    uint32_t nbi;
    tri_ctx *tri;
    uint32_t ntri;
    key_index *keys;
    size_t nkeys, keycap;
    err_model *errs;
    size_t nerrs, errcap;
    rank_entry *ranks;
    size_t nranks, rankcap;
};

/* ------------------------------------------------------- token canonicalizer */
static const char *kUsBase = "`1234567890-=[]\\;',./";
static const char *kUsShift = "~!@#$%^&*()_+{}|:\"<>?";

/* Find layout by id in ctx. */
static const hm_layout *find_layout(const hunmin_ctx *ctx, const char *id) {
    if (!ctx || !id) return NULL;
    for (int i = 0; i < ctx->n; i++)
        if (!strcmp(ctx->layouts[i].id, id)) return &ctx->layouts[i];
    return NULL;
}

static bool layout_has_key_id(const hm_layout *L, char c) {
    unsigned char u = (unsigned char)c;
    if (u >= 128) return false;
    return L->key_is_base[u];
}

/* One canonical token byte from (base, shift) -- §3.1. */
static bool canonical_token(const hm_layout *L, uint32_t base, uint32_t shift, uint8_t *out) {
    if (!L || base > 0x7f) return false;
    /* base is a layout schema key id in the layout's keys */
    if (layout_has_key_id(L, (char)base)) {
        *out = (uint8_t)((uint8_t)base | (shift ? 0x80 : 0));
        return true;
    }
    /* base is A-Z: already-resolved letter path; shift idempotent. */
    if (base >= 'A' && base <= 'Z') {
        char lower = (char)(base - 'A' + 'a');
        if (!layout_has_key_id(L, lower)) return false;
        *out = (uint8_t)((uint8_t)lower | 0x80);
        return true;
    }
    /* base is already-resolved shifted punctuation/symbol: resolve through the
     * loader's US-QWERTY shift map to base + shift=1. */
    for (size_t i = 0; kUsShift[i]; i++) {
        if ((uint32_t)(unsigned char)kUsShift[i] == base) {
            char b = kUsBase[i];
            if (!layout_has_key_id(L, b)) return false;
            *out = (uint8_t)((uint8_t)b | 0x80);
            return true;
        }
    }
    return false;
}

/* Parse canonical token spelling: base id or base + ".shift". */
static bool token_from_spelling(const hm_layout *L, const char *s, uint8_t *out, bool allow_space_eval) {
    if (!L || !s || !*s) return false;
    if (allow_space_eval && !strcmp(s, "space")) { *out = 0; return true; }
    size_t n = strlen(s);
    bool shift = false;
    if (n > 6 && !strcmp(s + n - 6, ".shift")) { shift = true; n -= 6; }
    if (n != 1) return false;
    char c = s[0];
    if (c >= 'A' && c <= 'Z') { shift = true; c = (char)(c - 'A' + 'a'); }
    if (!((c >= 'a' && c <= 'z') || strchr(kUsBase, c))) return false;
    if (!layout_has_key_id(L, c)) return false;
    *out = (uint8_t)((uint8_t)c | (shift ? 0x80 : 0));
    return true;
}

/* ------------------------------------------------------------------ loading */
static void key_index_free(key_index *k) {
    if (!k) return;
    for (uint32_t i = 0; i < k->nentries; i++) free(k->entries[i].key);
    free(k->entries);
    free(k->word_to_entry);
    for (uint32_t i = 0; i < k->nshort; i++) {
        free(k->short_lists[i].prefix);
        free(k->short_lists[i].indices);
    }
    free(k->short_lists);
    memset(k, 0, sizeof *k);
    k->state = -1;
}
static void err_model_free(err_model *e) {
    if (!e) return;
    for (int i = 0; i < 256; i++) free(e->adj[i]);
    memset(e, 0, sizeof *e);
    e->state = -1;
}

static bool read_lexicon(const char *path, hm_cand_data *d) {
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf) return false;
    rd r = {buf, sz, 0, 1};
    const unsigned char *magic = rd_bytes(&r, 8);
    if (!magic || memcmp(magic, "HMLEX001", 8) != 0) { free(buf); return false; }
    uint32_t ver = rd_u32(&r);
    if (ver != 1) { free(buf); return false; }
    uint32_t nw = rd_u32(&r);
    uint64_t total = rd_u64(&r);
    if (!r.ok || nw == 0 || nw > 5000000) { free(buf); return false; }
    d->words = calloc(nw, sizeof *d->words);
    if (!d->words) { free(buf); return false; }
    d->nwords = nw;
    d->total_freq = total;
    for (uint32_t i = 0; i < nw; i++) {
        uint32_t len = rd_u32(&r);
        if (!r.ok || len == 0 || len > 4096) { free(buf); return false; }
        const unsigned char *b = rd_bytes(&r, len);
        uint32_t freq = rd_u32(&r);
        if (!r.ok || !b || freq == 0) { free(buf); return false; }
        d->words[i].text = malloc(len + 1);
        if (!d->words[i].text) { free(buf); return false; }
        memcpy(d->words[i].text, b, len);
        d->words[i].text[len] = 0;
        d->words[i].len = len;
        d->words[i].freq = freq;
        if (i && strcmp(d->words[i - 1].text, d->words[i].text) >= 0) { free(buf); return false; }
    }
    uint32_t ntop = rd_u32(&r);
    if (!r.ok || ntop > nw || ntop > 4096) { free(buf); return false; }
    d->unigram_top = ntop ? malloc(sizeof(uint32_t) * ntop) : NULL;
    if (ntop && !d->unigram_top) { free(buf); return false; }
    d->ntop = ntop;
    for (uint32_t i = 0; i < ntop; i++) {
        uint32_t id = rd_u32(&r);
        if (!r.ok || id >= nw) { free(buf); return false; }
        d->unigram_top[i] = id;
    }
    uint32_t nbi = rd_u32(&r);
    if (!r.ok || nbi > 5000000) { free(buf); return false; }
    d->bi = nbi ? calloc(nbi, sizeof *d->bi) : NULL;
    if (nbi && !d->bi) { free(buf); return false; }
    d->nbi = nbi;
    for (uint32_t i = 0; i < nbi; i++) {
        bi_ctx *c = &d->bi[i];
        c->prev = rd_u32(&r);
        c->total = rd_u32(&r);
        c->distinct = rd_u32(&r);
        if (!r.ok || c->prev >= nw || c->total == 0 || c->distinct == 0 || c->distinct > nw) { free(buf); return false; }
        if (i && d->bi[i - 1].prev >= c->prev) { free(buf); return false; }
        c->pairs = calloc(c->distinct, sizeof *c->pairs);
        if (!c->pairs) { free(buf); return false; }
        for (uint32_t j = 0; j < c->distinct; j++) {
            c->pairs[j].word_id = rd_u32(&r);
            c->pairs[j].count = rd_u32(&r);
            if (!r.ok || c->pairs[j].word_id >= nw || c->pairs[j].count == 0) { free(buf); return false; }
            if (j && c->pairs[j - 1].word_id >= c->pairs[j].word_id) { free(buf); return false; }
        }
    }
    uint32_t ntri = rd_u32(&r);
    if (!r.ok || ntri > 5000000) { free(buf); return false; }
    d->tri = ntri ? calloc(ntri, sizeof *d->tri) : NULL;
    if (ntri && !d->tri) { free(buf); return false; }
    d->ntri = ntri;
    for (uint32_t i = 0; i < ntri; i++) {
        tri_ctx *c = &d->tri[i];
        c->a = rd_u32(&r);
        c->b = rd_u32(&r);
        c->total = rd_u32(&r);
        c->distinct = rd_u32(&r);
        if (!r.ok || c->a >= nw || c->b >= nw || c->total == 0 || c->distinct == 0 || c->distinct > nw) { free(buf); return false; }
        if (i && (d->tri[i - 1].a > c->a || (d->tri[i - 1].a == c->a && d->tri[i - 1].b >= c->b))) { free(buf); return false; }
        c->pairs = calloc(c->distinct, sizeof *c->pairs);
        if (!c->pairs) { free(buf); return false; }
        for (uint32_t j = 0; j < c->distinct; j++) {
            c->pairs[j].word_id = rd_u32(&r);
            c->pairs[j].count = rd_u32(&r);
            if (!r.ok || c->pairs[j].word_id >= nw || c->pairs[j].count == 0) { free(buf); return false; }
            if (j && c->pairs[j - 1].word_id >= c->pairs[j].word_id) { free(buf); return false; }
        }
    }
    if (!r.ok || r.off != r.n) { free(buf); return false; }
    free(buf);
    return true;
}

static int key_entry_cmp(const key_entry *e, const uint8_t *key, size_t len) {
    size_t m = e->len < len ? e->len : len;
    int c = m ? memcmp(e->key, key, m) : 0;
    if (c) return c;
    if (e->len < len) return -1;
    if (e->len > len) return 1;
    return 0;
}

static key_index *load_key_index(hm_cand_data *d, const char *layout) {
    for (size_t i = 0; i < d->nkeys; i++)
        if (!strcmp(d->keys[i].layout, layout)) return &d->keys[i];
    if (d->nkeys == d->keycap) {
        size_t cap = d->keycap ? d->keycap * 2 : 4;
        key_index *p = realloc(d->keys, cap * sizeof *p);
        if (!p) return NULL;
        d->keys = p; d->keycap = cap;
    }
    key_index *k = &d->keys[d->nkeys++];
    memset(k, 0, sizeof *k);
    k->state = -1;
    snprintf(k->layout, sizeof k->layout, "%s", layout);
    char path[1400];
    snprintf(path, sizeof path, "%s/keys-%s.bin", d->dir, layout);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf) return k;
    rd r = {buf, sz, 0, 1};
    const unsigned char *magic = rd_bytes(&r, 8);
    if (!magic || memcmp(magic, "HMKEY001", 8) != 0) goto fail;
    uint32_t ver = rd_u32(&r);
    if (ver != 1) goto fail;
    uint32_t lidlen = rd_u32(&r);
    if (!r.ok || lidlen == 0 || lidlen > 63) goto fail;
    const unsigned char *lid = rd_bytes(&r, lidlen);
    if (!lid || strncmp((const char *)lid, layout, lidlen) != 0 || strlen(layout) != lidlen) goto fail;
    uint32_t n = rd_u32(&r);
    if (!r.ok || n == 0 || n > d->nwords) goto fail;
    uint32_t spk = rd_u32(&r), ptm = rd_u32(&r);
    (void)spk; (void)ptm;
    k->entries = calloc(n, sizeof *k->entries);
    if (!k->entries) goto fail;
    k->nentries = n;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t len = rd_u8(&r);
        if (!r.ok || len == 0 || len > CAND_MAX_WORD_KEYS_DEFAULT) goto fail;
        const unsigned char *kb = rd_bytes(&r, len);
        uint32_t wid = rd_u32(&r);
        if (!r.ok || !kb || wid >= d->nwords) goto fail;
        if (i && key_entry_cmp(&k->entries[i - 1], kb, len) >= 0) goto fail;
        k->entries[i].key = malloc(len);
        if (!k->entries[i].key) goto fail;
        memcpy(k->entries[i].key, kb, len);
        k->entries[i].len = len;
        k->entries[i].word_id = wid;
    }
    k->word_to_entry = malloc(sizeof(int32_t) * d->nwords);
    if (!k->word_to_entry) goto fail;
    for (uint32_t i = 0; i < d->nwords; i++) k->word_to_entry[i] = -1;
    for (uint32_t i = 0; i < n; i++) k->word_to_entry[k->entries[i].word_id] = (int32_t)i;
    uint32_t nshort = rd_u32(&r);
    if (!r.ok || nshort > 5000) goto fail;
    k->short_lists = nshort ? calloc(nshort, sizeof *k->short_lists) : NULL;
    if (nshort && !k->short_lists) goto fail;
    k->nshort = nshort;
    for (uint32_t i = 0; i < nshort; i++) {
        uint8_t plen = rd_u8(&r);
        const unsigned char *pb = rd_bytes(&r, plen);
        uint32_t cnt = rd_u32(&r);
        if (!r.ok || plen > spk || cnt > n || (plen && !pb)) goto fail;
        short_list *sl = &k->short_lists[i];
        sl->plen = plen;
        if (plen) {
            sl->prefix = malloc(plen);
            if (!sl->prefix) goto fail;
            memcpy(sl->prefix, pb, plen);
        }
        sl->count = cnt;
        sl->indices = cnt ? malloc(sizeof(uint32_t) * cnt) : NULL;
        if (cnt && !sl->indices) goto fail;
        for (uint32_t j = 0; j < cnt; j++) {
            uint32_t idx = rd_u32(&r);
            if (!r.ok || idx >= n) goto fail;
            sl->indices[j] = idx;
        }
    }
    if (!r.ok || r.off != r.n) goto fail;
    free(buf);
    k->state = 1;
    return k;
fail:
    free(buf);
    key_index_free(k);
    snprintf(k->layout, sizeof k->layout, "%s", layout);
    k->state = -1;
    return k;
}

static bool json_num(const cJSON *o, const char *key, double *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble)) return false;
    *out = v->valuedouble;
    return true;
}
static bool json_bool(const cJSON *o, const char *key, bool *out) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsBool(v)) return false;
    *out = cJSON_IsTrue(v);
    return true;
}
static const char *json_str(const cJSON *o, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static int class_idx(const char *name) {
    if (!strcmp(name, "substitution")) return CLS_SUBSTITUTION;
    if (!strcmp(name, "transposition")) return CLS_TRANSPOSITION;
    if (!strcmp(name, "omission")) return CLS_OMISSION;
    if (!strcmp(name, "doubling")) return CLS_DOUBLING;
    if (!strcmp(name, "rare_key_recall")) return CLS_RARE;
    if (!strcmp(name, "boundary_literal")) return CLS_BOUNDARY_LITERAL;
    return -1;
}

static err_model *load_err_model(hm_cand_data *d, const hunmin_ctx *ctx, const char *surface, const char *layout) {
    for (size_t i = 0; i < d->nerrs; i++)
        if (!strcmp(d->errs[i].surface, surface) && !strcmp(d->errs[i].layout, layout)) return &d->errs[i];
    if (d->nerrs == d->errcap) {
        size_t cap = d->errcap ? d->errcap * 2 : 4;
        err_model *p = realloc(d->errs, cap * sizeof *p);
        if (!p) return NULL;
        d->errs = p; d->errcap = cap;
    }
    err_model *e = &d->errs[d->nerrs++];
    memset(e, 0, sizeof *e);
    e->state = -1;
    snprintf(e->surface, sizeof e->surface, "%s", surface);
    snprintf(e->layout, sizeof e->layout, "%s", layout);
    const hm_layout *L = find_layout(ctx, layout);
    if (!L) return e;
    char path[1400];
    snprintf(path, sizeof path, "%s/error-%s-%s.json", d->dir, surface, layout);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf) return e;
    cJSON *root = cJSON_ParseWithLength((const char *)buf, sz);
    free(buf);
    if (!root) return e;
    bool ok = false;
    const char *schema = json_str(root, "schema");
    if (!schema || strcmp(schema, "hunmin.candidate-error/1") != 0) goto done;
    const cJSON *ident = cJSON_GetObjectItemCaseSensitive(root, "identity");
    if (!cJSON_IsObject(ident)) goto done;
    const char *s_surf = json_str(ident, "surface");
    const char *s_lay = json_str(ident, "layout");
    const char *ver = json_str(ident, "model_version");
    if (!s_surf || strcmp(s_surf, surface) != 0 || !s_lay || strcmp(s_lay, layout) != 0 || !ver) goto done;
    snprintf(e->model_version, sizeof e->model_version, "%s", ver);
    double thr = 1.0;
    if (!json_num(ident, "threshold", &thr) || thr <= 0.0 || thr > 100.0) goto done;
    e->threshold = thr;
    const cJSON *cls = cJSON_GetObjectItemCaseSensitive(root, "error_classes");
    if (!cJSON_IsObject(cls)) goto done;
    bool seen[CLS_COUNT] = {false};
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, cls) {
        if (!cJSON_IsObject(it)) goto done;
        int ci = it->string ? class_idx(it->string) : -1;
        if (ci < 0) goto done;
        bool en = false;
        double cost = 0, prior = 0;
        if (!json_bool(it, "enabled", &en) || !json_num(it, "cost", &cost) ||
            !json_num(it, "prior", &prior) || cost < 0.0 || prior <= 0.0) goto done;
        e->classes[ci].enabled = en;
        e->classes[ci].cost = cost;
        e->classes[ci].prior = prior;
        seen[ci] = true;
    }
    for (int ci = 0; ci < CLS_COUNT; ci++) if (!seen[ci]) goto done;
    const cJSON *alpha = cJSON_GetObjectItemCaseSensitive(root, "alphabet");
    if (!cJSON_IsArray(alpha)) goto done;
    cJSON_ArrayForEach(it, alpha) {
        if (!cJSON_IsString(it) || e->nalphabet >= sizeof e->alphabet) goto done;
        uint8_t tok;
        if (!token_from_spelling(L, it->valuestring, &tok, false)) goto done;
        bool dup = false;
        for (size_t k = 0; k < e->nalphabet; k++) if (e->alphabet[k] == tok) dup = true;
        if (dup) goto done;
        e->alphabet[e->nalphabet++] = tok;
    }
    if (e->nalphabet == 0) goto done;
    const cJSON *rare = cJSON_GetObjectItemCaseSensitive(root, "rare_key_recall");
    if (!cJSON_IsObject(rare)) goto done;
    const cJSON *rkeys = cJSON_GetObjectItemCaseSensitive(rare, "rare_keys");
    if (!cJSON_IsArray(rkeys)) goto done;
    cJSON_ArrayForEach(it, rkeys) {
        if (!cJSON_IsString(it) || e->nrare >= sizeof e->rare) goto done;
        uint8_t tok;
        if (!token_from_spelling(L, it->valuestring, &tok, false)) goto done;
        bool in_alpha = false;
        for (size_t k = 0; k < e->nalphabet; k++) if (e->alphabet[k] == tok) in_alpha = true;
        if (!in_alpha) goto done;
        e->rare[e->nrare++] = tok;
    }
    const cJSON *adj = cJSON_GetObjectItemCaseSensitive(root, "adjacency");
    if (!cJSON_IsArray(adj)) goto done;
    /* collect normalized min-cost edges from live rows (heap, not a 576 KB
     * stack frame) */
    double *costs = calloc(65536, sizeof *costs);
    unsigned char *have = calloc(65536, 1);
    if (!costs || !have) { free(costs); free(have); goto done; }
    cJSON_ArrayForEach(it, adj) {
        if (!cJSON_IsObject(it)) { free(costs); free(have); goto done; }
        const char *sa = json_str(it, "a"), *sb = json_str(it, "b");
        double cost = 0;
        bool live = true;
        if (!sa || !sb || !json_num(it, "cost", &cost) || cost < 0.0) { free(costs); free(have); goto done; }
        if (cJSON_GetObjectItemCaseSensitive(it, "live")) {
            if (!json_bool(it, "live", &live)) { free(costs); free(have); goto done; }
        }
        if (!live) continue;
        uint8_t a, b;
        if (!token_from_spelling(L, sa, &a, false) || !token_from_spelling(L, sb, &b, false)) { free(costs); free(have); goto done; }
        if (a == b) continue;
        size_t ab = (size_t)a * 256u + b, ba = (size_t)b * 256u + a;
        if (!have[ab] || cost < costs[ab]) { have[ab] = 1; costs[ab] = cost; }
        if (!have[ba] || cost < costs[ba]) { have[ba] = 1; costs[ba] = cost; }
    }
    for (int a = 0; a < 256; a++) {
        size_t cnt = 0;
        for (int b = 0; b < 256; b++) if (have[(size_t)a * 256u + b]) cnt++;
        if (!cnt) continue;
        e->adj[a] = malloc(cnt * sizeof *e->adj[a]);
        if (!e->adj[a]) { free(costs); free(have); goto done; }
        for (int b = 0; b < 256; b++) if (have[(size_t)a * 256u + b]) {
            e->adj[a][e->nadj[a]].tok = (uint8_t)b;
            e->adj[a][e->nadj[a]].cost = costs[(size_t)a * 256u + b];
            e->nadj[a]++;
        }
    }
    free(costs); free(have);
    ok = true;
done:
    cJSON_Delete(root);
    if (ok) e->state = 1;
    else {
        err_model_free(e);
        snprintf(e->surface, sizeof e->surface, "%s", surface);
        snprintf(e->layout, sizeof e->layout, "%s", layout);
        e->state = -1;
    }
    return e;
}

static bool parse_weights(const cJSON *o, double *a, double *b, double *d, double *g) {
    if (!cJSON_IsObject(o)) return false;
    double va, vb, vd, vg;
    if (!json_num(o, "context", &va) || !json_num(o, "frequency", &vb) ||
        !json_num(o, "recent", &vd) || !json_num(o, "edit_cost", &vg)) return false;
    *a = va; *b = vb; *d = vd; *g = vg;
    return true;
}

static bool parse_profile(const cJSON *pj, const char *surface, const char *layout, rank_entry *re) {
    if (!cJSON_IsObject(pj)) return false;
    const char *kind = json_str(pj, "kind");
    if (!kind) return false;
    int ki = !strcmp(kind, "completion") ? KIND_COMPLETION :
             !strcmp(kind, "correction") ? KIND_CORRECTION : -1;
    if (ki < 0 || re->has[ki]) return false;
    rank_profile *p = &re->prof[ki];
    memset(p, 0, sizeof *p);
    const cJSON *wj = cJSON_GetObjectItemCaseSensitive(pj, "weights");
    if (!parse_weights(wj, &p->a, &p->b, &p->d, &p->g)) return false;
    const cJSON *pwj = cJSON_GetObjectItemCaseSensitive(pj, "provider_weights");
    if (pwj && cJSON_IsObject(pwj)) {
        if (!parse_weights(pwj, &p->pa, &p->pb, &p->pd, &p->pg)) return false;
    } else if (ki == KIND_COMPLETION) {
        p->pa = p->a; p->pb = p->b; p->pd = 1.0; p->pg = p->g;
    } else {
        p->pa = p->a; p->pb = 0.0; p->pd = 0.0; p->pg = p->g;
    }
    const cJSON *bj = cJSON_GetObjectItemCaseSensitive(pj, "bounds");
    if (!cJSON_IsObject(bj)) return false;
    if (!json_num(bj, "candidate_max_word_keys", &p->max_word_keys) ||
        !json_num(bj, "candidate_max_variants", &p->max_variants) ||
        !json_num(bj, "short_prefix_keys", &p->short_prefix_keys) ||
        !json_num(bj, "prefix_top_m", &p->prefix_top_m) ||
        !json_num(bj, "prefix_heap_extra", &p->prefix_heap_extra) ||
        !json_num(bj, "prefix_scan_cap", &p->prefix_scan_cap) ||
        !json_num(bj, "context_top_k", &p->context_top_k) ||
        !json_num(bj, "correction_pool_cap", &p->correction_pool_cap) ||
        !json_num(bj, "extra_key_cost", &p->extra_key_cost)) return false;
    if (p->max_word_keys < 1 || p->max_word_keys > CAND_MAX_WORD_KEYS_DEFAULT ||
        p->max_variants < 1 || p->max_variants > 1048576 ||
        p->short_prefix_keys < 0 || p->short_prefix_keys > 3 ||
        p->prefix_top_m < 1 || p->prefix_top_m > 4096 ||
        p->prefix_heap_extra < 0 || p->prefix_heap_extra > 1024 ||
        p->prefix_scan_cap < 0 || p->prefix_scan_cap > 100000000 ||
        p->context_top_k < 0 || p->context_top_k > 4096 ||
        p->correction_pool_cap < 0 || p->correction_pool_cap > 65536 ||
        p->extra_key_cost < 0 || p->extra_key_cost > 1000) return false;
    (void)surface; (void)layout;
    re->has[ki] = 1;
    return true;
}

static bool load_ranking(hm_cand_data *d) {
    char path[1400];
    snprintf(path, sizeof path, "%s/ranking.json", d->dir);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf) return false;
    cJSON *root = cJSON_ParseWithLength((const char *)buf, sz);
    free(buf);
    if (!root) return false;
    bool ok = false;
    const char *schema = json_str(root, "schema");
    if (!schema || strcmp(schema, "hunmin.candidate-ranking/1") != 0) goto done;
    const cJSON *profs = cJSON_GetObjectItemCaseSensitive(root, "profiles");
    if (!cJSON_IsArray(profs)) goto done;
    const cJSON *pj = NULL;
    cJSON_ArrayForEach(pj, profs) {
        if (!cJSON_IsObject(pj)) goto done;
        const char *surf = json_str(pj, "surface");
        const char *lay = json_str(pj, "layout");
        if (!surf || (strcmp(surf, "physical") && strcmp(surf, "onscreen")) || !lay) goto done;
        int si = !strcmp(surf, "physical") ? SURF_PHYSICAL : SURF_ONSCREEN;
        rank_entry *re = NULL;
        for (size_t i = 0; i < d->nranks; i++)
            if (d->ranks[i].surface == si && !strcmp(d->ranks[i].layout, lay)) { re = &d->ranks[i]; break; }
        if (!re) {
            if (d->nranks == d->rankcap) {
                size_t cap = d->rankcap ? d->rankcap * 2 : 4;
                rank_entry *p = realloc(d->ranks, cap * sizeof *p);
                if (!p) goto done;
                d->ranks = p; d->rankcap = cap;
            }
            re = &d->ranks[d->nranks++];
            memset(re, 0, sizeof *re);
            re->surface = si;
            snprintf(re->layout, sizeof re->layout, "%s", lay);
        }
        if (!parse_profile(pj, surf, lay, re)) goto done;
    }
    for (size_t i = 0; i < d->nranks; i++)
        if (!d->ranks[i].has[0] || !d->ranks[i].has[1]) goto done;
    ok = true;
done:
    cJSON_Delete(root);
    return ok;
}

static void cand_data_clear(hm_cand_data *d) {
    if (!d) return;
    for (uint32_t i = 0; i < d->nwords; i++) free(d->words[i].text);
    free(d->words);
    free(d->unigram_top);
    for (uint32_t i = 0; i < d->nbi; i++) free(d->bi[i].pairs);
    free(d->bi);
    for (uint32_t i = 0; i < d->ntri; i++) free(d->tri[i].pairs);
    free(d->tri);
    for (size_t i = 0; i < d->nkeys; i++) key_index_free(&d->keys[i]);
    free(d->keys);
    for (size_t i = 0; i < d->nerrs; i++) err_model_free(&d->errs[i]);
    free(d->errs);
    free(d->ranks);
    memset(d, 0, sizeof *d);
    d->state = -1;
}

static const char *surface_name(int s) { return s == SURF_ONSCREEN ? "onscreen" : "physical"; }

static hm_cand_data *cand_data_ensure(hunmin_ctx *ctx) {
    if (!ctx) return NULL;
    if (ctx->cand) return ctx->cand->state == 1 ? ctx->cand : NULL;
    hm_cand_data *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    ctx->cand = d;
    d->state = -1;
    const char *const *dirs = NULL;
    int nd = hm_data_dirs(ctx, &dirs);
    char path[1400];
    bool found = false;
    for (int i = 0; i < nd; i++) {
        snprintf(path, sizeof path, "%s/candidate/lexicon.bin", dirs[i]);
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            snprintf(d->dir, sizeof d->dir, "%s/candidate", dirs[i]);
            found = true;
            break;
        }
    }
    if (!found) return NULL;
    /* meta.json carries the public model/rule version; absent/invalid is a
     * fail-closed data error, not an empty success. */
    snprintf(path, sizeof path, "%s/meta.json", d->dir);
    size_t msz = 0;
    unsigned char *mb = read_file_all(path, &msz);
    if (!mb) return NULL;
    cJSON *meta = cJSON_ParseWithLength((const char *)mb, msz);
    free(mb);
    if (!meta) return NULL;
    const char *mv = json_str(meta, "model_version");
    bool meta_ok = mv && *mv;
    if (meta_ok) snprintf(d->meta_version, sizeof d->meta_version, "%s", mv);
    cJSON_Delete(meta);
    if (!meta_ok) return NULL;
    snprintf(path, sizeof path, "%s/lexicon.bin", d->dir);
    if (!read_lexicon(path, d)) { cand_data_clear(d); return NULL; }
    if (!load_ranking(d)) { cand_data_clear(d); return NULL; }
    d->state = 1;
    return d;
}

void hm_cand_data_free(struct hm_cand_data *d) {
    if (!d) return;
    cand_data_clear(d);
    free(d);
}


/* -------------------------------------------------------- M1 absolute discount */
static int find_word_id(const hm_cand_data *d, const char *nfc_word) {
    if (!d || !nfc_word) return -1;
    uint32_t lo = 0, hi = d->nwords;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(d->words[mid].text, nfc_word);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid;
        else return (int)mid;
    }
    return -1;
}

static const ctx_pair *pair_find(const ctx_pair *pairs, uint32_t n, uint32_t wid) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (pairs[mid].word_id < wid) lo = mid + 1;
        else if (pairs[mid].word_id > wid) hi = mid;
        else return &pairs[mid];
    }
    return NULL;
}
static const bi_ctx *bi_find(const hm_cand_data *d, uint32_t prev) {
    uint32_t lo = 0, hi = d->nbi;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->bi[mid].prev < prev) lo = mid + 1;
        else if (d->bi[mid].prev > prev) hi = mid;
        else return &d->bi[mid];
    }
    return NULL;
}
static const tri_ctx *tri_find(const hm_cand_data *d, uint32_t a, uint32_t b) {
    uint32_t lo = 0, hi = d->ntri;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const tri_ctx *c = &d->tri[mid];
        if (c->a < a || (c->a == a && c->b < b)) lo = mid + 1;
        else if (c->a > a || (c->a == a && c->b > b)) hi = mid;
        else return c;
    }
    return NULL;
}

static double m1_prob(const hm_cand_data *d, int prev2_id, int prev1_id, uint32_t wid) {
    if (!d || wid >= d->nwords || d->total_freq == 0) return 0.0;
    double p_uni = (double)d->words[wid].freq / (double)d->total_freq;
    if (p_uni <= 0.0) p_uni = 1e-300;
    double p2 = p_uni;
    if (prev1_id >= 0 && (uint32_t)prev1_id < d->nwords) {
        const bi_ctx *b = bi_find(d, (uint32_t)prev1_id);
        if (b && b->total > 0) {
            double lam = CAND_ABS_DISCOUNT * (double)b->distinct / (double)b->total;
            if (lam > 1.0) lam = 1.0;
            const ctx_pair *pr = pair_find(b->pairs, b->distinct, wid);
            double cnt = pr ? (double)pr->count : 0.0;
            double numer = cnt > CAND_ABS_DISCOUNT ? cnt - CAND_ABS_DISCOUNT : 0.0;
            p2 = numer / (double)b->total + lam * p_uni;
        }
    }
    double p3 = p2;
    if (prev2_id >= 0 && prev1_id >= 0 && (uint32_t)prev2_id < d->nwords && (uint32_t)prev1_id < d->nwords) {
        const tri_ctx *t = tri_find(d, (uint32_t)prev2_id, (uint32_t)prev1_id);
        if (t && t->total > 0) {
            double lam = CAND_ABS_DISCOUNT * (double)t->distinct / (double)t->total;
            if (lam > 1.0) lam = 1.0;
            const ctx_pair *pr = pair_find(t->pairs, t->distinct, wid);
            double cnt = pr ? (double)pr->count : 0.0;
            double numer = cnt > CAND_ABS_DISCOUNT ? cnt - CAND_ABS_DISCOUNT : 0.0;
            p3 = numer / (double)t->total + lam * p2;
        }
    }
    return p3 > 0.0 ? p3 : 1e-300;
}

/* --------------------------------------------------------------- layer state */
typedef struct {
    uint8_t key[64];
    uint8_t klen;
} variant_key;

typedef struct {
    int has_edit;
    double cost;
    int cause;
    int first_error;
    uint8_t rare_tok;
    uint8_t rare_valid;
} edit_info;

typedef struct {
    uint32_t wid;
    int completion;
    int cause;
    int first_error;
    double edit_cost;
    int has_edit;
    double rare_class_cost;
    double rare_prior;
    uint8_t rare_tok;
    uint8_t rare_valid;
    int protected_src; /* exact/context/recent: never dropped by correction cap */
    int source_mask;   /* 1 exact, 2 prefix, 4 context, 8 recent, 16 correction */
    int dropped;
    double rare_mult;
    const uint8_t *key;
    uint8_t klen;
    const char *word_nfc;
    uint32_t pub_freq;
    double score;
    double sort_freq;
    double feat_context, feat_frequency, feat_recent, feat_edit_cost, feat_distance0;
    double personal_count;
    double recent_flag;
    unsigned guard;
} pool_item;

struct cand_entry {
    uint32_t word_id;
    char *text_nfd;
    int kind;
    int cause;
    int first_error;
    unsigned guard;
    double edit_cost, frequency, recent, context, distance0;
    double score;
};

typedef struct hm_cand_layer hm_cand_layer;
struct hm_cand_layer {
    unsigned gen;
    bool suspended;
    int surface, max_n, edit_radius, min_margin_milli;
    int shown_max, show_exact;
    int guard_dist0, guard_suppress_valid;
    int select_key, select_shift;
    uint8_t *wkeys;
    size_t nwkeys, wkeycap;
    bool keys_bad;
    char *prefix;
    size_t prefix_len, prefix_cap;
    int prefix_valid; /* -1 unknown, 0 invalid, 1 valid; rechecked each refresh */
    char *ctx_words[2];
    int nctx;
    hunmin_candidate_personal_state prov;
    bool prov_set;
    hm_prov_lock prov_lock;
    int count;
    unsigned list_gen;
    unsigned list_guard;
    double margin;
    double margin_offset;
    struct cand_entry entries[16];
    char version_out[192];
    char *typed_buf;
    size_t typed_cap;
    void (*prov_detach)(void *, hunmin_buffered_preedit *);
    void *prov_detach_user;
};

static bool layer_buf_reserve(char **p, size_t *cap, size_t need) {
    if (need <= *cap) return true;
    size_t n = *cap ? *cap : 64;
    while (n < need) n *= 2;
    char *q = realloc(*p, n);
    if (!q) return false;
    *p = q; *cap = n;
    return true;
}

static void clear_entries(hm_cand_layer *c) {
    for (int i = 0; i < c->count; i++) {
        free(c->entries[i].text_nfd);
        c->entries[i].text_nfd = NULL;
    }
    c->count = 0;
    c->list_gen = 0;
    c->margin = NAN;
    c->list_guard = 0;
    c->margin_offset = 0.0;
}

void hm_cand_clear_list(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    clear_entries(l->cand);
}

void hm_cand_invalidate(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    l->cand->gen++;
    l->cand->count = 0;
    l->cand->list_gen = 0;
    l->cand->margin = NAN;
    l->cand->list_guard = 0;
    l->cand->margin_offset = 0.0;
    /* free entry texts without touching gen */
    for (int i = 0; i < 16; i++) {
        free(l->cand->entries[i].text_nfd);
        l->cand->entries[i].text_nfd = NULL;
    }
}

static void clear_word_state(hm_cand_layer *c) {
    c->nwkeys = 0;
    c->keys_bad = false;
    c->prefix_len = 0;
    if (c->prefix) c->prefix[0] = 0;
    c->prefix_valid = -1;
    if (c->typed_buf) c->typed_buf[0] = 0;
}

static void clear_context(hm_cand_layer *c) {
    free(c->ctx_words[0]); free(c->ctx_words[1]);
    c->ctx_words[0] = c->ctx_words[1] = NULL;
    c->nctx = 0;
}

void hm_cand_layer_init(hunmin_buffered_preedit *l) {
    if (!l) return;
    hm_cand_layer *c = calloc(1, sizeof *c);
    if (!c) { l->cand = NULL; return; }
    c->gen = 1;
    c->surface = SURF_PHYSICAL;
    c->max_n = 5;
    c->edit_radius = 1;
    c->min_margin_milli = 0;
    /* #308 trial provisional default (not a ruling): show up to two entries. */
    c->shown_max = 2;
    c->show_exact = 0;
    c->guard_dist0 = 1;
    c->guard_suppress_valid = 0;
    c->select_key = 0;
    c->select_shift = 0;
    c->margin = NAN;
    c->prefix_valid = -1;
    l->cand = c;
}

void hm_cand_layer_free(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    hm_cand_layer *c = l->cand;
    hm_prov_lock_acquire(&c->prov_lock);
    void (*detach_cb)(void *, hunmin_buffered_preedit *) = c->prov_detach;
    void *detach_user = c->prov_detach_user;
    c->prov_detach = NULL;
    c->prov_detach_user = NULL;
    hm_prov_lock_release(&c->prov_lock);
    if (detach_cb) detach_cb(detach_user, l);
    clear_entries(c);
    for (int i = 0; i < 16; i++) { free(c->entries[i].text_nfd); c->entries[i].text_nfd = NULL; }
    free(c->wkeys);
    free(c->prefix);
    free(c->typed_buf);
    clear_context(c);
    free(c);
    l->cand = NULL;
}

static bool layer_prefix_append(hm_cand_layer *c, const char *s) {
    if (!s || !*s) return true;
    size_t n = strlen(s);
    if (!layer_buf_reserve(&c->prefix, &c->prefix_cap, c->prefix_len + n + 1)) {
        c->keys_bad = true; /* fail closed: a lost client prefix cannot bound a replacement */
        return false;
    }
    memcpy(c->prefix + c->prefix_len, s, n);
    c->prefix_len += n;
    c->prefix[c->prefix_len] = 0;
    c->prefix_valid = -1;
    return true;
}

void hm_cand_on_key(hunmin_buffered_preedit *l, uint32_t base, uint32_t shift) {
    if (!l || !l->cand) return;
    hm_cand_layer *c = l->cand;
    if (base == 0x08) { c->keys_bad = true; return; }
    const hm_layout *L = l->hangul_mode && l->ctx ? find_layout(l->ctx, l->hangul_id) : NULL;
    uint8_t tok = 0;
    if (!L || !L->composes_hangul || !canonical_token(L, base, shift, &tok)) {
        c->keys_bad = true;
        return;
    }
    if (c->nwkeys == c->wkeycap) {
        size_t cap = c->wkeycap ? c->wkeycap * 2 : 32;
        uint8_t *p = realloc(c->wkeys, cap);
        if (!p) { c->keys_bad = true; return; }
        c->wkeys = p; c->wkeycap = cap;
    }
    c->wkeys[c->nwkeys++] = tok;
}

void hm_cand_on_backspace(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    l->cand->keys_bad = true;
    hm_cand_invalidate(l);
}

void hm_cand_on_delivered(hunmin_buffered_preedit *l, const char *text) {
    if (!l || !l->cand || !text || !*text) return;
    layer_prefix_append(l->cand, text);
}

void hm_cand_on_take_word(hunmin_buffered_preedit *l, const char *text) {
    if (!l || !l->cand) return;
    if (text && *text) layer_prefix_append(l->cand, text);
    hm_cand_invalidate(l);
}

void hm_cand_on_word_flush_half(hunmin_buffered_preedit *l, const char *delivered) {
    if (!l || !l->cand) return;
    if (delivered && *delivered) layer_prefix_append(l->cand, delivered);
    clear_context(l->cand); /* §2.1: word-cap flush clears the context ring */
    hm_cand_invalidate(l);
}

static void add_context_word(hm_cand_layer *c, const char *utf8) {
    if (!c || !utf8 || !*utf8) return;
    char *nfc = normalize_nfc(utf8);
    if (!nfc) return;
    if (strlen(nfc) > CAND_CONTEXT_WORD_CAP) { free(nfc); return; }
    if (c->nctx == 0) {
        c->ctx_words[0] = nfc;
        c->nctx = 1;
    } else if (c->nctx == 1) {
        c->ctx_words[1] = nfc;
        c->nctx = 2;
    } else {
        free(c->ctx_words[0]);
        c->ctx_words[0] = c->ctx_words[1];
        c->ctx_words[1] = nfc;
    }
}

void hm_cand_on_boundary(hunmin_buffered_preedit *l, const char *flushed, bool delivered_hangul) {
    if (!l || !l->cand) return;
    hm_cand_layer *c = l->cand;
    if (delivered_hangul) {
        /* Full composing word = already delivered prefix + held word + flushed. */
        sbuf full = {0};
        if (c->prefix && c->prefix_len) sbuf_append_n(&full, c->prefix, c->prefix_len);
        if (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->word && l->wordlen)
            sbuf_append_n(&full, l->word, l->wordlen);
        if (flushed && *flushed) sbuf_append(&full, flushed);
        if (full.p && full.n) add_context_word(c, full.p);
        sbuf_free(&full);
    }
    clear_word_state(c);
    hm_cand_invalidate(l);
}

void hm_cand_on_reset(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    hm_prov_lock_acquire(&l->cand->prov_lock);
    void (*detach_cb)(void *, hunmin_buffered_preedit *) = l->cand->prov_detach;
    void *detach_user = l->cand->prov_detach_user;
    l->cand->prov_detach = NULL;
    l->cand->prov_detach_user = NULL;
    hm_prov_lock_release(&l->cand->prov_lock);
    if (detach_cb) detach_cb(detach_user, l);
    clear_word_state(l->cand);
    clear_context(l->cand);
    l->cand->suspended = false;
    hm_cand_invalidate(l);
}

void hm_cand_on_external_text(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    clear_word_state(l->cand);
    clear_context(l->cand);
    hm_cand_invalidate(l);
}

void hm_cand_on_layout_change(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    clear_word_state(l->cand);
    clear_context(l->cand);
    hm_cand_invalidate(l);
}

void hm_cand_on_choose_done(hunmin_buffered_preedit *l, const char *full_word) {
    if (!l || !l->cand) return;
    if (full_word && *full_word) add_context_word(l->cand, full_word);
    clear_word_state(l->cand);
    hm_cand_invalidate(l);
}

void hm_cand_on_delete_all(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    clear_word_state(l->cand);
    hm_cand_invalidate(l);
}

int hm_cand_prefix_empty(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 1;
    return l->cand->prefix_len == 0;
}

uint32_t hm_cand_lexicon_count(const hunmin_buffered_preedit *l) {
    if (!l || !l->ctx) return 0;
    hm_cand_data *d = cand_data_ensure(l->ctx);
    return d ? d->nwords : 0;
}

const char *hm_cand_lexicon_word(const hunmin_buffered_preedit *l, uint32_t word_id) {
    if (!l || !l->ctx) return NULL;
    hm_cand_data *d = cand_data_ensure(l->ctx);
    if (!d || word_id >= d->nwords) return NULL;
    return d->words[word_id].text;
}

/* Read-only loaded-lexicon accessors: never trigger lazy data load or mutate
 * the context, safe off the layer-owning thread under the attach handshake. */
uint32_t hm_cand_lexicon_count_loaded(const hunmin_buffered_preedit *l) {
    if (!l || !l->ctx || !l->ctx->cand || l->ctx->cand->state != 1) return 0;
    return l->ctx->cand->nwords;
}
const char *hm_cand_lexicon_word_loaded(const hunmin_buffered_preedit *l,
                                        uint32_t word_id) {
    if (!l || !l->ctx || !l->ctx->cand || l->ctx->cand->state != 1) return NULL;
    hm_cand_data *d = l->ctx->cand;
    if (word_id >= d->nwords) return NULL;
    return d->words[word_id].text;
}

void hm_cand_set_provider_detach(hunmin_buffered_preedit *l,
                                 void (*cb)(void *, hunmin_buffered_preedit *),
                                 void *user) {
    if (!l || !l->cand) return;
    hm_prov_lock_acquire(&l->cand->prov_lock);
    l->cand->prov_detach = cb;
    l->cand->prov_detach_user = user;
    hm_prov_lock_release(&l->cand->prov_lock);
}

/* -------------------------------------------------------------- accessors */
static bool accessor_ok(const hunmin_buffered_preedit *l, int i) {
    return l && l->cand && i >= 0 && i < l->cand->count && l->cand->list_gen == l->cand->gen;
}
static const char *cause_name(int c) {
    switch (c) {
    case CAUSE_NONE: return "none";
    case CAUSE_SUBSTITUTION: return "substitution";
    case CAUSE_OMISSION: return "omission";
    case CAUSE_INSERTION: return "insertion";
    case CAUSE_DOUBLING: return "doubling";
    case CAUSE_TRANSPOSITION: return "transposition";
    case CAUSE_RARE_KEY_RECALL: return "rare_key_recall";
    default: return "";
    }
}

/* --------------------------------------------------------- key index search */
static int key_cmp_u(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t m = alen < blen ? alen : blen;
    int c = m ? memcmp(a, b, m) : 0;
    if (c) return c;
    return alen < blen ? -1 : alen > blen ? 1 : 0;
}
static int key_index_exact(const key_index *k, const uint8_t *key, size_t len) {
    uint32_t lo = 0, hi = k->nentries;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = key_cmp_u(k->entries[mid].key, k->entries[mid].len, key, len);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid;
        else return (int)mid;
    }
    return -1;
}
static uint32_t key_index_lower(const key_index *k, const uint8_t *prefix, size_t plen) {
    uint32_t lo = 0, hi = k->nentries;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = key_cmp_u(k->entries[mid].key, k->entries[mid].len, prefix, plen);
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
static bool key_starts(const key_entry *e, const uint8_t *prefix, size_t plen) {
    return e->len >= plen && memcmp(e->key, prefix, plen) == 0;
}
static void key_index_prefix_range(const key_index *k, const uint8_t *prefix, size_t plen,
                                   uint32_t *lo_out, uint32_t *hi_out) {
    if (plen > CAND_MAX_WORD_KEYS_DEFAULT) { *lo_out = 0; *hi_out = 0; return; }
    uint32_t lo = key_index_lower(k, prefix, plen);
    uint32_t hi;
    if (plen == 0) {
        hi = k->nentries;
    } else {
        uint8_t next[65];
        memcpy(next, prefix, plen);
        size_t n = plen;
        while (n > 0 && next[n - 1] == 0xff) n--;
        if (n == 0) {
            hi = k->nentries;
        } else {
            next[n - 1]++;
            hi = key_index_lower(k, next, n);
        }
    }
    if (hi < lo) hi = lo;
    *lo_out = lo; *hi_out = hi;
}
static const short_list *short_lookup(const key_index *k, const uint8_t *prefix, size_t plen) {
    for (uint32_t i = 0; i < k->nshort; i++) {
        const short_list *s = &k->short_lists[i];
        if (s->plen == plen && (plen == 0 || memcmp(s->prefix, prefix, plen) == 0)) return s;
    }
    return NULL;
}

/* ------------------------------------------------------ single-edit classification */
static double class_cost_base(const err_model *err, int ci) {
    const err_class *c = &err->classes[ci];
    if (!c->enabled) return INFINITY;
    return c->cost - log(c->prior);
}
static bool adj_lookup(const err_model *err, uint8_t from, uint8_t to, double *cost) {
    if (!err) return false;
    for (size_t i = 0; i < err->nadj[from]; i++)
        if (err->adj[from][i].tok == to) { *cost = err->adj[from][i].cost; return true; }
    return false;
}
static int cause_rank(int cause) {
    switch (cause) {
    case CAUSE_SUBSTITUTION: return 0;
    case CAUSE_TRANSPOSITION: return 1;
    case CAUSE_OMISSION: return 2;
    case CAUSE_INSERTION: return 3;
    case CAUSE_DOUBLING: return 4;
    case CAUSE_RARE_KEY_RECALL: return 5;
    default: return 6;
    }
}
static bool rare_contains(const err_model *err, uint8_t tok) {
    for (size_t i = 0; i < err->nrare; i++) if (err->rare[i] == tok) return true;
    return false;
}
/* Compare K with T after deleting index del from K: K length T+1. */
static bool equals_without(const uint8_t *K, size_t klen, size_t del, const uint8_t *T, size_t tlen) {
    if (klen != tlen + 1 || del >= klen) return false;
    if (del && memcmp(K, T, del) != 0) return false;
    if (klen - del - 1 && memcmp(K + del + 1, T + del, klen - del - 1) != 0) return false;
    return true;
}
static bool equal_without_from_T(const uint8_t *T, size_t tlen, size_t del, const uint8_t *K, size_t klen) {
    return equals_without(T, tlen, del, K, klen);
}

/* Does one live edit transform typed T into intended K? Fills edit_info. */
static bool classify_single_edit(const err_model *err, const uint8_t *T, size_t L,
                                 const uint8_t *K, size_t Klen, int edit_radius, edit_info *out) {
    if (!err || edit_radius <= 0) return false;
    if (L == Klen && memcmp(T, K, L) == 0) return false;
    bool found = false;
    edit_info best;
    memset(&best, 0, sizeof best);
    double threshold = err->threshold + 1e-9;
#define CONSIDER(costv, causv, firstv, raretok) do { \
        double _c = (costv); \
        if (_c <= threshold && (!found || _c < best.cost - 1e-12 || \
            (fabs(_c - best.cost) <= 1e-12 && cause_rank(causv) < cause_rank(best.cause)))) { \
            found = true; best.has_edit = 1; best.cost = _c; best.cause = (causv); \
            best.first_error = (firstv); best.rare_tok = (raretok); best.rare_valid = ((causv) == CAUSE_RARE_KEY_RECALL); \
        } \
    } while (0)
    if (L == Klen) {
        size_t first = L, second = L, diffs = 0;
        for (size_t i = 0; i < L; i++) {
            if (T[i] != K[i]) {
                if (diffs == 0) first = i;
                else if (diffs == 1) second = i;
                diffs++;
            }
        }
        if (diffs == 1) {
            double row = 0.0;
            if (adj_lookup(err, T[first], K[first], &row) && err->classes[CLS_SUBSTITUTION].enabled) {
                double c = row * err->classes[CLS_SUBSTITUTION].cost - log(err->classes[CLS_SUBSTITUTION].prior);
                CONSIDER(c, CAUSE_SUBSTITUTION, (int)first, 0);
            }
            if (rare_contains(err, K[first]) && err->classes[CLS_RARE].enabled) {
                double c = class_cost_base(err, CLS_RARE);
                CONSIDER(c, CAUSE_RARE_KEY_RECALL, (int)first, K[first]);
            }
        } else if (diffs == 2 && second == first + 1 && T[first] == K[second] && T[second] == K[first]) {
            if (err->classes[CLS_TRANSPOSITION].enabled) {
                double c = class_cost_base(err, CLS_TRANSPOSITION);
                CONSIDER(c, CAUSE_TRANSPOSITION, (int)first, 0);
            }
        }
    } else if (Klen == L + 1) {
        for (size_t i = 0; i < Klen; i++) {
            if (!equals_without(K, Klen, i, T, L)) continue;
            bool dbl = (i > 0 && K[i - 1] == K[i]) || (i + 1 < Klen && K[i + 1] == K[i]);
            int ci = dbl ? CLS_DOUBLING : CLS_OMISSION;
            int cause = dbl ? CAUSE_DOUBLING : CAUSE_OMISSION;
            if (err->classes[ci].enabled) CONSIDER(class_cost_base(err, ci), cause, (int)i, 0);
        }
    } else if (L == Klen + 1) {
        for (size_t i = 0; i < L; i++) {
            if (!equal_without_from_T(T, L, i, K, Klen)) continue;
            bool dbl = (i > 0 && T[i - 1] == T[i]) || (i + 1 < L && T[i + 1] == T[i]);
            int ci = dbl ? CLS_DOUBLING : CLS_OMISSION;
            int cause = dbl ? CAUSE_DOUBLING : CAUSE_INSERTION;
            if (err->classes[ci].enabled) CONSIDER(class_cost_base(err, ci), cause, (int)i, 0);
        }
    }
#undef CONSIDER
    if (found && out) *out = best;
    return found;
}

/* ------------------------------------------------------------ variant table */
typedef struct {
    variant_key key;
    edit_info info;
    int used;
} vmap_slot;
typedef struct {
    vmap_slot *slots;
    size_t cap, n;
} vmap;
static uint64_t fnv1a(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}
static void vmap_free(vmap *v) { free(v->slots); v->slots = NULL; v->cap = v->n = 0; }
static bool vmap_grow(vmap *v) {
    size_t cap = v->cap ? v->cap * 2 : 64;
    vmap_slot *ns = calloc(cap, sizeof *ns);
    if (!ns) return false;
    for (size_t i = 0; i < v->cap; i++) {
        if (!v->slots[i].used) continue;
        size_t mask = cap - 1;
        size_t j = (size_t)fnv1a(v->slots[i].key.key, v->slots[i].key.klen) & mask;
        while (ns[j].used) j = (j + 1) & mask;
        ns[j] = v->slots[i];
    }
    free(v->slots);
    v->slots = ns; v->cap = cap;
    return true;
}
static void vmap_add(vmap *v, const uint8_t *key, size_t klen, const edit_info *info) {
    if (klen == 0 || klen > 64) return;
    if (!v->cap && !vmap_grow(v)) return;
    if ((v->n + 1) * 10 > v->cap * 6 && !vmap_grow(v)) return;
    size_t mask = v->cap - 1;
    size_t j = (size_t)fnv1a(key, klen) & mask;
    while (v->slots[j].used) {
        if (v->slots[j].key.klen == klen && memcmp(v->slots[j].key.key, key, klen) == 0) {
            edit_info *old = &v->slots[j].info;
            if (info->cost < old->cost - 1e-12 ||
                (fabs(info->cost - old->cost) <= 1e-12 && cause_rank(info->cause) < cause_rank(old->cause))) {
                *old = *info;
            }
            return;
        }
        j = (j + 1) & mask;
    }
    v->slots[j].used = 1;
    v->slots[j].key.klen = (uint8_t)klen;
    memcpy(v->slots[j].key.key, key, klen);
    v->slots[j].info = *info;
    v->n++;
}

/* Generate all live radius-1 variants from T; abort (return false) when the
 * candidate_max_variants guard is exceeded. Prefix/exact/context/recent are
 * unaffected by this abort. */
static bool generate_variants(const err_model *err, const uint8_t *T, size_t L,
                              size_t max_variants, vmap *vm) {
    if (!err || L > CAND_MAX_WORD_KEYS_DEFAULT) return false;
    double thr = err->threshold + 1e-9;
    size_t attempts = 0;
    bool aborted = false;
    uint8_t K[66];
#define ATTEMPT_OK() do { if (++attempts > max_variants) { aborted = true; break; } } while (0)
    double subst_base = err->classes[CLS_SUBSTITUTION].enabled ? err->classes[CLS_SUBSTITUTION].cost : 0.0;
    double subst_prior = err->classes[CLS_SUBSTITUTION].prior;
    /* adjacency substitution */
    if (err->classes[CLS_SUBSTITUTION].enabled) {
        for (size_t pos = 0; pos < L && !aborted; pos++) {
            uint8_t orig = T[pos];
            for (size_t ai = 0; ai < err->nadj[orig]; ai++) {
                if (err->adj[orig][ai].tok == orig) continue;
                if (++attempts > max_variants) { aborted = true; break; }
                double row = err->adj[orig][ai].cost;
                double c = row * subst_base - log(subst_prior);
                if (c > thr) continue;
                memcpy(K, T, L);
                K[pos] = err->adj[orig][ai].tok;
                edit_info ei = {0};
                ei.has_edit = 1; ei.cost = c; ei.cause = CAUSE_SUBSTITUTION; ei.first_error = (int)pos;
                vmap_add(vm, K, L, &ei);
            }
        }
    }
    /* rare-key recall: typed key -> rare key */
    if (!aborted && err->classes[CLS_RARE].enabled && err->nrare) {
        for (size_t pos = 0; pos < L && !aborted; pos++) {
            for (size_t ri = 0; ri < err->nrare; ri++) {
                if (err->rare[ri] == T[pos]) continue;
                if (++attempts > max_variants) { aborted = true; break; }
                double c = class_cost_base(err, CLS_RARE);
                if (c > thr) continue;
                memcpy(K, T, L);
                K[pos] = err->rare[ri];
                edit_info ei = {0};
                ei.has_edit = 1; ei.cost = c; ei.cause = CAUSE_RARE_KEY_RECALL; ei.first_error = (int)pos;
                ei.rare_tok = err->rare[ri]; ei.rare_valid = 1;
                vmap_add(vm, K, L, &ei);
            }
        }
    }
    /* transposition as one edit */
    if (!aborted && L >= 2 && err->classes[CLS_TRANSPOSITION].enabled) {
        double c = class_cost_base(err, CLS_TRANSPOSITION);
        for (size_t pos = 0; pos + 1 < L && !aborted; pos++) {
            if (++attempts > max_variants) { aborted = true; break; }
            if (T[pos] == T[pos + 1] || c > thr) continue;
            memcpy(K, T, L);
            K[pos] = T[pos + 1]; K[pos + 1] = T[pos];
            edit_info ei = {0};
            ei.has_edit = 1; ei.cost = c; ei.cause = CAUSE_TRANSPOSITION; ei.first_error = (int)pos;
            vmap_add(vm, K, L, &ei);
        }
    }
    /* deletion: typed extra key -> cause insertion, or doubling if adjacent same */
    if (!aborted && L >= 2) {
        for (size_t pos = 0; pos < L && !aborted; pos++) {
            if (++attempts > max_variants) { aborted = true; break; }
            bool dbl = (pos > 0 && T[pos - 1] == T[pos]) || (pos + 1 < L && T[pos + 1] == T[pos]);
            int ci = dbl ? CLS_DOUBLING : CLS_OMISSION;
            int cause = dbl ? CAUSE_DOUBLING : CAUSE_INSERTION;
            if (!err->classes[ci].enabled) continue;
            double c = class_cost_base(err, ci);
            if (c > thr) continue;
            memcpy(K, T, pos);
            memcpy(K + pos, T + pos + 1, L - pos - 1);
            edit_info ei = {0};
            ei.has_edit = 1; ei.cost = c; ei.cause = cause; ei.first_error = (int)pos;
            vmap_add(vm, K, L - 1, &ei);
        }
    }
    /* insertion: omitted intended key -> cause omission, or doubling if adjacent same */
    if (!aborted && err->nalphabet) {
        for (size_t pos = 0; pos <= L && !aborted; pos++) {
            for (size_t ai = 0; ai < err->nalphabet; ai++) {
                if (++attempts > max_variants) { aborted = true; break; }
                uint8_t tok = err->alphabet[ai];
                bool dbl = (pos > 0 && T[pos - 1] == tok) || (pos < L && T[pos] == tok);
                int ci = dbl ? CLS_DOUBLING : CLS_OMISSION;
                int cause = dbl ? CAUSE_DOUBLING : CAUSE_OMISSION;
                if (!err->classes[ci].enabled) continue;
                double c = class_cost_base(err, ci);
                if (c > thr) continue;
                memcpy(K, T, pos);
                K[pos] = tok;
                memcpy(K + pos + 1, T + pos, L - pos);
                edit_info ei = {0};
                ei.has_edit = 1; ei.cost = c; ei.cause = cause; ei.first_error = (int)pos;
                vmap_add(vm, K, L + 1, &ei);
            }
        }
    }
#undef ATTEMPT_OK
    if (aborted) { vmap_free(vm); return false; }
    return true;
}

/* ----------------------------------------------------------------- pool */
typedef struct {
    pool_item *items;
    size_t n, cap;
    uint32_t *hkeys; /* word_id + 1, 0 = empty */
    int32_t *hvals;
    size_t hcap;
} cand_pool;

static void pool_free(cand_pool *p) {
    free(p->items); free(p->hkeys); free(p->hvals);
    memset(p, 0, sizeof *p);
}
static bool pool_rehash(cand_pool *p, size_t cap) {
    uint32_t *hk = calloc(cap, sizeof *hk);
    int32_t *hv = calloc(cap, sizeof *hv);
    if (!hk || !hv) { free(hk); free(hv); return false; }
    size_t mask = cap - 1;
    for (size_t i = 0; i < p->n; i++) {
        uint32_t k = p->items[i].wid + 1;
        size_t j = ((uint32_t)k * 2654435761u) & mask;
        while (hk[j]) j = (j + 1) & mask;
        hk[j] = k; hv[j] = (int32_t)i;
    }
    free(p->hkeys); free(p->hvals);
    p->hkeys = hk; p->hvals = hv; p->hcap = cap;
    return true;
}
static pool_item *pool_add(cand_pool *p, const hm_cand_data *d, uint32_t wid, const key_index *ki, int entry_idx) {
    if (!p->hcap && !pool_rehash(p, 128)) return NULL;
    if ((p->n + 1) * 10 > p->hcap * 6 && !pool_rehash(p, p->hcap * 2)) return NULL;
    size_t mask = p->hcap - 1;
    uint32_t hk = wid + 1;
    size_t j = ((uint32_t)hk * 2654435761u) & mask;
    while (p->hkeys[j]) {
        if (p->hkeys[j] == hk) return &p->items[p->hvals[j]];
        j = (j + 1) & mask;
    }
    if (p->n == p->cap) {
        size_t cap = p->cap ? p->cap * 2 : 128;
        pool_item *ni = realloc(p->items, cap * sizeof *ni);
        if (!ni) return NULL;
        p->items = ni; p->cap = cap;
    }
    int32_t idx = (int32_t)p->n++;
    p->hkeys[j] = hk; p->hvals[j] = idx;
    pool_item *it = &p->items[idx];
    memset(it, 0, sizeof *it);
    it->wid = wid;
    it->key = ki->entries[entry_idx].key;
    it->klen = ki->entries[entry_idx].len;
    it->word_nfc = d->words[wid].text;
    it->pub_freq = d->words[wid].freq;
    it->edit_cost = 0.0;
    it->rare_mult = 1.0;
    return it;
}

/* provider overlay context */
typedef struct {
    bool active;
    bool failed;
    const hunmin_candidate_personal_state *p;
    uint32_t *recent;
    size_t nrecent, caprecent;
} prov_run;

static void prov_emit(void *ctx, uint32_t word_id) {
    prov_run *pr = ctx;
    if (!pr || pr->nrecent >= 200000) return;
    if (pr->nrecent == pr->caprecent) {
        size_t cap = pr->caprecent ? pr->caprecent * 2 : 64;
        uint32_t *p = realloc(pr->recent, cap * sizeof *p);
        if (!p) return;
        pr->recent = p; pr->caprecent = cap;
    }
    pr->recent[pr->nrecent++] = word_id;
}
static int u32_cmp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}
static bool recent_contains(const prov_run *pr, uint32_t wid) {
    if (!pr || !pr->active || !pr->recent || !pr->nrecent) return false;
    size_t lo = 0, hi = pr->nrecent;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (pr->recent[mid] < wid) lo = mid + 1;
        else if (pr->recent[mid] > wid) hi = mid;
        else return true;
    }
    return false;
}

/* -------------------------------------------------------- pair readiness */
static rank_entry *find_rank(hm_cand_data *d, int surface, const char *layout) {
    for (size_t i = 0; i < d->nranks; i++)
        if (d->ranks[i].surface == surface && !strcmp(d->ranks[i].layout, layout)) return &d->ranks[i];
    return NULL;
}
static bool pair_ready(hunmin_buffered_preedit *l, hm_cand_data *d, key_index **ki_out,
                       err_model **err_out, rank_entry **rank_out) {
    if (!l || !l->hangul_mode) return false;
    const char *layout = l->hangul_id;
    const char *surf = surface_name(l->cand->surface);
    rank_entry *re = find_rank(d, l->cand->surface, layout);
    if (!re || !re->has[KIND_COMPLETION] || !re->has[KIND_CORRECTION]) return false;
    key_index *ki = load_key_index(d, layout);
    if (!ki || ki->state != 1) return false;
    err_model *err = load_err_model(d, l->ctx, surf, layout);
    if (!err || err->state != 1) return false;
    if (ki_out) *ki_out = ki;
    if (err_out) *err_out = err;
    if (rank_out) *rank_out = re;
    return true;
}

int hunmin_buffered_preedit_candidate_prepare(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    hm_cand_data *d = cand_data_ensure(l->ctx);
    if (!d) return 0;
    return pair_ready(l, d, NULL, NULL, NULL) ? 1 : 0;
}

int hunmin_ctx_candidate_prepare(hunmin_ctx *ctx, const char *surface, const char *layout) {
    if (!ctx || !surface || !layout || !*surface || !*layout) return 0;
    int surf;
    if (!strcmp(surface, "onscreen")) surf = SURF_ONSCREEN;
    else if (!strcmp(surface, "physical")) surf = SURF_PHYSICAL;
    else return 0;
    const hm_layout *L = find_layout(ctx, layout);
    if (!L || !L->composes_hangul) return 0;
    hm_cand_data *d = cand_data_ensure(ctx);
    if (!d) return 0;
    rank_entry *re = find_rank(d, surf, layout);
    if (!re || !re->has[KIND_COMPLETION] || !re->has[KIND_CORRECTION]) return 0;
    key_index *ki = load_key_index(d, layout);
    if (!ki || ki->state != 1) return 0;
    err_model *err = load_err_model(d, ctx, surface, layout);
    if (!err || err->state != 1) return 0;
    return 1;
}

/* -------------------------------------------------------------- refresh */
typedef struct {
    uint32_t wid;
    double prob;
    uint32_t freq;
    const uint8_t *key;
    uint8_t klen;
} ctx_cand;
static int ctx_cand_cmp(const void *A, const void *B) {
    const ctx_cand *a = A, *b = B;
    if (a->prob != b->prob) return a->prob > b->prob ? -1 : 1;
    if (a->freq != b->freq) return a->freq > b->freq ? -1 : 1;
    int c = key_cmp_u(a->key, a->klen, b->key, b->klen);
    if (c) return c;
    return (a->wid > b->wid) - (a->wid < b->wid);
}

static void set_completion(pool_item *it, int source_bit) {
    if (!it) return;
    it->source_mask |= source_bit;
    if (source_bit & (1 | 2 | 4 | 8)) it->protected_src = 1;
    if (!it->completion) {
        it->completion = 1;
        it->cause = CAUSE_NONE;
        it->first_error = -1;
        it->has_edit = 0;
        it->edit_cost = 0.0;
        it->rare_valid = 0;
    }
}
static void set_correction(pool_item *it, const edit_info *ei, int source_bit,
                           const err_model *err) {
    if (!it || !ei) return;
    it->source_mask |= source_bit;
    if (source_bit & (1 | 2 | 4 | 8)) it->protected_src = 1;
    if (it->completion) return;
    if (!it->has_edit || ei->cost < it->edit_cost - 1e-12 ||
        (fabs(ei->cost - it->edit_cost) <= 1e-12 && cause_rank(ei->cause) < cause_rank(it->cause))) {
        it->has_edit = 1;
        it->cause = ei->cause;
        it->first_error = ei->first_error;
        it->edit_cost = ei->cost;
        it->rare_valid = ei->rare_valid;
        it->rare_tok = ei->rare_tok;
        if (ei->rare_valid) {
            it->rare_class_cost = err->classes[CLS_RARE].cost;
            it->rare_prior = err->classes[CLS_RARE].prior;
        }
    }
}

static int entry_rank_cmp(const hm_cand_data *d, const key_index *ki, int a, int b) {
    uint32_t fa = d->words[ki->entries[a].word_id].freq;
    uint32_t fb = d->words[ki->entries[b].word_id].freq;
    if (fa != fb) return fa > fb ? -1 : 1;
    return key_cmp_u(ki->entries[a].key, ki->entries[a].len,
                     ki->entries[b].key, ki->entries[b].len);
}

static void add_prefix_results(cand_pool *pool, const hm_cand_data *d, const key_index *ki,
                               const rank_profile *prof, const uint8_t *T, size_t L,
                               size_t top_n) {
    size_t N = (size_t)prof->prefix_top_m;
    if ((double)L <= prof->short_prefix_keys) {
        const short_list *sl = short_lookup(ki, T, L);
        if (!sl) return;
        for (uint32_t j = 0; j < sl->count && j < N; j++) {
            int ei = (int)sl->indices[j];
            pool_item *it = pool_add(pool, d, ki->entries[ei].word_id, ki, ei);
            set_completion(it, 2);
        }
        return;
    }
    uint32_t lo = 0, hi = 0;
    key_index_prefix_range(ki, T, L, &lo, &hi);
    size_t count = hi - lo;
    if (prof->prefix_scan_cap > 0.0 && (double)count > prof->prefix_scan_cap) {
        size_t sp = (size_t)prof->short_prefix_keys;
        if (sp > L) sp = L;
        const short_list *sl = sp ? short_lookup(ki, T, sp) : short_lookup(ki, T, 0);
        if (!sl) return;
        size_t taken = 0;
        size_t fb_cap = top_n ? top_n : 1;
        for (uint32_t j = 0; j < sl->count && taken < fb_cap; j++) {
            int ei = (int)sl->indices[j];
            if (!key_starts(&ki->entries[ei], T, L)) continue;
            pool_item *it = pool_add(pool, d, ki->entries[ei].word_id, ki, ei);
            set_completion(it, 2);
            taken++;
        }
        return;
    }
    size_t cap = top_n ? top_n : 1;
    if (cap > 4096) cap = 4096;
    uint32_t *best = malloc(cap * sizeof *best);
    if (!best) return;
    size_t bn = 0;
    for (uint32_t i = lo; i < hi; i++) {
        int ei = (int)i;
        if (bn < cap) {
            size_t pos = bn++;
            while (pos > 0 && entry_rank_cmp(d, ki, ei, (int)best[pos - 1]) < 0) {
                best[pos] = best[pos - 1];
                pos--;
            }
            best[pos] = (uint32_t)ei;
        } else if (entry_rank_cmp(d, ki, ei, (int)best[bn - 1]) < 0) {
            size_t pos = bn - 1;
            while (pos > 0 && entry_rank_cmp(d, ki, ei, (int)best[pos - 1]) < 0) {
                best[pos] = best[pos - 1];
                pos--;
            }
            best[pos] = (uint32_t)ei;
        }
    }
    for (size_t i = 0; i < bn; i++) {
        int ei = (int)best[i];
        pool_item *it = pool_add(pool, d, ki->entries[ei].word_id, ki, ei);
        set_completion(it, 2);
    }
    free(best);
}

static int pool_ptr_cmp(const void *A, const void *B) {
    const pool_item *a = *(pool_item *const *)A;
    const pool_item *b = *(pool_item *const *)B;
    if (a->score != b->score) return a->score > b->score ? -1 : 1;
    if (a->sort_freq != b->sort_freq) return a->sort_freq > b->sort_freq ? -1 : 1;
    if (a->klen != b->klen) return a->klen < b->klen ? -1 : 1;
    int c = key_cmp_u(a->key, a->klen, b->key, b->klen);
    if (c) return c;
    return strcmp(a->word_nfc, b->word_nfc);
}

static int corr_ptr_cmp(const void *A, const void *B) {
    const pool_item *a = *(pool_item *const *)A;
    const pool_item *b = *(pool_item *const *)B;
    if (a->edit_cost != b->edit_cost) return a->edit_cost < b->edit_cost ? -1 : 1;
    if (a->pub_freq != b->pub_freq) return a->pub_freq > b->pub_freq ? -1 : 1;
    int c = key_cmp_u(a->key, a->klen, b->key, b->klen);
    if (c) return c;
    return strcmp(a->word_nfc, b->word_nfc);
}

static bool item_survives_prefix(const pool_item *it, const uint32_t *pref_cps, size_t pref_n) {
    uint32_t *wcps = NULL; size_t wn = 0;
    if (!word_syllables(it->word_nfc, &wcps, &wn)) return false;
    bool ok = true;
    if (pref_n > wn) ok = false;
    else if (pref_n && memcmp(wcps, pref_cps, pref_n * sizeof(uint32_t)) != 0) ok = false;
    free(wcps);
    return ok;
}

int hunmin_buffered_preedit_candidate_refresh(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    hm_cand_layer *c = l->cand;
    if (c->suspended) { clear_entries(c); return 0; }
    hm_cand_data *d = cand_data_ensure(l->ctx);
    key_index *ki = NULL; err_model *err = NULL; rank_entry *re = NULL;
    if (!d || !c->nwkeys || c->keys_bad || !l->hangul_mode) { clear_entries(c); return 0; }
    if (!pair_ready(l, d, &ki, &err, &re)) { clear_entries(c); return 0; }
    const rank_profile *pc = &re->prof[KIND_COMPLETION];
    const rank_profile *pk = &re->prof[KIND_CORRECTION];
    size_t L = c->nwkeys;
    if (L > CAND_MAX_WORD_KEYS_DEFAULT ||
        (double)L > pc->max_word_keys || (double)L > pk->max_word_keys) { clear_entries(c); return 0; }
    /* layer must still hold something (held word or in-flight preedit) */
    const char *pre = l->ic ? hunmin_ic_preedit(l->ic) : "";
    size_t held_word = (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->word) ? l->wordlen : 0;
    size_t held_pre = pre ? strlen(pre) : 0;
    if (!held_word && !held_pre) { clear_entries(c); return 0; }
    uint32_t *pref_cps = NULL; size_t pref_n = 0;
    if (c->prefix_len > 0) {
        if (!normalize_syllables(c->prefix, &pref_cps, &pref_n) || pref_n == 0) {
            free(pref_cps);
            clear_entries(c);
            return 0;
        }
    }
    const uint8_t *T = c->wkeys;
    /* validate canonical tokens still in layout key map (fail closed) */
    const hm_layout *Lay = find_layout(l->ctx, l->hangul_id);
    if (!Lay || !Lay->composes_hangul) { free(pref_cps); clear_entries(c); return 0; }
    for (size_t i = 0; i < L; i++) {
        char base = (char)(T[i] & 0x7f);
        if (!layout_has_key_id(Lay, base)) { free(pref_cps); clear_entries(c); return 0; }
    }
    clear_entries(c);
    int exact_ei = key_index_exact(ki, T, L);
    int exact_wid = exact_ei >= 0 ? (int)ki->entries[exact_ei].word_id : -1;
    if (c->guard_suppress_valid && exact_wid >= 0) {
        c->count = 0;
        c->list_gen = c->gen;
        c->list_guard = HUNMIN_CANDIDATE_GUARD_SUPPRESS_VALID_ACTIVE;
        c->margin = NAN;
        c->margin_offset = 0.0;
        free(pref_cps);
        return 0;
    }

    /* context ring word ids */
    int prev1_id = -1, prev2_id = -1;
    if (c->nctx >= 1 && c->ctx_words[c->nctx - 1]) prev1_id = find_word_id(d, c->ctx_words[c->nctx - 1]);
    if (c->nctx >= 2 && c->ctx_words[c->nctx - 2]) prev2_id = find_word_id(d, c->ctx_words[c->nctx - 2]);

    /* provider: snapshot under the provider lock, validate schema + calibration,
     * collect recent ids. The writer/executor may swap provider fields at any
     * time; this thread never reads the layer's structure unsafely. */
    prov_run pr = {0};
    double score_scale = 1.0, margin_offset = 0.0;
    hunmin_candidate_personal_state prov_snap;
    bool prov_set_snap = false;
    hm_prov_lock_acquire(&c->prov_lock);
    prov_snap = c->prov;
    prov_set_snap = c->prov_set;
    hm_prov_lock_release(&c->prov_lock);
    if (prov_set_snap && prov_snap.schema_version &&
        !strcmp(prov_snap.schema_version, HUNMIN_CANDIDATE_PERSONAL_SCHEMA)) {
        pr.active = true;
        pr.p = &prov_snap;
        if (prov_snap.calibration) {
            double sc = 1.0, mo = 0.0;
            if (prov_snap.calibration(prov_snap.user, surface_name(c->surface), &sc, &mo) != 0 ||
                !isfinite(sc) || sc <= 0.0 || !isfinite(mo)) {
                pr.active = false;
            } else {
                score_scale = sc; margin_offset = mo;
            }
        }
        if (pr.active && prov_snap.recent_word_ids) {
            if (prov_snap.recent_word_ids(prov_snap.user, prov_emit, &pr) != 0) {
                pr.active = false;
                free(pr.recent); pr.recent = NULL; pr.nrecent = pr.caprecent = 0;
            } else if (pr.nrecent) {
                qsort(pr.recent, pr.nrecent, sizeof *pr.recent, u32_cmp);
                size_t u = 1;
                for (size_t i = 1; i < pr.nrecent; i++)
                    if (pr.recent[i] != pr.recent[u - 1]) pr.recent[u++] = pr.recent[i];
                pr.nrecent = u;
            }
        }
    }

    cand_pool pool = {0};
    /* source 1: exact */
    if (exact_ei >= 0) {
        pool_item *it = pool_add(&pool, d, ki->entries[exact_ei].word_id, ki, exact_ei);
        set_completion(it, 1);
    }
    /* source 4: bounded prefix completions */
    {
        double top_d = (double)c->max_n + pc->prefix_heap_extra;
        size_t top_n = top_d > 1.0 ? (size_t)top_d : 1;
        add_prefix_results(&pool, d, ki, pc, T, L, top_n);
    }
    /* source 2: M1 context candidates (top context_top_k for previous two words) */
    double ctx_top_k = pc->context_top_k > pk->context_top_k ? pc->context_top_k : pk->context_top_k;
    if (ctx_top_k >= 1.0) {
        size_t k = (size_t)ctx_top_k;
        if (k > 512) k = 512;
        uint32_t *ids = NULL; size_t nids = 0, capids = 0;
#define PUSH_ID(x) do { \
            if ((x) < d->nwords) { \
                if (nids == capids) { size_t nc = capids ? capids * 2 : 128; \
                    uint32_t *np = realloc(ids, nc * sizeof *np); if (np) { ids = np; capids = nc; } } \
                if (nids < capids) ids[nids++] = (x); \
            } } while (0)
        for (uint32_t i = 0; i < d->ntop; i++) PUSH_ID(d->unigram_top[i]);
        const bi_ctx *bc = prev1_id >= 0 ? bi_find(d, (uint32_t)prev1_id) : NULL;
        if (bc) for (uint32_t i = 0; i < bc->distinct; i++) PUSH_ID(bc->pairs[i].word_id);
        const tri_ctx *tc = (prev1_id >= 0 && prev2_id >= 0) ? tri_find(d, (uint32_t)prev2_id, (uint32_t)prev1_id) : NULL;
        if (tc) for (uint32_t i = 0; i < tc->distinct; i++) PUSH_ID(tc->pairs[i].word_id);
#undef PUSH_ID
        if (nids) {
            qsort(ids, nids, sizeof *ids, u32_cmp);
            size_t u = 1;
            for (size_t i = 1; i < nids; i++) if (ids[i] != ids[u - 1]) ids[u++] = ids[i];
            nids = u;
            ctx_cand *cc = malloc(nids * sizeof *cc);
            size_t cn = 0;
            if (cc) {
                for (size_t i = 0; i < nids; i++) {
                    uint32_t wid = ids[i];
                    int ei = ki->word_to_entry[wid];
                    if (ei < 0) continue;
                    double p = m1_prob(d, prev2_id, prev1_id, wid);
                    cc[cn].wid = wid; cc[cn].prob = p; cc[cn].freq = d->words[wid].freq;
                    cc[cn].key = ki->entries[ei].key; cc[cn].klen = ki->entries[ei].len;
                    cn++;
                }
                qsort(cc, cn, sizeof *cc, ctx_cand_cmp);
                size_t take = cn < k ? cn : k;
                for (size_t i = 0; i < take; i++) {
                    uint32_t wid = cc[i].wid;
                    int ei = ki->word_to_entry[wid];
                    if (ei < 0) continue;
                    if (key_starts(&ki->entries[ei], T, L)) {
                        pool_item *it = pool_add(&pool, d, wid, ki, ei);
                        set_completion(it, 4);
                    } else if (c->edit_radius > 0) {
                        edit_info ei2;
                        if (classify_single_edit(err, T, L, ki->entries[ei].key, ki->entries[ei].len,
                                                 c->edit_radius, &ei2)) {
                            pool_item *it = pool_add(&pool, d, wid, ki, ei);
                            set_correction(it, &ei2, 4, err);
                        }
                    }
                }
                free(cc);
            }
        }
        free(ids);
    }
    /* source 3: provider recent candidates (unconditional, before bounds) */
    if (pr.active && pr.nrecent) {
        for (size_t i = 0; i < pr.nrecent; i++) {
            uint32_t wid = pr.recent[i];
            if (wid >= d->nwords) continue;
            int ei = ki->word_to_entry[wid];
            if (ei < 0) continue;
            if (key_starts(&ki->entries[ei], T, L)) {
                pool_item *it = pool_add(&pool, d, wid, ki, ei);
                set_completion(it, 8);
            } else if (c->edit_radius > 0) {
                edit_info ei2;
                if (classify_single_edit(err, T, L, ki->entries[ei].key, ki->entries[ei].len,
                                         c->edit_radius, &ei2)) {
                    pool_item *it = pool_add(&pool, d, wid, ki, ei);
                    set_correction(it, &ei2, 8, err);
                }
            }
        }
    }
    /* source 5: bounded one-edit correction search */
    if (c->edit_radius > 0) {
        vmap vm = {0};
        size_t maxv = (size_t)pk->max_variants;
        if (maxv < 1) maxv = 1;
        if (maxv > 1000000) maxv = 1000000;
        if (generate_variants(err, T, L, maxv, &vm)) {
            for (size_t si = 0; si < vm.cap; si++) {
                if (!vm.slots[si].used) continue;
                const variant_key *vk = &vm.slots[si].key;
                int ei = key_index_exact(ki, vk->key, vk->klen);
                if (ei < 0) continue;
                pool_item *it = pool_add(&pool, d, ki->entries[ei].word_id, ki, ei);
                if (!it) continue;
                set_correction(it, &vm.slots[si].info, 16, err);
            }
        }
        vmap_free(&vm);
    }

    /* eligibility filter of the client prefix on complete syllables */
    for (size_t i = 0; i < pool.n; i++) {
        pool_item *it = &pool.items[i];
        if (pref_n && !item_survives_prefix(it, pref_cps, pref_n)) it->dropped = 1;
    }
    free(pref_cps);

    /* correction_pool_cap: cap unprotected correction matches only, after
     * exact/context/recent kept. */
    if (pk->correction_pool_cap >= 1.0) {
        size_t cap = (size_t)pk->correction_pool_cap;
        pool_item **cor = NULL; size_t ncor = 0, ccap = 0;
        for (size_t i = 0; i < pool.n; i++) {
            pool_item *it = &pool.items[i];
            if (it->dropped || it->completion) continue;
            if (it->source_mask & (1 | 2 | 4 | 8)) continue;
            if (ncor == ccap) {
                size_t nc = ccap ? ccap * 2 : 128;
                pool_item **np = realloc(cor, nc * sizeof *np);
                if (!np) break;
                cor = np; ccap = nc;
            }
            if (ncor < ccap) cor[ncor++] = it;
        }
        if (ncor > cap) {
            qsort(cor, ncor, sizeof *cor, corr_ptr_cmp);
            for (size_t i = cap; i < ncor; i++) cor[i]->dropped = 1;
        }
        free(cor);
    }

    /* provider pre-query: word metrics, rare recency multiplier; any failure
     * makes this refresh public-only (zero overlays). */
    if (pr.active) {
        for (size_t i = 0; i < pool.n && !pr.failed; i++) {
            pool_item *it = &pool.items[i];
            if (it->dropped) continue;
            it->personal_count = 0.0;
            it->recent_flag = recent_contains(&pr, it->wid) ? 1.0 : 0.0;
            it->rare_mult = 1.0;
            if (pr.p->word_metrics) {
                double rec = 0.0, pcnt = 0.0;
                if (pr.p->word_metrics(pr.p->user, it->wid, &rec, &pcnt) != 0 ||
                    !isfinite(rec) || !isfinite(pcnt) || pcnt < 0.0) {
                    pr.failed = true;
                    break;
                }
                if (pcnt > 0.0) it->personal_count = pcnt;
                if (rec > 0.0) it->recent_flag = 1.0;
            }
            if (!it->completion && it->rare_valid && pr.p->key_recency) {
                double mult = 1.0;
                if (pr.p->key_recency(pr.p->user, l->hangul_id, it->rare_tok, &mult) != 0 ||
                    !isfinite(mult) || mult <= 0.0) {
                    pr.failed = true;
                    break;
                }
                it->rare_mult = mult;
            }
        }
        if (pr.failed) {
            pr.active = false;
            for (size_t i = 0; i < pool.n; i++) {
                pool_item *it = &pool.items[i];
                it->personal_count = 0.0;
                it->recent_flag = 0.0;
                it->rare_mult = 1.0;
                if ((it->source_mask & ~8) == 0) it->dropped = 1;
            }
            score_scale = 1.0;
            margin_offset = 0.0;
        }
    }
    if (!pr.active) { score_scale = 1.0; margin_offset = 0.0; }
    free(pr.recent);

    /* features and score */
    size_t nlive = 0;
    for (size_t i = 0; i < pool.n; i++) {
        pool_item *it = &pool.items[i];
        if (it->dropped) continue;
        bool exact = (it->klen == L && memcmp(it->key, T, L) == 0);
        it->feat_distance0 = exact ? 1.0 : 0.0;
        const rank_profile *pf = it->completion ? pc : pk;
        double a = pr.active ? pf->pa : pf->a;
        double b = pr.active ? pf->pb : pf->b;
        double dd = pr.active ? pf->pd : pf->d;
        double g = pr.active ? pf->pg : pf->g;
        double edcost;
        if (it->completion) {
            edcost = exact ? 0.0 : pf->extra_key_cost * (double)(it->klen - L);
        } else {
            if (it->cause == CAUSE_RARE_KEY_RECALL && it->rare_valid && pr.active) {
                double mult = it->rare_mult;
                edcost = it->rare_class_cost * mult - log(it->rare_prior);
            } else {
                edcost = it->edit_cost;
            }
        }
        it->edit_cost = edcost;
        double ctx = log(m1_prob(d, prev2_id, prev1_id, it->wid));
        double freq = log(1.0 + (double)it->pub_freq + (pr.active ? it->personal_count : 0.0));
        double recent = (pr.active && it->recent_flag > 0.0) ? 1.0 : 0.0;
        double score = a * ctx + b * freq + dd * recent - g * edcost;
        if (pr.active) score *= score_scale;
        it->feat_context = ctx;
        it->feat_frequency = freq;
        it->feat_recent = recent;
        it->feat_edit_cost = edcost;
        it->score = score;
        it->sort_freq = (double)it->pub_freq + (pr.active ? it->personal_count : 0.0);
        it->guard = 0;
        nlive++;
    }
    pool_item **lst = nlive ? malloc(nlive * sizeof *lst) : NULL;
    size_t ln = 0;
    if (lst) {
        for (size_t i = 0; i < pool.n; i++)
            if (!pool.items[i].dropped) lst[ln++] = &pool.items[i];
    } else if (nlive) {
        pool_free(&pool);
        return 0;
    }
    qsort(lst, ln, sizeof *lst, pool_ptr_cmp);
    unsigned list_guard = 0;
    if (c->guard_dist0 && exact_wid >= 0) {
        for (size_t i = 0; i < ln; i++) {
            if (lst[i]->wid == (uint32_t)exact_wid) {
                pool_item *ex = lst[i];
                if (i > 0) {
                    memmove(lst + 1, lst, i * sizeof *lst);
                    lst[0] = ex;
                }
                ex->guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
                list_guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE;
                break;
            }
        }
    }
    double margin = NAN;
    if (ln == 1) margin = INFINITY;
    else if (ln >= 2) margin = (lst[0]->score - lst[1]->score) + (pr.active ? margin_offset : 0.0);
    /* margin suppression (default 0 = no policy suppression) */
    if (c->min_margin_milli > 0 && ln >= 2 &&
        margin * 1000.0 < (double)c->min_margin_milli) {
        free(lst);
        pool_free(&pool);
        c->count = 0;
        c->list_gen = c->gen;
        c->list_guard = list_guard;
        c->margin = NAN;
        c->margin_offset = pr.active ? margin_offset : 0.0;
        return 0;
    }
    int max_n = c->max_n;
    if (max_n < 1) max_n = 1;
    if (max_n > 16) max_n = 16;
    int out_n = 0;
    for (size_t i = 0; i < ln && out_n < max_n; i++) {
        pool_item *it = lst[i];
        char *nfd = word_to_nfd(it->word_nfc);
        if (!nfd) continue;
        struct cand_entry *e = &c->entries[out_n];
        memset(e, 0, sizeof *e);
        e->word_id = it->wid;
        e->text_nfd = nfd;
        e->kind = it->completion ? KIND_COMPLETION : KIND_CORRECTION;
        e->cause = it->completion ? CAUSE_NONE : it->cause;
        e->first_error = it->completion ? -1 : it->first_error;
        e->guard = it->guard;
        e->edit_cost = it->feat_edit_cost;
        e->frequency = it->feat_frequency;
        e->recent = it->feat_recent;
        e->context = it->feat_context;
        e->distance0 = it->feat_distance0;
        e->score = it->score;
        out_n++;
    }
    free(lst);
    pool_free(&pool);
    c->count = out_n;
    if (out_n == 0) margin = NAN;
    c->list_gen = c->gen;
    c->list_guard = list_guard;
    c->margin = margin;
    c->margin_offset = pr.active ? margin_offset : 0.0;
    return out_n;
}

/* ------------------------------------------------------------- accessors */
int hunmin_buffered_preedit_candidate_count(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    if (l->cand->list_gen != l->cand->gen) return 0;
    return l->cand->count;
}
const char *hunmin_buffered_preedit_candidate_text(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return "";
    const char *s = l->cand->entries[i].text_nfd;
    return s ? s : "";
}
const char *hunmin_buffered_preedit_candidate_kind(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return "";
    return l->cand->entries[i].kind == KIND_COMPLETION ? "completion" : "correction";
}
const char *hunmin_buffered_preedit_candidate_cause(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return "";
    return cause_name(l->cand->entries[i].cause);
}
int hunmin_buffered_preedit_candidate_first_error(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return -1;
    return l->cand->entries[i].first_error;
}
unsigned hunmin_buffered_preedit_candidate_guard(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return 0;
    return l->cand->entries[i].guard;
}
unsigned hunmin_buffered_preedit_candidate_list_guard(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    if (l->cand->list_gen != l->cand->gen) return 0;
    return l->cand->list_guard;
}
double hunmin_buffered_preedit_candidate_feature(const hunmin_buffered_preedit *l, int i, const char *name) {
    if (!accessor_ok(l, i) || !name) return NAN;
    const struct cand_entry *e = &l->cand->entries[i];
    if (!strcmp(name, "edit_cost")) return e->edit_cost;
    if (!strcmp(name, "frequency")) return e->frequency;
    if (!strcmp(name, "recent")) return e->recent;
    if (!strcmp(name, "context")) return e->context;
    if (!strcmp(name, "distance0")) return e->distance0;
    return NAN;
}
double hunmin_buffered_preedit_candidate_score(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return NAN;
    return l->cand->entries[i].score;
}
double hunmin_buffered_preedit_candidate_margin(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand || l->cand->list_gen != l->cand->gen) return NAN;
    return l->cand->margin;
}
const char *hunmin_buffered_preedit_candidate_model_version(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return "";
    if (!l->ctx || !l->ctx->cand || l->ctx->cand->state != 1) return "";
    const char *pub = l->ctx->cand->meta_version;
    char pers_buf[64];
    snprintf(pers_buf, sizeof pers_buf, "%s", "none");
    hm_prov_lock_acquire(&l->cand->prov_lock);
    if (l->cand->prov_set && l->cand->prov.schema_version &&
        *l->cand->prov.schema_version)
        snprintf(pers_buf, sizeof pers_buf, "%s", l->cand->prov.schema_version);
    hm_prov_lock_release(&l->cand->prov_lock);
    snprintf(l->cand->version_out, sizeof l->cand->version_out, "%s/%s", pub, pers_buf);
    return l->cand->version_out;
}

/* ------------------------------------------------------- typed-word accessors */
static size_t typed_word_parts(const hunmin_buffered_preedit *l,
                               const char **pre_out, size_t *pre_len_out) {
    if (!l || !l->cand) {
        if (pre_out) *pre_out = "";
        if (pre_len_out) *pre_len_out = 0;
        return 0;
    }
    size_t n = l->cand->prefix_len;
    if (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->word && l->wordlen)
        n += l->wordlen;
    const char *pre = l->ic ? hunmin_ic_preedit(l->ic) : "";
    size_t pn = pre ? strlen(pre) : 0;
    if (pre_out) *pre_out = pre ? pre : "";
    if (pre_len_out) *pre_len_out = pn;
    return n + pn;
}

static void typed_word_append_parts(const hunmin_buffered_preedit *l,
                                    char *out, const char *pre, size_t pn) {
    size_t o = 0;
    if (l && l->cand) {
        if (l->cand->prefix && l->cand->prefix_len) {
            memcpy(out + o, l->cand->prefix, l->cand->prefix_len);
            o += l->cand->prefix_len;
        }
        if (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->word && l->wordlen) {
            memcpy(out + o, l->word, l->wordlen);
            o += l->wordlen;
        }
    }
    if (pn) memcpy(out + o, pre, pn);
    o += pn;
    out[o] = 0;
}

const char *hunmin_buffered_preedit_candidate_typed_word(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return "";
    const char *pre = "";
    size_t pn = 0;
    size_t n = typed_word_parts(l, &pre, &pn);
    hm_cand_layer *c = l->cand;
    if (n + 1 > c->typed_cap) {
        size_t cap = c->typed_cap ? c->typed_cap : 32;
        while (cap < n + 1) cap *= 2;
        char *p = realloc(c->typed_buf, cap);
        if (!p) return "";
        c->typed_buf = p;
        c->typed_cap = cap;
    }
    if (!c->typed_buf) return "";
    typed_word_append_parts(l, c->typed_buf, pre, pn);
    return c->typed_buf;
}

int hunmin_buffered_preedit_candidate_typed_word_copy(const hunmin_buffered_preedit *l, char *out, size_t cap) {
    const char *pre = "";
    size_t pn = 0;
    size_t n = typed_word_parts(l, &pre, &pn);
    if (!out) return (int)(n + 1);
    if (cap < n + 1) return -1;
    typed_word_append_parts(l, out, pre, pn);
    return (int)n;
}

int hunmin_buffered_preedit_candidate_typed_key_count(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    if (!l->hangul_mode || l->keys_unreliable || l->cand->keys_bad) return 0;
    const hm_layout *L = l->ctx ? find_layout(l->ctx, l->hangul_id) : NULL;
    if (!L || !L->composes_hangul) return 0; /* no Hangul candidate key log */
    if (l->cand->nwkeys > (size_t)2147483647) return 2147483647;
    return (int)l->cand->nwkeys;
}

/* ---------------------------------------------------------------- choose */
int hm_cand_choose_text(hunmin_buffered_preedit *l, int i, char **remainder_out, char **full_word_out) {
    if (remainder_out) *remainder_out = NULL;
    if (full_word_out) *full_word_out = NULL;
    if (!accessor_ok(l, i) || !l || !l->cand) return 0;
    if (l->cand->suspended) return 0;
    const struct cand_entry *e = &l->cand->entries[i];
    const char *nfd = e->text_nfd ? e->text_nfd : "";
    uint32_t *wcps = NULL; size_t wn = 0;
    if (!normalize_syllables(nfd, &wcps, &wn) || wn == 0) { free(wcps); return 0; }
    uint32_t *pcps = NULL; size_t pn = 0;
    if (l->cand->prefix_len > 0) {
        if (!normalize_syllables(l->cand->prefix, &pcps, &pn)) { free(wcps); return 0; }
    }
    if (pn > wn || (pn && memcmp(wcps, pcps, pn * sizeof(uint32_t)) != 0)) {
        free(wcps); free(pcps); return 0;
    }
    free(pcps);
    char *rem = malloc((wn - pn) * 12 + 1);
    if (!rem) { free(wcps); return 0; }
    size_t o = 0;
    for (size_t k = pn; k < wn; k++) {
        uint32_t x = wcps[k] - 0xac00;
        o += utf8_put(rem + o, 12, 0x1100 + x / 588);
        o += utf8_put(rem + o, 12, 0x1161 + (x % 588) / 28);
        uint32_t jong = x % 28;
        if (jong) o += utf8_put(rem + o, 12, 0x11a7 + jong);
    }
    rem[o] = 0;
    free(wcps);
    if (remainder_out) *remainder_out = rem; else free(rem);
    if (full_word_out) *full_word_out = strdup0(nfd);
    return 1;
}

int hunmin_buffered_preedit_candidate_choose(hunmin_buffered_preedit *l, int i, hunmin_key_result *out) {
    if (out) { out->consumed = 0; out->commit = ""; out->preedit = ""; }
    if (!l || !l->ic || !l->cand) return 0;
    char *rem = NULL, *full = NULL;
    if (!hm_cand_choose_text(l, i, &rem, &full)) return 0;
    hm_ic_clear_composition(l->ic);
    hm_layer_word_clear(l);
    l->keys_unreliable = false;
    l->pending_restore = false;
    l->judged = -1;
    l->judge_run = 0;
    l->judge_verdict = -1;
    l->judge_shown = 0;
    if (l->latin_out) l->latin_out[0] = 0;
    if (l->hangul_out) l->hangul_out[0] = 0;
    if (l->judged_out) l->judged_out[0] = 0;
    const char *comm = hm_layer_set_commit(l, rem ? rem : "");
    if (out) {
        out->consumed = 1;
        out->commit = comm;
        out->preedit = "";
    }
    hm_cand_on_choose_done(l, full);
    free(rem);
    free(full);
    return 1;
}

/* -------------------------------------------------------------- options */
bool hm_cand_set_option(hunmin_buffered_preedit *l, const char *name, int value) {
    if (!l || !l->cand || !name) return false;
    hm_cand_layer *c = l->cand;
    if (!strcmp(name, "candidate_surface")) {
        if (value != 0 && value != 1) return false;
        c->surface = value;
    } else if (!strcmp(name, "candidate_max")) {
        if (value < 1 || value > 16) return false;
        c->max_n = value;
    } else if (!strcmp(name, "candidate_edit_radius")) {
        if (value != 0 && value != 1) return false;
        c->edit_radius = value;
    } else if (!strcmp(name, "candidate_min_margin_milli")) {
        if (value < 0) return false;
        c->min_margin_milli = value;
    } else if (!strcmp(name, "candidate_guard_dist0")) {
        if (value != 0 && value != 1) return false;
        c->guard_dist0 = value;
    } else if (!strcmp(name, "candidate_guard_suppress_valid")) {
        if (value != 0 && value != 1) return false;
        c->guard_suppress_valid = value;
    } else if (!strcmp(name, "candidate_select_key")) {
        if (value < 0 || value > 0x7f) return false;
        c->select_key = value;
    } else if (!strcmp(name, "candidate_select_shift")) {
        if (value != 0 && value != 1) return false;
        c->select_shift = value;
    } else if (!strcmp(name, "candidate_shown_max")) {
        /* 1..8; default 2 is the #308 trial provisional default, not a ruling. */
        if (value < 1 || value > 8) return false;
        c->shown_max = value;
        return true; /* display-only: no list invalidation */
    } else if (!strcmp(name, "candidate_show_exact")) {
        if (value != 0 && value != 1) return false;
        c->show_exact = value;
        return true; /* display-only: no list invalidation */
    } else {
        return false;
    }
    hm_cand_invalidate(l);
    return true;
}
bool hm_cand_get_option(const hunmin_buffered_preedit *l, const char *name, int *out) {
    if (!l || !l->cand || !name || !out) return false;
    const hm_cand_layer *c = l->cand;
    if (!strcmp(name, "candidate_surface")) { *out = c->surface; return true; }
    if (!strcmp(name, "candidate_max")) { *out = c->max_n; return true; }
    if (!strcmp(name, "candidate_edit_radius")) { *out = c->edit_radius; return true; }
    if (!strcmp(name, "candidate_min_margin_milli")) { *out = c->min_margin_milli; return true; }
    if (!strcmp(name, "candidate_guard_dist0")) { *out = c->guard_dist0; return true; }
    if (!strcmp(name, "candidate_guard_suppress_valid")) { *out = c->guard_suppress_valid; return true; }
    if (!strcmp(name, "candidate_select_key")) { *out = c->select_key; return true; }
    if (!strcmp(name, "candidate_select_shift")) { *out = c->select_shift; return true; }
    if (!strcmp(name, "candidate_shown_max")) { *out = c->shown_max; return true; }
    if (!strcmp(name, "candidate_show_exact")) { *out = c->show_exact; return true; }
    return false;
}

/* ------------------------------------------------ suspend / provider / key rule */
void hunmin_buffered_preedit_candidate_context_clear(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    clear_context(l->cand);
    hm_cand_invalidate(l);
}
void hunmin_buffered_preedit_candidate_suspend(hunmin_buffered_preedit *l, int suspended) {
    if (!l || !l->cand) return;
    bool was = l->cand->suspended;
    l->cand->suspended = suspended != 0;
    if (l->cand->suspended || was) hm_cand_invalidate(l);
}
void hunmin_buffered_preedit_candidate_set_personal_state(hunmin_buffered_preedit *l,
                                                         const hunmin_candidate_personal_state *state) {
    if (!l || !l->cand) return;
    hm_prov_lock_acquire(&l->cand->prov_lock);
    if (state) {
        l->cand->prov = *state;
        l->cand->prov_set = true;
    } else {
        memset(&l->cand->prov, 0, sizeof l->cand->prov);
        l->cand->prov_set = false;
    }
    hm_prov_lock_release(&l->cand->prov_lock);
    /* Do not touch entry lists from a writer/executor thread; the next
     * candidate_refresh always recomputes with the snapped provider. */
}
bool hm_cand_select_binding(const hunmin_buffered_preedit *l, const hunmin_key_event *ev) {
    if (!l || !l->cand || !ev) return false;
    const hm_cand_layer *c = l->cand;
    if (c->suspended) return false;
    if (!ev->candidates_open) return false;
    if (c->count <= 0 || c->list_gen != c->gen) return false;
    if (!c->select_key) return false;
    if (ev->id != HUNMIN_KEY_TEXT) return false;
    if (ev->mods & HUNMIN_MOD_CHORD) return false;
    if ((int)ev->base != c->select_key) return false;
    uint32_t sh = (ev->shift || (ev->mods & HUNMIN_MOD_SHIFT)) ? 1u : 0u;
    return sh == (uint32_t)(c->select_shift ? 1 : 0);
}
