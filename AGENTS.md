# AGENTS.md — hunmin

Portable Hangul (한글) input engine: a C library with a stable ABI, and thin
frontends for fcitx5 and Android (a Windows TSF frontend is planned and does not
exist yet).

**Read this before contributing.** It is short on purpose. Anything about *this
machine* — toolchain locations, host quirks, what lives outside the repository
— is not here; it is in the workspace file named at the bottom. How an *agent*
works here (task contract, density, premise check, checkpoints) is
`docs/AGENT-WORKING-PROTOCOL.md`.

## How an agent works here

The formats, the rationale and the changelog are `docs/AGENT-WORKING-PROTOCOL.md`.
**These are the rules, and they bind every task:**

1. **Contract first** — five lines before working: the request, the kind of work
   (design / implementation / measurement / documentation / decision-support), the
   deliverable, **what will not be done**, and the one question — only if it cannot
   be collected.
2. **Collect before asking** — a question whose answer is in the tree, the issue,
   `git log`, `tools/agent-brief.sh` or a run artefact is pure cost. Ask only for
   intent, preference or a ruling; a question asked twice is a collection step that
   was skipped.
3. **Premise check** — start with `tools/agent-brief.sh <issue>`, which prints the
   issue, its stated premises, the paths it names, the commits since it was filed and
   the pending queue. A premise that moved is reported **before** the work.
4. **Decision requests** — six slots, one screen, one decision (protocol §2b); never
   a question at the end of a long analysis.
5. **Checkpoints** — ask before behaviour-changing code, before docs/wiki, and
   before anything touching `/usr`, a daemon, a force-push or an issue body.
6. **Revert first** — on the input, authentication or session path, restore the last
   known-good state before diagnosing.
7. **Friction is a changelog line** — `date / friction / missing information
   (collected: source, or asked) / change / revert`, in the protocol's §9. If the
   same gap recurs, the next version collects it instead of asking again.
8. **Next-lane intake** — while shipping version N, record ideas for N+1 in the
   release's `docs/PLAN-<N+1>.md` (for 0.4, `docs/PLAN-0.5.md`) with source,
   evidence grade, gate and verification. Do not implement them in the current
   lane or open issues before the gate is ruled; at the release handoff, turn
   satisfied rows into one issue each (protocol §4a).

## The one idea

**Layout behaviour is data, never code.** Adding a keyboard layout means adding a
JSON file and golden tests: no C, no engine rebuild. The engine knows how to
compose syllables and buffer an eojeol; it does not know what a keyboard is.

## Hard rules

- **So: a layout change stays inside `libhunmin/data/` and `tests/golden/`.**
  New *engine* behaviour needs justification in `docs/SPEC-P2.md`, and the
  default answer is to express it with the existing key primitives (`Literal |
  SlotJamo | Ambiguous | Sequence`) plus rule tables and per-layout flags — not a
  new branch in the engine.
- **No per-layout anything in the core.** No per-layout struct fields, no
  per-layout `switch`, no numeric layout ids in the ABI — strings only.
- **The ABI is append-only.** Accepting a new symbol is a deliberate act:
  ```sh
  nm --defined-only -g build/libhunmin.so | awk '{print $NF}' | grep '^hunmin_' | sort -u \
    > libhunmin/tests/abi/symbols.txt
  ```
  There is no `make abi-accept`; the `abi` test prints this command when it fails.
- **Never copy upstream code.** kime is GPL-3: read it for semantics, write the
  behaviour facts into `docs/` and golden vectors, copy nothing. libhangul
  upstream is frozen — no patches to the system libhangul, ever; we ship beside
  it.
- **pat.im/1136 and its `ist.xml` files are normative for the P2 layout
  specifically.** Where a P2 layout conflicts with an implementation, pat.im
  wins and the conflict is recorded in `docs/SPEC-P2.md`. No other layout has a
  normative source. Do not hand-edit `data/layouts/sin3-p2.json`; change
  `tools/ist2data.py` and re-run its selfcheck.
- **Commits keep `ctest` green**, and data changes must pass `tools/doctor.py`
  (which is also ctest `schema-contract`). No test is red in a fresh worktree
  by design; the dump-dependent data selfcheck was unregistered 2026-10-17
  (maintainer instruction — revisit it at its own dev stage), so its
  self-contained converter guard is ctest `krdict-fixture`. Check the baseline
  anyway before believing you caused a red run.

## Guidelines

Not hard rules, and they bend when the case demands — a rule you cannot weigh
is a rule you stop reading.

- **Frontends own host integration only** (`docs/SPEC-FRONTEND.md#§FE11`): an
  adapter owns platform key/event translation, host delivery/rendering, host
  config storage/UI, host capability/permission mapping, and host-specific
  presentation. Shared behaviour lives in `libhunmin` or `frontends/common`
  with one implementation for behaviours multiple frontends need; it is never
  duplicated across adapters. Adapter line count is only a signal that shared
  logic may have leaked, never a pass/fail budget and never a reason to drop a
  feature or shave a test. 같은 기능이 여러 프런트엔드에 필요하면 공통 코드 한 곳에서 구현하고, 구조를 옮기는 제안은 승인을 받은 뒤 구현한다.

