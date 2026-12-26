/* internal structures shared by schema_loader.c / ic.c */
#ifndef HUNMIN_INTERNAL_H
#define HUNMIN_INTERNAL_H

#include "expr.h"
#include "hunmin.h"
#include "tables.h"
#include <stdlib.h>

typedef enum { HM_TYPE_JAMO, HM_TYPE_JAMO_YET, HM_TYPE_JASO, HM_TYPE_JASO_YET, HM_TYPE_ROMAJA } hm_engine_t;

typedef struct {
    uint32_t ab; /* (a<<16)|b */
    uint32_t r;
    uint32_t ord; /* declaration order across the layout's tables (first wins) */
    uint8_t ssang;
} hm_combo;

typedef enum { HK_NONE = 0, HK_JAMO, HK_LIT, HK_CASE, HK_TIER, HK_NOOP, HK_SEQ } hm_kind;
typedef struct hm_val {
    hm_kind kind;
    uint8_t g; /* G-flag: shift-marked jong (state-3 composition gate) */
    uint8_t variant; /* right-side jung (only these chain-compose) */
    uint32_t code; /* HK_JAMO / HK_LIT / HK_TIER */
    hm_expr *cond; /* HK_CASE */
    struct hm_val *then, *els;
    uint32_t *seq; /* HK_SEQ: array of codepoints, terminated by 0 */
    size_t seqlen;
} hm_val;

static inline const hm_val *hm_resolvev(const hm_val *v, hm_state st) {
    while (v && v->kind == HK_CASE) v = hm_expr_eval(v->cond, st) ? v->then : v->els;
    return v;
}

/* Which half of a two-mode IME a layout belongs to. Data, not code: the
 * Android settings window splits its layout list on this (issue #12), and a
 * front-end that guessed from the name would drift from the file. */
typedef enum { HM_MODE_HANGUL = 0, HM_MODE_LATIN = 1 } hm_layout_mode;

typedef struct {
    int schema;
    char id[64];
    hm_layout_mode mode;
    char name_en[128];
    char name_ko[128];
    hm_engine_t type;
    bool supports_case;
    bool jongonly_fresh; /* modern ssang pairs need G after jong-only syllable (symbols/yethangul) */
    bool supported;
    /* Derived from this layout's own keys and combination table at load time
     * (schema_loader.c compute_capability), never declared: a layout that emits
     * conjoining jamo can be judged at all, and one that emits jamo outside the
     * modern 19/21/28 needs the widened rule. */
    bool composes_hangul;
    bool old_hangul;
    bool old_hangul_structural; /* old_hangul and emits an archaic choseong */
    int flags[128]; /* user flags from preprocessing defaults */
    bool key_is_base[128]; /* schema base key ids from the layout's "keys" map
                            * (resolved shifted chars live in keys[] too) */
    hm_val keys[128]; /* char -> resolved value (kind NONE = absent) */
    hm_combo *combo;
    size_t ncombo;
} hm_layout;

struct hunmin_ctx {
    hm_layout *layouts;
    int n;
    /* Data directory this context was created from, or NULL when the caller
     * passed no explicit dirs (env HUNMIN_DATA_PATH / build default was used).
     * The suggest layer prefers this over the env var so a frontend that hands
     * the engine an explicit path -- the Android IME, which runs in an app
     * sandbox where HUNMIN_DATA_PATH is not set -- gets Hanja/idiom/krdict
     * tables from the same directory as its layouts. Copied, so the caller may
     * free its buffer; NUL-terminated. */
    char *data_dir;
    /* The B3 data gate's answer, computed once per context (issue #169): the
     * modes word list found through hm_data_dirs is the data the automatic
     * Hangul/English switch needs, and its presence decides whether the switch
     * can be enabled at all. 0 = not asked yet, 1 = present and a word list,
     * -1 = no searched directory holds one, -2 = installed but not a word list
     * (malformed, or a file of another shape). The context outlives the ics and
     * layers built from it, so this is the cheapest place the answer can live:
     * a frontend drawing a settings row and the option writer must not disagree,
     * and a per-call search would hammer the filesystem on every key. */
    int modes_data;
    /* Shared lazy candidate data (candidate.c); owned by the context, NULL
     * until prepare/refresh loads libhunmin/data/candidate. */
    struct hm_cand_data *cand;
    /* Shared shipped English dictionary parsed once per context (#482). */
    struct hm_wordset *english_shared;
    int english_shared_tried;
    /* Cached combined autoswitch data status (0..5). */
    int autoswitch_status;
    int autoswitch_status_set;
    /* Cached candidate-data availability status (#308): core data once, and
     * up to 16 queried (surface, layout) pairs. */
    int candidate_core_status;
    int candidate_core_status_set;
    struct {
        char surface[16];
        char layout[64];
        int status;
    } candidate_pair_cache[16];
    int candidate_pair_cache_n;
};

