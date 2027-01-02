/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The delivery seam's implementations (issue #119): NativeDelivery (the
 * #98 composition path) and InterimDelivery (the #119 interim path for
 * classic default-sink hosts, the deferral machinery included). Defined
 * against the TsfCore slot and registered as factories into the shell
 * (DIP): this TU knows nothing of CTextService.
 *
 * The interim deferral measurement: the EM_* writes must not run INSIDE a
 * TSF callback - the first inline write fired a re-entrant
 * ITfThreadMgrEventSink::OnSetFocus(NULL) storm (msftedit's TSF store
 * settling the out-of-band selection change) and every keystroke sent
 * while it ran was lost before reaching OnTestKeyDown. So the write is
 * POSTED and runs on the app's UI thread from a thread timer, or at the
 * ENTRY of the next key event, whichever comes first.
 */
#include "delivery.h"

#include "utf.h"

#include <richedit.h> /* CHARRANGE, EM_EXSETSEL - the class-aware EM writes */
#include <windows.h>

/* ---- NativeDelivery: the #98 composition path ---- */

class NativeDelivery : public Delivery {
public:
    explicit NativeDelivery(TsfCore &core) : core_(&core) {}
    void Consumed(ITfContext *pic, bool restoreOnly) override {
        core_->CompositionWrite(pic);
        /* FE24 refresh runs once per consumed key AFTER delivery settles
         * (docs/DESIGN-TSF-CANDIDATE.md §3.1); the layer state is updated by
         * then and the composition reflects the delivered text. */
        core_->OnDeliverySettled(pic, restoreOnly);
    }
    void Boundary(ITfContext *pic) override { core_->InsertBufferedWord(pic); }
    std::string CandidateAnchor() override {
        /* The whole buffered word: accumulated finalised syllables plus
         * the in-flight preedit - the multi-syllable lookup the
         * dictionary tables are keyed by (krdict words, idioms).
         * fcitx5 anchors to its preedit only because it commits each
         * syllable immediately. */
        return HunminWideToUtf8(core_->ComposeDisplay());
    }
    bool CandidateCommit(ITfContext *pic, const std::wstring &replacement) override {
        core_->ComposeReset(); /* drop the composition the list anchored to */
        /* The chosen Hanja is not the layer's word, so it does not go through
         * the layer: the composition is ended WITH it, which replaces the
         * composed text in place instead of appending after it. */
        core_->InsertText(pic, replacement);
        return true;
    }
    CandidateDeliveryResult ApplyChosenCandidate(ITfContext *pic, const std::wstring &text,
                                                 uint64_t seq) override {
        (void)seq;
        /* The shell owns the status-returning composition end / flush-insert;
         * candidate_choose already cleared the engine word and updated the
         * context ring, so no ComposeReset/commit_word runs here. */
        return core_->ApplyCandidateText(pic, text) ? CandidateDeliveryAcceptedNow
                                                    : CandidateDeliveryRefused;
    }
    void FlushPending() override {}
    void CaptureDeadCopy(const std::wstring &) override {}
    TsfCore *core_;
};

/* ---- InterimDelivery: the #119 interim path ----
 *
 * The doc model: [finalised word][in-flight span]; the span
 * [preStart_, preStart_+preLen_) is the ONLY text the mode rewrites,
 * always through ONE select + ONE EM_REPLACESEL (ReplaceSpan) -
 * piecewise span edits accumulate (measured: 1+1+1+2+2+2 chars for
 * 7 keys; jamotong_ime's manual section 8.2, artifact ㄱ가간...).
 * NO overlay window (maintainer instruction 2026-10-20). The styled
 * composition underline is NOT reproduced on this path (fInterimChar
 * selection: SetSelection E_INVALIDARG measured on both host
 * classes) - plain-text preedit is the accepted shape
 * (docs/TSF-INTERIM-INPUT-SPIKE.md 4-6).
 */
class InterimDelivery : public Delivery {
public:
    explicit InterimDelivery(TsfCore &core) : core_(&core) {}
    ~InterimDelivery() override {
        StopTimer();
        if (timerWnd_) {
            DestroyWindow(timerWnd_);
            timerWnd_ = nullptr;
        }
    }

