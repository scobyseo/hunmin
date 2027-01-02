# SPEC-FRONTEND — requirements common to every frontend

A requirement here binds **all** frontends: fcitx5, Android and Windows TSF. A
frontend that cannot satisfy one must say so in its own SPEC with the reason
(the platform does not offer the surface), not quietly do something else.
Frontend-specific requirements live in `SPEC-TSF.md`, `SPEC-RELEASE.md` and the
per-platform SPECs; they cite these ids instead of restating them.

`docs/DESIGN-FRONTEND.md` is the design document: it explains *why* these
hold and records which differences are permitted. It does not restate them.

# Requirements

### FE1. Same layout and keys give the same committed text

Given the same layout, the same options and the same key sequence, every
frontend produces the same committed text. What is asserted per key is the
**projection** — the text a person ends up with, through the engine and both
commit units — not the commit/preedit split, which is the commit unit's
(`docs/DESIGN-FRONTEND.md` §5.2). *Ruling:* the equivalence invariant,
`docs/DESIGN-FRONTEND.md#part-a--equivalence-formerly-frontend-equivalencemd`.

### FE2. One key rule, in the engine library

A frontend classifies each key with the shared classifier and obeys its answer —
feed the engine, pass the key at a boundary, perform the language action, or hand
it to the candidate list. No frontend carries its own copy of that precedence.
*Ruling:* issue #128 decision C (2026-10-25).

### FE3. No frontend holds a word buffer

The buffer between syllable and word is the library's. A frontend that keeps one
is the drift this requirement exists to prevent. *Ruling:* issue #128
(2026-10-25): three private buffers drifted and were deleted.

### FE4. One delivery per word, at a boundary

The finished word reaches the client exactly once, at a boundary (a declined key,
Enter, an edit key, a mode toggle, a chord). A key the engine consumes inserts
nothing. *Ruling:* issue #72 rule 4, generalised by #128.

### FE5. The commit unit is a preference, and an edit decides how alike the text is

A frontend exposes `word` (default) or `syllable` as a user setting. The units
serve different environments: word-unit commit lets a correction reopen the
composing word across syllables (`FE18`), while syllable-unit commit supports
environments where word-unit input is not possible, and there earlier syllables
are already in the client and cannot be re-opened. Which unit is chosen changes
*when* the text lands, and after an edit that crosses a syllable boundary it may
also change *what* the text says. *Ruling:* issue #128 §8.3 item 3; amended by
the maintainer, 2026-12-20 (verbatim):

> "그 요구사항 변경은 감수해야지. 워드단위 커밋을 사용하는 건 그런 이익을 얻으려는 거고 음절단위는 워드단위로 입력할 수 없는 환경을 지원하는 의도니까."

### FE6. Caps is per key event, and Caps Lock never toggles the language

The frontend passes the caps state with every key event and never flips the
language on Caps Lock; in Korean input mode the character is derived from the
virtual key and the Shift bit alone. *Ruling:* issue #112 — "wire and make it
common to all platform".

### FE7. A platform key maps to the one abstract action

A frontend that owns a Han/Eng key maps it to the engine's single language
action, and performs no switch of its own. *Ruling:* the maintainer's split,
2026-10-25 — the requirement binds the platforms that own a key, and the platform
that owns the trigger has the duty FE13 states.

### FE13. Where the platform owns the trigger, the duty is the mapping

A frontend whose host owns the language trigger does not implement the switch; it
ensures that the language the host decides reaches the engine as the layout slot
to use. *Ruling:* the maintainer's split, 2026-10-25.

### FE14. Data and its terms travel together

A frontend distributes the data it needs with the terms that data is under, and
records where generated tables came from. *Ruling:* `docs/SPEC-OVERVIEW.md#§A10`.

**Resolved 2026-11-22 (issue #292).** The 2026-10-25 measurement was partial:
`hanja/`, `idioms/`, `krdict/` carried `LICENSE.md`, while `layouts/` (15 layouts
— derived work of libhangul's kbd tables and pat.im's `ist.xml`) and `compose/`
carried neither a licence nor a provenance `meta.json`. `layouts/` and `compose/`
now each carry both files, and `check_terms` fails `schema-contract` if any data
directory loses its licence or its provenance record. The older dictionaries
satisfy the provenance half through their `LICENSE.md`'s `## Source` section, so
the check does not require a second copy of a statement already made there.

### FE15. The frontend/library boundary is append-only

A frontend built against one version of the library keeps working against later
ones; adding capability never removes or redefines an exported symbol. *Ruling:*
`docs/SPEC-OVERVIEW.md#§A13`.

### FE8. Text from outside the keyboard is not composed

Voice input and any other externally produced text reaches the client as it
arrived, after the pending word is delivered; it is never fed through the jamo
pipeline. *Ruling:* the engine's external-text contract ("must reach the client as-is
and must NOT be fed through the jamo pipeline").

**2027-01-01 amendment — externally produced text is bound to its originating editor.**
Voice input and any other externally produced text (`FE8`) is delivered only to the
editor and input connection that were active when production started. If focus or the
active editor changes before the result arrives, the result is discarded rather than
delivered to the newly focused editor; recognition or capture is cancelled on editor
switch, field loss or teardown. Equality of the platform field surface alone does not
authorize delivery to a different document (see the `FE23` editor-identity amendment).

### FE9. What is shown comes from the layer

The composing text a frontend displays is the layer's display string (or, where
a host distinguishes them, its two halves); a frontend does not re-derive the
text from the engine itself. *Ruling:* issue #128 decision (one source of the
display).

### FE10. One corpus, every frontend

Input behaviour is defined once, as a trace corpus with the layout, options and
key sequence in its meta, and every frontend replays it. The commit-unit axis is
asserted where it is cheap: tier A equality, and per frontend where a delivery
makes the moment observable. *Ruling:* `docs/DESIGN-FRONTEND.md#6-one-corpus-frontend-specific-delivery-not-a-second-copy` and
`#§6.1`.

### FE11. A frontend owns host integration; shared behaviour has one home

A frontend adapter owns only host integration: platform key/event translation,
host delivery and rendering, host config storage and UI, host
capability/permission mapping, and host-specific presentation. Shared
behaviour — composition and judgement, the candidate model and ranking, Hanja
conversion state, the special-function chord table and state, editor-hint
policy, trace/suggestion schema and state, session/clock, and data
interpretation — lives in `libhunmin` or the shared frontend common layer, with
one implementation for every behaviour two or more frontends need. Moving shared
logic into another directory without removing the duplication does not satisfy
this requirement.