## Commands

```sh
cmake -B build && cmake --build build          # engine + hunmin-sim + tools

# Tests. Everything is labelled; select rather than grep for names, because the
# Android corpus test names are generated from filenames and break silently.
# -L/-LE take an UNANCHORED regex, so -L tier-D selects D1/D2/D3.
# -j is this machine's core count, not a rule; drop it on a smaller box.
ctest --test-dir build --output-on-failure      # the full suite
ctest --test-dir build -N -L tier-D            # list a selection, run nothing
ctest --test-dir build -j16 -L tier-A          # "I touched the engine"
ctest --test-dir build -j16 -LE slow           # the inner loop: everything cheap
ctest --test-dir build -j16 -LE mutation       # nothing that rewrites your tree
tools/ctest-select.sh -L tier-D                # prints what it runs AND what it
                                               # will not, then runs it
tools/ci-time-budget.sh build                  # measure the suite against the
                                               # time budgets, BEFORE pushing

## Time budgets, and why they are rules

CI minutes are a cost, and a job with no ceiling is a job whose cost is
unbounded — the same overspend shape that got CI usage suspended, one level
down. So the budgets are enforced, not aspirational:

| What | Budget | Where |
|---|---|---|
| inner loop `ctest -j16 -LE slow` | **30 s** | here |
| slow tier `ctest -j16 -L slow` | **60 s** | here |
| the `linux` CI job, wall clock | **3 min** | `.github/workflows/ci.yml` |

The 3-minute job ceiling is met by two levers, both measured in
`docs/CI-TIMING.md` §5: excluding the unit tier from the linux job's suite (ctest
269 s → ~37 s, because the `android` job already runs those tests) and, since
issue #322, installing the **distro** fcitx5 via apt instead of building 5.1.13
from source (the floor is now 5.1.7, which Ubuntu 24.04 ships). The 197 s
source build and its cache are gone, so the cold path and the warm path are the
same path and the ceiling no longer depends on a cache hit.

`tools/ci-time-budget.sh` measures all three and fails when one is over. Run
it before pushing anything that **adds a test**, because that is the change
that spends the budget and the one whose cost is invisible until CI is red.

**A budget is not a reason to drop coverage.** When a new test pushes a budget
over, the first move is to make the test cheaper — fewer fixed sleeps, fewer
cases, a tighter selection — not to leave the behaviour unasserted. A bug fix
whose regression test cannot be afforded is a fix that will regress again. If
the test genuinely cannot be made cheap, it belongs in the `slow` tier and the
budget line moves with a measurement recorded next to it, not by feel.

**Local and CI do not measure the same suite, and the script says so rather
than hiding it.** The unit tier registers only where `ANDROID_HOME` is set, so a
host without the Android SDK never sees its ~232 s; tier D3 skips on the
runner image, so CI never pays for what local runs. A green local run is
therefore not by itself evidence about the CI budget — read the delta the
script prints.


./build/hunmin-sim --data libhunmin/data --layout dubeolsik --keys 'dkssud ' [--trace]
./build/hunmin-sim --data libhunmin/data --check tests/golden/ref-dubeolsik.jsonl

python3 tools/kbd2data.py --orig data-orig/libhangul --out libhunmin/data
python3 tools/extract_tables.py                # regen src/tables.{c,h} from libhangul
python3 tools/ist2data.py                      # sin3-p2 / sin3-p2-yet, with selfcheck
python3 tools/doctor.py libhunmin/data         # data lint
python3 tools/docs-lint.py --build-dir build   # guards figures quoted in prose
python3 tools/wiki-lint.py

# The libhangul parity oracle is ON DEMAND (issue #335): the default configure
# needs no libhangul and registers neither parity test. Pass a prefix, an
# in-tree libhangul build dir, or a libhangul.pc; it configures build-oracle
# with -DHUNMIN_LIBHANGUL_ORACLE=ON, never rewrites tests/golden/, and records
# the oracle version in tests/golden/oracle-check.json. Run at a milestone
# boundary and on any composition-path change (docs/TESTING.md "Tier A").
tools/oracle-check.sh /usr
python3 tools/golden-checksums.py --check      # ctest golden-integrity; --write
                                               # only after a reviewed golden change

# Tier C: regenerate the conformance corpus from a tier A golden, then re-run the
# gate. --emit refuses a changed .gold without --accept-changed; review diffs,
# never blind-accept (docs/trace-spec.md).
cmake -B build -DHUNMIN_TRACE_BUILD=ON
python3 tools/gen-conformance.py --golden tests/golden/p2-2-1-basic.jsonl \
    --platform x11 --layout sin3-p2-basic --case basic-syllables \
    --out tests/conformance/x11/basic-syllables.trace.in
python3 tools/trace-check.py tests/conformance/x11/basic-syllables.trace.in \
    --runner build/frontends/fcitx5/test/trace-emit --emit
```

