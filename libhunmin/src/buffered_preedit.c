/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * buffered_preedit.c - the shared buffered/syllable preedit object, one level above
 * hunmin_ic (issue #128, docs/DESIGN-FRONTEND.md Part A §5).
 *
 * Why it exists: TSF, fcitx5 and Android each grew their own word buffer and
 * their own answer to "when is a word finished" - TSF drained its wordbuf_ on
 * a declined key, an edit key, a chord and a mode toggle; fcitx5 committed
 * per syllable and flushed at a decline; Android mirrored TSF's wordbuf in
 * Kotlin. Three copies of one rule drift, and the drift is visible as a key
 * that composes on one frontend and passes through on another. So the rule is
 * here, once, and a frontend only maps a physical key to (base, shift) and
 * renders what it is handed.
 *
 * What it does NOT do: it does not compose. Every syllable, tier, Caps Lock
 * and 전처리수식 decision is still the engine's. This object decides only when
 * the engine's destructive commit read is drained, and how much of it is
 * delivered for one key.
 *
 * Both commit modes are the same text, by construction: buffered mode appends
 * the same strings syllable mode would have delivered and hands them over at
 * the boundary instead, in order. A difference between the two would be a bug
 * in this file, which is what the tier-A tests assert.
 */
#include "hunmin_internal.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/* ReqMode9's threshold (docs/SPEC-MODES.md §ReqMode9, ruled 2026-11-01): three KEY INPUTS, the
 * unit the maintainer named the same day -- not characters, not syllables. Lives at
 * file scope because two readers share it: judge_boundary() decides with it, and
 * judged_display() may not show a judgement the guard would refuse. */
#define JUDGE_MIN_KEYS 3

/* ---------------------------------------------------------------- buffers */

static bool reserve(char **buf, size_t *cap, size_t need) {
    if (need <= *cap) return true;
    size_t n = *cap ? *cap : 64;
    while (n < need) n *= 2;
    char *p = realloc(*buf, n);
    if (!p) return false;
    *buf = p;
    *cap = n;
    return true;
}

static void word_states_truncate(hunmin_buffered_preedit *l, size_t cut) {
    while (l->nstates && l->states[l->nstates - 1].start >= cut) l->nstates--;
    if (l->nstates && l->states[l->nstates - 1].end > cut) l->nstates--;
}

static void word_clear(hunmin_buffered_preedit *l) {
    l->wordlen = 0;
    l->nstates = 0;
    if (l->word) l->word[0] = 0;
}

/* Append to the buffered word. An allocation failure drops the text rather
 * than half-inserting it; the word is a display/commit buffer, and a truncated
 * word would commit a wrong syllable. */
static bool word_append(hunmin_buffered_preedit *l, const char *s) {
    if (!s || !*s) return false;
    size_t n = strlen(s);
    if (!reserve(&l->word, &l->wordcap, l->wordlen + n + 1)) return false;
    memcpy(l->word + l->wordlen, s, n + 1);
    l->wordlen += n;
    return true;
}

/* Append a commit string and remember the engine state that rendered its first
 * Hangul syllable (offset/length within `s`). Literal commits record a zero
 * engine state so every committed span also carries its key-log position for
 * delivery checkpoints. */
static void word_append_with_state(hunmin_buffered_preedit *l, const char *s, const hm_buf_t *state, size_t off, size_t len) {
    if (!s || !*s) return;
    const size_t old = l->wordlen;
    if (!word_append(l, s)) return;
    word_states_truncate(l, old); /* a stale record beyond the new tail cannot survive */
    if (!len || off + len > strlen(s)) len = strlen(s) > off ? strlen(s) - off : 0;
    if (!len) return;
    if (l->nstates == l->statecap) {
        size_t cap = l->statecap ? l->statecap * 2 : 16;
        word_comp_state *p = realloc(l->states, cap * sizeof *p);
        if (!p) return;
        l->states = p;
        l->statecap = cap;
    }
    l->states[l->nstates].start = old + off;
    l->states[l->nstates].end = old + off + len;
    l->states[l->nstates].key_index = hm_cand_key_count_now(l);
    if (state) l->states[l->nstates].b = *state;
    else memset(&l->states[l->nstates].b, 0, sizeof l->states[l->nstates].b);
    l->nstates++;
}

static void keys_clear(hunmin_buffered_preedit *l) { l->keylen = 0; }

/* ---------------------------------------------- FE18 snapshot stack (#509) */
/* docs/DESIGN-BACKSPACE-SNAPSHOT.md §2/§3. One fixed-size POD record per
 * restorable key frame; word/state/key/prefix bytes are append-only and never
 * duplicated. Storage is lazy and capped by both the entry and byte limits. */
#define SNAPSHOT_MAX_ENTRIES 512u
#define SNAPSHOT_MAX_BYTES (96u * 1024u)
#define SNAPSHOT_ARRAY_HEADER_BYTES 32u

typedef char hm_snapshot_fits_cap[
    (sizeof(hm_snapshot) * 1u <= SNAPSHOT_MAX_BYTES - SNAPSHOT_ARRAY_HEADER_BYTES) ? 1 : -1];

static size_t snapshot_effective_max(void) {
    size_t by_bytes = (SNAPSHOT_MAX_BYTES - SNAPSHOT_ARRAY_HEADER_BYTES) / sizeof(hm_snapshot);
    if (by_bytes < 1) by_bytes = 1;
    return by_bytes < SNAPSHOT_MAX_ENTRIES ? by_bytes : SNAPSHOT_MAX_ENTRIES;
}

static void snapshot_capture(const hunmin_buffered_preedit *l, hm_snapshot *r) {
    memset(r, 0, sizeof *r);
    if (l->ic) {
        r->b = l->ic->b;
        r->T = l->ic->T;
    }
    r->wordlen = l->wordlen;
    r->nstates = l->nstates;
    r->keylen = l->keylen;
    r->keys_unreliable = l->keys_unreliable;
    r->judged = l->judged;
    r->judge_run = l->judge_run;
    r->judge_verdict = l->judge_verdict;
    r->judge_shown = l->judge_shown;
    r->judge_epoch = l->judge_epoch;
    hm_cand_save_snapshot_state(l, &r->cand_nwkeys, &r->cand_keys_bad,
                                &r->cand_prefix_len, &r->cand_prefix_valid);
}

void hm_layer_history_clear(hunmin_buffered_preedit *l) {
    if (!l) return;
    l->nsnaplen = 0;
    l->history_lost = false;
}

static bool snapshot_ensure_cap(hunmin_buffered_preedit *l, size_t need) {
    const size_t max = snapshot_effective_max();
    if (need > max) need = max;
    if (need <= l->snapcap) return true;
    size_t cap = l->snapcap ? l->snapcap : 1;
    while (cap < need) cap *= 2;
    if (cap > max) cap = max;
    hm_snapshot *p = realloc(l->snaps, cap * sizeof *p);
    if (!p) {
        l->history_lost = true;
        return false;
    }
    l->snaps = p;
    l->snapcap = cap;
    return true;
}

static bool snapshot_push_record(hunmin_buffered_preedit *l, const hm_snapshot *r) {
    const size_t max = snapshot_effective_max();
    if (l->nsnaplen >= max) {
        if (l->nsnaplen > 1 && l->snaps)
            memmove(l->snaps, l->snaps + 1, (l->nsnaplen - 1) * sizeof *l->snaps);
        l->nsnaplen = max ? max - 1 : 0;
        l->history_lost = true;
    }
    if (!snapshot_ensure_cap(l, l->nsnaplen + 1)) return false;
    l->snaps[l->nsnaplen++] = *r;
    return true;
}

static bool snapshot_prepend_record(hunmin_buffered_preedit *l, const hm_snapshot *r) {
    const size_t max = snapshot_effective_max();
    if (l->nsnaplen >= max) {
        /* Drop the newest retained frame rather than exceed the cap. */
        l->nsnaplen = max ? max - 1 : 0;
        l->history_lost = true;
    }
    if (!snapshot_ensure_cap(l, l->nsnaplen + 1)) return false;
    if (l->nsnaplen && l->snaps)
        memmove(l->snaps + 1, l->snaps, l->nsnaplen * sizeof *l->snaps);
    l->snaps[0] = *r;
    l->nsnaplen++;
    return true;
}

static void snapshot_restore_record(hunmin_buffered_preedit *l, const hm_snapshot *r) {
    if (l->ic) hm_ic_restore_composition(l->ic, &r->b, r->T);
    if (r->wordlen <= l->wordlen) {
        l->wordlen = r->wordlen;
    }
    if (l->word) l->word[l->wordlen] = 0;
    if (r->nstates <= l->nstates) l->nstates = r->nstates;
    if (r->keylen <= l->keylen) l->keylen = r->keylen;
    l->keys_unreliable = r->keys_unreliable;
    l->judged = r->judged;
    if (r->judge_epoch == l->judge_epoch) {
        l->judge_run = r->judge_run;
        l->judge_verdict = r->judge_verdict;
        l->judge_shown = r->judge_shown;
    } else {
        l->judge_run = 0;
        l->judge_verdict = -1;
        l->judge_shown = 0;
    }
    hm_cand_restore_snapshot_state(l, r->cand_nwkeys, r->cand_keys_bad,
                                   r->cand_prefix_len, r->cand_prefix_valid);
}

static bool layer_has_held_text(const hunmin_buffered_preedit *l) {
    if (!l) return false;
    if (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->wordlen) return true;
    const char *pre = l->ic ? hunmin_ic_preedit(l->ic) : "";
    return pre && *pre;
}

/* Fixed-prefix post-delivery baseline: no held composition, prefix frozen,
 * raw key log cleared, pending judgement none, display epoch current. */
static void snapshot_make_baseline(const hunmin_buffered_preedit *l, hm_snapshot *r,
                                   size_t baseline_wkeys) {
    memset(r, 0, sizeof *r);
    r->judged = -1;
    r->judge_run = l->judge_run;
    r->judge_verdict = l->judge_verdict;
    r->judge_shown = l->judge_shown;
    r->judge_epoch = l->judge_epoch;
    hm_cand_save_snapshot_state(l, &r->cand_nwkeys, &r->cand_keys_bad,
                                &r->cand_prefix_len, &r->cand_prefix_valid);
    if (baseline_wkeys < r->cand_nwkeys) r->cand_nwkeys = baseline_wkeys;
    r->cand_keys_bad = false;
}

/* Rebase retained pre-flush word frames over the flushed fixed prefix. Called
 * before word_flush_half moves/truncates `word`/`states`. */
static void snapshot_rebase_word_flush(hunmin_buffered_preedit *l, size_t half,
                                       size_t baseline_wkeys) {
    if (!l || !l->nsnaplen || !l->snaps) return;
    size_t keep = 0;
    for (size_t i = 0; i < l->nsnaplen; i++) {
        hm_snapshot r = l->snaps[i];
        if (r.wordlen <= half) continue;
        size_t new_ns = 0;
        for (size_t j = 0; j < r.nstates && j < l->nstates; j++)
            if (l->states[j].start >= half) new_ns++;
        r.wordlen -= half;
        r.nstates = new_ns;
        memset(&r.b, 0, sizeof r.b);
        r.T = 0;
        r.keylen = 0;
        r.keys_unreliable = false;
        r.judged = -1;
        r.judge_run = 0;
        r.judge_verdict = -1;
        r.judge_shown = 0;
        r.judge_epoch = l->judge_epoch;
        if (r.cand_nwkeys < baseline_wkeys) r.cand_nwkeys = baseline_wkeys;
        r.cand_prefix_len = 0;
        r.cand_prefix_valid = -1;
        l->snaps[keep++] = r;
    }
    l->nsnaplen = keep;
}

static void snapshot_fix_prefix_after_delivery(hunmin_buffered_preedit *l) {
    if (!l || !l->snaps) return;
    size_t nw = 0, pl = 0;
    bool kb = false;
    int pv = -1;
    hm_cand_save_snapshot_state(l, &nw, &kb, &pl, &pv);
    (void)nw; (void)kb;
    for (size_t i = 0; i < l->nsnaplen; i++) {
        l->snaps[i].cand_prefix_len = pl;
        l->snaps[i].cand_prefix_valid = pv;
        l->snaps[i].cand_keys_bad = false;
    }
}

/* DESIGN-CANDIDATE-MODEL §11.1: when a Backspace leaves the whole composing
 * word empty, clear every bit of word state for a fresh start in the same key
 * event (judged/display run and candidate prefix/key log included). */
static bool word_layer_is_empty(const hunmin_buffered_preedit *l) {
    if (!hm_cand_prefix_empty(l)) return false;
    if (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->wordlen) return false;
    const char *pre = l->ic ? hunmin_ic_preedit(l->ic) : "";
    return !pre || !*pre;
}

static void clear_empty_word_state(hunmin_buffered_preedit *l) {
    word_clear(l);
    keys_clear(l);
    l->keys_unreliable = false;
    l->judged = -1;
    l->judge_run = 0;
    l->judge_verdict = -1;
    l->judge_shown = 0;
    if (l->latin_out) l->latin_out[0] = 0;
    if (l->hangul_out) l->hangul_out[0] = 0;
    if (l->judged_out) l->judged_out[0] = 0;
    hm_layer_history_clear(l);
    hm_cand_on_delete_all(l);
}

/* Internal helpers for candidate.c (choose clears the judged layer state the
 * same way a boundary does). */
void hm_layer_word_clear(hunmin_buffered_preedit *l) {
    word_clear(l);
    keys_clear(l);
}

/* Drop the last code point of the buffered word (FE18). UTF-8 aware, so
 * deleting a syllable never leaves half of its bytes behind. */
/* Decode the code point ending at `end`, returning its start offset. */
static size_t word_prev_cp(const char *s, size_t end, uint32_t *cp) {
    if (!end) return 0;
    size_t i = end - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xc0) == 0x80) i--;
    unsigned char c = (unsigned char)s[i];
    size_t n = end - i;
    uint32_t v;
    if (c < 0x80) { v = c; n = 1; }
    else if (n == 2) v = c & 0x1f;
    else if (n == 3) v = c & 0x0f;
    else v = c & 0x07;
    for (size_t k = 1; k < n && i + k < end; k++) v = (v << 6) | ((unsigned char)s[i + k] & 0x3f);
    *cp = v;
    return i;
}

