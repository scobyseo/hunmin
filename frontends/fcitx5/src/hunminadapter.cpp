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
#include "../../common/candidate/candidate_select_keys.h"
#include "../../common/config/hunmin_config.h"
#include "../../common/special/special_mod.h"
#include "trace/fcitx_trace.h"
#include <hunmin/editor_hint.h>
#include "../../common/suggestion/suggestion_hook.h"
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
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <type_traits>
#include <chrono>
#include <fstream>

namespace fcitx {

namespace {

/* The engine emits conjoining jamo (issue #239); fcitx5 delivers modern
 * precomposed syllables, so every layer string goes through this conversion. */
std::string precomposed(const char *s) {
    char *dup = s ? hunmin_candidate_frontend_precompose_dup(s) : nullptr;
    std::string out = dup ? dup : (s ? s : "");
    free(dup);
    return out;
}

/* The stored special-function modifier overrides (#375, #488): an empty option
 * means "nothing stored", so the engine's ruled default stays in force; the
 * spelling comes from the one shared parser in frontends/common/special.
 * #498/FE26: under syllable commit the automatic-switch modifier is
 * unavailable and must not be seeded as active. */
void applySpecialModsToLayer(hunmin_buffered_preedit *layer, const HunminConfig &cfg) {
    if (!layer)
        return;
    if (std::string(*cfg.commitBehavior) != "syllable") {
        const std::string autoName = *cfg.autoSwitchMod;
        if (const unsigned mods = hunmin_special_mods_from_name(autoName.c_str()))
            hunmin_buffered_preedit_special_bind(layer, HUNMIN_SPECIAL_AUTOSWITCH, mods);
    }
    const std::string voiceName = *cfg.voiceMod;
    if (const unsigned mods = hunmin_special_mods_from_name(voiceName.c_str()))
        hunmin_buffered_preedit_special_bind(layer, HUNMIN_SPECIAL_VOICE, mods);
}

/* #498/FE26: the configurable Hanja/candidate key (2026-10-31 ruling).
 * Default Hangul_Hanja; F9 remains an explicit test/scaffold choice, not the
 * default. Returns FcitxKey_None for an unknown keysym spelling. */
KeySym parseHanjaKeySym(const char *name) {
    if (!name || !*name) return FcitxKey_Hangul_Hanja;
    if (strcmp(name, "F9") == 0) return FcitxKey_F9;
    if (strcmp(name, "Hangul_Hanja") == 0) return FcitxKey_Hangul_Hanja;
    if (strcmp(name, "Control_R") == 0) return FcitxKey_Control_R;
    if (strcmp(name, "Hangul") == 0) return FcitxKey_Hangul;
    if (strcmp(name, "Alt_R") == 0) return FcitxKey_Alt_R;
    if (strncmp(name, "F", 1) == 0) {
        int n = atoi(name + 1);
        if (n >= 1 && n <= 12) return (KeySym)(FcitxKey_F1 + (n - 1));
    }
    return FcitxKey_None;
}

int validateHanjaKey(const char *name) {
    return parseHanjaKeySym(name) != FcitxKey_None;
}

/* One snapshot for the shared evaluator (#498/FE26): the adapter supplies
 * owner answers, never its own dependency predicates. Candidate surface is the
 * host's capability (independent of CandidateEnabled so off -> on is always
 * reachable). Layouts are resolved against the supported data list. */
struct FcitxPrevConfig {
    std::string hangulLayout, latinLayout, hanjaKey, commitBehavior;
    std::string autoSwitchMod, voiceMod, candidateSelectKeys;
    int candidateMax = 2, candidateListMax = 0, candidateMinMarginMilli = 0;
    bool candidateEnabled = true, candidateShowExact = false;
    bool candidateGuardDist0 = true, candidateGuardSuppressValid = false;
    bool candidateEditRadius = true, autoswitch = false, suggestionRecord = false;
};

FcitxPrevConfig capturePrevConfig(const HunminConfig &cfg) {
    FcitxPrevConfig p;
    p.hangulLayout = *cfg.hangulLayout;
    p.latinLayout = *cfg.latinLayout;
    p.hanjaKey = *cfg.HanjaKey;
    p.commitBehavior = *cfg.commitBehavior;
    p.autoSwitchMod = *cfg.autoSwitchMod;
    p.voiceMod = *cfg.voiceMod;
    p.candidateSelectKeys = *cfg.CandidateSelectKeys;
    p.candidateMax = *cfg.CandidateMax;
    p.candidateListMax = *cfg.CandidateListMax;
    p.candidateMinMarginMilli = *cfg.CandidateMinMarginMilli;
    p.candidateEnabled = *cfg.CandidateEnabled;
    p.candidateShowExact = *cfg.CandidateShowExact;
    p.candidateGuardDist0 = *cfg.CandidateGuardDist0;
    p.candidateGuardSuppressValid = *cfg.CandidateGuardSuppressValid;
    p.candidateEditRadius = *cfg.CandidateEditRadius;
    p.autoswitch = *cfg.autoswitch;
    p.suggestionRecord = *cfg.SuggestionRecord;
    return p;
}

const char *resolveSupported(const std::string &stored, const char *const *list, int n,
                             const char *def) {
    for (int i = 0; i < n; ++i)
        if (list[i] && stored == list[i]) return list[i];
    for (int i = 0; i < n; ++i)
        if (list[i] && strcmp(list[i], def) == 0) return list[i];
    return (n > 0 && list[0]) ? list[0] : def;
}

hunmin_cfg_snapshot configSnapshot(hunmin_ctx *ctx, const HunminConfig &cfg,
                                   const char *active_hangul, const char *active_latin,
                                   int *reason_state) {
    hunmin_cfg_snapshot snap = {};
    static const char *h_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    static const char *l_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    int hn = 0, ln = 0;
    if (ctx) {
        const int n = hunmin_ctx_layout_count(ctx);
        for (int i = 0; i < n && hn < HUNMIN_CONFIG_MAX_LAYOUTS &&
                        ln < HUNMIN_CONFIG_MAX_LAYOUTS; ++i) {
            if (!hunmin_ctx_layout_supported(ctx, i)) continue;
            const char *id = hunmin_ctx_layout_id(ctx, i);
            const char *mode = hunmin_ctx_layout_mode(ctx, i);
            if (!id || !mode) continue;
            if (strcmp(mode, "hangul") == 0 && hn < HUNMIN_CONFIG_MAX_LAYOUTS)
                h_ids[hn++] = id;
            else if (strcmp(mode, "latin") == 0 && ln < HUNMIN_CONFIG_MAX_LAYOUTS)
                l_ids[ln++] = id;
        }
    }
    const std::string stored_h = active_hangul ? active_hangul : *cfg.hangulLayout;
    const std::string stored_l = active_latin ? active_latin : *cfg.latinLayout;
    static std::string resolved_h_storage, resolved_l_storage;
    resolved_h_storage = resolveSupported(stored_h, h_ids, hn, "sin3-p2");
    resolved_l_storage = resolveSupported(stored_l, l_ids, ln, "us-qwerty");
    snap.hangul_layouts = h_ids;
    snap.hangul_layout_count = hn;
    snap.latin_layouts = l_ids;
    snap.latin_layout_count = ln;
    snap.resolved_hangul = resolved_h_storage.c_str();
    snap.resolved_latin = resolved_l_storage.c_str();
    snap.layout_data_missing = (ctx == nullptr || hn == 0 || ln == 0) ? 1 : 0;
    snap.autoswitch_data_status = ctx ? hunmin_ctx_autoswitch_data_status(ctx)
                                      : HUNMIN_AUTOSWITCH_DATA_ERROR;
    const char *cand_layout = snap.resolved_hangul;
    snap.candidate_data_status = ctx
        ? hunmin_ctx_candidate_data_status(ctx, "physical", cand_layout)
        : HUNMIN_CANDIDATE_DATA_ERROR;
    /* Host capability: fcitx5 always presents candidates; CandidateEnabled is a
     * user preference, never the capability answer. */
    snap.candidate_surface_present = 1;
    snap.selection_key_surface = 1;
    snap.commit_syllable = std::string(*cfg.commitBehavior) == "syllable" ? 1 : 0;
    snap.voice_capability = 0; /* fcitx5 has no voice recorder (FE26 host exception) */
#ifdef HUNMIN_SUGGESTION_RECORD
    snap.record_build = 1;
#else
    snap.record_build = 0;
#endif
    snap.keypad_feature_present = 0;
    snap.live_host_state_known = 1;
    snap.enforce_live_host = 0;
    snap.env_record_override = -1;
    snap.env_autoswitch = -1;
    const char *env = getenv("HUNMIN_SUGGESTION_ENABLED");
    if (env && *env) snap.env_record_override = strcmp(env, "0") == 0 ? 0 : 1;
    const char *eh = getenv("HUNMIN_FCITX_HANGUL_LAYOUT");
    if (eh && *eh) snap.env_hangul_layout = eh;
    /* Selection-key conflict against the configured Hanja key (F1..F12). */
    const KeySym hanjaSym = parseHanjaKeySym(cfg.HanjaKey->c_str());
    int hk[1] = {0};
    int hs[1] = {0};
    if (hanjaSym >= FcitxKey_F1 && hanjaSym <= FcitxKey_F12) {
        hk[0] = HUNMIN_CANDIDATE_SELECT_NAMED_BASE + (int)HUNMIN_KEY_F1 +
                (int)(hanjaSym - FcitxKey_F1);
        int idx = -1;
        if (hunmin_config_selection_keys_conflict(cfg.CandidateSelectKeys->c_str(), hk, hs, 1,
                                                  &idx) >= 0) {
            snap.selection_key_conflict = 1;
            snap.selection_conflict_owner = "hanja_key";
        }
    }
    (void)reason_state;
    return snap;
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
    {FcitxKey_F1, HUNMIN_KEY_F1},
    {FcitxKey_F2, HUNMIN_KEY_F2},
    {FcitxKey_F3, HUNMIN_KEY_F3},
    {FcitxKey_F4, HUNMIN_KEY_F4},
    {FcitxKey_F5, HUNMIN_KEY_F5},
    {FcitxKey_F6, HUNMIN_KEY_F6},
    {FcitxKey_F7, HUNMIN_KEY_F7},
    {FcitxKey_F8, HUNMIN_KEY_F8},
    {FcitxKey_F9, HUNMIN_KEY_F9},
    {FcitxKey_F10, HUNMIN_KEY_F10},
    {FcitxKey_F11, HUNMIN_KEY_F11},
    {FcitxKey_F12, HUNMIN_KEY_F12},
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
static void candCursorChanged(void *user);
static int candHanjaActive(void *user);
static int candHanjaCommit(void *user, int row);
static int candHanjaStep(void *user, int direction);
static void candHanjaFinish(void *user);
static void candHanjaClose(void *user);
static int candHanjaOpen(void *user);
static void candHanjaResetMetadata(void *user);
static int candApplyLanguage(void *user, int language);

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
    HunminCandidateWord(Text text, Text comment, int row);

    void select(InputContext *inputContext) const override;

    /* The gloss, kept here on EVERY version: below 5.1.9 CandidateWord has
     * no comment slot at all, and updateUI() reads this to publish the
     * cursor's gloss through auxDown instead (issue #322). */
    const Text &gloss() const { return comment_; }

private:
    int row_ = -1;
    Text comment_;
};

struct HunminMixedShared {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::pair<uint64_t, hunmin_mixed_request *>> queue;
    std::unordered_set<uint64_t> cancelled;
    std::thread thread;
    bool threadStarted = false;
    bool stop = false;
    bool alive = true;
    hunmin_candidate_frontend *cf = nullptr;
    std::function<void(std::function<void()>)> post;
};

static void hunminMixedWorkerLoop(std::shared_ptr<HunminMixedShared> sh) {
    for (;;) {
        std::pair<uint64_t, hunmin_mixed_request *> job{};
        bool skip = false;
        {
            std::unique_lock<std::mutex> lk(sh->mu);
            sh->cv.wait(lk, [&]() { return sh->stop || !sh->queue.empty(); });
            if (sh->stop) break;
            job = sh->queue.front();
            sh->queue.pop_front();
            if (sh->cancelled.erase(job.first) > 0) skip = true;
        }
        if (skip) {
            hunmin_buffered_preedit_candidate_mixed_request_release(job.second);
            continue;
        }
        int rc = 1;
        bool stopped_or_cancelled = false;
        while (rc == 1) {
            bool stop = false, cancelled = false;
            {
                std::lock_guard<std::mutex> lk(sh->mu);
                stop = sh->stop;
                cancelled = sh->cancelled.count(job.first) > 0;
            }
            if (stop || cancelled) {
                stopped_or_cancelled = true;
                break;
            }
            rc = hunmin_buffered_preedit_candidate_mixed_request_compute(job.second, 4);
        }
        if (rc == 2 && !stopped_or_cancelled) {
            /* Production worker -> shared POST_OWNER hook bridge: the host's
             * post_owner hook enqueues the owner callback; it owns the
             * scheduler ref once the bridge returns 1. */
            hunmin_candidate_frontend *cf = nullptr;
            {
                std::lock_guard<std::mutex> lk(sh->mu);
                if (sh->alive && !sh->stop &&
                    sh->cancelled.erase(job.first) == 0)
                    cf = sh->cf;
            }
            int posted = cf
                ? hunmin_candidate_frontend_mixed_post_owner(
                      cf, job.first, job.second)
                : 0;
            if (!posted)
                hunmin_buffered_preedit_candidate_mixed_request_release(job.second);
        } else {
            {
                std::lock_guard<std::mutex> lk(sh->mu);
                sh->cancelled.erase(job.first);
            }
            hunmin_buffered_preedit_candidate_mixed_request_release(job.second);
        }
    }
}

class HunminState : public InputContextProperty {
public:
    HunminState(HunminAdapter *engine, InputContext *ic) : engine_(engine), ic_(ic) {
        hunmin_candidate_host host = {this, candDeliver, candWindowChanged, candHanjaActive,
            candHanjaCommit, candHanjaStep, candHanjaFinish, candHanjaClose, candHanjaOpen, 10, 0, 0, 0};
        host.cursor_changed = candCursorChanged;
        host.hanja_reset_metadata = candHanjaResetMetadata;
        host.apply_language = candApplyLanguage;
        cand_ = hunmin_candidate_frontend_new("fcitx5", &host);
        mixed_ = std::make_shared<HunminMixedShared>();
        mixed_->cf = cand_;
        mixed_->post = [engine = engine_](std::function<void()> fn) {
            engine->postMixedEvent(std::move(fn));
        };
        hunmin_candidate_mixed_hooks mh{};
        mh.user = this;
        mh.submit = &HunminState::mixedSubmit;
        mh.cancel = &HunminState::mixedCancel;
        mh.post_owner = &HunminState::mixedPostOwner;
        mh.ui_refresh = &HunminState::mixedUiRefresh;
        if (cand_) hunmin_candidate_frontend_set_mixed_hooks(cand_, &mh);
    }

