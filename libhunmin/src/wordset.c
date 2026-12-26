/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * wordset.c - the english word set behind the modes judgement (ReqMode8).
 *
 * Why a hash set and not a trie: the question is one membership test per
 * finished buffer, so the artifact is a word SET with no senses and no
 * morphology output. One pointer per form at 50% load is this layout, so
 * `len(words) * 8` bytes is the model. Two sources (the generated base list and
 * a person's plain-text file) merge into that one set; the contract, including
 * the three load states, is `docs/DESIGN-CORE.md` §"The English set: two
 * sources, one lookup".
 *
 * Hashes are 64-bit and a real hash of 0 is remapped to 1, which is the empty
 * marker. At 118k entries the birthday bound on a false positive is ~4e-10 --
 * a wrong switch to English once in the lifetime of the machine is the price of
 * 8 bytes per slot instead of ~40.
 */
#include "cJSON.h"
#include "hunmin_internal.h"
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct hm_wordset {
    int refs; /* atomic refcount: ctx/layer/request views share immutable sets */
    uint64_t *slot;
    size_t cap; /* power of two, 0 before the first word */
    size_t n;
    int loaded; /* 0 untried, 1 loaded, -1 absent (candidate_tables.c) */
    const struct hm_wordset *parent; /* shared shipped dictionary, checked by has */
    char **list; /* forms for prefix scan/completion; sorted for shipped lists */
    size_t nlist, listcap;
    int list_sorted;
    int user_overlay; /* layer-local entries came from the user dictionary */
} hm_wordset;

static int word_cmp(const void *A, const void *B) {
    const char *a = *(char *const *)A;
    const char *b = *(char *const *)B;
    return strcmp(a, b);
}

/* FNV-1a over the ASCII-lowercased bytes. Non-ASCII bytes pass through
 * unchanged: the shipped list is ASCII after generation, and a user word with
 * an accent still gets a stable hash, just not a folded one. */
static uint64_t hash_word(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h ? h : 1;
}

static bool grow(hm_wordset *w, size_t want) {
    size_t cap = w->cap ? w->cap : 1u << 12;
    while (cap < want * 2) cap <<= 1;
    if (cap == w->cap) return true;
    uint64_t *slot = calloc(cap, sizeof *slot);
    if (!slot) return false;
    for (size_t i = 0; i < w->cap; i++) {
        uint64_t h = w->slot[i];
        if (!h) continue;
        size_t j = (size_t)h & (cap - 1);
        while (slot[j]) j = (j + 1) & (cap - 1);
        slot[j] = h;
    }
    free(w->slot);
    w->slot = slot;
    w->cap = cap;
    return true;
}

static int wordset_insert(hm_wordset *w, const char *word, int keep_sorted) {
    if (!w || !word || !*word) return 0;
    if (w->n + 1 > w->cap / 2 && !grow(w, w->n + 1)) return 0;
    uint64_t h = hash_word(word);
    size_t i = (size_t)h & (w->cap - 1);
    while (w->slot[i]) {
        if (w->slot[i] == h) return 1; /* already present */
        i = (i + 1) & (w->cap - 1);
    }
    w->slot[i] = h;
    w->n++;
    if (w->nlist == w->listcap) {
        size_t nc = w->listcap ? w->listcap * 2 : 256;
        char **nl = realloc(w->list, nc * sizeof *nl);
        if (nl) { w->list = nl; w->listcap = nc; }
    }
    if (w->nlist < w->listcap) {
        size_t len = strlen(word);
        char *cp = malloc(len + 1);
        if (cp) {
            memcpy(cp, word, len + 1);
            size_t at = w->nlist;
            w->list[at] = cp;
            w->nlist++;
            if (!keep_sorted) {
                w->list_sorted = 0;
            } else if (!w->list_sorted) {
                /* Rare path (first add to a fresh set): establish order once. */
                qsort(w->list, w->nlist, sizeof *w->list, word_cmp);
                w->list_sorted = 1;
            } else {
                /* Ordered insert keeps prefix scans' early break valid after
                 * add_user_word() calls arriving in any order. */
                size_t pos = at;
                while (pos > 0 && word_cmp(&w->list[pos - 1], &cp) > 0) {
                    w->list[pos] = w->list[pos - 1];
                    pos--;
                }
                w->list[pos] = cp;
            }
        }
    }
    return 1;
}

int hm_wordset_add(hm_wordset *w, const char *word) {
    return wordset_insert(w, word, 1);
}

static int has_self(const hm_wordset *w, const char *word) {
    if (!w || !word || !*word || !w->cap) return 0;
    uint64_t h = hash_word(word);
    size_t i = (size_t)h & (w->cap - 1);
    while (w->slot[i]) {
        if (w->slot[i] == h) return 1;
        i = (i + 1) & (w->cap - 1);
    }
    return 0;
}

int hm_wordset_has_local(const hm_wordset *w, const char *word) {
    return has_self(w, word);
}

int hm_wordset_has(const hm_wordset *w, const char *word) {
    if (has_self(w, word)) return 1;
    return w && w->parent ? hm_wordset_has(w->parent, word) : 0;
}

hm_wordset *hm_wordset_new(void) {
    hm_wordset *w = calloc(1, sizeof(hm_wordset));
    if (w) w->refs = 1;
    return w;
}

static int wordset_ref_inc(hm_wordset *w) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedIncrement((volatile long *)&w->refs);
#else
    return __atomic_add_fetch(&w->refs, 1, __ATOMIC_RELAXED);
#endif
}
static int wordset_ref_dec(hm_wordset *w) {
#if defined(_MSC_VER) && !defined(__clang__)
    return (int)_InterlockedDecrement((volatile long *)&w->refs);
#else
    return __atomic_sub_fetch(&w->refs, 1, __ATOMIC_ACQ_REL);
#endif
}