static bool cp_is_cho(uint32_t c) {
    return (c >= 0x1100 && c <= 0x115f) || (c >= 0xa960 && c <= 0xa97c);
}
static bool cp_is_jung(uint32_t c) {
    return (c >= 0x1161 && c <= 0x11a7) || (c >= 0xd7b0 && c <= 0xd7c6);
}
static bool cp_is_jong(uint32_t c) {
    return (c >= 0x11a8 && c <= 0x11ff) || (c >= 0xd7cb && c <= 0xd7fb);
}

/* FE18 one BackSpace is one character the frontend shows: a modern precomposed
 * syllable or its conjoining jamo group (issue #239). The engine emits the
 * jamo group, so popping one code point would delete only the final jamo. */
/* End offset of one frontend-visible character at `i`: a modern precomposed
 * syllable, a full conjoining jamo group (issue #239), or one non-Hangul /
 * compatibility character. */
static size_t word_char_end(const char *s, size_t len, size_t i) {
    uint32_t c1 = 0, c2 = 0, c3 = 0;
    unsigned char b = (unsigned char)s[i];
    size_t n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 0xe ? 3 : 4;
    if (i + n > len) return len;
    c1 = b < 0x80 ? b : (b & (0x7f >> n));
    for (size_t k = 1; k < n; k++) c1 = (c1 << 6) | ((unsigned char)s[i + k] & 0x3f);
    size_t j = i + n;
    if (!cp_is_cho(c1)) return j;
    if (j >= len) return j;
    unsigned char b2 = (unsigned char)s[j];
    size_t n2 = b2 < 0x80 ? 1 : (b2 >> 5) == 6 ? 2 : (b2 >> 4) == 0xe ? 3 : 4;
    if (j + n2 > len) return j;
    c2 = b2 < 0x80 ? b2 : (b2 & (0x7f >> n2));
    for (size_t k = 1; k < n2; k++) c2 = (c2 << 6) | ((unsigned char)s[j + k] & 0x3f);
    if (!cp_is_jung(c2)) return j;
    j += n2;
    if (j >= len) return j;
    unsigned char b3 = (unsigned char)s[j];
    size_t n3 = b3 < 0x80 ? 1 : (b3 >> 5) == 6 ? 2 : (b3 >> 4) == 0xe ? 3 : 4;
    if (j + n3 > len) return j;
    c3 = b3 < 0x80 ? b3 : (b3 & (0x7f >> n3));
    for (size_t k = 1; k < n3; k++) c3 = (c3 << 6) | ((unsigned char)s[j + k] & 0x3f);
    if (!cp_is_jong(c3)) return j;
    return j + n3;
}

/* Byte offset where the last frontend-visible character of `word` begins. */
static size_t word_last_char_cut(const hunmin_buffered_preedit *l) {
    if (!l->word || !l->wordlen) return 0;
    size_t end = l->wordlen;
    uint32_t c1 = 0, c2 = 0, c3 = 0;
    size_t p1 = word_prev_cp(l->word, end, &c1);
    size_t cut = p1;
    if (cp_is_jong(c1)) {
        size_t p2 = word_prev_cp(l->word, p1, &c2);
        if (cp_is_jung(c2)) {
            size_t p3 = word_prev_cp(l->word, p2, &c3);
            if (cp_is_cho(c3)) cut = p3;
        } else if (c2 == 0x1160) {
            size_t p3 = word_prev_cp(l->word, p2, &c3);
            if (c3 == 0x115f) cut = p3;
        }
    } else if (cp_is_jung(c1)) {
        size_t p2 = word_prev_cp(l->word, p1, &c2);
        if (cp_is_cho(c2) || c2 == 0x115f) cut = p2;
    } else if (c1 == 0x1160 || c1 == 0x115f) {
        /* a lone filler from an unfinished commit: remove the pair/one */
        if (c1 == 0x1160) {
            size_t p2 = word_prev_cp(l->word, p1, &c2);
            if (c2 == 0x115f) cut = p2;
        }
    }
    return cut;
}

static bool word_pop_char(hunmin_buffered_preedit *l) {
    if (!l->word || !l->wordlen) return false;
    size_t cut = word_last_char_cut(l);
    l->wordlen = cut;
    l->word[cut] = 0;
    word_states_truncate(l, cut);
    return true;
}

/* FE18 (docs/SPEC-FRONTEND.md#§FE18). The engine declines a BackSpace once its
 * own syllable buffer is empty -- it knows nothing of the syllables this layer
 * holds. In buffered mode those earlier syllables belong to the SAME composing
 * word, so the layer deletes the last of them and keeps the word composing
 * instead of treating the declined key as a boundary (which committed the word
 * and handed the key to the client). In syllable mode there is nothing to do:
 * those syllables are already in the client, whose own delete the key reaches. */
static bool backspace_deletes_word(hunmin_buffered_preedit *l, uint32_t base) {
    if (base != 0x08) return false;
    if (l->commit_policy != HUNMIN_COMMIT_AT_BOUNDARY) return false;
    if (!word_pop_char(l)) return false;
    l->keys_unreliable = true;
    return true;
}

static bool keys_reserve(hunmin_buffered_preedit *l, size_t want) {
    size_t cap = l->keycap ? l->keycap : 32;
    while (cap < want) cap *= 2;
    if (cap == l->keycap) return true;
    uint32_t *p = realloc(l->keys, cap * sizeof *p);
    if (!p) return false;
    l->keys = p;
    l->keycap = cap;
    return true;
}