    ~HunminState() override {
        if (mixed_) {
            std::lock_guard<std::mutex> lk(mixed_->mu);
            mixed_->alive = false;
        }
        /* Invalidate/cancel the shared pending request while cf is still alive
         * for an in-flight worker bridge call, then join before freeing cf.
         * HunminState teardown is not a temporary focus loss: unhook the layer
         * first, and let hunmin_candidate_frontend_free() settle any open FE25
         * suggestion round as unknown before freeing (FE23/FE25 implicit
         * teardown). This destructor never commits the composing word. */
        if (cand_) hunmin_candidate_frontend_bind_layer(cand_, nullptr);
        stopMixed();
        if (cand_) {
            hunmin_candidate_frontend_set_mixed_hooks(cand_, nullptr);
            hunmin_candidate_frontend_free(cand_);
            cand_ = nullptr;
        }
        if (legacySuggest_) {
            hunmin_suggest_state_free(legacySuggest_);
            legacySuggest_ = nullptr;
        }
        if (preedit_) hunmin_buffered_preedit_free(preedit_);
        hunmin_conversion_free(conversion_);
    }

    static int mixedSubmit(void *user, uint64_t job, hunmin_mixed_request *req) {
        auto *st = static_cast<HunminState *>(user);
        if (!st || !st->mixed_ || !req) return 0;
        auto sh = st->mixed_;
        /* Scheduler ref was retained by the shared glue before submit; on
         * return 0 the glue releases it, on return 1 the worker owns it. */
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            if (!sh->stop && sh->alive) {
                if (!sh->threadStarted) {
                    try {
                        sh->thread = std::thread([sh]() { hunminMixedWorkerLoop(sh); });
                        sh->threadStarted = true;
                    } catch (...) {
                        sh->threadStarted = false;
                    }
                }
                if (sh->threadStarted) {
                    sh->queue.emplace_back(job, req);
                    ok = true;
                }
            }
        }
        if (!ok)
            return 0;
        sh->cv.notify_one();
        return 1;
    }
    static void mixedCancel(void *user, uint64_t job) {
        auto *st = static_cast<HunminState *>(user);
        if (!st || !st->mixed_) return;
        auto sh = st->mixed_;
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            sh->cancelled.insert(job);
        }
        sh->cv.notify_all();
    }
    static int mixedPostOwner(void *user, uint64_t job,
                              hunmin_mixed_request *req) {
        auto *st = static_cast<HunminState *>(user);
        if (!st || !st->mixed_ || !req) return 0;
        auto sh = st->mixed_;
        std::function<void(std::function<void()>)> post;
        hunmin_candidate_frontend *cf = nullptr;
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            if (!sh->alive || !sh->post) return 0;
            if (sh->cancelled.erase(job) > 0) return 0;
            post = sh->post;
            cf = sh->cf;
        }
        if (!post || !cf) return 0;
        auto shCopy = sh;
        try {
            post([shCopy, cf, job, req]() {
                bool live = false;
                {
                    std::lock_guard<std::mutex> lk(shCopy->mu);
                    live = shCopy->alive &&
                           shCopy->cancelled.erase(job) == 0;
                }
                if (live)
                    hunmin_candidate_frontend_mixed_complete(cf, job, req);
                hunmin_buffered_preedit_candidate_mixed_request_release(req);
            });
        } catch (...) {
            return 0;
        }
        return 1;
    }
    static void mixedUiRefresh(void *user, uint64_t epoch) {
        (void)epoch;
        auto *st = static_cast<HunminState *>(user);
        if (!st || !st->cand_) return;
        const int open = hunmin_candidate_view_count(hunmin_candidate_frontend_view(st->cand_)) > 0;
        st->candidateWindowChanged(open ? 1 : 0);
    }
    void stopMixed() {
        auto sh = mixed_;
        if (!sh) return;
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            sh->alive = false;
            sh->stop = true;
        }
        sh->cv.notify_all();
        std::thread th;
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            if (sh->threadStarted) {
                th = std::move(sh->thread);
                sh->threadStarted = false;
            }
        }
        if (th.joinable()) th.join();
        std::deque<std::pair<uint64_t, hunmin_mixed_request *>> queued;
        {
            std::lock_guard<std::mutex> lk(sh->mu);
            queued.swap(sh->queue);
            sh->cancelled.clear();
        }
        for (auto &j : queued)
            hunmin_buffered_preedit_candidate_mixed_request_release(j.second);
    }

    bool candidateViewActive() const { return hunmin_candidate_view_count(hunmin_candidate_frontend_view(cand_)) > 0; }
    int fillSuggestionRows(int n) { return hunmin_candidate_frontend_fill_suggest_rows(cand_, engine_->ctx(), n, 1); }
    void candidateWindowChanged(int open) {
        if (open) updateCandidateList();
        else { candidateReverse_ = false; ic_->inputPanel().setCandidateList(nullptr); }
        updateUI();
    }
    void candidateCursorChanged() {
        const int target = hunmin_candidate_view_cursor(hunmin_candidate_frontend_view(cand_));
        auto cur = ic_->inputPanel().candidateList();
        if (auto *m = cur ? cur->toCursorMovable() : nullptr) {
            while (cur->cursorIndex() < target) m->nextCandidate();
            while (cur->cursorIndex() > target) m->prevCandidate();
        } else updateCandidateList();
        updateUI();
    }
    void deliverCandidateCommit(const char *text) { if (text && *text) ic_->commitString(text); }
    void applyCandidateConfig() {
        if (!cand_) return;
        const auto &cfg = engine_->config();
        /* The per-profile item Layout is the layer's real layout; the global
         * HangulLayout option is only its fallback. The candidate frontend's
         * FE25 `lay` and layout preparation must use the layout actually in
         * use, not the fallback default (#462 live-stack measurement). */
        const std::string hangul = layout_.empty() ? *cfg.hangulLayout : layout_;
        hunmin_candidate_frontend_set_hangul_layout(cand_, hangul.c_str());
        hunmin_candidate_frontend_set_latin_layout(cand_, cfg.latinLayout->c_str());
        hunmin_candidate_options opts;
        hunmin_candidate_options_defaults(&opts);
        opts.enabled = *cfg.CandidateEnabled ? 1 : 0;
        opts.shown_max = static_cast<int>(*cfg.CandidateMax);
        opts.has_list_max = *cfg.CandidateListMax > 0 ? 1 : 0;
        opts.list_max = static_cast<int>(*cfg.CandidateListMax);
        opts.show_exact = *cfg.CandidateShowExact ? 1 : 0;
        opts.min_margin_milli = static_cast<int>(*cfg.CandidateMinMarginMilli);
        opts.guard_dist0 = *cfg.CandidateGuardDist0 ? 1 : 0;
        opts.guard_suppress_valid = *cfg.CandidateGuardSuppressValid ? 1 : 0;
        opts.edit_radius = *cfg.CandidateEditRadius ? 1 : 0;
        opts.surface = 0;
#ifdef HUNMIN_SUGGESTION_RECORD
        opts.suggestion_record = *cfg.SuggestionRecord ? 1 : 0;
#else
        opts.suggestion_record = 0;
#endif
        opts.select_keys = cfg.CandidateSelectKeys->c_str();
        if (!hunmin_candidate_frontend_apply_options(cand_, &opts, cfg.latinLayout->c_str()))
            FCITX_WARN() << "hunmin: invalid CandidateSelectKeys, using default";
    }
    /* Shared glue applies a choose-origin local judgement only after delivery
     * and FE25 kept settlement; this adapter performs the existing mode-switch
     * half (layer slot + boundary commit + UI refresh) for either direction. */
    int applyCandidateLanguage(int language) {
        if (!preedit_ || hunmin_buffered_preedit_language(preedit_) == language) return 0;
        HUNMIN_FCITX_TRACE_JUDGED(language);
        hunmin_key_result out{};
        if (!hunmin_buffered_preedit_toggle_language(preedit_, &out)) return 0;
        const std::string boundary = precomposed(out.commit);
        if (!boundary.empty()) deliverCandidateCommit(boundary.c_str());
        FCITX_INFO() << "hunmin: autoswitch -> " << hunmin_buffered_preedit_layout_id(preedit_);
        updateUI();
        return 1;
    }
    int commitCandidateRow(int row) {
        const auto *v = hunmin_candidate_frontend_view(cand_);
        if (!v || row < 0 || row >= hunmin_candidate_view_count(v)) return -1;
        candidateStillActive_ = 0;
        commitCandidate(std::string(hunmin_candidate_view_text(v, row)), hunmin_candidate_view_consumed(v, row));
        return candidateStillActive_;
    }
    int stepHanja(int direction) {
        return hunmin_candidate_frontend_hanja_step(cand_, engine_->ctx(), direction);
    }
    void selectRow(int row) { (void)hunmin_candidate_frontend_select_row(cand_, row); updateUI(); }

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
            if (!conversion_) conversion_ = hunmin_conversion_new(engine_->ctx());
            if (!conversion_) return false;
            if (hunmin_candidate_frontend_hanja_begin_conversion(
                    cand_, engine_->ctx(), conversion_, shown.c_str(), 1) <= 0)
                return false;
            candidateSource_ = shown;
            return true;
        }
        /* FE22 reverse selection is capability-gated (I9). */
        if (!ic_->capabilityFlags().test(CapabilityFlag::SurroundingText)) return false;
        const SurroundingText &sur = ic_->surroundingText();
        const std::string selected = sur.isValid() ? sur.selectedText() : std::string();
        if (selected.empty()) return false;
        const int n = hunmin_suggest_reverse(engine_->ctx(), selected.c_str());
        if (n <= 0 || fillSuggestionRows(n) <= 0) return false;
        candidateReverse_ = true; candidateSource_ = selected;
        return true;
    }
    void updateCandidateList();
    bool candidateActive() const { return hunmin_candidate_frontend_candidates_open(cand_) != 0; }

    void commitCandidate(const std::string &text, int consumed) {
        candidateStillActive_ = 0;
        if (candidateReverse_) {
            const SurroundingText &sur = ic_->surroundingText();
            const bool readable = ic_->capabilityFlags().test(CapabilityFlag::SurroundingText) && sur.isValid();
            const std::string selected = readable ? sur.selectedText() : std::string();
            if (!readable || selected.empty() || selected != candidateSource_) return;
            const unsigned int cursor = sur.cursor(), anchor = sur.anchor();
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
        if (!preedit_ || !conversion_) return;
        const int n = hunmin_candidate_frontend_hanja_select_rows(
            cand_, engine_->ctx(), conversion_, text.c_str(), consumed, 1);
        if (n < 0) return;
        if (n == 0) { deliverFinishedConversion(); return; }
        candidateSource_ = precomposed(hunmin_conversion_round(conversion_));
        candidateStillActive_ = 1;
    }
    void deliverFinishedConversion() {
        const std::string shown = conversionDisplay();
        if (preedit_) hunmin_buffered_preedit_reset(preedit_);
        if (conversion_) hunmin_conversion_cancel(conversion_);
        candidateReverse_ = false;
        candidateSource_.clear();
        if (!shown.empty()) ic_->commitString(shown.c_str());
    }
    void finishConversion() {
        if (!preedit_ || !conversionActive()) return;
        hunmin_conversion_finish(conversion_);
        deliverFinishedConversion();
    }
    void cancelConversion() {
        if (conversion_) hunmin_conversion_cancel(conversion_);
        candidateReverse_ = false;
        candidateSource_.clear();
    }
    bool conversionActive() const { return conversion_ && hunmin_conversion_active(conversion_); }
    std::string conversionDisplay() const {
        return conversion_ ? precomposed(hunmin_conversion_display(conversion_)) : std::string();
    }

    void keyEvent(const std::string &layout, KeyEvent &keyEvent) {
        ensureIc(layout);
        if (!preedit_) {
            return; // bad layout id: key passes through to the client
        }
        HUNMIN_FCITX_TRACE_RESET();

        auto sym = keyEvent.key().sym();
        if (sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R) {
            HUNMIN_FCITX_TRACE_RAW(static_cast<uint32_t>(sym), 0, preedit_);
            return;
        }

        // CapsLock. Note key() cannot be used here: Key::normalize() rebuilds
        // states_ down to Ctrl/Alt/Super/Mod3 and drops CapsLock entirely, so
        // the normalized key reports sym='k' with no CapsLock bit. rawKey()
        // keeps it. The uppercase sym still arrives there, so feed the layout
        // the unshifted form and expose P via the caps option (SPEC-P2.md).
        const bool caps = keyEvent.rawKey().states().test(KeyState::CapsLock);
        if (caps && sym >= 'A' && sym <= 'Z') {
            sym = static_cast<KeySym>(sym + 'a' - 'A');
        }

        /* The configured Hanja/candidate key (2026-10-31 ruling; default
         * Hangul_Hanja, F9 only a test scaffold) opens the Hanja window for the
         * current preedit (P3): presentation stays here. Consumption is
         * conditional on candidates, not on what the engine thought -- an open
         * window closes, a preedit with candidates opens one, and anything
         * else returns unconsumed so the key reaches the client. */
        const KeySym hanjaSym = parseHanjaKeySym(engine_->config().HanjaKey->c_str());
        if (hanjaSym != FcitxKey_None && sym == hanjaSym) {
            const bool hanjaOpen = conversionActive() || candidateActive();
            HUNMIN_FCITX_TRACE_RAW(static_cast<uint32_t>(sym), hanjaOpen ? 1 : 0, preedit_);
            if (hunmin_candidate_frontend_toggle_hanja(cand_)) keyEvent.filterAndAccept();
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
        const uint32_t shift_state = states.test(KeyState::Shift) ? 1u : 0u;
        if (ev.id != HUNMIN_KEY_TEXT) {
            /* Named keys carry id only; base stays 0 (#308). Shift is still
             * captured for named selection bindings (Shift+F1..). */
            ev.base = 0;
            ev.shift = shift_state;
        } else if (sym == FcitxKey_BackSpace) {
            // 0x08 is BackSpace, the same convention as libhangul/goldens.
            ev.base = 0x08;
            ev.shift = 0;
        } else {
            /* Shared canonical printable normalization (#308): uppercase and
             * shifted US punctuation resolve to the unshifted base + shift. */
            uint32_t base = 0, shift = 0;
            if (sym >= 0 && sym <= 0x10FFFF &&
                hunmin_candidate_select_normalize_key(
                    static_cast<uint32_t>(sym), shift_state, &base, &shift)) {
                ev.base = base;
                ev.shift = shift;
            } else {
                ev.base = 0;
                ev.shift = shift_state;
            }
        }
        ev.candidates_open = hunmin_candidate_frontend_candidates_open(cand_) ? 1 : 0;

        hunmin_key_action action = hunmin_buffered_preedit_classify(preedit_, &ev);
        if (action == HUNMIN_KEY_CANDIDATE_SELECT) {
            if (hunmin_candidate_frontend_handle_select_key_event(cand_, &ev)) {
                updateUI(); keyEvent.filterAndAccept(); return;
            }
            ev.candidates_open = hunmin_candidate_frontend_candidates_open(cand_) ? 1 : 0;
            action = hunmin_buffered_preedit_classify(preedit_, &ev);
        }
        if (action == HUNMIN_KEY_CANDIDATE) {
            const int handled = hunmin_candidate_frontend_handle_candidate_key(cand_, &ev);
            if (handled == 2) {
                ev.candidates_open = hunmin_candidate_frontend_candidates_open(cand_) ? 1 : 0;
                action = hunmin_buffered_preedit_classify(preedit_, &ev);
            } else {
                HUNMIN_FCITX_TRACE_KEY(&ev, preedit_, "", "", handled != 0);
                updateUI();
                if (handled) keyEvent.filterAndAccept();
                return;
            }
        }

        if (action == HUNMIN_KEY_BOUNDARY_PASS) {
            /* A chord, or a key the platform mapped to nothing: the layer's
             * boundary is where the word is finished, and the key belongs to
             * the client. The same flush + pass this adapter used to spell out
             * in two separate branches. */
            HUNMIN_FCITX_TRACE_KEY(&ev, preedit_, "", "", 0);
            if (conversionActive()) finishConversion();
            hunmin_candidate_frontend_suspend(cand_, 0);
            hunmin_candidate_frontend_boundary(cand_, hunmin_buffered_preedit_candidate_typed_word(preedit_));
            flush(); updateUI(); return;
        }
        /* HUNMIN_KEY_LANGUAGE_TOGGLE is unreachable here: fcitx5 owns its own
         * trigger, so this adapter always reports language_key = 0. 짠4's shared
         * action is what removes that asymmetry. */

        // Any other key closes an open window and falls through, so typing
        // continues where the user left off instead of being swallowed by an
        // invisible window. A conversion is ended first, keeping what is
        // shown (FE21), so the key acts on text that is actually there.
        const hunmin_candidate_owner ownerBefore = hunmin_candidate_view_owner(hunmin_candidate_frontend_view(cand_));
        if (conversionActive()) finishConversion();
        if (ownerBefore == HUNMIN_CANDIDATE_OWNER_HANJA) {
            hunmin_candidate_frontend_suspend(cand_, 0); hunmin_candidate_frontend_clear_view(cand_);
        } else hunmin_candidate_frontend_hide_view(cand_);

        /* The shared layer owns consumption, commit and preedit for every
         * frontend (docs/DESIGN-FRONTEND.md 짠5); this adapter keeps no buffer
         * of its own, and the user's CommitBehavior reaches it as an option. */
        const int langBefore = hunmin_buffered_preedit_language(preedit_);
        hunmin_buffered_preedit_set_option(preedit_, "caps", caps ? 1 : 0);
        hunmin_key_result out{};
        const bool used = hunmin_buffered_preedit_process_key(preedit_, ev.base, ev.shift, &out) != 0;
        if (used && ev.id == HUNMIN_KEY_TEXT && ev.base)
            hunmin_candidate_frontend_live_key(cand_, ev.base);
        /* Both strings are borrowed until the next hunmin_* call, and
         * applyJudgement() below makes two of them (take_judgement, then a
         * possible toggle that re-creates the ic). On a boundary key that both
         * delivers a word and switches language, reading `out.commit` after
         * that yields nothing -- measured with `hello` + a switch, the word
         * vanished from the client. Copy first. */
        const std::string rawDelivered = out.commit ? out.commit : "";
        const std::string justDelivered = precomposed(out.commit), justComposing = precomposed(out.preedit);
        /* The judgement belongs to the word that just ended: ask before
         * anything else can start the next word. Its text joins the same
         * delivery after the word (ReqMode10: the word is already the judged
         * language, nothing is rewritten). */
        const std::string switched = applyJudgement();

        const std::string delivered = justDelivered + switched;
        if (!delivered.empty()) {
            ic_->commitString(delivered.c_str());
        }
        const int langAfter = hunmin_buffered_preedit_language(preedit_);
        const char *tw = hunmin_buffered_preedit_candidate_typed_word(preedit_);
        const bool wordEnded = (!tw || !*tw);
        const char *observed = wordEnded ? (rawDelivered.empty() ? "" : rawDelivered.c_str()) : tw;
        const int refreshReason = (used && ev.base == 0x08)
            ? HUNMIN_CANDIDATE_REFRESH_RESTORED : HUNMIN_CANDIDATE_REFRESH_NORMAL;
        hunmin_candidate_frontend_after_feed_reason(cand_, observed, wordEnded,
                                                   langAfter != langBefore, refreshReason);
        HUNMIN_FCITX_TRACE_KEY(&ev, preedit_, delivered.c_str(), justComposing.c_str(), used);
        updateUI();
        // Only consume what the layer actually took: a declined key belongs to
        // the client (docs/DESIGN-FRONTEND.md Part B 짠5 rule 3).
        if (used) {
            keyEvent.filterAndAccept();
        }
    }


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
        HUNMIN_FCITX_TRACE_JUDGED(judged);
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
        clearLegacySuggestSnapshot();
        cancelConversion();
        candidateStillActive_ = 0;
        if (preedit_) hunmin_buffered_preedit_reset(preedit_);
        hunmin_candidate_frontend_reset_local(cand_);
        updateUI();
    }

    /* FE23 temporary focus/app switch: keep the layer, its #509 BackSpace
     * snapshot stack, conversion/candidate/round and context state for this
     * InputContext; clear only the published presentation so fcitx5 core's
     * focus-out path has no client preedit to commit and the unfocused editor
     * shows no stale overlay. The matching focusResume republishes it. */
    void focusSuspend() {
        if (legacySuggest_) {
            hunmin_suggest_state_free(legacySuggest_);
            legacySuggest_ = nullptr;
        }
        if (preedit_ && engine_) {
            legacySuggest_ = hunmin_suggest_state_save(engine_->ctx());
        }
        ic_->inputPanel().setClientPreedit(Text());
        ic_->inputPanel().setPreedit(Text());
        ic_->inputPanel().setCandidateList(nullptr);
#ifndef HUNMIN_FCITX_CANDIDATE_COMMENT
        ic_->inputPanel().setAuxDown(Text());
#endif
        ic_->updatePreedit();
        ic_->updateUserInterface(UserInterfaceComponent::InputPanel);
    }

    void focusResume() {
        if (!preedit_) return;
        if (engine_) {
            if (legacySuggest_) {
                hunmin_suggest_state_restore(engine_->ctx(), legacySuggest_);
                hunmin_suggest_state_free(legacySuggest_);
                legacySuggest_ = nullptr;
            } else {
                hunmin_suggest_cancel(engine_->ctx());
            }
        }
        if (hunmin_candidate_view_count(hunmin_candidate_frontend_view(cand_)) > 0)
            updateCandidateList();
        updateUI();
    }

    void clearLegacySuggestSnapshot() {
        if (legacySuggest_) {
            hunmin_suggest_state_free(legacySuggest_);
            legacySuggest_ = nullptr;
        }
    }

    /* Explicit reset/deactivate: settle the open round with the observed
     * delivered word, close the view, clear the context ring, then reset the
     * layer. (FE23 explicit teardown; temporary focus loss uses focusSuspend.) */
    void focusChange() {
        clearLegacySuggestSnapshot();
        if (!preedit_) { hunmin_candidate_frontend_reset_local(cand_); updateUI(); return; }
        if (conversionActive()) finishConversion();
        const char *flushed = hunmin_buffered_preedit_commit_word(preedit_);
        const std::string observed = flushed ? flushed : "", shown = precomposed(observed.c_str());
        hunmin_candidate_frontend_focus_clear(cand_, observed.c_str());
        if (!shown.empty()) {
            HUNMIN_FCITX_TRACE_FLUSH(shown.c_str());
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
            HUNMIN_FCITX_TRACE_FLUSH(s.c_str());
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
            if (conversionActive()) finishConversion();
            hunmin_candidate_frontend_layer_rebuild(cand_);
            flush();
            hunmin_candidate_frontend_bind_layer(cand_, nullptr);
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
            applyCandidateConfig();
            HUNMIN_FCITX_TRACE_SET_LAYOUT(preedit_, latin.c_str());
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
                /* FE23: mark the client preedit DontCommit so
                 * fcitx5 core does not commit it on focus-out before this
                 * adapter can preserve the same editor's composing work;
                 * focusSuspend clears the presentation and focusResume
                 * publishes it again on return. */
                text.append(shown, useClient ? TextFormatFlag::DontCommit
                                             : TextFormatFlag::NoFlag);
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
            /* Only the Hanja conversion list carries a gloss (FE21). The
             * FE24 completion/correction list has no gloss, so it must never
             * publish the Hanja gloss slot. */
            const hunmin_candidate_view *v = hunmin_candidate_frontend_view(cand_);
            if (v && hunmin_candidate_view_owner(v) == HUNMIN_CANDIDATE_OWNER_HANJA) {
                const int idx = list->cursorIndex();
                const auto *word = (idx >= 0 && idx < list->size()) ? dynamic_cast<const HunminCandidateWord *>(&list->candidate(idx)) : nullptr;
                if (word) { aux = word->gloss(); }
            }
        }
        ic_->inputPanel().setAuxDown(aux);
#endif
        ic_->updatePreedit();
        ic_->updateUserInterface(UserInterfaceComponent::InputPanel);
    }

    HunminAdapter *engine_;
    InputContext *ic_;
    hunmin_buffered_preedit *preedit_ = nullptr;
    hunmin_suggest_state *legacySuggest_ = nullptr;
    int policy_ = -1; /* HUNMIN_COMMIT_*, the policy preedit_ was built with */
    std::string layout_;
    hunmin_candidate_frontend *cand_ = nullptr;
    std::shared_ptr<HunminMixedShared> mixed_;
    int candidateStillActive_ = 0;
    bool candidateReverse_ = false;
    std::string candidateSource_;
    /* FE21 conversion session (issue #303): the core owns the split; the
     * layer still holds the round's Hangul, so cancel touches no client text. */
    hunmin_conversion *conversion_ = nullptr;
};

