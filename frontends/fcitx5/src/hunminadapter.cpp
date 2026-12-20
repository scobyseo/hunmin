/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Thin fcitx5 adapter: platform KeyEvent <-> hunmin key ids (US-QWERTY
 * character convention, docs/trace-spec.md), commit/preedit presentation.
 * All composition logic lives in libhunmin ??keep this file small (rule #4).
 */
#include "hunminadapter.h"
#include "languagekey.h"
#include "../../common/candidate/candidate_frontend.h"
#include <hunmin/editor_hint.h>
#ifdef HUNMIN_SUGGESTION_RECORD
#include "../../common/suggestion/suggestion_hook.h"
#endif
#include <cstdlib>
#include <cstring>
#include <fcitx-config/iniparser.h>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/textformatflags.h>
#include <fcitx/candidatelist.h>
#include <fcitx/event.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodentry.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/surroundingtext.h>
#include <fcitx/text.h>
#include <algorithm>
#include <chrono>
#include <fstream>

namespace fcitx {

namespace {

/* The engine emits conjoining jamo (issue #239); fcitx5 delivers modern
 * precomposed syllables, so every layer string goes through this conversion. */
std::string precomposed(const char *s) {
    if (!s || !*s) return {};
    size_t n = std::strlen(s) + 1;
    std::string out(n, '\0');
    int len = hunmin_text_precompose(s, &out[0], n);
    if (len < 0) return std::string(s);
    out.resize(static_cast<size_t>(len));
    return out;
}

std::string precomposed(const std::string &s) { return precomposed(s.c_str()); }

/* The stored special-function modifier overrides (#375): an empty option means
 * "nothing stored", so the engine's ruled default stays in force; otherwise the
 * named modifier bits replace it on the fresh layer through the engine's own
 * table, which is what keeps what the dialog shows and what a press services
 * the same value (ReqMode13). */
unsigned specialModsFromName(const std::string &name) {
    if (name == "ctrl")
        return HUNMIN_MOD_CTRL;
    if (name == "alt")
        return HUNMIN_MOD_ALT;
    if (name == "shift")
        return HUNMIN_MOD_SHIFT;
    if (name == "ctrl+alt")
        return HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT;
    if (name == "super")
        return HUNMIN_MOD_GUI;
    return 0u;
}

void applySpecialModsToLayer(hunmin_buffered_preedit *layer, const HunminConfig &cfg) {
    if (!layer)
        return;
    const std::string autoName = *cfg.autoSwitchMod;
    if (const unsigned mods = specialModsFromName(autoName))
        hunmin_buffered_preedit_special_bind(layer, HUNMIN_SPECIAL_AUTOSWITCH, mods);
    const std::string voiceName = *cfg.voiceMod;
    if (const unsigned mods = specialModsFromName(voiceName))
        hunmin_buffered_preedit_special_bind(layer, HUNMIN_SPECIAL_VOICE, mods);
}

/* fcitx5's side of HINT-engine-role: translate its capability bits into the common value.
 * Priority is deliberate -- a field that says both Password and Digit is a
 * password first. The policy that follows is the shared pure function; this
 * function only names what fcitx5 reported. */
hunmin_editor_hint editorHintForCapabilities(const CapabilityFlags &flags) {
    if (flags.test(CapabilityFlag::Password)) {
        return HUNMIN_EDITOR_HINT_PASSWORD;
    }
    if (flags.test(CapabilityFlag::Sensitive)) {
        return HUNMIN_EDITOR_HINT_SENSITIVE;
    }
    if (flags.test(CapabilityFlag::Disable)) {
        return HUNMIN_EDITOR_HINT_DISABLED;
    }
    if (flags.test(CapabilityFlag::Digit) || flags.test(CapabilityFlag::Number)) {
        return HUNMIN_EDITOR_HINT_NUMERIC;
    }
    if (flags.test(CapabilityFlag::Dialable)) {
        return HUNMIN_EDITOR_HINT_PHONE;
    }
    if (flags.test(CapabilityFlag::Email)) {
        return HUNMIN_EDITOR_HINT_EMAIL;
    }
    if (flags.test(CapabilityFlag::Url)) {
        return HUNMIN_EDITOR_HINT_URL;
    }
    if (flags.test(CapabilityFlag::Name) || flags.test(CapabilityFlag::Alpha)) {
        return HUNMIN_EDITOR_HINT_NAME;
    }
    if (flags.test(CapabilityFlag::Date)) {
        return HUNMIN_EDITOR_HINT_DATE;
    }
    if (flags.test(CapabilityFlag::Time)) {
        return HUNMIN_EDITOR_HINT_TIME;
    }
    if (flags.test(CapabilityFlag::Multiline)) {
        return HUNMIN_EDITOR_HINT_MULTILINE;
    }
    if (flags.test(CapabilityFlag::Terminal)) {
        return HUNMIN_EDITOR_HINT_TERMINAL;
    }
    return HUNMIN_EDITOR_HINT_NONE;
}

} // namespace

#ifdef HUNMIN_TRACE
#include <ctime>

#include "trace_session.h"

/* Tier C trace mode (docs/trace-spec.md step 2), enabled at build time with
 * -DHUNMIN_TRACE=ON and compiled out entirely otherwise, so a packaged addon
 * carries no trace sink and no getenv on the key path.
 *
 * This lives in the SHIPPED addon rather than only in the test harness because
 * D1/D2/Tier C already dlopen the installed libhunmin.so: the binary under test
 * is the binary that ships. A trace mode that existed only in a test build
 * would be testing a different adapter than the one released. */
namespace {

/* Milliseconds from a monotonic source: `t` is the delta from the log's first
 * line, not a wall clock ("the person noticed and stopped" is only visible
 * with time -- docs/trace-spec.md). */
long long steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/* The data directory the engine READ: HUNMIN_DATA_PATH when it is set (the
 * engine's own first choice), else the installed default this addon compiles
 * in. Naming the resolved one is the point -- a log must not say "unknown"
 * about something the addon knows (issue #374; the TIP had the same defect and
 * it made tools/personal-log-check.py refuse a real capture). */
const char *resolvedDataDir() {
    const char *env = std::getenv("HUNMIN_DATA_PATH");
    if (env && *env) {
        return env;
    }
    return HUNMIN_DEFAULT_DATA_DIR;
}

/* The session is common code (frontends/common/trace/trace_session.c, issue
 * #374): the meta line, `judged`/`mode`/`t` and the release rule live there
 * once for every C/C++ frontend. This block keeps only what fcitx5 knows. */
hunmin_trace_session *traceSession() {
    static hunmin_trace_session *session = nullptr;
    if (!session) {
        hunmin_trace_origin origin{};
        origin.platform = "x11";
        origin.data = resolvedDataDir();
        origin.case_label = "personal";
        origin.dialect = "personal-key";
        origin.now_ms = steadyNowMs;
        session = hunmin_trace_session_new(&origin);
    }
    return session;
}

} // namespace
#endif /* HUNMIN_TRACE */

/* Platform symbol -> the shared key identity (issue #128). A table rather than
 * a switch because the mapping is data: the same keys on every platform, and the
 * adapter's job is only to name them. Everything absent here is either a
 * character (handled by the caller) or a key the platform mapped to nothing.
 *
 * Outside the trace guard on purpose: this is key routing, not tracing. */
struct SymKeyId {
    KeySym sym;
    hunmin_key_id id;
};
const SymKeyId kSymKeyIds[] = {
    {FcitxKey_Up, HUNMIN_KEY_UP},
    {FcitxKey_KP_Up, HUNMIN_KEY_UP},
    {FcitxKey_Down, HUNMIN_KEY_DOWN},
    {FcitxKey_KP_Down, HUNMIN_KEY_DOWN},
    {FcitxKey_Left, HUNMIN_KEY_LEFT},
    {FcitxKey_KP_Left, HUNMIN_KEY_LEFT},
    {FcitxKey_Right, HUNMIN_KEY_RIGHT},
    {FcitxKey_KP_Right, HUNMIN_KEY_RIGHT},
    {FcitxKey_Page_Up, HUNMIN_KEY_PAGE_UP},
    {FcitxKey_KP_Page_Up, HUNMIN_KEY_PAGE_UP},
    {FcitxKey_Page_Down, HUNMIN_KEY_PAGE_DOWN},
    {FcitxKey_KP_Page_Down, HUNMIN_KEY_PAGE_DOWN},
    {FcitxKey_Return, HUNMIN_KEY_ENTER},
    {FcitxKey_KP_Enter, HUNMIN_KEY_ENTER},
    {FcitxKey_Escape, HUNMIN_KEY_ESCAPE},
};

class HunminState;
static void candDeliver(void *user, const char *text);
static void candWindowChanged(void *user, int open);
static int candHanjaActive(void *user);
static int candHanjaCommit(void *user, int row);
static int candHanjaStep(void *user, int direction);
static void candHanjaFinish(void *user);
static void candHanjaClose(void *user);
static int candHanjaOpen(void *user);

/* A candidate that commits when chosen.
 *
 * DisplayOnlyCandidateWord would be wrong here: its select() is a no-op,
 * which is correct for a window that only mirrors text but means a chosen
 * Hanja would be silently dropped. fcitx5 calls select() with the input
 * context, which is how the word reaches back to the HunminState that owns
 * the window.
 *
 * select() is defined out of line, after HunminState, because it casts to
 * HunminState and a dynamic_cast needs the complete type. */
class HunminCandidateWord : public CandidateWord {
public:
    HunminCandidateWord(Text text, Text comment, HunminAdapter *engine, InputContext *ic, std::string hanja, int consumed, int row = -1);

    void select(InputContext *inputContext) const override;

    const std::string &hanja() const { return hanja_; }
    int consumed() const { return consumed_; }

    /* The gloss, kept here on EVERY version: below 5.1.9 CandidateWord has
     * no comment slot at all, and updateUI() reads this to publish the
     * cursor's gloss through auxDown instead (issue #322). */
    const Text &gloss() const { return comment_; }

private:
    HunminAdapter *engine_;
    InputContext *ic_;
    std::string hanja_;
    int consumed_ = 0;
    int row_ = -1;
    Text comment_;
};

class HunminState : public InputContextProperty {
public:
    HunminState(HunminAdapter *engine, InputContext *ic) : engine_(engine), ic_(ic) {
        hunmin_candidate_host host{};
        host.user = this;
        host.deliver = candDeliver;
        host.window_changed = candWindowChanged;
        host.hanja_is_conversion_active = candHanjaActive;
        host.hanja_commit_row = candHanjaCommit;
        host.hanja_step = candHanjaStep;
        host.hanja_finish = candHanjaFinish;
        host.hanja_close = candHanjaClose;
        host.hanja_open = candHanjaOpen;
        host.page_size = 10;
        cand_ = hunmin_candidate_frontend_new("fcitx5", &host);
    }

    ~HunminState() override {
        hunmin_candidate_frontend_free(cand_);
        cand_ = nullptr;
        if (preedit_) {
            hunmin_buffered_preedit_free(preedit_);
        }
        hunmin_conversion_free(conversion_);
    }

    bool candidateViewActive() const {
        return hunmin_candidate_view_count(hunmin_candidate_frontend_view(cand_)) > 0;
    }

    int fillSuggestionRows(int n) {
        hunmin_candidate_frontend_begin_rows(cand_, HUNMIN_CANDIDATE_OWNER_HANJA);
        int kept = 0;
        for (int i = 0; i < n; i++) {
            const char *t = hunmin_suggest_text(engine_->ctx(), i);
            if (!t || !*t) continue;
            std::string detail(hunmin_suggest_detail(engine_->ctx(), i));
            if (detail.empty()) detail = hunmin_suggest_kind(engine_->ctx(), i);
            if (!hunmin_candidate_frontend_add_row(cand_, t, detail.c_str(), i,
                    hunmin_suggest_consumed(engine_->ctx(), i))) break;
            ++kept;
        }
        if (kept == 0) {
            hunmin_candidate_frontend_clear_view(cand_);
            return 0;
        }
        return kept;
    }

    void candidateWindowChanged(int open) {
        if (!open) {
            candidateReverse_ = false;
            ic_->inputPanel().setCandidateList(nullptr);
            updateUI();
            return;
        }
        const auto *v = hunmin_candidate_frontend_view(cand_);
        const int target = hunmin_candidate_view_cursor(v);
        auto cur = ic_->inputPanel().candidateList();
        if (cur && cur->size() == hunmin_candidate_view_count(v)) {
            if (auto *m = cur->toCursorMovable()) {
                while (cur->cursorIndex() < target) m->nextCandidate();
                while (cur->cursorIndex() > target) m->prevCandidate();
                updateUI();
                return;
            }
        }
        updateCandidateList();
        updateUI();
    }

    void deliverCandidateCommit(const char *text) {
        if (text && *text) ic_->commitString(text);
    }

    void applyCandidateConfig() {
        if (!cand_) return;
        const int maxRows = std::max(1, std::min(8, static_cast<int>(*engine_->config().CandidateMax)));
        const int margin = std::max(0, static_cast<int>(*engine_->config().CandidateMinMarginMilli));
        hunmin_candidate_frontend_configure(cand_, *engine_->config().CandidateEnabled ? 1 : 0,
                                            maxRows, margin,
                                            *engine_->config().OfferRecord ? 1 : 0);
        if (preedit_) {
            hunmin_candidate_frontend_set_latin_layout(cand_, engine_->config().latinLayout->c_str());
            (void)hunmin_candidate_frontend_prepare(cand_);
        }
    }

    int commitCandidateRow(int row) {
        const auto *v = hunmin_candidate_frontend_view(cand_);
        if (!v || row < 0 || row >= hunmin_candidate_view_count(v)) return -1;
        const std::string text(hunmin_candidate_view_text(v, row));
        const int consumed = hunmin_candidate_view_consumed(v, row);
        candidateStillActive_ = 0;
        commitCandidate(text, consumed);
        return candidateStillActive_;
    }

    int stepHanja(int direction) {
        const int n = hunmin_suggest_step(engine_->ctx(), direction);
        if (n > 0 && fillSuggestionRows(n) > 0) return 1;
        return 0;
    }

    void selectFe24(int row) {
        (void)hunmin_candidate_frontend_select_row(cand_, row);
        updateUI();
    }

    /* --- Hanja candidates (P3) ---
     *
     * F9 is handled here, not in the engine: libhangul's own layout routes it
     * through the engine's own process path, but F9 is outside the printable ASCII range
     * the engine accepts, so an adapter that wants a Hanja window must
     * intercept it. That does NOT require swallowing keys the engine declined
     * -- F9 is matched before the printable-ASCII test, so `used` is never
     * consulted for it and the tail's conditional filterAndAccept() suffices.
     * (An earlier revision consumed unconditionally, on a false premise;
     * reverted in 05e51dc.)
     *
     * Nothing here reads or rewrites surrounding text -- see invariant I9 and
     * PLAN.md's P3 note. The candidates come from the engine's own preedit and
     * choosing one replaces the composition rather than re-inserting text.
     * The candidate list is held per-context, because it belongs to the
     * preedit that produced it and must not leak across focus changes. */
    bool openCandidates() {
        candidateReverse_ = false;
        const std::string shown = precomposed(hunmin_buffered_preedit_display(preedit_));
        if (!shown.empty()) {
            if (!conversion_) {
                conversion_ = hunmin_conversion_new(engine_->ctx());
            }
            if (!conversion_) {
                return false;
            }
            /* The core owns the FE21 round and its split. */
            const int n = hunmin_conversion_begin(conversion_, shown.c_str());
            if (n <= 0 || fillSuggestionRows(n) <= 0) {
                return false;
            }
            /* Keep the Hangul we looked up: a boundary flush would commit it,
             * and the window has to stay anchored to the preedit, not to a
             * committed string. */
            candidateSource_ = shown;
            return true;
        }
        /* FE22: with no composition, a client selection of Hanja converts
         * back to Hangul. This is the one capability-scoped selection read; a
         * client that does not advertise SurroundingText (or has no selection)
         * gets no window and F9 stays the client's key (I9). */
        if (!ic_->capabilityFlags().test(CapabilityFlag::SurroundingText)) {
            return false;
        }
        const SurroundingText &sur = ic_->surroundingText();
        if (!sur.isValid()) {
            return false;
        }
        const std::string selected = sur.selectedText();
        if (selected.empty()) {
            return false;
        }
        const int n = hunmin_suggest_reverse(engine_->ctx(), selected.c_str());
        if (n <= 0 || fillSuggestionRows(n) <= 0) {
            return false;
        }
        candidateReverse_ = true;
        candidateSource_ = selected;
        return true;
    }

    void closeCandidates() {
        candidateReverse_ = false;
        candidateSource_.clear();
        if (conversion_) {
            hunmin_conversion_cancel(conversion_);
        }
        ic_->inputPanel().setCandidateList(nullptr);
    }

    void updateCandidateList();

    bool candidateActive() const { return hunmin_candidate_frontend_candidates_open(cand_) != 0; }

    /* Commit a chosen Hanja: FE22 reverses a client selection to Hangul;
     * FE21 converts the span the core reports and re-opens on the remainder. */
    void commitCandidate(const std::string &text, int consumed) {
        candidateStillActive_ = 0;
        if (candidateReverse_) {
            /* FE22: replace the selected Hanja text with the chosen Hangul
             * reading. The selection is re-read; a client whose selection moved
             * or vanished gets no edit rather than an insert at the caret. */
            const SurroundingText &sur = ic_->surroundingText();
            const bool readable = ic_->capabilityFlags().test(CapabilityFlag::SurroundingText) && sur.isValid();
            const std::string selected = readable ? sur.selectedText() : std::string();
            if (!readable || selected.empty() || selected != candidateSource_) {
                return;
            }
            const unsigned int cursor = sur.cursor();
            const unsigned int anchor = sur.anchor();
            const unsigned int start = std::min(cursor, anchor);
            const unsigned int count = (cursor > anchor ? cursor - anchor : anchor - cursor);
            const int offset = -static_cast<int>(cursor - start);
            ic_->deleteSurroundingText(offset, count);
            ic_->surroundingText().deleteText(offset, count);
            candidateReverse_ = false;
            candidateSource_.clear();
            ic_->commitString(text);
            return;
        }
        if (!preedit_ || !conversion_) {
            return;
        }
        const int n = hunmin_conversion_select(conversion_, text.c_str(), consumed);
        if (n < 0) {
            return;
        }
        if (n == 0) {
            deliverFinishedConversion();
            return;
        }
        if (fillSuggestionRows(n) <= 0) {
            return;
        }
        candidateSource_ = precomposed(hunmin_conversion_round(conversion_));
        candidateStillActive_ = 1;
    }

    /* Deliver what the session ended with as one commit, then clear the
     * layer and the window. */
    void deliverFinishedConversion() {
        const std::string shown = conversionDisplay();
        if (preedit_) {
            hunmin_buffered_preedit_reset(preedit_);
        }
        candidateReverse_ = false;
        candidateSource_.clear();
        if (!shown.empty()) {
            ic_->commitString(shown.c_str());
        }
    }

    /* Escape or a boundary: end the conversion keeping what is shown (FE21). */
    void finishConversion() {
        if (!preedit_ || !conversionActive()) {
            return;
        }
        hunmin_conversion_finish(conversion_);
        deliverFinishedConversion();
    }

    /* The Hanja key during a conversion: the core undoes every round (FE21). */
    void cancelConversion() {
        if (conversion_) {
            hunmin_conversion_cancel(conversion_);
        }
        candidateReverse_ = false;
        candidateSource_.clear();
    }

    bool conversionActive() const { return conversion_ && hunmin_conversion_active(conversion_); }

    std::string conversionDisplay() const {
        return conversion_ ? precomposed(hunmin_conversion_display(conversion_)) : std::string();
    }

    const std::string &candidateSource() const { return candidateSource_; }

    void keyEvent(const std::string &layout, KeyEvent &keyEvent) {
        ensureIc(layout);
        if (!preedit_) {
            return; // bad layout id: key passes through to the client
        }
#ifdef HUNMIN_TRACE
        /* One key = one line: clear the previous key's commit, preedit and
         * judgement so no value can leak across the boundary (issue #374). */
        hunmin_trace_session_reset(traceSession());
#endif

        auto sym = keyEvent.key().sym();
#ifdef HUNMIN_TRACE
        if (sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R) {
            hunmin_key_event shiftEv{};
            shiftEv.base = static_cast<uint32_t>(sym);
            shiftEv.id = HUNMIN_KEY_TEXT;
            traceKey(shiftEv, "", "", false);
            return;
        }
#else
        if (sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R) {
            return;
        }
#endif

        // CapsLock. Note key() cannot be used here: Key::normalize() rebuilds
        // states_ down to Ctrl/Alt/Super/Mod3 and drops CapsLock entirely, so
        // the normalized key reports sym='k' with no CapsLock bit. rawKey()
        // keeps it. The uppercase sym still arrives there, so feed the layout
        // the unshifted form and expose P via the caps option (SPEC-P2.md).
        const bool caps = keyEvent.rawKey().states().test(KeyState::CapsLock);
        if (caps && sym >= 'A' && sym <= 'Z') {
            sym = static_cast<KeySym>(sym + 'a' - 'A');
        }

        /* F9 opens the Hanja window for the current preedit (P3): presentation,
         * so it stays here. Consumption is conditional on candidates, not on
         * what the engine thought -- an open window closes, a preedit with
         * candidates opens one, and anything else returns unconsumed so F9
         * reaches the client. */
        if (sym == FcitxKey_F9) {
            const bool f9Open = conversionActive() || candidateActive();
#ifdef HUNMIN_TRACE
            hunmin_key_event f9Ev{};
            f9Ev.base = static_cast<uint32_t>(sym);
            f9Ev.id = HUNMIN_KEY_TEXT;
            traceKey(f9Ev, "", "", f9Open);
#endif
            if (hunmin_candidate_frontend_toggle_hanja(cand_)) {
                keyEvent.filterAndAccept();
            }
            return;
        }

        /* Translate the platform key into the shared vocabulary ONCE. What the
         * key MEANS is the layer's answer (issue #128, decision C): the adapter
         * maps sym + modifier state to (base, shift, mods, key id) and reports
         * whether its own candidate window is open; the precedence (language
         * key, open list, chord, unmapped, feed) lives in libhunmin and is
         * asserted once, in tier A's engine-key-rule. */
        hunmin_key_event ev{};
        const KeyStates states = keyEvent.key().states();
        if (states.test(KeyState::Ctrl)) ev.mods |= HUNMIN_MOD_CTRL;
        if (states.test(KeyState::Alt)) ev.mods |= HUNMIN_MOD_ALT;
        if (states.test(KeyState::Super) || states.test(KeyState::Hyper)) ev.mods |= HUNMIN_MOD_GUI;
        /* Shift is deliberately NOT in mods: it selects a layout row, and it
         * travels as the engine's shift bit instead. */
        for (const SymKeyId &row : kSymKeyIds)
            if (row.sym == sym) {
                ev.id = row.id;
                break;
            }
        // A character (base 0 = the platform mapped nothing). 0x08 is BackSpace,
        // the same convention as libhangul and the golden traces.
        if (ev.id == HUNMIN_KEY_TEXT && sym == FcitxKey_BackSpace)
            ev.base = 0x08;
        else if (ev.id == HUNMIN_KEY_TEXT && sym >= 0x20 && sym <= 0x7E)
            ev.base = static_cast<uint32_t>(sym);
        /* An uppercase symbol means the row was shifted; the engine resolves
         * the case endpoint from (base, shift) itself. The layer logs the same
         * pair for ReqMode8's Latin reading, so no adapter-side copy of the key is
         * kept here any more (the detector that needed one is retired). */
        if (ev.base >= 'A' && ev.base <= 'Z') {
            ev.shift = 1;
            ev.base = ev.base + 'a' - 'A';
        }
        ev.candidates_open = hunmin_candidate_frontend_candidates_open(cand_) ? 1 : 0;

        hunmin_key_action action = hunmin_buffered_preedit_classify(preedit_, &ev);
        if (action == HUNMIN_KEY_CANDIDATE_SELECT) {
            if (hunmin_candidate_frontend_handle_select_key(cand_)) {
                updateUI();
                keyEvent.filterAndAccept();
                return;
            }
            ev.candidates_open = hunmin_candidate_frontend_candidates_open(cand_) ? 1 : 0;
            action = hunmin_buffered_preedit_classify(preedit_, &ev);
        }

        if (action == HUNMIN_KEY_CANDIDATE) {
            const int handled = hunmin_candidate_frontend_handle_candidate_key(cand_, &ev);
#ifdef HUNMIN_TRACE
            traceKey(ev, "", "", handled != 0);
#endif
            updateUI();
            if (handled) {
                keyEvent.filterAndAccept();
            }
            return;
        }

        if (action == HUNMIN_KEY_BOUNDARY_PASS) {
            /* A chord, or a key the platform mapped to nothing: the layer's
             * boundary is where the word is finished, and the key belongs to
             * the client. The same flush + pass this adapter used to spell out
             * in two separate branches. */
#ifdef HUNMIN_TRACE
            traceKey(ev, "", "", false);
#endif
            if (conversionActive()) {
                finishConversion();
            }
            hunmin_candidate_frontend_suspend(cand_, 0);
            const char *observed = hunmin_buffered_preedit_candidate_typed_word(preedit_);
            hunmin_candidate_frontend_boundary(cand_, observed);
            flush();
            updateUI();
            return;
        }
        /* HUNMIN_KEY_LANGUAGE_TOGGLE is unreachable here: fcitx5 owns its own
         * trigger, so this adapter always reports language_key = 0. 짠4's shared
         * action is what removes that asymmetry. */

        // Any other key closes an open window and falls through, so typing
        // continues where the user left off instead of being swallowed by an
        // invisible window. A conversion is ended first, keeping what is
        // shown (FE21), so the key acts on text that is actually there.
        const hunmin_candidate_owner ownerBefore =
            hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cand_));
        if (conversionActive()) {
            finishConversion();
        }
        if (ownerBefore == HUNMIN_CANDIDATE_OWNER_HANJA) {
            hunmin_candidate_frontend_suspend(cand_, 0);
            hunmin_candidate_frontend_clear_view(cand_);
        } else {
            hunmin_candidate_frontend_hide_view(cand_);
        }

        /* The shared layer owns consumption, commit and preedit for every
         * frontend (docs/DESIGN-FRONTEND.md 짠5); this adapter keeps no buffer
         * of its own, and the user's CommitBehavior reaches it as an option. */
        const int langBefore = hunmin_buffered_preedit_language(preedit_);
        hunmin_buffered_preedit_set_option(preedit_, "caps", caps ? 1 : 0);
        hunmin_key_result out{};
        const bool used = hunmin_buffered_preedit_process_key(preedit_, ev.base, ev.shift, &out) != 0;
        /* Both strings are borrowed until the next hunmin_* call, and
         * applyJudgement() below makes two of them (take_judgement, then a
         * possible toggle that re-creates the ic). On a boundary key that both
         * delivers a word and switches language, reading `out.commit` after
         * that yields nothing -- measured with `hello` + a switch, the word
         * vanished from the client. Copy first. */
        const std::string rawDelivered = out.commit ? out.commit : "";
        const std::string justDelivered = precomposed(out.commit);
        const std::string justComposing = precomposed(out.preedit);
        /* The judgement belongs to the word that just ended: ask before
         * anything else can start the next word. Its text joins the same
         * delivery after the word (ReqMode10: the word is already the judged
         * language, nothing is rewritten). */
        const std::string switched = applyJudgement();

        if (!justDelivered.empty() || !switched.empty()) {
            const std::string delivered = justDelivered + switched;
            ic_->commitString(delivered.c_str());
        }
        const int langAfter = hunmin_buffered_preedit_language(preedit_);
        const char *tw = hunmin_buffered_preedit_candidate_typed_word(preedit_);
        const bool wordEnded = (!tw || !*tw);
        const char *observed = wordEnded ? (rawDelivered.empty() ? "" : rawDelivered.c_str()) : tw;
        hunmin_candidate_frontend_after_feed(cand_, observed, wordEnded ? 1 : 0,
                                             langAfter != langBefore);
#ifdef HUNMIN_TRACE
        const std::string delivered = justDelivered + switched;
        traceKey(ev, delivered, justComposing, used);
#endif
        updateUI();
        // Only consume what the layer actually took: a declined key belongs to
        // the client (docs/DESIGN-FRONTEND.md Part B 짠5 rule 3).
        if (used) {
            keyEvent.filterAndAccept();
        }
    }

#ifdef HUNMIN_TRACE
    /* One trace line. `mode` is the layer's language AFTER the key (a
     * judgement's switch included), and this is the ONE place fcitx5 reads it;
     * the rest of the line comes from the shared session (issue #374). */
    void traceKey(const hunmin_key_event &ev, const std::string &commit, const std::string &preedit, bool consumed) {
        hunmin_trace_session_mode(traceSession(), preedit_ ? hunmin_buffered_preedit_language(preedit_) : -1);
        hunmin_trace_session_commit(traceSession(), commit.c_str());
        hunmin_trace_session_preedit(traceSession(), preedit.c_str());
        hunmin_trace_session_event(traceSession(), &ev, consumed ? 1 : 0, 0, 0);
    }
#endif

    /* ReqMode8's judgement, the MODE half (docs/SPEC-MODES.md; ruled 2026-11-01,
     * issue #164): the engine judged the finished word and delivered it in the
     * judged language; this performs the switch, the same layer call TSF and
     * Android make. fcitx5 registers one input method for the addon (ReqMode2),
     * so the addon's mode IS the layer's slot -- no host language can disagree
     * with it, unlike the two-IM arrangement FE13 describes.
     *
     * -1 means there is nothing to act on; which conditions produce it is the
     * engine's business, not this adapter's. Asked once per key, like the other
     * two frontends, so the answer cannot outlive the word it belongs to. */
    std::string applyJudgement() {
        if (!preedit_) {
            return {};
        }
        const int judged = hunmin_buffered_preedit_take_judgement(preedit_);
        if (judged < 0) {
            return {};
        }
#ifdef HUNMIN_TRACE
        /* Recorded even when it agrees with the current language: the log's
         * question is "did the engine judge this word?", and a no-switch
         * judgement is still the engine's answer (IBus writes it here too). */
        hunmin_trace_session_judged(traceSession(), judged);
#endif
        if (judged == hunmin_buffered_preedit_language(preedit_)) {
            return {};
        }
        hunmin_key_result out{};
        if (!hunmin_buffered_preedit_toggle_language(preedit_, &out)) {
            return {};
        }
        /* Copied before the next engine call, for the same reason the caller
         * copies `justDelivered` before this function runs: `out.commit` is
         * borrowed until the following hunmin_* call, and layout_id() below is
         * one. */
        const std::string boundary = precomposed(out.commit);
        FCITX_INFO() << "hunmin: autoswitch -> " << hunmin_buffered_preedit_layout_id(preedit_);
        updateUI();
        /* Whatever the boundary the switch performs was holding. Empty in the
         * normal case -- the word that triggered the switch arrived in the
         * caller's own out.commit -- but it belongs to the same delivery, so it
         * is returned rather than committed here (one commit point per key). */
        return boundary;
    }

    /* ReqMode13's on/off state, pushed into the live layer and read back: this
     * returns what the ENGINE holds, not what the caller asked for, so the row
     * shows the engine's answer. The engine's refusals (see its B3 data gate)
     * are not re-implemented here. */
    int applyAutoswitch(int want) {
        if (!preedit_) {
            return want; // no layer yet: ensureIc() seeds one from the stored value
        }
        hunmin_buffered_preedit_set_option(preedit_, "autoswitch", want);
        int held = want;
        if (!hunmin_buffered_preedit_get_option(preedit_, "autoswitch", &held)) {
            held = want; // unknown name: nothing to read back, keep the request
        }
        return held;
    }

    bool hasLayer() const { return preedit_ != nullptr; }

    /* A secure field gets a purge only when there is something to purge:
     * resetting an already-empty layer on every raw key would publish a
     * needless empty preedit to the client. */
    bool hasComposition() const {
        if (!preedit_) return false;
        if (conversionActive()) return true;
        const char *shown = hunmin_buffered_preedit_display(preedit_);
        return shown && *shown;
    }

    void reset() {
        if (preedit_) {
            hunmin_buffered_preedit_reset(preedit_);
        }
        hunmin_candidate_frontend_reset_local(cand_);
        updateUI();
    }

    /* FE23 focus change: settle the open round with the observed delivered word,
     * close the view, clear the context ring, then reset the layer. */
    void focusChange() {
        if (!preedit_) {
            hunmin_candidate_frontend_reset_local(cand_);
            updateUI();
            return;
        }
        if (conversionActive()) {
            finishConversion();
        }
        const char *flushed = hunmin_buffered_preedit_commit_word(preedit_);
        const std::string observed = flushed ? flushed : "";
        const std::string shown = precomposed(observed.c_str());
        hunmin_candidate_frontend_focus_clear(cand_, observed.c_str());
        if (!shown.empty()) {
#ifdef HUNMIN_TRACE
            hunmin_trace_session_flush(traceSession(), shown.c_str());
#endif
            ic_->commitString(shown.c_str());
        }
        hunmin_buffered_preedit_reset(preedit_);
        updateUI();
    }

    void flush() {
        if (!preedit_) {
            return;
        }
        const std::string s = precomposed(hunmin_buffered_preedit_commit_word(preedit_));
        if (!s.empty()) {
#ifdef HUNMIN_TRACE
            hunmin_trace_session_flush(traceSession(), s.c_str());
#endif
            ic_->commitString(s.c_str());
        }
    }

private:
    void ensureIc(const std::string &layout) {
        // per-item profile layout wins; empty means "no override", in which
        // case the addon-wide default from conf/hunmin.conf applies.
        const std::string &want = layout.empty() ? *engine_->config().hangulLayout : layout;
        /* The input unit is part of the identity of a live layer, not just a
         * constructor argument: a user who switches CommitBehavior gets a new
         * layer on the next key, exactly as a layout change does. Leaving it
         * out here meant the preference saved, reloaded, and did nothing
         * (measured by the D1 test that switches it). */
        const int policy = (*engine_->config().commitBehavior == "syllable") ? HUNMIN_COMMIT_PER_SYLLABLE : HUNMIN_COMMIT_AT_BOUNDARY;
        if (preedit_ && want == layout_ && policy == policy_) {
            return;
        }
        if (preedit_) {
            /* A layer is judged by its layout and policy; when either changes
             * mid-session the shown conversion is delivered before the layer it
             * was over is gone. */
            const hunmin_candidate_owner ownerBefore =
                hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cand_));
            if (conversionActive()) {
                finishConversion();
            }
            if (ownerBefore == HUNMIN_CANDIDATE_OWNER_HANJA) {
                hunmin_candidate_frontend_suspend(cand_, 0);
                hunmin_candidate_frontend_clear_view(cand_);
            } else {
                const char *observed = hunmin_buffered_preedit_candidate_typed_word(preedit_);
                hunmin_candidate_frontend_boundary(cand_, observed);
            }
            flush();
            hunmin_buffered_preedit_free(preedit_);
            preedit_ = nullptr;
        }
        layout_ = want;
        /* The user's choice (config.h CommitBehavior), not a hardcoded policy:
         * both units exist in the shared layer and are selectable, because a
         * buffered word is not what every client wants to show. Anything but
         * the literal "syllable" means the buffered default -- a typo must not
         * silently switch the unit. */
        policy_ = policy;
        /* TWO languages (ruled 2026-11-01, issue #164): the pair is what lets
         * the layer read the word on the Latin layout, judge it and switch its
         * own slot -- until this, the Latin id was NULL and every one of those
         * answers "not ours". The Latin half is the user's choice in config.h
         * (LatinLayout), the same option the ReqMode8 detector used to judge on. */
        const std::string latin = *engine_->config().latinLayout;
        preedit_ = hunmin_buffered_preedit_new(engine_->ctx(), want.c_str(), latin.c_str(), policy_);
        if (!preedit_) {
            FCITX_ERROR() << "hunmin: unsupported layout: " << want;
        } else {
            hunmin_buffered_preedit_special_host(preedit_, engine_->specialHost());
            applySpecialModsToLayer(preedit_, engine_->config());
            /* ReqMode8's `english_valid` reads this list (ReqMode8, ruled 2026-11-01);
             * absent data is a normal state (B3) and the judgement then
             * abstains rather than calling every word not-English. */
            hunmin_buffered_preedit_load_english_shipped(preedit_);
            /* The preference belongs to the person, not to the layer: a rebuilt
             * layer (config apply, layout change) starts from the engine's
             * default OFF, so the stored value is re-applied here. What the
             * engine accepts is recorded back, because the data gate can refuse
             * ON and the row must not claim a state the engine does not hold
             * (issue #176's fourth checklist item). */
            engine_->recordAutoswitch(applyAutoswitch(*engine_->config().autoswitch ? 1 : 0));
            hunmin_candidate_frontend_bind_layer(cand_, preedit_);
            hunmin_candidate_frontend_set_latin_layout(cand_, latin.c_str());
            applyCandidateConfig();
#ifdef HUNMIN_TRACE
            /* `meta.layout` is the id the LAYER resolved, not the stored string
             * a stale config may name -- the same rule the TIP follows
             * (issue #374). The meta line is written on the first event, after
             * this, so it never has to guess. */
            hunmin_trace_session_set_layout(traceSession(), hunmin_buffered_preedit_layout_id(preedit_));
            /* Both slots: `mode` says which one produced each key, so a capture
             * that switched languages is replayable (issue #374). */
            hunmin_trace_session_set_latin_layout(traceSession(), latin.c_str());
#endif
        }
    }

    void updateUI() {
        /* The preedit, not the panel, is the thing that gets replaced: an
         * empty preedit must actively clear whichever preedit slot was set
         * last time, or the previous composition stays on screen after the
         * client already consumed it. This is why inputPanel().reset() is not
         * simply called at the top -- that would also wipe the candidate
         * window, which must outlive the preedit it was opened from. */
        if (preedit_) {
            /* The conversion display wins while a session is live: the layer
             * still holds the round's Hangul, and showing that instead would
             * discard the rounds already chosen. */
            const std::string overridden = conversionDisplay();
            const std::string shown = !overridden.empty() ? overridden : precomposed(hunmin_buffered_preedit_display(preedit_));
            bool useClient = ic_->capabilityFlags().test(CapabilityFlag::Preedit);
            Text text;
            if (!shown.empty()) {
                text.append(shown);
                text.setCursor(static_cast<int>(shown.size()));
            }
            /* An empty Text clears the slot, so one call covers both cases. */
            if (useClient) {
                ic_->inputPanel().setClientPreedit(text);
            } else {
                ic_->inputPanel().setPreedit(text);
            }
        }
#ifndef HUNMIN_FCITX_CANDIDATE_COMMENT
        /* fcitx5 5.1.7/5.1.8: CandidateWord has no setComment (5.1.9+), so
         * the gloss cannot ride the candidate. It rides auxDown instead --
         * classicui draws that below the candidate page (verified in 5.1.7
         * src/ui/classic/inputwindow.cpp, issue #322). Only the CURSOR'S
         * candidate has a gloss slot this way: the same highlighted-gloss UX
         * as IBus FE16 option A (issue #319). Every cursor move (the
         * Up/Down/Page handlers in keyEvent) lands here, so the gloss tracks
         * the cursor; an empty Text clears the slot when the window closes. */
        Text aux;
        if (auto list = ic_->inputPanel().candidateList()) {
            const int idx = list->cursorIndex();
            const auto *word = (idx >= 0 && idx < list->size()) ? dynamic_cast<const HunminCandidateWord *>(&list->candidate(idx)) : nullptr;
            if (word) { aux = word->gloss(); }
        }
        ic_->inputPanel().setAuxDown(aux);
#endif
        ic_->updatePreedit();
        ic_->updateUserInterface(UserInterfaceComponent::InputPanel);
    }

    HunminAdapter *engine_;
    InputContext *ic_;
    hunmin_buffered_preedit *preedit_ = nullptr;
    int policy_ = -1; /* HUNMIN_COMMIT_*, the policy preedit_ was built with */
    std::string layout_;
    hunmin_candidate_frontend *cand_ = nullptr;
    int candidateStillActive_ = 0;
    bool candidateReverse_ = false;
    std::string candidateSource_;
    /* FE21 conversion session (issue #303): the core owns the split; the
     * layer still holds the round's Hangul, so cancel touches no client text. */
    hunmin_conversion *conversion_ = nullptr;
};