/* One consumed key of the word in flight. A key the engine DECLINES ends the
 * word and is not recorded: the reading is what the same keys produce on the
 * Latin layout, and the space that ended the word belongs to neither language. */
static void keys_push(hunmin_buffered_preedit *l, uint32_t base, uint32_t shift) {
    if (!keys_reserve(l, l->keylen + 2)) return;
    l->keys[l->keylen++] = base;
    l->keys[l->keylen++] = shift ? 1u : 0u;
}

/* The reading of the word that just finished, taken AT the boundary because
 * that is the one moment its keys are complete and the judgement runs. The key
 * log is cleared straight after, so a finished word cannot be judged twice.
 *
 * The commit is read after EVERY key, not once at the end: hunmin_ic_commit()
 * is destructive, and a single read after the loop keeps only the last key's
 * commit (measured in frontends/fcitx5/src/language_detect.cpp -- replaying
 * "kbs" returned "s"). The preedit is non-destructive, so one read at the end
 * catches whatever is still composing. */
static const char *replay_reading(const hunmin_buffered_preedit *l, const char *layout_id, char **buf, size_t *cap) {
    if (!reserve(buf, cap, 1)) return "";
    (*buf)[0] = 0;
    if (!layout_id || !l->ctx || !l->keylen) return *buf;
    hunmin_ic *shadow = hunmin_ic_new(l->ctx, layout_id);
    if (!shadow) return *buf;
    char *out = *buf;
    size_t n = 0;
    for (size_t i = 0; i + 1 < l->keylen; i += 2) {
        hunmin_ic_process_key(shadow, l->keys[i], l->keys[i + 1]);
        const char *c = hunmin_ic_commit(shadow);
        size_t cn = c ? strlen(c) : 0;
        if (cn && reserve(&out, cap, n + cn + 1)) {
            memcpy(out + n, c, cn + 1);
            n += cn;
        }
    }
    const char *pre = hunmin_ic_preedit(shadow);
    size_t pn = pre ? strlen(pre) : 0;
    if (pn && reserve(&out, cap, n + pn + 1)) {
        memcpy(out + n, pre, pn + 1);
        n += pn;
    }
    hunmin_ic_free(shadow);
    *buf = out; /* the appends may have moved it */
    return out;
}

static void latin_reading(hunmin_buffered_preedit *l) {
    replay_reading(l, l->latin_id, &l->latin_out, &l->latincap);
}

static void hangul_reading(hunmin_buffered_preedit *l) {
    replay_reading(l, l->hangul_id, &l->hangul_out, &l->hangulcap);
}

/* Layout-sensitive structural validity used by the explicit 옛한글 carve-out
 * (ReqMode8; docs/SPEC-MODES.md §ReqMode8). Shared recognition uses the widened
 * rule only when the active Hangul layout genuinely composes old-Hangul
 * syllables (old_hangul_structural: emits an archaic choseong) and the reading
 * holds an archaic jamo; all other Korean validity is lexical/ending recognition. */
int hangul_valid_for(const hunmin_buffered_preedit *l, const char *text) {
    bool old = false;
    if (l && l->ctx && l->hangul_id) {
        for (int i = 0; i < l->ctx->n; i++) {
            if (!strcmp(l->ctx->layouts[i].id, l->hangul_id)) {
                old = l->ctx->layouts[i].old_hangul_structural;
                break;
            }
        }
    }
    return old ? hunmin_hangul_valid_old(text) : hunmin_hangul_valid(text);
}

static const char *set_commit(hunmin_buffered_preedit *l, const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    if (!reserve(&l->commit_out, &l->commitcap, n + 1)) return "";
    memcpy(l->commit_out, s, n + 1);
    return l->commit_out;
}

const char *hm_layer_set_commit(hunmin_buffered_preedit *l, const char *s) {
    return set_commit(l, s);
}

/* ------------------------------------------------------- the cap (ReqMode4) */

/* set_commit for a LENGTH rather than a NUL-terminated string: the half being
 * committed is a prefix of the word buffer, which is not terminated at that
 * offset. NULL means the copy could not be made, so the caller can leave the word
 * intact instead of dropping text it had already decided to deliver. */
static const char *set_commit_n(hunmin_buffered_preedit *l, const char *s, size_t n) {
    if (!reserve(&l->commit_out, &l->commitcap, n + 1)) return NULL;
    memcpy(l->commit_out, s, n);
    l->commit_out[n] = 0;
    return l->commit_out;
}

/* ReqMode4 cap overflow. Multi-place rationale:
 * docs/DESIGN-CORE.md#r4-정정-cap-word_flush_half. Returns commit output ("" if
 * under cap); on OOM leaves the word whole. */
static const char *word_flush_half(hunmin_buffered_preedit *l, size_t *baseline_wkeys_out) {
    if (baseline_wkeys_out) *baseline_wkeys_out = 0;
    set_commit(l, "");
    /* The cap bounds what the frontend RENDERS, which is the word plus the
     * in-flight syllable, so the in-flight part counts against it. Comparing only
     * against the word would let the preedit past the cap by one syllable. */
    const char *inflight_text = hunmin_ic_preedit(l->ic);
    const size_t inflight = inflight_text ? strlen(inflight_text) : 0;
    if (!l->cap || l->wordlen + inflight <= l->cap) return l->commit_out;
    const size_t target = l->wordlen / 2;
    size_t half = 0;
    for (size_t i = 0; i < l->wordlen;) {
        size_t j = word_char_end(l->word, l->wordlen, i);
        if (j > target && i > 0) {
            half = i;
            break;
        }
        half = j;
        i = j;
    }
    if (!half) return l->commit_out;
    const char *out = set_commit_n(l, l->word, half);
    if (!out) return l->commit_out; /* out of memory: leave the word whole */
    size_t baseline_wkeys = 0;
    for (size_t i = 0; i < l->nstates; i++) {
        if (l->states[i].end <= half && l->states[i].key_index > baseline_wkeys)
            baseline_wkeys = l->states[i].key_index;
    }
    if (baseline_wkeys_out) *baseline_wkeys_out = baseline_wkeys;
    snapshot_rebase_word_flush(l, half, baseline_wkeys);
    memmove(l->word, l->word + half, l->wordlen - half);
    l->wordlen -= half;
    l->word[l->wordlen] = 0;
    {
        size_t keep = 0;
        for (size_t i = 0; i < l->nstates; i++) {
            word_comp_state *st = &l->states[i];
            if (st->end <= half || st->start < half) continue;
            st->start -= half;
            st->end -= half;
            l->states[keep++] = *st;
        }
        l->nstates = keep;
    }
    keys_clear(l);
    hm_cand_on_word_flush_half(l, out);
    snapshot_fix_prefix_after_delivery(l);
    return out;
}

/* MODES-display-flicker per-key judged display (SPEC-MODES §MODES-display-flicker). Multi-place rationale:
 * docs/DESIGN-CORE.md#modes-display-flicker-judged-display-judge_timing. Display only; no
 * delivery/switch/recorded judgement (ReqMode10).
 *
 * `advance` is true for exactly one call per consumed key: the one inside
 * process_key(). Every other caller (display() re-rendering, a toggle that just
 * cleared the word) asks what is already shown, so the stability counter below
 * must not move twice for one key. */
static const char *judged_display(hunmin_buffered_preedit *l, const char *shown_text, bool advance) {
    if (l->judge_timing != 1) {
        if (advance) l->judge_shown = 0;
        return NULL;
    }
    if (!l->ic || !l->ic->autoswitch) {
        if (advance) l->judge_shown = 0;
        return NULL;
    }
    if (!l->latin_id) return NULL; /* one-language layer: no second reading */
    if (l->keys_unreliable) {
        /* FE18: a delete broke the key log's correspondence with the word, so
         * there is no reading to show and no vote to cast; a held reading of the
         * text before the delete must not survive it. */
        if (advance) {
            l->judge_verdict = -1;
            l->judge_shown = 0;
        }
        return NULL;
    }
    if (l->keylen / 2 < JUDGE_MIN_KEYS) { /* ReqMode9's guard, both directions */
        if (advance) l->judge_verdict = -1; /* no vote: two guarded keys are not agreement */
        return NULL;
    }
    if (hm_autoswitch_data_status((hunmin_ctx *)l->ctx) != 0) {
        if (advance) l->judge_verdict = -1;
        return NULL;
    }

    const char *reading;
    bool verdict;
    if (l->hangul_mode) {
        /* The word on screen is Hangul; the other half is its Latin reading. */
        if (!l->ic->L || !l->ic->L->composes_hangul) return NULL;
        reading = replay_reading(l, l->latin_id, &l->judged_out, &l->judgedcap);
        hm_recog_info en, ko;
        bool en_ok = reading && *reading && hm_recog_latin(l, reading, &en);
        bool ko_ok = hm_recog_korean(l, shown_text, &ko);
        verdict = en_ok && !ko_ok; /* both valid: keep the mode */
    } else {
        /* MODES-symmetric-rule: the word on screen is Latin; the other half is its Hangul reading. */
        reading = replay_reading(l, l->hangul_id, &l->judged_out, &l->judgedcap);
        hm_recog_info en, ko;
        bool en_ok = hm_recog_latin(l, shown_text, &en);
        bool ko_ok = reading && *reading && hm_recog_korean(l, reading, &ko);
        verdict = !en_ok && ko_ok;
    }
    if (!advance) return l->judge_shown ? reading : NULL;
    if (!reading || !*reading) {
        /* Nothing to show in the other language, so the hold cannot keep it. */
        l->judge_verdict = -1;
        l->judge_run = 0;
        l->judge_shown = 0;
        return NULL;
    }

    /* MODES-display-flicker stability (issue #295). A changed verdict is ADOPTED only after it has
     * held for `judge_hold + 1` consecutive keys, so a one-key flash never
     * reaches the screen while a word that really is the other language still
     * gets there, one key later. The rejected keys count toward the run, so the
     * adoption key is (first key of the new verdict + judge_hold). */
    if (verdict == (l->judge_verdict == 1)) {
        l->judge_run++;
    } else {
        l->judge_verdict = verdict ? 1 : 0;
        l->judge_run = 1;
    }
    int shown = verdict ? 1 : 0;
    if (shown != l->judge_shown && l->judge_run <= l->judge_hold) shown = l->judge_shown;
    l->judge_shown = shown;
    return shown ? reading : NULL;
}

