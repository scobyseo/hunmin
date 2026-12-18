/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hoststate.h - the issue #412 host-document state read for the debug log.
 *
 * One read-only edit-session helper answers the document length, the
 * selection range and the live composition range as offsets. Offsets are
 * obtained through the platform's ITfRangeACP::GetExtent (the TSF
 * range-to-offset interface); this is the single conversion used by every
 * host-state log line. Nothing here changes composition, selection or the
 * document, and every entry point returns before requesting an edit session
 * while the debug-log switch is off.
 */
#ifndef HUNMIN_TSF_HOSTSTATE_H_
#define HUNMIN_TSF_HOSTSTATE_H_

#include "log.h"

#include <cstddef>
#include <msctf.h>
#include <windows.h>

struct HunminHostState {
    long doclen = -1;
    long selStart = -1;
    long selEnd = -1;
    long compStart = -1;
    long compEnd = -1;
};

inline bool HunminRangeExtent(ITfRange *range, long *start, long *end) {
    if (!range)
        return false;
    ITfRangeACP *acp = nullptr;
    if (FAILED(range->QueryInterface(IID_ITfRangeACP, reinterpret_cast<void **>(&acp))) || !acp)
        return false;
    LONG anchor = 0;
    LONG cch = 0;
    const HRESULT hr = acp->GetExtent(&anchor, &cch);
    acp->Release();
    if (FAILED(hr))
        return false;
    if (cch < 0)
        cch = 0;
    if (start)
        *start = (long)anchor;
    if (end)
        *end = (long)(anchor + cch);
    return true;
}

inline long HunminContextDocLen(ITfContext *ctx, TfEditCookie ec) {
    if (!ctx)
        return -1;
    ITfRange *end = nullptr;
    long doclen = -1;
    if (SUCCEEDED(ctx->GetEnd(ec, &end)) && end) {
        long start = -1;
        long stop = -1;
        if (HunminRangeExtent(end, &start, &stop))
            doclen = stop;
        end->Release();
    }
    return doclen;
}

inline HunminHostState ReadHostState(ITfContext *ctx, TfEditCookie ec, ITfComposition *composition) {
    HunminHostState state;
    if (!ctx)
        return state;
    state.doclen = HunminContextDocLen(ctx, ec);
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    if (SUCCEEDED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) && fetched == 1 && sel.range) {
        long start = -1;
        long stop = -1;
        if (HunminRangeExtent(sel.range, &start, &stop)) {
            state.selStart = start;
            state.selEnd = stop;
        }
        sel.range->Release();
    }
    if (composition) {
        ITfRange *compRange = nullptr;
        if (SUCCEEDED(composition->GetRange(&compRange)) && compRange) {
            long start = -1;
            long stop = -1;
            if (HunminRangeExtent(compRange, &start, &stop)) {
                state.compStart = start;
                state.compEnd = stop;
            }
            compRange->Release();
        }
    }
    return state;
}

inline void LogHostStateInSession(ITfContext *ctx, TfEditCookie ec, ITfComposition *composition, const char *tag, const char *phase,
                                  size_t textlen) {
    if (!hunmin_logger.Enabled())
        return;
    const HunminHostState state = ReadHostState(ctx, ec, composition);
    hunmin_logger.log("%s pid=%lu doclen=%ld sel=[%ld,%ld) comp=[%ld,%ld) textlen=%zu phase=%s\n", tag,
                      (unsigned long)GetCurrentProcessId(), state.doclen, state.selStart, state.selEnd, state.compStart, state.compEnd, textlen,
                      phase);
}

class HostStateLogSession : public ITfEditSession {
public:
    HostStateLogSession(ITfContext *ctx, ITfComposition *composition, const char *tag, const char *phase, size_t textlen)
        : ref_(1), ctx_(ctx), composition_(composition), tag_(tag), phase_(phase), textlen_(textlen) {
        if (ctx_)
            ctx_->AddRef();
        if (composition_)
            composition_->AddRef();
    }
    STDMETHOD(QueryInterface)(REFIID riid, void **ppv) override {
        if (!ppv)
            return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppv = static_cast<ITfEditSession *>(this);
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
    STDMETHOD(DoEditSession)(TfEditCookie ec) override {
        LogHostStateInSession(ctx_, ec, composition_, tag_, phase_, textlen_);
        return S_OK;
    }

private:
    ~HostStateLogSession() {
        if (composition_)
            composition_->Release();
        if (ctx_)
            ctx_->Release();
    }
    LONG ref_;
    ITfContext *ctx_;
    ITfComposition *composition_;
    const char *tag_;
    const char *phase_;
    size_t textlen_;
};

inline void LogHostState(ITfContext *ctx, TfClientId clientId, ITfComposition *composition, const char *tag, const char *phase, size_t textlen) {
    if (!ctx || !hunmin_logger.Enabled())
        return;
    HostStateLogSession *session = new HostStateLogSession(ctx, composition, tag, phase, textlen);
    HRESULT hr = S_OK;
    ctx->RequestEditSession(clientId, session, TF_ES_SYNC | TF_ES_READ, &hr);
    session->Release();
}

#endif /* HUNMIN_TSF_HOSTSTATE_H_ */
