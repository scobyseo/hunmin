/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The TSF shell: the CTextService implementations and the settings-exe
 * resolver. The data source and the layout-slot check live in datadir.cpp
 * (shared with the dialog and the tests). The component seams live in
 * tsf.h; the implementations
 * register from delivery.cpp (both delivery modes) and come in through
 * hunmin_tsf_hanja_candidates_new (the Hanja flow, candidates.cpp).
 */
#include "tsf.h"
#ifdef HUNMIN_SUGGESTION_RECORD
#include "../../common/suggestion/suggestion_hook.h"
#include "../../common/suggestion/suggestion_model.h"
extern "C" {
#include "hunmin_suggestion_ingest.h"
}
#endif

#ifdef HUNMIN_TRACE
#include "trace.h" /* hunmin_tsf_trace_set_layout: meta.layout for the sink */
#endif

#include "candidates.h"
#include "../../common/candidate/candidate_select_keys.h"
#include "../../common/config/hunmin_config.h"
#include "configchannel.h"
#include "delivery.h"
#include "displayattr.h" /* the provider forwards + DisplayAttr construction */
#include "langbar.h" /* the tear-off language-bar item (S6) */
#include "settings.h" /* ITfFunctionProvider branch + the apply bridge */
#include "settingspath.h"
#include "utf.h" /* HunminUtf8ToWide for the layer's commit text */ /* the shared settings-exe resolver */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <msctf.h>
#include <richedit.h>
#include <shlguid.h>
#include <shlobj_core.h>
#include <shobjidl_core.h>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>

/* Debug logs land next to the DLL (build-msvc/Release inside the checkout),
 * not at a drive root: the registered InprocServer32 path is absolute, so the
 * DLL's own directory is the one clone-independent location every host
 * process can resolve, and it stays inside the workspace. Set
 * HUNMIN_TSF_LOG_DIR to override when that directory is read-only. */

/* Launch the settings surface: the WinUI 3 exe (the ruled surface, assets
 * icon) when it is deployed beside this DLL, the rundll32 entry to
 * HunminSettingsShow otherwise. A dedicated process: the TIP thread must
 * not pump a nested modal loop while TSF holds edit cookies. */
HRESULT hunmin_tsf_launch_settings() {
    /* The anchor is this function's own address: it is in this DLL by
     * construction. The former void* parameter let a caller pass null
     * (OnMenuSelect did), GetModuleHandleExW then failed, and the menu item
     * returned E_FAIL without launching anything. */
    const void *anchor = (const void *)&hunmin_tsf_launch_settings;
    HMODULE self = nullptr;
    wchar_t dll[MAX_PATH] = {0};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)anchor, &self) ||
        !GetModuleFileNameW(self, dll, MAX_PATH))
        return E_FAIL;
    /* Shared resolution (settingspath.cpp, deployed-first order). No exe
     * found leaves exe empty, which selects the rundll32 fallback. */
    wchar_t exe[MAX_PATH];
    hunmin_tsf_settings_exe_find(anchor, exe, MAX_PATH);
    wchar_t cmd[MAX_PATH + 64];
    SHELLEXECUTEINFOW sei = {sizeof sei};
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.nShow = SW_SHOWNORMAL;
    if (exe[0]) {
        sei.lpFile = exe;
        sei.lpParameters = nullptr;
    } else {
        _snwprintf_s(cmd, _countof(cmd), _TRUNCATE, L"\"%s,HunminSettingsShow\"", dll);
        sei.lpFile = L"rundll32.exe";
        sei.lpParameters = cmd;
    }
    BOOL ok = ShellExecuteExW(&sei);
    hunmin_logger.log("launch settings exe=%ls hr=%ld\n", exe, (long)GetLastError());
    return ok ? S_OK : E_FAIL;
}

CTextService::CTextService()
    : ref_(1), threadMgr_(nullptr), clientId_(TF_CLIENTID_NULL), sinkCookie_(0), ctx_(nullptr), preedit_(nullptr), hangulMode_(true),
      hasPreeditRect_(false), lastCtx_(nullptr), composition_(nullptr), compCtx_(nullptr), displayAttr_(new DisplayAttr()), interimForce_(false),
      legacyMode_(false), endingSelf_(false), hangulId_(kHangulDefaultId), latinId_(kLatinDefaultId),
      hanjaCombo_(HunminKeyCombo{HUNMIN_TSF_VIRTUAL_HANJA, 0}) {
    /* Each component registers its own implementations; the shell
     * composes and owns them. A missing registration must be loud, not a
     * null-deref: die here rather than ship a TIP whose next key derefs
     * a null seam. */
    hunmin_tsf_deliveries_register(*this);
    if (deliveries_.empty() || !UseDelivery(HUNMIN_TSF_DELIVERY_NATIVE)) {
        hunmin_logger.log("FATAL: no delivery registered\n");
        abort();
    }
    cand_.reset(hunmin_tsf_hanja_candidates_new(*this));
    if (!cand_) {
        hunmin_logger.log("FATAL: candidate flow not built\n");
        abort();
    }
    /* The language-bar item is NOT built here: it is created and installed by
     * UpdateLangBarItem(ptm), the ruled install site (maintainer ruling
     * 2026-10-29) -- the shell asks for the item only after the service adds
     * it, so nothing can QI it before then. */
}

CTextService::~CTextService() {
    /* Stop the deferred mixed worker/channel while the layer and engine
     * context are still alive; cand_ would otherwise destruct after the
     * raw preedit_/ctx_ members below are freed. */
    DisposeRetainedDocs(false);
    DisposeActiveDocument(false);
    cand_.reset();
    if (langbar_) {
        langbar_->OnRemoved();
        langbar_->Release();
        langbar_ = nullptr;
    }
    if (composition_)
        composition_->Release();
    if (compCtx_) {
        compCtx_->Release();
        compCtx_ = nullptr;
    }
    DetachSuggestionLayer();
    if (preedit_)
        hunmin_buffered_preedit_free(preedit_);
    if (ctx_)
        hunmin_ctx_free(ctx_);
    if (lastCtx_)
        lastCtx_->Release();
}

namespace {

/* The QI answer table (stage Q): the IIDs the object answers, the tag the
 * QI trace prints, and which half answers. One table feeds both the log
 * line and the dispatch, so a new interface cannot be answered without
 * being logged. */
enum QiKind { kQiThis, kQiSettingsProvider, kQiLangBar };

struct QiRoute {
    const IID *iid;
    const char *tag;
    QiKind kind;
    IUnknown *(*as)(CTextService *);
};

IUnknown *AsTip(CTextService *svc) { return static_cast<ITfTextInputProcessor *>(svc); }
IUnknown *AsThreadMgrSink(CTextService *svc) { return static_cast<ITfThreadMgrEventSink *>(svc); }
IUnknown *AsKeySink(CTextService *svc) { return static_cast<ITfKeyEventSink *>(svc); }
IUnknown *AsCompositionSink(CTextService *svc) { return static_cast<ITfCompositionSink *>(svc); }
IUnknown *AsDisplayAttrProvider(CTextService *svc) { return static_cast<ITfDisplayAttributeProvider *>(svc); }

const QiRoute kQiRoutes[] = {
    /* IID_IUnknown answers with the ITfTextInputProcessor subobject: the
     * class has no single IUnknown base to return. */
    {&IID_IUnknown, "tip", kQiThis, AsTip},
    {&IID_ITfTextInputProcessor, "tip", kQiThis, AsTip},
    {&IID_ITfThreadMgrEventSink, "tmesink", kQiThis, AsThreadMgrSink},
    {&IID_ITfKeyEventSink, "keysink", kQiThis, AsKeySink},
    {&IID_ITfCompositionSink, "compsink", kQiThis, AsCompositionSink},
    /* Issue #71: the settings surface. QI'able on the live text service
     * object, exactly the TSF-native reachability mechanism;
     * GetFunction(IID_ITfFnConfigure) then hands out the configure
     * function (settingsprovider.cpp). */
    {&IID_ITfFunctionProvider, "fnprov", kQiSettingsProvider, nullptr},
    /* Issue #98: the display-attribute provider the app-side attribute
     * manager looks for through the GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER
     * category. */
    {&IID_ITfDisplayAttributeProvider, "dispattr", kQiThis, AsDisplayAttrProvider},
    /* S6: the language bar speaks to the TEAR-OFF item, not to the text
     * service. Its own QI answers IUnknown, ITfLangBarItem,
     * ITfLangBarItemButton and ITfSource, so the bar asks the item (not
     * this object) to AdviseSink its ITfLangBarItemSink. */
    {&IID_ITfLangBarItem, "lbi", kQiLangBar, nullptr},
    {&IID_ITfLangBarItemButton, "lblbtn", kQiLangBar, nullptr},
    {&IID_ITfSource, "source", kQiLangBar, nullptr},
};

const QiRoute *FindQiRoute(REFIID riid) {
    for (const QiRoute &route : kQiRoutes)
        if (IsEqualIID(riid, *route.iid))
            return &route;
    return nullptr;
}

} // namespace

