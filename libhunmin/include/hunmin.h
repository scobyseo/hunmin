#ifndef HUNMIN_H
#define HUNMIN_H

/* libhunmin — portable Hangul input engine. LGPL-2.1+ (see LICENSE).
 * ABI policy: append-only; layout identity is always a string. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_ABI_VERSION 1

/* Export macros for shared library visibility.
 * On Windows, symbols are NOT exported by default — an explicit
 * __declspec(dllexport) is required when building the DLL and
 * __declspec(dllimport) when consuming it. On Linux/gcc, default
 * visibility already exports everything, but the attribute makes
 * the intent explicit and survives a -fvisibility=hidden build. */
/* A static consumer defines HUNMIN_STATIC so HUNMIN_EXPORT is empty.
 * dllimport on a symbol defined in the archive asks the linker for the
 * __imp_ thunks the archive does not contain. */
#if defined(_WIN32) || defined(__CYGWIN__)
#ifdef HUNMIN_STATIC
#define HUNMIN_EXPORT
#elif defined(HUNMIN_BUILDING_DLL)
#define HUNMIN_EXPORT __declspec(dllexport)
#else
#define HUNMIN_EXPORT __declspec(dllimport)
#endif
#else
#define HUNMIN_EXPORT __attribute__((visibility("default")))
#endif

HUNMIN_EXPORT const char *hunmin_version_string(void);
HUNMIN_EXPORT int hunmin_abi_version(void);

/* Compose modern conjoining jamo in `in` to precomposed syllables (Unicode
 * NFC for Hangul) into `out`. The engine emits conjoining jamo (issue #239);
 * a frontend that wants modern precomposed syllables calls this before
 * displaying/delivering. Archaic jamo, compatibility jamo, fillers and
 * non-Hangul bytes are copied unchanged; a mixed syllable such as
 * 하 + ᇙ composes its modern L+V portion to 하 and keeps ᇙ.
 * Returns the byte length written (NUL not included), or -1 on NULL args,
 * cap 0, or a cap too small for the output. Output is never longer than input
 * bytes with modern jamo, so cap = strlen(in) + 1 always fits. */
HUNMIN_EXPORT int hunmin_text_precompose(const char *in, char *out, size_t cap);

typedef struct hunmin_ctx hunmin_ctx;
typedef struct hunmin_ic hunmin_ic;

/* Create a context scanning layout/compose JSON from ndirs search paths
 * (each dir contains layouts and compose json files, see docs/SPEC-SCHEMA.md).
 * dirs may be NULL/empty -> env HUNMIN_DATA_PATH (colon-separated).
 * Returns NULL if no valid layout is found. */
hunmin_ctx *hunmin_ctx_new(const char *const *dirs, int ndirs);
void hunmin_ctx_free(hunmin_ctx *ctx);

int hunmin_ctx_layout_count(const hunmin_ctx *ctx);
const char *hunmin_ctx_layout_id(const hunmin_ctx *ctx, int i);
/* lang: "en"|"ko"|NULL(=en). */
const char *hunmin_ctx_layout_name(const hunmin_ctx *ctx, int i, const char *lang);
/* Whether the MODES JUDGEMENT can decide on this layout at all. 1 when the
 * layout composes Hangul — i.e. its keys emit conjoining jamo — and 0 for the
 * ones that do not (the Latin half: us-qwerty, dvorak, colemak), where a buffer
 * has no syllables for the judgement to be right or wrong about.
 *
 * Derived at load time from the layout's own keys and combination table, never
 * declared in the file: a new layout cannot forget to say so, and the answer
 * cannot drift from the data it is about. */
HUNMIN_EXPORT bool hunmin_ctx_layout_autoswitch_capable(const hunmin_ctx *ctx, int i);

/* B3 data gate for enabling autoswitch (SPEC-MODES ReqMode13 / §ReqMode8;
 * SPEC-SCHEMA §Shared recognition data; issue #482). 1 only when both the
 * modes word list (modes/en-US.json, hunmin-en-us component) and the candidate
 * recognition data (lexicon.bin, recognize-rules.json, recognize-latin.bin,
 * recognize-ko.bin, derived-ko.bin; hunmin-data component) are present and
 * minimally valid. Cached once per context. Equivalent to
 * hunmin_ctx_autoswitch_data_status(ctx) == HUNMIN_AUTOSWITCH_DATA_READY.
 * Distinct from hunmin_ctx_layout_autoswitch_capable() (layout emits jamo). */
HUNMIN_EXPORT bool hunmin_ctx_autoswitch_data_present(const hunmin_ctx *ctx);

/* Combined autoswitch data status (SPEC-MODES §ReqMode8, SPEC-SCHEMA §Shared
 * recognition data, issue #482). Modes data is checked before recognition data;
 * missing is reported before broken within each component. */
#define HUNMIN_AUTOSWITCH_DATA_READY 0
#define HUNMIN_AUTOSWITCH_DATA_MODES_MISSING 1
#define HUNMIN_AUTOSWITCH_DATA_MODES_BROKEN 2
#define HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING 3
#define HUNMIN_AUTOSWITCH_DATA_RECOGNITION_BROKEN 4
#define HUNMIN_AUTOSWITCH_DATA_ERROR 5
HUNMIN_EXPORT int hunmin_ctx_autoswitch_data_status(const hunmin_ctx *ctx);

/* 1 when this layout can emit a jamo outside the modern 19/21/28 — the 옛글
 * layouts. Judge those with hunmin_hangul_valid_old() and everything else with
 * hunmin_hangul_valid(); using the wide rule where the layout cannot produce
 * such a buffer only makes the check weaker.
 *
 * Two routes reach the archaic jamo and both are measured from the data, not
 * assumed: a key row that maps straight to one (dubeolsik-yet's shift row,
 * sin3-p2-basic's 아래아 ᆞ) and a combination table that produces one
 * (sin3-p2-yet, whose keys are modern). */
HUNMIN_EXPORT bool hunmin_ctx_layout_old_hangul(const hunmin_ctx *ctx, int i);

/* true when this build's engine can instantiate the layout. */
HUNMIN_EXPORT bool hunmin_ctx_layout_supported(const hunmin_ctx *ctx, int i);
/* "hangul" | "latin" — which half of a two-mode IME this layout belongs to,
 * read from the layout JSON's "mode" field (docs/SPEC-SCHEMA.md). NULL for an
 * out-of-range index. A layout without the field reports "hangul", and so does
 * one whose value is not one of the two; tools/doctor.py is what makes a
 * misspelling fail the build instead. */
const char *hunmin_ctx_layout_mode(const hunmin_ctx *ctx, int i);

/* Returns NULL for unknown id or unsupported engine (e.g. romaja until P1b+). */
hunmin_ic *hunmin_ic_new(hunmin_ctx *ctx, const char *layout_id);
void hunmin_ic_free(hunmin_ic *ic);

