# DESIGN-CORE — Core (libhunmin) design decisions

> Design home for multi-place libhunmin decisions (issue #272, Phase 3).
> Requirement text lives only in `docs/SPEC-*.md`; cite REQ ids, never restate.
> Local behavioural facts stay as 1–3 line code comments; multi-place rationale
> is gathered here and linked by heading (never `file:line`). Figures/measurements
> live in their authoritative homes and are cited by pointer.

**Status:** in progress — P3 moved key judgement/autoswitch/cap/display/reading
rationale from `buffered_preedit.c`/`hunmin.h` (comments only). `ic.c` parity
comments are protected by `CODE_RULES.md` `[doc-why-not-what]`; `tables.c` is
generated (exempt).

## Related decisions (gathered)

| Area | REQ | Design/mechanism | Implementation notes |
|---|---|---|---|
| ReqMode8/MODES-symmetric-rule judgement at boundary | ReqMode8, ReqMode8, ReqMode3, ReqMode9, ReqMode10 | `docs/DESIGN-MODES.md#§1`; `docs/SPEC-SCHEMA.md#English word list` | `judge_boundary`, `take_judgement`, ReqMode9 `JUDGE_MIN_KEYS`, per-syllable => no retroactive judgement |
| B3/ReqMode13 autoswitch state & gate | ReqMode13, ReqMode13 | `docs/DESIGN-MODES.md#§3` | `autoswitch` option, `hunmin_ctx_autoswitch_data_present`, `special_peek`/`special` for `HUNMIN_SPECIAL_AUTOSWITCH` |
| ReqMode4 word cap/overflow | ReqMode4, ReqMode4 | `docs/DESIGN-MODES.md#§2` | `word_flush_half`, UTF-8 boundary cut, no judgement on flushed half |
| MODES-key-assignment special chords | MODES-key-assignment, ReqMode13 family | `docs/DESIGN-MODES.md#§3` | `special_mods`/`special_host`, one resolver for peek+perform |
| MODES-display-flicker judged display timing | MODES-display-flicker, ReqMode8, ReqMode10 | `docs/DESIGN-MODES.md#§1` (display/policy context), `docs/SPEC-MODES.md` §MODES-display-flicker | `judge_timing`, `judged_display` (display only) |
| ReqMode8/3 readings & validity | ReqMode8, ReqMode8 | `docs/DESIGN-MODES.md#§1`; `docs/MODES-MEASUREMENT.md#§1` | replayed `latin_out`/`hangul_out`, `hangul_valid_for` widened sets |

## ReqMode8 judgement — judge_boundary implementation

Design/formula: `docs/DESIGN-MODES.md#§1` (REQ ReqMode8/ReqMode8, ReqMode3). This section
records core implementation decisions that were repeated in
`buffered_preedit.c`/`hunmin.h` and are now linked from code.

- **When it runs:** once at the word boundary, only when `autoswitch` is on
  (ReqMode13/B3, identity path when off), the layer has a Latin layout to read
  against, `keys >= JUDGE_MIN_KEYS` (ReqMode9, key-input count), and the English
  wordset is ready (fail-closed if absent).
- **Hangul-mode line:** compares `english_valid(latin_out)` vs
  `hangul_valid_for(word)`; switches only when Latin is a dictionary word and
  the Hangul reading is not well-formed for the active Hangul layout
  (ReqMode8 uses widened 옛한글 sets where the layout composes archaic jamo).
  A layout that composes no Hangul abstains.
- **Latin-mode / MODES-symmetric-rule line:** symmetric check over the Hangul reading in
  `hangul_out` vs the typed Latin word; switches when Hangul reading is
  well-formed and the Latin text is not a dictionary word. Requires Hangul
  syllable validity; a non-Hangul-composing layout cannot produce a valid
  syllable, so it does not switch.
- **Who acts:** engine judges and returns the text to deliver for the
  triggering word (ReqMode10); frontend performs the host mode switch via
  `hunmin_buffered_preedit_take_judgement()` after the boundary key.
- **Han/Eng press:** callers that represent an explicit user toggle pass
  `judge=false` so ReqMode13 takes precedence over ReqMode8 inference.

## ReqMode8/3 readings and validity

REQ: `docs/SPEC-MODES.md` ReqMode8/ReqMode8. Implementation fields/helpers in
`buffered_preedit.c` (`english`, `keys`/`latin_out`/`hangul_out`, replay readers,
`hangul_valid_for`).

- `english` is the modes wordset (NULL until loaded/asked for).
- Hangul layouts cannot produce Latin readings directly; `latin_out` is the
  finished word's keys replayed through the Latin layout (ReqMode2 shadow reading).
  `keys` stores (base,shift) slots for the word in flight.
- `hangul_out` is the Hangul reading replayed through the Hangul layout for the
  symmetric/MODES-symmetric-rule path.
- ReqMode8: Hangul validity uses widened 옛한글 sets when the active Hangul
  layout composes archaic jamo (`hangul_valid_for`).

### What `hunmin_hangul_valid` rejects

Each rejection is a decision, not a filter. The predicate consults no data file: it needs only the composition rule, so an
absent data directory cannot change its answer (ReqMode8's point — the Hangul
side of the pair has no source to choose).

| Rejected | Why |
|---|---|
| an in-flight syllable | the engine keeps a partial syllable as jamo, so `가ㄴ` is not a finished buffer |
| latin, digits, space, punctuation | a buffer that completes at a delimiter never holds one; seeing one means the caller passed a sentence, and a digit run is a buffer (ReqMode6) that is not a Hangul word |
| old Hangul | the modern rule's sets are the modern 19 cho / 21 jung / 28 jong; an archaic jamo outside them is rejected, so the four 옛글 layouts read as NOT hangul-valid under this rule — the literal reading of "well-formed MODERN syllable" |

A modern syllable is accepted in either Unicode encoding: one precomposed
syllable (U+AC00..U+D7A3) or its conjoining `(cho)(jung)(jong?)` jamo group
(issue #239). The decomposition is done anyway so the rule is checkable against
the requirement rather than against Unicode arithmetic, and a future widening
of the block cannot pass silently.

### The English set: two sources, one lookup

The base dictionary (`en-US.json`, generated) and a person's user file (plain
text, one word per line, `#` comments) are merged into one set, so a user word is
found exactly where a base word is. Absent base data is a *normal* state (B3), so
the loader keeps three states — 0 untried, 1 loaded, -1 absent — and a lookup
answers 0 while absent rather than reporting the word as unknown to English.
Supply stays in `libhunmin/src/wordset.c`; the file contract is
`docs/SPEC-SCHEMA.md` §English word list.

## B3 autoswitch data gate and default

REQ: `docs/SPEC-MODES.md` ReqMode13 / B3 (autoswitch OFF by default; ON requires
modes data). Implementation: `ic`/`buffered_preedit` autoswitch option,
`hm_modes_data_present`, `hunmin_ctx_autoswitch_data_present`,
`judge_boundary` identity path, and `special_peek`/`special` for
`HUNMIN_SPECIAL_AUTOSWITCH`.

- Default OFF is the identity path (no reading/lookup/delivery change).
- ON is refused (and chord refuses) when modes/English word data is absent;
  frontends read the engine's answer, they do not re-implement the gate.
- A serviced autoswitch special press flips the engine-owned state; refused
  or unrelated events leave state unchanged.

## MODES-key-assignment special-function chords

REQ: `docs/SPEC-MODES.md` §MODES-key-assignment. Implementation: `special_mods`/`special_host`,
`hunmin_buffered_preedit_special_{peek,set_mods,set_host}`.

- Function→chord mapping is seeded by frontend defaults/store; zero/absent
  means not bound (platform refuses unimplemented function).
- Peek is the test/claim path; `special()` performs and must resolve the same
  gesture (one resolver, two entry points).

## MODES-display-flicker judged display (judge_timing)

REQ: `docs/SPEC-MODES.md` §MODES-display-flicker (ruled: default shows judgement per key).
Implementation: `buffered_preedit.c#judged_display`, `judge_timing` option.

- Returns text to **show** for the in-flight word when `judge_timing==1`
  (per-key), or NULL to keep the current rendering. Uses the same
  `english_valid`/`hangul_valid_for` questions as `judge_boundary()` over
  recorded keys and rendered text so display and delivery cannot disagree.
- Does **not** deliver, switch, or record a judgement; delivery/judgement
  still happen at the boundary (`judge_boundary`, `take_judgement`) per ReqMode10.
- Cost accepted by ruling: per-key replay is O(keys) (bounded by 256 B word
  cap) and can flicker (counted by `tools/modes-boundary-probe.py`; the ruling is
  `docs/SPEC-MODES.md` §MODES-display-flicker).
- Option: `judge_timing` 1 = per key (default), 0 = boundary only.
- Option: `judge_hold` (issue #295, INDICATOR-expectability). `0` = the per-key display adopts a
  changed verdict at once (the ruled default's rendering); `N>0` = it waits until
  the verdict has held for `N+1` consecutive keys. State is three fields, and
  exactly one call per consumed key advances them: `build_preedit_adv(l, true)`
  from `process_key`. `display()` and the toggle's re-render pass `false`, so a
  re-render cannot count as a second agreeing key.
  - `judge_verdict` (1 other language / 0 the mode's / −1 no vote) and
    `judge_run` (consecutive keys agreeing with it) are reset by `boundary()`,
    `reset()`, and any `judge_timing`/`judge_hold` write: a held verdict belongs to
    the word that ended, never to the next one.
  - `judge_shown` is what the last render showed; a rejected change renders the
    other language's reading of the current word, so the hold keeps showing a
    live reading rather than a stale string.
  - Keys under ReqMode9's guard record no vote (`judge_verdict = -1`), so two
    guarded keys cannot be mistaken for agreement.
  - It changes the display only: `judge_boundary` never reads it, which is why the
    pool share is unchanged at every value (`docs/MODES-MEASUREMENT.md` §2.5).

## ReqMode4 cap (word_flush_half)

REQ: `docs/SPEC-MODES.md` ReqMode4 (word cap/overflow). Implementation in
`buffered_preedit.c#word_flush_half`.

- Bounds what the frontend renders (word + in-flight syllable) at `l->cap`;
  delivers the first half when exceeded so preedit stays bounded and the tail
  keeps composing.
- Does **not** judge the flushed half (`judge_boundary` runs only at
  `boundary()`); later judgement applies to the remainder. `keys_clear()`
  drops the reading's raw material, so the boundary reads only the tail's
  keys (pinned by tier-A `engine-buffered-preedit`).
- Cuts at a UTF-8 lead byte boundary (never fragments a syllable).
- Drops the Latin key log on flush rather than splitting; a half-word reading
  is not meaningful, so fail-closed avoids wrong switches.
- On allocation failure, leaves the word whole (does not drop text already
  decided for delivery).

## Notes

- Symbol renames break `docs-lint`/`REQ-MAP`/`abi` — P3 moves rationale only.
- A requirement with no implementation/verification is a finding (see
  `docs/REQ-MAP.md`); do not smooth it over here.