STDMETHODIMP CTextService::QueryInterface(REFIID riid, void **ppv) {
    if (!ppv)
        return E_INVALIDARG;
    const QiRoute *route = FindQiRoute(riid);
    /* The QI trace (the maintainer's request, the hosted-item
     * diagnosis): one line per QI, the asked IID's lead field and
     * the answered slot mask - the langbar's hosting decision is
     * where the item's shape gets judged, so the log names which
     * IID rounds the object actually gets asked for. */
    hunmin_logger.log("QI riid=%08lX-%04X answered=%s pid=%lu\n", (unsigned long)riid.Data1, (unsigned)riid.Data2, route ? route->tag : "none",
                      (unsigned long)GetCurrentProcessId());
    if (!route) {
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    switch (route->kind) {
    case kQiThis:
        *ppv = route->as(this);
        AddRef();
        return S_OK;
    case kQiSettingsProvider:
        *ppv = hunmin_tsf_settings_new_provider(this);
        return S_OK;
    case kQiLangBar:
        if (!langbar_) {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        return langbar_->QueryInterface(riid, ppv);
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG)
CTextService::AddRef() { return (ULONG)InterlockedIncrement(&ref_); }
STDMETHODIMP_(ULONG)
CTextService::Release() {
    ULONG r = (ULONG)InterlockedDecrement(&ref_);
    if (r == 0)
        delete this;
    return r;
}

/* The mode-toggle set (Android KeyBinding semantics): configured chords
 * ADD, and the bare physical Han/Eng key is appended when the store does not
 * carry it - it must never go dead. */
void CTextService::LoadToggleKeys(const HunminTsfConfig &cfg) {
    HunminKeyCombo parsed[16];
    const int nParsed = hunmin_tsf_keybindings_parse(cfg.toggleKeys, parsed, 16);
    toggleKeys_.assign(parsed, parsed + nParsed);
    bool hangeulBare = false;
    for (const HunminKeyCombo &c : toggleKeys_)
        if (c.vk == HUNMIN_TSF_VIRTUAL_HANGEUL && c.mods == 0)
            hangeulBare = true;
    if (!hangeulBare)
        toggleKeys_.push_back(HunminKeyCombo{HUNMIN_TSF_VIRTUAL_HANGEUL, 0});
    hunmin_logger.log("  toggle keys=%zu (configured bits: %s)\n", toggleKeys_.size(), cfg.toggleKeys[0] ? cfg.toggleKeys : "(none)");
}

/* The candidate-window key (issue #67): ONE binding from the store, default
 * the bare physical Hanja key. An unparseable binding falls back to the
 * default rather than matching nothing - the candidate window must stay
 * reachable, and a parse failure must never swallow a keystroke. */
void CTextService::LoadHanjaKey(const HunminTsfConfig &cfg) {
    HunminKeyCombo parsed[2];
    const int nParsed = hunmin_tsf_keybindings_parse(cfg.hanjaKey, parsed, 2);
    if (nParsed > 0) {
        hanjaCombo_ = parsed[0];
    } else {
        hanjaCombo_ = HunminKeyCombo{HUNMIN_TSF_VIRTUAL_HANJA, 0};
        hunmin_logger.log("  hanja key unparseable (%s) -> default VK_HANJA\n", cfg.hanjaKey[0] ? cfg.hanjaKey : "(empty)");
    }
}

#ifdef HUNMIN_SUGGESTION_RECORD
void CTextService::DetachSuggestionLayer() {
    if (suggestion_attached_) {
        hunmin_suggestion_ingest_state *h = hunmin_suggestion_frontend_ingest_handle();
        if (h) hunmin_suggestion_ingest_detach_layer(h, suggestion_attached_);
    }
    suggestion_attached_ = nullptr;
    suggestion_synced_ = 0;
    suggestion_layouts_prepared_ = 0;
}

void CTextService::SyncSuggestionEngine() {
    if (!preedit_) return;
    char base[49];
    if (!hunmin_suggestion_base_model_version(
            hunmin_buffered_preedit_candidate_model_version(preedit_), base))
        return;
    hunmin_suggestion_ingest_state *h = hunmin_suggestion_frontend_ingest_handle();
    if (!suggestion_model_[0] || strcmp(suggestion_model_, base) != 0) {
        if (suggestion_attached_ && h)
            hunmin_suggestion_ingest_detach_layer(h, suggestion_attached_);
        suggestion_attached_ = nullptr;
        suggestion_synced_ = 0;
        suggestion_layouts_prepared_ = 0;
        snprintf(suggestion_model_, sizeof suggestion_model_, "%s", base);
        (void)hunmin_suggestion_frontend_bind_engine_sink(base);
    } else if (!h) {
        suggestion_attached_ = nullptr;
        suggestion_synced_ = 0;
        suggestion_layouts_prepared_ = 0;
        (void)hunmin_suggestion_frontend_bind_engine_sink(base);
    }
    if (!suggestion_synced_) {
        if (hunmin_suggestion_frontend_sync_engine_sink() == 1)
            suggestion_synced_ = 1;
    }
    h = hunmin_suggestion_frontend_ingest_handle();
    if (!h) {
        suggestion_attached_ = nullptr;
        return;
    }
    if (suggestion_attached_ != preedit_) {
        if (suggestion_attached_)
            hunmin_suggestion_ingest_detach_layer(h, suggestion_attached_);
        (void)hunmin_suggestion_ingest_attach_layer(h, preedit_);
        suggestion_attached_ = preedit_;
        suggestion_layouts_prepared_ = 0;
    }
    if (!suggestion_layouts_prepared_) {
        int ok = 1;
        if (!hangulId_.empty())
            ok &= (hunmin_suggestion_ingest_prepare_layout(h, hangulId_.c_str()) == 0);
        if (!latinId_.empty() && latinId_ != hangulId_)
            ok &= (hunmin_suggestion_ingest_prepare_layout(h, latinId_.c_str()) == 0);
        const char *active = hunmin_buffered_preedit_layout_id(preedit_);
        if (active && *active && strcmp(active, hangulId_.c_str()) != 0 &&
            (latinId_.empty() || strcmp(active, latinId_.c_str()) != 0))
            ok &= (hunmin_suggestion_ingest_prepare_layout(h, active) == 0);
        suggestion_layouts_prepared_ = ok;
    }
}

void CTextService::TriggerSuggestionIngest() {
    (void)hunmin_suggestion_frontend_ingest();
}

void CTextService::NoteSuggestionLiveKey(uint32_t key_base, bool was_hangul,
                                         const char *layout) {
    if (!key_base || !was_hangul || !layout || !*layout) return;
    if (!hunmin_suggestion_frontend_enabled() ||
        hunmin_suggestion_frontend_is_secure())
        return;
    hunmin_suggestion_ingest_state *h = hunmin_suggestion_frontend_ingest_handle();
    if (!h) return;
    (void)hunmin_suggestion_ingest_live_key(h, layout,
                                            (uint16_t)(key_base & 0x7fu));
}
#else
void CTextService::DetachSuggestionLayer() {}
void CTextService::SyncSuggestionEngine() {}
void CTextService::TriggerSuggestionIngest() {}
void CTextService::NoteSuggestionLiveKey(uint32_t, bool, const char *) {}
#endif

CTextService::DocState::~DocState() {
    cand.reset();
    if (composition)
        composition->Release();
    if (compCtx)
        compCtx->Release();
    if (preedit)
        hunmin_buffered_preedit_free(preedit);
    if (lastCtx)
        lastCtx->Release();
    if (docMgr)
        docMgr->Release();
}

void CTextService::SelectDeliveryForLegacyMode() {
    UseDelivery(legacyMode_ ? HUNMIN_TSF_DELIVERY_INTERIM : HUNMIN_TSF_DELIVERY_NATIVE);
}

void CTextService::SetActiveLegacyMode(bool legacy) {
    legacyMode_ = legacy;
    SelectDeliveryForLegacyMode();
    ApplyAutoswitch();
}

void CTextService::ExchangeActiveDoc(DocState &state) {
    DeliveryState live;
    if (delivery_) {
        delivery_->SaveState(&live);
        delivery_->ClearState();
    }
    if (cand_)
        cand_->SaveLegacyState();
    std::swap(state.legacyMode, legacyMode_);
    std::swap(state.hostClassicEdit, hostClassicEdit_);
    SelectDeliveryForLegacyMode();
    if (delivery_)
        delivery_->RestoreState(state.delivery);
    state.delivery = live;
    std::swap(state.lastCtx, lastCtx_);
    std::swap(state.preedit, preedit_);
    state.cand.swap(cand_);
    if (cand_)
        cand_->RestoreLegacyState();
    else if (ctx_)
        hunmin_suggest_cancel(ctx_);
    std::swap(state.composition, composition_);
    std::swap(state.compCtx, compCtx_);
    std::swap(state.compText, compText_);
    std::swap(state.conversionDisplay, conversionDisplay_);
    std::swap(state.hostFusedCopy, hostFusedCopy_);
    std::swap(state.hostInsertPending, hostInsertPending_);
    std::swap(state.hangulMode, hangulMode_);
}

void CTextService::DisposeActiveDocument(bool configApply, bool keepCandidates,
                                         bool discardComposition) {
    if (!lastCtx_ && !preedit_ && !cand_ && !composition_)
        return;
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    if (delivery_ && !configApply)
        delivery_->CancelPendingCandidateDrain();
    if (cand_) {
        if (configApply)
            cand_->SettlePendingModeSwitched();
        else
            cand_->SettlePendingUnknown();
        if (!discardComposition)
            cand_->FinishConversion(lastCtx_);
    }
    if (delivery_ && configApply) {
        /* The manual config-switch round outcome was settled above; cancel
         * any queued interim candidate drain silently so it cannot later
         * report a refused delivery or overwrite the rebuilt layer. */
        delivery_->DropPendingCandidateDrain();
    }
    if (discardComposition) {
        /* FE23 implicit teardown (retention-cap eviction): the document may
         * already be gone. End any host composition EMPTY and drop the layer
         * word instead of force-committing it into that context. */
        if (composition_ && compCtx_)
            CompositionEnd(compCtx_, L"");
        ComposeReset();
    } else {
        DetachComposition();
        if (lastCtx_)
            InsertBufferedWord(lastCtx_); /* commits nothing when the word is empty */
    }
    if (delivery_) {
        delivery_->DiscardPendingState();
        delivery_->ClearState();
    }
    if (cand_)
        cand_->Close();
    DetachSuggestionLayer();
    if (composition_ != nullptr) {
        /* If the host refused an edit session, never restore a dead
         * composition pointer on a later focus. */
        composition_->Release();
        composition_ = nullptr;
    }
    if (compCtx_) {
        compCtx_->Release();
        compCtx_ = nullptr;
    }
    if (preedit_) {
        hunmin_buffered_preedit_free(preedit_);
        preedit_ = nullptr;
    }
    if (!keepCandidates)
        cand_.reset();
    if (lastCtx_) {
        lastCtx_->Release();
        lastCtx_ = nullptr;
    }
    compText_.clear();
    conversionDisplay_.clear();
    hostFusedCopy_.clear();
    hostInsertPending_ = false;
}

void CTextService::ResetActiveForRebuild(bool configApply) {
    if (!lastCtx_ && !preedit_ && !cand_)
        return;
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    if (delivery_ && !configApply)
        delivery_->CancelPendingCandidateDrain();
    if (cand_) {
        if (configApply)
            cand_->SettlePendingModeSwitched();
        else
            cand_->SettlePendingUnknown();
        cand_->FinishConversion(lastCtx_);
    }
    if (delivery_ && configApply)
        delivery_->DropPendingCandidateDrain();
    DetachComposition();
    if (lastCtx_)
        InsertBufferedWord(lastCtx_); /* commits nothing when the word is empty */
    if (delivery_) {
        delivery_->DiscardPendingState();
        delivery_->ClearState();
    }
    if (cand_)
        cand_->Close();
    if (ctx_)
        hunmin_suggest_cancel(ctx_); /* config reset clears stale legacy state */
    DetachSuggestionLayer();
    if (composition_ != nullptr) {
        composition_->Release();
        composition_ = nullptr;
    }
    if (compCtx_) {
        compCtx_->Release();
        compCtx_ = nullptr;
    }
    compText_.clear();
    conversionDisplay_.clear();
    hostFusedCopy_.clear();
    hostInsertPending_ = false;
}

void CTextService::DisposeDocState(std::unique_ptr<DocState> state, bool configApply,
                                   bool discardComposition) {
    if (!state)
        return;
    const bool hasContent = state->lastCtx || state->preedit || state->cand || state->composition;
    if (!hasContent)
        return;
    DetachSuggestionLayer();
    DocState savedActive;
    ExchangeActiveDoc(savedActive); // active becomes empty, savedActive holds current active
    ExchangeActiveDoc(*state);      // active becomes target state, state becomes empty
    /* Disposal settles the document's open FE25 round as UNKNOWN (or
     * mode-switched on config apply) and, for eviction, discards its
     * composition instead of committing it into a possibly-dead context. */
    DisposeActiveDocument(configApply, false, discardComposition);
    if (delivery_)
        delivery_->ClearState();
    ExchangeActiveDoc(savedActive); // restore current active
    SyncSuggestionEngine();
    if (lastCtx_ && delivery_)
        delivery_->ResumePending();
    if (lastCtx_ && cand_)
        cand_->ResumeFromInactive();
}

void CTextService::DisposeRetainedDocs(bool configApply) {
    while (!retainedDocs_.empty()) {
        std::unique_ptr<DocState> state = std::move(retainedDocs_.back());
        retainedDocs_.pop_back();
        DisposeDocState(std::move(state), configApply);
    }
}

std::unique_ptr<CTextService::DocState> CTextService::ParkActiveDoc(ITfDocumentMgr *docMgr) {
    auto state = std::make_unique<DocState>();
    if (docMgr) {
        state->docMgr = docMgr;
        state->docMgr->AddRef();
    }
    state->lastCtx = lastCtx_;
    lastCtx_ = nullptr;
    /* Park the candidate flow while its layer is still active: this captures
     * the legacy suggest snapshot and blocks mixed/UI callbacks without
     * discarding deferred mixed work. */
    if (cand_) {
        cand_->ParkForInactive();
        state->cand = std::move(cand_);
    }
    if (delivery_) {
        delivery_->SaveState(&state->delivery);
        delivery_->ClearState();
    }
    if (preedit_) {
        DetachSuggestionLayer();
        state->preedit = preedit_;
        preedit_ = nullptr;
    }
    state->composition = composition_;
    composition_ = nullptr;
    state->compCtx = compCtx_;
    compCtx_ = nullptr;
    state->compText = std::move(compText_);
    compText_.clear();
    state->conversionDisplay = std::move(conversionDisplay_);
    conversionDisplay_.clear();
    state->hostFusedCopy = std::move(hostFusedCopy_);
    hostFusedCopy_.clear();
    state->hostInsertPending = hostInsertPending_;
    hostInsertPending_ = false;
    state->hangulMode = hangulMode_;
    state->legacyMode = legacyMode_;
    state->hostClassicEdit = hostClassicEdit_;
    return state;
}

void CTextService::ReconcileRestoredContext(ITfContext *pic) {
    if (!pic || lastCtx_ == pic)
        return;
    /* Returning through a different top context of the same document: use the
     * same-document view-switch rules (old view's pending work cancelled, old
     * composition detached preserving context; layer/snapshots/ring remain). */
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    if (delivery_)
        delivery_->DiscardPendingState();
    std::string finalWord;
    const bool have = CaptureTypedWordPrecomposed(&finalWord);
    if (cand_)
        cand_->OnContextChange(finalWord, have && !finalWord.empty());
    hostInsertPending_ = false;
    if (composition_ && compCtx_ && compCtx_ != pic)
        DetachCompositionPreservingContext();
    if (lastCtx_)
        lastCtx_->Release();
    lastCtx_ = pic;
    if (lastCtx_)
        lastCtx_->AddRef();
}

void CTextService::LoadDocState(std::unique_ptr<DocState> state, ITfContext *pic) {
    if (!state)
        return;
    preedit_ = state->preedit;
    state->preedit = nullptr;
    cand_ = std::move(state->cand);
    lastCtx_ = state->lastCtx;
    state->lastCtx = nullptr;
    composition_ = state->composition;
    state->composition = nullptr;
    compCtx_ = state->compCtx;
    state->compCtx = nullptr;
    compText_ = std::move(state->compText);
    conversionDisplay_ = std::move(state->conversionDisplay);
    hostFusedCopy_ = std::move(state->hostFusedCopy);
    hostInsertPending_ = state->hostInsertPending;
    hangulMode_ = state->hangulMode;
    legacyMode_ = state->legacyMode;
    hostClassicEdit_ = state->hostClassicEdit;
    SelectDeliveryForLegacyMode();
    if (delivery_)
        delivery_->RestoreState(state->delivery);
    if (pic)
        ReconcileRestoredContext(pic);
    SyncSuggestionEngine();
    if (cand_)
        cand_->ResumeFromInactive();
    if (delivery_)
        delivery_->ResumePending();
    UpdateConversionCompartment();
    UpdateLangBarItem(threadMgr_);
}

std::unique_ptr<CTextService::DocState> CTextService::TakeRetainedDoc(ITfDocumentMgr *docMgr) {
    if (!docMgr)
        return nullptr;
    for (auto it = retainedDocs_.begin(); it != retainedDocs_.end(); ++it) {
        if ((*it)->docMgr == docMgr) {
            std::unique_ptr<DocState> state = std::move(*it);
            retainedDocs_.erase(it);
            return state;
        }
    }
    return nullptr;
}

void CTextService::CreateFreshDocState(ITfContext *pic, ITfDocumentMgr *docMgr, bool mode) {
    (void)docMgr;
    cand_.reset(hunmin_tsf_hanja_candidates_new(*this));
    if (!cand_) {
        hunmin_logger.log("FATAL: candidate flow not built\n");
        abort();
    }
    /* FE23: legacy/delivery mode belongs to the document. A new document
     * inherits an already-detected classic host only when its own focused
     * control is EDIT-family; otherwise it starts on the native path (or the
     * explicit test force) until its own host termination flips it. */
    const bool serviceLegacy = legacyMode_;
    hostClassicEdit_ = false;
    RefreshHostClass();
    legacyMode_ = interimForce_ || (serviceLegacy && hostClassicEdit_);
    SelectDeliveryForLegacyMode();
    if (delivery_)
        delivery_->ClearState();
    if (ctx_)
        hunmin_suggest_cancel(ctx_); /* isolate the new document's legacy suggest state */
    composition_ = nullptr;
    compCtx_ = nullptr;
    compText_.clear();
    conversionDisplay_.clear();
    hostFusedCopy_.clear();
    hostInsertPending_ = false;
    BuildLayer();
    if (preedit_ && ((hunmin_buffered_preedit_language(preedit_) == HUNMIN_LANGUAGE_HANGUL) != mode)) {
        hunmin_key_result out{};
        (void)hunmin_buffered_preedit_toggle_language(preedit_, &out);
    }
    hangulMode_ = preedit_ ? (hunmin_buffered_preedit_language(preedit_) == HUNMIN_LANGUAGE_HANGUL) : mode;
    SyncSuggestionEngine();
    lastCtx_ = pic;
    if (lastCtx_)
        lastCtx_->AddRef();
    UpdateConversionCompartment();
    UpdateLangBarItem(threadMgr_);
}

void CTextService::SwitchDocumentContext(ITfContext *pic) {
    ITfDocumentMgr *oldDoc = nullptr;
    if (lastCtx_)
        lastCtx_->GetDocumentMgr(&oldDoc);
    ITfDocumentMgr *newDoc = nullptr;
    if (pic)
        pic->GetDocumentMgr(&newDoc);
    const bool modeBefore = hangulMode_;
    if (oldDoc) {
        retainedDocs_.push_back(ParkActiveDoc(oldDoc));
        while (retainedDocs_.size() > kMaxRetainedDocs) {
            std::unique_ptr<DocState> evicted = std::move(retainedDocs_.front());
            retainedDocs_.erase(retainedDocs_.begin());
            /* FE23 implicit teardown: discard the evicted composition/word,
             * never force-commit it into a context that may already be dead. */
            DisposeDocState(std::move(evicted), false, true);
        }
    } else {
        /* No document manager on the old context: it cannot be keyed for a
         * later return, so dispose its active state as explicit teardown. */
        DisposeActiveDocument(false);
    }
    std::unique_ptr<DocState> restored = TakeRetainedDoc(newDoc);
    if (restored)
        LoadDocState(std::move(restored), pic);
    else
        CreateFreshDocState(pic, newDoc, modeBefore);
    if (oldDoc)
        oldDoc->Release();
    if (newDoc)
        newDoc->Release();
}

/* The engine instance for the CURRENT mode: the config boundary and the mode
 * toggle both swap it, so the free+new pair has one home. */
void CTextService::RebuildLayer() {
    if (preedit_) {
        DetachSuggestionLayer();
        hunmin_buffered_preedit_free(preedit_);
        preedit_ = nullptr;
    }
    BuildLayer();
    if (preedit_)
        hangulMode_ = (hunmin_buffered_preedit_language(preedit_) == HUNMIN_LANGUAGE_HANGUL);
    SyncSuggestionEngine();
}

void CTextService::BuildLayer() {
    if (ctx_) {
        /* TWO languages, so the language action is the layer's (FE7): the layer
         * holds both ids and switches between them, which is what lets TSF,
         * fcitx5 and Android share one definition of a mode change. Until
         * 2026-10-25 this passed `nullptr` for the latin slot and did the
         * switch adapter-side, so the layer answered "not ours".
         *
         * The commit unit is the user's (issue #128, commitUnit_): "word" is the
         * default because TSF's native composition shows the whole word, and
         * "syllable" is the same text delivered earlier. */
        const int policy = (strcmp(commitUnit_, "syllable") == 0) ? HUNMIN_COMMIT_PER_SYLLABLE : HUNMIN_COMMIT_AT_BOUNDARY;
        preedit_ = hunmin_buffered_preedit_new(ctx_, hangulId_.c_str(), latinId_.c_str(), policy);
        if (preedit_) {
            /* ReqMode13's ON/OFF (issue #175) is applied once per rebuild, before
             * anything can judge: the layer's state is the engine's, and this is
             * the one place the stored preference reaches it. The engine REFUSES
             * the value where its word list is absent (B3, #169) and this
             * frontend refuses it where the delivery cannot judge (2026-11-02),
             * so a stale stored 1 leaves the feature off rather than half-enabled
             * -- which is why the dialog reads the value back from the layer. */
            ApplyAutoswitch();
            /* The person's function->modifier overrides (#375) are seeded onto
             * every rebuilt layer before any key can ask it which chord a
             * function holds; absent entries keep the engine's defaults. */
            {
                HunminKeyCombo overrides[8];
                const int nOverrides = hunmin_tsf_keybindings_parse(specialMods_, overrides, 8);
                for (int i = 0; i < nOverrides; ++i) {
                    if (strcmp(commitUnit_, "syllable") == 0 &&
                        overrides[i].vk == HUNMIN_SPECIAL_AUTOSWITCH)
                        continue;
                    hunmin_buffered_preedit_special_bind(preedit_, (hunmin_special_function)overrides[i].vk, overrides[i].mods);
                }
            }
            /* ReqMode8's judgement needs the English list (ReqMode8, ruled
             * 2026-11-01). Loaded per layer, from the same data dirs the
             * layouts came from; absent data is a normal state (B3) and the
             * judgement then abstains instead of calling every word not-English. */
            hunmin_buffered_preedit_load_english_shipped(preedit_);
            /* FE24/FE26 (#498): the stored/TSF12-resolved candidate option set
             * from config.cpp, applied without hard-coded overwrites. Legacy
             * selection env variables remain internal/test compatibility. */
            {
                auto read_env_int = [](const char *name, long lo, long hi, long def, const char *what) -> long {
                    char buf[64] = {0};
                    DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
                    if (n == 0 || n >= sizeof buf)
                        return def;
                    errno = 0;
                    char *end = nullptr;
                    long v = strtol(buf, &end, 10);
                    if (errno != 0 || !end || *end != '\0' || v < lo || v > hi) {
                        hunmin_logger.log("  %s: invalid env %s=%s -> default %ld\n", what, name, buf, def);
                        return def;
                    }
                    return v;
                };
                const long selectKey = read_env_int("HUNMIN_TSF_CANDIDATE_SELECT_KEY", 0, 0x7f, 0, "select_key");
                const long selectShift = read_env_int("HUNMIN_TSF_CANDIDATE_SELECT_SHIFT", 0, 1, 0, "select_shift");
                const int shown = hunmin_config_clamp_shown_max(candidateShownMax_);
                const int listMax = hunmin_config_candidate_list_max_effective(
                    candidateListMax_ > 0, candidateListMax_, shown);
                struct Opt { const char *name; int value; } opts[] = {
                    {"candidate_surface", 0},
                    {"candidate_max", listMax},
                    {"candidate_edit_radius", candidateEditRadius_ ? 1 : 0},
                    {"candidate_guard_dist0", candidateGuardDist0_ ? 1 : 0},
                    {"candidate_guard_suppress_valid", candidateGuardSuppressValid_ ? 1 : 0},
                    {"candidate_min_margin_milli", candidateMinMarginMilli_ < 0 ? 0 : candidateMinMarginMilli_},
                    {"candidate_select_key", (int)selectKey},
                    {"candidate_select_shift", (int)selectShift},
                    {"candidate_shown_max", shown},
                    {"candidate_show_exact", candidateShowExact_ ? 1 : 0},
                };
                for (const Opt &o : opts) {
                    if (!hunmin_buffered_preedit_set_option(preedit_, o.name, o.value))
                        hunmin_logger.log("  candidate option %s=%d rejected\n", o.name, o.value);
                }
                if (!hunmin_candidate_select_keys_apply(preedit_, candidateSelectKeys_))
                    hunmin_logger.log("  invalid CandidateSelectKeys; using default\n");
                /* Read-only person-owned user dictionary (#482):
                 * %APPDATA%\\hunmin\\user-words.txt or HUNMIN_USER_DICT. */
                {
                    char userDict[1024];
                    if (hunmin_tsf_user_dict_path(userDict, sizeof userDict))
                        (void)hunmin_buffered_preedit_load_user_words(preedit_, userDict);
                }
                /* Load/prepare candidate data once per layer off the key path;
                 * missing/unserved data fails closed (returns 0). */
                (void)hunmin_buffered_preedit_candidate_prepare(preedit_);
            }
            /* The engine resolves a compound press and calls back into this host
             * for the platform half (SPEC-MODES §MODES-key-assignment, ruled 2026-10-31). It is
             * registered once per layer, beside the layer's construction, so a
             * rebuilt layer cannot end up with the previous host's state. */
            hunmin_special_host host{};
            host.user = this;
            host.supports = &CTextService::SpecialSupports;
            host.perform = [](void *user, hunmin_special_function fn) { static_cast<CTextService *>(user)->SpecialPerform(fn); };
            hunmin_buffered_preedit_special_host(preedit_, &host);
        }
    }
}

void CTextService::ApplyConfigStore() {
    hunmin_logger.log("ApplyConfigStore pid=%lu\n", (unsigned long)GetCurrentProcessId());
    HunminTsfConfig cfg;
    hunmin_tsf_config_load(HKEY_CURRENT_USER, &cfg);
    /* #498/FE26: syllable commit masks autoswitch effective to 0. The stored
     * value is normalised to the read-back (owner write under the serialized
     * mutex) unless an environment override masks the field. */
    if (strcmp(cfg.commitUnit, "syllable") == 0 && cfg.autoswitch != 0) {
        cfg.autoswitch = 0;
        if (!(cfg.envOverrideMask & (1u << HUNMIN_CFG_OPT_AUTOSWITCH))) {
            if (hunmin_tsf_config_save_owner_string(HKEY_CURRENT_USER,
                                                    HUNMIN_TSF_REGVAL_AUTOSWITCH, "0"))
                cfg.configRevision = hunmin_tsf_config_revision(HKEY_CURRENT_USER);
        }
    }
    /* Stored specialMods preferences are preserved in the snapshot/HostState
     * under syllable commit; the evaluator reports the AUTOSWITCH modifier
     * unavailable with its reason and RebuildLayer does not seed that override. */
    config_ = cfg;
    candidateShownMax_ = cfg.candidateShownMax;
    candidateListMax_ = cfg.candidateListMax;
    candidateShowExact_ = cfg.candidateShowExact;
    candidateMinMarginMilli_ = cfg.candidateMinMarginMilli;
    candidateGuardDist0_ = cfg.candidateGuardDist0;
    candidateGuardSuppressValid_ = cfg.candidateGuardSuppressValid;
    candidateEditRadius_ = cfg.candidateEditRadius;
    suggestionRecord_ = cfg.suggestionRecord;
    /* The commit unit the layer is built with (issue #128), from the same
     * env -> registry -> default chain every other setting uses. */
    snprintf(commitUnit_, sizeof commitUnit_, "%s", cfg.commitUnit);
    snprintf(specialMods_, sizeof specialMods_, "%s", cfg.specialMods);
    snprintf(candidateSelectKeys_, sizeof candidateSelectKeys_, "%s",
             cfg.candidateSelectKeys[0] ? cfg.candidateSelectKeys
                                        : HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT);
    autoswitch_ = cfg.autoswitch;
#ifdef HUNMIN_SUGGESTION_RECORD
    /* #498/FE26: stored suggestion opt-in and reset action on both surfaces. */
    (void)hunmin_suggestion_frontend_set_opt_in(cfg.suggestionRecord);
    if (cfg.suggestionResetNonce != lastSuggestionResetNonce_) {
        (void)hunmin_suggestion_frontend_reset();
        lastSuggestionResetNonce_ = cfg.suggestionResetNonce;
    }
#endif
    hunmin_tsf_resolve_layout_slot(ctx_, cfg.hangulLayout, kHangulDefaultId, true, &hangulId_);
    hunmin_tsf_resolve_layout_slot(ctx_, cfg.latinLayout, kLatinDefaultId, false, &latinId_);
#ifdef HUNMIN_TRACE
    /* The trace's `meta.layout` is the id the ENGINE resolved, not the stored
     * one a stale registry value may name (the slot check above is the same
     * acceptance). Re-derived here, the place the slots resolve, so a live
     * Apply updates the log the way it updates the layer. */
    hunmin_tsf_trace_set_layout(hangulId_.c_str());
    /* Both slots (issue #374): `mode` says which produced each key. */
    hunmin_tsf_trace_set_latin_layout(latinId_.c_str());
#endif
    LoadToggleKeys(cfg);
    LoadHanjaKey(cfg);
    /* FE25 manual mode/config switch before a clear boundary outcome settles
     * pending suggestions explicitly MODE_SWITCHED (preserve sd if selected),
     * ends the active composition and clears any queued delivery operation
     * before the layer is rebuilt. */
    ResetActiveForRebuild(true);
    /* An explicit configuration apply is a global reset boundary: retained
     * documents from a temporary switch are disposed (settling their pending
     * candidate rounds as mode-switched) rather than carried across it. */
    DisposeRetainedDocs(true);
    RebuildLayer();
    PublishHostState();
    hunmin_logger.log("  applied hangul=%s latin=%s layer=%p\n", hangulId_.c_str(), latinId_.c_str(), (void *)preedit_);
}

void CTextService::PublishHostState() {
    const int delivery = legacyMode_ ? 1 : 0;
    const int asStatus = ctx_ ? hunmin_ctx_autoswitch_data_status(ctx_)
                              : HUNMIN_AUTOSWITCH_DATA_ERROR;
    const int candStatus = ctx_ ? hunmin_ctx_candidate_data_status(ctx_, "physical",
                                                                   hangulId_.c_str())
                                : HUNMIN_CANDIDATE_DATA_ERROR;
    hunmin_tsf_hoststate_publish(HKEY_CURRENT_USER, ctx_, &config_, delivery, asStatus,
                                 candStatus);
}

void CTextService::UpdateLangBarItem(ITfThreadMgr *ptm) {
    /* THE install site (maintainer ruling 2026-10-29): the item is created
     * here, added here, and notified here. language-bar.md, "Adding Items to
     * the Language Bar": obtain ITfLangBarItemMgr with ITfThreadMgr::QueryInterface,
     * then call AddItem -- the manager belongs to the caller, not to the item. */
    if (!langbar_)
        langbar_ = hunmin_tsf_langbar_new(*this, CLSID_HunminTSF);
    if (!langbar_)
        return;
    if (!langbar_->Attached() && ptm) {
        ITfLangBarItemMgr *plbm = nullptr;
        const HRESULT q = ptm->QueryInterface(IID_ITfLangBarItemMgr, (void **)&plbm);
        hunmin_logger.log("langbar QI hr=0x%lX\n", (unsigned long)q);
        if (plbm) {
            langbar_->Attach(plbm);
            plbm->Release();
        }
    }
    /* Every later call is the badge refresh: OnUpdate(TF_LBI_ICON|TF_LBI_TEXT)
     * over the kernel sink the bar advised at AddItem. */
    langbar_->Update();
}

/* ReqMode13's ON/OFF as this delivery can carry it (issue #175). Two gates sit
 * behind the one call:
 *   - the ENGINE's: hunmin_ic_set_option refuses 1 where the modes word list is
 *     absent (B3, #169), and the value reads back 0;
 *   - this FRONTEND's: the interim delivery moves the finished word into the
 *     document per key, so at its boundary the layer holds no whole word to
 *     judge (docs/DESIGN-FRONTEND.md Part A §2.1, ruled 2026-11-02: "interim model
 *     cannot support autoswitch"). The option is therefore only ON while the
 *     native path is active, and every site that flips the delivery re-applies
 *     it -- otherwise a host that flips mid-word would keep a state it cannot
 *     honour, and the English passthrough ruling (same date) would stop feeding
 *     the app's own keys for a switch that can never fire. */
void CTextService::ApplyAutoswitch() {
    if (!preedit_)
        return;
    hunmin_buffered_preedit_set_option(preedit_, "autoswitch", AutoswitchOn() ? 1 : 0);
}

std::string CTextService::ApplyJudgementLanguage(ITfContext *pic, int judged) {
    std::string switched;
    if (!preedit_ || judged < 0)
        return switched;
#ifdef HUNMIN_TRACE
    /* Recorded even when it agrees with the current language: the log's
     * question is "did the engine judge this word?", and a no-switch judgement
     * is still the engine's answer. IBus writes it at the same point. */
    hunmin_tsf_trace_judged(judged);
#endif
    if (judged == hunmin_buffered_preedit_language(preedit_))
        return switched; /* already there */
    hunmin_key_result out{};
    if (!hunmin_buffered_preedit_toggle_language(preedit_, &out))
        return switched;
    /* A one-language layer cannot reach here, but the boundary the switch
     * performs may still hold text; deliver it rather than drop it. Copied to
     * `switched` before the next engine call: the trace line needs it, and
     * out.commit is borrowed until then. */
    if (out.commit && out.commit[0]) {
        InsertText(pic, HunminUtf8ToWidePrecomposed(out.commit));
        switched = HunminPrecompose(out.commit);
    }
    hangulMode_ = (hunmin_buffered_preedit_language(preedit_) == HUNMIN_LANGUAGE_HANGUL);
    UpdateConversionCompartment();
    UpdateLangBarItem(threadMgr_);
    hunmin_logger.log(" autoswitch -> mode=%s\n", hangulMode_ ? "hangul" : "english");
    return switched;
}

std::string CTextService::ApplyJudgement(ITfContext *pic) {
    /* ReqMode8, ruled 2026-11-01 (#164): the engine judges and delivers the word; the
     * frontend performs the switch. Asking costs one call and answers -1 in the
     * common case (the switch is off, the word was too short, or both readings
     * agreed), so this is safe to call on every key.
     *
     * The word is already in the client by the time this runs -- it arrived in
     * out.commit -- so nothing is inserted or rewritten here (ReqMode10). What is
     * left is the state the next key reads: the layer's slot, the conversion
     * compartment the host stores, and the langbar. */
    if (!preedit_)
        return {};
    return ApplyJudgementLanguage(pic, hunmin_buffered_preedit_take_judgement(preedit_));
}

int CTextService::ApplyCandidateJudgement(ITfContext *pic, int language) {
    if (!preedit_ || language < 0) return 0;
    if (hunmin_buffered_preedit_language(preedit_) == language) return 0;
    (void)ApplyJudgementLanguage(pic, language);
    return hunmin_buffered_preedit_language(preedit_) == language ? 1 : 0;
}

void CTextService::ToggleModeCore(ITfContext *pic) {
    /* FE24/FE25: a manual mode toggle is a word boundary. Capture the whole
     * typed word first, hide/settle the suggestion from it (dismissed/retyped)
     * BEFORE delivering the boundary word or switching; if no word outcome is
     * observable, settle the pending round mode-switched instead. */
    {
        std::string finalWord;
        const bool have = CaptureTypedWordPrecomposed(&finalWord);
        if (have && !finalWord.empty())
            cand_->OnBoundaryBeforeDelivery(finalWord, true);
        else
            cand_->SettlePendingModeSwitched();
    }
    /* A live conversion is finished with what is shown before the mode
     * boundary drains the layer (FE21, issue #303). */
    cand_->FinishConversion(pic);
    cand_->Close();
    /* Issue #412: no composition range may survive a mode switch in either
     * direction. End any open composition (empty or not) with the text it
     * currently shows BEFORE the layer switches language; the toggle's own
     * boundary flush then only resets the layer, so its commit is not inserted
     * a second time. A toggle with nothing composing has no composition_ and
     * stays a no-op for the document. */
    bool endedOpenComposition = false;
    if (composition_) {
        ITfContext *compCtx = compCtx_ ? compCtx_ : pic;
        if (compCtx) {
            CompositionEnd(compCtx, ComposeDisplay());
            endedOpenComposition = true;
        }
    }
    /* The language action is the LAYER's (FE7): the boundary, the switch and
     * the other layout's ic attach, in one place, so the three frontends cannot
     * disagree about what a mode change is. The layer is the state afterwards --
     * rebuilding it here would reset the mode to the configured default, which
     * is why there is no RebuildLayer on this path. What stays adapter-side is
     * what the layer cannot know: the candidate window closing above, and the
     * host surfaces below. */
    hunmin_key_result out;
    const int switched = hunmin_buffered_preedit_toggle_language(preedit_, &out);
    if (!endedOpenComposition && out.commit && out.commit[0])
        InsertText(pic, HunminUtf8ToWidePrecomposed(out.commit));
    if (switched)
        hangulMode_ = (hunmin_buffered_preedit_language(preedit_) == HUNMIN_LANGUAGE_HANGUL);
    UpdateConversionCompartment();
    UpdateLangBarItem(threadMgr_);
    /* This gated line is the one evidence a mode boundary ran in this
     * host at all: the key path's own log line lives in its handler. */
    hunmin_logger.log("toggle core -> mode=%s ic=%p pic=%p\r\n", hangulMode_ ? "hangul" : "english", (void *)preedit_, (void *)pic);
}

/* The two TSF advice registrations Activate needs: the thread-manager event
 * sink and the key-event sink. Both belong to the live session; Deactivate's
 * UnadviseSinks() withdraws both (issue #145). */
void CTextService::AdviseSinks() {
    if (!threadMgr_)
        return;
    ITfKeystrokeMgr *pks = nullptr;
    hunmin_logger.log("Advise threadmgr attempt\n");
    ITfSource *src = nullptr;
    HRESULT srch = threadMgr_->QueryInterface(IID_ITfSource, (void **)&src);
    HRESULT tmHr = E_NOINTERFACE;
    if (SUCCEEDED(srch) && src) {
        tmHr = src->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink *>(this), &sinkCookie_);
        src->Release();
    }
    hunmin_logger.log("  source hr=0x%lX threadmgr advise hr=0x%lX cookie=%lu\n", (unsigned long)srch, (unsigned long)tmHr,
                      (unsigned long)sinkCookie_);
    HRESULT qh = threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, (void **)&pks);
    hunmin_logger.log("Advise QI hr=0x%lX pks=%p\n", (unsigned long)qh, (void *)pks);
    if (SUCCEEDED(qh) && pks) {
        HRESULT ah = pks->AdviseKeyEventSink(clientId_, this, TRUE);
        hunmin_logger.log("AdviseKeyEventSink hr=0x%lX\n", (unsigned long)ah);
        pks->Release();
    }
}

/* The undo of AdviseSinks(): both registrations, and nothing else. The
 * thread-manager REFERENCE is dropped separately (ReleaseThreadMgr) because
 * Deactivate still needs a live manager after the advice comes off -- the
 * language-bar item is removed through it. */
void CTextService::UnadviseSinks() {
    if (!threadMgr_)
        return;
    /* The event sink first. A cookie of 0 means AdviseSink was refused (or
     * never ran), and ITfSource::UnadviseSink would answer E_INVALIDARG for
     * it, so the registration is only undone when it was actually made. */
    if (sinkCookie_) {
        ITfSource *src = nullptr;
        if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfSource, (void **)&src)) && src) {
            const HRESULT uhr = src->UnadviseSink(sinkCookie_);
            hunmin_logger.log("Unadvise threadmgr event sink cookie=%lu hr=0x%lX\n", (unsigned long)sinkCookie_, (unsigned long)uhr);
            src->Release();
        }
        sinkCookie_ = 0;
    }
    ITfKeystrokeMgr *pks = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, (void **)&pks)) && pks) {
        pks->UnadviseKeyEventSink(clientId_);
        pks->Release();
    }
}

