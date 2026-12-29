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
#define KO_CLASS_NOMINAL 1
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
enum { LANG_HANGUL = 0, LANG_LATIN = 1 };
enum {
    SRCK_OTHER = 0,
    SRCK_LEXICON,
    SRCK_DICTIONARY,
    SRCK_COMMAND,
    SRCK_COMPOUND,
    SRCK_ENDING,
    SRCK_USER,
    SRCK_MIXED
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

/* Bounded file read for #308 status probes. Unlike read_file_all this
 * refuses oversized JSON rather than allocating the whole file; *over_cap is
 * set when the file exists but exceeds cap. */
static unsigned char *read_file_capped(const char *path, size_t cap,
                                       size_t *sz_out, int *over_cap) {
    if (over_cap) *over_cap = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    if ((size_t)sz > cap) {
        if (over_cap) *over_cap = 1;
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    unsigned char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[got] = 0;
    if (sz_out) *sz_out = got;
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
    double source_weight[8];
    double source_bias[8];
    double mixed_weight, mixed_bias;
    int mixed_bad; /* malformed mixed ranking fields -> mixed pool fail-closed */
    double mixed_display_min_score;
    int mixed_display_present;
    double neutral_context, neutral_frequency;
} rank_profile;

typedef struct {
    int surface;
    char layout[64];
    int has[2];
    rank_profile prof[2];
} rank_entry;

typedef struct {
    char *text;
    uint32_t count;
    uint8_t classes; /* 1 word, 2 command */
} lat_entry;

typedef struct {
    char *text;
    uint32_t count;
    uint8_t classes;
    uint8_t flags; /* 1 standalone, 2 stem */
} ko_form;

typedef struct {
    char *text;
    uint32_t count;
    uint8_t allow;
    uint8_t cond;
} ko_end;

typedef struct {
    bool loaded;
    int latin_word_min, latin_word_max;
    int latin_command_min, latin_command_max;
    char symbol_prefixes[8][8];
    int nsymbol_prefixes;
    int symbol_min, symbol_max;
    int sym_allow_command, sym_allow_dictionary, sym_allow_user;
    int compound_min_part, compound_max_parts, compound_max_len;
    int compound_prefix_splits, compound_prefix_candidates;
    char edit_alphabet[64];
    int neditalphabet;
    int edit_max_edits;
    int prefix_scan_cap, prefix_top_m, correction_pool_cap;
    int ko_max_ending_len, ko_max_attachments, ko_min_stem_len, ko_max_word_len;
    int ko_contraction_coda_n; /* recognize-rules.json korean.contractions */
    int ko_seg_max_segments, ko_seg_min_len, ko_seg_min_total, ko_seg_max_work; /* 0 = disabled */
    int user_max_line, user_max_file, user_max_entries, user_prefix_cap;
    int mixed_present; /* valid optional recognize-rules.json mixed group */
    unsigned mixed_class_mask;
    unsigned mixed_stem_sources;
    int mixed_min_stem_len, mixed_max_splits, mixed_max_suffix_keys, mixed_max_candidates;
    int mixed_min_typed_keys, mixed_deferred_max_splits_per_call;
    int mixed_suppress_whole;
    int mixed_suppress_present;
    char latin_adj[26][8]; /* ASCII letter -> adjacent letters (data-driven) */
    int n_latin_adj[26];
    char word_shape[64], command_shape[64];
} recog_rules;

typedef struct hm_cand_data hm_cand_data;
struct hm_cand_data {
    int refs; /* atomic refcount: ctx + request prepared-data views */
    int state; /* 0 untried, 1 loaded, -1 failed */
    char dir[1024];
    char meta_version[64];
    lex_word *words;
    uint32_t nwords; /* base + derived merged */
    uint32_t nbase;
    uint32_t nderv;
    uint32_t *derived_stem; /* indexed gid - nbase */
    uint32_t *derived_freq;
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
    rank_profile latin_prof[2][2]; /* [surface][kind] */
    int latin_has[2][2];
    /* Shared recognition tables (#482). Each source loads independently and
     * fails closed only for itself: a missing/broken recognition file must not
     * disable the existing Korean candidate model (ReqMode5/14 OFF). */
    int derived_state; /* 0 untried, 1 loaded, -1 failed */
    bool derived_ok;
    int rules_state, latin_state, ko_state;
    bool rules_ok, latin_ok, ko_ok;
    int recog_state; /* combined: 1 when rules+latin+ko all loaded */
    bool recog_ok;
    bool mixed_ranking_ok; /* malformed ranking mixed fields disable mixed only */
    recog_rules rules;
    lat_entry *latin;
    uint32_t nlatin;
    ko_form *ko_forms;
    uint32_t nko_forms;
    ko_end *ko_ends;
    uint32_t nko_ends;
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
    d->nbase = nw;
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
    bool v2 = magic && memcmp(magic, "HMKEY002", 8) == 0;
    bool v1 = magic && memcmp(magic, "HMKEY001", 8) == 0;
    if (!v2 && !v1) goto fail;
    uint32_t ver = rd_u32(&r);
    if ((v2 && ver != 2) || (v1 && ver != 1)) goto fail;
    uint32_t lidlen = rd_u32(&r);
    if (!r.ok || lidlen == 0 || lidlen > 63) goto fail;
    const unsigned char *lid = rd_bytes(&r, lidlen);
    if (!lid || strncmp((const char *)lid, layout, lidlen) != 0 || strlen(layout) != lidlen) goto fail;
    uint32_t n, spk, ptm;
    if (v2) {
        n = rd_u32(&r);
        uint32_t nbase_k = rd_u32(&r);
        spk = rd_u32(&r); ptm = rd_u32(&r);
        if (!r.ok || n == 0 || n > 500000 || nbase_k != d->nbase) goto fail;
    } else {
        n = rd_u32(&r);
        spk = rd_u32(&r); ptm = rd_u32(&r);
        if (!r.ok || n == 0 || n > d->nwords) goto fail;
    }
    (void)spk; (void)ptm;
    k->entries = calloc(n, sizeof *k->entries);
    if (!k->entries) goto fail;
    uint32_t *old_to_new = malloc((size_t)n * sizeof *old_to_new);
    if (!old_to_new) goto fail;
    for (uint32_t i = 0; i < n; i++) old_to_new[i] = UINT32_MAX;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t len = rd_u8(&r);
        if (!r.ok || len == 0 || len > CAND_MAX_WORD_KEYS_DEFAULT) { free(old_to_new); goto fail; }
        const unsigned char *kb = rd_bytes(&r, len);
        uint32_t wid = rd_u32(&r);
        if (!r.ok || !kb) { free(old_to_new); goto fail; }
        if (v1 && wid >= d->nbase) { free(old_to_new); goto fail; }
        if (wid >= d->nwords) {
            /* A missing derived table leaves HMKEY002 entries for derived ids
             * out of range; skip those entries (the base lexicon stays usable)
             * unless derived was loaded, where an out-of-range id is corruption. */
            if (d->derived_ok) { free(old_to_new); goto fail; }
            continue;
        }
        if (kept && key_entry_cmp(&k->entries[kept - 1], kb, len) >= 0) {
            free(old_to_new); goto fail;
        }
        k->entries[kept].key = malloc(len);
        if (!k->entries[kept].key) { free(old_to_new); goto fail; }
        memcpy(k->entries[kept].key, kb, len);
        k->entries[kept].len = len;
        k->entries[kept].word_id = wid;
        old_to_new[i] = kept;
        kept++;
    }
    k->nentries = kept;
    k->word_to_entry = malloc(sizeof(int32_t) * d->nwords);
    if (!k->word_to_entry) { free(old_to_new); goto fail; }
    for (uint32_t i = 0; i < d->nwords; i++) k->word_to_entry[i] = -1;
    for (uint32_t i = 0; i < kept; i++) k->word_to_entry[k->entries[i].word_id] = (int32_t)i;
    uint32_t nshort = rd_u32(&r);
    if (!r.ok || nshort > 5000) { free(old_to_new); goto fail; }
    k->short_lists = nshort ? calloc(nshort, sizeof *k->short_lists) : NULL;
    if (nshort && !k->short_lists) { free(old_to_new); goto fail; }
    k->nshort = nshort;
    for (uint32_t i = 0; i < nshort; i++) {
        uint8_t plen = rd_u8(&r);
        const unsigned char *pb = rd_bytes(&r, plen);
        uint32_t cnt = rd_u32(&r);
        if (!r.ok || plen > spk || cnt > n || (plen && !pb)) { free(old_to_new); goto fail; }
        short_list *sl = &k->short_lists[i];
        sl->plen = plen;
        if (plen) {
            sl->prefix = malloc(plen);
            if (!sl->prefix) { free(old_to_new); goto fail; }
            memcpy(sl->prefix, pb, plen);
        }
        sl->indices = cnt ? malloc(sizeof(uint32_t) * cnt) : NULL;
        if (cnt && !sl->indices) { free(old_to_new); goto fail; }
        uint32_t kept_cnt = 0;
        for (uint32_t j = 0; j < cnt; j++) {
            uint32_t idx = rd_u32(&r);
            if (!r.ok || idx >= n) { free(old_to_new); goto fail; }
            if (old_to_new[idx] == UINT32_MAX) continue;
            sl->indices[kept_cnt++] = old_to_new[idx];
        }
        sl->count = kept_cnt;
    }
    free(old_to_new);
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

static int source_kind_from_name(const char *name) {
    if (!name) return -1;
    if (!strcmp(name, "lexicon")) return SRCK_LEXICON;
    if (!strcmp(name, "dictionary")) return SRCK_DICTIONARY;
    if (!strcmp(name, "command")) return SRCK_COMMAND;
    if (!strcmp(name, "compound")) return SRCK_COMPOUND;
    if (!strcmp(name, "ending")) return SRCK_ENDING;
    if (!strcmp(name, "user")) return SRCK_USER;
    if (!strcmp(name, "mixed")) return SRCK_MIXED;
    if (!strcmp(name, "other")) return SRCK_OTHER;
    return -1;
}
static bool parse_weights(const cJSON *o, double *a, double *b, double *d, double *g) {
    if (!cJSON_IsObject(o)) return false;
    double va, vb, vd, vg;
    if (!json_num(o, "context", &va) || !json_num(o, "frequency", &vb) ||
        !json_num(o, "recent", &vd) || !json_num(o, "edit_cost", &vg)) return false;
    *a = va; *b = vb; *d = vd; *g = vg;
    return true;
}

static bool parse_profile_fields(const cJSON *pj, int ki, rank_profile *p) {
    if (!cJSON_IsObject(pj)) return false;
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
    const cJSON *swj = cJSON_GetObjectItemCaseSensitive(pj, "source_weights");
    if (cJSON_IsObject(swj)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, swj) {
            int si = source_kind_from_name(it->string);
            if (si < 0 || !cJSON_IsNumber(it) || !isfinite(it->valuedouble)) return false;
            p->source_weight[si] = it->valuedouble;
        }
    }
    const cJSON *sbj = cJSON_GetObjectItemCaseSensitive(pj, "source_biases");
    if (cJSON_IsObject(sbj)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, sbj) {
            int si = source_kind_from_name(it->string);
            if (si < 0 || !cJSON_IsNumber(it) || !isfinite(it->valuedouble)) return false;
            p->source_bias[si] = it->valuedouble;
        }
    }
    /* Malformed optional mixed score fields fail closed for mixed candidates
     * only: keep loading the profile/ranking (existing candidates and
     * autoswitch stay available) and disable the mixed pool. */
    const cJSON *mwj = cJSON_GetObjectItemCaseSensitive(pj, "mixed_weight");
    if (mwj) {
        if (!cJSON_IsNumber(mwj) || !isfinite(mwj->valuedouble))
            p->mixed_bad = 1;
        else
            p->mixed_weight = mwj->valuedouble;
    }
    const cJSON *mbj = cJSON_GetObjectItemCaseSensitive(pj, "mixed_bias");
    if (mbj) {
        if (!cJSON_IsNumber(mbj) || !isfinite(mbj->valuedouble))
            p->mixed_bad = 1;
        else
            p->mixed_bias = mbj->valuedouble;
    }
    const cJSON *mfj = cJSON_GetObjectItemCaseSensitive(pj, "mixed_display_min_score");
    if (mfj) {
        if (!cJSON_IsNumber(mfj) || !isfinite(mfj->valuedouble))
            p->mixed_bad = 1;
        else {
            p->mixed_display_min_score = mfj->valuedouble;
            p->mixed_display_present = 1;
        }
    }
    json_num(pj, "neutral_context", &p->neutral_context);
    json_num(pj, "neutral_frequency", &p->neutral_frequency);
    if (!isfinite(p->neutral_context) || !isfinite(p->neutral_frequency)) return false;
    return true;
}

static bool parse_profile(const cJSON *pj, const char *surface, const char *layout, rank_entry *re) {
    if (!cJSON_IsObject(pj)) return false;
    const char *kind = json_str(pj, "kind");
    if (!kind) return false;
    int ki = !strcmp(kind, "completion") ? KIND_COMPLETION :
             !strcmp(kind, "correction") ? KIND_CORRECTION : -1;
    if (ki < 0 || re->has[ki]) return false;
    rank_profile tmp;
    memset(&tmp, 0, sizeof tmp);
    if (!parse_profile_fields(pj, ki, &tmp)) return false;
    re->prof[ki] = tmp;
    re->has[ki] = 1;
    (void)surface; (void)layout;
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
    d->mixed_ranking_ok = true;
    const char *schema = json_str(root, "schema");
    if (!schema || strcmp(schema, "hunmin.candidate-ranking/2") != 0) goto done;
    const cJSON *profs = cJSON_GetObjectItemCaseSensitive(root, "profiles");
    if (!cJSON_IsArray(profs)) goto done;
    const cJSON *pj = NULL;
    cJSON_ArrayForEach(pj, profs) {
        if (!cJSON_IsObject(pj)) goto done;
        const char *surf = json_str(pj, "surface");
        if (!surf || (strcmp(surf, "physical") && strcmp(surf, "onscreen"))) goto done;
        int si = !strcmp(surf, "physical") ? SURF_PHYSICAL : SURF_ONSCREEN;
        const char *script = json_str(pj, "script");
        const char *kind = json_str(pj, "kind");
        int ki = !kind ? -1 : !strcmp(kind, "completion") ? KIND_COMPLETION :
                 !strcmp(kind, "correction") ? KIND_CORRECTION : -1;
        if (ki < 0) goto done;
        if (!script) script = "hangul";
        if (!strcmp(script, "latin")) {
            if (d->latin_has[si][ki]) goto done;
            rank_profile tmp;
            memset(&tmp, 0, sizeof tmp);
            if (!parse_profile_fields(pj, ki, &tmp)) goto done;
            if (tmp.mixed_bad) d->mixed_ranking_ok = false;
            d->latin_prof[si][ki] = tmp;
            d->latin_has[si][ki] = 1;
            continue;
        }
        if (strcmp(script, "hangul") != 0) goto done;
        const char *lay = json_str(pj, "layout");
        if (!lay) goto done;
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
        if (re->prof[ki].mixed_bad) d->mixed_ranking_ok = false;
    }
    for (size_t i = 0; i < d->nranks; i++)
        if (!d->ranks[i].has[0] || !d->ranks[i].has[1]) goto done;
    for (int si = 0; si < 2; si++) {
        if (!d->latin_has[si][0] || !d->latin_has[si][1]) {
            /* Latin profiles are required for every surface that has profiles. */
            bool used = false;
            for (size_t i = 0; i < d->nranks; i++)
                if (d->ranks[i].surface == si) used = true;
            if (used) goto done;
        }
    }
    ok = true;
done:
    cJSON_Delete(root);
    return ok;
}

static uint16_t rd_u16(rd *r) {
    if (!r->ok || r->off + 2 > r->n) { r->ok = 0; return 0; }
    const unsigned char *q = r->p + r->off;
    r->off += 2;
    return (uint16_t)((uint16_t)q[0] | ((uint16_t)q[1] << 8));
}

static int find_word_id(const hm_cand_data *d, const char *nfc_word);

static bool load_derived(hm_cand_data *d) {
    char path[1400];
    snprintf(path, sizeof path, "%s/derived-ko.bin", d->dir);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf) return false;
    rd r = {buf, sz, 0, 1};
    const unsigned char *magic = rd_bytes(&r, 8);
    bool ok = false;
    lex_word *extra = NULL;
    uint32_t *stems = NULL, *freqs = NULL;
    uint32_t nloaded = 0;
    if (!magic || memcmp(magic, "HMRDK001", 8) != 0) goto done;
    if (rd_u32(&r) != 1) goto done;
    uint32_t nbase = rd_u32(&r);
    uint32_t nderv = rd_u32(&r);
    uint32_t nlay = rd_u32(&r);
    if (!r.ok || nbase != d->nbase || nderv > 30000 || nlay > 32) goto done;
    uint64_t skip_hash = 0;
    for (uint32_t i = 0; i < nlay; i++) {
        uint32_t ll = rd_u16(&r);
        if (!r.ok || ll == 0 || ll > 63) goto done;
        if (!rd_bytes(&r, ll)) goto done;
        skip_hash += rd_u64(&r);
    }
    (void)skip_hash;
    uint32_t cap = rd_u32(&r);
    if (!r.ok || cap > 30000 || nderv > cap) goto done;
    if (nderv) {
        extra = calloc(nderv, sizeof *extra);
        stems = calloc(nderv, sizeof *stems);
        freqs = calloc(nderv, sizeof *freqs);
        if (!extra || !stems || !freqs) goto done;
    }
    const char *prev = NULL;
    for (uint32_t i = 0; i < nderv; i++) {
        uint32_t gid = rd_u32(&r);
        if (!r.ok || gid != d->nbase + i) goto done;
        uint32_t tlen = rd_u16(&r);
        if (!r.ok || tlen == 0 || tlen > 4096) goto done;
        const unsigned char *tb = rd_bytes(&r, tlen);
        uint8_t src = rd_u8(&r);
        uint32_t stem = rd_u32(&r);
        uint32_t freq = rd_u32(&r);
        if (!r.ok || !tb || src != 0 || stem >= d->nbase || freq == 0) goto done;
        char *txt = malloc(tlen + 1);
        if (!txt) goto done;
        memcpy(txt, tb, tlen);
        txt[tlen] = 0;
        if (prev && strcmp(prev, txt) >= 0) { free(txt); goto done; }
        if (find_word_id(d, txt) >= 0) { free(txt); goto done; }
        prev = extra[i].text = txt;
        extra[i].len = tlen;
        extra[i].freq = freq;
        stems[i] = stem;
        freqs[i] = freq;
        nloaded++;
    }
    if (!r.ok || r.off != r.n) goto done;
    if (nderv) {
        lex_word *nw = realloc(d->words, (size_t)(d->nbase + nderv) * sizeof *nw);
        if (!nw) goto done;
        d->words = nw;
        memcpy(d->words + d->nbase, extra, nderv * sizeof *extra);
        free(d->derived_stem);
        free(d->derived_freq);
        d->derived_stem = stems;
        d->derived_freq = freqs;
        stems = NULL;
        freqs = NULL;
        free(extra);
        extra = NULL;
    }
    d->nderv = nderv;
    d->nwords = d->nbase + nderv;
    ok = true;
done:
    if (extra) {
        for (uint32_t i = 0; i < nloaded; i++) free(extra[i].text);
        free(extra);
    }
    free(stems);
    free(freqs);
    free(buf);
    return ok;
}

static bool rec_rule_int(const cJSON *o, const char *k, int *out, int lo, int hi) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble)) return false;
    double d = v->valuedouble;
    if (d != (double)(int)d) return false;
    int x = (int)d;
    if (x < lo || x > hi) return false;
    *out = x;
    return true;
}

/* Optional backward-compatible mixed stem+particle rules (#339). Malformed or
 * absent mixed data fails closed for mixed candidates only; it never disables
 * the rest of recognize-rules.json or autoswitch. */
static bool parse_mixed_rules(const cJSON *root, recog_rules *ru) {
    ru->mixed_present = 0;
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "mixed");
    if (!m) return false;
    if (!cJSON_IsObject(m)) return false;
    unsigned cmask = 0;
    const cJSON *classes = cJSON_GetObjectItemCaseSensitive(m, "particle_attachment_classes");
    if (!cJSON_IsArray(classes) || cJSON_GetArraySize(classes) < 1 ||
        cJSON_GetArraySize(classes) > 5) return false;
    {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, classes) {
            if (!cJSON_IsString(it) || !it->valuestring) return false;
            unsigned bit;
            if (!strcmp(it->valuestring, "nominal")) bit = 0x01u;
            else if (!strcmp(it->valuestring, "verb")) bit = 0x02u;
            else if (!strcmp(it->valuestring, "adjective")) bit = 0x04u;
            else if (!strcmp(it->valuestring, "adverb")) bit = 0x08u;
            else if (!strcmp(it->valuestring, "other")) bit = 0x10u;
            else return false;
            if (cmask & bit) return false;
            cmask |= bit;
        }
    }
    if (!cmask) return false;
    unsigned smask = 0;
    const cJSON *sources = cJSON_GetObjectItemCaseSensitive(m, "stem_sources");
    if (!cJSON_IsArray(sources) || cJSON_GetArraySize(sources) < 1 ||
        cJSON_GetArraySize(sources) > 4) return false;
    {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, sources) {
            if (!cJSON_IsString(it) || !it->valuestring) return false;
            int src;
            if (!strcmp(it->valuestring, "dictionary")) src = SRCK_DICTIONARY;
            else if (!strcmp(it->valuestring, "command")) src = SRCK_COMMAND;
            else if (!strcmp(it->valuestring, "compound")) src = SRCK_COMPOUND;
            else if (!strcmp(it->valuestring, "user")) src = SRCK_USER;
            else return false;
            unsigned bit = 1u << src;
            if (smask & bit) return false;
            smask |= bit;
        }
    }
    int min_stem = 0, max_splits = 0, max_suffix = 0, max_candidates = 0;
    if (!rec_rule_int(m, "min_stem_len", &min_stem, 1, 48) ||
        !rec_rule_int(m, "max_splits", &max_splits, 1, 64) ||
        !rec_rule_int(m, "max_suffix_keys", &max_suffix, 1, 32) ||
        !rec_rule_int(m, "max_candidates", &max_candidates, 1, 8)) return false;
    int min_typed = 3, deferred = 4;
    if (cJSON_GetObjectItemCaseSensitive(m, "min_typed_keys")) {
        if (!rec_rule_int(m, "min_typed_keys", &min_typed, 1, 64)) return false;
    }
    if (cJSON_GetObjectItemCaseSensitive(m, "deferred_max_splits_per_call")) {
        if (!rec_rule_int(m, "deferred_max_splits_per_call", &deferred, 1, 64)) return false;
    }
    int suppress_whole = 0, suppress_present = 0;
    const cJSON *suppress = cJSON_GetObjectItemCaseSensitive(m, "suppress_when_whole_recognized");
    if (suppress) {
        if (!cJSON_IsBool(suppress)) return false;
        suppress_present = 1;
        suppress_whole = cJSON_IsTrue(suppress) ? 1 : 0;
    }
    ru->mixed_class_mask = cmask;
    ru->mixed_stem_sources = smask;
    ru->mixed_min_stem_len = min_stem;
    ru->mixed_max_splits = max_splits;
    ru->mixed_max_suffix_keys = max_suffix;
    ru->mixed_max_candidates = max_candidates;
    ru->mixed_min_typed_keys = min_typed;
    ru->mixed_deferred_max_splits_per_call = deferred;
    ru->mixed_suppress_whole = suppress_whole;
    ru->mixed_suppress_present = suppress_present;
    ru->mixed_present = 1;
    return true;
}