Test counts vary with the configuration (Android SDK, JDK, NDK, trace build), so
no bare count belongs in prose. `docs-lint` checks that it has not crept back in.

### Text or jamo → keystrokes: use the tools, never re-derive it

Turning text into keystrokes is solved in this tree, and hand-rolled versions of
it are the recorded failure mode — six harnesses that returned confident zeros
(`docs/MODES-MEASUREMENT.md` §3), one of them a hand-derived jamo map.

- **`tools/jamo-keytable.py`** — jamo → key for a 세벌식 layout, probed per slot:
  초성 and 종성 sit on different physical keys, 겹받침 is two jong keys, and the
  three twin 중성 (ㅗ/ㅜ/ㅡ) record which member the table took. `--table-out`
  caches it; `gen-cultural-golden.py --jamo-table` consumes the same artefact.
- **`tools/sin3p2-ksgen.py`** — BFS over the layout automaton, for the cases
  where a per-jamo table is not enough (a key's output depends on the slots
  already filled).
- **`tools/modes-metrics.py`** — whole-sentence keys for a replay, including the
  other half of the mapping: `probe_literals()` for digits and punctuation. **Do
  not assume ASCII identity.** sin3-p2 types `; " '` as Shift+P / Shift+K /
  Shift+J, while the `; " '` keys themselves emit jamo; a key is a literal only
  when it delivers the character *and* leaves nothing composing.

`hunmin-sim --batch` is the oracle all three probe with, at ~869k evaluations a
second. Chain to it; do not reimplement composition, and take the text or corpus
as an argument rather than hardcoding one.

## Layout

```
libhunmin/     core C + data/{layouts,compose,hanja,krdict,idioms}/ + tools/
frontends/     fcitx5/ (C++ addon), android/ (Kotlin IME + JNI);
               android builds with Gradle, NOT the top-level CMake
tests/         golden/ conformance/ e2e/ manual-checklists/
libhunmin/tests/abi/symbols.txt   the ABI symbol list lives under libhunmin/
wiki/          how we got there: session records, overturned verdicts, decisions
```

## Licences, and data that is deliberately absent

Bundled data carries its own terms, recorded per directory in
`libhunmin/data/*/LICENSE.md` and in `debian/copyright`: `hanja/` is BSD-3 from
libhangul, `idioms/` is MIT, and **`krdict/` is CC-BY-SA derived from the
국립국어원 한국어기초사전** and is kept in its own directory so the ShareAlike
term does not reach the rest of the data.

Two rules follow from this and they are not optional:

- **An artefact without retrievable provenance is not evidence.** When a tool
  produces data, that tool writes the provenance next to it — source, method,
  what was excluded and by how much, and what the artefact does *not* represent.
  A `meta.json` edited afterwards has already drifted from the tool.
- **Bulk corpora live outside this repository**, for licence and size reasons.
  Do not commit them, and do not hardcode a path to one into a committed tool —
  take it as an argument or derive it from the script's own location.

## Working rules

- **Never decide on your own, and never write the verdict down.** A negative
  result is a finding; "therefore reject it" is a decision, and the maintainer
  makes it. The same rule seen from the writing side: a record of measurements
  is a contribution, a ruling pre-empts the person entitled to make it. Equally,
  a ruling is not closure — it authorises implementation and verification, not
  the end of measuring what it did not cover.
- **Check the maintainer's claims as carefully as your own.** Stated premises get
  verified too. Twice a stated premise did not hold — and both records name what was
  actually checked, which is narrower than "it was false": the commercial-software
  premise was checked against the implementations readable here (kime, ibus-hangul,
  fcitx5-hangul), so the finding is *no precedent in the readable set*, not a claim
  about software nobody can inspect; the symbol one was reproduced in the engine
  (`hunmin-sim --keys 'rk,rmf'` composes after the comma), where the conclusion was
  right for a different reason. `docs/MODES-MEASUREMENT.md` §5 rule 7 is the
  vocabulary: `engine-measured`, `readable-prior-art`, `reported`,
  `unverifiable-here`. A maintainer's experience is a phenomenon, never a premise to
  be refuted.
- **The maintainer's words are the requirement, not your paraphrase.** Quote them
  where the exact wording matters, and check the quotation against what was
  actually said. A paraphrase drifts, and the drift is what gets built.
- **The purpose of an analysis is to find the optimum design, not to judge one
  candidate.** Present designs as comparable; leave the choice open. Analysis
  that concentrates on whether one design is right has missed its job.
- **Mine the data before adding a dependency.** When something already on disk
  could answer the question, measure it rather than importing something new.
- **Do not argue that a requested feature is unnecessary.** The answer to "should
  we" is what it costs and how it compares, never a verdict. Absence of prior art
  is a gap, not a judgement.
- **Document first, and never skip it.** Undocumented work gets repeated.
- **Record what you got wrong, so it is not repeated** — including that a past
  mistake may later be the right call; say so, and say what would change it.