void hm_wordset_retain(hm_wordset *w) {
    if (w) (void)wordset_ref_inc(w);
}

/* Freeze a layer wordset into an immutable snapshot for a deferred worker
 * view. The layer may load/add user words later (mutating its own set); the
 * snapshot shares only the immutable parent shared wordset and owns its own
 * hash table and sorted list. Owner-thread only at view creation. */
hm_wordset *hm_wordset_clone(const hm_wordset *src) {
    if (!src) return NULL;
    hm_wordset *d = hm_wordset_new();
    if (!d) return NULL;
    if (src->parent) {
        hm_wordset_retain((hm_wordset *)src->parent);
        d->parent = src->parent;
    }
    d->loaded = src->loaded;
    d->user_overlay = src->user_overlay;
    d->list_sorted = src->list_sorted;
    if (src->cap) {
        d->slot = calloc(src->cap, sizeof *d->slot);
        if (!d->slot) { hm_wordset_free(d); return NULL; }
        memcpy(d->slot, src->slot, src->cap * sizeof *d->slot);
        d->cap = src->cap;
        d->n = src->n;
    }
    if (src->nlist) {
        d->list = calloc(src->nlist, sizeof *d->list);
        if (!d->list) { hm_wordset_free(d); return NULL; }
        d->nlist = src->nlist;
        d->listcap = src->nlist;
        for (size_t i = 0; i < src->nlist; i++) {
            if (!src->list[i]) continue;
            size_t len = strlen(src->list[i]) + 1;
            d->list[i] = malloc(len);
            if (!d->list[i]) {
                for (size_t k = 0; k < i; k++) free(d->list[k]);
                free(d->list);
                d->list = NULL;
                d->nlist = 0;
                d->listcap = 0;
                hm_wordset_free(d);
                return NULL;
            }
            memcpy(d->list[i], src->list[i], len);
        }
    }
    return d;
}

void hm_wordset_free(hm_wordset *w) {
    if (!w) return;
    if (wordset_ref_dec(w) > 0) return;
    for (size_t i = 0; i < w->nlist; i++) free(w->list[i]);
    free(w->list);
    free(w->slot);
    if (w->parent) hm_wordset_free((hm_wordset *)w->parent);
    free(w);
}

int hm_wordset_ready(const hm_wordset *w) {
    if (!w) return 0;
    if (w->loaded == 1) return 1;
    return w->parent && hm_wordset_ready(w->parent);
}

const char *const *hm_wordset_sorted(const hm_wordset *w, size_t *n) {
    if (n) *n = 0;
    if (!w) return NULL;
    if (n) *n = w->nlist;
    return (const char *const *)w->list;
}

int hm_wordset_is_user_overlay(const hm_wordset *w) { return w && w->user_overlay; }

/* ------------------------------------------------------- the shipped list */

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long len = ftell(f);
    if (len < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = malloc((size_t)len + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)len, f);
    fclose(f);
    buf[got] = '\0';
    return buf;
}

