/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Mock TSF layer for tier F1 (issue #80): in-memory test doubles for the
 * interfaces frontends/tsf/src/tsf.cpp consumes, so the adapter's logic can be
 * driven by a ctest binary without a live TSF session. Nothing here touches
 * the registry, COM activation or a real window; every object keeps state in
 * plain member variables and implements exactly what tsf.cpp calls, stubbing
 * the rest with E_NOTIMPL so an adapter use of something new fails loudly
 * instead of silently succeeding.
 *
 * The document model is the heart of it: MockContext holds a UTF-16 string,
 * the selection is two anchors into it, and MockRange::SetText splices the
 * replacement in while recording the text. That is what makes the buffering
 * contract (docs/WINDOWS-TSF-BUFFERING.md, issue #73) observable: the harness
 * sees ONE insert per boundary event carrying the whole buffered word, not a
 * per-syllable drip.
 */
#pragma once
#include <inputscope.h>
#include <msctf.h>
#include <string>
#include <vector>
#include <windows.h>

/* COM stubs: most parameters carry interface signatures, not values; the cJSON-style file-scoped mute below quiets MSVC C4100 for them only. */
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100)
#endif

// The members the interfaces declare but the adapter never calls. Their
// exact signatures come from msctf.h; the compiler flags any drift. The
// macro lives at header scope: a per-class define/undef lapse was exactly
// what made every mock after the first one compile as an abstract class.
#define TSF_MOCK_STUB(name, ...)                                                                                                                     \
    STDMETHOD(name)(__VA_ARGS__) override { return E_NOTIMPL; }

namespace tsfmock {

struct RefCount {
    LONG ref = 1;
    // The least-derived destructor must govern delete-through-base:
    // Release() does `delete this` on RefCount*, and a non-virtual dtor
    // freed only the base's 4-byte subobject of every mock allocation,
    // corrupting the debug heap on the first Release-to-zero.
    virtual ~RefCount() = default;
    ULONG AddRef() { return (ULONG)InterlockedIncrement(&ref); }
    ULONG Release() {
        ULONG r = (ULONG)InterlockedDecrement(&ref);
        if (r == 0)
            delete this;
        return r;
    }
};

class MockContext;
class MockDocumentMgr;
class MockProperty;
class MockComposition;
class MockContextComposition;

/* The editor's InputScope property (issue #344). GetInputScopes hands out a
 * CoTaskMem-allocated array, the same ownership the real ITfInputScope uses,
 * so the adapter's read path is exercised rather than a shortcut. */
class MockInputScope : public ITfInputScope, public RefCount {
public:
    explicit MockInputScope(const std::vector<InputScope> &scopes) : ref_(1), scopes_(scopes) {}
    STDMETHOD(GetInputScopes)(InputScope **pprgInputScopes, UINT *pcCount) override {
        if (!pprgInputScopes || !pcCount)
            return E_INVALIDARG;
        *pcCount = (UINT)scopes_.size();
        *pprgInputScopes = nullptr;
        if (scopes_.empty())
            return S_OK;
        InputScope *a = (InputScope *)CoTaskMemAlloc(sizeof(InputScope) * scopes_.size());
        if (!a)
            return E_OUTOFMEMORY;
        for (size_t i = 0; i < scopes_.size(); ++i)
            a[i] = scopes_[i];
        *pprgInputScopes = a;
        return S_OK;
    }
    TSF_MOCK_STUB(GetPhrase, BSTR **ppbstrPhrases, UINT *pcCount)
    TSF_MOCK_STUB(GetRegularExpression, BSTR *pbstrRegExp)
    TSF_MOCK_STUB(GetSRGS, BSTR *pbstrSRGS)
    TSF_MOCK_STUB(GetXML, BSTR *pbstrXML)
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfInputScope)) {
            *ppv = static_cast<ITfInputScope *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return (ULONG)InterlockedIncrement(&ref_); }
    STDMETHOD_(ULONG, Release)() override {
        ULONG r = (ULONG)InterlockedDecrement(&ref_);
        if (r == 0)
            delete this;
        return r;
    }

private:
    LONG ref_;
    std::vector<InputScope> scopes_;
};

// One range bound to context anchors at creation time. The adapter's edit
// sessions do GetSelection -> SetText -> Collapse(TF_ANCHOR_END) -> SetSelection.
// A range created INSIDE a composition (issue #98) records its writes on the
// composition channel, not the plain-insert channel — the buffering contract's
// "exactly one boundary insert" observation must stay about COMMITTED text.
class MockRange : public ITfRangeACP, public RefCount {
public:
    MockRange(MockContext *ctx, LONG start, LONG end) : ctx_(ctx), start_(start), end_(end) {}
    MockRange(MockContext *ctx, LONG start, LONG end, bool inComposition) : ctx_(ctx), start_(start), end_(end), inComposition_(inComposition) {}
    // SetText splices pchText into the document at [start_, end_) and records
    // it. cch < 0 means NUL-terminated.
    STDMETHOD(SetText)(TfEditCookie ec, DWORD dwFlags, const WCHAR *pchText, LONG cch) override;
    STDMETHOD(Collapse)(TfEditCookie ec, TfAnchor aPos) override;
    STDMETHOD(GetExtent)(LONG *pacpAnchor, LONG *pcch) override {
        if (pacpAnchor)
            *pacpAnchor = start_;
        if (pcch)
            *pcch = end_ - start_;
        return S_OK;
    }
    STDMETHOD(SetExtent)(LONG acpAnchor, LONG cch) override {
        (void)acpAnchor;
        (void)cch;
        return E_NOTIMPL;
    }

