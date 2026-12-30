/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * keydispatch.cpp - the key path: the test/down/up handlers, the passage
 * and modifier predicates, the mode toggle, the candidate-key routing and
 * the engine feed, relocated from tsf.cpp unchanged. These are member
 * definitions of CTextService (declared in tsf.h); the shell keeps the
 * lifecycle and document callbacks.
 */
#include "tsf.h"
#include "configchannel.h"
#include "../../common/config/hunmin_config.h"

#include "delivery.h" /* HUNMIN_TSF_DELIVERY_INTERIM */
#include "hoststate.h" /* issue #412 host-document state logging */
#include "inputscope.h" /* GUID_PROP_INPUTSCOPE -> the shared EditorHint */
#include "utf.h" /* HunminUtf8ToWide: the layer speaks UTF-8 */

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#ifdef HUNMIN_SUGGESTION_RECORD
extern "C" {
#include "../../common/session/hunmin_session.h"
#include "../../common/suggestion/suggestion.h"
#include "../../common/suggestion/suggestion_hook.h"
}
#endif

#ifdef HUNMIN_TRACE
/* The sink is its own TU (trace.h/trace.cpp): the VALUES are decided there,
 * the BYTES in frontends/common/trace/trace_dialect.c, and the sink is
 * compiled and asserted by the `tsf-trace-writer` target even when the TIP is
 * not built with -DHUNMIN_TRACE -- it used to be compiled by nothing at all
 * (#374). */
#include "trace.h"
#endif /* HUNMIN_TRACE */

#ifdef HUNMIN_TRACE
/* One trace line. `mode` is the layer's language AFTER the key (a judgement's
 * switch included), and this is the ONE place the TIP reads it (#374). */
void CTextService::TraceKey(const hunmin_key_event &ev, const char *commit, const char *preedit, bool consumed) {
    hunmin_tsf_trace_mode(preedit_ ? hunmin_buffered_preedit_language(preedit_) : -1);
    hunmin_tsf_trace_event(&ev, commit, preedit, consumed ? 1 : 0);
}
#endif

/* Issue #420: a key is composable only when its context is the top context of
 * the document that currently has keyboard focus and the keystroke sink has
 * not lost focus. The recorded 2026-12-19 run shows TM-OnSetFocus moving
 * between two document managers while keys for the other context were still
 * consumed without a write; checking the focused document's top context against
 * the key's context is the narrowest signal that covers it. A null GetFocus
 * result also means no edit context has focus. A thread manager that cannot
 * answer leaves the pre-existing path (compatibility with hosts/mocks that
 * predate this rule). */
bool CTextService::HasEditContextFocus(ITfContext *pic) {
    if (!keyFocus_ || !pic)
        return false;
    if (!threadMgr_)
        return true;
    ITfDocumentMgr *focus = nullptr;
    const HRESULT hr = threadMgr_->GetFocus(&focus);
    if (FAILED(hr))
        return true;
    if (!focus)
        return false;
    ITfContext *top = nullptr;
    bool same = false;
    if (SUCCEEDED(focus->GetTop(&top)) && top)
        same = (top == pic);
    if (top)
        top->Release();
    focus->Release();
    return same;
}

/* Issue #512: the posted delivery path asks the shell whether its last key
 * context still has keyboard focus before a timer/FlushPending writes. */
bool CTextService::DeliveryHasFocus() { return HasEditContextFocus(lastCtx_); }

/* FE23: a null focused document (window switch) or a keystroke-focus loss on
 * the same context is temporary and preserves the editor's work; a non-null
 * focus on another context/document is not. */
bool CTextService::DeliveryFocusIsTemporaryLoss() {
    if (!threadMgr_)
        return !keyFocus_;
    ITfDocumentMgr *focus = nullptr;
    const HRESULT hr = threadMgr_->GetFocus(&focus);
    if (FAILED(hr))
        return !keyFocus_;
    if (!focus)
        return true;
    ITfContext *top = nullptr;
    bool sameCtx = false;
    if (SUCCEEDED(focus->GetTop(&top)) && top && lastCtx_)
        sameCtx = (top == lastCtx_);
    if (top)
        top->Release();
    focus->Release();
    if (!sameCtx)
        return false;
    return !keyFocus_;
}

void CTextService::OnDeliveryFocusLost() {
    /* A non-null focus on another context/document was observed without an
     * OnSetFocus callback: switch to that document's state (parking the old
     * document) so no pending write reaches the new one. If there is no
     * focused context, fall back to the explicit discard cleanup. */
    if (threadMgr_) {
        ITfDocumentMgr *focus = nullptr;
        if (SUCCEEDED(threadMgr_->GetFocus(&focus)) && focus) {
            ITfContext *pic = nullptr;
            if (SUCCEEDED(focus->GetTop(&pic)) && pic) {
                ApplyContextChange(pic);
                pic->Release();
            }
            focus->Release();
            return;
        }
        if (focus)
            focus->Release();
    }
    DiscardInFlightWord();
}

void CTextService::DiscardInFlightWord() {
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    /* Issue #512 / FE24: cancel every pending interim operation (posted
     * write/boundary drains, candidate drain, replacement/dead-copy text,
     * span and cached control) before it can write stale text into the old
     * or a new document after focus loss; the candidate-drain refusal
     * callback settles a selected round UNKNOWN preserving sd. */
    if (delivery_)
        delivery_->DiscardPendingState();
    /* FE24/FE25: settle pending suggestion rounds explicitly UNKNOWN (preserve
     * sd) and hide the suggestion BEFORE ending the composition and resetting
     * the layer, so no stale choice survives. */
    if (cand_) {
        cand_->SettlePendingUnknown();
        cand_->Close();
    }
    ITfContext *ctx = compCtx_ ? compCtx_ : lastCtx_;
    if (composition_ && ctx)
        CompositionEnd(ctx, L"");
    hostFusedCopy_.clear();
    hostInsertPending_ = false;
    compText_.clear();
    ComposeReset();
}

#ifdef HUNMIN_TRACE
/* The character the TIP hands to the host for an English-passthrough key
 * (#412, ruling 2026-12-19): shifted or unshifted US-QWERTY of the base value
 * VkToBase produced. Control/Alt chords and non-printing keys have none. */
static const char *EnglishPassthroughChar(uint32_t base, unsigned int mods, char *buf, size_t cap) {
    if (buf && cap)
        buf[0] = '\0';
    if (mods & (HUNMIN_TSF_KEYMOD_CTRL | HUNMIN_TSF_KEYMOD_ALT))
        return "";
    const bool shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) != 0;
    if (base >= 'a' && base <= 'z') {
        if (!buf || cap < 2)
            return "";
        buf[0] = (char)(shift ? base - 'a' + 'A' : base);
        buf[1] = '\0';
        return buf;
    }
    if (base >= '0' && base <= '9') {
        static const char *kShiftedDigits[] = {")", "!", "@", "#", "$", "%", "^", "&", "*", "("};
        if (shift)
            return kShiftedDigits[base - '0'];
        if (!buf || cap < 2)
            return "";
        buf[0] = (char)base;
        buf[1] = '\0';
        return buf;
    }
    if (base == ' ')
        return " ";
    if (shift) {
        switch (base) {
        case ';': return ":";
        case '\'': return "\"";
        case ',': return "<";
        case '.': return ">";
        case '/': return "?";
        case '`': return "~";
        case '[': return "{";
        case '\\': return "|";
        case ']': return "}";
        case '-': return "_";
        case '=': return "+";
        default: break;
        }
    }
    if (base >= 0x21 && base <= 0x7E && buf && cap >= 2) {
        buf[0] = (char)base;
        buf[1] = '\0';
        return buf;
    }
    return "";
}
#endif /* HUNMIN_TRACE */

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyBeginTestKey();
#endif
    const HRESULT hr = OnTestKeyDownImpl(pic, wParam, lParam, pfEat);
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyEndTestKey(wParam, pfEat ? *pfEat : FALSE);
#endif
    return hr;
}

