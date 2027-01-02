/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * tsf.h - the TSF shell's contract header (docs/REFACTOR-TSF-COMPONENTS.md).
 *
 * The shell OWNS the abstractions (DIP): the feature components depend on
 * the interfaces here, never on the shell class, and REGISTER their
 * implementations into the shell:
 *
 *   - delivery.h/.cpp  defines Delivery's implementations ("native",
 *     "interim") and registers both with hunmin_tsf_deliveries_register();
 *     the shell switches modes with UseDelivery().
 *   - candidates.h/.cpp defines the Hanja candidate flow (issue #67) over
 *     the CandBackend seam; hunmin_tsf_hanja_candidates_new() builds it.
 *
 * Including a .cpp is banned in both directions; every component rides its
 * own header. The tier-F1 mock harness links the compiled TUs and reads the
 * shell's state through Snapshot() - the observation channel that replaced
 * the #define-private-public seam.
 */
#ifndef HUNMIN_TSF_TSF_H_
#define HUNMIN_TSF_TSF_H_

#include <cstdint>
#include <memory>
#include <msctf.h>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>

#include "config.h" /* HunminTsfConfig, hunmin_tsf_config_load */
#include "datadir.h" /* hunmin_ctx_from_module, the layout-slot check */
#include "hunmin.h"
#include "hunmin/editor_hint.h" /* the shared, pure hint policy (#344) */
#include "ids.h" /* CLSID_HunminTSF and the shared GUIDs (ids.cpp) */
#include "keybinding.h" /* HunminKeyCombo, hunmin_tsf_keybindings_* */
#include "log.h"

/* msctf.h pulls ctfutb.h (the langbar item interfaces); a guard for the
 * connection errors the item's ITfSource answers with - oaidl.h carries
 * these values on the SDK, but not every header chain includes it. */
#ifndef CONNECT_E_NOCONNECTION
#define CONNECT_E_NOCONNECTION ((HRESULT)0x80040200L)
#define CONNECT_E_ADVISELIMIT ((HRESULT)0x80040201L)
#define CONNECT_E_CANNOTCONNECT ((HRESULT)0x80040202L)
#endif

/* Configured layout ids resolved against the loaded data (issue #66). The
 * fcitx5 defaults live in config.cpp; the adapter re-derives them here so a
 * ctx created from a partial data dir still gets a working layout. */
inline constexpr char kHangulDefaultId[] = "sin3-p2";
inline constexpr char kLatinDefaultId[] = "us-qwerty";

/* ---- The seams ---- */

/* The tier-F1 observation channel: one call, one struct - the fields the
 * white-box tests read directly before the include-.cpp seam was retired.
 * Read-only; the values are the adapter's live state at call time.
 * Declared before the interfaces: Candidates::Observe references it. */
struct HunminTsfSnapshot {
    hunmin_ctx *ctx = nullptr;
    hunmin_buffered_preedit *layer = nullptr;
    std::wstring display; /* what the user sees composing */
    std::wstring composing; /* the syllable in flight alone */
    std::wstring finished; /* display minus composing: held, not yet delivered */
    bool hangulMode = true;
    /* The editor hint this key saw, and the shared policy's answer (#344).
     * Reported as an int so the tier-F1 channel stays a plain struct. */
    int editorHint = HUNMIN_EDITOR_HINT_NONE;
    bool hintBypass = false;
    bool legacyMode = false;
    bool interimForce = false;
    /* ReqMode13's ON/OFF as the ENGINE answers it (issue #175). Read it here
     * rather than from the store: the engine vetoes the value where the
     * judgement's data is absent (B3), and that refusal has to be visible. */
    int autoswitch = 0;
    ITfComposition *composition = nullptr;
    ITfLangBarItemSink *itemSink = nullptr;
    std::vector<HunminKeyCombo> toggleKeys;
    /* The last special function the engine resolved and this frontend
     * performed (0 = none yet). The dialogs and the tier F1 cases read it
     * instead of parsing a log line. */
    int lastSpecial = 0;
    std::string hangulId, latinId;
    bool candActive = false;
    int candCount = 0;
    int candCursor = 0; /* global 0-based cursor */
    int candTop = 0; /* first index of the visible 10-row page */
    bool candFallback = false;
    bool candReverse = false; /* FE22: the list is the selected Hanja's readings */
    std::string candSource;
    /* FE21's conversion session (issue #303): true once a candidate was
     * chosen; accepted is the converted prefix(es), remaining the uncovered
     * Hangul of the current round. The composition shows accepted + remaining
     * while the window re-opens on the latter. */
    bool candConverting = false;
    std::string candRemaining;
    /* FE24 suggestion presentation (separate from the Hanja cand* state;
     * docs/DESIGN-TSF-CANDIDATE.md §2.1). Strings are UTF-8, precomposed
     * once by this frontend (output of hunmin_text_precompose). */
    bool suggestActive = false;
    int suggestEngineCount = 0;
    int suggestShownCount = 0;
    std::string suggestText;
    std::vector<std::string> suggestRows;
    /* Provisional #308 relative confidence per shown row (-1 = none, when
     * fewer than two candidates are shown), and the display row lines
     * actually rendered (word plus percentage when present). */
    std::vector<int> suggestConfidencePct;
    std::vector<std::wstring> suggestDisplayRows;
    std::string suggestKind;
    std::string suggestCause;
    bool suggestMarginValid = false;
    bool suggestMarginInfinite = false;
    double suggestMarginMilli = 0.0;
    uint64_t suggestOid = 0;
    bool suggestRecorded = false;
    /* Numeric diagnostics (no raw text): model refresh / writer times and
     * stale/refused/write-error counters. */
    uint64_t suggestRefreshUs = 0;
    uint64_t suggestRecordUs = 0;
    uint64_t suggestStaleChoose = 0;
    uint64_t suggestStaleSelect = 0;
    uint64_t suggestRefusedDeliveries = 0;
    uint64_t suggestWriteErrors = 0;
};

/* The slot the shell's behaviour plugs into: what a delivery
 * implementation may drive of the shell. */
struct TsfCore {
    virtual ~TsfCore() = default;
    /* The shared layer (issue #128): it owns the word and answers commit and
     * preedit. The adapter keeps no buffer of its own -- `wordbuf_` and the
     * accessor that handed it out are gone, which is what this seam change is
     * for.
     *
     * The two halves are exposed separately because the interim delivery keeps
     * the finished word as DOCUMENT text and rewrites only the syllable in
     * flight, while the native delivery shows the whole display in one
     * composition. */
    virtual hunmin_buffered_preedit *Layer() = 0;
    virtual std::wstring ComposeDisplay() = 0; /* finished word + in-flight */
    virtual std::wstring ComposeInFlight() = 0; /* the syllable in flight */
    virtual std::wstring TakeFinishedWord() = 0; /* the finished half, removed */
    virtual void ComposeReset() = 0;
    virtual void CompositionWrite(ITfContext *pic) = 0;
    /* Deliver the layer's word now (the boundary). */
    virtual void InsertBufferedWord(ITfContext *pic) = 0;
    /* Insert text that is not the layer's (a chosen Hanja replacing the
     * composition). */
    virtual void InsertText(ITfContext *pic, const std::wstring &text) = 0;
    /* FE24: replace the held span with a chosen candidate's text and report
     * the delivery status. Native: live composition ends WITH text through a
     * status-returning edit session (empty ends composition empty); without a
     * composition flush-insert non-empty text through a status-returning session
     * (empty is accepted-now cleanup). */
    virtual bool ApplyCandidateText(ITfContext *pic, const std::wstring &text) = 0;
    /* FE24: a consumed key's delivery settled (native: after the composition
     * write; interim: inside the posted InterimWrite after take_word).
     * restoreOnly is delivered with the settling key (FE25 #509) instead of
     * living in service-global state, so a parked pending write keeps its own
     * bit across a document switch. */
    virtual void OnDeliverySettled(ITfContext *pic, bool restoreOnly = false) = 0;
    /* FE24: the posted interim candidate drain completed (accepted-now true,
     * refused false) for the selected round seq. */
    virtual void OnCandidateDrainResult(bool accepted, uint64_t seq) = 0;
    /* Issue #512 / design §3.1: whether the posted interim path still has a
     * focused edit context to write into. Checked before a timer or
     * FlushPending runs a pending write/drain. */
    virtual bool DeliveryHasFocus() = 0;
    /* FE23 (#518): distinguish a temporary focus loss
     * (no focused document / keystroke focus loss) from a move to a different
     * context/document. Temporary loss parks the same editor's state and
     * pending interim operations until the same document returns. */
    virtual bool DeliveryFocusIsTemporaryLoss() = 0;
    /* A move to another context/document was observed without a focus callback:
     * discard old state so no late write or popup reaches the new document. */
    virtual void OnDeliveryFocusLost() = 0;
};

/* FE24 candidate replacement status (docs/DESIGN-TSF-CANDIDATE.md §3.2):
 * accepted-now = the replacement is already document text; queued = an
 * interim posted candidate drain will complete it; refused = nothing was
 * written. */
enum CandidateDeliveryResult {
    CandidateDeliveryAcceptedNow = 0,
    CandidateDeliveryQueued = 1,
    CandidateDeliveryRefused = 2
};

/* FE23 (#518): per-document parked delivery state.
 * Native delivery has none; the interim path carries its span/control and any
 * posted write/drain until the document returns. */
struct DeliveryState {
    bool saved = false;
    void *hwnd = nullptr;
    unsigned long hwndPid = 0;
    unsigned long hwndTid = 0;
    long preStart = 0;
    size_t preLen = 0;
    std::wstring pendingDeadCopy;
    std::wstring pendingReplacement;
    std::wstring pendingCandidateText;
    bool pendingCandidateHas = false;
    uint64_t pendingCandidateSeq = 0;
    int pendingWriteKind = 0;
    /* #509/FE27: the parked consumed BackSpace's restore-only settlement bit
     * travels with its own pending write, never as service-global state. */
    bool pendingRestoreOnly = false;
};

/* The mode-delivery seam (issue #119). The COMMON key handling classifies
 * the key and feeds the engine; it never asks which mode it is in. What
 * the two modes DO with the engine's answer is this seam:
 *
 *   - NativeDelivery - the #98 composition path: the word rides a live
 *     ITfComposition (inline start/update/end per edit session). Modern
 *     hosts keep compositions alive (Win11 Notepad, Edge - measured).
 *   - InterimDelivery - the #119 interim path for classic (default-sink)
 *     hosts: NO composition (nothing to terminate), the word is document
 *     text, rewritten per key through the control's own EM_* protocol.
 *
 * A host-driven OnCompositionTerminated that fires MID-WORD flips the
 * service native -> interim for its life; CaptureDeadCopy therefore sits
 * on the interface (the interim mode owns the write; the native mode is a
 * no-op). */
struct Delivery {
    virtual ~Delivery() = default;
    /* The engine consumed a key (or a host termination fused the word):
     * the word state moved, the document must follow. restoreOnly marks a
     * consumed BackSpace restore (#509) for this key's settlement only. */
    virtual void Consumed(ITfContext *pic, bool restoreOnly) = 0;
    /* A word boundary: declined key, mode toggle, chord, passage key. */
    virtual void Boundary(ITfContext *pic) = 0;
    /* The Hanja candidate lookup anchor. */
    virtual std::string CandidateAnchor() = 0;
    /* A picked candidate commits as `replacement` (the fallback-aware
     * text the common side computed from the anchor). false = refused:
     * the buffers stay intact, nothing is delivered. */
    virtual bool CandidateCommit(ITfContext *pic, const std::wstring &replacement) = 0;
    /* Settle a posted doc write (the interim deferral; the native path
     * is synchronous - a no-op). */
    virtual void FlushPending() = 0;
    /* A host termination fused the composition's text into the doc:
     * the mode decides what to do with the dead copy. */
    virtual void CaptureDeadCopy(const std::wstring &copy) = 0;
    /* True when this delivery keeps the text in the DOCUMENT and rewrites it
     * through its own protocol, so the engine's commit must be delivered HERE
     * rather than through the composition path. The interim delivery does;
     * the native one writes through a live ITfComposition instead. */
    virtual bool OwnsDocumentText() const { return false; }
    /* Deliver committed text on a delivery that owns the document. Only
     * called when OwnsDocumentText() is true. */
    virtual void InsertText(ITfContext *pic, const std::wstring &text) { (void)pic; (void)text; }
    /* FE24 FE5/FE25: replace the eligible layer-held span with the chosen
     * candidate's precomposed text without ComposeReset/commit_word (the
     * engine's candidate_choose already updated the context ring). `text` may
     * be empty (clears the held preedit). `seq` is the selected round's ring
     * sequence, returned on the queued interim drain callback. */
    virtual CandidateDeliveryResult ApplyChosenCandidate(ITfContext *pic, const std::wstring &text,
                                                         uint64_t seq) {
        (void)pic;
        (void)text;
        (void)seq;
        return CandidateDeliveryRefused;
    }
    /* FE25 latency attribution: an interim posted write is still outstanding
     * (the key's latency line completes when its drain runs). */
    virtual bool HasPendingWrite() const { return false; }
    /* FE24 focus loss / context switch / Deactivate / secure bypass: drop a
     * posted interim candidate drain before it can write a stale choice into
     * the old control. Returns true when a queued drain was cancelled; an
     * InterimDelivery implementation reports the refusal through
     * TsfCore::OnCandidateDrainResult(false, seq) so the selected round settles
     * explicit UNKNOWN preserving sd. */
    virtual bool CancelPendingCandidateDrain() { return false; }
    /* Issue #512 focus-loss cleanup: drop every pending operation (posted
     * write/boundary/candidate timers, replacement/dead-copy text, span and
     * cached-control bookkeeping) before it can write stale text into the old
     * or a new document. A queued candidate drain still reports
     * TsfCore::OnCandidateDrainResult(false, seq) exactly once so the
     * selected round settles explicit UNKNOWN preserving sd. Used for explicit
     * teardown and genuine context/document switches; a temporary app/window
     * switch parks pending work and [ResumePending] re-arms it on return. */
    virtual void DiscardPendingState() {}
    /* FE23 (#518): re-arm a parked posted operation after
     * focus returns to the same document/context. */
    virtual void ResumePending() {}
    /* Park/restore a document's in-flight interim state across a switch to
     * another document (no writes and no refusal callbacks while parked). */
    virtual void SaveState(DeliveryState *out) { if (out) *out = DeliveryState(); }
    virtual void RestoreState(const DeliveryState &in) { (void)in; }
    virtual void ClearState() {}
    /* Backspace before a queued selected candidate settles: drop the queued
     * drain silently; the candidate flow settles backspace-undone itself. */
    virtual void DropPendingCandidateDrain() {}
};

struct HunminDeliveryFactory {
    virtual ~HunminDeliveryFactory() = default;
    virtual const char *Name() const = 0;
    virtual Delivery *Create(TsfCore &core) = 0;
};

/* The registration interface (DIP): feature implementations register
 * their factories; the shell constructs, owns and switches them. */
struct HunminDeliveryRegistry {
    virtual ~HunminDeliveryRegistry() = default;
    /* Register one factory; the registry keeps the pointer (the factory
     * objects are static in the registering TU). */
    virtual void RegisterDeliveryFactory(HunminDeliveryFactory *factory) = 0;
    /* Construct (first use) and activate the named delivery; returns
     * false when no factory registered under that name. */
    virtual bool UseDelivery(const char *name) = 0;
};

/* The candidate flow's read seam on the shell: the active delivery (the
 * anchor/commit routing is mode-owned), the engine context, the ic, and
 * the caret-rect fetch. */
struct CandBackend {
    virtual ~CandBackend() = default;
    virtual Delivery *ActiveDelivery() = 0;
    virtual hunmin_ctx *EngineContext() = 0;
    virtual hunmin_buffered_preedit *Layer() = 0;
    /* Whether the key context this backend drives still owns keyboard focus;
     * deferred mixed publish must stay quiet while unfocused. */
    virtual bool DeliveryHasFocus() = 0;
    /* The caret rect shared by the candidate popup: one read-only edit
     * session against the selection (GetTextExt), falling back to the
     * thread's GUITHREADINFO caret. Screen coordinates out. False means
     * the host reported nothing drawable - the popup hide path. */
    virtual bool CaretRect(ITfContext *pic, RECT *rcOut, bool *haveCaretOut, GUITHREADINFO *gtiOut) = 0;
    /* FE21's conversion display (issue #303): while a session is live the
     * composition shows the converted text plus the remainder, not the
     * layer's display. Empty clears the override. */
    virtual void SetConversionDisplay(const std::string &utf8) = 0;
    /* Re-publish the composition after the override changed (or was
     * cleared). The native path rewrites the live ITfComposition. */
    virtual void ConversionDisplayChanged(ITfContext *pic) = 0;
    /* FE22: read the client's current selection through the platform's
     * selection API (ITfContext/ITfRange). False when the platform refuses
     * or has no selection surface; an empty selection is true with "". */
    virtual bool ReadSelection(ITfContext *pic, std::string *utf8Out) = 0;
    /* FE22: replace a non-empty selection with the chosen Hangul reading.
     * False when the selection cannot be read/replaced (nothing written). */
    virtual bool ReplaceSelection(ITfContext *pic, const std::wstring &text) = 0;
    /* FE24/FE25: the shell's current key context (for the posted interim
     * drain's popup refresh), the resolved layout ids and the layer's mode. */
    virtual ITfContext *LastCtx() = 0;
    virtual const char *HangulLayoutId() const = 0;
    virtual const char *LatinLayoutId() const = 0;
    virtual bool HangulMode() const = 0;
    /* Posted interim doc writes dispatch (click flush before refresh/choose). */
    virtual void FlushPending() = 0;
    /* Apply a choose-origin language judgement after FE25 kept settlement
     * (value helper: does not read the engine's judgement again). Returns 1
     * when the layer switched. */
    virtual int ApplyCandidateJudgement(ITfContext *pic, int language) = 0;
    /* FE25 wiring (#468): bind/sync/attach the shared engine sink after a
     * non-secure write/layer prepare. Default no-op keeps the seam small. */
    virtual void SyncSuggestionEngine() {}
};

/* The candidate flow the shell drives (issue #67): the open/close/motion
 * handlers, the commit that replaces the anchor, and the shared
 * test/down predicate. Single implementation; the shell constructs it
 * through the candidates.h factory. */
struct Candidates {
    virtual ~Candidates() = default;
    virtual bool Active() const = 0;
    /* FE23: the document this candidate flow belongs to is no longer active.
     * Hide its windows and retain its intent/mixed work without settling,
     * clearing or writing anything; the matching ResumeFromInactive brings
     * the preserved state and window presentation back on return. */
    virtual void ParkForInactive() {}
    virtual void ResumeFromInactive() {}
    /* Swap the process-global legacy Hanja list/session with a document's
     * candidate flow when the active document changes or is disposed. */
    virtual void SaveLegacyState() {}
    virtual void RestoreLegacyState() {}
    virtual void Open(ITfContext *pic) = 0;
    virtual void Close() = 0;
    /* A boundary arrived while a FE21 conversion is live: end it keeping what
     * is shown (one commit) before the boundary drains the layer. */
    virtual void FinishConversion(ITfContext *pic) = 0;
    /* The toggle handler: opens, closes, or is refused for a
     * candidate-less anchor; eats exactly when the window answered. */
    virtual void Toggle(ITfContext *pic, unsigned long vk, BOOL *pfEat) = 0;
    /* The open window's list keys (Enter/Esc/arrows/pages/digits).
     * Returns true when the key was ours; a refused key closes the
     * window and falls through so typing continues. */
    virtual bool ListKey(ITfContext *pic, unsigned long vk, BOOL *pfEat) = 0;
    /* While the window is open, its keys are ours in the test phase -
     * the same shared-predicate rule the toggle binding uses. */
    virtual bool EatsListKey(unsigned long vk) const = 0;
    /* The candidate-count decision BOTH phases share (test and down are
     * one decision): the whole buffered word is looked up first, and when
     * that yields 0 while the word has more than one syllable, the LAST
     * syllable is looked up instead (issue #100). *fallback returns true
     * when the list would anchor to the last syllable. With no composition
     * it reads the client selection and looks the Hanja up in reverse
     * (FE22); *reverse returns true for that list. */
    virtual int ListCount(ITfContext *pic, bool *fallback, bool *reverse) = 0;
    /* The tier-F1 observation channel: fold the flow's own state into
     * the shell's snapshot (the cand* and suggest* fields). */
    virtual void Observe(HunminTsfSnapshot *out) = 0;

    /* --- FE24 suggestion presentation (separate state from Hanja) --- */
    virtual bool SuggestActive() const = 0;
    virtual int SuggestShownCount() const = 0;
    /* A key configured as HUNMIN_KEY_CANDIDATE_SELECT while the suggestion
     * list is current (engine classifier answer). */
    virtual bool EatsSuggestionKey(const hunmin_key_event &ev) const = 0;
    /* Choose shown row (0-based) for the current suggestion. Calls
     * candidate_choose first; false on stale/out-of-range (no ring select/settle
     * or delivery). */
    virtual bool ChooseSuggestion(ITfContext *pic, int row) = 0;
    /* Refresh/snapshot/present the suggestion list (after delivery settles). */
    virtual void RefreshSuggestion(ITfContext *pic, bool restoreOnly = false) = 0;
    /* Owner-thread drain of any completed deferred mixed request (message-loop
     * WM_APP callback and deterministic test/FlushPendingDocWrites drain). */
    virtual void PollMixed() = 0;
    /* Capture+settle after a key delivery settled: closes any previous pending
     * round from the post-key whole typed word and refreshes a new list. */
    virtual void OnKeyDeliverySettled(ITfContext *pic, bool restoreOnly = false) = 0;
    /* Boundary before delivery: capture the whole typed word (caller holds it),
     * hide the suggestion and settle the pending round dismissed/retyped. */
    virtual void OnBoundaryBeforeDelivery(const std::string &finalWordPrecomposed, bool hasFinalWord) = 0;
    /* A navigation/list key classified HUNMIN_KEY_CANDIDATE while FE24 only owns
     * the surface: close the suggestion and settle from the captured word. */
    virtual void CloseSuggestionBeforeReclassify(const std::string &finalWordPrecomposed, bool hasFinalWord) = 0;
    /* Hanja key: close/settle the suggestion dismissed before the lookup. */
    virtual void DismissForHanja(ITfContext *pic) = 0;
    /* Manual mode/config switch before a clear boundary outcome. */
    virtual void SettlePendingModeSwitched() = 0;
    /* Focus loss/Deactivate/abandoned word: explicit UNKNOWN preserving sd. */
    virtual void SettlePendingUnknown() = 0;
    /* Secure field: the shared hook already settled; hide presentation without
     * re-settling or overwriting the record. */
    virtual void HideSuggestionAfterExternalSettle() = 0;
    /* Document/context change (FE23): close suggestion, settle pending from the
     * captured final word (or UNKNOWN if unobserved); selected-uncommitted
     * pending becomes UNKNOWN. */
    virtual void OnContextChange(const std::string &finalWordPrecomposed, bool hasFinalWord) = 0;
    /* A row click/tap on the suggestion popup (presentation callback): match
     * the clicked row's current text to the offered list and choose it; a
     * stale row is a no-op. The tier-F1 click seam because the mock has no
     * window geometry. */
    virtual void ClickSuggestionRow(int row) = 0;
    /* Posted interim candidate-drain result callback. */
    virtual void OnCandidateDrainResult(bool accepted, uint64_t seq) = 0;
    /* Backspace arrived while a queued selected candidate was unsettled:
     * settle backspace-undone (mc=none), discard local judgement, drop drain. */
    virtual bool HasQueuedSelectedCandidate() const = 0;
    virtual void SettleQueuedSelectionBackspaceUndone() = 0;
    /* Latency log observables (model refresh/snapshot and writer time). */
    virtual uint64_t LastRefreshUs() const = 0;
    virtual uint64_t LastRecordUs() const = 0;
};

class LangBarItem;
class DisplayAttr;

/* The langbar item's READ seam on the shell (S6): the item owns the bar
 * surface, the shell owns the mode. One question, so the item never sees
 * the engine, the composition or the settings state. */
struct LangBarHost {
    virtual ~LangBarHost() = default;
    virtual bool HangulMode() const = 0;
};

/* The shell: COM object identity unchanged, the seams implemented with
 * one-line forwards. Owns the TSF callbacks, the composition write
 * machinery, the langbar item, and the settings bridge. */
class CTextService : public ITfTextInputProcessor,
                     public ITfThreadMgrEventSink,
                     public ITfKeyEventSink,
                     public ITfCompositionSink,
                     public ITfDisplayAttributeProvider,
                     public TsfCore,
                     public CandBackend,
                     public HunminDeliveryRegistry,
                     public LangBarHost {
public:
    CTextService();
    virtual ~CTextService();

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override;
    STDMETHOD_(ULONG, AddRef)() override;
    STDMETHOD_(ULONG, Release)() override;

    /* Issue #71: re-read the configuration store and rebuild the live
     * session - the settings dialog's Apply path, no process restart.
     * Activate() reuses it, so there is exactly one config-read + rebuild
     * in the adapter (never two that could drift). */
    void ApplyConfigStore();

    /* The langbar item's change notification (issue #103) AND its install site
     * (maintainer ruling 2026-10-29): the caller passes the thread manager it
     * holds, the function obtains ITfLangBarItemMgr from it, adds the item, and
     * notifies the kernel sink the bar installed at AddItem. */
    void UpdateLangBarItem(ITfThreadMgr *ptm);

    /* The language-toggle core (issue #103): flip, conversion compartment,
     * langbar notification, the composition-boundary flush, and the ic
     * rebuild with the other slot's layout, in one place. */
    void ToggleModeCore(ITfContext *pic);

    /* ReqMode8's automatic switch (issue #164, ruled 2026-11-01): the ENGINE judges at
     * the boundary and has already delivered the word in the judged language;
     * this performs the MODE half -- the layer's switch, then the two host
     * surfaces that show it. Called after every key, and it does nothing when
     * the engine has no judgement. Returns the boundary text the switch itself
     * inserted (empty in the normal case), which belongs to the key's trace
     * line the same way fcitx5 adds its own `switched` string. */
    std::string ApplyJudgement(ITfContext *pic);
    /* Apply a known language judgement value (used by candidate selection
     * after kept settlement, never re-reading the engine). */
    std::string ApplyJudgementLanguage(ITfContext *pic, int judged);
    /* ReqMode13's state as THIS delivery can honour it (issue #175, ruled
     * 2026-11-02: "interim model cannot support autoswitch"). The interim path
     * moves the finished word into the document per key, so at its boundary the
     * layer holds no whole word to judge; the option is therefore only ON while
     * the native path is active, and it is re-applied whenever that flips. */
    bool AutoswitchOn() const { return autoswitch_ != 0 && !legacyMode_; }
    void ApplyAutoswitch();

    STDMETHOD(Activate)(ITfThreadMgr *ptm, TfClientId tid) override;
    STDMETHOD(Deactivate)() override;
    STDMETHOD(EnumDisplayAttributeInfo)(IEnumTfDisplayAttributeInfo **ppEnum) override;
    STDMETHOD(GetDisplayAttributeInfo)(REFGUID guid, ITfDisplayAttributeInfo **ppInfo) override;
    STDMETHOD(OnInitDocumentMgr)(ITfDocumentMgr *pdm) override;
    STDMETHOD(OnUninitDocumentMgr)(ITfDocumentMgr *pdm) override;
    STDMETHOD(OnSetFocus)(ITfDocumentMgr *pdmFocus, ITfDocumentMgr *pdmPrevFocus) override;
    STDMETHOD(OnPushContext)(ITfContext *pic) override;
    STDMETHOD(OnPopContext)(ITfContext *pic) override;
    STDMETHOD(OnSetFocus)(BOOL fFocus) override;
    STDMETHOD(OnTestKeyDown)(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) override;
    STDMETHOD(OnKeyDown)(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) override;
    STDMETHOD(OnTestKeyUp)(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) override;
    STDMETHOD(OnKeyUp)(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) override;
    STDMETHOD(OnPreservedKey)(ITfContext *pic, const GUID &rguid, BOOL *pfEat) override;
    STDMETHOD(OnCompositionTerminated)(TfEditCookie ecWrite, ITfComposition *pComposition) override;

    /* FE25 production wiring (#468): shared engine sink bind/sync/attach,
     * ingest trigger and live-key call on the layer-owner thread. */
    void SyncSuggestionEngine() override;
    void DetachSuggestionLayer();
    void TriggerSuggestionIngest();
    void NoteSuggestionLiveKey(uint32_t key_base, bool was_hangul,
                               const char *layout);

    /* --- the seams, implemented --- */
    /* TsfCore */
    hunmin_buffered_preedit *Layer() override { return preedit_; }
    std::wstring ComposeDisplay() override;
    std::wstring ComposeInFlight() override;
    std::wstring TakeFinishedWord() override;
    void ComposeReset() override;
    void InsertText(ITfContext *pic, const std::wstring &text) override;
    void CompositionWrite(ITfContext *pic) override;
    void InsertBufferedWord(ITfContext *pic) override;
    bool ApplyCandidateText(ITfContext *pic, const std::wstring &text) override;
    void OnDeliverySettled(ITfContext *pic, bool restoreOnly = false) override;
    void OnCandidateDrainResult(bool accepted, uint64_t seq) override;
    bool DeliveryHasFocus() override;
    bool DeliveryFocusIsTemporaryLoss() override;
    void OnDeliveryFocusLost() override;
    int ApplyCandidateJudgement(ITfContext *pic, int language) override;
    /* CandBackend */
    Delivery *ActiveDelivery() override { return delivery_; }
    hunmin_ctx *EngineContext() override { return ctx_; }
    ITfContext *LastCtx() override { return lastCtx_; }
    const char *HangulLayoutId() const override { return hangulId_.c_str(); }
    const char *LatinLayoutId() const override { return latinId_.c_str(); }
    void FlushPending() override { if (delivery_) delivery_->FlushPending(); }
    bool CaretRect(ITfContext *pic, RECT *rcOut, bool *haveCaretOut, GUITHREADINFO *gtiOut) override;
    void SetConversionDisplay(const std::string &utf8) override;
    void ConversionDisplayChanged(ITfContext *pic) override;
    bool ReadSelection(ITfContext *pic, std::string *utf8Out) override;
    bool ReplaceSelection(ITfContext *pic, const std::wstring &text) override;
    /* HunminDeliveryRegistry */
    void RegisterDeliveryFactory(HunminDeliveryFactory *factory) override;
    bool UseDelivery(const char *name) override;
    /* LangBarHost */
    bool HangulMode() const override { return hangulMode_; }

    /* The observation channel (tier F1). */
    HunminTsfSnapshot Snapshot();
    /* FE24 choose seam (also the tier-F1 tap/click test seam; the mock has no
     * window geometry). Calls candidate_choose first; false on stale. */
    bool ChooseSuggestionAt(ITfContext *pic, int row) { return cand_ && cand_->ChooseSuggestion(pic, row); }
    /* FE24 click/tap seam (the mock never creates the popup HWND): the flow's
     * OnRowClick path, matching the clicked row text before choosing. */
    void ClickSuggestionRowAt(int row) { if (cand_) cand_->ClickSuggestionRow(row); }

    /* Bookkeeping the key path shares: the context of the live key stream
     * (the composition moves with it) and the entry settle of a posted
     * doc write. */
    void TrackKeyContext(ITfContext *pic);
    void SettleOldDocumentNotes(ITfContext *pic);
    /* FE24/FE25 whole typed word snapshot (NFD accessor copied, then
     * precomposed once). True when the layer could be read; out may be empty. */
    bool CaptureTypedWordPrecomposed(std::string *out);
    /* Issue #420: whether this key's context is the top context of the
     * thread manager's focused document, with the keystroke sink still
     * focused. Both key phases ask this before claiming or feeding. */
    bool HasEditContextFocus(ITfContext *pic);
    /* Drop the in-flight word and any live composition without delivering
     * or judging it (keystroke/keyboard focus loss, issues #420 and #512). */
    void DiscardInFlightWord();
    void FlushPendingDocWrites() {
        delivery_->FlushPending();
        if (cand_)
            cand_->PollMixed();
    }
    /* Read GUID_PROP_INPUTSCOPE through the shared mapping and apply the
     * shared pure policy. A bypass purges the in-flight composition here,
     * before either key phase can compose or judge anything. */
    bool HintBypass(ITfContext *pic);

private:
    /* The composition write machinery (issue #98): one edit session
     * class makes the composition exist and shows the whole buffered
     * word in it, underlined. */
    class CompositionSession;
    /* The boundary insert and the caret-rect fetch edit sessions. */
    class FlushSession;
    class RectSession;
    class SelectionReadSession;
    class SelectionReplaceSession;
    /* Issue #144: take back the text a non-edit host fused into its document
     * when it terminated our composition, so the next composition replaces it
     * rather than appending after it. */
    bool AdoptHostFusedCopy(TfEditCookie ec, ITfRange *sel);

    /* Activate/Deactivate halves: the two advice registrations, the
     * delivery-mode detection, and the engine flush the boundary paths
     * share. UnadviseSinks() withdraws the advice only; ReleaseThreadMgr()
     * drops the manager reference, last, after the lang-bar item is off. */
    void AdviseSinks();
    void UnadviseSinks();
    void ReleaseThreadMgr();
    void DetectLegacyMode();

    void LoadToggleKeys(const HunminTsfConfig &cfg);
    void LoadHanjaKey(const HunminTsfConfig &cfg);
    void RebuildLayer();
    void BuildLayer();
    void RefreshHostClass();
    void SelectDeliveryForLegacyMode();
    void SetActiveLegacyMode(bool legacy);
    void ResetActiveForRebuild(bool configApply);
    void PublishHostState();

    /* FE23 (#518): per-document composing state keyed by
     * document manager. The active document's fields stay in the service
     * members below; a switch parks them here and restores them on return. */
    struct DocState {
        ITfDocumentMgr *docMgr = nullptr;
        ITfContext *lastCtx = nullptr;
        hunmin_buffered_preedit *preedit = nullptr;
        std::unique_ptr<Candidates> cand;
        ITfComposition *composition = nullptr;
        ITfContext *compCtx = nullptr;
        std::wstring compText;
        std::wstring conversionDisplay;
        std::wstring hostFusedCopy;
        bool hostInsertPending = false;
        bool hangulMode = true;
        bool legacyMode = false;
        bool hostClassicEdit = false;
        DeliveryState delivery;
        ~DocState();
    };
    static constexpr size_t kMaxRetainedDocs = 8;
    std::vector<std::unique_ptr<DocState>> retainedDocs_;
    std::unique_ptr<DocState> ParkActiveDoc(ITfDocumentMgr *docMgr);
    void LoadDocState(std::unique_ptr<DocState> state, ITfContext *pic = nullptr);
    void CreateFreshDocState(ITfContext *pic, ITfDocumentMgr *docMgr, bool mode);
    std::unique_ptr<DocState> TakeRetainedDoc(ITfDocumentMgr *docMgr);
    void ExchangeActiveDoc(DocState &state);
    void DisposeActiveDocument(bool configApply, bool keepCandidates = false,
                               bool discardComposition = false);
    void DisposeDocState(std::unique_ptr<DocState> state, bool configApply,
                         bool discardComposition = false);
    void DisposeRetainedDocs(bool configApply = false);
    void ReconcileRestoredContext(ITfContext *pic);
    void SwitchDocumentContext(ITfContext *pic);

    bool IsModeToggle(WPARAM wParam);
    /* The same key with ANY modifiers held: the compound press's entry point. */
    bool IsLanguageKeyVk(WPARAM wParam);
    void ApplyModeToggle(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat);
    /* The compound press (SPEC-MODES §MODES-key-assignment, ruled 2026-10-31): a chord modifier
     * held with the Han/Eng key carries a special function instead of switching
     * languages. The BINDING is the engine's value, so the adapter translates
     * (mods, shift) into the shared key event and asks the layer which function
     * this gesture carries -- it never tabulates modifiers itself. */
    hunmin_key_event LanguageKeyEvent(WPARAM wParam) const;
    void ApplyLanguageKeyPress(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat);
    bool LanguageKeyEaten(WPARAM wParam);
    /* The host the engine calls back into for a performed function: what this
     * platform can do (voice input does not exist here yet) and how. */
    static int SpecialSupports(void *user, hunmin_special_function fn);
    void SpecialPerform(hunmin_special_function fn);
    bool IsCandidateToggle(WPARAM wParam);
    bool IsKeyOfPassage(WPARAM wParam);
    void DrainAndPass(ITfContext *pic, WPARAM wParam, BOOL *pfEat, const char *tag);
    static uint32_t VkToBase(WPARAM wParam);
    static hunmin_key_id VkToKeyId(WPARAM wParam);
    hunmin_key_event MakeKeyEvent(WPARAM wParam, bool candidatesOpen) const;
    hunmin_key_action ClassifyFe24Key(WPARAM wParam, bool candidatesOpen) const;
    static bool IsModifierVk(WPARAM wParam);
    void HarvestFinalised();
    void FeedEngineKey(ITfContext *pic, WPARAM wParam, BOOL *pfEat);
#ifdef HUNMIN_TRACE
    /* One trace line: the layer's language AFTER the key is the session's
     * `mode`, so this is the ONE place the TIP reads it (issue #374). */
    void TraceKey(const hunmin_key_event &ev, const char *commit, const char *preedit, bool consumed);
#endif
    void CompositionEnd(ITfContext *pic, const std::wstring &text);
    bool CompositionEndWithStatus(ITfContext *pic, const std::wstring &text, bool candidateEnd,
                                  bool preserveContext = false);
    bool InsertTextWithStatus(ITfContext *pic, const std::wstring &text);
    void DetachComposition();
    /* FE23 same-document view switch: detach the old composition (commit_word
     * delivers its word and updates the ring) without ComposeReset wiping the
     * context ring. */
    void DetachCompositionPreservingContext();
    void ApplyContextChange(ITfContext *pic);
    /* Drop the shown composition WITHOUT delivering or judging it (a hint
     * bypass is a pass-through, not a boundary). */
    void PurgeHintComposition(ITfContext *pic);
    void UpdateConversionCompartment();
    void BoundaryFlush(ITfContext *pic);

    LONG ref_;
    ITfThreadMgr *threadMgr_;
    TfClientId clientId_;
    DWORD sinkCookie_;
    hunmin_ctx *ctx_;
    /* The shared buffered/syllable layer (issue #128): owns the word, the
     * boundary and the commit unit. Nothing adapter-side buffers text. */
    hunmin_buffered_preedit *preedit_;
    bool hangulMode_;
#ifdef HUNMIN_SUGGESTION_RECORD
    char suggestion_model_[49] = {0};
    hunmin_buffered_preedit *suggestion_attached_ = nullptr;
    int suggestion_synced_ = 0;
    int suggestion_layouts_prepared_ = 0;
#endif
    /* The resolved layout pair (issue #66): hangulMode_ switches between
     * these, config-read at Activate and re-read by the settings dialog
     * (#71). Defaults match the fcitx5 addon config. */
    std::string hangulId_, latinId_;
    /* The commit unit the layer is built with (issue #128): "word" or
     * "syllable", from HunminTsfConfig. ApplyConfigStore refreshes it. */
    char commitUnit_[HUNMIN_TSF_COMMIT_UNIT_CAP] = "word";
    /* The special-function modifier overrides (#375), "v1:<fn>:<mods>;..." as
     * stored; RebuildLayer seeds them onto the layer with special_bind. */
    char specialMods_[HUNMIN_TSF_SPECIAL_MODS_CAP] = "";
    /* #308 canonical candidate selection-key list, refreshed by ApplyConfigStore. */
    char candidateSelectKeys_[HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP] = HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT;
    /* ReqMode13's ON/OFF as the layer was last told it (issue #175): the
     * engine's value, not a second setting -- the dialog reads the engine and
     * the engine vetoes this where its data is absent (B3, #169). */
    int autoswitch_ = 0;
    /* #498/FE26: the last loaded configuration snapshot (extended rows) and
     * the last observed suggestion-reset nonce. */
    HunminTsfConfig config_ = {};
    unsigned lastSuggestionResetNonce_ = 0;
    int candidateShownMax_ = 2;
    int candidateListMax_ = 0;
    int candidateShowExact_ = 0;
    int candidateMinMarginMilli_ = 0;
    int candidateGuardDist0_ = 1;
    int candidateGuardSuppressValid_ = 0;
    int candidateEditRadius_ = 1;
    int suggestionRecord_ = 0;
    /* Mode-toggle bindings (maintainer instruction: the Han/Eng key is the
     * default; additional keys configure through the store). Always carries
     * the bare physical Han/Eng key - the platform alternate that survives
     * every rebinding, the rule Android's KeyAction.HANGUL_ENG encodes. */
    std::vector<HunminKeyCombo> toggleKeys_;
    /* The last special function the host performed (the snapshot's
     * lastSpecial): 0 = none, otherwise a hunmin_special_function. */
    int lastSpecial_ = 0;
    /* The candidate-window key (issue #67): ONE binding, default the bare
     * physical Hanja key, re-read by ApplyConfigStore with everything else.
     * F9 is deliberately NOT in the default set any more (maintainer
     * instruction), but a stored binding can name it. */
    HunminKeyCombo hanjaCombo_;
    RECT preeditRect_;
    bool hasPreeditRect_;
    ITfContext *lastCtx_;
    /* Issue #420: ITfKeyEventSink::OnSetFocus(FALSE) clears this; TRUE sets
     * it. A key arriving while it is clear passes through untouched. */
    bool keyFocus_ = true;
    hunmin_editor_hint editorHint_ = HUNMIN_EDITOR_HINT_NONE;

    /* Native composition preedit (issue #98): the ITfComposition the
     * engine's in-flight text lives in, the context it belongs to, and the
     * text currently shown in it. */
    ITfComposition *composition_;
    ITfContext *compCtx_;
    std::wstring compText_;
    /* FE21 (#303): the conversion display override. Non-empty only while a
     * candidate-conversion session is live; ComposeDisplay prefers it and
     * ComposeReset drops it. */
    std::wstring conversionDisplay_;
    /* Issue #144: a host that is NOT a classic edit control terminated our
     * composition mid-word and fused the composition text into its own
     * document. The native path stays (the interim path's EM writes reach
     * nothing there); the next composition re-adopts this copy - it starts
     * one range earlier, so its first write replaces the copy instead of
     * appending after it. Consumed by the next composition start. */
    std::wstring hostFusedCopy_;
    /* Issue #350: a key the client owned (English passthrough, Ctrl+V) may
     * have put text in the document before our next composition starts. When
     * the host hands that text back as a non-empty selection, composition
     * start must not rewrite it. Consumed by the next composition start. */
    bool hostInsertPending_ = false;
    /* The preedit styling channel (S7): owns the GUID atom. */
    std::unique_ptr<DisplayAttr> displayAttr_;

    /* Latency line attribution state (HUNMIN_SUGGESTION_RECORD + runtime
     * opt-in + HUNMIN_TSF_CANDIDATE_LAT=1; docs/DESIGN-TSF-CANDIDATE.md §7.3). */
    STDMETHOD(OnTestKeyDownImpl)(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat);
    STDMETHOD(OnKeyDownImpl)(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat);
#ifdef HUNMIN_SUGGESTION_RECORD
    void LatencyBeginTestKey();
    void LatencyEndTestKey(WPARAM wParam, BOOL eat);
    void LatencyBeginDownKey();
    void LatencyEndDownKey();
    void LatencyNoteDeliverySettled();
    void LatencyCompleteAfterDrain();
    void LatencyAbandonPending();
    void LatencyEmit(uint64_t handlerUs, uint64_t drainUs, int reason);
    bool latInKey_ = false;
    bool latAwaitDown_ = false;
    bool latTestEmitted_ = false;
    bool latSkipEmit_ = false;
    bool latPendingDrain_ = false;
    uint64_t latKeyStartUs_ = 0;
    uint64_t latPendingStartUs_ = 0;
    uint64_t latPendingHandlerEndUs_ = 0;
    uint64_t latKeyRefreshUs_ = 0;
    uint64_t latKeyRecordUs_ = 0;
#endif

    bool interimForce_ = false;
    bool legacyMode_ = false; /* the mode flag; delivery_ carries the behaviour */
    /* FE23: per-document host class used when a parked composition is
     * terminated; GetFocus() at that later callback belongs to the active
     * document, not the parked one. */
    bool hostClassicEdit_ = false;
    bool endingSelf_ = false; /* between EndComposition entry and return */
    /* FE24: our own composition end for a chosen candidate must not call
     * ComposeReset (which would wipe the context ring candidate_choose filled). */
    bool endingForCandidate_ = false;
    /* FE23: a same-document view switch detaches the composition without
     * ComposeReset clearing the context ring. */
    bool endingPreserveContext_ = false;
    /* OnTestKeyDown already fed this key because the engine declined it:
     * the host may still call OnKeyDown, which must not feed it a second
     * time. Cleared at the start of every test-phase classification. */
    WPARAM testDeclinedKey_ = 0;

    /* The registered features (DIP): factories registered by the
     * components, the shell constructs/owns the instances. */
    struct DeliverySlot {
        const char *name = nullptr;
        std::unique_ptr<Delivery> impl;
    };
    std::vector<HunminDeliveryFactory *> registry_;
    std::vector<DeliverySlot> deliveries_;
    Delivery *delivery_ = nullptr;
    std::unique_ptr<Candidates> cand_;

    /* The tear-off language-bar item (S6): the shell holds one reference
     * from construction; the manager holds another only between AddItem
     * and RemoveItem. */
    LangBarItem *langbar_ = nullptr;
};

#endif /* HUNMIN_TSF_TSF_H_ */