    LONG startForSelection() const { return start_; }
    LONG endForSelection() const { return end_; }

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfRange)) {
            *ppv = static_cast<ITfRange *>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_ITfRangeACP)) {
            *ppv = static_cast<ITfRangeACP *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    // The members ITfRange declares but the adapter never calls. Their exact
    // signatures come from msctf.h; the compiler flags any drift.
    // GetText/ShiftStart ARE called now (issue #144: the composition start
    // re-adopts the copy a non-edit host fused, which needs a backward
    // shift plus the document's own text as the arbiter).
    STDMETHOD(GetText)(TfEditCookie ec, DWORD dwFlags, WCHAR *pchText, ULONG cchMax, ULONG *pcch) override;
    TSF_MOCK_STUB(GetFormattedText, TfEditCookie ec, IDataObject **ppDataObject)
    TSF_MOCK_STUB(GetEmbedded, TfEditCookie ec, REFGUID rguidService, REFIID riid, IUnknown **ppunk)
    TSF_MOCK_STUB(InsertEmbedded, TfEditCookie ec, DWORD dwFlags, IDataObject *pDataObject)
    STDMETHOD(ShiftStart)(TfEditCookie ec, LONG cchReq, LONG *pcch, const TF_HALTCOND *pHalt) override;
    TSF_MOCK_STUB(ShiftEnd, TfEditCookie ec, LONG cchReq, LONG *pcch, const TF_HALTCOND *pHalt)
    TSF_MOCK_STUB(ShiftStartToRange, TfEditCookie ec, ITfRange *pRange, TfAnchor aPos)
    TSF_MOCK_STUB(ShiftEndToRange, TfEditCookie ec, ITfRange *pRange, TfAnchor aPos)
    TSF_MOCK_STUB(ShiftStartRegion, TfEditCookie ec, TfShiftDir dir, BOOL *pfNoRegion)
    TSF_MOCK_STUB(ShiftEndRegion, TfEditCookie ec, TfShiftDir dir, BOOL *pfNoRegion)
    TSF_MOCK_STUB(IsEmpty, TfEditCookie ec, BOOL *pfEmpty)
    TSF_MOCK_STUB(IsEqualStart, TfEditCookie ec, ITfRange *pWith, TfAnchor aPos, BOOL *pfEqual)
    TSF_MOCK_STUB(IsEqualEnd, TfEditCookie ec, ITfRange *pWith, TfAnchor aPos, BOOL *pfEqual)
    TSF_MOCK_STUB(CompareStart, TfEditCookie ec, ITfRange *pWith, TfAnchor aPos, LONG *plResult)
    TSF_MOCK_STUB(CompareEnd, TfEditCookie ec, ITfRange *pWith, TfAnchor aPos, LONG *plResult)
    TSF_MOCK_STUB(AdjustForInsert, TfEditCookie ec, ULONG cchInsert, BOOL *pfInsertOk)
    TSF_MOCK_STUB(GetGravity, TfGravity *pgStart, TfGravity *pgEnd)
    TSF_MOCK_STUB(SetGravity, TfEditCookie ec, TfGravity gStart, TfGravity gEnd)
    // A real host hands back an independent range over the same span
    // (msctf ITfRange::Clone). The composition caret path (issue #98)
    // clones the composition range and collapses the CLONE to set the
    // post-commit caret; a stubbed Clone left the selection on the dead
    // composition's span, and the next composition rewrote committed
    // text instead of appending after it.
    STDMETHOD(Clone)(ITfRange **ppClone) override;
    TSF_MOCK_STUB(GetContext, ITfContext **ppContext)

private:
    ~MockRange() = default;
    friend class MockContext;
    friend class MockComposition;
    MockContext *ctx_;
    LONG start_;
    LONG end_;
    bool inComposition_ = false;
};

class MockContextView : public ITfContextView, public RefCount {
public:
    // GetTextExt fails on purpose: the mock has no screen geometry, which
    // drives UpdateOverlay into its no-rect caret fallback and, with no
    // caret in a console process, its hide-and-return exit. That keeps
    // overlay-window creation (real HWNDs, explicitly out of scope for this
    // issue) out of the test while every branch before it still runs.
    STDMETHOD(GetTextExt)(TfEditCookie ec, ITfRange *pRange, RECT *prc, BOOL *pfClipped) override {
        (void)ec;
        (void)pRange;
        (void)prc;
        (void)pfClipped;
        return E_FAIL;
    }

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfContextView)) {
            *ppv = static_cast<ITfContextView *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    TSF_MOCK_STUB(GetRangeFromPoint, TfEditCookie ec, const POINT *ppt, DWORD dwFlags, ITfRange **ppRange)
    TSF_MOCK_STUB(GetScreenExt, RECT *prc)
    TSF_MOCK_STUB(GetWnd, HWND *phwnd)

private:
    ~MockContextView() = default;
};

// The composition object: holds the range it was started on (composition
// channel), reports it back through GetRange, and ends the composition.
class MockComposition : public ITfComposition, public RefCount {
public:
    MockComposition(MockContext *ctx, MockRange *range) : ctx_(ctx), range_(range) {}
    STDMETHOD(GetRange)(ITfRange **ppRange) override {
        if (!ppRange)
            return E_INVALIDARG;
        *ppRange = range_;
        if (range_)
            range_->AddRef();
        return S_OK;
    }
    STDMETHOD(EndComposition)(TfEditCookie ecWrite) override; /* out-of-line */
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfComposition)) {
            *ppv = static_cast<ITfComposition *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    TSF_MOCK_STUB(ShiftStart, TfEditCookie ecWrite, ITfRange *pNewStart)
    TSF_MOCK_STUB(ShiftEnd, TfEditCookie ecWrite, ITfRange *pNewEnd)

private:
    MockComposition() = default;
    ~MockComposition();
    MockContext *ctx_;
    MockRange *range_; // the composition channel's range; owned here
};