static bool load_rules(hm_cand_data *d) {
    char path[1400];
    snprintf(path, sizeof path, "%s/recognize-rules.json", d->dir);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf || sz > 512 * 1024) { free(buf); return false; }
    cJSON *root = cJSON_ParseWithLength((const char *)buf, sz);
    free(buf);
    if (!root) return false;
    bool ok = false;
    recog_rules *ru = &d->rules;
    memset(ru, 0, sizeof *ru);
    const char *schema = json_str(root, "schema");
    if (!schema || strcmp(schema, "hunmin.candidate-recognize-rules/1") != 0) goto done;
    {
        const cJSON *ver = cJSON_GetObjectItemCaseSensitive(root, "version");
        if (!cJSON_IsNumber(ver) || (int)ver->valuedouble != 1) goto done;
    }
    const cJSON *lat = cJSON_GetObjectItemCaseSensitive(root, "latin");
    const cJSON *ko = cJSON_GetObjectItemCaseSensitive(root, "korean");
    const cJSON *ud = cJSON_GetObjectItemCaseSensitive(root, "user_dictionary");
    if (!cJSON_IsObject(lat) || !cJSON_IsObject(ko) || !cJSON_IsObject(ud)) goto done;
    if (!rec_rule_int(lat, "word_min_len", &ru->latin_word_min, 1, 128) ||
        !rec_rule_int(lat, "word_max_len", &ru->latin_word_max, 1, 128) ||
        !rec_rule_int(lat, "command_min_len", &ru->latin_command_min, 1, 128) ||
        !rec_rule_int(lat, "command_max_len", &ru->latin_command_max, 1, 128) ||
        !rec_rule_int(lat, "symbol_suffix_min_len", &ru->symbol_min, 1, 128) ||
        !rec_rule_int(lat, "symbol_suffix_max_len", &ru->symbol_max, 1, 128) ||
        !rec_rule_int(lat, "compound_min_part_len", &ru->compound_min_part, 1, 64) ||
        !rec_rule_int(lat, "compound_max_parts", &ru->compound_max_parts, 2, 8) ||
        !rec_rule_int(lat, "compound_max_len", &ru->compound_max_len, 1, 128) ||
        !rec_rule_int(lat, "compound_prefix_splits", &ru->compound_prefix_splits, 0, 32) ||
        !rec_rule_int(lat, "compound_prefix_candidates", &ru->compound_prefix_candidates, 0, 64) ||
        !rec_rule_int(lat, "edit_max_edits", &ru->edit_max_edits, 0, 2) ||
        !rec_rule_int(lat, "prefix_scan_cap", &ru->prefix_scan_cap, 0, 100000) ||
        !rec_rule_int(lat, "prefix_top_m", &ru->prefix_top_m, 1, 4096) ||
        !rec_rule_int(lat, "correction_pool_cap", &ru->correction_pool_cap, 0, 65536))
        goto done;
    const char *shape = json_str(lat, "word_shape");
    if (!shape || strlen(shape) >= sizeof ru->word_shape) goto done;
    /* The engine implements the two declared shape patterns; a different
     * pattern is unsupported schema and fails closed rather than being ignored. */
    if (strcmp(shape, "[a-z]+(?:['-][a-z]+)*") != 0) goto done;
    snprintf(ru->word_shape, sizeof ru->word_shape, "%s", shape);
    const char *cshape = json_str(lat, "command_shape");
    if (!cshape || strlen(cshape) >= sizeof ru->command_shape) goto done;
    if (strcmp(cshape, "[a-z][a-z0-9._+-]*") != 0) goto done;
    snprintf(ru->command_shape, sizeof ru->command_shape, "%s", cshape);
    const cJSON *prefs = cJSON_GetObjectItemCaseSensitive(lat, "symbol_prefixes");
    if (!cJSON_IsArray(prefs) || cJSON_GetArraySize(prefs) > 8) goto done;
    ru->nsymbol_prefixes = 0;
    {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, prefs) {
            if (!cJSON_IsString(it) || strlen(it->valuestring) != 1) goto done;
            ru->symbol_prefixes[ru->nsymbol_prefixes][0] = it->valuestring[0];
            ru->symbol_prefixes[ru->nsymbol_prefixes][1] = 0;
            ru->nsymbol_prefixes++;
        }
    }
    const cJSON *classes = cJSON_GetObjectItemCaseSensitive(lat, "symbol_suffix_classes");
    if (!cJSON_IsArray(classes) || cJSON_GetArraySize(classes) == 0) goto done;
    {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, classes) {
            if (!cJSON_IsString(it)) goto done;
            if (!strcmp(it->valuestring, "command")) ru->sym_allow_command = 1;
            else if (!strcmp(it->valuestring, "dictionary")) ru->sym_allow_dictionary = 1;
            else if (!strcmp(it->valuestring, "user")) ru->sym_allow_user = 1;
            else goto done;
        }
    }
    const char *alpha = json_str(lat, "edit_alphabet");
    if (!alpha || !*alpha || strlen(alpha) >= sizeof ru->edit_alphabet) goto done;
    for (const char *q = alpha; *q; q++) {
        if (*q < 'a' || *q > 'z') goto done;
        ru->edit_alphabet[ru->neditalphabet++] = *q;
    }
    const cJSON *adj = cJSON_GetObjectItemCaseSensitive(lat, "latin_adjacency");
    if (adj && cJSON_IsObject(adj)) {
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, adj) {
            if (!it->string || strlen(it->string) != 1) goto done;
            char base = it->string[0];
            if (base < 'a' || base > 'z' || !cJSON_IsArray(it)) goto done;
            int bi = base - 'a';
            const cJSON *x = NULL;
            cJSON_ArrayForEach(x, it) {
                if (!cJSON_IsString(x) || strlen(x->valuestring) != 1) goto done;
                char c = x->valuestring[0];
                if (c < 'a' || c > 'z' || ru->n_latin_adj[bi] >= 8) goto done;
                ru->latin_adj[bi][ru->n_latin_adj[bi]++] = c;
            }
        }
    }
    if (!rec_rule_int(ko, "max_ending_len", &ru->ko_max_ending_len, 1, 32) ||
        !rec_rule_int(ko, "max_attachments", &ru->ko_max_attachments, 1, 8) ||
        !rec_rule_int(ko, "min_stem_len", &ru->ko_min_stem_len, 1, 64) ||
        !rec_rule_int(ko, "max_word_len", &ru->ko_max_word_len, 1, 128) ||
        !rec_rule_int(ud, "max_line_bytes", &ru->user_max_line, 1, 256) ||
        !rec_rule_int(ud, "max_file_bytes", &ru->user_max_file, 1, 1048576) ||
        !rec_rule_int(ud, "max_entries", &ru->user_max_entries, 1, 20000) ||
        !rec_rule_int(ud, "prefix_scan_cap", &ru->user_prefix_cap, 0, 20000))
        goto done;
    {
        const cJSON *conds = cJSON_GetObjectItemCaseSensitive(ko, "conditions");
        const char *want[] = {"any", "final_consonant_present", "final_consonant_absent",
                              "final_consonant_present_not_rieul",
                              "final_consonant_absent_or_rieul"};
        if (!cJSON_IsArray(conds) || cJSON_GetArraySize(conds) != 5) goto done;
        int idx = 0;
        const cJSON *it = NULL;
        cJSON_ArrayForEach(it, conds) {
            if (!cJSON_IsString(it) || idx >= 5 || strcmp(it->valuestring, want[idx]) != 0) goto done;
            idx++;
        }
    }
    {
        /* Optional backward-compatible rules: absent means disabled. */
        const cJSON *contr = cJSON_GetObjectItemCaseSensitive(ko, "contractions");
        if (contr) {
            if (!cJSON_IsArray(contr) || cJSON_GetArraySize(contr) > 8) goto done;
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, contr) {
                if (!cJSON_IsString(it)) goto done;
                if (!strcmp(it->valuestring, "coda_n")) ru->ko_contraction_coda_n = 1;
                else goto done;
            }
        }
        const cJSON *seg = cJSON_GetObjectItemCaseSensitive(ko, "segmentation");
        if (seg) {
            if (!cJSON_IsObject(seg)) goto done;
            if (!rec_rule_int(seg, "max_segments", &ru->ko_seg_max_segments, 2, 8) ||
                !rec_rule_int(seg, "min_segment_len", &ru->ko_seg_min_len, 1, 16) ||
                !rec_rule_int(seg, "min_total_len", &ru->ko_seg_min_total, 2, 128) ||
                !rec_rule_int(seg, "max_work", &ru->ko_seg_max_work, 1, 10000))
                goto done;
        }
    }
    (void)parse_mixed_rules(root, ru);
    ru->loaded = true;
    ok = true;
done:
    cJSON_Delete(root);
    return ok;
}

static bool load_latin_table(hm_cand_data *d) {
    char path[1400];
    snprintf(path, sizeof path, "%s/recognize-latin.bin", d->dir);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf || sz > 8u * 1024 * 1024) { free(buf); return false; }
    rd r = {buf, sz, 0, 1};
    const unsigned char *magic = rd_bytes(&r, 8);
    bool ok = false;
    lat_entry *arr = NULL;
    if (!magic || memcmp(magic, "HMLAT001", 8) != 0) goto done;
    uint32_t lver = rd_u32(&r);
    if (lver != 1 && lver != 2) goto done;
    uint32_t n = rd_u32(&r), cap = rd_u32(&r);
    if (!r.ok || cap > 500000 || n > cap) goto done;
    arr = n ? calloc(n, sizeof *arr) : NULL;
    if (n && !arr) goto done;
    const char *prev = NULL;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t ln = rd_u16(&r);
        if (!r.ok || ln == 0 || ln > 64) goto done;
        const unsigned char *tb = rd_bytes(&r, ln);
        uint32_t count = rd_u32(&r);
        uint8_t classes = rd_u8(&r);
        if (!r.ok || !tb || count == 0) goto done;
        if (lver == 1) {
            if (classes == 0 || (classes & ~3u)) goto done;
        } else {
            if ((classes & ~7u) || !(classes & 3u)) goto done;
        }
        char *txt = malloc(ln + 1);
        if (!txt) goto done;
        memcpy(txt, tb, ln);
        txt[ln] = 0;
        if (prev && strcmp(prev, txt) >= 0) { free(txt); goto done; }
        arr[i].text = txt;
        arr[i].count = count;
        arr[i].classes = classes;
        prev = txt;
    }
    if (!r.ok || r.off != r.n) goto done;
    d->latin = arr;
    d->nlatin = n;
    arr = NULL;
    ok = true;
done:
    if (arr) {
        for (uint32_t i = 0; i < n; i++) free(arr[i].text);
        free(arr);
    }
    free(buf);
    return ok;
}

static bool load_ko_table(hm_cand_data *d) {
    char path[1400];
    snprintf(path, sizeof path, "%s/recognize-ko.bin", d->dir);
    size_t sz = 0;
    unsigned char *buf = read_file_all(path, &sz);
    if (!buf || sz > 8u * 1024 * 1024) { free(buf); return false; }
    rd r = {buf, sz, 0, 1};
    const unsigned char *magic = rd_bytes(&r, 8);
    bool ok = false;
    ko_form *forms = NULL;
    ko_end *ends = NULL;
    if (!magic || memcmp(magic, "HMRKO001", 8) != 0) goto done;
    if (rd_u32(&r) != 1) goto done;
    uint32_t nforms = rd_u32(&r), nends = rd_u32(&r), cap = rd_u32(&r);
    if (!r.ok || cap > 500000 || nforms + nends > cap) goto done;
    forms = nforms ? calloc(nforms, sizeof *forms) : NULL;
    ends = nends ? calloc(nends, sizeof *ends) : NULL;
    if ((nforms && !forms) || (nends && !ends)) goto done;
    const char *prev = NULL;
    for (uint32_t i = 0; i < nforms; i++) {
        uint32_t ln = rd_u16(&r);
        if (!r.ok || ln == 0 || ln > 256) goto done;
        const unsigned char *tb = rd_bytes(&r, ln);
        uint32_t count = rd_u32(&r);
        uint8_t classes = rd_u8(&r), flags = rd_u8(&r);
        if (!r.ok || !tb || count == 0 || classes == 0 || (classes & ~0x1fu) ||
            flags == 0 || (flags & ~3u)) goto done;
        char *txt = malloc(ln + 1);
        if (!txt) goto done;
        memcpy(txt, tb, ln);
        txt[ln] = 0;
        if (prev && strcmp(prev, txt) >= 0) { free(txt); goto done; }
        forms[i].text = txt;
        forms[i].count = count;
        forms[i].classes = classes;
        forms[i].flags = flags;
        prev = txt;
    }
    char *prev_end = NULL;
    uint8_t prev_allow = 0, prev_cond = 0;
    for (uint32_t i = 0; i < nends; i++) {
        uint32_t ln = rd_u16(&r);
        if (!r.ok || ln == 0 || ln > 256) goto done;
        const unsigned char *tb = rd_bytes(&r, ln);
        uint32_t count = rd_u32(&r);
        uint8_t allow = rd_u8(&r), cond = rd_u8(&r);
        if (!r.ok || !tb || count == 0 || allow == 0 || (allow & ~0x1fu) || cond >= 5) goto done;
        char *txt = malloc(ln + 1);
        if (!txt) goto done;
        memcpy(txt, tb, ln);
        txt[ln] = 0;
        if (prev_end) {
            int c = strcmp(prev_end, txt);
            if (c > 0 || (c == 0 && (allow < prev_allow ||
                                     (allow == prev_allow && cond <= prev_cond)))) {
                free(txt); goto done;
            }
        }
        ends[i].text = txt;
        ends[i].count = count;
        ends[i].allow = allow;
        ends[i].cond = cond;
        prev_end = txt;
        prev_allow = allow;
        prev_cond = cond;
    }
    if (!r.ok || r.off != r.n) goto done;
    d->ko_forms = forms;
    d->nko_forms = nforms;
    d->ko_ends = ends;
    d->nko_ends = nends;
    forms = NULL; ends = NULL;
    ok = true;
done:
    if (forms) {
        for (uint32_t i = 0; i < nforms; i++) free(forms[i].text);
        free(forms);
    }
    if (ends) {
        for (uint32_t i = 0; i < nends; i++) free(ends[i].text);
        free(ends);
    }
    free(buf);
    return ok;
}

/* Load the three recognition sources independently; each source contributes
 * only when its own file parses. The combined recog_ok is the all-sources
 * readiness flag (autoswitch data gate / full recognition readiness); the
 * individual flags gate only the path that needs that source. */
static void load_recognition(hm_cand_data *d) {
    if (d->recog_state) return;
    if (d->rules_state == 0) {
        d->rules_ok = load_rules(d);
        d->rules_state = d->rules_ok ? 1 : -1;
    }
    if (d->latin_state == 0) {
        d->latin_ok = load_latin_table(d);
        d->latin_state = d->latin_ok ? 1 : -1;
    }
    if (d->ko_state == 0) {
        d->ko_ok = load_ko_table(d);
        d->ko_state = d->ko_ok ? 1 : -1;
    }
    d->recog_ok = d->rules_ok && d->latin_ok && d->ko_ok;
    d->recog_state = d->recog_ok ? 1 : -1;
}

static void cand_data_clear(hm_cand_data *d) {
    if (!d) return;
    int saved_refs = d->refs;
    for (uint32_t i = 0; i < d->nwords; i++) free(d->words[i].text);
    free(d->words);
    free(d->derived_stem);
    free(d->derived_freq);
    for (uint32_t i = 0; i < d->nlatin; i++) free(d->latin[i].text);
    free(d->latin);
    for (uint32_t i = 0; i < d->nko_forms; i++) free(d->ko_forms[i].text);
    free(d->ko_forms);
    for (uint32_t i = 0; i < d->nko_ends; i++) free(d->ko_ends[i].text);
    free(d->ko_ends);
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
    d->refs = saved_refs;
    d->state = -1;
}

static const char *surface_name(int s) { return s == SURF_ONSCREEN ? "onscreen" : "physical"; }

static bool cand_find_dir(const hunmin_ctx *ctx, char *dir, size_t cap) {
    if (!ctx || !dir || cap == 0) return false;
    const char *const *dirs = NULL;
    int nd = hm_data_dirs(ctx, &dirs);
    char path[1400];
    for (int i = 0; i < nd; i++) {
        snprintf(path, sizeof path, "%s/candidate/lexicon.bin", dirs[i]);
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            snprintf(dir, cap, "%s/candidate", dirs[i]);
            return true;
        }
    }
    return false;
}

/* User-dictionary caps are declared in recognize-rules.json. This reads them
 * without forcing the full candidate load (frontends call it at layer build). */
int hm_cand_user_caps(const hunmin_ctx *ctx, int *max_line, int *max_file,
                      int *max_entries, int *prefix_cap) {
    if (max_line) *max_line = 256;
    if (max_file) *max_file = 1048576;
    if (max_entries) *max_entries = 20000;
    if (prefix_cap) *prefix_cap = 64;
    if (!ctx) return 0;
    const hm_cand_data *loaded = ctx->cand;
    if (loaded && loaded->rules.loaded && loaded->rules_state > 0) {
        if (max_line) *max_line = loaded->rules.user_max_line;
        if (max_file) *max_file = loaded->rules.user_max_file;
        if (max_entries) *max_entries = loaded->rules.user_max_entries;
        if (prefix_cap) *prefix_cap = loaded->rules.user_prefix_cap;
        return 1;
    }
    char dir[1024];
    if (!cand_find_dir(ctx, dir, sizeof dir)) return 0;
    hm_cand_data tmp;
    memset(&tmp, 0, sizeof tmp);
    snprintf(tmp.dir, sizeof tmp.dir, "%s", dir);
    if (!load_rules(&tmp)) return 0;
    if (max_line) *max_line = tmp.rules.user_max_line;
    if (max_file) *max_file = tmp.rules.user_max_file;
    if (max_entries) *max_entries = tmp.rules.user_max_entries;
    if (prefix_cap) *prefix_cap = tmp.rules.user_prefix_cap;
    return 1;
}

static hm_cand_data *cand_data_ensure(hunmin_ctx *ctx) {
    if (!ctx) return NULL;
    if (ctx->cand) return ctx->cand->state == 1 ? ctx->cand : NULL;
    hm_cand_data *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    ctx->cand = d;
    d->refs = 1;
    d->state = -1;
    char path[1400];
    if (!cand_find_dir(ctx, d->dir, sizeof d->dir)) return NULL;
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
    /* derived-ko.bin is optional per source: a missing/broken derived table
     * fails closed for derived forms only; the base lexicon candidates remain. */
    d->derived_ok = load_derived(d);
    d->derived_state = d->derived_ok ? 1 : -1;
    if (!d->derived_ok) {
        /* load_derived is transactional, but the base table is still the merged
         * table when it is absent. */
        d->nderv = 0;
        d->nwords = d->nbase;
    }
    if (!load_ranking(d)) { cand_data_clear(d); return NULL; }
    load_recognition(d);
    d->state = 1;
    return d;
}

static int cand_ref_inc(hm_cand_data *d) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedIncrement((volatile long *)&d->refs);
#else
    return __atomic_add_fetch(&d->refs, 1, __ATOMIC_RELAXED);
#endif
}
static int cand_ref_dec(hm_cand_data *d) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedDecrement((volatile long *)&d->refs);
#else
    return __atomic_sub_fetch(&d->refs, 1, __ATOMIC_ACQ_REL);
#endif
}
static hm_cand_data *cand_data_retain(hm_cand_data *d) {
    if (d) (void)cand_ref_inc(d);
    return d;
}

void hm_cand_data_free(struct hm_cand_data *d) {
    if (!d) return;
    if (cand_ref_dec(d) > 0) return;
    cand_data_clear(d);
    free(d);
}


/* -------------------------------------------------------- M1 absolute discount */
static int find_word_id(const hm_cand_data *d, const char *nfc_word) {
    if (!d || !nfc_word) return -1;
    uint32_t lo = 0, hi = d->nbase ? d->nbase : d->nwords;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(d->words[mid].text, nfc_word);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid;
        else return (int)mid;
    }
    lo = d->nbase; hi = d->nwords;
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

/* ------------------------------------------------------ shared recognition */
static int lat_exact(const hm_cand_data *d, const char *tok) {
    uint32_t lo = 0, hi = d->nlatin;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(d->latin[mid].text, tok);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid;
        else return (int)mid;
    }
    return -1;
}

/* Read-only recognition environment shared by the owner layer path and the
 * deferred mixed worker. The worker fills this from its immutable data view;
 * no layer/context access or lazy data loading is permitted there. */
typedef struct {
    hm_cand_data *d;
    hm_wordset *shared;
    hm_wordset *english;
    bool hangul_mode;
    bool old_layout;
    const hunmin_buffered_preedit *layer; /* owner only; NULL for worker */
} hm_recog_env;

static const ko_form *ko_form_find(const hm_cand_data *d, const char *txt, uint32_t *lo_out) {
    uint32_t lo = 0, hi = d->nko_forms;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(d->ko_forms[mid].text, txt);
        if (c < 0) lo = mid + 1;
        else if (c > 0) hi = mid;
        else {
            if (lo_out) *lo_out = lo;
            return &d->ko_forms[mid];
        }
    }
    if (lo_out) *lo_out = lo;
    return NULL;
}