/* Feed one US-QWERTY character event: case encodes shift, 0x08 is
 * backspace (identical convention to libhangul / tests/golden traces).
 * Returns true when consumed by the engine. */
bool hunmin_ic_process(hunmin_ic *ic, uint32_t ch);

/* Feed one key event as the unshifted US-QWERTY base plus the Shift bit; the
 * engine owns the case endpoint, including the dual-convention rule for a
 * caller that already resolved the character. The rule is specified once in
 * `docs/SPEC-P2.md` §IC input entry points; `hunmin_ic_process` stays
 * byte-for-byte valid for the callers that hand over a resolved character. */
bool hunmin_ic_process_key(hunmin_ic *ic, uint32_t base, uint32_t shift);

/* Predicts whether hunmin_ic_process_key(ic, base, shift) would be consumed,
 * WITHOUT changing ic: the return value is the same, and the commit, preedit,
 * tier and option state are left exactly as they were. A frontend that must
 * answer a platform "test" phase before the real key event uses this; it is a
 * read of the engine state, not a second engine and not a queued event. */
HUNMIN_EXPORT bool hunmin_ic_peek_key(const hunmin_ic *ic, uint32_t base, uint32_t shift);

/* UTF-8 of what the last hunmin_ic_process produced; a destructive read
 * (cleared on read — deliver it once, it will not repeat), "" if none.
 * Valid until the next hunmin_ic_* call on this ic.
 * preedit is non-destructive (state display, re-readable). */
const char *hunmin_ic_commit(hunmin_ic *ic);
const char *hunmin_ic_preedit(hunmin_ic *ic);

/* "caps" -> Caps Lock state for expression var P (yethangul modes).
 * "w"/"W"/"z"/"h"/"H" -> 전처리수식 override (pat.im/1136 §2-6), cleared by
 * hunmin_ic_reset (layout defaults return).
 * "autoswitch" -> ReqMode13 automatic Hangul/English switch state (SPEC-MODES
 * ReqMode13): OFF on a fresh ic, NOT cleared by hunmin_ic_reset (preference).
 * ON is refused (false, value left 0) when hunmin_ctx_autoswitch_data_present()
 * is 0 (B3 gate; DESIGN-CORE.md#b3-autoswitch-data-gate-and-default); OFF is
 * always accepted. Distinguish refusal from unknown name via get_option(). */
bool hunmin_ic_set_option(hunmin_ic *ic, const char *name, int value);

/* Reads back what hunmin_ic_set_option() writes; the same names, one home. The
 * frontends' settings surfaces read the value through this instead of keeping a
 * copy (ReqMode13: a per-frontend settings store is what this state exists to
 * avoid). Returns false for a name the engine does not know and leaves *out
 * untouched; the w/W/z/H/h overrides answer -1 for "not overridden, the layout
 * default", which is a value and not an unknown name. */
bool hunmin_ic_get_option(const hunmin_ic *ic, const char *name, int *out);

void hunmin_ic_reset(hunmin_ic *ic); /* drop composition silently */
const char *hunmin_ic_flush(hunmin_ic *ic); /* commit in-flight syllable */

/* --- External text pass-through (PLAN.md invariant 5) ---
 *
 * Text from outside the keyboard reaches the client as-is: not composed, no
 * buffer/tier/전처리수식 state touched, and any in-flight composition is
 * committed first so the two arrive in the order they were produced.
 *
 * Unlike hunmin_ic_commit() the text is neither routed through the 64-char
 * engine buffer nor truncated (STR_CAP is a libhangul-parity artefact of
 * single-keystroke composition). The returned string is owned by the ic and
 * stays valid until the next hunmin_ic_* call on it. Returns "" (never NULL) for
 * a NULL ic, empty text, or malformed UTF-8 — rejected, not committed. */
const char *hunmin_ic_commit_text(hunmin_ic *ic, const char *text);

/* --- Hanja candidates (P3) ---
 *
 * Lookup is by the whole Hangul syllable or word, never by a single
 * character, and never reads surrounding text: the three tables are
 * keyed by the committed Hangul itself (docs/SPEC-SCHEMA.md "Hanja
 * files"). Order is upstream frequency order, not re-derived.
 *
 * Returns the number of candidates now visible, 0 when the input is not
 * in any table or no table was loaded. Candidates are addressed by
 * index, 0-based, and stay valid until the next hunmin_suggest_* call on
 * this ctx -- the same lifetime rule as hunmin_ic_commit(). The ic is not
 * consulted: a candidate list depends only on ctx and the lookup text. */

int hunmin_suggest_count(hunmin_ctx *ctx, const char *hangul);

/* i in [0, count). Out of range, or NULL ctx -> "" (never NULL), so a
 * frontend can render unconditionally. */
const char *hunmin_suggest_text(hunmin_ctx *ctx, int i);
const char *hunmin_suggest_detail(hunmin_ctx *ctx, int i);

/* "hanja" | "idiom" | "word" | "hangul" -- which table a candidate came
 * from ("hangul" is the round's buffer itself, offered first by the prefix
 * lookup), or "" if out of range. Lets a frontend label the list without
 * inferring it from the text. */
const char *hunmin_suggest_kind(hunmin_ctx *ctx, int i);

/* --- Hanja prefix conversion (FE21, issue #301) ---
 *
 * hunmin_suggest_prefix() fills the same list for the longest dictionary match
 * of `hangul` instead of requiring an exact key. Candidate 0 is `hangul`
 * itself, kind "hangul": choosing it keeps the buffer as typed. Every candidate
 * reports how many UTF-8 bytes of `hangul` it covers (hunmin_suggest_consumed),
 * so a frontend replaces exactly that span and keeps the rest composing.
 *
 * hunmin_suggest_step() moves the match to the next shorter (-1) or longer
 * (+1) prefix that has candidates, in the same session, and returns the list
 * size (unchanged at either end). hunmin_suggest_cancel() discards the session
 * and empties the list. All of them share the lifetime rule above: results are
 * valid until the next hunmin_suggest_* call. */
int hunmin_suggest_prefix(hunmin_ctx *ctx, const char *hangul);
int hunmin_suggest_step(hunmin_ctx *ctx, int delta);
int hunmin_suggest_cancel(hunmin_ctx *ctx);

/* UTF-8 bytes of `hangul` covered by candidate i, 0 when out of range. */
int hunmin_suggest_consumed(hunmin_ctx *ctx, int i);

/* --- FE21 conversion session (issues #301, #303) ---
 *
 * The frontend-neutral state of one partial-Hanja conversion: the current
 * round's buffer, the converted prefixes chosen so far, and the uncovered
 * remainder. The engine already owns the span (hunmin_suggest_consumed) and
 * stepping (hunmin_suggest_step); this owns the split, so no frontend has to
 * re-derive which bytes a selection covers or how the remainder is sliced.
 *
 * A session starts with a round (begin), converts a span (select), and ends by
 * consuming the buffer (select returns 0), by keeping what is shown (finish),
 * or by undoing every round (cancel). The layer is never touched here: the
 * caller resets its own layer and commits display() when a session ends with
 * text. While a session is active, display() is what the client should show
 * (converted prefix + remainder); round() is the uncovered Hangul of the
 * current round.
 *
 * Lifetime: the returned strings are owned by the session and stay valid until
 * the next hunmin_conversion_* call on it (the same rule as hunmin_suggest_*). */