/* What the frontend shows. In buffered mode that is the finished word plus the
 * in-flight syllable, which is exactly what the TSF adapter rendered before
 * (wordbuf_ + engine preedit); in syllable mode the finished syllables are
 * already in the client, so only the in-flight one is left to show. */
static const char *build_preedit_adv(hunmin_buffered_preedit *l, bool advance) {
    const char *pre = hunmin_ic_preedit(l->ic);
    if (!pre) pre = "";
    const char *word = (l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->word) ? l->word : "";
    size_t wn = strlen(word), pn = strlen(pre);
    if (!reserve(&l->preedit_out, &l->preeditcap, wn + pn + 1)) return "";
    memcpy(l->preedit_out, word, wn);
    memcpy(l->preedit_out + wn, pre, pn + 1);
    const char *judged = judged_display(l, l->preedit_out, advance);
    return judged ? judged : l->preedit_out;
}

/* A render that does not follow a key: it asks what is already shown. */
static const char *build_preedit(hunmin_buffered_preedit *l) { return build_preedit_adv(l, false); }

/* The engine's commit read is destructive: whatever it produced since the last
 * read is delivered now, or it is lost. Both modes therefore read it on every
 * consumed key; they differ only in what they do with the text. */
static const char *drain_engine_commit(hunmin_buffered_preedit *l) {
    const char *c = hunmin_ic_commit(l->ic);
    return c ? c : "";
}

/* -------------------------------------------------------------- lifecycle */

static char *dup_or_null(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void attach_ic(hunmin_buffered_preedit *l, const char *layout_id) {
    /* The autoswitch state is the person's preference, not the layout's, so the
     * ic re-created here inherits it: without this, a settings UI writes ON and
     * the very next 한/영 press (toggle_language) silently drops it back to the
     * B3 default of OFF. The composition state does NOT travel -- that is the
     * boundary's job and it has already committed. */
    const int autoswitch = l->ic ? l->ic->autoswitch : 0;
    if (l->ic) {
        hunmin_ic_free(l->ic);
        l->ic = NULL;
    }
    if (layout_id) l->ic = hunmin_ic_new(l->ctx, layout_id);
    if (l->ic) l->ic->autoswitch = autoswitch;
}

/* The ruled defaults (2026-10-31, Table A): the two functions that exist get a
 * chord the engine owns, so a frontend that seeds nothing still agrees with the
 * other two. A frontend overrides one with hunmin_buffered_preedit_special_bind()
 * from its store; the dialog reads whichever is live. */
static const unsigned kSpecialDefaultMods[HUNMIN_SPECIAL_LIMIT] = {
    /* NONE */ 0u,
    /* VOICE */ HUNMIN_MOD_ALT,
    /* AUTOSWITCH */ HUNMIN_MOD_CTRL,
};

hunmin_buffered_preedit *hunmin_buffered_preedit_new(hunmin_ctx *ctx, const char *hangul_layout_id, const char *latin_layout_id, int commit_policy) {
    if (!ctx || !hangul_layout_id) return NULL;
    if (commit_policy != HUNMIN_COMMIT_AT_BOUNDARY && commit_policy != HUNMIN_COMMIT_PER_SYLLABLE) return NULL;
    hunmin_buffered_preedit *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->ctx = ctx;
    l->cap = WORD_CAP;
    l->judge_timing = 1; /* MODES-display-flicker ruled 2026-11-01: per key by default */
    l->judge_hold = 0;   /* MODES-display-flicker's stability knob is opt-in (issue #295: the ruled
                          * default's rendering is unchanged until it is ruled) */
    l->judge_verdict = -1;
    l->hangul_id = dup_or_null(hangul_layout_id);
    l->latin_id = dup_or_null(latin_layout_id);
    l->commit_policy = commit_policy;
    l->hangul_mode = true;
    l->judged = -1;
    hm_cand_layer_init(l);
    memcpy(l->special_mods, kSpecialDefaultMods, sizeof l->special_mods);
    if (!l->hangul_id) {
        hunmin_buffered_preedit_free(l);
        return NULL;
    }
    /* A layout the engine cannot instantiate is a caller error, not a construction
     * failure: report it here instead of handing back an object whose first key
     * silently passes through. */
    attach_ic(l, l->hangul_id);
    if (!l->ic) {
        hunmin_buffered_preedit_free(l);
        return NULL;
    }
    return l;
}

void hunmin_buffered_preedit_free(hunmin_buffered_preedit *l) {
    if (!l) return;
    hm_cand_layer_free(l);
    if (l->ic) hunmin_ic_free(l->ic);
    if (l->english) hm_wordset_free(l->english);
    free(l->hangul_id);
    free(l->latin_id);
    free(l->word);
    free(l->states);
    free(l->snaps);
    free(l->commit_out);
    free(l->preedit_out);
    free(l->keys);
    free(l->latin_out);
    free(l->judged_out);
    free(l->hangul_out);
    free(l);
}

/* ------------------------------------------------------------------- keys */

/* ReqMode8 judgement (SPEC-MODES ReqMode8/ReqMode8/MODES-symmetric-rule, ReqMode3; REQ-MAP ReqMode8). Multi-place
 * rationale: docs/DESIGN-CORE.md#r8-judgement--judge_boundary-implementation
 * (formula/ownership: docs/DESIGN-MODES.md#1).
 * Returns replacement text to deliver, or NULL to deliver the Hangul word. */

static const char *judge_boundary(hunmin_buffered_preedit *l, size_t keys) {
    /* Identity/fail-closed gates (B3/ReqMode13, ReqMode9 key guard, shared data). */
    if (!l->ic || !l->ic->autoswitch) return NULL;
    if (!l->latin_id) return NULL;
    if (keys < JUDGE_MIN_KEYS) return NULL;
    if (hm_autoswitch_data_status((hunmin_ctx *)l->ctx) != 0) return NULL;
    /* The Hangul slot must be able to compose a Korean reading in either layer. */
    bool hangul_capable = false;
    if (l->ctx && l->hangul_id) {
        for (int i = 0; i < l->ctx->n; i++)
            if (!strcmp(l->ctx->layouts[i].id, l->hangul_id))
                hangul_capable = l->ctx->layouts[i].composes_hangul;
    }
    if (!hangul_capable) return NULL;

    hm_recog_info en, ko;
    if (l->hangul_mode) {
        const char *latin = l->latin_out ? l->latin_out : "";
        if (!*latin) return NULL;
        const bool english_valid = hm_recog_latin(l, latin, &en);
        const bool hangul_valid = hm_recog_korean(l, l->word ? l->word : "", &ko);
        if (!english_valid || hangul_valid) return NULL;
        l->judged = HUNMIN_LANGUAGE_LATIN;
        return l->latin_out;
    }

    /* MODES-symmetric-rule symmetric line (SPEC-MODES ReqMode8). */
    const char *reading = l->hangul_out;
    if (!reading || !*reading) return NULL;
    const bool english_valid = hm_recog_latin(l, l->word ? l->word : "", &en);
    const bool hangul_valid = hm_recog_korean(l, reading, &ko);
    if (english_valid || !hangul_valid) return NULL;
    l->judged = HUNMIN_LANGUAGE_HANGUL;
    return reading;
}

/* Boundary: flush finalises in-flight syllable; mode decides syllable vs word.
 * judge=false only for Han/Eng (ReqMode13 before inference, #170): readings still
 * taken because latin_text() contract is separate. latin_reading() runs before
 * delivery split (both modes; PER_SYLLABLE keeps no word buffer). hangul_reading()
 * must run here in Latin mode, before keys_clear(), for MODES-symmetric-rule symmetry (#168). */
static const char *boundary(hunmin_buffered_preedit *l, bool judge) {
    const char *flushed = hunmin_ic_flush(l->ic);
    if (!flushed) flushed = "";
    /* FE18: after the layer deleted into the word, the key log no longer spells
     * it, so neither reading is taken -- a reading from deleted keys would let
     * the inference act on text that is not on screen. The rest of the word is
     * still delivered normally; only the judgement abstains (fail-closed). */
    if (l->keys_unreliable) {
        if (l->latin_out) l->latin_out[0] = 0;
        if (l->hangul_out) l->hangul_out[0] = 0;
    } else {
        latin_reading(l);
        if (!l->hangul_mode) hangul_reading(l);
    }
    const size_t keys = l->keylen / 2; /* slots are (base, shift) pairs */
    keys_clear(l);
    l->keys_unreliable = false;
    hm_layer_history_clear(l);
    /* Every boundary replaces the previous judgement: a finished word must not
     * be acted on after the next one starts, and a boundary that judges nothing
     * (a chord, a mode toggle, an abandoned word) clears the answer. */
    l->judged = -1;
    /* The display's stability run belongs to the word that just ended (MODES-display-flicker, issue
     * #295): the next word starts from its mode's own language, unheld. */
    l->judge_run = 0;
    l->judge_verdict = -1;
    l->judge_shown = 0;
    if (l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE) {
        hm_cand_on_boundary(l, flushed, l->hangul_mode);
        return set_commit(l, flushed);
    }
    word_append(l, flushed);
    /* Judged while the word is still whole. PER_SYLLABLE mode cannot reach this
     * line: by the boundary its earlier syllables are already in the client,
     * and ReqMode10 forbids reassembling them, so the judgement has nothing to judge. */
    const char *judged = judge ? judge_boundary(l, keys) : NULL;
    if (judged) {
        hm_cand_on_boundary(l, "", l->hangul_mode);
        word_clear(l);
        return set_commit(l, judged);
    }
    /* Deliberately NOT capped here: the boundary is where the whole word goes out
     * as one commit and the preedit is cleared, so splitting it would turn one
     * word into two commits for no bound gained. The cap exists for the preedit a
     * frontend keeps re-rendering key by key (word_flush_half). */
    const char *out = set_commit(l, l->word ? l->word : "");
    hm_cand_on_boundary(l, "", l->hangul_mode);
    word_clear(l);
    return out;
}

/* ---------------------------------------------------- the symbol delimiter */

/* Symbol delimiter classification (SPEC-MODES ReqMode4/ReqMode6; DESIGN-MODES.md#2).
 * Space arrives declined (already a boundary). Consumed symbol keys (e.g. `.` on
 * Latin layouts) would be swallowed into the word; we keep the symbol for delivery
 * but judge on text before it. Classification facts (local, correctness-critical):
 * - symbol: punctuation, math/currency, circled/tier forms (`①`,`⑪`).
 * - not symbol: ASCII letters/digits (Latin reading material; ReqMode6 digit runs
 *   stay in buffer), Hangul/syllables/jamo and Hangul tone marks, space/control
 *   chars, Latin-1/Greek/Cyrillic letter blocks (safe direction: avoid cutting
 *   words). */
static bool cp_is_symbol(uint32_t c) {
    if (c < 0x80) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return false;
        if (c < 0x21) return false; /* space and every control character */
        return true;
    }
    if (c >= 0x0080 && c <= 0x04ff) return false; /* Latin-1 supplement through Cyrillic: text, not symbol */
    if (c >= 0x1100 && c <= 0x11ff) return false; /* Hangul jamo */
    if (c >= 0x3020 && c <= 0x302f) return false; /* Hangul symbols and tone marks */
    if (c >= 0x3130 && c <= 0x318f) return false; /* Hangul compatibility jamo */
    if (c >= 0xac00 && c <= 0xd7a3) return false; /* Hangul syllables */
    if (c >= 0xa960 && c <= 0xa97f) return false; /* Hangul jamo extended-A */
    if (c >= 0xd7b0 && c <= 0xd7ff) return false; /* Hangul jamo extended-B */
    /* NUMBER FORMS are not symbols, and this is ReqMode6 speaking: a sebeolsik digit
     * key resolves at a symbol tier to `µ`/`①`/`⑪` (and their super/subscript
     * and Roman forms), and ReqMode6 requires the digit RUN to stay in the buffer. A
     * tier form that terminated the word would deliver a digit run early --
     * measured: LayerTest.DigitResolvedAtASymbolTierIsHeldToo. */
    if (c >= 0x2070 && c <= 0x209f) return false; /* super/subscripts */
    if (c >= 0x2150 && c <= 0x218f) return false; /* number forms (Roman, fractions) */
    if (c >= 0x2460 && c <= 0x24ff) return false; /* enclosed alphanumerics ①⑪ */
    if (c >= 0x2776 && c <= 0x2793) return false; /* dingbat circled numbers */
    if (c >= 0x3248 && c <= 0x325f) return false; /* circled numbers, CJK */
    if (c >= 0x32b1 && c <= 0x32bf) return false; /* circled numbers, CJK, continued */
    if (c >= 0x1f100 && c <= 0x1f1ff) return false; /* enclosed alphanumeric supplement */
    return true;
}