static void candDeliver(void *u, const char *t) { static_cast<HunminState *>(u)->deliverCandidateCommit(t); }
static void candWindowChanged(void *u, int o) { static_cast<HunminState *>(u)->candidateWindowChanged(o); }
static void candCursorChanged(void *u) { static_cast<HunminState *>(u)->candidateCursorChanged(); }
static int candHanjaActive(void *u) { return static_cast<HunminState *>(u)->conversionActive() ? 1 : 0; }
static int candHanjaCommit(void *u, int r) { return static_cast<HunminState *>(u)->commitCandidateRow(r); }
static int candHanjaStep(void *u, int d) { return static_cast<HunminState *>(u)->stepHanja(d); }
static void candHanjaFinish(void *u) { static_cast<HunminState *>(u)->finishConversion(); }
static void candHanjaClose(void *u) { static_cast<HunminState *>(u)->cancelConversion(); }
static int candHanjaOpen(void *u) { return static_cast<HunminState *>(u)->openCandidates() ? 1 : 0; }
static void candHanjaResetMetadata(void *u) { static_cast<HunminState *>(u)->cancelConversion(); }
static int candApplyLanguage(void *u, int language) {
    return static_cast<HunminState *>(u)->applyCandidateLanguage(language);
}

HunminCandidateWord::HunminCandidateWord(Text text, Text comment, int row)
    : CandidateWord(std::move(text)), row_(row), comment_(std::move(comment)) {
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
        if (row_ >= 0) hunmin->selectRow(row_);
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
    if (count <= 0) { ic_->inputPanel().setCandidateList(nullptr); return; }
    auto list = std::make_unique<CommonCandidateList>();
    for (int i = 0; i < count; i++) {
        const char *t = hunmin_candidate_view_text(v, i);
        list->append(std::make_unique<HunminCandidateWord>(
            Text(t), Text(hunmin_candidate_view_detail(v, i)), i));
    }
    list->setPageSize(count < kMaxCandidatePageSize ? count : kMaxCandidatePageSize);
    list->setGlobalCursorIndex(hunmin_candidate_view_cursor(v));
    list->setLayoutHint(CandidateLayoutHint::Vertical);
    ic_->inputPanel().setCandidateList(std::move(list));
}