static void candDeliver(void *user, const char *text) {
    static_cast<HunminState *>(user)->deliverCandidateCommit(text);
}
static void candWindowChanged(void *user, int open) {
    static_cast<HunminState *>(user)->candidateWindowChanged(open);
}
static int candHanjaActive(void *user) {
    return static_cast<HunminState *>(user)->conversionActive() ? 1 : 0;
}
static int candHanjaCommit(void *user, int row) {
    return static_cast<HunminState *>(user)->commitCandidateRow(row);
}
static int candHanjaStep(void *user, int direction) {
    return static_cast<HunminState *>(user)->stepHanja(direction);
}
static void candHanjaFinish(void *user) {
    static_cast<HunminState *>(user)->finishConversion();
}
static void candHanjaClose(void *user) {
    static_cast<HunminState *>(user)->cancelConversion();
}
static int candHanjaOpen(void *user) {
    return static_cast<HunminState *>(user)->openCandidates() ? 1 : 0;
}

HunminCandidateWord::HunminCandidateWord(Text text, Text comment, HunminAdapter *engine, InputContext *ic, std::string hanja, int consumed, int row)
    : CandidateWord(std::move(text)), engine_(engine), ic_(ic), hanja_(std::move(hanja)), consumed_(consumed), row_(row), comment_(std::move(comment)) {
#ifdef HUNMIN_FCITX_CANDIDATE_COMMENT
    /* 5.1.9+: classicui draws the comment beside each candidate on the page
     * (5.1.7's inputwindow.cpp has no such read -- verified against the tag,
     * issue #322). Below 5.1.9 the gloss rides auxDown, see updateUI(). */
    setComment(comment_);
#endif
}