// The display-attribute property channel: records SetValue/Clear.
class MockProperty : public ITfProperty, public RefCount {
public:
    explicit MockProperty(MockContext *ctx, bool inputScope = false) : ref_(1), ctx_(ctx), inputScope_(inputScope) {}
    STDMETHOD(FindRange)(TfEditCookie ec, ITfRange *pRange, ITfRange **ppRange, TfAnchor aPos) override {
        (void)ec;
        (void)pRange;
        (void)ppRange;
        (void)aPos;
        return E_NOTIMPL;
    }
    STDMETHOD(SetValueStore)(TfEditCookie ec, ITfRange *pRange, ITfPropertyStore *pPropStore) override {
        (void)ec;
        (void)pRange;
        (void)pPropStore;
        return E_NOTIMPL;
    }
    STDMETHOD(SetValue)(TfEditCookie ec, ITfRange *pRange, const VARIANT *pvarValue) override;
    STDMETHOD(Clear)(TfEditCookie ec, ITfRange *pRange) override;
    STDMETHOD(GetType)(GUID *pguid) override;
    STDMETHOD(EnumRanges)(TfEditCookie ec, IEnumTfRanges **ppEnum, ITfRange *pTargetRange) override {
        (void)ec;
        (void)ppEnum;
        (void)pTargetRange;
        return E_NOTIMPL;
    }
    STDMETHOD(GetValue)(TfEditCookie ec, ITfRange *pRange, VARIANT *pvarValue) override;
    STDMETHOD(GetContext)(ITfContext **ppContext) override {
        (void)ppContext;
        return E_NOTIMPL;
    }
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfProperty)) {
            *ppv = static_cast<ITfProperty *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

private:
    ~MockProperty() = default;
    LONG ref_;
    MockContext *ctx_;
    bool inputScope_ = false;
};

// The document. RequestEditSession executes the session synchronously -- the
// TF_ES_SYNC contract the adapter relies on -- after recording it, so the
// harness reads insertions/session count straight after OnKeyDown returns.
class MockContext : public ITfContext, public ITfContextComposition, public RefCount {
public:
    static constexpr TfEditCookie kCookie = 1;

    std::wstring doc; // the client document text
    std::vector<std::wstring> insertions; // one entry per NON-composition SetText, in order
    int sessionCount = 0;
    /* FE24 delivery-status tests: refuse every edit session (native
     * candidate replacement refusal path). Default false: existing cases are
     * unchanged. */
    bool failEditSessions = false;
    /* Issue #420: keys the harness observed passed through unclaimed in both
     * phases (the mock's key-forward counter). */
    int keyForwards = 0;
    /* The document manager this context belongs to (issue #401): two contexts
     * of ONE document share it, two documents do not. Set by MockDocumentMgr's
     * constructor; a test models a second view of the same document by
     * assigning the same manager. */
    MockDocumentMgr *docMgr = nullptr;

    // GUID_PROP_INPUTSCOPE channel (issue #344): empty = the app advertises
    // nothing; otherwise GetValue returns an ITfInputScope over these scopes.
    std::vector<InputScope> inputScopes;
    int inputScopeReads = 0;
    /* FE22: a host with no usable selection surface can refuse the read.
     * S_OK is the default (the ordinary mock host); tests set a failure to
     * assert the Hanja key no-ops where the platform cannot read it. */
    HRESULT getSelectionHr = S_OK;

    // Composition channel (issue #98): what StartComposition/EndComposition
    // did, the rewritten composition text per SetText through a composition
    // range, and the GUID_PROP_ATTRIBUTE writes the adapter's provider applied.
    bool compositionActive = false;
    int compositionStarts = 0;
    int compositionEnds = 0;
    /* The host's OWN terminations (issue #144: the sink fired by the host,
     * not by the adapter's EndComposition) and where the composition it
     * killed ended - the caret the adapter's re-adoption reads. */
    int hostTerminations = 0;
    LONG compositionEnd = 0;
    /* The sink of the live composition, so the mock can deliver the host's
     * termination re-entrantly from inside an adapter call (issue #222):
     * hostEndsCompositionOnSelection makes the host end its composition
     * when the adapter moves the selection over the in-flight text - the
     * textarea ends its HTML composition on selection change - while the
     * edit session is still running. */
    ITfCompositionSink *compositionSink_ = nullptr;
    bool hostEndsCompositionOnSelection = false;
    /* The live composition's own range. Text the host inserts while a
     * composition is open becomes part of this range (issue #412 measured
     * shape); a host edit before the open range shifts it. */
    MockRange *compositionRange_ = nullptr;
    std::wstring compositionText; // last full composition-range content
    std::vector<std::wstring> compositionInsertions; // one per composition-range SetText
    int attrWrites = 0; // SetValue(TF composition range)
    int attrClears = 0; // Clear on finalize

    STDMETHOD(RequestEditSession)(TfClientId tid, ITfEditSession *pes, DWORD dwFlags, HRESULT *phrSession) override {
        (void)tid;
        if (phrSession)
            *phrSession = E_FAIL;
        if (!pes)
            return E_INVALIDARG;
        if (!(dwFlags & TF_ES_SYNC)) {
            // The adapter only ever asks for TF_ES_SYNC; refuse async so an
            // adapter change to non-sync surfaces as a test error, not a hang.
            if (phrSession)
                *phrSession = E_PENDING;
            return S_OK;
        }
        sessionCount++;
        if (failEditSessions) {
            if (phrSession)
                *phrSession = E_FAIL;
            return S_OK;
        }
        if (phrSession)
            *phrSession = pes->DoEditSession(kCookie);
        return S_OK;
    }
    STDMETHOD(GetSelection)(TfEditCookie ec, ULONG ulIndex, ULONG ulCount, TF_SELECTION *pSelection, ULONG *pcFetched) override {
        (void)ec;
        if (pcFetched)
            *pcFetched = 0;
        if (FAILED(getSelectionHr))
            return getSelectionHr;
        if (ulIndex != TF_DEFAULT_SELECTION || ulCount < 1 || !pSelection)
            return E_INVALIDARG;
        // The adapter reads .range only; .style stays the default selection
        // end, which is what a plain caret (collapse-by-default) has.
        TF_SELECTION sel = {};
        sel.range = new MockRange(this, selStart_, selEnd_);
        pSelection[0] = sel;
        if (pcFetched)
            *pcFetched = 1;
        return S_OK;
    }
    STDMETHOD(SetSelection)(TfEditCookie ec, ULONG ulCount, const TF_SELECTION *pSelection) override {
        (void)ec;
        if (ulCount < 1 || !pSelection || !pSelection[0].range)
            return E_INVALIDARG;
        MockRange *r = static_cast<MockRange *>(pSelection[0].range);
        selStart_ = r->startForSelection();
        selEnd_ = r->endForSelection();
        /* The host ends the composition the selection move just touched,
         * while the edit session that moved it is still running (issue
         * #222): the sink fires inline here, between the adapter's
         * SetText and its bookkeeping - the window in which the adapter
         * used to publish the shown text only afterwards. */
        if (hostEndsCompositionOnSelection && compositionActive && compositionSink_) {
            HostTerminateComposition();
            compositionSink_->OnCompositionTerminated(kCookie, nullptr);
        }
        return S_OK;
    }
    STDMETHOD(GetActiveView)(ITfContextView **ppView) override {
        if (!ppView)
            return E_INVALIDARG;
        *ppView = new MockContextView();
        return S_OK;
    }