int HunminAdapter::specialSupports(void *user, hunmin_special_function fn) {
    /* fcitx5 has no voice recorder yet, so VOICE is refused. The engine's
     * contract is that 0 is a legal answer -- the frontend degrades rather
     * than pretending. Adding the recorder later means only filling in this
     * function, not adding a new frontend surface. */
    return hunmin_special_supports_autoswitch_only(user, fn);
}

void HunminAdapter::specialPerform(void * /*user*/, hunmin_special_function fn) {
    (void)fn;
    /* AUTOSWITCH is a no-op here: the engine already flipped the layer's slot
     * when it serviced the chord. The host exists so the engine can resolve
     * the chord at all; the actual switch is inside libhunmin. */
}

void HunminAdapter::postMixedEvent(std::function<void()> fn) {
    mixedDispatcher_.schedule(std::move(fn));
}

HunminAdapter::~HunminAdapter() {
    HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, false);
    HUNMIN_SUGGESTION_HOOK_SHUTDOWN();
}
HunminAdapter::HunminAdapter(Instance *instance) : instance_(instance), factory_([this](InputContext &ic) { return new HunminState(this, &ic); }) {
    mixedDispatcher_.attach(&instance_->eventLoop());
#ifdef HUNMIN_SUGGESTION_RECORD
    HUNMIN_SUGGESTION_HOOK_START();
#endif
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
        if (event.type() == EventType::InputContextFocusIn)
            state->focusResume(); // temporary focus return: keep preserved work
        else
            state->reset(); // switching to this IM is an explicit fresh start
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    const bool secure = event.inputContext() &&
        hunmin_editor_hint_should_bypass_engine(
            editorHintForCapabilities(event.inputContext()->capabilityFlags()));
    hunmin_suggestion_frontend_set_secure(secure ? 1 : 0);
    HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(
        instance_, hunmin_suggestion_frontend_enabled() &&
        !hunmin_suggestion_frontend_is_secure());
#else
    HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled());