/* The schema's word shape -- ^[a-z]+(?:['-][a-z]+)*$, the string
 * `tools/doctor.py` enforces -- spelled in C so this loader can say out loud
 * when a file it accepted holds something the schema forbids. It is deliberately
 * a WARNING and not a refusal: a damaged file still yields the words it does
 * hold, so the feature degrades to a smaller dictionary rather than to nothing
 * (docs/SPEC-SCHEMA.md, ruled 2026-11-01 on issue #173). The refusal lives in
 * `tools/doctor.py`, at build time, where the tree can still be fixed. */
static bool word_shaped(const char *s) {
    bool in_run = false;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 'a' && c <= 'z') {
            in_run = true;
            continue;
        }
        if ((c == '\'' || c == '-') && in_run) {
            in_run = false;
            continue;
        }
        return false;
    }
    return in_run;
}

/* How many bad elements a single load names before it stops: a file with 118k
 * of them is one fact, not 118k lines of stderr, and the summary line below
 * still carries the count. */
#define WORD_WARN_CAP 8

/* The generated file is a JSON array of strings; an object with a "words"
 * array is accepted too, so a later schema can carry metadata beside the words
 * without breaking readers. Anything else is an error, not an empty set -- the
 * project's confident-zero rule (MODES-POSTMORTEM 10).
 *
 * An element that is not a word -- a number, an object, an empty string -- is
 * skipped; a string the schema's shape forbids is kept. Both are reported on
 * stderr and the load still answers 1, because the alternative states are worse:
 * 0 would read as "broken file" for a file that is mostly fine, and silence is
 * how a truncated dictionary comes to be trusted (issue #173's finding:
 * ["computer", 3] used to load as a complete list with no word said about it). */
int hm_wordset_load_json(hm_wordset *w, const char *path) {
    if (!w) return 0;
    char *text = slurp(path);
    if (!text) {
        w->loaded = -1;
        return -1;
    }
    cJSON *root = cJSON_Parse(text);
    free(text);
    if (!root) {
        return 0;
    }
    cJSON *arr = root;
    if (cJSON_IsObject(root)) arr = cJSON_GetObjectItemCaseSensitive(root, "words");
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(root);
        return 0;
    }
    size_t index = 0;
    size_t bad = 0;
    const cJSON *it = NULL;
    cJSON_ArrayForEach(it, arr) {
        const char *word = cJSON_IsString(it) ? it->valuestring : NULL;
        if (!word || !*word) {
            if (bad++ < WORD_WARN_CAP)
                fprintf(stderr, "warn: %s: element %zu is not a word string -- skipped\n",
                        path, index);
            index++;
            continue;
        }
        if (!word_shaped(word)) {
            if (bad++ < WORD_WARN_CAP)
                fprintf(stderr, "warn: %s: element %zu '%s' is outside the schema's word "
                                "shape -- loaded anyway\n", path, index, word);
        }
        wordset_insert(w, word, 0);
        index++;
    }
    if (bad > WORD_WARN_CAP)
        fprintf(stderr, "warn: %s: %zu elements are outside the schema (the first %d are "
                        "named above)\n", path, bad, WORD_WARN_CAP);
    cJSON_Delete(root);
    if (w->nlist > 1) {
        qsort(w->list, w->nlist, sizeof *w->list, word_cmp);
        w->list_sorted = 1;
    }
    w->loaded = 1;
    return 1;
}

/* The shipped list, found through the CONTEXT's data dirs -- the same search
 * candidate_tables.c runs for hanja/krdict/idioms (hm_data_dirs), so a frontend
 * that handed the engine a data directory needs to know nothing about where
 * modes/ lives. The first dir holding modes/en-US.json decides: a file that
 * exists and does not parse is an error (0), not a reason to look further, or
 * an installed-but-broken dictionary would silently read as "no english words"
 * (the confident-zero rule). No dir holding one is -1, the state B3 makes
 * normal (docs/SPEC-MODES.md ReqMode8, issue #167). */
static int wordset_load_shipped_uncached(hm_wordset *w, const hunmin_ctx *ctx) {
    const char *const *dirs = NULL;
    int n = hm_data_dirs(ctx, &dirs);
    for (int d = 0; d < n; d++) {
        char path[4608];
        snprintf(path, sizeof path, "%s/modes/en-US.json", dirs[d]);
        int rc = hm_wordset_load_json(w, path);
        if (rc != -1) return rc;
    }
    w->loaded = -1;
    return -1;
}

