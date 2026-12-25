/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef HUNMIN_TSF_CONFIG_H_
#define HUNMIN_TSF_CONFIG_H_

/* User configuration surface for the TSF frontend (issues #66 / #71)
 *
 * Hangul and Latin layout selection, mirroring the fcitx5 addon config
 * (frontends/fcitx5/src/config.h: option names HangulLayout / LatinLayout,
 * labels 한글 배열 / 영어 배열, defaults "sin3-p2" / "us-qwerty"). A Windows
 * frontend has no configtool; the settings dialog (#71) writes this store and
 * every Activate() reads it.
 *
 * There is no live apply after a save (ruled 2026-10-20, issue #120): the
 * settings exe is a separate process, and nothing asks the running TIP to
 * re-read. A save reaches a host when that host next ACTIVATES the TIP — a
 * new app's first activation, or a Win+Space round-trip in an already-running
 * app (measured 2026-10-20: re-activation re-runs Activate() and re-reads;
 * the hunmin-tsf-debug.log carries only ever Activate()-driven reads). An app
 * sitting on Hunmin across the save keeps the OLD layout until then.
 *
 * Read order, first source that yields a non-empty value wins:
 *   1. environment  HUNMIN_TSF_HANGUL_LAYOUT / HUNMIN_TSF_LATIN_LAYOUT
 *      (the test seam: tier F1 and the config test inject layouts without
 *      touching a real user's registry),
 *   2. registry     <root>\Software\Hunmin\TSF, values HangulLayout /
 *      LatinLayout (REG_SZ, written by the settings dialog),
 *   3. defaults     sin3-p2 / us-qwerty.
 *
 * Raw load/save only here; the adapter owns validation (see tsf.cpp): a stored
 * id is accepted only when hunmin_ctx_layout_supported() passes AND the
 * layout's mode matches the slot (hangul row / latin row), else the default
 * returns. SPEC-MODES ReqMode13 boundary: no per-frontend settings store for engine
 * state — the only fields here are layout ids; feature state stays with the
 * engine (hunmin_ic_set_option).
 */

#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUNMIN_TSF_CONFIG_ROOT_RELPATH "Software\\Hunmin\\TSF"
#define HUNMIN_TSF_ENV_HANGUL_LAYOUT "HUNMIN_TSF_HANGUL_LAYOUT"
#define HUNMIN_TSF_ENV_LATIN_LAYOUT "HUNMIN_TSF_LATIN_LAYOUT"
#define HUNMIN_TSF_ENV_TOGGLE_KEYS "HUNMIN_TSF_TOGGLE_KEYS"
#define HUNMIN_TSF_ENV_HANJA_KEY "HUNMIN_TSF_HANJA_KEY"
/* The commit unit (issue #128): "word" buffers the whole word and delivers it at
 * the boundary, "syllable" delivers each syllable as the engine finalises it.
 * The TEXT is identical either way -- only when it lands differs -- which is why
 * this is a preference and not a behaviour fork. */
#define HUNMIN_TSF_ENV_COMMIT_UNIT "HUNMIN_TSF_COMMIT_UNIT"
/* The automatic Hangul/English switch, "0"/"1" (docs/SPEC-MODES.md §ReqMode13,
 * issue #175). The STATE is the engine's -- hunmin_ic_set_option(ic,
 * "autoswitch") is the single source of truth -- and this slot is only how a
 * separate settings process hands the person's choice to the next Activate();
 * nothing here is read at judgement time. The engine vetoes it where its data
 * is absent (B3), so a stored 1 on a machine without the word list comes back 0.
 */
#define HUNMIN_TSF_ENV_AUTOSWITCH "HUNMIN_TSF_AUTOSWITCH"
/* The stored function->modifier overrides (SPEC-MODES §MODES-key-assignment amended 2026-12-06,
 * issue #375): the same "v1:<fn>:<mods>;..." grammar as the key bindings, where
 * <fn> is hunmin.h's hunmin_special_function and <mods> the HUNMIN_MOD_* bits.
 * Empty = nothing stored, so the engine's ruled defaults stay in force. */
#define HUNMIN_TSF_ENV_SPECIAL_MODS "HUNMIN_TSF_SPECIAL_MODS"
/* #308 candidate selection-key list (canonical eight-slot string, default
 * F1,F2,,,,,,). Test/measurement env override plus registry value. */