void HunminCandidateWord::select(InputContext *inputContext) const {
    auto *state = inputContext ? inputContext->property("hunminState") : nullptr;
    if (auto *hunmin = dynamic_cast<HunminState *>(state)) {
        if (row_ >= 0)
            hunmin->selectFe24(row_);
        else
            hunmin->commitCandidate(hanja_, consumed_);
    }
}

/* The largest page the F9 candidate window will ask fcitx5 to draw.
 *
 * NOT ours to choose freely: it is fcitx5's label ceiling. A
 * CommonCandidateList that never calls setLabels() holds exactly
 * `regularLabelSize = 10` labels (fcitx5-5.1.19
 * src/lib/fcitx/candidatelist.cpp:28-41), classicui reads one label per
 * candidate on the page (src/ui/classic/inputwindow.cpp:392-405), and
 * CommonCandidateList::label() throws std::invalid_argument past the end
 * (:556-565). Nothing catches it, so exceeding this aborts fcitx5.
 *
 * Ruled by the maintainer 2026-10-13 (issue #45): cap the page, rather than
 * keep the full list on one page and supply labels. Exceeding it was measured:
 * 10 candidates survive F9, 11 abort, 67 abort. If fcitx5's ceiling ever moves,
 * this constant is where to look, and tools/repro-f9-candidates.sh is what
 * settles it. */