STDMETHODIMP CTextService::OnTestKeyDownImpl(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
    (void)lParam;
    /* FE23: without a focused edit context the key belongs to the app
     * unchanged - pass through before any state mutation (candidate undo,
     * pending writes, mixed polling, layer feed or claim). */
    if (!HasEditContextFocus(pic)) {
        if (pfEat)
            *pfEat = FALSE;
        hunmin_logger.log(" no edit-context focus -> pass\n");
        return S_OK;
    }
    /* A key in another document must not consult notes recorded against the
     * previous one - the down phase repeats this in TrackKeyContext, and the
     * test phase reaches the boundary path (space, Enter) first. */
    SettleOldDocumentNotes(pic);
    RefreshHostClass();
    if (cand_)
        cand_->ResumeFromInactive();
    /* Backspace before a queued selected candidate settles: the selection is
     * undone (backspace-undone, local judgement discarded, no mode switch). */
    if (wParam == VK_BACK && cand_ && cand_->HasQueuedSelectedCandidate()) {
        if (delivery_)
            delivery_->DropPendingCandidateDrain();
        cand_->SettleQueuedSelectionBackspaceUndone();
    }
    /* The previous key's deferred doc write runs before this key is
     * classified - a keystroke storm must not reorder the doc writes
     * behind the engine state. */
    FlushPendingDocWrites();
    /* A new classification invalidates the previous test-phase feed (the
     * host may not have called OnKeyDown for it). */
    testDeclinedKey_ = 0;
    if (wParam == VK_BACK)
        LogHostState(pic, clientId_, composition_, "bs-state", "test", 0);
    /* Editor hint (#344): a secure field is raw input in BOTH phases. The
     * host never calls down after a test-phase claim here, so the decision
     * and the purge must be identical in the two handlers. */
    if (HintBypass(pic)) {
        if (pfEat)
            *pfEat = FALSE;
        return S_OK;
    }
    /* Shared predicate with OnKeyDown (the registration-work rule: test
     * and down are one decision). The configured set always contains the
     * bare Han/Eng key, so the physical key stays interested in both
     * modes. CapsLock is NOT here any more: it is no longer the mode
     * toggle (maintainer instruction: the Han/Eng key is the default),
     * and in Korean input mode it is ignored outright (the engine's
     * case-encoding convention). */
    BOOL eat = FALSE;
    if (IsLanguageKeyVk(wParam))
        /* The compound press and the plain toggle are answered by the same
         * predicate the down uses (LanguageKeyEaten asks the engine's peek), so
         * a refused chord passes in both phases instead of being lost. */
        eat = LanguageKeyEaten(wParam);
    else if (IsModeToggle(wParam))
        eat = TRUE;
    else if (cand_->Active() && cand_->EatsListKey((unsigned long)wParam))
        /* While the candidate window is open its keys are ours, on the
         * same shared-predicate rule the toggle uses (test and down are
         * one decision). */
        eat = TRUE;
    else if (hunmin_tsf_keybindings_match(&hanjaCombo_, 1, (unsigned)wParam, hunmin_tsf_keymods_from_state())) {
        /* Mirror the down decision exactly (no look-ahead lie): the
         * window opens when the buffered word has candidates - the
         * whole-word lookup, or issue #100's last-syllable fallback
         * when the whole word yields 0 - and in the zero-and-zero case
         * the key belongs to the client. With no composition the client's
         * selected Hanja is looked up in reverse (FE22). The suggest lookup
         * is a read of tables already in memory (plus a read-only selection
         * read where the platform has one). */
        /* An open window answers the toggle without a lookup: a live
         * conversion must not be reset by the test phase before the down
         * phase cancels it (issue #303). */
        /* Hanja hit while a suggestion is visible: close and settle the
         * suggestion dismissed (typed word unchanged) before the lookup. On a
         * Hanja miss the suggestion stays closed/settled, no suspend is left,
         * and the key passes uneaten (zero-candidate rule). */
        if (cand_->SuggestActive())
            cand_->DismissForHanja(pic);
        bool fallback = false, reverse = false;
        eat = cand_->Active() || cand_->ListCount(pic, &fallback, &reverse) > 0 ? TRUE : FALSE;
    } else if (preedit_ && cand_->SuggestActive() && ClassifyFe24Key(wParam, true) == HUNMIN_KEY_CANDIDATE_SELECT) {
        /* FE24 configured selection key while the FE24 list is current. */
        eat = TRUE;
    } else if (preedit_ && cand_->SuggestActive() && ClassifyFe24Key(wParam, true) == HUNMIN_KEY_CANDIDATE) {
        /* FE24 owns the surface and the classifier answered CANDIDATE for a
         * navigation/list key: TSF does not consume it; close/settle the
         * suggestion and obey the reclassified (candidates_open=0) answer. */
        std::string fw;
        const bool have = CaptureTypedWordPrecomposed(&fw);
        cand_->CloseSuggestionBeforeReclassify(fw, have);
        if (IsKeyOfPassage(wParam))
            BoundaryFlush(pic);
        eat = FALSE;
    } else if (!hangulMode_ && !AutoswitchOn())
        /* The English passthrough (ruled 2026-11-02: with autoswitch ON the
         * engine keeps the keys so ReqMode8's MODES-symmetric-rule line can answer Hangul). Both key
         * phases answer the same way, or the host loses a key the down phase
         * would have claimed. */
        eat = FALSE;
    else if (hunmin_tsf_keymods_from_state() & (HUNMIN_TSF_KEYMOD_CTRL | HUNMIN_TSF_KEYMOD_ALT)) {
        /* Mirror of the down-side chord rule: a Ctrl/Alt chord belongs
         * to the app (Ctrl+A is not composition input) - test phase
         * answers the same uneaten the down phase will act on. The gate is
         * mode-free: the English-passthrough branch above already returned
         * when the engine owns no keys, and with the switch ON the engine
         * owns Latin keys too, so a chord past the toggle must pass there
         * as well. Gating it to Hangul mode was the measured defect of
         * issue #222: in Latin mode with the switch on, Ctrl+Z test-eaten
         * (the letter branch below) while the down phase passed it. */
        eat = FALSE;
    } else if (wParam >= 'A' && wParam <= 'Z') {
        eat = TRUE;
    } else if (IsKeyOfPassage(wParam)) {
        /* A key of passage (#95 contract, issue #273): the app owns the
         * space, paragraph break, or caret/navigation effect. MEASURED on
         * default-sink hosts (msftedit): with eat=FALSE the host may NEVER
         * call OnKeyDown for the key, so the test phase is the TIP's only
         * sight of it and the boundary drain must run HERE. The
         * span/composition bookkeeping is position-based, so the drain is
         * order-independent against the app's own insertion, and a host
         * that DOES call the down re-runs the flush on the already-empty
         * buffer (a no-op). Enter and the navigation keys are the same
         * policy as space: finish the composition first, then hand the key
         * to the client. (Candidate list keys are claimed above; backspace
         * keeps its own consume logic below.) */
        BoundaryFlush(pic);
        eat = FALSE;
    } else if (wParam == VK_BACK) {
        /* Against in-flight text the engine consumes the key (the jamo
         * deletes). At an EMPTY in-flight the engine declines - and on
         * the interim path the key must then PASS, so the app deletes
         * the committed char (measured: eaten = the backspace does
         * nothing at all); the span bookkeeping self-heals at the next
         * write (the fresh-span anchor re-reads the live caret). The
         * native path keeps the key: its declined branch is the
         * #98-verified composition-close shape. */
        /* #509: the shared peek/decision agrees with process_key for both a
         * snapshot pop and the fallback/decline cases instead of testing
         * display emptiness. */
        eat = (preedit_ && hunmin_buffered_preedit_peek_key(preedit_, 0x08, 0)) ? TRUE : FALSE;
        if (!eat)
            LogHostState(pic, clientId_, composition_, "bs-state", "test-declined-pass", 0);
    } else if (preedit_ && (hangulMode_ || AutoswitchOn()) && !IsKeyOfPassage(wParam) && VkToBase(wParam) != 0 && !IsModifierVk(wParam)) {
        /* EVERY feedable key is interested in hangul mode, the OEM
         * punctuation class included. Sin3-p2's jamo live on this row
         * (; ' /;  measured 2026-10-21).
         *
         * The answer must be the ENGINE's answer, not "every feedable key
         * is ours": a classic default-sink host suppresses insertion after
         * a TRUE test claim and does not call OnKeyDown for a key the
         * down phase would decline, so claiming an unconsumed digit loses
         * it (the interim `dkssud1` defect). Peek on a copy of the engine
         * state: consumed -> claim, down feeds as before; declined -> feed
         * the real engine HERE (the decline itself commits the in-flight
         * syllable), drain the word ahead of the host's own insertion, and
         * pass. testDeclinedKey_ makes a down call a no-op so the key is
         * never fed twice. */
        const unsigned int mods = hunmin_tsf_keymods_from_state();
        hunmin_buffered_preedit_set_option(preedit_, "caps", hunmin_tsf_capslock_from_state() ? 1 : 0);
        const uint32_t base = VkToBase(wParam);
        const uint32_t shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) ? 1u : 0u;
        const bool consumed = hunmin_buffered_preedit_peek_key(preedit_, base, shift);
        hunmin_logger.log(" test feed peek base=%u shift=%u consumed=%d\n", (unsigned)base, (unsigned)shift, (int)consumed);
        if (consumed) {
            eat = TRUE;
        } else {
            BOOL fed = FALSE;
            FeedEngineKey(pic, wParam, &fed);
            testDeclinedKey_ = wParam;
            eat = fed ? TRUE : FALSE;
        }
    }
    if (pfEat)
        *pfEat = eat;
    hunmin_logger.log("OnTestKeyDown w=%lu eat=%d mode=%d\n", (unsigned long)wParam, (int)eat, (int)hangulMode_);
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyDown(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyBeginDownKey();
#endif
    const HRESULT hr = OnKeyDownImpl(pic, wParam, lParam, pfEat);
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyEndDownKey();
#endif
    return hr;
}