typedef struct hunmin_conversion hunmin_conversion;

HUNMIN_EXPORT hunmin_conversion *hunmin_conversion_new(hunmin_ctx *ctx);
HUNMIN_EXPORT void hunmin_conversion_free(hunmin_conversion *conv);

/* Start a round on `buffer` (the text the candidate list is for). Returns the
 * candidate count from hunmin_suggest_prefix, 0 when none (the session is then
 * idle). Calling it again drops any previous session. */
HUNMIN_EXPORT int hunmin_conversion_begin(hunmin_conversion *conv, const char *buffer);

/* Apply `text` covering `consumed` UTF-8 bytes of the current round. Returns
 * the next round's candidate count when Hangul is left over (the list is the
 * remainder's round and the caller refreshes it), 0 when the session finished
 * (display() is the text to deliver), -1 when `text` is empty or no round is
 * open (nothing changed). */
HUNMIN_EXPORT int hunmin_conversion_select(hunmin_conversion *conv, const char *text, int consumed);

/* End an active session keeping what is shown. Returns the text to deliver,
 * or NULL when no round had been chosen (the composition is untouched). */
HUNMIN_EXPORT const char *hunmin_conversion_finish(hunmin_conversion *conv);

/* Undo every round: the session ends with nothing to deliver and the engine's
 * suggest list is emptied. The caller restores its layer's own display. */
HUNMIN_EXPORT void hunmin_conversion_cancel(hunmin_conversion *conv);

/* Non-zero once at least one round has been chosen. */
HUNMIN_EXPORT int hunmin_conversion_active(const hunmin_conversion *conv);

/* What the client should show: converted prefix + remainder while active, the
 * finished text after finish/select ended a session, "" otherwise. */
HUNMIN_EXPORT const char *hunmin_conversion_display(const hunmin_conversion *conv);

/* The current round's uncovered Hangul, "" when no round is open. */
HUNMIN_EXPORT const char *hunmin_conversion_round(const hunmin_conversion *conv);

/* --- Reverse Hanja selection (FE22, issue #389) ---
 *
 * hunmin_suggest_reverse() fills the same candidate list for Hanja `hanja`
 * (one character or a multi-character word): each candidate's text is one
 * Hangul reading to insert, its detail is the table's gloss/meaning, and its
 * kind names the source table ("hanja", "word", "idiom"). The existing
 * hunmin_suggest_text/detail/kind/consumed accessors read the list; consumed
 * is the whole input in UTF-8 bytes, because choosing a reading replaces the
 * whole selection. Ambiguous Hanja offer every reading in table order (hanja,
 * then krdict, then idioms), with duplicate readings collapsed to the first;
 * krdict affix markers ("-수", "수-") are trimmed so every candidate is text
 * that can replace the selection. Returns 0 for an unknown string, empty/NULL
 * input, or a NULL ctx; never NULL. */
int hunmin_suggest_reverse(hunmin_ctx *ctx, const char *hanja);

/* --- Per-editor snapshot of the shared suggest list/session (FE23) ---
 *
 * The suggest/prefix/conversion API uses one process-wide list/session per
 * process. A frontend that preserves more than one editor/context parks and
 * restores that state around focus/document switches so another editor's Hanja
 * activity cannot overwrite the preserved candidate list or prefix session.
 * Save copies the current list and prefix session; restore replaces them (the
 * caller's conversion session objects stay per-editor); free releases the
 * snapshot. */
typedef struct hunmin_suggest_state hunmin_suggest_state;
HUNMIN_EXPORT hunmin_suggest_state *hunmin_suggest_state_save(hunmin_ctx *ctx);
HUNMIN_EXPORT int hunmin_suggest_state_restore(hunmin_ctx *ctx, const hunmin_suggest_state *state);
HUNMIN_EXPORT void hunmin_suggest_state_free(hunmin_suggest_state *state);

/* --- Shared buffered / syllable preedit object (issue #128)
 *
 * One level above hunmin_ic, not a second engine: it owns the word buffer and
 * answers the three questions `docs/DESIGN-FRONTEND.md` Part A §1 is stated
 * over (consumed / committed / preedit). Frontends map a physical key to
 * (base, shift) and render what this layer hands them.
 *
 * Two commit policies with identical text — BUFFERED commits the whole word at
 * the boundary, SYLLABLE commits each finalised syllable. The boundary is not
 * part of the contract; the concatenation is, and a declined key *is* the
 * boundary, so a frontend never needs to know when a word ends.
 */
typedef struct hunmin_buffered_preedit hunmin_buffered_preedit;

#define HUNMIN_COMMIT_AT_BOUNDARY 0
#define HUNMIN_COMMIT_PER_SYLLABLE 1

/* Which layout the layer is composing with (docs/DESIGN-FRONTEND.md Part A §4). */
#define HUNMIN_LANGUAGE_HANGUL 0
#define HUNMIN_LANGUAGE_LATIN 1

/* What one key produced. commit is what to insert now ("" if nothing), preedit
 * is what to display ("" if nothing). Both strings are owned by the layer and
 * stay valid until the next hunmin_buffered_preedit_* call on it - the same lifetime rule
 * as hunmin_ic_commit(). */
typedef struct hunmin_key_result {
    int consumed;
    const char *commit;
    const char *preedit;
} hunmin_key_result;

/* hangul_layout_id is required; latin_layout_id may be NULL for a frontend
 * with one language (then hunmin_buffered_preedit_toggle_language reports "not ours").
 * Returns NULL for an unknown/unsupported layout or a bad commit_policy. */
HUNMIN_EXPORT hunmin_buffered_preedit *hunmin_buffered_preedit_new(hunmin_ctx *ctx, const char *hangul_layout_id, const char *latin_layout_id, int commit_policy);
HUNMIN_EXPORT void hunmin_buffered_preedit_free(hunmin_buffered_preedit *l);

/* Feed one key. Returns 1 when consumed. out may be NULL when the caller only
 * needs the decision (a platform "test" phase). */
HUNMIN_EXPORT int hunmin_buffered_preedit_process_key(hunmin_buffered_preedit *l, uint32_t base, uint32_t shift, hunmin_key_result *out);

/* Predict hunmin_buffered_preedit_process_key()'s consumed answer without changing any state. */
HUNMIN_EXPORT int hunmin_buffered_preedit_peek_key(const hunmin_buffered_preedit *l, uint32_t base, uint32_t shift);

