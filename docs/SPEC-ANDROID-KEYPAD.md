# SPEC-ANDROID-KEYPAD — Android soft-keypad requirements

Requirements for the Android virtual keypad (0.4 Track 3, issue #285 / #298).
These bind the Android frontend's keypad; the common frontend requirements are
in `docs/SPEC-FRONTEND.md` and are cited, not restated. The composition engine
and layout-data contract are unchanged by this SPEC — it is about how the keypad
presents keys, not how the engine composes.

**Status:** the criteria below were stated by the maintainer on 2026-11-22 and
are recorded verbatim as requirements. The **mechanism is open** (issue #298):
no layout, geometry or engine change is ruled here, and none is implemented yet.
The design analysis that prices the options is
`docs/ANDROID-SYMBOL-INTERACTION.md`; the prior-art survey is
`docs/ANDROID-KOREAN-IME-SURVEY.md`.

# Requirements

### KP1. 104-key symbols at minimal touch and physical positions; number-row symbols paired with digits

The maintainer's words (2026-11-22, verbatim):

> "중요한 기준을 세워보자면, 표준 104키 키보드로 입력할 수 있는 기호들은 최소한의
> 터치로 입력할 수 있고, 물리 키보드의 위치와 유사하게 제공한다. 그 외의 자주
> 사용되는 특수 문자들은 조금 더 입력이 힘들어도 상관 없다. 특히 숫자열에 있는
> 기호들은 숫자 키와 연결해서 제공하는 게 좋다. 이건 암호 입력 시에 숫자와
> 기호를 연결해서 사용하는 경우가 많아서 그래."

Observable outcome, in three parts:

- **Tier 1 — the symbols a standard 104-key keyboard can type** are reachable in
  the minimum number of touches, at positions similar to the physical keyboard.
- **Tier 2 — other frequently-used special characters** (those a 104-key cannot
  type) may cost more touches; that is acceptable.
- **The number-row symbols** (the shifted digits) are provided **linked to the
  number keys**, because password entry commonly interleaves digits and their
  symbols.

The mechanism that satisfies this — a QWERTY-positioned symbol page, a third
per-key row, long-press pairing on the number row, or another arrangement — is
the open choice of issue #298. *Implementation:* none. *Refuted by:* none yet.

### KP2. Functional keys separated, compact and non-physical; one shift

The maintainer's words (2026-11-22, verbatim):

> "스페이스, 엔터, 백스페이스는 실수로 입력하는 것을 피하기 위해 서로 가까이
> 붙어있어서는 안되긴 하나, 물리 키보드처럼 큰 면적을 차지할 필요도 없고, 물리
> 키보드의 위치에 있을 필요도 없음. 시프트도 마찬가지로 2벌 있을 필요 없음."

Observable outcome:

- **Space, Enter and Backspace are not placed close together**, so a mis-tap
  does not turn a space into a deletion or a premature commit (user error
  protection).
- They **need not occupy the large area** a physical keyboard gives them, and
  **need not sit at physical-keyboard positions** — the physical-position rule
  of KP1 applies to character/symbol keys, not to these functional keys.
- **Shift needs only one instance**, not the two a physical keyboard carries.

The placement that satisfies this is a geometry/presentation decision (Track 3),
not an engine change: the engine already treats space/enter/backspace as named
keys and shift as a per-event modifier (`docs/SPEC-FRONTEND.md#§FE6`).
*Implementation:* partial (#299) — one one-shot shift, separated compact
functional keys: `docs/DESIGN-ANDROID-KEYPAD.md` §3–§4. *Refuted by:* none yet.

### KP3. Frequency-based placement and visual emphasis — symbols and the main keypad (endorsed directions)

The maintainer's words (2026-11-22, verbatim):

> "기호들의 사용 빈도를 기반으로 배치하는 건 좋은 방향이라고 생각해. 다른
> 방법으로는 사용 빈도가 높은 기호를 강조해서 보여주는 - 색상이나, bold 등의
> 방법으로 - 것도 좋은 방향일 것이라고 생각해."

Two endorsed directions for cutting the visual-search time of KP1, stated as
directions rather than a fixed mechanism:

- **Frequency-based placement** — arrange symbols by how often they are used, so
  the frequent ones are reached and found first.
- **Visual emphasis** — highlight the frequent symbols (colour, bold, …) so they
  are found faster *without* moving them.

The maintainer extended the emphasis direction to the whole keypad (2026-11-22,
verbatim):

> "다른 면으로는 한글/영어 입력 시에도 숫자, 편집키 등은 연하게, 문자는 진하게
> 표시하는 것도 같은 이유에서 하는 일이라고 생각하면 돼."

So the principle is a **visual hierarchy across the keypad**, not only symbols:
in Hangul/English text mode the character keys (jamo/letters) are the primary
targets and are shown prominently (진하게), while numbers and editing keys are
secondary and shown faintly (연하게). The goal is the same — guide the eye to the
current mode's primary targets and cut visual-search time. It is a
presentation/theme decision, with no engine change.

These are complementary, and they interact with KP1: frequency *repositioning*
can pull away from the physical-position familiarity KP1 asks for, whereas
*emphasis* keeps the positions and adds salience, so it improves discoverability
without spending screen space or shrinking targets. Both need a symbol-frequency
source; a first prose measurement and its method are in
`docs/ANDROID-SYMBOL-INTERACTION.md` (`tools/symbol-frequency.py`), and the bulk
corpora live outside the repository. Emphasis
must not rely on colour alone (accessibility, `docs/SPEC-FRONTEND.md` usability;
ISO 25010 user error protection / appropriateness recognizability). The choice and
combination are open. *Implementation:* none. *Refuted by:* none yet.

### KP4. Mode separation; very frequent symbols default-visible in Hangul/English mode (stated direction)

The maintainer's words (2026-11-22, verbatim):

> "그래서 화면 입력기에서는 한글, 영어, 기호 입력이 분리되고, 정말 자주 사용되는
> ,.?"등은 한글/영어 모드에 기본 표시되게 하는 방향까지는 정리된거지?"

The stated direction: the soft keypad **separates Hangul, English and symbol
input**, and the **very frequent symbols** (`, . ? "` and the like) are
**default-visible in the Hangul/English mode**, not hidden behind the symbol
page. This is the synthesis of KP1 (minimal touch for the frequent set) and KP3
(emphasis/search-time), and it matches the prior art (HeliBoard's dedicated
comma/period on the main bottom row). It is consistent with the recorded
criteria; the **exact symbol set, its geometry, and how the separation is
realised** (separate page vs layer) remain the open mechanism of issue #298.
*Implementation:* partial (#299) — mode pages separated; `, .` default-visible
in every text mode: `docs/DESIGN-ANDROID-KEYPAD.md` §3. The set beyond `, .`
is open. *Refuted by:* none yet.

### KP5. Number-row symbols by long-press AND swipe-up; accidental swipes preventable (stated direction)

The maintainer's words (2026-11-22, verbatim):

> "swipe up도 함께 제공하면 좋겠네. 문제는 swipe up을 의도하지 않았는데 그렇게
> 입력되는 것. 회피할 수 있니? 기호를 화면에 어떻게 표시하면 좋을까?"

Stated direction and requirement:

- The number-row digit↔symbol link (KP1) is offered through **both long-press
  and swipe-up**, not long-press alone.
- **An unintended swipe-up must be preventable** — a tap that drifts upward must
  not silently insert a symbol (ISO 25010 user error protection). This is a
  requirement on the gesture, not a suggestion.
- How symbols are shown on screen is an open question; the analysis and prior
  art are in `docs/ANDROID-SYMBOL-INTERACTION.md` (gesture-disambiguation
  defences and the corner-hint / popup-preview display). The mechanism is open.

*Implementation:* none. *Refuted by:* none yet.

### KP6. Symbol page: no shift, navigation keys instead; Korean special symbols inputtable (stated direction)

The maintainer's words (2026-11-22, verbatim):

> "왜 ~`는 누락되어 있니? 기호 창에서의 shift 사용은 필요없을 것 같고, 대신에
> 방향키, tab이 home/end/pgup/pgdn이 있으면 유용할거야. 그 외에도 한글 사용시에
> 많이 쓰는 특수 기호들을 다시 찾아보고 입력할 수 있게 해볼까?"

Stated directions:

- **The symbol page needs no shift key** — its symbols are shown directly, so
  shift is redundant there. In its place, **navigation/editing keys** are useful:
  arrows (← ↑ → ↓), Tab, Home, End, PgUp, PgDn.
- **Korean-frequent special symbols** (the ones a 104-key cannot type — Tier 2)
  are to be found and made inputtable. A first frequency reading and a grouped
  candidate set are in `docs/ANDROID-SYMBOL-INTERACTION.md`.
- The `~` / `` ` `` omission noted here was a **mockup gap in the text-mode number
  row** (digits 1–0 only); both characters are in `us-qwerty` and on the symbol
  page. Whether the text number row also carries `` ` ~ - _ = + `` (a 13-key row,
  narrower targets) is an open geometry choice.

Clarification (2026-11-22, verbatim):

> "기호 모드에서 시프트를 안 쓴다는 건, {나 \"도 버튼을 분리한다는 거야. 그리고
> `는 첫 줄에 표시하기 힘들다면 두번째 줄 - 앞에 표시하는 게 나을 것 같아."

So "no shift" means the **shifted variants are separate buttons too**: `{` and
`"` (and every shifted form) get their own key, not a corner hint — the symbol
page shows all 32 ASCII punctuation as individual keys, each unshifted symbol
adjacent to its shifted partner. The maintainer gave the exact arrangement
(2026-11-22, verbatim): row `` ` ~ - _ = + [ { ] } \ | `` (`` ` `` leading, before
`-`) over row `! @ # $ % ^ & * ( )`. The remaining pairs follow the same rule:
`; : ' " , < . > / ?`. So:

```
! @ # $ % ^ & * ( )          (10)
` ~ - _ = + [ { ] } \ |      (12, ` before -)
; : ' " , < . > / ?          (10)
```

(11–12-key rows are ~30–33 dp on a 360 dp screen — denser than the text modes,
acceptable for an occasional-use page; the target-size trade-off is recorded,
not ruled.)

Arrangement — deliberated, then **decided** (2026-11-22, verbatim):

> "살짝 고민 중인 건 []{}로 하는 게 나을까? 정도야."
> "그건 <> 에 대해서도 동일하게 적용해야 해."
> "[]{} 순서로 결정하자."

**Ruling: the grouped order `[]{} `** — the unshifted pair, then the shifted pair
— and the consistency rule applies it to every paired symbol, `<>` included. The
symbol page layout is therefore:

```
! @ # $ % ^ & * ( )          (10)
` ~ - _ = + [ ] { } \ |      (12, ` before -, brackets grouped)
; : ' " , . < > / ?          (10, comma/period grouped the same way)
```

The alternative was partner-adjacent (`[{ ]}`, `,< .>`), which mirrors the
physical key (KP1: `{` is Shift+`[`, `>` is Shift+`.`); the maintainer chose the
grouped order (a symbol family clustered for visual search, KP3) over the
physical pairing. This sub-decision is settled; the data home, navigation-key set
and Tier 2 inventory remain open (#298).

The navigation-key set, the Tier 2 inventory/grouping, and the data home that
makes them inputtable are open mechanism (#298). *Implementation:* partial
(#297/#299) — the Tier 1 page and nav row are drawn from the app-read asset
and tap-verified: `docs/DESIGN-ANDROID-KEYPAD.md` §4; Tier 2 is #312 (KP10).
*Refuted by:* none yet.

Navigation-key order — decided (2026-11-22, verbatim): "home pgup pgdn end 순서로
변경." So the editing cluster reads **Home · PgUp · PgDn · End** (Tab leading,
⌫ trailing), not Home/End/PgUp/PgDn. The exact key set is still open; this fixes
the order of those four.

### KP7. Swipe-up as a universal substitute for long-press / shift (stated direction)

The maintainer's words (2026-11-22, verbatim):

> ",? 키에 swipe-up을 써서 ?를 입력하게 할 수 있을까? 그리고 shift도 swipe-up으로
> capslock 처럼 동작하게 할 수 있니?"
> "즉 swipe-up을 long-press 혹은 shift 대체제로 쓸 수 있게 하는 것."

The general principle: **swipe-up on a key reaches that key's alternate**, as a
substitute for long-press or shift. Instances:

- punctuation `,` swipe-up → `?` (and `.` swipe-up → `"`);
- number key swipe-up → its symbol (KP1/KP5);
- **shift swipe-up → capslock** (tap = one-shot shift);
- by extension a letter/jamo key swipe-up → its shifted form (`q`→`Q`,
  `ㅂ`→`ㅃ`), substituting for shift+key on a single character.

This is the press/swipe key-value model of Unexpected Keyboard ("what a key does
when pressed or swiped"), and the shift→capslock gesture is an alternative to
FlorisBoard's `CAPSLOCK_BY_DOUBLE_TAP` / `CAPSLOCK_BY_CYCLE`. The KP5
accidental-swipe defences apply to every such swipe. The glide-typing conflict
is **resolved by ruling**: the maintainer will not add glide typing (2026-11-22,
verbatim: "글라이드 기능은 불편하기만 해서 추가할 생각이 없어."), so swipe-up on
letter/jamo keys has no competing gesture.

Clarification (2026-11-23, verbatim) — the gesture IS shift, on every key:

> "어느 키에서든 swipe up을 하면 shift 를 누른 상태로 입력하는 것과 동일한 동작으로
> 구현하자는 거였고. 그 방식으로 숫자키로 기호 입력을 할 수 있게 한다는 거였어."

So swipe-up is not an arbitrary per-key "alternate": it is **identical to
shift+key**, on any key, and the number-row symbol input (KP1/KP5) follows from
that — the shifted form is whatever the layout's shift row already defines.
This settles "whether swipe-up-on-letters is enabled" (yes — any key) and
sharpens "alternate" to "the shifted form itself".

The shift state machine — decided (2026-11-23, verbatim):

> "shift를 longpress 혹은 swipe up하면 capslock으로 동작하고 다시 shift를 누르면
> 해제되는 걸로 하자."

So **long-press or swipe-up on the shift key locks capslock; a tap on shift
while locked releases it**. Tap while unlocked stays the one-shot (KP2). The
exception table gains the shift row: both gestures → capslock, not a shifted
character.

Long-press equivalence — decided (2026-11-23, verbatim):

> "long press도 swipe up과 동일하게 구현해 두자. 나중에 필요하면 기능을 다르게
> 만들지 뭐."

So **long-press behaves identically to swipe-up on every key**: shift+key on
the text keypads, the page picker on the 기호 mode key (KP10). One meaning per
gesture pair is the KP8-consistent choice; the equivalence is deliberate and
may be split later if a need arises — the maintainer's words name that exit
explicitly.

The long-press wait — configurable (2026-11-26, verbatim):

> "long-press가 너무 긴데. 200ms 이하로 테스트해보고 싶어."
> "설정할 수 있게 하는 게 제일 좋아. 일단 그 값으로 테스트해 보려고 해."

So the hold timeout is a **setting** (설정 → 길게 누르기, presets 100–500 ms),
default **200 ms provisional** — the system value
(`ViewConfiguration.getLongPressTimeout()`, 500 ms on the test phone, 400 ms
on the AVD) was too slow in use. The trade-off recorded for the evaluation:
a slow swipe can fire long-press before passing the distance gate; the
jitter cancel is the defence. Tuning record:
`docs/DESIGN-ANDROID-SYMBOL-GESTURES.md` §6.5. The equivalence is the **general rule with per-key exceptions** (2026-11-23,
verbatim):

> "long press와 swipe up은 일반적으로 동일하지만, 기호 키나, backspace 등 일부
> 키에서 동작이 달라지는 거야."

So the model is: default equivalence on the character keys, and a per-key
exception table — the 기호 mode key opens the page picker on both gestures
(KP10), backspace long-press is word-delete repeat (KP14, resolving KP17's
anticipated word-delete), and "등" leaves further exceptions open (the shift
key's capslock above is the earlier candidate). An exception is a recorded
per-key fact, not a new gesture vocabulary. *Implementation:* partial (#312,
2026-11-23) — the gesture layer is wired: `KeypadModel.gestureAction` (the
exception table), `isSwipeUp`/`returnedToOrigin` (KP5 gates), `KeypadView`'s
pointer state machine (swipe-up commits on release, long-press at the system
timeout, movement-vs-time separation), the per-event shift bit leaving the
one-shot untouched. The decided shift state machine is wired: shift's
gestures lock capslock, a tap while locked releases it. *Verified by:*
engine-android-e1 (`KeypadGestureTest`); engine-android-e2e (gesture round:
swipe-up=shift on digits/letters/jamo, the KP5 short-drift tap, long-press
equivalence, the KP16 hint promise in both modes, capslock lock/release).
*Refuted by:* none yet.

### KP8. Per-key swipe directions may vary, bounded by learnability (stated direction + constraint)

The maintainer's words (2026-11-22, verbatim):

> "한 키에 대해 swipe 방향에 따라 기능을 다양하게 할 생각은 있지만, 이것도 너무
> 복잡하면 사람이 기억하고 쓸 수 없더라."

Stated direction with a guardrail: a key **may** carry different functions per
swipe direction (up/down/left/right), but the scheme must stay **simple enough to
remember and use**. Complexity that defeats memory is a failure, not a feature
(ISO 25010 learnability / appropriateness recognizability). The extreme to avoid
is Unexpected Keyboard's 16-direction + circle/roundtrip gesture set — capable
but a power-user memorisation burden. The way to have several directions without
the burden is **recognition over recall**: visible per-direction hints (KP3), a
consistent mapping across keys (e.g. up = alternate everywhere), and a small cap
on directions per key. How many directions, which functions, and the hint design
are open mechanism; the constraint is that a person can use it without
memorising a table. *Implementation:* none. *Refuted by:* none yet.

### KP9. Positional consistency across modes; symbol-page functional keys (stated direction)

The maintainer's words (2026-11-22, verbatim):

> "Tier2 버튼의 위치가 어색하고, 기호 입력 창에 스페이스가 있어야 하는 지 의문임.
> 백스페이스는 필요할 것 같은데, 엔터, 스페이스는 삭제하고, 남은 공간에 원래 모드로
> (이걸 한/영이라고 표시해도 헷갈리지 않을 것 같고), Tier2 버튼이 다른 모드와
> 동일하게 들어가고, 스페이스바 위치에 방향키가 있는 게 더 자연스러울 거 같아.
> 모드와 상관없이 같은 키는 같은 위치에 있는 게 실수가 적어."
> "Tier2도 10개 키를 한 줄에 배치해서 줄 수를 맞추는 게 좋겠다."

Two things:

- **General principle — positional consistency:** regardless of mode, the *same*
  key sits in the *same* position, because that reduces mis-taps. Shared
  functional keys (backspace, the mode-switch / return key) keep their places
  across Hangul / English / symbol modes; a mode-specific slot may be repurposed
  (the space-bar slot becomes arrows in symbol mode).
- **Symbol-page functional layout:** drop **space and enter** (a symbol page
  needs neither), keep **backspace**; a **return-to-original-mode** key labelled
  **한/영** (not confusing) and the **Tier 2** button take the mode-key positions
  used in the other modes; **arrows go in the space-bar slot**. The Tier 2 button
  leaves its awkward inline spot on the symbol row. **Tier 2 uses 10 keys per
  row** to match the symbol page's row structure — done by **keeping the original
  8-key category groups and moving 2 symbols from the bottom row up into each**
  (2026-11-22, verbatim: "기존에 8개로 묶은 이유가 있을텐데, 맨 아래줄에 있는 기호
  2개씩을 각 줄로 옮기는 방식이 더 깔끔해."), not by reflowing the categories.

Tier 2 carries **no editing keys** (2026-11-22, verbatim: "tier2에는 편집키가
필요없어."): it is a symbol picker, so the navigation cluster, arrows and
backspace are absent — correction happens in the text mode. Its bottom row is
just the mode-return keys (`한/영`, `기호 1`), in the same slots as Tier 1.

A layout that follows (bottom row mirrors the text modes' `[한/영][기호]…`):
`[한/영] [Tier 2] [←] [↑] [↓] [→]`, backspace on the navigation row. The exact
geometry is provisional; the binding rules are positional consistency and the
space/enter removal. *Implementation:* partial (#299) — no space/enter on the
page, arrows in the space slot, 한/영 returns to the original mode (tap-verified
on the AVD): `docs/DESIGN-ANDROID-KEYPAD.md` §4; the Tier 2 slot is #312.
*Refuted by:* none yet.

### KP10. Symbol selection by swipe/long-press preferred over a Tier 2 button; extension split out (stated direction)

The maintainer's words (2026-11-22, verbatim):

> "심볼 키에 대한 swipe 동작이나 longpress로 어떤 기호를 입력할지 선택하는 게 tier2
> 버튼을 두는 것보다 나아 보인다. 일단 이렇게만 정리해 두고 이 기능을 확장하는 건
> 별도 이슈로 만들자."

Clarification (2026-11-23, verbatim) — what "심볼 키" meant, and the mechanism:

> "기호 모드 키를 swipe up 하면 기존에 tier 2라고 설계했던 layout을 포함해서 다양한
> 심볼 입력을 할 수 있게 하자고 한 거였어."
> "기호 모드 키를 swipe up 했을 때는 일반적으로 많이 제공하는 이모지, 확장 기호,
> 수식 기호 페이지를 고를 수 있게 하고, 그걸 고르면 실제 기호 선택 창이 뜨는 방식으로
> 구현하고 싶은 거야."

So the key is the **기호 (symbol) mode key**, not the symbol-character keys.
Swipe-up on it opens a **page picker** — the commonly provided pages: **emoji,
extended symbols, math symbols** — and picking one opens that symbol page. The
designed Tier 2 panel (KP6/KP9, `docs/ANDROID-KEYPAD-MOCKUP.md`) is **content
reached this way, not a deprioritised alternative**; what the gesture replaces
is the Tier 2 *button*. Positional consistency (KP9) holds: the 기호 key keeps
its mode-key slot in every mode; tap = Tier 1, swipe-up = the picker.

**Drift record.** The 2026-11-22 reading of the quote above — "Tier 2 symbols
become gesture variants of the Tier 1 symbol keys" — was agent paraphrase, not
the maintainer's meaning. It propagated into the #312 issue body, the mockup's
KP10 update paragraph and this section, and was built on (2026-11-23) before
the correction; that implementation was removed. The wiki session
`2026-11-23-312-symbol-variants` records the drift and its correction.

Symbol-screen navigation — decided (2026-11-23, verbatim):

> "기호 화면에서 swipe-up / down으로 다음 기호 조합으로 이동하게 하자. swipe left
> 는 backspace 동작 유지."

The lists' lifecycle — direction (2026-11-23, verbatim):

> "심볼 목록은 일단 구현해 보고 사용성을 평가하면서 개선해보자."
> "다른 ime가 제공하는 심볼 목록도 참조해 보자"

So the symbol lists ship PROVISIONALLY, are evaluated in use, and improved;
other IMEs' lists are a reference (measured in
`docs/ANDROID-KOREAN-IME-SURVEY.md` §6). A provisional list is data marked as
such in its own `source`, not a ruling — the checker pins structure and the
ruled base, never the unruled assignment.

So on the symbol screen, **swipe-up / swipe-down move to the next / previous
symbol set**, and KP14's swipe-left delete is unchanged there. Reading
(recorded, flag for correction): "기호 조합" = the symbol PAGES of the picker
model (Tier 1 ↔ 확장 기호 ↔ …, wrapping over the pages that have data) — the
gesture cycles sets without opening the picker; the 기호 mode key's own
gesture still opens the picker (above). Long-press on a symbol key follows
the KP7 equivalence (next set). If "기호 조합" meant the row-groups WITHIN a
page, the mechanism is the same shape over a different list — the ruling's
words are recorded either way.

Picker presentation — decided (2026-11-23, verbatim):

> "페이지 선택은 기호 키 위에 팝업하자."

So the picker is a **popup above the 기호 key**. The page inventories are to be
settled with reference to `https://symbl.cc/kr/collections/` (maintainer,
2026-11-23: "symbl.cc/kr/collections/ 를 참조해서 어떤 기호를 제공하면 좋을지
정해보자"); the grounded proposal and its register finding are in
`docs/DESIGN-ANDROID-SYMBOL-GESTURES.md`.

**Scope ruling:** #298 records the direction only; **extending the feature is a
separate issue, #312** (`[android] extend symbol selection via swipe/long-press on
symbol keys`). The gesture wiring, the page picker and the symbol pages are
#312's work; the pages' data home is KP11's app-read symbol data file, with the
engine uninvolved. *Implementation:* partial (#312, 2026-11-23) — the 기호
mode-key gesture opens a non-focusable popup above the key; the extended page
ships the designed Tier 2 panel as app-read data (`keypad/symbols-extended.json`);
the 기호 slot is restored on the Tier 1 screen (KP9); page navigation and the
KP9 returns are device-verified. The decided symbol-screen navigation is
wired: swipe-up/down on a symbol key cycle the symbol sets (the recorded
reading of "기호 조합"), swipe-left stays KP14 backspace. The four symbol
pages ship PROVISIONALLY under the 2026-11-23 direction above: 확장 기호
(the ruled 40 base + 20 additions, 6×10), 수식 기호 (40), 이모지 (curated 40),
카모지 (curated 30, a full-width list) — picker data-driven, usability
evaluation is the next step; selection criteria proposed in the design doc. The
off-target variant-mapping implementation was removed (drift record above);
design: `docs/DESIGN-ANDROID-SYMBOL-GESTURES.md`. *Verified by:*
keypad-symbol-data; engine-android-e1; engine-android-e2e (picker round).
*Refuted by:* none yet.

### KP11. Symbol screen data home — app-read data file, engine uninvolved (DECIDED)

The maintainer's ruling (2026-11-22, verbatim):

> "앱이 데이터 파일로 그리기. 엔진은 관여 안함."

**Decided:** the symbol screen is drawn by the **Android app from a data file**;
the composition **engine is not involved**. This is option **B2** of
`docs/DESIGN-ANDROID-SYMBOLS.md` — a separate symbol inventory, read by the
frontend, not a third per-key row (A) and not an engine-loaded layout (B3). It
settles #298's core question: **no engine or composition-schema change** for the
symbol screen. The symbol list is still *data* (honouring "layout behaviour is
data"), just data the app reads rather than the engine.

Consequences: the engine's Hangul/Latin composition is untouched; the symbol
screen does not appear in the engine's layout/settings list (no visibility
contract needed, unlike B3); the data file's format and validation are a
frontend data contract, settled at implementation. The gesture-variant mapping
(KP10) is #312. *Implementation:* #297 (data + contract) and #299 (UI wiring:
the app draws the page, flushes the pending word, then commits the symbol
directly — `docs/DESIGN-ANDROID-KEYPAD.md` §1). *Refuted by:* a future need to
share the symbol screen across frontends would reopen the data home (move
toward B3).

### KP12. The soft keypad auto-shows only without a physical keyboard (DECIDED)

The maintainer's words (2026-11-22, verbatim):

> "이 UI는 물리 키보드가 없을 때만 자동으로 뜨는 거야."

Observable outcome: the soft key grid appears **automatically only when no
physical keyboard is attached**. With a physical keyboard present and exposed,
the input view stays the strip alone — the hardware path is the product there,
and a key grid over it is noise. The strip itself must remain in every case:
it is the IME window hardware key events arrive through (the B1 fact tier E2
measures, `docs/DESIGN-FRONTEND.md` Part B §3); hiding the whole input view
would break the hardware path this requirement protects.

Mechanism (implementation, not part of the requirement): the platform's own
`Configuration.keyboard` / `hardKeyboardHidden` answer presence, and the
platform's standard user opt-in `show_ime_with_hard_keyboard` is an EXPLICIT
request for the soft keyboard, not an automatic appearance — it is honoured as
the exception it is. *Implementation:* `KeypadVisibility` (decision table),
service wiring in `onCreateInputView` / `onConfigurationChanged`
(`docs/DESIGN-ANDROID-KEYPAD.md` §8). *Verified by:* tier E1
`KeypadModelTest` (decision table), tier E2 (BOTH paths measured on the AVD,
which reports a QWERTY keyboard exposed: opt-in 0 hides the grid with the
strip staying, opt-in 1 shows it; the maintainer's phone confirmed auto-show
on a NOKEYS device).

### KP13. The decided keypad UI is the mockup picture (DECIDED)

The maintainer's words (2026-11-22, verbatim):

> "T3-1에서 정한 UI가 아닌데?"
> "/home/scoby/work/hunmin/docs/android-keypad-mockup.html 로 정했잖아?"
> "왜 그 mockup 대로 구현하지 않았지?"

**Decided:** the soft keypad's UI is `docs/android-keypad-mockup.html` AS
DRAWN — the 두벌식 and QWERTY text screens (10-key number row with the shifted-
symbol corner hints, 10/9/7 letter rows, the shifted-jamo sublabels, one ⇧ with
the ⇪ hint, ⌫, and the bottom row `[한/영] [기호] [space] ,<?> .<"> [⏎]`, amended by KP15 to comma-left-of-space), the
symbol page, and the picture's palette and proportions. The document's own
"provisional / not a ruling" header predates this ruling and is superseded by
it; the header is kept as the record of what was believed when the first
implementation deviated (a generic data-driven grid with extension cells —
overturned, recorded in `docs/DESIGN-ANDROID-KEYPAD.md`).

Scope notes, so the picture and the later rulings read together:

- The Hangul screen is 두벌식 and the English screen is QWERTY — the Track 3
  goal layouts (#285: "두벌식 형태를 채용"). Keycap LABELS still come from the
  layout data; the GEOMETRY is the picture's, not a generic physical-position
  grid. A layout whose keys fall outside the picture's cells (sin3-p2's
  punctuation keys) is not fully touch-reachable through this geometry — a
  recorded consequence, and whether the keypad offers other layouts is open.
- The corner hints are drawn as the picture draws them. The GESTURES they
  advertise (long-press / swipe-up, KP5/KP7) remain #312; the shifted-jamo
  sublabels and digit hints are reachable today through the one-shot shift.
- The symbol page's Tier 2 button in the picture is superseded by KP10/#312
  (gesture variants instead of a Tier 2 page); the shipped `symbols.json`
  omits that slot, and the bottom row reads `[한/영] [←] [↑] [↓] [→]`.
- The picture draws a light palette; night-mode adaptation is not drawn and
  stays open.

*Implementation:* `KeypadModel.textRows` (the picture's geometry),
`KeypadView` (the picture's palette/proportions/hints) —
`docs/DESIGN-ANDROID-KEYPAD.md`. *Verified by:* engine-android-e1
(`KeypadModelTest`, `KeypadTouchGoldenTest`), engine-android-e2e (touch round).

### KP14. Long swipe-left anywhere is backspace, with a configurable delete unit (REQUESTED)

The maintainer's words (2026-11-22, verbatim):

> "기능 하나를 추가했으면 하는 게, 어느 위치에서든 swipe-left를 (길게) 하면
> backspace로 동작하면 좋겠다. 이 기능은 설정가능하게 해서, key단위, 음절단위,
> 단어단위, 전체 삭제로 설정할 수 있어도 좋겠다."

Observable outcome:

- A **long swipe-left starting at any keycap** deletes text instead of typing
  that key. The underlying tap must not also fire (the gesture replaces it).
- The delete unit is **configurable**: 키(key) / 음절(syllable) / 단어(word) /
  전체(all). A short leftward drift is still a tap — KP5's accidental-gesture
  protection applies to this gesture too.

Mechanism (implementation, provisional where noted): the gesture decision is a
pure function (`KeypadModel.isSwipeLeftDelete` — leftward distance over a
threshold, horizontally dominant); the threshold is provisional. Delete units:
KEY is the backspace key's own path; SYLLABLE removes the last syllable of the
composing display (jamo by jamo, stopping when the syllable is gone — measured,
not guessed); WORD drops the buffered word when composing, else sends Ctrl+DEL
to the app; ALL clears the composition and sends Ctrl+A then DEL as key events
(no surrounding-text read, I9). The default unit is KEY (the
least destructive) — provisional, the maintainer may choose another. The
setting lives in the settings window's 키패드 section.

Also recorded (maintainer, 2026-11-22, verbatim): "long-press도 swipe-up도
동작하지 않아." — measured fact: those gestures are #312's scope and are not
wired; KP13 draws their hints. This entry does not pull #312 forward; it records
the observation so the gap between the drawn hints and the wired gestures is
visible.

The space bar is an exception — decided (2026-11-26, verbatim):

> "발견 2 - 커서 이동으로 수정하자."

the usability evaluation's input, not "any key" without exception: when a left
swipe on the **space bar** was measured deleting text (`dx ≈ -161`, twice in one
session), the maintainer ruled it to **move the cursor** instead. So
`KeypadModel.swipeLeftAction` gives `CURSOR_LEFT` on space and `DELETE` on every
other key; the cursor move is a `KEYCODE_DPAD_LEFT` key event through the same
path (the composing word lands at the boundary first, then the client moves).
Swipe-left on a non-space key keeps KP14's delete, and the delete unit setting
still governs only the delete (the cursor step is one, not a unit).

Backspace long-press — the original request, with its reasoning (2026-11-22,
verbatim, from the T3-3 session; tracked in the #312 comment of 2026-11-22):

> "long press는 별도 task로 진행한다고 했으니, 그 task에 이 내용 추가해 줘."
> "뭐냐면, backspace를 길게 누르면 적당한 시간간격으로 단어 단위로 삭제를 해주면
> 좋겠어. 많은 글자를 지우기 위해 반복해서 누르는 게 쉬운 일이 아니거든? 그래서
> 다른 ime는 그런 기능을 제공할 거야."

The stated reason: **erasing many characters by repeated tapping is hard on a
soft keyboard**, so the hold should delete word-by-word at a reasonable
interval. The prior-art premise ("다른 ime는 그런 기능을 제공할 거야") was
checked 2026-11-23: the surveyed open-source IMEs repeat CHARACTER deletion,
not word — the finding and its sources are in
`docs/ANDROID-KOREAN-IME-SURVEY.md` §Backspace long-press repeat; word-unit
repeat is hunmin's differentiating choice, closed-source behavior unverified.

Confirmed and sharpened (2026-11-23, verbatim):

> "swipe-left 는 backspace로 사용할 거고, backspace에서 long press는 단어 삭제야."

So swipe-left as backspace is reconfirmed (this entry), and **long-press on
the backspace key deletes a word** — the WORD unit path above (drop the
buffered word when composing, else Ctrl+DEL). This is a named exception to
KP7's general long-press = swipe-up equivalence: backspace is a function key
with its own gesture meaning, not a shifted character key. Whether the
swipe-left unit setting also governs this gesture is not stated; the ruling
names 단어 삭제, so WORD is the recorded behavior.

Repeat while held (2026-11-23, verbatim):

> "backspace에서 long-press는 단어 삭제인데, 0.2초 정도 간격으로 단어 삭제를
> 반복하면 될 것 같아."

So the hold **repeats the WORD deletion at roughly 0.2 s intervals** until
release, each tick through the same WORD path — the soft surface's answer to
the stated reason above (repeat tapping is hard), consistent with KP17's
opposite-UX rationale. The interval is the maintainer's estimate ("정도",
"같아"): a provisional tuning constant, not a measured optimum.

*Implementation:* `KeypadModel` (gesture decision, `DeleteUnit`), `KeypadView`
(touch handling), `HunminInputMethodService` (delete units, setting),
`OverlayActivity` (키패드 section) — `docs/DESIGN-ANDROID-KEYPAD.md`.
Backspace long-press repeat wired 2026-11-23 (#312): `KeypadView`'s word-repeat
timer (`WORD_REPEAT_INTERVAL_MS`) into `HunminInputMethodService#deleteByUnit`
(WORD, the ruling's unit, not the swipe-left setting's). *Verified by:*
engine-android-e1 (decision table, unit vocabulary, gesture table + interval),
engine-android-e2e (swipe on the device, per-unit deletion; the long-press
repeat round pending).

### KP15. Bottom row amended: comma left of space (DECIDED)

The maintainer's words (2026-11-22, verbatim):

> "스페이스 위치가 살짝 애매한데, ,를 스페이스 왼쪽으로 옮겨서, 스페이스가
> 좀더 오른손쪽으로 오는 게 좋겠어."

**Decided:** the text-mode bottom row reads
`[한/영] [기호] [,] [space] [.] [⏎]` — the comma moves to the space's LEFT, so
the space bar sits further toward the right hand. This amends the KP13 picture
(the mockup artefacts are updated to match; the picture and the ruling must not
drift). The period stays to the space's right; KP9's positional consistency
holds — the row is the same in Hangul and English modes.

*Implementation:* `KeypadModel.textRows` bottom row;
`docs/android-keypad-mockup.html` / `.md` amended. *Verified by:*
engine-android-e1 (`KeypadModelTest` row order), engine-android-e2e (taps).

### KP16. Shift on the frequent , . keys yields the hinted alternate — same result as the gesture (DECIDED)

The maintainer's bug report (2026-11-22, verbatim):

> "comma 위에 ?, period 위에 "를 적어서 시프트 입력을 해보려고 했는데,
> <>가 각각 입력되네?"

The ruling (2026-11-22, verbatim):

> "시프트를 사용해도 동일한 결과가 나와야지."

**Decided:** on the touch keypad, shift+`,` yields `?` and shift+`.` yields `"`
— the characters their drawn hints advertise, the SAME result the swipe-up
gesture will produce (KP7: swipe-up is a substitute for shift, so the alternate
is one character regardless of mechanism). The hint is a promise about the
key's alternate, not about the physical keyboard's shift row.

Measured cause of the defect: in a layout that does not key `,`/`.` (dubeolsik),
the shifted tap passed through to the app, whose US KeyCharacterMap resolves
Shift+, as `<` and Shift+. as `>`. The fix commits the hint character through
the symbol path (pending word flushed first), for the two frequent keys only,
in every mode and layout. Digits keep the engine/app path — their physical
shift already matches the hints (! @ # …). The hardware key path is untouched.

*Implementation:* `KeypadModel.shiftedFrequentAlternate`, `KeypadView` tap
dispatch — `docs/DESIGN-ANDROID-KEYPAD.md`. *Verified by:* engine-android-e1
(`KeypadModelTest`), engine-android-e2e (shift taps on the device).

KP16 display rule (maintainer, 2026-11-22, verbatim):

> "시프트가 입력되면 그 키가 ?"로 출력되게 하는 것도 좋은 방법이고."

While shift is armed, the frequent keycaps DISPLAY the alternate they will
type (`?` and `"`), the corner hint folded into the label — the same principle
as the jamo keycaps showing `ㅃ` while armed (endorsed the same day: "ㅂ위에
ㅃ이 출력되는 것도 좋은 방법인데 말이지"). Digits likewise show their symbol
(`! @ # …`) while armed. The display and the result are one promise.

Placement ruling (maintainer, 2026-11-22, verbatim): "현행 유지." — the
shifted-jamo sublabel stays at the mockup's bottom-left; a top-corner move
applied earlier the same day was reverted. The condition attached to the
display proposals ("글자가 겹치지만 않는다면 내가 제안한 방식을 적용해 봐")
is verified by measuring the keycap TextViews' bounds for overlap.

### KP17. The soft keyboard uses 두벌식 only (DECIDED)

The maintainer's words (2026-11-22, verbatim):

> "그게 왜 필요한데? 소프트 키보드는 두벌식만 쓸건데?"

**Decided:** the soft keypad's Hangul mode is 두벌식 — always, regardless of
the 한글 배열 setting. The setting governs the HARDWARE-keyboard session; the
keypad session (no physical keyboard, KP12) composes with dubeolsik, and the
English keypad with us-qwerty (the picture's QWERTY). This closes the
keypad↔layout-setting question: sin3-p2's punctuation keys being outside the
picture's cells is moot for touch, because touch is 두벌식.

The architectural ruling (maintainer, 2026-11-22, verbatim):

> "소프트 키보드와 물리 키보드 구현은 전혀 관계가 없어야 하는데..."

Mechanism: the soft keypad has its OWN engine pair (dubeolsik + us-qwerty,
fixed constants), built per editor alongside the hardware pair. Touch keys
dispatch to the touch pair; hardware keys keep the existing path and the
configured layouts. The two implementations share only the editor
(InputConnection) and the user's single mode indication (한/영 toggles both
pairs' language); neither reads the other's layout or state. KP12 visibility
is presentation only — no engine rebuild on surface change. The first draft
of this mechanism tied the layout to visibility and rebuilt the engine on
transition; that coupling is what the ruling rejected. The settings window
stores the hardware choice, inert for the soft surface.

*Implementation:* `KeypadModel.SOFT_HANGUL_LAYOUT` / `SOFT_LATIN_LAYOUT`,
the service's touch engine pair and touch dispatch —
`docs/DESIGN-ANDROID-KEYPAD.md`. *Verified by:* engine-android-e1 (constants,
touch golden), engine-android-e2e (the touch round composes 두벌식; the
hardware round keeps sin3-p2 — the surfaces are independent).

Rationale for the independence (maintainer, 2026-11-22, verbatim):

> "이 결정을 하는 이유는, 물리 키보드와 소프트 키보드의 UX가 전혀 다르기 때문이야.
> 물리 키보드는 swipe-up이 불가능하지만 반복 입력이 쉽고, 소프트 키보드는 그 반대.
> 이런 서로 다른 특성을 최대한 맞추어서 최적화해야 해."

The two surfaces have OPPOSITE UX characteristics — hardware: no gestures,
easy key repeat; soft: gestures available, repeat tapping hard. Each must be
optimized for its own characteristics, which is why one shared implementation
(the first draft's "touch is hardware" key path, and the visibility-tied layout
switch) is the wrong shape: it compromises both. Consequences already in train:
the soft surface gets gesture alternates (KP7/#312) and long-press word-delete
(#312, compensating hard repeat); the hardware surface keeps OS key repeat and
the configured layouts. Independence is the means; per-surface optimization is
the end.

### KP18. Kaomoji (카모지) input support (REQUESTED)

The maintainer's words (2026-11-23, verbatim):

> "https://snskeyboard.com/emoticon/ 같은 카모지도 지원하면 좋겠는데."

Stated direction: **kaomoji** — multi-character emoticon strings like the
reference site's — should also be inputtable. The reference collection was
extracted and measured (9,419 entries; a font-safety heuristic; a
classic-coverage gap): the findings, the comparable designs and the
recommendation are in `docs/DESIGN-ANDROID-SYMBOL-GESTURES.md` §6. The entry
mechanism is KP10's picker; the data home is KP11's app-read pattern. Kaomoji
are **strings, not single-character keys**, so the symbol data contract needs
a string-page kind — a frontend data-contract extension, no engine change.
*Implementation:* partial (#312, 2026-11-23) — a provisional curated page
(30: the classics the reference site lacks + font-safe members of its
9,419) ships as `keypad/kaomoji.json`, a scrollable full-width list with the
mode row fixed below (KP9); whole strings commit through the flush-then-
commit seam; E1 commit golden + E2E picker round verify. Device font
verification and the inventory's growth are the usability evaluation's work.
*Refuted by:* none yet.

### KP19. UI-originated 한/영 toggles do not launch the toast Activity (DECIDED)

Issue #352 measured the feedback path: `showModeToast()` starts
`OverlayActivity` with `FLAG_ACTIVITY_NEW_TASK`, taking focus from the editor
and rebinding the IME view; the keypad and the strip already display the mode,
so the toast there repeats what is on screen. The maintainer's constraint,
quoted in #352 before the issue was filed:

> "물리 키보드 사용 시에는 toast가 유용하니까 그때는 살려야 해."

The maintainer ruled A on 2026-11-29: suppress the toast for UI-originated
toggles — keypad 한/영, strip mode key, symbol-page return — and keep it for
the hardware key and the automatic judgement. This constrains the *origin* of
a toggle, not its effect: every path still flips both language slots and
refreshes the keypad and strip. Option C (an in-IME indicator on all paths)
stays an unruled alternative rather than a hidden fallback; option B (no toast
anywhere) conflicts with the quoted constraint.

*Implementation:* `ModeToggleOrigin` and the origin argument of
`HunminInputMethodService.toggleHangulEnglish` —
`frontends/android/app/src/main/java/org/hunmin/ime`. *Verified by:*
engine-android-e1 (origin-to-feedback table, JVM) and engine-android-e2e (the
shared rounds stay green). The environment-bound focus-rebind round is
`tools/android-toast-origin-check.sh`: an A/B on the AVD showed the pre-fix
keypad tap appending a resumed UI-trace session and starting `OverlayActivity`,
while the fixed APK did neither for the keypad or the strip. The same round on
the maintainer's USB phone (R5KL808WBPN, `HUNMIN_PRESERVE_DEVICE=1`) confirmed
it there: resumed sessions stayed at 3 across both UI taps, no `OverlayActivity`
start followed either, both keycap labels followed the mode, and keycode 218
started one `OverlayActivity` while switching back. *Refuted by:* none yet.

> **Numbering note.** These five requirements were written as KP18-KP22 and
> renumbered to KP20-KP24 when they were rebased onto a master that had
> already taken KP18 (kaomoji) and KP19 (the mode toast). The text is
> unchanged; only the ids moved.

### KP20. Every keycap carries an accessible name; the test identity is never announced (DECIDED)

Source: issue #296 — its scope is "Accessibility labels, haptic feedback, and
landscape conventions for the soft keyboard. Follows Android conventions; no
speculation beyond what the lane spec asks." The convention it names is the
platform contract, not a design choice:

- **A keycap's `contentDescription` is its accessible name** — what a screen
  reader announces for that node. The name must say what the key **does or
  types**: the label for a character, digit or symbol key; the action for a
  functional key (쉬프트, 지우기, 스페이스, 엔터, 한/영 전환, 기호, and the
  navigation keys), because a glyph such as `⇧` is not a name.
- **The device tier's tap identity must not be the announced string.** Before
  this requirement the keycap's `contentDescription` WAS the identity
  (`key:q`, `fn:shift`) so that uiautomator could select a key — measured on
  the AVD 2026-11-23 from the platform's own hierarchy, i.e. exactly what an
  assistive service receives. The identity now reaches the platform as the
  node's **view-id resource name** (`org.hunmin.ime:id/key:q`): uiautomator
  prints it as `resource-id`, and a screen reader never speaks it.
- **State is reported as state.** The one-shot shift is a modifier with an
  armed/disarmed state; the keycap reports it through the node's selected
  state (measured: `selected="true"` while armed) rather than by changing its
  name.
- Decorative texts on a keycap (the corner hint, the shifted-jamo sublabel) are
  marked not-important for accessibility: the keycap frame is the one announced
  node, and those texts are reused-information or #312 gesture affordances.

*Implementation:* `KeypadView.accessibleName`, the accessibility delegate that
sets the node's view-id resource name, the keypad strings in
`res/values/strings.xml`; `KeypadKey.testId` is the identity —
`docs/DESIGN-ANDROID-KEYPAD.md#§14 Accessibility names and the identity channel`.
*Verified by:* engine-android-e1 (`KeypadModelTest`: identities are machine
strings, never labels), engine-android-e2e (`tools/keycap-accessibility-check.py`
over the platform hierarchy: every keycap named, no name equal to an identity;
the armed shift reports its state; the strip's fallback checks unchanged).

### KP21. One keyboard-tap haptic per key press, gated by the platform's keypress-vibration switch (DECIDED)

Source: issue #296, same scope sentence ("haptic feedback … follows Android
conventions"). The convention is that **the user's keypress-vibration switch
decides**; the measured platform detail is what makes it a requirement on the
IME rather than a one-line call:

- **One `KEYBOARD_TAP` haptic per press**, fired when the key is pressed (not
  when a gesture completes), through
  `View.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)`. No sound
  effect: the platform key-click belongs to hardware keyboards and would
  double-click against the app's own.
- **The IME gates the call on the keyboard switch.** Measured 2026-11-23 on
  API 35: `performHapticFeedback` plays the effect with
  `keyboard_vibration_enabled=0` (the platform does not consult that switch for
  this path); Gboard, measured the same way, stops calling with that switch
  off. The public, deprecated `HAPTIC_FEEDBACK_ENABLED` *is* enforced by the
  platform, which records the attempt as `ignored_for_settings`.
- **What else the platform gates, measured 2026-11-30** (the arms the first
  round did not take, with the IME gate open in all of them): **Do Not Disturb
  does not mute a key press** (`dnd=on` → `finished`, 102 ms), and the global
  `Settings.System.VIBRATE_ON` **does** (`vibrate_on=0` → `ignored_for_settings`,
  0 ms). So the user's switches that reach this feature are three — the
  keyboard-vibration switch (ours to enforce), the deprecated touch-feedback
  switch and the global vibration switch (the platform's) — and DND is not one
  of them. That is the current behaviour, recorded rather than assumed; whether
  it is the *desired* behaviour is the maintainer's (a keyboard that buzzes in
  DND is what Android's own IMEs do here, but it is a choice).
- **Applicable at press time**, so a change in Settings takes effect without
  restarting the IME; the switch gates the vibration, not the input.

*Implementation:* `KeypadHaptics` (the pure decision),
`KeypadView.keypressHaptics` (reads the two settings), the ACTION_DOWN branch of
the keycap touch listener — `docs/DESIGN-ANDROID-KEYPAD.md#§15 Haptic feedback (KP21)`.
*Verified by:* engine-android-e1 (`KeypadModelTest`: the decision table),
engine-android-e2e (the platform's own vibration record, `dumpsys
vibrator_manager`: a `finished` `category=KEYBOARD` record per press with the
switch on, **no record at all** with it off, and the key still types).

### KP22. Landscape keeps the key grid within half the display, with rows that shrink but stay usable (DECIDED)

Source: issue #296, same scope sentence ("landscape conventions"). The
convention is that a soft keyboard must not consume the screen in landscape,
and this service has no platform fallback for it: `onEvaluateFullscreenMode()`
is deliberately `false` (`docs/ANDROID-IME-REVIEW.md` F9), which is correct for
a hardware-keyboard IME and leaves the soft keypad's height unmanaged.

- **Portrait is the mockup picture's 46 dp rows** (KP13) — unchanged.
- **Landscape rows shrink so the grid stays within half the display height**,
  with a floor of 30 dp: below that a row stops being a reliable touch target,
  and the target wins over the share on a screen too short for both (recorded,
  not hidden). The half-display bound and the 30 dp floor are **provisional**
  measurements, not rulings: the maintainer has not chosen a landscape
  geometry, and this is the smallest change that stops the grid eating the
  editor.
- The rule is a pure function of the orientation and the reported screen
  height, so a rotation is a re-layout and nothing else; the key grid's
  accessible names and touch behaviour are identical at the smaller row height.

*Implementation:* `KeypadGeometry.rowHeightDp`, `KeypadView.rowView`,
`HunminInputMethodService.onConfigurationChanged` —
`docs/DESIGN-ANDROID-KEYPAD.md#§16 Landscape (KP22)`. *Verified by:*
engine-android-e1 (`KeypadModelTest`: the bound, the floor, portrait unchanged),
engine-android-e2e (`tools/keypad-geometry-check.py` on a real rotation: the
grid's share of the display, rows strictly shorter than portrait, accessible
names intact, and a tap still types).

### KP23. Landscape on a tablet-class display splits into two halves around a centre gap, and the centre keys are distributed (REQUESTED)

The maintainer's words (2026-11-23, verbatim):

> "landscape mode에서는 한가지 기능이 더 필요해. 가운데에 공간을 두는 기능.
> 매우 큰 장치에서는 엄지 손가락 이동이 힘들어서 양쪽으로 키를 분리하는 게 좋아.
> 일반적인 분할 키보드 방식을 찾아보자.
> 한국인과 미국인이 선호하는 분할 키보드 방식도 달라서, 가운데 있는 키는 양쪽에
> 분산되어 있는 게 더 효율적이야."

Stated requirements, in the maintainer's order:

1. **Landscape only**, and a feature in addition to KP22's row geometry, not a
   replacement for it.
2. **A space in the middle**: the two halves are separated by a centre gap.
3. **For very large devices**, because the thumb cannot travel that far: the
   trigger is "very large", not "any landscape".
4. **Find the conventional split-keyboard way** before inventing one — a survey
   obligation, recorded in `docs/DESIGN-ANDROID-KEYPAD.md` §17.
5. **Korean and American users prefer different split arrangements, so the keys
   in the middle are distributed on both sides** rather than owned by one. This
   is the requirement that decides the row rule below; it is not a preference
   the implementation may drop.

**Decided (the conventions plus the measurements that pin them):**

- **Trigger — the platform's own tablet class.** The grid splits in landscape
  when the display's SHORT side is ≥ 600 dp (Android's `sw600dp` breakpoint),
  not when the width exceeds some number: a phone in landscape is 914×411 dp
  and must not split, a tablet is 975×610 dp and must. Measured 2026-11-26, and
  the measurement corrected the first draft: a *width* threshold of 600 dp would
  have split every phone in landscape. The same measurement found that Gboard
  on this AVD draws ONE keyboard across a 975 dp landscape display (no split),
  so a vendor cannot be copied as a threshold — the platform's tablet class is
  the reproducible rule.
- **Centre gap — 15 % of the width, 48–180 dp.** A 975 dp display gets ~146 dp,
  which leaves two ~414 dp halves — about a portrait phone's width, i.e. the
  reach the picture's geometry was drawn for. PROVISIONAL: the percentage and
  both bounds are measured against the AVD, not ruled.
- **The two halves are equal width, and the gap is centred.** Each half divides
  its own width (5 keys vs 4 keys in a half therefore differ in key width):
  two thumb keyboards, not one grid with a hole.
- **The centre keys are distributed** (requirement 5, stated as rules):
  an even row halves (10 → 5/5); an odd row's middle key alternates sides by row
  — `g` (row 2) → left, `b` (row 3) → right, the comma (row 4) → left; and the
  **space bar is drawn on both sides**, because it is the centre key and both
  thumbs need one. WHICH side starts the alternation is PROVISIONAL.
- The centre-gap display and the second space bar are announced the same way as
  everything else (KP20): each keycap keeps its name, and the two space bars
  announce `스페이스` — the visual fact of a split keyboard, not a defect.

The split's own palm margin is **not** a split property: the maintainer
reported the edge contact as general and it became its own requirement, KP24
(below). KP23 only says the margin applies to the half, not to the pair.

*Implementation:* `KeypadGeometry.shouldSplit` / `splitGapDp`, `KeypadSplit`
(the row rule), `KeypadView.gridGeometry` / `rowView` —
`docs/DESIGN-ANDROID-KEYPAD.md#§17 The landscape split (KP23)`. *Verified by:*
engine-android-e1 (`KeypadModelTest`: the trigger table, the gap and margin
bounds, the alternating middle key, the two space bars, no key lost or
duplicated, the symbol page under the same rule), engine-android-e2e
(`tools/keypad-split-check.py` on a real 975×610 dp display: 5 split rows, a
396 px centre gap, `g|h` and `c|v` boundaries, two space bars, both typing; and
on the phone's own landscape: no gap, one space bar).

### KP24. The palm margin at the display edge is a user setting, in every layout and orientation (DECIDED)

The maintainer's reports, verbatim (2026-11-23), in the order they were given:

> "the ui has too little gap on the edge. so that edge keys tends to be
> unintentionally pressed with my palm touching there."

> "it does in every layout."

> "not just a problem of split keyboard."

> "24dp는 너무 커. 왜 그 기준으로 정한 건데?"

> "2%만 되어도 충분히 큰 것 같고, 설정할 수 있게 만들면 다양하게 실험해 보고
> 최적을 찾을 수 있을 거야."

**Decided:** the display edge is treated as a palm rest **everywhere the keypad is
drawn** — Hangul text page, English text page, symbol page, portrait and
landscape, split and unsplit — and **the size is the person's setting**, not a
constant this implementation picks.

- **The setting:** a percentage of the display width, chosen in the settings
  window's 키패드 section ("가장자리 여백"): 여백 없음, 1 %, 2 %, 3 %, 5 %, 8 %.
  Default **2 %** (the maintainer's "2%만 되어도 충분히 큰 것 같고"). Stored in
  `hunmin.xml` as `keypad_edge_margin`; the keypad re-lays out on the press, so
  the effect is visible with the window still over it.
- **The rule is only the percentage:** `edgeInsetDp(percent, width)` = `width ×
  percent / 100`, no floor, no cap and **no device-class branch**. Two earlier
  versions had one — 24 dp for everyone, then 10 dp on a phone and 6 % on a
  tablet. Both were this implementation guessing a hand; the maintainer rejected
  both times ("24dp는 너무 커", then "2%만 되어도 충분히 큰 것 같고"), and the
  third answer is the one that does not guess: give the number a home in the UI
  and measure each choice on the device.
- **0 % is a legal choice** and restores the picture's edge-to-edge grid (KP13)
  exactly, which is what makes the comparison the maintainer wants possible.
- **The picture's edge-to-edge default is amended** (KP13). So is its type scale:
  a margin narrows the keys (at 2 % of a 411 dp phone the 10-across row goes
  36.2 → 34.1 dp), and with fixed 19/10/9 sp the label and corner hint
  overlapped at 8 % (measured). The label/hint/sublabel sizes now derive from the
  page's narrowest regular key, and a sublabelled key lifts its main label — the
  maintainer's condition is what governs: "글자가 겹치지만 않는다면" (KP16).

Measured on the AVD 2026-11-26 (density 2.625, so 2 % of a 411 dp phone is 8 dp
= 21 px of glass, 27 px to the key box): portrait text page 27 px, symbol page
27 px, tablet split 2 % of 975 dp = 51 px, phone landscape 2 % of 914 dp plus the
platform's 134 px cutout inset on the left. Choosing **8 % in the window** was
measured end to end: the store holds `keypad_edge_margin=8`, the grid's margin
tripled to ≥ 60 px, and the overlap guard still passes.

*Implementation:* `EdgeMargin` (the choices and the default),
`KeypadGeometry.edgeInsetDp`, `KeypadView.setEdgeMargin` / `gridGeometry` /
`rowView` / `narrowestKeyDp`, `HunminPrefs.KEYPAD_EDGE_MARGIN`, the service's
`readEdgeMargin` and `ImeSettings.onEdgeMarginChosen`, `OverlayActivity`'s
키패드 section — `docs/DESIGN-ANDROID-KEYPAD.md#§16 Landscape (KP22)` (the width
cost per percentage) and `#§17 The landscape split (KP23)`. *Verified by:*
engine-android-e1 (`KeypadModelTest`: the choices round-trip, the percentage
arithmetic per choice, and the key-width cost table), engine-android-e2e
(`tools/keypad-split-check.py` with `--display-width-px` / `--min-edge-inset-px`
on the text page in portrait, the symbol page, the phone's landscape and the
tablet split at the default; then the settings window's 가장자리 여백 list, the
8 % choice, the store's value and the widened margin re-measured).

### KP25. Input cost: strokes over the minimum the final text needed, and the cause of every extra stroke (DECIDED)

The maintainer's quality target (2026-12-01, verbatim):

> "최종 문장을 만들기 위해 내가 입력해야 했던 최소한의 스트로크와 비교해서 얼마나
> 더 많은 스트로크를 했는지를 비교해 봐야 해. 특히 입력 중에 삭제를 하고 재 입력한
> 경우에, 특정 키 입력이 들어가지 않는 경우나, 엉뚱한 키가 눌린 경우들이 있는데, 그
> 현상이 왜 발생했는지 로그로 확인할 수 있어야 제대로 된 평가를 할 수 있을 거야.
> 일단은 이상적인 입력횟수 대비 10%까지 더 입력하는 것은 쓸만한 수준인 것으로
> 판단할 게. 점점 이 수치를 개선해 가는 게 우리의 목표가 되어야 해. 이건 T2에서도
> 동일하게 품질 목표로 삼아도 될 것 같아."

**Decided:** typing cost is a measured quantity with a reported cause, not an
impression:

- **The metric.** `overhead = (actual strokes − ideal strokes) / ideal strokes`.
  *Ideal* is the minimum keystrokes the FINAL text needs on the layout in force:
  jamo expanded through the engine's own compose rules (ㅙ = ㅗ+ㅐ, ᆹ = ㅂ+ㅅ),
  one per literal, one per space, one per Hangul↔Latin switch. *Actual* is the
  strokes the trace recorded (every keycap press plus every gesture that typed).
- **The target: 10 % is the usable line** ("10%까지 더 입력하는 것은 쓸만한
  수준"). It is a threshold for judging a session, and the trend is the goal —
  the number is expected to come down, not to sit at 10 %.
- **Every extra stroke is attributed.** The four causes the maintainer named,
  each its own count and its own log evidence:
  | cause | how it is visible |
  |---|---|
  | correction (delete + retype) | the engine's DEL event (`char: "\x08"`) |
  | dropped input ("특정 키 입력이 들어가지 않는") | a keycap press in `ui.trace` with no engine event answering it |
  | wrong key ("엉뚱한 키가 눌린") | an engine event whose key is not the next one the text needed; the expected and the produced key are both printed |
  | extra gesture/symbol strokes | the `ui.trace` gesture and symbol records |
- **The log must be able to answer "why".** That is a requirement on the trace,
  not on the person: a press that never reaches the adapter must leave a record
  (the `ui: tap` line, added for this requirement — before it a dropped press was
  indistinguishable from a press that never happened), and the engine's answer
  must carry the key, the commit and the preedit (`e3.trace`, already the case).
- **The ideal is verified, never asserted.** The derived key stream is replayed
  through `hunmin-sim`; if the replay does not reproduce the text, the tool
  refuses to print a ratio rather than divide by a wrong denominator
  (`docs/CODE_RULES.md`).
- **T2 shares the target.** The same definition and the same 10 % line govern
  Track 2's design proposals (the maintainer: "이건 T2에서도 동일하게 품질 목표로
  삼아도 될 것 같아"), recorded as a pointer in `docs/MILESTONES.md` §Track 2
  rather than a second copy of the text here.

*Implementation:* `tools/input-cost.py` (the evaluator and its `--selfcheck`),
`UiTraceRecorder.tap` + `KeypadView.tap` (the press record) —
`docs/INPUT-COST.md` is the procedure (how to record, pull and score a session).
*Verified by:* `input-cost-selfcheck` (the classifier on synthetic logs: a match,
a correction, one wrong key without a cascade, dropped input, and shift/mode taps
counted as strokes with no engine answer), and the trace fields the device tier
already exercises (`engine-android-e2e`).

### KP26. Every press records WHERE in the keycap it landed, so hit-area errors are measurable (DECIDED)

The maintainer's requirement (2026-12-01, verbatim):

> "키보드 영역 내에 터치가 있었을 때, 그 좌표도 기록을 하니? 애매하게 키 사이가
> 눌리거나, 다른 키와의 경계를 누르는 경우를 측정해 봐야 할 것 같아. 이 측정이
> 중요한 게, 그런 식의 오타가 많다면, 그에 맞춰서 키 크기를 변경하거나, 혹은 키는
> 그대로 두고 인식하는 영역을 조정하거나 하는 게 유용할 것 같거든?"

Check performed before this requirement was written: the trace carried no usable
position. `ui: gesture` held `dx`/`dy` — displacement *from* the down point, which
is 0 for a tap — and `ui: tap` held the key identity only. A press on the seam
between two keys and a press in the centre of one were therefore identical in the
log, and the "ambiguous press" class the maintainer wants measured could not be
counted at all.

**Decided:** every press records its point **in the keycap's own coordinate
system together with the keycap's size**, so the data survives a density or
geometry change:

```
{"ui": "touch", "page": "TEXT", "key": "q", "kind": "CHARACTER",
 "x": 51.0, "y": 60.0, "w": 102, "h": 121}
```

- Logged on ACTION_DOWN, before any gesture decision, so a press that becomes a
  swipe or that is declined still carries its point.
- The point is raw pixels *and* `w`/`h` are logged with it: the reader normalises
  (`x/w`, `y/h`), so a keycap resized tomorrow does not move yesterday's points.
- `tools/touch-geometry.py` turns the records into what the question needs: per
  key, the press count, the **centroid** (where the person aims), the **spread**
  (how consistently) and the **near-edge share** (how often the press was one
  rounding error from a neighbour). Its `--selfcheck` is ctest
  `touch-geometry-selfcheck`, and it refuses to report from zero records rather
  than printing an empty table that reads as "every key is centred".
- What this does **not** decide, and does not implement: changing key sizes or
  shifting hit areas from the measured centroids. That is a design proposal with
  its own gate — `docs/PLAN-0.5.md` row `P05-KEY-GEOM`, where the idea, the
  evidence it needs and the per-user/per-device question are recorded.

*Implementation:* `UiTraceRecorder.touch` + `KeypadView`'s ACTION_DOWN branch,
`tools/touch-geometry.py` — procedure and analysis in `docs/TOUCH-GEOMETRY.md`.
*Verified by:* `touch-geometry-selfcheck` (centred, off-centre, edge-heavy
distributions and the filters), and a measured capture on the AVD (three taps →
`x/y/w/h` per key).

### KP27. One self-sufficient record per press, so natural usage can be evaluated without prompts (DECIDED)

The maintainer's instruction (2026-12-04, verbatim):

> "나한테 뭐라고 쓰라고 하지 마. 그거 안 할 거야. 그 방식으로 평가하는 건 실제
> 내가 사용하는 패턴과 다를 확률이 너무 커."

and its direction:

> "어찌 되었든, 너는 내가 실 생활에서 쓰면서 경험한 입력을 해석해 낼 수 있어야
> 하고 … 가능하면 앱이 기록을 바탕으로 자동으로 개선할 수 있게 발전해야 해.
> 그 방향으로 가기 위한 로깅을 허용한 거니까, 로그에 부족한 것이 있으면 수정하게
> 해 줄거야."

So the evaluation must read **what the person actually typed**, and the prompt
sheet proposed for #367 is withdrawn by this requirement.

**Decided:** the log carries one `ui: press` line per press, written *after* the
outcome is known, and it is self-sufficient:

```json
{"ui": "press", "page": "TEXT", "key": "q", "kind": "CHARACTER",
 "x": 51.0, "y": 60.0, "w": 102, "h": 121,
 "outcome": "engine", "consumed": true, "commit": "", "preedit": "ㅂ"}
```

- **`outcome`** — `engine` (the touch engine took it; `consumed`/`commit`/
  `preedit` are its answer), `forwarded` (declined or secure editor: the key went
  to the app), `none` (no input connection or no engine), `ui` (a UI action with
  no key event). This is what the first real session could not answer: 1,142
  presses should have reached the adapter, 1,035 did, and the 107 difference was
  unattributable.
- **The point** (`x`/`y` in the keycap, `w`/`h` its size) rides the same line, so
  the geometry analysis and the cost analysis read one record each.
- **The `meta` line carries the session and the configuration** — a session id,
  the surface, the edge-margin percent and whether the grid is split, and the
  device string. The tier-C conformance checker skips `meta` records, so this
  costs nothing in that contract; a per-*event* field would have been a contract
  change.
- **The final text is reconstructed from the record**, not requested from the
  person: a commit appends, a DEL removes one character. `tools/input-cost.py
  --reconstruct` scores per session with no `--text` at all.
- The pair `ui: tap` + `ui: touch` is retired in favour of `ui: press`; older logs
  remain readable by both tools, so the existing phone recording is not lost.
- This is the input the auto-improvement direction needs: per press, the point,
  the outcome and the key — enough to learn per-key offsets or hit areas later.
  The *policy* that would consume such a model is a separate ruling
  (`docs/PLAN-0.5.md` row `P05-KEY-GEOM`).

*Implementation:* `UiTraceRecorder.press` / `setSessionMeta`, `TouchOutcome`,
`HunminAdapter.lastDelivered`, `HunminInputMethodService.dispatchTouchKey`'s return,
`KeypadView`'s press capture and `tap()` dispatch, `TraceToggleReceiver`'s meta —
`docs/INPUT-COST.md` §6 and `docs/TOUCH-GEOMETRY.md` §1. *Verified by:*
`input-cost-selfcheck` (the natural-usage path: `ui: press` → reconstructed text →
per-session cost, plus the reconstruction's DEL rule) and
`touch-geometry-selfcheck`; measured on the AVD that a press line carries the
point, the outcome and the engine answer, and that the meta line carries the
session block.
