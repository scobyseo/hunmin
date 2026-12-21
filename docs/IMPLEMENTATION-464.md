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
    tallies, `kh_present`), `ew_stats`, `ed_stats`;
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
    matched sessions and matched rounds by outcome (no arm inference);
  - `--tsf-latency-log` embeds each `tools/tsf-candidate-latency.py` parser
    output verbatim under `tsf_latency.logs[]` in CLI order; `aggregate`
    merges counts/reasons and `capped=any` with no merged quantiles;
  - `time_split` at explicit `--split-cutoff-wt` or deterministic midpoint,
    with earlier/later round outcomes, ratios, per-version/surface/layout/
    kind/cause counts and latency quantiles, and
    `records_excluded_from_ingest`/`rounds_excluded_from_ingest` only for
    `unbound` (null with `ingest_controlled: false` otherwise);
  - `--eval-result` validates aggregate-only fields, rejects `queries` or any
    other field, accepts `candidate_set_sha256` as input validation only and
    never emits it; `--proposals-out` writes `proposals.json` with the exact
    top-level allowlist, `auto_applied: false`, evidence and sample gates;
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
  `inputs[].sha256`, `run_config.artifact_sha256`/`state_sha256`; 32/16-hex
  tokens rejected) and `privacy_problems`. The permissive fallback key regex
  was removed.
- `tools/candidate-eval.py` adds `--summary-out` (aggregate-only),
  denominator-exact `compare_expected` checks for `total`/`suggested` in
  metrics/by_class/by_prefix, `is_equality_eligible` and `compare_status`
  (`unverified`/`not_reproduced`/`reproduced`); selfcheck covers summary,
  eligibility and exact-denominator rejection.
- `tools/candidate-fixture-check.py` checks
  `libhunmin/tests/fixtures/candidate/profile-status.json`: allowed statuses,
  provenance/source table, expected files, hash format when present, and the
  rule that no committed profile is equality-eligible under B11; it no longer
  requires a 64-hex hash on every expected file.
- `libhunmin/tests/fixtures/candidate/profile-status.json` pins profile/
  ranker/layout statuses (`unverified` legacy dubeolsik snapshot, `partial`
  sin3 R5-2 references, `partial` R1–R4/replay/fixture, `different-shaped`
  charlm/hybrid/m2/m3, `absent` m4/m5, `unverified` live no-equality rows).
- `tools/candidate-public-reproduction.py` and ctest
  `candidate-public-reproduction` (registered tier-B, `SKIP_RETURN_CODE 77`):
  instant skip when external env paths are unset; runs baseline-r5-key +
  lexfreq on both layouts when `HUNMIN_CANDIDATE_HELDOUT`,
  `HUNMIN_CANDIDATE_DATA`, `HUNMIN_CANDIDATE_EXPECTED_DUBEOLSIK` and
  `HUNMIN_CANDIDATE_EXPECTED_SIN3_P2_BASIC` are set, rejecting non-equality-
  eligible expected files and writing failure lists.
- `tools/personal-log-words.py`: `slots_of(events, with_times=False)` optional
  timing metadata; default output unchanged.
- Docs: `docs/DESIGN-SUGGESTION-RECORD.md` #464 status, pending markers,
  post-extension measurement rows and implementation-status subsection;
  `docs/REQ-MAP.md` FE24/FE25 pointers/status.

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
  `null` and proposals carry a `direction` string or null. Proposals require
  observed run-meta options for show-policy targets, an equality-eligible
  artifact digest (`artifact_sha256`) for weights/error/calibration targets,
  an `--eval-result` aggregate for weights/error targets, key-recent feature
  evidence for calibration/key-recency targets, and a later slice of at least
  the named minimum for rollback targets. `formula_status: "open"` is recorded
  in docs, not invented as a new evidence key.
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

## Measurements (this PC, Python 3.13.14, 2026-12-21)

- Extended reader over a synthetic 1,048,832-byte schema-2 ring with 1024
  mixed records: analyze 88.3 ms, meta 1.0 ms, proposals 0.5 ms.
- Key-log join over a synthetic 10,000-line key log: 132.9 ms.
- Selfchecks (medians of 3 subprocess runs): suggestion-record 306.2 ms,
  candidate-eval 113.2 ms, tsf-candidate-latency 80.1 ms, touch-geometry
  128.8 ms, candidate-fixture-check 432.8 ms.
- New ctest `candidate-public-reproduction` default (external paths unset):
  Skipped in 0.22 s (`ctest --test-dir build-464-check -R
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
  134/134 passed in 66.2 s (4 slow tests excluded); `candidate-public-
  reproduction` skipped as expected; `candidate-frontend` passed.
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
  and expected files (B11 licence/AI-Hub provenance ruling still open; no
  public profile is equality-eligible from committed data).
- Real live TSF installed-build, Android emulator/phone and fcitx5/IBus
  reports (`[person]`/`[device]`); only the synthetic TSF-shaped/Android-shaped
  ring path is asserted by ctest.
- Provider attach/live-key wiring, calibration/key-recency formula adoption
  and location, rollback thresholds, show/select policy (#308), and
  unbound-capture measurement mode in bound frontends remain open.