#define STR_CAP 64 /* ucschar buffer capacity (libhangul parity) */
#define UTF8_CAP 256 /* getter output capacity */

/* The cap on the word the shared buffered layer holds (docs/SPEC-MODES.md
 * §ReqMode4, ruled 2026-11-01). The preedit a frontend is asked to render grows
 * with the word, so the layer's own buffer is bounded: past this many BYTES of
 * UTF-8 the first half of the word is committed and the tail stays. Bytes rather
 * than characters, because what is being bounded is an allocation.
 *
 * 256 B is 85 syllables and 10.7x the longest form the shipped English oracle
 * knows (24 characters, 0 of 118,150 forms exceed it); reaching it takes ~256
 * consecutive letter keys with no space and no symbol. Configurable at runtime
 * through the layer's "word_cap" option (bytes, 0 = no cap); the value is the
 * maintainer's (2026-11-01). `tools/modes-boundary-probe.py buffer` is the probe
 * a new value would be derived from; `docs/MODES-MEASUREMENT.md` keeps the method
 * and the readings that chose it are history. */
#define WORD_CAP 256

typedef struct {
    ucschar cho, jung, jong;
    uint8_t jvar;
    ucschar stack[12];
    int index;
} hm_buf_t;

/* The input context state lives here rather than in ic.c because the shared
 * buffered/syllable layer (buffered_preedit.c) must read it: hunmin_buffered_preedit_peek_key copies
 * an ic by value to answer a platform "test" phase without consuming the key
 * (issue #128). Internal to the library -- never in the ABI. */
struct hunmin_ic {
    hm_layout *L;
    /* The context the ic was built from. Needed by the option writer that cannot
     * be honoured on every install: `autoswitch` needs the modes word list, and
     * the list is FOUND through the context's data dirs (hm_data_dirs), so the
     * ic must be able to name them without a second search of its own (issue
     * #169). Borrowed: hunmin_ic_new() requires the ctx to outlive the ic, the
     * same rule ic->L already has. */
    const hunmin_ctx *ctx;
    hm_buf_t b;
    ucschar commit[STR_CAP], preedit[STR_CAP];
    char commit8[UTF8_CAP], preedit8[UTF8_CAP];
    /* External-text passthrough output (hunmin_ic_commit_text). Not one of the
     * fixed buffers above: voice text is unbounded, and the point of the call is
     * that a sentence is not truncated to a syllable's worth. Owned, freed with
     * the ic, and handed out under the same lifetime rule as commit8. */
    char *ext8;
    size_t extcap;
    uint32_t T; /* symbol-tier state (0/101..103) */
    int caps; /* Caps Lock (expression var P) */
    /* ReqMode13's one on/off state for the automatic Hangul/English switch.
     * Lives on the ic (the engine's state holder) and is carried across the
     * layer's ic re-creation in attach_ic(), so a language toggle cannot lose a
     * preference the settings UI just wrote. 0 = OFF, the B3 default. */
    int autoswitch;
    int flag_ovr[128]; /* 전처리수식 override (w/W/z/h/H), -1 = layout */
    int flags_eff[128]; /* effective flags seen by expressions */
    bool opt_auto_reorder; /* libhangul ic_new defaults */
    bool opt_combi_on_double; /* false */
    bool opt_non_choseong_combi; /* true */
};