hm_wordset *hm_wordset_shared(hunmin_ctx *ctx) {
    if (!ctx) return NULL;
    if (ctx->english_shared_tried) return ctx->english_shared;
    ctx->english_shared_tried = 1;
    hm_wordset *w = hm_wordset_new();
    if (!w) return NULL;
    int rc = wordset_load_shipped_uncached(w, ctx);
    if (rc == 1) ctx->english_shared = w;
    else hm_wordset_free(w);
    return ctx->english_shared;
}

int hm_wordset_load_shipped(hm_wordset *w, const hunmin_ctx *ctx) {
    if (!w) return 0;
    hm_wordset *shared = hm_wordset_shared((hunmin_ctx *)ctx);
    if (shared) {
        hm_wordset_retain(shared);
        w->parent = shared;
        w->loaded = 1;
        w->user_overlay = 1;
        return 1;
    }
    /* Distinguish absent from malformed exactly as the old search did. */
    const char *const *dirs = NULL;
    int n = hm_data_dirs(ctx, &dirs);
    for (int d = 0; d < n; d++) {
        char path[4608];
        snprintf(path, sizeof path, "%s/modes/en-US.json", dirs[d]);
        FILE *f = fopen(path, "rb");
        if (f) { fclose(f); w->loaded = 0; return 0; }
    }
    w->loaded = -1;
    return -1;
}

/* ------------------------------------------------------------ the B3 gate */

/* Does this file hold a word list? It PARSEs and answers the shape, inserting
 * nothing: the gate asks whether the data is there, not what is in it, so the
 * answer costs a parse instead of 118k hash inserts. "A word list" means the
 * array hm_wordset_load_json() reads, holding at least one usable word -- the
 * same acceptance the load has after the 2026-11-01 ruling on issue #173, where
 * a damaged element is SKIPPED and the file still loads, so an install with one
 * bad entry degrades to a smaller dictionary instead of being called missing.
 * A file that parses but holds no word at all is NOT a countable install: the
 * load would answer 1 with an empty set, which is the confident-zero state this
 * gate exists to keep out (MODES-POSTMORTEM 10). */
static int probe_word_list(const char *path) {
    char *text = slurp(path);
    if (!text) return -1;
    cJSON *root = cJSON_Parse(text);
    free(text);
    if (!root) return 0;
    cJSON *arr = root;
    if (cJSON_IsObject(root)) arr = cJSON_GetObjectItemCaseSensitive(root, "words");
    bool ok = false;
    if (cJSON_IsArray(arr))
        for (const cJSON *it = arr->child; it && !ok; it = it->next)
            ok = cJSON_IsString(it) && it->valuestring && *it->valuestring;
    cJSON_Delete(root);
    return ok ? 1 : 0;
}

int hm_modes_data_present(hunmin_ctx *ctx) {
    if (!ctx) return -1;
    if (ctx->modes_data) return ctx->modes_data; /* asked once per context */
    const char *const *dirs = NULL;
    int n = hm_data_dirs(ctx, &dirs);
    int answer = -1;
    for (int d = 0; d < n; d++) {
        char path[4608];
        snprintf(path, sizeof path, "%s/modes/en-US.json", dirs[d]);
        int rc = probe_word_list(path);
        /* The first directory holding the file decides, exactly as the load
         * does: a present-but-broken install is an error (-2), never a reason
         * to keep searching and find something else. */
        if (rc == 1) {
            answer = 1;
            break;
        }
        if (rc == 0) {
            answer = -2;
            break;
        }
    }
    ctx->modes_data = answer;
    return answer;
}

/* ------------------------------------------------------------ user words */

/* One word per line, `#` starts a comment, blank lines ignored, a UTF-8 BOM on
 * the first line dropped (a person's editor writes one). */
