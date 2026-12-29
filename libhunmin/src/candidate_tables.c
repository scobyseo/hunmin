/* candidate_tables.c — candidate lookup over data/hanja, data/krdict, data/idioms.
 *
 * Lookup is by whole Hangul: one syllable (hanja/), a word or phrase
 * (krdict/), or a four-character idiom (idioms/). Nothing here reads
 * surrounding text — see PLAN.md "P3" for why that constraint exists.
 *
 * The three tables are loaded on first use and kept for the process, since a
 * session that asks once will ask again. krdict.json is 6 MB, so it is read
 * and parsed once into a flat record array rather than kept as text.
 *
 * Candidates are copied into a small ctx-owned list on lookup and handed out
 * as pointers, matching hunmin_ic_commit()'s lifetime rule: valid until the
 * next call on this ctx.
 */
#include "hunmin.h"
#include "hunmin_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

typedef enum { SK_HANJA, SK_WORD, SK_IDIOM, SK_HANGUL, SK_NONE } sug_kind;

/* One record, three strings, each its own allocation. They are not stored as
 * three parallel blobs under a shared offset: the strings have different
 * lengths, so a common offset into separate buffers points at the wrong byte
 * as soon as one of them is shorter than its key. That is not hypothetical --
 * it made 가화만사성 resolve to 까뿔. */
typedef struct {
    char *key;
    char *text;
    char *detail;
} sug_rec;

typedef struct {
    sug_rec *v;
    int n, cap;
    int loaded; /* 0 untried, 1 loaded, -1 absent */
} sug_table;

static sug_table g_hanja, g_word, g_idiom;

/* The list handed to the caller; serial, like the engine itself. */
typedef struct {
    sug_kind kind;
    char text[64];
    char detail[192];
    int consumed; /* UTF-8 bytes of the lookup string this candidate covers */
} sug_item;

typedef struct {
    sug_item *v;
    int n, cap;
} sug_list;

static sug_list g_list;

#define SUG_MAX 512

struct hunmin_suggest_state {
    sug_item *items;
    int n;
    char *session_buf;
    int session_len;
    int session_active;
};

static char *dupn(const char *s) {
    size_t n = strlen(s ? s : "") + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s ? s : "", n);
    return p;
}

static void table_free(sug_table *t) {
    for (int i = 0; i < t->n; i++) {
        free(t->v[i].key);
        free(t->v[i].text);
        free(t->v[i].detail);
    }
    free(t->v);
    memset(t, 0, sizeof *t);
}

static sug_rec *table_push(sug_table *t) {
    if (t->n >= t->cap) {
        int cap = t->cap ? t->cap * 2 : 256;
        sug_rec *v = realloc(t->v, (size_t)cap * sizeof *v);
        if (!v) return NULL;
        t->v = v;
        t->cap = cap;
    }
    sug_rec *r = &t->v[t->n];
    memset(r, 0, sizeof *r);
    return r;
}

static char *slurp(const char *path, long cap, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END)) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0 || sz > cap) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[sz] = 0;
    fclose(f);
    if (out_len) *out_len = (size_t)sz;
    return buf;
}

/* --- hanja/: hunmin.hanja/2, {"entries":{"한":[{"v":"韓","ko":"…","en":"…"},…]}}
 *
 * detail is built as "ko | en" (+ " [JP]"/" [CN]" usage tag when assigned) so
 * the frontend can render it verbatim without a new ABI symbol. Korean gloss
 * first, English after the bar; the tag is omitted unless the converter could
 * assign it without a false positive (docs/HANJA-GLOSS-DESIGN.md). --- */