/* Commit the buffered word and the in-flight syllable now (focus loss, a
 * language toggle, an edit key). Returns the text to insert, "" if none. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_commit_word(hunmin_buffered_preedit *l);

/* The display string for the word in flight, without consuming a key: a
 * candidate window or a Hanja lookup asks between keys. Same lifetime rule as
 * above. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_display(hunmin_buffered_preedit *l);

/* The text the LAST hunmin_buffered_preedit_* call delivered for the client,
 * "" when nothing (a declined/non-committing key or a failed/stale candidate
 * choose clears it so an earlier delivery cannot be replayed; #515). It is the
 * out.commit field of that call, kept readable so a binding that cannot return
 * a struct through its own ABI (JNI: the Android adapter) reads the same answer
 * a C frontend gets. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_delivered(const hunmin_buffered_preedit *l);
HUNMIN_EXPORT void hunmin_buffered_preedit_reset(hunmin_buffered_preedit *l);

/* The layer's options. The ic's own names ("caps", "autoswitch") pass through;
 * three are the layer's, each specified in the SPEC: "word_cap" (bytes of UTF-8,
 * 0 = no cap; an overflow commits the word's first half and the tail keeps
 * composing — §ReqMode4), "judge_timing" (1 = judge at every key, the
 * flicker default; 0 = at the boundary only — §MODES-display-flicker) and "judge_hold" (issue #295,
 * §MODES-display-flicker: 0 = the per-key display adopts a changed judgement at once, the shipped
 * default; N>0 = it waits until the judgement has agreed for N+1 consecutive
 * keys, which removes one-key flashes at the cost of one key of display
 * latency). judge_timing and judge_hold change the display and never the
 * delivered text or the mode: a value of either moves no pool share. The
 * candidate model also reads the shared display options "candidate_shown_max"
 * (1..8, default 2: maximum shown candidates per round; the default 2 is a
 * #308 trial provisional default, not a ruling) and "candidate_show_exact"
 * (0/1, default 0: 0 hides an entry carrying DIST0_FIRST_ENTRY, 1 shows it);
 * they are presentation-only and do not invalidate the engine list. Selection
 * options "candidate_select_key_0".."_7" (0 unbound, printable US base key,
 * or 0x100+id for F1..F12; defaults F1/F2 then unbound),
 * "candidate_select_shift_0".."_7" (0/1) and the deprecated internal/test
 * legacy cursor "candidate_select_key"/"candidate_select_shift" are
 * routing-only and return true before invalidating the list;
 * "candidate_digit_select" is removed and rejected. A lowered word_cap
 * applies from the next key. Returns false for an unknown name or an
 * out-of-range value. */
HUNMIN_EXPORT bool hunmin_buffered_preedit_set_option(hunmin_buffered_preedit *l, const char *name, int value);

/* The layer's read of the same options: ReqMode13's settings surface asks this for
 * "autoswitch" and shows the answer, instead of keeping a copy of a state the
 * engine owns. Same contract as hunmin_ic_get_option() -- false for an unknown
 * name, *out untouched. The key that toggles it is
 * hunmin_buffered_preedit_special_chord(l, HUNMIN_SPECIAL_AUTOSWITCH), which is
 * also the engine's (a frontend never spells the chord itself). */
HUNMIN_EXPORT bool hunmin_buffered_preedit_get_option(const hunmin_buffered_preedit *l, const char *name, int *out);

/* Why autoswitch is off on this layer, if it is off for a reason the engine
 * itself imposes (issue #207): under HUNMIN_COMMIT_PER_SYLLABLE the buffer
 * delivers per syllable and autoswitch has nothing to hold, so the state is
 * forced off and this returns a string naming the policy. Returns NULL when
 * autoswitch is off for some other reason (a choice, or missing data) or when
 * it is on, so a frontend logs the line only where the reason applies. The
 * string is owned by the engine and lives as long as the process. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_autoswitch_reason(const hunmin_buffered_preedit *l);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_get_autoswitch_reason(const hunmin_buffered_preedit *l);

/* External text (voice input, per PLAN.md invariant 5) through the layer: the
 * buffered word is delivered first, then the engine's pass-through appends the
 * text, so the order is "typed, then spoken" and nothing is composed twice.
 * Returns the concatenation. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_external_text(hunmin_buffered_preedit *l, const char *text);

/* Key rule (issue #128): precedence is behaviour in core; frontends map platform
 * keys/mods and report candidate ownership (DESIGN-FRONTEND.md Part A/B, FE*). */
typedef enum hunmin_key_action {
    HUNMIN_KEY_FEED = 0,           /* feed; consume commit/preedit */
    HUNMIN_KEY_BOUNDARY_PASS = 1,  /* deliver word; pass key to client */
    HUNMIN_KEY_LANGUAGE_TOGGLE = 2,/* boundary, then other language */
    HUNMIN_KEY_CANDIDATE = 3,     /* frontend routes key to open candidate list */
    /* Han/Eng + chord modifier: special function (SPEC-MODES §MODES-key-assignment). Appended for ABI.
     * SHIFT is admitted only here (Shift+Han/Eng special; char Shift selects row;
     * SHIFT not a chord mod). Unbound chord remains plain toggle. */
    HUNMIN_KEY_LANGUAGE_CHORD = 4,
    /* FE24 (#456): the configured candidate selection key while a candidate
     * list is open and current (docs/DESIGN-CANDIDATE-MODEL.md §2.5). Appended
     * for ABI. */
    HUNMIN_KEY_CANDIDATE_SELECT = 5
} hunmin_key_action;

/* The modifier vocabulary a frontend maps its own state onto. SHIFT is
 * deliberately separate from the chord set: it selects a layout row, it does
 * not make the key the application's. */
#define HUNMIN_MOD_CTRL (1u << 0)
#define HUNMIN_MOD_ALT (1u << 1)
#define HUNMIN_MOD_GUI (1u << 2) /* Super / Win / Command */
#define HUNMIN_MOD_SHIFT (1u << 3)
#define HUNMIN_MOD_CHORD (HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT | HUNMIN_MOD_GUI)

/* Keys that carry no text character. The layer names them so the candidate
 * list's key set can be shared instead of re-spelled per frontend; everything
 * else travels as `base` (the unshifted US-QWERTY character, 0x08 for
 * BackSpace, 0 when the platform key maps to nothing). */
typedef enum hunmin_key_id {
    HUNMIN_KEY_TEXT = 0, /* a character: read base */
    HUNMIN_KEY_UP = 1,
    HUNMIN_KEY_DOWN = 2,
    HUNMIN_KEY_LEFT = 3,
    HUNMIN_KEY_RIGHT = 4,
    HUNMIN_KEY_PAGE_UP = 5,
    HUNMIN_KEY_PAGE_DOWN = 6,
    HUNMIN_KEY_ENTER = 7,
    HUNMIN_KEY_ESCAPE = 8,
    /* Named function keys F1..F12 (#308; appended for ABI). A selection
     * binding may name these by id only; the event's base is 0/ignored. */
    HUNMIN_KEY_F1 = 9,
    HUNMIN_KEY_F2 = 10,
    HUNMIN_KEY_F3 = 11,
    HUNMIN_KEY_F4 = 12,
    HUNMIN_KEY_F5 = 13,
    HUNMIN_KEY_F6 = 14,
    HUNMIN_KEY_F7 = 15,
    HUNMIN_KEY_F8 = 16,
    HUNMIN_KEY_F9 = 17,
    HUNMIN_KEY_F10 = 18,
    HUNMIN_KEY_F11 = 19,
    HUNMIN_KEY_F12 = 20
} hunmin_key_id;