    HWND interimHwnd_ = nullptr; /* the edit control (resolved once) */
    unsigned long interimPid_ = 0; /* control identity guard across parked waits */
    unsigned long interimTid_ = 0;
    LONG preStart_ = 0; /* doc offset where the span begins */
    size_t preLen_ = 0; /* the span's current char count */
    std::wstring pendingDeadCopy_; /* a fused copy awaiting deletion */
    std::wstring pendingReplacement_; /* a chosen Hanja replacing the span */
    /* FE24 candidate replacement drain: distinct from the boundary drain; empty
     * text is a valid replacement (has flag distinguishes it from none). */
    std::wstring pendingCandidateText_;
    bool pendingCandidateHas_ = false;
    uint64_t pendingCandidateSeq_ = 0;
    enum PendingWrite { kPendingNone, kPendingWrite, kPendingDrain, kPendingCandidateDrain };
    PendingWrite pendingWriteKind_ = kPendingNone;
    bool pendingRestoreOnly_ = false; /* #509: consumed BackSpace restore bit for the pending write */
    /* FE27 E7: the write timer is owned by this delivery's own hidden window,
     * never a process-global writer pointer + thread timer id. */
    HWND timerWnd_ = nullptr;
    static const UINT_PTR kWriteTimerId = 1;