- 같은 실패를 반복하지 않는다. stale 결과를 다시 돌리기 전에 최신 결과를 확인한다. 같은 실패나 증상이 다시 나오면 새 우회를 적기 전에 그 수정이 이번 실행에 실제로 적용됐는지(머지 시각 vs 실행 시각, 로그의 실제 플래그)와 이전 수정이 왜 듣지 않았는지 먼저 밝히고, 작은 수정은 미루지 말고 현재 브랜치에서 한다.
- 자기가 만든 결과(PR 체크·로그·테스트)의 확인은 그 작업의 일부다. "확인해 드릴까요?"처럼 선택지로 묻지 않는다.
- 요청이 점검이나 계획이면 출하·릴리스 절차를 제안하지 않는다.
- 같은 도구·같은 오류가 **2회** 연속이면 거기서 멈추고, 무엇이 틀렸는지 한 문장으로 적은 뒤 접근법을 바꾼다. 그대로 재실행하지 않는다.
- 편집은 이전 읽기 결과를 근거로 하지 않는다. 직전에 다시 읽은 정확한 문자열로 한 번에 적용하고, 실패하면 파일을 다시 읽은 뒤 전략을 바꾼다.
- 긴 CLI 문자열(이슈 본문, PR 본문, automation prompt 등)은 셸 백틱·명령치환을 쓰지 말고 `--body-file` / `--text-file` / `--prompt-file`로 전달한다. 셸에 인라인 스크립트(`python3 -c '…'` 같은 형태)를 넣지 않는다. 중첩 인용은 한 번에 깨지므로 heredoc이나 파일로 넘긴다.
- 빌드·테스트 명령의 출력을 파이프로 걸러 호출하지 않는다. 전체 출력을 파일로 남기고(`… 2>&1 | tee /tmp/build.log`) 그 파일에서 원인을 찾는다. 한 줄로 줄인 실패는 원인을 지워서, 같은 빌드를 다시 돌리게 만든다.
- 재빌드가 필요한 실험을 설계하지 않는다. 확인할 분기는 런타임 인자나 플래그로 두고 한 번 빌드해 양쪽을 돌린다. 실험 코드는 결과를 로그로 남기고, 답이 나오면 되돌린다.
- Android 계측 테스트 메서드 이름에 공백을 넣지 않는다. 백틱 이름은 DEX `SimpleName` 제약으로 R8에서 빌드가 실패한다.
- 식별자(REQ id, KP id, E 번호, 이슈 번호, 도구 이름)는 답변에서 처음 쓸 때 그것이 가리키는 것을 함께 적는다. 독자가 다른 문서를 열지 않고 읽을 수 있어야 한다.
- 답변에서 묶음에 이름을 새로 붙이지 않는다("층", "단계", "레이어" 등). 묶음에 무엇이 들어 있는지 직접 적는다.
- "게이트"는 릴리스 전에 모든 테스트가 통과해야 한다는 뜻으로만 쓴다. 그 밖의 것은 무엇을 확인하는지와 누가 판단하는지를 적는다.
- 보내기 전에, 답변에 쓴 식별자를 모두 나열하고 각각 뜻이 적혀 있는지 확인한다.
- 영어 단어를 그대로 옮겨 한국어에 없는 표현을 만들지 않는다. 코드의 동작은 한국어에서 실제로 쓰는 동사로 적는다(예: "flag를 세운다"가 아니라 "변수 값을 참으로 바꾼다", "set한다"가 아니라 "값을 정한다"). 기술 용어와 코드 식별자는 원어 그대로 쓰고, 그 뜻을 풀 때만 자연스러운 한국어를 고른다.
- 리뷰 결과의 "blocking"은 **필수 수정사항**, "non-blocking"은 **권고사항**으로 쓴다. 필요하면 괄호로 원어를 붙인다(예: 필수 수정사항(blocking), 권고사항(non-blocking)). "비막는"처럼 어색한 표현을 만들지 않는다.
- **Keep the documents consistent, and ask when two disagree.** Where two
  documents contradict, do not pick the newer one — the older may encode a
  decision, or the newer measurement may be wrong.
- **Commit per phase.** A commit carries the measurements and the still-failing
  parts, not only the diff.
- **Give choices clearly, with a recommendation** and the deciding reason in one
  sentence. Say what evidence would change it.
- **Hand over procedures as files, not as prose in chat** — anything a person
  would type goes in a script under `tools/` or `~/.local/bin/`.
- **Write in English unless the content is specifically Korean.** This is about
  prose: documents, comments, commit messages. It is **not** about data files —
  layout tables, the hanja dictionaries and the corpus extracts are Korean text
  and stay that way. Technical terms, paths and identifiers stay in English
  regardless.
- **Hanja only when it is the subject matter.** The hanja-conversion feature may
  show `(ㄷ,旦)→旦`, a pat.im citation, a glossary entry. Hanja characters in
  ordinary English or Korean prose are contamination — a term that happened to be
  known in Chinese leaking through.
