# PLAN-0.5 — implementation-plan intake for the next lane

Status: **planning input, not a ruling and not a release lane.** `docs/MILESTONES.md`
currently defines 0.1–0.4 and 1.0 only. Nothing here commits hunmin to a 0.5
release, creates an issue, adds a REQ id, or changes the ABI. The maintainer
rules the lane and each requirement; this file is the list those rulings are made
from.

Purpose: this is the 0.4 instance of the official next-lane intake procedure
(`AGENTS.md` rule 8, `docs/AGENT-WORKING-PROTOCOL.md` §4a). While 0.4 is being
implemented, record ideas here **with their source and evidence grade** instead
of starting a second task in the same worktree. When 0.4 is released, turn the
rows whose gates are satisfied into GitHub issues. One task, one worktree; an
issue carries a measurement or a request for a ruling, not a decision.

Evidence grades follow `docs/MODES-MEASUREMENT.md` §5 rule 7:
`engine-measured`, `readable-prior-art`, `reported`, `unverifiable-here`.
Planning slugs (`P05-*`) are local keys for this file. They are **not** REQ ids;
a REQ id exists only after the corresponding SPEC entry and REQ-MAP row land.

## 1. What 0.4 leaves open, and what that means for 0.5

- **Input hints.** HINT-engine-role is ruled: each frontend reads its own signal, a single
  pure function decides, and the engine gains no mode flag or ABI symbol
  (#333 §9 HINT-engine-role). The Windows half now reads `GUID_PROP_INPUTSCOPE` and suppresses
  composition in secure fields (`docs/SPEC-TSF.md#§TSF19`); the Linux half
  (#343) and the Android surface (#333) are separate lanes. HINT-numeric-surface, HINT-numeric-key-set and HINT-password-surface–HINT-enter-keycap-and-caps
  are still open. `engine-measured`.
- **Autocomplete.** #308 defines a mid-eojeol suggestion feature distinct from
  the whole-buffer Hanja path. The candidate API (`hunmin_suggest_*`) and three
  candidate windows exist, but no requirement names autocomplete, the four
  “when / what / how many / select” questions are unruled, and `krdict` is a
  Hanja conversion table rather than a completion lexicon (`docs/SPEC-SCHEMA.md`).
  `engine-measured` against this tree; the size estimate in #308 is an estimate,
  not a measurement.
- **Partial-match Hanja.** Track 4 (#286/#301) is a 0.4 lane. HPX measured a
  prefix recommendation saving 2,542–3,288 selection keys per 1,000
  multi-syllable tokens with automatic re-open, versus 866–1,561 with F9 each
  round (`engine-measured`, `docs/OPTIONS-MEASURED.md#HPX-3`). The remainder
  handling, the consumed-length ABI shape and the list policy are ruled in
  `docs/SPEC-FRONTEND.md#§FE21`; the pass line is still a ruling. Anything
  Track 4 does not finish is a carry-in, not a new idea.
- **Design comparisons.** #339 prices hint / explicit trigger / stem+particle
  on one reviewed case set; #307 separates user-selected domain modes from
  editor-provided hints. Both are inputs, not implementations.
- **Budgets.** The linux job's segment sum is about 78 s against a 180 s
  ceiling, while the local inner and slow budgets were already over on master
  before these features (`engine-measured` when recorded,
  `docs/CI-TIMING.md` §5/§6; not re-measured here). Every row below inherits the rule: measure with
  `tools/ci-time-budget.sh` before adding a test; a budget is not a reason to
  drop coverage.

## 2. Candidate rows

A row is a plan candidate, not a promise. `gate` is the condition that must be
written down before an issue is created; `verification` is the command or
observable that will close the resulting issue.

| slug | idea | source | measured signal / why | gate before issue creation | proposed issue (type) | verification |
|---|---|---|---|---|---|---|
| P05-AC-GATE | Autocomplete ruling: when to show, how many, thresholds and the exact selecting key (what selection does to the buffer is now FE24) | #308; FE24; FE25 | API and three candidate windows exist; FE24, FE25 and amended KP27 are recorded in docs/SPEC-FRONTEND.md, docs/SPEC-ANDROID-KEYPAD.md and docs/REQ-MAP.md; #456's measurement rounds 1–5 are docs/CANDIDATE-MODEL.md (Round 4 uses sin3-p2-basic as primary per the maintainer's 2026-12-20 ruling, with dubeolsik comparison; Round 5 is error-cause analysis by surface/layout with key replay and position/cascade tables); four show/select questions remain unruled (#308) and device latency is pending (`engine-measured`) | maintainer answers #308’s four questions **and** rules whether 0.5 exists; the KP27 REQ entry and REQ-MAP row now exist | `[engine] autocomplete ruling gate (question)` | a confirmed show/select ruling; no code |
| P05-AC-LEX | Completion lexicon with provenance, licence, search key and `doctor.py` rule | #308; #456; FE24; `docs/SPEC-SCHEMA.md` | `krdict` is shaped for Hanja lookup; #456 measured a 214,493-entry public-data lexicon with licences; bulk corpora stay outside the repository (`engine-measured`) | FE24 confirmed; lexicon source and terms recorded beside the artefact | `[data] completion lexicon provenance and schema (task)` | `schema-contract`, `tools/doctor.py`; provenance beside the artefact |
| P05-AC-POLICY | Extend the shared pure hint policy with a completion filter/suppression answer; keep the mechanism in each frontend | #333 §9 HINT-engine-role; #344; #343 | only password bypass is ruled (`TSF19`); URL/email judgement is #333 §9 R5 (`engine-measured`) | REQ row exists; R5 decision recorded; TSF and Linux signal tables recorded | `[frontend] shared hint-to-completion policy (task)` | `tsf-test` plus the Linux/Android lanes; no new engine mode flag |
| P05-AC-UI | Render the shared completion/typo-corrected candidate kind through the existing windows on all four frontends (TSF, fcitx5, IBus, Android) | #456; FE24; `libhunmin/include/hunmin.h` | candidate windows exist; fcitx5’s adapter is reviewed against FE11’s ownership boundary and its LOC signal (`engine-measured`; #308's size estimate is not a measurement) | ABI acceptance if a new symbol is needed; P05-AC-LEX and P05-AC-POLICY | `[frontend] completion candidates through the existing window (task)` | three frontend candidate tests; `tools/ci-time-budget.sh` before adding them |
| P05-T4-CARRY | Track 4 leftovers: pass line, remainder handling, window re-open per frontend | #286/#301; `docs/OPTIONS-MEASURED.md#HPX-3` | HPX measurement exists; the ruling values do not (`engine-measured`) | maintainer rules the pass line and ABI contract; 0.4 close review says what actually shipped | `[0.5] Track 4 carry-in: <named decision> (task)` | engine prefix test + frontend re-open tests; `abi` |
| P05-T2-CARRY | Implementation of the design #339 selects (hint / explicit trigger / stem+particle) | #339 | case-set measurement is the track’s purpose; no design is selected (#339) | maintainer selects a design from the measured case set; REQ row for the new behaviour | `[engine] implement the selected `TRACK-autoswitch-improvement` design (task)` | the same case set used for the comparison; `ctest -j16 -LE slow` |
| P05-KEY-GEOM | Key size or hit-area correction from where presses actually land: change key sizes, keep the keys and shift/enlarge their hit areas, or learn a per-device / per-person offset | maintainer, 2026-12-01 (“키 크기를 변경하거나, 혹은 키는 그대로 두고 인식하는 영역을 조정하거나 … 사용자에 대한 학습을 통해 offset을 부여하는 방식”); KP26; `docs/TOUCH-GEOMETRY.md` §5 | the data now exists: the press record carries the press point plus the keycap size (KP26; KP27 folded it into `ui: press`), `tools/touch-geometry.py` reports per-key centroid/spread/near-edge share, and `tools/input-cost.py` scores the same session (KP25). Prior art retrieved (`readable-prior-art`): Holz & Baudisch CHI'10, Himberg & Häkkilä MobileHCI'03, Bi & Zhai UIST'13/'16, Tani & Yamada TAI'13/ROMAN'15, Yang et al. CHI'11; patents `US10156981B2`, `KR102079985B1`, `CN119806376A` (`docs/TOUCH-GEOMETRY.md` §5) | a ruling that names **which** of the three designs is tried first and whether the offset is per-device or per-person; a REQ entry for the chosen design (KP27+) before any implementation; a measured baseline session (KP25 cost + KP26 centroids) for the comparison | `[android] hit-area/offset correction — <design> (task, after the ruling)` | `touch-geometry-selfcheck` + `input-cost-selfcheck`; before/after KP25 cost and per-key centroid on ≥1 device session; `tools/ci-time-budget.sh` before adding tests |
| P05-DOMAIN | User-selected domain modes, kept separate from editor hints | #307; `docs/DESIGN-ANDROID-INPUT-HINTS.md` §1 (parallel #333 branch) | the boundary between the two ideas is recorded; no mode contract exists (`readable-prior-art`) | maintainer rules the mode contract and its REQ id | `[engine] domain mode contract (question, then task)` | a SPEC entry before any implementation; `req-map` |
| P05-LID | Lightweight language identification at eojeol boundaries, so typing needs no Han/Eng key | maintainer ruling 2026-12-05 ("1 -> 0.5로 보내자"); #380; `docs/USABILITY-0.4-PLAN.md` §7.1 | LDE 25.91 µs/inference and fastText LID.176 are `readable-prior-art` (abstract/metadata); short tokens and code-switching are the known weakness, which is exactly `opencode`/`pwd`; nothing measured in this tree | a ruling naming the model and its integration point, and a REQ entry (SPEC + REQ-MAP) if judgement changes; a case set seeded by the four 2026-11-21 failures | `[engine] lightweight language-ID prototype (task, after the ruling)` | `hunmin-sim --batch` over the case set plus µs/eojeol on host and a device; `tools/ci-time-budget.sh` before adding tests |
| P05-TYPO | Physical-keyboard jamo-level typo correction from a 두벌식 adjacency confusion matrix (superseded 2026-12-20 by FE24: physical candidate model on sin3-p2-basic with key-sequence replay, rare-key recall, transposition and omission) | maintainer ruling 2026-12-05 ("1 -> 0.5로 보내자"); #381; `docs/USABILITY-0.4-PLAN.md` §9.2 | Korean jamo-level errors (ㅔ/ㅐ, wrong 초/중/종) differ from Latin character-level errors; no confusion matrix exists in this tree (`readable-prior-art`) | a ruling on whether a correction is proposed or applied, and which corpus derives the matrix; REQ entry before any behaviour change; the matrix must be derived from layout data, never hand-estimated | `[engine] jamo-level typo correction (task, after the ruling)` | golden correction cases derived from `libhunmin/data/layouts/`; `ctest -j16 -LE slow`; `tools/ci-time-budget.sh` |
| P05-LIVE-HINT | Finish the per-app signal tables: Notepad, browsers, terminals, WPF/WinUI, Android fields, GTK/Qt clients | #333 §2; #343; #344 §3 | the Windows table is currently `unverifiable-here`; the Linux/Android tables are not in the tree | no ruling needed; this is a measurement issue | `[tsf]/[frontend] live input-hint table (task)` | a table with grades and the probe command that produced it |
| P05-REPORT | One-screen usability summary table over the existing tools | #378 (moved out of 0.4, 2026-12-06); `docs/USABILITY-0.4-PLAN.md` §0 | the tools exist, but #378's comparison column has no product to fill it (`engine-measured` fact: no second IME can be run; maintainer, 2026-12-06) | a column design where every column is measurable **without** a second product, i.e. OFF/earlier-state instead of a commercial arm | `[tool] usability summary over existing tools (task)` | `--selfcheck` on a fixture; the tool prints no verdict string |
| P05-EVIDENCE | Mechanical completeness check over one experiment's capture | #379 (moved out of 0.4, 2026-12-06); `docs/USABILITY-0.4-PLAN.md` §0 | the field list in #379 requires a comparison product, which does not exist (`engine-measured` decision, 2026-12-06) | a field list without the comparator: capture scope, surface, device, settings, OFF baseline, per-press outcome, final text | `[release] capture-completeness check (task)` | fails on a fixture missing scope/device/settings/OFF baseline; passes on a complete one |
| P05-KEY-GEOM-HEATMAP | Contact area / heat-map recorded in the trace and summarised per key | #382 (moved out of 0.4, 2026-12-06); `docs/USABILITY-0.4-PLAN.md` §5, §6 고비용 기법 실험 | contact-shape decoding is `readable-prior-art` (metadata); Korean geometry is abstract-only: >70% of touch errors within 2 mm of a key boundary, predominantly below the key (DBpia `T16061438`) | a ruling that target devices expose more than a centroid, **and** `P05-KEY-GEOM` first, since an offset model may capture the same error | `[android] contact-shape signal in the trace (task, after the ruling)` | `touch-geometry-selfcheck` plus a before/after per-key table on one device |
| P05-POSTHOC | Post-hoc correction of a finished draft, with typo fixing and readability rewriting kept as separate functions | maintainer, 2026-12-06 ("오타가 많은 글을 썼을 때, 그 글을 자동으로 교정해 주는 건 어떨까"); field W9 of the 2026-12-06 research pass | a single applied correction gave 9.7–12.8% shorter correction time (`readable-prior-art`, DOI `10.1145/3379337.3415857`); **no** source times candidate comparison; cheap acceptance adopts 65% of deliberately flawed suggestions (arXiv:2609.23936) | a ruling on typo-only vs readability, and on where the text is read: fcitx5 is barred from surrounding text by design (`docs/DESIGN-FRONTEND.md` item 9), so the committed-draft path exists on Android only | `[android] post-hoc draft correction, typo-only (task, after the ruling)` | total time from draft to accepted text, including reading/comparison/selection and repairing a bad suggestion; already-correct drafts as the negative control |
| P05-MULTI-CANDIDATE | Several candidate sentences per correction, with per-eojeol partial acceptance | maintainer, 2026-12-06 ("여러 문장을 만들어 주면 그 중에 선택하는 것도 좋지 않을까"); field W9 §7.1 | `new hypothesis` for the comparison cost; selection overhead flips the sign of the same candidate list on a keypad (`readable-prior-art`, MacKenzie 2002, DOI `10.1007/3-540-45756-9_16`) | `P05-POSTHOC`'s single-diff arm must first show a measurable gain, because candidates add reading on top of it | `[android] candidate sentences for a draft correction (task, after P05-POSTHOC)` | time including comparison; bad-choice acceptance; correct text unchanged; revert if review time exceeds the saving |
| P05-DELETION-OVERSHOOT | Bounded/anchored deletion, deletion preview with restore, and composition-unit (jamo/syllable) deletion | maintainer, 2026-12-06 ("정확했던 문자를 지우게 되는 원인"); field W2 addendum H1–H3 | the phenomenon is measured: correct characters erased exceed erroneous ones in transcription (1.17/0.39 laptop, 16.38/3.34 phone per trial; ~3 characters per correction action, DOI `10.1145/3332165.3347922`). The interventions are `new hypothesis` | a ruling on whether the delete key's unit may change at all, since backspace semantics are a requirement (`docs/SPEC-FRONTEND.md` §FE18) | `[android] bounded deletion (task, after the ruling)` | time to accepted text, correct-character deletions, characters per correction; revert if intended deletion slows or a false anchor blocks it |
| P05-SAME-TEXT-RETYPE | Detect a delete→retype of the same wording and suggest the original, so an intentional reconsideration costs no retype | maintainer, 2026-12-06 ("결국은 같은 말을 쓰는 경우도 있어"); fields W2 addendum H5, W7 H5 | `new hypothesis`: no read source counts the phenomenon; text snapshots make it observable | a measured frequency in the maintainer's own log before any UI exists | `[measurement] same-text retype frequency (task)` | same-text loops per 1,000 eojeol; time on the affected spans; stop if the frequency is near zero |
| P05-SURFACE-TRANSFER | Check whether a technique that works on one surface also works on the other | maintainer, 2026-12-06 ("온스크린 … 기법이 물리 키보드에서도 적용될 수 있는지 확인할 거야"); fields W3 §8.3, W3-K §5 | `unverifiable-here`: no read study measures one technique on both surfaces, and physical-keyboard geometry itself does not transfer unchanged to glass | a technique with a measured result on its home surface first | `[measurement] surface transfer of <technique> (task)` | the same protocol on both surfaces, reported separately, never pooled |
| P05-DEVICE-PERSON-OFFSET | Decompose per-key offset variance into device and person components before choosing a personalisation key | fields W3 §8.1 item 2, W3-K §Q4 | per-user gain is `readable-prior-art` (abstract level); the device-vs-person decomposition is `new hypothesis` — no source performs it | two devices for one person, one device for two people, from the same logging path | `[measurement] offset variance decomposition (task)` | variance decomposition, then time-to-accepted-text per layer; drop a layer that adds nothing |
| P05-INTENT-SUGGESTION-RECORD | One per-keystroke ranker that suggests at most one candidate, only when the input looks typed in the wrong mode; the shared suggestion record (what was suggested, what the person did next) is now FE25 (#428) and supplies personalisation and intended labels | #428; FE25; issue #424 (feasibility study, closed 2026-12-25); maintainer, 2026-12-19 ("꼭 필요한 시점에 떠야 하고, 그리고 그게 정확해야 해", "추천이 틀렸던 기록을 기반으로 학습할 수 있는 길"); `docs/INTENT-RANKING.md` §4–§6 | public-data base models reach 41–43 % wrong-mode recall, 11.6–11.8 % shown-candidate precision at show 0.20, and 22–24 % accepted precision at accept 0.90 on the maintainer's log (round 5); the best round-7 personalization reaches 28.99 % accepted precision, still against the 90 % bar; the misses are the maintainer's own vocabulary/distribution (`engine-measured`, rounds 5 and 7); the two-channel 1M transformer answers in 2.00 ms median per keystroke on this PC (p90 2.44 ms; single-channel round-3 1M 0.89–0.99 ms) (`engine-measured`) | a ruling that the show-only experiment may run with no auto-accept, and a decision on where the suggestion record lives; the REQ entry and map row for any new behaviour written first | `[engine] suggestion record and personal-vocabulary features for the intent ranker (task, after the ruling)` | wrong-mode recall, shown-candidate precision and accepted precision measured on later input, each version against OFF and the previous version; revert if accepted precision stays below 90 % or wrong suggestions per 100 keystrokes exceed the ruled limit |
| P05-INTENT-PUBLIC-DATA | Public training data for the ranker with verified licences: tldr pages, man-page synopses, permissively licensed code and docs (usable today); National Institute of Korean Language corpora (gated: membership, login and prior approval); AI Hub data usable for non-profit research/development with source attribution and derivative works distributable under the maintainer ruling of 2026-12-21 (`docs/DESIGN-CANDIDATE-MODEL.md` §4.1; raw originals must not be redistributed); a redistributable typed-message corpus (none found) | `docs/INTENT-RANKING.md` §3 (data sources and licences); `docs/PLAN-0.5.md` licence rule for bulk data | the public base has 200,556 pairs from 18 fetched round-2 files plus three delivered public collections, built without anyone typing; the round-6 document-level holdout gives 123,228 training pairs and 134,715 held-out pairs with zero token-form leak; AI Hub is usable under the 2026-12-21 attribution/derivative ruling (raw corpora stay outside), while the membership/login-gated National Institute of Korean Language corpora were not obtained, so the Korean side is thinner than the Latin side (`engine-measured`) | the maintainer obtains the gated National Institute of Korean Language corpora, or rules that a typed-message corpus may be redistributed; AI Hub usage follows the 2026-12-21 ruling | `[data] ranker training data with provenance (task, after the gated sources are available)` | a `meta.json` written by the fetching tool beside every artefact; sha256 per artefact; ShareAlike data in its own directory |

## 3. Intake during 0.4 implementation

When work on a 0.4 issue surfaces a possible 0.5 item, add one row to §2. A row
must name: the source issue or artefact, the grade of the signal, the gate, and
the verification surface. If the idea would add an engine mode, an ABI symbol or
a new requirement, mark its gate as a ruling — do not implement it “while we are
here”. If two rows describe one design, merge them rather than filing twice.

| date | source | slug added or changed | what the signal was |
|---|---|---|---|
| 2026-12-05 | maintainer ruling "1 -> 0.5로 보내자"; #380, #381 | P05-LID, P05-TYPO | 둘 다 0.4가 아니라 다음 마일스톤 — `docs/USABILITY-0.4-PLAN.md` §3.1/§11/§12/§13/§14.4를 그 판정에 맞춤 |
| 2026-11-29 | #344 comment (HINT-engine-role) and this tree | P05-AC-GATE, P05-AC-POLICY, P05-LIVE-HINT | shared pure policy ruled; only password bypass implemented; live table absent |
| 2026-12-06 | maintainer constraints (no cross-product comparison; local-only personal log; one evaluator) and the 0.4 usability research pass | P05-REPORT, P05-EVIDENCE, P05-KEY-GEOM-HEATMAP, P05-POSTHOC, P05-MULTI-CANDIDATE, P05-DELETION-OVERSHOOT, P05-SAME-TEXT-RETYPE, P05-SURFACE-TRANSFER, P05-DEVICE-PERSON-OFFSET | #378, #379, #382 moved out of 0.4; the maintainer's post-hoc-correction and multi-candidate ideas recorded with their gaps |
| 2026-12-19 | #424 feasibility study (rounds 1 and 2, PR #425, PR #426) and the maintainer's words in its body | P05-INTENT-SUGGESTION-RECORD, P05-INTENT-PUBLIC-DATA | one small ranker suggesting one candidate is cheap in latency (1M transformer 1.1 ms) but no measured model reaches the 90 % accepted bar; the misses are the maintainer's own vocabulary, so the suggestion record and personal-vocabulary features come next |

## 4. Handoff at the 0.4 release

1. Read §2 in order. For each row whose gate is satisfied, create **one** issue
   with the repo's title format `[<scope>] <brief>` and the label required by
   AGENTS.md: `task` for a measurement or implementation, `question` for a
   request for a ruling. The issue body carries the row's `measured signal`,
   `verification` and a pointer back to this file; a `question` body quotes the
   exact wording the maintainer is asked to decide.
2. A requirement id is written into the issue only if a SPEC and REQ-MAP row
   already exist. Otherwise the issue stays `blocked` until the ruling lands —
   the issue does not invent the requirement.
3. The maintainer rules whether 0.5 is a lane. If it is, `docs/MILESTONES.md`
   gains a 0.5 section; this file stays the intake list, not a second status
   board. If it is not, the rows remain a carry-in list for 1.0's usage-polish
   pass.
4. One task, one worktree, branch `task/<id>-<slug>`. A PR closes at most one
   issue; the maintainer closes the issue after verification. Closing an issue
   is never part of the implementation commit.
5. Move a satisfied row into the release section only after its issue is
   closed. Do not delete rows that were overtaken — mark them with the ruling
   or measurement that ended them, so the same idea is not re-proposed.

## 5. What this file deliberately does not do

- It does not add a 0.5 row to `docs/MILESTONES.md`; that is a maintainer ruling.
- It does not restate requirement prose, name a new REQ id, or accept an ABI symbol.
- It does not create GitHub issues or close any of the open ones.
- It does not turn a measurement into a verdict: HPX and CI figures are inputs
  to the rulings listed above, not pass lines.
