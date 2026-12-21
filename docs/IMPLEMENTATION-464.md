# Implementation report — issue #464 candidate-offer live evaluation and tuning loop

Status: implemented on branch `task/464-live-eval` (2026-12-21), refs #464,
#456, #461, #462, #463, #468. The design is the #464 section of
`docs/DESIGN-SUGGESTION-RECORD.md` (revision 5); this report records what was
implemented, the small deviations, measurements and what remains pending. No
requirement text, layout data, candidate packaging or maintainer ruling is
changed. No public or personal corpus is committed.

## Implemented

- `tools/suggestion-record.py` (`TOOL_VERSION` 2) is the one reader/report:
  - existing keys and `_quantiles` shapes kept; `rounds.backspace_undone`,
    `rounds.false_offers`, `rounds.pending`, top-level `false_offers`,
    `backspaces_saved_lower_bound`, `accepted_share`, `accepted_precision`;
  - `round_stats` by all 15 dimensions with carrier attribution, carrier
    outcomes, ratios, quantiles and `mixed_attribute_rounds`;
  - `candidate_stats` by the same dimensions plus `feature_mask`, every shown
    record attributed independently, `not-chosen` counted separately from
    dismissal, and a separate `not_shown` block;
  - `feature_stats` (`fm_bits`, `feature_values` with canonical-zero/sentinel
    tallies, `kh_present`, `formula_status: "open"`), `ew_stats`, `ed_stats`;
  - existing `by_*` maps kept; `by_frontend`, `by_guard`, `by_latin_layout`
    (with `"absent"`), `by_base_version`, `by_provider_schema` added using the
    `hunmin_suggestion_base_model_version` / `Kotlin baseModelVersion` rule;
  - `coverage` (`on_counts` `"1"`..`"8"`, per-session `duration_ms` spans,
    sessions, record counters, stale-ignored, drop counters) and `run_config`
    with one optional `--run-meta` input, digest normalisation, identity
    ambiguity rules and null-digest definitions;
  - key-log join reuses `tools/trace_schema.py` (`analyze`, `event_records`)
    and `tools/personal-log-words.py` (`slots_of(..., with_times=True)`):
    release echoes excluded from presses, declined/no-consumed/echo counts,
    missing `started`/`t` accounting, slots/keys/deletes/language keys,
    per-slot key and time-to-boundary quantiles, backspaces per 100 keys,
    matched sessions and matched rounds by outcome (hyphenated reader outcomes
    mapped to underscore keys, so `backspace_undone` and `mode_switched` are
    counted; no arm inference);
  - `--tsf-latency-log` embeds each `tools/tsf-candidate-latency.py` parser
    output verbatim under `tsf_latency.logs[]` in CLI order; `aggregate`
    merges counts/reasons and `capped=any` with no merged quantiles;
  - `time_split` at explicit `--split-cutoff-wt` or deterministic midpoint,
    with earlier/later round outcomes, ratios, per-version/surface/layout/
    kind/cause counts and latency quantiles, and
    `records_excluded_from_ingest`/`rounds_excluded_from_ingest` only for
    `unbound` (null with `ingest_controlled: false` otherwise);
  - `--eval-result` validates aggregate-only fields, rejects `queries`, unknown
    fields, non-enum `profile`/`ranker`/`operators`/`surface`, path-like
    `layout` (schema-valid `LAYOUT_RE` plus no drive/path separators), and
    non-numeric metric scalars; `candidate_set_sha256` is input validation only
    and is never emitted; `--proposals-out` writes `proposals.json` with the
    exact top-level allowlist, `auto_applied: false`, typed evidence and
    per-cell sample gates;
  - `--out` writes `report.json`/`meta.json`; meta has deterministic `inputs`
    ordered ring → key_log CLI → tsf_latency_log CLI → eval_result CLI →
    run_meta, legacy `input_sha256`/`input_bytes`, flags, `split_method`,
    coverage, run_config, key_log, tsf_latency and identity fields;
  - missing, zero-byte or wrong-size rings exit nonzero with a clear message
    and write no report; a valid zero-record ring exits 0 with zero-count
    report; newer-schema refusal leaves bytes untouched; legacy schema-1,
    both-header recovery, torn/foreign-`ki` slots, stale consumed slots and
    same-second reused-`sid` sessions are covered;
  - human-readable stdout and `--json` carry counts only;
  - `--selfcheck` synthesises all 42 `tests/suggestion/vector.json` cases plus
    outcome/cause/unit/position/guard/feature/mixed/multi-candidate rounds,
    schema/drop/torn/recovery/colliding-session cases, key-log echoes/missing
    fields, multi-log TSF including `cap=1`, raw vs suffixed `mv`, coverage/
    run_config, identity ambiguity, proposals insufficient-sample/no-auto-
    apply/invalid input, time split, allowlist/digest/privacy scans over
    report/meta/proposals/stdout, CLI missing/zero/wrong-size ring and
    deterministic multi-input meta.