- **No invented abbreviations.** If an institution has no common short form,
  write the full name — `국립국어원` / National Institute of Korean Language,
  never `NIKE` or `NIKL`. `docs/GLOSSARY.md` is the reference; `docs-lint`
  warns on the two wrong forms because this file names them in order to ban them.
- **A new id is `<AREA>-<descriptive-slug>`, never a lone letter plus a number.**
  A decision item, experiment, hypothesis, indicator or track is named for what it
  is — `MODES-display-flicker`, `DECISION-more-data-meaning`,
  `HINT-password-surface`, `TRACK-linux-standalone-ime`, `INDICATOR-pool-capture` —
  because `E6` meant a SPEC-MODES item, an Android test tier and a plan experiment
  at the same time, and every reader had to ask which one. **Requirement ids that
  `docs/REQ-MAP.md` checks by number keep their numbers** (`ReqMode*`, `KP*`, `FE*`,
  `REL*`, `TSF*`) and are named at first use; a shorthand such as `R11` is expanded
  to `ReqMode11`, not renamed. The retired numeric ids are mapped in
  `docs/GLOSSARY.md` §"renamed identifiers".
- **Match the unit of tracking to the state of the work.** Too many small issues cannot be
  tracked, so before opening an issue or starting a session for follow-up work, check what
  already exists (maintainer, 2026-12-19):
  - the earlier work is **merged**: a new issue is fine for a new goal; if the remaining scope
    is very small, add it to the existing issue instead;
  - the earlier work is **not merged yet**: reuse what it has — the issue, and when the work is
    related, the agent session and its worktree — rather than opening a parallel issue,
    worktree and session for the same line of work.
  One pull request still closes at most one issue.
  - **A closed issue is not reopened without asking.** Reusing a closed issue needs the
    maintainer's permission first; open work continues in its issue by default, and the
    maintainer's instruction to work on something separately is what splits it off.
- **Ask before creating an issue when a similar one already exists.** Even when the
  maintainer says to create an issue, search open and closed issues for a similar topic or
  REQ id first. If one exists, do not silently open a new issue: name the existing issue
  and ask whether to use it instead (e.g. "이슈 #N이 비슷한데 그걸 쓸까요?"). Create a new
  issue only after the answer (maintainer, 2026-12-21).
- **Push follows the request.** "Create a PR" or "merge this" is itself
  explicit permission to push that task branch to the remote and to update the
  same branch/PR while the request is active; do not ask again for each push.
  Such pushes should still be batched rather than sprayed one commit at a time.
  Any push outside that scope needs the maintainer's explicit approval. Tag
  pushes (`git push origin <tag>`) and release uploads (`gh release upload`,
  `gh release create`) always need a separate confirmation, since they are
  irreversible.

## 기술 조사 및 채택 절차

0.4 이후에도 사용성 개선 항목을 추가할 때마다, 다음 절차에 따라 기술을 조사하고 채택 여부를 결정한다. 이 지침은 `docs/USABILITY-0.4-PLAN.md`의 살아있는 작업 규칙이다.

- **기술 조사 단계:** 새로운 사용성 개선 아이템(예: 경량 LLM 기반 언어 식별, 자소 수준 오타 교정, 터치 히트맵 등)을 다룰 때는 다음 순서로 조사한다.
  1. **트리 내 기존 문서 확인:** `docs/MODES-PRIOR-ART.md`, `docs/TOUCH-GEOMETRY.md`, `docs/ANDROID-KOREAN-IME-SURVEY.md`, `docs/SPEC-MODES.md` 등에서 이미 기록된 선행 기술이 있는지 확인한다. 중복 기록을 피한다.
  2. **웹 검색:** 관련 논문, 특허, 상용 제품 문서를 검색한다. 저자, 제목, 학회/출판사, 연도, DOI/특허번호를 기록한다.
  3. **전문 여부 확인:** 초록·메타데이터만 읽었는지, 전문까지 읽었는지 명확히 한다. 전문 미확인 시 등급을 `readable-prior-art` (메타데이터만)으로 기록한다.
  4. **상용 제품 확인:** Catchtype, SwiftKey, Gboard 등 상용 제품이 해당 기술을 제공하는지 확인한다. 소스가 비공개이면 `reported` 등급으로, 자체 보고임을 명시한다.
  5. **라이선스 확인:** 논문·특허·제품 데이터의 라이선스를 확인한다. CC BY-SA 4.0 등 ShareAlike 조항이 있으면 krdict처럼 별도 디렉터리로 격리할 필요가 있는지 검토한다.

- **증거 등급 부여:** `docs/MODES-MEASUREMENT.md` §5 rule 7을 따른다.
  - `engine-measured`: 이 트리의 빌드된 엔진으로 재현 가능한 측정 (`tools/input-cost.py`, `ctest` 통과)
  - `readable-prior-art`: 논문·특허 메타데이터 또는 읽을 수 있는 소스 코드에서 확인된 사실 (LDE 논문 초록, 이긍해 특허 청구항)
  - `reported`: 유지자 경험 또는 제조사 자체 보고, 독립 재현 아님 (Catchtype 정확도 1,000단어당 1회)
  - `unverifiable-here`: 이 머신에서 확인할 수 없음 (상용 제품, 다른 환경) (Gboard 개인화 모델 상세 동작)