/* One UTF-8 code point. Returns its length in bytes, or 0 when malformed. */
static size_t cp_next(const unsigned char *p, uint32_t *out) {
    uint32_t c = p[0];
    int extra;
    uint32_t min;
    if (c < 0x80) { *out = c; return 1; }
    if ((c & 0xe0) == 0xc0) { extra = 1; c &= 0x1f; min = 0x80; }
    else if ((c & 0xf0) == 0xe0) { extra = 2; c &= 0x0f; min = 0x800; }
    else if ((c & 0xf8) == 0xf0) { extra = 3; c &= 0x07; min = 0x10000; }
    else return 0;
    for (int i = 1; i <= extra; i++) {
        if ((p[i] & 0xc0) != 0x80) return 0;
        c = (c << 6) | (uint32_t)(p[i] & 0x3f);
    }
    if (c < min || (c >= 0xd800 && c <= 0xdfff)) return 0;
    *out = c;
    return (size_t)extra + 1;
}

/* Bytes of the trailing run of symbols in `s`, 0 when it does not end with one.
 * Malformed text stops the scan: cutting a word on a byte we cannot read is the
 * failure this exists to avoid. */
static size_t trailing_symbol_bytes(const char *s) {
    if (!s || !*s) return 0;
    const unsigned char *p = (const unsigned char *)s;
    size_t run_start = strlen(s), i = 0;
    while (p[i]) {
        uint32_t cp;
        size_t n = cp_next(p + i, &cp);
        if (!n) return 0;
        if (!cp_is_symbol(cp)) run_start = i + n;
        i += n;
    }
    return i > run_start ? i - run_start : 0;
}

/* ------------------------------------------------- FE18 state restoration */
/* Helpers for issue #458: remember the engine state behind a committed
 * syllable, and put that exact state back when a consumed BackSpace empties
 * the engine while `word` still holds text. The state is the whole hm_buf_t
 * (cho/jung/jong, variant flag and jamo stack), not a re-parse of the text:
 * P2 variant vowels and multi-jamo history are not recoverable from the
 * rendered syllable alone. */

/* Byte length of the first Hangul jamo group in `s`, filling cho/jung/jong
 * (fillers CF/JF map to 0). 0 when `s` does not begin with conjoining jamo. */
static size_t syllable_prefix(const char *s, ucschar *cho, ucschar *jung, ucschar *jong) {
    *cho = *jung = *jong = 0;
    if (!s || !*s) return 0;
    const unsigned char *p = (const unsigned char *)s;
    uint32_t cps[3] = {0, 0, 0};
    size_t n = 0, total = 0;
    while (n < 3) {
        uint32_t cp;
        size_t len = cp_next(p + total, &cp);
        if (!len) break;
        if (n == 0 && !hm_is_jamo((ucschar)cp)) return 0;
        if (n == 1) {
            if (hm_is_choseong(cps[0])) {
                if (!hm_is_jungseong(cp)) break;
            } else {
                if (!hm_is_jongseong(cp)) break;
            }
        } else if (n == 2) {
            if (!hm_is_jongseong(cp)) break;
        }
        cps[n] = cp;
        total += len;
        n++;
        if (hm_is_jongseong(cps[n - 1])) break; /* jong ends the group */
    }
    if (!n) return 0;
    if (hm_is_choseong(cps[0])) {
        if (cps[0] != 0x115f) *cho = (ucschar)cps[0];
        if (n > 1 && cps[1] != 0x1160) *jung = (ucschar)cps[1];
        if (n > 2) *jong = (ucschar)cps[2];
    } else if (hm_is_jungseong(cps[0])) {
        if (cps[0] != 0x1160) *jung = (ucschar)cps[0];
        if (n > 1) *jong = (ucschar)cps[1];
    } else {
        *jong = (ucschar)cps[0];
    }
    return total;
}

/* The state the engine's own BackSpace pop would leave (the split-commit path
 * removes the same top entry before committing the syllable it shortened). */
static hm_buf_t engine_pop_state(hm_buf_t b) {
    if (b.index >= 0) {
        ucschar popped = b.stack[b.index--];
        if (b.index >= 0) {
            ucschar pk = b.stack[b.index];
            if (hm_is_choseong(popped)) b.cho = hm_is_choseong(pk) ? pk : 0;
            else if (hm_is_jungseong(popped)) b.jung = hm_is_jungseong(pk) ? pk : 0;
            else if (hm_is_jongseong(popped)) b.jong = hm_is_jongseong(pk) ? pk : 0;
        } else {
            b.cho = b.jung = b.jong = 0;
            b.jvar = 0;
        }
    }
    return b;
}

/* Recover the state that rendered the committed text `c`, given the engine
 * state and preedit just before the key. Normal commit: the pre-key preedit is
 * a prefix of `c` and the state is unchanged. Split commit (a final consonant
 * moved to the next syllable): one stack entry was popped before save_commit;
 * match that candidate against the leading jamo group of `c`. */
static bool commit_state_for(const hm_buf_t *pre_b, const char *pre_before, const char *c, hm_buf_t *out, size_t *syl_len) {
    if (!c || !*c) return false;
    if (pre_before && *pre_before) {
        size_t n = strlen(pre_before);
        if (!strncmp(c, pre_before, n)) {
            *out = *pre_b;
            *syl_len = n;
            return true;
        }
    }
    ucschar cho = 0, jung = 0, jong = 0;
    size_t n = syllable_prefix(c, &cho, &jung, &jong);
    if (!n) return false;
    if (pre_b->index >= 0) {
        hm_buf_t cand = engine_pop_state(*pre_b);
        if (cand.cho == cho && cand.jung == jung && cand.jong == jong) {
            *out = cand;
            *syl_len = n;
            return true;
        }
    }
    /* Last resort (romaja paths that mutate the syllable before committing):
     * rebuild a minimal state from the rendered jamo. Keep jvar only when the
     * vowel is unchanged. */
    hm_buf_t cand;
    memset(&cand, 0, sizeof cand);
    cand.cho = cho;
    cand.jung = jung;
    cand.jong = jong;
    cand.jvar = (pre_b->jung && pre_b->jung == jung) ? pre_b->jvar : 0;
    cand.index = -1;
    if (cho) cand.stack[++cand.index] = cho;
    if (jung) cand.stack[++cand.index] = jung;
    if (jong) cand.stack[++cand.index] = jong;
    *out = cand;
    *syl_len = n;
    return true;
}

static void candidate_clear_delivered_bad(hunmin_buffered_preedit *l, bool keep_for_held) {
    size_t nw = 0, pl = 0;
    bool kb = false;
    int pv = -1;
    hm_cand_save_snapshot_state(l, &nw, &kb, &pl, &pv);
    if (!keep_for_held) kb = false;
    hm_cand_restore_snapshot_state(l, nw, kb, pl, pv);
}

