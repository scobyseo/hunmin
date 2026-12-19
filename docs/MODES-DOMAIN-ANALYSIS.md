# MODES domain modes and command-line support — analysis for #307

Status: **analysis only, no ruling and no implementation.** This document
records measurements, root-cause confirmations/corrections and comparable
alternatives for issue #307 (`[engine] domain modes: analyze explicit working
modes and command-line support`). It does not add a SPEC requirement, a REQ-MAP
row, an ABI symbol, layout data, a test, or any engine/frontend production
behaviour. The maintainer makes every decision; recommendations below are
decision inputs, not verdicts.

Issue #307's filed premises and out-of-scope lines were not stated (`tools/agent-brief.sh
307`), and the branch head at analysis time was `d09b478`. The historical A–D
options in #307 and the session's earlier preference for C were treated as
history only; the alternatives in §6 are derived fresh from the failures and the
tree constraints.

## 1. What the tree requires and where the seams are

The relevant requirements were read from `docs/SPEC-MODES.md` and
`docs/architecture.md` §3; each constraint below is binding until the maintainer
rules otherwise.

| id / rule | what it means here | consequence for a candidate |
|---|---|---|
| **ReqMode1** (what this solves) | The cost is *not knowing which mode one is in*, so a person types, sees something odd, deletes and retypes. Not typing speed. | A repair on the wrong script is the cost to price; a feature that adds new mode bookkeeping can itself create the "not knowing" cost. |
| **ReqMode2** (one IM, binary language) | Hunmin has one IM with a binary `hangul\|latin` language state; Hangul layouts and Latin layouts are chosen inside those two modes. | A third language/mode value collides with the binary invariant unless it is orthogonal state, and even then it needs a requirement decision. |
| **ReqMode3** (single engine-owned rule) | One judgement rule owned by one component; two frontends must never answer differently on the same word. | A per-frontend heuristic or per-frontend history store violates this; engine-layer state/data can satisfy it if the same contract reaches all frontends. |
| **ReqMode4** (judgement moment) | Judge once at the end of the composition buffer; space or symbol terminates the buffer; word cap 256 B; symbol stays in delivered text. | A span fix must preserve when judgement happens and what bytes the client receives; `자동변환` exposes a layout collision inside this rule. |
| **ReqMode7** (ambiguity keeps the current mode) | If both readings are valid or both invalid, keep current mode; errors in both directions are symmetric. | Making absence from the English list positive Hangul evidence changes the symmetric rule; so does suppressing one direction. |
| **ReqMode8** (the two validities) | `english_valid` is a dictionary lookup (hunspell `en_US` plus a user dictionary); `hangul_valid` is a syllable-structure test over modern (or widened 옛한글) sets; switch only when exactly one is valid. | `open`+`code` being two words does not make `opencode` one; structural Hangul validity is not lexical Korean evidence. Changing either definition is a requirement change. |
| **ReqMode9** (short words) | Fewer than three key inputs are not judged (`JUDGE_MIN_KEYS`). | `pwd` is exactly three keys; the guard does not prevent its switch. |
| **ReqMode13** (one on/off state, surfaces) | `autoswitch` is an engine-owned option; no per-frontend settings store; a key combination and UI surface expose the one value. | An explicit working-mode selector adds a new value/state/surface and needs a home and discoverability, not a second per-frontend copy. |
| **architecture §3** | The engine judges, the frontend performs the language switch; the layer is shared; ABI is append-only; frontends stay thin. | A model of recent typing, platform context, or user history needs an owner and a contract; context signals that exist only in frontends belong in the shared platform-free hint vocabulary/policy, not a per-frontend switch rule. |
| **data / one-idea rules** (`AGENTS.md`) | Layout behaviour is data, never code; no per-layout code in the core; data provenance and licence travel with every artefact; personal logs stay outside the repository. | A code-token list, Korean lexicon or model weights need provenance/licence and an owner; a fix must not encode `sin3-p2` in C. |

The tree's current data facts: the shipped English set is `libhunmin/data/modes/en-US.json`
with **118,150** entries (`meta.json` says 48,262 stems expanded one hunspell
suffix level to 118,173, 118,150 shipped; 23 not word-shaped); compound rules
and continuation classes are not applied. `docs/MODES-PRIOR-ART.md` records that
the readable Korean IMEs on this host (ibus-hangul, fcitx5-hangul, kime) have no
automatic script switch; this project's switch is a design choice with no Korean
precedent to inherit. The user dictionary ABI already exists
(`hunmin_buffered_preedit_load_user_words`, `..._add_user_word`), and the
2026-11-01 ruling says user words merge into the same English lookup. The
`libhunmin/data/krdict/` artefact is a Hanja extraction (34,142 entries whose
origin contains Hanja, CC-BY-SA 2.0 KR), not a general Korean-word lexicon.

## 2. Reproduction and root-cause check (fresh build)

Built in this worktree with llvm-mingw (`build-mingw`, commit `d09b478`):

```sh
cmake -S . -B build-mingw -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=C:/llvm-mingw-20261006-msvcrt-x86_64/bin/gcc.exe \
  -DCMAKE_CXX_COMPILER=C:/llvm-mingw-20261006-msvcrt-x86_64/bin/g++.exe