STDMETHODIMP CTextService::OnKeyDownImpl(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
    /* FE23: no-focus keys pass through untouched before candidate undo, pending
     * writes, mixed polling or any layer/composition mutation. */
    if (!HasEditContextFocus(pic)) {
        if (pfEat)
            *pfEat = FALSE;
        hunmin_logger.log(" no edit-context focus -> pass\n");
        return S_OK;
    }
    TrackKeyContext(pic);
    RefreshHostClass();
    if (cand_)
        cand_->ResumeFromInactive();
    if (wParam == VK_BACK && cand_ && cand_->HasQueuedSelectedCandidate()) {
        if (delivery_)
            delivery_->DropPendingCandidateDrain();
        cand_->SettleQueuedSelectionBackspaceUndone();
    }
    /* Same entry flush as the test phase: whichever callback the host
     * reaches first settles the previous key's doc write. */
    FlushPendingDocWrites();
    if (HintBypass(pic)) {
        if (pfEat)
            *pfEat = FALSE;
        return S_OK;
    }
    hunmin_logger.log("OnKeyDown wParam=%lu layer=%p\n", (unsigned long)wParam, (void *)preedit_);
    if (pfEat)
        *pfEat = FALSE;
    if (testDeclinedKey_ == wParam) {
        /* OnTestKeyDown already fed this key and made the pass/claim
         * decision; the host is only now asking the down phase. */
        testDeclinedKey_ = 0;
        if (wParam == VK_BACK)
            LogHostState(pic, clientId_, composition_, "bs-state", "test-declined-pass", 0);
        hunmin_logger.log(" test-phase feed already settled -> pass\n");
        return S_OK;
    }
    if (!preedit_) {
        hunmin_logger.log(" ic null -> pass\n");
        return S_OK;
    }
    /* Each handler owns one key class and answers one question: is the
     * key ours (pfEat), and what state changes. The order IS the
     * precedence: the toggle, the mode passthrough, the candidate
     * window's own key, the open window's list keys, the keys of
     * passage, and finally the composition feed. */
    if (IsLanguageKeyVk(wParam)) {
        /* The ruled two-part meaning (SPEC-MODES §MODES-key-assignment, 2026-10-31): the bare
         * press (and any chord nothing is bound to) is the manual switch, a
         * chord with a function bound is that function. Which is which is the
         * engine's answer, not the adapter's. */
        ApplyLanguageKeyPress(pic, wParam, lParam, pfEat);
        return S_OK;
    }
    if (IsModeToggle(wParam)) {
        /* A configured chord that is NOT the language key (Shift+Space, Right
         * Alt): the plain toggle, exact-modifier matched as before. */
        ApplyModeToggle(pic, wParam, lParam, pfEat);
        return S_OK;
    }
    /* The candidate toggle comes before the English passthrough: the forward
     * lookup is still a Hangul-mode thing (it needs a composing buffer), but
     * FE22's reverse selection lookup needs no composition and works in either
     * mode where the platform can read the selection. With no buffer and no
     * selected Hanja ListCount is 0 and the key passes as before. */
    if (IsCandidateToggle(wParam)) {
        cand_->Toggle(pic, (unsigned long)wParam, pfEat);
        return S_OK;
    }
    /* FE21/FE24 precedence (design §2.2): while Hanja is active its
     * ListKey/EatsListKey routing precedes the shared classifier in BOTH
     * phases - Hanja digits/arrows/pages/Enter/Esc go to ListKey and are never
     * fed to the engine; candidate_select_key cannot fire while suspended. */
    if (cand_->Active() && cand_->ListKey(pic, (unsigned long)wParam, pfEat))
        return S_OK;
    /* FE24 shared classifier: HUNMIN_KEY_CANDIDATE_SELECT chooses row 0 (or the
     * clicked row); a stale choose (0) hides presentation without select/settle
     * and reclassifies with candidates_open=0. A FE24-only surface's navigation
     * key (CANDIDATE) closes/settles the suggestion and is reclassified too. */
    if (preedit_) {
        hunmin_key_action act = ClassifyFe24Key(wParam, cand_->SuggestActive() || cand_->Active());
        if (act == HUNMIN_KEY_CANDIDATE_SELECT && cand_->SuggestActive()) {
            /* Resolve the displayed target through the engine (digits 1/2,
             * configured key cursor row 0); closed/stale states return -1. */
            hunmin_key_event kev = MakeKeyEvent(wParam, true);
            int shownRank = -1;
            const int target = hunmin_buffered_preedit_candidate_select_target(
                preedit_, &kev, &shownRank);
            if (target == -2) {
                shownRank = 0; /* configured key: TSF cursor default row 0 */
            }
            if (target != -1 && shownRank >= 0 && cand_->ChooseSuggestion(pic, shownRank)) {
                if (pfEat)
                    *pfEat = TRUE;
                return S_OK;
            }
            /* stale choose: presentation hidden; obey reclassified answer. */
            act = ClassifyFe24Key(wParam, false);
        }
        if (act == HUNMIN_KEY_CANDIDATE && cand_->SuggestActive()) {
            std::string fw;
            const bool have = CaptureTypedWordPrecomposed(&fw);
            cand_->CloseSuggestionBeforeReclassify(fw, have);
            act = ClassifyFe24Key(wParam, false);
        }
        (void)act;
    }
    /* The English passthrough, ruled 2026-11-02: "autoswitch ON stops English
     * passthrough to support eng -> han support". With the switch on the engine
     * keeps seeing the keys in Latin mode too, so ReqMode8's MODES-symmetric-rule line can judge a word
     * typed there and answer Hangul. The delivered TEXT is unchanged either way
     * (the layer commits each Latin character as the host did, ReqMode5); what changes
     * is who delivers it. With the switch OFF this branch is exactly what
     * shipped, and the interim delivery keeps it too: that path cannot carry the
     * judgement (ruled 2026-11-02), so the feature is off there and the engine
     * is not given keys it cannot act on. */
    if (!hangulMode_ && !AutoswitchOn()) {
        /* The host writes this key into its own document. Remember that a
         * client insert is pending so the next composition can keep it if
         * the host hands it back as a selection (issue #350). A modifier
         * itself is not text; Ctrl+V is the paste gesture we can see. */
        const uint32_t base = VkToBase(wParam);
        const unsigned int mods = hunmin_tsf_keymods_from_state();
        const bool pasteGesture = (mods & HUNMIN_TSF_KEYMOD_CTRL) && wParam == 'V';
        if ((base >= 0x20 && base <= 0x7E) || pasteGesture) {
            hostInsertPending_ = true;
            LogHostState(pic, clientId_, composition_, "pass-state", "english", 0);
        }
#ifdef HUNMIN_TRACE
        /* One personal-key-log line per English-passthrough key (issue #412):
         * modifiers on their own and the Ctrl+V paste gesture get no line. */
        if (!(IsModifierVk(wParam) && wParam != VK_TAB) && !pasteGesture) {
            hunmin_key_event ev{};
            ev.base = base;
            ev.shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) ? 1u : 0u;
            ev.mods = (mods & (HUNMIN_TSF_KEYMOD_CTRL | HUNMIN_TSF_KEYMOD_ALT)) ? HUNMIN_MOD_CHORD : 0u;
            ev.id = HUNMIN_KEY_TEXT;
            char chbuf[2] = {0, 0};
            hunmin_tsf_trace_passthrough(&ev, EnglishPassthroughChar(base, mods, chbuf, sizeof chbuf));
        }
#endif
        return S_OK; // passthrough English
    }
    if (IsKeyOfPassage(wParam)) {
        DrainAndPass(pic, wParam, pfEat, "edit key");
        return S_OK;
    }
    if (wParam >= VK_F1 && wParam <= VK_F12) {
        DrainAndPass(pic, wParam, pfEat, "fkey");
        return S_OK;
    }
    FeedEngineKey(pic, wParam, pfEat);
    return S_OK;
}

