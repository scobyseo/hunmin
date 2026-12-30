# SPEC-MODES — Hangul/latin automatic determination (hangul/latin mode guessing)

Status: **Requirements settled. ReqMode8's judgement ships** — the engine decides at the
boundary and each frontend acts on the engine's judgement — **and its cases are the
r8 judgement golden** (the map's verified column names the check).

**2026-11-01:** What ReqMode8's `english_valid`/`hangul_valid` look up is settled
(§ReqMode8 below): `english_valid` is an **English dictionary lookup** (hunspell
`en_US` plus a user dictionary), and `hangul_valid` is a **syllable-structure
test**. The earlier corpus list, its cap and the measurements behind them were
removed on 2026-11-08; they described a definition the ruling replaced.

**2026-12-21 (issue #482):** ReqMode8's validity source is amended below. The
Korean reading is recognized through the shared word-recognition model (Korean
lexicon plus Korean ending/particle composition), not by a structural syllable
test except the explicit 옛한글 layout carve-out in §ReqMode8, and the same model
supplies the Latin reading's sources. The one-sided switch formula is unchanged;
when both or neither reading is recognized the current mode is kept (no silent
change), and the candidate window presents plausible alternatives in the active
composing layer (Hangul or Latin, `docs/SPEC-FRONTEND.md` §FE24) — the Latin
candidate layer applies only while autoswitch is ON (2026-12-21 clarification
below); choosing an opposite-language candidate commits that text and switches
input mode to that language.

This document contains **requirements only**. How to measure the judgement, and
the corpus terms a measurement must respect, are in
`docs/MODES-MEASUREMENT.md`; engine rules and the state machine in
`docs/DESIGN-MODES.md`; and the failures of the investigation in
`docs/MODES-POSTMORTEM.md`.

## How to read this document — what is settled and what can change

The body is split into two parts. This split is not decoration, it is a **document
editing rule**.

- **§1 Settled requirements (DECIDED)** — what the user explicitly settled. Items
  here cannot be changed by measurement results. To change one you have to edit
  this document by hand.
- **§2 Changeable after evaluation (EVALUABLE)** — the requirement is settled but
  **the implementation parameter or the display method can change depending on
  evaluation.** Each item states "what is a measurement", and when the result
  comes in you rewrite the status.

The status markers at the end of each item are as follows. The intended use of
this document is that the user changes these values by hand.

    [D] = settled (DECIDED)         — kept regardless of evaluation
    [E] = evaluable (EVALUABLE)     — can be replaced by a result from §2.Metrics

## Reading order

**The R number is the reading order.** This document assumes a person reads it
from the front, and reading in order makes each item the result of the ones before
it. The first edition numbered in discovery order, which was a reversed order in
that ReqMode3 (when) came before ReqMode4 (how) — it was renumbered on 2026-10-04, and the
cross references in the other four documents were fixed at the same time.

| Stage | Question | Items |
|---|---|---|
| **1. What it solves** | why this feature exists | ReqMode1 |
| **2. What it converts** | what a mode is, how many IMs there are, where it is decided | ReqMode2, ReqMode3 |
| **3. When it is judged** | what the composition buffer (조합 버퍼) is and when it ends | ReqMode4, ReqMode5, ReqMode6 |
| **4. How it is judged** | when to switch and when not to | ReqMode7, ReqMode8, ReqMode9, ReqMode10 |
| **5. When it is wrong, and evaluation** | who fixes it, how it is measured, how to turn it on and off, and what turning it off must give back | ReqMode11, ReqMode12, ReqMode13, ReqMode14, ReqMode15 |

**Why this order holds:**

- Stage 2 comes before 3 because you have to know **what is being converted** for
  there to be anything for "when to judge" to apply to. You cannot talk about
  "when" while the mode is undefined.
- Stage 3 comes before 4 because the rules of stage 4 take "the moment the
  composition buffer completes" as a condition. **The buffer has to be defined
  first before you can talk about its completion moment.**
- Stage 5 is last because repair-when-wrong and the scoring criteria are not
  defined without the preceding rules.
- ReqMode7 is stated as a complete rule (including error direction). ReqMode13 is stated as a complete rule (key combination and UI surface, one state). Amendments are integrated into each requirement with dated rulings preserved.

**Dated rulings/amendments** are integrated into the relevant `ReqMode*` requirement (fully collapsed per issue #272 migration). Original rulings and why they changed remain in the same document as dated text.

## At a glance — the whole behaviour

```
[Hangul mode]  the user types in dubeolsik/sebeolsik
                    │
      accumulates in the composition buffer (not per syllable, ReqMode4)
      digit runs accumulate together too (ReqMode6)
                    │
      space or symbol = delimiter
                    │
              ┌─────┴─────┐  judged only at this moment (ReqMode4)
              │  judge      │
              └─────┬─────┘
                    │
    ┌───────────────┼───────────────┐
    │               │               │
 commit as English  commit as Hangul  ambiguous → current mode
 + English mode     (stay Hangul)   (ReqMode7, ReqMode8)
    │               │               │
    └───────────────┴───────────────┘
                    │
        the new mode applies from the next key onward (no retroactive effect, ReqMode10)
                    │
        if wrong, a person hits backspace (ReqMode11)
                    │
        scoring: keystroke count + number of manual on/off toggles (ReqMode12, ReqMode7)
```

---

# 1. Settled requirements (DECIDED)

## ReqMode1. What this solves [D]
> "한글로 치던 중, 영어로 바꿔야 하는 불편함이 현재 어떤 모드인지 몰라서
> 뭔가를 쳤다가 지우고 다시 치는 비용. 이런 것을 줄일 수 있는 방법으로
> 이 연구를 하고 있는 거야."

The problem being solved is **not typing.** It is not typing speed. It is *not
knowing which mode you are currently in* and therefore the cost of type → see
something odd → select → delete → type again. This feature does not reduce
typing, it **removes not knowing the mode.**

> "나는 개발자라서 코드를 손으로 치면서, 중간에 한글을 작성해야 하는 경우도 꽤 있어. 이 때 잘못된 변환이 발생하면 곤란해."

So what this feature has to be careful about is **not misfires themselves, but
the number of times a person has to intervene and press on/off** (ReqMode7).

## ReqMode2. One IM [D]
> us layout을 쓸 필요는 없어. us layout을 삭제하고 hunmin만 쓴다고 생각하자구.
> hunmin 내에 한글 모드, 영어 모드가 있고, 한글 모드에서는 두벌식, 세벌식 등을
> 선택해서 쓸 수 있고, 영어 모드에서는 qwerty, dvorak 등을 선택할 수 있게
> 하는 거지.

- **One IM. No separate `us` registration.** Dubeolsik·sebeolsik are *modes*
  inside hunmin.
- Hangul mode picks a Hangul layout, English mode picks a Latin layout.
- The per-item `Layout=` in the profile is kept as the only per-IM override
  (`docs/FCITX5-ADDON-NOTES.md` §11c-ter).

## ReqMode3. Mode guessing is an engine rule [D]

> 모드 추측은 엔진 규칙. 안드로이드에서도 윈도우에서도 사용할 수 있어야 함.
> 마찬가지로 자동변환 기능을 켜고 끄는 기능도 모든 환경에서 동일한
> 방법으로 지원해야 한다.

This is the *requirement*: a single judgement rule, owned by **one component**
and delivered identically in fcitx5, Android, and (planned) Windows. Two
frontends must never answer differently on the same word.

**The owner and the mechanism are not requirements — they are a design
decision.** The current implementation is an *adaptor*: it keeps a shadow engine
context on the Latin layout and replays the buffered word
at the judgement boundary. An engine-owned variant is the alternative. Both
satisfy the requirement above. Which one wins is recorded in the ReqMode8
architecture decision, not in this document.

*State, updated 2026-11-03: the adaptor sentence above describes the tree before #167, and the
adaptor it names was retired by #164. The replay now lives in the shared layer
(the shared layer's Latin reading, pinned by its own test), and that layer
evaluates ReqMode8's formula at the boundary
(`judge_boundary`, issue #168). The requirement half of this section is
unchanged. Which component owns the judgement was ruled 2026-11-01 (#164): **the
engine judges, the frontend performs the switch** — the ruling and what it did
not settle are in
`wiki/decisions/2026-11-01-the-engine-judges-the-frontend-switches.md`.*

The three design facts that came out of the earlier discussion are moved to
`docs/architecture.md` **§3**: no per-frontend settings store, one state
(`hunmin_ic_set_option(autoswitch)`), and no new data schema needed for
mode/guessing.

## ReqMode4. Judgement moment — the end of the composition buffer [D]
> "조합이 끝나면 해도 돼. 스페이스바, 기호 등을 사용할 때."

**"Composition" is not a syllable.** This distinction is the core of this
requirement, and misunderstanding it makes the implementation completely
different.

> 조합이 완료되는 지점은 **기호나 공백문자가 나타나기 전일 수 있는데**,
> 이 경우에는 불편함이 더 커지기 때문에, 더 이상 확장해도 개선되지 않는
> 선을 찾아야 해.

Precise definition (settled by the user):

- **Composition buffer** = the whole span **from after** the immediately preceding
  space character or symbol **until** the next space character or symbol appears.
- The point at which the composition buffer is complete is **the moment the next
  delimiter (space or symbol) appears**. Judge and commit at that moment.
- **Judgement is not done per syllable.** All syllables within a word accumulate
  in the buffer.
- **A symbol is also a termination condition.** But that is not because the user
  said so. Hangul symbols and tone marks (U+3020–U+302F) are Hangul text, not
  delimiters.

### Buffer cap and overflow (2026-11-01) [D]

> "buffer cap should be reasonable; at least longest english word should be
> covered by it. i think 4KB buffer can be managable; if it is to be overflowed,
> we can flush first half of the buffer."

> "make cap 256B by default, and make it configurable."

The "extend to the delimiter" rule has one exception (anticipated in this requirement: "once the cap is fixed, 'in groups of at most N characters' is added"): the buffer also ends when the word would outgrow a **cap of 256
bytes of UTF-8**, and at that point the word's **first half is committed** — in the
current language, unjudged — while the remainder keeps composing.

- **Where:** the shared layer's word buffer, so the three frontends inherit it and
  #168's judgement call site sits above it unchanged. Measured on this branch by
  the buffered-preedit test (the map's verified column names it).
- **The value is an option, not a constant:** `hunmin_buffered_preedit_set_option(l,
  "word_cap", bytes)`, read back with `..._get_option`, `0` = no cap (the
  pre-ruling behaviour). 256 is the default. No frontend reads it yet.
- **Bytes, not characters**, because what is bounded is an allocation: 256 B is 85
  syllables, and 0 of the 118,150 forms in the shipped English oracle exceed it
  (the longest is 24 bytes).
- **The cut never splits a syllable**, and the committed text is exactly what the
  keys would have produced — losslessness is asserted by the tests, not implied.
- **A word past the cap is not judged as a whole.** The tail's Latin reading is
  dropped rather than halved, so `english_valid` fails closed for it. Unreachable by
  typing (it takes ~256 consecutive letter keys with no delimiter); recorded because
  it is what a very long word loses.

**ReqMode4's judgement moment is otherwise unchanged: still exactly one per word.** The
flush itself judges nothing — the judgement runs only in `boundary()` (#164) — so
`§MODES-display-flicker`'s flicker stays inert at this cap. What the boundary judges after a flush is
the **remainder**: the flush empties the reading's key log, so the judgement sees
the tail's own reading and key count (pinned by tier-A `engine-buffered-preedit`: a
400-key word flushed three times reaches the boundary with a 61-key reading).
A flushed half is therefore never judged, by construction rather than by omission.

**Not decided by this entry:** whether a frontend gets a settings row for the
value; and what preedit length an application actually tolerates — 256 B bounds the
layer, not the application, and that measurement is still absent.

### Why a symbol is a termination condition — the user's explanation is wrong, the conclusion is right [E]

The user said this.

> "기호가 나타나도 더 이상 한글, 영어 단어 조합은 만들어지지 않으니까"

**This proposition is not true.** We measured it.

    $ hunmin-sim --layout dubeolsik --keys 'rk,rmf'
    [r] commit=''    preedit='ㄱ'
    [k] commit=''    preedit='가'
    [,] commit='가'  preedit=''
    [r] commit=''    preedit='ㄱ'      ← recomposes after the symbol
    [m] commit=''    preedit='그'
    [f] commit=''    preedit='글'

    $ hunmin-sim --layout sebeolsik-3-2 --keys 'well-known'
    [w][e][l][l] preedit='ㅈ','ㄷ','디','ㅣ'
    [-] commit='ㅣ-'                     ← a hyphen does not break it either
    [k][n][o][w][n] preedit='ㅏ','ㅜ','ㅐ','ㅈ','주'

**A symbol does not end composition.** Hangul (whatever the layout) keeps
composing after a symbol.

**So why is a symbol the right delimiter — the actual basis is this:**

> **It is not that a symbol ends composition; it is that a symbol makes
> composition unnecessary.**

It is true that composition continues after a symbol, but that composition is
**not an extension of the preceding eojeol (어절, space-delimited word) but the
start of a new eojeol.** The judgement target is "the text up to before the
symbol", and after the symbol it is already a different eojeol. So a symbol is in
fact the correct delimiter — the conclusion is right and only the basis differs.

**Why this item is [E] — two things are not yet verified:**

1. ~~**Hangul after a symbol with no space**~~ — **MEASURED 2026-10-04. Rare.**
   Measured below.
2. **Symbols inside digit runs** — `1,000` (thousands separator), `3.14`
   (decimal point), `12:30` (time). ReqMode6 says a digit run should be held in the
   buffer when ON, but if a comma breaks the buffer then `1,000` is not a digit
   run but three tokens. **ReqMode6 and ReqMode4 conflict.**

### Measurement — Hangul after a symbol with no space is rare [E → measured]

Tool: `~/work/wikicorpus/measure-symbol-gap.py`, 4,000 pages of ko.wikipedia.
**Important: this measurement is only valid if you read the page body whole** — a
reader that only reads line by line measures the header instead of the body
(`docs/MODES-MEASUREMENT.md` §5).

The raw data `hangul<symbol>hangul` (no space) has 26,387 cases, but most of them
are **wiki furniture** — `분류:` chains (all 14,722 of the colons), `15px` flags,
infobox spans. Removing the furniture leaves 13,436.

You have to go further from there — among those 13,436, some are not real usage:

| Distinction | Cases | Basis |
|---|---|---|
| Remaining after wiki furniture removal | 13,436 | `분류:` chain removal |
| Of those, **the ones with adjacent whitespace** | **1,984** | something a person actually typed |
| `,` `.` with adjacent whitespace | **132** | used as sentence punctuation |

**Most of the 1,984 are not `·` but a Sino-Korean compound marker (한자어 결합
부호):**
`노·정 두 후보`(노무현·정몽준), `동·서 독일`, `한·미·일 정상`, `전·현직`,
`정·부 Relations`. This is **not two eojeols without spacing but a notation that
joins two Sino-Korean words inside one eojeol with `·`,** and it reads as one
eojeol to a person too.

Those used as sentence punctuation number **132 cases (`,` 62 + `.` 70)**, and
these sit right in the middle of real sentences, so as a delimiter they are
**exactly right** — `했다. 그러나`, `발표한 바 있는데,`.

**Conclusion: using a symbol as a delimiter is right.** The misreading risk of a
form like `가나,나나` does not exist, or is at the level to be ignored (all 132 are
valid delimiters). However, if the Sino-Korean compound marker (`·`) becomes a
delimiter then `노무현·정몽준` is split into two eojeols, so it is split off as
item **MODES-compound-marker (a Sino-Korean compound marker is not a delimiter)**. This is
conversely **evidence that symbols may be used as delimiters**, so it strengthens
ReqMode4's conclusion.

### Cross-validation — Wikipedia and the web corpus give the same answer [E → measured]

**Re-measured with AIHub 624 (web text).** Wikipedia is encyclopedic prose, so it
may under-represent ordinary sentence punctuation usage, which is why **if this
corpus gave a different answer you would have to doubt the Wikipedia answer.**

The two corpora differ in size by 12x, so the comparison is **by ratio, not by
count**:

| Corpus | hangul runs | all attached symbols | of those `·` | real sentence punctuation | ratio (overall) | ratio (sentence punctuation) |
|---|---|---|---|---|---|---|
| ko.wikipedia 4,000 pages | 4,132,658 | 23,861 | 7,869 | 16,005 | **0.577%** | **0.387%** |
| AIHub 624 2,000 records | 50,119,004 | 261,600 | 125,974 | 135,694 | **0.522%** | **0.271%** |

**The two corpora show nearly the same ratio** (0.577% vs 0.522%, sentence
punctuation only 0.387% vs 0.271%). In other words **"Hangul attached to a symbol
with no space" is not a phenomenon produced by encyclopedic prose, it appears at
the same magnitude on the web** — the Wikipedia sample did not distort ordinary
writing.

And the top forms in 624 show the same composition as well:

```
광주·전남  연구·개발  초·중  산·학  한·중  국내·외  민·관    ← `·` = Sino-Korean compound
말했다.이어  밝혔다.이번  말했다.한편  않았다.. .            ← `.` = sentence end
```

**624's sentence-punctuation ratio is lower than Wikipedia's** (0.271% vs 0.387%) —
news articles type a full stop separately more often, while wiki sentences attach
it because it is syntactically optional. Neither side reaches 1%.

**This is the basis for raising ReqMode4's [E] to [D].** A corpus of a different nature
gave the same answer.

**What 624 additionally gives:** a notation compound like `신·구 정권` occurs
125,974 times in 2,000 records. Wikipedia's `·` is 7,869/4,132,658 = 0.19% while
624 is 125,974/50,119,004 = 0.25%, so **Sino-Korean compounding is more common in
news.** So if the MODES-compound-marker (`·` exception) had been measured only on Wikipedia it would
have been underestimated.

### Measurement method

The comparison counts the two corpora with the same statistic and
separates out `·`. 624 **streams the original zip** (3.9 GB, no decompression).
`docs/MODES-MEASUREMENT.md` §3 names the tool and its invocation.

Because the two corpora differ in size, **a ratio against hangul runs is used
rather than a count.** The tool judges the ratio difference itself as
`agree`/`DISAGREE` (outside 0.5x–2x it is DISAGREE).

**The schema was verified (not assumed — POSTMORTEM 10):**

```
{"SJML": {"header": {...}, "text": [ 99 SEGMENT DICTS ]}}
  each element is not a string but a {"title","subtitle","content"} dict
```

Iterating `text` as a list of strings gives **0 characters, rc=0** — a silent zero.
Three things are wrong at once: key-name guessing (`obj.get("data", [])`),
discarding short records (`len(obj) > 40`), and **assuming a dict inside a list
is a string.** The extractor always prints the skip count and the reason.

**Only the remaining item (2) has to be measured:** symbols in digit notation
(`1,000` `3.14` `12:30`) — are they buffer boundaries or interior characters?
Part of it can be decided without a corpus — a Latin layout has no composition in
the first place (Latin key → Latin letter), so **digit notation in English mode
is not a judgement target of this feature.** Only typing digits in Hangul mode
(ReqMode13) remains.

**Provisional rule:** use a symbol as a delimiter. But if (1) comes out as
"exists but is rare" — that is, if the misread rate stays low when it is left as
a delimiter — keep it as it is. If it comes out as "exists and is common" then
**even among symbols you have to distinguish sentence punctuation (`. , ? ! :`)
from interior-word symbols (`-`, `/`, thousands separator `,`).** That is a
change to a judgement rule and not to data, so it is decided here rather than in
ReqMode4.

**This requires changing an engine invariant.** The current engine commits a
completed syllable immediately. Measurement evidence:

    $ hunmin-sim --layout dubeolsik --keys 'world' --trace
    {"in":"w"} commit=''    preedit='ㅈ'
    {"in":"o"} commit=''    preedit='재'
    {"in":"r"} commit=''    preedit='잭'
    {"in":"l"} commit='재'  preedit='기'     ← already committed at the 4th key
    {"in":"d"} commit=''    preedit='깅'

The typo `재` in `world` is committed **before** the space arrives. As the
requirement says, the whole of `world` should accumulate in the buffer and be
judged once at the end. `preedit` likewise has to hold the whole word — the
current `save_preedit()` renders **only one**
`jaso_to_string(cho, jung, jong)`, so it is a single-syllable preedit, and this
has to change too.

The load and how to measure it are put in `docs/DESIGN-MODES.md` §4.

## ReqMode5. The composition buffer in the OFF state [D]
> 자동변환 기능이 꺼져있을 때, 영어 모드에서는 글자 단위로 commit 되어야 해.
> 여러 소프트웨어에서 공백문자 없이 영숫자 입력을 처리하는 사례가 있어서,
> 이런 사례에 사용할 방법이 필요해.

**This requirement applies only when automatic conversion is off (OFF).** The
requirement for the on case is specified separately in ReqMode4.

- **OFF + English mode:** Latin letters and digits are **committed per
  character.** There is no composition buffer. It is needed because of software
  that handles alphanumeric input without spaces (`abc123`).
- **OFF + Hangul mode:** preserves current behaviour 100% (§ReqMode14).

Per the correction the user gave immediately before ("the case I mentioned earlier
was only talking about the behaviour when automatic conversion is off"), this
item is not promoted to an ON-side constraint. **Digit runs in ON are a separate
requirement** and are in ReqMode6 below.

## ReqMode6. In the ON state a digit run is part of the composition buffer [D]
> 자동변환 기능이 있을 때는 버퍼가 있어야 해. 세벌식에서는 숫자열까지
> 사용하기 때문에 숫자 입력이라고 곧장 commit 하면 안돼.

- **ON:** the composition buffer does not only hold Hangul eojeols, it holds
  **digit runs too.** Committing digits directly breaks digit-run composition in
  sebeolsik.
- The keys are not digits on every layout, which is why this is a requirement
  rather than a no-op (measured 2026-11-01, issue #171, `hunmin-sim`):
  `sin3-p2`'s digit keys resolve to literals — digits on the plain row, symbols on
  the shift row, and at the terminal tiers 101/102/103 (entered by `k`/`l`/`;` after
  ᄋ) `1` is `µ`/`①`/`⑪` plain and `Ⅰ`/`₁`/`¹` shifted; the tier is single-shot, so
  only the first digit of a run resolves at it. `sebeolsik-final`'s digit keys are
  jamo (`1`=ᇂ … `0`=ᄏ), so a run there composes as Hangul already.
- **What the engine does today with a `sin3-p2` digit is not composition**: the
  digit is committed as soon as its key is processed. The buffer this requirement
  asks for is therefore the shared layer's word, and it holds there: with
  `HUNMIN_COMMIT_AT_BOUNDARY` the run accumulates (`1`, `12`, `123`) and leaves once
  at the boundary with nothing delivered early (tier-A `engine-buffered-preedit`;
  the designed case `r6-literal-digit-row-held-to-the-boundary`). Under `HUNMIN_COMMIT_PER_SYLLABLE` it goes out
  per key — the guarantee is the policy's, which is why the two settings are
  dependent (issue #207).

**The combination of the two requirements is the exact definition of on/off.**

```
autoconversion ON  → keep the composition buffer (Hangul eojeol + digit run), judge once at the delimiter (ReqMode4, ReqMode6)
autoconversion OFF → no composition buffer. Hangul mode is current behaviour, English mode is per character (ReqMode5)
```

For this combination to hold, **English mode has to be a Latin layout rather than
a Hangul layout** — since a Latin key produces a Latin letter there is nothing to
compose. This is the same statement as ReqMode2's "English mode picks qwerty and the
like". Therefore there is no need to build a composition buffer in English mode,
and no dictionary lookup for one either.

**2026-12-21 (issue #482) — ON-only Latin candidate layer:** the Latin
composing candidate layer of `docs/SPEC-FRONTEND.md` §FE24 applies only in
autoswitch ON mode, per the maintainer clarification recorded in
`docs/SPEC-MODES.md` §ReqMode8. ReqMode5 applies to autoswitch OFF unchanged
(English mode remains per-character with no composition buffer or Latin
candidate window), and ReqMode14 is unchanged. This requirement's ON/OFF
autoswitch buffer definition above is not amended by FE24.

---

## ReqMode7. When judgement is ambiguous, depend on the current mode [D]
**Core rule: if it can be judged as English or as Hangul, depend on the current
mode. Only switch when it is clearly the other language.**

While stating this requirement **the user gave an example in only one
direction.** Generalizing that example into an asymmetric rule was over-
interpretation; the complete rule (both error directions, same weight) is below.

> "문제는 내가 명확히 한글로 쳤는데, 그게 영어로 바뀌어 버리는 경우이지.
> 물론 오타를 내서 영어모드로 바뀌는 것도 조금은 괴로워."

The direction the user gave as an example is this one, but **this does not define
the asymmetry of the rule.** The rule is the first paragraph above, and the rest
is commentary on it.

### Errors occur in both directions [D]
| Situation | Judgement |
|---|---|
| Can be judged as English or as Hangul | **Keep the current mode.** Do not convert to either side. |
| Clearly the other language | **Convert.** |
| Misjudged in only one direction (including typos) | Can occur and is treated identically regardless of direction. |

**Errors in both directions carry the same weight.** There is no rule under which
one side is more permitted than the other.

Why it changed, and what it requires:

- An earlier draft wrote that only "Hangul → English" was dangerous, which
  **contradicted the symmetric rule in ReqMode8.** There was a reason for the second
  line (the direction from English mode over to Hangul) to disappear. **The
  symmetric rule is alive.**
- The user's original words contain that direction too: "영어 모드에서도 저건
  제대로 된 한글인지 모르겠다면 영어로 유지하더라도, 그 정도는 사용자가 감수할 수
  있는 동작이야." That is **describing the permitted direction, not defining an
  asymmetry.**
- **Rather than fixing the direction of the error, the correct direction of
  improvement is reducing the number of manual on/off toggles:**

> 사용자가 의도적으로 어색한 단어를 입력할 수 있으니, 이 기능을 수동으로
> 끄고 켜는 일을 줄일 수 있다면, 그게 더 좋은 방향이야.

**So the evaluation criterion of this feature is not the error rate but the
decrease in the number of times a person intervenes and presses on/off.** In this
direction MODES-short-word-threshold is redefined as well: the threshold is set on
the basis of **"reduces manual intervention"**, not "permits errors". It is not
decided by which direction of error is more tolerable.

## ReqMode8. Judgement rule — only when clear [D]
> "명백히 영어 단어이면 영어로 바꾸고, 명백히 한글 단어이면 한글로
> 바꾸는 거지. 모호하면 현재 모드로 출력."

> "한글도 영어도 모두 나오거나, 모두 되지 않는 경우에는 현재 모드에 따라
> 출력을 할거야."

> "한글 모드에서 영어 단어가 명확히 구성되는 경우가 아니면 한글 모드를
> 유지할 거기 때문에, 네가 이야기한 안녕ㅎ 같은 어절은 정상적으로
> 유지될 거야."

**If both are valid, or if both are invalid, keep the current mode.** Only switch
when they disagree. `안녕ㅎ` is neither a Hangul word nor an English word, so
keeping Hangul mode is **the correct answer, not a failure.**

```
moment the composition buffer completes (space or symbol):

    english_valid AND NOT hangul_valid   ->  commit as English and switch to English mode
    hangul_valid AND NOT english_valid   ->  commit as Hangul and stay in Hangul mode
    otherwise (both valid / both invalid)  ->  commit in the current mode
```

Whether the second line, the symmetric rule, actually holds was left to MODES-symmetric-rule;
**ruled 2026-11-01 — it is supported, and a mixed sentence working is the 0.3
release gate** (§MODES-symmetric-rule).

### The two validities, simplified (2026-10-25)

> "for SPEC-MODES, i'll simplify the req now to use english dictionary only. if
> it is in english dict, convert to english mode. if it is not in dict and
> composable to a word only with cho-jung or cho-jung-jong syllables."

The maintainer's ruling replaces the DEFINITIONS of the two validities in the
formula above. The formula itself — switch only when exactly one side is valid,
otherwise keep the current mode — is unchanged.

```
english_valid  =  a lookup in the ENGLISH DICTIONARY

hangul_valid   =  the buffer composes as Korean syllables of the shape
                  (choseong + jungseong) or (choseong + jungseong + jongseong)
                  only -- i.e. every syllable is a well-formed modern syllable
```

Consequences worth stating because they are the point of the simplification:

- **The corpus list is no longer the definition.** The removed corpus list and
  its 50,000-entry cap described what `english_valid` must look up; under this
  ruling the cap, the list and its stopword policy describe nothing that is
  still used.
- **`hangul_valid` becomes a structural test, not a word test.** A buffer is
  Korean-valid when it composes into well-formed syllables, whether or not the
  result is a word a dictionary knows — so `안녕` and a novel but well-formed
  syllable run are both valid.
- **The trade is accepted, not overlooked.** The same section measured what the
  dictionary costs: reproduction 86.35% → 43.87% on the 624-word evaluation,
  because `kbs` `mbc` `sbs` `fc` `fifa` `uefa` `sk` `kt` `nhk` `cj` are Latin
  strings Koreans type in Hangul but are absent from English dictionaries. Under
  this ruling those buffers are not English-valid, so they stay in the current
  mode unless the structural test says otherwise. Recorded here as the measured
  cost of the ruling, not as an objection to it.

**Resolved 2026-11-08:** the maintainer ruled the stale corpus material out:
*"most of modes-data is stale; … no need to retain. remove the file and extract
minimal knowledges to reproduce it with new data and approach."*
`docs/MODES-DATA.md` and `docs/MODES-METRICS.md` were deleted; what a new
measurement must keep is in `docs/MODES-MEASUREMENT.md`. The ruling does not
re-base ReqMode9's threshold (MODES-short-word-threshold) now that `hangul_valid` no longer means "a
word exists"; that remains open with board B1's residue.

### English validity source: hunspell en_US, plus a user dictionary (2026-11-01)

> "hunspell en_US 를 사용하고, 사용자 사전을 추가할 수 있게 하자."

The ruling fills the second half of ReqMode8: "a lookup in the ENGLISH
DICTIONARY" now names its dictionary, its artefact and its extension point.

| what | value |
|---|---|
| dictionary | hunspell `en_US` (SCOWL size 60 family), expanded one affix level at build-authoring time |
| artefact | `libhunmin/data/modes/en-US.json`, with `meta.json` and `LICENSE.md` beside it |
| licence | SCOWL permission notice (attribution, redistribution and sale permitted) + BSD `.aff` — `libhunmin/data/modes/LICENSE.md` |
| user words | a plain-text file (one word per line, `#` comments), merged into the same lookup; `hunmin_buffered_preedit_load_user_words`, with `..._add_user_word` as the editing path |
| presence | absent data is a normal state (B3): `..._english_ready` answers 0 and every lookup answers 0 |

The comparison that priced four candidate dictionaries, and the corpus-list
baseline, was withdrawn on 2026-11-08; what decided the choice, and what it left
open, is `wiki/decisions/2026-11-01-the-english-source-is-hunspell-en-us-plus-a-user-dictionary.md`,
and the dictionary probe re-derives the comparison. The user dictionary is
the ruled answer to the gap that measurement found — `kbs` `mbc` `fifa` are in no
English dictionary, so a person's own words are the only thing that can make them
`english_valid`.

**Deferred, and named rather than dropped:** the curated supplement list (priced
in the withdrawn paper as a coverage gain for a few thousand forms) is **not**
shipped — the ruling is "en_US + user dictionary". And this ruling fixes the DATA and the
lookup; the judgement that consumes them (`english_valid` inside the ReqMode8 formula)
is still unimplemented, so no frontend switches modes yet.

### 옛한글 layouts: the same shape rule, the widened sets (2026-11-01)

> "can we add 옛한글 support to hangul_valid?"

> "it is optional for layouts which support 옛한글"

The maintainer asked whether the structural test can accept 옛한글, and ruled the
scope of the answer: it is an **option**, used exactly where the layout composes
it — not a change to the default rule.

So `hangul_valid` keeps its modern definition on a layout that composes only the
modern 19/21/28. A layout that can emit a jamo outside those sets — measured
2026-11-01: **six of the fifteen shipped layouts** — is judged by the SAME rule
with the **extended sets** (the engine's extended jamo sets — choseong, jungseong,
jongseong — i.e. the conjoining blocks including both extension planes). A
group is still `(cho)(jung)(jong)` and a leading choseong is still required; only
the sets widen. That is what keeps the ruling's own boundary case intact:
`랴ㅜㄷ` is still **not** valid (ㅜㄷ has no leading cho — the composer writes the
CF filler U+115F instead), while `ᅀᅡ` `ᅌᅵ` `ᅀᅡᆶ` `ᄀᆞ` — what the 옛글 layouts
actually render for a finished syllable, since no precomposed form exists for
them — are.

The two questions a frontend has to ask are answered by the engine, not by a
per-frontend list (ReqMode3's one-rule rule):

| what | symbol |
|---|---|
| the modern rule | `hunmin_hangul_valid` |
| the widened rule | `hunmin_hangul_valid_old` |
| can the judgement decide on this layout at all | `hunmin_ctx_layout_autoswitch_capable` |
| does this layout need the widened rule | `hunmin_ctx_layout_old_hangul` |

Both layout answers are **derived at load time** from the layout's own keys and
combination table at load time, never declared in the
JSON: a new layout cannot forget to answer, and the answer cannot drift from the
data it is about. Two routes reach an archaic jamo and both are scanned — a key
row that maps straight to one, and a combination that produces one; measured, all
six shipped layouts use the first, and a scratch probe with one layout's keys
scrubbed proves the second still answers.

**Consumed 2026-11-03:** the judgement's call site (`judge_boundary`, issue
#168) picks the rule from these two answers. `hangul_valid_for` asks the Hangul
layout's derived `old_hangul` flag and calls `hunmin_hangul_valid_old` when it is
set, `hunmin_hangul_valid` otherwise; the boundary's own guard reads the same
load-time `composes_hangul` flag behind `hunmin_ctx_layout_autoswitch_capable`, so
a layout that composes no Hangul has no syllables to judge and the feature stays
disabled there rather than guessing. The requirement text above is unchanged.
**2026-12-21 (#482):** the shared-recognition carve-out in §ReqMode8 narrows
the recognition call site to `old_hangul_structural` (a layout that emits an
archaic choseong) so modern `sin3-p2`/`sin3-p2-basic` keep `old_hangul` for the
capability API but do not structurally accept their incidental `opencode`
reading; `hunmin_hangul_valid_old` and the layout answers themselves are
unchanged.

### Shared word recognition and the candidate link (2026-12-21, issue #482) [D]

The maintainer direction recorded in issue #482 (2026-12-21):

> "link Korean/Latin automatic switching with the candidate window. Show a
> plausible expression by default; the candidate window shows typo corrections
> and opposite-language candidates with confidence. English dictionary,
> compound/derived words such as `opencode`, Korean ending/particle composition,
> and Linux command-line words are needed. When the candidate window is open,
> number keys `1` and `2` select candidates while the person tries it."

The formula is unchanged — switch only when exactly one reading is recognized;
otherwise keep the current mode:

```
english_valid = the Latin reading is recognized by the shared word-recognition model
hangul_valid  = the Korean reading is recognized by the shared word-recognition model

latin_reading valid AND NOT korean_reading valid   -> commit Latin and switch to Latin mode
korean_reading valid AND NOT latin_reading valid   -> commit Korean and stay/switch to Hangul mode
both valid / both invalid                          -> commit in the current mode, no mode change
```

- **One shared recognition supplies both readings.** The recognition sources
  are the same ones that supply candidate expressions for the candidate model
  (`docs/SPEC-FRONTEND.md` §FE24). A Latin reading is recognized through the
  English dictionary (`en_US` plus the user dictionary), Linux command-line
  vocabulary, symbol-prefixed command forms such as `/quit`, compound/composed
  forms such as `opencode` derived from recognized parts, and added/learned
  words present in the person-owned user dictionary (added and learned entries
  share that one plain-text file and source kind). A Korean reading is
  recognized through the Korean lexicon, Korean ending/particle (josa/eomi)
  composition, data-driven derivational suffix rows from the public `krdict`
  dump, declared contraction rules (initial `coda_n`: a final coda ㄴ may be
  stripped when the stripped form is a recognized lexicon word, standalone
  `ko_form` word or user word), and — only when the Latin/English composing
  layer reads a Hangul reading that none of those recognize — bounded
  data-driven multi-word segmentation into 2..N recognized pieces. Segmentation
  never changes the committed text (no spaces are inserted), applies only in
  the Latin/English composing layer (not in the Hangul composing layer, so
  Hangul-to-Latin one-sided switches stay unchanged), and is bounded by
  declared rules (`max_segments`, `min_segment_len`, `max_work`); a
  well-formed syllable string alone is not sufficient for a modern Korean
  reading.
- **Added/learned words and personal state.** Added/learned words are recognized
  when present in the person-owned user dictionary, which is outside the
  repository and packages and is loaded read-only by the frontends from their
  platform path; the engine only reads it, and its reset/delete is separate from
  the FE25 suggestion-record reset. Explicit add/edit/learn UI is not provided by
  this amendment (the applicable task defines the initial load path/caps). The
  bounded personal state of FE25 is an overlay for words already present in
  public or user data (personal frequency, recency and confidence calibration);
  its hashed records store no raw text and do not make an unknown raw word
  valid.
- **Data, not code lists.** Recognition sources and composition rules are data
  with recorded provenance and licence terms; the data contract validates them
  (`docs/SPEC-SCHEMA.md` §Shared recognition data). Specific words such as
  `opencode` or `/quit` are not hardcoded in engine code. Missing or unreadable
  data fails closed, and autoswitch is not enabled where required recognition
  data is absent (ReqMode13's data gate).
- **Both valid or both invalid is not silent replacement.** The current mode is
  kept as typed. In the active composing layer — the Hangul layer or the Latin
  layer of FE24 — the candidate window presents the plausible expressions
  (including same-language typo/completion and opposite-language candidates)
  with confidence for the person to choose. Autoswitch's clear one-sided switch
  remains the only automatic replacement of typed text.
- **Choosing a candidate commits it and sets the mode by its language.**
  Selecting a candidate of the other language commits that text and switches
  input mode to the candidate's language; selecting a candidate of the current
  language leaves the mode unchanged. The new mode applies from the next key
  onward (ReqMode10) and is the engine's judgement performed by the frontend
  (ReqMode3). Mixed-script Latin stem + Korean particle candidates are defined
  once in `docs/SPEC-FRONTEND.md` §FE24 (2026-12-26 amendment, maintainer-ruled);
  they do not add a reading to this formula and select with no mode change. The
  maintainer approved candidate-only boundary handling on 2026-12-26 (ruling
  recorded in FE24; `docs/DESIGN-MIXED-STEM-PARTICLE.md` §Settled decisions and
  verification); this section makes no boundary-semantics change.
- **Latin candidate layer is autoswitch ON only (maintainer clarification,
  2026-12-21, verbatim):**

  > "자동변환 모드일 때의 이야기를 하는 중이잖아?"

  The Latin candidate layer of FE24 — both Latin-layer candidates (same-language
  Latin and opposite-language Korean from Latin keys) and Hangul-layer
  opposite-language Latin candidates — applies only while autoswitch is ON.
  With autoswitch OFF, ReqMode5 and ReqMode14 are preserved exactly: English
  mode stays per-character with no composition buffer and no Latin candidate
  buffer/UI, and each frontend keeps its existing OFF path (including TSF's
  existing English passthrough). The existing Hangul-mode Korean candidate
  model's behaviour is unchanged.
- **옛한글 carve-out (explicit).** The structural carve-out applies only on a
  layout that genuinely composes old-Hangul syllables — a layout whose load-time
  data emits an archaic choseong (the internal `old_hangul_structural`
  capability derived from the layout's keys and combination tables). On such a
  layout, a reading that contains a jamo outside the modern 19/21/28 sets keeps
  the existing widened structural rule (`hunmin_hangul_valid_old`) as its Korean
  validity definition — the 2026-11-01 옛한글 option, preserved. The broader
  load-time `old_hangul` answer (any archaic jamo emitted) remains unchanged for
  the layout capability API, but does not by itself enable structural
  recognition: modern `sin3-p2`/`sin3-p2-basic` expose an incidental archaic
  vowel/jong key and would otherwise accept their `opencode` reading
  (`ᄎᆞᆸ세칩`) as Korean, preventing the one-sided switch to Latin (issue #482
  fixed case). Modern readings on every layout and readings on a layout without
  genuine old-Hangul composition use lexical/ending recognition only; no other
  structural-syllable validity remains.
- **Unchanged guards and conditions.** ReqMode7's symmetric rule, ReqMode9's
  three-key guard, ReqMode10's non-retroactivity, ReqMode13's engine-owned
  on/off state and data gate, and ReqMode14's off identity remain in force.
  Existing secure-field/editor-hint rules suppress autoswitch recognition,
  judgement and learning in secure fields.
- **What remains issue #308's ruling:** the final candidate display/selection
  policy (final shown count, thresholds, margin, selection keys beyond the
  recorded trial). The trial defaults in FE24 are not a #308 ruling.

**2026-12-26 amendment (issue #509) — judgement after BackSpace uses the restored state.**
The ReqMode8 formula evaluates the word, key history and reading restored by
the `docs/SPEC-FRONTEND.md#§FE18` 2026-12-26 snapshot-pop amendment after a
consumed BackSpace. A restored delete does not make judgement or per-key
display abstain merely because a key was deleted, and no deleted-key
abstention suppresses the restored state's readings. The existing guards and
conditions above (including ReqMode9's minimum-key guard, the data gate,
secure-field/external-text rules and the both-valid/both-invalid keep-current-mode
rule) apply to the restored state; text already delivered and unrecoverable
history remain fail-closed as `FE18` states.

## ReqMode9. Short words are not switched [D]
> "짧은 단어에서 이런 변환이 일어나는 건 위험성이 크고, 단순 오타에 대한
> 방어로도 좋지 않은 것 같아."

Prohibiting automatic switching of words — this is a requirement: short words
are not switched.

**The numeric threshold is not a requirement (ruled 2026-10-25).** §2's MODES-short-word-threshold is
retired: a number here was calibrated against `hangul_valid` meaning "a word
exists", and ReqMode8 replaced that with a syllable-structure test, so the old
number measured nothing that exists any more. What length counts as "short" is a
design choice, made where the judgement is built and recorded there — this
requirement says only that there is one. The value chosen 2026-11-01 with issue
#164's ruling, and its **unit clarified the same day**: **three key inputs**.

> "3. 키입력 세개로 명확히 하자."

So the measure is what the person pressed, not characters typed and not syllables
produced — a syllable is 2–3 keys on 두벌식, so the three units disagree on the same
word (`안녕` is 6 keys, 2 characters, 2 syllables). The guard is
`JUDGE_MIN_KEYS 3` in the shared layer, and the boundary probe measures what
that N partitions in the same unit.
**Corrected 2026-11-01:** this paragraph first read "three characters" (the ruling's
own wording was `3자`); the unit the maintainer then named is key inputs. The wiki
page (`wiki/decisions/2026-11-01-the-engine-judges-the-frontend-switches.md`)
carries the same dated correction.

## ReqMode10. Switching is not retroactive [D]
Settled by the user. After judgement the new mode applies **from the next key
onward.** Already committed text is not reassembled.

## ReqMode11. Accept that a person fixes it [D]
> 그 후에는 backspace로 사람이 지우고 고치는 방법을 받아들일 수 있어.

Do not aim for 100% agreement. When a switch is wrong, the cost of a person
fixing it with backspace is accepted. **So the success metric is not accuracy
but a reduction in keystrokes** (ReqMode12).

## ReqMode12. Success is measured in keystrokes [D]
> 가장 의미있게 2/3번 지표를 측정하는 방법은, 주어진 문장을 한영 전환없이
> 타이핑 했을 때 동일한 문장이 나오는가? 이고, 이게 100% 성공할 필요는
> 없어. 중간에 한영 전환이 잘못된 것을 발견하고, 사람이 고친다고 했을 때,
> 키 입력을 이 기능이 없을 때보다 많이 줄일 수 있으면 충분해. 완벽한 것은
> 없고, 계속 개선될 수 있으면 충분하다는 말이야.

The metric is **not accuracy. It is keystroke count.** The pass-line number is
§2's MODES-metric-pass-line.

## ReqMode13. on/off is a key combination by default, and there must also be a UI [D]
What the user wanted was **key combination first.**

> 자동변환 기능 on/off 방식으로 가장 선호하는 건 UI로 설정하는 것이 아니라,
> 키조합으로 하는 것.

And they stated explicitly that it is **in addition, not exclusively.**

> UI로도 설정할 수 있어야 해. 특히 UI에서는 키조합으로 바꿀 수 있다는
> 정보를 제공해서, 처음 이 IM을 접하는 사람이 기능을 배울 수 있도록
> 도와줘야 해.

### Two surfaces, one state [D]
**The on/off state is one and the engine owns it** (ReqMode3). "Do not build a settings
store per frontend" is unchanged. What is added here is a **surface** — one more
path to reach the same state.

```
state: hunmin_ic_set_option(ic, "autoswitch", 0|1)   ← owned by the engine, the single source of truth

surface A (default)  key combination — a top-level key hook that behaves identically in any layout
surface B (added)    settings UI — reads and shows the value, and tells you it can also be changed by key combination
```

What surface B requires is **not value change but visibility + discoverability of
the value:**

- **It has to be learnable** — someone meeting this IM for the first time has to
  be able to find out that an on/off key combination exists. A feature that
  cannot be discovered is a feature that does not exist.
- **It has to be explainable** — the UI has to know which key it is (for example
  "Alt+한/영") so the frontend does not hardcode it. **The chord half is provided
  by the engine**; the base half is the platform's own configured key and the platform
  names it (DECIDED 2026-12-13, MODES-key-assignment: the base belongs to the platform, the chord to the
  engine). If each frontend knew the *chord* on its own, the three frontends would each
  advertise a different modifier — that is what the engine's value prevents.
- **It has to be changeable** — allow the assignment to be changed in the UI
  (surface A; the engine reads it again at judgement time). The base half is changed
  where the platform already changes its 한/영 key; this surface does not invent a second
  place for it (same ruling).
- **Whether ON or OFF is the default — DECIDED 2026-10-11: OFF, until release
  0.3.** Maintainer: "B3 는 0.3 전까지 off를 기본으로 하자. 자동변환에 필요한
  사전이든 뭐든 추가 데이터는 별도 배포를 가정하고 그 데이터가 있을때만 기능을 켤
  수 있게 하면 transition이 용이할 거 같아." The feature's additional data ships
  separately and the feature is only enable-able where that data is present.
  Recorded with its reasoning in
  `wiki/decisions/2026-10-11-auto-switch-off-by-default.md`; the mechanism that
  enforces it is design, recorded in `docs/DESIGN-MODES.md` §3, not in this
  requirement. (The assignment part of MODES-key-assignment remains undecided; see below.)

## Does this decision erase the earlier ones

**It does not.** This decision has already settled two things from the earlier
conversation:

1. **No per-frontend settings store is needed** — still true. The state is in the
   engine and the UI is a thin layer that reads and writes it.
2. **`hunmin_ic_set_option()` is the precedent for the new option** — still
   used. The preprocessing-expression override already passes through there.

**The undecided parts were moved to MODES-key-assignment** (assignment, default value). Below only
records the current factual relationships (not a measurement):

- **Android's settings screen exists since 2026-11-03 (issue #177).**
  `res/xml/method.xml` names `org.hunmin.ime.SettingsActivity` in
  `android:settingsActivity`, which is the standard path the system IME settings
  list opens. The screen reads the same state as `OverlayActivity`'s row — the
  value through `hunmin_buffered_preedit_get_option`, the key through
  `hunmin_buffered_preedit_special_chord`, and B3's answer through
  `hunmin_ctx_autoswitch_data_present` — and builds a layer from the same data
  when no IME layer is live. The input view (layout picker + mic) remains.
- **Android has no soft keyboard yet either** (AGENTS.md P5). Surface B is an
  IME settings screen, which is unrelated to the soft keyboard, so **it can be
  implemented ahead.** The only thing that cannot be verified end-to-end is
  whether that key is actually pressed via a real key combination — only JVM
  testing is possible, via the path of injecting keys directly through JNI.
- **Windows does not exist yet** (P6). The design of surface B has to be fixed
  in advance so that both frontends use the same structure.
- fcitx5 already has an addon settings (conf), so surface B is not extra UI but
  one existing settings item.

## ReqMode14. Turning it off leaves no trace [D]

**With the switch off, the input method must deliver what it delivered before
the feature existed.** A person who never turns it on must not be able to tell
that it shipped. (§ReqMode15 is the same identity for the words the switch does take,
and the price of turning it off mid-word.)

- **"The previous behaviour" is a recorded thing, not a memory.** The oracle is
  the tier-A corpus, recorded before the judgement existed
  and still asserted against `hunmin_ic` (issue #179). A build with the feature
  and a build without it answer that corpus identically — the same bytes, at
  whichever commit policy a frontend is set to, not "the suite is still green".
- **The engine corpus and the per-syllable policy stay the exact oracle where
  no delivered-prefix checkpoint is involved; the word-commit layer and
  per-syllable delivery checkpoints have the ruled FE18 exception.** After a
  BackSpace that empties the engine and a following composing key re-opens the
  previous syllable, the word-commit layer's text can differ from the
  engine-only path (`docs/SPEC-FRONTEND.md#§FE18`, `docs/SPEC-FRONTEND.md#§FE5`,
  amended 2026-12-20, issue #458). The 2026-12-26 FE18/#509 amendment
  (`docs/DESIGN-BACKSPACE-SNAPSHOT.md#§4.3`) applies the same delivered-prefix
  exception to per-syllable delivery checkpoints: text already delivered by a
  syllable-unit commit is outside the layer's reach, so a BackSpace over it keeps
  the existing client/path behavior while the layer restores its own snapshot
  state (maintainer ruling 2026-12-26, quoted in
  `docs/DESIGN-BACKSPACE-SNAPSHOT.md#§8`; this records the ruling without
  changing FE5/FE18 delivery policy). `engine-off-identity` therefore keeps the
  engine `--check` corpus and compares the per-syllable layer byte-for-byte with
  the engine until a delivery-checkpoint BackSpace; for the word-commit layer
  after a FE18 BackSpace compose, and for the per-syllable layer after a
  delivery-checkpoint BackSpace, it checks the layer with `autoswitch` 0 against
  the same layer with the autoswitch feature absent (no second language, no
  English data). It also keeps the engine comparison through the first BackSpace
  for the boundary layer and before the delivery-checkpoint BackSpace for the
  per-syllable layer, including non-checkpoint cases; `docs/TESTING.md` records
  the comparison.
- **What it constrains is the TEXT.** How a frontend draws that text is an
  allowed difference (`docs/DESIGN-FRONTEND.md` Part A §3) and is not covered by
  this item.
- **The consumed/declined answer is not a contract.** Ruled 2026-11-27, verbatim:
  "consumed는 계약으로 보지 않는 게 맞다고 생각해." The reason is the one FE18
  (#332) measured: a key is consumed by whichever side still holds the text it
  would edit, so the same user-visible result has a different answer when the
  commit unit holds the word than when the syllables are already in the client.
  `hunmin-sim --off-check` and ctest `engine-buffered-preedit` therefore compare
  the text (the projection, `docs/DESIGN-FRONTEND.md` §5.2) and not the flag; a
  layer that swallows a key which would have produced text, or invents text, still
  fails on the comparison. Tier C still records `consumed` per event — as the
  expectation for what an adapter RELAYS, not as a mode-independent rule. Before
  this ruling the two were one sentence here, and FE18 exposed the contradiction.
- **It covers the Latin layouts too**, by the same equality: the corpus carries
  `dvorak`, `colemak` and `romaja`, and what they deliver is compared the same
  way. OFF + English mode's per-character delivery is ReqMode5's rule, not this one's.
- **The identity is proved on a finite corpus, and that is stated rather than
  implied.** The check answers for the sequences the shipped layouts carry —
  which is what makes off a real fallback for them — and for no other string a
  person might type. Nothing in the tree enumerates those, and ③ is where the
  remaining gap would be measured.

## ReqMode15. The switch costs no word [D]

> 이상적으로는 어느 모드에서든 사용자가 의도적으로 해당 모드의 문자열을 모두
> 입력할 수 있어야 하지만, 그럴 수 없는 경우에는 자동변환 기능을 꺼서라도
> 입력할 수 있어야 한다.

Turning the switch off is the remedy for a word it took. Two obligations make
that remedy real, and one thing is explicitly not claimed.

- **Where the switch changes a word's reading, the off path still produces the
  engine's text.** For every key sequence where the switch makes the delivered
  text differ from what `hunmin_ic` delivers for the same keys, the same keys with
  `autoswitch` 0 must deliver `hunmin_ic`'s text. §ReqMode14 states that identity over
  the goldens; this item states it over the set the switch actually touches — the
  words the judgement corpus records as switching, which is the set a person who
  lost a word is in — with the off-path answer computed from the engine rather
  than typed in.
- **Turning it off costs nothing.** Flipping the switch while a word composes
  delivers no text by itself and changes no delivered byte: the word still leaves
  at the same boundary, with the off path's text. A fallback that drops the word
  it exists to save is not a fallback.
- **Not claimed: the intended word arrives first time.** A misjudged word is
  ReqMode11's accepted cost, counted in ReqMode12. The ideal in the sentence above — every
  mode producing all of its own strings — is ③'s target, which has no pass line
  (`docs/MODES-MEASUREMENT.md` §1.3) and is not judged a defect.

---

# 2. Changeable after evaluation (EVALUABLE)

Each item is **an implementation parameter, not a requirement.** Rewrite the
status marker as `[E]` → `[D]` or "deleted" from the results in
`docs/MODES-MEASUREMENT.md`.

## MODES-symmetric-rule. Whether the symmetric rule holds [D] — ruled 2026-11-01, implemented
The second line of ReqMode8 (the direction from English mode over to Hangul) **should
be implemented**, but in which word list it holds is unmeasured. If there was a
reason to drop that direction (ReqMode7's asymmetric rule), **that reason was corrected
on 2026-10-04, so MODES-symmetric-rule is not "should we throw it away" but "what will we make it
hold with."**

In the first investigation this symmetric rule did not hold on krdict (it was
replaced by a word list), and at present it is unmeasured which list it holds on.
The record is in `docs/MODES-POSTMORTEM.md` — The National Institute of Korean Language lists `다` and `은` in **both**
the josa (조사, particle) list and the eomi (어미, ending) list, so without an
arbitrary precedence rule the lists alone cannot divide them.

**Why this direction is needed:** because ReqMode7 made errors in both directions
carry the same weight, dropping one side leaves **the manual on/off arising on
that side intact.** And the decrease in manual interventions is the evaluation
criterion of this feature (ReqMode12, ReqMode7). In other words the symmetric rule is
not a convenience but **half of what is being scored.**

**What is a measurement:** when a Hangul eojeol (어절, space-delimited word;
including josa and eomi, and a meaningful unspaced span) is typed in English mode,
does the judgement actually flip over? Record 3 in the current
`docs/MODES-POSTMORTEM.md` is "list-only split is not possible without an
arbitrary precedence rule" (the josa `다`/`은` are in both the josa list and the
eomi list). If the symmetric rule does not hold, **ReqMode8 is narrowed to one side
(Hangul→English).**

### Ruling 2026-11-01 — the symmetric line is supported [D]

> "E1도 당연히 지원해야지. 내 예제가 동작하는 것까지를 0.3 release gate로 보자."

So the question this item asked ("does the symmetric rule hold, and in which word
list") is answered by building it: **both lines of ReqMode8's formula ship**, and the
gate is the maintainer's own mixed sentence.

- **Mechanism:** the other half of the pair is the *Hangul reading* of the keys typed
  in Latin mode — the same shadow the existing direction uses, replayed through the
  frontend's Hangul layout (the shared layer's Hangul reading).
  The rule is unchanged: switch only when `hangul_valid(reading) ∧ ¬english_valid(word)`.
- **The guard is shared:** ReqMode9's three key inputs apply to both directions, and
  `autoswitch` OFF turns both off (one state, not half a feature).
- **The 0.3 gate:** `English는 좋은 Language입니다` typed as one stream comes out in the
  languages the person meant, pinned by
  `WordSetTest.TheZeroThreeGateMixedSentenceWorksInOneStream` — the expectation is the
  engine's own rendering of each word on the layout that word was meant in, and the
  test fails when the symmetric line is disabled (verified by rebuilding with it
  switched off).
- **What the ruling did not measure, and what the risk is:** the return direction's
  misfire surface is the short-word space. With ReqMode9's guard applied it switches on
  a measurable share of every three-key string and a smaller one of four-key
  strings (the boundary probe counts both) — a typo like `helo` is not an English word and
  its Hangul reading is well-formed, so it would flip to Hangul. Whether that rate is
  acceptable is a ruling nobody has made; the corpus that would weight it
  does not exist here (`docs/MODES-MEASUREMENT.md` §6).

## MODES-buffer-cap. Buffer extension cap — how far is extending the buffer worthwhile [D] — value ruled 2026-11-01, §ReqMode4
> 더 이상 확장해도 개선되지 않는 선을 찾아야 해. 아마 내가 앞에 이야기 한
> 것이 그 지점일거야.

The point the user pointed at is **the preedit length limit.**

> preedit이 너무 길어지면, 대부분의 app이 문제를 일으키기 때문에 주의해야 해.

**As ReqMode5/ReqMode6 were settled, the character of this item changed.** The ON composition
buffer is no longer a choice but a **requirement** — it has to hold digit runs
too (ReqMode6). So MODES-buffer-cap no longer asks "should we use a buffer" but only **"where must
the buffer end."**

ReqMode4 extends the buffer up to the delimiter, but the cost is that the preedit grows
to the length of a word. So a cap exists:

- The buffer of `hunmin_ic` is `STR_CAP` 64 ucschar (libhangul parity,
  the constant is internal). Exceeding it would cut the text silently.
  **[Corrected 2026-11-01: this note used to name an engine source file that
  holds no `STR_CAP`, and to call the constant "the effective ceiling on buffer
  extension". Both reading and measurement disagree with the second claim — the
  shipped path's buffer is the shared layer's `word`, a heap string with no
  ceiling, while the constant sizes a per-ic array that every shipped caller
  drains once per key. The boundary probe re-derives the counts.]**
  Even below that, editors react to the preedit length (varies per app,
  unmeasured).

  **Ruled 2026-11-01 — `§ReqMode4`:** the cap is 256 bytes of UTF-8, an overflow
  commits the first half, and the value is a layer option (`word_cap`) rather than
  a constant. The measurement the item asked for ((a) judgement degradation,
  (b) preedit problems, (c) perceived delay) is *not* what settled it: the value is
  above every word in the shipped oracle (0 of 118,150 forms exceed 256 B) and no
  word a person types reaches it, so the ruling is a bound, not a measured
  optimum.

**What is a measurement:** with the buffer cap set to N, measure separately (a)
the degradation in judgement accuracy, (b) the incidence rate of preedit length
problems, (c) the buffering delay perceived by a person. Find the N at which the
improvement becomes 0. **ReqMode4's "extend to the end" can be amended depending on the
result of this evaluation** — once the cap is fixed, "in groups of at most N
characters" is added to ReqMode4.

## MODES-short-word-threshold. Short-word threshold [D] — value ruled 2026-11-01, §ReqMode9
*The paragraphs below are the item as written while N was open; the value that
closed it, and the unit question it still leaves, are in the note at the end of this
section.*

ReqMode9 requires "do not switch when it is short", but there is no N.
does not even settle whether the measure is "in syllables" or "in keystrokes".

**ReqMode7 changes the scoring criterion of this item.** The threshold N is set on
the basis of **"the number of times a person intervenes manually and presses
on/off",** not "permits errors". Therefore:

- The error direction (Hangul→English vs English→Hangul) is **not** used as a
  basis for deciding N. The two directions carry the same weight (ReqMode7).
- The larger N is, the more automatic switching there is and the fewer manual
  interventions, but misfires increase. Which N to pick is decided by **a
  comparison of the two values**, and since that comparison is the same kind of
  judgement as the pass line (MODES-metric-pass-line), it is not decided without a number.

**What is a measurement:** set N to 2, 3, 4 and measure separately (a) the number
of misfires in each direction, (b) the number of manual on/off toggles. Find the
N at which (b) is minimal.

*Value ruled 2026-11-01, and priced 2026-11-01:* ReqMode9 carries the number and its
unit — **three key inputs**, clarified 2026-11-01 ("키입력 세개로 명확히 하자") — and
the shared layer implements exactly that as `JUDGE_MIN_KEYS 3`.
the sweep the boundary probe runs is in keys typed, so its `3` row is
the class the shipped guard admits: an earlier draft of this note recorded a
characters-versus-keys discrepancy; the maintainer's clarification closed it in
favour of keys, and the difference it would have made is measurable (`안녕` is 6 keys
and 2 characters — judged under the shipped rule, not under a character rule). The
item's own method sentence above still asks for a measured N while ReqMode9 makes N a
design-time choice; the ruling answered it by choosing, which is the maintainer's
call and not this note's.

## MODES-metric-pass-line. Metric pass line [E]
ReqMode12 said success is "enough if the number of keystrokes goes down", but **how
much** is enough is not specified. Without a scoring line, scoring is impossible
even when the implementation is finished.

**Metrics ①②③ are the only scoring targets of this spec** (`docs/MODES-MEASUREMENT.md`
§1), and each needs a pass-line number. Because of ReqMode7, the **number of
manual interventions** (②b) is also a scoring target, so the two numbers needed
now are two. Both are undecided.

## MODES-key-assignment. Assignment of the Hangul/English key [D]
> 지금은 한영키를 단순히 한/영 전환을 위해서만 쓰는데, 단일 입력이면 전환,
> 복합 입력이면 특수 키로 만들어도 괜찮지 않을까? 이 기능을 끄고 켜는 데
> 쓸 수 있을 것 같은데.

**DECIDED 2026-10-31.** The maintainer, verbatim (issue #159):

> okay then let's decide to use modifier + han/eng for special functions such as voice
> input or auto-mode switch config ; for all three frontends

> it is default behavior and we should be able to select a new key composition through
> config dialog.

So: a single press is the manual Hangul/English switch; a modifier held with 한/영 is the
**special-function namespace** (voice input, auto-mode switch, …), it is the **default**,
and the composition is **selectable in the config dialog** — i.e. remappable, through the
surface each frontend already has. The ruling is recorded in
`wiki/decisions/2026-10-31-han-eng-modifier-compound-special-functions.md`; the priced
options and the per-platform collision map are `docs/OPTIONS-MEASURED.md` §KEY-ASSIGN.

**What the ruling left as parameters, not as requirement gaps** (each is still open and
each is the maintainer's): ~~which modifier carries which function~~ **decided the same day** —
`VOICE = Alt + 한/영`, `AUTOSWITCH = Ctrl + 한/영`, shipped as the engine's defaults, with
SHIFT available as a special-combination slot ("if it is used with normal characters, work as
capitalize. but with special combination such as shift + han/eng, it should be able to do
special work") and a refusal passing the key through
(`wiki/decisions/2026-10-31-special-functions-engine-resolved-frontend-implemented.md`).
Still open: whether the addon may shadow fcitx5's default `Hangul` trigger, and where a
changed composition is stored when no store crosses platforms.

### The compound is built on the configured key — DECIDED 2026-12-13 (issue #375)
The maintainer, verbatim:

> 한영자동변환 모드 선택이나, 음성입력 등에 한영키를 정확한 한영키로
> 제한하고 있는데, 그게 아니라 한영변환으로 지정된 키와의 조합으로 바꿀 거야.
> 즉 right alt가 한영전환으로 설정되어 있으면 left ctrl + right alt 조합으로
> 자동변환모드를 전환할 수 있게 하는 거야.

The ruling above was written as "한/영", the fixed key, while every platform lets the
person move that binding — so the compound had two possible bases and this item did not
say which. This ruling closes it:

- **The base is the key the person configured as 한/영**, on every platform. With
  오른쪽 Alt configured as 한/영, the single press switches the language and
  Ctrl + 오른쪽 Alt services `AUTOSWITCH`.
- **The base key belongs to the platform; the chord belongs to the engine.** The engine
  resolves a chord and never matches a key: a frontend reports "this press was the
  language key" with the chord bits beside it, and that report is what the composite
  rests on. Which physical key that is is the platform's own setting and stays where the
  person already sets it — an input method with its own toggle-key store uses that store,
  and one whose toggle key is the host's setting uses that setting. The modifier↔function
  assignment is the engine's value and is unchanged by this ruling.
- **The UI names the configured key.** What is written on screen must be what works
  (ReqMode13), and that rule covers the base half too: a row that says 한/영 while the
  person configured 오른쪽 Alt is the drift this item forbids. Only the platform knows
  what its own key is called, so the platform names it.
- **Where the platform's setting is a list, every entry the person can press as 한/영 is
  a base**, and the row names this IME's own language key among them rather than the
  whole list. Measured 2026-12-16 (fcitx5 5.1.19): taking only the first entry of a
  shipped list built for every language stops the platform's own key working, which is
  the behaviour the fallback below exists to keep.
- **With nothing configured, the fixed 한/영 key is the base**, so an install that sets
  nothing behaves exactly as it does today.
- **The single press is still the manual switch** on whichever key is the base, and a
  chord with nothing bound still degrades to that switch instead of becoming a dead key.
- **A configured base that is itself a modifier toggles immediately on its single press**
  and is not held as a prefix, so an application chord that uses that key still reaches
  the application (`docs/OPTIONS-MEASURED.md` §HEK-3).

The two platform limits are measurements, not rules, and are recorded outside this item:
the compound can only be claimed where a watcher runs before the host's own hotkey, and
whether a bare modifier can be one of those hotkeys is not measured yet
(`docs/OPTIONS-MEASURED.md` §KEY-ASSIGN-2 addendum 2).

The sentence the earlier revision of this item rested on — that F9 is occupied by the
preprocessing expression and that Android has no AOSP keycode — was measured 2026-10-31
and **neither half holds as stated**: F9 is no layout key and the 전처리수식 keys are
`flags` overrides, and `KeyEvent.KEYCODE_F9` is 139. What constrains the assignment is the
per-platform collision map (`docs/OPTIONS-MEASURED.md` §KEY-ASSIGN-2).

**ReqMode13 added one more requirement to this item.** The assignment is now shown
verbatim as instructions in the UI (surface B), so **there is not a single
answer.** If the value written on screen as "press this" and the value that
actually works diverge, that is not allowed:

- The assignment must be **a value the engine holds**, and the UI reads it. If
  each frontend knew the assignment on its own, the three frontends would each
  advertise a different key (ReqMode13).
- ~~Whether the assignment can be **changed** is undecided.~~ **DECIDED 2026-10-31:**
  it can — the composition is selectable in the config dialog (see the ruling above).
  What that costs is a key-remap path, which hunmin did not have; the engine-owned value
  it requires is the same one the bullet above requires.
- **The ON/OFF default is DECIDED 2026-10-11** — OFF by default until release
  0.3, with the feature's additional data shipped separately and the feature
  enable-able only where that data is present (maintainer's ruling, quoted in
  `wiki/decisions/2026-10-11-auto-switch-off-by-default.md`; see ReqMode13 above).
- ~~**The 0.1 shipping state is DECIDED 2026-10-12**~~ — the feature is
  ~~**disabled by default in 0.1, by disabling the default key composition**~~
  (maintainer's ruling, issue #2, quoted in
  `wiki/decisions/2026-10-12-auto-toggle-disabled-by-default-in-0-1.md`): the
  Android `AUTO_TOGGLE` default chord (Right Alt + Enter) is removed, the
  dispatch skips the action, and the settings row shows 미정 (0.3). **SUPERSEDED
  2026-11-02 (issue #174):** the engine half landed (#164/#165/#169) and the
  Android frontend now implements it — the `AUTO_TOGGLE` dispatch fires, it
  writes the engine's `autoswitch` value, and the settings list reports the
  engine's value and the engine's chord. The default chord stays unbound; the
  ruled assignment is the engine's Ctrl+한/영. That ruled the *shipping state*,
  not the assignment. The assignment (single vs
  compound) is **DECIDED 2026-10-31** (see the ruling at the
  head of this item): single = manual switch, compound = special-function
  namespace, on all three frontends, remappable through the config dialog.

**What is a measurement:** the assignment itself was a design decision, not a
measurement target, and it is now ruled; the constraint that was supposed to
precede it (Android/F9) did not hold and was corrected instead of confirmed
(measurement: `docs/OPTIONS-MEASURED.md` §KEY-ASSIGN-0). ~~The default is decided from
the result of a usability evaluation.~~ The auto-switch *on/off* default was
ruled on 2026-10-11 (OFF until 0.3, data-gated; see MODES-key-assignment's default bullet above and
the wiki decision page) — no usability evaluation was needed for it, and none is
owed for it. What remains is implementation, and the parameters named above.

## MODES-display-flicker. Display method — the flicker (도깨비) [D] — ruled 2026-11-01, an option, default per key
A risk the user pointed at directly.

> 그 와중에 한글 모드이면 일단 한글로 preedit을 제공하다가, 확실히 영어인게
> 확인되면 영어로 바꿔서 보여줘도 되지만, 이건 도깨비 현상을 만들 수 있고,
> 영어라고 생각했지만 다시 한글로 바뀌는 상황도 있을 거야.

Because of ReqMode4, if judgement happens only at the end of the buffer (the
delimiter), this flicker **does not occur** — because judgement happens only
once. The flicker only arises when judgement is moved earlier, into the middle of
the buffer (every key).

So this item is not "whether to display in the middle" but the corollary of
**"whether to move judgement earlier"**, and it in turn hits MODES-buffer-cap (the cap).

**What is a measurement:** the felt experience in real use (how often it flips
back) when judging exactly once at the end of the buffer. If that value is judged
bad, move on to the option of moving judgement earlier, but then MODES-buffer-cap's preedit
problem comes back in real time. **The two options are mutually exclusive.**

*Priced 2026-11-01:* the felt experience is not measurable here, but the number of
times it would flip is counted over the shipped dictionary by
the boundary probe, and the exclusivity above holds only if the
buffer cap is small — a cap in kilobytes never creates the second judgement point.

### Ruling 2026-11-01 — the timing is an option, and per-key is the default [D]

> "옵션처리하자. 설정할 수 있게. default는 B로."

So both timings ship and a frontend may switch between them; the default is the
flicker, not the quiet boundary.

- **The option:** `hunmin_buffered_preedit_set_option(l, "judge_timing", v)` — `1`
  (default) shows the judged language at **every key**, `0` judges at the **boundary
  only** (the pre-ruling display). Read with `..._get_option`; any other value is
  refused. No frontend exposes it yet, so the default is what ships in all three.
- **What changes is the display, not the text.** The word is still delivered once,
  at the boundary, in the language `judge_boundary()` decides there, and
  `take_judgement` still answers once per word — so ReqMode10 (nothing retroactive) and
  the one-switch-per-word the frontends perform are untouched. The tier-A cases pin
  the equality (`TheJudgementTimingChangesTheDisplayAndNeverTheText`).
- **What the default costs, measured with ReqMode9's three-key guard applied:** 64.05% of
  the shipped dictionary's forms change language at least once inside the word (mean
  2.59 changes, `alphabetically` 11). Without the guard the same figure is 94.18%,
  mean 2.95 — the guard removes the first two chances in every word, which is why it
  is quoted separately.
- **It is not the mixed-sentence case.** `English는 좋은 Language입니다` typed in one
  stream still does not work, and MODES-display-flicker was never the reason: the judgement only fires
  in Hangul mode, so after the first switch every later Korean word is delivered as
  Latin (`sms`, `whdms`, `dlqkTek`). That is the symmetric rule — MODES-symmetric-rule — and it is
  still unruled (measured by the boundary probe).

### Measured 2026-11-24 (issue #295) — the flips, and a stability knob

INDICATOR-expectability (`docs/MILESTONES.md` §0.4 Track 2) asks for the flips **reduced at an equal
pool share**. The unit is `docs/MODES-MEASUREMENT.md` §2.5: a change of the language
a preedit renders, inside one eojeol. Because it is a display quantity, the pool
share is unchanged by construction, and the two runs below report the same `q` to
the digit — that equality is the "at equal pool share" half, not an assumption.

The mechanism is a second engine option, `judge_hold` (issue #295):
`hunmin_buffered_preedit_set_option(l, "judge_hold", N)` keeps the per-key
display from adopting a changed judgement until it has agreed for `N+1`
consecutive keys. `0` — the shipped default — is the ruled rendering exactly
(every key adopts at once); `N>0` trades one key of display latency for the
removal of the one-key flash. It is not `judge_timing`: the judgement still runs
at every key, `take_judgement` still answers once per word at the boundary, and
the delivered text is byte-identical at every value (tier-A
`engine-buffered-preedit`, and the golden cases `e6-*` in
the r8 judgement golden pin the per-key display beside an unchanged
commit).

Measured on two pinned corpora, one run each at `judge_hold` 0 and 1
(the metrics harness; the corpora and their pins live outside
the repository per AGENTS.md, and both runs cross-checked against `hunmin-sim
--judge` with zero mismatches):

| corpus | words | flips at 0 | flips at 1 | words with a flip-back at 0 → 1 | `q` (both runs) |
|---|---|---|---|---|---|
| kldp-772 (sha256 `c073e8e1ec8a…`) | 6,690 | 2,546 | **477** | 591 → 37 | −4.379396 |
| wiki-2500 (sha256 `1d3b6e3583f7…`) | 8,927 | 1,687 | **304** | 432 → 35 | −6.320790 |

The Hangul-typed stratum (MODES-display-flicker's own complaint) falls from 1,513 to 273 flips on
kldp-772 and 1,031 to 198 on wiki-2500; the Latin-typed stratum (its MODES-symmetric-rule mirror)
from 1,033 to 204 and 656 to 106. Nothing below ReqMode9's guard flipped in
either run. The dictionary population of the boundary probe (64.05%
of forms flipping at least once) is measured at the shipped default and is
unchanged by this.

**Reproduced on `master` `a121cc8` (2026-12-04),** with the same pins and 38 commits of
unrelated work merged since: identical to the last digit (2,546 → 477 and 1,687 → 304,
`q` −4.379396 / −6.320790, flip-backs 591 → 37 / 432 → 35). The judgement and the
display did not move, so a later run that differs is a change in this feature, not
drift.

**The default is not settled here.** `judge_hold` ships at `0`, so the ruled
rendering is untouched; whether the default becomes `1` (fewer flashes, a genuine
mid-word flip shown one key later) is a ruling on MODES-display-flicker, and the measurement above
is what it would be made from. The gate fixture
the INDICATOR-expectability gate fixture holds both runs and the graded report;
the gate grader's flip baseline grades the pair (INDICATOR-no-net-loss still reads as a
finding on those corpora, unchanged by this work).

## MODES-android-windows-identity. How to prove identical behaviour on Android/Windows [E]
ReqMode3 was a decision and the implementation direction is fixed too (an engine rule).
What remains is **how to prove it.** With an engine rule a single golden file
makes every frontend follow automatically, but the parts where the frontend holds
state separately (display, key combination handling) each need their own
verification.

**What is a measurement:** (a) prove the rules with a core golden, (b) compare
"same key sequence → same result" at each frontend's tier. Android has no soft
keyboard yet, so stage (b) of MODES-buffer-cap cannot currently be verified — it is left in the
document as it is.

**Measured 2026-11-04 (issue #180, MODES-android-windows-identity):** stage (b) now runs on all three
frontends against one corpus (the r8 judgement golden): fcitx5 at
tier D1 (`engine-d1-judgement`, replays every case whose start mode the host
owns and skips `mode: latin` — the starting language is the host's there),
Android at the unit tier (`JudgementCorpusTest`, every case through the real pair
adapter, no skips), and TSF at tier F1 (`TsfJudgementTest.CorpusReplay`, every
case through the real adapter over the mock layer, no skips). The one difference
taken is named in each lane: TSF's native delivery inserts completed syllables
as typed, so its lane asserts the delivered text cumulatively rather than the
corpus's per-key timing. Same keys, same delivered text, same mode after the
boundary — the identity MODES-android-windows-identity asks for. What is still NOT covered: the felt
display flicker at `judge_timing` 1 (a display-quality judgement, not identity).
The tier-C corpus path on Android now replays through the shared buffered layer
with the adapter's AOSP keycode/mods/classify mapping (2026-12-19;
`TC-SHIFTARROW-BLIND` closed), so it is no longer an engine-only bypass.

## MODES-compound-marker. A Sino-Korean compound marker is not a delimiter [E]

An item split off by measurement (SPEC-MODES ReqMode4).

```
노무현·정몽준      a notation joining two Sino-Korean words inside one eojeol with ·
동·서 독일
한·미·일 정상
전·현직 대통령
신·구 정권
```

**This is not two eojeols without spacing but one eojeol.** It reads as one to
a person too, so if `·` is taken as a delimiter then `노무현` and `정몽준` are
each split into different eojeols, and if neither is in the dictionary then
**both fail judgement.** It is not two eojeols merely because there is no
whitespace.

**What is a measurement:** compare the number of misreadings when `·` is a
delimiter and when it is not. In 4,000 pages, `·` appearing between Hangul without
a space occurs 10,185 times (raw) / 10,183 times (after furniture removal), and
of those 819 have adjacent whitespace — that is, 819 were typed by a person and
the rest are wiki furniture. On the basis of 4,000 pages × an average of 3,000
eojeols, 819 is under 0.03%, so **it is too rare for the metric to ever show up
as a misreading.** So MODES-compound-marker could be raised to [D], and has been.

**Settled: `·` is treated as a Sino-Korean compound marker and excluded from
delimiters.** The remaining sentence punctuation (`. , ? ! :`) is used as
delimiters.
---

# 3. What is explicitly not done [D]

- **Not implemented:** conversion of QWERTY/DVORAK/COLEMAK. Latin keys are
  already translated by the OS before they reach hunmin. kime makes the same
  judgement (`latin.preferred_direct: true`, measured).
- **Not debated:** the fact that no open-source implementation has this feature
  does not mean the feature is unnecessary. Hancom Office/MS Office ship this
  feature. The absence is a **capability gap**, and the judgement is made only on
  the basis of efficiency.

---

# 4. Other files this document references

| File | Content |
|---|---|
| `docs/DESIGN-MODES.md` | the engine state machine of ReqMode4/ReqMode3, the key hook of ReqMode13, the load and its measurement |
| `docs/MODES-MEASUREMENT.md` | metric definitions, pass-line state, corpus terms and licences, reproduction commands, harness rules, and the record of what the 2026-11-08 removal does not settle |
| `docs/MODES-POSTMORTEM.md` | the failures committed while investigating this requirement |
| `docs/SPEC-SCHEMA.md` | the data contract of the word list (shares a problem with the P2 typesetting) |
| `docs/FCITX5-ADDON-NOTES.md` §11c-ter | why the per-IM layout selector is wrong |

What is not in this document, and where it is:

| Not here | Where it is |
|---|---|
| Harness failure modes and the engine-probed key rule | MODES-MEASUREMENT.md §5 |
| Corpus sources, whether distributable | MODES-MEASUREMENT.md §4 |
| Reproduction commands, and what the removed records do not settle | MODES-MEASUREMENT.md §3, §6 |
| Candidates and constraints for the key combination assignment | DESIGN-MODES.md §3 |
| The 22 failures committed during the investigation | MODES-POSTMORTEM.md |