- **코드 복사 금지 규칙:** AGENTS.md "Never copy upstream code"를 따른다.
  - kime (GPL-3)는 **읽기만** 하고, 행동 사실은 `docs/`에 기록하되 코드는 복사하지 않는다.
  - libhangul은 시스템 라이브러리로, 패치하지 않는다.
  - 논문·특허에서 알고리즘 아이디어를 얻더라도, hunmin의 코드는 자체 구현한다.
  - 행동 사실(what)은 기록하되, 구현 코드(how)는 복사하지 않는다.

- **기술 채택 우선순위:** 기술을 0.4에 넣을지 이후 마일스톤에 넣을지 결정할 때는 다음 기준을 적용한다.
  - **P0 (0.4 필수):** U1–U10 수용 기준 달성에 직접 필요한 기술. KP27 트레이스, 경량 언어 식별 모델 프로토타입 등.
  - **P1 (0.4 후보):** 0.4에 넣으면 좋으나 유지자 판정 필요. 물리 키보드 오타 교정, 도메인 식별 기반 수집 등.
  - **P2 (이후 마일스톤):** 도메인 식별 신뢰도 확보 후 착수. 터치 모델 × 언어 모델, 도메인별 입력 모드 자동 전환 등.
  - **P3 (보류):** 도메인 식별이 "쉬운 문제가 아님" (arXiv 2404.01785). 전체 구현 지연 우려.

- **검증 방법:** 기술 채택 시 다음을 검증한다.
  - **ctest:** `ctest --test-dir build -j16 -LE slow` 통과
  - **ctest selfcheck:** 해당 도구의 자체 셀프체크 (예: `input-cost-selfcheck`, `touch-geometry-selfcheck`)
  - **예산:** `tools/ci-time-budget.sh build` 실행 전 측정 (새 테스트 추가 전 필수)
  - **코드 복사 금지:** `git diff`로 upstream 코드 미포함 확인
  - **문서화:** `docs-lint`, `wiki-lint`, `req-map` 통과

- **문서화 방법:** 조사 결과는 다음 위치에 기록한다.
  - **사용성 계획:** `docs/USABILITY-0.4-PLAN.md`
  - **선행 기술 조사:** `docs/MODES-PRIOR-ART.md`, `docs/TOUCH-GEOMETRY.md` 등 기존 문서에 섹션 추가
  - **이슈:** GitHub issue에 `## Premises`, `## Out of scope` 포함. 제목 형식 `[<scope>] <brief>`
  - **REQ id:** 새 요구사항이 필요하면 SPEC 항목과 REQ-MAP 행을 이슈보다 먼저 작성

- **평가 지표:** 평가를 실측 지표에 가두지 않고, 기준을 넘으면 사람에게 어떤 의미인지 논리를 붙인다. 일반 품질 요구사항의 사용성 관점도 함께 확인한다.

- **작업 완료 체크리스트:** 각 기술 조사 작업 완료 시 다음을 확인한다.
  - [ ] 트리 내 기존 문서와 중복 확인됨
  - [ ] 논문/특허/제품 출처가 명확히 기록됨
  - [ ] 증거 등급이 부여됨 (`engine-measured` / `readable-prior-art` / `reported` / `unverifiable-here`)
  - [ ] 코드 복사 금지 규칙 준수 확인됨
  - [ ] 채택 우선순위 (P0–P3) 결정됨
  - [ ] 검증 방법 (ctest, selfcheck, 예산) 기록됨
  - [ ] 문서화 위치 결정됨 (`docs/` 또는 이슈)

## The wiki

`wiki/` is **not** a second copy of `docs/`.

- **`docs/` stays authoritative.** A figure that lives in `docs/MODES-MEASUREMENT.md` is
  cited from there with a provenance marker. Never write the same number in two
  places — a second home is how they drift apart.
- **`wiki/` holds how we got there and what we decided**: session records,
  overturned verdicts, open decisions.

A retracted page stays, marked — deleting it destroys the evidence that the
mistake was made. Every page needs frontmatter, at least two `[[wikilinks]]`, an
entry in `index.md` and a line in `log.md`; then run `tools/wiki-lint.py`, which
checks all of that mechanically.

**Decisions are the maintainer's** — see Working rules above. Record
measurements, not rulings, and see
`wiki/decisions/decisions-belong-to-the-maintainer.md`.

## Requirement traceability

**A requirement has one home: `docs/SPEC-*.md`.** The chain below is how it
reaches code and how code proves it, and it is recorded once — as pointers, never
as restatements:

