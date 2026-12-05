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

- **Input hints.** R3 is ruled: each frontend reads its own signal, a single
  pure function decides, and the engine gains no mode flag or ABI symbol
  (#333 §9 R3). The Windows half now reads `GUID_PROP_INPUTSCOPE` and suppresses
  composition in secure fields (`docs/SPEC-TSF.md#§TSF19`); the Linux half
  (#343) and the Android surface (#333) are separate lanes. R1, R2 and R4–R8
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
  round (`engine-measured`, `docs/OPTIONS-MEASURED.md#HPX-3`). Its pass line,
  remainder handling and consumed-length ABI shape are still rulings. Anything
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
| P05-AC-GATE | Autocomplete ruling: when to show, what to suggest, how many, what selection does to the buffer | #308 | API and three candidate windows exist; no REQ and four unruled questions (`engine-measured`) | maintainer answers #308’s four questions **and** rules whether 0.5 exists; REQ entry + REQ-MAP row written first | `[engine] autocomplete ruling gate (question)` | a SPEC id and a map row; no code |
| P05-AC-LEX | Completion lexicon with provenance, licence, search key and `doctor.py` rule | #308; `docs/SPEC-SCHEMA.md` | `krdict` is shaped for Hanja lookup; bulk corpora stay outside the repository (`engine-measured`) | P05-AC-GATE ruling names the source and its terms | `[data] completion lexicon provenance and schema (task)` | `schema-contract`, `tools/doctor.py`; provenance beside the artefact |
| P05-AC-POLICY | Extend the shared pure hint policy with a completion filter/suppression answer; keep the mechanism in each frontend | #333 §9 R3; #344; #343 | only password bypass is ruled (`TSF19`); URL/email judgement is #333 §9 R5 (`engine-measured`) | REQ row exists; R5 decision recorded; TSF and Linux signal tables recorded | `[frontend] shared hint-to-completion policy (task)` | `tsf-test` plus the Linux/Android lanes; no new engine mode flag |
| P05-AC-UI | Render a `completion` candidate kind through the existing windows on all three frontends | #308; `libhunmin/include/hunmin.h` | candidate windows exist; fcitx5’s adapter is near FE11’s thin-adapter budget (`engine-measured`; #308's size estimate is not a measurement) | ABI acceptance if a new symbol is needed; P05-AC-LEX and P05-AC-POLICY | `[frontend] completion candidates through the existing window (task)` | three frontend candidate tests; `tools/ci-time-budget.sh` before adding them |
| P05-T4-CARRY | Track 4 leftovers: pass line, remainder handling, window re-open per frontend | #286/#301; `docs/OPTIONS-MEASURED.md#HPX-3` | HPX measurement exists; the ruling values do not (`engine-measured`) | maintainer rules the pass line and ABI contract; 0.4 close review says what actually shipped | `[0.5] Track 4 carry-in: <named decision> (task)` | engine prefix test + frontend re-open tests; `abi` |
| P05-T2-CARRY | Implementation of the design #339 selects (hint / explicit trigger / stem+particle) | #339 | case-set measurement is the track’s purpose; no design is selected (#339) | maintainer selects a design from the measured case set; REQ row for the new behaviour | `[engine] implement the selected T2 design (task)` | the same case set used for the comparison; `ctest -j16 -LE slow` |
| P05-KEY-GEOM | Key size or hit-area correction from where presses actually land: change key sizes, keep the keys and shift/enlarge their hit areas, or learn a per-device / per-person offset | maintainer, 2026-12-01 (“키 크기를 변경하거나, 혹은 키는 그대로 두고 인식하는 영역을 조정하거나 … 사용자에 대한 학습을 통해 offset을 부여하는 방식”); KP26; `docs/TOUCH-GEOMETRY.md` §5 | the data now exists: `ui: touch` records the press point plus the keycap size (KP26), `tools/touch-geometry.py` reports per-key centroid/spread/near-edge share, and `tools/input-cost.py` scores the same session (KP25). Prior art retrieved (`readable-prior-art`): Holz & Baudisch CHI'10, Himberg & Häkkilä MobileHCI'03, Bi & Zhai UIST'13/'16, Tani & Yamada TAI'13/ROMAN'15, Yang et al. CHI'11; patents `US10156981B2`, `KR102079985B1`, `CN119806376A` (`docs/TOUCH-GEOMETRY.md` §5) | a ruling that names **which** of the three designs is tried first and whether the offset is per-device or per-person; a REQ entry for the chosen design (KP27+) before any implementation; a measured baseline session (KP25 cost + KP26 centroids) for the comparison | `[android] hit-area/offset correction — <design> (task, after the ruling)` | `touch-geometry-selfcheck` + `input-cost-selfcheck`; before/after KP25 cost and per-key centroid on ≥1 device session; `tools/ci-time-budget.sh` before adding tests |
| P05-DOMAIN | User-selected domain modes, kept separate from editor hints | #307; `docs/DESIGN-ANDROID-INPUT-HINTS.md` §1 (parallel #333 branch) | the boundary between the two ideas is recorded; no mode contract exists (`readable-prior-art`) | maintainer rules the mode contract and its REQ id | `[engine] domain mode contract (question, then task)` | a SPEC entry before any implementation; `req-map` |
| P05-LID | Lightweight language identification at eojeol boundaries, so typing needs no Han/Eng key | maintainer ruling 2026-12-05 ("1 -> 0.5로 보내자"); #380; `docs/USABILITY-0.4-PLAN.md` §7.1 | LDE 25.91 µs/inference and fastText LID.176 are `readable-prior-art` (abstract/metadata); short tokens and code-switching are the known weakness, which is exactly `opencode`/`pwd`; nothing measured in this tree | a ruling naming the model and its integration point, and a REQ entry (SPEC + REQ-MAP) if judgement changes; a case set seeded by the four 2026-11-21 failures | `[engine] lightweight language-ID prototype (task, after the ruling)` | `hunmin-sim --batch` over the case set plus µs/eojeol on host and a device; `tools/ci-time-budget.sh` before adding tests |
| P05-TYPO | Physical-keyboard jamo-level typo correction from a 두벌식 adjacency confusion matrix | maintainer ruling 2026-12-05 ("1 -> 0.5로 보내자"); #381; `docs/USABILITY-0.4-PLAN.md` §9.2 | Korean jamo-level errors (ㅔ/ㅐ, wrong 초/중/종) differ from Latin character-level errors; no confusion matrix exists in this tree (`readable-prior-art`) | a ruling on whether a correction is proposed or applied, and which corpus derives the matrix; REQ entry before any behaviour change; the matrix must be derived from layout data, never hand-estimated | `[engine] jamo-level typo correction (task, after the ruling)` | golden correction cases derived from `libhunmin/data/layouts/`; `ctest -j16 -LE slow`; `tools/ci-time-budget.sh` |
| P05-LIVE-HINT | Finish the per-app signal tables: Notepad, browsers, terminals, WPF/WinUI, Android fields, GTK/Qt clients | #333 §2; #343; #344 §3 | the Windows table is currently `unverifiable-here`; the Linux/Android tables are not in the tree | no ruling needed; this is a measurement issue | `[tsf]/[frontend] live input-hint table (task)` | a table with grades and the probe command that produced it |

## 3. Intake during 0.4 implementation

When work on a 0.4 issue surfaces a possible 0.5 item, add one row to §2. A row
must name: the source issue or artefact, the grade of the signal, the gate, and
the verification surface. If the idea would add an engine mode, an ABI symbol or
a new requirement, mark its gate as a ruling — do not implement it “while we are
here”. If two rows describe one design, merge them rather than filing twice.

| date | source | slug added or changed | what the signal was |
|---|---|---|---|
| 2026-12-05 | maintainer ruling "1 -> 0.5로 보내자"; #380, #381 | P05-LID, P05-TYPO | 둘 다 0.4가 아니라 다음 마일스톤 — `docs/USABILITY-0.4-PLAN.md` §3.1/§11/§12/§13/§14.4를 그 판정에 맞춤 |
| 2026-11-29 | #344 comment (R3) and this tree | P05-AC-GATE, P05-AC-POLICY, P05-LIVE-HINT | shared pure policy ruled; only password bypass implemented; live table absent |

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