/* The release half, so that Deactivate's teardown can keep using the manager
 * between unadvising and letting go of it (issue #145). */
void CTextService::ReleaseThreadMgr() {
    if (!threadMgr_)
        return;
    threadMgr_->Release();
    threadMgr_ = nullptr;
}

/* Issue #119: the legacy path is DETECTED at runtime (a mid-word host
 * termination flips the service); HUNMIN_TSF_INTERIM=1 only FORCES every
 * context onto it up front (debug/probe escape hatch). */
void CTextService::DetectLegacyMode() {
    char v[8] = {0};
    interimForce_ = GetEnvironmentVariableA("HUNMIN_TSF_INTERIM", v, sizeof v) && (v[0] == '1' || _stricmp(v, "on") == 0 || _stricmp(v, "true") == 0);
    /* The delivery decides whether the automatic switch can be honoured at all
     * (ruled 2026-11-02), so the layer's state is re-derived here as well as at
     * every rebuild. */
    SetActiveLegacyMode(interimForce_);
    hunmin_logger.log("legacy force=%d detected-mode=%d autoswitch=%d\n", interimForce_ ? 1 : 0, legacyMode_ ? 1 : 0, AutoswitchOn() ? 1 : 0);
}

STDMETHODIMP CTextService::Activate(ITfThreadMgr *ptm, TfClientId tid) {
#ifdef HUNMIN_SUGGESTION_RECORD
    /* Deactivate shuts the process-wide hook down; a later Activate (same or
     * restarted host service) must start a fresh session or TSF records
     * nothing for the rest of the process. */
    HUNMIN_SUGGESTION_HOOK_START();
#endif
    threadMgr_ = ptm;
    clientId_ = tid;
    keyFocus_ = true;
    if (ptm)
        ptm->AddRef();
    hunmin_logger.log("Activate pid=%lu tid=%u\n", (unsigned long)GetCurrentProcessId(), (unsigned)tid);
    AdviseSinks();
    ctx_ = hunmin_ctx_from_module();
    hunmin_logger.log("  ctx_=%p\n", (void *)ctx_);

    /* Layout wiring (issue #66), now via ApplyConfigStore() (issue #71):
     * the same re-read + rebuild the settings dialog's Apply drives on
     * a LIVE service, without a process restart - acceptance is
     * identical because the config boundary resets exactly the state
     * Activate() had to do anyway; no separate activation-only copy
     * exists. Activate() starts hangulMode_=true. */
    ApplyConfigStore();
    DetectLegacyMode();
    PublishHostState();
    /* THE language-bar item (issue #103, the ruled langbar surface): the
     * mode indicator (icon 한/A, text) AND the right-click config menu ride our
     * own ITfLangBarItemButton. The install itself is UpdateLangBarItem's
     * (maintainer ruling 2026-10-29): create the item, obtain
     * ITfLangBarItemMgr with ITfThreadMgr::QueryInterface, AddItem. */
    UpdateLangBarItem(ptm);
    UpdateConversionCompartment();
    if (ctx_)
        hunmin_logger.log("  layout_count=%d\n", hunmin_ctx_layout_count(ctx_));
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate() {
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    /* The advice comes off first, so no new event reaches a session that is
     * tearing down. The manager REFERENCE outlives it (ReleaseThreadMgr at
     * the end): the language-bar item is removed through that same manager
     * below, and a manager that is already gone cannot remove it. */
    UnadviseSinks();
    /* FE24/FE25: dispose the active document first (settling pending rounds
     * UNKNOWN preserving sd, ending the live composition, delivering the
     * buffered word, cancelling every pending interim write/drain and clearing
     * its state) before disposing retained documents and shutting down the
     * shared suggestion session. */
    DisposeActiveDocument(false, true);
    DisposeRetainedDocs(false);
#ifdef HUNMIN_SUGGESTION_RECORD
    hunmin_suggestion_frontend_shutdown();
#endif
    /* Remove the language-bar item while the manager is still alive, through a
     * manager obtained the same way Activate obtained its own (language-bar.md:
     * "either uses the same ITfLangBarItemMgr interface used to add the items
     * or obtains another instance"). Kept before ReleaseThreadMgr() -- issue
     * #145: this used to run after UnadviseSinks() had nulled the thread
     * manager, which made the call a no-op and left the bar holding an item
     * whose service had gone. */
    if (threadMgr_) {
        ITfLangBarItemMgr *plbm = nullptr;
        if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfLangBarItemMgr, (void **)&plbm)) && plbm) {
            langbar_->Detach(plbm);
            plbm->Release();
        } else {
            langbar_->Detach(nullptr);
        }
    }
    if (ctx_) {
        hunmin_ctx_free(ctx_);
        ctx_ = nullptr;
    }
    hunmin_tsf_hoststate_clear(HKEY_CURRENT_USER);
    ReleaseThreadMgr();
    clientId_ = TF_CLIENTID_NULL;
    return S_OK;
}