static uint32_t ko_ending_lower(const hm_cand_data *d, const char *txt) {
    uint32_t lo = 0, hi = d->nko_ends;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(d->ko_ends[mid].text, txt);
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static bool is_modern_jamo(uint32_t c) {
    return (c >= 0x1100 && c <= 0x1112) || (c >= 0x1161 && c <= 0x1175) ||
           (c >= 0x11a8 && c <= 0x11c2) || c == 0x115f || c == 0x1160;
}

static bool has_archaic_jamo(const char *s) {
    size_t len = strlen(s);
    for (size_t i = 0; i < len;) {
        uint32_t cp = 0;
        size_t n = utf8_decode(s, len, i, &cp);
        if (!n) return false;
        i += n;
        if ((cp >= 0x1100 && cp <= 0x11ff) && !is_modern_jamo(cp)) return true;
        if (cp >= 0xa960 && cp <= 0xa97f) return true;
        if (cp >= 0xd7b0 && cp <= 0xd7ff) return true;
    }
    return false;
}

static int ko_stem_classes(const hm_recog_env *ev, const char *stem,
                           uint8_t *flags_out) {
    const hm_cand_data *d = ev->d;
    int wid = find_word_id(d, stem);
    const ko_form *f = ko_form_find(d, stem, NULL);
    if (wid >= 0 || (f && (f->flags & 1))) {
        if (f) {
            if (flags_out) *flags_out = f->flags;
            return f->classes;
        }
        if (wid >= 0 && wid >= (int)d->nbase) {
            if (flags_out) *flags_out = 3;
            return KO_CLASS_NOMINAL;
        }
        if (flags_out) *flags_out = 3;
        return KO_CLASS_NOMINAL;
    }
    if (f && (f->flags & 2)) {
        if (flags_out) *flags_out = f->flags;
        return f->classes;
    }
    if (ev->english && hm_wordset_has_local(ev->english, stem)) {
        if (flags_out) *flags_out = 3;
        return KO_CLASS_NOMINAL;
    }
    return 0;
}

static bool ko_condition_holds(int cond, const char *stem) {
    size_t len = strlen(stem);
    if (!len) return false;
    uint32_t cp = 0;
    for (size_t off = 0; off < len;) {
        uint32_t c = 0;
        size_t n = utf8_decode(stem, len, off, &c);
        if (!n) return false;
        cp = c;
        off += n;
    }
    if (cp < 0xac00 || cp > 0xd7a3) return cond == 0;
    int jong = (int)((cp - 0xac00) % 28);
    switch (cond) {
    case 0: return true;
    case 1: return jong != 0;
    case 2: return jong == 0;
    case 3: return jong != 0 && jong != 8;
    case 4: return jong == 0 || jong == 8;
    default: return false;
    }
}

/* Exact standalone Korean forms only: lexicon/derived words, ko_form standalone
 * words and user words. Ending/particle rows are not standalone forms, so a
 * contraction or segmentation step can never validate a bare suffix. */
static bool ko_exact_standalone(const hm_recog_env *ev, const char *form) {
    if (!form || !*form) return false;
    if (find_word_id(ev->d, form) >= 0) return true;
    const ko_form *f = ko_form_find(ev->d, form, NULL);
    if (f && (f->flags & 1)) return true;
    if (ev->english && hm_wordset_has_local(ev->english, form)) return true;
    return false;
}

/* Strip a final modern Hangul syllable's coda ㄴ (jong index 4). */
static bool ko_strip_coda_n(const char *s, char *out, size_t cap) {
    size_t len = strlen(s);
    if (!len || len + 1 > cap) return false;
    size_t start = len - 1;
    while (start > 0 && ((unsigned char)s[start] & 0xc0) == 0x80) start--;
    uint32_t cp = 0;
    size_t n = utf8_decode(s, len, start, &cp);
    if (!n || start + n != len) return false;
    if (cp < 0xac00 || cp > 0xd7a3) return false;
    if ((int)((cp - 0xac00) % 28) != 4) return false;
    if (start) memcpy(out, s, start);
    size_t put = utf8_put(out + start, cap - start, cp - 4);
    if (!put) return false;
    out[start + put] = 0;
    return true;
}

/* Data-declared contraction rule (recognize-rules.json korean.contractions):
 * a reading ending in coda ㄴ is recognised when the stripped form is an exact
 * standalone Korean form. Recursion depth and word-length caps are bounded. */
static bool ko_contraction_match(const hm_recog_env *ev, const char *form,
                                 int depth, char *base_out, size_t basecap) {
    if (!ev->d->rules.ko_contraction_coda_n || depth > 1) return false;
    size_t len = strlen(form);
    if (!len || len > (size_t)ev->d->rules.ko_max_word_len * 3) return false;
    char stripped[512];
    if (!ko_strip_coda_n(form, stripped, sizeof stripped)) return false;
    if (ko_exact_standalone(ev, stripped)) {
        if (base_out && basecap) snprintf(base_out, basecap, "%s", stripped);
        return true;
    }
    return ko_contraction_match(ev, stripped, depth + 1, base_out, basecap);
}

static bool ko_decompose(const hm_recog_env *ev, const char *nfc, int depth,
                         char *parts, size_t partscap) {
    const hm_cand_data *d = ev->d;
    size_t len = strlen(nfc);
    if (len > (size_t)d->rules.ko_max_word_len * 3) return false;
    int wid = find_word_id(d, nfc);
    if (wid >= 0 && depth >= 0) {
        /* exact recognized word at this level ends a valid decomposition */
        return depth == 0;
    }
    const ko_form *f = ko_form_find(d, nfc, NULL);
    if (f && (f->flags & 1) && depth == 0) return true;
    if (ev->english && hm_wordset_has_local(ev->english, nfc) && depth == 0) return true;
    if (depth >= d->rules.ko_max_attachments) return false;
    int maxs = d->rules.ko_max_ending_len * 3;
    if ((int)len < maxs) maxs = (int)len;
    for (int slen = 1; slen <= maxs; slen++) {
        /* find a UTF-8 boundary at len-slen */
        size_t cut = len - (size_t)slen;
        if (cut && ((unsigned char)nfc[cut] & 0xc0) == 0x80) continue;
        const char *suf = nfc + cut;
        uint32_t idx = ko_ending_lower(d, suf);
        if (idx >= d->nko_ends) continue;
        char *stem = malloc(cut + 1);
        if (!stem) return false;
        memcpy(stem, nfc, cut);
        stem[cut] = 0;
        bool matched = false;
        while (idx < d->nko_ends && !strcmp(d->ko_ends[idx].text, suf)) {
            const ko_end *e = &d->ko_ends[idx++];
            if (cut < (size_t)d->rules.ko_min_stem_len) continue;
            if (!ko_condition_holds(e->cond, stem)) continue;
            uint8_t flags = 0;
            int classes = ko_stem_classes(ev, stem, &flags);
            if (!(classes & e->allow)) continue;
            if (flags || find_word_id(d, stem) >= 0) {
                matched = true;
                break;
            }
            if (depth + 1 < d->rules.ko_max_attachments &&
                ko_decompose(ev, stem, depth + 1, parts, partscap)) {
                matched = true;
                break;
            }
        }
        if (matched) {
            if (parts && *parts == 0) {
                snprintf(parts, partscap, "%s+%s", stem, suf);
            }
            free(stem);
            return true;
        }
        free(stem);
    }
    return false;
}

/* ------------------------------------------- bounded eojeol segmentation
 * When a whole Hangul reading is not recognised by the exact/decomposition/
 * contraction rules, a deterministic memoised DP may split it into 2..N pieces
 * each recognised by those same rules. Bounds (max segments, minimum segment
 * length, max work) come from recognize-rules.json korean.segmentation; the
 * commit text is never changed (no spaces are inserted), only parts are
 * reported for diagnostics. Enabled only in the Latin/English composing layer
 * (caller gates on !l->hangul_mode) so Hangul-mode Latin switches stay
 * one-sided. */
#define KO_SEG_MAX_SYLLABLES 129
#define KO_SEG_MAX_PARTS 9

typedef struct {
    const hm_recog_env *ev;
    const char *nfc;
    size_t off[KO_SEG_MAX_SYLLABLES];
    int n;
    int max_seg, min_len, max_work, work;
    signed char memo[KO_SEG_MAX_SYLLABLES][KO_SEG_MAX_PARTS];
    short next_end[KO_SEG_MAX_SYLLABLES][KO_SEG_MAX_PARTS];
} ko_seg_ctx;

static bool ko_segment_recognized(const hm_recog_env *ev, const char *seg) {
    if (!seg || !*seg) return false;
    if (strlen(seg) > (size_t)ev->d->rules.ko_max_word_len * 3) return false;
    char parts[256];
    parts[0] = 0;
    if (ko_decompose(ev, seg, 0, parts, sizeof parts)) return true;
    char base[512];
    return ko_contraction_match(ev, seg, 0, base, sizeof base);
}

static bool ko_seg_dp(ko_seg_ctx *c, int pos, int used) {
    if (pos == c->n) return used >= 2;
    if (used >= c->max_seg) return false;
    if (c->memo[pos][used] >= 0) return c->memo[pos][used] != 0;
    c->memo[pos][used] = 0;
    for (int end = c->n; end >= pos + c->min_len; end--) {
        int left = c->n - end;
        if (left > 0 && left < c->min_len) continue;
        if (left > 0 && used + 1 >= c->max_seg) continue;
        if (end == c->n && used + 1 < 2) continue;
        if (c->work >= c->max_work) return false;
        c->work++;
        size_t s = c->off[pos], e = c->off[end];
        size_t seg_len = e - s;
        if (seg_len == 0 || seg_len >= 512) continue;
        char seg[512];
        memcpy(seg, c->nfc + s, seg_len);
        seg[seg_len] = 0;
        if (!ko_segment_recognized(c->ev, seg)) continue;
        if (ko_seg_dp(c, end, used + 1)) {
            c->memo[pos][used] = 1;
            c->next_end[pos][used] = (short)end;
            return true;
        }
    }
    return false;
}

static bool ko_segment(const hm_recog_env *ev, const char *nfc,
                       char *parts, size_t partscap) {
    const hm_cand_data *d = ev->d;
    if (!d->rules.ko_seg_max_segments) return false;
    size_t len = strlen(nfc);
    if (!len || len > (size_t)d->rules.ko_max_word_len * 3) return false;
    ko_seg_ctx c;
    memset(&c, 0, sizeof c);
    c.ev = ev; c.nfc = nfc;
    c.max_seg = d->rules.ko_seg_max_segments;
    c.min_len = d->rules.ko_seg_min_len;
    c.max_work = d->rules.ko_seg_max_work;
    for (int i = 0; i < KO_SEG_MAX_SYLLABLES; i++)
        for (int j = 0; j < KO_SEG_MAX_PARTS; j++) {
            c.memo[i][j] = -1;
            c.next_end[i][j] = -1;
        }
    int n = 0;
    size_t i = 0;
    c.off[0] = 0;
    while (i < len) {
        uint32_t cp = 0;
        size_t cl = utf8_decode(nfc, len, i, &cp);
        if (!cl || cp < 0xac00 || cp > 0xd7a3) return false;
        i += cl;
        n++;
        if (n >= KO_SEG_MAX_SYLLABLES) return false;
        c.off[n] = i;
    }
    c.n = n;
    if (n < 2 * c.min_len || n < d->rules.ko_seg_min_total || c.max_seg < 2)
        return false;
    if (!ko_seg_dp(&c, 0, 0)) return false;
    if (parts && partscap) {
        parts[0] = 0;
        int pos = 0, used = 0;
        size_t out = 0;
        while (pos < n) {
            int end = c.next_end[pos][used];
            if (end <= pos) break;
            size_t s = c.off[pos], e = c.off[end];
            if (out > 0 && out + 1 < partscap) parts[out++] = '+';
            size_t seg_len = e - s;
            if (out + seg_len >= partscap) seg_len = partscap - 1 - out;
            memcpy(parts + out, nfc + s, seg_len);
            out += seg_len;
            parts[out] = 0;
            pos = end;
            used++;
        }
    }
    return true;
}

static int recognition_ensure_latin(const hunmin_buffered_preedit *l) {
    if (!l || !l->ctx) return 0;
    hm_cand_data *d = cand_data_ensure((hunmin_ctx *)l->ctx);
    return d && d->rules_ok && d->latin_ok ? 1 : 0;
}

static int recognition_ensure_ko(const hunmin_buffered_preedit *l) {
    if (!l || !l->ctx) return 0;
    hm_cand_data *d = cand_data_ensure((hunmin_ctx *)l->ctx);
    return d && d->rules_ok && d->ko_ok ? 1 : 0;
}

int hm_cand_recognition_ready(const hunmin_buffered_preedit *l) {
    if (!l || !l->ctx) return 0;
    hm_cand_data *d = cand_data_ensure((hunmin_ctx *)l->ctx);
    return d && d->recog_ok ? 1 : 0;
}

int hm_recognition_load(hunmin_ctx *ctx) {
    hm_cand_data *d = cand_data_ensure(ctx);
    return d && d->recog_ok ? 1 : 0;
}
static uint32_t le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t le64(const unsigned char *p) {
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

static int probe_magic_header(const char *path, const char *magic, uint32_t want_ver,
                              int kind) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1; /* missing */
    unsigned char b[32];
    size_t got = fread(b, 1, sizeof b, f);
    fclose(f);
    if (got < 20 || memcmp(b, magic, 8) != 0) return 0;
    if (kind == 1) { /* latin: updated engine accepts legacy v1 and v2 */
        uint32_t v = le32(b + 8);
        if (v != 1 && v != 2) return 0;
    } else if (le32(b + 8) != want_ver) return 0;
    if (kind == 0) { /* lexicon */
        if (got < 24) return 0;
        uint32_t nw = le32(b + 12);
        uint64_t total = le64(b + 16);
        if (nw == 0 || nw > 5000000 || total == 0) return 0;
        return 1;
    }
    if (kind == 1) { /* latin */
        uint32_t n = le32(b + 12), cap = le32(b + 16);
        if (cap > 500000 || n > cap) return 0;
        return 1;
    }
    if (kind == 2) { /* ko */
        uint32_t nf = le32(b + 12), ne = le32(b + 16), cap = le32(b + 20);
        if (cap > 500000 || nf + ne > cap) return 0;
        return 1;
    }
    if (kind == 3) { /* derived */
        if (got < 24) return 0;
        uint32_t nbase = le32(b + 12), nd = le32(b + 16), nl = le32(b + 20);
        if (nbase == 0 || nd > 30000 || nl > 32) return 0;
        return 1;
    }
    return 0;
}

static int probe_rules_json(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz <= 0 || sz > 512 * 1024) { fclose(f); return 0; }
    unsigned char *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return 0; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 0; }
    cJSON *root = cJSON_ParseWithLength((const char *)buf, (size_t)sz);
    free(buf);
    if (!root) return 0;
    int ok = 0;
    const char *schema = json_str(root, "schema");
    const cJSON *ver = cJSON_GetObjectItemCaseSensitive(root, "version");
    if (schema && !strcmp(schema, "hunmin.candidate-recognize-rules/1") &&
        cJSON_IsNumber(ver) && (int)ver->valuedouble == 1) {
        const cJSON *lat = cJSON_GetObjectItemCaseSensitive(root, "latin");
        const cJSON *ko = cJSON_GetObjectItemCaseSensitive(root, "korean");
        const cJSON *ud = cJSON_GetObjectItemCaseSensitive(root, "user_dictionary");
        if (cJSON_IsObject(lat) && cJSON_IsObject(ko) && cJSON_IsObject(ud))
            ok = 1;
    }
    cJSON_Delete(root);
    return ok;
}

int hm_autoswitch_data_status(hunmin_ctx *ctx) {
    if (!ctx) return 5; /* HUNMIN_AUTOSWITCH_DATA_ERROR */
    if (ctx->autoswitch_status_set) return ctx->autoswitch_status;
    ctx->autoswitch_status_set = 1;
    int ms = hm_modes_data_present(ctx);
    if (ms != 1) {
        ctx->autoswitch_status = ms == -2 ? 2 : 1; /* MODES_BROKEN : MODES_MISSING */
        return ctx->autoswitch_status;
    }
    const char *const *dirs = NULL;
    int nd = hm_data_dirs(ctx, &dirs);
    char cdir[1400];
    bool found = false;
    for (int i = 0; i < nd; i++) {
        char path[1600];
        snprintf(path, sizeof path, "%s/candidate/lexicon.bin", dirs[i]);
        FILE *f = fopen(path, "rb");
        if (f) { fclose(f); snprintf(cdir, sizeof cdir, "%s/candidate", dirs[i]); found = true; break; }
    }
    if (!found) {
        ctx->autoswitch_status = 3; /* RECOGNITION_MISSING */
        return ctx->autoswitch_status;
    }
    char path[1600];
    bool missing = false, broken = false;
    snprintf(path, sizeof path, "%s/lexicon.bin", cdir);
    int pr = probe_magic_header(path, "HMLEX001", 1, 0);
    if (pr == -1) missing = true; else if (pr == 0) broken = true;
    snprintf(path, sizeof path, "%s/recognize-rules.json", cdir);
    pr = probe_rules_json(path);
    if (pr == -1) missing = true; else if (pr == 0) broken = true;
    snprintf(path, sizeof path, "%s/recognize-latin.bin", cdir);
    pr = probe_magic_header(path, "HMLAT001", 1, 1);
    if (pr == -1) missing = true; else if (pr == 0) broken = true;
    snprintf(path, sizeof path, "%s/recognize-ko.bin", cdir);
    pr = probe_magic_header(path, "HMRKO001", 1, 2);
    if (pr == -1) missing = true; else if (pr == 0) broken = true;
    snprintf(path, sizeof path, "%s/derived-ko.bin", cdir);
    pr = probe_magic_header(path, "HMRDK001", 1, 3);
    if (pr == -1) missing = true; else if (pr == 0) broken = true;
    ctx->autoswitch_status = missing ? 3 : broken ? 4 : 0;
    return ctx->autoswitch_status;
}

static bool latin_shape_word(const char *s, const recog_rules *ru) {
    size_t n = strlen(s);
    if ((int)n < ru->latin_word_min || (int)n > ru->latin_word_max) return false;
    bool in_run = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') { in_run = true; continue; }
        if ((c == '\'' || c == '-') && in_run) { in_run = false; continue; }
        return false;
    }
    return in_run;
}