static int user_word_shape(const char *s) {
    if (!s || !*s) return 0;
    const unsigned char *p = (const unsigned char *)s;
    int ascii = 1;
    for (const unsigned char *q = p; *q; q++) if (*q >= 0x80) { ascii = 0; break; }
    if (!ascii) {
        /* Hangul syllables only (NFC). */
        const unsigned char *q = p;
        while (*q) {
            if (*q < 0xe0) return 0;
            size_t n = (*q & 0xf0) == 0xe0 ? 3 : 0;
            if (!n || !q[1] || !q[2]) return 0;
            uint32_t cp = ((uint32_t)(q[0] & 0x0f) << 12) |
                          ((uint32_t)(q[1] & 0x3f) << 6) |
                          (uint32_t)(q[2] & 0x3f);
            if (cp < 0xac00 || cp > 0xd7a3) return 0;
            q += 3;
        }
        return 1;
    }
    /* Latin word shape or command/symbol-prefixed command shape. */
    const char *q = s;
    if (*q == '/') q++;
    if (!((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z'))) return 0;
    int has_alpha = 0;
    for (; *q; q++) {
        unsigned char c = (unsigned char)*q;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) { has_alpha = 1; continue; }
        if ((c >= '0' && c <= '9') || c == '.' || c == '_' || c == '+' || c == '-' || c == '\'') continue;
        return 0;
    }
    return has_alpha;
}

int hm_wordset_load_words_caps(hm_wordset *w, const char *path,
                               int max_line, int max_file, int max_entries) {
    if (!w) return 0;
    if (max_line < 1) max_line = 256;
    if (max_file < 1) max_file = 1048576;
    if (max_entries < 1) max_entries = 20000;
    if (max_line > 256) max_line = 256;
    if (max_file > 1048576) max_file = 1048576;
    if (max_entries > 20000) max_entries = 20000;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long fsz = ftell(f);
    if (fsz < 0) { fclose(f); return 0; }
    rewind(f);
    /* Caps come from recognize-rules.json user_dictionary (§2.4); exceeding the
     * file/entry cap fails closed with no words loaded. */
    if (fsz > (long)max_file) { fclose(f); return 0; }
    char *buf = malloc((size_t)fsz + 1);
    if (!buf) { fclose(f); return 0; }
    size_t got = fread(buf, 1, (size_t)fsz, f);
    fclose(f);
    buf[got] = 0;
    char **add_list = calloc((size_t)max_entries + 1, sizeof *add_list);
    if (!add_list) { free(buf); return 0; }
    size_t nadd = 0, bad = 0, line_no = 0;
    char *p = buf;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
        (unsigned char)p[2] == 0xBF)
        p += 3;
    while (*p) {
        char *line = p;
        char *nl = strchr(p, '\n');
        if (nl) { *nl = 0; p = nl + 1; } else { p += strlen(p); }
        line_no++;
        size_t ll = strlen(line);
        while (ll && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = 0;
        if (ll > (size_t)max_line) { bad++; continue; }
        while (ll && (line[ll - 1] == ' ' || line[ll - 1] == '\t'))
            line[--ll] = 0;
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        ll = strlen(line);
        while (ll && (line[ll - 1] == ' ' || line[ll - 1] == '\t')) line[--ll] = 0;
        while (*line == ' ' || *line == '\t') line++;
        if (!*line) continue;
        if (!user_word_shape(line)) {
            if (bad++ < 8)
                fprintf(stderr, "warn: %s:%zu: user word outside declared shapes -- skipped\n",
                        path, line_no);
            continue;
        }
        if (nadd >= (size_t)max_entries) {
            fprintf(stderr, "warn: %s: user dictionary exceeds %d entries -- no user words loaded\n",
                    path, max_entries);
            free(buf);
            for (size_t i = 0; i < nadd; i++) free(add_list[i]);
            free(add_list);
            return 0;
        }
        size_t n = strlen(line);
        char *cp = malloc(n + 1);
        if (!cp) {
            free(buf);
            for (size_t i = 0; i < nadd; i++) free(add_list[i]);
            free(add_list);
            return 0;
        }
        memcpy(cp, line, n + 1);
        add_list[nadd++] = cp;
    }
    free(buf);
    w->user_overlay = 1;
    for (size_t i = 0; i < nadd; i++) {
        wordset_insert(w, add_list[i], 0);
        free(add_list[i]);
    }
    free(add_list);
    if (w->nlist > 1 && !w->list_sorted) {
        qsort(w->list, w->nlist, sizeof *w->list, word_cmp);
        w->list_sorted = 1;
    }
    return 1;
}

int hm_wordset_load_words(hm_wordset *w, const char *path) {
    return hm_wordset_load_words_caps(w, path, 256, 1048576, 20000);
}