constexpr int kMaxCandidatePageSize = 10;

void HunminState::updateCandidateList() {
    const hunmin_candidate_view *v = hunmin_candidate_frontend_view(cand_);
    const int count = hunmin_candidate_view_count(v);
    if (count <= 0) {
        ic_->inputPanel().setCandidateList(nullptr);
        return;
    }
    auto list = std::make_unique<CommonCandidateList>();
    const bool fe24 = hunmin_candidate_view_owner(v) == HUNMIN_CANDIDATE_OWNER_FE24;
    for (int i = 0; i < count; i++) {
        Text text(hunmin_candidate_view_text(v, i));
        std::string detail(hunmin_candidate_view_detail(v, i));
        list->append(std::make_unique<HunminCandidateWord>(
            text, Text(detail), engine_, ic_,
            fe24 ? std::string() : std::string(hunmin_candidate_view_text(v, i)),
            fe24 ? 0 : hunmin_candidate_view_consumed(v, i), fe24 ? i : -1));
    }
    list->setPageSize(count < kMaxCandidatePageSize ? count : kMaxCandidatePageSize);
    list->setGlobalCursorIndex(hunmin_candidate_view_cursor(v));
    list->setLayoutHint(CandidateLayoutHint::Vertical);
    ic_->inputPanel().setCandidateList(std::move(list));
}