- `tools/suggestion_schema.py` carries the exact `REPORT_KEYS`, `META_KEYS`,
  `PROPOSAL_KEYS`, `RUN_META_KEYS`, `EVAL_RESULT_KEYS` and nested shape sets,
  strict `run_meta` normalisation, `eval_result` validation, model-version
  derivation, `check_report`/`check_meta`/`check_proposals`,
  `digest_problems` (64-hex allowed only at `meta.input_sha256`,
  `inputs[].sha256`, `run_config.artifact_sha256`/`state_sha256`; embedded
  64-hex substrings and 32/16-hex tokens rejected), `check_proposal_evidence`
  (all evidence values, nested `run_config.options`, eval metric enums and
  scalars), non-empty `inputs` enforcement, and `privacy_problems` (including
  raw-line scans). `LAYOUT_RE` matches the canonical record character set so
  valid records do not exit 4; path checks reject `:/\` for run-meta and eval
  result layout ids. The permissive fallback key regex was removed.
- `tools/candidate-eval.py` adds `--summary-out` (aggregate-only),
  denominator-exact `compare_expected` checks for `total`/`suggested` in
  metrics/by_class/by_prefix, numeric type checks that reject malformed or
  unsupported expected leaf types, `is_equality_eligible` requiring source
  table, hash, overall and per-class numeric `top1_acc`/`top3_acc`, and both
  per-class and per-prefix denominator groups, and `compare_status`
  (`unverified`/`not_reproduced`/`reproduced`); selfcheck covers summary,
  eligibility, denominator/hash/accuracy mismatches, malformed leaves and
  positive `reproduced`/`not_reproduced` cases.
- `tools/candidate-fixture-check.py` checks
  `libhunmin/tests/fixtures/candidate/profile-status.json`: allowed statuses,
  provenance/source table, expected files, hash format when present, and the
  rule that no committed profile is equality-eligible without a documented
  external reproduction run; it no longer requires a 64-hex hash on every
  expected file.
- `libhunmin/tests/fixtures/candidate/profile-status.json` pins profile/
  ranker/layout statuses (`unverified` legacy dubeolsik snapshot, `partial`
  sin3 R5-2 references, `partial` R1–R4/replay/fixture including the
  `baseline-r1-r4` + `m1`/`d_combined` rows per layout, `different-shaped`
  charlm/hybrid/m2/m3, `absent` m4/m5, `unverified` live no-equality rows);
  `candidate-fixture-check` validates status/provenance/expected files plus
  `tolerance_pp`/`partial`/`equality_eligible`/`denominators` types.
- `tools/candidate-public-reproduction.py` and ctest
  `candidate-public-reproduction` (registered tier-B, `SKIP_RETURN_CODE 77`):
  instant skip when external env paths are unset; runs baseline-r5-key +
  lexfreq on both layouts when `HUNMIN_CANDIDATE_HELDOUT`,
  `HUNMIN_CANDIDATE_DATA`, `HUNMIN_CANDIDATE_EXPECTED_DUBEOLSIK` and
  `HUNMIN_CANDIDATE_EXPECTED_SIN3_P2_BASIC` are set, rejecting non-equality-
  eligible expected files; every failure writes a persistent per-layout
  `failure-<layout>.json` (in `HUNMIN_CANDIDATE_OUT` when set, otherwise a
  non-deleted local result directory) including pre-check rejections and
  candidate-eval failures, with the path reported before exit 1.
- `tools/personal-log-words.py`: `slots_of(events, with_times=False)` optional
  timing metadata; default output unchanged.
- Docs: `docs/DESIGN-SUGGESTION-RECORD.md` #464 status, pending markers,
  post-extension measurement rows and implementation-status subsection;
  `docs/REQ-MAP.md` FE24/FE25 pointers/status; FE24 no longer claims a public
  baseline reproduction from committed data (legacy dubeolsik snapshot is
  `unverified`, sin3 only partial R5-2 references, no public profile
  equality-eligible without an external documented run).
  `tools/candidate-public-reproduction.py` has the executable bit set in git.

## Deviations and decisions recorded

- `round_stats` and `candidate_stats` always carry every dimension key (empty
  maps when no records) so the output shape is stable.
- `candidate_stats.not_shown` has `total` plus per-dimension count maps;
  shown-record buckets carry the documented outcome keys (`kept`, `dismissed`,
  `retyped`, `backspace-undone`, `not-chosen`, `mode-switched`, `unknown`,
  `pending`).
- `feature_values` quantiles for `fq/mr/cx/ec/kf/kr` use only records with the
  feature bit set; `canonical_zero` and `sentinel` tally the full valid-record
  set (canonical zeros for `fq/cx/ec/kf/sc`, `UINT32_MAX` sentinels for
  `mr/kr` and any field equal to that sentinel). `ed_stats` carries
  `"0","1","2","255","ed_unknown"` where `ed_unknown` repeats the `255` count.
- `time_split.earlier/later` carry `records` in addition to the designed
  fields; latency quantiles use the round carrier's `lat` and the round's
  `dt`/`sd` (consistent with per-dimension latency).
- `time_split.records_excluded_from_ingest` counts later-slice shown records
  when `ingest_binding == "unbound"`; any other binding yields `null` and
  `ingest_controlled: false`.
- `proposals.json` entries add a `status` field (`proposed`,
  `insufficient_sample`, `insufficient_evidence`) because the design names
  those states but does not list a key for them; `proposed_value` is always
  `null` and proposals carry a `direction` string or null. Designed mapping as
  implemented:
  - show policy (`candidate_shown_max`, `candidate_show_exact`,
    `candidate_min_margin_milli`, `candidate_select_key`): requires observed
    run-meta options; entries are emitted per option per live cell for
    `offer_kind`, `error_cause`, `first_error_place` and `guard`, using the
    cell's precision, false offers, undo share and latency p90, with the cell
    sample threshold (`decided >= 200`, `selected >= 50`);
  - guard (`distance_0_first` on, `suppress_when_valid` off): entries per
    `offer_kind` and `guard` live cell, gated on both a held-out
    `--eval-result` aggregate and the live cell sample threshold; direction
    uses cell false-offer and undo share;
  - weights/error costs/priors (`ranking.json`, `error-costs`,
    `error-priors`): entries per live cell for `surface`, `layout` and
    `offer_kind` separately (not a joint surface×layout×kind cross-tab, which
    the fixed report shape does not carry), gated on a non-null
    `artifact_sha256`, a held-out `--eval-result` aggregate and the cell sample
    threshold; direction is the eval aggregate direction. Live `fm`/`ec`/`sc`
    bounded-direction evidence is not yet folded into these directions — this
    is the prototype narrowing pending a follow-up cross-tab/feature proposal
    pass;
  - calibration/key-recency: entries per `surface`, `offer_kind` and
    `error_cause` cell, gated on a non-null artifact, live key-recent feature
    evidence (`fm_bits.key_recency > 0`) and the cell sample threshold;
    direction is `measure_formula_offline_first` and the report carries
    `feature_stats.formula_status: "open"`;
  - rollback threshold: gated on the later time-split slice meeting the named
    sample threshold; frontend surface is report-only.
  The accepted-share/precision definitions `accepted_wrong` (undo share) and
  `kept_share` are represented through the allowed keys (`rounds`,
  `round_stats` unwrap `kept`/`selected`/`backspace_undone` and
  `accepted_precision`/`false_offers`) rather than emitted as separate
  top-level keys, because the design's exact `REPORT_KEYS` allowlist does not
  list them.
- `coverage.sessions_missing_started` reports key-log sessions whose
  `meta.started` is missing/empty (0 when no key log is supplied); ring schema
  records always carry a valid `s`, so a ring-only count would be permanently
  zero. `key_log.missing_t` counts slots whose events lack a numeric `t` while
  `meta.started` is present.
- Key-log `slots_of` receives `trace_schema.event_records(records)` as the
  design states; pre-#359 release echoes are excluded from `presses` and
  `release_echoes` counts, but an echo line still appears in the slot event
  stream, so a synthetic echo without `t` contributes a `missing_t` slot.
- `meta.flags` records input-shape flags only (`split_cutoff_provided`,
  `run_meta_provided`, and the three input counts) so identical inputs produce
  identical meta bytes regardless of `--json`/`--proposals-out` output mode.
- `meta.sources.exclusions` avoids the literal eval-result hash field name so
  the no-output scan for that token does not trip on provenance text.
- `eval_metrics` in proposal evidence is sorted by a stable key, and the
  weight/error/prior direction aggregates **all** `--eval-result` inputs as a
  deterministic total-weighted `top1_acc` over finite accuracy rows after that
  sort (not `eval_metrics[0]`), so multiple `--eval-result` inputs are
  order-independent; `meta.inputs` keeps CLI order per the design. Non-finite
  numbers, negative denominators, empty metric rows and invalid comparison
  fields are rejected by `candidate-eval` eligibility/comparison and by
  `validate_eval_result`.
- `--eval-result` accepts only candidate-eval enum values for
  `profile`/`ranker`/`operators`/`surface`, path-free `layout` ids, finite
  numeric metric scalars (non-finite JSON numbers are rejected recursively),
  non-empty metric rows, and validated `comparison` keys including `status`
  (`reproduced`/`not_reproduced`/`unverified`) and finite non-negative
  `tolerance_pp`; proposal evidence copies only validated enum/scalar values
  and `check_proposals` revalidates every evidence value including nested
  `run_config.options`. Error messages from unreadable inputs report only the
  file name, never a full path (including unreadable key logs). Run-meta
  `setup`/`build`/selection-key text uses the tightened safe charset.
- `coverage.sessions_missing_started` and key-log fields keep the earlier
  interpretation documented above; `matched_rounds_by_outcome` now maps
  `backspace-undone` → `backspace_undone` and `mode-switched` →
  `mode_switched` (with `selected` also counting both selected outcomes).

## Validation fixes (re-validation of 30559fd, 2026-12-21)

- Matched-round outcome mapping fixed so `matched_rounds_by_outcome` counts
  `backspace_undone` and `mode_switched` (and `selected` includes both
  selected outcomes); selfcheck asserts the exact 8-round matched map.
- `--eval-result` rejects non-enum profile/ranker/operators/surface, path-like
  layout, non-numeric metric scalars, unknown fields/`queries`; proposal
  evidence value types and nested `run_config.options` are validated; 64-hex
  substrings and embedded `candidate_set_sha256` are scanned, not only full
  values.
- `candidate-public-reproduction` writes persistent per-layout
  `failure-<layout>.json` files for pre-check rejections and comparison
  failures (no ephemeral directory deletion; no overwrite between layouts).
- Equality eligibility requires numeric overall and per-class accuracy rows
  and both per-class and per-prefix denominator groups; `compare_expected`
  rejects malformed or unsupported expected leaf types and type mismatches.
- Proposals implement per-dimension targets/evidence for show policy, guard,
  calibration/key-recency and weights/error cells; remaining narrowing (no
  joint surface×layout×kind cross-tab, live `fm`/`ec`/`sc` direction not yet
  folded into weight/error directions) is recorded in Deviations above.
- `docs/REQ-MAP.md` FE24 no longer claims a public baseline reproduction from
  committed data; profile-status adds the `baseline-r1-r4` + `m1`/`d_combined`
  rows; fixture-check validates their field types; `candidate-public-
  reproduction.py` is executable in git.

## Re-validation fixes (e31c6ee -> this commit, 2026-12-21)

- Non-finite numbers (`NaN`/`Infinity`) are rejected in `is_equality_eligible`,
  `compare_expected` (expected and observed leaves), and
  `validate_eval_result` (recursive scan), so a NaN expected metric cannot be
  equality-eligible or `reproduced`; expected files also require non-negative
  `total`/`suggested` denominators (`suggested <= total`).
- `validate_eval_result` validates `comparison.status`, finite non-negative
  `comparison.tolerance_pp`, `comparison.failures` entry objects and rejects
  empty `metrics`/`by_class`/`by_prefix` metric rows; positive and negative
  selfchecks cover these plus empty rows and malformed comparison values.
- Weight/error/prior proposal direction now aggregates all `--eval-result`
  inputs deterministically (stable-sorted total-weighted `top1_acc`) instead
  of using the first input; proposal `eval_metrics` evidence is sorted, so
  reordering `--eval-result` arguments yields identical `proposals.json`.
  Selfcheck uses low/high inputs in both orders and asserts the weighted
  `hold_*` direction vs single-low `increase_context_weight`.
- Tightened run-meta `setup`/`build`/selection-key text to the safe charset;
  key-log `OSError` messages report only the file name (tested with an
  unreadable key-log directory); updated stale 0.22 s skip timings in
  `docs/REQ-MAP.md` and `docs/DESIGN-SUGGESTION-RECORD.md` to the measured
  0.13 s.

## Measurements (this PC, Python 3.13.14, 2026-12-21)

- Extended reader over a synthetic 1,048,832-byte schema-2 ring with 1024
  mixed records (re-measured after the re-validation fixes, this PC): analyze
  89.4 ms, meta 1.6 ms, proposals 0.8 ms.
- Key-log join over a synthetic 10,000-line key log: 122.3 ms.
- Selfchecks (medians of 3 subprocess runs, re-measured): suggestion-record
  352.1 ms, candidate-eval 120.1 ms, tsf-candidate-latency 75.6 ms,
  touch-geometry 120.5 ms, candidate-fixture-check 414.8 ms.
- New ctest `candidate-public-reproduction` default (external paths unset):
  Skipped in 0.13 s (`ctest --test-dir build-464-check -R
  candidate-public-reproduction`); build-464-check has 138 tests after
  registration. A baseline `tools/ci-time-budget.sh build-464-check` run on
  this Windows host reported the pre-existing inner loop at 88.7 s (Android
  SDK present so the unit tier registers; the full run exceeded the 300 s
  command timeout), so the 30 s local budget was already over before this
  registration; the new test is an instant skip on default runs.

## Tests run

- `python3 tools/suggestion-record.py --selfcheck` — ok (selfcheck matrix).
- `python3 tools/suggestion-record-vector-check.py
  build-464-check/suggestion-record-vector-test.exe` (ctest
  `suggestion-record-vector`) — passed.
- `ctest --test-dir build-464-check --output-on-failure -R
  '^(trace-dialect-vector|trace-fixtures|candidate-fixture-check|
  candidate-public-reproduction|input-cost-selfcheck|touch-geometry-selfcheck|
  time-attribution-selfcheck|suggestion-.*)$'` — 14 tests, 13 passed, 1
  expected skip (`candidate-public-reproduction`, rc 77).