/* Rebind the stack after a fixed-prefix delivery that leaves only still-held
 * composition (syllable-unit, TSF interim take_word): old frames are discarded
 * and one bottom frame restores the depth-0 baseline when any held text remains. */
static void checkpoint_restore_only(hunmin_buffered_preedit *l, size_t baseline_wkeys) {
    bool held = layer_has_held_text(l);
    hm_snapshot base;
    snapshot_make_baseline(l, &base, baseline_wkeys);
    l->nsnaplen = 0;
    l->history_lost = false;
    if (held) {
        if (!snapshot_push_record(l, &base)) {
            l->nsnaplen = 0;
            l->history_lost = true;
        }
    }
    keys_clear(l);
    l->keys_unreliable = false;
    l->judged = -1;
    candidate_clear_delivered_bad(l, held);
}

/* Rebind after a word_cap half flush: word_flush_half already rebased retained
 * tail frames; insert the depth-0 fixed-prefix baseline and keep a top frame
 * that removes only a still-in-flight engine syllable when tail text remains. */
static void checkpoint_word_flush(hunmin_buffered_preedit *l, size_t baseline_wkeys) {
    bool held = layer_has_held_text(l);
    hm_snapshot base;
    snapshot_make_baseline(l, &base, baseline_wkeys);
    if (l->nsnaplen > 0) {
        if (!snapshot_prepend_record(l, &base)) {
            l->nsnaplen = 0;
            l->history_lost = true;
        }
    } else if (held) {
        if (!snapshot_push_record(l, &base)) {
            l->nsnaplen = 0;
            l->history_lost = true;
        }
    }
    if (held && l->commit_policy == HUNMIN_COMMIT_AT_BOUNDARY && l->wordlen > 0) {
        const char *pre = l->ic ? hunmin_ic_preedit(l->ic) : "";
        if (pre && *pre) {
            hm_snapshot top;
            snapshot_capture(l, &top);
            memset(&top.b, 0, sizeof top.b);
            top.T = 0;
            top.keylen = 0;
            top.keys_unreliable = false;
            top.judged = -1;
            (void)snapshot_push_record(l, &top);
        }
    }
    l->keys_unreliable = false;
    l->judged = -1;
    candidate_clear_delivered_bad(l, held);
}

int hunmin_buffered_preedit_process_key(hunmin_buffered_preedit *l, uint32_t base, uint32_t shift, hunmin_key_result *out) {
    if (out) {
        out->consumed = 0;
        out->commit = "";
        out->preedit = "";
    }
    if (!l || !l->ic) return 0;
    const bool is_bs = base == 0x08;

    /* Capture the pre-key record before any layer/engine mutation. BackSpace
     * itself never pushes a record. */
    hm_snapshot pre;
    bool have_pre = false;
    if (!is_bs) {
        snapshot_capture(l, &pre);
        have_pre = true;
    }

    /* Successful snapshot pop: exact pre-key restore, depth decremented; zero
     * visible text does not matter, a record is always poppable. */
    bool popped = false;
    bool consumed = false;
    bool render_advance = true;
    if (is_bs) {
        if (l->nsnaplen > 0) {
            hm_snapshot rec = l->snaps[--l->nsnaplen];
            snapshot_restore_record(l, &rec);
            hm_cand_invalidate(l);
            set_commit(l, "");
            consumed = true;
            popped = true;
            render_advance = false;
            if (word_layer_is_empty(l)) clear_empty_word_state(l);
        } else if (!(l->history_lost && layer_has_held_text(l))) {
            /* Clean empty layer (or only a delivered fixed prefix remains):
             * decline/pass without a boundary or candidate-state wipe. Clear
             * the layer's delivered slot too: a declined BackSpace did not
             * deliver an earlier key's commit (#515). */
            set_commit(l, "");
            if (out) {
                out->consumed = 0;
                out->commit = "";
                out->preedit = build_preedit(l);
            }
            return 0;
        }
    }

    if (!popped) {
        hm_cand_invalidate(l);

        /* The ic's composing text, copied BEFORE the key: it is invalidated by the
         * next hunmin_ic_* call, and the symbol test below compares against it. */
        char *pre_before = NULL;
        hm_buf_t pre_b;
        const bool word_mode = l->commit_policy != HUNMIN_COMMIT_PER_SYLLABLE;
        if (word_mode) {
            const char *pb = hunmin_ic_preedit(l->ic);
            if (pb && *pb) pre_before = dup_or_null(pb);
            pre_b = l->ic->b;
        }

        consumed = hunmin_ic_process_key(l->ic, base, shift) != 0;
        if (consumed && is_bs) {
            /* Unrecoverable-history fallback: retain the existing deletion
             * behavior and abstain for the rest of the word. */
            l->keys_unreliable = true;
            hm_cand_on_backspace(l);
            set_commit(l, "");
            if (word_layer_is_empty(l)) clear_empty_word_state(l);
        } else if (consumed) {
            hm_cand_on_key(l, base, shift);
            const char *c = drain_engine_commit(l);
            bool ended_by_symbol = false;
            bool delivery = false;
            size_t baseline_wkeys = 0;
            bool word_flush_delivery = false;
            if (l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE) {
                set_commit(l, c); /* deliver the syllable now */
                hm_cand_on_delivered(l, c);
                if (c && *c) {
                    delivery = true;
                    baseline_wkeys = hm_cand_key_count_now(l);
                }
            } else {
                hm_buf_t commit_state;
                size_t syl_len = 0;
                bool have_state = commit_state_for(&pre_b, pre_before, c, &commit_state, &syl_len);
                word_append_with_state(l, c, have_state ? &commit_state : NULL, 0,
                                       have_state ? syl_len : 0);
                /* ReqMode4: "A symbol is also a termination condition." ... */
                size_t symlen = trailing_symbol_bytes(l->word);
                if (symlen && symlen < (size_t)l->wordlen) {
                    char *sym = malloc(symlen + 1);
                    if (sym) {
                        memcpy(sym, l->word + l->wordlen - symlen, symlen);
                        sym[symlen] = 0;
                        l->wordlen -= symlen;
                        l->word[l->wordlen] = 0;
                        word_states_truncate(l, l->wordlen);
                        const char *word = boundary(l, true);
                        size_t n = strlen(word);
                        char *both = malloc(n + symlen + 1);
                        if (both) {
                            memcpy(both, word, n);
                            memcpy(both + n, sym, symlen + 1);
                            set_commit(l, both);
                            free(both);
                        } else {
                            set_commit(l, word);
                        }
                        free(sym);
                        ended_by_symbol = true;
                    }
                }
                if (!ended_by_symbol) {
                    const char *flushed = word_flush_half(l, &baseline_wkeys);
                    if (flushed && *flushed) {
                        delivery = true;
                        word_flush_delivery = true;
                    }
                }
            }
            if (ended_by_symbol) {
                /* boundary() already cleared the stack and key log. */
            } else if (delivery) {
                if (word_flush_delivery) {
                    checkpoint_word_flush(l, baseline_wkeys);
                } else {
                    checkpoint_restore_only(l, baseline_wkeys);
                }
                keys_clear(l); /* delivered keys are never raw MODES history */
            } else {
                if (have_pre) (void)snapshot_push_record(l, &pre);
                keys_push(l, base, shift); /* the Latin reading's raw material */
            }
        } else if (backspace_deletes_word(l, base)) {
            /* FE18 fallback: the key edited the composing word, nothing committed. */
            hm_cand_on_backspace(l);
            set_commit(l, "");
            consumed = true;
            if (word_layer_is_empty(l)) clear_empty_word_state(l);
        } else if (!is_bs) {
            /* A declined key IS the boundary: the engine finalises the syllable it
             * was holding, and the frontend passes the key to its client. */
            (void)boundary(l, true);
        } else {
            /* Defensive: a BackSpace that neither popped a snapshot nor edited
             * a word commits nothing and must not expose an earlier delivery
             * (history_lost fallback/decline, #515). */
            set_commit(l, "");
        }
        free(pre_before);
    }

    if (out) {
        out->consumed = consumed ? 1 : 0;
        out->commit = l->commit_out ? l->commit_out : "";
        out->preedit = build_preedit_adv(l, render_advance);
    }
    return consumed ? 1 : 0;
}

int hunmin_buffered_preedit_peek_key(const hunmin_buffered_preedit *l, uint32_t base, uint32_t shift) {
    if (!l || !l->ic) return 0;
    if (base == 0x08) {
        if (l->nsnaplen > 0) return 1;
        return (l->history_lost && layer_has_held_text(l)) ? 1 : 0;
    }
    /* Same rule as hunmin_ic_peek_key: the state is all inside the ic, so a
     * by-value copy answers without consuming the key. ext8 is the original
     * ic's allocation and is never touched by process_key; clear it in the
     * copy so a future path cannot free or realloc it twice. */
    hunmin_ic copy = *l->ic;
    copy.ext8 = NULL;
    copy.extcap = 0;
    return hunmin_ic_process_key(&copy, base, shift) ? 1 : 0;
}

const char *hunmin_buffered_preedit_commit_word(hunmin_buffered_preedit *l) {
    if (!l || !l->ic) return "";
    return boundary(l, true);
}

const char *hunmin_buffered_preedit_display(hunmin_buffered_preedit *l) {
    if (!l || !l->ic) return "";
    return build_preedit(l);
}

const char *hunmin_buffered_preedit_delivered(const hunmin_buffered_preedit *l) {
    if (!l || !l->commit_out) return "";
    return l->commit_out;
}