/* schema_loader.c */
hunmin_ctx *hm_data_load(const char *const *dirs, int ndirs);
void hm_data_free(hunmin_ctx *ctx);
/* Shifted form of a US-QWERTY base character under the loader's map (0 when
 * there is none); used by hunmin_ic_process_key so the case endpoint has one
 * home. Not exported in the ABI. */
uint32_t hm_shifted_of(uint32_t base);
/* Clear composition/preedit state while preserving option values (caps,
 * autoswitch, preprocessing overrides); used by candidate_choose and by
 * hunmin_ic_reset, which additionally restores layout flag defaults. */
void hm_ic_clear_composition(hunmin_ic *ic);
/* Restore an exact pre-key engine composition state (FE18 snapshot pop,
 * docs/DESIGN-BACKSPACE-SNAPSHOT.md §2.1): sets b/T and rebuilds the rendered
 * preedit without replaying keys. */
void hm_ic_restore_composition(hunmin_ic *ic, const hm_buf_t *b, uint32_t T);

/* Split a colon-joined data-dir list without strtok, and Windows-drive-aware:
 * the ':' in "C:/x" is a drive marker, not a separator, so "C:/a" must never
 * split into "" and "/a". The rule is positional -- a ':' right after the
 * token's first character when that character is an ASCII letter and the next
 * char is '/' or '\\' is kept, every other ':' separates. Used by both
 * hm_data_load (schema_loader.c) and hm_data_dirs (below);
 * the recorded ctx->data_dir rejoins with ':' and re-parses consistently.
 * Returns the number of dirs (0..max); buffer must be writable and is NUL-
 * terminated in place. */
int hm_split_dirs(const char *env, char *buf, size_t bufsz, const char *dirs[], int max);

/* The SEARCH every data subdirectory goes through, in one place: ctx->data_dir
 * when the caller built the context from explicit dirs, else HUNMIN_DATA_PATH,
 * else the build's default. Colon-separated, split by hm_split_dirs. The
 * returned pointers live in a static buffer and are valid until the next call.
 * Shared by the suggest tables (candidate_tables.c) and the english word set
 * (wordset.c) so a frontend that handed the engine a data dir finds every
 * directory the same way -- a per-loader search is how two data dirs disagree. */
int hm_data_dirs(const hunmin_ctx *ctx, const char *const **out);

/* wordset.c -- the english word set behind ReqMode8's `english_valid`
 * (docs/SPEC-MODES.md, ruling 2026-11-01: hunspell en_US base + user words).
 * Internal: the ABI surface is the hunmin_buffered_preedit_english* wrappers in
 * buffered_preedit.c, so this stays out of hunmin.h. */
typedef struct hm_wordset hm_wordset;
hm_wordset *hm_wordset_new(void);
hm_wordset *hm_wordset_clone(const hm_wordset *src);
void hm_wordset_retain(hm_wordset *w);
void hm_wordset_free(hm_wordset *w);
/* 1 loaded, -1 absent (a normal state under B3's data gate), 0 a malformed
 * file -- a broken JSON list must not read as "no english words exist". */
int hm_wordset_load_json(hm_wordset *w, const char *path);
/* The same load for the SHIPPED list, resolved through hm_data_dirs the way
 * hanja/krdict/idioms are: the caller names no path, so the file is found
 * wherever the frontend's data dirs say, and a machine with no dictionary is
 * -1 rather than a silent empty set. */