    static LRESULT CALLBACK TimerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_TIMER) {
            auto *self = reinterpret_cast<InterimDelivery *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (self)
                self->Dispatch();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    bool EnsureTimerWindow() {
        if (timerWnd_)
            return true;
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof wc;
        wc.cbWndExtra = sizeof(LONG_PTR);
        wc.lpfnWndProc = &InterimDelivery::TimerWndProc;
        wc.hInstance = inst;
        wc.lpszClassName = L"HunminTsfInterimTimer";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        HWND h = CreateWindowExW(0, L"HunminTsfInterimTimer", L"", 0, 0, 0, 0, 0,
                                 HWND_MESSAGE, nullptr, inst, nullptr);
        if (!h)
            return false;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)this);
        timerWnd_ = h;
        return true;
    }
    void ArmTimer() {
        if (EnsureTimerWindow())
            SetTimer(timerWnd_, kWriteTimerId, 10, nullptr);
    }
    void StopTimer() {
        if (timerWnd_)
            KillTimer(timerWnd_, kWriteTimerId);
    }

    void Consumed(ITfContext *pic, bool restoreOnly) override {
        (void)pic;
        pendingRestoreOnly_ = restoreOnly;
        Post(kPendingWrite);
    }
    void Boundary(ITfContext *pic) override {
        (void)pic;
        Post(kPendingDrain);
    }
    void FlushPending() override { Dispatch(); }
    void ResumePending() override {
        if (pendingWriteKind_ == kPendingNone)
            return;
        ArmTimer();
    }
    void SaveState(DeliveryState *out) override {
        if (!out)
            return;
        *out = DeliveryState();
        out->saved = true;
        out->hwnd = interimHwnd_;
        out->hwndPid = interimPid_;
        out->hwndTid = interimTid_;
        out->preStart = preStart_;
        out->preLen = preLen_;
        out->pendingDeadCopy = pendingDeadCopy_;
        out->pendingReplacement = pendingReplacement_;
        out->pendingCandidateText = pendingCandidateText_;
        out->pendingCandidateHas = pendingCandidateHas_;
        out->pendingCandidateSeq = pendingCandidateSeq_;
        out->pendingWriteKind = (int)pendingWriteKind_;
        out->pendingRestoreOnly = pendingRestoreOnly_;
        ClearState();
    }
    void RestoreState(const DeliveryState &in) override {
        ClearState();
        if (!in.saved)
            return;
        interimHwnd_ = (HWND)in.hwnd;
        interimPid_ = in.hwndPid;
        interimTid_ = in.hwndTid;
        preStart_ = in.preStart;
        preLen_ = in.preLen;
        pendingDeadCopy_ = in.pendingDeadCopy;
        pendingReplacement_ = in.pendingReplacement;
        pendingCandidateText_ = in.pendingCandidateText;
        pendingCandidateHas_ = in.pendingCandidateHas;
        pendingCandidateSeq_ = in.pendingCandidateSeq;
        pendingWriteKind_ = (PendingWrite)in.pendingWriteKind;
        pendingRestoreOnly_ = in.pendingRestoreOnly;
    }
    void ClearState() override {
        if (pendingWriteKind_ != kPendingNone)
            StopTimer();
        pendingWriteKind_ = kPendingNone;
        pendingRestoreOnly_ = false;
        pendingDeadCopy_.clear();
        pendingReplacement_.clear();
        pendingCandidateText_.clear();
        pendingCandidateHas_ = false;
        pendingCandidateSeq_ = 0;
        preStart_ = 0;
        preLen_ = 0;
        interimHwnd_ = nullptr;
        interimPid_ = 0;
        interimTid_ = 0;
    }
    void CaptureDeadCopy(const std::wstring &copy) override {
        pendingDeadCopy_ = copy;
        preStart_ = 0;
        preLen_ = 0;
        Post(kPendingWrite);
    }
    /* The one-char ruling (maintainer, 2026-10-20: "in interim mode,
     * only one char conversion should be supported"): the finalised
     * syllables are document text outside the span the mode rewrites,
     * so the anchor is the IN-FLIGHT preedit only, and a candidate
     * that is not exactly one character is refused whole - the
     * whole-word anchor's multi-char candidates cannot commit without
     * corrupting the word (measured: 안녕 + 安寧 → 안安寧). */
    std::string CandidateAnchor() override {
        return HunminWideToUtf8(core_->ComposeInFlight());
    }
    bool CandidateCommit(ITfContext *pic, const std::wstring &replacement) override {
        (void)pic;
        if (replacement.size() != 1 || preLen_ == 0)
            return false; /* refused: the word stays intact */
        core_->ComposeReset(); /* drop the syllable the list anchored to */
        pendingReplacement_ = replacement; /* the drain rewrites the span to it */
        Post(kPendingDrain);
        return true;
    }

    CandidateDeliveryResult ApplyChosenCandidate(ITfContext *pic, const std::wstring &text,
                                                 uint64_t seq) override {
        /* Absent control or no held in-flight span: refused (never queued).
         * ResolveControl is the same resolution the drain uses. */
        if (!ResolveControl(pic) || preLen_ == 0)
            return CandidateDeliveryRefused;
        pendingCandidateText_ = text;
        pendingCandidateHas_ = true;
        pendingCandidateSeq_ = seq;
        Post(kPendingCandidateDrain);
        return CandidateDeliveryQueued;
    }

    bool OwnsDocumentText() const override { return true; }
    bool HasPendingWrite() const override {
        return pendingWriteKind_ == kPendingWrite || pendingWriteKind_ == kPendingCandidateDrain;
    }

    /* FE24 focus loss / context switch / Deactivate / secure bypass: drop the
     * posted candidate drain before it can replace the old span. The refusal is
     * reported through the same callback the drain would use, so a selected
     * round settles explicit UNKNOWN preserving sd instead of later kept. */
    bool CancelPendingCandidateDrain() override {
        if (pendingWriteKind_ != kPendingCandidateDrain)
            return false;
        const uint64_t seq = pendingCandidateSeq_;
        pendingWriteKind_ = kPendingNone;
        pendingCandidateText_.clear();
        pendingCandidateHas_ = false;
        pendingCandidateSeq_ = 0;
        StopTimer();
        hunmin_logger.log("interim candidate drain cancelled: seq=%llu\n", (unsigned long long)seq);
        core_->OnCandidateDrainResult(false, seq);
        return true;
    }

    void DropPendingCandidateDrain() override {
        if (pendingWriteKind_ != kPendingCandidateDrain)
            return;
        pendingWriteKind_ = kPendingNone;
        pendingCandidateText_.clear();
        pendingCandidateHas_ = false;
        pendingCandidateSeq_ = 0;
        StopTimer();
    }

    /* Issue #512 focus-loss cleanup: cancel every pending operation and drop
     * the span/control bookkeeping so a late timer or FlushPending cannot
     * write stale text into the old control or a new document's control. A
     * queued candidate drain still refuses exactly once, settling the
     * selected round UNKNOWN preserving sd through the shell. */
    void DiscardPendingState() override {
        const PendingWrite kind = pendingWriteKind_;
        const uint64_t seq = pendingCandidateSeq_;
        pendingWriteKind_ = kPendingNone;
        pendingRestoreOnly_ = false;
        StopTimer();
        pendingCandidateText_.clear();
        pendingCandidateHas_ = false;
        pendingCandidateSeq_ = 0;
        pendingReplacement_.clear();
        pendingDeadCopy_.clear();
        preStart_ = 0;
        preLen_ = 0;
        interimHwnd_ = nullptr;
        if (kind == kPendingCandidateDrain) {
            hunmin_logger.log("interim candidate drain cancelled by focus loss: seq=%llu\n",
                              (unsigned long long)seq);
            core_->OnCandidateDrainResult(false, seq);
        }
    }

    /* A commit arriving from the engine (the syllable unit delivers each
     * finalised syllable here; the buffered unit delivers only at the
     * boundary). The text REPLACES the span's current content and the span
     * advances past it, so the in-flight syllable lands after the delivered
     * text instead of on top of it. Measured defect before this: with the
     * per-syllable unit the document ended as the LAST syllable alone
     * ("안녕" typed, "녕" in the control) because the native InsertText path
     * wrote at the caret while the span still pointed at that range. */
    void InsertText(ITfContext *pic, const std::wstring &text) override {
        if (text.empty())
            return;
        HWND hwnd = ResolveControl(pic);
        if (!hwnd)
            return;
        RemoveDeadCopy(hwnd);
        if (preLen_ == 0 && preStart_ < 0)
            preStart_ = EmCaret(hwnd);
        ReplaceSpan(hwnd, text);
        preStart_ += (LONG)text.size();
        preLen_ = 0;
        hunmin_logger.log("interim: delivered %zu chars, span moves to %ld\n", text.size(), preStart_);
    }

    void Post(PendingWrite kind) {
        pendingWriteKind_ = kind;
        if (kind != kPendingWrite)
            pendingRestoreOnly_ = false;
        ArmTimer();
    }
    /* Runs the queued doc write. Called from the timer and from the
     * key events' entry (the mock tests drive it directly - they never
     * pump). */
    void Dispatch() {
        if (pendingWriteKind_ == kPendingNone)
            return;
        /* FE23 (#518): a temporary focus loss (null
         * focused document / keystroke focus loss) parks this pending
         * operation until the same document returns; no write runs while
         * unfocused. A focus move to a different document/context still runs
         * the shell's discard cleanup so stale text never reaches it. */
        if (!core_->DeliveryHasFocus()) {
            if (core_->DeliveryFocusIsTemporaryLoss()) {
                StopTimer();
                return;
            }
            core_->OnDeliveryFocusLost();
            return;
        }
        PendingWrite kind = pendingWriteKind_;
        pendingWriteKind_ = kPendingNone;
        StopTimer();
        if (kind == kPendingWrite)
            InterimWrite();
        else if (kind == kPendingDrain)
            InterimDrain();
        else if (kind == kPendingCandidateDrain)
            CandidateDrain();
    }
    /* The edit control the writes go through: the key events arrive on
     * the app's input thread, so GetFocus() is it - default-sink
     * contexts refuse IID_ITfContextOwner (measured). */
    HWND ResolveControl(ITfContext *pic) {
        if (interimHwnd_) {
            DWORD pid = 0;
            const DWORD tid = GetWindowThreadProcessId(interimHwnd_, &pid);
            if (IsWindow(interimHwnd_) &&
                (interimPid_ == 0 || (pid == interimPid_ && (interimTid_ == 0 || tid == interimTid_))))
                return interimHwnd_;
            /* The control this span belonged to is gone (or the handle was
             * reused): refuse rather than re-resolving GetFocus() to an
             * unrelated window. */
            interimHwnd_ = nullptr;
            interimPid_ = 0;
            interimTid_ = 0;
            hunmin_logger.log("interim: cached control gone/reused\n");
            return nullptr;
        }
        HWND hwnd = GetFocus();
        if (!hwnd && pic) {
            ITfContextOwner *owner = nullptr;
            if (SUCCEEDED(pic->QueryInterface(IID_ITfContextOwner, (void **)&owner)) && owner) {
                owner->GetWnd(&hwnd);
                owner->Release();
            }
        }
        if (!hwnd || !IsWindow(hwnd))
            hwnd = nullptr;
        interimHwnd_ = hwnd;
        interimPid_ = 0;
        interimTid_ = 0;
        if (interimHwnd_) {
            DWORD pid = 0;
            const DWORD tid = GetWindowThreadProcessId(interimHwnd_, &pid);
            interimPid_ = (unsigned long)pid;
            interimTid_ = (unsigned long)tid;
        }
        hunmin_logger.log("interim: control hwnd=%p\n", (void *)hwnd);
        return hwnd;
    }

    /* The ONE write primitive: the doc span becomes exactly `text` -
     * one select, one EM_REPLACESEL. */
    void ReplaceSpan(HWND hwnd, const std::wstring &text) {
        EmSelect(hwnd, preStart_, preStart_ + (LONG)preLen_);
        EmReplace(hwnd, text.c_str());
        preLen_ = text.size();
        hunmin_logger.log("interim: span now %zu chars at %ld (caret=%ld doclen=%d focused=%d)\n", text.size(), preStart_, EmCaret(hwnd),
                          GetWindowTextLengthW(hwnd), GetFocus() == hwnd);
    }

    /* A host termination fused the composition's text into the doc:
     * delete that dead copy and re-anchor the span where it sat. The
     * caret may still be unsettled when the termination fires
     * (measured both states); an unremovable copy is dropped and the
     * fresh-span anchor recovers. */
    void RemoveDeadCopy(HWND hwnd) {
        if (pendingDeadCopy_.empty())
            return;
        LONG caret = EmCaret(hwnd);
        LONG span = (LONG)pendingDeadCopy_.size();
        if (caret >= span) {
            EmSelect(hwnd, caret - span, caret);
            EmReplace(hwnd, L"");
            preStart_ = caret - span;
            hunmin_logger.log("interim: dead copy removed (%ld chars, preStart=%ld)\n", span, preStart_);
        }
        pendingDeadCopy_.clear();
    }

    /* The interim consumed path: the newly finalised syllables land in
     * the document AHEAD of the in-flight span, then the span becomes
     * the engine's current preedit. */
    void InterimWrite() {
        HWND hwnd = ResolveControl(nullptr);
        if (!hwnd)
            return;
        RemoveDeadCopy(hwnd);
        /* A fresh word (no span in the doc) anchors at the live caret:
         * the app may have inserted passthrough text (the boundary
         * space) since the previous word closed. */
        if (preLen_ == 0)
            preStart_ = EmCaret(hwnd);
        std::wstring finalised = core_->TakeFinishedWord();
        if (!finalised.empty()) {
            EmSelect(hwnd, preStart_, preStart_);
            EmReplace(hwnd, finalised.c_str());
            preStart_ += (LONG)finalised.size();
            hunmin_logger.log("interim: appended %zu finalised chars\n", finalised.size());
        }
        std::wstring pre = core_->ComposeInFlight();
        if (!pre.empty() || preLen_ > 0)
            ReplaceSpan(hwnd, pre);
        /* FE24: refresh/popup/record run after take_word and the span rewrite
         * (a stale client_prefix would otherwise be used). The restore-only
         * bit belongs to THIS parked write, not to whatever key ran last. */
        const bool restoreOnly = pendingRestoreOnly_;
        pendingRestoreOnly_ = false;
        core_->OnDeliverySettled(nullptr, restoreOnly);
    }

    /* FE24 candidate replacement drain: replaces the in-flight span with the
     * chosen candidate text (empty removes the span) and reports accepted only
     * when the control and the held span were both present and the write ran.
     * Does NOT ComposeReset/commit_word: candidate_choose already cleared word
     * state and added the chosen word to the context ring. */
    void CandidateDrain() {
        std::wstring text = pendingCandidateText_;
        bool has = pendingCandidateHas_;
        uint64_t seq = pendingCandidateSeq_;
        pendingCandidateText_.clear();
        pendingCandidateHas_ = false;
        pendingCandidateSeq_ = 0;
        HWND hwnd = ResolveControl(nullptr);
        bool ok = false;
        if (hwnd && IsWindow(hwnd) && has && preLen_ > 0) {
            ReplaceSpan(hwnd, text);
            /* The chosen text is committed document text now, not a live
             * preedit span: advance past it so the next key's InterimWrite does
             * not rewrite it. Empty removes the span. */
            preStart_ += (LONG)text.size();
            preLen_ = 0;
            ok = true;
            hunmin_logger.log("interim candidate drain: seq=%llu text=%zu chars preStart=%ld\n",
                              (unsigned long long)seq, text.size(), preStart_);
        }
        core_->OnCandidateDrainResult(ok, seq);
    }

    /* The interim boundary drain: the in-flight span becomes the word
     * (never an insert at the anchor - the word is ALREADY document
     * text when the span is closed), then the bookkeeping closes and
     * the engine state drops. The drain runs from the TIMER, i.e.
     * AFTER the app inserted its boundary space and parked its own
     * caret: measured live, the span's EmSelect left the app's caret
     * INSIDE the word ahead of the space, so the following keys
     * landed before the space and the backspace deleted the wrong
     * char. The app's caret is not ours to move - saved and given
     * back. */
    void InterimDrain() {
        HWND hwnd = ResolveControl(nullptr);
        std::wstring word = pendingReplacement_;
        pendingReplacement_.clear();
        if (word.empty())
            word = core_->TakeFinishedWord();
        LONG userCaret = hwnd ? EmCaret(hwnd) : 0;
        if (hwnd && !word.empty() && preLen_ > 0) {
            ReplaceSpan(hwnd, word);
            preStart_ += (LONG)word.size();
        }
        preLen_ = 0;
        core_->ComposeReset();
        if (hwnd)
            EmSelect(hwnd, userCaret, userCaret);
        hunmin_logger.log("interim boundary: word len=%zu preStart=%ld caret=%ld\n", word.size(), preStart_, userCaret);
    }

    /* The class-aware EM primitives: EM_EXSETSEL/CHARRANGE for the
     * msftedit richedit, EM_SETSEL for plain EDIT. */
    enum { kEmRich = 0, kEmPlain = 1 };
    int ControlKind(HWND hwnd) {
        wchar_t cls[64] = {0};
        GetClassNameW(hwnd, cls, 64);
        return (wcsstr(cls, L"RICHEDIT") != nullptr) ? kEmRich : kEmPlain;
    }
    void EmSelect(HWND hwnd, LONG start, LONG end) {
        if (ControlKind(hwnd) == kEmRich) {
            CHARRANGE cr;
            cr.cpMin = start;
            cr.cpMax = end;
            SendMessageW(hwnd, EM_EXSETSEL, 0, (LPARAM)&cr);
        } else {
            SendMessageW(hwnd, EM_SETSEL, (WPARAM)start, (LPARAM)end);
        }
    }
    LONG EmCaret(HWND hwnd) {
        if (ControlKind(hwnd) == kEmRich) {
            CHARRANGE cr = {0, 0};
            SendMessageW(hwnd, EM_EXGETSEL, 0, (LPARAM)&cr);
            return (LONG)cr.cpMax;
        }
        DWORD a = 0, b = 0;
        SendMessageW(hwnd, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
        return (LONG)b;
    }
    void EmReplace(HWND hwnd, const wchar_t *t) { SendMessageW(hwnd, EM_REPLACESEL, FALSE, (LPARAM)t); }
    TsfCore *core_;
};

namespace {
class NativeDeliveryFactory : public HunminDeliveryFactory {
public:
    const char *Name() const override { return HUNMIN_TSF_DELIVERY_NATIVE; }
    Delivery *Create(TsfCore &core) override { return new NativeDelivery(core); }
};
class InterimDeliveryFactory : public HunminDeliveryFactory {
public:
    const char *Name() const override { return HUNMIN_TSF_DELIVERY_INTERIM; }
    Delivery *Create(TsfCore &core) override { return new InterimDelivery(core); }
};
} /* namespace */

void hunmin_tsf_deliveries_register(HunminDeliveryRegistry &registry) {
    static NativeDeliveryFactory nativeFactory;
    static InterimDeliveryFactory interimFactory;
    registry.RegisterDeliveryFactory(&nativeFactory);
    registry.RegisterDeliveryFactory(&interimFactory);
}