STDMETHODIMP CTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **ppEnum) {
    if (!ppEnum)
        return E_INVALIDARG;
    *ppEnum = HunminDisplayAttrEnumNew();
    return S_OK;
}

STDMETHODIMP CTextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo **ppInfo) {
    if (!ppInfo)
        return E_INVALIDARG;
    *ppInfo = HunminDisplayAttrNewForGUID(guid);
    return *ppInfo ? S_OK : E_FAIL;
}

STDMETHODIMP CTextService::OnInitDocumentMgr(ITfDocumentMgr *pdm) {
    (void)pdm;
    return S_OK;
}

STDMETHODIMP CTextService::OnUninitDocumentMgr(ITfDocumentMgr *pdm) {
    /* A destroyed document's active or retained layer/candidate/composition
     * state cannot be revisited; dispose it completely (ending the host
     * composition, settling pending FE25 state and releasing snapshots). */
    if (!pdm)
        return S_OK;
    bool active = false;
    if (lastCtx_) {
        ITfDocumentMgr *activeDoc = nullptr;
        lastCtx_->GetDocumentMgr(&activeDoc);
        active = (activeDoc == pdm);
        if (activeDoc)
            activeDoc->Release();
    }
    if (active) {
        DisposeActiveDocument(false);
        return S_OK;
    }
    for (auto it = retainedDocs_.begin(); it != retainedDocs_.end(); ++it) {
        if ((*it)->docMgr == pdm) {
            std::unique_ptr<DocState> state = std::move(*it);
            retainedDocs_.erase(it);
            DisposeDocState(std::move(state), false);
            break;
        }
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnSetFocus(ITfDocumentMgr *pdmFocus, ITfDocumentMgr *pdmPrevFocus) {
    hunmin_logger.log("TM-OnSetFocus pdmFocus=%p pdmPrev=%p modePid=%lu\n", (void *)pdmFocus, (void *)pdmPrevFocus,
                      (unsigned long)GetCurrentProcessId());
    if (!pdmFocus) {
        /* FE23: the thread manager reports no focused document (a temporary
         * window switch to another app/thread). Keep the same editor's layer,
         * BackSpace snapshot stack, composition, candidate/context state and
         * parked interim operations for its return; hide the candidate window
         * and keep mixed publishes quiet while unfocused. Unfocused keys still
         * pass through untouched. */
        if (cand_)
            cand_->ParkForInactive();
        return S_OK;
    }
    /* FE23: a focused document manager change either keeps the same document's
     * state or parks/restores per-document state through ApplyContextChange. */
    ITfContext *pic = nullptr;
    HRESULT hrTop = pdmFocus->GetTop(&pic);
    hunmin_logger.log("  GetTop hr=0x%lX pic=%p\n", (unsigned long)hrTop, (void *)pic);
    if (pic) {
        ApplyContextChange(pic);
        if (delivery_)
            delivery_->ResumePending();
        if (cand_)
            cand_->ResumeFromInactive();
        pic->Release();
    }
    (void)pdmPrevFocus;
    return S_OK;
}

STDMETHODIMP CTextService::OnPushContext(ITfContext *pic) {
    (void)pic;
    return S_OK;
}

STDMETHODIMP CTextService::OnPopContext(ITfContext *pic) {
    (void)pic;
    return S_OK;
}

STDMETHODIMP CTextService::OnSetFocus(BOOL fFocus) {
    hunmin_logger.log("KS-OnSetFocus fFocus=%d modePid=%lu\n", (int)fFocus, (unsigned long)GetCurrentProcessId());
    keyFocus_ = fFocus != FALSE;
    /* FE23: keystroke focus loss is temporary for the same editor; keep its
     * work, hide the candidate window and keep mixed publishes quiet while
     * unfocused; return re-arms parked operations and candidate presentation. */
    if (!keyFocus_) {
        if (cand_)
            cand_->ParkForInactive();
    } else {
        if (delivery_)
            delivery_->ResumePending();
        if (cand_)
            cand_->ResumeFromInactive();
    }
    return S_OK;
}

/* ---- the feature registry (DIP): the components' factories are
 * registered here, the shell constructs at registration and switches by
 * name. ---- */
void CTextService::RegisterDeliveryFactory(HunminDeliveryFactory *factory) {
    if (!factory)
        return;
    for (const DeliverySlot &slot : deliveries_)
        if (slot.name && strcmp(slot.name, factory->Name()) == 0)
            return; /* the component owns its names; a re-register adds nothing */
    DeliverySlot slot;
    slot.name = factory->Name();
    slot.impl.reset(factory->Create(*this));
    deliveries_.push_back(std::move(slot));
}

bool CTextService::UseDelivery(const char *name) {
    if (!name)
        return false;
    for (DeliverySlot &slot : deliveries_) {
        if (slot.name && strcmp(slot.name, name) == 0) {
            delivery_ = slot.impl.get();
            return true;
        }
    }
    return false;
}

void CTextService::OnDeliverySettled(ITfContext *pic, bool restoreOnly) {
    if (!cand_)
        return;
    ITfContext *ctx = pic ? pic : lastCtx_;
    cand_->OnKeyDeliverySettled(ctx, restoreOnly);
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyNoteDeliverySettled();
#endif
}

void CTextService::OnCandidateDrainResult(bool accepted, uint64_t seq) {
    if (cand_)
        cand_->OnCandidateDrainResult(accepted, seq);
#ifdef HUNMIN_SUGGESTION_RECORD
    /* A key whose choose queued this drain completes its latency line here. */
    LatencyCompleteAfterDrain();
#endif
}

/* The tier-F1 observation channel: one call, one struct. */
HunminTsfSnapshot CTextService::Snapshot() {
    HunminTsfSnapshot s;
    s.ctx = ctx_;
    s.layer = preedit_;
    s.display = ComposeDisplay();
    s.composing = ComposeInFlight();
    if (cand_)
        cand_->Observe(&s);
    /* The finished half is the display without its in-flight tail. Computed
     * rather than taken, because taking would advance the layer -- a snapshot
     * is a read. During a conversion (FE21, #303) the display is the session's
     * override, not the layer's text, so the halves do not subtract. */
    if (!s.candConverting && s.composing.size() <= s.display.size())
        s.finished = s.display.substr(0, s.display.size() - s.composing.size());
    s.hangulMode = hangulMode_;
    s.editorHint = (int)editorHint_;
    s.hintBypass = hunmin_editor_hint_should_bypass_engine(editorHint_) != 0;
    s.legacyMode = legacyMode_;
    s.interimForce = interimForce_;
    /* The ENGINE's answer, not the stored one: a refused value reads 0 here. */
    int autoswitch = 0;
    s.autoswitch = (preedit_ && hunmin_buffered_preedit_get_option(preedit_, "autoswitch", &autoswitch)) ? autoswitch : 0;
    s.composition = composition_;
    s.itemSink = langbar_ ? langbar_->Sink() : nullptr;
    s.toggleKeys = toggleKeys_;
    s.lastSpecial = lastSpecial_;
    s.hangulId = hangulId_;
    s.latinId = latinId_;
    return s;
}

void CTextService::UpdateConversionCompartment() {
    /* The compartment the language bar reads to draw its 中/英 badge
     * (GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION,
     * TF_CONVERSIONMODE_NATIVE - measured: the state the legacy bar
     * and the tray use). Setting it on every mode boundary is how a
     * TIP's own mode is reflected by the system surfaces. */
    if (!threadMgr_) {
        return;
    }
    ITfCompartmentMgr *cm = nullptr;
    if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, (void **)&cm)) && cm) {
        ITfCompartment *c = nullptr;
        if (SUCCEEDED(cm->GetCompartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &c)) && c) {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = hangulMode_ ? (LONG)TF_CONVERSIONMODE_NATIVE : 0L;
            c->SetValue(0, &v);
            VariantClear(&v);
            c->Release();
        } else {
            hunmin_logger.log(" conversion compartment GONE\n");
        }
        cm->Release();
    }
}

/* Issue #71 bridge, defined in the TU that owns CTextService:
 * settingsprovider.cpp (ITfFnConfigure::Show) hands the LIVE service back
 * through a plain void* because the two TUs' headers deliberately do not
 * entangle. */
void hunmin_tsf_apply_config_store(void *svc) {
    if (!svc)
        return;
    static_cast<CTextService *>(svc)->ApplyConfigStore();
}