int hm_wordset_load_shipped(hm_wordset *w, const hunmin_ctx *ctx);
/* The B3 data gate's presence answer, on the SAME search (issue #169): 1 when a
 * searched directory holds `modes/en-US.json` and it parses as a word list, -1
 * when none does, -2 when one does and it does not parse as one. Cached on the
 * context, so a settings row and the option writer cannot get two answers and a
 * key path pays no filesystem search. A presence probe, not a load: it builds no
 * set, so the answer costs a parse rather than 118k hash inserts. Interior
 * header only -- the ABI surface is hunmin_ctx_autoswitch_data_present(). */
int hm_modes_data_present(hunmin_ctx *ctx);
int hm_wordset_load_words(hm_wordset *w, const char *path);
int hm_wordset_add(hm_wordset *w, const char *word);
int hm_wordset_has(const hm_wordset *w, const char *word);
int hm_wordset_has_local(const hm_wordset *w, const char *word);
int hm_wordset_ready(const hm_wordset *w);
/* Shared shipped English dictionary (parsed once per ctx) and its sorted
 * array for Latin completion lookups. Internal. */
hm_wordset *hm_wordset_shared(hunmin_ctx *ctx);
const char *const *hm_wordset_sorted(const hm_wordset *w, size_t *n);
int hm_wordset_is_user_overlay(const hm_wordset *w);

/* Shared word-recognition result (#482). */
typedef struct hm_recog_info {
    bool recognized;
    unsigned sources;         /* bitmask, internal */
    const char *source_kind;  /* lexicon|dictionary|command|compound|ending|user|mixed|other */
    char parts[256];
} hm_recog_info;
int hangul_valid_for(const hunmin_buffered_preedit *l, const char *text);
/* Pure layout replay slice for the deferred mixed worker (#339): replays the
 * raw (base, shift) pair slice on a cloned immutable layout with no context,
 * layer or lazy load. Caller frees the returned UTF-8 string (NULL alloc fail). */
char *hm_ic_replay_layout_slice(const hm_layout *L, const uint32_t *pairs,
                                size_t start, size_t count);
int hm_recog_latin(const hunmin_buffered_preedit *l, const char *reading, hm_recog_info *out);
int hm_recog_korean(const hunmin_buffered_preedit *l, const char *reading, hm_recog_info *out);
int hm_recognition_load(hunmin_ctx *ctx);
int hm_autoswitch_data_status(hunmin_ctx *ctx);
int hm_cand_recognition_ready(const hunmin_buffered_preedit *l);
void hm_recognition_rules_symbol_prefixes(const hunmin_buffered_preedit *l, const char **out, int *n);
int hm_cand_user_caps(const hunmin_ctx *ctx, int *max_line, int *max_file,
                      int *max_entries, int *prefix_cap);
int hm_wordset_load_words_caps(hm_wordset *w, const char *path,
                               int max_line, int max_file, int max_entries);

/* candidate.c -- shared candidate model (FE24, docs/DESIGN-CANDIDATE-MODEL.md).
 * The context-shared read-only data is opaque; its free is wired into
 * hm_data_free(). */
#include <stdbool.h>
struct hm_cand_data;
void hm_cand_data_free(struct hm_cand_data *d);

/* FE18 word-mode state restoration (issue #458): the engine state that produced
 * one committed syllable of `word`. Before a key that starts a new syllable, the
 * engine commits the previous syllable into `word`; the record keeps the
 * composition state (including its jamo stack and variant flag) so a BackSpace
 * that empties the engine can re-open the last syllable without replaying keys.
 * Only Hangul syllables with an engine state get a record; literals do not. */
typedef struct {
    size_t start, end; /* byte span in `word` */
    size_t key_index;  /* candidate key count when this span was appended */
    hm_buf_t b;        /* engine composition state that rendered this syllable */
} word_comp_state;

/* FE18 per-key snapshot record (docs/DESIGN-BACKSPACE-SNAPSHOT.md §2.1):
 * fixed-size POD carrying lengths/counters and engine composition state only.
 * Bytes of append-only word/state/key/prefix arrays are never duplicated; a pop
 * truncates to these lengths. history_lost is a layer-level monotonic marker,
 * deliberately not a record field. */