/* One key event, already translated into the shared vocabulary. */
typedef struct hunmin_key_event {
    uint32_t base; /* unshifted US-QWERTY character; 0 = the platform mapped nothing */
    uint32_t shift; /* nonzero when Shift is held (the engine's shift bit) */
    uint32_t mods; /* HUNMIN_MOD_* */
    hunmin_key_id id; /* HUNMIN_KEY_TEXT for a character event */
    /* The one thing only the frontend knows: whether ITS candidate window is
     * open. The keys that window consumes are named here, not there. */
    int candidates_open;
    /* The frontend matched its Han/Eng binding for this key. */
    int language_key;
} hunmin_key_event;

/* The precedence, in one place: language key, then the open candidate list's
 * keys, then a chord, then an unmapped key, then feed. */
HUNMIN_EXPORT hunmin_key_action hunmin_buffered_preedit_classify(const hunmin_buffered_preedit *l, const hunmin_key_event *ev);

/* ------------------------------------------------------- special functions */
/* The compound press (a chord modifier held with the Han/Eng key) carries a
 * named function instead of switching languages. The maintainer's words, which
 * this shape implements (2026-10-31): "each frontend can have default key code
 * and custom ones and provide it to engine. then engine processes them and
 * invoke frontend side interface which implements the feature or processes by
 * itself. if the feature is not supported at the platform, it can just refuse
 * to service."
 *
 * So the split is: the FRONTEND owns the platform key codes and the feature
 * implementations; the ENGINE owns the binding (function -> chord bits), the
 * resolution of one key event to one function, and the refusal. The engine
 * never sees a key code: it sees hunmin_key_event, already translated. */

typedef enum hunmin_special_function {
    /* Not a function: the event was not a bound compound press. */
    HUNMIN_SPECIAL_NONE = 0,
    /* Start voice input. Engine-blind: whoever can record implements it. */
    HUNMIN_SPECIAL_VOICE = 1,
    /* Flip the automatic Hangul/English switch (ReqMode13's state). */
    HUNMIN_SPECIAL_AUTOSWITCH = 2,
    /* Bound for the table; append new functions ABOVE this line and bump it,
     * because the values are ABI and the table is sized by it. */
    HUNMIN_SPECIAL_LIMIT = 3
} hunmin_special_function;

/* What a frontend must provide for the engine to service a function: whether it
 * can (0 = refuse, and that is a legal answer -- a platform without a recorder
 * refuses VOICE rather than pretending) and how to do it. Either may be NULL;
 * a NULL supports means "yes", a NULL perform means "resolved, nothing done". */
typedef struct hunmin_special_host {
    void *user;
    int (*supports)(void *user, hunmin_special_function fn);
    void (*perform)(void *user, hunmin_special_function fn);
} hunmin_special_host;

/* Bind fn to a chord (HUNMIN_MOD_CTRL/ALT/GUI, or SHIFT for the Shift+한/영
 * combination -- Shift is a layout row for characters but a special combination
 * with the language key, by the 2026-10-31 ruling). mods == 0 unbinds. The engine
 * ships the ruled defaults (Table A: VOICE = Alt, AUTOSWITCH = Ctrl) so the three
 * frontends cannot disagree about a table nobody seeded; a frontend calls this
 * only to apply its own store, which is what keeps the value in ONE place on both
 * sides -- the platform keeps its key codes, the engine keeps the assignment. */
HUNMIN_EXPORT bool hunmin_buffered_preedit_special_bind(hunmin_buffered_preedit *l, hunmin_special_function fn, unsigned mods);
/* The chord currently bound to fn, or 0. This is what a settings dialog shows,
 * and on a fresh layer it is the engine's default. */
HUNMIN_EXPORT unsigned hunmin_buffered_preedit_special_chord(const hunmin_buffered_preedit *l, hunmin_special_function fn);
/* Register the implementation. NULL withdraws it (and then nothing is serviced). */
HUNMIN_EXPORT void hunmin_buffered_preedit_special_host(hunmin_buffered_preedit *l, const hunmin_special_host *host);

/* Resolve one key event and service it. Returns the function performed (> 0),
 * 0 when the event is not a bound compound press, or -1 when it IS one and
 * nothing could service it -- no host, or the host refused. The frontend passes
 * the key through on -1, which is how an unsupported platform degrades instead
 * of swallowing the press. Pure resolution first: the classifier stays pure, and
 * this is the one call that can invoke the host. */
HUNMIN_EXPORT int hunmin_buffered_preedit_special(hunmin_buffered_preedit *l, const hunmin_key_event *ev);

/* Predicts hunmin_buffered_preedit_special() WITHOUT calling the host: the same
 * three answers (function > 0, 0 not a chord, -1 bound but nothing would service
 * it), and no state changes. A frontend that must answer a platform "test" phase
 * before the real key event uses this, because test and down are one decision:
 * claiming a key in the test and passing it in the down loses it, which is a
 * measured defect class here (`dkssud1`, the interim default-sink host). Same
 * role as hunmin_ic_peek_key() and hunmin_buffered_preedit_peek_key(). */
HUNMIN_EXPORT int hunmin_buffered_preedit_special_peek(const hunmin_buffered_preedit *l, const hunmin_key_event *ev);

/* Stable identifier for a function ("voice", "autoswitch", "" for NONE). The
 * dialogs and the logs use this instead of spelling a name per frontend. */
HUNMIN_EXPORT const char *hunmin_special_name(hunmin_special_function fn);

/* The finished syllables alone, REMOVED from the layer (the in-flight syllable
 * stays composing). The interim delivery keeps the finished word as document
 * text and appends only what has newly finished, so it needs the two halves
 * separately and needs this one to advance. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_take_word(hunmin_buffered_preedit *l);

/* The syllable in flight alone, without the finished word and without a key.
 * The interim delivery mode keeps the finished word as document text and
 * rewrites only this, so the two halves the display joins have to be readable
 * separately (docs/DESIGN-FRONTEND.md Part A §3 item 3). */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_composing(hunmin_buffered_preedit *l);

/* The Han/Eng action (docs/DESIGN-FRONTEND.md Part A §4): one abstract event, so
 * an adapter's raw platform code never reaches the engine. It is a boundary -
 * whatever was composing in the old language is committed before the switch.
 * Returns 1 when the mode changed; 0 when this frontend has one language only
 * (the boundary commit still lands in out). */