int HunminAdapter::specialSupports(void * /*user*/, hunmin_special_function fn) {
    /* fcitx5 has no voice recorder yet, so VOICE is refused. The engine's
     * contract is that 0 is a legal answer -- the frontend degrades rather
     * than pretending. Adding the recorder later means only filling in this
     * function, not adding a new frontend surface. */
    return fn == HUNMIN_SPECIAL_AUTOSWITCH ? 1 : 0;
}

void HunminAdapter::specialPerform(void * /*user*/, hunmin_special_function fn) {
    (void)fn;
    /* AUTOSWITCH is a no-op here: the engine already flipped the layer's slot
     * when it serviced the chord. The host exists so the engine can resolve
     * the chord at all; the actual switch is inside libhunmin. */
}

HunminAdapter::~HunminAdapter() { HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, false); }
HunminAdapter::HunminAdapter(Instance *instance) : instance_(instance), factory_([this](InputContext &ic) { return new HunminState(this, &ic); }) {
    // Data path: HUNMIN_DATA_PATH first (tests, source trees), then the
    // installed share/hunmin default.
    ctx_ = hunmin_ctx_new(nullptr, 0);
    if (!ctx_) {
        const char *dirs[] = {HUNMIN_DEFAULT_DATA_DIR};
        ctx_ = hunmin_ctx_new(dirs, 1);
    }
    if (!ctx_) {
        FCITX_ERROR() << "hunmin: no layout data found (HUNMIN_DATA_PATH, " << HUNMIN_DEFAULT_DATA_DIR << ")";
    }
    // Hand the configtool its layout list. This has to happen after ctx_ is
    // built (the ids and names come from it) and before the first getConfig(),
    // which is when dumpDescription() runs. Re-injected in reloadConfig() too,
    // because the data directory can change under a config reload -- a stale
    // annotation would show layouts the engine can no longer open.
    refreshLayoutList();
    /* Registered BEFORE reloadConfig(): the reload pushes the stored autoswitch
     * value into every live layer (issue #176), and asking a context for a
     * property whose factory is not yet registered aborts fcitx5
     * (InputContextManager::property asserts factory->manager_ == this). */
    instance_->inputContextManager().registerProperty("hunminState", &factory_);

    /* Route 2: a PreInputMethod watcher that claims Ctrl+Hangul for autoswitch
     * while hunmin is the active IM. The cheap guard (instance->inputMethod(ic)
     * == "hunmin") is what makes this a per-IM chord, not a global hotkey.
     * Route 1 (the user removes Hangul from TriggerKeys) stays available and
     * is required on hosts whose physical keyboard has no Hangul key. */
    probeWatcher_ = instance_->watchEvent(EventType::InputContextKeyEvent, EventWatcherPhase::PreInputMethod, [this](Event &event) {
        auto *ke = dynamic_cast<KeyEvent *>(&event);
        if (!ke || !ke->inputContext()) {
            return;
        }
        /* Guard: only answer while hunmin is the active IM. Without this
         * the watcher would steal Ctrl+Hangul from every other IM on the
         * desktop, which is the behaviour route 2 must not have. */
        if (instance_->inputMethod(ke->inputContext()) != "hunmin") {
            return;
        }
        /* Match the CONFIGURED language key (docs/SPEC-MODES.md §MODES-key-assignment, ruled
         * 2026-12-13, issue #375) with the engine's chord for AUTOSWITCH: the
         * base is the key the person set as 한/영 on this desktop (with nothing
         * configured the helper answers the fixed key), and the modifier bits
         * are read from the engine's table after the stored override is applied
         * instead of a Ctrl literal here, so a remapped modifier is the one that
         * services the function. The throwaway layer is also what confirms the
         * chord is bound and serviceable (data gate, host present). The actual
         * toggle is pushed into every live layer by pushAutoswitch, which is
         * what the settings row also calls -- one path, one value. */
        bool isLanguageKey = false;
        for (const Key &languageKey : configuredLanguageKeys(instance_->globalConfig().triggerKeys())) {
            if (ke->rawKey().sym() == languageKey.sym()) {
                isLanguageKey = true;
                break;
            }
        }
        if (!isLanguageKey) {
            return;
        }
        hunmin_key_event ev{};
        ev.language_key = 1;
        int serviceable = 0;
        if (ctx_) {
            if (hunmin_buffered_preedit *probe = hunmin_buffered_preedit_new(this->ctx(), this->config().hangulLayout->c_str(),
                                                                             this->config().latinLayout->c_str(), HUNMIN_COMMIT_AT_BOUNDARY)) {
                applySpecialModsToLayer(probe, this->config());
                hunmin_buffered_preedit_special_host(probe, specialHost());
                const unsigned chord = hunmin_buffered_preedit_special_chord(probe, HUNMIN_SPECIAL_AUTOSWITCH);
                const KeyStates states = ke->rawKey().states();
                bool held = chord != 0;
                if (chord & HUNMIN_MOD_CTRL)
                    held = held && states.test(KeyState::Ctrl);
                if (chord & HUNMIN_MOD_ALT)
                    held = held && states.test(KeyState::Alt);
                if (chord & HUNMIN_MOD_GUI)
                    held = held && (states.test(KeyState::Super) || states.test(KeyState::Hyper));
                if (chord & HUNMIN_MOD_SHIFT)
                    held = held && states.test(KeyState::Shift);
                if (held) {
                    ev.mods = chord & HUNMIN_MOD_CHORD;
                    ev.shift = (chord & HUNMIN_MOD_SHIFT) ? 1u : 0u;
                    const int fn = hunmin_buffered_preedit_special_peek(probe, &ev);
                    if (fn > 0)
                        serviceable = 1;
                }
                hunmin_buffered_preedit_free(probe);
            }
        }
        if (serviceable) {
            /* Toggle the stored value and push into every live layer.
             * pushAutoswitch returns what the engine actually holds, so
             * a data-gated refusal leaves the row honest. */
            const int want = !(this->config().autoswitch.value() ? 1 : 0);
            const int held = pushAutoswitch(want);
            (void)held;
            safeSaveAsIni(this->config_, "conf/hunmin.conf");
            refreshAutoswitchRow();
#ifdef HUNMIN_FCITX_CUSTOM_IM_INFO
            /* The custom-message popup is @since 5.1.11 (issue #322 found this
             * gap beyond the two the issue listed). Below it the toggle still
             * works and is logged; only the popup is absent -- the predecessor
             * showInputMethodInformation() shows the IM name, not the autoswitch
             * state, which would mislead, so there is no fallback popup. */
            instance_->showCustomInputMethodInformation(ke->inputContext(), *config_.autoswitch ? "Autoswitch enabled" : "Autoswitch disabled");
#endif
            FCITX_INFO() << "hunmin: Ctrl+Hangul autoswitch toggled, value=" << (*config_.autoswitch ? "ON" : "OFF");
            ke->filterAndAccept();
        }
    });
    reloadConfig();
}