typedef struct {
    hm_buf_t b;
    uint32_t T;
    size_t wordlen;
    size_t nstates;
    size_t keylen;
    bool keys_unreliable;
    int judged;
    int judge_run;
    int judge_verdict;
    int judge_shown;
    unsigned judge_epoch;
    size_t cand_nwkeys;
    bool cand_keys_bad;
    size_t cand_prefix_len;
    int cand_prefix_valid;
} hm_snapshot;

struct hunmin_buffered_preedit {
    hunmin_ctx *ctx; /* borrowed: the caller owns the context */
    char *hangul_id; /* owned copies: a frontend's ids may be freed */
    char *latin_id; /* NULL when this frontend has one language only */
    int commit_policy; /* HUNMIN_COMMIT_* */
    bool hangul_mode;
    hunmin_ic *ic;
    char *word; /* buffered word (UTF-8), only used in BUFFERED mode */
    size_t wordlen, wordcap;
    word_comp_state *states; /* per committed syllable engine states, sorted by start */
    size_t nstates, statecap;
    /* FE18 snapshot stack (#509): fixed-size per-key records; storage reused,
     * bounded by SNAPSHOT_MAX_ENTRIES/SNAPSHOT_MAX_BYTES and owned by the layer. */
    hm_snapshot *snaps;
    size_t nsnaplen, snapcap;
    /* Layer-level monotonic marker: older layer-held history was evicted or a
     * record/baseline allocation failed; never saved/restored per record. */
    bool history_lost;
    /* Explicit display epoch for judge_timing/judge_hold option changes. */
    unsigned judge_epoch;
    size_t cap; /* WORD_CAP by default; 0 = no cap (option "word_cap", ReqMode4) */
    char *commit_out; /* returned strings, owned, valid until the next call */
    size_t commitcap;
    char *preedit_out;
    size_t preeditcap;
    /* MODES-key-assignment function->chord mapping + host (docs/SPEC-MODES.md §MODES-key-assignment;
     * DESIGN-CORE.md#modes-key-assignment-special-function-chords). Zero = not bound. */
    unsigned special_mods[HUNMIN_SPECIAL_LIMIT];
    hunmin_special_host special_host;
    bool special_host_set;
    hm_wordset *english; /* the modes judgement's data (ReqMode8); NULL until asked for */
    /* ReqMode8 judgement (DESIGN-CORE.md#r8-judgement--judge_boundary-implementation):
     * -1 none, else HUNMIN_LANGUAGE_*; read once by take_judgement(). */
    int judged;
    /* ReqMode8/3 readings (DESIGN-CORE.md#r8-정정-23-readings-and-validity). */
    uint32_t *keys; /* (base,shift) slots, word in flight */
    size_t keylen, keycap;
    /* FE18: a BackSpace removed a finished syllable from `word`, so the key log
     * no longer describes the word on screen (a delete cannot un-press the keys
     * that produced the text). Readings are not taken for the rest of the word. */
    bool keys_unreliable;
    /* MODES-display-flicker judge_timing (DESIGN-CORE.md#modes-display-flicker-judged-display-judge_timing):
     * 1=per key (default), 0=boundary only. */
    int judge_timing;
    /* MODES-display-flicker display stability (issue #295): how many EXTRA keys of the same verdict
     * the per-key display waits for before it adopts a changed judgement. 0 =
     * adopt at once (the ruled default's rendering), N>0 = wait for N+1 agreeing
     * keys. Display only: the boundary judgement and the delivered text are the
     * same at every value, which is why the flip count can move at an equal pool
     * share. */
    int judge_hold;
    int judge_run;     /* consecutive keys whose verdict equalled judge_verdict */
    int judge_verdict; /* last key's verdict: 1 = the other language, 0 = the mode's, -1 = none */
    int judge_shown;   /* what the last render showed: 1 = the other language, 0 = the mode's */
    char *judged_out; /* the per-key display's reading, owned */
    size_t judgedcap;
    /* MODES-symmetric-rule/ReqMode8 replayed readings (DESIGN-CORE.md#r8-정정-23-readings-and-validity). */
    char *hangul_out;
    size_t hangulcap;
    char *latin_out; /* finished word's reading; "" while composing */
    size_t latincap;
    /* FE24 candidate state (candidate.c); NULL only if allocation failed. */
    struct hm_cand_layer *cand;
};