static int load_hanja(const char *path) {
    char *buf = slurp(path, 8L << 20, NULL);
    if (!buf) return -1;
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return -1;

    int rc = -1;
    const cJSON *ent = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (cJSON_IsObject(ent)) {
        table_free(&g_hanja);
        const cJSON *k = NULL;
        cJSON_ArrayForEach(k, ent) {
            if (!k->string) continue;
            for (const cJSON *c = k->child; c; c = c->next) {
                if (!cJSON_IsObject(c)) continue;
                const cJSON *jv = cJSON_GetObjectItemCaseSensitive(c, "v");
                if (!cJSON_IsString(jv) || !jv->valuestring) continue;
                const cJSON *jko = cJSON_GetObjectItemCaseSensitive(c, "ko");
                const cJSON *jen = cJSON_GetObjectItemCaseSensitive(c, "en");
                const cJSON *jjp = cJSON_GetObjectItemCaseSensitive(c, "jp");
                const cJSON *jcn = cJSON_GetObjectItemCaseSensitive(c, "cn");
                const char *ko = cJSON_IsString(jko) ? jko->valuestring : "";
                const char *en = cJSON_IsString(jen) ? jen->valuestring : "";
                const char *tag = "";
                if (cJSON_IsTrue(jjp)) tag = " [JP]";
                else if (cJSON_IsTrue(jcn)) tag = " [CN]";

                sug_rec *r = table_push(&g_hanja);
                if (!r) goto done;
                r->key = dupn(k->string);
                r->text = dupn(jv->valuestring);
                /* "ko | en [tag]" — drop an empty half and a dangling bar so a
                 * Korean-only or English-only candidate reads cleanly. */
                char detail[1024];
                if (*ko && *en) snprintf(detail, sizeof detail, "%s | %s%s", ko, en, tag);
                else if (*ko) snprintf(detail, sizeof detail, "%s%s", ko, tag);
                else if (*en) snprintf(detail, sizeof detail, "%s%s", en, tag);
                else snprintf(detail, sizeof detail, "%s", *tag ? tag + 1 : "");
                r->detail = dupn(detail);
                if (!r->key || !r->text || !r->detail) goto done;
                g_hanja.n++;
            }
        }
        rc = 1;
    }
done:
    cJSON_Delete(root);
    return rc;
}

/* --- krdict/ and idioms/: {"entries":[{...}, ...]} --- */
static int load_records(const char *path, sug_kind kind, sug_table *t) {
    char *buf = slurp(path, 64L << 20, NULL);
    if (!buf) return -1;
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return -1;

    int rc = -1;
    const cJSON *ent = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (cJSON_IsArray(ent)) {
        table_free(t);
        const cJSON *e = NULL;
        cJSON_ArrayForEach(e, ent) {
            const cJSON *hanja = cJSON_GetObjectItemCaseSensitive(e, "hanja");
            if (!cJSON_IsString(hanja)) continue;

            const char *detail = "";
            const char *key;
            const cJSON *rd = cJSON_GetObjectItemCaseSensitive(e, "reading");
            if (kind == SK_IDIOM) {
                /* An idiom record carries no ko field at all: it is keyed by its
                 * Hangul reading, which is what a caller searches, and looked up in
                 * the reading's own order. */
                if (!cJSON_IsString(rd)) continue;
                key = rd->valuestring;
                detail = rd->valuestring;
            } else {
                const cJSON *ko = cJSON_GetObjectItemCaseSensitive(e, "ko");
                if (!cJSON_IsString(ko)) continue;
                key = ko->valuestring;
                const cJSON *mean = cJSON_GetObjectItemCaseSensitive(e, "meanings");
                if (cJSON_IsArray(mean) && cJSON_IsString(mean->child)) detail = mean->child->valuestring;
                else if (cJSON_IsString(mean)) detail = mean->valuestring;
            }
            sug_rec *r = table_push(t);
            if (!r) goto done;
            r->key = dupn(key);
            r->text = dupn(hanja->valuestring);
            r->detail = dupn(detail);
            if (!r->key || !r->text || !r->detail) goto done;
            t->n++;
        }
        rc = 1;
    }
done:
    cJSON_Delete(root);
    return rc;
}

/* <dir>/<sub>/<name>.json, first dir that has it. */
static int find_table(const char *const *dirs, int ndirs, const char *sub, const char *name, char *out, size_t outsz) {
    for (int d = 0; d < ndirs; d++) {
        snprintf(out, outsz, "%s/%s/%s.json", dirs[d], sub, name);
        FILE *f = fopen(out, "rb");
        if (f) {
            fclose(f);
            return 1;
        }
    }
    return 0;
}