/* The editor hint is read per key, not cached at focus: an application can
 * change its InputScope on the same document (a login form swapping a
 * password field for a plain one), and a stale cache would compose in a
 * field that asked not to be composed in. The read is a synchronous READ
 * edit session over GetProperty, not a document write. */
bool CTextService::HintBypass(ITfContext *pic) {
    editorHint_ = hunmin_tsf_editor_hint_from_context(pic);
    if (!hunmin_editor_hint_should_bypass_engine(editorHint_)) {
#ifdef HUNMIN_SUGGESTION_RECORD
        hunmin_suggestion_frontend_set_secure(0);
#endif
        return false;
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    /* FE24/FE25: a queued interim candidate drain must not land in a field
     * that just became secure; cancel it before the hook settles UNKNOWN. */
    if (delivery_)
        delivery_->CancelPendingCandidateDrain();
#ifdef HUNMIN_SUGGESTION_RECORD
    /* FE25 secure-field suppression (TSF password InputScopes, TSF19): the
     * hook settles pending rounds UNKNOWN (preserving sd) and suppresses
     * before TSF hides presentation. */
    hunmin_suggestion_frontend_set_secure(1);
#endif
    /* Hide/close the suggestion presentation WITHOUT re-settling or
     * overwriting the record the hook just settled. */
    if (cand_)
        cand_->HideSuggestionAfterExternalSettle();
    PurgeHintComposition(pic);
    hunmin_logger.log(" editor hint=%d -> pass through, no composition/judgement\n", (int)editorHint_);
    return true;
}

/* A bypass is NOT a boundary: the word is dropped, not delivered or judged.
 * The composition range is rewritten to empty and ended, so no preedit is
 * left fused into the document, and the layer forgets its in-flight state. */
void CTextService::PurgeHintComposition(ITfContext *pic) {
    if (cand_)
        cand_->Close();
    if (composition_)
        CompositionEnd(pic, L"");
    hostFusedCopy_.clear();
    hostInsertPending_ = false;
    compText_.clear();
    ComposeReset();
}

/* FE24/FE25 whole typed word snapshot: the NFD accessor copied with the
 * caller-owned copy API, then precomposed exactly once. True when the layer
 * could be read; *out may be empty (an observed empty word). */
bool CTextService::CaptureTypedWordPrecomposed(std::string *out) {
    out->clear();
    if (!preedit_)
        return false;
    const int need = hunmin_buffered_preedit_candidate_typed_word_copy(preedit_, nullptr, 0);
    if (need <= 0)
        return true;
    std::string buf((size_t)need, '\0');
    const int copied = hunmin_buffered_preedit_candidate_typed_word_copy(preedit_, &buf[0], (size_t)need);
    if (copied < 0)
        return false;
    buf.resize((size_t)copied);
    *out = HunminPrecompose(buf.c_str());
    return true;
}

/* FE23 + FE24/FE25: settle and transition the key/document context.
 *
 * A same-document view keeps the layer, context ring and fused-copy note,
 * closes/settles the suggestion, cancels the old view's pending delivery and
 * detaches the old composition preserving the context ring. A different
 * document manager parks the active document's complete DocState keyed by
 * manager (layer, candidate flow, composition, notes, mode and delivery state)
 * and gives the new document fresh isolated state or restores its parked one. */
void CTextService::ApplyContextChange(ITfContext *pic) {
    if (lastCtx_ == pic) {
        /* Focus returned to the same context/document: re-arm any interim
         * operation parked during the temporary focus loss. */
        if (delivery_)
            delivery_->ResumePending();
        return;
    }
    if (!lastCtx_) {
        if (!preedit_ || !cand_) {
            ITfDocumentMgr *doc = nullptr;
            if (pic)
                pic->GetDocumentMgr(&doc);
            CreateFreshDocState(pic, doc, hangulMode_);
            if (doc)
                doc->Release();
            return;
        }
        lastCtx_ = pic;
        if (lastCtx_)
            lastCtx_->AddRef();
        return;
    }
    ITfDocumentMgr *oldDoc = nullptr;
    ITfDocumentMgr *newDoc = nullptr;
    lastCtx_->GetDocumentMgr(&oldDoc);
    if (pic)
        pic->GetDocumentMgr(&newDoc);
    const bool sameDocument = oldDoc && newDoc && oldDoc == newDoc;
    if (!sameDocument) {
        /* FE23: a genuine document switch parks the active document's layer,
         * BackSpace snapshot history, candidate flow, composition and notes
         * under its document manager and gives the new document fresh/restored
         * state. Input in the new document never sees the old document's
         * state; returning restores it. */
        if (oldDoc)
            oldDoc->Release();
        if (newDoc)
            newDoc->Release();
        SwitchDocumentContext(pic);
        return;
    }
    if (oldDoc)
        oldDoc->Release();
    if (newDoc)
        newDoc->Release();

#ifdef HUNMIN_SUGGESTION_RECORD
    LatencyAbandonPending();
#endif
    /* Issue #512 / FE24: a same-document context/view transition invalidates
     * every pending interim operation for the old control so it cannot write
     * stale span text into a different view; the layer, context ring and
     * fused-copy note stay with the document (same-document branch below). */
    if (delivery_)
        delivery_->DiscardPendingState();
    std::string finalWord;
    const bool have = CaptureTypedWordPrecomposed(&finalWord);
    if (cand_)
        cand_->OnContextChange(finalWord, have && !finalWord.empty());
    hostInsertPending_ = false;
    /* another context of the same document: keep the ring and the
     * fused-copy note; detach the old composition if it belongs to the old
     * context without ComposeReset wiping the ring (FE23). */
    if (composition_ && compCtx_ && compCtx_ != pic)
        DetachCompositionPreservingContext();
    lastCtx_->Release();
    lastCtx_ = pic;
    if (lastCtx_)
        lastCtx_->AddRef();
}

void CTextService::SettleOldDocumentNotes(ITfContext *pic) { ApplyContextChange(pic); }

void CTextService::TrackKeyContext(ITfContext *pic) { ApplyContextChange(pic); }

bool CTextService::IsModeToggle(WPARAM wParam) {
    return hunmin_tsf_keybindings_match(toggleKeys_.data(), (int)toggleKeys_.size(), (unsigned)wParam, hunmin_tsf_keymods_from_state()) != FALSE;
}

bool CTextService::IsLanguageKeyVk(WPARAM wParam) {
    /* The VK of a configured language key, whatever modifiers are held: the
     * binding match above is EXACT (a bare binding does not fire under a
     * modifier, and that rule is what keeps Shift+Space distinct), so the
     * compound press -- the same physical key with a chord modifier -- is
     * recognised here and settled by the engine's table. Without this the
     * chord never reached the layer at all (measured: Ctrl+한/영 fell through
     * to the composition feed). */
    for (const HunminKeyCombo &c : toggleKeys_)
        /* Only a BARE entry names the language key. A configured chord such as
         * Shift+Space is a language-key ALIAS, not the physical key: its key is
         * Space, and treating Space as the language key would make the compound
         * press eat an ordinary space (measured). */
        if (c.vk == (unsigned int)wParam && c.mods == 0)
            return true;
    return false;
}

void CTextService::ApplyModeToggle(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
    if (pfEat)
        *pfEat = TRUE;
    const bool repeat = (lParam & (1 << 30)) != 0;
    if (!repeat)
        ToggleModeCore(pic);
    hunmin_logger.log(" toggle key vk=%lu repeat=%d -> %s (%s)\n", (unsigned long)wParam, (int)repeat, hangulMode_ ? "hangul" : "english",
                      hangulMode_ ? hangulId_.c_str() : latinId_.c_str());
}

/* The Han/Eng key's two positions (SPEC-MODES §MODES-key-assignment, ruled 2026-10-31): the bare
 * press is the manual switch, a chord modifier held with it is the
 * special-function namespace. The engine holds the assignment -- which chord
 * carries which function -- so this translates the platform state into the
 * shared key event and lets the layer answer; a per-frontend table of modifiers
 * is exactly what ReqMode13 forbids.
 *
 * The event carries `language_key`, which is the flag the classifier reads
 * first: that is why a chord on the language key can never be mistaken for
 * composition input, and why Shift travels in its own field (Shift + 한/영 is a
 * special combination by ruling, while Shift + a character is still a row). */
hunmin_key_event CTextService::LanguageKeyEvent(WPARAM wParam) const {
    const unsigned int mods = hunmin_tsf_keymods_from_state();
    hunmin_key_event ev{};
    ev.base = VkToBase(wParam);
    ev.shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) ? 1u : 0u;
    if (mods & HUNMIN_TSF_KEYMOD_CTRL)
        ev.mods |= HUNMIN_MOD_CTRL;
    if (mods & HUNMIN_TSF_KEYMOD_ALT)
        ev.mods |= HUNMIN_MOD_ALT;
    ev.id = HUNMIN_KEY_TEXT;
    ev.language_key = 1;
    return ev;
}