cmake --build build-mingw
```

`MSYS_NO_PATHCONV=1` is required on this host when passing `/update` or `/quit`
as an MSYS bash argument (otherwise the shell rewrites the argument to a Windows
path). The shared layer is driven with `hunmin-sim --judge --autoswitch 1
--start-latin` (`--layout sin3-p2 --latin us-qwerty`). The simulator prints raw
conjoining jamo; frontends precompose to modern syllables. The exact keys for
`자동변환` were generated from the layout automaton with the tree's own
`tools/jamo-keytable.py` (not hand-derived).

| case | exact command (common prefix omitted) | actual result from this build | root-cause finding |
|---|---|---|---|
| **1. `자동변환` on sin3-p2 in Latin mode** | `--layout sin3-p2 --latin us-qwerty --judge --autoswitch 1 --judge-hold 0 --start-latin --keys 'lfuva;tsm/fs ' --trace` | delivered **`자동;ㅋㄴ환`**, `judged=["hangul"]`, `mode_after=hangul`; key trace: `;` commits `자동;` and judges; following keys `tsm/fs` are then processed in the new Hangul mode | **Confirmed, with a correction to the historical wording.** The keys `l f u v a ; t s m / f s` produce `자동변환` in Hangul mode (control: without `--start-latin`, delivered `자동변환`, `judged=[]`). In Latin mode `;` is punctuation on `us-qwerty` but a jamo key on `sin3-p2`; `trailing_symbol_bytes` sees the Latin `;` in the word buffer, splits and judges before the symbol, and `keys_push` is skipped for the symbol key (`if (!ended_by_symbol)`), so the Hangul reading only sees `lfuva` (`자동`). The historical note is right about truncation/key-log omission, but two further effects are part of the failure: the boundary is fired **mid-eojeol** and the mode switch applies to the remaining keys (`tsm/fs` becomes `ㅋㄴ환`), so the already-delivered text is `자동;ㅋㄴ환`, not merely "the whole word was not recognised". |
| **2. `opencode` not English** | `--layout sin3-p2 --latin us-qwerty --judge --autoswitch 1 --judge-hold 0 --start-latin --keys 'opencode '` | delivered **`ᄎᆞᆸ세칩`** (frontend: Hangul syllables), `judged=["hangul"]`, `mode_after=hangul`; key trace shows the Latin word buffer becomes `opencode`, then the boundary judges Hangul | **Confirmed.** Exact whole-token lookup in `libhunmin/src/wordset.c` (`hm_wordset_has`); `open` and `code` are each in the shipped list, `opencode` is not; `meta.json` says compound rules/continuation classes are not applied; `english_valid=false`, the sin3-p2 replay is syllable-valid, so `hangul_valid=true`. The same keys in a command line reproduce the same result (additional maintainer case): the layer sees only the keys and has no prompt/application context. |
| **3. shell token flips to Hangul** | `--layout sin3-p2 --latin us-qwerty --judge --autoswitch 1 --judge-hold 0 --start-latin --keys 'pwd ' --trace` | delivered **`퍟`**, `judged=["hangul"]`, `mode_after=hangul` | **Confirmed.** `pwd` is absent from the 118,150-entry list; its keys replay to a well-formed modern syllable (`hangul_valid` true). The formula in `judge_boundary`: `english_valid=false && hangul_valid=true` returns the Hangul reading. `pwd` is three key inputs, exactly at the ReqMode9 guard floor (`keys < 3` does not exempt it). `kubectl`/`sudo`/`cmake`/`fifa` are also absent from the shipped set; the failure is not specific to one word. |
| **4. `/update` swallowed** | `MSYS_NO_PATHCONV=1 ... --layout sin3-p2 --latin us-qwerty --judge --autoswitch 1 --judge-hold 0 --start-latin --keys '/update ' --trace` | delivered **`/update`**, `judged=[]`, `mode_after=latin`; first key trace: `{"in":{"ch":"/"},"commit":"","preedit":"/","consumed":true}`; all character keys `consumed:true`, space declined | **Confirmed.** In Latin mode the active layout is `us-qwerty`, where `/` maps to literal `/`; the layer holds it in the word buffer and reports it consumed. All four frontends consume a `used` key: fcitx5 `if (used) keyEvent.filterAndAccept()`, TSF test-phase peek `eat = TRUE` (and the down feed), IBus returns `used`, Android returns `used`. The host therefore never receives the raw `/` keydown that opens a command palette; it receives `/update` only later at the boundary (after the space). The failure is key ownership, not language judgement. |
| **5. `/quit` inside opencode (additional real case)** | same command with `--keys '/quit '` | delivered **`컈듴`**, `judged=["hangul"]`, `mode_after=hangul`; slash key `consumed:true` | **Confirmed as a combination of 3 and 4.** `/` is consumed (loss of the host palette/raw slash), and the full token `/quit` is absent from the English set while its sin3-p2 Hangul reading is structurally valid, so the boundary switches to Hangul. The TUI context is not in the key-event stream. |
| control | `--layout sin3-p2 --latin us-qwerty --judge --autoswitch 1 --keys 'lfuva;tsm/fs '` (starts Hangul) | delivered **`자동변환`**, `judged=[]`, `mode_after=hangul` | Confirms the same keys do compose the intended Hangul word; the Latin-mode failure is the symbol split/mode flip, not the layout's ability to type the word. |

The four issue failures and the two additional cases are therefore reproducible
on the current tree; none needs an unbuilt feature to explain it, and none is a
verdict about which fix to choose.

## 3. What the shared stream can observe, and what it cannot

The shared layer receives the frontend's mapped `hunmin_key_event` (`base`,
`shift`, `mods`, `id`) plus `language_key` on the Han/Eng key. It holds the
current composition buffer and the engine's current language state. It can also
observe recent keys/commits/boundaries within the session if the layer keeps
them; today it keeps only the current span's keys and word buffer. It cannot see
the active application/window, the line start, Enter/line breaks (they arrive as
named keys or pass-through, not as editor state), surrounding text, the shell
prompt, or whether the person is in a terminal/TUI/editor. The frontends do
receive some platform facts already — Android `EditorInfo.inputType`/flags,
Windows TSF `GUID_PROP_INPUTSCOPE`, fcitx5 `CapabilityFlags`, IBus
`set-content-type` purpose — which are mapped into the shared
`hunmin_editor_hint` vocabulary for bypass/presentation; those are field
purposes, not active-app identity, and terminal support is uneven (fcitx5 and
IBus map a terminal hint; TSF's terminal table is unmeasured; Android has no
terminal purpose). Per-app/window/surrounding-text signals would be new
frontend work with platform-specific availability and privacy cost, not an
existing key. The read-only personal traces on this host confirm the limit:
they contain keys and engine events, not application/prompt labels.

The two additional observed cases make this boundary concrete: a person knows
the difference between a command line, the opencode TUI, a C++ file and a
document; the engine receives only the same letters and punctuation in all four.
A slash at a shell prompt and a slash inside a Hangul word's sin3-p2 key span
are the same shared `base` value `/`; only context or a user signal can separate
them.

## 4. Fresh probe: content-only signals on the cases and natural traces

Tool added for this analysis (no engine change):
`tools/domain-signal-probe.py`. It has `--selfcheck` and was run from this
worktree against `build-mingw/hunmin-sim.exe`:

```sh
PYTHONIOENCODING=utf-8 python3 tools/domain-signal-probe.py --selfcheck
PYTHONIOENCODING=utf-8 python3 tools/domain-signal-probe.py \
  --sim build-mingw/hunmin-sim.exe \
  --trace C:/Users/pc/AppData/Local/Hunmin/trace/windows.trace \
  --trace C:/Users/pc/hunmin-measurements/367-2026-12-18/e3.trace \
  --out build-mingw/domain-signal-probe.json