static int ensure(sug_table *t, const char *const *dirs, int ndirs, const char *sub, const char *name, sug_kind kind) {
    if (t->loaded) return t->loaded;
    char path[4608];
    if (!find_table(dirs, ndirs, sub, name, path, sizeof path)) {
        t->loaded = -1;
        return -1;
    }
    int rc = kind == SK_HANJA ? load_hanja(path) : load_records(path, kind, t);
    t->loaded = rc > 0 ? 1 : -1;
    return rc;
}

/* Binary search over keys, which every table holds sorted by key -- hanja/
 * by syllable, krdict/ and idioms/ by ko, all in UTF-8 byte order because
 * that is what the converters sorted with. 34,143 records rules out a scan. */
static int lower_bound(const sug_table *t, const char *key) {
    int lo = 0, hi = t->n;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (strcmp(t->v[mid].key, key) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static int list_slot(void) {
    if (g_list.n >= SUG_MAX) return -1;
    if (g_list.n >= g_list.cap) {
        int cap = g_list.cap ? g_list.cap * 2 : 32;
        if (cap > SUG_MAX) cap = SUG_MAX;
        sug_item *v = realloc(g_list.v, (size_t)cap * sizeof *v);
        if (!v) return -1;
        g_list.v = v;
        g_list.cap = cap;
    }
    return g_list.n;
}

/* consumed is the span of the lookup string this candidate covers: the whole
 * string for an exact hit, the matched prefix for a prefix hit. */
static int push(sug_kind kind, const char *text, const char *detail, int consumed) {
    int i = list_slot();
    if (i < 0) return 0;
    sug_item *it = &g_list.v[i];
    it->kind = kind;
    it->consumed = consumed;
    snprintf(it->text, sizeof it->text, "%s", text ? text : "");
    snprintf(it->detail, sizeof it->detail, "%s", detail ? detail : "");
    g_list.n++;
    return 1;
}

static void list_reset(void) { g_list.n = 0; /* the buffer is reused; nothing to free */ }

/* Hangul syllables and the Jamo block are all >= 0x80 in UTF-8, and a
 * three-byte syllable has exactly one lead byte. Count UTF-8 sequences rather
 * than bytes: counting the high bytes of a single syllable gives 3, not 1,
 * which would open every gate for every syllable. */
static int syllables(const char *s) {
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x80) continue;
        n++;
        if ((*p & 0xE0) == 0xC0) p++; /* 2-byte: one continuation */
        else if ((*p & 0xF0) == 0xE0) p += 2; /* 3-byte: two continuations */
        else if ((*p & 0xF8) == 0xF0) p += 3; /* 4-byte: three */
    }
    return n;
}

static int push_matches(const sug_table *t, const char *key, sug_kind kind, int consumed) {
    if (t->loaded <= 0) return 0;
    int added = 0;
    for (int i = lower_bound(t, key); i < t->n && !strcmp(t->v[i].key, key); i++)
        added += push(kind, t->v[i].text, t->v[i].detail, consumed);
    return added;
}

static int count_matches(const sug_table *t, const char *key) {
    if (t->loaded <= 0) return 0;
    int n = 0;
    for (int i = lower_bound(t, key); i < t->n && !strcmp(t->v[i].key, key); i++) n++;
    return n;
}

int hunmin_suggest_count(hunmin_ctx *ctx, const char *hangul) {
    list_reset();
    /* ctx selects the data dirs (ctx->data_dir when set) and a NULL one is a
     * miss rather than a lookup: a frontend that has torn its context down
     * should see no candidates, not a list served from the cache. The tables
     * themselves stay process-wide and are loaded on first use. */
    if (!ctx || !hangul || !*hangul) return 0;

    const char *const *dirs = NULL;
    int n = hm_data_dirs(ctx, &dirs);
    if (n <= 0) return 0;

    /* Idioms first: a four-character idiom carries a meaning and should not be
     * buried under syllable candidates. The idiom table alone is gated on
     * length; krdict is not, because it holds 527 one-character entries that
     * are real words (壽 "a long life", 手 "a game of go" for 수). */
    const int consumed = (int)strlen(hangul);
    if (syllables(hangul) >= 4 && ensure(&g_idiom, dirs, n, "idioms", "idioms", SK_IDIOM) > 0)
        push_matches(&g_idiom, hangul, SK_IDIOM, consumed);
    if (ensure(&g_word, dirs, n, "krdict", "krdict", SK_WORD) > 0)
        push_matches(&g_word, hangul, SK_WORD, consumed);
    if (ensure(&g_hanja, dirs, n, "hanja", "hanja", SK_HANJA) > 0)
        push_matches(&g_hanja, hangul, SK_HANJA, consumed);
    return g_list.n;
}