/* The language key, in both of its positions (SPEC-MODES §MODES-key-assignment, ruled
 * 2026-10-31). The engine answers which one this press is: a chord with a
 * function bound is that function, everything else -- the bare press, and a
 * chord nothing is bound to -- is the manual switch, so no press of the key is
 * ever dead. A chord that IS a function is consumed: performed when a host can
 * service it, passed to the client when none can (the ruling's degradation for
 * a platform without the feature: "it can just refuse to service"). */
void CTextService::ApplyLanguageKeyPress(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
    const hunmin_key_event ev = LanguageKeyEvent(wParam);
    if (hunmin_buffered_preedit_classify(preedit_, &ev) != HUNMIN_KEY_LANGUAGE_CHORD) {
        /* The bare press, and a chord nothing is bound to: the plain toggle. */
        ApplyModeToggle(pic, wParam, lParam, pfEat);
        return;
    }
    const int fn = hunmin_buffered_preedit_special(preedit_, &ev);
    if (fn > 0) {
        /* The function performed. It is a boundary like any other action: what
         * was composing belongs to the text before it. A live conversion is
         * delivered first, keeping what is shown (FE21). */
        cand_->FinishConversion(pic);
        BoundaryFlush(pic);
        cand_->Close();
        if (pfEat)
            *pfEat = TRUE;
        hunmin_logger.log(" langchord vk=%lu fn=%s -> performed\n", (unsigned long)wParam, hunmin_special_name((hunmin_special_function)fn));
        return;
    }
    /* -1: bound, but nothing here can service it (no host, or the host refused).
     * The key passes and nothing is swallowed. */
    if (pfEat)
        *pfEat = FALSE;
    hunmin_logger.log(" langchord vk=%lu -> refused by this platform, key passes\n", (unsigned long)wParam);
}

/* The same answer for the platform's "test" phase. Test and down are ONE
 * decision: a host that is told "mine" in the test but then not given the key in
 * the down drops the press, so the test asks the engine's own peek rather than
 * guessing from the binding (measured defect class: `dkssud1`). */
bool CTextService::LanguageKeyEaten(WPARAM wParam) {
    const hunmin_key_event ev = LanguageKeyEvent(wParam);
    if (hunmin_buffered_preedit_classify(preedit_, &ev) != HUNMIN_KEY_LANGUAGE_CHORD)
        return true; /* the plain toggle: ours */
    return hunmin_buffered_preedit_special_peek(preedit_, &ev) > 0;
}

int CTextService::SpecialSupports(void *user, hunmin_special_function fn) {
    (void)user;
    /* What THIS platform can do, answered honestly per function: a refusal is a
     * legal, measured answer and the key passes instead of being swallowed.
     * Voice input has no Windows implementation in this frontend yet (Android
     * has a recogniser, TSF has none), so VOICE refuses here; the automatic
     * switch's dispatch is serviceable -- its data gate is the 0.3 feature
     * (2026-10-12 ruling), not this binding. */
    switch (fn) {
    case HUNMIN_SPECIAL_VOICE:
        return 0;
    case HUNMIN_SPECIAL_AUTOSWITCH:
        return 1;
    default:
        return 0;
    }
}

void CTextService::SpecialPerform(hunmin_special_function fn) {
    /* The engine resolved the gesture and this is the platform half. VOICE never
     * arrives (supports() refuses it). AUTOSWITCH flips the state the engine
     * owns -- the state itself is 0.3's data-gated feature (issue #2), so what
     * lands here today is the read-back, recorded, exactly as Android's service
     * does (`toggleAutoHangulEnglish`, "not yet implemented"). */
    lastSpecial_ = (int)fn;
    if (fn == HUNMIN_SPECIAL_AUTOSWITCH && preedit_) {
        int value = 0;
        if (hunmin_buffered_preedit_get_option(preedit_, "autoswitch", &value)) {
            autoswitch_ = value;
            /* #498/FE26: owner-initiated chord transition writes ONLY the
             * Autoswitch field under the serialized mutex/merge protocol,
             * bumps ConfigRevision last, and publishes the new HostState. */
            if (hunmin_tsf_config_save_owner_string(
                    HKEY_CURRENT_USER, HUNMIN_TSF_REGVAL_AUTOSWITCH,
                    value ? "1" : "0")) {
                config_.autoswitch = value;
                config_.configRevision = hunmin_tsf_config_revision(HKEY_CURRENT_USER);
                PublishHostState();
            }
        }
    }
    hunmin_logger.log(" special perform fn=%s\n", hunmin_special_name(fn));
}

bool CTextService::IsCandidateToggle(WPARAM wParam) {
    return hunmin_tsf_keybindings_match(&hanjaCombo_, 1, (unsigned)wParam, hunmin_tsf_keymods_from_state()) != FALSE;
}

