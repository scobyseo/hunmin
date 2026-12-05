# Trace fixtures — one session, four producer shapes

`tools/trace-fixtures-check.py` (ctest `trace-fixtures`) reads these four files
with the ONE reader contract, `tools/trace_schema.py`, and asserts that the
counts a person compares with what they typed agree across all four: events,
presses, declined, release echoes. That is issue #374's goal in a test — not
"four logs in the same format", but "one evaluation can compare them".

## What the session is

The same short session on every platform:

| line | what happened |
|---|---|
| 1 | meta |
| 2–4 | three keys composing 안 (`preedit` grows ㅇ → 아 → 안) |
| 5 | the boundary space: it delivers "안" (`commit`, `consumed: false`) |
| 6 | a key whose word the engine judged Latin (`judged`, and `mode` after) |

`in.base` is the engine's shared key identity (`docs/trace-spec.md`, "What is
identical on every frontend"), so those values are platform-independent by
design; only `meta` differs per platform.

## Provenance — these are shaped, not captured

Each file is HAND-WRITTEN on 2026-12-05 from a measured capture of that
producer's shape, because no build on this host can produce all four at once
(Windows has no fcitx5; the AVD is a separate round). What each was taken from:

| fixture | measured source |
|---|---|
| `ibus.jsonl` | `engine-d1-ibus-trace-judged`'s own log (the IBus key path plus the sink), run 2026-12-05 |
| `fcitx5.jsonl` | a real `engine-d1-judgement` corpus replay with `-DHUNMIN_TRACE=ON` (203 lines; the per-key shape here is cut from it, 2026-12-05) |
| `tsf.jsonl` | `tsf-trace-writer`'s assertions on the TIP's sink (2026-12-05) — the Windows data path is a real backslash path, so the reader is exercised on escaped JSON |
| `android.jsonl` | the device log pasted in #374's comment (`TraceToggleReceiver`, AVD `hunmin-e2e`, 2026-12-04), then aligned with step 4 of #374 (judged/mode/t added, `char` omitted when absent) and re-measured through `HunminTraceRecorderTest` |

The `engine` value is the placeholder `5c8719c0…` in all four, because the
fixture's job is the shape of a line, not which build wrote a particular file.
`tools/personal-log-check.py` will report it as "sha absent from this clone:
cannot judge" — that is the intended answer for a sha this clone does not have.

## The declared table, not a smoothed-over gap

Each producer's set of optional fields is asserted against a table (`PRESENCE` in
`tools/trace-fixtures-check.py`), so a producer can neither gain nor lose a
field without the table moving in the same change. The table was the record of
a real gap while step 4 was open: Android wrote none of `judged`/`mode`/`t`
until its recorder was aligned with the contract, and it wrote `"char": null`
where the C/C++ writer omits the field. Both are now the same as the other
three, asserted by `HunminTraceRecorderTest.anEventCarriesTheSameFieldsAsEveryOtherProducer`.

Android still has its OWN writer: the "one writer per language" rule means C and
C++ share `frontends/common/trace/trace_dialect.c`, and Kotlin has one — this
recorder — which the fixture test holds to the same bytes-level contract.