    /* The host ends the live composition ITSELF (issue #144) - the sink call
     * the adapter's OnCompositionTerminated sees, preceded by what the host
     * did to its own store: the text the composition showed is ordinary
     * document text now, and the selection sits collapsed after it. */
    void HostTerminateComposition() {
        compositionActive = false;
        compositionRange_ = nullptr;
        ++hostTerminations;
        selStart_ = selEnd_ = compositionEnd;
    }

    /* The host's own document edit outside the composition channel. Text
     * inserted while a composition is open is absorbed into the open
     * composition range; an edit before an empty/open range shifts it. */
    void AdjustCompositionForHostEdit(LONG editStart, LONG editEnd, LONG insertLen) {
        if (!compositionActive || !compositionRange_)
            return;
        MockRange *cr = compositionRange_;
        if (editStart == editEnd) {
            if (editStart >= cr->start_ && editStart <= cr->end_) {
                cr->end_ += insertLen;
            } else if (editStart < cr->start_) {
                cr->start_ += insertLen;
                cr->end_ += insertLen;
            }
        } else {
            const LONG delta = insertLen - (editEnd - editStart);
            if (editEnd <= cr->start_) {
                cr->start_ += delta;
                cr->end_ += delta;
            } else if (editStart < cr->start_) {
                cr->start_ = editStart;
                cr->end_ += delta;
            } else if (editStart < cr->end_) {
                cr->end_ += delta;
            }
            if (cr->start_ < 0)
                cr->start_ = 0;
            if (cr->end_ < cr->start_)
                cr->end_ = cr->start_;
        }
        compositionEnd = cr->end_;
    }

    /* ITfContextComposition (issue #98): ITfContextComposition derives
     * from IUnknown, so the context answers for it itself; the body is
     * out-of-line below the complete type (the MockRange::SetText shape). */
    STDMETHOD(StartComposition)(TfEditCookie ecWrite, ITfRange *pCompositionRange, ITfCompositionSink *pSink,
                                ITfComposition **ppComposition) override;

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfContext)) {
            *ppv = static_cast<ITfContext *>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_ITfContextComposition)) {
            /* Issue #98: the composition half of the adapter's contract --
             * ITfContextComposition derives from IUnknown, so the context
             * answers for it itself. */
            *ppv = static_cast<ITfContextComposition *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    TSF_MOCK_STUB(InWriteSession, TfClientId tid, BOOL *pfWriteSession)
    STDMETHOD(GetStart)(TfEditCookie ec, ITfRange **ppStart) override {
        (void)ec;
        if (!ppStart)
            return E_INVALIDARG;
        *ppStart = new MockRange(this, 0, 0);
        return S_OK;
    }
    STDMETHOD(GetEnd)(TfEditCookie ec, ITfRange **ppEnd) override {
        (void)ec;
        if (!ppEnd)
            return E_INVALIDARG;
        const LONG n = (LONG)doc.size();
        *ppEnd = new MockRange(this, n, n);
        return S_OK;
    }
    TSF_MOCK_STUB(EnumViews, IEnumTfContextViews **ppEnum)
    TSF_MOCK_STUB(GetStatus, TF_STATUS *pdcs)
    STDMETHOD(GetProperty)(REFGUID guidProp, ITfProperty **ppProp) override;
    TSF_MOCK_STUB(EnumCompositions, IEnumITfCompositionView **ppEnum)
    TSF_MOCK_STUB(FindComposition, TfEditCookie ecRead, ITfRange *pTestRange, IEnumITfCompositionView **ppEnum)
    TSF_MOCK_STUB(TakeOwnership, TfEditCookie ecWrite, ITfCompositionView *pComposer, ITfCompositionSink *pSink, ITfComposition **ppComposition)
    TSF_MOCK_STUB(GetAppProperty, REFGUID guidProp, ITfReadOnlyProperty **ppProp)
    TSF_MOCK_STUB(TrackProperties, const GUID **prgProp, ULONG cProp, const GUID **prgAppProp, ULONG cAppProp, ITfReadOnlyProperty **ppProperty)
    TSF_MOCK_STUB(EnumProperties, IEnumTfProperties **ppEnum)
    STDMETHOD(GetDocumentMgr)(ITfDocumentMgr **ppDm) override;
    TSF_MOCK_STUB(CreateRangeBackup, TfEditCookie ec, ITfRange *pRange, ITfRangeBackup **ppBackup)

private:
    ~MockContext() = default;
    friend class MockProperty;
    friend class MockComposition;
    friend class MockRange;
    friend class MockProperty;
    friend class MockComposition;
    friend class MockContextComposition;
    LONG selStart_ = 0;
    LONG selEnd_ = 0;
};