bool CTextService::IsKeyOfPassage(WPARAM wParam) {
    switch (wParam) {
    case VK_SPACE:
    case VK_RETURN:
    case VK_LEFT:
    case VK_UP:
    case VK_RIGHT:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_INSERT:
    case VK_DELETE:
        return true;
    default:
        /* The function-key block (measured with the unbound-F9 case of
         * issue #67: VK_F1..VK_F12 = 0x70..0x7B falls into the
         * printable fallback below, so an unbound F-key composed its
         * VK-value as a layout character - F9(0x78) typed 'x' = ㅈ into
         * the composition the user was watching. Same defect class,
         * same keys-of-passage answer. */
        return wParam >= VK_F1 && wParam <= VK_F12;
    }
}

void CTextService::DrainAndPass(ITfContext *pic, WPARAM wParam, BOOL *pfEat, const char *tag) {
#ifdef HUNMIN_TRACE
    {
        hunmin_tsf_trace_reset(); /* one key = one line: no value survives */
        hunmin_key_event ev{};
        ev.base = VkToBase(wParam);
        ev.id = (wParam == VK_RETURN) ? HUNMIN_KEY_ENTER : HUNMIN_KEY_TEXT;
        TraceKey(ev, "", "", false);
    }
#endif
    BoundaryFlush(pic);
    if (pfEat)
        *pfEat = FALSE;
    hunmin_logger.log(" %s vk=%lu -> boundary + passthrough\n", tag, (unsigned long)wParam);
}

/* The VK -> base half, and only that half (issue #106): the physical
 * key's UNSHIFTED US-QWERTY character. The shift column the adapter
 * used to carry is the engine's own map (schema_loader.c BASE/SHIFTED), selected
 * in the engine by the Shift bit that travels beside the base
 * (DESIGN-FRONTEND.md Part B A3'). */
#ifdef HUNMIN_SUGGESTION_RECORD
static uint64_t LatSessionUs() { return hunmin_session_now_us(nullptr); }

void CTextService::LatencyBeginTestKey() {
    /* A previous key whose OnKeyDown never arrived leaves no pending line. */
    if (!latPendingDrain_)
        latPendingDrain_ = false;
    latInKey_ = true;
    latAwaitDown_ = false;
    latTestEmitted_ = false;
    latSkipEmit_ = false;
    latKeyStartUs_ = LatSessionUs();
    latKeyRefreshUs_ = 0;
    latKeyRecordUs_ = 0;
}

void CTextService::LatencyEndTestKey(WPARAM wParam, BOOL eat) {
    if (!latInKey_)
        return;
    /* A test-phase boundary (passage key) or declined-feed path completed the
     * key's work here; if the host also calls OnKeyDown, the once-per-key guard
     * (latTestEmitted_) stops a second line. */
    const bool handledHere = (testDeclinedKey_ == wParam && wParam != 0) ||
                             (IsKeyOfPassage(wParam) && !eat);
    if (handledHere) {
        const uint64_t now = LatSessionUs();
        LatencyEmit(now >= latKeyStartUs_ ? now - latKeyStartUs_ : 0, 0, 0);
        latTestEmitted_ = true;
        latAwaitDown_ = false;
        latInKey_ = false;
    } else {
        latAwaitDown_ = true;
        latInKey_ = false;
    }
}

void CTextService::LatencyBeginDownKey() {
    if (latTestEmitted_) {
        latSkipEmit_ = true;
        latTestEmitted_ = false;
        latInKey_ = false;
        return;
    }
    latSkipEmit_ = false;
    if (!latAwaitDown_) {
        latKeyStartUs_ = LatSessionUs();
        latKeyRefreshUs_ = 0;
        latKeyRecordUs_ = 0;
    }
    latAwaitDown_ = false;
    latInKey_ = true;
}

void CTextService::LatencyNoteDeliverySettled() {
    latKeyRefreshUs_ = cand_ ? cand_->LastRefreshUs() : 0;
    latKeyRecordUs_ = cand_ ? cand_->LastRecordUs() : 0;
    if (latPendingDrain_)
        LatencyCompleteAfterDrain();
}

void CTextService::LatencyCompleteAfterDrain() {
    if (!latPendingDrain_)
        return;
    latPendingDrain_ = false;
    const uint64_t now = LatSessionUs();
    const uint64_t handlerUs = latPendingHandlerEndUs_ >= latPendingStartUs_ ? latPendingHandlerEndUs_ - latPendingStartUs_ : 0;
    const uint64_t drainUs = now >= latPendingHandlerEndUs_ ? now - latPendingHandlerEndUs_ : 0;
    LatencyEmit(handlerUs, drainUs, 0);
    latKeyRefreshUs_ = 0;
    latKeyRecordUs_ = 0;
}

void CTextService::LatencyAbandonPending() {
    if (!latPendingDrain_)
        return;
    latPendingDrain_ = false;
    const uint64_t now = LatSessionUs();
    const uint64_t handlerUs = latPendingHandlerEndUs_ >= latPendingStartUs_ ? latPendingHandlerEndUs_ - latPendingStartUs_ : 0;
    const uint64_t drainUs = now >= latPendingHandlerEndUs_ ? now - latPendingHandlerEndUs_ : 0;
    LatencyEmit(handlerUs, drainUs, 1);
    latKeyRefreshUs_ = 0;
    latKeyRecordUs_ = 0;
}

void CTextService::LatencyEndDownKey() {
    if (latSkipEmit_) {
        latSkipEmit_ = false;
        latInKey_ = false;
        return;
    }
    if (!latInKey_)
        return;
    latInKey_ = false;
    const uint64_t now = LatSessionUs();
    const uint64_t handlerUs = now >= latKeyStartUs_ ? now - latKeyStartUs_ : 0;
    if (delivery_ && delivery_->OwnsDocumentText() && delivery_->HasPendingWrite()) {
        /* Interim: attribute take_word/refresh/popup/record work to this key
         * when its posted InterimWrite completes. */
        latPendingDrain_ = true;
        latPendingStartUs_ = latKeyStartUs_;
        latPendingHandlerEndUs_ = now;
        return;
    }
    LatencyEmit(handlerUs, 0, 0);
}

void CTextService::LatencyEmit(uint64_t handlerUs, uint64_t drainUs, int reason) {
    if (!hunmin_suggestion_frontend_enabled())
        return;
    char flag[8] = {0};
    if (!GetEnvironmentVariableA("HUNMIN_TSF_CANDIDATE_LAT", flag, sizeof flag) || strcmp(flag, "1") != 0)
        return;
    char dir[MAX_PATH] = {0};
    if (GetEnvironmentVariableA("HUNMIN_TSF_LOG_DIR", dir, sizeof dir) == 0 || dir[0] == '\0') {
        HMODULE mod = GetModuleHandleW(L"hunmin-tsf.dll");
        wchar_t wpath[MAX_PATH] = {0};
        if (mod && GetModuleFileNameW(mod, wpath, MAX_PATH)) {
            wchar_t *slash = wcsrchr(wpath, L'\\');
            if (slash)
                *slash = L'\0';
            WideCharToMultiByte(CP_UTF8, 0, wpath, -1, dir, (int)sizeof dir, nullptr, nullptr);
        } else {
            snprintf(dir, sizeof dir, ".");
        }
    }
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s/tsf-candidate-lat.log", dir);
    const long kCap = 1048576;
    const HunminTsfSnapshot snap = Snapshot();
    const bool shown = snap.suggestActive && snap.suggestShownCount > 0;
    const uint64_t totalUs = handlerUs + drainUs;
    char line[256];
    const int n = snprintf(line, sizeof line,
                           "t_us=%llu total_us=%llu handler_us=%llu drain_us=%llu refresh_us=%llu record_us=%llu mode=%s shown=%d reason=%d\n",
                           (unsigned long long)LatSessionUs(), (unsigned long long)totalUs, (unsigned long long)handlerUs,
                           (unsigned long long)drainUs, (unsigned long long)latKeyRefreshUs_,
                           (unsigned long long)latKeyRecordUs_, (delivery_ && delivery_->OwnsDocumentText()) ? "interim" : "native",
                           shown ? 1 : 0, reason);
    if (n <= 0 || n >= (int)sizeof line)
        return;
    FILE *f = fopen(path, "ab");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    if (size >= 0 && size < kCap) {
        if (size + n <= kCap) {
            fwrite(line, 1, (size_t)n, f);
        } else {
            /* one cap=1 marker, then stop. */
            static const char capLine[] = "cap=1\n";
            char tail[8] = {0};
            if (size >= 6) {
                fseek(f, -6, SEEK_END);
                if (fread(tail, 1, 6, f) == 6 && memcmp(tail, capLine, 6) == 0) {
                    fclose(f);
                    return;
                }
                fseek(f, 0, SEEK_END);
            }
            if (size + 6 <= kCap)
                fwrite(capLine, 1, 6, f);
        }
    }
    fclose(f);
}
#endif /* HUNMIN_SUGGESTION_RECORD */