#define HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS "HUNMIN_TSF_CANDIDATE_SELECT_KEYS"
/* #498/FE26 TSF12 candidate/suggestion row overrides (env > registry > default). */
#define HUNMIN_TSF_ENV_CANDIDATE_DISPLAY_MAX "HUNMIN_TSF_CANDIDATE_DISPLAY_MAX"
#define HUNMIN_TSF_ENV_CANDIDATE_LIST_MAX "HUNMIN_TSF_CANDIDATE_LIST_MAX"
#define HUNMIN_TSF_ENV_CANDIDATE_HIDE_EXACT "HUNMIN_TSF_CANDIDATE_HIDE_EXACT"
#define HUNMIN_TSF_ENV_CANDIDATE_MIN_MARGIN "HUNMIN_TSF_CANDIDATE_MIN_MARGIN_MILLI"
#define HUNMIN_TSF_ENV_CANDIDATE_GUARD_DIST0 "HUNMIN_TSF_CANDIDATE_GUARD_DIST0"
#define HUNMIN_TSF_ENV_CANDIDATE_GUARD_SUPPRESS "HUNMIN_TSF_CANDIDATE_GUARD_SUPPRESS_VALID"
#define HUNMIN_TSF_ENV_CANDIDATE_EDIT_RADIUS "HUNMIN_TSF_CANDIDATE_EDIT_RADIUS"
#define HUNMIN_TSF_ENV_SUGGESTION_RECORD "HUNMIN_TSF_SUGGESTION_RECORD"
/* Person-owned user dictionary override for tests/portable installs (#482). */
#define HUNMIN_TSF_ENV_USER_DICT "HUNMIN_USER_DICT"
#define HUNMIN_TSF_REGVAL_HANGUL "HangulLayout"
#define HUNMIN_TSF_REGVAL_LATIN "LatinLayout"
#define HUNMIN_TSF_REGVAL_TOGGLE "HangulEngKeys"
#define HUNMIN_TSF_REGVAL_HANJAKEY "HanjaKey"
#define HUNMIN_TSF_REGVAL_COMMITUNIT "CommitUnit"
#define HUNMIN_TSF_REGVAL_AUTOSWITCH "Autoswitch"
#define HUNMIN_TSF_REGVAL_SPECIAL_MODS "SpecialMods"
#define HUNMIN_TSF_REGVAL_CANDIDATE_SELECT_KEYS "CandidateSelectKeys"
#define HUNMIN_TSF_REGVAL_CANDIDATE_SHOWN_MAX "CandidateShownMax"
#define HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX "CandidateListMax"
#define HUNMIN_TSF_REGVAL_CANDIDATE_SHOW_EXACT "CandidateShowExact"
#define HUNMIN_TSF_REGVAL_CANDIDATE_MIN_MARGIN "CandidateMinMarginMilli"
#define HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_DIST0 "CandidateGuardDist0"
#define HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_SUPPRESS "CandidateGuardSuppressValid"
#define HUNMIN_TSF_REGVAL_CANDIDATE_EDIT_RADIUS "CandidateEditRadius"
#define HUNMIN_TSF_REGVAL_SUGGESTION_RECORD "SuggestionRecord"
#define HUNMIN_TSF_REGVAL_SUGGESTION_RESET "SuggestionReset"
#define HUNMIN_TSF_REGVAL_CONFIG_REVISION "ConfigRevision"
/* Registry state-channel constants shared as plain values (issue #71 kept: the
 * settings exe does not link the engine). */
#define HUNMIN_TSF_HOSTSTATE_SUBKEY "HostState"
#define HUNMIN_TSF_HOSTSTATE_SCHEMA_VERSION 1

/* Slots are fixed-size: layout ids are short ASCII strings and the engine
 * compares them by exact bytes; 64 covers every id in libhunmin/data. */
#define HUNMIN_TSF_LAYOUT_ID_CAP 64
/* The mode-toggle binding list ("v1:<vk>:<mods>;...", see keybinding.h) plus
 * NUL: room for four chords plus the headroom a long list needs. */
#define HUNMIN_TSF_TOGGLE_KEYS_CAP 256
/* The Hanja/candidate key: ONE binding in the same grammar (issue #67,
 * maintainer instruction: the physical Hanja key is the default candidate
 * key, not F9, and the key is selectable in the settings dialog). */
#define HUNMIN_TSF_HANJA_KEY_CAP 32
#define HUNMIN_TSF_COMMIT_UNIT_CAP 16
#define HUNMIN_TSF_SPECIAL_MODS_CAP 128
/* Canonical candidate selection-key list (#308): buffer includes NUL; canonical
 * max is 103 ASCII chars / 104 bytes. Dedicated cap/loader, never loadSlot's
 * layout buffer. */
#define HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP 128
#define HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT "F1,F2,,,,,,"