#endif
}

bool HunminAdapter::warmCandidates(const std::string &layout) {
    if (!ctx_ || !*config_.CandidateEnabled) return false;
    const std::string &target = layout.empty() ? *config_.hangulLayout : layout;
    hunmin_candidate_options opts;
    hunmin_candidate_options_defaults(&opts);
    opts.enabled = *config_.CandidateEnabled ? 1 : 0;
    opts.shown_max = static_cast<int>(*config_.CandidateMax);
    opts.has_list_max = *config_.CandidateListMax > 0 ? 1 : 0;
    opts.list_max = static_cast<int>(*config_.CandidateListMax);
    opts.show_exact = *config_.CandidateShowExact ? 1 : 0;
    opts.min_margin_milli = static_cast<int>(*config_.CandidateMinMarginMilli);
    opts.guard_dist0 = *config_.CandidateGuardDist0 ? 1 : 0;
    opts.guard_suppress_valid = *config_.CandidateGuardSuppressValid ? 1 : 0;
    opts.edit_radius = *config_.CandidateEditRadius ? 1 : 0;
    opts.surface = 0;
    opts.select_keys = config_.CandidateSelectKeys->c_str();
    return hunmin_candidate_warm_probe_options(ctx_, target.c_str(),
                                               config_.latinLayout->c_str(), &opts) != 0;
}
void HunminAdapter::applyCandidateSettings() {
    if (*config_.SuggestionReset) {
        (void)hunmin_candidate_process_reset();
        config_.SuggestionReset.setValue(false);
        safeSaveAsIni(config_, "conf/hunmin.conf");
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    (void)hunmin_candidate_process_set_opt_in(*config_.SuggestionRecord ? 1 : 0);
#else
    (void)hunmin_candidate_process_set_opt_in(0);
#endif
    instance_->inputContextManager().foreach ([this](InputContext *ic) { if (auto *s = state(ic)) s->applyCandidateConfig(); return true; });
    HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled() && !hunmin_suggestion_frontend_is_secure());
    (void)warmCandidates("");
}