hunmin_key_id CTextService::VkToKeyId(WPARAM wParam) {
    switch (wParam) {
    case VK_F1: return HUNMIN_KEY_F1;
    case VK_F2: return HUNMIN_KEY_F2;
    case VK_F3: return HUNMIN_KEY_F3;
    case VK_F4: return HUNMIN_KEY_F4;
    case VK_F5: return HUNMIN_KEY_F5;
    case VK_F6: return HUNMIN_KEY_F6;
    case VK_F7: return HUNMIN_KEY_F7;
    case VK_F8: return HUNMIN_KEY_F8;
    case VK_F9: return HUNMIN_KEY_F9;
    case VK_F10: return HUNMIN_KEY_F10;
    case VK_F11: return HUNMIN_KEY_F11;
    case VK_F12: return HUNMIN_KEY_F12;
    case VK_LEFT: return HUNMIN_KEY_LEFT;
    case VK_RIGHT: return HUNMIN_KEY_RIGHT;
    case VK_UP: return HUNMIN_KEY_UP;
    case VK_DOWN: return HUNMIN_KEY_DOWN;
    case VK_PRIOR: return HUNMIN_KEY_PAGE_UP;
    case VK_NEXT: return HUNMIN_KEY_PAGE_DOWN;
    case VK_RETURN: return HUNMIN_KEY_ENTER;
    case VK_ESCAPE: return HUNMIN_KEY_ESCAPE;
    default: return HUNMIN_KEY_TEXT;
    }
}

hunmin_key_event CTextService::MakeKeyEvent(WPARAM wParam, bool candidatesOpen) const {
    const unsigned int mods = hunmin_tsf_keymods_from_state();
    hunmin_key_event ev{};
    /* #308: named function keys carry id only and base=0 (VkToBase would
     * otherwise leak their 0x70..0x7B VK value as a character base). */
    ev.base = (wParam >= VK_F1 && wParam <= VK_F12) ? 0u : VkToBase(wParam);
    ev.shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) ? 1u : 0u;
    if (mods & HUNMIN_TSF_KEYMOD_CTRL)
        ev.mods |= HUNMIN_MOD_CTRL;
    if (mods & HUNMIN_TSF_KEYMOD_ALT)
        ev.mods |= HUNMIN_MOD_ALT;
    ev.id = VkToKeyId(wParam);
    ev.candidates_open = candidatesOpen ? 1 : 0;
    ev.language_key = 0;
    return ev;
}

hunmin_key_action CTextService::ClassifyFe24Key(WPARAM wParam, bool candidatesOpen) const {
    if (!preedit_)
        return HUNMIN_KEY_BOUNDARY_PASS;
    const hunmin_key_event ev = MakeKeyEvent(wParam, candidatesOpen);
    return hunmin_buffered_preedit_classify(preedit_, &ev);
}

uint32_t CTextService::VkToBase(WPARAM wParam) {
    if (wParam >= VK_F1 && wParam <= VK_F12)
        return 0; /* #308 named F keys carry base 0 */
    if (wParam >= 'A' && wParam <= 'Z')
        return (uint32_t)(wParam + 32); /* the lowercase half */
    if (wParam >= '0' && wParam <= '9')
        return (uint32_t)wParam;
    if (wParam == VK_SPACE)
        return ' ';
    if (wParam == VK_BACK)
        return 0x08;
    switch (wParam) {
    case VK_OEM_1:
        return ';';
    case VK_OEM_7:
        return '\'';
    case VK_OEM_COMMA:
        return ',';
    case VK_OEM_PERIOD:
        return '.';
    case VK_OEM_2:
        return '/';
    case VK_OEM_3:
        return '`';
    case VK_OEM_4:
        return '[';
    case VK_OEM_5:
        return '\\';
    case VK_OEM_6:
        return ']';
    case VK_OEM_MINUS:
        return '-';
    case VK_OEM_PLUS:
        return '=';
    default:
        if (wParam >= 0x20 && wParam <= 0x7E)
            return (uint32_t)wParam;
        return 0;
    }
}

/* Modifier keys are not text: never feed them to the engine (would
 * corrupt an in-flight syllable). CapsLock is no longer the mode toggle
 * (maintainer instruction: the Han/Eng key is the default), and in
 * Korean input mode the key is ignored outright: it passes through for
 * the OS to toggle, and the engine `caps` option it feeds is set per
 * key event beside the modifier snapshot (issue #112) - never into the
 * (base, shift) pair the engine resolves rows from. */
bool CTextService::IsModifierVk(WPARAM wParam) {
    switch (wParam) {
    case VK_SHIFT:
    case VK_CONTROL:
    case VK_MENU:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
    case VK_TAB:
        return true;
    default:
        return false;
    }
}

/* The composition feed: the engine decides consumed/declined. A chord
 * (Ctrl/Alt) is application input, not composition input - measured
 * defect 2026-10-18: the letter inside a Ctrl/Alt chord still fed the
 * composition, Ctrl+A typed the preedit's next syllable instead of
 * select-all. The chord commits through the SAME boundary flush a mode
 * toggle drives and passes uneaten; the mode itself is NOT flipped
 * (ruled out 2026-10-18, issue #101: "will not switch mode; transient
 * processing is enough" - docs/WINDOWS-TSF-BUFFERING.md and
 * wiki/decisions/2026-10-18-tsf-chord-transient-not-persistent.md).
 * A decline is a word boundary for the buffering adapter (issue #73):
 * the boundary drain runs and the key passes (pfEat stays FALSE) -
 * the fcitx/android "used=FALSE => passthrough" contract. */