static bool latin_shape_command(const char *s, const recog_rules *ru) {
    size_t n = strlen(s);
    if ((int)n < ru->latin_command_min || (int)n > ru->latin_command_max) return false;
    if (!(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (size_t i = 1; i < n; i++) {
        char c = s[i];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '.' || c == '_' || c == '+' || c == '-') continue;
        return false;
    }
    return true;
}

/* Exact Latin word lookup in one source. `for_compound` enables the #339
 * atomic/non-combinable rule: an atomic recognize-latin row is not a compound
 * part unless the token is an en-US dictionary word or a user word. Whole
 * exact/prefix/command/symbol/mixed-stem recognition uses for_compound=false
 * and keeps the original class precedence. */
static int latin_exact_simple_env(const hm_recog_env *ev, const char *tok,
                                  const char **kind_out, bool for_compound) {
    const hm_cand_data *d = ev->d;
    if (ev->english && hm_wordset_is_user_overlay(ev->english) &&
        hm_wordset_has_local(ev->english, tok)) {
        if (kind_out) *kind_out = "user";
        return 1;
    }
    int ei = lat_exact(d, tok);
    bool classes = ei >= 0;
    bool has_cmd = classes && (d->latin[ei].classes & 2);
    bool has_dict = classes && (d->latin[ei].classes & 1);
    bool atomic = classes && (d->latin[ei].classes & 4);
    bool row_combinable = classes && (has_cmd || has_dict) && !atomic;
    bool en_word = (ev->shared && hm_wordset_has(ev->shared, tok)) ||
                   (ev->english && !hm_wordset_is_user_overlay(ev->english) &&
                    hm_wordset_has_local(ev->english, tok));
    if (!for_compound) {
        if (has_cmd) {
            if (kind_out) *kind_out = "command";
            return 1;
        }
        if (en_word) {
            if (kind_out) *kind_out = "dictionary";
            return 1;
        }
        if (has_dict) {
            if (kind_out) *kind_out = "dictionary";
            return 1;
        }
        return 0;
    }
    /* Compound-part eligibility: user > non-atomic command/dictionary row >
     * en-US dictionary (en-US words stay combinable regardless of the marker). */
    if (row_combinable && has_cmd) {
        if (kind_out) *kind_out = "command";
        return 1;
    }
    if (en_word) {
        if (kind_out) *kind_out = "dictionary";
        return 1;
    }
    if (row_combinable && has_dict) {
        if (kind_out) *kind_out = "dictionary";
        return 1;
    }
    return 0;
}

static int latin_exact_simple(const hm_cand_data *d, const hunmin_buffered_preedit *l,
                              const char *tok, const char **kind_out) {
    hm_recog_env ev;
    memset(&ev, 0, sizeof ev);
    ev.d = d;
    ev.shared = l && l->ctx ? hm_wordset_shared((hunmin_ctx *)l->ctx) : NULL;
    ev.english = l ? l->english : NULL;
    return latin_exact_simple_env(&ev, tok, kind_out, false);
}

static int latin_compound_part(const hm_cand_data *d, const hunmin_buffered_preedit *l,
                               const char *tok, const char **kind_out) {
    hm_recog_env ev;
    memset(&ev, 0, sizeof ev);
    ev.d = d;
    ev.shared = l && l->ctx ? hm_wordset_shared((hunmin_ctx *)l->ctx) : NULL;
    ev.english = l ? l->english : NULL;
    return latin_exact_simple_env(&ev, tok, kind_out, true);
}

static bool latin_compound_dp_env(const hm_recog_env *ev, const char *s,
                                  size_t pos, int depth, char *parts,
                                  size_t partscap, bool *first) {
    const hm_cand_data *d = ev->d;
    size_t n = strlen(s);
    if (pos >= n) return depth >= 2;
    if (depth >= d->rules.compound_max_parts) return false;
    size_t rem = n - pos;
    for (size_t take = (size_t)d->rules.compound_min_part; take <= rem; take++) {
        if (depth + 1 == d->rules.compound_max_parts && take != rem) continue;
        char part[128];
        if (take >= sizeof part) break;
        memcpy(part, s + pos, take);
        part[take] = 0;
        const char *kind = NULL;
        if (!latin_exact_simple_env(ev, part, &kind, true)) continue;
        size_t oldlen = strlen(parts);
        if (depth == 0) {
            snprintf(parts, partscap, "%s", part);
        } else {
            size_t pl = strlen(parts);
            if (pl + 1 + take >= partscap) continue;
            parts[pl] = '+';
            memcpy(parts + pl + 1, part, take + 1);
        }
        if (pos + take == n) {
            if (depth + 1 >= 2) { *first = false; return true; }
            parts[oldlen] = 0;
            continue;
        }
        if (latin_compound_dp_env(ev, s, pos + take, depth + 1, parts, partscap, first))
            return true;
        parts[oldlen] = 0;
    }
    return false;
}

static void recog_env_from_layer(const hm_recog_env *ev,
                                 const hunmin_buffered_preedit *l,
                                 bool need_latin_shared) {
    hm_recog_env *e = (hm_recog_env *)ev;
    memset(e, 0, sizeof *e);
    e->d = l->ctx ? l->ctx->cand : NULL;
    e->shared = (need_latin_shared && l->ctx)
                    ? hm_wordset_shared((hunmin_ctx *)l->ctx) : NULL;
    e->english = l->english;
    e->hangul_mode = l->hangul_mode;
    e->layer = l;
    if (l->ctx && l->hangul_id) {
        for (int i = 0; i < l->ctx->n; i++)
            if (!strcmp(l->ctx->layouts[i].id, l->hangul_id))
                e->old_layout = l->ctx->layouts[i].old_hangul_structural;
    }
}

int hm_recog_latin_env(const hm_recog_env *ev, const char *reading,
                       hm_recog_info *out) {
    if (out) { memset(out, 0, sizeof *out); out->source_kind = "other"; }
    if (!ev || !ev->d || !reading || !*reading) return 0;
    hm_cand_data *d = ev->d;
    char *low = strdup0(reading);
    if (!low) return 0;
    for (char *q = low; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
    if (d->rules.nsymbol_prefixes) {
        for (int i = 0; i < d->rules.nsymbol_prefixes; i++) {
            char pref = d->rules.symbol_prefixes[i][0];
            if (low[0] != pref) continue;
            const char *suf = low + 1;
            int n = (int)strlen(suf);
            if (n < d->rules.symbol_min || n > d->rules.symbol_max) { free(low); return 0; }
            const char *kind = NULL;
            int ok = 0;
            if (d->rules.sym_allow_user && ev->english &&
                hm_wordset_is_user_overlay(ev->english) &&
                hm_wordset_has_local(ev->english, suf)) ok = 1;
            if (!ok && d->rules.sym_allow_command) {
                int ei = lat_exact(d, suf);
                if (ei >= 0 && (d->latin[ei].classes & 2)) ok = 1;
            }
            if (!ok && d->rules.sym_allow_dictionary) {
                if (latin_exact_simple_env(ev, suf, &kind, false) &&
                    kind && !strcmp(kind, "dictionary")) ok = 1;
                int ei = lat_exact(d, suf);
                if (!ok && ei >= 0) ok = 1;
            }
            if (ok) {
                if (out) {
                    out->recognized = true;
                    out->sources = 4;
                    out->source_kind = "command";
                }
                free(low);
                return 1;
            }
            free(low);
            return 0;
        }
    }
    if (!latin_shape_word(low, &d->rules) && !latin_shape_command(low, &d->rules)) {
        free(low);
        return 0;
    }
    if (ev->english && hm_wordset_is_user_overlay(ev->english) &&
        hm_wordset_has_local(ev->english, low)) {
        if (out) { out->recognized = true; out->sources = 32; out->source_kind = "user"; }
        free(low);
        return 1;
    }
    int ei = lat_exact(d, low);
    if (ei >= 0 && (d->latin[ei].classes & 2)) {
        if (out) { out->recognized = true; out->sources = 2; out->source_kind = "command"; }
        free(low);
        return 1;
    }
    int len = (int)strlen(low);
    if (len <= d->rules.compound_max_len) {
        char parts[256];
        parts[0] = 0;
        bool first = false;
        if (latin_compound_dp_env(ev, low, 0, 0, parts, sizeof parts, &first)) {
            if (out) {
                out->recognized = true;
                out->sources = 8;
                out->source_kind = "compound";
                snprintf(out->parts, sizeof out->parts, "%s", parts);
            }
            free(low);
            return 1;
        }
    }
    if (ev->shared && hm_wordset_has(ev->shared, low)) {
        if (out) { out->recognized = true; out->sources = 1; out->source_kind = "dictionary"; }
        free(low);
        return 1;
    }
    if (ev->english && !hm_wordset_is_user_overlay(ev->english) &&
        hm_wordset_has_local(ev->english, low)) {
        if (out) { out->recognized = true; out->sources = 1; out->source_kind = "dictionary"; }
        free(low);
        return 1;
    }
    if (ei >= 0 && (d->latin[ei].classes & 1)) {
        if (out) { out->recognized = true; out->sources = 1; out->source_kind = "dictionary"; }
        free(low);
        return 1;
    }
    free(low);
    return 0;
}

int hm_recog_latin(const hunmin_buffered_preedit *l, const char *reading,
                   hm_recog_info *out) {
    if (out) { memset(out, 0, sizeof *out); out->source_kind = "other"; }
    if (!l || !reading || !*reading || !recognition_ensure_latin(l)) return 0;
    hm_recog_env ev;
    recog_env_from_layer(&ev, l, true);
    return hm_recog_latin_env(&ev, reading, out);
}

int hm_recog_korean_env(const hm_recog_env *ev, const char *reading,
                        hm_recog_info *out) {
    if (out) { memset(out, 0, sizeof *out); out->source_kind = "other"; }
    if (!ev || !ev->d || !reading || !*reading) return 0;
    hm_cand_data *d = ev->d;
    if (ev->old_layout && has_archaic_jamo(reading)) {
        int ok = ev->layer ? hangul_valid_for(ev->layer, reading) : 0;
        if (ok && out) { out->recognized = true; out->source_kind = "other"; out->sources = 16; }
        return ok;
    }
    char *nfc = normalize_nfc(reading);
    if (!nfc) return 0;
    if (ev->english && hm_wordset_is_user_overlay(ev->english) &&
        hm_wordset_has_local(ev->english, nfc)) {
        if (out) { out->recognized = true; out->source_kind = "user"; out->sources = 32; }
        free(nfc);
        return 1;
    }
    int wid = find_word_id(d, nfc);
    if (wid >= 0) {
        if (out) {
            out->recognized = true;
            out->source_kind = wid >= (int)d->nbase ? "ending" : "lexicon";
            out->sources = wid >= (int)d->nbase ? 16 : 64;
        }
        free(nfc);
        return 1;
    }
    const ko_form *f = ko_form_find(d, nfc, NULL);
    if (f && (f->flags & 1)) {
        if (out) { out->recognized = true; out->source_kind = "lexicon"; out->sources = 64; }
        free(nfc);
        return 1;
    }
    char parts[256];
    parts[0] = 0;
    if (ko_decompose(ev, nfc, 0, parts, sizeof parts)) {
        if (out) {
            out->recognized = true;
            out->source_kind = "ending";
            out->sources = 16;
            snprintf(out->parts, sizeof out->parts, "%s", parts);
        }
        free(nfc);
        return 1;
    }
    char contracted[512];
    if (ko_contraction_match(ev, nfc, 0, contracted, sizeof contracted)) {
        if (out) {
            out->recognized = true;
            out->source_kind = "ending";
            out->sources = 16;
            snprintf(out->parts, sizeof out->parts, "%s+coda_n", contracted);
        }
        free(nfc);
        return 1;
    }
    if (!ev->hangul_mode) {
        parts[0] = 0;
        if (ko_segment(ev, nfc, parts, sizeof parts)) {
            if (out) {
                out->recognized = true;
                out->source_kind = "compound";
                out->sources = 8;
                snprintf(out->parts, sizeof out->parts, "%s", parts);
            }
            free(nfc);
            return 1;
        }
    }
    free(nfc);
    return 0;
}

int hm_recog_korean(const hunmin_buffered_preedit *l, const char *reading,
                    hm_recog_info *out) {
    if (out) { memset(out, 0, sizeof *out); out->source_kind = "other"; }
    if (!l || !reading || !*reading || !recognition_ensure_ko(l)) return 0;
    hm_recog_env ev;
    recog_env_from_layer(&ev, l, false);
    return hm_recog_korean_env(&ev, reading, out);
}

void hm_recognition_rules_symbol_prefixes(const hunmin_buffered_preedit *l,
                                          const char **out, int *n) {
    if (n) *n = 0;
    if (!l || !l->ctx) return;
    hm_cand_data *d = l->ctx->cand;
    if (!d || !d->rules_ok) return;
    int k = d->rules.nsymbol_prefixes;
    if (k > 8) k = 8;
    if (out) for (int i = 0; i < k; i++) out[i] = d->rules.symbol_prefixes[i];
    if (n) *n = k;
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

struct hunmin_mixed_request;
struct hunmin_mixed_stage;
struct hm_prepared_view;
static void mixed_request_do_cancel(struct hunmin_mixed_request *req);
static void mixed_request_do_release(struct hunmin_mixed_request *req);
static void mixed_view_cached_release(struct hm_prepared_view *v);
static void mixed_view_prewarm(hunmin_buffered_preedit *l);

struct cand_entry {
    uint32_t word_id; /* UINT32_MAX for virtual Latin/ending entries */
    char *text_nfd;
    int language;
    int source_kind;
    int kind;
    int cause;
    int first_error;
    unsigned guard;
    uint8_t mixed_allow, mixed_cond;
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
    /* Per-displayed-rank selection bindings (#308) and the deprecated legacy
     * cursor binding kept as internal/test compatibility only. */
    int select_key[8];
    int select_shift[8];
    int legacy_select_key, legacy_select_shift;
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
    uint64_t display_epoch;   /* #339 valid-list display epoch (choose_at) */
    uint64_t mixed_job_seq;   /* #339 job sequence owning the current snapshot */
    struct hunmin_mixed_request *mixed_req; /* retained reference; NULL when none */
    struct hm_prepared_view *mixed_view; /* cached immutable prepared-data view */
    double margin;
    double margin_offset;
    struct cand_entry entries[16];
    char version_out[192];
    char *typed_buf;
    size_t typed_cap;
    void (*prov_detach)(void *, hunmin_buffered_preedit *);
    void *prov_detach_user;
};

static void layer_mixed_clear(hm_cand_layer *c) {
    if (!c) return;
    struct hunmin_mixed_request *r = c->mixed_req;
    c->mixed_req = NULL;
    c->mixed_job_seq++;
    if (r) {
        mixed_request_do_cancel(r);
        mixed_request_do_release(r);
    }
}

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

/* Owner-thread hook when the layer user dictionary changes: a new prepared
 * view must be built for later requests; an already-created snapshot keeps its
 * retained immutable view reference. */
void hm_cand_on_user_words_changed(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    if (l->cand->mixed_view) {
        mixed_view_cached_release(l->cand->mixed_view);
        l->cand->mixed_view = NULL;
    }
    /* Cancel an in-flight snapshot that was built from the previous user-word
     * state; the worker keeps its immutable view clone alive until it returns. */
    layer_mixed_clear(l->cand);
}

void hm_cand_invalidate(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    layer_mixed_clear(l->cand);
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
    /* #308 defaults: F1 selects displayed rank 0, F2 rank 1; ranks 2..7
     * unbound; no default digit/Space binding; legacy cursor unset. */
    for (int r = 0; r < 8; r++) {
        c->select_key[r] = 0;
        c->select_shift[r] = 0;
    }
    c->select_key[0] = 0x100 + (int)HUNMIN_KEY_F1;
    c->select_key[1] = 0x100 + (int)HUNMIN_KEY_F2;
    c->legacy_select_key = 0;
    c->legacy_select_shift = 0;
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
    layer_mixed_clear(c);
    if (c->mixed_view) {
        mixed_view_cached_release(c->mixed_view);
        c->mixed_view = NULL;
    }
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
    const hm_layout *L = NULL;
    if (l->hangul_mode) {
        L = l->ctx ? find_layout(l->ctx, l->hangul_id) : NULL;
        if (!L || !L->composes_hangul) { c->keys_bad = true; return; }
    } else {
        bool as_on = l->ic && l->ic->autoswitch &&
                     l->commit_policy != HUNMIN_COMMIT_PER_SYLLABLE;
        if (!as_on) { c->keys_bad = true; return; }
        L = l->ctx && l->latin_id ? find_layout(l->ctx, l->latin_id) : NULL;
        if (!L) { c->keys_bad = true; return; }
    }
    uint8_t tok = 0;
    if (!canonical_token(L, base, shift, &tok)) {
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
    if (l->hangul_mode && full_word && *full_word) add_context_word(l->cand, full_word);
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

size_t hm_cand_key_count_now(const hunmin_buffered_preedit *l) {
    return (l && l->cand) ? l->cand->nwkeys : 0;
}

void hm_cand_save_snapshot_state(const hunmin_buffered_preedit *l,
                                 size_t *nwkeys, bool *keys_bad,
                                 size_t *prefix_len, int *prefix_valid) {
    hm_cand_layer *c = l ? l->cand : NULL;
    if (nwkeys) *nwkeys = c ? c->nwkeys : 0;
    if (keys_bad) *keys_bad = c ? c->keys_bad : false;
    if (prefix_len) *prefix_len = c ? c->prefix_len : 0;
    if (prefix_valid) *prefix_valid = c ? c->prefix_valid : -1;
}

void hm_cand_restore_snapshot_state(hunmin_buffered_preedit *l,
                                    size_t nwkeys, bool keys_bad,
                                    size_t prefix_len, int prefix_valid) {
    if (!l || !l->cand) return;
    hm_cand_layer *c = l->cand;
    if (nwkeys > c->nwkeys) nwkeys = c->nwkeys;
    c->nwkeys = nwkeys;
    c->keys_bad = keys_bad;
    if (prefix_len > c->prefix_len) prefix_len = c->prefix_len;
    c->prefix_len = prefix_len;
    if (c->prefix) c->prefix[prefix_len] = 0;
    c->prefix_valid = prefix_valid;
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
    if (!l) return false;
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
    int ok = pair_ready(l, d, NULL, NULL, NULL) ? 1 : 0;
    if (ok) mixed_view_prewarm(l);
    return ok;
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

#define HUNMIN_CANDIDATE_STATUS_JSON_CAP (1024 * 1024)

static int probe_candidate_core(const hunmin_ctx *ctx, int *out_core) {
    const char *const *dirs = NULL;
    int nd = hm_data_dirs(ctx, &dirs);
    char cdir[1400];
    bool found = false;
    for (int i = 0; i < nd; i++) {
        snprintf(cdir, sizeof cdir, "%s/candidate", dirs[i]);
        char probe[1600];
        snprintf(probe, sizeof probe, "%s/meta.json", cdir);
        FILE *f = fopen(probe, "rb");
        if (!f) {
            snprintf(probe, sizeof probe, "%s/lexicon.bin", cdir);
            f = fopen(probe, "rb");
            if (!f) continue;
        }
        fclose(f);
        found = true;
        break;
    }
    if (!found) { *out_core = HUNMIN_CANDIDATE_DATA_CORE_MISSING; return 1; }
    bool missing = false, broken = false;
    char path[1600];
    snprintf(path, sizeof path, "%s/meta.json", cdir);
    size_t msz = 0;
    int over_cap = 0;
    unsigned char *mb = read_file_capped(path, HUNMIN_CANDIDATE_STATUS_JSON_CAP,
                                         &msz, &over_cap);
    if (!mb) {
        if (over_cap) broken = true;
        else missing = true;
    } else {
        cJSON *meta = cJSON_ParseWithLength((const char *)mb, msz);
        free(mb);
        int ok = 0;
        if (meta) {
            const char *mv = json_str(meta, "model_version");
            ok = mv && *mv;
            cJSON_Delete(meta);
        }
        if (!ok) broken = true;
    }
    if (missing) {
        /* A missing meta.json is still distinguishable from no candidate dir. */
        *out_core = HUNMIN_CANDIDATE_DATA_CORE_MISSING;
        return 1;
    }
    snprintf(path, sizeof path, "%s/lexicon.bin", cdir);
    int pr = probe_magic_header(path, "HMLEX001", 1, 0);
    if (pr == -1) missing = true;
    else if (pr == 0) broken = true;
    snprintf(path, sizeof path, "%s/ranking.json", cdir);
    msz = 0;
    over_cap = 0;
    mb = read_file_capped(path, HUNMIN_CANDIDATE_STATUS_JSON_CAP, &msz, &over_cap);
    if (!mb) {
        if (over_cap) broken = true;
        else missing = true;
    } else {
        cJSON *rk = cJSON_ParseWithLength((const char *)mb, msz);
        free(mb);
        int ok = 0;
        if (rk) {
            const char *schema = json_str(rk, "schema");
            const cJSON *profiles = cJSON_GetObjectItemCaseSensitive(rk, "profiles");
            ok = schema && !strcmp(schema, "hunmin.candidate-ranking/2") &&
                 cJSON_IsArray(profiles);
            cJSON_Delete(rk);
        }
        if (!ok) broken = true;
    }
    *out_core = missing ? HUNMIN_CANDIDATE_DATA_CORE_MISSING
               : broken ? HUNMIN_CANDIDATE_DATA_CORE_BROKEN
                        : HUNMIN_CANDIDATE_DATA_READY;
    return 1;
}

/* Pair ranking profiles: prepare/load_ranking requires both completion and
 * correction for the queried Hangul surface/layout, so status must too. */
static int probe_candidate_ranking_pair(const char *cdir, const char *surface,
                                         const char *layout) {
    char path[1600];
    snprintf(path, sizeof path, "%s/ranking.json", cdir);
    size_t sz = 0;
    int over_cap = 0;
    unsigned char *mb = read_file_capped(path, HUNMIN_CANDIDATE_STATUS_JSON_CAP,
                                        &sz, &over_cap);
    if (!mb) return over_cap ? HUNMIN_CANDIDATE_DATA_PAIR_BROKEN
                             : HUNMIN_CANDIDATE_DATA_PAIR_MISSING;
    cJSON *rk = cJSON_ParseWithLength((const char *)mb, sz);
    free(mb);
    if (!rk) return HUNMIN_CANDIDATE_DATA_PAIR_BROKEN;
    const cJSON *profiles = cJSON_GetObjectItemCaseSensitive(rk, "profiles");
    int result = HUNMIN_CANDIDATE_DATA_PAIR_MISSING;
    if (!cJSON_IsArray(profiles)) {
        result = HUNMIN_CANDIDATE_DATA_PAIR_BROKEN;
        goto done;
    }
    bool saw_pair = false, has_completion = false, has_correction = false;
    bool bad = false;
    const cJSON *pj = NULL;
    cJSON_ArrayForEach(pj, profiles) {
        if (!cJSON_IsObject(pj)) { bad = true; continue; }
        const char *surf = json_str(pj, "surface");
        const char *kind = json_str(pj, "kind");
        if (!surf || (strcmp(surf, "physical") && strcmp(surf, "onscreen")) ||
            !kind) {
            bad = true;
            continue;
        }
        if (strcmp(surf, surface) != 0) continue;
        const char *script = json_str(pj, "script");
        if (script && strcmp(script, "hangul") != 0) continue; /* latin profile */
        const char *lay = json_str(pj, "layout");
        if (!lay) { bad = true; continue; }
        if (strcmp(lay, layout) != 0) continue;
        saw_pair = true;
        if (!strcmp(kind, "completion")) has_completion = true;
        else if (!strcmp(kind, "correction")) has_correction = true;
        else bad = true;
    }
    if (!saw_pair) result = HUNMIN_CANDIDATE_DATA_PAIR_MISSING;
    else if (bad || !has_completion || !has_correction)
        result = HUNMIN_CANDIDATE_DATA_PAIR_BROKEN;
    else result = HUNMIN_CANDIDATE_DATA_READY;
done:
    cJSON_Delete(rk);
    return result;
}

static int probe_candidate_pair(const hunmin_ctx *ctx, const char *surface,
                                 const char *layout) {
    const char *const *dirs = NULL;
    int nd = hm_data_dirs(ctx, &dirs);
    char cdir[1400];
    bool found = false;
    for (int i = 0; i < nd; i++) {
        snprintf(cdir, sizeof cdir, "%s/candidate", dirs[i]);
        char probe[1600];
        snprintf(probe, sizeof probe, "%s/keys-%s.bin", cdir, layout);
        FILE *f = fopen(probe, "rb");
        if (!f) {
            snprintf(probe, sizeof probe, "%s/error-%s-%s.json", cdir, surface, layout);
            f = fopen(probe, "rb");
            if (!f) continue;
        }
        fclose(f);
        found = true;
        break;
    }
    if (!found) return HUNMIN_CANDIDATE_DATA_PAIR_MISSING;
    char path[1600];
    bool missing = false, broken = false;
    int rank_status = probe_candidate_ranking_pair(cdir, surface, layout);
    if (rank_status == HUNMIN_CANDIDATE_DATA_PAIR_MISSING) missing = true;
    else if (rank_status != HUNMIN_CANDIDATE_DATA_READY) broken = true;
    snprintf(path, sizeof path, "%s/keys-%s.bin", cdir, layout);
    FILE *f = fopen(path, "rb");
    if (!f) {
        missing = true;
    } else {
        unsigned char hdr[16];
        size_t got = fread(hdr, 1, sizeof hdr, f);
        fclose(f);
        if (got < 12) broken = true;
        else {
            bool v2 = !memcmp(hdr, "HMKEY002", 8);
            bool v1 = !memcmp(hdr, "HMKEY001", 8);
            uint32_t ver = le32(hdr + 8);
            if (!((v2 && ver == 2) || (v1 && ver == 1))) broken = true;
        }
    }
    snprintf(path, sizeof path, "%s/error-%s-%s.json", cdir, surface, layout);
    size_t esz = 0;
    int over_cap = 0;
    unsigned char *eb = read_file_capped(path, HUNMIN_CANDIDATE_STATUS_JSON_CAP,
                                         &esz, &over_cap);
    if (!eb) {
        if (over_cap) broken = true;
        else missing = true;
    } else {
        cJSON *root = cJSON_ParseWithLength((const char *)eb, esz);
        free(eb);
        int ok = 0;
        if (root) {
            const char *schema = json_str(root, "schema");
            const cJSON *ident = cJSON_GetObjectItemCaseSensitive(root, "identity");
            if (schema && !strcmp(schema, "hunmin.candidate-error/1") &&
                cJSON_IsObject(ident)) {
                const char *s_surf = json_str(ident, "surface");
                const char *s_lay = json_str(ident, "layout");
                const char *ver = json_str(ident, "model_version");
                ok = s_surf && !strcmp(s_surf, surface) &&
                     s_lay && !strcmp(s_lay, layout) && ver && *ver;
            }
            cJSON_Delete(root);
        }
        if (!ok) broken = true;
    }
    return missing ? HUNMIN_CANDIDATE_DATA_PAIR_MISSING
           : broken ? HUNMIN_CANDIDATE_DATA_PAIR_BROKEN
                    : HUNMIN_CANDIDATE_DATA_READY;
}

int hunmin_ctx_candidate_data_status(const hunmin_ctx *ctx, const char *surface,
                                     const char *layout) {
    if (!ctx || !surface || !layout || !*surface || !*layout)
        return HUNMIN_CANDIDATE_DATA_ERROR;
    if (strcmp(surface, "physical") != 0 && strcmp(surface, "onscreen") != 0)
        return HUNMIN_CANDIDATE_DATA_ERROR;
    if (strlen(layout) >= 64) return HUNMIN_CANDIDATE_DATA_ERROR;
    const hm_layout *L = find_layout(ctx, layout);
    if (!L || !L->composes_hangul) return HUNMIN_CANDIDATE_DATA_ERROR;
    hunmin_ctx *mctx = (hunmin_ctx *)ctx;
    if (!mctx->candidate_core_status_set) {
        int core = HUNMIN_CANDIDATE_DATA_CORE_MISSING;
        probe_candidate_core(ctx, &core);
        mctx->candidate_core_status = core;
        mctx->candidate_core_status_set = 1;
    }
    if (mctx->candidate_core_status != HUNMIN_CANDIDATE_DATA_READY)
        return mctx->candidate_core_status;
    for (int i = 0; i < mctx->candidate_pair_cache_n; i++) {
        if (!strcmp(mctx->candidate_pair_cache[i].surface, surface) &&
            !strcmp(mctx->candidate_pair_cache[i].layout, layout))
            return mctx->candidate_pair_cache[i].status;
    }
    int status = probe_candidate_pair(ctx, surface, layout);
    if (mctx->candidate_pair_cache_n <
        (int)(sizeof mctx->candidate_pair_cache /
              sizeof mctx->candidate_pair_cache[0])) {
        int i = mctx->candidate_pair_cache_n++;
        snprintf(mctx->candidate_pair_cache[i].surface,
                 sizeof mctx->candidate_pair_cache[i].surface, "%s", surface);
        snprintf(mctx->candidate_pair_cache[i].layout,
                 sizeof mctx->candidate_pair_cache[i].layout, "%s", layout);
        mctx->candidate_pair_cache[i].status = status;
    }
    return status;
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

/* ------------------------------------------- cross-script candidate pools */
static const char *source_kind_name(int s) {
    switch (s) {
    case SRCK_LEXICON: return "lexicon";
    case SRCK_DICTIONARY: return "dictionary";
    case SRCK_COMMAND: return "command";
    case SRCK_COMPOUND: return "compound";
    case SRCK_ENDING: return "ending";
    case SRCK_USER: return "user";
    case SRCK_MIXED: return "mixed";
    default: return "other";
    }
}

static int source_kind_from_label(const char *s) {
    if (!s) return SRCK_OTHER;
    if (!strcmp(s, "lexicon")) return SRCK_LEXICON;
    if (!strcmp(s, "dictionary")) return SRCK_DICTIONARY;
    if (!strcmp(s, "command")) return SRCK_COMMAND;
    if (!strcmp(s, "compound")) return SRCK_COMPOUND;
    if (!strcmp(s, "ending")) return SRCK_ENDING;
    if (!strcmp(s, "user")) return SRCK_USER;
    if (!strcmp(s, "mixed")) return SRCK_MIXED;
    return SRCK_OTHER;
}

/* Design §4.1 precedence when several sources yield the same form:
 * user > command > ending > compound > dictionary/lexicon > mixed > other. */
static int source_precedence(int s) {
    switch (s) {
    case SRCK_USER: return 6;
    case SRCK_COMMAND: return 5;
    case SRCK_ENDING: return 4;
    case SRCK_COMPOUND: return 3;
    case SRCK_DICTIONARY: return 2;
    case SRCK_LEXICON: return 2;
    case SRCK_MIXED: return 1;
    default: return 0;
    }
}

typedef struct cand_item {
    char *text;
    uint32_t word_id;
    int language, source_kind, kind, cause, first_error;
    int stem_source; /* internal: mixed stem source for same-text dedupe */
    uint8_t mixed_allow, mixed_cond; /* selected particle-row diagnostics */
    unsigned guard;
    double edit_cost, frequency, recent, context, distance0, score, sort_freq;
} cand_item;

typedef struct cand_vec {
    cand_item *items;
    int n, cap;
} cand_vec;

static void cand_vec_free(cand_vec *v) {
    if (!v) return;
    for (int i = 0; i < v->n; i++) free(v->items[i].text);
    free(v->items);
    v->items = NULL;
    v->n = v->cap = 0;
}

static cand_item *cand_vec_find(cand_vec *v, const char *text, int language) {
    for (int i = 0; i < v->n; i++)
        if (v->items[i].language == language && v->items[i].text &&
            !strcmp(v->items[i].text, text)) return &v->items[i];
    return NULL;
}

static cand_item *cand_vec_add(cand_vec *v, const char *text, int language) {
    if (!v || !text || !*text) return NULL;
    cand_item *old = cand_vec_find(v, text, language);
    if (old) return old;
    if (v->n == v->cap) {
        int nc = v->cap ? v->cap * 2 : 16;
        cand_item *ni = realloc(v->items, (size_t)nc * sizeof *ni);
        if (!ni) return NULL;
        v->items = ni;
        v->cap = nc;
    }
    cand_item *it = &v->items[v->n++];
    memset(it, 0, sizeof *it);
    size_t len = strlen(text);
    it->text = malloc(len + 1);
    if (!it->text) { v->n--; return NULL; }
    memcpy(it->text, text, len + 1);
    it->word_id = UINT32_MAX;
    it->language = language;
    it->source_kind = SRCK_OTHER;
    it->kind = KIND_COMPLETION;
    it->cause = CAUSE_NONE;
    it->first_error = -1;
    return it;
}

static char *replay_keys_alloc(const hunmin_buffered_preedit *l, const char *layout_id) {
    if (!l || !layout_id || !l->ctx) return strdup0("");
    hunmin_ic *shadow = hunmin_ic_new(l->ctx, layout_id);
    if (!shadow) return NULL;
    sbuf out = {0};
    sbuf_append(&out, "");
    for (size_t i = 0; i + 1 < l->keylen; i += 2) {
        hunmin_ic_process_key(shadow, l->keys[i], l->keys[i + 1]);
        const char *c = hunmin_ic_commit(shadow);
        if (c && *c) sbuf_append(&out, c);
    }
    const char *pre = hunmin_ic_preedit(shadow);
    if (pre && *pre) sbuf_append(&out, pre);
    hunmin_ic_free(shadow);
    return out.p ? out.p : strdup0("");
}

/* Replay a slice of the raw key log ([start_pair, start_pair+count_pairs)) on
 * one layout through a fresh shadow ic. Used by the mixed split pass: prefix
 * keys through the active Latin layout and suffix keys through the active
 * Hangul layout, with no composition state carried across the split. */
static char *replay_key_slice_alloc(const hunmin_buffered_preedit *l,
                                    const char *layout_id,
                                    size_t start_pair, size_t count_pairs) {
    if (!l || !layout_id || !l->ctx) return NULL;
    if ((start_pair + count_pairs) * 2 > l->keylen) return NULL;
    hunmin_ic *shadow = hunmin_ic_new(l->ctx, layout_id);
    if (!shadow) return NULL;
    sbuf out = {0};
    sbuf_append(&out, "");
    for (size_t i = 0; i < count_pairs; i++) {
        size_t p = (start_pair + i) * 2;
        hunmin_ic_process_key(shadow, l->keys[p], l->keys[p + 1]);
        const char *c = hunmin_ic_commit(shadow);
        if (c && *c) sbuf_append(&out, c);
    }
    const char *pre = hunmin_ic_preedit(shadow);
    if (pre && *pre) sbuf_append(&out, pre);
    hunmin_ic_free(shadow);
    return out.p ? out.p : strdup0("");
}

static int utf8_char_count(const char *s) {
    if (!s) return 0;
    size_t len = strlen(s), i = 0;
    int n = 0;
    while (i < len) {
        uint32_t cp;
        size_t cl = utf8_decode(s, len, i, &cp);
        if (!cl) return -1;
        i += cl;
        n++;
    }
    return n;
}

/* Match an NFD/NFC particle form against the sorted ko_end (ending/particle)
 * table of recognize-ko.bin only. The row's allow bits must be a non-zero
 * subset of the declared attachment-class mask: row.allow != 0 &&
 * (row.allow & ~M) == 0. Tie-break: highest count, then lowest condition id,
 * then lowest allow mask. The condition id is not evaluated on a Latin stem. */
static const ko_end *particle_row_find(const hm_cand_data *d, const char *nfc,
                                       unsigned class_mask,
                                       uint32_t *count_out) {
    if (!d || !nfc || !*nfc || !class_mask) return NULL;
    uint32_t lo = 0, hi = d->nko_ends;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = strcmp(d->ko_ends[mid].text, nfc);
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    const ko_end *best = NULL;
    for (uint32_t i = lo; i < d->nko_ends && !strcmp(d->ko_ends[i].text, nfc); i++) {
        const ko_end *e = &d->ko_ends[i];
        if (e->allow == 0) continue;
        if ((e->allow & ~class_mask) != 0) continue;
        if (!best || e->count > best->count ||
            (e->count == best->count &&
             (e->cond < best->cond ||
              (e->cond == best->cond && e->allow < best->allow))))
            best = e;
    }
    if (best && count_out) *count_out = best->count;
    return best;
}

static double latin_item_score(const hm_cand_data *d, int surface, cand_item *it) {
    const rank_profile *pf = &d->latin_prof[surface][it->kind];
    double b = (pf && d->latin_has[surface][it->kind]) ? pf->b : 1.0;
    double g = (pf && d->latin_has[surface][it->kind]) ? pf->g : 0.0;
    if (it->source_kind == SRCK_MIXED) {
        double mw = (pf && d->latin_has[surface][it->kind]) ? pf->mixed_weight : 0.0;
        double mb = (pf && d->latin_has[surface][it->kind]) ? pf->mixed_bias : 0.0;
        return b * it->frequency - g * it->edit_cost + mw + mb;
    }
    double sw = (pf && d->latin_has[surface][it->kind]) ? pf->source_weight[it->source_kind] : 0.0;
    double sb = (pf && d->latin_has[surface][it->kind]) ? pf->source_bias[it->source_kind] : 0.0;
    return b * it->frequency - g * it->edit_cost + sw + sb;
}

static double hangul_item_score(const hm_cand_data *d, const hunmin_buffered_preedit *l,
                                cand_item *it) {
    const rank_entry *re = find_rank((hm_cand_data *)d, l->cand->surface, l->hangul_id);
    const rank_profile *pf = re ? &re->prof[it->kind] : NULL;
    double b = pf ? pf->b : 1.0;
    double g = pf ? pf->g : 1.0;
    double sw = pf ? pf->source_weight[it->source_kind] : 0.0;
    double sb = pf ? pf->source_bias[it->source_kind] : 0.0;
    return b * it->frequency - g * it->edit_cost + sw + sb;
}

static void latin_add_exact(cand_vec *v, const hm_cand_data *d, const hunmin_buffered_preedit *l,
                            const char *reading, const char *kind, int source, double edit_cost,
                            int first_error, int guard) {
    (void)d; (void)l;
    cand_item *it = cand_vec_add(v, reading, LANG_LATIN);
    if (!it) return;
    int newkind = !strcmp(kind, "correction") ? KIND_CORRECTION : KIND_COMPLETION;
    if (it->text && it->frequency == 0.0 && it->source_kind == SRCK_OTHER) {
        it->kind = newkind;
        it->source_kind = source;
        it->edit_cost = edit_cost;
        it->frequency = 0.0;
        it->first_error = first_error;
        if (newkind == KIND_COMPLETION) it->cause = CAUSE_NONE;
        if (guard) {
            it->guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
            it->distance0 = 1.0;
        }
    } else if (newkind == KIND_COMPLETION && it->kind == KIND_CORRECTION) {
        it->kind = KIND_COMPLETION;
        it->source_kind = source;
        it->cause = CAUSE_NONE;
        it->first_error = -1;
        it->edit_cost = 0.0;
    } else if (source == SRCK_USER && it->source_kind != SRCK_USER) {
        it->source_kind = source;
    }
}

static int ascii_lower_cp(const char *s, int i) {
    unsigned char c = (unsigned char)s[i];
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static bool latin_is_adj(const recog_rules *ru, char a, char b) {
    if (a < 'a' || a > 'z' || b < 'a' || b > 'z') return false;
    int ai = a - 'a';
    for (int i = 0; i < ru->n_latin_adj[ai]; i++)
        if (ru->latin_adj[ai][i] == b) return true;
    return false;
}

static int latin_token_count_env(const hm_recog_env *ev, const char *tok,
                                 int *source_out) {
    const hm_cand_data *d = ev->d;
    if (ev->english && hm_wordset_is_user_overlay(ev->english) &&
        hm_wordset_has_local(ev->english, tok)) {
        if (source_out) *source_out = SRCK_USER;
        return 1;
    }
    int ei = lat_exact(d, tok);
    /* §4.1 precedence: command before dictionary when both match. */
    if (ei >= 0 && (d->latin[ei].classes & 2)) {
        if (source_out) *source_out = SRCK_COMMAND;
        return (int)d->latin[ei].count;
    }
    if (ev->shared && hm_wordset_has(ev->shared, tok)) {
        if (source_out) *source_out = SRCK_DICTIONARY;
        return ei >= 0 ? (int)d->latin[ei].count : 1;
    }
    if (ev->english && !hm_wordset_is_user_overlay(ev->english) &&
        hm_wordset_has_local(ev->english, tok)) {
        if (source_out) *source_out = SRCK_DICTIONARY;
        return ei >= 0 ? (int)d->latin[ei].count : 1;
    }
    if (ei >= 0) {
        if (source_out) *source_out = SRCK_DICTIONARY;
        return (int)d->latin[ei].count;
    }
    return 0;
}

static int latin_token_count(const hm_cand_data *d, const hunmin_buffered_preedit *l,
                             const char *tok, int *source_out) {
    hm_recog_env ev;
    memset(&ev, 0, sizeof ev);
    ev.d = d;
    ev.shared = l && l->ctx ? hm_wordset_shared((hunmin_ctx *)l->ctx) : NULL;
    ev.english = l ? l->english : NULL;
    return latin_token_count_env(&ev, tok, source_out);
}

static void latin_prefix_add_token(cand_vec *v, const hunmin_buffered_preedit *l,
                                   int surface, const hm_cand_data *d, const char *full,
                                   int source, int guard) {
    cand_item *it = cand_vec_add(v, full, LANG_LATIN);
    if (!it) return;
    if (it->kind == KIND_CORRECTION) return; /* completion wins over correction */
    if (it->source_kind == SRCK_OTHER) {
        it->source_kind = source;
        it->kind = KIND_COMPLETION;
        it->cause = CAUSE_NONE;
        it->edit_cost = 0.0;
        it->first_error = -1;
        (void)surface; (void)d; (void)l;
        if (guard) {
            it->guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
            it->distance0 = 1.0;
        }
    } else if (source == SRCK_USER && it->source_kind != SRCK_USER) {
        it->source_kind = source;
    }
}

typedef struct {
    char full[160];
    int source;
    uint32_t count;
} prefix_pick;

static int prefix_pick_cmp(const void *A, const void *B) {
    const prefix_pick *a = A, *b = B;
    if (a->count != b->count) return a->count > b->count ? -1 : 1;
    size_t la = strlen(a->full), lb = strlen(b->full);
    if (la != lb) return la < lb ? -1 : 1;
    return strcmp(a->full, b->full);
}

static void prefix_pick_add(prefix_pick *picks, size_t *np, size_t cap,
                            const char *full, int src, uint32_t cnt) {
    if (!full || !*full || cap == 0) return;
    for (size_t i = 0; i < *np; i++) {
        if (!strcmp(picks[i].full, full)) {
            if (source_precedence(src) > source_precedence(picks[i].source))
                picks[i].source = src;
            if (cnt > picks[i].count) picks[i].count = cnt;
            if (*np > 1) qsort(picks, *np, sizeof *picks, prefix_pick_cmp);
            return;
        }
    }
    if (*np < cap) {
        strncpy(picks[*np].full, full, sizeof picks[*np].full - 1);
        picks[*np].full[sizeof picks[*np].full - 1] = 0;
        picks[*np].source = src;
        picks[*np].count = cnt;
        (*np)++;
    } else {
        if (*np > 1) qsort(picks, *np, sizeof *picks, prefix_pick_cmp);
        if (cnt <= picks[cap - 1].count) return;
        strncpy(picks[cap - 1].full, full, sizeof picks[cap - 1].full - 1);
        picks[cap - 1].full[sizeof picks[cap - 1].full - 1] = 0;
        picks[cap - 1].source = src;
        picks[cap - 1].count = cnt;
    }
    if (*np > 1) qsort(picks, *np, sizeof *picks, prefix_pick_cmp);
}

static size_t latin_prefix_scan_cap(const hm_cand_data *d, const rank_profile *pf) {
    size_t cap = d->rules.prefix_scan_cap > 0 ? (size_t)d->rules.prefix_scan_cap : 4096;
    if (pf && pf->prefix_scan_cap > 0) {
        size_t p = (size_t)pf->prefix_scan_cap;
        if (p < cap) cap = p;
    }
    if (cap < 1) cap = 1;
    if (cap > 4096) cap = 4096;
    return cap;
}

static void latin_prefix_complete(cand_vec *v, const hm_cand_data *d,
                                  const hunmin_buffered_preedit *l, const char *suffix,
                                  const char *prefix, int source_override, int limit) {
    if (!v || !d || !l || !suffix || !*suffix) return;
    size_t usuf = strlen(suffix);
    size_t cap_picks = (size_t)limit;
    if (cap_picks < 1) cap_picks = 1;
    if (cap_picks > 128) cap_picks = 128;
    prefix_pick *picks = calloc(cap_picks, sizeof *picks);
    if (!picks) return;
    size_t np = 0;
    const rank_profile *pf = d->latin_has[l->cand->surface][KIND_COMPLETION] ?
                             &d->latin_prof[l->cand->surface][KIND_COMPLETION] : NULL;
    size_t scan_cap = latin_prefix_scan_cap(d, pf);
    size_t user_cap = d->rules.user_prefix_cap > 0 ? (size_t)d->rules.user_prefix_cap : 64;
    if (user_cap > 20000) user_cap = 20000;

    /* user local list: sorted, bounded by the declared user prefix scan cap */
    size_t un = 0;
    const char *const *ul = l->english ? hm_wordset_sorted(l->english, &un) : NULL;
    size_t uscanned = 0;
    for (size_t i = 0; i < un; i++) {
        if (!ul[i]) continue;
        int cmp = strncmp(ul[i], suffix, usuf);
        if (cmp > 0) break;
        if (cmp != 0) continue;
        if (++uscanned > user_cap) break;
        char full[160];
        snprintf(full, sizeof full, "%s%s", prefix ? prefix : "", ul[i]);
        int src = source_override >= 0 ? source_override : SRCK_USER;
        prefix_pick_add(picks, &np, cap_picks, full, src, 1000000);
    }
    /* dictionary sorted array */
    hm_wordset *shared = hm_wordset_shared((hunmin_ctx *)l->ctx);
    if (shared) {
        size_t wn = 0;
        const char *const *ws = hm_wordset_sorted(shared, &wn);
        size_t lo = 0, hi = wn;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (strcmp(ws[mid], suffix) < 0) lo = mid + 1; else hi = mid;
        }
        size_t scanned = 0;
        for (size_t i = lo; i < wn; i++) {
            if (strncmp(ws[i], suffix, usuf) != 0) break;
            if (++scanned > scan_cap) break;
            int ei = lat_exact(d, ws[i]);
            uint32_t cnt = ei >= 0 ? (uint32_t)d->latin[ei].count : 1u;
            char full[160];
            snprintf(full, sizeof full, "%s%s", prefix ? prefix : "", ws[i]);
            int src = source_override >= 0 ? source_override : SRCK_DICTIONARY;
            prefix_pick_add(picks, &np, cap_picks, full, src, cnt);
        }
    }
    /* recognize-latin table */
    uint32_t lo = 0, hi = d->nlatin;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (strcmp(d->latin[mid].text, suffix) < 0) lo = mid + 1; else hi = mid;
    }
    size_t scanned = 0;
    for (uint32_t i = lo; i < d->nlatin; i++) {
        if (strncmp(d->latin[i].text, suffix, usuf) != 0) break;
        if (++scanned > scan_cap) break;
        char full[160];
        snprintf(full, sizeof full, "%s%s", prefix ? prefix : "", d->latin[i].text);
        int src = source_override >= 0 ? source_override :
                  ((d->latin[i].classes & 2) ? SRCK_COMMAND : SRCK_DICTIONARY);
        prefix_pick_add(picks, &np, cap_picks, full, src, d->latin[i].count);
    }
    if (np > 1) qsort(picks, np, sizeof *picks, prefix_pick_cmp);
    size_t outn = np < (size_t)limit ? np : (size_t)limit;
    for (size_t i = 0; i < outn; i++) {
        cand_item *it = cand_vec_find(v, picks[i].full, LANG_LATIN);
        if (!it) it = cand_vec_add(v, picks[i].full, LANG_LATIN);
        if (!it) continue;
        if (it->distance0 > 0.0 && it->source_kind != SRCK_OTHER) continue;
        if (it->kind == KIND_CORRECTION && it->source_kind != SRCK_OTHER) continue;
        int src = picks[i].source;
        if (it->source_kind != SRCK_OTHER &&
            source_precedence(it->source_kind) > source_precedence(src))
            src = it->source_kind;
        it->kind = KIND_COMPLETION;
        it->source_kind = src;
        it->cause = CAUSE_NONE;
        it->first_error = -1;
        it->edit_cost = 0.0;
        double f = log(1.0 + (double)picks[i].count);
        if (it->frequency <= 0.0 || f > it->frequency) it->frequency = f;
    }
    free(picks);
}

static void latin_add_correction(cand_vec *v, const hm_cand_data *d,
                                 const hunmin_buffered_preedit *l, const char *typed,
                                 const char *cand_full, int cause, int first_error,
                                 double edit_cost, int source) {
    cand_item *it = cand_vec_add(v, cand_full, LANG_LATIN);
    if (!it) return;
    if (it->kind == KIND_COMPLETION && it->source_kind != SRCK_OTHER) return;
    if (it->source_kind == SRCK_OTHER || it->kind != KIND_CORRECTION ||
        edit_cost < it->edit_cost) {
        it->kind = KIND_CORRECTION;
        it->source_kind = source;
        it->cause = cause;
        it->first_error = first_error;
        it->edit_cost = edit_cost;
        it->frequency = 0.0;
        (void)typed;
    }
}

static int latin_variant_lookup(cand_vec *v, const hm_cand_data *d,
                                const hunmin_buffered_preedit *l,
                                const char *pref, const char *variant, int cause,
                                int first_error, double edit_cost, int sym_cmd) {
    if (!variant || !*variant) return 0;
    char full[260];
    if (pref && *pref) snprintf(full, sizeof full, "%s%s", pref, variant);
    else snprintf(full, sizeof full, "%s", variant);
    if (!strcmp(full, pref && *pref ? pref : "")) return 0;
    int src = SRCK_OTHER;
    int count = latin_token_count(d, l, variant, &src);
    if (!count) return 0;
    if (sym_cmd && src != SRCK_USER) src = SRCK_COMMAND;
    if (pref && *pref && src != SRCK_USER) src = SRCK_COMMAND;
    int is_new = cand_vec_find(v, full, LANG_LATIN) == NULL;
    cand_item *it = cand_vec_add(v, full, LANG_LATIN);
    if (!it) return 0;
    if (it->kind == KIND_COMPLETION && it->source_kind != SRCK_OTHER) return 0;
    it->kind = KIND_CORRECTION;
    it->source_kind = src;
    it->cause = cause;
    it->first_error = first_error;
    it->edit_cost = edit_cost;
    it->frequency = log(1.0 + (double)count);
    return is_new;
}

static void latin_generate_corrections(cand_vec *v, const hm_cand_data *d,
                                       const hunmin_buffered_preedit *l,
                                       const char *reading) {
    const recog_rules *ru = &d->rules;
    const char *pref = "";
    char pref_buf[8];
    const char *suf = reading;
    int sym_cmd = 0;
    if (ru->nsymbol_prefixes && reading[0]) {
        for (int i = 0; i < ru->nsymbol_prefixes; i++) {
            if (reading[0] == ru->symbol_prefixes[i][0]) {
                pref_buf[0] = reading[0];
                pref_buf[1] = 0;
                pref = pref_buf;
                suf = reading + 1;
                sym_cmd = 1;
                break;
            }
        }
    }
    size_t n = strlen(suf);
    if (n == 0 || n > 48) return;
    int max_edits = ru->edit_max_edits;
    if (l->cand->edit_radius < max_edits) max_edits = l->cand->edit_radius;
    if (max_edits <= 0) return;
    int pref_len = (int)strlen(pref);
    int attempts = 0;
    int max_attempts = 4096;
    int matches = 0;
    int max_matches = ru->correction_pool_cap > 0 ? ru->correction_pool_cap : 128;
    if (max_matches > 4096) max_matches = 4096;
    char var[80];
#define LAT_TRY(vp, cause, fe, cost) do { \
        if (++attempts > max_attempts || matches >= max_matches) break; \
        matches += latin_variant_lookup(v, d, l, pref, vp, cause, pref_len + (fe), (cost), sym_cmd); \
    } while (0)
    /* deletion (typed extra key) */
    for (size_t pos = 0; pos < n; pos++) {
        size_t o = 0;
        for (size_t i = 0; i < n; i++) if (i != pos) var[o++] = suf[i];
        var[o] = 0;
        bool dbl = (pos > 0 && suf[pos - 1] == suf[pos]) ||
                   (pos + 1 < n && suf[pos + 1] == suf[pos]);
        LAT_TRY(var, dbl ? CAUSE_DOUBLING : CAUSE_INSERTION, (int)pos, 1.0);
    }
    /* insertion (omitted intended key) */
    for (size_t pos = 0; pos <= n; pos++) {
        for (int ai = 0; ai < ru->neditalphabet; ai++) {
            char ch = ru->edit_alphabet[ai];
            size_t o = 0;
            for (size_t i = 0; i < pos; i++) var[o++] = suf[i];
            var[o++] = ch;
            for (size_t i = pos; i < n; i++) var[o++] = suf[i];
            var[o] = 0;
            LAT_TRY(var, CAUSE_OMISSION, (int)pos, 1.0);
        }
    }
    /* adjacent transposition */
    if (n >= 2) {
        for (size_t pos = 0; pos + 1 < n; pos++) {
            if (suf[pos] == suf[pos + 1]) continue;
            memcpy(var, suf, n + 1);
            var[pos] = suf[pos + 1];
            var[pos + 1] = suf[pos];
            LAT_TRY(var, CAUSE_TRANSPOSITION, (int)pos, 1.0);
        }
    }
    /* one-key substitution (adjacent physical neighbours from data) */
    for (size_t pos = 0; pos < n; pos++) {
        char orig = suf[pos];
        if (orig < 'a' || orig > 'z') continue;
        int bi = orig - 'a';
        for (int ai = 0; ai < ru->n_latin_adj[bi]; ai++) {
            memcpy(var, suf, n + 1);
            var[pos] = ru->latin_adj[bi][ai];
            LAT_TRY(var, CAUSE_SUBSTITUTION, (int)pos, 1.0);
        }
    }
    /* rollover: two adjacent keys each substituted to a physical neighbour
       (the intended sequence was one key left/right of the typed one) */
    if (n >= 2) {
        for (size_t pos = 0; pos + 1 < n; pos++) {
            char a = suf[pos], b = suf[pos + 1];
            if (a < 'a' || a > 'z' || b < 'a' || b > 'z') continue;
            int ai_idx = a - 'a', bi_idx = b - 'a';
            for (int x = 0; x < ru->n_latin_adj[ai_idx]; x++) {
                for (int y = 0; y < ru->n_latin_adj[bi_idx]; y++) {
                    char c1 = ru->latin_adj[ai_idx][x];
                    char c2 = ru->latin_adj[bi_idx][y];
                    if (c1 == a || c2 == b) continue;
                    memcpy(var, suf, n + 1);
                    var[pos] = c1;
                    var[pos + 1] = c2;
                    LAT_TRY(var, CAUSE_TRANSPOSITION, (int)pos, 1.0);
                }
            }
        }
    }
    /* full-alphabet substitutions (data alphabet) as a final correction class */
    for (size_t pos = 0; pos < n; pos++) {
        for (int ai = 0; ai < ru->neditalphabet; ai++) {
            char ch = ru->edit_alphabet[ai];
            if (ch == suf[pos]) continue;
            memcpy(var, suf, n + 1);
            var[pos] = ch;
            LAT_TRY(var, CAUSE_SUBSTITUTION, (int)pos, 1.0);
        }
    }
#undef LAT_TRY
}

static void latin_pool_build(cand_vec *v, const hm_cand_data *d,
                             const hunmin_buffered_preedit *l, const char *reading_lower,
                             int same_language) {
    if (!reading_lower || !*reading_lower) return;
    hm_recog_info info;
    if (hm_recog_latin(l, reading_lower, &info) && info.recognized) {
        cand_item *it = cand_vec_add(v, reading_lower, LANG_LATIN);
        if (it) {
            it->kind = KIND_COMPLETION;
            it->source_kind = source_kind_from_label(info.source_kind);
            it->cause = CAUSE_NONE;
            it->first_error = -1;
            it->edit_cost = 0.0;
            it->distance0 = 1.0;
            if (same_language) {
                it->guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
            }
            int src = SRCK_OTHER;
            int cnt = latin_token_count(d, l, reading_lower, &src);
            if (!cnt) cnt = 1;
            it->frequency = log(1.0 + (double)cnt);
        }
    }
    const recog_rules *ru = &d->rules;
    int limit = ru->prefix_top_m > 0 ? ru->prefix_top_m : 32;
    if (limit > 64) limit = 64;
    char pref_char = 0;
    if (ru->nsymbol_prefixes && reading_lower[0]) {
        for (int i = 0; i < ru->nsymbol_prefixes; i++)
            if (reading_lower[0] == ru->symbol_prefixes[i][0]) { pref_char = reading_lower[0]; break; }
    }
    if (pref_char) {
        char pref[2] = {pref_char, 0};
        const char *suf = reading_lower + 1;
        size_t slen = strlen(suf);
        if (slen >= (size_t)ru->symbol_min && slen <= (size_t)ru->symbol_max) {
            int sym_src = SRCK_COMMAND;
            latin_prefix_complete(v, d, l, suf, pref, sym_src, limit);
        }
    } else {
        latin_prefix_complete(v, d, l, reading_lower, "", -1, limit);
        /* compound prefix decomposition: recognized first part + prefix of a word */
        int n = (int)strlen(reading_lower);
        int splits = 0;
        for (int cut = ru->compound_min_part; cut < n && splits < ru->compound_prefix_splits; cut++) {
            char first[64];
            if (cut >= (int)sizeof first) break;
            memcpy(first, reading_lower, (size_t)cut);
            first[cut] = 0;
            const char *kind = NULL;
            if (!latin_compound_part(d, l, first, &kind)) continue;
            const char *rest = reading_lower + cut;
            int src = SRCK_OTHER;
            if (!latin_token_count(d, l, rest, &src) &&
                strlen(rest) < 1) continue;
            splits++;
            cand_vec tmp = {0};
            latin_prefix_complete(&tmp, d, l, rest, "", -1,
                                  ru->compound_prefix_candidates > 0 ? ru->compound_prefix_candidates : 8);
            for (int i = 0; i < tmp.n && i < ru->compound_prefix_candidates; i++) {
                if (tmp.items[i].source_kind == SRCK_USER) continue;
                char full[160];
                snprintf(full, sizeof full, "%s%s", first, tmp.items[i].text);
                if (!strcmp(full, reading_lower)) continue;
                cand_item *it = cand_vec_add(v, full, LANG_LATIN);
                if (!it) continue;
                if (it->source_kind != SRCK_OTHER &&
                    source_precedence(it->source_kind) > source_precedence(SRCK_COMPOUND))
                    continue; /* user/command/ending already owns this form */
                it->source_kind = SRCK_COMPOUND;
                it->kind = KIND_COMPLETION;
                it->cause = CAUSE_NONE;
                it->first_error = -1;
                it->edit_cost = 0.0;
                it->frequency = log(2.0);
                it->distance0 = 0.0;
                it->guard = 0;
            }
            cand_vec_free(&tmp);
        }
    }
    latin_generate_corrections(v, d, l, reading_lower);
}

/* Fill item frequency/edit costs for Latin items and compute scores. */
static void latin_finish_items(const hm_cand_data *d, const hunmin_buffered_preedit *l,
                               cand_vec *v) {
    for (int i = 0; i < v->n; i++) {
        cand_item *it = &v->items[i];
        if (it->source_kind == SRCK_OTHER) continue;
        if (it->source_kind == SRCK_MIXED) {
            /* Mixed candidates keep the data-derived stem/particle frequency and
             * carry no M1 context/recent evidence (DESIGN-MIXED-STEM-PARTICLE). */
            it->recent = 0.0;
            it->context = 0.0;
            it->score = latin_item_score(d, l->cand->surface, it);
            it->sort_freq = it->frequency;
            continue;
        }
        if (it->kind == KIND_CORRECTION && it->frequency > 0.0) {
            /* keep count-derived log frequency for correction lookups */
        } else if (it->kind == KIND_COMPLETION && !it->distance0) {
            /* prefix/completion count if available */
            int src = SRCK_OTHER;
            int cnt = latin_token_count(d, l, it->text, &src);
            if (cnt > 0) it->frequency = log(1.0 + (double)cnt);
            else if (it->frequency == 0.0) it->frequency = log(2.0);
        }
        if (it->kind == KIND_CORRECTION && it->frequency == 0.0)
            it->frequency = log(2.0);
        it->recent = 0.0;
        it->context = 0.0;
        it->score = latin_item_score(d, l->cand->surface, it);
        it->sort_freq = it->frequency;
    }
}

static bool raw_keys_in_layout(const hunmin_buffered_preedit *l, const hm_cand_data *d,
                               const hm_layout *L, const uint8_t *T, size_t Ln, bool latin_tokens) {
    (void)l; (void)d;
    if (!L) return false;
    for (size_t i = 0; i < Ln; i++) {
        char base = (char)(T[i] & 0x7f);
        if (latin_tokens) {
            if (!layout_has_key_id(L, base)) return false;
        } else {
            if (!layout_has_key_id(L, base)) return false;
        }
    }
    return true;
}

static void korean_opposite_pool(cand_vec *v, const hm_cand_data *d,
                                 const hunmin_buffered_preedit *l, const uint8_t *T, size_t Ln) {
    const hm_layout *HL = l->ctx ? find_layout(l->ctx, l->hangul_id) : NULL;
    if (!HL || !HL->composes_hangul) return;
    if (!raw_keys_in_layout(l, d, HL, T, Ln, false)) return;
    char *kr = replay_keys_alloc(l, l->hangul_id);
    if (!kr) return;
    if (!*kr) { free(kr); return; }
    char *nfc = normalize_nfc(kr);
    free(kr);
    if (!nfc) return;
    hm_recog_info info;
    if (hm_recog_korean(l, nfc, &info) && info.recognized) {
        char *nfd = word_to_nfd(nfc);
        if (nfd) {
            cand_item *it = cand_vec_add(v, nfd, LANG_HANGUL);
            if (it) {
                it->kind = KIND_COMPLETION;
                it->source_kind = source_kind_from_label(info.source_kind);
                it->cause = CAUSE_NONE;
                it->first_error = -1;
                it->edit_cost = 0.0;
                it->distance0 = 1.0;
                int wid = find_word_id(d, nfc);
                if (wid >= 0) {
                    it->word_id = (uint32_t)wid;
                    it->frequency = log(1.0 + (double)d->words[wid].freq);
                    if (wid >= (int)d->nbase && it->source_kind == SRCK_OTHER)
                        it->source_kind = SRCK_ENDING;
                } else {
                    it->frequency = log(2.0);
                }
            }
            free(nfd);
        }
    }
    /* key-index completion / correction on the Hangul layout */
    key_index *hki = load_key_index(d, l->hangul_id);
    if (!hki || hki->state != 1) { free(nfc); return; }
    /* client prefix filtering for opposite candidates in Latin layer / Hangul layer */
    if (l->cand->prefix_len > 0) { free(nfc); return; }
    int exact_ei = key_index_exact(hki, T, Ln);
    if (exact_ei >= 0) {
        uint32_t wid = hki->entries[exact_ei].word_id;
        char *nfd = word_to_nfd(d->words[wid].text);
        if (nfd) {
            cand_item *it = cand_vec_add(v, nfd, LANG_HANGUL);
            if (it) {
                it->word_id = wid;
                it->kind = KIND_COMPLETION;
                it->source_kind = wid >= d->nbase ? SRCK_ENDING : SRCK_LEXICON;
                it->cause = CAUSE_NONE;
                it->first_error = -1;
                it->edit_cost = 0.0;
                it->distance0 = 1.0;
                it->frequency = log(1.0 + (double)d->words[wid].freq);
            }
            free(nfd);
        }
    }
    /* bounded prefix completions from key index */
    const rank_entry *re = find_rank((hm_cand_data *)d, l->cand->surface, l->hangul_id);
    const rank_profile *pc = re ? &re->prof[KIND_COMPLETION] : NULL;
    size_t top_m = pc && pc->prefix_top_m > 0 ? (size_t)pc->prefix_top_m : 32;
    if (top_m > 32) top_m = 32;
    uint32_t lo = 0, hi = 0;
    key_index_prefix_range(hki, T, Ln, &lo, &hi);
    size_t scan_cap = pc && pc->prefix_scan_cap > 0 ? (size_t)pc->prefix_scan_cap : 512;
    if (hi - lo > scan_cap) hi = lo + (uint32_t)scan_cap;
    typedef struct { int ei; uint32_t freq; } kpick;
    kpick *picks = (hi > lo) ? calloc(hi - lo, sizeof *picks) : NULL;
    size_t np = 0;
    if (picks) {
        for (uint32_t i = lo; i < hi; i++) {
            uint32_t wid = hki->entries[i].word_id;
            uint32_t f = d->words[wid].freq;
            if (np < top_m * 4) {
                size_t pos = np++;
                while (pos > 0 && (picks[pos - 1].freq < f ||
                                   (picks[pos - 1].freq == f && picks[pos - 1].ei > (int)i))) {
                    picks[pos] = picks[pos - 1];
                    pos--;
                }
                picks[pos].ei = (int)i;
                picks[pos].freq = f;
            } else if (f > picks[np - 1].freq) {
                size_t pos = np - 1;
                while (pos > 0 && picks[pos - 1].freq < f) {
                    picks[pos] = picks[pos - 1];
                    pos--;
                }
                picks[pos].ei = (int)i;
                picks[pos].freq = f;
            }
        }
        size_t take = np < top_m ? np : top_m;
        for (size_t i = 0; i < take; i++) {
            uint32_t wid = hki->entries[picks[i].ei].word_id;
            char *nfd = word_to_nfd(d->words[wid].text);
            if (!nfd) continue;
            cand_item *it = cand_vec_add(v, nfd, LANG_HANGUL);
            free(nfd);
            if (!it) continue;
            if (it->source_kind != SRCK_OTHER) continue;
            it->word_id = wid;
            it->kind = KIND_COMPLETION;
            it->source_kind = wid >= d->nbase ? SRCK_ENDING : SRCK_LEXICON;
            it->cause = CAUSE_NONE;
            it->first_error = -1;
            it->edit_cost = pc ? pc->extra_key_cost * (double)(hki->entries[picks[i].ei].len - Ln) : 1.0;
            if (it->edit_cost < 0.0) it->edit_cost = 0.0;
            it->frequency = log(1.0 + (double)picks[i].freq);
        }
        free(picks);
    }
    /* bounded one-edit corrections from the Hangul error model */
    err_model *herr = load_err_model(d, l->ctx, surface_name(l->cand->surface), l->hangul_id);
    if (herr && herr->state == 1 && Ln && Ln <= CAND_MAX_WORD_KEYS_DEFAULT) {
        vmap vm = {0};
        size_t maxv = (size_t)d->rules.correction_pool_cap;
        if (maxv < 1) maxv = 128;
        if (maxv > 4096) maxv = 4096;
        if (generate_variants(herr, T, Ln, maxv, &vm)) {
            int taken_corr = 0;
            for (size_t si = 0; si < vm.cap && taken_corr < 32; si++) {
                if (!vm.slots[si].used) continue;
                const variant_key *vk = &vm.slots[si].key;
                int ei = key_index_exact(hki, vk->key, vk->klen);
                if (ei < 0) continue;
                uint32_t wid = hki->entries[ei].word_id;
                char *nfd = word_to_nfd(d->words[wid].text);
                if (!nfd) continue;
                cand_item *it = cand_vec_add(v, nfd, LANG_HANGUL);
                free(nfd);
                if (!it) continue;
                if (it->kind == KIND_COMPLETION && it->source_kind != SRCK_OTHER) continue;
                it->word_id = wid;
                it->kind = KIND_CORRECTION;
                it->source_kind = wid >= d->nbase ? SRCK_ENDING : SRCK_LEXICON;
                it->cause = vm.slots[si].info.cause;
                it->first_error = vm.slots[si].info.first_error;
                it->edit_cost = vm.slots[si].info.cost;
                it->frequency = log(1.0 + (double)d->words[wid].freq);
                taken_corr++;
            }
        }
        vmap_free(&vm);
    }
    free(nfc);
}

static void korean_items_score(const hm_cand_data *d, const hunmin_buffered_preedit *l, cand_vec *v) {
    for (int i = 0; i < v->n; i++) {
        cand_item *it = &v->items[i];
        if (it->frequency == 0.0) it->frequency = log(2.0);
        it->recent = 0.0;
        it->context = 0.0;
        it->score = hangul_item_score(d, l, it);
        it->sort_freq = it->frequency;
    }
}

static int cand_item_cmp(const void *A, const void *B) {
    const cand_item *a = *(const cand_item *const *)A;
    const cand_item *b = *(const cand_item *const *)B;
    int ea = (a->guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY) ? 1 : 0;
    int eb = (b->guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY) ? 1 : 0;
    if (ea != eb) return ea > eb ? -1 : 1;
    int oa = (a->distance0 > 0.0 && !ea) ? 1 : 0;
    int ob = (b->distance0 > 0.0 && !eb) ? 1 : 0;
    if (oa != ob) return oa > ob ? -1 : 1;
    if (a->score != b->score) return a->score > b->score ? -1 : 1;
    if (a->sort_freq != b->sort_freq) return a->sort_freq > b->sort_freq ? -1 : 1;
    if (a->edit_cost != b->edit_cost) return a->edit_cost < b->edit_cost ? -1 : 1;
    return strcmp(a->text, b->text);
}

static void mixed_copy_fields(cand_item *dst, const cand_item *src) {
    dst->word_id = src->word_id;
    dst->language = src->language;
    dst->source_kind = src->source_kind;
    dst->kind = src->kind;
    dst->cause = src->cause;
    dst->first_error = src->first_error;
    dst->stem_source = src->stem_source;
    dst->mixed_allow = src->mixed_allow;
    dst->mixed_cond = src->mixed_cond;
    dst->guard = src->guard;
    dst->edit_cost = src->edit_cost;
    dst->frequency = src->frequency;
    dst->recent = src->recent;
    dst->context = src->context;
    dst->distance0 = src->distance0;
    dst->score = src->score;
    dst->sort_freq = src->sort_freq;
}

static bool text_has_delivered_prefix(const char *tx, const char *prefix, size_t plen);

/* ------------------------------------------- deferred mixed (#339) */
static void free_cloned_val(hm_val *v) {
    if (!v) return;
    if (v->cond) { hm_expr_free(v->cond); v->cond = NULL; }
    if (v->then) { free_cloned_val(v->then); free(v->then); v->then = NULL; }
    if (v->els) { free_cloned_val(v->els); free(v->els); v->els = NULL; }
    free(v->seq);
    v->seq = NULL;
    v->seqlen = 0;
}

static bool clone_val(const hm_val *src, hm_val *dst) {
    memset(dst, 0, sizeof *dst);
    dst->kind = src->kind;
    dst->g = src->g;
    dst->variant = src->variant;
    dst->code = src->code;
    if (src->cond) {
        dst->cond = hm_expr_clone(src->cond);
        if (!dst->cond) return false;
    }
    if (src->then) {
        dst->then = calloc(1, sizeof *dst->then);
        if (!dst->then || !clone_val(src->then, dst->then)) return false;
    }
    if (src->els) {
        dst->els = calloc(1, sizeof *dst->els);
        if (!dst->els || !clone_val(src->els, dst->els)) return false;
    }
    if (src->seq && src->seqlen) {
        dst->seq = malloc(src->seqlen * sizeof *dst->seq);
        if (!dst->seq) return false;
        memcpy(dst->seq, src->seq, src->seqlen * sizeof *dst->seq);
        dst->seqlen = src->seqlen;
    }
    return true;
}

static void free_cloned_layout(hm_layout *L) {
    if (!L) return;
    for (int i = 0; i < 128; i++) free_cloned_val(&L->keys[i]);
    free(L->combo);
    free(L);
}

static hm_layout *clone_layout(const hm_layout *src) {
    if (!src) return NULL;
    hm_layout *dst = calloc(1, sizeof *dst);
    if (!dst) return NULL;
    memcpy(dst, src, sizeof *dst);
    dst->combo = NULL;
    dst->ncombo = 0;
    for (int i = 0; i < 128; i++) {
        memset(&dst->keys[i], 0, sizeof dst->keys[i]);
        if (!clone_val(&src->keys[i], &dst->keys[i])) {
            free_cloned_layout(dst);
            return NULL;
        }
    }
    if (src->ncombo) {
        dst->combo = malloc(src->ncombo * sizeof *dst->combo);
        if (!dst->combo) { free_cloned_layout(dst); return NULL; }
        memcpy(dst->combo, src->combo, src->ncombo * sizeof *dst->combo);
        dst->ncombo = src->ncombo;
    }
    return dst;
}

struct hm_prepared_view {
    int refs;
    hm_cand_data *d;        /* retained */
    hm_wordset *shared;     /* retained shipped en-US */
    hm_wordset *english;    /* retained layer wordset (user overlay) */
    hm_layout *latin_layout;
    hm_layout *hangul_layout;
    int hangul_old_layout;
    char latin_id[64];
    char hangul_id[64];
};
typedef struct hm_prepared_view hm_prepared_view;

static int view_ref_inc(hm_prepared_view *v) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedIncrement((volatile long *)&v->refs);
#else
    return __atomic_add_fetch(&v->refs, 1, __ATOMIC_RELAXED);
#endif
}
static int view_ref_dec(hm_prepared_view *v) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedDecrement((volatile long *)&v->refs);
#else
    return __atomic_sub_fetch(&v->refs, 1, __ATOMIC_ACQ_REL);
#endif
}
static void view_retain(hm_prepared_view *v) {
    if (v) (void)view_ref_inc(v);
}
static void view_release(hm_prepared_view *v) {
    if (!v) return;
    if (view_ref_dec(v) > 0) return;
    if (v->d) hm_cand_data_free(v->d);
    if (v->shared) hm_wordset_free(v->shared);
    if (v->english) hm_wordset_free(v->english);
    free_cloned_layout(v->latin_layout);
    free_cloned_layout(v->hangul_layout);
    free(v);
}
static void mixed_view_cached_release(struct hm_prepared_view *v) {
    view_release(v);
}

static hm_prepared_view *view_from_layer(const hunmin_buffered_preedit *l) {
    if (!l || !l->ctx || !l->ctx->cand || l->ctx->cand->state != 1) return NULL;
    const hm_layout *LL = l->latin_id ? find_layout(l->ctx, l->latin_id) : NULL;
    const hm_layout *HL = l->hangul_id ? find_layout(l->ctx, l->hangul_id) : NULL;
    if (!LL || !HL) return NULL;
    hm_prepared_view *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->refs = 1;
    v->d = cand_data_retain(l->ctx->cand);
    v->shared = hm_wordset_shared((hunmin_ctx *)l->ctx);
    if (v->shared) hm_wordset_retain(v->shared);
    v->english = hm_wordset_clone(l->english);
    if (l->english && !v->english) { view_release(v); return NULL; }
    v->latin_layout = clone_layout(LL);
    v->hangul_layout = clone_layout(HL);
    v->hangul_old_layout = HL->old_hangul_structural ? 1 : 0;
    snprintf(v->latin_id, sizeof v->latin_id, "%s", l->latin_id ? l->latin_id : "");
    snprintf(v->hangul_id, sizeof v->hangul_id, "%s", l->hangul_id ? l->hangul_id : "");
    if (!v->latin_layout || !v->hangul_layout) {
        view_release(v);
        return NULL;
    }
    return v;
}

static void mixed_view_prewarm(hunmin_buffered_preedit *l) {
    if (!l || !l->cand || !l->ctx || !l->ctx->cand) return;
    hm_cand_data *d = l->ctx->cand;
    if (d->state != 1 || !d->rules_ok || !d->latin_ok || !d->ko_ok ||
        !d->rules.mixed_present || !d->mixed_ranking_ok)
        return;
    if (l->cand->mixed_view) return;
    hm_prepared_view *v = view_from_layer(l);
    if (v) l->cand->mixed_view = v; /* layer owns refs=1 */
}

static void view_env(const hm_prepared_view *v, hm_recog_env *ev) {
    memset(ev, 0, sizeof *ev);
    ev->d = v->d;
    ev->shared = v->shared;
    ev->english = v->english;
    ev->hangul_mode = false; /* mixed runs only in the Latin composing layer */
    ev->old_layout = v->hangul_old_layout != 0;
    ev->layer = NULL;
}

struct hunmin_mixed_request {
    int refs; /* atomic */
    int cancelled; /* atomic */
    int completed;
    uint64_t request_seq;
    uint64_t layer_generation;
    int surface;
    int N;
    uint8_t keys[64];
    uint32_t raw[128];
    char latin_reading[1024];
    char prefix[1024];
    size_t prefix_len;
    int max_suffix_len;
    int max_evals;
    int next_suffix_len;
    int evaluated_total;
    size_t raw_missing; /* leading whole-word keys with no raw MODES log (#509 checkpoint) */
    cand_vec accumulated;
    hm_prepared_view *view;
};

static int mixed_req_ref_inc(struct hunmin_mixed_request *r) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedIncrement((volatile long *)&r->refs);
#else
    return __atomic_add_fetch(&r->refs, 1, __ATOMIC_RELAXED);
#endif
}
static int mixed_req_ref_dec(struct hunmin_mixed_request *r) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedDecrement((volatile long *)&r->refs);
#else
    return __atomic_sub_fetch(&r->refs, 1, __ATOMIC_ACQ_REL);
#endif
}
static int mixed_req_is_cancelled(const struct hunmin_mixed_request *r) {
#if defined(_MSC_VER) && !defined(__clang__)
    return _InterlockedCompareExchange((volatile long *)&r->cancelled, 0, 0) != 0;
#else
    return __atomic_load_n(&r->cancelled, __ATOMIC_ACQUIRE) != 0;
#endif
}
static void mixed_req_set_cancelled(struct hunmin_mixed_request *r) {
#if defined(_MSC_VER) && !defined(__clang__)
    _InterlockedExchange((volatile long *)&r->cancelled, 1);
#else
    __atomic_store_n(&r->cancelled, 1, __ATOMIC_RELEASE);
#endif
}
static void mixed_request_do_cancel(struct hunmin_mixed_request *req) {
    if (req) mixed_req_set_cancelled(req);
}
static void mixed_request_do_release(struct hunmin_mixed_request *req) {
    if (!req) return;
    if (mixed_req_ref_dec(req) > 0) return;
    cand_vec_free(&req->accumulated);
    if (req->view) view_release(req->view);
    free(req);
}
static void mixed_request_retain(struct hunmin_mixed_request *req) {
    if (req) (void)mixed_req_ref_inc(req);
}

/* Create a bounded immutable request snapshot on the owner thread. Requires
 * data already prepared/loaded (no lazy load here; the worker never loads). */
static struct hunmin_mixed_request *mixed_request_create(hunmin_buffered_preedit *l) {
    if (!l || !l->cand || !l->ctx || !l->ic) return NULL;
    hm_cand_layer *c = l->cand;
    hm_cand_data *d = l->ctx->cand;
    if (!d || d->state != 1 || !d->rules_ok || !d->latin_ok || !d->ko_ok) return NULL;
    if (!d->rules.mixed_present || !d->mixed_ranking_ok) return NULL;
    if (l->hangul_mode || !l->ic->autoswitch ||
        l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE) return NULL;
    if (c->suspended || c->keys_bad || l->keys_unreliable) return NULL;
    size_t N = c->nwkeys;
    size_t raw_have = l->keylen / 2;
    if (N < 2 || N > CAND_MAX_WORD_KEYS_DEFAULT || raw_have > N) return NULL;
    if ((int)N < d->rules.mixed_min_typed_keys) return NULL;
    int max_suffix = d->rules.mixed_max_suffix_keys;
    if (max_suffix > (int)N - 1) max_suffix = (int)N - 1;
    int max_evals = d->rules.mixed_max_splits;
    if (max_evals > max_suffix) max_evals = max_suffix;
    if (max_suffix < 1 || max_evals < 1) return NULL;
    struct hunmin_mixed_request *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->refs = 1;
    r->N = (int)N;
    r->surface = c->surface;
    r->max_suffix_len = max_suffix;
    r->max_evals = max_evals;
    r->next_suffix_len = 1;
    r->evaluated_total = 0;
    r->raw_missing = N - raw_have;
    memcpy(r->keys, c->wkeys, N);
    /* #509 clears raw MODES keys for delivered prefixes while candidate
     * whole-word wkeys retain them. Rebuild only the missing leading raw pairs
     * from those canonical tokens; the still-held tail keeps its raw event. */
    for (size_t i = 0; i < N; i++) {
        if (i < r->raw_missing) {
            uint8_t tok = c->wkeys[i];
            r->raw[2 * i] = (uint32_t)(tok & 0x7f);
            r->raw[2 * i + 1] = (tok & 0x80) ? 1u : 0u;
        } else {
            size_t j = i - r->raw_missing;
            r->raw[2 * i] = l->keys[2 * j];
            r->raw[2 * i + 1] = l->keys[2 * j + 1];
        }
    }
    const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
    if (!tw) tw = "";
    if (strlen(tw) >= sizeof r->latin_reading) { free(r); return NULL; }
    size_t ti = 0;
    for (; tw[ti] && ti + 1 < sizeof r->latin_reading; ti++)
        r->latin_reading[ti] = (tw[ti] >= 'A' && tw[ti] <= 'Z')
                                   ? (char)(tw[ti] - 'A' + 'a') : tw[ti];
    r->latin_reading[ti] = 0;
    if (c->prefix_len && c->prefix) {
        if (c->prefix_len >= sizeof r->prefix) { free(r); return NULL; }
        memcpy(r->prefix, c->prefix, c->prefix_len);
        r->prefix[c->prefix_len] = 0;
        r->prefix_len = c->prefix_len;
    }
    hm_prepared_view *v = c->mixed_view;
    if (v) {
        const char *lid = l->latin_id ? l->latin_id : "";
        const char *hid = l->hangul_id ? l->hangul_id : "";
        if (v->d != d ||
            strcmp(v->latin_id, lid) != 0 || strcmp(v->hangul_id, hid) != 0 ||
            (l->ctx && v->shared != l->ctx->english_shared)) {
            view_release(v);
            c->mixed_view = NULL;
            v = NULL;
        }
    }
    if (!v) {
        v = view_from_layer(l);
        if (!v) { free(r); return NULL; }
        c->mixed_view = v; /* layer owns cached reference (refs=1) */
        view_retain(v);
    } else {
        view_retain(v);
    }
    r->view = v;
    return r;
}

static void mixed_request_install_layer(hunmin_buffered_preedit *l,
                                        struct hunmin_mixed_request *req) {
    if (!l || !l->cand || !req) return;
    hm_cand_layer *c = l->cand;
    if (c->mixed_req) {
        struct hunmin_mixed_request *old = c->mixed_req;
        c->mixed_req = NULL;
        mixed_request_do_cancel(old);
        mixed_request_do_release(old);
    }
    c->mixed_job_seq++;
    req->request_seq = c->mixed_job_seq;
    req->layer_generation = c->gen;
    req->surface = c->surface;
    mixed_request_retain(req);
    c->mixed_req = req;
}

static int mixed_request_compute_internal(struct hunmin_mixed_request *req,
                                          int max_splits);

/* Auto-schedule from candidate_refresh after the owner-thread gate passes. */
static void mixed_auto_schedule(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    struct hunmin_mixed_request *r = mixed_request_create(l);
    if (!r) return;
    mixed_request_install_layer(l, r);
    mixed_request_do_release(r); /* layer holds its own retained reference */
}

/* Worker read-only compute over request + immutable data view. */
static int mixed_request_compute_internal(struct hunmin_mixed_request *req,
                                          int max_splits) {
    if (!req) return 0;
    if (mixed_req_is_cancelled(req)) return 0;
    if (req->completed) return 2;
    const hm_prepared_view *v = req->view;
    if (!v || !v->d) return 0;
    hm_cand_data *d = v->d;
    hm_recog_env env;
    view_env(v, &env);
    if (d->rules.mixed_suppress_whole) {
        hm_recog_info info;
        if (hm_recog_latin_env(&env, req->latin_reading, &info) && info.recognized) {
            req->completed = 1;
            return 2;
        }
        char *wk = hm_ic_replay_layout_slice(v->hangul_layout, req->raw, 0,
                                             (size_t)req->N);
        bool whole_ko = false;
        if (wk && *wk) {
            char *wn = normalize_nfc(wk);
            if (wn) {
                if (hm_recog_korean_env(&env, wn, &info) && info.recognized)
                    whole_ko = true;
                free(wn);
            }
        }
        free(wk);
        if (whole_ko) {
            req->completed = 1;
            return 2;
        }
    }
    int budget = d->rules.mixed_deferred_max_splits_per_call;
    if (budget < 1) budget = 1;
    if (max_splits > 0 && max_splits < budget) budget = max_splits;
    if (max_splits <= 0) budget = 0;
    int remaining = req->max_evals - req->evaluated_total;
    if (budget > remaining) budget = remaining;
    if (budget < 0) budget = 0;
    int this_call = 0;
    while (!mixed_req_is_cancelled(req) && !req->completed &&
           this_call < budget) {
        int suffix_len = req->next_suffix_len;
        req->next_suffix_len++;
        req->evaluated_total++;
        this_call++;
        size_t k = (size_t)req->N - (size_t)suffix_len;
        if (k == 0) continue;
        bool keys_ok = true;
        for (size_t i = 0; i < k; i++)
            if (!layout_has_key_id(v->latin_layout, (char)(req->keys[i] & 0x7f))) {
                keys_ok = false; break;
            }
        if (keys_ok)
            for (size_t i = k; i < (size_t)req->N; i++)
                if (!layout_has_key_id(v->hangul_layout,
                                       (char)(req->keys[i] & 0x7f))) {
                    keys_ok = false; break;
                }
        if (!keys_ok) continue;
        char *stem = hm_ic_replay_layout_slice(v->latin_layout, req->raw, 0, k);
        if (!stem) continue;
        for (char *q = stem; *q; q++)
            if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
        int stem_chars = utf8_char_count(stem);
        if (stem_chars < d->rules.mixed_min_stem_len) { free(stem); continue; }
        hm_recog_info sinfo;
        if (!hm_recog_latin_env(&env, stem, &sinfo) || !sinfo.recognized) {
            free(stem);
            continue;
        }
        int stem_src = source_kind_from_label(sinfo.source_kind);
        if (!(d->rules.mixed_stem_sources & (1u << stem_src))) {
            free(stem);
            continue;
        }
        char *part = hm_ic_replay_layout_slice(v->hangul_layout, req->raw, k,
                                               (size_t)suffix_len);
        if (!part) { free(stem); continue; }
        char *pnfc = normalize_nfc(part);
        free(part);
        if (!pnfc) { free(stem); continue; }
        uint32_t *pcps = NULL; size_t pn = 0;
        bool pvalid = normalize_syllables(pnfc, &pcps, &pn) && pn > 0 &&
                      (int)pn <= d->rules.ko_max_ending_len;
        free(pcps);
        if (!pvalid) { free(pnfc); free(stem); continue; }
        uint32_t particle_count = 0;
        const ko_end *row = particle_row_find(d, pnfc,
                                              d->rules.mixed_class_mask,
                                              &particle_count);
        if (!row) { free(pnfc); free(stem); continue; }
        char *pnfd = word_to_nfd(pnfc);
        free(pnfc);
        if (!pnfd) { free(stem); continue; }
        const char *count_tok = stem;
        if (stem_src == SRCK_COMMAND && stem[0]) {
            for (int pi = 0; pi < d->rules.nsymbol_prefixes; pi++)
                if (stem[0] == d->rules.symbol_prefixes[pi][0] && stem[1]) {
                    count_tok = stem + 1;
                    break;
                }
        }
        int src_tmp = SRCK_OTHER;
        int stem_count = latin_token_count_env(&env, count_tok, &src_tmp);
        if (stem_count <= 0) stem_count = 1;
        size_t sl = strlen(stem), pl = strlen(pnfd);
        char *text = malloc(sl + pl + 1);
        if (!text) { free(stem); free(pnfd); continue; }
        memcpy(text, stem, sl);
        memcpy(text + sl, pnfd, pl);
        text[sl + pl] = 0;
        free(pnfd);
        free(stem);
        double freq = log(1.0 + sqrt((double)stem_count *
                                     (double)particle_count));
        cand_item *old = cand_vec_find(&req->accumulated, text, LANG_LATIN);
        if (old) {
            int np = source_precedence(stem_src);
            int op = source_precedence(old->stem_source);
            if (np > op || (np == op && freq > old->frequency)) {
                old->stem_source = stem_src;
                old->mixed_allow = row->allow;
                old->mixed_cond = row->cond;
                old->frequency = freq;
                old->sort_freq = freq;
            }
            free(text);
        } else {
            cand_item *it = cand_vec_add(&req->accumulated, text, LANG_LATIN);
            free(text);
            if (it) {
                it->kind = KIND_COMPLETION;
                it->source_kind = SRCK_MIXED;
                it->cause = CAUSE_NONE;
                it->first_error = -1;
                it->edit_cost = 0.0;
                it->recent = 0.0;
                it->context = 0.0;
                it->distance0 = 0.0;
                it->guard = 0;
                it->stem_source = stem_src;
                it->mixed_allow = row->allow;
                it->mixed_cond = row->cond;
                it->frequency = freq;
                it->sort_freq = freq;
            }
        }
    }
    if (req->next_suffix_len > req->max_suffix_len ||
        req->evaluated_total >= req->max_evals)
        req->completed = 1;
    if (mixed_req_is_cancelled(req)) return 0;
    return req->completed ? 2 : 1;
}

struct hunmin_mixed_stage {
    hunmin_buffered_preedit *owner;
    struct hunmin_mixed_request *req;
    uint64_t next_epoch;
    uint64_t prepared_generation;
    int count;
    int list_guard;
    int shown_max;
    int show_exact;
    double margin;
    double margin_offset;
    int committed;
    struct cand_entry entries[16];
};

static void stage_free_entries(struct hunmin_mixed_stage *st) {
    if (!st) return;
    for (int i = 0; i < st->count && i < 16; i++) {
        free(st->entries[i].text_nfd);
        st->entries[i].text_nfd = NULL;
    }
    st->count = 0;
}

static int mixed_floor_allows(const hm_cand_data *d, int surface,
                              const cand_item *it) {
    if (it->source_kind != SRCK_MIXED) return 1;
    if (!d->latin_has[surface][KIND_COMPLETION]) return 1;
    const rank_profile *pf = &d->latin_prof[surface][KIND_COMPLETION];
    if (!pf->mixed_display_present) return 1;
    return it->score >= pf->mixed_display_min_score;
}

static bool mixed_snapshot_matches(const hunmin_buffered_preedit *l,
                                   const struct hunmin_mixed_request *req) {
    if (!l || !l->cand || !l->ic || !req) return false;
    const hm_cand_layer *c = l->cand;
    if (c->mixed_req != req) return false;
    if (mixed_req_is_cancelled(req)) return false;
    if (!req->completed) return false;
    if (req->layer_generation != c->gen) return false;
    if (req->request_seq != c->mixed_job_seq) return false;
    if (l->hangul_mode || !l->ic->autoswitch ||
        l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE) return false;
    if (c->suspended || c->keys_bad || l->keys_unreliable) return false;
    size_t raw_have = l->keylen / 2;
    if (req->N != (int)c->nwkeys || raw_have > c->nwkeys ||
        c->nwkeys - raw_have != req->raw_missing) return false;
    if (memcmp(req->keys, c->wkeys, c->nwkeys) != 0) return false;
    if (raw_have &&
        memcmp(req->raw + req->raw_missing * 2, l->keys,
               raw_have * 2 * sizeof(uint32_t)) != 0)
        return false;
    if (req->prefix_len != c->prefix_len) return false;
    if (req->prefix_len &&
        memcmp(req->prefix, c->prefix ? c->prefix : "", req->prefix_len) != 0)
        return false;
    return true;
}

static double mixed_conf_sc(double score) {
    if (!isfinite(score)) return 0;
    double x = score * 1000000.0;
    if (x >= 2147483646.5) return 2147483647.0;
    if (x <= -2147483647.5) return -2147483647.0;
    return x >= 0.0 ? floor(x + 0.5) : ceil(x - 0.5);
}

static int stage_shown_indices(const struct hunmin_mixed_stage *st,
                               int *out, int cap) {
    int n = 0;
    if (!st) return 0;
    int smax = st->shown_max;
    if (smax < 1) smax = 1;
    if (smax > 8) smax = 8;
    for (int i = 0; i < st->count && n < smax; i++) {
        const struct cand_entry *e = &st->entries[i];
        if (!st->show_exact &&
            (e->guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
            continue;
        if (out && n < cap) out[n] = i;
        n++;
    }
    return n;
}

/* Owner-thread staged prepare: merges mixed with existing pools and allocates
 * every fallible structure without mutating layer/list/generation/epoch. */
static int mixed_prepare_publish_internal(hunmin_buffered_preedit *l,
                                          struct hunmin_mixed_request *req,
                                          struct hunmin_mixed_stage **out_staged) {
    if (out_staged) *out_staged = NULL;
    if (!l || !l->cand || !req) return 0;
    hm_cand_layer *c = l->cand;
    if (!mixed_snapshot_matches(l, req)) {
        if (c->mixed_req == req && (mixed_req_is_cancelled(req) || !req->completed))
            return 0;
        if (c->mixed_req == req) layer_mixed_clear(c);
        return 0;
    }
    if (req->accumulated.n <= 0) {
        layer_mixed_clear(c);
        return 0;
    }
    hm_cand_data *d = l->ctx ? l->ctx->cand : NULL;
    if (!d || d->state != 1 || !d->rules_ok || !d->latin_ok || !d->ko_ok ||
        !d->rules.mixed_present || !d->mixed_ranking_ok) {
        layer_mixed_clear(c);
        return 0;
    }
    cand_vec vec = {0};
    /* reconstruct existing layer entries */
    for (int i = 0; i < c->count; i++) {
        const struct cand_entry *e = &c->entries[i];
        if (!e->text_nfd) continue;
        cand_item *it = cand_vec_add(&vec, e->text_nfd, e->language);
        if (!it) { cand_vec_free(&vec); return 0; }
        it->word_id = e->word_id;
        it->source_kind = e->source_kind;
        it->kind = e->kind;
        it->cause = e->cause;
        it->first_error = e->first_error;
        it->guard = e->guard;
        it->mixed_allow = e->mixed_allow;
        it->mixed_cond = e->mixed_cond;
        it->edit_cost = e->edit_cost;
        it->frequency = e->frequency;
        it->recent = e->recent;
        it->context = e->context;
        it->distance0 = e->distance0;
        it->score = e->score;
        it->sort_freq = e->frequency;
        it->stem_source = e->source_kind;
    }
    /* score, floor-filter, sort and truncate mixed candidates to
     * mixed.max_candidates before merging (dedupe by text/source/score) */
    {
        int max_mixed = d->rules.mixed_max_candidates;
        cand_item **marr = NULL;
        int mn = 0;
        if (req->accumulated.n > 0) {
            marr = malloc((size_t)req->accumulated.n * sizeof *marr);
            if (!marr) { cand_vec_free(&vec); return 0; }
            for (int i = 0; i < req->accumulated.n; i++) {
                cand_item *m = &req->accumulated.items[i];
                if (!m->text) continue;
                m->recent = 0.0;
                m->context = 0.0;
                m->edit_cost = 0.0;
                m->score = latin_item_score(d, c->surface, m);
                m->sort_freq = m->frequency;
                if (!mixed_floor_allows(d, c->surface, m)) continue;
                marr[mn++] = m;
            }
            if (mn > 1) qsort(marr, (size_t)mn, sizeof *marr, cand_item_cmp);
        }
        int keep = mn < max_mixed ? mn : max_mixed;
        for (int i = 0; i < keep; i++) {
            cand_item *m = marr[i];
            cand_item *ex = cand_vec_find(&vec, m->text, m->language);
            if (ex) {
                int np = source_precedence(m->source_kind);
                int op = source_precedence(ex->source_kind);
                if (np < op || (np == op && m->score <= ex->score)) continue;
                mixed_copy_fields(ex, m);
            } else {
                cand_item *it = cand_vec_add(&vec, m->text, m->language);
                if (!it) { free(marr); cand_vec_free(&vec); return 0; }
                mixed_copy_fields(it, m);
            }
        }
        free(marr);
    }
    /* delivered-prefix filter (UTF-8 byte prefix, same as refresh_latin) */
    if (c->prefix_len > 0 && c->prefix) {
        int keep = 0;
        for (int i = 0; i < vec.n; i++) {
            const char *tx = vec.items[i].text;
            if (text_has_delivered_prefix(tx, c->prefix, c->prefix_len)) {
                if (keep != i) vec.items[keep] = vec.items[i];
                keep++;
            } else {
                free(vec.items[i].text);
            }
        }
        vec.n = keep;
    }
    if (vec.n <= 0) { cand_vec_free(&vec); layer_mixed_clear(c); return 0; }
    cand_item **arr = malloc((size_t)vec.n * sizeof *arr);
    if (!arr) { cand_vec_free(&vec); return 0; }
    for (int i = 0; i < vec.n; i++) arr[i] = &vec.items[i];
    qsort(arr, (size_t)vec.n, sizeof *arr, cand_item_cmp);
    double margin = NAN;
    if (vec.n == 1) margin = INFINITY;
    else margin = arr[0]->score - arr[1]->score;
    if (c->min_margin_milli > 0 && vec.n >= 2 &&
        margin * 1000.0 < (double)c->min_margin_milli) {
        free(arr);
        cand_vec_free(&vec);
        layer_mixed_clear(c);
        return 0;
    }
    struct hunmin_mixed_stage *st = calloc(1, sizeof *st);
    if (!st) { free(arr); cand_vec_free(&vec); return 0; }
    st->owner = l;
    st->req = req;
    st->prepared_generation = c->gen;
    st->shown_max = c->shown_max;
    st->show_exact = c->show_exact;
    st->margin = margin;
    st->margin_offset = 0.0;
    st->next_epoch = c->display_epoch + 1;
    if (st->next_epoch == 0) st->next_epoch = 1;
    int max_n = c->max_n;
    if (max_n < 1) max_n = 1;
    if (max_n > 16) max_n = 16;
    int out_n = 0;
    for (int i = 0; i < vec.n && out_n < max_n; i++) {
        cand_item *it = arr[i];
        struct cand_entry *e = &st->entries[out_n];
        memset(e, 0, sizeof *e);
        e->word_id = it->word_id;
        e->text_nfd = it->text;
        it->text = NULL;
        e->language = it->language;
        e->source_kind = it->source_kind;
        e->kind = it->kind;
        e->cause = it->cause;
        e->first_error = it->first_error;
        e->guard = it->guard;
        e->mixed_allow = it->mixed_allow;
        e->mixed_cond = it->mixed_cond;
        e->edit_cost = it->edit_cost;
        e->frequency = it->frequency;
        e->recent = it->recent;
        e->context = it->context;
        e->distance0 = it->distance0;
        e->score = it->score;
        out_n++;
    }
    st->count = out_n;
    st->list_guard = 0;
    if (out_n > 0 &&
        (st->entries[0].guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
        st->list_guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE;
    free(arr);
    cand_vec_free(&vec);
    if (out_n <= 0) { free(st); layer_mixed_clear(c); return 0; }
    if (out_staged) *out_staged = st;
    else { stage_free_entries(st); free(st); }
    return out_staged != NULL;
}

/* Public deferred mixed API (append-only). */
uint64_t hunmin_buffered_preedit_candidate_list_generation(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    const hm_cand_layer *c = l->cand;
    if (c->list_gen != c->gen || c->count <= 0 || c->suspended) return 0;
    return c->display_epoch;
}

int hunmin_buffered_preedit_candidate_mixed_pending(const hunmin_buffered_preedit *l) {
    if (!l || !l->cand || !l->ic) return 0;
    const hm_cand_layer *c = l->cand;
    if (!c->mixed_req) return 0;
    if (l->hangul_mode || !l->ic->autoswitch ||
        l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE ||
        c->suspended || c->keys_bad || l->keys_unreliable) return 0;
    if (mixed_req_is_cancelled(c->mixed_req)) return 0;
    if (c->mixed_req->layer_generation != c->gen) return 0;
    if (c->mixed_req->request_seq != c->mixed_job_seq) return 0;
    return 1;
}

int hunmin_buffered_preedit_candidate_mixed_request_new(const hunmin_buffered_preedit *l,
                                                        hunmin_mixed_request **out) {
    if (out) *out = NULL;
    if (!l || !out) return 0;
    struct hunmin_mixed_request *r = mixed_request_create((hunmin_buffered_preedit *)l);
    if (!r) return 0;
    mixed_request_install_layer((hunmin_buffered_preedit *)l, r);
    *out = r;
    return 1;
}

int hunmin_buffered_preedit_candidate_mixed_request_compute(hunmin_mixed_request *req,
                                                             int max_splits) {
    return mixed_request_compute_internal(req, max_splits);
}

void hunmin_buffered_preedit_candidate_mixed_request_cancel(hunmin_mixed_request *req) {
    mixed_request_do_cancel(req);
}

void hunmin_buffered_preedit_candidate_mixed_request_retain(hunmin_mixed_request *req) {
    mixed_request_retain(req);
}

void hunmin_buffered_preedit_candidate_mixed_request_release(hunmin_mixed_request *req) {
    mixed_request_do_release(req);
}

void hunmin_buffered_preedit_candidate_mixed_discard(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return;
    layer_mixed_clear(l->cand);
}

int hunmin_buffered_preedit_candidate_mixed_prepare_publish(hunmin_buffered_preedit *l,
                                                            hunmin_mixed_request *req,
                                                            hunmin_mixed_stage **out_staged) {
    return mixed_prepare_publish_internal(l, req, out_staged);
}

uint64_t hunmin_buffered_preedit_candidate_mixed_commit_publish(hunmin_buffered_preedit *l,
                                                                hunmin_mixed_stage *staged) {
    if (!l || !l->cand || !staged || staged->committed) return 0;
    hm_cand_layer *c = l->cand;
    if (staged->owner != l || staged->prepared_generation != c->gen ||
        c->mixed_req != staged->req) return 0;
    if (l->hangul_mode || !l->ic || !l->ic->autoswitch ||
        l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE || c->suspended)
        return 0;
    for (int i = 0; i < c->count; i++) {
        free(c->entries[i].text_nfd);
        c->entries[i].text_nfd = NULL;
    }
    int n = staged->count < 16 ? staged->count : 16;
    for (int i = 0; i < n; i++) {
        c->entries[i] = staged->entries[i];
        staged->entries[i].text_nfd = NULL;
    }
    c->count = n;
    c->list_guard = staged->list_guard;
    c->margin = staged->margin;
    c->margin_offset = staged->margin_offset;
    c->gen++;
    c->list_gen = c->gen;
    c->display_epoch = staged->next_epoch;
    if (c->display_epoch == 0) c->display_epoch = 1;
    uint64_t epoch = c->display_epoch;
    layer_mixed_clear(c);
    staged->committed = 1;
    staged->count = 0;
    free(staged);
    return epoch;
}

void hunmin_buffered_preedit_candidate_mixed_stage_discard(hunmin_mixed_stage *staged) {
    if (!staged) return;
    stage_free_entries(staged);
    free(staged);
}

uint64_t hunmin_buffered_preedit_candidate_mixed_stage_list_generation(const hunmin_mixed_stage *staged) {
    return staged && !staged->committed ? staged->next_epoch : 0;
}
int hunmin_buffered_preedit_candidate_mixed_stage_count(const hunmin_mixed_stage *staged) {
    return staged && !staged->committed ? staged->count : 0;
}
int hunmin_buffered_preedit_candidate_mixed_stage_shown_count(const hunmin_mixed_stage *staged) {
    return staged && !staged->committed ? stage_shown_indices(staged, NULL, 0) : 0;
}
int hunmin_buffered_preedit_candidate_mixed_stage_shown_index(const hunmin_mixed_stage *staged,
                                                              int shown_rank) {
    if (!staged || staged->committed || shown_rank < 0) return -1;
    int idx[8];
    int n = stage_shown_indices(staged, idx, 8);
    if (shown_rank >= n) return -1;
    return idx[shown_rank];
}
static const struct cand_entry *stage_entry(const hunmin_mixed_stage *staged, int i) {
    if (!staged || staged->committed || i < 0 || i >= staged->count) return NULL;
    return &staged->entries[i];
}
const char *hunmin_buffered_preedit_candidate_mixed_stage_text(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    return e && e->text_nfd ? e->text_nfd : "";
}
const char *hunmin_buffered_preedit_candidate_mixed_stage_kind(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    if (!e) return "";
    return e->kind == KIND_COMPLETION ? "completion" : "correction";
}
const char *hunmin_buffered_preedit_candidate_mixed_stage_cause(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    return e ? cause_name(e->cause) : "";
}
int hunmin_buffered_preedit_candidate_mixed_stage_first_error(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    return e ? e->first_error : -1;
}
const char *hunmin_buffered_preedit_candidate_mixed_stage_language(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    if (!e) return "";
    return e->language == LANG_LATIN ? "latin" : "hangul";
}
const char *hunmin_buffered_preedit_candidate_mixed_stage_source_kind(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    return e ? source_kind_name(e->source_kind) : "";
}
int hunmin_buffered_preedit_candidate_mixed_stage_opposite(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    if (!e) return -1;
    return e->language != LANG_LATIN ? 1 : 0; /* mixed publish is Latin-layer only */
}
unsigned hunmin_buffered_preedit_candidate_mixed_stage_guard(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    return e ? e->guard : 0;
}
unsigned hunmin_buffered_preedit_candidate_mixed_stage_list_guard(const hunmin_mixed_stage *staged) {
    return staged && !staged->committed ? (unsigned)staged->list_guard : 0;
}
double hunmin_buffered_preedit_candidate_mixed_stage_feature(const hunmin_mixed_stage *staged, int i,
                                                             const char *name) {
    const struct cand_entry *e = stage_entry(staged, i);
    if (!e || !name) return NAN;
    if (!strcmp(name, "edit_cost")) return e->edit_cost;
    if (!strcmp(name, "frequency")) return e->frequency;
    if (!strcmp(name, "recent")) return e->recent;
    if (!strcmp(name, "context")) return e->context;
    if (!strcmp(name, "distance0")) return e->distance0;
    if (!strcmp(name, "mixed_row_allow")) return (double)e->mixed_allow;
    if (!strcmp(name, "mixed_row_cond")) return (double)e->mixed_cond;
    return NAN;
}
double hunmin_buffered_preedit_candidate_mixed_stage_score(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    return e ? e->score : NAN;
}
double hunmin_buffered_preedit_candidate_mixed_stage_confidence(const hunmin_mixed_stage *staged, int i) {
    const struct cand_entry *e = stage_entry(staged, i);
    if (!e) return NAN;
    int idx[8];
    int n = stage_shown_indices(staged, idx, 8);
    int found = -1;
    for (int k = 0; k < n; k++) if (idx[k] == i) { found = k; break; }
    if (found < 0) return NAN;
    for (int k = 0; k < n; k++)
        if (!isfinite(staged->entries[idx[k]].score)) return NAN;
    if (n == 1) return 100.0;
    double sc[8];
    double mx = -1e300;
    for (int k = 0; k < n; k++) {
        sc[k] = mixed_conf_sc(staged->entries[idx[k]].score);
        if (sc[k] > mx) mx = sc[k];
    }
    double sum = 0.0;
    for (int k = 0; k < n; k++) sum += exp((sc[k] - mx) / 1000000.0);
    if (!(sum > 0.0) || !isfinite(sum)) return NAN;
    double p = exp((sc[found] - mx) / 1000000.0) / sum;
    double r = floor(p * 100.0 + 0.5);
    if (r < 0.0) r = 0.0;
    if (r > 100.0) r = 100.0;
    return r;
}

/* Convert a cand_vec into the layer entries (sorted, max_n cap). */
static int cand_vec_finish(hunmin_buffered_preedit *l, cand_vec *v, int max_n,
                           key_index *ki_for_margin, const uint8_t *T, size_t L,
                           int exact_wid) {
    hm_cand_layer *c = l->cand;
    clear_entries(c);
    if (!v || v->n == 0) {
        c->list_gen = c->gen;
        return 0;
    }
    int n = v->n;
    cand_item **arr = malloc((size_t)n * sizeof *arr);
    if (!arr) return 0;
    for (int i = 0; i < n; i++) arr[i] = &v->items[i];
    qsort(arr, (size_t)n, sizeof *arr, cand_item_cmp);
    /* strip any stray same-language guard on wrong language; keep as computed */
    int out_n = 0;
    if (max_n < 1) max_n = 1;
    if (max_n > 16) max_n = 16;
    for (int i = 0; i < n && out_n < max_n; i++) {
        cand_item *it = arr[i];
        struct cand_entry *e = &c->entries[out_n];
        memset(e, 0, sizeof *e);
        e->word_id = it->word_id;
        e->text_nfd = it->text;
        it->text = NULL;
        e->language = it->language;
        e->source_kind = it->source_kind;
        e->kind = it->kind;
        e->cause = it->cause;
        e->first_error = it->first_error;
        e->guard = it->guard;
        e->mixed_allow = it->mixed_allow;
        e->mixed_cond = it->mixed_cond;
        e->edit_cost = it->edit_cost;
        e->frequency = it->frequency;
        e->recent = it->recent;
        e->context = it->context;
        e->distance0 = it->distance0;
        e->score = it->score;
        out_n++;
    }
    (void)ki_for_margin; (void)T; (void)L; (void)exact_wid;
    if (n >= 2) c->margin = arr[0]->score - arr[1]->score;
    else c->margin = INFINITY;
    free(arr);
    cand_vec_free(v);
    c->count = out_n;
    c->list_gen = c->gen;
    if (out_n > 0) {
        c->display_epoch++;
        if (c->display_epoch == 0) c->display_epoch = 1;
    }
    c->list_guard = 0;
    if (out_n > 0 && (c->entries[0].guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
        c->list_guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE;
    c->margin_offset = 0.0;
    return out_n;
}

static bool text_has_delivered_prefix(const char *tx, const char *prefix, size_t plen) {
    if (!tx) return false;
    if (plen == 0) return true;
    if (!prefix) return false;
    return strncmp(tx, prefix, plen) == 0;
}

/* Latin-layer refresh: same-language Latin pool + opposite Korean pool. */
static int refresh_latin(hunmin_buffered_preedit *l) {
    hm_cand_layer *c = l->cand;
    hm_cand_data *d = cand_data_ensure(l->ctx);
    if (!d || !d->rules_ok || !d->latin_ok || c->keys_bad || l->keys_unreliable || !c->nwkeys) {
        clear_entries(c);
        return 0;
    }
    const char *pre = l->ic ? hunmin_ic_preedit(l->ic) : "";
    size_t held_word = (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->word) ? l->wordlen : 0;
    size_t held_pre = pre ? strlen(pre) : 0;
    if (!held_word && !held_pre) { clear_entries(c); return 0; }
    const hm_layout *LL = l->ctx && l->latin_id ? find_layout(l->ctx, l->latin_id) : NULL;
    if (!LL) { clear_entries(c); return 0; }
    const uint8_t *T = c->wkeys;
    size_t L = c->nwkeys;
    for (size_t i = 0; i < L; i++) {
        char base = (char)(T[i] & 0x7f);
        if (!layout_has_key_id(LL, base)) { clear_entries(c); return 0; }
    }
    char *typed = NULL;
    {
        const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
        typed = strdup0(tw ? tw : "");
    }
    if (!typed) { clear_entries(c); return 0; }
    char *lower = strdup0(typed);
    free(typed);
    if (!lower) { clear_entries(c); return 0; }
    for (char *q = lower; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
    cand_vec vec = {0};
    latin_pool_build(&vec, d, l, lower, 1);
    free(lower);
    if (c->prefix_len > 0 && c->prefix) {
        int keep = 0;
        for (int i = 0; i < vec.n; i++) {
            const char *tx = vec.items[i].text;
            if (text_has_delivered_prefix(tx, c->prefix, c->prefix_len)) {
                if (keep != i) vec.items[keep] = vec.items[i];
                keep++;
            } else {
                free(vec.items[i].text);
            }
        }
        vec.n = keep;
    }
    latin_finish_items(d, l, &vec);
    cand_vec kvec = {0};
    korean_opposite_pool(&kvec, d, l, T, L);
    korean_items_score(d, l, &kvec);
    for (int i = 0; i < kvec.n; i++) {
        if (kvec.items[i].source_kind == SRCK_OTHER) continue;
        /* The delivered-prefix rule (FE5/FE18) is language-neutral: an opposite
         * Korean candidate that does not start with the already-delivered text
         * cannot be chosen (candidate_choose rejects it) and must not be shown. */
        if (c->prefix_len > 0 && c->prefix &&
            !text_has_delivered_prefix(kvec.items[i].text, c->prefix, c->prefix_len))
            continue;
        cand_item *it = cand_vec_add(&vec, kvec.items[i].text, kvec.items[i].language);
        if (!it) continue;
        /* replace text fields with Korean item values (vec_add copies text) */
        it->word_id = kvec.items[i].word_id;
        it->kind = kvec.items[i].kind;
        it->source_kind = kvec.items[i].source_kind;
        it->cause = kvec.items[i].cause;
        it->first_error = kvec.items[i].first_error;
        it->edit_cost = kvec.items[i].edit_cost;
        it->frequency = kvec.items[i].frequency;
        it->recent = kvec.items[i].recent;
        it->context = kvec.items[i].context;
        it->distance0 = kvec.items[i].distance0;
        it->score = kvec.items[i].score;
        it->sort_freq = kvec.items[i].sort_freq;
        it->guard = 0; /* opposite exact is display-eligible */
    }
    cand_vec_free(&kvec);
    int result = cand_vec_finish(l, &vec, c->max_n, NULL, T, L, -1);
    mixed_auto_schedule(l);
    return result;
}

static void hangul_user_pool(cand_vec *v, const hm_cand_data *d,
                             const hunmin_buffered_preedit *l) {
    if (!l->english || l->cand->prefix_len > 0) return;
    const char *tw = hunmin_buffered_preedit_candidate_typed_word(l);
    if (!tw || !*tw) return;
    char *nfc_typed = normalize_nfc(tw);
    if (!nfc_typed) return;
    size_t n = 0;
    const char *const *ul = hm_wordset_sorted(l->english, &n);
    size_t user_cap = d->rules.user_prefix_cap > 0 ? (size_t)d->rules.user_prefix_cap : 64;
    if (user_cap > 20000) user_cap = 20000;
    size_t tlen = strlen(nfc_typed);
    size_t scanned = 0;
    for (size_t i = 0; i < n; i++) {
        const char *w = ul[i];
        if (!w) continue;
        int cmp = strncmp(w, nfc_typed, tlen);
        if (cmp > 0) break;
        if (cmp != 0) continue;
        if ((unsigned char)w[0] < 0x80) continue; /* Hangul user words */
        if (++scanned > user_cap) break;
        char *nfd = word_to_nfd(w);
        if (!nfd) continue;
        cand_item *it = cand_vec_add(v, nfd, LANG_HANGUL);
        free(nfd);
        if (!it) continue;
        it->source_kind = SRCK_USER;
        it->kind = KIND_COMPLETION;
        it->cause = CAUSE_NONE;
        it->first_error = -1;
        it->edit_cost = 0.0;
        it->frequency = log(2.0);
        it->recent = 0.0;
        it->context = 0.0;
        if (!strcmp(w, nfc_typed)) {
            it->distance0 = 1.0;
            it->guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
        }
        it->score = hangul_item_score(d, l, it);
        it->sort_freq = it->frequency;
    }
    free(nfc_typed);
}

static int merge_entries_with_vec(hunmin_buffered_preedit *l, cand_vec *extra, int max_n) {
    hm_cand_layer *c = l->cand;
    if (!extra || extra->n == 0) return c->count;
    int total = c->count + extra->n;
    cand_item *all = calloc((size_t)total, sizeof *all);
    if (!all) return c->count;
    for (int i = 0; i < c->count; i++) {
        struct cand_entry *e = &c->entries[i];
        all[i].text = e->text_nfd;
        e->text_nfd = NULL;
        all[i].word_id = e->word_id;
        all[i].language = e->language;
        all[i].source_kind = e->source_kind;
        all[i].kind = e->kind;
        all[i].cause = e->cause;
        all[i].first_error = e->first_error;
        all[i].guard = e->guard & ~HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
        all[i].edit_cost = e->edit_cost;
        all[i].frequency = e->frequency;
        all[i].recent = e->recent;
        all[i].context = e->context;
        all[i].distance0 = e->distance0;
        all[i].score = e->score;
        all[i].sort_freq = e->frequency;
        if (i == 0 && (e->guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
            all[i].guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY;
    }
    const int base_count = c->count;
    c->count = 0;
    for (int i = 0; i < extra->n; i++) all[base_count + i] = extra->items[i];
    for (int i = 0; i < extra->n; i++) extra->items[i].text = NULL;
    extra->n = 0;
    cand_item **arr = malloc((size_t)total * sizeof *arr);
    if (!arr) { free(all); return 0; }
    for (int i = 0; i < total; i++) arr[i] = &all[i];
    qsort(arr, (size_t)total, sizeof *arr, cand_item_cmp);
    int out_n = 0;
    if (max_n < 1) max_n = 1;
    if (max_n > 16) max_n = 16;
    for (int i = 0; i < total && out_n < max_n; i++) {
        cand_item *it = arr[i];
        struct cand_entry *e = &c->entries[out_n];
        memset(e, 0, sizeof *e);
        e->word_id = it->word_id;
        e->text_nfd = it->text;
        it->text = NULL;
        e->language = it->language;
        e->source_kind = it->source_kind;
        e->kind = it->kind;
        e->cause = it->cause;
        e->first_error = it->first_error;
        e->guard = it->guard;
        e->edit_cost = it->edit_cost;
        e->frequency = it->frequency;
        e->recent = it->recent;
        e->context = it->context;
        e->distance0 = it->distance0;
        e->score = it->score;
        out_n++;
    }
    if (total >= 2) c->margin = arr[0]->score - arr[1]->score;
    else if (total == 1) c->margin = INFINITY;
    for (int i = 0; i < total; i++) free(all[i].text);
    free(all);
    free(arr);
    int keep = out_n;
    c->count = keep;
    c->list_gen = c->gen;
    if (keep > 0) {
        c->display_epoch++;
        if (c->display_epoch == 0) c->display_epoch = 1;
    }
    c->list_guard = 0;
    if (keep > 0 && (c->entries[0].guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
        c->list_guard |= HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE;
    return keep;
}

int hunmin_buffered_preedit_candidate_refresh(hunmin_buffered_preedit *l) {
    if (!l || !l->cand) return 0;
    hm_cand_layer *c = l->cand;
    layer_mixed_clear(c);
    if (c->suspended) { clear_entries(c); return 0; }
    if (!l->hangul_mode) {
        bool as_on = l->ic && l->ic->autoswitch &&
                     l->commit_policy != HUNMIN_COMMIT_PER_SYLLABLE;
        if (!as_on) { clear_entries(c); return 0; }
        return refresh_latin(l);
    }
    hm_cand_data *d = cand_data_ensure(l->ctx);
    key_index *ki = NULL; err_model *err = NULL; rank_entry *re = NULL;
    if (!d || !c->nwkeys || c->keys_bad || l->keys_unreliable) { clear_entries(c); return 0; }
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
    uint64_t epoch_before = c->display_epoch;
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
        /* Derived forms use their own global id for identity/provider/frequency,
         * but M1 context is the stem's (design §4.2/§4.3). */
        uint32_t ctx_wid = it->wid;
        if (it->wid >= d->nbase && it->wid < d->nwords && d->derived_stem)
            ctx_wid = d->derived_stem[it->wid - d->nbase];
        double ctx = log(m1_prob(d, prev2_id, prev1_id, ctx_wid));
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
        e->language = LANG_HANGUL;
        e->source_kind = it->wid >= d->nbase ? SRCK_ENDING : SRCK_LEXICON;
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
    {
        cand_vec uv = {0};
        hangul_user_pool(&uv, d, l);
        if (uv.n > 0) merge_entries_with_vec(l, &uv, c->max_n);
        cand_vec_free(&uv);
    }
    bool as_on = l->ic && l->ic->autoswitch &&
                 l->commit_policy != HUNMIN_COMMIT_PER_SYLLABLE;
    if (as_on && d->rules_ok && d->latin_ok && c->prefix_len == 0) {
        char *lat = replay_keys_alloc(l, l->latin_id);
        if (lat && *lat) {
            for (char *q = lat; *q; q++)
                if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
            cand_vec lv = {0};
            latin_pool_build(&lv, d, l, lat, 0);
            latin_finish_items(d, l, &lv);
            if (lv.n > 0) out_n = merge_entries_with_vec(l, &lv, c->max_n);
            cand_vec_free(&lv);
        }
        free(lat);
    }
    if (c->count > 0 && c->list_gen == c->gen &&
        c->display_epoch == epoch_before) {
        c->display_epoch++;
        if (c->display_epoch == 0) c->display_epoch = 1;
    }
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
    /* Diagnostic mixed-row metadata selected from the particle table (#339). */
    if (!strcmp(name, "mixed_row_allow")) return (double)e->mixed_allow;
    if (!strcmp(name, "mixed_row_cond")) return (double)e->mixed_cond;
    return NAN;
}
double hunmin_buffered_preedit_candidate_score(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return NAN;
    return l->cand->entries[i].score;
}
/* ------------------------------------------- language/source/shown/confidence */
const char *hunmin_buffered_preedit_candidate_language(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return "";
    return l->cand->entries[i].language == LANG_LATIN ? "latin" : "hangul";
}
const char *hunmin_buffered_preedit_candidate_source_kind(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return "";
    return source_kind_name(l->cand->entries[i].source_kind);
}
int hunmin_buffered_preedit_candidate_opposite(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return -1;
    int active = l->hangul_mode ? LANG_HANGUL : LANG_LATIN;
    return l->cand->entries[i].language != active ? 1 : 0;
}

static int shown_indices(const hunmin_buffered_preedit *l, int *out, int cap) {
    int n = 0;
    if (!l || !l->cand) return 0;
    if (l->cand->list_gen != l->cand->gen) return 0;
    int smax = l->cand->shown_max;
    if (smax < 1) smax = 1;
    if (smax > 8) smax = 8;
    for (int i = 0; i < l->cand->count && n < smax; i++) {
        const struct cand_entry *e = &l->cand->entries[i];
        if (!l->cand->show_exact &&
            (e->guard & HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY))
            continue;
        if (out && n < cap) out[n] = i;
        n++;
    }
    return n;
}

int hunmin_buffered_preedit_candidate_shown_count(const hunmin_buffered_preedit *l) {
    return shown_indices(l, NULL, 0);
}
int hunmin_buffered_preedit_candidate_shown_index(const hunmin_buffered_preedit *l, int shown_rank) {
    if (shown_rank < 0) return -1;
    int idx[8];
    int n = shown_indices(l, idx, 8);
    if (shown_rank >= n) return -1;
    return idx[shown_rank];
}

static int32_t confidence_sc(double score) {
    if (!isfinite(score)) return 0;
    double x = score * 1000000.0;
    if (x >= 2147483646.5) return 2147483647;
    if (x <= -2147483647.5) return (-2147483647 - 1);
    double r = x >= 0.0 ? floor(x + 0.5) : ceil(x - 0.5);
    return (int32_t)r;
}

double hunmin_buffered_preedit_candidate_confidence(const hunmin_buffered_preedit *l, int i) {
    if (!accessor_ok(l, i)) return NAN;
    int idx[8];
    int n = shown_indices(l, idx, 8);
    if (n <= 0) return NAN;
    int found = -1;
    for (int k = 0; k < n; k++) if (idx[k] == i) { found = k; break; }
    if (found < 0) return NAN;
    /* Fail closed on a non-finite score before the single-entry 100% shortcut:
     * an invalid score cannot carry a confidence percentage. */
    for (int k = 0; k < n; k++)
        if (!isfinite(l->cand->entries[idx[k]].score)) return NAN;
    if (n == 1) return 100.0;
    int32_t sc[8];
    int32_t mx = INT32_MIN;
    for (int k = 0; k < n; k++) {
        sc[k] = confidence_sc(l->cand->entries[idx[k]].score);
        if (sc[k] > mx) mx = sc[k];
    }
    double sum = 0.0;
    for (int k = 0; k < n; k++) sum += exp((double)((int64_t)sc[k] - (int64_t)mx) / 1000000.0);
    if (!(sum > 0.0) || !isfinite(sum)) return NAN;
    double e = exp((double)((int64_t)sc[found] - (int64_t)mx) / 1000000.0);
    double p = e / sum;
    double r = floor(p * 100.0 + 0.5);
    if (r < 0.0) r = 0.0;
    if (r > 100.0) r = 100.0;
    return r;
}

static bool select_printable_base(uint32_t v) {
    if (v == 0x20u) return true;
    if (v >= 'a' && v <= 'z') return true;
    if (v >= '0' && v <= '9') return true;
    switch (v) {
    case '`': case '-': case '=': case '[': case ']': case '\\':
    case ';': case '\'': case ',': case '.': case '/':
        return true;
    default:
        return false;
    }
}

static bool select_rank_code_valid(int value) {
    if (value == 0) return true;
    if (value >= 0 && value < 0x100)
        return select_printable_base((uint32_t)value);
    return value >= 0x100 + (int)HUNMIN_KEY_F1 &&
           value <= 0x100 + (int)HUNMIN_KEY_F12;
}

static bool select_legacy_code_valid(int value) {
    return value == 0 || (value >= 0 && value < 0x100 &&
                          select_printable_base((uint32_t)value));
}

static int select_rank_suffix(const char *name, const char *prefix) {
    size_t n = strlen(prefix);
    if (strncmp(name, prefix, n) != 0) return -1;
    const char *tail = name + n;
    if (tail[0] < '0' || tail[0] > '7' || tail[1] != '\0') return -1;
    return tail[0] - '0';
}

int hunmin_buffered_preedit_candidate_select_target(const hunmin_buffered_preedit *l,
                                                     const hunmin_key_event *ev,
                                                     int *shown_rank_out) {
    if (shown_rank_out) *shown_rank_out = -1;
    if (!l || !l->cand || !ev) return -1;
    const hm_cand_layer *c = l->cand;
    if (c->suspended) return -1;
    if (!ev->candidates_open) return -1;
    if (c->count <= 0 || c->list_gen != c->gen) return -1;
    if (ev->mods & HUNMIN_MOD_CHORD) return -1;
    if (ev->id != HUNMIN_KEY_TEXT &&
        (ev->id < HUNMIN_KEY_F1 || ev->id > HUNMIN_KEY_F12))
        return -1;
    const uint32_t sh = (ev->shift || (ev->mods & HUNMIN_MOD_SHIFT)) ? 1u : 0u;
    const int shown = shown_indices(l, NULL, 0);
    int limit = shown < 8 ? shown : 8;
    for (int r = 0; r < limit; r++) {
        const int code = c->select_key[r];
        if (!code) continue;
        bool match = false;
        if (code >= 0x100) {
            const int id = code - 0x100;
            match = (int)ev->id == id &&
                    sh == (uint32_t)(c->select_shift[r] ? 1 : 0);
        } else {
            match = ev->id == HUNMIN_KEY_TEXT &&
                    (int)ev->base == code &&
                    sh == (uint32_t)(c->select_shift[r] ? 1 : 0);
        }
        if (!match) continue;
        const int ei = hunmin_buffered_preedit_candidate_shown_index(l, r);
        if (ei < 0) continue;
        if (shown_rank_out) *shown_rank_out = r;
        return ei;
    }
    /* Legacy cursor binding: deprecated internal/test compatibility, checked
     * after every rank binding and only for character events. */
    if (c->legacy_select_key && ev->id == HUNMIN_KEY_TEXT &&
        (int)ev->base == c->legacy_select_key &&
        sh == (uint32_t)(c->legacy_select_shift ? 1 : 0)) {
        if (shown_rank_out) *shown_rank_out = -1;
        return HUNMIN_CANDIDATE_SELECT_CURSOR;
    }
    return -1;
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
    if (l->keys_unreliable || l->cand->keys_bad) return 0;
    if (!l->hangul_mode) {
        bool as_on = l->ic && l->ic->autoswitch &&
                     l->commit_policy != HUNMIN_COMMIT_PER_SYLLABLE;
        if (!as_on) return 0;
    }
    if (!l->cand->nwkeys) return 0;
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
    /* Latin active layer or a cross-script candidate: UTF-8 code-point prefix
     * matching (no Hangul syllable normalization). */
    if (!(l->hangul_mode && e->language == LANG_HANGUL)) {
        size_t clen = strlen(nfd);
        size_t plen = l->cand->prefix_len;
        const char *pref = l->cand->prefix ? l->cand->prefix : "";
        size_t ci = 0, pi = 0;
        while (pi < plen) {
            if (ci >= clen) return 0;
            if ((unsigned char)nfd[ci] != (unsigned char)pref[pi]) return 0;
            ci++; pi++;
        }
        /* require byte boundary? prefix is valid UTF-8 text; exact byte match is
         * equivalent to code-point prefix for well-formed strings. */
        char *rem = strdup0(nfd + ci);
        if (!rem) return 0;
        if (remainder_out) *remainder_out = rem; else free(rem);
        if (full_word_out) *full_word_out = strdup0(nfd);
        return 1;
    }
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

int hunmin_buffered_preedit_candidate_choose_at(hunmin_buffered_preedit *l, int i,
                                                uint64_t expected_list_generation,
                                                hunmin_key_result *out) {
    if (out) { out->consumed = 0; out->commit = ""; out->preedit = ""; }
    if (!l) return 0;
    l->judged = -1; /* §3.3/M6 entry-clear even on stale/version failure */
    /* A failed/stale choose commits nothing; clear the layer's delivered slot
     * too so an earlier key/candidate commit cannot be replayed (#515). */
    hm_layer_set_commit(l, "");
    if (!l->ic || !l->cand) return 0;
    uint64_t gen = hunmin_buffered_preedit_candidate_list_generation(l);
    if (gen == 0 || gen != expected_list_generation) return 0;
    if (l->cand->suspended) return 0;
    if (!accessor_ok(l, i)) return 0;
    return hunmin_buffered_preedit_candidate_choose(l, i, out);
}

int hunmin_buffered_preedit_candidate_choose(hunmin_buffered_preedit *l, int i, hunmin_key_result *out) {
    if (out) { out->consumed = 0; out->commit = ""; out->preedit = ""; }
    if (!l) return 0;
    /* Any prior pending judgement is cleared at entry so a failed/stale choose
     * cannot leave a stale language toggle for the next key (§3.3). */
    l->judged = -1;
    /* A failed/stale choose commits nothing; clear the layer's delivered slot
     * too so an earlier key/candidate commit cannot be replayed (#515). */
    hm_layer_set_commit(l, "");
    if (!l->ic || !l->cand) return 0;
    int cand_lang = accessor_ok(l, i) ? l->cand->entries[i].language : LANG_HANGUL;
    char *rem = NULL, *full = NULL;
    if (!hm_cand_choose_text(l, i, &rem, &full)) return 0;
    /* FE24 (2026-12-27): a chosen candidate is delivered with exactly one
     * trailing ASCII space. The space belongs to the delivered replacement
     * (after any already-delivered prefix), not to the candidate identity or
     * the full-word context/FE25 text. */
    size_t rem_len = rem ? strlen(rem) : 0;
    char *deliver = malloc(rem_len + 2);
    if (!deliver) { free(rem); free(full); return 0; }
    if (rem_len) memcpy(deliver, rem, rem_len);
    deliver[rem_len] = ' ';
    deliver[rem_len + 1] = 0;
    hm_ic_clear_composition(l->ic);
    hm_layer_word_clear(l);
    l->keys_unreliable = false;
    hm_layer_history_clear(l);
    l->judged = -1;
    l->judge_run = 0;
    l->judge_verdict = -1;
    l->judge_shown = 0;
    if (l->latin_out) l->latin_out[0] = 0;
    if (l->hangul_out) l->hangul_out[0] = 0;
    if (l->judged_out) l->judged_out[0] = 0;
    const char *comm = hm_layer_set_commit(l, deliver);
    if (out) {
        out->consumed = 1;
        out->commit = comm;
        out->preedit = "";
    }
    hm_cand_on_choose_done(l, full);
    int active = l->hangul_mode ? LANG_HANGUL : LANG_LATIN;
    if (cand_lang != active)
        l->judged = cand_lang == LANG_LATIN ? HUNMIN_LANGUAGE_LATIN : HUNMIN_LANGUAGE_HANGUL;
    free(deliver);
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
        if (!select_legacy_code_valid(value)) return false;
        c->legacy_select_key = value;
        return true; /* routing-only: no list invalidation */
    } else if (!strcmp(name, "candidate_select_shift")) {
        if (value != 0 && value != 1) return false;
        c->legacy_select_shift = value;
        return true; /* routing-only: no list invalidation */
    } else if (!strcmp(name, "candidate_digit_select")) {
        return false; /* removed (#308) */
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
        int rank = select_rank_suffix(name, "candidate_select_key_");
        if (rank >= 0) {
            if (!select_rank_code_valid(value)) return false;
            c->select_key[rank] = value;
            return true; /* routing-only: no list invalidation */
        }
        rank = select_rank_suffix(name, "candidate_select_shift_");
        if (rank >= 0) {
            if (value != 0 && value != 1) return false;
            c->select_shift[rank] = value;
            return true; /* routing-only: no list invalidation */
        }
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
    if (!strcmp(name, "candidate_select_key")) { *out = c->legacy_select_key; return true; }
    if (!strcmp(name, "candidate_select_shift")) { *out = c->legacy_select_shift; return true; }
    if (!strcmp(name, "candidate_digit_select")) return false;
    if (!strcmp(name, "candidate_shown_max")) { *out = c->shown_max; return true; }
    if (!strcmp(name, "candidate_show_exact")) { *out = c->show_exact; return true; }
    int rank = select_rank_suffix(name, "candidate_select_key_");
    if (rank >= 0) { *out = c->select_key[rank]; return true; }
    rank = select_rank_suffix(name, "candidate_select_shift_");
    if (rank >= 0) { *out = c->select_shift[rank]; return true; }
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
    return hunmin_buffered_preedit_candidate_select_target(l, ev, NULL) != -1;
}