typedef struct HunminTsfConfig {
    char hangulLayout[HUNMIN_TSF_LAYOUT_ID_CAP];
    char latinLayout[HUNMIN_TSF_LAYOUT_ID_CAP];
    /* The mode-toggle bindings, Android's v1:<keyCode>:<modifiers> format.
     * Empty means "nothing configured": the physical Han/Eng key
     * (VK_HANGEUL, bare) stays the toggle whatever is stored — the platform
     * alternate no rebinding can make dead, the maintainer's instruction that
     * the physical key is the default. */
    char toggleKeys[HUNMIN_TSF_TOGGLE_KEYS_CAP];
    /* The candidate-window key, same grammar, ONE entry. Empty means the
     * default: the physical Hanja key (VK_HANJA, bare) — the same
     * platform-alternate rule as the toggle. */
    char hanjaKey[HUNMIN_TSF_HANJA_KEY_CAP];
    /* "word" (default) or "syllable"; see HUNMIN_TSF_ENV_COMMIT_UNIT. */
    char commitUnit[HUNMIN_TSF_COMMIT_UNIT_CAP];
    /* The special-function modifier overrides, "v1:<fn>:<mods>;..." (issue
     * #375): empty means every function keeps the engine's default chord. */
    char specialMods[HUNMIN_TSF_SPECIAL_MODS_CAP];
    /* #308 canonical candidate selection-key list (default F1,F2,,,,,,). */
    char candidateSelectKeys[HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP];
    /* ReqMode13's ON/OFF, as a person's preference: 0 = off (the B3 default),
     * 1 = on. The layer is told with hunmin_buffered_preedit_set_option(l,
     * "autoswitch", …) once per rebuild, and the engine's own refusal (data
     * absent, issue #169) wins over this value. */
    int autoswitch;

    /* #498/FE26 stored candidate display/guard rows (TSF12 order). */
    int candidateShownMax;
    int candidateListMax;         /* 0 = absent -> shared legacy fallback */
    int candidateShowExact;
    int candidateMinMarginMilli;
    int candidateGuardDist0;
    int candidateGuardSuppressValid;
    int candidateEditRadius;
    int suggestionRecord;
    unsigned suggestionResetNonce;
    /* 1 when loaded by hunmin_tsf_config_load; lets a zero-initialised
     * legacy save() (existing tests) stay an old-slot-only write. */
    int extended;
    unsigned configRevision;
    uint32_t envOverrideMask;
    int envRecordOverride;        /* -1 none, 0 forced off, 1 forced on */
} HunminTsfConfig;

/* Fill *out from env, then registry, then defaults. root may be NULL (the
 * production caller passes HKEY_CURRENT_USER; a test passes an absent key to
 * pin the deterministic no-registry path). Missing values, an absent key and
 * a NULL root all fall through to the next source, never fail the load.
 * Returns the number of slots satisfied from the registry (0 in the common
 * default case) — diagnostics, not an error signal. */
int hunmin_tsf_config_load(HKEY root, HunminTsfConfig *out);

/* #498/FE26 serialized single-field owner write (TIP chord transition and
 * owner-normalisation): per-user mutex Local\HunminTsfConfigWrite, merge only
 * this field (never clobbers concurrent settings edits), ConfigRevision bumped
 * last, rollback on partial failure. Returns TRUE on success. */
BOOL hunmin_tsf_config_save_owner_string(HKEY root, const char *regValName, const char *value);
/* #498/FE26 settings writer: under the same per-user mutex, write only the
 * fields that differ between the loaded base and the edited wanted snapshot
 * (merge, never clobber unrelated/TIP-changed fields), ConfigRevision last,
 * rollback on partial failure. */
BOOL hunmin_tsf_config_save_merge(HKEY root, const HunminTsfConfig *base,
                                  const HunminTsfConfig *wanted);
unsigned hunmin_tsf_config_revision(HKEY root);

/* Write both slots as REG_SZ under <root>\Software\Hunmin\TSF, creating the
 * key. Returns TRUE on success, FALSE when any step failed; the caller (the
 * settings dialog) reports a failed save to the user (the Jamotong rule:
 * never silently drop an explicit user action). Layout ids longer than the
 * capacity are rejected rather than truncated. */
BOOL hunmin_tsf_config_save(HKEY root, const HunminTsfConfig *cfg);

/* Resolve the read-only person-owned user dictionary path (#482):
 * HUNMIN_USER_DICT override, else %APPDATA%\hunmin\user-words.txt.
 * Returns 1 and writes the path when resolved, 0 otherwise. */
int hunmin_tsf_user_dict_path(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* HUNMIN_TSF_CONFIG_H_ */