void hunmin_buffered_preedit_reset(hunmin_buffered_preedit *l) {
    if (!l || !l->ic) return;
    hm_layer_history_clear(l);
    hunmin_ic_reset(l->ic);
    word_clear(l);
    keys_clear(l);
    l->keys_unreliable = false;
    l->judged = -1;
    l->judge_run = 0;
    l->judge_verdict = -1;
    l->judge_shown = 0;
    if (l->latin_out) l->latin_out[0] = 0;
    if (l->commit_out) l->commit_out[0] = 0;
    if (l->preedit_out) l->preedit_out[0] = 0;
    if (l->judged_out) l->judged_out[0] = 0;
    if (l->hangul_out) l->hangul_out[0] = 0;
    hm_cand_on_reset(l);
}

bool hunmin_buffered_preedit_set_option(hunmin_buffered_preedit *l, const char *name, int value) {
    if (!l || !l->ic || !name) return false;
    /* The word cap is the LAYER's, not the ic's: it bounds the text this object
     * holds for one word (docs/SPEC-MODES.md §ReqMode4). Bytes, 0 = no cap. A
     * lowered cap applies from the next key, which keeps the setter free of the
     * "flush while the caller is mid-edit" question -- the word is flushed as soon
     * as the next key makes it exceed the new bound. */
    if (!strcmp(name, "word_cap")) {
        if (value < 0) return false;
        l->cap = (size_t)value;
        return true;
    }
    /* MODES-display-flicker's option: 1 = judge at every key (the default), 0 = at the boundary only.
     * A change takes effect on the next rendered key; nothing already displayed is
     * rewritten, which is ReqMode10 seen from the display side. */
    if (!strcmp(name, "judge_timing")) {
        if (value != 0 && value != 1) return false;
        l->judge_timing = value;
        /* The display rule changed under the word: the display epoch advances
         * and the stability run restarts; pending judged is preserved. */
        l->judge_epoch++;
        l->judge_run = 0;
        l->judge_verdict = -1;
        l->judge_shown = 0;
        return true;
    }
    /* MODES-display-flicker's stability knob (issue #295): 0 = a changed judgement is shown at once
     * (the ruled default's rendering), N>0 = the display waits until N+1
     * consecutive keys agree. It changes the display only; the boundary
     * judgement and the delivered text do not read it. */
    if (!strcmp(name, "judge_hold")) {
        if (value < 0 || value > 16) return false;
        l->judge_hold = value;
        l->judge_epoch++;
        l->judge_run = 0;
        l->judge_verdict = -1;
        l->judge_shown = 0;
        return true;
    }
    if (!strncmp(name, "candidate_", 10)) return hm_cand_set_option(l, name, value);
    return hunmin_ic_set_option(l->ic, name, value);
}

bool hunmin_buffered_preedit_get_option(const hunmin_buffered_preedit *l, const char *name, int *out) {
    if (!l || !l->ic || !name || !out) return false;
    if (!strcmp(name, "word_cap")) {
        *out = (int)l->cap;
        return true;
    }
    if (!strcmp(name, "judge_timing")) {
        *out = l->judge_timing;
        return true;
    }
    if (!strcmp(name, "judge_hold")) {
        *out = l->judge_hold;
        return true;
    }
    /* Issue #207: syllable commit off-switches autoswitch. A layer built with
     * HUNMIN_COMMIT_PER_SYLLABLE has no autoswitch whatever was stored, so the
     * state reads as off instead of being left inert. */
    if (!strcmp(name, "autoswitch") && l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE) {
        *out = 0;
        return true;
    }
    if (!strncmp(name, "candidate_", 10)) return hm_cand_get_option(l, name, out);
    return hunmin_ic_get_option(l->ic, name, out);
}

const char *hunmin_buffered_preedit_autoswitch_reason(const hunmin_buffered_preedit *l) {
    if (!l) return NULL;
    if (l->commit_policy == HUNMIN_COMMIT_PER_SYLLABLE) {
        return "autoswitch off: syllable commit policy (HUNMIN_COMMIT_PER_SYLLABLE)";
    }
    return NULL;
}

const char *hunmin_buffered_preedit_get_autoswitch_reason(const hunmin_buffered_preedit *l) {
    return hunmin_buffered_preedit_autoswitch_reason(l);
}

/* ---------------------------------------------------------- external text */

const char *hunmin_buffered_preedit_external_text(hunmin_buffered_preedit *l, const char *text) {
    if (!l || !l->ic) return "";
    /* The word first: it belongs to the keyboard and was typed before the
     * recogniser produced anything. boundary() also finalises the in-flight
     * syllable into it, so the engine is left with nothing composing and the
     * passthrough call cannot compose a second syllable on top.
     *
     * The word lives in commit_out, which reserving may MOVE, so it is copied
     * aside before anything else allocates -- reading it afterwards would be a
     * use-after-realloc. */
    const char *word = boundary(l, true);
    hm_cand_on_external_text(l);
    const size_t wn = word ? strlen(word) : 0;
    char *held = NULL;
    if (wn) {
        held = malloc(wn + 1);
        if (!held) return word;
        memcpy(held, word, wn + 1);
    }
    const char *rest = hunmin_ic_commit_text(l->ic, text);
    const size_t rn = rest ? strlen(rest) : 0;
    if (!reserve(&l->commit_out, &l->commitcap, wn + rn + 1)) {
        free(held);
        return "";
    }
    if (wn) memcpy(l->commit_out, held, wn);
    if (rn) memcpy(l->commit_out + wn, rest, rn);
    l->commit_out[wn + rn] = 0;
    free(held);
    return l->commit_out;
}

/* ----------------------------------------------------------- the key rule */

/* The keys an open candidate list consumes, wherever it is drawn: navigation,
 * page, commit and cancel. Shared because the MEANING is shared -- each
 * frontend only says whether its list is open. */
static bool candidate_list_key(hunmin_key_id id) {
    switch (id) {
    case HUNMIN_KEY_UP:
    case HUNMIN_KEY_DOWN:
    case HUNMIN_KEY_LEFT:
    case HUNMIN_KEY_RIGHT:
    case HUNMIN_KEY_PAGE_UP:
    case HUNMIN_KEY_PAGE_DOWN:
    case HUNMIN_KEY_ENTER:
    case HUNMIN_KEY_ESCAPE:
        return true;
    default:
        return false;
    }
}

/* The chord an event carries for the language key: the chord bits it maps onto
 * plus SHIFT when Shift was held. Both classify() and special() read this one
 * function, so the gesture the rule recognises and the gesture the dispatch
 * services cannot drift apart. */
static unsigned special_want(const hunmin_key_event *ev) {
    unsigned want = ev->mods & HUNMIN_MOD_CHORD;
    if (ev->shift) want |= HUNMIN_MOD_SHIFT;
    return want;
}

/* Is any function bound to this chord? Used by classify() so an unbound chord
 * degrades to the plain toggle instead of becoming a dead key. */
static bool special_bound(const hunmin_buffered_preedit *l, unsigned want) {
    for (int fn = HUNMIN_SPECIAL_NONE + 1; fn < HUNMIN_SPECIAL_LIMIT; ++fn)
        if (l->special_mods[fn] == want) return true;
    return false;
}

hunmin_key_action hunmin_buffered_preedit_classify(const hunmin_buffered_preedit *l, const hunmin_key_event *ev) {
    if (!l || !l->ic || !ev) return HUNMIN_KEY_BOUNDARY_PASS;
    /* The language action first: the Han/Eng key is the one key that is never
     * composition input, whatever else is held (a repeat guard is a platform
     * fact and stays in the adapter). */
    if (ev->language_key) {
        /* The compound press is whichever chord has a function bound to it
         * (ruled 2026-10-31, docs/SPEC-MODES.md §MODES-key-assignment). SHIFT is admitted HERE and
         * only here: for characters it is a layout row (ev->shift selects a row),
         * while Shift + the language key is a special combination by ruling --
         * "if it is used with normal characters, work as capitalize. but with
         * special combination such as shift + han/eng, it should be able to do
         * special work."
         *
         * An unbound chord answers TOGGLE rather than CHORD: a platform with
         * nothing bound must not turn Shift+한/영 into a dead key. */
        if (special_want(ev) && special_bound(l, special_want(ev))) return HUNMIN_KEY_LANGUAGE_CHORD;
        return HUNMIN_KEY_LANGUAGE_TOGGLE;
    }
    /* FE24 (#456): the configured FE24 selection key while an FE24 list is
     * current and open and no Hanja session is suspended. */
    if (hunmin_buffered_preedit_candidate_select_target(l, ev, NULL) != -1)
        return HUNMIN_KEY_CANDIDATE_SELECT;
    /* Then the frontend's open list: while it is open, these keys are the
     * list's. A different key closes nothing here -- the frontend closes the
     * window and re-classifies, which is its presentation decision. */
    if (ev->candidates_open && candidate_list_key(ev->id)) return HUNMIN_KEY_CANDIDATE;
    /* A chord belongs to the application: Ctrl+A is not composition input, and
     * the SHIFT bit travelling beside base is a layout row, not a chord. */
    if (ev->mods & HUNMIN_MOD_CHORD) return HUNMIN_KEY_BOUNDARY_PASS;
    /* A named key with no list open is a boundary: Enter is a paragraph break,
     * an arrow moves the caret -- none of them is composition input. */
    if (ev->id != HUNMIN_KEY_TEXT) return HUNMIN_KEY_BOUNDARY_PASS;
    /* An unmapped character key is a boundary too: the word is delivered and
     * the key passes, which is how space and punctuation reach the client. */
    if (ev->base == 0) return HUNMIN_KEY_BOUNDARY_PASS;
    return HUNMIN_KEY_FEED;
}

/* ------------------------------------------------------ special functions */
/* The binding lives here, not in the frontends (ReqMode13: one value, three
 * readers), but it is empty until a frontend seeds it -- the platform owns its
 * key codes, the engine owns the assignment and the resolution. */