void HunminAdapter::activate(const InputMethodEntry &entry, InputContextEvent &event) {
    (void)warmCandidates(layoutFor(entry));
    if (auto *state = event.inputContext()->propertyFor(&factory_)) {
        state->reset();
    }
    HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled());
}

bool HunminAdapter::warmCandidates(const std::string &layout) {
    if (!ctx_) return false;
    const std::string &target = layout.empty() ? *config_.hangulLayout : layout;
    const int maxRows = std::max(1, std::min(8, static_cast<int>(*config_.CandidateMax)));
    const int margin = std::max(0, static_cast<int>(*config_.CandidateMinMarginMilli));
    return hunmin_candidate_warm_probe(ctx_, target.c_str(), config_.latinLayout->c_str(),
                                       maxRows, margin) != 0;
}

void HunminAdapter::applyCandidateSettings() {
    if (*config_.OfferReset) {
        (void)hunmin_candidate_process_reset();
        config_.OfferReset.setValue(false);
        safeSaveAsIni(config_, "conf/hunmin.conf");
    }
    (void)hunmin_candidate_process_set_opt_in(*config_.OfferRecord ? 1 : 0);
    instance_->inputContextManager().foreach ([this](InputContext *ic) {
        if (auto *s = state(ic)) s->applyCandidateConfig();
        return true;
    });
    HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled());
    (void)warmCandidates("");
}

