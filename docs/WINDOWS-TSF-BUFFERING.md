# Windows TSF buffering model for Hunmin

**Status: design record.** What must hold is `docs/SPEC-TSF.md` (TSF1, TSF4) and
`docs/SPEC-FRONTEND.md` (FE4, FE5); why the buffer lives in the library rather
than in this adapter is the comment above `hunmin_buffered_preedit_new`
(`libhunmin/src/buffered_preedit.c`). This page keeps the design that got the
frontend there, and the two corrections measured along the way.

## Purpose

Avoid leftover and duplicated preedit text. The frontend treats TSF as a
commit-only surface: finalized syllables belong to the document, and what is
still being composed stays the engine's until a boundary. The overlay that the
first design used for preedit is retired (`docs/WINDOWS-TSF-API-NOTES.md` records
why inline composition replaced it).

## The rule that survived, and the two that did not

- **Insert exactly once, at a boundary.** A key the engine consumes inserts
  nothing; a declined key, Enter, an edit key, a toggle or a chord drains the
  buffered word once. This is now `SPEC-FRONTEND` FE4 and is asserted by the
  win32 corpus.
- **Rule 3, "never keep a TSF composition that owns the same text you later
  insert", was superseded 2026-10-20 (issue #98).** The adapter now opens an
  inline composition for preedit; the rule's intent survives — the same text is
  never delivered twice — because `EndComposition` fuses the range into the
  document at the first boundary.
- **The insert path is flattened commit text through a synchronous edit session**
  (`RequestEditSession`, `TF_ES_SYNC | TF_ES_READWRITE`, `ITfRange::SetText`).
  The draft's `ITfInsertAtSelection` wording was never implemented; measured
  2026-10-17 and corrected here.

## Measured dates