const char *hunmin_suggest_text(hunmin_ctx *ctx, int i) {
    if (!ctx) return "";
    return (g_list.v && i >= 0 && i < g_list.n) ? g_list.v[i].text : "";
}

const char *hunmin_suggest_detail(hunmin_ctx *ctx, int i) {
    if (!ctx) return "";
    return (g_list.v && i >= 0 && i < g_list.n) ? g_list.v[i].detail : "";
}

const char *hunmin_suggest_kind(hunmin_ctx *ctx, int i) {
    if (!ctx) return "";
    if (!g_list.v || i < 0 || i >= g_list.n) return "";
    switch (g_list.v[i].kind) {
    case SK_HANJA: return "hanja";
    case SK_WORD: return "word";
    case SK_IDIOM: return "idiom";
    case SK_HANGUL: return "hangul";
    default: return "";
    }
}
/* --- Prefix conversion (FE21, issue #301) ---
 *
 * The exact lookup above needs the whole buffer to be a key. Most typed words
 * are not (measured: 22% of corpus tokens hit exactly, 0.3% of forms --
 * docs/OPTIONS-MEASURED.md §HPX-3), so a prefix lookup offers the longest
 * dictionary match instead, and the caller keeps the rest composing.
 *
 * The session is the string the conversion started from and the match length
 * currently shown. Step moves that length one dictionary match shorter or
 * longer; cancel forgets the session. Candidate 0 of every fill is the round's
 * buffer as Hangul, so "keep what I typed" is one selection rather than
 * closing the window.
 *
 * Serial, like the rest of this file: one process-wide list and session.
 */

static struct {
    char *buf; /* the conversion's input, kept for stepping back up */
    int len;   /* bytes of buf the current match covers */
    int active;
} g_session;

static void session_clear(void) {
    free(g_session.buf);
    memset(&g_session, 0, sizeof g_session);
}

/* Length of the UTF-8 sequence starting at s[len], or 1 for a byte that is not
 * a lead byte (malformed input is walked byte by byte, never past the end). */