void HunminAdapter::deactivate(const InputMethodEntry &entry, InputContextEvent &event) {
    if (event.type() != EventType::InputContextFocusOut) {
        reset(entry, event); // explicit IM switch/deactivation keeps flush+reset
        return;
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    const bool secure = event.inputContext() &&
        hunmin_editor_hint_should_bypass_engine(
            editorHintForCapabilities(event.inputContext()->capabilityFlags()));
    if (!secure) {
        hunmin_suggestion_frontend_set_secure(0);
        HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, hunmin_suggestion_frontend_enabled());
    } else {
        HUNMIN_FCITX_SUGGESTION_TIMER_SYNC(instance_, false);
    }
#endif
    if (auto *state = event.inputContext()->propertyFor(&factory_)) {
        state->focusSuspend(); // temporary focus/app switch: retain per-IC state
    }
}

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

/* #498/FE26: shared evaluator pre-write guard/clamp and read-back annotation.
 * `from_write` rejects/restores an impossible *new* write; a stored preference
 * whose prerequisite is merely unavailable is preserved and annotated with its
 * reason (design §4.2 host-default preservation). Only the documented
 * engine-owned normalisations change stored values: syllable-commit autoswitch
 * -> effective 0, and stale layout ids -> resolved supported default. */
static void guardFcitxConfig(hunmin_ctx *ctx, HunminConfig &cfg,
                             const std::string &active_layout, bool from_write,
                             const FcitxPrevConfig *prev) {
    auto restoreOr = [&](auto &opt, const auto &prevVal, const auto &defVal) {
        using T = std::decay_t<decltype(opt.value())>;
        if (from_write && prev) opt.setValue(static_cast<T>(prevVal));
        else opt.setValue(static_cast<T>(defVal));
    };
    /* One-shot restore-defaults action row. */
    if (*cfg.ResetDefaults) {
        cfg.hangulLayout.setValue(std::string("sin3-p2"));
        cfg.latinLayout.setValue(std::string("us-qwerty"));
        cfg.HanjaKey.setValue(std::string("Hangul_Hanja"));
        cfg.commitBehavior.setValue(std::string("word"));
        cfg.autoswitch.setValue(false);
        cfg.autoSwitchMod.setValue(std::string(""));
        cfg.voiceMod.setValue(std::string(""));
        cfg.CandidateEnabled.setValue(true);
        cfg.CandidateMax.setValue(2);
        cfg.CandidateListMax.setValue(0);
        cfg.CandidateShowExact.setValue(false);
        cfg.CandidateMinMarginMilli.setValue(0);
        cfg.CandidateGuardDist0.setValue(true);
        cfg.CandidateGuardSuppressValid.setValue(false);
        cfg.CandidateEditRadius.setValue(true);
        cfg.CandidateSelectKeys.setValue(std::string("F1,F2,,,,,,"));
        cfg.SuggestionRecord.setValue(false);
        cfg.SuggestionReset.setValue(false);
        cfg.ResetDefaults.setValue(false);
    }
    const char *ah = active_layout.empty() ? cfg.hangulLayout->c_str()
                                           : active_layout.c_str();
    hunmin_cfg_snapshot snap = configSnapshot(ctx, cfg, ah, cfg.latinLayout->c_str(), nullptr);
    hunmin_cfg_result r;
    auto reasonText = [](int status, int reason, const char *detail) -> std::string {
        std::string s = "Unavailable/refused: ";
        s += hunmin_config_reason_code((hunmin_cfg_reason)reason);
        if (detail && *detail) { s += " ("; s += detail; s += ")"; }
        if (status == HUNMIN_CFG_STATUS_OK) s = "";
        return s;
    };
    auto setGuard = [](auto &opt, const std::string &reason, const std::string &help = "") {
        opt.annotation().setReason(reason);
        if (!help.empty()) opt.annotation().setHelp(help);
    };

    /* Layouts: resolve stale stored ids; reject unsupported writes. */
    auto guardLayout = [&](int optId, auto &opt, const std::string stored,
                           const std::string prevStored, const char *resolved,
                           const char *help) {
        const std::string resolvedStr = resolved ? resolved : "";
        const bool validInSlot = stored == resolvedStr;
        if (from_write && prev) {
            if (!validInSlot) {
                /* New write of an invalid/wrong-mode layout is refused and
                 * the previous valid stored value is restored. */
                opt.setValue(prevStored);
                (void)hunmin_config_evaluate(optId, &snap, 0, stored.c_str(), &r);
                setGuard(opt, "Rejected invalid layout: " +
                         reasonText(r.status, r.reason, r.detail), help);
                /* Rebuild the snapshot from the restored layout so later
                 * candidate/status rows in this same guard call use the
                 * effective pair rather than the rejected write. */
                {
                    const char *ahNow = active_layout.empty()
                        ? cfg.hangulLayout->c_str() : active_layout.c_str();
                    snap = configSnapshot(ctx, cfg, ahNow,
                                          cfg.latinLayout->c_str(), nullptr);
                }
            } else if (hunmin_config_evaluate(optId, &snap, 0, stored.c_str(), &r) &&
                       r.status == HUNMIN_CFG_STATUS_MASKED) {
                setGuard(opt, std::string("Environment override active; effective=") +
                         r.effective_str, help);
            } else {
                setGuard(opt, "", help);
            }
            return;
        }
        /* Stored/reload path: a stale/unsupported stored id resolves to a
         * supported default with the resolved-default reason. */
        if (!validInSlot) {
            opt.setValue(resolvedStr);
            setGuard(opt, "Stored layout resolved to default: " + resolvedStr, help);
        } else if (hunmin_config_evaluate(optId, &snap, 0, stored.c_str(), &r) &&
                   r.status == HUNMIN_CFG_STATUS_MASKED) {
            setGuard(opt, std::string("Environment override active; effective=") +
                     r.effective_str, help);
        } else {
            setGuard(opt, "", help);
        }
    };
    guardLayout(HUNMIN_CFG_OPT_HANGUL_LAYOUT, cfg.hangulLayout, *cfg.hangulLayout,
                prev ? prev->hangulLayout : "", snap.resolved_hangul,
                "Hangul layout id from the data directory");
    guardLayout(HUNMIN_CFG_OPT_LATIN_LAYOUT, cfg.latinLayout, *cfg.latinLayout,
                prev ? prev->latinLayout : "", snap.resolved_latin,
                "Latin layout id from the data directory");
    /* Commit unit. */
    std::string commit = *cfg.commitBehavior;
    if (!hunmin_config_evaluate(HUNMIN_CFG_OPT_COMMIT_UNIT, &snap, 0, commit.c_str(), &r) ||
        r.status != HUNMIN_CFG_STATUS_OK) {
        if (from_write && prev) restoreOr(cfg.commitBehavior, prev->commitBehavior, "word");
        else cfg.commitBehavior.setValue(std::string("word"));
        commit = *cfg.commitBehavior;
        setGuard(cfg.commitBehavior, reasonText(r.status, r.reason, r.detail));
    } else {
        setGuard(cfg.commitBehavior, "");
    }
    snap.commit_syllable = commit == "syllable" ? 1 : 0;

    /* Hanja key (host keysym grammar). */
    const std::string hanjaHelp = "Keysym spelling, e.g. Hangul_Hanja (default), F9 (test scaffold), Control_R";
    if (!validateHanjaKey(cfg.HanjaKey->c_str())) {
        if (from_write && prev) restoreOr(cfg.HanjaKey, prev->hanjaKey, "Hangul_Hanja");
        else cfg.HanjaKey.setValue(std::string("Hangul_Hanja"));
        setGuard(cfg.HanjaKey, "Invalid Hanja key keysym; using Hangul_Hanja", hanjaHelp);
        snap = configSnapshot(ctx, cfg, ah, cfg.latinLayout->c_str(), nullptr);
    } else if (snap.selection_key_conflict && from_write && prev &&
               prev->hanjaKey != *cfg.HanjaKey) {
        restoreOr(cfg.HanjaKey, prev->hanjaKey, "Hangul_Hanja");
        snap = configSnapshot(ctx, cfg, ah, cfg.latinLayout->c_str(), nullptr);
        setGuard(cfg.HanjaKey, "Rejected: Hanja key conflicts with configured candidate selection keys", hanjaHelp);
    } else {
        setGuard(cfg.HanjaKey, "", hanjaHelp);
    }

    /* Autoswitch: only syllable policy is owner-normalised to effective 0. */
    const int asWant = *cfg.autoswitch ? 1 : 0;
    if (hunmin_config_evaluate(HUNMIN_CFG_OPT_AUTOSWITCH, &snap, asWant, "", &r)) {
        if (r.status == HUNMIN_CFG_STATUS_MASKED || r.status == HUNMIN_CFG_STATUS_UNAVAILABLE) {
            if (r.effective_int != asWant) cfg.autoswitch.setValue(r.effective_int != 0);
        }
    }
    cfg.autoswitch.annotation().setCommitSyllable(snap.commit_syllable != 0);

    /* Special modifiers: preserve stored values when unavailable; reject bad
     * syntax on a new write. */
    auto guardMod = [&](int optId, auto &opt, const std::string &stored,
                        const std::string &prevStr, const std::string &help,
                        std::string &outReason) {
        outReason.clear();
        if (!hunmin_config_evaluate(optId, &snap, 0, stored.c_str(), &r)) {
            if (r.status == HUNMIN_CFG_STATUS_INVALID ||
                r.status == HUNMIN_CFG_STATUS_REFUSED) {
                if (from_write && prev) opt.setValue(prevStr);
                setGuard(opt, "Rejected: " + reasonText(r.status, r.reason, r.detail), help);
                outReason = "rejected";
                return;
            }
            setGuard(opt, reasonText(r.status, r.reason, r.detail), help);
            outReason = "unavailable";
            return;
        }
        if (from_write && prev && stored != prevStr) {
            /* Accepted; keep new value. */
        }
        setGuard(opt, "", help);
    };
    std::string amReason, vmReason;
    const std::string prevAm = prev ? prev->autoSwitchMod : *cfg.autoSwitchMod;
    const std::string prevVm = prev ? prev->voiceMod : *cfg.voiceMod;
    guardMod(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, cfg.autoSwitchMod,
             *cfg.autoSwitchMod, prevAm, "Modifier+한/영 for automatic switch", amReason);
    guardMod(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, cfg.voiceMod,
             *cfg.voiceMod, prevVm, "Modifier+한/영 for voice input (unsupported in fcitx5)", vmReason);
    cfg.voiceMod.annotation().setUnavailableReason(
        "fcitx5 has no voice recorder: VOICE unsupported");
    if (!amReason.empty())
        cfg.autoSwitchMod.annotation().setUnavailableReason(amReason == "unavailable"
            ? "Automatic switch modifier unavailable (syllable commit or missing data)"
            : "Rejected invalid modifier spelling");
    else
        cfg.autoSwitchMod.annotation().setUnavailableReason("");

    /* Candidate enable and display/guard rows: preserve stored prefs when
     * data is unavailable; clamp domain; annotate reasons; surface conflict. */
    {
        const int ce = *cfg.CandidateEnabled ? 1 : 0;
        if (!hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_ENABLED, &snap, ce, "", &r) ||
            r.status == HUNMIN_CFG_STATUS_UNAVAILABLE || r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST) {
            if (from_write && prev)
                restoreOr(cfg.CandidateEnabled, prev->candidateEnabled, true);
            setGuard(cfg.CandidateEnabled, reasonText(r.status, r.reason, r.detail));
        } else {
            setGuard(cfg.CandidateEnabled, "");
        }
    }
    const bool candDataReady = snap.candidate_data_status == HUNMIN_CANDIDATE_DATA_READY;
    auto guardIntRow = [&](int optId, auto &opt, int value, int lo, int hi,
                           int prevVal, const std::string &help) {
        if (value < lo) value = lo;
        if (value > hi) value = hi;
        if (value != *opt) opt.setValue(value);
        if (!hunmin_config_evaluate(optId, &snap, value, "", &r) &&
            r.status != HUNMIN_CFG_STATUS_OK) {
            if (from_write && prev) opt.setValue(prevVal);
            setGuard(opt, reasonText(r.status, r.reason, r.detail), help);
        } else {
            setGuard(opt, "", help);
        }
    };
    auto guardBoolRow = [&](int optId, auto &opt, bool value, bool prevVal,
                            const std::string &help) {
        if (value != *opt) opt.setValue(value);
        if (!hunmin_config_evaluate(optId, &snap, value ? 1 : 0, "", &r) &&
            r.status != HUNMIN_CFG_STATUS_OK) {
            if (from_write && prev) opt.setValue(prevVal);
            setGuard(opt, reasonText(r.status, r.reason, r.detail), help);
        } else {
            setGuard(opt, "", help);
        }
    };
    /* Preserve stored values when candidate data is absent: evaluate returns
     * UNAVAILABLE; no rewrite happens, only the reason annotation. */
    {
        int shown = *cfg.CandidateMax;
        if (shown < 1) shown = 1;
        if (shown > 8) shown = 8;
        if (shown != *cfg.CandidateMax) cfg.CandidateMax.setValue(shown);
        if (hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, &snap, shown, "", &r) == 0 ||
            r.status == HUNMIN_CFG_STATUS_UNAVAILABLE || r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST) {
            if (from_write && prev) cfg.CandidateMax.setValue(prev->candidateMax);
            setGuard(cfg.CandidateMax, reasonText(r.status, r.reason, r.detail));
        } else setGuard(cfg.CandidateMax, "");
    }
    {
        int lm = *cfg.CandidateListMax;
        if (lm != 0) {
            if (lm < 1) lm = 0;
            if (lm > 16) lm = 16;
            if (lm != *cfg.CandidateListMax) cfg.CandidateListMax.setValue(lm);
            if (hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_MAX, &snap, lm, "", &r) == 0 ||
                r.status == HUNMIN_CFG_STATUS_UNAVAILABLE || r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST) {
                if (from_write && prev) cfg.CandidateListMax.setValue(prev->candidateListMax);
                setGuard(cfg.CandidateListMax, reasonText(r.status, r.reason, r.detail));
            } else setGuard(cfg.CandidateListMax, "");
        } else {
            setGuard(cfg.CandidateListMax, candDataReady ? "" : "Candidate data unavailable (capped legacy fallback applies)");
        }
    }
    guardBoolRow(HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, cfg.CandidateShowExact,
                 *cfg.CandidateShowExact, from_write && prev ? prev->candidateShowExact : *cfg.CandidateShowExact,
                 "Show exact typed entry as a candidate row");
    guardIntRow(HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI, cfg.CandidateMinMarginMilli,
                *cfg.CandidateMinMarginMilli, 0, 2000000000,
                from_write && prev ? prev->candidateMinMarginMilli : *cfg.CandidateMinMarginMilli,
                "Minimum candidate margin in milli-score units");
    guardBoolRow(HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, cfg.CandidateGuardDist0,
                 *cfg.CandidateGuardDist0, from_write && prev ? prev->candidateGuardDist0 : *cfg.CandidateGuardDist0,
                 "Distance-0 guard");
    guardBoolRow(HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID, cfg.CandidateGuardSuppressValid,
                 *cfg.CandidateGuardSuppressValid, from_write && prev ? prev->candidateGuardSuppressValid : *cfg.CandidateGuardSuppressValid,
                 "Suppress valid guard");
    guardBoolRow(HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS, cfg.CandidateEditRadius,
                 *cfg.CandidateEditRadius, from_write && prev ? prev->candidateEditRadius : *cfg.CandidateEditRadius,
                 "Radius-1 edit candidates");
    {
        const std::string help =
            "8 comma-separated slots, ranks 0..7. Each slot: empty, F1..F12, or "
            "Shift+F1..F12, or U+XXXX / Shift+U+XXXX (canonical US printable). "
            "Default: F1,F2,,,,,, . Invalid/duplicate entries are rejected; runtime "
            "falls back to the default. Explicit digit/Space tokens are allowed.";
        const std::string sk = *cfg.CandidateSelectKeys;
        const bool accepted =
            hunmin_config_evaluate(HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, &snap, 0,
                                   sk.c_str(), &r) != 0 &&
            (r.status == HUNMIN_CFG_STATUS_OK || r.status == HUNMIN_CFG_STATUS_MASKED);
        if (!accepted) {
            std::string why = reasonText(r.status, r.reason, r.detail);
            if (r.reason == HUNMIN_CFG_REASON_KEY_CONFLICT && r.detail[0]) {
                why = std::string("Selection key conflicts with ") + r.detail +
                      " (host/app binding wins; rejected)";
            } else if (r.reason == HUNMIN_CFG_REASON_KEY_GRAMMAR_INVALID) {
                why = "Invalid candidate selection-key list (shared codec); rejected";
            }
            if (from_write && prev) restoreOr(cfg.CandidateSelectKeys, prev->candidateSelectKeys, "F1,F2,,,,,,");
            cfg.CandidateSelectKeys.annotation().setReason(why);
            cfg.CandidateSelectKeys.annotation().setHelp(help);
        } else {
            cfg.CandidateSelectKeys.annotation().setReason("");
            cfg.CandidateSelectKeys.annotation().setHelp(help);
        }
    }

    /* Suggestion record rows: preserve stored preference when build/candidate
     * unavailable; annotate reason; env masking leaves stored preference. */
    {
        const int sr = *cfg.SuggestionRecord ? 1 : 0;
        if (!hunmin_config_evaluate(HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, &snap, sr, "", &r) ||
            (r.status != HUNMIN_CFG_STATUS_OK && r.status != HUNMIN_CFG_STATUS_MASKED)) {
            if (from_write && prev) restoreOr(cfg.SuggestionRecord, prev->suggestionRecord, false);
            cfg.SuggestionRecord.annotation().setReason(reasonText(r.status, r.reason, r.detail));
        } else if (r.status == HUNMIN_CFG_STATUS_MASKED) {
            cfg.SuggestionRecord.annotation().setReason(
                std::string("Environment override active; effective=") +
                (r.effective_int ? "on" : "off"));
        } else {
            cfg.SuggestionRecord.annotation().setReason("");
        }
        if (!hunmin_config_evaluate(HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET, &snap, 0, "", &r) ||
            r.status == HUNMIN_CFG_STATUS_UNAVAILABLE ||
            r.status == HUNMIN_CFG_STATUS_UNKNOWN_HOST) {
            if (*cfg.SuggestionReset) cfg.SuggestionReset.setValue(false);
            cfg.SuggestionReset.annotation().setReason(reasonText(r.status, r.reason, r.detail));
        } else {
            cfg.SuggestionReset.annotation().setReason("");
        }
    }
}