void HunminAdapter::deactivate(const InputMethodEntry &entry, InputContextEvent &event) { reset(entry, event); }

void HunminAdapter::keyEvent(const InputMethodEntry &entry, KeyEvent &keyEvent) {
    if (keyEvent.isRelease()) {
        return;
    }
    auto *state = keyEvent.inputContext()->propertyFor(&factory_);
    if (hunmin_editor_hint_should_bypass_engine(
            editorHintForCapabilities(keyEvent.inputContext()->capabilityFlags()))) {
#ifdef HUNMIN_SUGGESTION_RECORD
        /* FE25: entering a secure field settles any pending non-secure suggestion
         * as unknown before suppressing; no candidate logic lives here. */
        hunmin_suggestion_frontend_set_secure(1); HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, false);
#endif
        /* HINT-engine-role's platform-local half: drop the word in flight SILENTLY (flush
         * would commit Hangul into a password the person must type in Latin),
         * clear any candidate window that belonged to it, and decline the key
         * so the client receives the literal keystroke. */
        if (state->hasComposition() || state->candidateViewActive()) {
            state->reset();
            keyEvent.inputContext()->inputPanel().setCandidateList(nullptr);
        }
        return;
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    hunmin_suggestion_frontend_set_secure(0); HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled());
#endif
    state->keyEvent(layoutFor(entry), keyEvent);
}