Adapter code-LOC is a diagnostic and review signal — a smell that shared logic
may have leaked into an adapter — never a pass/fail line, and never a reason to
drop a feature or shave tests. *Ruling:* maintainer direction, 2026-12-24
(superseding the ~1000 code-LOC budget of 2026-10-25 / 2026-11-22, issue #322).
Detailed design homes: `docs/architecture.md#§2` and
`docs/DESIGN-FRONTEND.md#§11` (invariants: `docs/DESIGN-FRONTEND.md#§5`).

### FE12. No per-layout anything in a frontend

Layout behaviour is data: a frontend names layouts and their ids, never their
keys or rules, and a new layout needs no frontend code. *Ruling:* `AGENTS.md#§The one idea`.

### FE16. Candidate gloss display survives the IBus switch

The maintainer, 2026-11-22: "ibus로 전환하기 위해서는 그 기능을 지원할 방법을
찾아야 해" — the feature being the candidate gloss (뜻풀이) fcitx5 shows beside
each Hanja candidate. Switching the Linux frontend to IBus requires a way to
show the gloss; silently dropping it is not the requirement. *Ruling:* option A,
2026-11-22 — the gloss rides the host's auxiliary text, which the GTK3 candidate
panel draws beside the list. The paths that were rejected and the correction of
the earlier "IBus cannot" claim are
`wiki/raw/measurements/2026-11-22-ibus-gloss-paths.md`; the ruling with the
maintainer's words is `wiki/decisions/2026-11-22-ibus-gloss-option-a.md`.

### FE17. The five option rows are the user's, and one of them is the language-key list

A frontend stores, and lets its user change, the rows of the shared option vocabulary it
can express: the Hangul layout, the Latin layout, the commit unit, the automatic-switch value,
and the list of keys that frontend treats as the language key. A row that cannot be changed is
a default, not an option; a row present in the store and absent from the engine (or the
reverse) is the drift this requirement exists to prevent. The vocabulary is what is shared —
which rows a given platform can express is not, and a frontend that cannot express one records
which and why in its own SPEC (this file's opening paragraph). The IBus frontend stores none
today, so this binds it as all five. *Ruling:* the maintainer, 2026-11-22 — "3 -> a로 설정할 수
있어야 함" (all five rows settable, the key list among them) and "나머지는 추천대로 갈게" (the
store, the editing surface, live apply and the packaging are the analysis's recommendations).
Costs, the options and the decided shape: `docs/OPTIONS-MEASURED.md#§IBC`.

**Implementation note (2026-12-25, issue #498):** the sentence "The IBus
frontend stores none today" records the 2026-11-22 state at ruling time; the
IBus GSettings schema now stores all five rows (see the FE17 row in
`docs/REQ-MAP.md` and `docs/OPTIONS-MEASURED.md#§IBC`). `FE26` extends this
five-row minimum to every user-facing feature option; `FE17` remains the
minimum.

### FE19. Every trace names its producer

A trace states the source revision the binary was built from — `meta.engine`, a
commit sha, `<sha>-dirty` when tracked files were modified, or `unknown` when
there was no `.git` — generated at build time rather than configure time. A
structural defect in an old capture is *explained* when the log's sha does not
contain the fix, *an anomaly* only when it does, and **cannot be judged** when
the value is missing, dirty, or absent from the clone. *Ruling:* issue #374,
2026-12-04.

### FE20. One evaluation over every frontend's trace

Every producer of the personal key log writes the same field set with the same
meaning — the build that wrote it, **both layout slots it was typing with**, the
data it read, and per key the engine's judgement, the layer's language and the
session clock — through one writer per language and one shared session per
runtime. A value a producer cannot know is omitted, and a declared table records
which producer cannot write which field, so an absence is either a defect or a
statement and never a guess. One reader defines the field set, what counts as a
press and the release rule (`docs/trace-spec.md`), and every analysis tool reads
captures through it, so the same session yields the same counts on every
frontend.

**The on-screen keyboard is its own surface.** Its layout is a keypad
definition, not a desktop layout id, and this requirement does not make them
equal: what it requires is that the capture states which layout produced each
key, so an evaluation can tell a keypad's output from a hardware layout's.
*Ruling:* maintainer, 2026-12-05.

### FE18. Backspace edits the composing word; it never commits it

The maintainer's words (2026-11-26, verbatim):

> "백스페이스는 단어를 유지한 채 삭제하는 동작으로 물리/화면 키보드 모두 동일
> 동작으로 바꾸고 싶어. 이건 엔진 수정이고, 모든 엔진에 반영되어야 할 것 같으니,
> 별도 이슈를 만드는 게 나을 것 같아."

Stated requirement: **backspace removes the last unit of the composing word,
crossing syllable boundaries, and keeps the word composing.** It never turns
the composing word into committed text. The rule lives in the engine, so a
physical keyboard and a soft keyboard produce the same result for the same
keystrokes (`FE1`, `FE2`).

Measured before the ruling (usability-eval session, 2026-11-26, issue #312):
on the `--layer word` path — the one Android touch uses — a backspace on a
multi-syllable composition was declined by the engine and the layer committed
the whole word instead: 9 of 34 backspaces in one session left text behind
(`ㅅ`, `ㅈㅇ`, `ㅓ`, `ㄱ`, `ㅅㅍㅣ`), and `hunmin-sim --layer word --keys
$'rkrk\b\b\b'` deterministically yields `commit '가'`. The same keys on the ic
path delete fully, which is the divergence this requirement removes.

In word mode, when a BackSpace the engine consumes empties its in-flight
syllable while the layer's word still holds text, the layer records a pending
restore instead of resurrecting the engine immediately: a following BackSpace
keeps deleting finished syllables from the word as before, and any other key
first re-opens the last syllable of that word into the engine so it composes
from that state (issue #458). In syllable mode those earlier syllables are
already in the client and cannot be re-opened; the text after such an edit can
therefore differ between the commit units (`FE5`, amended 2026-12-20).

**2026-12-26 amendment (issue #509) — BackSpace restores the previous key state by snapshot pop.**
The maintainer direction (2026-12-26, verbatim):

> "backspace 사용시에는 마지막 입력된 키가 취소되는 (stack에서 pop하는 형태) 것을 제외하면 기존과 동일한 상태로 돌아가야 해. 즉 후보창도 그에 맞춰 변경되어야 하는 거지. 이건 수정해야 할 것 같네."

A consumed BackSpace pops the last input key from a bounded per-key state
snapshot stack and restores the exact state before that key, rather than only
deleting a code point or marking the word's history unreliable. The restored
state covers the composing state and held word, the raw/judgement key history,
the candidate layer's word/key/prefix state, the pending judgement state and
the display state. Candidates are recomputed for the restored state and the
candidate window changes with it; autoswitch judgement and display use the
restored state and do not abstain because a key was deleted. A consumed
BackSpace does not leave a sticky deleted-key abstention that suppresses
candidates or autoswitch for the rest of the word. The pop is triggered by
retained snapshot history, independent of whether the last key produced
visible text (a zero-output or tier input key is still popped). Repeated
BackSpace pops successive keys, and deleting the last composing key clears the
layer state for a fresh word when the whole composing word — including any
delivered candidate prefix — is empty (the 2026-12-26 maintainer ruling
confirms this fresh-word reset); a non-empty delivered prefix is never cleared
by a layer-side delete-all. The rule lives in the shared composing
layer, so every frontend using that layer (TSF, fcitx5, IBus, Android physical
and on-screen) gets the same restoration without per-frontend undo logic
(`FE2`, `FE11`). Platform test-phase prediction agrees with actual BackSpace
consumption for both a restored pop and the unrecoverable fallback. The
pending-restore mechanism described above for issue #458 is superseded by this
snapshot pop; its word/syllable-mode outcome and the FE5 delivered-text limit
remain.

Text already delivered to the client — by syllable-unit commit, TSF interim
delivery or a word-cap flush — remains outside the layer's reach and is
not restored or removed by this amendment; a BackSpace over delivered text
keeps the existing client/path behavior (`FE5`, `FE18`). A key that delivers
text mid-key is a delivery checkpoint even when it leaves new in-flight or
held composition: delivered text is fixed and the snapshot history across it
is rebound to a synthesized post-delivery baseline, while the still-held new
composition remains live and restorable over that baseline (no sticky
deleted-key abstention applies to an immediate BackSpace on it). An empty TSF
`take_word()` delivers nothing and is not a checkpoint. Unrecoverable history
(snapshot bound eviction or allocation failure) remains fail-closed for the
affected word, while a successfully restored delete carries no such abstention.
Restored
composition/word/key/candidate state is evaluated under the options and gates
current at the BackSpace; a mid-word display-option change keeps its own reset
semantics, and candidate context-clear or suspend gates do not rewrite restored
key history. The mechanism, bounds, costs and interaction rules are recorded in
`docs/DESIGN-BACKSPACE-SNAPSHOT.md`; no requirement is duplicated there.

### FE21. A Hanja selection converts exactly the span it was offered for

A candidate may cover any part of the buffered word, from one syllable to all
of it. Each candidate carries the span it covers; selecting it replaces that
span at its position and leaves the text before and after it unchanged. The
uncovered remainder keeps composing and the window re-opens on it, until the
buffer is consumed.

At every round the first entry is the round's buffer as Hangul, then the
longest dictionary match of it, and within one match the table's frequency
order. The Hangul entry keeps its span as typed and the conversion moves past
it. The match length can be stepped shorter and longer again, so a shorter
conversion is reachable without leaving the window.

While a conversion is in progress the Hanja key cancels it: every round already
selected is undone and the buffered word is the Hangul it was before the first
round. Escape ends the conversion instead and keeps what is shown. Cancelling
is one gesture, not one per round.

The cursor stays at the end of the composing text. The split is the engine's,
never a frontend's (FE3).
*Ruling:* issue #301.

### FE22. A selected Hanja converts back to Hangul where the platform can read it

With Hanja text selected in the client and no composition, the Hanja key offers
the Hangul readings of the selection, and choosing one replaces the selection.
A Hanja that reads several ways offers each reading. Where the platform cannot
read or replace the selection the key does nothing, and the design document
records which frontend can.
*Ruling:* issue #389 (Track 4, #286).

### FE23. Focus changes preserve each editor's working state and no note crosses documents

When focus moves away from an editor or document — including to another application where the person may type — the input work in the editor left behind (in-flight composition, BackSpace snapshot history, candidate/selection state) is preserved for that editor and does not enter or alter another editor or document. Returning to an editor restores its preserved work, and whatever action the person takes next (typing, BackSpace, candidate choice, boundary/commit) continues that work.

Keys that arrive for an editor without focus pass through untouched: they are not claimed, not fed to its layer, and start no composition or write. A different document or editor must not receive notes or state from another. Explicit teardown — closing the editor/document, deactivation, secure-field reset, or configuration reset where applicable — discards the preserved state.

**2027-01-01 amendment — editor identity and ambiguous restoration.**
"The same editor" means the same live connection, input context or document-manager
identity — not merely the same field type, resource id or layout. When the platform
exposes no document identity (the Android `I9` invariant), a parked composition is
restored onto a new input connection only when selection and composing-region
continuity with the parked state holds; a new connection whose selection does not match,
or whose identity tuple changed, starts fresh and the parked state is discarded. Reused
view ids across documents, conversations, list rows, WebView or Compose fields, or
accounts are different editors even when package, field id, input type and IME options
are equal. A restarting input start whose identity changed follows the normal
switch/park path, not the keep-active path.

**2027-01-01 amendment — implicit teardown settles or discards.**
Client or process death, input-context destruction, session-retention eviction,
retention-cap eviction, and window hiding with pending timers are teardown events, not
temporary focus loss. Before the owning state is freed, an open candidate/suggestion
round is settled against its own owner token (`unknown` when its final word is
unavailable), pending timers and workers are cancelled or joined, and a parked
composition is never force-committed into a context that no longer exists. Temporary
focus loss of the same live editor remains retention, not teardown.


### FE24. One candidate model for word completion and typo correction, presented by every frontend (REQUESTED)

The maintainer's requirement (2026-12-19, verbatim):

> "입력 중에 오타가 있으면, 그것을 자동으로 보정한 단어를 후보로 제안해 주는 모델도
> 필요해. 이건 온스크린 키보드에 꼭 필요한 기능이야."

> "그 앞에 말한 자동완성 후보 목록을 위한 모델도 그 이슈에 포함해야지. 그 모델을
> 확장해서 오타 보정 기능도 가졌으면 하는 거거든?"

The maintainer's direction (2026-12-20, verbatim):

> "나는 신세벌식p2를 사용해. 그것에 기반해서 진행하고 두벌식에서는 어떤지도
> 확인하자."

The engine owns one candidate model. From the keys typed so far it proposes a short list
of candidate words: the word the person is most likely typing (completion) and, when what
is typed contains a typo, the corrected word as an extension of the same model. The model
serves the physical keyboard with its primary layout `sin3-p2-basic` and the on-screen
keyboard with `dubeolsik`; each surface's and layout's typing-error behaviour belongs to
its design (the measured causes are in `docs/CANDIDATE-MODEL.md`).

- **Suggested, never applied.** The person keeps the keys they typed unless they choose a
  candidate with a key or tap already in use. A chosen candidate replaces the composing
  word the layer holds and is delivered as that text; in syllable-unit commit, where
  earlier syllables are already in the client, only the part the layer still holds is
  replaced (`FE5`, `FE18`). Declining keeps the typed text.
- **2026-12-27 amendment (issue #514) — trailing space after a chosen candidate.**
  Maintainer direction (verbatim):

  > "후보창에서 후보를 선택하면 후보 문자열 다음에 스페이스가 붙어야 해. 지금은
  > 스페이스 없이 commit되어서 스페이스를 추가로 눌러야 하는데, 이게 꽤 성가셔."

  Selecting a FE24 candidate delivers the candidate text followed by exactly one
  ASCII space (`U+0020`). When `FE5`/`FE18` has already delivered a prefix and only
  the held remainder is committed, the final delivered text is the full candidate
  plus one space; when the remainder is empty, the committed text is the single
  space. The space is delivered text only: it is not part of the candidate
  identity, rank or FE25 hash/outcome, is not a key event, and stale/failed
  selection commits nothing. FE21 Hanja selection is unchanged.
- **Every frontend presents it.** TSF, fcitx5, IBus and Android present candidates
  through their own candidate surfaces; ranking, guards and candidate generation live in
  the engine, never in a frontend (`ReqMode3`, `FE2`).
- **What remains issue #308's ruling:** the final shown count, confidence thresholds
  and margin remain the ruling of issue #308. The implementation exposes them as
  per-surface parameters; the 2026-12-21 trial defaults below are not a #308 ruling.
  The selection-key policy is amended below (2026-12-25, issue #308).
- **Cost is part of the requirement:** the model answers within the per-keystroke latency
  budget measured on a device, and its size and memory are measured.

**2026-12-21 amendment (issue #482) — shared recognition candidates, default display, confidence and selection keys:**

The maintainer direction of 2026-12-21 is recorded once in
`docs/SPEC-MODES.md` §ReqMode8. The maintainer correction (2026-12-21, verbatim):

> "영문 조합시에 안 보여주면 opencode는 어떻게 입력해?"

— candidate display covers both composing layers, not only the Hangul layer.
The Latin candidate layer belongs to **autoswitch ON mode only**, per the
maintainer clarification recorded in `docs/SPEC-MODES.md` §ReqMode8; with
autoswitch OFF, ReqMode5 and ReqMode14 are preserved exactly (English mode
per-character, no composition buffer, no Latin candidate buffer/UI, existing
frontend OFF paths unchanged). The candidate model shares that requirement's
recognition model and data sources (source list and data contract there and in
`docs/SPEC-SCHEMA.md` §Shared recognition data); no word list is hardcoded in
engine code.

- **Scope — both composing layers when autoswitch is ON.** With autoswitch ON,
  candidate generation, display and selection cover the active composing layer
  in both modes:
  - **Hangul composing layer** (`sin3-p2`, `sin3-p2-basic`, `dubeolsik`): the
    existing Korean completion/typo/ending/particle candidate model plus
    opposite-language Latin candidates from the Latin reading of the same keys
    (including command forms such as `/quit`, compounds such as `opencode`,
    dictionary words such as `hello`, and user-dictionary forms).
  - **Latin composing layer** (the active Latin layout, e.g. `us-qwerty`):
    same-language Latin word completion and typo correction from the English
    dictionary, Linux command vocabulary, compounds, and user-dictionary forms,
    plus opposite-language Korean candidates from the Hangul reading of the same
    keys when that reading is recognized on the active Hangul layout. In Latin
    mode `opencode` is typed directly; completion/typo corrections (for example
    a missing letter or transposition) and opposite-language Korean candidates
    are offered while composing, and the same selection rules apply.
  With autoswitch OFF, the Latin-mode candidate buffer/window and the
  opposite-language Latin candidates are not active; the existing Hangul-mode
  Korean candidate behavior is unchanged and ReqMode5/ReqMode14 OFF behavior is
  preserved exactly.
- **Candidate set.** In either layer the model can offer same-language
  completions and typo corrections, opposite-language candidates, command
  candidates including symbol-prefixed forms such as `/quit`, Korean
  ending/particle-composed forms, compound/composed forms such as `opencode`,
  and person-owned user-dictionary forms (added and learned entries share that
  file/source kind).
- **Default display.** Whenever the candidate model finds a plausible
  expression in the active layer, the candidate window presents it by default;
  no additional opt-in beyond existing candidate availability and data presence
  is required. A candidate is offered, never auto-applied. Each shown candidate
  carries a confidence value presented beside it; confidence is
  relative/provisional until calibrated from FE25 outcomes and is not presented
  as a calibrated probability. The existing per-candidate score is unchanged and
  separate from this display confidence.
- **Trial display default (recorded, not a #308 ruling).** At most two
  candidates are shown by default. Exact-entry visibility keeps its existing
  meaning: it hides the exact typed word in the active composing script; an
  opposite-language exact candidate is display-eligible. Final shown count,
  thresholds and margin remain issue #308's ruling.
- **Selection keys (2026-12-25 amendment, issue #308).** Maintainer direction
  (verbatim):

  > "candidate_digit_select 옵션은 의미가 없는 것 같아. 그냥 설정할 수 있게
  > 고치고, 기본값을 F1, F2 등으로 하자."

  The `candidate_digit_select` option and its digit-stealing behaviour are
  removed: no digit or Space key is claimed for candidate selection by default
  or through a digit-selection option. Explicit user-configured candidate
  selection bindings may include digit and Space keys and are validated and
  captured as printable key bindings; while the FE24 list is current, open and
  the bound displayed rank exists, an explicitly bound digit or Space selects
  the bound candidate, and otherwise digit and Space keys keep their
  layout/literal/boundary/ReqMode6 behaviour in both layers. Candidate selection
  keys are configurable through each frontend's user configuration surface
  (FE17 and the shared dependency-aware configuration requirement of issue #498,
  on its parallel design branch until merged; option shape and dependency
  integration in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7). The user-facing
  configurable mechanism is the printable key-binding list (including any
  configured digit or Space binding); a legacy single-key cursor option is
  deprecated internal/test compatibility only and is not exposed as a user
  setting. The default selection key is **F1** for displayed candidate rank 0
  and **F2** for displayed candidate rank 1; additional shown ranks have no
  default selection key and are key-selected only when a key is configured for
  them. A selection key claims a
  key only while the FE24 list is current, open, non-empty and unsuspended and
  the bound rank is displayed; the engine classifies it
  (`HUNMIN_KEY_CANDIDATE_SELECT` via the candidate selection-target path) after
  the language key, with Hanja trigger/list keys, unchanged Hanja-list
  precedence, open-list navigation keys, chords and host controls keeping
  precedence over candidate selection. Tap/click selection remains. Selecting a
  candidate commits that candidate and applies ReqMode8's mode rule for the
  candidate's language. Android on-screen candidate selection remains
  tap/gesture only; the Android physical-keyboard candidate surface and hardware
  selection keys remain out of scope per KP27.
- **All frontends present the shared model in both layers.** TSF, fcitx5, IBus
  and Android present these candidates through their existing candidate surfaces
  in both the Hangul and Latin composing layers, under FE11's ownership
  boundary; ranking, script judgment, candidate generation, key capture and key
  precedence live in the engine, never in a frontend (ReqMode3, FE2). Where a
  frontend currently passes Latin keys straight to the host when automatic
  switching is off (TSF's English passthrough), while candidate data is present
  and prepared it feeds the Latin composing word to the engine so the Latin
  candidate window works under autoswitch ON; TSF's existing autoswitch-OFF
  English passthrough (`!hangulMode_ && !AutoswitchOn()`) stays untouched and
  no Latin candidate buffer/UI appears in OFF. TSF has no separate
  candidate-enable preference: under autoswitch ON, candidate display is active
  whenever candidate data is present/prepared (frontends that have an existing
  candidate-enable preference keep it; no new opt-in preference is added, and
  TSF adds no candidate-enable config/settings row; selection-key rows are added
  by the 2026-12-25 amendment). The Android on-screen candidate strip is
  presented on both the Hangul and English TEXT pages when autoswitch is ON,
  candidate data is ready and the shown list is non-empty; with autoswitch OFF
  the English page strip is absent and existing behavior is unchanged.
  Symbol/numeric/secure/PASSWORD/RAW/Hanja hidden rules and
  `!hintForcedEnglish` suppression stay explicit on both pages. Android
  physical-keyboard candidate surface and hardware selection keys are out of
  scope for this amendment (there is no new overlay; KP12 hides the IME
  strip/window with a physical keyboard; candidate
  prepare/refresh/choose/lifecycle remain touchEngine-only on the on-screen
  keypad). No raw corpora or personal data
  are committed; the user dictionary stays person-owned and is loaded read-only
  from the platform path defined in the design. Existing secure-field rules
  suppress candidate display and user-word addition in both layers.
- **Replacement span limitation (explicit, autoswitch ON).** Presentation in
  either layer is bounded by the FE5/FE18 replacement span: characters already
  delivered to the client (syllable-unit commit or TSF interim delivery) cannot
  be reopened. Candidates whose replacement would rewrite delivered text are
  filtered or hidden, and with no layer-held span no replaceable candidates are
  shown. In word-unit/boundary delivery the layer holds the word and the full
  candidate set (including Latin completion/typo/opposite-language candidates)
  is presented. With autoswitch OFF there is no Latin composing buffer at all
  (ReqMode5/14 unchanged).
- **Latin-layer symbol-prefix holding (autoswitch ON).** In the Latin composing
  layer the data-declared symbol-prefix forms (such as `/quit`) are
  composing-word characters when they start a word and hold through their
  suffix; other symbols and symbols elsewhere remain delimiters (`hello.` splits
  into `hello` and `.`; `/quit` holds, `/quit.` splits at `.`). The Hangul
  layer's existing symbol-delimiter behaviour is unchanged; with autoswitch OFF
  the Latin layer has no candidate word buffer/UI.
- **BackSpace restoration pointer (2026-12-26, issue #509; ruling 2026-12-26).**
  A consumed BackSpace on the shared composing layer restores the pre-key
  candidate state and recomputes the FE24 list for the restored word under the
  `FE18` 2026-12-26 amendment; delivered text stays outside the replacement
  span. The 2026-12-26 maintainer ruling ("권고대로 진행.") adopts the
  `docs/DESIGN-BACKSPACE-SNAPSHOT.md` recommendation for restored candidates:
  a BackSpace-only refresh settles the old FE25 round from the restored
  observed word and shows the restored candidate list without writing a new
  pending suggestion round, until the next typed key or other genuine offer
  trigger. No candidate schema, selection-key or show policy is changed.

**2026-12-26 amendment (issue #339) — mixed Latin stem + Korean particle candidates:**

The maintainer's direction (2026-12-26, verbatim):

> "왜 영어에는 구현하지 않은 거지? 그거 필요하다고 분명히 이야기했는데 말이야. 이것도 추가 구현이 되어야겠다."

The earlier maintainer words (2026-11-27, verbatim, recorded in
`wiki/raw/sessions/2026-11-27-t2-direction-and-the-three-proposals.md`):

> "단순히 단어 단위로만 하는 게 아니라 영단어+한글조사 조합도 허용해야 해."

The maintainer ruled on the six issue #339 decisions (2026-12-26, verbatim):

> "권고대로 진행."

Option A of all six is therefore authoritative: additive `ck=mixed` under
record v2; `cl=latin`, `co=0`, `mc=none` with `ck=mixed` as the mixed-script
marker and the existing `cl`/`co`/`mc` matrix; Latin composing layer only
under autoswitch ON; symbol-prefixed command stems allowed via the `command`
source initially; candidate-only boundary handling with no ReqMode8
formula/boundary-delivery change; and the provisional measurement-gated initial
data values recorded in `docs/DESIGN-MIXED-STEM-PARTICLE.md` §Settled decisions
and verification.

The later maintainer direction on the #339 design revision (2026-12-26,
verbatim):

> "아예 없으면 좋겠지만, 있는 건 어쩔 수 없고, 그렇다면, 후보 순위를 잘 매기고, 가장 가능성이 높은 것을 잘 추천해야겠네."

> "명령행이나 프로그래밍 언어에서 나온 단어들은 조합을 할 수 없는 단어들이니까, 조합하면 안된다는 표시를 붙이는 방식으로 진행하는 게 어때?"

> "삭제할 이유가 있으면 삭제해도 돼."

> "최악 성능 조건으로 도저히 시간을 못 맞출 것 같으면 기능이 항상 동작하지 않아도 되거든. 예를 들어서 키 세 개 입력 이후에 반응을 해도 상관없어. 가장 큰 문제는 이 기능이 동작하기 때문에 입력이 지연되는 거야. 그런 문제가 없다면 반응이 늦게 나오는 건 큰 문제가 아니야."

This later direction adds no new requirement id. The mechanism is recorded in
`docs/DESIGN-MIXED-STEM-PARTICLE.md`: command/code source tokens remain in
recognition data with an atomic/non-combinable marker (not deleted unless a
recorded reason/provenance policy exists; English dictionary and user words
remain combinable; `dms` remains command vocabulary but `sample`+`dms` is not a
compound); genuine particle/ending ↔ English collisions are ranked among the
valid interpretations in the shared candidate model using its existing
features/context, most likely first, with no auto-apply and configurable
selection keys/limits preserved (below the measured display threshold the
mixed candidate is not shown); and the mixed pass never delays key input — it
runs off the key path, may respond after a minimum key count (initial 3), and
may be skipped when its bounded work cannot run safely. The candidate-only,
mode-unchanged, Latin-layer/autoswitch-ON scope and the other bullets below are
unchanged.

Under autoswitch ON, in the Latin composing layer, when the raw key run can be
split into a recognized Latin stem followed by keys that read as a Korean
particle on the active Hangul layout, the shared candidate model offers the
mixed-script candidate (for example `samplejgs` -> `sample은`, where `jgs`
reads `은` on `sin3-p2-basic`/`sin3-p2`, and `sampledms` -> `sample은`, where
`dms` reads `은` on `dubeolsik`). The split, stem recognition and particle form
are derived from the shared recognition data and the active layout data;
particle/word forms and key mappings are data, never hardcoded lists. Particle
matching uses the shared recognition ending/particle table by the data-declared
attachment-class predicate and exact replayed particle form (data contract in
`docs/SPEC-SCHEMA.md` §Shared recognition data).

- **Candidate-only, never auto-applied.** The mixed-script candidate is offered
  through the candidate layer and is never applied silently: boundary judgement
  does not convert the typed run to a mixed string and the ReqMode8 formula is
  unchanged. A mixed reading is not an `english_valid` or `hangul_valid`
  reading.
- **Choosing it commits the mixed string without changing input mode.**
  Selecting the mixed candidate replaces the eligible composing span with the
  mixed text and leaves the input language/mode unchanged (the next key uses
  the same mode); it is not an opposite-language selection that changes mode.
  Declining keeps the typed text.
- **Every frontend presents it through the shared candidate model.** TSF,
  fcitx5, IBus and Android present the mixed candidate through their existing
  shared candidate surfaces under `FE11`; generation, segmentation, ranking,
  guards and selection capture live in the engine/shared model, never in a
  frontend (`ReqMode3`, `FE2`). Existing secure-field suppression, Hanja
  suspension, FE23 settlement, the FE24 replacement-span rule, the autoswitch
  OFF behaviour (`ReqMode5`/`ReqMode14` unchanged, no mixed candidate), the
  recorded #308 display/selection trial defaults and the Android
  physical-keyboard out-of-scope boundary apply unchanged. Missing or broken
  recognition/mixed rules data fails closed for mixed candidates without
  disabling the existing candidate behaviour or the autoswitch judgement.
- **Recorded representation.** The shared suggestion-record fields for a mixed
  candidate are defined in the FE25 2026-12-26 amendment below; the recognition
  and candidate data contract is in `docs/SPEC-SCHEMA.md` §Shared recognition
  data.

### FE25. Every frontend records each candidate suggestion and its outcome in one shared suggestion record schema (REQUESTED)

The maintainer's ruling (2026-12-19, verbatim):

> "이건 두 가지를 고려해야 해. 가장 중요한 건 보안. 개인 정보 유출이 되어서는 안돼.
> 다른 하나는 용량. 기록을 계속 쌓는 게 아냐. 짧은 기간의 기록은 남길 수 있지만, 어떤
> 선택을 했는지에 대한 기록으로 남기는 게 좋고, 최대한 빨리 학습으로 밀어 넣어야 해."

> "그리고 학습 관점에서 고려할 점으로, 관심사가 변하면서 입력 스타일이 바뀔 수 있거든?
> 그에 따라 adaptive하게 변할 수 있어야 해."

Every frontend records each candidate it suggests and what the person did next in one shared
suggestion record schema: session identity, monotonic time, model/rule version, surface and layout ids,
mode, suggestion kind (completion or typo correction), typo cause class and first-error position
where applicable, guard applied, the features the score used (frequency, recent use,
context, edit cost), outcome (kept, dismissed, retyped or undone), and latency (`#456`
rounds 3-5 and the `#397`/`#367` investigations added the cause, position and feature
fields).

- **Security first.** The record lives in the application's private directory, is opt-in
  with a clear reset path, is never uploaded or exported, and stores no raw text: tokens
  are per-installation keyed hashes.
- **Bounded storage.** It is a fixed-size ring of recent suggestions, ingested into the model
  state at the next boundary or on a timer and then dropped; it is not a growing log.
- **Adaptive to changing style.** Updates are weighted by recency, older evidence decays,
  the state can be reset, and a regression rolls it back to the previous version;
  improvement is measured on later input with a time split.
- **One schema, one reader.** One shared C writer serves TSF, fcitx5 and IBus, the
  Android writer is Kotlin, both pinned to one schema fixture; one reader tool reads the
  record and reports counts without text.
- A chosen correction's candidate and outcome supply the intended-word label the existing
  press records lack (`#397`, `#367`).

*Ruling:* issue #428; the security, capacity and adaptivity ruling of 2026-12-19 is quoted
above.

**2026-12-21 amendment (issue #482) — cross-script/command candidate facts and mode-switch result:**

The shared suggestion record schema extends to record, for each suggested candidate:

- the candidate's language/script (Hangul or Latin);
- whether the candidate is an opposite-language candidate and whether it is a
  command candidate, distinguishable from same-language completion and typo
  correction (the relation kind and cause remain recorded as before);
- the displayed relative/provisional confidence in addition to the existing
  score: the existing per-candidate score field is unchanged (not new); the new
  field records the confidence shown at suggestion time, with its confidence
  formula/version recorded separately from the model/rules version (and from the
  base model digest/grouping key), until calibration from FE25 outcomes. The
  formula id is a closed, known set; an unknown formula id fails closed and old
  readers reject a new id rather than misreading it;
- the outcome and the mode-switch result: whether the suggestion/selection
  changed the input language and to which language, or that it was unchanged or
  not observed. A candidate selection that switches language settles as the
  selected/kept outcome with its mode-switch result; the existing `mode-switched`
  outcome remains for a mode change before a clear outcome, and unobserved mode
  is recorded as unknown.

The same record covers both composing layers when autoswitch is ON: a Latin-layer
round records `mode=latin`, the whole typed Latin word/key count (`ew` is the
word key count in both layers), hashed typed/chosen words, displayed `rk`/`on`,
candidate language/source/opposite/confidence, and the mode-switch result in
both directions (Latin->Hangul opposite selection and Hangul->Latin opposite
selection; same-language choices record no switch). With autoswitch OFF no
Latin-layer round exists and existing OFF behavior/records are unchanged. A
Latin word selection that switches language settles as the selected/kept
outcome with its mode-switch result, as above. Layout fields keep their existing contract: `lay` remains the
Hangul layout id (on-screen: the keypad definition id, FE20) in every round and
is never replaced by the Latin layout; `llay` is the Latin layout id, required
when `mode=latin` (not a duplicate of `lay`; the on-screen `lay` stays the FE20
keypad definition id) and optional in Hangul rounds; key identity/HMAC
`suggestion1:layout` and `by_layout` continue to use `lay`. Latin typo
corrections use the same key-unit metadata as Hangul key errors: `eu=key`, `ei`
0-based index in the typed key/character sequence, `ew` the typed whole-word key
count (`helo`=4, `/qiot`=5), `ed` edit count, cause from the same closed enum
(`helo`->`hello` omission with end/middle-derived `ep`; `/qiot`->`/quit`
transposition-rollover at the lower index; physical/onscreen-neighbour
substitutions as applicable); completions keep the existing
`ok=completion, cause=none, eu=none, ei=255, ep=none, ew=0, ed=0` form (so
`/qu`->`/quit` is a completion and `helo`->`hello` is a typo with `ew=4`). C,
Kotlin and Python writers map engine causes/positions/`ew`/`ed` identically.
Latin chosen words and typed Latin word boundaries do not enter the Korean M1
context ring.

The extension is versioned and pinned in the one shared schema fixture. Record
v1 stays valid and unchanged; new readers accept v1 and v2 records (including
mixed v1/v2 rings, reporting each record's confidence under its own formula
version without mixing formulas), while an old reader fails closed on a v2
record rather than misreading it. The record version versions the slot contents
inside the existing ring layout. C and Kotlin writers, the Python
schema/reader and the fixture are updated together.

The security, capacity, adaptivity and ownership rules above are unchanged: the
record lives in the application's private directory, is opt-in with a reset
path, is never uploaded or exported, stores no raw text (per-installation keyed
hashes only), stays a fixed-size bounded ring ingested into model state and then
dropped, and suppresses recording in secure fields; secure fields also suppress
user-word additions, and the person-owned user dictionary has its own reset
separate from the FE25 suggestion-record reset. Calibration and adaptive updates
may use the new dimensions, but reports remain counts-only.

**2026-12-25 amendment (issue #308) — selection-key option vocabulary and legacy records:**

`candidate_digit_select` is removed from the current option vocabulary and schema:
new runs and their reports record the effective candidate selection bindings in
one `candidate_select_keys` option value (canonical displayed-rank binding list
defined in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7, including explicitly configured
digit and Space key tokens when present; the default remains `F1,F2,,,,,,`) and
do not write `candidate_digit_select`. Existing suggestion records (v1 and v2 ring slots) are
unchanged, and the ring schema is not bumped. Older reports and run metadata that
carry `candidate_digit_select` (and the legacy `candidate_select_key`) remain
valid to current readers: the reader accepts the legacy option set as a distinct
defined shape, validates its values and reports them without reinterpretation as
a current binding; mixing legacy and current option sets in one object fails
closed. The legacy option shape is retained for reading old records/run metadata
only; the engine's legacy cursor option is deprecated internal/test compatibility
and is not a user-facing setting (`docs/DESIGN-CANDIDATE-MODEL.md` §2.7). Old readers encountering the current option set fail closed rather than
misreading it. Run metadata is produced by the live-stack run-meta producer and validated by
the Python schema/reader/proposal tools; ring records carry no option fields and
C/Kotlin ring writers do not write option metadata (the C/shared codec only
parses frontend configuration). Current/legacy shape detection, the canonical
`candidate_select_keys` grammar and length cap, and partial `--run-meta` merge
behavior are defined in `docs/DESIGN-CANDIDATE-MODEL.md` §2.7. Partial option
objects are accepted and missing keys filled from the selected shape's defaults:
legacy-only keys select the legacy shape, `candidate_select_keys` selects current,
common-only keys select current, and mixed legacy/current keys are rejected; the
existing `rm_omitted` selfcheck stays compatible and shape tests cover these
cases. The shared schema fixture and selfcheck cover both sets, mixing, and
legacy `candidate_digit_select` validation (`docs/DESIGN-SUGGESTION-RECORD.md`).

**2026-12-26 amendment (issue #339) — mixed stem+particle candidates in the shared record (maintainer-ruled: additive record v2):**

The mixed Latin stem + Korean particle candidate of the FE24 2026-12-26
amendment is recorded in the existing record v2 with one added closed
source-kind value. The maintainer approved this additive-v2 representation and
the `cl` convention on 2026-12-26 (option A, ruling recorded in FE24): no field,
order or ring change; `cl=latin`, `co=0`, `ck=mixed` as the mixed-script marker,
and old v2 validators/readers reject unknown `ck=mixed` fail closed.

- `ck` gains `mixed` (a recognized Latin stem plus Korean particle candidate);
  the other source values are unchanged. No field is added, removed or
  reordered, and the record version/layout stays v2.
- **`cl` and `ck` semantics.** `cl` is the candidate language for the existing
  mode-switch/opposite rule (`co == (cl != mode ? 1 : 0)`): for single-script
  candidates it is the candidate script (`hangul`/`latin`); for a mixed-script
  candidate it is the active composing-layer language (`latin` in the Latin
  layer). `ck` is the composition/source kind; `ck=mixed` is the mixed-script
  marker, and it does not introduce a third `cl` language value or change the
  `co`/`mc` mode-switch rule.
- **Required mixed-record correlations.** A record with `ck=mixed` must have
  `mode=latin`, `cl=latin`, `co=0`, `ok=completion` with `cause=none, eu=none,
  ei=255, ep=none, ew=0, ed=0`, and the normal confidence/display, layout and
  hashing fields. A mixed selection never switches mode: `oc=kept`, `pending`,
  `not-chosen`, `not-shown`, `dismissed`, `retyped` and `backspace-undone`
  require `mc=none`; `oc=unknown` allows `mc=none` or `mc=unknown` (never
  `mc=hangul`/`latin`); `oc=mode-switched` keeps the existing
  `mc=hangul`/`latin`/`unknown` matrix only for an unrelated mode change before
  settlement, never caused by mixed selection. Any record contradicting these
  correlations (for example `ck=mixed` with `mode=hangul`, `cl=hangul`, `co=1`,
  `ok=typo`, non-canonical completion metadata, `mc=hangul`/`latin` on any
  outcome other than the unrelated `oc=mode-switched` matrix case, or
  `mc=unknown` on an outcome other than `oc=unknown` or `oc=mode-switched`) is
  invalid and rejected fail closed by every C, Kotlin and Python validator,
  writer and reader.
- **Versioning and readers.** The added enum value is pinned in the one shared
  schema fixture and all C, Kotlin and Python writers, validators and readers
  accept `ck=mixed`; old v2 readers reject the unknown source-kind value
  (fail closed) rather than misreading the record. Count-only reports treat
  `mixed` as a candidate-kind bucket (`by_candidate_kind`) under the existing
  allowlist.
- The later 2026-12-26 direction's ranking, input-latency deferral and atomic
  recognition-token rules (`docs/SPEC-FRONTEND.md` §FE24) add no FE25 field,
  order, record version or ring change: a mixed candidate not shown (including
  below a measured display threshold) produces no suggestion record under the
  existing hidden-row rule. The deferred-publish mechanism that keeps actually
  shown rows recorded once is a design matter recorded in
  `docs/DESIGN-MIXED-STEM-PARTICLE.md` §Input-latency protection and
  `docs/DESIGN-SUGGESTION-RECORD.md`, not new requirement text.

**2026-12-26 amendment (issue #509) — restored candidates on a BackSpace-only refresh are a view, not a new suggestion offer:**

The maintainer ruling (2026-12-26, verbatim): "권고대로 진행." The approved
recommendation records the reconciled meaning of "each candidate suggestion"
for FE25: when a consumed BackSpace restores a composing word and its candidate
state, the frontend first settles the existing open FE25 round from the
**restored observed word** (including `""` for whole-word delete-all, following
the existing retyped/dismissed/kept settlement rules), then renders the restored
candidate list from the restored state **without writing a new pending FE25
suggestion round** on that BackSpace-only refresh. The restored list is a
restored view of the existing suggestion set, not a new suggestion offer; the
next typed key or other genuine offer trigger resumes normal FE25 recording.
Delete-all clears the whole composing word to the fresh-word reset (no new
round) while a non-empty delivered prefix remains. The shared candidate
refresh/restore-only reason and frontend writer suppression are mechanism in
`docs/DESIGN-BACKSPACE-SNAPSHOT.md` §5.2/§6.1; schema, fields, security,
capacity and reset requirements above are unchanged.

**2027-01-01 amendment — a suggestion round has one owner.**
An open suggestion round is owned by exactly one frontend editor/context and one round
token. Boundary, selection and settlement operations act only on the sequence records of
that owner; the shared suggestion session must not settle another owner's pending
sequences or attribute another editor's final word to them. When an editor is parked, its
round is either retained owner-scoped or settled as `unknown` before parking; on teardown,
eviction or process death it is settled or discarded. A process-global pending queue is
an implementation of one active owner at a time, never a license to merge or cross-settle
rounds from concurrent editors.

### FE26. Every feature option is settable, and impossible combinations are unavailable

A frontend's configuration surface exposes every user-facing option of every
feature that frontend offers: each option can be set, is persisted, can be
reset to its default, and is read back from the owner of its state — the
engine where the engine owns the state, otherwise the shared or host option
owner. A measurement or test environment override may remain, but never as the
only way to set a feature the user is offered, and an active override is
reported by the read-back rather than presented as the stored value. Candidate
selection-key behaviour and defaults, including the replacement of
`candidate_digit_select`, remain issue #308's ruling until defined; once
defined they plug into this requirement as options.

The configuration surface reflects option dependencies from the same state the
owner reads: an option whose prerequisite or data is absent is unavailable and
is disabled or hidden with the reason, so a combination that cannot take effect
cannot be chosen. The owner of the option is the source of truth for its
effective value: the engine rejects invalid engine-owned values where its
option contract defines a refusal and reports a masked effective value where
its state is conditional, while host- and shared-owned options are validated
by their owner through the shared option model. The surface presents the
owner's read-back and never presents an unapplied stored value as active; a
refused or failed store write is shown as a refusal or failure.

A setting a platform cannot express — because the host does not offer the
surface or owns the trigger, the host toolkit cannot render a disabled control,
a capability is not built into this build, or a host feature is unsupported —
is recorded with its reason in the `Frontend configuration exceptions (FE26)`
section of this file or in that frontend's own SPEC; it is not silently
omitted. Proposed exceptions that are not yet ruled stay in the design record,
not in this list. The shared option model, including dependency rules, has one
home under the frontend ownership boundary of `FE11`; adapters keep only host
storage, presentation and capability mapping. Every option, dependency
transition, persistence and reset path, and invalid-state rejection has a
test.

*Ruling:* maintainer direction, 2026-12-25 (verbatim):

> "configuration UI는 각 frontend가 제공하는 기능을 모두 설정할 수 있게 기능을 제공해야 해. 설정의 의존성을 잘 반영해서, 논리적으로 있을 수 없는 설정을 하지 않게 도와줘야 하고."

The maintainer confirmed the owner-scoped source-of-truth/rejection wording,
the documented exception categories and the named exception home above as
authoritative on 2026-12-25.

### FE27. Exception conditions fail safe at every lifecycle boundary

The requirements above define the expected paths; this requirement lists the exception
conditions every frontend design must account for and the invariants that hold in all of
them. A condition a platform cannot observe is recorded as a platform exception in that
frontend's SPEC or the `FE26` exception table rather than silently skipped.

Four invariants hold under every listed condition:

1. **No state crosses an editor boundary.** Composition, BackSpace snapshots, candidate
   and Hanja state, the context word ring, suggestion rounds, voice origin, language mode
   and touch-correction aggregates belong to one owner and are never read, restored or
   settled by another editor, document, account or profile.
2. **Committed text is never lost or duplicated by recovery.** A retry, focus return,
   restart or reconnection commits a word at most once; nothing is committed into a dead
   context; a host-side edit that invalidates the composition is reconciled or discarded.
3. **Records stay attributable.** Suggestion, trace and measurement records are settled
   against the owning editor's own final word, or marked `unknown`; they are never settled
   against another editor's word.
4. **Recovery reaches a known state.** After a lost event, crash, corrupt data, version
   mismatch, teardown or resource exhaustion, the IME either continues correctly or resets
   the affected editor/engine to a clean state without crashing, leaking workers or timers,
   leaving a stuck modifier, or silently changing user text.

| Domain | Exception conditions | Required response |
|---|---|---|
| E1 Input events | key-up lost across a focus change; duplicate, reordered or autorepeat events; simultaneous keys and chord ambiguity; unknown keycodes, Fn and media keys; Caps/Num state mismatch; keyboard hotplug or layout change; multiple keyboards; multi-touch, palm, pointer cancel and stylus; voice empty, error, timeout or interruption | resync modifier state from the current event or host; pass unknown keys through; cancel gestures and voice cleanly; never leave a stuck modifier |
| E2 Focus and delivery | asymmetric focus in/out; rapid A to B to A focus storm; focus on a non-editable surface; switch mid-composition, candidate, Hanja, gesture or voice; client crash or kill; popup or menu focus theft; one global engine shared across input contexts; hosts that send no focus events; secure to normal transition; IM disable or restart | bind state to the focused owner; discard a dead client's state; pass keys through on non-editable focus; purge secure state; reconnect to a known engine state |
| E3 Editor identity | reused view ids across documents, chats, rows, WebView, Compose fields or accounts; process recreation; identity tuple change; MDI or tab documents under one manager; multiple views of one document; host caret move, undo, autocorrect or cut; stale or wrong surrounding text; read-only, max-length or rejected commit; RTL and very large documents | require identity or selection continuity before restore, otherwise start fresh; reconcile or discard after host edits; a surrounding-text failure is a no-op, never a wrong replacement |
| E4 Composition engine | BackSpace on an empty buffer and at every stage (jamo, syllable, word, delivered prefix, candidate open, Hanja open); repeat and range deletion; invalid jamo, old Hangul, mixed scripts, emoji and ZWJ; over-long word and cap flush; missing or corrupt layout data; uncertain judgement; mid-composition language toggle; allocation failure | apply the `FE18` pop rules; flush losslessly at the cap; fall back to a known layout; abstain on uncertain judgement; fail safe on allocation failure |
| E5 Candidates, Hanja and records | missing or corrupt candidate data; empty, loading, timeout; stale generation or index; page bounds and duplicates; keyboard, pointer and tap race; async result after cancel, switch or teardown; invalid Hanja span after a host edit; concurrent suggestion rounds; full or corrupt ring, clock jump, session-id collision, write failure; non-finite scores | validate epoch, index and score; discard stale async results; owner-scoped rounds per the `FE25` amendment; fail closed on corrupt data |
| E6 Commit and preedit delivery | commit failure or dead connection; duplicate commit on retry or focus return; host without preedit support; host commits or replaces composition itself; NFC/NFD and CRLF; ordering of queued async writes; selection replacement versus insertion; Space, Enter and Tab ownership; candidate-selection trailing space; voice or paste external text | idempotent single delivery; commit-only fallback; ordered writes; `FE8` origin binding |
| E7 Sessions and resources | retention-cap eviction with an open round or composition; config or reset nonce mid-session; live layout, commit-unit or autoswitch change; daemon, TIP or service restart and stale native shim; worker, timer or executor leak; deferred publish after layer free; timer after window hide; process-global state across TIP instances or threads; kill during write; multiple hunmin installs | settle or cancel before free; join workers; cancel timers on hide; use immutable async snapshots; one install and data path; crash-safe ring recovery |
| E8 OS and device lifecycle | rotation, fold, multi-window, picture-in-picture, resize and density; dark mode, locale and font scale; app or IME process death and low-memory kill; lock screen, user or profile switch, permission revoke, default-IME removal; external keyboard, stylus or mouse connect; audio focus; sleep and resume; UAC, secure desktop, RDP and elevation; ctfmon or TextInputHost restart, locked TIP DLL, stale language-bar item; X11, Wayland, XIM, IBus and fcitx differences | preserve or safely discard the session across configuration change; re-register host components; isolate profiles; never cross the secure desktop; record unsupported host paths |
| E9 Persistence and upgrade | corrupt or unknown settings keys and impossible combinations; schema migration and reset nonce; missing, corrupt or CRLF data, permissions and disk full; engine, data, frontend and JNI version mismatch; in-use upgrade and stale `.so` or `.dll`; uninstall leftovers; missing provenance or license; record or log schema corruption; backup restore to another device; read-only install directory | doctor and self-check with safe defaults; ABI and version checks; request restart for in-use replacement; clean uninstall per `A11`; user-directory fallback |
| E10 Security and privacy | password, PIN, OTP, card fields and password-manager overlays; secure suppression of compose, judgement, record, learning and text-bearing touch data; voice origin; personal logs and opt-in across profiles; clipboard; text in crash dumps, screenshots or accessibility announcements; remote or keylogger environments; touch-coordinate storage; export, delete and reset | fail-closed suppression; local-only aggregates; no text in logs or dumps; complete deletion path; profile isolation |
| E11 Time and concurrency | monotonic versus wall clock, sleep and NTP jumps; rapid enable and disable; multiple contexts and threads; key, async and timer ordering; lock and queue saturation; sequence wrap and duplicate events; shutdown write; multi-pointer touch; JNI thread ordering; D-Bus or IBus message reorder | monotonic durations; epoch and sequence guards; bounded queues; idempotent convergence regardless of message order |
| E12 Diagnostics and recovery | missing or corrupt trace or JSONL fields; tool dependence on one layout; cross-device metric comparison; untagged verification; doctor and self-check coverage; post-crash known-state check; safe mode with shipped data only; visible error versus silent wrong text; model or data rollback; build id in logs | schema-validate logs; tag the evidence source; record environment and evidence grade; provide rollback and a build id per `FE19` |

Cross-client, process-death and OS-lifecycle rows are verified at a client, process or device level (D3, E2E, AVD, device or person); unit and mock tests alone do not satisfy them. When a new exception class is fixed, its condition is added to this table in the same change, so the catalog grows from the lifecycle boundary rather than from repeated incidents.

# Frontend configuration exceptions (FE26)

This is the exception home for `FE26`: an exception not carried in a
frontend's own SPEC file is recorded here with its reason. Exceptions enter
this table after their maintainer ruling; all entries below are ruled and no
proposed exception is awaiting a ruling:

| Frontend | Option or feature | Exception | Reason |
|---|---|---|---|
| fcitx5 | language-key list (`FE17` fifth row) | no stored frontend row; the host owns the trigger list | `FE13`: the platform owns the language trigger; the frontend reads the configured language key for its labels and chords |
| fcitx5 | fcitx5-configtool rows cannot render a disabled state | rows may remain visible with the reason; the pre-write guard/clamp and engine/host read-back apply; no separate fcitx5 settings executable is added | approved host-toolkit exception, maintainer ruling 2026-12-25 (option A): `OptionBase` carries no enable flag, only description/tooltip |
| TSF | candidate-enable preference | no preference or settings row is added | `FE24` amendment (issue #482): with automatic switch ON, candidate display is active whenever data is prepared |
| Android | candidate-enable preference | no preference row; candidate display follows candidate data/surface conditions | no candidate-enable preference exists in the Android hard-coded layer; not added under `FE24` amendment (issue #482) |
| TSF | automatic switch under interim delivery | the row names the support condition instead of the running host's state | `docs/DESIGN-FRONTEND.md#§2.1` ruling (issue #215): interim delivery cannot carry the switch |
| TSF | suggestion record in a build without `HUNMIN_SUGGESTION_RECORD` | the build omits the record capability, so no runtime opt-in or reset row is offered | build-capability exception; `FE25` record exists only in flag-ON builds |
| Android | suggestion record in the default build | the flag-gated record rows are absent | build-capability exception; Android gates via Gradle property `hunminSuggestionRecord` or environment `HUNMIN_SUGGESTION_RECORD`, default OFF |
| fcitx5 | suggestion record in a build without `HUNMIN_SUGGESTION_RECORD` | the build omits the record capability; `SuggestionRecord`/`SuggestionReset` rows must be omitted or unavailable with the build reason, never active-looking inert rows | build-capability exception; the build capability is the fcitx5 CMake option `HUNMIN_SUGGESTION_RECORD` (default OFF) |
| IBus | suggestion record in a build without `HUNMIN_SUGGESTION_RECORD` | the window hides the record/reset rows (existing `#ifdef`); schema keys remain internal with no offered row | build-capability exception; IBus CMake option `HUNMIN_SUGGESTION_RECORD` (default OFF) |
| Android | soft-keypad layout and physical candidate surface | the soft keypad uses its fixed `dubeolsik`/`us-qwerty` pair independent of the hardware layout rows; the physical-keyboard candidate surface is out of scope | `KP17`; `FE24` amendment (issue #482) |
| All | person-owned user dictionary reset | no in-app reset control or action; the documented manual removal/emptying of the platform user-words file is the separate reset path | `FE25` separate reset; ruled `#482` design (`docs/DESIGN-AUTOSWITCH-CANDIDATES.md#§2.4`) defers per-frontend reset controls and leaves the file read-only to the engine |

Resolved handoff (formerly a requirement deferral; kept as history): the
candidate selection-key option set and defaults, including the fate of
`candidate_digit_select`, were deferred to issue #308 until that ruling existed.
Issue #308 is now resolved and merged: the canonical `candidate_select_keys`
list (default `F1,F2,,,,,,`, explicit digit/Space tokens allowed when
configured) is the shared option, `candidate_digit_select` is removed, and
`hunmin_ctx_candidate_data_status` supplies the owner readiness status. `FE26`
consumes that resolution; no separate or duplicate selection-key row/default is
fabricated, and Android's tap-only surface remains the recorded `#482`
exception above. Historical deferral note follows rather than defining an open
item: *the candidate selection-key option set and defaults, including the fate
of `candidate_digit_select`, were deferred to issue #308 until that ruling
existed; `FE26` itself carried that pointer and no unruled row/default was
fabricated.*

The table covers shared/engine options that a frontend does not offer; host-only
`— (not offered)` presentation rows are exempt and need no entry. Build-capability
entries are authorised by the confirmed `FE26` wording (maintainer ruling
2026-12-25, option A).

Existing policy that is not an `FE26` exception: maintainer ruling 2026-12-25
(option A) closed the scope question — editor input hints map to the shared
bypass policy (`HINT-engine-role`, `TSF19`) and keycap hints are layout-data
presentation (`KP13`, `KP16`); neither is a new user-configurable option. Any
future hint-display preference would be a separate future feature/ruling, not an
exception or open item here.