- `ctest --test-dir build-464-check -j16 -LE slow --output-on-failure` —
  134/134 passed in 64.62 s (4 slow tests excluded); `candidate-public-
  reproduction` skipped as expected; `candidate-frontend` passed. The
  opt-in gate's ineligible expected and comparison-failure paths were also
  exercised manually: both wrote persistent per-layout `failure-<layout>.json`
  files and exited 1.
- `pyright tools/suggestion-record.py tools/suggestion_schema.py
  tools/candidate-eval.py tools/candidate-fixture-check.py
  tools/candidate-public-reproduction.py tools/personal-log-words.py` —
  0 errors, 0 warnings.
- `python3 tools/doctor.py libhunmin/data` — passed.
- `python3 tools/docs-lint.py --build-dir build-464-check` — 0 errors (8
  pre-existing abbreviation warnings).
- `python3 tools/req-map-check.py --build-dir build-464-check` — all 115 rows
  resolve, every SPEC requirement id has a row.
- `python3 tools/wiki-lint.py` — 0 errors (83 advisories, unchanged).
- `python3 tools/check-suggestion-optout.py --build-dir build-464-check` —
  passed (4 default items clean).

## Pending (not claimed)

- The actual public held-out reproduction run with external documented data
  and expected files (no public profile is equality-eligible from committed
  data without it; the AI Hub part of the B11 licence/provenance ruling was
  resolved 2026-12-21, `docs/DESIGN-CANDIDATE-MODEL.md` §4.1; the derived
  candidate artifact was built and committed later, recorded in
  `docs/IMPLEMENTATION-456.md`).
- Real live TSF installed-build, Android emulator/phone and fcitx5/IBus
  reports (`[person]`/`[device]`); only the synthetic TSF-shaped/Android-shaped
  ring path is asserted by ctest.
- Provider attach/live-key wiring, calibration/key-recency formula adoption
  and location, rollback thresholds, show/select policy (#308), and
  unbound-capture measurement mode in bound frontends remain open.