struct hm_cand_layer;
void hm_cand_layer_init(hunmin_buffered_preedit *l);
void hm_cand_layer_free(hunmin_buffered_preedit *l);
void hm_cand_invalidate(hunmin_buffered_preedit *l);
void hm_cand_on_key(hunmin_buffered_preedit *l, uint32_t base, uint32_t shift);
void hm_cand_on_delivered(hunmin_buffered_preedit *l, const char *text);
void hm_cand_on_take_word(hunmin_buffered_preedit *l, const char *text);
void hm_cand_on_boundary(hunmin_buffered_preedit *l, const char *flushed, bool delivered_hangul);
void hm_cand_on_backspace(hunmin_buffered_preedit *l);
void hm_cand_on_reset(hunmin_buffered_preedit *l);
void hm_cand_on_external_text(hunmin_buffered_preedit *l);
void hm_cand_on_layout_change(hunmin_buffered_preedit *l);
void hm_cand_on_word_flush_half(hunmin_buffered_preedit *l, const char *delivered);
bool hm_cand_select_binding(const hunmin_buffered_preedit *l, const hunmin_key_event *ev);
int hm_cand_choose_text(hunmin_buffered_preedit *l, int i, char **remainder_out, char **full_word_out);
void hm_cand_on_choose_done(hunmin_buffered_preedit *l, const char *full_word);
void hm_cand_on_delete_all(hunmin_buffered_preedit *l);
int hm_cand_prefix_empty(const hunmin_buffered_preedit *l);
size_t hm_cand_key_count_now(const hunmin_buffered_preedit *l);
void hm_cand_save_snapshot_state(const hunmin_buffered_preedit *l,
                                 size_t *nwkeys, bool *keys_bad,
                                 size_t *prefix_len, int *prefix_valid);
void hm_cand_restore_snapshot_state(hunmin_buffered_preedit *l,
                                    size_t nwkeys, bool keys_bad,
                                    size_t prefix_len, int prefix_valid);
uint32_t hm_cand_lexicon_count(const hunmin_buffered_preedit *l);
const char *hm_cand_lexicon_word(const hunmin_buffered_preedit *l, uint32_t word_id);
uint32_t hm_cand_lexicon_count_loaded(const hunmin_buffered_preedit *l);
const char *hm_cand_lexicon_word_loaded(const hunmin_buffered_preedit *l,
                                        uint32_t word_id);
void hm_cand_set_provider_detach(hunmin_buffered_preedit *l,
                                 void (*cb)(void *, hunmin_buffered_preedit *),
                                 void *user);
void hm_cand_clear_list(hunmin_buffered_preedit *l);
void hm_cand_on_user_words_changed(hunmin_buffered_preedit *l);
bool hm_cand_set_option(hunmin_buffered_preedit *l, const char *name, int value);
bool hm_cand_get_option(const hunmin_buffered_preedit *l, const char *name, int *out);

/* Internal hooks used by candidate.c from buffered_preedit.c. */
const char *hm_layer_set_commit(hunmin_buffered_preedit *l, const char *s);
void hm_layer_word_clear(hunmin_buffered_preedit *l);
/* Clear/rebind the FE18 snapshot stack for a clean generation (boundary,
 * choose, reset, external text, layout/mode change, delete-all). */
void hm_layer_history_clear(hunmin_buffered_preedit *l);

#endif