bool hunmin_buffered_preedit_special_bind(hunmin_buffered_preedit *l, hunmin_special_function fn, unsigned mods) {
    if (!l) return false;
    if (fn <= HUNMIN_SPECIAL_NONE || fn >= HUNMIN_SPECIAL_LIMIT) return false;
    /* Chord bits, plus SHIFT: Shift is a layout row for CHARACTERS, but with the
     * language key it is a special combination by ruling (2026-10-31). The
     * distinction lives in special_want(): the shift bit reaches a binding only
     * from the language key, never from an ordinary key's row. */
    mods &= (HUNMIN_MOD_CHORD | HUNMIN_MOD_SHIFT);
    l->special_mods[fn] = mods;
    return true;
}

unsigned hunmin_buffered_preedit_special_chord(const hunmin_buffered_preedit *l, hunmin_special_function fn) {
    if (!l || fn <= HUNMIN_SPECIAL_NONE || fn >= HUNMIN_SPECIAL_LIMIT) return 0;
    return l->special_mods[fn];
}

void hunmin_buffered_preedit_special_host(hunmin_buffered_preedit *l, const hunmin_special_host *host) {
    if (!l) return;
    if (host) {
        l->special_host = *host;
        l->special_host_set = true;
        return;
    }
    memset(&l->special_host, 0, sizeof l->special_host);
    l->special_host_set = false;
}

int hunmin_buffered_preedit_special_peek(const hunmin_buffered_preedit *l, const hunmin_key_event *ev) {
    if (!l || !ev || !ev->language_key) return 0;
    const unsigned want = special_want(ev);
    if (!want) return 0; /* the single press: the classifier answers TOGGLE */
    /* Lowest number wins when two functions are bound to one chord; the dialog
     * shows the binding, and the refusal below is what an unserviceable one
     * looks like. */
    for (int fn = HUNMIN_SPECIAL_NONE + 1; fn < HUNMIN_SPECIAL_LIMIT; ++fn) {
        if (l->special_mods[fn] != want) continue;
        if (!l->special_host_set) return -1;
        if (l->special_host.supports && !l->special_host.supports(l->special_host.user, (hunmin_special_function)fn)) return -1;
        /* B3 key-surface gate (DESIGN-CORE.md#b3-autoswitch-data-gate-and-default):
         * autoswitch chord cannot move state when modes data is absent. */
        if (fn == HUNMIN_SPECIAL_AUTOSWITCH && hm_autoswitch_data_status(l->ctx) != 0) return -1;
        return fn;
    }
    return 0;
}

int hunmin_buffered_preedit_special(hunmin_buffered_preedit *l, const hunmin_key_event *ev) {
    /* One resolver, two entry points: the peek answers a platform "test" phase
     * and this performs. A second copy of the loop is how the gesture the test
     * claims and the gesture the down services would drift apart. */
    const int fn = hunmin_buffered_preedit_special_peek(l, ev);
    if (fn <= 0) return fn;
    /* B3/MODES-key-assignment: engine owns AUTOSWITCH transition (DESIGN-CORE.md#b3-autoswitch-data-gate-and-default, #modes-key-assignment-special-function-chords);
     * only serviced press flips; refusal/not-ours leaves state unchanged. */
    if (fn == HUNMIN_SPECIAL_AUTOSWITCH && l->ic) l->ic->autoswitch = !l->ic->autoswitch;
    if (l->special_host.perform) l->special_host.perform(l->special_host.user, (hunmin_special_function)fn);
    return fn;
}

const char *hunmin_special_name(hunmin_special_function fn) {
    switch (fn) {
    case HUNMIN_SPECIAL_VOICE: return "voice";
    case HUNMIN_SPECIAL_AUTOSWITCH: return "autoswitch";
    case HUNMIN_SPECIAL_NONE:
    case HUNMIN_SPECIAL_LIMIT:
    default: return "";
    }
}

const char *hunmin_buffered_preedit_take_word(hunmin_buffered_preedit *l) {
    if (!l || !l->ic) return "";
    /* Empty take_word is a true no-op: returns "" and touches no word/key/
     * candidate state, cache generation or snapshot stack. */
    if (!l->word || l->wordlen == 0) return "";
    size_t baseline_wkeys = hm_cand_key_count_now(l);
    if (l->nstates) baseline_wkeys = l->states[l->nstates - 1].key_index;
    const char *out = set_commit(l, l->word ? l->word : "");
    word_clear(l);
    hm_cand_on_take_word(l, out);
    checkpoint_restore_only(l, baseline_wkeys);
    return out;
}

const char *hunmin_buffered_preedit_composing(hunmin_buffered_preedit *l) {
    if (!l || !l->ic) return "";
    return hunmin_ic_preedit(l->ic);
}

/* Han/Eng toggle (SPEC-MODES ReqMode13/FE7; DESIGN-FRONTEND.md Part A §4;
 * DESIGN-CORE.md#r8-judgement--judge_boundary-implementation). Boundary commits
 * current language's composing; re-creates engine for target layout. Does NOT
 * judge (ReqMode13): manual press overrides ReqMode8 inference; word delivered in active
 * language. */
int hunmin_buffered_preedit_toggle_language(hunmin_buffered_preedit *l, hunmin_key_result *out) {
    if (out) {
        out->consumed = 0;
        out->commit = "";
        out->preedit = "";
    }
    if (!l || !l->ic) return 0;
    const char *commit = boundary(l, false);
    const char *next = l->hangul_mode ? l->latin_id : l->hangul_id;
    if (!next) {
        /* One-language frontend: the key is not ours to perform. The commit
         * above still stands - the boundary happened. */
        if (out) {
            out->commit = commit;
            out->preedit = build_preedit(l);
        }
        return 0;
    }
    l->hangul_mode = !l->hangul_mode;
    attach_ic(l, next);
    word_clear(l);
    hm_cand_on_layout_change(l);
    hm_layer_history_clear(l);
    if (out) {
        out->consumed = 1;
        out->commit = commit;
        out->preedit = build_preedit(l);
    }
    return 1;
}

/* Take ReqMode8 judgement once (SPEC-MODES ReqMode8/ReqMode10; DESIGN-CORE.md#r8-judgement--judge_boundary-implementation).
 * Returns HUNMIN_LANGUAGE_* for frontend to adopt, or -1 if no action. Cleared
 * on read, replaced per boundary; PER_SYLLABLE => -1 (ReqMode10). Word text is
 * already delivered in commit; this is the mode half only. */
int hunmin_buffered_preedit_take_judgement(hunmin_buffered_preedit *l) {
    if (!l) return -1;
    const int judged = l->judged;
    l->judged = -1;
    return judged;
}

int hunmin_buffered_preedit_language(const hunmin_buffered_preedit *l) { return (l && l->hangul_mode) ? HUNMIN_LANGUAGE_HANGUL : HUNMIN_LANGUAGE_LATIN; }
int hunmin_buffered_preedit_commit_policy(const hunmin_buffered_preedit *l) { return l ? l->commit_policy : -1; }
const char *hunmin_buffered_preedit_layout_id(const hunmin_buffered_preedit *l) {
    if (!l) return NULL;
    return l->hangul_mode ? l->hangul_id : l->latin_id;
}

/* The Latin reading of the word that last finished -- ReqMode8's `english_valid`
 * input, already replayed, so a caller does no engine work of its own.
 * Empty while a word is composing and empty after a boundary that ended no
 * word, so a stale word is never judged twice; empty for a layer built with one
 * language, which is fail-closed and not an error (SPEC-MODES ReqMode8). */
const char *hunmin_buffered_preedit_latin_text(const hunmin_buffered_preedit *l) {
    if (!l || !l->latin_out || l->keylen) return "";
    return l->latin_out;
}

/* ------------------------------------------------- english words (ReqMode8) */

/* The set is created on the first call that needs it and stays for the life of
 * the layer, so a frontend may load the dictionary once at construction and
 * reload only the user's words when its setting changes. */
static hm_wordset *english_set(hunmin_buffered_preedit *l, bool create) {
    if (!l) return NULL;
    if (!l->english && create) l->english = hm_wordset_new();
    return l->english;
}

int hunmin_buffered_preedit_load_english(hunmin_buffered_preedit *l, const char *path) {
    hm_wordset *w = english_set(l, true);
    if (!w) return 0;
    if (!path || !*path) return -1;
    int rc = hm_wordset_load_json(w, path);
    hm_cand_on_user_words_changed(l);
    return rc;
}

int hunmin_buffered_preedit_load_english_shipped(hunmin_buffered_preedit *l) {
    hm_wordset *w = english_set(l, true);
    if (!w) return 0;
    /* The layer's context names the data dirs, so the caller names no path --
     * the same resolution the hanja/krdict/idioms tables use. Absent stays
     * absent: -1, and every lookup keeps answering 0 (B3, issue #167). */
    int rc = hm_wordset_load_shipped(w, l->ctx);
    hm_cand_on_user_words_changed(l);
    return rc;
}

int hunmin_buffered_preedit_load_user_words(hunmin_buffered_preedit *l, const char *path) {
    hm_wordset *w = english_set(l, true);
    if (!w) return 0;
    if (!path || !*path) return -1;
    int max_line = 256, max_file = 1048576, max_entries = 20000, prefix_cap = 64;
    (void)hm_cand_user_caps(l->ctx, &max_line, &max_file, &max_entries, &prefix_cap);
    int rc = hm_wordset_load_words_caps(w, path, max_line, max_file, max_entries);
    hm_cand_on_user_words_changed(l);
    return rc;
}

int hunmin_buffered_preedit_add_user_word(hunmin_buffered_preedit *l, const char *word) {
    hm_wordset *w = english_set(l, true);
    int rc = w ? hm_wordset_add(w, word) : 0;
    hm_cand_on_user_words_changed(l);
    return rc;
}

int hunmin_buffered_preedit_english_valid(const hunmin_buffered_preedit *l, const char *word) {
    if (!l || !hm_wordset_ready(l->english)) return 0;
    return hm_wordset_has(l->english, word);
}

int hunmin_buffered_preedit_english_ready(const hunmin_buffered_preedit *l) {
    return l ? hm_wordset_ready(l->english) : 0;
}