```
REQ id          docs/SPEC-*.md            the requirement text, and the only home for it
  -> architecture  docs/architecture.md   which module owns it, which symbol is the seam
  -> design        a design doc, or the   why the mechanism is shaped that way
                   comment above the code
  -> implementation  symbols and headings  where it is built (never line numbers)
  -> verification   ctest id or command    what fails when it stops being true
```

The root is `docs/SPEC-OVERVIEW.md`: the seven abstract requirements (A1-A7) in
the maintainer's words. Every other SPEC id is a way of satisfying one of them,
and each A entry names its children -- an abstract requirement with no child is
the finding that file exists to expose.

The map is `docs/REQ-MAP.md`; `tools/req-map-check.py` (ctest `req-map`) fails
when a pointer names a path that does not exist, a `verified by` ctest id is not
registered, or a SPEC requirement has no row.

**Rules that keep it a map and not a second copy:**

- **Requirement text lives in the SPEC and nowhere else.** Other documents cite
  the id (or the SPEC heading) — a sentence of requirement prose anywhere else is
  the duplication this exists to prevent.
- **A requirement stated outside a SPEC moves into one.** `SPEC-*.md` files may be
  merged, split, reorganized or renamed for that; the ids inside them are stable
  once cited, and changing an id is a rename (one commit, every reference).
- **Pointers name symbols and headings, never `file:line`.** Line numbers rot on
  every edit — measured 2026-10-25: `docs/` carried 193 `file:line` citations, and
  three rename commits rewrote 228 doc lines across 27 documents with no content
  change. A rename must not require a documentation edit.
- **`none` is a legal cell, and it is a finding.** A requirement with no
  implementation is a roadmap item; a requirement with no verification is a claim
  nobody can check. Both are countable, and neither may be smoothed over by
  writing prose that reads as if the link existed.
- **Prose that the map makes redundant is deleted**, not flagged. That is the
  point of the index: a fact with one home plus a pointer is a fact that cannot
  drift.

**Issues carry the REQ id.** A task issue names the requirement(s) it advances in
its title or body, and its Verification checklist is the map's `verified by` cell
for those rows — so closing an issue and updating the board are the same act seen
from two sides. A new requirement gets its SPEC entry and its map row BEFORE the
issue is worked, because an issue that invents a requirement is a requirement
nobody ruled on. `docs/REMAINING-WORK.md` §7.5 keeps the closure state; the map
keeps the index. A `none` implementation cell beside a `-CLOSED` board row is a
contradiction to resolve, not a row to prefer.

## GitHub issue tracking

Use GitHub Issues as the working surface and external coordination point; PRs are
the merge surface. The repository `scobyseo/hunmin` has hasIssuesEnabled:true,
hasProjectsEnabled:true, hasWikiEnabled:false, no issue templates yet, and a
`task` label for tracked work, so this section defines how work becomes an issue
and how the status board stays auditable. **Issue counts do not belong here** —
read them from GitHub; a number in this file is a second home for a fact that
changes without a commit, which is the disease `docs/REMAINING-WORK.md` §7
describes.

**The one idea.** An issue carries a measurement or a request for a ruling, not a
decision. Every task issue names the REQ ids it advances — see "Requirement
traceability" above for the five-step chain and the map that records it. GitHub is where work is assigned, claimed and closed; what this repo
calls a verdict lives in `docs/` and the wiki, and only the maintainer makes it.

**Scope of the policy.**

- **Agent-measurable items** — ctest outcomes, golden/test paths, linter results,
  data-format drift, docs counts. These become issues whose body states the
  command and the expected tree fact, and they are closed only by the maintainer
  after a PR that satisfies them.
- **Maintainer-gated items.** Rulings, decisions and phase boundaries (the
  outstanding B1–B9 set) are not agent-closable. They stay as issues only so a
  reviewer can see what was requested and what was measured; the decision itself
  is never recorded in an issue.
- **Environment-bound items** — device tests, signed-release builds, emulator runs
  with no CI substitute. Listed as environment-bound with the missing measurement
  named; they are not "open" so much as "cannot be measured here".
- 요구사항이 "모든 프런트엔드"처럼 전체를 말하면, 이슈 본문의 대상 목록이 좁아도 그것으로 범위를 좁히지 않는다. 빠진 대상은 문서 표에 적는 것으로 끝내지 않고, 발견한 턴에 결정 사항(protocol §2b)으로 올린다.

**Issue lifecycle and status.**

| State | Meaning | Who closes |
|---|---|---|
| `open` | Claimed, work not started | assignee, or anyone |
| `in progress` | Worktree checked out, branch active | assignee when done |
| `blocked` | Decision-gated, environment-bound, or awaiting a measurement | assignee |
| `closed` | Verification passed, decision rendered by the maintainer | maintainer |

Use the existing label set (`bug`, `enhancement`, `documentation`, `question`,
`help wanted`, `good first issue`, `duplicate`, `invalid`, `wontfix`) and add
`task` for tracked work items. Do not invent a new label taxonomy — a label
should match exactly one in-scope category.

**Title format.**

```
[<scope>] <brief>
```

