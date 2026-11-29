/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * inputscope.cpp - read the editor's InputScope from a TSF context.
 *
 * GUID_PROP_INPUTSCOPE is a context property with the same GetProperty
 * pipeline displayattr.cpp uses for GUID_PROP_ATTRIBUTE. GetValue is only
 * legal inside an edit session, so the read is one synchronous READ session
 * on the selection range; the value is a VT_UNKNOWN carrying ITfInputScope.
 * Nothing here composes, judges or changes the document.
 */
#include <initguid.h> /* instantiate GUID_PROP_INPUTSCOPE / IID_ITfInputScope once per binary */
#include "inputscope.h"

#include <windows.h>

namespace {

class InputScopeReadSession : public ITfEditSession {
public:
    InputScopeReadSession(ITfContext *ctx, hunmin_editor_hint *out) : ref_(1), ctx_(ctx), out_(out) {}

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
        *out_ = HUNMIN_EDITOR_HINT_DEFAULT;
        ITfProperty *prop = nullptr;
        if (FAILED(ctx_->GetProperty(GUID_PROP_INPUTSCOPE, &prop)) || !prop)
            return S_OK; /* an app that sets no scope keeps today's behaviour */
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (SUCCEEDED(ctx_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) && fetched == 1 && sel.range) {
            VARIANT value;
            VariantInit(&value);
            if (SUCCEEDED(prop->GetValue(ec, sel.range, &value))) {
                if (value.vt == VT_UNKNOWN && value.punkVal) {
                    ITfInputScope *scope = nullptr;
                    if (SUCCEEDED(value.punkVal->QueryInterface(IID_ITfInputScope, reinterpret_cast<void **>(&scope))) && scope) {
                        InputScope *scopes = nullptr;
                        UINT count = 0;
                        if (SUCCEEDED(scope->GetInputScopes(&scopes, &count))) {
                            *out_ = hunmin_tsf_editor_hint_from_scopes(scopes, count);
                            if (scopes)
                                CoTaskMemFree(scopes);
                        }
                        scope->Release();
                    }
                }
            }
            VariantClear(&value);
            sel.range->Release();
        }
        prop->Release();
        return S_OK;
    }

private:
    LONG ref_;
    ITfContext *ctx_;
    hunmin_editor_hint *out_;
};

} // namespace

hunmin_editor_hint hunmin_tsf_editor_hint_from_scopes(const InputScope *scopes, UINT count) {
    if (!scopes || count == 0)
        return HUNMIN_EDITOR_HINT_DEFAULT;
    /* A field may list several scopes (SetInputScopes). A secure one wins
     * whichever position it occupies; among the rest the first specific
     * scope describes the field. */
    hunmin_editor_hint hint = HUNMIN_EDITOR_HINT_TEXT;
    for (UINT i = 0; i < count; ++i) {
        switch (scopes[i]) {
        case IS_PASSWORD:
        case IS_NUMERIC_PASSWORD:
        case IS_NUMERIC_PIN:
        case IS_ALPHANUMERIC_PIN:
        case IS_ALPHANUMERIC_PIN_SET:
            return HUNMIN_EDITOR_HINT_PASSWORD;
        case IS_PRIVATE:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_PRIVATE;
            break;
        case IS_URL:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_URL;
            break;
        case IS_EMAIL_USERNAME:
        case IS_EMAIL_SMTPEMAILADDRESS:
        case IS_EMAILNAME_OR_ADDRESS:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_EMAIL;
            break;
        case IS_DIGITS:
        case IS_NUMBER:
        case IS_NUMBER_FULLWIDTH:
        case IS_CURRENCY_AMOUNT:
        case IS_CURRENCY_AMOUNTANDSYMBOL:
        case IS_CURRENCY_CHINESE:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_NUMERIC;
            break;
        case IS_TELEPHONE_FULLTELEPHONENUMBER:
        case IS_TELEPHONE_COUNTRYCODE:
        case IS_TELEPHONE_AREACODE:
        case IS_TELEPHONE_LOCALNUMBER:
        case IS_NAME_OR_PHONENUMBER:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_PHONE;
            break;
        case IS_DATE_FULLDATE:
        case IS_DATE_MONTH:
        case IS_DATE_DAY:
        case IS_DATE_YEAR:
        case IS_DATE_MONTHNAME:
        case IS_DATE_DAYNAME:
        case IS_TIME_FULLTIME:
        case IS_TIME_HOUR:
        case IS_TIME_MINORSEC:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_DATETIME;
            break;
        case IS_SEARCH:
        case IS_SEARCH_INCREMENTAL:
            if (hint == HUNMIN_EDITOR_HINT_TEXT)
                hint = HUNMIN_EDITOR_HINT_SEARCH;
            break;
        default:
            break;
        }
    }
    return hint;
}

hunmin_editor_hint hunmin_tsf_editor_hint_from_context(ITfContext *ctx) {
    if (!ctx)
        return HUNMIN_EDITOR_HINT_DEFAULT;
    hunmin_editor_hint hint = HUNMIN_EDITOR_HINT_DEFAULT;
    InputScopeReadSession *session = new InputScopeReadSession(ctx, &hint);
    HRESULT hr = S_OK;
    ctx->RequestEditSession(0, session, TF_ES_SYNC | TF_ES_READ, &hr);
    session->Release();
    return SUCCEEDED(hr) ? hint : HUNMIN_EDITOR_HINT_DEFAULT;
}