HUNMIN_EXPORT int hunmin_buffered_preedit_toggle_language(hunmin_buffered_preedit *l, hunmin_key_result *out);
HUNMIN_EXPORT int hunmin_buffered_preedit_language(const hunmin_buffered_preedit *l); /* HUNMIN_LANGUAGE_* */

/* Engine answer / frontend action (SPEC-MODES ReqMode8/ReqMode10, issue #164).
 * Read immediately after the key that ended a word: HUNMIN_LANGUAGE_* = adopt mode,
 * -1 = no action. Triggering word is already delivered in judged language
 * (out->commit or commit_word); adapter delivers handed text, then switches if needed.
 * Returns -1 (delivery identity when off/unavailable) when: autoswitch off (B3);
 * no word finished; < ReqMode9 guard (3 key inputs); Hangul layout cannot compose
 * syllables; no English dictionary loaded (B3); both readings agree (keep mode);
 * HUNMIN_COMMIT_PER_SYLLABLE (earlier syllables already in client).
 * Consuming/read-once: second read -1; each boundary replaces answer. */
HUNMIN_EXPORT int hunmin_buffered_preedit_take_judgement(hunmin_buffered_preedit *l);
HUNMIN_EXPORT int hunmin_buffered_preedit_commit_policy(const hunmin_buffered_preedit *l);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_layout_id(const hunmin_buffered_preedit *l); /* active layout id */

/* Latin reading of the last finished word: keys replayed through latin_layout_id
 * (ReqMode8 english_valid). Hangul layouts cannot produce Latin (measured). Read at
 * boundary and pass to english_valid. Empty => nothing to look up (composing, no
 * word finished, or one-language layer; fail-closed, not error). Decides nothing
 * (no switch/delivery/mode change, ReqMode10). Valid until next call on this layer.
 * Cost: one replay per finished word (~0.5-0.9 us measured overhead). */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_latin_text(const hunmin_buffered_preedit *l);

/* English words for ReqMode8 (SPEC-MODES §ReqMode8): shipped hunspell
 * en_US-derived list + optional user dictionary, looked up as one set. Lazy load
 * (B3: absent base is normal; judgement answers "not english", not fail). User
 * file is plain text (one word/line, # comments), not shipped JSON. Caller owns
 * reload (no watch/stat per lookup); runtime add via add_user_word is frontend
 * store/editing path. Lookup data only; mode decision is engine judgement. */

/* Load shipped list by path. Returns 1 loaded, -1 absent, 0 malformed (absent => empty/not ready). */
HUNMIN_EXPORT int hunmin_buffered_preedit_load_english(hunmin_buffered_preedit *l, const char *path);

/* Find+load shipped list via hm_data_dirs (same search as hanja/krdict/idioms/modes).
 * Returns 1 loaded, -1 absent in searched dirs (normal/B3), 0 found but malformed
 * (error, not "no words"). Path-taking load remains for explicit paths. */
HUNMIN_EXPORT int hunmin_buffered_preedit_load_english_shipped(hunmin_buffered_preedit *l);

/* Merge user words from text file (one/line, # comments). Returns 1 loaded, -1 absent (normal), 0 error. */
HUNMIN_EXPORT int hunmin_buffered_preedit_load_user_words(hunmin_buffered_preedit *l, const char *path);

/* Add one user word at runtime. Returns 1 accepted. */
HUNMIN_EXPORT int hunmin_buffered_preedit_add_user_word(hunmin_buffered_preedit *l, const char *word);

/* 1 when the word is in the shipped list or the user's words, 0 otherwise --
 * including while no dictionary is loaded, so a caller can ask before it has
 * decided whether the feature is available. */
HUNMIN_EXPORT int hunmin_buffered_preedit_english_valid(const hunmin_buffered_preedit *l, const char *word);

/* 1 when the shipped list is loaded, i.e. when the feature's data is present
 * (B3's gate). -1 is never reported here: audit that with the load call. */
HUNMIN_EXPORT int hunmin_buffered_preedit_english_ready(const hunmin_buffered_preedit *l);

/* ------------------------------------------- hangul validity (ReqMode8)
 *
 * The other half of the modes judgement: the buffer composes as Korean
 * syllables of the shape (cho+jung) or (cho+jung+jong), and nothing else
 * (`docs/SPEC-MODES.md` §ReqMode8). It takes TEXT rather than the layer because
 * there is nothing to look up — a predicate over the composition rule, with no
 * data behind it, so every frontend and every test gets the same answer.
 *
 * Pass a finished buffer, not a sentence: a space, digit, latin letter,
 * punctuation or an in-flight jamo answers 0. Old Hangul answers 0 by
 * construction — the syllable step accepts only the modern 19/21/28, so an
 * archaic jongseong renders as jamo (the widened rule for those layouts is
 * `hunmin_hangul_valid_old`, and `docs/DESIGN-CORE.md` §ReqMode8/3 readings and
 * validity records why the judgement picks per layout).
 *
 * 0 for NULL and for malformed UTF-8. 1 for one syllable or a run of them.
 */
HUNMIN_EXPORT int hunmin_hangul_valid(const char *text);

/* The same shape rule over the EXTENDED (옛한글) jamo sets, for the layouts that
 * compose them — ask `hunmin_ctx_layout_old_hangul` which rule applies, and use
 * this one exactly there. The rule is unchanged; only the sets widen, so a
 * leading choseong is still required and an in-flight syllable is still
 * invalid. Modern precomposed syllables are accepted too (a superset), so a
 * caller that always used this one would only lose the check that a modern
 * layout cannot produce jamo buffers at all. 0 for NULL, empty, malformed
 * UTF-8, or any latin letter, digit, space or punctuation. */
HUNMIN_EXPORT int hunmin_hangul_valid_old(const char *text);


/* --- Shared candidate model (FE24, issue #456; docs/DESIGN-CANDIDATE-MODEL.md)
 *
 * One candidate model for word completion and typo correction, attached to the
 * composing word the layer holds. Candidate data and models load lazily once
 * per hunmin_ctx through hm_data_dirs; a missing data directory is normal and
 * fail-closed. Every function changes no composing text, engine state or
 * delivered text except candidate_choose, which replaces the eligible span.
 *
 * Accessor bounds: for an invalid index, string accessors return "" and
 * numeric accessors return NAN; candidate_guard returns 0 and
 * candidate_first_error returns -1. Strings follow the layer lifetime rule. */

/* Frozen guard bits (FE25 record field; bits are disjoint). */
#define HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ACTIVE 1u
#define HUNMIN_CANDIDATE_GUARD_DIST0_FIRST_ENTRY 2u
#define HUNMIN_CANDIDATE_GUARD_SUPPRESS_VALID_ACTIVE 4u

/* Personal-state provider schema version this engine understands (#428 seam). */
#define HUNMIN_CANDIDATE_PERSONAL_SCHEMA "fe25-personal/1"