class MockDocumentMgr : public ITfDocumentMgr, public RefCount {
public:
    explicit MockDocumentMgr(MockContext *top) : top_(top) {
        if (top_)
            top_->docMgr = this; /* the context's document identity (issue #401) */
    }
    STDMETHOD(GetTop)(ITfContext **ppic) override {
        if (!ppic)
            return E_INVALIDARG;
        *ppic = top_;
        if (top_)
            top_->AddRef();
        return S_OK;
    }
    /* Tier-F1 seam: model a document viewed through a different top context. */
    void SetTopContext(MockContext *top) {
        top_ = top;
        if (top_)
            top_->docMgr = this;
    }
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDocumentMgr)) {
            *ppv = static_cast<ITfDocumentMgr *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    TSF_MOCK_STUB(CreateContext, TfClientId tidOwner, DWORD dwFlags, IUnknown *punk, ITfContext **ppic, TfEditCookie *pecTextStore)
    TSF_MOCK_STUB(Push, ITfContext *pic)
    TSF_MOCK_STUB(Pop, DWORD dwFlags)
    TSF_MOCK_STUB(GetBase, ITfContext **ppic)
    TSF_MOCK_STUB(EnumContexts, IEnumTfContexts **ppEnum)

private:
    ~MockDocumentMgr() = default;
    MockContext *top_;
};

// ---- Session doubles (issue #107): the surfaces the adapter reaches through
// the thread manager once it has one. Activate() writes the conversion
// compartment and attaches the language-bar item, and Deactivate() is expected
// to undo both; before these doubles every one of those calls answered
// E_NOINTERFACE and the paths ran unobserved.
class MockCompartmentMgr;

// One SetValue on a compartment: what the adapter asked the host to publish.
struct CompartmentWrite {
    GUID guid;
    VARTYPE vt;
    LONG value;
};

// ITfCompartment: the per-thread state the language bar reads (the 中/英
// badge). Every SetValue lands in the MANAGER's list: the compartment object is
// released before the assertion runs (a real GetCompartment hands back an owned
// object, and the adapter releases it).
class MockCompartment : public ITfCompartment, public RefCount {
public:
    MockCompartment(MockCompartmentMgr *mgr, REFGUID guid) : mgr_(mgr), guid_(guid) {}
    STDMETHOD(SetValue)(TfClientId tid, const VARIANT *pvarValue) override; /* out-of-line */
    STDMETHOD(GetValue)(VARIANT *pvarValue) override {
        if (!pvarValue)
            return E_INVALIDARG;
        *pvarValue = last_;
        return S_OK;
    }

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfCompartment)) {
            *ppv = static_cast<ITfCompartment *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

private:
    ~MockCompartment() = default;
    MockCompartmentMgr *mgr_;
    GUID guid_;
    VARIANT last_ = {};
};

// ITfCompartmentMgr: GetCompartment answers the conversion compartment the
// adapter writes at Activate / every mode toggle / ApplyConfigStore.
class MockCompartmentMgr : public ITfCompartmentMgr, public RefCount {
public:
    // present = FALSE models a host with no such compartment -- the adapter's
    // "conversion compartment GONE" branch.
    bool present = true;
    std::vector<CompartmentWrite> writes;
    std::vector<GUID> asked; // every GetCompartment guid, in order

    STDMETHOD(GetCompartment)(REFGUID rguid, ITfCompartment **ppcomp) override;
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfCompartmentMgr)) {
            *ppv = static_cast<ITfCompartmentMgr *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    TSF_MOCK_STUB(ClearCompartment, TfClientId tid, REFGUID rguid)
    TSF_MOCK_STUB(EnumCompartments, IEnumGUID **ppEnum)

private:
    friend class MockThreadMgr; /* holds these by value */
    ~MockCompartmentMgr() = default;
};

// ITfLangBarItemMgr: what LangBarItem::Attach()/Detach() call. addItemHr models
// the MEASURED host fact from issue #67 -- on this host AddItem answered
// 0x80004005 (E_FAIL) for any new item, whatever the item's own shape, so the
// item never reached the bar. The contract's answer is S_OK; the quirk is opted
// into by a test that says so, never the default.
class MockLangBarItemMgr : public ITfLangBarItemMgr, public RefCount {
public:
    HRESULT addItemHr = S_OK;
    // Pointers only: a live language bar holds its own reference, and the item
    // belongs to the service here. Identity, order and count are what the
    // assertions read.
    std::vector<ITfLangBarItem *> added;
    std::vector<ITfLangBarItem *> removed;

    STDMETHOD(AddItem)(ITfLangBarItem *punk) override {
        if (FAILED(addItemHr))
            return addItemHr;
        added.push_back(punk);
        return S_OK;
    }
    STDMETHOD(RemoveItem)(ITfLangBarItem *punk) override {
        removed.push_back(punk);
        return S_OK;
    }

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfLangBarItemMgr)) {
            *ppv = static_cast<ITfLangBarItemMgr *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    TSF_MOCK_STUB(EnumItems, IEnumTfLangBarItems **ppEnum)
    TSF_MOCK_STUB(GetItem, REFGUID rguid, ITfLangBarItem **ppItem)
    TSF_MOCK_STUB(AdviseItemSink, ITfLangBarItemSink *punk, DWORD *pdwCookie, REFGUID rguidItem)
    TSF_MOCK_STUB(UnadviseItemSink, DWORD dwCookie)
    TSF_MOCK_STUB(GetItemFloatingRect, DWORD dwThreadId, REFGUID rguid, RECT *prc)
    TSF_MOCK_STUB(GetItemsStatus, ULONG ulCount, const GUID *prgguid, DWORD *pdwStatus)
    TSF_MOCK_STUB(GetItemNum, ULONG *pulCount)
    TSF_MOCK_STUB(GetItems, ULONG ulCount, ITfLangBarItem **ppItem, TF_LANGBARITEMINFO *pInfo, DWORD *pdwStatus, ULONG *pcFetched)
    TSF_MOCK_STUB(AdviseItemsSink, ULONG ulCount, ITfLangBarItemSink **ppunk, const GUID *pguidItem, DWORD *pdwCookie)
    TSF_MOCK_STUB(UnadviseItemsSink, ULONG ulCount, DWORD *pdwCookie)

private:
    friend class MockThreadMgr; /* holds these by value */
    ~MockLangBarItemMgr() = default;
};