std::string HunminAdapter::layoutFor(const InputMethodEntry &entry) const {
    std::string layout = instance_->inputMethodManager().currentGroup().layoutFor(entry.uniqueName());
    // Per-profile layout wins; empty means "no override", so use the global
    // hangulLayout config as the default Hangul layout.
    if (layout.empty()) {
        layout = *config_.hangulLayout;
    }
    return layout;
}

void HunminAdapter::reset(const InputMethodEntry &, InputContextEvent &event) {
    const bool secure = event.inputContext() && hunmin_editor_hint_should_bypass_engine(
        editorHintForCapabilities(event.inputContext()->capabilityFlags()));
#ifdef HUNMIN_SUGGESTION_RECORD
    if (!secure) {
        hunmin_suggestion_frontend_set_secure(0);
        HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled());
    } else {
        HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, false);
    }
#endif
    (void)secure;
    if (auto *state = event.inputContext()->propertyFor(&factory_)) {
        state->focusChange(); // FE23: settle, deliver, clear context, reset
    }
}

void HunminAdapter::refreshLayoutList() {
    if (!ctx_) {
        return;
    }
    std::vector<std::pair<std::string, std::string>> hangulLayouts;
    std::vector<std::pair<std::string, std::string>> latinLayouts;
    const int count = hunmin_ctx_layout_count(ctx_);
    hangulLayouts.reserve(static_cast<size_t>(count));
    latinLayouts.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; i++) {
        const char *id = hunmin_ctx_layout_id(ctx_, i);
        if (!id) {
            continue;
        }
        // Skip unsupported engine kinds.
        if (!hunmin_ctx_layout_supported(ctx_, i)) {
            continue;
        }
        const char *ko = hunmin_ctx_layout_name(ctx_, i, "ko");
        const char *mode = hunmin_ctx_layout_mode(ctx_, i);
        std::string label = ko ? ko : id;
        if (mode && std::string(mode) == "latin") {
            latinLayouts.emplace_back(id, label);
        } else {
            // Default to hangul for layouts without mode or unknown mode.
            hangulLayouts.emplace_back(id, label);
        }
    }
    config_.hangulLayout.annotation().setLayouts(std::move(hangulLayouts));
    config_.latinLayout.annotation().setLayouts(std::move(latinLayouts));
}

void HunminAdapter::reloadConfig() {
    refreshLayoutList();
    readAsIni(config_, "conf/hunmin.conf");
    /* A stored preference can outlive the data package that enables it. The
     * engine's gate is what decides whether it can be held, so the row's two
     * answers are read first and then the value is pushed and reconciled
     * (issue #176). Order matters: pushAutoswitch() consults the presence this
     * refresh records, so doing it the other way round would reconcile a valid
     * stored ON to OFF on the first load. */
    refreshAutoswitchRow();
    pushAutoswitch(*config_.autoswitch ? 1 : 0);
    applyCandidateSettings();
}

int HunminAdapter::pushAutoswitch(int want) {
    /* With no live layer there is nothing to ask, so the gate answers directly:
     * it is the same answer the option writer gives (issue #169 computes it once
     * per context for exactly this pair of readers). */
    int held = (want && autoswitchDataPresent_) ? 1 : 0;
    instance_->inputContextManager().foreach ([&](InputContext *ic) {
        if (auto *s = state(ic); s && s->hasLayer()) {
            /* The live layer is asked, not assumed: the engine refuses ON where
             * the word list is missing. */
            held = s->applyAutoswitch(want);
        }
        return true;
    });
    if ((held != 0) != *config_.autoswitch) {
        config_.autoswitch.setValue(held != 0);
    }
    return held;
}

void HunminAdapter::recordAutoswitch(int held) {
    const bool value = held != 0;
    if (*config_.autoswitch != value) {
        config_.autoswitch.setValue(value);
    }
}

void HunminAdapter::refreshAutoswitchRow() {
    autoswitchDataPresent_ = ctx_ && hunmin_ctx_autoswitch_data_present(ctx_);
    /* The key is the engine's, and it lives on a LAYER (special_bind), not on the
     * context, so the row reads it from a probe built the way ensureIc() builds
     * one. A rebuilt layer starts from the engine's default table, so the probe
     * answers what a fresh key press would honour -- which is the only thing the
     * row is entitled to advertise. */
    if (ctx_) {
        if (hunmin_buffered_preedit *probe =
                hunmin_buffered_preedit_new(ctx_, config_.hangulLayout->c_str(), config_.latinLayout->c_str(), HUNMIN_COMMIT_AT_BOUNDARY)) {
            applySpecialModsToLayer(probe, config_);
            if (const unsigned chord = hunmin_buffered_preedit_special_chord(probe, HUNMIN_SPECIAL_AUTOSWITCH)) {
                autoswitchChord_ = chord;
            }
            hunmin_buffered_preedit_free(probe);
        }
    }
    config_.autoswitch.annotation().setChord(autoswitchChord_);
    config_.autoswitch.annotation().setDataPresent(autoswitchDataPresent_);
    /* The label's base half is the platform's (docs/SPEC-MODES.md §MODES-key-assignment, ruled
     * 2026-12-13): name the key this desktop actually has configured, so a
     * moved language switch does not leave the row claiming 한/영. */
    config_.autoswitch.annotation().setBaseName(languageKeyName(configuredLanguageKey(instance_->globalConfig().triggerKeys())));
}

void HunminAdapter::setConfig(const fcitx::RawConfig &rawConfig) {
    config_.load(rawConfig, true);
    /* The dialog's tick reaches the engine here and what comes back is what is
     * stored: fcitx5's config surface is the persistence, the engine's option is
     * the one value both surfaces read (ReqMode13's "no second copy"). */
    pushAutoswitch(*config_.autoswitch ? 1 : 0);
    applyCandidateSettings();
    instance_->inputContextManager().foreach ([this](InputContext *ic) {
        state(ic)->reset(); // in-flight composition dropped; layout swaps
        return true; // lazily on the next key (ensureIc)
    });
    safeSaveAsIni(config_, "conf/hunmin.conf");
}

HunminState *HunminAdapter::state(InputContext *ic) { return ic->propertyFor(&factory_); }

} // namespace fcitx

/* Factory export: V1 on every version (issue #322). V1 is the only symbol
 * fcitx5 5.1.7's loader resolves (addonloader_p.h), and 5.1.19's loader tries
 * the V2 name first and falls back to V1 (SharedLibraryFactory, verified
 * against both tags) -- so this one export loads on every fcitx5 from 5.1.7
 * up. V2 is deliberately not exported additionally: a binary built against
 * 5.1.9+ headers links CandidateWord::setComment and cannot run on 5.1.7
 * regardless of its factory symbol, so the dual export would buy no
 * cross-version compatibility the setComment guard does not already decide. */
FCITX_ADDON_FACTORY(fcitx::HunminAdapterFactory);