typedef struct hunmin_candidate_personal_state {
    void *user;
    const char *schema_version;      /* e.g. "fe25-personal/1" */
    /* recent flag (0/1) and personal word count for a public lexicon word id */
    int (*word_metrics)(void *user, uint32_t word_id,
                        double *recent, double *personal_count);
    /* emit public lexicon word ids in the bounded recent window for §3.3(3) */
    int (*recent_word_ids)(void *user,
                           void (*emit)(void *ctx, uint32_t word_id), void *ctx);
    /* multiplier for rare-key recall cost (default 1.0) */
    int (*key_recency)(void *user, const char *layout,
                       uint8_t key_token, double *multiplier);
    /* per-surface score scale and margin offset (default 1.0 / 0.0) */
    int (*calibration)(void *user, const char *surface,
                       double *score_scale, double *margin_offset);
} hunmin_candidate_personal_state;

/* Load/prepare the candidate data and models for the active layout/surface if
 * present; returns 1 ready (candidate artifact + shared recognition data for
 * both composing layers under autoswitch ON), 0 absent/failed; changes no
 * composing state and never runs on the key path unless called there. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_prepare(hunmin_buffered_preedit *l);

/* Context-level candidate prepare (FE24 / #463 §3.2): load and validate the
 * shared candidate data plus the per-pair key index, error model and shared
 * recognition tables for `surface` ("onscreen" or "physical") and `layout`,
 * with no layer pointer. Returns 1 when the candidate core files are ready and
 * each recognition source is either loaded and valid or fail-closed on its
 * own (a missing recognition file never disables the existing Korean candidate
 * model); invalid core data or bad args return 0. The first refresh performs no
 * lazy file I/O for ready sources. Does not touch any layer's composing/list
 * state. */
HUNMIN_EXPORT int hunmin_ctx_candidate_prepare(hunmin_ctx *ctx, const char *surface, const char *layout);

/* Candidate-data availability status (#308, append-only FE15): closed enum,
 * cached per ctx, bounded header/shape probes only (never loads the full
 * data). READY means core meta/lexicon/ranking schema are present and valid,
 * ranking has both completion/correction profiles for this surface/layout,
 * and this surface/layout's key header and error model identity are present;
 * CORE_* = candidate core data missing/broken; PAIR_* = ranking pair,
 * key-index header or error model for the queried surface/layout
 * missing/broken; ERROR = NULL/bad arguments/unknown non-composing layout.
 * JSON probes are capped at 1 MiB; full body parsing remains the contract of
 * hunmin_ctx_candidate_prepare/refresh (which remain authoritative). */
#define HUNMIN_CANDIDATE_DATA_READY 0
#define HUNMIN_CANDIDATE_DATA_CORE_MISSING 1
#define HUNMIN_CANDIDATE_DATA_CORE_BROKEN 2
#define HUNMIN_CANDIDATE_DATA_PAIR_MISSING 3
#define HUNMIN_CANDIDATE_DATA_PAIR_BROKEN 4
#define HUNMIN_CANDIDATE_DATA_ERROR 5
HUNMIN_EXPORT int hunmin_ctx_candidate_data_status(const hunmin_ctx *ctx,
                                                   const char *surface,
                                                   const char *layout);

/* Decode the current composing word from the recorded reliable keys and the
 * active layout/surface. Works in both composing layers under autoswitch ON
 * (same-language and opposite-language pools); with autoswitch OFF the Latin
 * layer returns 0 and existing Hangul-layer Korean behavior is unchanged.
 * Fills the layer list and returns its size: 0 when no composing key, no data,
 * keys_unreliable, invalid key log, active Hanja/FE21 session
 * (candidate_suspend), or suppressed. Cached until the next invalidating call. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_refresh(hunmin_buffered_preedit *l);

/* Size of the last refreshed list; 0 before refresh or after an invalidating
 * call. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_count(const hunmin_buffered_preedit *l);

/* Deferred mixed stem+particle computation (#339, append-only FE15 API).
 * Owner-thread request/apply plus worker read-only compute over a refcounted
 * prepared-data view; the key path never evaluates mixed splits. */
