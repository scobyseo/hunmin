# SPEC-TSF — the Windows TSF frontend's own requirements

What binds TSF **only**. The behaviour every frontend shares — the key rule, the
word buffer, one delivery per boundary, the commit unit, caps, the display
source, the corpus, and the FE11 ownership boundary — is `docs/SPEC-FRONTEND.md`
and is cited here, never restated. If a requirement below looks common, it
belongs there instead.

Mechanisms live in the design documents listed at the end. **Ruling** entries
quote the decision (verbatim where the board note carries the words);
**Derived** entries are extracted from a measured board note and are marked so.

# Requirements

### TSF1. Preedit rides a live composition

Preedit is an `ITfComposition` on the caret's range, rewritten per engine
transition and ended at the first boundary, where the text fuses into the
document as ordinary text. *Ruling:* issue #98, 2026-10-20.

### TSF2. Preedit is transparent with an underline

The composition range is underlined through the TIP's display-attribute provider
and carries no background of its own. *Ruling:* 2026-10-20, ruled live against
the MS IME.

### TSF3. The interim path is detected, not configured

The first host-driven mid-word `OnCompositionTerminated` that is not our own
flips the service to the interim delivery for its life — provided the focused
window is an EDIT-family control (`EDIT`, `RichEdit20W`, `RICHEDIT50W`), the
only kind the interim path's `EM_REPLACESEL` writes reach. Any other host keeps
the native path, and the composition text that host fused into its document is
re-adopted by the next composition, which starts one range earlier so its first
write replaces the copy; the note is document-scoped, which is
`docs/SPEC-FRONTEND.md#§FE23`. *Ruling:* issue #119 — "file issue to implement legacy
support". The class condition is measurement from issue #144 (2026-10-28,
`docs/TSF-INTERIM-INPUT-SPIKE.md#§3-F`; *ruled* 2026-10-29 (maintainer
instruction, issue #144: "merge and close").

### TSF4. Interim text is document text

On the interim path the finished text is the document's and only the in-flight
syllable is rewritten, through one write per settle, posted rather than inline,
with the application's caret saved and restored. *Ruling:* issue #119.

### TSF5. Enter is a boundary at the test phase on the interim path

A default-sink host inserts the paragraph break itself and never calls the down
phase, so the boundary must happen in the test phase. *Ruling:* issue #119.

### TSF6. The toggle is a configurable binding list

`v1:<vk>:<mods>`, decimal, `;`-separated, matched with exact per-family
modifiers; a malformed entry never swallows a key; the bare physical Han/Eng key
is a platform alternate no rebinding can remove; a toggle is a composition
boundary. *Ruling:* maintainer instruction 2026-10-17, the Android
key-binding port.

### TSF7. A chord flushes and passes

A CTRL/ALT chord in hangul mode flushes the pending word, closes the candidate
window, passes to the application uneaten, and leaves the mode unchanged.
*Ruling:* maintainer note 2026-10-18, issue #101 — "transient is enough".

### TSF8. Edit keys are keys of passage

Arrows, Home/End, PageUp/PageDown, Insert and Delete drain the word once and pass
uneaten; they are never translated into layout characters. *Ruling:* issue #95,
measured live 2026-10-18.

### TSF9. The candidate window and its key

The window opens on a configured key (default the bare Hanja key, `v1:25:0`) for
the whole buffered word; while open its keys belong to it; an unparseable
binding falls back to the default so the window can never become unreachable.
*Ruling:* issue #67.

### TSF10. Whole-word miss falls back to the last syllable

When a whole-word lookup finds nothing over a multi-syllable buffer, the lookup
retries with the last syllable, the commit replaces only that syllable, and the
rest stays composing under FE21. *Ruling:* maintainer note (issue #67), shipped by issue #100.

### TSF11. Interim candidate: in-flight anchor, one character only

On the interim path the anchor is the in-flight syllable alone and a multi-
character candidate is refused whole, leaving the word intact. *Ruling:* issue
#119.

### TSF12. One settings read order, and unresolved ids degrade

Environment override (empty means "no override") → `HKCU\Software\Hunmin\TSF` →
the cross-frontend default; an id that does not resolve against the loaded data
returns the default with a log line rather than being used. *Ruling:* issues
#66/#71.

### TSF13. One data directory wins

Environment → `<module>\data` → checkout climb, first present, never an additive
chain; the shipped shape stages `libhunmin/data` beside the DLL. *Ruling:* issue
#66 — the additive chain loaded the same tree twice and reported 30 layouts for
15 files.

### TSF14. The settings surface is out of process

`ITfFnConfigure::Show` launches a separate executable, waits on the process and
re-applies the store to the live adapter; a missing executable is logged, never
silently replaced by the in-DLL dialog. *Ruling:* issue #71, 2026-10-17.

### TSF15. A setting appears on both surfaces, and keys are captured

A setting the product exposes must exist on the in-DLL dialog and the settings
application alike, and a key binding is set by pressing it, never typed as a
store string. *Ruling:* issue #71 — "키 입력 방식"; extended to the commit unit by
#128.

### TSF16. The language bar item is the TIP's own

The indicator is an `ITfLangBarItemButton` whose `guidItem` is
`GUID_LBI_INPUTMODE`, and its menu's settings entry launches the same surface
`ITfFnConfigure` does. *Ruling:* issue #103, 2026-10-20 — "use langbar, not
systemlangbar, for menu and indicator".

### TSF17. Unregistration mirrors registration

Per-profile entry first, categories through `ITfCategoryMgr`, the
`HKLM\SOFTWARE\Microsoft\CTF\TIP` tree deleted after the COM calls; the HKCU
SortOrder/Assemblies store is never touched because registration never writes it.
*Ruling:* issue #84.

### TSF18. The subproject registers its own tests

`enable_testing()` in the subproject and a literal `add_test(NAME …)` per entry:
a loop variable and a `Python3_FOUND` guard each register nothing silently.
*Ruling:* measured 2026-10-17, tier F1 was measuring zero tests.

### TSF19. A secure editor field never composes or judges

When the context advertises a password-family InputScope (`IS_PASSWORD`,
numeric/alphanumeric password or PIN scopes), both key phases pass the key to
the application unchanged: no composition starts, an in-flight composition is
purged without delivery, and no judgement runs. Other scopes are mapped and
reported but keep the ordinary composition path. *Ruling:* issue #333 §9 HINT-engine-role,
2026-11-29 — the frontend owns the hint mode, the DECISION LOGIC is shared as
a pure function, and there is no engine mode flag or ABI change.

### TSF20. A key for an unfocused edit context passes through untouched

A key that arrives while no edit context has keyboard focus — the keystroke
sink is unfocused, the thread manager reports no focused document, or the
focused document's top context is not the context the key is for — is passed
to the application unchanged in both key phases: not claimed, not fed to the
layer, and no composition is started or written. Keystroke focus loss discards
a word in flight without writing it, so it cannot be released into another
context later; the first focused key starts a fresh composition of one
character. *Ruling:* maintainer, 2026-12-19 — "포커스가 없을 때는 앱에 곧장 넘기는 게 맞아. 그 때 앱에 전달되지 않는 것도 동작 오류인게, 포커스 없이 키보드 입력으로 동작하는 앱들이 hunmin설치 시에 오작동하곤 했어."

## Design documents

- `docs/WINDOWS-TSF-BUFFERING.md` — the insert path and the boundary rules.
- `docs/WINDOWS-TSF-CONFIG.md` — the store, the slot rules and the data search.
- `docs/WINDOWS-TSF-CANDIDATES.md` — the candidate window.
- `docs/WINDOWS-TSF-REGISTRATION.md` — registration and the language bar.
- `docs/WINDOWS-TSF-API-NOTES.md` — the MS Learn surface digest.
- `docs/WINDOWS-TSF-INPUT-HINTS.md` — the InputScope read and per-app measurement record.
- `docs/TSF-INTERIM-INPUT-SPIKE.md` — the dated spike that led to the interim path.