void CTextService::FeedEngineKey(ITfContext *pic, WPARAM wParam, BOOL *pfEat) {
#ifdef HUNMIN_TRACE
    /* The first call of the key: clear the previous key's commit, preedit and
     * judgement so nothing can leak across the line boundary (#374). */
    hunmin_tsf_trace_reset();
#endif
    /* One snapshot of the modifier state for this event. The chord rule
     * below and the shift bit handed to the engine both read it, so the
     * decision and the bit can never disagree, and the harness's
     * key-state registration (keybinding.h) covers both with one
     * registered provider. */
    const unsigned int mods = hunmin_tsf_keymods_from_state();
    /* Ctrl+V in hangul mode is also the client's text, not a composition key
     * (issue #350's paste shape): the host inserts after this pass, so the note
     * is set AFTER the boundary this same key triggers (the non-feed branch
     * below clears it) - issue #401. */
    const bool clientPaste = ((mods & HUNMIN_TSF_KEYMOD_CTRL) != 0) && wParam == 'V';
    /* The engine caps option, fed per event beside the modifier snapshot
     * (issue #112, ruling "wire and make it common to all platform"):
     * one set per key event, 1 when the platform CapsLock is toggled on,
     * 0 when off - the shape fcitx5 has had all along (hunminadapter.cpp:327).
     * The option feeds the yethangul P variable only (hunmin.h:93); it
     * selects NO row - the Shift bit stays the only row transport
     * (the engine's case endpoint, hunmin_ic_process_key). */
    hunmin_buffered_preedit_set_option(preedit_, "caps", hunmin_tsf_capslock_from_state() ? 1 : 0);
    if (IsModifierVk(wParam)) {
#ifdef HUNMIN_TRACE
        {
            hunmin_key_event modEv{};
            modEv.base = static_cast<uint32_t>(wParam);
            modEv.id = HUNMIN_KEY_TEXT;
            TraceKey(modEv, "", "", false);
        }
#endif
        /* A bare modifier is not text and must not disturb the composition. */
        hunmin_logger.log(" modifier/pass key -> leave composition\n");
        return;
    }
    /* The key's MEANING is the layer's (issue #128, decision C): the adapter
     * maps the VK to (base, shift, mods) and the precedence -- chord, unmapped
     * -- is asserted once in tier A's engine-key-rule. The boundaries here used
     * to be two hand-written branches that had to agree with fcitx5's. */
    hunmin_key_event ev{};
    ev.base = VkToBase(wParam);
    ev.shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) ? 1u : 0u;
    ev.mods = (mods & (HUNMIN_TSF_KEYMOD_CTRL | HUNMIN_TSF_KEYMOD_ALT)) ? HUNMIN_MOD_CHORD : 0u;
    ev.id = HUNMIN_KEY_TEXT; /* a TSF key of passage never reaches this path */
    if (hunmin_buffered_preedit_classify(preedit_, &ev) != HUNMIN_KEY_FEED) {
#ifdef HUNMIN_TRACE
        TraceKey(ev, "", "", false);
#endif
        cand_->FinishConversion(pic);
        cand_->Close();
        BoundaryFlush(pic);
        if (clientPaste)
            hostInsertPending_ = true; /* the host pastes now, not before the boundary */
        if (pfEat)
            *pfEat = FALSE;
        hunmin_logger.log(" classifier: boundary -> commit + passthrough\n");
        return;
    }
    /* FE24/FE25: capture the whole typed word BEFORE process_key (a declined
     * key performs the boundary internally and clears the layer state). */
    std::string preKeyFinalWord;
    const bool preKeyFinalObserved = CaptureTypedWordPrecomposed(&preKeyFinalWord);
    hunmin_key_result out{};
    if (wParam == VK_BACK)
        LogHostState(pic, clientId_, composition_, "bs-state", "down-before", 0);
    const bool preKeyHangul = preedit_ &&
        hunmin_buffered_preedit_language(preedit_) == HUNMIN_LANGUAGE_HANGUL;
    const char *preKeyLayout = preedit_
        ? hunmin_buffered_preedit_layout_id(preedit_) : "";
    const bool consumed = hunmin_buffered_preedit_process_key(preedit_, ev.base, ev.shift, &out) != 0;
    if (consumed && ev.id == HUNMIN_KEY_TEXT && ev.base && preKeyHangul)
        NoteSuggestionLiveKey(ev.base, true, preKeyLayout);
    if (!consumed) {
        /* A key the engine declines is a boundary AND a pass-through: the layer
         * has already delivered the word in out.commit, which starts the
         * delivery exactly as the old BoundaryFlush did. It also ALREADY judged
         * that word (the decline is the boundary), so the judgement is taken
         * here and acted on -- a second delivery drain would ask the layer for a
         * word it no longer holds, and its boundary is what replaces the
         * judgement with -1 (issue #175: that is how the answer used to be
         * discarded before it was read). */
        /* Boundary order: capture final typed word -> hide/settle suggestion
         * dismissed/retyped -> deliver boundary word -> ApplyJudgement. */
        if (cand_)
            cand_->OnBoundaryBeforeDelivery(preKeyFinalWord, preKeyFinalObserved && !preKeyFinalWord.empty());
        size_t committedLen = 0;
        if (out.commit && *out.commit) {
            const std::wstring committed = HunminUtf8ToWidePrecomposed(out.commit);
            committedLen = committed.size();
            InsertText(pic, committed);
        }
        /* The engine judged the word it just delivered; the mode change is the
         * frontend's half (ruled 2026-11-01, #164). Asked after the delivery so
         * the text inserted above is the one the judgement was made on.
         *
         * The trace line comes AFTER it, so `judged` (taken in ApplyJudgement)
         * and `mode` (the layer's language after the switch) are the ones this
         * key produced -- the order IBus's key path already has. The strings
         * are copied first: ApplyJudgement makes engine calls, and out.commit /
         * out.preedit are borrowed until the next one. */
#ifdef HUNMIN_TRACE
        const std::string commitCopy = HunminPrecompose(out.commit);
        const std::string preeditCopy = HunminPrecompose(out.preedit);
#endif
        const std::string switched = ApplyJudgement(pic);
#ifdef HUNMIN_TRACE
        TraceKey(ev, (commitCopy + switched).c_str(), preeditCopy.c_str(), false);
#endif
        if (wParam == VK_BACK)
            LogHostState(pic, clientId_, composition_, "bs-state", "declined-pass", committedLen);
        return;
    }
    /* FE24/FE25: a consumed key that delivered a word/syllable is a boundary
     * delivery: capture the whole typed word (post-key, fallback pre-key when
     * process_key cleared the layer), hide/settle any pending suggestion from
     * it BEFORE InsertText and ApplyJudgement. */
    if (out.commit && *out.commit) {
        std::string finalWord;
        bool have = CaptureTypedWordPrecomposed(&finalWord);
        if (finalWord.empty() && preKeyFinalObserved) {
            finalWord = preKeyFinalWord;
            have = true;
        }
        if (cand_)
            cand_->OnBoundaryBeforeDelivery(finalWord, have);
    }
    /* A per-syllable commit unit would hand text back on a consumed key; the
     * buffered unit (TSF's, see RebuildLayer) hands back nothing until the
     * boundary. Inserting whatever came back covers both without the adapter
     * knowing which unit is in use. */
    if (out.commit && *out.commit)
        InsertText(pic, HunminUtf8ToWidePrecomposed(out.commit));
    hunmin_logger.log(" consumed, display len=%zu preedit=%s\n", ComposeDisplay().size(), out.preedit ? out.preedit : "");
    /* SPEC-MODES ReqMode4: a consumed symbol is a word boundary, so a
     * consumed key CAN deliver the word here -- and the layer judged it in
     * the same process_key. The judgement is the frontend's half (ruled
     * 2026-11-01, #164) and no boundary key of passage follows to drain it,
     * so take it HERE. Mid-word deliveries (the syllable unit's per-syllable
     * commits, a cap flush) answer -1 and this call does nothing -- the same
     * contract the declined path and BoundaryFlush already rely on. */
#ifdef HUNMIN_TRACE
    const std::string commitCopy = HunminPrecompose(out.commit);
    const std::string preeditCopy = HunminPrecompose(out.preedit);
#endif
    std::string switched;
    if (out.commit && *out.commit)
        switched = ApplyJudgement(pic);
#ifdef HUNMIN_TRACE
    /* After ApplyJudgement: `judged` and the post-switch `mode` belong to this
     * key's line, and the copies above keep the borrowed strings alive. */
    TraceKey(ev, (commitCopy + switched).c_str(), preeditCopy.c_str(), true);
#endif

    /* Issue #119: the legacy interim path when the host was detected
     * terminating compositions mid-word (or the env said so); the #98
     * native path otherwise stays as is. The doc write is POSTED -
     * never inline in a TSF callback (the measured focus-storm defect). */
    deliveryRestoreOnly_ = (wParam == VK_BACK);
    delivery_->Consumed(pic);
    if (wParam == VK_BACK)
        LogHostState(pic, clientId_, composition_, "bs-state", "after-write", ComposeDisplay().size());
    if (pfEat)
        *pfEat = TRUE;
}

STDMETHODIMP CTextService::OnTestKeyUp(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
    (void)pic;
    (void)wParam;
    (void)lParam;
    if (pfEat)
        *pfEat = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyUp(ITfContext *pic, WPARAM wParam, LPARAM lParam, BOOL *pfEat) {
    (void)pic;
    (void)wParam;
    (void)lParam;
    if (pfEat)
        *pfEat = FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnPreservedKey(ITfContext *pic, const GUID &rguid, BOOL *pfEat) {
    (void)pic;
    (void)rguid;
    if (pfEat)
        *pfEat = FALSE;
    return S_OK;
}