typedef struct hunmin_mixed_request hunmin_mixed_request;
typedef struct hunmin_mixed_stage hunmin_mixed_stage;
HUNMIN_EXPORT uint64_t hunmin_buffered_preedit_candidate_list_generation(const hunmin_buffered_preedit *l);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_pending(const hunmin_buffered_preedit *l);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_request_new(const hunmin_buffered_preedit *l, hunmin_mixed_request **out);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_request_compute(hunmin_mixed_request *req, int max_splits);
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_mixed_request_cancel(hunmin_mixed_request *req);
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_mixed_request_retain(hunmin_mixed_request *req);
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_mixed_request_release(hunmin_mixed_request *req);
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_mixed_discard(hunmin_buffered_preedit *l);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_prepare_publish(hunmin_buffered_preedit *l, hunmin_mixed_request *req, hunmin_mixed_stage **out_staged);
HUNMIN_EXPORT uint64_t hunmin_buffered_preedit_candidate_mixed_commit_publish(hunmin_buffered_preedit *l, hunmin_mixed_stage *staged);
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_mixed_stage_discard(hunmin_mixed_stage *staged);
HUNMIN_EXPORT uint64_t hunmin_buffered_preedit_candidate_mixed_stage_list_generation(const hunmin_mixed_stage *staged);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_stage_count(const hunmin_mixed_stage *staged);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_stage_shown_count(const hunmin_mixed_stage *staged);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_stage_shown_index(const hunmin_mixed_stage *staged, int shown_rank);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_mixed_stage_text(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_mixed_stage_kind(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_mixed_stage_cause(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_stage_first_error(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_mixed_stage_language(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_mixed_stage_source_kind(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_mixed_stage_opposite(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT unsigned hunmin_buffered_preedit_candidate_mixed_stage_guard(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT unsigned hunmin_buffered_preedit_candidate_mixed_stage_list_guard(const hunmin_mixed_stage *staged);
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_mixed_stage_feature(const hunmin_mixed_stage *staged, int i, const char *name);
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_mixed_stage_score(const hunmin_mixed_stage *staged, int i);
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_mixed_stage_confidence(const hunmin_mixed_stage *staged, int i);

/* Candidate orthogonal axes (#482): "hangul"/"latin", source kind
 * "lexicon"|"dictionary"|"command"|"compound"|"ending"|"user"|"mixed"|"other"
 * (mixed = mixed Latin stem + Korean particle candidate, FE25 2026-12-26
 * convention), opposite 1/0 (-1 invalid). */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_language(const hunmin_buffered_preedit *l, int i);
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_source_kind(const hunmin_buffered_preedit *l, int i);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_opposite(const hunmin_buffered_preedit *l, int i);

/* Single shown-list mapping (#482): displayed rows after candidate_show_exact
 * and candidate_shown_max; 0..8 and engine index, -1 out of range. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_shown_count(const hunmin_buffered_preedit *l);
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_shown_index(const hunmin_buffered_preedit *l, int shown_rank);

/* Provisional relative confidence percent for a shown candidate
 * (relative-shown-softmax-v2; single shown = 100); NAN invalid/not shown. */
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_confidence(const hunmin_buffered_preedit *l, int i);

/* Selection target for one key event (#482): engine index >=0 and displayed
 * rank, HUNMIN_CANDIDATE_SELECT_CURSOR (-2) for the configured cursor binding,
 * -1 when the event is not claimed. */
#define HUNMIN_CANDIDATE_SELECT_CURSOR (-2)
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_select_target(const hunmin_buffered_preedit *l, const hunmin_key_event *ev, int *shown_rank_out);

/* Candidate text: Hangul entries in the engine's commitment normal form
 * (conjoining jamo; frontends apply hunmin_text_precompose as for commit text)
 * and Latin entries as stored UTF-8. "" for an invalid index. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_text(const hunmin_buffered_preedit *l, int i);

/* Whole composing typed word from word start to now in the active mode:
 * Hangul NFD conjoining jamo in the Hangul layer, or Latin UTF-8 in the Latin
 * layer under autoswitch ON. Built from delivered client prefix + layer-held
 * word (word-unit mode) or the in-flight engine preedit. It is the typed text,
 * not the judged/autoswitch display. Never NULL; "" when l == NULL or there is
 * no current word text (before the first key and after word-state clear).
 * Borrowed layer buffer: valid until the next mutating layer call; use
 * typed_word_copy for a caller-owned snapshot. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_typed_word(const hunmin_buffered_preedit *l);

/* Copy the same NFD typed-word bytes into caller-owned out with a NUL
 * terminator. Returns copied bytes excluding NUL; out == NULL writes nothing
 * and returns the required size including NUL (len + 1); cap smaller than that
 * returns -1 and writes nothing. l == NULL is the empty word (0 for a valid
 * out/cap >= 1, 1 for an out == NULL size query). Allocates nothing; the copy
 * is independent of the layer and remains valid after any layer call. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_typed_word_copy(const hunmin_buffered_preedit *l, char *out, size_t cap);

/* Length of the layer's whole-word canonical key log from word start
 * (including delivered prefix keys) -- the same L used by refresh and the
 * exact FE25 ew. Returns the whole-word key count in both modes under
 * autoswitch ON (Latin canonical keys in Latin mode, Hangul keys in Hangul
 * mode); 0 for l == NULL, no word key, an unreliable key log (candidate
 * keys_bad or layer keys_unreliable), or Latin mode with autoswitch OFF/no
 * candidate layer. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_typed_key_count(const hunmin_buffered_preedit *l);

/* "completion" or "correction" (the FE25 suggestion kind); "" invalid index. One
 * entry per word; a word in both pools keeps the completion reading. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_kind(const hunmin_buffered_preedit *l, int i);

/* Primary live cause: "none" (completion), "substitution", "omission",
 * "insertion", "doubling", "transposition", "rare_key_recall"; "" invalid. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_cause(const hunmin_buffered_preedit *l, int i);

/* 0-based first-error position in the typed key sequence; -1 for
 * completion/not applicable or invalid index. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_first_error(const hunmin_buffered_preedit *l, int i);

/* Per-suggestion guard bits (HUNMIN_CANDIDATE_GUARD_*); 0 for invalid index. */
HUNMIN_EXPORT unsigned hunmin_buffered_preedit_candidate_guard(const hunmin_buffered_preedit *l, int i);

/* List-level guard state from the last refresh (HUNMIN_CANDIDATE_GUARD_*). */
HUNMIN_EXPORT unsigned hunmin_buffered_preedit_candidate_list_guard(const hunmin_buffered_preedit *l);

/* The five canonical score/record feature names: "edit_cost", "frequency",
 * "recent", "context", "distance0"; NAN for unknown name or invalid index.
 * Diagnostic mixed-row names "mixed_row_allow"/"mixed_row_cond" expose the
 * selected recognize-ko ending/particle row metadata for a #339 mixed candidate
 * (0 outside that case). */
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_feature(const hunmin_buffered_preedit *l, int i, const char *name);

/* Score of candidate i; NAN for invalid index. */
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_score(const hunmin_buffered_preedit *l, int i);

/* Score difference top-1 minus runner-up over the full live list before
 * candidate_max truncation: +INFINITY only when exactly one live candidate
 * exists before truncation, finite when two or more exist even if candidate_max
 * returns one entry, NAN when empty or margin-suppressed. */
HUNMIN_EXPORT double hunmin_buffered_preedit_candidate_margin(const hunmin_buffered_preedit *l);

/* Public model/rule version from meta.json, plus "/<personal schema version>"
 * or "/none"; "" when no data is loaded, never NULL. */
HUNMIN_EXPORT const char *hunmin_buffered_preedit_candidate_model_version(const hunmin_buffered_preedit *l);

/* Replace the eligible layer-held span with candidate i (mode-aware: Hangul
 * syllable normalization/NFD in the Hangul layer for Hangul candidates, UTF-8
 * code-point prefix match and suffix output for Latin candidates), clear
 * composing/engine/pending-restore state and the candidate list, fill out
 * (consumed=1, commit = replacement text followed by one ASCII space, preedit="")
 * and set delivered to out.commit (FE24 2026-12-27 trailing-space amendment,
 * issue #514; the space is not part of the candidate identity/FE25 text). Sets
 * the pending judgement to the candidate language when it
 * differs from the active layer language, none when the same; clears any prior
 * pending judgement at entry (so a failed/stale choose cannot leave one).
 * Returns 1; 0 for stale/out-of-range index or ineligible candidate, changing
 * no text/list and clearing the delivered slot so an earlier commit cannot be
 * replayed (#515). */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_choose(hunmin_buffered_preedit *l, int i, hunmin_key_result *out);
/* Versioned selection (append-only): same entry-clear contract as choose
 * (including clearing delivered on failure) and rejects a stale/display-epoch
 * mismatch before changing any text/list. */
HUNMIN_EXPORT int hunmin_buffered_preedit_candidate_choose_at(hunmin_buffered_preedit *l, int i, uint64_t expected_list_generation, hunmin_key_result *out);

/* Clear the in-memory previous-word ring (document/focus change, FE23). */
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_context_clear(hunmin_buffered_preedit *l);

/* Engine-visible FE21 Hanja-session flag: suspended != 0 immediately
 * invalidates the cached list (count 0, generation advances), makes refresh
 * return 0, and makes the classifier ignore the FE24 selection key; 0 re-enables
 * refresh on the next call. */
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_suspend(hunmin_buffered_preedit *l, int suspended);

/* Optional #428 personal-state provider handle; NULL detaches. Copied by
 * value; caller owns user and must keep it alive until detach/replace. */
HUNMIN_EXPORT void hunmin_buffered_preedit_candidate_set_personal_state(hunmin_buffered_preedit *l, const hunmin_candidate_personal_state *state);

#ifdef __cplusplus
}
#endif
#endif