```

The report contains aggregate counts only; no personal word is printed or
written to the commit. Its `.meta.json` records source hashes, method and
exclusions outside the committed document. The two traces analysed are the
existing personal traces on this host:

| trace | platform / layout / origin | snapshot sha256 (short) | events | word slots (Hangul / Latin / mixed) | other non-empty slots |
|---|---|---|---|---|---|
| `windows.trace` | win32 TSF, `sin3-p2-basic`, personal key trace started 2026-12-18 (live file; snapshot at analysis time) | `05ccec2ecc76…` | 24,575 | 2,378 (2,289 / 51 / 38) | 53 |
| `e3.trace` | Android, `sin3-p2`, usage-eval-2026-12-05 | `6b66dbb40c79…` | 6,862 | 101 (98 / 3 / 0) | 2 |

Method: each trace is parsed once; the Windows trace uses the accepted-word
model (Hangul from the in-flight preedit while Hangul mode is active, Latin
from accumulated committed/forwarded Latin characters, boundary on
space/Enter/named/declined key; 2,521 slots, 2,431 non-empty). This
supersedes the first draft's natural-trace slot counts, which used a commit-only
slot and missed preedit-only Hangul words and split declined Latin characters
into separate slots; the correction is recorded here and in the tool. The
Android trace has no `mode` field and keeps the commit-only fallback. Each
slot's keys are rendered on the Latin layout (`--batch --layout us-qwerty`) and
replayed from Latin mode through the current judgement
(`--judge-batch --start-latin`). That replay is a **proxy** for the
false-positive surface of a content signal, not an observed user intention. The
traces are not a shell/code corpus and are not a representative sample; they
are the natural text available locally.

### 4.1 The case features

| case | Latin reading of keys | Hangul reading of keys | `dictionary_exact` | `compound_split` | `code_punct` | `leading_marker` |
|---|---|---|---|---|---|---|
| `자동변환` keys | `lfuva;tsm/fs` | `자동변환` | no | no | **yes** | no |
| `opencode` | `opencode` | `ᄎᆞᆸ세칩` | no | **yes** (`open`+`code`) | no | no |
| `pwd` | `pwd` | `퍟` | no | no | no | no |
| `/update` | `/update` | (not syllable-valid) | no | no | **yes** | **yes** |
| `/quit` | `/quit` | `컈듴` | no | no | **yes** | **yes** |

The table exposes the central collision: a content signal that keys on ASCII
punctuation in the Latin reading (`code_punct`) sees `;` and `/` in
`자동변환`'s real key span; on sin3-p2 those are jamo keys. A signal that keys
on dictionary membership or compound splitting does not see `pwd` at all, and
only compound splitting sees `opencode` among the three non-slash cases.
`leading_marker` describes `/update` and `/quit` but is also the signal that
would intercept a leading `/` key on sin3-p2; whether that costs a Hangul word
is measured below.

### 4.2 Natural trace results

| measure (windows.trace / e3.trace) | value | reading |
|---|---|---|
| Hangul word slots | **2,289** / **98** | Accepted-word slots where the final script is Hangul; 2,378 total word slots in Windows (2,289 Hangul / 51 Latin / 38 mixed). |
| Hangul words whose Latin-layout rendering contains ASCII code punctuation | **522 / 2,289 (22.8%)** and **43 / 98 (43.9%)** | On sin3-p2, punctuation keys are jamo keys; a `code_punct` signal on the rendered Latin reading fires on about a fifth of natural Hangul words in Windows and 43.9% in the small Android trace. |
| Hangul words whose Latin rendering starts with code punctuation / slash | starts code punctuation: **224 / 2,289 (9.8%)** and **0 / 98**; starts slash: **15 / 2,289 (0.66%)** and **0 / 98** | A broad leading-punctuation pass-through would intercept 9.8% of Windows Hangul words; a slash-only rule sees 0.66% (15 words). Both are much narrower than all punctuation, but not zero. |
| Hangul words where baseline ReqMode8 from Latin would switch to Hangul | **1,641 / 2,289 (71.7%)** and **6 / 98 (6.1%)** | Proxy risk population: Hangul words whose key replay from Latin mode is judged Hangul by the current rule. |
| ... of those, Latin rendering contains code punctuation | **237 / 1,641 (14.4%)** and **5 / 6** | A blanket "code punctuation means keep Latin" signal would suppress 14.4% of the baseline Hangul switches in Windows and 5/6 in Android. |
| ... of those, Latin rendering starts with code punctuation / slash | starts code punctuation: **165 / 1,641 (10.1%)** and **0 / 6**; starts slash: **10 / 1,641 (0.61%)** and **0 / 6** | A slash-only pass-through is narrow on these natural words; broad punctuation is ~10% of baseline switches. |
| Hangul words whose Latin rendering is an exact dictionary word | **149 / 2,289 (6.5%)** and **0 / 98** | These are *false negatives* for a dictionary-only Latin→Hangul switch: in Latin mode ReqMode8 sees both readings valid and keeps the current mode rather than switching to Hangul. |
| Hangul words whose Latin rendering compound-splits into two dictionary words | **57 / 2,289 (2.5%)** and **0 / 98** | Compound-split expansion has a 2.5% whole-word false-positive surface on these natural Hangul renderings (and more at prefix level; see the #424 feature note). |
| Latin word slots | **51** (31 exact dictionary, 20 unknown, 5 unknown compound-split, 6 with code punctuation, 1 leading marker, 1 digit, 12 internal uppercase, 13 repeat occurrences) and **3** (2 dictionary, 1 unknown compound-split) | Windows has more Latin material than the Android trace but it is still small; `opencode`/`pwd` are absent from both captures. |
| Recent-window `code_punct` over previous 3 delivered word tokens | Hangul: **58 / 2,289 (2.5%)**; among the 1,641 baseline-switch risk tokens: **43 / 1,641 (2.6%)**; Latin: **5 / 51** | On delivered-word tokens, punctuation in the previous three words is rare in this capture; it is not a reliable show trigger and has low coverage. |
| Recent-window `code_punct` over previous 3 **raw key Latin renderings** | Hangul: **1,222 / 2,289 (53.4%)**; risk: **865 / 1,641 (52.7%)**; Latin: **19 / 51** | Raw jamo keys carry punctuation on more than half the Hangul words; a raw-key window would fire on almost every other natural Hangul word. |
| History repetition | word slots **2,378**, distinct tokens **1,363**, repeat occurrences **1,015 (42.7%)**; Latin repeats **13 / 51** | Repetition is common overall; for Latin slots only 13/51 occurrences repeat, and 31/51 are already in the shipped dictionary. Repetition alone does not say which token is safe to learn. |
| Natural trace slot length / empty context | 2,521 total slots, 2,431 non-empty, 53 punctuation/digit-only; e3 187 / 103 / 2 | Most slots are boundaries/empty; a history-based signal has to define what counts as a token and how deleted text is treated. |

The probe's raw cases also show that `opencode` and `pwd` have no distinguishing
content feature among `code_punct`, `digit`, `leading_marker` or
`internal_upper`; only dictionary/compound/history/context/mode separates them.
The existing personal traces cannot estimate help on shell prompts because they
contain almost no shell/code tokens (and none of the failing tokens), so the
positive side of the recent-window/context signals remains unmeasured rather
than rejected. `tools/typing-rework-analyze.py` can report suspected rework
episodes, but these older captures lack the `judged` field, so episodes cannot
be attributed to an engine rewrite from the log alone. This is evidence for
the learning-feedback option's data requirement, not a measurement of its
benefit.

## 5. Re-review of the 2026-10-05 coding-corpus exclusion

`wiki/decisions/2026-10-05-closed-questions.md` §2 records the maintainer's
2026-10-05 ruling on the proposed coding corpus (repos with Korean comments or
strings): *"이건 그냥 궁금해서 한거니, 제외."* — no corpus would be built, and no
document needed to record the register gap. The 2026-11-21 session requested a
re-review without reversing it (a ruling is not closure).

**What this re-review found (finding, not a reversal):**

- The earlier exclusion was a scope/curiosity ruling, not a finding that
  developer mixed-language behaviour does not exist. It stands until the
  maintainer changes it.
- The two additional real cases (`opencode` in a command line, `/quit` in
  opencode) are direct evidence that the command-line/TUI/code-switching
  register contains failures this analysis is about. They are `reported`
  observations reproduced through the engine (`engine-measured` for the key
  behaviour), but they are not a frequency: no corpus, sample frame or
  denominator was collected here, and the existing personal traces are not a
  coding corpus (Windows: 2,378 word slots, only 51 Latin slots and 6 with
  code punctuation; Android: 3 Latin slots).
- The coding-corpus question therefore remains open *as a measurement
  question*, not as an unqualified need: if the maintainer wants a
  code/command-line frequency estimate (e.g., how often `opencode`, paths,
  flags and slash commands occur in typed developer text), it needs a defined
  sampling frame, consent and licence review (the corpus terms in
  `docs/MODES-MEASUREMENT.md` §4 apply; bulk corpora stay outside the
  repository; existing AIHub/namu sources have redistribution limits). If the
  maintainer wants only the concrete failures, the observations already in
  this document are enough to drive an experiment; no new corpus is required.
- No corpus was built or imported for this analysis, no personal log was
  committed, and the exclusion is not reversed here.

## 6. Alternatives, fresh from the failures

The four failures separate into three engine/report problems and one evidence
problem, plus the observed command-line/TUI context gap:

1. **Span integrity / key log** (`자동변환`): a key that is jamo on the Hangul
   layout and punctuation on the Latin layout splits the word and is dropped
   from the slot log.
2. **Key ownership** (`/update`, `/quit` slash): a mapped key is consumed by the
   engine before the host sees the raw event.
3. **Evidence symmetry / dictionary coverage** (`opencode`, `pwd`, `/quit`
   judgement): absence from a closed English list is treated as positive
   evidence for Hangul, while structural Hangul validity is not a lexical word
   test.
4. **Context visibility** (`opencode` in a command line, `/quit` inside the
   opencode TUI): the shared key stream does not carry the prompt, TUI, editor
   or active application.

The alternatives below are not a four-way domain classification and do not
assume one is needed. In each entry, "constraints" means ReqMode2/3/13,
append-only ABI and frontend thinness unless stated otherwise. A
recommendation is not a verdict; §8 lists the open decisions.

### ALT-FIX-span — layout-aware span and key-log completeness (non-inference)

- **Information used:** the current key span, both layout readings and the
  layout key map already in `libhunmin/data/layouts/`; no context or history.
- **Behaviour change:** when a consumed key is a symbol in the active Latin
  layout but a composing key on the Hangul layout, do not terminate/judge the
  buffer mid-eojeol; keep the key in the slot log and judge the full span at the
  real boundary. Preserve ReqMode4 for genuine punctuation and the delivered
  symbol. No new mode/state.
- **Constraints:** preserves ReqMode2, ReqMode3 (single layer/engine rule),
  ReqMode13 (no new setting) and ABI; requires a ReqMode4 interpretation/tests
  if the rule for which symbol ends a word changes. Per-layout behaviour must
  come from layout data/derived properties, never a `switch` on layout id
  (one-idea and no-per-layout-code rules). Fixes `자동변환` with no domain
  inference.
- **Privacy / consent:** none (keys already handled).
- **Latency / cost:** one extra layout/key classification per key or boundary;
  small C change + tests; likely no ABI. Needs careful cases for `hello.`,
  `test.`, digit runs and symbols that are punctuation in both layouts.
- **Data provenance / licence:** no new data; uses existing layout JSON.
- **Failure modes:** must not delay diagnosis/commit beyond ReqMode4; a layout
  pair without jamo/punctuation collision should be unchanged; a symbol that is
  genuinely intended punctuation at the end of a word must still terminate.
- **Evidence that would support:** `자동변환` keys produce `자동변환` from Latin
  mode; `hello.`/`test.` and existing `judgement-r8` symbol cases stay
  unchanged; the natural-trace risk surface (522/2,289 = 22.8% punctuation-bearing
  Hangul renderings, 237/1,641 = 14.4% of baseline switches) is handled without
  false splits. Evidence that would reject:
  no data-driven way to distinguish a jamo-punctuation collision from genuine
  punctuation without changing ReqMode4 semantics beyond an acceptable ruling.

### ALT-FIX-prefix — host-owned leading prefix keys (non-inference key ownership)

- **Information used:** the current key span at word start (no composing word,
  active Latin layout) and a key-class rule for host prefix keys (e.g., leading
  `/` for command palettes), or a declared layout key class; no application
  context.
- **Behaviour change:** pass the raw prefix key to the host and treat it as a
  boundary instead of consuming it into the Latin word buffer; a later token is
  judged as its own word. Fixes `/update` palette loss and (because `quit` is in
  the dictionary) makes `/quit` stay Latin at the boundary; does not fix
  `자동변환`, `opencode` or `pwd`. A narrow slash-only rule vs a broader
  punctuation pass-through is a parameter; no third language mode needed.
- **Constraints:** preserves ReqMode2/3/13 if the rule lives in the shared
  layer (not a per-frontend table) and uses existing layout/data; may need a
  ReqMode4/ReqMode13 option or a requirement decision for "host-owned keys",
  and frontends must not filter a declined key. No new ABI unless a new option
  name/symbol is ruled.
- **Privacy / consent:** none.
- **Latency / cost:** tiny predicate at key start; tests across frontends; a
  new data/option contract if configurable.
- **Data provenance / licence:** none if derived from key/state; a data-driven
  prefix list needs schema/provenance.
- **Failure modes:** any broad pass-through intercepts real Hangul words whose
  first key is `/` or another jamo punctuation key on sin3-p2. Measured natural
  exposure: slash-first **15 / 2,289 (0.66%)** Windows Hangul tokens (0/98
  Android); broad leading-punctuation **224 / 2,289 (9.8%)** Windows tokens
  (0/98 Android), so a broad rule is riskier than slash-only. It also cannot know whether a
  leading `/` is a comment/division operator in an editor or a path in a
  prompt without context; opencode's TUI `/quit` may be affected differently
  from a shell prompt.
- **Evidence that would support:** `/update` and `/quit` reach the host as raw
  slash events while `hello.`/Hangul tokens still deliver unchanged; a
  trace/case set with slash-initial Hangul words and slash commands. Evidence
  that would reject: the rule suppresses legitimate Hangul starts at an
  unacceptable rate or a requirement ruling forbids changing key ownership.

### ALT-FIX-lexicon — compound lookup / dictionary expansion (current span)

- **Information used:** the current Latin token and the shipped English list
  (current span only).
- **Behaviour change:** when `english_valid` is false, allow a bounded
  decomposition of the token into known dictionary words (e.g.,
  `open`+`code`); optionally add a vetted code/command vocabulary. Fixes
  `opencode`; does not fix `pwd` unless a list contains it; does not fix
  `자동변환` or slash ownership. Changes the definition of ReqMode8's English
  dictionary lookup (a requirement change), and any added list changes
  data/licence/provenance.
- **Constraints:** ReqMode2/3/13 and ABI can be preserved (engine rule/data);
  ReqMode8's dictionary wording and `meta.json`/provenance need ruling if the
  lookup is expanded. A compound splitter is engine logic, not layout code.
- **Privacy / consent:** none.
- **Latency / cost:** bounded token splitting per boundary (small, but test
  worst case); no model; vocabulary curation and maintenance if shipped.
- **Data provenance / licence:** compound splitting uses existing `en-US`
  forms (SCOWL permission notice, BSD `.aff`; `modes/LICENSE.md`); a new word
  list needs source, licence and a generator like `tools/en-us2data.py`. A user
  dictionary already uses this path.
- **Failure modes:** over-splitting could make a non-word `english_valid`
  (false Latin) and suppress a legitimate Hangul switch; this probe found
  **57 / 2,289 (2.5%)** compound-split hits on natural Hangul Latin
  renderings (0/98 Android), so a small but non-zero false-positive surface
  exists even at whole-word level.
  It leaves arbitrary identifiers untouched (`pwd`, `kubectl`, new commands).
- **Evidence that would support:** measured coverage on a representative code
  corpus and existing judgement goldens, with false-split rate on Hangul and
  English nobs; `open`+`code` case and existing golden cases green. Evidence
  that would reject: splits produce false Latin on natural words or the
  requirement's dictionary definition is to stay exact.

### ALT-FIX-evidence — evidence-symmetry / positive-Hangul-evidence rule

- **Information used:** the current span's two readings; optionally a Korean
  lexical resource as positive evidence; no context/history.
- **Behaviour change:** stop treating "absent from the English list" as
  sufficient positive evidence for Hangul; require either a Korean-word
  lookup / confidence or keep the current mode when the Latin token looks like
  a word/code token. This can fix `opencode`, `pwd` and `/quit` switching while
  preserving `자동변환` after ALT-FIX-span. Requires a ReqMode7/ReqMode8 ruling
  because it changes the symmetric formula/definitions; `hangul_valid` is
  currently a structure test, not lexical evidence.
- **Constraints:** ReqMode2/3/13 can be preserved if one engine rule; but
  ReqMode7/8 requirements must change; ABI may be unchanged if internal.
- **Privacy / consent:** if a Korean lexicon is introduced, check its licence
  and locality; no personal data required.
- **Latency / cost:** a second lookup per boundary if a lexicon; data size and
  provenance; no model initially.
- **Data provenance / licence:** no Korean word list exists in the tree.
  `krdict` is a Hanja-bearing extraction (34,142 entries, CC-BY-SA 2.0 KR)
  isolated for ShareAlike, not a general Korean eojeol lexicon; a new Korean
  list would need its own provenance/licence/isolation and doctor checks.
- **Failure modes:** suppresses legitimate Latin→Hangul auto-switch for Korean
  words absent from the lexicon/not in the list; the natural trace proxy shows
  **1,641 / 2,289 (71.7%)** Hangul tokens would be baseline Latin→Hangul
  switches in the Windows sample, so a blanket abstain is not free; 149/2,289
  (6.5%) already fail to switch because their Latin rendering is a dictionary
  word. Requiring Korean lexical
  evidence needs coverage measurement before it can be a fair symmetric rule.
- **Evidence that would support:** a data source with measured coverage on
  Korean/English mixed typing and a gate that keeps incorrect switches within
  the repair-keystroke model; existing `judgement-r8` symmetric cases reviewed.
  Evidence that would reject: Korean lexical coverage cannot be obtained under
  acceptable licence/size, or measured loss of correct switches is too large.

### ALT-DATA-user — explicit user dictionary / reviewed personal vocabulary

- **Information used:** history/user data supplied or reviewed by the person
  (a plain-text word file, or a script-generated candidate list the person
  reviews); no domain inference, no platform context. A variant adds automatic
  learning of kept/repaired tokens to session or persistence (new state/store).
- **Behaviour change:** adding `opencode`, `pwd`, `kubectl`, `/quit` (if the
  leading slash remains part of the token in the current layer) to the user
  word set makes the Latin reading `english_valid`, so ReqMode8 keeps the
  current mode; fixes F2/F3 for declared words only. Requires user action
  (first occurrence still fails); automatic learning would require persistence,
  deletion/editing path, consent and a resource reset.
- **Constraints:** explicit user dictionary already exists in ABI
  (`hunmin_buffered_preedit_load_user_words`, `..._add_user_word`) and is the
  ruled answer to the dictionary gap; preserves ReqMode2/3/13 if the file path
  is a frontend-independent input and no per-frontend state copy is created.
  Automatic learning would add new engine/session state and a frontend write
  path; needs a requirement/ruling and privacy rules.
- **Privacy / consent:** explicit file is local and person-controlled; avoid
  auto-collecting keystrokes or logging; a reviewed trace-derived dictionary
  stays outside the repository (per `docs/USABILITY-0.4-PLAN.md` §4 and the
  personal-trace rules). Automatic learning needs opt-out/reset and disclosure.
- **Latency / cost:** load/merge at session start; small file; UI/import path
  and discovery cost; automatic learning adds write/storage cost.
- **Data provenance / licence:** no shipped third-party data; user-owned text.
  A tool that derives candidates from a trace must not hardcode personal paths
  (arguments only) and must write provenance/aggregate meta outside the repo.
- **Failure modes:** manual maintenance; stale/incorrect words; preserves a
  wrong entry; does not solve span/key-ownership failures; automatic learning
  can learn a mis-switch as "resolved" if the user keeps it, and a word can
  hide a real Hangul intent. Probe repetition exposure: 1,015/2,378 word
  occurrences repeat in the Windows trace (42.7%), but 31/51 Latin slots are
  already dictionary hits; the Android trace's only unknown Latin token was
  compound-splittable. The shell-history measurement in
  `wiki/raw/measurements/2026-11-27-personal-rewrites.md` recorded rewrites
  concentrated in a small set (`opencode` 60, `kime` 10, `pwd` 8, `mpv` 8,
  etc.) and verified that adding `pwd` to the user dictionary stops that
  switch, which is the strongest existing evidence for the lever.
- **Evidence that would support:** a small measured user-word set reduces
  judged-then-reverted rewrites on a personal trace without adding new wrong
  switches; an easy import/review path; if automatic, edit-distance/repair
  attribution confirmed with the personal-log model. Evidence that would reject:
  first-occurrence failures dominate or users do not maintain the file.

### ALT-CTX-recent — recent-window content constraints (no persistence)

- **Information used:** current span plus a bounded ring buffer of recent
  tokens/boundaries/symbols in the same session (no app context, no file
  history).
- **Behaviour change:** bias evidence when recent tokens are code/shell-like
  (e.g., suppress Latin→Hangul switch or prefer Latin for unknown tokens), and
  keep normal symmetric judgement in prose. Additions: internal layer state
  with a defined reset on mode toggle/session; no ABI if internal, but a new
  state/contract and requirement clarification (ReqMode13's one-state wording
  concerns the on/off value, not this buffer; still needs an owner/reset rule).
  A narrower variant uses only the current span's shape, which this probe shows
  misses `pwd` and `opencode` and conflicts with sin3-p2 punctuation keys.
- **Constraints:** ReqMode2/3/13 can be preserved if owned by the shared layer,
  no frontend store; ReqMode8 evidence model changes; ABI may be unchanged if
  no new option/symbol is exported; adding a second state invites a
  requirement decision. Does not solve `자동변환` span bug or `/update` raw
  slash unless combined with ALT-FIX-span/ALT-FIX-prefix.
- **Privacy / consent:** recent typed tokens stay in memory only; define
  clearing on reset and never persist/log; still observes content locally.
- **Latency / cost:** ring buffer and feature tests per key/boundary (small CPU
  cost, no model); tests for state resets across frontends; one more rule to
  keep identical on fcitx5/IBus/TSF/Android.
- **Data provenance / licence:** none if features only; any code/command
  wordlist would need provenance (see ALT-FIX-lexicon).
- **Failure modes:** recent punctuation is not discriminative — our probe
  measured previous-3 delivered-token code-punctuation on only **58/2,289
  (2.5%)** Hangul words and **43/1,641 (2.6%)** of the baseline Latin→Hangul
  risk tokens in the Windows trace (sparse, low coverage), while the raw-key
  window hits **1,222/2,289 (53.4%)** and **865/1,641 (52.7%)** because jamo
  keys are punctuation on us-qwerty. A context change (window/app) can happen
  with no key event to reset the window; first command `opencode` has no recent
  code tokens; no shell/TUI trace exists here to estimate positive precision.
  It can make the same key sequence switch differently depending on previous
  typing, which is a new expectability cost.
- **Evidence that would support:** a trace of real shell/TUI sessions with
  intent labels showing a high-precision window feature (few false positives
  on Korean prose) and reduced repair keystrokes; evidence that would reject:
  the observed false-positive exposure in this probe or failure to reset at
  context changes.

### ALT-CTX-platform — platform/editor context (app, field, terminal, surrounding text)

- **Information used:** active app/window/focus, editor/field purpose,
  terminal/TUI identity, selected text/surrounding text, line state; read by
  each frontend and translated to a shared platform-free hint/policy or a
  shared key contract.
- **Behaviour change:** e.g., in a terminal/command context pass prefix keys
  raw and keep Latin; in a code editor/field prefer Latin for code-shaped
  tokens; in prose keep symmetric judgement. Fixes command-line/TUI cases only
  where the platform exposes a trustworthy signal; not `자동변환` span or
  `/update` if the signal is absent/unreliable. Requires new frontend signal
  tables/policies (existing `hunmin_editor_hint` covers field purposes for
  bypass, but per-app identity and surrounding text are not currently wired on
  all three frontends; fcitx5/Tsf per-app hooks are absent in the tree, TSF
  terminal table unmeasured, Android has no terminal purpose, surrounding text
  is unavailable/unreliable on many hosts and fcitx5 is barred by design in
  `docs/DESIGN-FRONTEND.md`).
- **Constraints:** to preserve ReqMode3, the decision rule stays shared/pure
  and the frontend only reports its own signal (`docs/DESIGN-ANDROID-INPUT-HINTS.md`
  §1/§9 pattern); a new engine mode flag/ABI would violate the settled
  hint-engine-role direction unless ruled; cross-frontend equivalence
  (`docs/DESIGN-FRONTEND.md` §3) is at risk because platforms expose different
  facts; frontends stay thin by translating signals into one vocabulary.
- **Privacy / consent:** active app/window titles, process names and
  surrounding text are sensitive; need opt-in/consent, no logging, clear
  platform data policies; surrounding text collection is especially intrusive.
- **Latency / cost:** per-key or focus-change reads on each frontend; API
  availability/integration work across Windows TSF, X11/Wayland/fcitx5, IBus
  and Android; new tests per platform; not a single engine change.
- **Data provenance / licence:** platform APIs/documentation; no external
  corpus necessarily, but any per-app table needs provenance and
  maintainability.
- **Failure modes:** frontends disagree on the same word (violates ReqMode3);
  application misreports or changes input scope; TUI inside a terminal isn't
  the terminal's input purpose; active app is unavailable on Wayland/Android
  or changes at focus without a key; false field classification suppresses
  legitimate Hangul; privacy leaks. Lee et al. (CHI 2019 abstract) report 78%
  of observed Korean-English mode errors immediately after application
  switching, which is evidence for *potential* value but not evidence that
  this tree can read a reliable per-app signal.
- **Evidence that would support:** a platform table showing signal coverage
  and accuracy on the three frontends, measured reduction in wrong judgements
  and no cross-frontend divergence; evidence that would reject: platforms
  cannot expose the signal reliably or the privacy/consent cost is not
  accepted.

### ALT-MODE-explicit — user-selected working mode/profile

Two shapes were priced; they differ in how much they add to the contract:

- **Single explicit profile bit** (e.g., working mode `command/code` vs
  `prose`, or an orthogonal `Latin-preference` profile) selected by a shortcut
  and/or settings row, with a visible indicator. It changes the evidence/
  pass-through policy for that session/field but leaves the language state
  binary `hangul|latin`. It fixes `opencode`/`pwd`/slash cases **when the
  person has set the profile**; it does not fix `자동변환` span unless combined
  with ALT-FIX-span. A four-way switch/C++/Python/document selector would only
  differ behaviorally if each label maps to a different policy/data set; no
  measurement here supports four distinct policies (Petsanas/Barrett show
  domain labels are unstable; all coding contexts share the need to preserve
  Latin identifiers/punctuation and pass host prefixes, while document prose
  tolerates the symmetric rule). Recommendation, if this shape is chosen, is
  to test the smallest policy-bearing profile first and split only where a
  measured difference demands it.
- **Information used:** explicit user selection (shortcut/UI), optionally
  informed by recent input as a *recommendation* the person accepts; no
  automatic activity inference required.
- **Behaviour change:** engine-owned profile value selects among shared rules
  (e.g., keep Latin/no auto-switch in code/command profile; pass host prefix
  keys; normal symmetric rule in prose). Could use existing
  `hunmin_ic_set_option` interface with a new option name (no new symbol if
  the option parser accepts it, but an option contract/SPEC change), and a
  special-function chord/UI surface for the selector; the chord/function enum
  may require an append-only ABI addition. Needs persistence decision (engine
  session vs frontend store; ReqMode13 says no per-frontend state copy, so the
  engine value should be the one home and the UI reads it).
- **Constraints:** preserves ReqMode2 if profile is orthogonal to binary
  language; preserves ReqMode3 if the rule is shared/engine-owned; modifies
  ReqMode13 surface/state (adds a value + discoverability UI + shortcut);
  ABI append-only; frontend thinness; no per-layout code. It does not change
  the binary language invariant if designed as a profile rather than a third
  value; if implemented as a third `mode`, it violates ReqMode2 as currently
  written.
- **Privacy / consent:** local explicit selection; if recent-input
  recommendations use history, same privacy rules as ALT-CTX-recent/ALT-DATA-user;
  no collection needed for a manual selector.
- **Latency / cost:** negligible per-key latency; cost is UI/UX across three
  frontends (shortcut, discoverability, indicator, settings row), plus
  requirement/ABI decisions and tests; user must remember state (the exact
  cost ReqMode1 warns about if the indicator is not clear).
- **Data provenance / licence:** none for the selector; if per-domain word
  lists/tables are attached, each needs provenance/licence (and likely
  violates the "no per-layout/data bloat" caution if arbitrary).
- **Failure modes:** stale/wrong explicit mode creates errors in the opposite
  direction; a user who forgets to switch sees command tokens preserved in
  prose or Hangul switching in code; per-app memory is not provided so an
  explicit mode may follow the wrong field; a four-way selector adds choices
  with no measured behavior difference. Evidence that would support: a
  small field study/first-use test showing people discover and use a profile,
  and ternary/binary profile policies reduce judged-then-reverted rewrites on
  shell/TUI/code tasks; evidence that would reject: profile maintenance adds
  more manual interventions than the autoswitch it replaces or the indicator
  is not learnable.

### ALT-MODEL-lid — lightweight language identification at the boundary

- **Information used:** the current token (and optionally bounded recent
  context) through a lightweight character n-gram/LID model or a learned
  script/language classifier; no platform context or file history unless added
  deliberately. `docs/PLAN-0.5.md` has the intake row `P05-LID` (lightweight
  language identification at eojeol boundaries).
- **Behaviour change:** replace or augment ReqMode8's structural/dictionary
  pair with a model score at the boundary, possibly comparing both layout
  readings rather than judging only the rendered text; needs a way to score
  the Latin key string vs its Hangul reading. Changes the judgement rule
  (ReqMode3 owner stays engine; ReqMode7/8 requirement change; no new ABI if
  model is internal, but model/data adds repo/storage/latency and a new
  failure policy).
- **Constraints:** can preserve ReqMode2/3/13 if engine-owned and no
  per-frontend store; ABI append-only; frontend thinness; new requirement/SPEC
  entry + data provenance gate before any implementation (per P05-LID).
- **Privacy / consent:** local inference only; no user data upload; if
  personal adaptation is added, see ALT-DATA-user; model trained on external
  corpus needs licence/attribution and cannot copy upstream code.
- **Latency / cost:** reported LDE average 25.91 µs/inference on mobile in
  its abstract (not measured on this tree/Korean-English); model size/weights
  (fastText docs: 126 MB `lid.176.bin` / 917 kB `lid.176.ftz`), training data,
  integration and CPU budget; need measurement on host and device over the
  case set and `tools/ci-time-budget.sh` if tests are added.
- **Data provenance / licence:** fastText LID models advertised 176 languages
  and distributed under CC BY-SA 3.0 (fastText docs; trained on Wikipedia,
  Tatoeba, SETimes under CC BY-SA) — ShareAlike isolation/data review would be
  needed if shipped; LDE paper (Gothe et al. 2020) is IEEE, no code copied;
  training a model needs a licenced Korean-English/code corpus and documented
  exclusions. `libhunmin/data/krdict` is not a substitute lexicon.
- **Failure modes:** short tokens and code-switching are known weaknesses
  (the LDE abstract reports same-alphabet European/Indian languages and
  code-switched data; Caswell et al. 2020 and Ojo et al. 2025 report large
  domain/code-switching degradation); ASCII command tokens like `pwd` and
  `opencode` may be classified as Latin but Korean-intended ASCII keys may be
  mis-scored; a model can return confident wrong answers and needs an
  abstain threshold, which brings back the repair cost; model drift and
  per-language bias.
- **Evidence that would support:** a prototype on the four failures plus a
  new labelled case set and a natural trace/corpus, reporting precision/recall
  for both directions, repair keystrokes, latency/host+device, and licence
  provenance; evidence that would reject: no gain over dictionary + compound
  on the case set or unacceptable latency/false-positive cost on short tokens.

### ALT-UI-preview — preview/hint and explicit conversion instead of automatic rewrite

- **Information used:** the existing two readings and judgement; no domain
  inference or user history required. The person's action (accept/preview)
  becomes the explicit signal.
- **Behaviour change:** do not silently replace the composing word when the
  judgement is ambiguous/other-language; show the alternative reading as a
  preview/candidate (or offer a one-key smart-toggle/repair) and commit only
  when accepted, or provide a one-key conversion of the composing word. Uses
  the existing candidate/preview surfaces (the Hanja candidate path already
  exists on three frontends) rather than new activity state.
- **Constraints:** preserves ReqMode2/3 if one engine judgement/preview policy
  and shared layer; changes ReqMode8's automatic-switch behaviour and
  ReqMode11/12 interaction (requires a ruling/SPEC change); presentation is
  frontend-owned per `docs/DESIGN-FRONTEND.md` §3, so the three frontends must
  present consistently where it changes text? The decision of what to offer
  stays shared; ABI append-only if new candidate/display hooks needed.
- **Privacy / consent:** none new; local.
- **Latency / cost:** no model; preview/candidate UI cost and attention cost;
  tests of candidate path on all frontends; possible extra keystroke to
  accept.
- **Data provenance / licence:** none; prior art in `docs/MODES-PRIOR-ART.md`
  (Mozc F6–F10, Rime recognizer patterns, Korean Hanja path) and Lee et al.
  CHI 2019 abstract (Preview reduced mode errors 75.1%→41.3%; Smart-toggle
  saved typing cost); Petsanas et al. 2021 participants reported valuing
  indication over auto-replace. These are prior-art/abstract evidence, not a
  guarantee here.
- **Failure modes:** a hint can be missed; preview adds reading and selection
  time; a person may accept a wrong candidate; it does not by itself make
  `/` pass to the host unless combined with key ownership; it changes
  ReqMode8's "switch automatically" promise. Evidence that would support: a
  measured before/after on time-to-accepted-text and repair keystrokes with
  correct-text controls; evidence that would reject: preview/selection cost
  exceeds savings or users ignore hints/distracted (Petsanas notes two users
  preferred indication and occasionally disabled auto-replace).

### ALT-NONE — keep the current rule (status quo)

- **Information used / behaviour:** current engine rule, current dictionary,
  current layer.
- **What stays broken:** all confirmed failures in §2 — `자동변환` mid-word
  split/mode flip, `opencode`/`pwd`/`/quit` switches, `/update` raw slash
  swallowed, command-line/TUI failures. Current constraints are preserved and
  no new cost is added.
- **Evidence:** the reproductions above; `wiki/raw/measurements/2026-11-27-personal-rewrites.md`
  records the felt shell cost as rewrites concentrated in missing words, and
  the maintainer reported additional command-line/TUI failures on 2026-12-19.
- **Would change:** any maintainer ruling that the cost is acceptable (e.g.,
  relying on the existing user dictionary/off switch) or deciding to ship
  only the non-inference fixes first.

## 7. Cross-cutting comparison and what the measurements already rule in or out

- **No content-only feature tested here distinguishes all four cases without
  context**:
  - `opencode` is the only one of `opencode`/`pwd`/`/quit` caught by compound
    splitting; `pwd` has no punctuation/digit/compound signal at all.
  - Any `code_punct` rule on the raw Latin reading of sin3-p2 keys is
    dominated by the layout collision: 522/2,289 (22.8%) natural Hangul Latin
    renderings contain punctuation, and 237/1,641 (14.4%) baseline
    Latin→Hangul switches would be suppressed.
  - Recent delivered-token punctuation is sparse (58/2,289 Hangul words;
    43/1,641 risk switches) and raw-key punctuation is ubiquitous (1,222/2,289;
    865/1,641), so neither is a good content-only window on this trace.
  - Slash-only leading pass-through has a much smaller observed Hangul-start
    exposure (15/2,289 = 0.66% in Windows, 0/98 Android), while broad
    leading-punctuation pass-through is 224/2,289 = 9.8%; the trade is
    explicitly a parameter, not a settled design.
  - Compound splitting rescues `opencode` and has 57/2,289 (2.5%) whole-word
    false positives (0/98 Android; higher at prefix level), but it cannot
    rescue `pwd` or slash ownership and needs a ReqMode8 definition ruling /
    corpus measurement.
- **The non-inference engine fixes are smaller than the inference options**
  for the failures they target: ALT-FIX-span targets the exact span/key-log
  bug; ALT-FIX-prefix targets host key ownership; ALT-FIX-lexicon and
  ALT-DATA-user use existing dictionary/user-word paths. They do not need
  activity/domain inference, and they preserve the one-rule/one-IME
  architecture if kept in the shared layer.
- **The four-way domain taxonomy is not supported by measurements.** The
  failures are differences in *evidence* (dictionary/structural; key span) and
  *key ownership*, not in a measurable four-way task class. Domain labels have
  low human agreement in the cited domain study; our traces have no domain
  labels; shell/C++/Python share code punctuation/paths/flags and document
  prose shares mixed scripts and punctuation. If an explicit selector is
  chosen, a one-bit or policy-oriented profile should be measured before a
  four-way UI is justified; a recommendation layer can suggest a profile from
  recent input but should not silently decide without a ruling.
- **Platform context could be predictive but is expensive and uneven.**
  Lee et al. (CHI 2019 abstract) reported 78% of mode errors immediately after
  app switching; Petsanas et al. (2021) used active window + last three
  language identifications in a working Greek-English prototype. That supports
  the hypothesis, not this tree's ability to expose app identity on fcitx5/IBus/TSF/
  Android; existing field hints are a narrower, already-used seam.
- **Preview/smart-toggle has independent prior art showing auto-switch was
  ineffective for Korean-English** in Lee et al. (abstract): Preview reduced
  mode errors from 75.1% to 41.3%, while Auto-switch was ineffective. It
  changes the interaction promise rather than guessing better, and should be
  priced against the repair cost ReqMode11/12 already accepts.

## 8. Decision request (open questions for the maintainer; not a verdict)

The agent cannot make these rulings: they change requirements/data/state
contracts and the person's input experience. The options below are the
comparable choices; the recommendation is an input with a flip condition, not
a decision.

**1. What is being decided · why now.** Whether to rule which direction(s)
from §6 to authorize for implementation/measurement on #307, and whether the
2026-10-05 coding-corpus exclusion is revisited for a measurement. The four
issue failures and the two additional real cases are reproduced; without a
ruling they remain, and P05-DOMAIN/P05-LID cannot move past their gates
(no mode contract/REQ row exists).

**2. Options (grouped from §6; combinations are possible).**

| option | what the person feels | cost / what it changes | what it forecloses |
|---|---|---|---|
| **N — fix the non-inference engine defects first** (ALT-FIX-span + ALT-FIX-prefix + ALT-FIX-lexicon/ALT-DATA-user as ruled) | `자동변환` stays Hangul; `/update` reaches the command palette; `opencode` stops flipping; `pwd` still needs user words/evidence rule or explicit mode | C/layer changes + tests; ReqMode4/8 interpretations and maybe user/ui path; no new language mode; preserves ReqMode2/3/13, ABI mostly unchanged | does not add automatic context/domain adaptation; `pwd`/unknown identifiers remain unless data/rule/selector chosen |
| **E — explicit working profile** (start with one-bit policy profile; four-way only if measured) | a visible shortcut/indicator; user opts into command/code mode and it stops fighting them; must remember to switch; prose unaffected | new engine option/profile + UI/shortcut on frontends, requirement/ReqMode13 extension, possible ABI append; higher UI/user cost | avoids inference/data/model; does not learn from failures; adds mode-management cost and a stale-profile failure; four-way labels not justified yet |
| **C — content/platform inference** (recent-window and/or platform context, or LID model under P05-LID) | may feel magic when right, unpredictable when wrong; platform context needs permission/platform coverage; model adds data/latency | largest variance: recent window has measured prose false-positive risk; platform requires per-frontend signal work + privacy; model requires data/licence/latency; changes ReqMode8 evidence and likely ABI/data contracts | cannot be validated on shell/TUI data absent here; if platform signals unavailable, cross-frontend rule breaks ReqMode3; model/data provenance is a gate |
| **P — preview/hint + smart-toggle instead of silent auto-switch** | no surprise rewrite; sees an alternative/indicator and accepts or uses one-key repair; costs attention/one action | frontend presentation/candidate work, ReqMode8/11/12 requirement change; no new engine state or data inference | replaces automatic switching promise; still needs key ownership/span fixes for `/`/`자동변환`; leaves auto-switch OFF/repair path |

**3. What happens if nothing is decided.** The status quo (ALT-NONE) remains:
the failures in §2 stay reproducible, `opencode`/`pwd`/`/quit` keep switching,
`/update` keeps being swallowed, and the listed requirements keep their
current wording. The probe and reproduction results remain available as
inputs for a later ruling; no requirement/data/UI work proceeds.

**4. Recommendation and deciding fact (not a verdict).** Recommend ruling
**N first** — fix span integrity/key-log completeness and host-prefix key
ownership as narrow shared-layer changes, then use existing user words for
known `opencode`/`pwd`-class tokens and measure compound lookup under ReqMode8
before adding any inference or state. Deciding fact: every current failure is
reproduced by an engine/data/key-ownership mechanism without activity
inference, while the content-only signals measured on the natural traces
either miss `pwd`/`opencode` or false-positive on a substantial share of sin3-p2
Hangul renderings (522/2,289 = 22.8% code punctuation; 237/1,641 = 14.4% of
baseline switches; 57/2,289 = 2.5% compound split). This
recommendation would flip if (a) the maintainer accepts the added mode burden
and wants an explicit command/code profile to solve command-line/TUI cases, or
(b) a trace of real shell/TUI typing shows a recent-window/platform/LID signal
with acceptable false positives and latency, or (c) the maintainer prefers
preview/smart-toggle because silent auto-replacement is itself the cost to
remove.

**5. The answer needed.** One ruling naming which option(s) to authorize
(e.g., "N only", "N + E one-bit", "N + C", "P") and a yes/no on whether to
revisit the coding-corpus exclusion as a measurement request. If choosing E,
say whether a one-bit policy profile or a four-way selector is wanted; if C,
name whether recent-window, platform context or P05-LID model is measured
first.

**6. Confidence.** Reproductions and trace counts are `engine-measured` on
this host/build (with the personal-trace caveats in §4); prior-art claims and
their grades are listed in §9; cost/UI/benefit of unbuilt alternatives are
estimates, not measurements. The recommendation is the analyst's, not a
verdict; the maintainer decides.

## 9. Prior art and evidence grades

Evidence vocabulary follows `docs/MODES-MEASUREMENT.md` §5 rule 7;
`readable-prior-art` means read from readable sources (metadata/abstract/full)
and is not a claim about uninspectable systems. No upstream code was copied.

| source | what was read | licence / access | grade |
|---|---|---|---|
| Petsanas, Sintoris & Avouris (2021), "Dealing with Input Mode Confusion During Dual-Language Keyboard Use", 18th IFIP INTERACT, pp. 20–28, DOI `10.1007/978-3-030-85610-6_2` | **full author manuscript** (HAL `hal-04215497`): dictionary lookup for Greek/English; uses active window + last three language identifications; auto-replace without switching; 20-participant field study; two users preferred indication/underlining over auto-replace | author manuscript CC BY 4.0 (HAL); Springer version TDM terms | `readable-prior-art` |
| Lee, Lee & Lee (2019), "Diagnosing and Coping with Mode Errors in Korean-English Dual-language Keyboard", CHI 2019, DOI `10.1145/3290605.3300255` | **abstract only** (OpenAlex metadata; also cited in tree docs): 78% mode errors after app switching; Auto-switch ineffective; Preview reduced mode errors 75.1%→41.3%; Smart-toggle saved recovery cost | ACM proceedings (metadata/abstract read; no code copied) | `readable-prior-art` (abstract) |
| Gothe et al. (2020), "Language Detection Engine for Multilingual Texting on Mobile Devices", IEEE ICSC 2020, DOI `10.1109/ICSC.2020.00057` (arXiv:2101.03963) | **abstract only**: char n-gram + logistic-regression selector; 25.91 µs average inference on mobile; 94.5% Indian-language-in-Latin-script / 98% European code-switched; not Korean-English | IEEE paper (abstract read; no code copied) | `readable-prior-art` (abstract) |
| Joulin, Grave, Bojanowski & Mikolov (2016), "Bag of Tricks for Efficient Text Classification", arXiv:1607.01759; fastText language-identification docs | **abstract + official docs**: fastText classifier; `lid.176.bin`/`lid.176.ftz` 176 languages; model sizes 126 MB / 917 kB; trained on Wikipedia/Tatoeba/SETimes (CC BY-SA) | fastText models CC BY-SA 3.0 (docs); paper arXiv | `readable-prior-art` (abstract/docs) |
| Mave, Maharjan & Solorio (2018), "Language Identification and Analysis of Code-Switched Social Media Text", Workshop on Computational Approaches to Code Switching, DOI `10.18653/v1/W18-3206` | **abstract**: word-level LID on Hindi-English/Spanish-English; CRF 2–5 points over neural; code-switching patterns | OpenAlex records CC BY; ACL Anthology | `readable-prior-art` (abstract) |
| Caswell, Breiner, van Esch & Bapna (2020), "Language ID in the Wild: Unexpected Challenges on the Path to a Thousand-Language Web Text Corpus", COLING 2020, DOI `10.18653/v1/2020.coling-main.579` | **abstract**: held-out LangID accuracy vs human-judged ~5% for many low-resource web corpora; domain mismatch, class imbalance, language similarity | ACL Anthology (abstract read; licence not checked) | `readable-prior-art` (abstract) |
| Ojo, Kamel & Adelani (2025), "DIVERS-Bench: Evaluating Language Identification Across Domain Shifts and Code-Switching", arXiv:2509.17768 | **abstract**: performance degrades on noisy/informal inputs; code-switching benchmark; models struggle with multiple languages in one sentence | arXiv preprint (abstract read; licence not checked) | `readable-prior-art` (abstract) |
| Jauhiainen, Lui, Zampieri, Baldwin & Lindén (2019), "Automatic Language Identification in Texts: A Survey", JAIR 65, DOI `10.1613/jair.1.11675` | **abstract** (survey scope/history) | JAIR open access | `readable-prior-art` (abstract) |
| Barrett et al. (2024), "Can Humans Identify Domains?", LREC-COLING 2024, arXiv:2404.01785 | **abstract**: 9.1k GUM sentences, 11 genres; Fleiss' kappa at most 0.53 sentence / 0.66 prose; human disagreement on domain labels | arXiv preprint (abstract read) | `readable-prior-art` (abstract) |
| Bemmann et al. (2024), "Putting Language into Context Using Smartphone-Based Keyboard Logging", arXiv:2403.05180 | **abstract**: privacy-respecting context-enriched keyboard logging, channel filtering, 624 users over six months | arXiv preprint (abstract read) | `readable-prior-art` (abstract) |
| Hard et al. (2018), "Federated Learning for Mobile Keyboard Prediction", arXiv:1811.03604 | **abstract**: on-device federated training vs server; user data export avoidance and control | arXiv preprint (abstract read) | `readable-prior-art` (abstract) |
| Microsoft, **US7634720B2**, "System and method for providing context to an input method" (Haluptzok et al.; filed/priority 2003-10-24; granted 2009-12-15) | **abstract + Google Patents bibliographic metadata** | public patent text | `readable-prior-art` |
| Google, **US10210154B2**, "Input method editor having a secondary language mode" (Hong, Yang, Chau; priority 2007-04-11; granted 2019-02-19) | **abstract + first claim** | public patent text | `readable-prior-art` |
| Google, **US9047870B2**, "Context based language model selection" (Ballinger, Schalkwyk, Cohen; priority 2009-12-23; granted 2015-06-02) | **abstract**: contextual metadata weights base language models for remote speech-to-text | public patent text | `readable-prior-art` |
| IBM, **US8463592B2**, "Mode supporting multiple language input for entering text" (Lu, Wang, Wang; priority 2010-07-27; granted 2013-06-11) | **abstract**: user-selected target/primary/secondary languages; valid-primary else valid-secondary conversion | public patent text | `readable-prior-art` |
| `docs/MODES-PRIOR-ART.md` (Rime `recognizer/patterns`, Mozc F6–F10, ibus-hangul/fcitx5-hangul/kime sources) | **source/config read already recorded in tree**: no auto script switch in the three Korean IMEs; Rime pattern recognizer; Mozc explicit re-render keys | Rime prelude LGPL-3.0; Mozc BSD-3; Korean IMEs GPL/LGPL (facts only, no code copied) | `readable-prior-art` (recorded) |
| maintainer 2026-12-19 cases (command-line `opencode`, `/quit` in opencode) | **reported + reproduced in engine** | personal report | `reported`, engine outcome `engine-measured` |

## 10. What was not done / open limits

- No engine, header/ABI, layout data, golden, test, or frontend production edit
  was made; no SPEC requirement or REQ-MAP row exists for any option here; no
  PR, merge, issue close, or push outside this task branch was done (commit
  carries `Refs #307`; branch pushed to origin).
- The probe is analysis-only and not registered in ctest; adding tests for
  chosen behaviour still requires `tools/ci-time-budget.sh` before registration.
- The personal traces are one host's snapshots (Windows trace changing during
  the day; snapshot hash recorded in the probe meta), have no `judged` field
  for the older Android capture, and are not a coding/shell corpus; no
  personal word text or path was committed.
- The coding-corpus exclusion remains in force; the re-review finding is in §5
  and does not reverse it.
- The maintainer's own reading and ruling supersede every
  recommendation/priority label in this analysis.