// One object answering for ITfThreadMgr + ITfSource + ITfKeystrokeMgr, the
// three identities the adapter QIs out of it during Activate/Deactivate.
class MockThreadMgr : public ITfThreadMgr, public ITfSource, public ITfKeystrokeMgr, public RefCount {
public:
    ITfKeyEventSink *keySink = nullptr;
    BOOL keySinkForeground = FALSE;
    /* A host whose ITfSource::AdviseSink refuses: the service then holds no
     * cookie and must not unadvise one (issue #145). */
    HRESULT adviseSinkHr = S_OK;
    DWORD adviseCookie = 0;

    /* Issue #107: both advice registrations, recorded per call, so
     * the advise/unadvise pairing is an observation and not a claim. */
    struct KeySinkAdvice {
        TfClientId tid;
        ITfKeyEventSink *sink;
        BOOL foreground;
    };
    std::vector<KeySinkAdvice> keySinkAdvises;
    std::vector<TfClientId> keySinkUnadvises;
    std::vector<DWORD> eventSinkAdvises;
    std::vector<DWORD> eventSinkUnadvises;

    /* The session doubles the adapter reaches through QI (issue #107). */
    MockCompartmentMgr compartmentMgr;
    MockLangBarItemMgr langBarMgr;

    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfThreadMgr))
            *ppv = static_cast<ITfThreadMgr *>(this);
        else if (IsEqualIID(riid, IID_ITfSource))
            *ppv = static_cast<ITfSource *>(this);
        else if (IsEqualIID(riid, IID_ITfKeystrokeMgr))
            *ppv = static_cast<ITfKeystrokeMgr *>(this);
        else if (IsEqualIID(riid, IID_ITfCompartmentMgr)) {
            /* The member doubles are EMBEDDED, not heap objects: their own
             * AddRef/Release pair is what the caller owns, so the ref must
             * move on the member. Adding this object's ref instead made the
             * adapter's Release() drop the member's count to 0 and free a
             * subobject of this one (measured: STATUS_HEAP_CORRUPTION,
             * 0xC0000374, in the first config case that activated). */
            *ppv = static_cast<ITfCompartmentMgr *>(&compartmentMgr);
            compartmentMgr.AddRef();
            return S_OK;
        } else if (IsEqualIID(riid, IID_ITfLangBarItemMgr)) {
            *ppv = static_cast<ITfLangBarItemMgr *>(&langBarMgr);
            langBarMgr.AddRef();
            return S_OK;
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() override { return RefCount::AddRef(); }
    STDMETHOD_(ULONG, Release)() override { return RefCount::Release(); }

    // ITfSource / ITfKeystrokeMgr -- the advise paths the harness asserts on.
    STDMETHOD(AdviseSink)(REFIID riid, IUnknown *punk, DWORD *pdwCookie) override {
        if (!IsEqualIID(riid, IID_ITfThreadMgrEventSink))
            return E_NOINTERFACE;
        if (FAILED(adviseSinkHr))
            return adviseSinkHr;
        eventSink_ = punk;
        if (pdwCookie)
            *pdwCookie = ++adviseCookie;
        eventSinkAdvises.push_back(adviseCookie);
        return S_OK;
    }
    STDMETHOD(UnadviseSink)(DWORD dwCookie) override {
        eventSinkUnadvises.push_back(dwCookie);
        /* A cookie the manager never handed out is refused, as the real
         * ITfSource::UnadviseSink does -- so a test that reads this list
         * cannot mistake a stale cookie for a working unadvise. */
        if (adviseCookie == 0 || dwCookie != adviseCookie)
            return E_INVALIDARG;
        eventSink_ = nullptr;
        adviseCookie = 0;
        return S_OK;
    }
    /* ITfKeystrokeMgr::AdviseKeyEventSink has no cookie: the pairing is
     * (tid, sink), which is what the list records. */
    STDMETHOD(AdviseKeyEventSink)(TfClientId tid, ITfKeyEventSink *pSink, BOOL fForeground) override {
        keySink = pSink;
        keySinkForeground = fForeground;
        keySinkAdvises.push_back(KeySinkAdvice{tid, pSink, fForeground});
        return S_OK;
    }
    STDMETHOD(UnadviseKeyEventSink)(TfClientId tid) override {
        keySinkUnadvises.push_back(tid);
        if (!keySink)
            return E_INVALIDARG;
        keySink = nullptr;
        return S_OK;
    }

    TSF_MOCK_STUB(Activate, TfClientId *ptid)
    TSF_MOCK_STUB(Deactivate, void)
    TSF_MOCK_STUB(CreateDocumentMgr, ITfDocumentMgr **ppdim)
    TSF_MOCK_STUB(EnumDocumentMgrs, IEnumTfDocumentMgrs **ppEnum)
    /* Issue #420: document focus as the thread manager reports it. Not
     * modelled until SetFocus is called, so older cases whose adaptation is
     * not about focus keep the pre-focus-manager behaviour (GetFocus answers
     * E_NOTIMPL and the adapter treats an unanswerable host as focused). */
    ITfDocumentMgr *focusDm_ = nullptr;
    bool focusModelled_ = false;
    STDMETHOD(GetFocus)(ITfDocumentMgr **ppdimFocus) override {
        if (!ppdimFocus)
            return E_INVALIDARG;
        if (!focusModelled_)
            return E_NOTIMPL;
        *ppdimFocus = focusDm_;
        if (focusDm_)
            focusDm_->AddRef();
        return S_OK;
    }
    STDMETHOD(SetFocus)(ITfDocumentMgr *pdimFocus) override {
        if (focusDm_ != pdimFocus) {
            if (pdimFocus)
                pdimFocus->AddRef();
            if (focusDm_)
                focusDm_->Release();
            focusDm_ = pdimFocus;
        }
        focusModelled_ = true;
        return S_OK;
    }
    TSF_MOCK_STUB(AssociateFocus, HWND hwnd, ITfDocumentMgr *pdimNew, ITfDocumentMgr **ppdimPrev)
    TSF_MOCK_STUB(IsThreadFocus, BOOL *pfThreadFocus)
    TSF_MOCK_STUB(GetFunctionProvider, REFCLSID clsid, ITfFunctionProvider **ppFuncProv)
    TSF_MOCK_STUB(EnumFunctionProviders, IEnumTfFunctionProviders **ppEnum)
    TSF_MOCK_STUB(GetGlobalCompartment, ITfCompartmentMgr **ppCompMgr)
    TSF_MOCK_STUB(GetForeground, CLSID *pclsid)
    TSF_MOCK_STUB(TestKeyDown, WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
    TSF_MOCK_STUB(TestKeyUp, WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
    TSF_MOCK_STUB(KeyDown, WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
    TSF_MOCK_STUB(KeyUp, WPARAM wParam, LPARAM lParam, BOOL *pfEaten)
    TSF_MOCK_STUB(GetPreservedKey, ITfContext *pic, const TF_PRESERVEDKEY *pprekey, GUID *pguid)
    TSF_MOCK_STUB(IsPreservedKey, REFGUID rguid, const TF_PRESERVEDKEY *pprekey, BOOL *pfRegistered)
    TSF_MOCK_STUB(PreserveKey, TfClientId tid, REFGUID rguid, const TF_PRESERVEDKEY *prekey, const WCHAR *pchDesc, ULONG cchDesc)
    TSF_MOCK_STUB(UnpreserveKey, REFGUID rguid, const TF_PRESERVEDKEY *pprekey)
    TSF_MOCK_STUB(SetPreservedKeyDescription, REFGUID rguid, const WCHAR *pchDesc, ULONG cchDesc)
    TSF_MOCK_STUB(GetPreservedKeyDescription, REFGUID rguid, BSTR *pbstrDesc)
    TSF_MOCK_STUB(SimulatePreservedKey, ITfContext *pic, REFGUID rguid, BOOL *pfEaten)

private:
    ~MockThreadMgr() {
        if (focusDm_)
            focusDm_->Release();
    }
    IUnknown *eventSink_ = nullptr;
};

// Out-of-line SetText/Collapse: they need the complete MockContext type.
inline HRESULT MockRange::SetText(TfEditCookie ec, DWORD dwFlags, const WCHAR *pchText, LONG cch) {
    (void)ec;
    (void)dwFlags;
    if (!pchText)
        return E_INVALIDARG;
    std::wstring text = (cch < 0) ? std::wstring(pchText) : std::wstring(pchText, (size_t)cch);
    start_ = static_cast<LONG>(start_ < 0 ? 0 : start_);
    if (start_ > (LONG)ctx_->doc.size())
        start_ = (LONG)ctx_->doc.size();
    if (end_ < start_ || end_ > (LONG)ctx_->doc.size())
        end_ = start_;
    // A SetText that replaces a span whose own content equals the new text is
    // a second delivery of the same word; record it anyway, the contract
    // assertion ("exactly one insert per boundary") is what catches it.
    const LONG editStart = start_;
    const LONG editEnd = end_;
    ctx_->doc.replace((size_t)start_, (size_t)(end_ - start_), text);
    if (inComposition_) {
        ctx_->compositionInsertions.push_back(text);
        // The composition range holds the WHOLE composition text: every
        // rewrite rewrites it all, so the last write is the content.
        ctx_->compositionText = text;
    } else {
        ctx_->insertions.push_back(text);
        ctx_->AdjustCompositionForHostEdit(editStart, editEnd, (LONG)text.size());
    }
    end_ = start_ + static_cast<LONG>(text.size());
    // Where the composition it currently spans ENDS - the caret a host
    // termination (issue #144) leaves the selection on.
    if (inComposition_)
        ctx_->compositionEnd = end_;
    return S_OK;
}

inline HRESULT MockRange::GetText(TfEditCookie ec, DWORD dwFlags, WCHAR *pchText, ULONG cchMax, ULONG *pcch) {
    (void)ec;
    (void)dwFlags;
    if (pcch)
        *pcch = 0;
    if (!pchText || !pcch)
        return E_INVALIDARG;
    const LONG start = start_ < 0 ? 0 : (start_ > (LONG)ctx_->doc.size() ? (LONG)ctx_->doc.size() : start_);
    const LONG end = end_ < start ? start : (end_ > (LONG)ctx_->doc.size() ? (LONG)ctx_->doc.size() : end_);
    ULONG n = (ULONG)(end - start);
    if (n > cchMax)
        n = cchMax;
    ctx_->doc.copy(pchText, (size_t)n, (size_t)start);
    *pcch = n;
    return S_OK;
}

inline HRESULT MockRange::ShiftStart(TfEditCookie ec, LONG cchReq, LONG *pcch, const TF_HALTCOND *pHalt) {
    (void)ec;
    (void)pHalt;
    /* The start anchor moves, clamped to the document (msctf: *pcch reports
     * how far it actually moved). The adapter's only use is the backward
     * shift of issue #144's re-adoption. */
    LONG want = start_ + cchReq;
    if (want < 0)
        want = 0;
    if (want > end_)
        want = end_;
    const LONG moved = want - start_;
    start_ = want;
    if (pcch)
        *pcch = moved;
    return S_OK;
}

inline HRESULT MockRange::Collapse(TfEditCookie ec, TfAnchor aPos) {
    (void)ec;
    if (aPos == TF_ANCHOR_END)
        start_ = end_;
    else
        end_ = start_;
    return S_OK;
}

inline HRESULT MockRange::Clone(ITfRange **ppClone) {
    if (!ppClone)
        return E_INVALIDARG;
    /* Independent range, same span, same channel (the real ITfRange::Clone
     * contract the composition caret path relies on). */
    *ppClone = new MockRange(ctx_, start_, end_, inComposition_);
    return S_OK;
}

// ---- Out-of-line definitions (issue #98): the bodies touch MockContext's
// complete type; declared above, defined here, the file's existing shape ----
inline MockComposition::~MockComposition() {
    if (ctx_ && ctx_->compositionRange_ == range_)
        ctx_->compositionRange_ = nullptr;
    if (range_)
        range_->Release();
}

inline HRESULT MockComposition::EndComposition(TfEditCookie ecWrite) {
    (void)ecWrite;
    // The composed text fuses into the document (it is already spliced
    // there by SetText); the composition stops being active.
    ctx_->compositionActive = false;
    ctx_->compositionRange_ = nullptr;
    ++ctx_->compositionEnds;
    return S_OK;
}

inline HRESULT MockContext::StartComposition(TfEditCookie ecWrite, ITfRange *pCompositionRange, ITfCompositionSink *pSink,
                                             ITfComposition **ppComposition) {
    (void)ecWrite;
    if (compositionActive) {
        // One composition at a time: the adapter must end one before
        // starting the next -- report failure so a contract break is loud.
        if (ppComposition)
            *ppComposition = nullptr;
        return E_FAIL;
    }
    if (!pCompositionRange || !ppComposition)
        return E_INVALIDARG;
    LONG start = 0, end = 0;
    if (MockRange *src = dynamic_cast<MockRange *>(pCompositionRange)) {
        start = src->startForSelection();
        end = src->endForSelection();
        if (end < start)
            end = start;
    }
    MockRange *r = new MockRange(this, start, end, true);
    MockComposition *c = new MockComposition(this, r);
    /* The range's initial reference passes to MockComposition (its dtor
     * releases it); no Release here. */
    compositionActive = true;
    compositionRange_ = r;
    ++compositionStarts;
    /* The sink the adapter passed for this composition: the live
     * composition's own sink (issue #222), kept so the in-session
     * termination hook above has the real sink to call. */
    compositionSink_ = pSink;
    *ppComposition = c;
    return S_OK;
}

inline HRESULT MockContext::GetDocumentMgr(ITfDocumentMgr **ppDm) {
    if (!ppDm)
        return E_INVALIDARG;
    *ppDm = docMgr;
    if (!docMgr)
        return E_NOTIMPL; /* a context outside a document manager */
    docMgr->AddRef();
    return S_OK;
}

inline HRESULT MockContext::GetProperty(REFGUID guidProp, ITfProperty **ppProp) {
    if (!ppProp)
        return E_INVALIDARG;
    if (IsEqualGUID(guidProp, GUID_PROP_INPUTSCOPE)) {
        ++inputScopeReads;
        *ppProp = new MockProperty(this, true);
        return S_OK;
    }
    /* The display-attribute property is the other GetProperty this adapter
     * uses; anything else stays unimplemented so a new use fails loudly. */
    if (!IsEqualGUID(guidProp, GUID_PROP_ATTRIBUTE))
        return E_NOTIMPL;
    *ppProp = new MockProperty(this);
    return S_OK;
}

inline HRESULT MockProperty::GetValue(TfEditCookie ec, ITfRange *pRange, VARIANT *pvarValue) {
    (void)ec;
    (void)pRange;
    if (!inputScope_ || !pvarValue)
        return E_INVALIDARG;
    VariantInit(pvarValue);
    if (ctx_->inputScopes.empty())
        return S_FALSE;
    MockInputScope *scope = new MockInputScope(ctx_->inputScopes);
    pvarValue->vt = VT_UNKNOWN;
    pvarValue->punkVal = static_cast<IUnknown *>(scope); /* the variant owns the ref */
    return S_OK;
}

inline HRESULT MockProperty::SetValue(TfEditCookie ec, ITfRange *pRange, const VARIANT *pvarValue) {
    (void)ec;
    (void)pRange;
    (void)pvarValue;
    ++ctx_->attrWrites;
    return S_OK;
}

inline HRESULT MockProperty::Clear(TfEditCookie ec, ITfRange *pRange) {
    (void)ec;
    (void)pRange;
    ++ctx_->attrClears;
    return S_OK;
}

inline HRESULT MockProperty::GetType(GUID *pguid) {
    if (!pguid)
        return E_INVALIDARG;
    *pguid = inputScope_ ? GUID_PROP_INPUTSCOPE : GUID_PROP_ATTRIBUTE;
    return S_OK;
}

// ---- Out-of-line bodies for the session doubles (issue #107): they touch a
// complete MockCompartmentMgr, the shape MockRange::SetText already uses.
inline HRESULT MockCompartmentMgr::GetCompartment(REFGUID rguid, ITfCompartment **ppcomp) {
    if (!ppcomp)
        return E_INVALIDARG;
    asked.push_back(rguid);
    if (!present) {
        *ppcomp = nullptr;
        return E_FAIL;
    }
    *ppcomp = new MockCompartment(this, rguid);
    return S_OK;
}

inline HRESULT MockCompartment::SetValue(TfClientId tid, const VARIANT *pvarValue) {
    (void)tid;
    if (!pvarValue)
        return E_INVALIDARG;
    last_ = *pvarValue;
    CompartmentWrite w;
    w.guid = guid_;
    w.vt = pvarValue->vt;
    w.value = pvarValue->vt == VT_I4 ? pvarValue->lVal : 0;
    mgr_->writes.push_back(w);
    return S_OK;
}

} // namespace tsfmock
#if defined(_MSC_VER)
#pragma warning(pop)
#endif