- 2026-10-17 — the adapter state confirmed end to end in Notepad.
- 2026-10-20 — inline composition for preedit ruled in (issue #98); the overlay
  kept only the candidate popup.
- 2026-11-02 — the automatic switch's delivery measured live in a Chromium
  textarea (issue #216): caret, undo unit and selection with the switch ON and
  OFF, in the section below.

## Measured state, and what moved since

Measured 2026-10-17 (issue #73): finalised syllables accumulated in the ADAPTER
(`wordbuf_`), the overlay showed the word plus the in-flight preedit, and the
first boundary key produced exactly one insert of the whole word. Issue #80 gave
that contract an automated check (mock-TSF, tier F1: one insert per boundary).

**The adapter-side buffer is gone** (issue #128, 2026-10-25): the word lives in
`hunmin_buffered_preedit`, and the adapter hands every key to the layer. What the
2026-10-17 measurement asserted is now `SPEC-FRONTEND` FE4 with the same
assertion channel — the win32 corpus — and the reason the buffer moved is the
comment above `hunmin_buffered_preedit_new`.


## An emptying BackSpace and the Han/Eng toggle end the composition (2026-12-19, issue #412)

The empty-composition rule was measured on a live Orca window with the
instrumented TIP's timestamped state log (offsets and key names only): a
Hangul composition was open with one character; three BackSpaces followed and
the third emptied the composing text (text length 0, composition range empty)
while the composition stayed open; two further forwarded BackSpaces deleted two
committed characters and the host kept the empty composition range adjusted; the
Han/Eng key switched to English with no composition end; four English
passthrough keys then had their characters absorbed by the host into that open
composition range (which grew from empty onward); the Han/Eng key switched back
to Hangul with still no composition end; and the first Hangul key started a new
composition on the stale range (selection collapsed at 28, document length 30
where it had been 31), replacing the absorbed host text and losing the last
English character. The same typed input without an open empty composition keeps
all four characters.

The rule now:

- a consumed BackSpace whose rewrite leaves the composing display empty ends the
  composition in that same edit session (write the empty text, TerminateComposition,
  clear the composition state) instead of keeping an empty composition open — this
  also preserves issue #98's stale-preedit fix, since the range is still cleared
  before the end;
- the Han/Eng toggle ends any open composition (with the text it currently shows)
  before the layer switches language, so no composition range survives a mode
  switch in either direction; a toggle with nothing composing remains a no-op for
  the document.

Pinned by `HostStateLogTest.EmptyCompositionEndsBeforeEnglishPassthroughAndBackspace`
(the mock host absorbs text inserted while a composition is open); the case fails
on the parent commit with the composition still open and the four passthrough
characters replaced (document size 1 instead of 5). `docs/WINDOWS-TSF-API-NOTES.md`
records the same cancel/backspace-to-empty shape as the intended TSF sequence.

## The host's own termination already delivered the word (fixed 2026-11-02, issue #175)

A host-driven `OnCompositionTerminated` (`endingSelf_ == 0`) FUSES what the
composition showed into the document — that is what the host's termination means.
The layer is deliberately not told (the `ic` keeps composing its in-flight
syllable, issue #144), so the adapter has to remember that the text is now client
text. It did remember it (`hostFusedCopy_` for the native path,
`CaptureDeadCopy` for the interim one) but only a *later composition* consumed the
note. A boundary arriving first — the person leaves the window mid-word, comes
back and presses space — delivered the layer's copy on top of the fused one, which
is the reported `적어두자.적어두자.` (issue #175 comment, 2026-11-01).

The rule now: a pending fused copy means the document holds the text, so a
boundary DROPS the layer's copy instead of inserting it (`InsertBufferedWord`;
the reset also clears any judgement that would have rewritten text the client
already holds, ReqMode10). Pinned in both deliveries by the same invariant — *the
boundary adds nothing*:

- `TsfConfigTest.HostTerminationThenBoundaryKeepsTheWordOnce` (native; measured
  before the fix: the 3-character word twice, document length 6),
- `LegacyTest.HostTerminationThenBoundaryKeepsTheWordOnce` (the classic host,
  which flips to the interim path on its first mid-word termination).

Removing the `hostFusedCopy_` branch turns the native case red with exactly the
reported shape (`ㅎ곈디ㅎ곈디`), which is what makes it a guard rather than a
description.

What this does NOT decide: a host that terminates the composition AND removes the
fused text itself would now lose the word at that boundary. No such host has been
observed (the termination IS the host keeping the text), and the re-adopt path
still refuses to take a copy the document does not carry, so the residue case is
unchanged — but the boundary rule assumes the fused copy is still there.

## The client-text notes are document-scoped (2026-12-18, issue #401)

Two adapter notes record text the CLIENT put in a document: `hostFusedCopy_`
(the word the host fused when it terminated our composition) and
`hostInsertPending_` (a passed-through key or Ctrl+V, issue #350). Both were
read as thread-global, and tier-F1 reproduced two rewrites on the current tree:

- **after a context switch**, the next composition re-adopted the previous
  document's fused copy when the new document's text merely matched it: context
  B holding `아` with the caret after it, first composition key `R`, and B's
  `아` was rewritten to `악`;
- **in Hangul mode**, Ctrl+V's own chord boundary cleared the pending note
  before the host pasted, so the next composition rewrote the pasted text:
  `paste` inserted and selected, then `rk`, left the document `가`.

The rule now, and `docs/SPEC-FRONTEND.md` §FE23 is the requirement: at every
key in another context, `SettleOldDocumentNotes` keeps the fused note only when
both contexts report the same `ITfDocumentMgr` - a second view of one document
still continues the word - and otherwise drops it with the layer's word,
because the old document already holds the text. The pending-insert note never
crosses a context. Ctrl+V's note is taken after the chord boundary instead of
before it.

Pinned by `PassthroughBoundaryTest.FocusSwitchToAnotherDocumentKeepsItsText`,
`FocusSwitchWithinTheSameDocumentStillReAdopts` and
`HangulModePasteLeavesThePastedTextBeforeTheComposition` (the first and third
fail on the parent commit; the second fails if the document check is removed).

What the log cannot say: whether a host hands pasted text back as a selection,
and whether the reported loss of a `V` is either of these shapes - the TIP log
carries no host-side document text, so a live replay is still the measurement
that would settle it.

## Window-switch focus loss discards the word and pending interim writes (2026-12-27, issue #512)

> **Superseded 2026-12-29 (issue #518):** the temporary-focus-loss discard below is the
> #512 measurement history and is no longer current. Temporary focus loss now preserves
> the same document's work; see "Per-document focus retention (2026-12-29, issue #518)"
> below for the current mechanism. The `DiscardPendingState`/`DiscardInFlightWord` cleanup
> remains for explicit teardown and genuine different-context moves.

The earlier unfocused-key rule defined keystroke focus loss (`ITfKeyEventSink::OnSetFocus(FALSE)`), and #401 scoped the
client-text notes to one document manager, but the thread manager's null focus
(`ITfThreadMgrEventSink::OnSetFocus(nullptr, prev)`) — the window switch to another app/thread — was
ignored: `CTextService::OnSetFocus` only acted on a non-null document manager. Returning to the same
context then hit `ApplyContextChange`'s `lastCtx_ == pic` early return with the old layer,
composition, suggestion/candidate/mixed state still alive, and the interim delivery could still run
a posted write or boundary drain after focus loss.

The rule now, pinned by tier-F1 `tsf-test` under the default and `HUNMIN_SUGGESTION_RECORD=ON`
builds:

- `OnSetFocus((ITfDocumentMgr *)nullptr, prev)` calls `DiscardInFlightWord()`: no document write,
  the live composition ends empty, layer/display/notes reset, pending suggestion/candidate/mixed
  state settles/hides in the FE25/TSF order (UNKNOWN preserving `sd`, no late mixed publish/popup),
  and a same-context return starts one fresh composition. It is idempotent with
  `OnSetFocus(FALSE)`; `lastCtx_` is kept so the next different document still runs FE23's
  settlement and context-ring clear.
- `DiscardInFlightWord()` cancels every pending interim operation through
  `Delivery::DiscardPendingState` (`kPendingWrite`/`kPendingDrain`/`kPendingCandidateDrain`,
  `pendingReplacement_`, `pendingDeadCopy_`, candidate fields, `preStart_`/`preLen_`, cached
  `interimHwnd_`); a later timer/`FlushPending` checks focus/context and cannot alter the old or a
  new document, while a queued candidate drain refuses once (UNKNOWN preserving `sd`).

Follow-up (same date, coordinator review): a non-null document/context switch
(`ApplyContextChange`, reached by `SettleOldDocumentNotes`, `TrackKeyContext` and non-null
`OnSetFocus(ITfDocumentMgr*)`) now calls the same `Delivery::DiscardPendingState()` before
`lastCtx_` updates, so a queued regular `kPendingWrite`/`kPendingDrain` cannot write an old span into
the old control or the new document's control; same-document view switches keep the FE23 layer/ring
and different-document switches keep the settlement/ring clear. The `Dispatch()` focus guard is now
covered directly by dropping `ITfThreadMgr::GetFocus` to null and calling
`FlushPendingDocWrites()` without any `OnSetFocus` callback (pending write, boundary drain, candidate
drain, and a freshly reset control; dead-copy and Hanja-replacement effects covered through the real
EDIT host). Record-ON validation recommendation 5 is fixed in the same cleanup path: when
`ChooseSuggestion`'s selection write fails, the queued candidate drain has seq 0 and no selected row,
and focus-loss refusal now settles the original pending round's rows explicit `UNKNOWN` instead of
dropping tracking while they stay pending.

Tests: `PassthroughBoundaryTest.ThreadMgrNullFocusLossDiscardsInFlightWordWithoutWriting`,
`ThreadMgrNullFocusLossThenSameContextStartsFreshComposition`,
`ThreadMgrNullFocusLossClearsFusedNoteOnSameContextReturn`; SuggestionTest
`NullThreadFocusLossDiscardsAndCleansSuggestionState`,
`NullThreadFocusLossClosesHanjaCandidateWindow`, `NullThreadFocusLossStopsPendingMixedPublish`,
`FocusLossThenDifferentDocumentDoesNotInheritContextRing`,
`NullThreadFocusLossSettlesSelectedInterimPendingUnknownPreservingSd`,
`InterimPendingWriteAndDrainCancelledOnFocusLoss`, `DispatchFocusGuardCleansPendingInterimWrite`,
`DispatchFocusGuardCleansPendingInterimDrain`, `DispatchFocusGuardCancelsPendingCandidateDrain`,
`DifferentDocumentSwitchCancelsPendingInterimWrites`,
`SameDocumentSwitchCancelsPendingInterimWritesAndPreservesLayer`,
`StaleSelectQueuedDrainFocusCleanupSettlesOriginalPendingRound`; LegacyTest
`FocusGuardCleanupClearsPendingDeadCopy`, `FocusGuardCleanupClearsPendingReplacement`.

Not measured here: live host/window-switch replay remains `[person]` (environment-bound); tier-F1 is
`[ctest]`.

## Per-document focus retention (2026-12-29, issue #518)

Current FE23 behavior: a temporary focus loss (thread-manager null focus or key-sink focus false)
keeps the active document's layer, BackSpace snapshot stack, composition, candidate flow, notes and
pending interim operations; a different document manager parks the active document's `DocState`
(layer, candidate flow, composition, notes, `hangulMode`, and `DeliveryState` from
`Delivery::SaveState`) keyed by that manager, gives the new document fresh isolated state, and
restores the parked state on return. Unfocused keys still pass through untouched in both key
phases (`HasEditContextFocus`). A queued interim write/drain or candidate drain parked with the old
document re-arms on return (`Delivery::ResumePending`); the mixed worker is parked/hidden with the
candidate flow (`Candidates::ParkForInactive`) and resumed on return (`ResumeFromInactive`).
`OnUninitDocumentMgr`, config apply and `Deactivate` dispose retained states; explicit teardown
still uses `DiscardInFlightWord`/`Delivery::DiscardPendingState` and settles pending FE25 rounds.
The current tests are the `FE23`/focus-switch cases in `tsf-passthrough-test.cpp`,
`tsf-suggestion-test.cpp` and `tsf-legacy-test.cpp` (default and `HUNMIN_SUGGESTION_RECORD=ON`
builds); live host replay remains `[person]`.

## The automatic switch, measured live (2026-11-02, issue #216)

ReqMode8's MODES-symmetric-rule line is judged in the mock; what the client does with the keys was not.
This section is the live round: one host, one control, the same keystrokes with
the switch ON and OFF, and the caret, the undo unit and the selection compared as
numbers instead of described.

`Autoswitch` ON means English-mode keys go **through the engine** instead of
being passed to the host (`docs/DESIGN-FRONTEND.md` Part A §2.2), so the delivery
is no longer the host's insertion. That is the surface measured here; the text is
the same, the delivery is not.

**Host and control.** A Chromium textarea (Edge, one fresh `--user-data-dir` per
round): a TSF-native host, so the adapter keeps the native delivery, and a
control whose `value`, `selectionStart` and `selectionEnd` can be read after
every key without a keystroke. The two alternatives were measured for this
question and do not serve it: the RICHEDIT50W host
(`frontends/tsf/test/ime-probe.c`) logs `legacy detection: mid-word host
termination` on its first key and flips to the interim delivery, where §2.1 turns
the switch off by design — measured with `--script '%ksms '`, the document is
`sms` with one composition and no judgement; and a Notepad readback needs a key
of passage (Ctrl+A), which `docs/SPEC-TSF.md` §TSF8 makes flush the word being
measured — the read would destroy the state it read.

**Tool.** `tools/tsf-autoswitch-round.py`. The page mirrors its state into the
window title, the driver polls it after each key, and `round.json` in the run dir
keeps every row:

```sh
python3 tools/tsf-autoswitch-round.py --switch on  --layout dubeolsik --keys '{L}English ' --out build-tsf-round/on
python3 tools/tsf-autoswitch-round.py --switch off --layout dubeolsik --keys '{L}English ' --out build-tsf-round/off
```

`{L}` is the 한/영 key (`docs/SPEC-MODES.md` §MODES-key-assignment); everything else is typed.

### What the engine's delivery costs, and what it does not

`{L}English ` — Latin mode, seven characters, then a boundary. Run 5 times per
mode, identical every time except the row named in §"Findings".

| | switch OFF (host inserts) | switch ON (engine delivers) |
|---|---|---|
| adapter log | 0 `composition start` | 1 `composition start`, 1 `composition end text=English` |
| key path | `OnTestKeyDown eat=0` per key — the host's | `consumed, display len=n preedit=…` per key |
| document after each key | `E` `En` `Eng` `Engl` `Engli` `Englis` `English` `English ` | same (see the one exception below) |
| text | `English ` | `English ` |

So the premise "every English character becomes an edit through the adapter" is
half right and half wrong, and the wrong half is the load-bearing one: the keys
are **consumed** one at a time, but they are delivered into ONE inline
composition range that the adapter grows per key and closes once at the boundary.
Not one edit per character.

### The sentence (ReqMode8's release gate, live)

Keys `English sms whgdms Language dlqslek `, typed from Hangul mode with no
manual toggle, on `dubeolsik` — the keystrokes of
`tests/golden/judgement-r8.jsonl` `r8-mixed-sentence-gate`:

| | switch ON | switch OFF |
|---|---|---|
| document | `English 는 좋은 Language 입니다 ` | `뚜히ㅑ노 는 좋은 ㅣ무혐ㅎㄷ 입니다 ` |
| `autoswitch -> mode=` rows | 2 `english`, 2 `hangul` | 0 |
| compositions (start/end) | 5/5 | 5/5 |
| `legacy detection` | 0 | 0 |

The feature works end to end on this host: the judgement flips the mode four
times inside one word stream and the intended sentence lands. With the switch OFF
the same keys deliver the Hangul readings throughout — the switch is the whole
difference, not a cosmetic one.

### Caret

Selection start/end after every key, as offsets into the control's value
(`sel == len` means the caret is at the end of what the host holds):

| key | OFF `sel` | ON `sel` |
|---|---|---|
| `E` `n` `g` | 1,1 / 2,2 / 3,3 | 1,1 / 2,2 / 3,3 |
| `l` | 4,4 | **2,2** (the document holds `뚜히` — finding below) |
| `i` `s` `h` | 5,5 / 6,6 / 7,7 | 5,5 / 6,6 / 7,7 |
| space | 8,8 | 8,8 |

Apart from that row the caret is at the end of the delivered text at every step
in both modes, and the boundary does not move it into the word — the defect class
`docs/TSF-INTERIM-INPUT-SPIKE.md` measured for the interim path does not appear
on the native one.

### Undo unit

One Ctrl+Z per press, four presses after `{L}English `; the number is the
document length after each press. Two rounds per mode, identical — a third ON
round is the run in issue #222 and is excluded here rather than averaged in.

| press | OFF | ON |
|---|---|---|
| 0 (typed) | 8 `English ` | 8 `English ` |
| 1 | 7 `English` | 7 `English` (selection 7,7) |
| 2 | 6 `Englis` | 7, no text change, **selection becomes 0,7** |
| 3 | 5 `Engli` | 6 `Englis` (selection 0,0) |
| 4 | 4 `Engl` | 5 `Engli` |

Both modes undo one character at a time — the adapter's per-key growth of the
composition is one undo entry each, exactly like the host's own insertion. The
difference is one extra entry in the engine path that changes no text and
selects the whole document. Four presses remove four characters with the switch
OFF and three with it ON.

### Selection

`{L}English{SELALL}x ` — select the whole document, then type one letter and a
space:

| | switch OFF | switch ON |
|---|---|---|
| after `{SELALL}` | `English`, sel 0,7 | `English`, sel 0,7 |
| after `x` | `x`, sel 1,1 | `x`, sel 1,1 |
| after space | `x `, sel 2,2 | `x `, sel 2,2 |

Identical. Typing over a selection still replaces it when the engine is the one
delivering, so the host's insertion semantics survive the detour.

### Findings

Two surfaces regressed in this round, each with its own issue rather than folded
in here:

- **issue #221** — after a 한/영 press, the first Latin word shows its Hangul
  reading for one key (`preedit=뚜히` where the word is `Engli`), 5 of 5 ON rounds
  and 0 of 5 OFF. The document held it too, so it is a delivery defect, not a
  paint.

  Cause, attributed 2026-11-07 (issue #221): the layer, not the adapter.
  The adapter's log line prints `ComposeDisplay()`, which is the layer's
  `build_preedit` — and in Latin mode its `judged_display` branch (MODES-symmetric-rule +
  MODES-display-flicker's per-key default) answers the Hangul reading whenever the prefix is not
  a dictionary word and the reading is well-formed syllables. At `l` that is
  `Engl` (not a word) over `뚜히` (two syllables); at `i` the reading gains a
  dangling 초성 and stops being well-formed, so the display falls back to
  Latin one key later. That is why the flash is exactly one key, why the
  mixed sentence typed from Hangul mode shows no such step (Hangul is the
  current mode there, so its display is Hangul throughout), and why the
  document held it: the native delivery writes `ComposeDisplay()` into the
  composition range, faithfully. The engine case
  `WordSetTest.PerKeyTimingInLatinModeShowsHangulForEnglishThenReturns`
  pins the per-key sequence (`E En Eng 뚜히 Engli Englis English`) and that
  the boundary timing shows `Engl` at that key with the same delivered
  text. No TSF code change follows from this attribution: the ruled options
  are the timing default itself (`judge_timing`, MODES-display-flicker) and the MODES-symmetric-rule per-key
  rule, and changing either is a ruling, not a fix — the priced Hangul
  direction of the same flicker was priced in the withdrawn boundary paper
  (`tools/modes-boundary-probe.py` re-derives it), and its Latin direction is the
  unpriced half this round measured. What would change the recommendation
  is a human typing measurement of the Latin direction, which this round
  did not take (see below).
- **issue #222** — in 1 of 8 ON rounds the host accumulated the composition text
  (26 characters for a 7-key word, 10 `composition start` for 0 `composition
  end`) and the adapter consumed Ctrl+Z in that run. A race, measured once; its
  trigger is not claimed.

  Fixed 2026-11-07 (issue #222): two adapter-side defects, both pinned in tier
  F1 by `NonEditHostTest.HostEndingCompositionInsideTheSessionComposesTheWord`
  and `NonEditHostTest.CtrlChordPassesInLatinModeWithTheSwitchOn`, and both
  fail against the pre-fix sources with exactly the reported shapes (the
  26-character accumulation, `OnTestKeyDown w=90 eat=1`).

  1. *Ctrl+Z.* The test-phase chord rule was gated to Hangul mode, while the
     down phase classified the chord mode-free: in Latin mode with the switch
     on, the test claimed the letter (`eat=1`) and the down phase passed it. The
     gate is now mode-free (the English-passthrough branch above it still
     returns when the engine owns no keys), so test and down agree.
  2. *The accumulation.* The composition edit session published the shown
     text (`compText_`) only AFTER the host-visible `SetText`/`SetSelection`,
     so a host termination delivered re-entrantly from inside the session
     (the mock delivers the sink from its `SetSelection`) recorded the
     PREVIOUS key's text. The next composition then re-adopted the wrong copy,
     the document-text verify refused it, and the key appended: each key's
     display landed after the last, `1+2+3+2+5+6+7 = 26`. The session now
     publishes before the writes, collapses the caret at the range end when the
     sink ended the composition mid-session (the caret the next re-adoption
     measures), guards its own end against a composition the host already
     ended, clears the stale fused note at a boundary end, and re-adoption
     measures what the selection already covers instead of assuming a caret
     after the copy.

  What this does NOT claim: the trigger, still. The mock models the timing the
  issue names - the host closing inside the session - it does not measure
  Chromium. Whether the in-session window is where Chromium closes, at what
  rate, and whether the fixed shape holds against the host's own closing
  policy, is the live round's to measure (`tools/tsf-autoswitch-round.py`,
  repeated `--switch on --keys '{L}English {UNDO}...'` runs). The 1-of-8 rate
  above stands until that round re-measures it.

### What this round does not measure

- A human typing at speed: the rounds are scripted at 0.45 s per key, and #221's
  flash was never watched by a person.
- The Win11 Notepad class and any host that withholds `selectionStart` — the
  measurements above are Chromium's, and the mftedit class cannot carry the
  switch at all (§2.1).
- The IME-indicator half of the issue: the langbar was not read during these
  rounds.
- Undo after a mode judgement inside one word stream: the undo table is the
  English stretch only, where ON and OFF deliver the same text.

## Open questions

- Whether UWP and console edit controls need an overlay for readable preedit.
- The caret-rect source for any overlay movement on such hosts.

## Key routing notes (field test 2026-10-18, issue #67)

The chord and edit-key rules measured here are requirements now: a CTRL/ALT chord
flushes and passes (`docs/SPEC-TSF.md#§TSF7`), and the edit/navigation cluster is
a key of passage (`docs/SPEC-TSF.md#§TSF8`). The verbatim user note those came
from is quoted in `docs/SPEC-TSF.md`.