`<scope>` is `engine`, `layout`, `fcitx5`, `android`, `docs` or `ci`. Examples:
`[engine] sin3-p2 dual-slot key missing compose test`, `[android] missing
RECORD_AUDIO permission request`.

**Issue ↔ worktree linkage (the handoff contract).**

- A task's worktree, branch and issue exist together: `task/<id>-<slug>` on
  `master`, issue `<scope>-...`, worktree at `~/work/hunmin-<task>`.
- A PR closes at most one issue; the PR body states `Closes #N`.
- Closing an issue is never part of a single "fix" commit — the commit sequence
  is: worktree + branch + issue → work → PR → issue closed by the maintainer.
  `Fixes #N` in the PR body links the PR to the issue; the issue itself is closed
  only after verification has passed.

**Evidence and audit.**

- Every task issue carries a **Verification** checklist naming the command or
  tree fact that would prove it, e.g. `ctest --test-dir build -j16 -LE slow`, or
  `grep -n "HUNMIN_AVD" tools/android-e2e.sh`. Each item names its evidence
  source `[ctest]` / `[AVD]` / `[device]` / `[person]`; `docs/TESTING.md`
  § "Where a claim is measured" decides which, and `tools/agent-brief.sh` warns
  on an untagged item ("both" is not a default).
- 이슈 코멘트에서 목표 방향이 바뀌면 이슈의 주요 목표/방향 변경으로 기록한다.
- The in-repo status board `docs/REMAINING-WORK.md` keeps its machine-readable
  assertion table; `tools/docs-lint.py` check 6 parses it. A claim in an issue
  that has a tree-fact basis keeps a matching assertion row — don't write the
  same item in both places with conflicting verdicts. That's the "no second home"
  rule: issue ↔ board ↔ tree must agree, and the check is mechanical.
- Commits on a task branch link to the issue (`Fixes #N` in the body, or the
  branch name `task/<id>-<slug>` that the PR references). A PR closes at most one
  issue.

**Concurrency.**

- One task, one worktree off `master`; branch `task/<id>-<slug>`. Never start a
  second task in a tree that already has an open issue — a claim is not a task
  until its branch and worktree exist.
- A task's worktree is cleaned up only when the diff would leave `ctest` green
  on master and nothing else is planned — the merge-if-master-can-take-it rule.
  A dirty-but-unmergeable worktree is a finding, not a cleanup target.

**Template.**

- **task** — tracks work; body: scope, verification command, link to the branch.
- **bug** — reproduction steps, expected vs actual, failing ctest label.
- **question** — request for a ruling; body must quote the exact wording the
  maintainer is asked to decide.

**Where this comes from.** Results measured, not rulings. The section above is
written so that no agent ever records a verdict it is not entitled to.

## Orchestration — a second agent on this repository

One agent per checkout is what the Worktrees rule below protects. When the
session runs inside an Orca terminal, Orca's orchestration layer is how a second
agent is made safe: it owns placement, authority and settlement, and it records
which attempt is authoritative.

- **`docs/ORCHESTRATION.md` is the procedure**; `tools/orchestrate.sh` is that
  same sequence as a script, carrying this repository's defaults — branch
  `task/<id>-<slug>`, `--base-branch master`, the issue number. Read the doc
  before improvising a command; the flag surface is one
  `orca agent-context --json` call away and guessing it is what costs turns.
- **A Task spec names the acceptance command, not the topic.** "Fix the
  keystore path" is not a task; "`grep -n storeFile …` shows only the
  `local.properties` reference" is. Section "The task spec" of that doc maps a
  kind of change to the command that settles it.
- **The dispatch preamble already tells the worker to send `worker_done`.** Do
  not repeat the settlement protocol in the spec; do correct the branch, the
  issue and the acceptance command there.
- **A worker never closes anything.** Not the issue, not the PR, not a decision
  (Working rules). It reports; the maintainer disposes.

## Worktrees

One task, one worktree off master, so concurrent sessions cannot collide.

- Branch `task/<id>-<slug>`; delete the worktree when the task is done.
- **Cleanup is conditional, not automatic.** Is the diff in a state master can
  take — would `ctest` be green if merged right now? Will the worktree be reused?
  Only delete when both hold. A dirty-but-unmergeable worktree is a finding;
  deleting it is a decision.
- 자기 세션을 끝낼 수 있는 명령(자기 워크트리 삭제)은 대상 밖 워크스페이스에서 실행하고 결과 확인까지 자기 몫으로 닫는다. 소유자에게 "세션 끝난 뒤 확인"으로 넘기지 않는다. 삭제가 실패하면 그 자리에서 무엇이 지워졌고 무엇이 잠겼는지 확인해 즉시 보고한다 — 실패한 삭제는 워크트리를 반쯤 지운 상태로 남긴다.

## This machine is not in this file

Host facts, toolchain locations, corpora kept outside the repo, and the working
conventions for the surrounding workspace are in the **workspace** `AGENTS.md`
one directory above this checkout. They are deliberately not here: they describe
one machine, not the project, and they change without anyone editing the code.