static int utf8_step(const char *s, int len) {
    const unsigned char c = (unsigned char)s[len];
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static int prev_boundary(const char *s, int len) {
    if (len <= 0) return 0;
    len--;
    while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;
    return len;
}

/* -1 at the end of the string. */
static int next_boundary(const char *s, int len) {
    const int n = (int)strlen(s);
    if (len >= n) return -1;
    const int step = utf8_step(s, len);
    return len + step <= n ? len + step : -1;
}

/* Candidates at exactly len bytes of the session buffer, counted without
 * filling the list. The buffer is NUL-terminated at len in place: it is this
 * file's own copy, and the byte is restored before returning. */
static int count_at(int len) {
    char *buf = g_session.buf;
    const char saved = buf[len];
    buf[len] = 0;
    int n = 0;
    if (syllables(buf) >= 4) n += count_matches(&g_idiom, buf);
    n += count_matches(&g_word, buf);
    n += count_matches(&g_hanja, buf);
    buf[len] = saved;
    return n;
}

static int fill_at(int len) {
    char *buf = g_session.buf;
    const char saved = buf[len];
    buf[len] = 0;
    list_reset();
    if (syllables(buf) >= 4) push_matches(&g_idiom, buf, SK_IDIOM, len);
    push_matches(&g_word, buf, SK_WORD, len);
    push_matches(&g_hanja, buf, SK_HANJA, len);
    buf[len] = saved;
    if (g_list.n == 0) return 0;

    /* Candidate 0 is the round's buffer as Hangul. Its span is the whole
     * buffer, not the match, because choosing it keeps the text as typed. */
    if (list_slot() >= 0) {
        memmove(&g_list.v[1], &g_list.v[0], (size_t)g_list.n * sizeof *g_list.v);
        sug_item *it = &g_list.v[0];
        it->kind = SK_HANGUL;
        it->consumed = (int)strlen(g_session.buf);
        snprintf(it->text, sizeof it->text, "%s", g_session.buf);
        it->detail[0] = 0;
        g_list.n++;
    }
    return g_list.n;
}

static int longest_at_or_below(int len) {
    for (; len > 0; len = prev_boundary(g_session.buf, len))
        if (count_at(len)) return len;
    return 0;
}

int hunmin_suggest_prefix(hunmin_ctx *ctx, const char *hangul) {
    list_reset();
    if (!ctx || !hangul || !*hangul) {
        session_clear();
        return 0;
    }
    const char *const *dirs = NULL;
    const int n = hm_data_dirs(ctx, &dirs);
    if (n <= 0) {
        session_clear();
        return 0;
    }
    ensure(&g_word, dirs, n, "krdict", "krdict", SK_WORD);
    ensure(&g_hanja, dirs, n, "hanja", "hanja", SK_HANJA);
    /* The anchor is never longer than the buffer, so the idiom gate can only
     * open when the buffer itself reaches four syllables. */
    if (syllables(hangul) >= 4) ensure(&g_idiom, dirs, n, "idioms", "idioms", SK_IDIOM);

    session_clear();
    g_session.buf = dupn(hangul);
    if (!g_session.buf) return 0;
    g_session.active = 1;

    const int len = longest_at_or_below((int)strlen(hangul));
    if (len == 0) {
        session_clear();
        return 0;
    }
    g_session.len = len;
    return fill_at(len);
}

int hunmin_suggest_step(hunmin_ctx *ctx, int delta) {
    if (!ctx || !g_session.active || delta == 0) return g_list.n;
    const int full = (int)strlen(g_session.buf);
    int len = g_session.len;
    for (;;) {
        len = delta < 0 ? prev_boundary(g_session.buf, len) : next_boundary(g_session.buf, len);
        if (len <= 0 || len > full) return g_list.n; /* no such match: unchanged */
        if (count_at(len)) {
            g_session.len = len;
            return fill_at(len);
        }
    }
}

int hunmin_suggest_cancel(hunmin_ctx *ctx) {
    if (!ctx) return 0;
    session_clear();
    list_reset();
    return 0;
}

int hunmin_suggest_consumed(hunmin_ctx *ctx, int i) {
    if (!ctx || !g_list.v || i < 0 || i >= g_list.n) return 0;
    return g_list.v[i].consumed;
}

/* --- FE21 conversion session (issues #301, #303) ---
 *
 * The frontend-neutral half of a partial conversion: which round is being
 * shown, the converted prefixes accumulated so far, and the uncovered
 * remainder. The frontends render and route keys; this decides the split so
 * the four of them cannot disagree about it.
 *
 * The session drives the same process-wide suggest list as the API above
 * (select calls hunmin_suggest_prefix on the remainder), so it is serial in
 * the same way. Strings it returns are owned by the session. */

struct hunmin_conversion {
    hunmin_ctx *ctx;
    char *accepted;  /* converted prefixes, owned */
    char *remaining; /* the current round's uncovered Hangul, owned */
    char *display;   /* cached accepted+remaining or the finished text, owned */
    int active;      /* at least one selection was made */
};

/* Replace c->display with a+b (either may be NULL/empty). */
static int conversion_set_display(hunmin_conversion *c, const char *a, const char *b) {
    const size_t na = a ? strlen(a) : 0;
    const size_t nb = b ? strlen(b) : 0;
    char *p = malloc(na + nb + 1);
    if (!p) return 0;
    if (na) memcpy(p, a, na);
    if (nb) memcpy(p + na, b, nb);
    p[na + nb] = 0;
    free(c->display);
    c->display = p;
    return 1;
}

/* End an active session keeping what is shown: cache the display, drop the
 * halves, and empty the suggest list (the window closes with it). */
static void conversion_finish_active(hunmin_conversion *c) {
    conversion_set_display(c, c->accepted, c->remaining);
    free(c->accepted);
    c->accepted = NULL;
    free(c->remaining);
    c->remaining = NULL;
    c->active = 0;
    if (c->ctx) hunmin_suggest_cancel(c->ctx);
}

hunmin_conversion *hunmin_conversion_new(hunmin_ctx *ctx) {
    if (!ctx) return NULL;
    hunmin_conversion *c = calloc(1, sizeof *c);
    if (c) c->ctx = ctx;
    return c;
}

void hunmin_conversion_free(hunmin_conversion *conv) {
    if (!conv) return;
    free(conv->accepted);
    free(conv->remaining);
    free(conv->display);
    free(conv);
}

int hunmin_conversion_begin(hunmin_conversion *conv, const char *buffer) {
    if (!conv) return 0;
    free(conv->accepted);
    conv->accepted = NULL;
    free(conv->remaining);
    conv->remaining = NULL;
    free(conv->display);
    conv->display = NULL;
    conv->active = 0;
    if (!buffer || !*buffer) {
        if (conv->ctx) hunmin_suggest_cancel(conv->ctx);
        return 0;
    }
    char *round = dupn(buffer);
    if (!round) return 0;
    const int n = hunmin_suggest_prefix(conv->ctx, buffer);
    if (n <= 0) {
        free(round);
        return 0;
    }
    conv->remaining = round;
    return n;
}

int hunmin_conversion_select(hunmin_conversion *conv, const char *text, int consumed) {
    if (!conv || !text || !*text) return -1;
    if (!conv->remaining || !*conv->remaining) return -1; /* no round open */

    const size_t full = strlen(conv->remaining);
    size_t cut = consumed > 0 ? (size_t)consumed : 0;
    if (cut > full) cut = full;
    char *rest = dupn(conv->remaining + cut);
    if (!rest) return -1;
    const size_t al = conv->accepted ? strlen(conv->accepted) : 0;
    const size_t tl = strlen(text);
    char *acc = malloc(al + tl + 1);
    if (!acc) {
        free(rest);
        return -1;
    }
    if (al) memcpy(acc, conv->accepted, al);
    memcpy(acc + al, text, tl + 1);
    free(conv->accepted);
    conv->accepted = acc;
    free(conv->remaining);
    conv->remaining = rest;
    conv->active = 1;

    if (!*rest) {
        conversion_finish_active(conv);
        return 0;
    }
    const int n = hunmin_suggest_prefix(conv->ctx, rest);
    if (n <= 0) {
        conversion_finish_active(conv);
        return 0;
    }
    conversion_set_display(conv, conv->accepted, conv->remaining);
    return n;
}

const char *hunmin_conversion_finish(hunmin_conversion *conv) {
    if (!conv) return NULL;
    if (!conv->active) {
        free(conv->display);
        conv->display = NULL;
        if (conv->ctx) hunmin_suggest_cancel(conv->ctx);
        return NULL;
    }
    conversion_finish_active(conv);
    return conv->display ? conv->display : "";
}

void hunmin_conversion_cancel(hunmin_conversion *conv) {
    if (!conv) return;
    free(conv->accepted);
    conv->accepted = NULL;
    free(conv->remaining);
    conv->remaining = NULL;
    free(conv->display);
    conv->display = NULL;
    conv->active = 0;
    if (conv->ctx) hunmin_suggest_cancel(conv->ctx);
}

int hunmin_conversion_active(const hunmin_conversion *conv) {
    return conv ? conv->active : 0;
}

const char *hunmin_conversion_display(const hunmin_conversion *conv) {
    return (conv && conv->display) ? conv->display : "";
}

const char *hunmin_conversion_round(const hunmin_conversion *conv) {
    return (conv && conv->remaining) ? conv->remaining : "";
}

/* --- Reverse lookup (FE22, issue #389) ---
 *
 * A selected Hanja string (one character or a word) becomes its Hangul
 * readings. The forward tables are scanned by `text` rather than inverted at
 * load time: a key press is rare and the three tables are process-wide, and a
 * scan preserves each table's own order without a second allocation or sort
 * tie-break. Sources are consulted in candidate-table order (hanja, krdict,
 * idioms); a reading already in the list is kept once, with its first gloss.
 *
 * krdict carries affix notation in the Hangul key ("-가", "수-"), which is a
 * morphological tag, not part of the text a replacement inserts. The marker is
 * trimmed before the reading is offered, so 手's `-수` and `수` collapse to 수
 * and the candidate is always valid Hangul text. */
static int reverse_matches(const sug_table *t, const char *hanja, sug_kind kind, int consumed) {
    if (t->loaded <= 0) return 0;
    int added = 0;
    for (int i = 0; i < t->n; i++) {
        if (strcmp(t->v[i].text, hanja) != 0) continue;
        const char *key = t->v[i].key;
        while (*key == '-') key++;
        size_t len = strlen(key);
        while (len > 0 && key[len - 1] == '-') len--;
        if (len == 0 || len >= 64) continue;
        char reading[64];
        memcpy(reading, key, len);
        reading[len] = 0;
        int dup = 0;
        for (int j = 0; j < g_list.n; j++) {
            if (strcmp(g_list.v[j].text, reading) == 0) {
                /* A Hanja reading may have an empty gloss while a krdict sense
                 * has a meaning; keep the better detail without reordering. */
                if (g_list.v[j].detail[0] == 0 && t->v[i].detail && t->v[i].detail[0])
                    snprintf(g_list.v[j].detail, sizeof g_list.v[j].detail, "%s", t->v[i].detail);
                dup = 1;
                break;
            }
        }
        if (!dup) added += push(kind, reading, t->v[i].detail, consumed);
    }
    return added;
}

hunmin_suggest_state *hunmin_suggest_state_save(hunmin_ctx *ctx) {
    if (!ctx) return NULL;
    hunmin_suggest_state *st = (hunmin_suggest_state *)calloc(1, sizeof *st);
    if (!st) return NULL;
    if (g_list.n > 0 && g_list.v) {
        st->items = (sug_item *)malloc((size_t)g_list.n * sizeof *st->items);
        if (!st->items) {
            free(st);
            return NULL;
        }
        memcpy(st->items, g_list.v, (size_t)g_list.n * sizeof *st->items);
        st->n = g_list.n;
    }
    if (g_session.buf) {
        st->session_buf = dupn(g_session.buf);
        if (!st->session_buf) {
            free(st->items);
            free(st);
            return NULL;
        }
        st->session_len = g_session.len;
        st->session_active = g_session.active;
    }
    return st;
}

int hunmin_suggest_state_restore(hunmin_ctx *ctx, const hunmin_suggest_state *state) {
    if (!ctx || !state) return 0;
    free(g_list.v);
    g_list.v = NULL;
    g_list.n = 0;
    g_list.cap = 0;
    if (state->n > 0 && state->items) {
        g_list.v = (sug_item *)malloc((size_t)state->n * sizeof *g_list.v);
        if (!g_list.v) return 0;
        memcpy(g_list.v, state->items, (size_t)state->n * sizeof *g_list.v);
        g_list.n = state->n;
        g_list.cap = state->n;
    }
    free(g_session.buf);
    memset(&g_session, 0, sizeof g_session);
    if (state->session_buf) {
        g_session.buf = dupn(state->session_buf);
        if (!g_session.buf) return 0;
        g_session.len = state->session_len;
        g_session.active = state->session_active;
    }
    return 1;
}

void hunmin_suggest_state_free(hunmin_suggest_state *state) {
    if (!state) return;
    free(state->items);
    free(state->session_buf);
    free(state);
}

int hunmin_suggest_reverse(hunmin_ctx *ctx, const char *hanja) {
    session_clear();
    list_reset();
    if (!ctx || !hanja || !*hanja) return 0;
    const char *const *dirs = NULL;
    const int n = hm_data_dirs(ctx, &dirs);
    if (n <= 0) return 0;
    ensure(&g_hanja, dirs, n, "hanja", "hanja", SK_HANJA);
    ensure(&g_word, dirs, n, "krdict", "krdict", SK_WORD);
    ensure(&g_idiom, dirs, n, "idioms", "idioms", SK_IDIOM);
    const int consumed = (int)strlen(hanja);
    reverse_matches(&g_hanja, hanja, SK_HANJA, consumed);
    reverse_matches(&g_word, hanja, SK_WORD, consumed);
    reverse_matches(&g_idiom, hanja, SK_IDIOM, consumed);
    return g_list.n;
}