void HunminAdapter::reloadConfig() {
    refreshLayoutList();
    readAsIni(config_, "conf/hunmin.conf");
    guardFcitxConfig(ctx_, config_, "", false, nullptr);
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
    const int status = ctx_ ? hunmin_ctx_autoswitch_data_status(ctx_) : HUNMIN_AUTOSWITCH_DATA_ERROR;
    autoswitchDataPresent_ = ctx_ && status == HUNMIN_AUTOSWITCH_DATA_READY;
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
    config_.autoswitch.annotation().setStatus(status);
    /* The label's base half is the platform's (docs/SPEC-MODES.md §MODES-key-assignment, ruled
     * 2026-12-13): name the key this desktop actually has configured, so a
     * moved language switch does not leave the row claiming 한/영. */
    config_.autoswitch.annotation().setBaseName(languageKeyName(configuredLanguageKey(instance_->globalConfig().triggerKeys())));
}

void HunminAdapter::setConfig(const fcitx::RawConfig &rawConfig) {
    const FcitxPrevConfig prev = capturePrevConfig(config_);
    config_.load(rawConfig, true);
    guardFcitxConfig(ctx_, config_, "", true, &prev);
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

#ifdef HUNMIN_SUGGESTION_RECORD
/* The addon DSO keeps its own copy of the process hook; this internal
 * diagnostic lets the D2 test observe that unload/destruction called the
 * process shutdown (no public libhunmin ABI is involved). */
extern "C" __attribute__((visibility("default")))
int hunmin_fcitx_suggestion_hook_alive(void) {
    return hunmin_suggestion_frontend_session() != nullptr;
}
#endif

/* Factory export: V1 on every version (issue #322). V1 is the only symbol
 * fcitx5 5.1.7's loader resolves (addonloader_p.h), and 5.1.19's loader tries
 * the V2 name first and falls back to V1 (SharedLibraryFactory, verified
 * against both tags) -- so this one export loads on every fcitx5 from 5.1.7
 * up. V2 is deliberately not exported additionally: a binary built against
 * 5.1.9+ headers links CandidateWord::setComment and cannot run on 5.1.7
 * regardless of its factory symbol, so the dual export would buy no
 * cross-version compatibility the setComment guard does not already decide. */
FCITX_ADDON_FACTORY(fcitx::HunminAdapterFactory);
