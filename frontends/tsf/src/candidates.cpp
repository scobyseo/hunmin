#ifndef NOMINMAX
#define NOMINMAX
#endif
/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The candidate flow implementation (issue #67 Hanja + FE24/FE25 suggestion
 * presentation, docs/DESIGN-TSF-CANDIDATE.md). Defined against the CandBackend
 * seam: this TU knows nothing of CTextService. One HunminCandWindow instance is
 * owned here; Hanja state (`candActive_` et al.) and suggestion state
 * (`suggestActive_` et al.) are separate so neither claims the other's keys or
 * closes the other's popup. Candidate generation/ranking stays in the engine;
 * this file maps fields, presents rows and records outcomes through the shared
 * C suggestion writer under HUNMIN_SUGGESTION_RECORD.
 */
#include "candidates.h"

#include "utf.h"
#include "../../common/candidate/candidate_confidence.h"
#include "../../common/session/hunmin_session.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>
#include <windows.h>

#ifdef HUNMIN_SUGGESTION_RECORD
extern "C" {
#include "../../common/suggestion/suggestion.h"
#include "../../common/suggestion/suggestion_hook.h"
#include "../../common/suggestion/suggestion_model.h"
}
static void TriggerSuggestionIngest() { (void)hunmin_suggestion_frontend_ingest(); }
#else
static void TriggerSuggestionIngest() {}
/* Outcome codes used only as inert labels in the no-record build. */
#define HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED 6
#define HUNMIN_SUGGESTION_OUTCOME_UNKNOWN 7
#endif

static const int kMaxCandidatePageSize = 10;
static const int kMaxShownSuggestions = 8;

/* FE25 2027-01-01 amendment: each candidate state is its own round owner. */
static uint64_t NextRecordOwner() {
    static std::atomic<uint64_t> counter{0};
    uint64_t v = ++counter;
    if (v == 0) v = ++counter;
    return v;
}

/* The vk set the Hanja candidate window consumes while it is open. */
static bool hunmin_tsf_candkey_eats_test(unsigned long vk) {
    return vk == VK_RETURN || vk == VK_ESCAPE || vk == VK_PRIOR || vk == VK_NEXT || (vk >= VK_LEFT && vk <= VK_DOWN) || (vk >= '0' && vk <= '9');
}

/* The last UTF-8 character of s, by a forward walk over the code points. */
static std::string LastSyllableOf(const std::string &s) {
    size_t start = 0;
    for (size_t i = 0; i < s.size();) {
        start = i;
        unsigned char b = (unsigned char)s[i];
        i += (b >= 0xF0) ? 4 : (b >= 0xE0) ? 3 : (b >= 0xC0) ? 2 : 1;
    }
    return s.substr(start);
}

#ifdef HUNMIN_SUGGESTION_RECORD
static uint64_t ElapsedMs(uint64_t startUs, uint64_t endUs) {
    if (endUs <= startUs)
        return 0;
    return (endUs - startUs) / 1000ull;
}

static int ClampInt32(double v) {
    if (!std::isfinite(v))
        return 0;
    double r = v >= 0.0 ? std::floor(v + 0.5) : std::ceil(v - 0.5);
    if (r > (double)std::numeric_limits<int32_t>::max())
        return std::numeric_limits<int32_t>::max();
    if (r < (double)std::numeric_limits<int32_t>::min())
        return std::numeric_limits<int32_t>::min();
    return (int)r;
}

static uint32_t ClampUInt32(double v) {
    if (!std::isfinite(v) || v <= 0.0)
        return 0;
    double r = std::floor(v + 0.5);
    if (r > (double)std::numeric_limits<uint32_t>::max())
        return std::numeric_limits<uint32_t>::max();
    return (uint32_t)r;
}

static const char *MappedCause(const char *engineCause) {
    if (!engineCause)
        return "unknown";
    if (!strcmp(engineCause, "substitution"))
        return "physical-neighbour"; /* TSF is the physical surface */
    if (!strcmp(engineCause, "transposition"))
        return "transposition-rollover";
    if (!strcmp(engineCause, "rare_key_recall"))
        return "rare-key-recall";
    if (!strcmp(engineCause, "omission"))
        return "omission";
    if (!strcmp(engineCause, "insertion"))
        return "insertion";
    if (!strcmp(engineCause, "doubling"))
        return "doubling";
    return "unknown";
}

static const char *DerivedEp(uint32_t ei, uint32_t ew) {
    if (ei == 0)
        return "start";
    if (ei > 0 && (ew == 0 || ei >= ew - 1))
        return "late";
    return "middle";
}
#endif

static const UINT kHunminMixedNotifyMsg = WM_APP + 0x339;
static LRESULT CALLBACK HunminMixedWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

class HunminCandidates : public Candidates {
public:
    explicit HunminCandidates(CandBackend &backend)
        : backend_(&backend), recordOwner_(NextRecordOwner()) {}
    ~HunminCandidates() override {
        StopMixed();
        if (pendingRound_) {
#ifdef HUNMIN_SUGGESTION_RECORD
            if (hunmin_suggestion_frontend_session())
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
#endif
            ClearPendingRecordState();
        }
        if (legacySuggest_) {
            hunmin_suggest_state_free(legacySuggest_);
            legacySuggest_ = nullptr;
        }
        hunmin_conversion_free(conv_);
        ClearSuggestPic();
    }

    bool parked_ = false; /* FE23: this document is parked while another is active */
    uint64_t recordOwner_ = 0; /* FE25 owner-scoped pending round identity */
    hunmin_suggest_state *legacySuggest_ = nullptr;

    /* --- Hanja flow state (existing; Hanja only) --- */
    bool candActive_ = false;
    int candCount_ = 0;
    int candCursor_ = 0;
    int candTop_ = 0;
    std::string candSource_;
    bool candFallback_ = false;
    hunmin_conversion *conv_ = nullptr;
    hunmin_ctx *convCtx_ = nullptr;
    bool candReverse_ = false;
    std::string pendingReverseSource_;
    HunminCandWindow candWnd_;

    /* --- FE24 suggestion state (separate from Hanja) --- */
    bool suggestActive_ = false;
    int suggestEngineCount_ = 0;
    int suggestShownCount_ = 0;
    std::vector<int> suggestEngineIdx_;
    std::vector<std::string> suggestRows_;
    /* Per shown row provisional #308 relative confidence percentage, or -1
     * when fewer than two candidates are shown. */
    std::vector<int> suggestConfidencePct_;
    std::string suggestText_;
    std::string suggestKind_;
    std::string suggestCause_;
    bool suggestMarginValid_ = false;
    bool suggestMarginInfinite_ = false;
    double suggestMarginMilli_ = 0.0;
    uint64_t suggestOid_ = 0;
    uint64_t nextOid_ = 1;
    bool suggestRecorded_ = false;
    uint64_t suggestStaleChoose_ = 0;
    uint64_t suggestStaleSelect_ = 0;
    uint64_t suggestRefused_ = 0;
    uint64_t suggestWriteErrors_ = 0;
    uint64_t lastRefreshUs_ = 0;
    uint64_t lastRecordUs_ = 0;
    uint64_t suggestListGeneration_ = 0;
    ITfContext *suggestPic_ = nullptr;
    int suggestClickRow_ = 0;

    /* FE25 pending round tracking (record sequences of the shown round). */
    bool pendingRound_ = false;
    bool pendingSelected_ = false;
    bool pendingSelectedValid_ = false;
    int pendingChooseLanguage_ = -1; /* choose-origin local judgement */
    bool pendingDrain_ = false;
    uint64_t pendingDrainSeq_ = 0;
    uint64_t pendingSuggestionUs_ = 0;
    uint64_t pendingWallMs_ = 0;
    uint64_t pendingSeqs_[kMaxShownSuggestions] = {0};

    /* Deferred mixed pass (issue #339): owner-thread snapshot per refresh,
     * worker-thread compute, owner-thread prepare/precommit/commit publish. */
    std::thread mixedThread_;
    std::mutex mixedMu_;
    std::condition_variable mixedCv_;
    struct MixedJob {
        uint64_t job = 0;
        hunmin_mixed_request *req = nullptr;
    };
    std::deque<MixedJob> mixedQueue_;
    std::unordered_set<uint64_t> mixedCancelled_;
    std::atomic<bool> mixedStop_{false};
    bool mixedThreadStarted_ = false;
    uint64_t mixedJobSeq_ = 0;
    uint64_t mixedActiveJob_ = 0;
    hunmin_mixed_request *mixedReq_ = nullptr;
    uint64_t mixedReadyJob_ = 0;
    hunmin_mixed_request *mixedReadyReq_ = nullptr;
    HWND mixedHwnd_ = nullptr;
    /* Last refresh metadata captured for precommit input construction even
     * when the immediate engine list was empty. */
    uint64_t lastSuggestionUs_ = 0;
    uint64_t lastWallMs_ = 0;
    std::string lastTypedPre_;
    std::string lastModelVersion_;
    std::string lastLay_;
    std::string lastLlay_;
    int lastTypedKeyCount_ = 0;
    bool lastLatinMode_ = false;
    bool lastLlayOk_ = false;
    bool lastMetadataValid_ = false;

    /* --- Candidates (Hanja) --- */
    bool Active() const override { return candActive_; }

    void Open(ITfContext *pic) override {
        bool fallback = false, reverse = false;
        int n = ListCount(pic, &fallback, &reverse);
        CountToState(n, fallback, reverse);
        if (!candActive_)
            return;
        if (backend_->Layer())
            hunmin_buffered_preedit_candidate_suspend(backend_->Layer(), 1);
        Update(pic);
    }

    void Close() override {
        InvalidateMixed();
        if (legacySuggest_) {
            hunmin_suggest_state_free(legacySuggest_);
            legacySuggest_ = nullptr;
        }
        if (conv_ && convCtx_ == backend_->EngineContext())
            hunmin_conversion_cancel(conv_);
        /* Closing the legacy Hanja flow also ends any process-global legacy
         * list/prefix session, even when no conversion object was allocated. */
        if (backend_ && backend_->EngineContext())
            hunmin_suggest_cancel(backend_->EngineContext());
        backend_->SetConversionDisplay("");
        candActive_ = false;
        candCount_ = 0;
        candCursor_ = 0;
        candTop_ = 0;
        candReverse_ = false;
        candSource_.clear();
        pendingReverseSource_.clear();
        if (backend_->Layer())
            hunmin_buffered_preedit_candidate_suspend(backend_->Layer(), 0);
        candWnd_.Hide();
    }

    void FinishConversion(ITfContext *pic) override { Finish(pic); }

    void Toggle(ITfContext *pic, unsigned long vk, BOOL *pfEat) override {
        /* FE24/FE21 coexistence: the Hanja binding is checked before FE24
         * selection; a visible suggestion is closed/settled dismissed before
         * the lookup (and stays closed on a miss; suspend is applied only when
         * Hanja actually opens). */
        if (suggestActive_ || pendingRound_)
            DismissForHanja(pic);
        if (Converting()) {
            Cancel(pic);
        } else if (candActive_) {
            Close();
        } else {
            Open(pic);
        }
        hunmin_logger.log(" hanja key vk=%lu -> %s (src=%s count=%d)\n", vk, candActive_ ? "open" : "closed", candSource_.c_str(), candCount_);
        if (pfEat)
            *pfEat = candActive_ ? TRUE : FALSE;
    }

    bool ListKey(ITfContext *pic, unsigned long vk, BOOL *pfEat) override {
        bool handled = false;
        bool submit = false;
        int submitIdx = candCursor_;
        switch (vk) {
        case VK_RETURN:
            submit = true;
            handled = true;
            break;
        case VK_ESCAPE:
            if (Converting())
                Finish(pic);
            else
                Close();
            handled = true;
            break;
        case VK_LEFT:
        case VK_RIGHT: {
            const int d = (vk == VK_LEFT) ? -1 : 1;
            const int n = hunmin_suggest_step(backend_->EngineContext(), d);
            if (n > 0) {
                candCount_ = n;
                candCursor_ = 0;
                candTop_ = 0;
                Update(pic);
            }
            handled = true;
            break;
        }
        case VK_UP:
            if (candCursor_ > 0) {
                --candCursor_;
                PageFollowCursor();
                Update(pic);
            }
            handled = true;
            break;
        case VK_DOWN:
            if (candCursor_ < candCount_ - 1) {
                ++candCursor_;
                PageFollowCursor();
                Update(pic);
            }
            handled = true;
            break;
        case VK_PRIOR:
            PageStep(-1);
            Update(pic);
            handled = true;
            break;
        case VK_NEXT:
            PageStep(+1);
            Update(pic);
            handled = true;
            break;
        default:
            if (vk >= '0' && vk <= '9') {
                int pos = (vk == '0') ? 9 : (int)(vk - '1');
                int idx = candTop_ + pos;
                if (pos >= 0 && idx < candCount_) {
                    submitIdx = idx;
                    submit = true;
                    handled = true;
                }
            }
            break;
        }
        if (submit)
            Commit(pic, submitIdx);
        if (!handled) {
            if (Converting())
                Finish(pic);
            else
                Close();
            return false;
        }
        if (pfEat)
            *pfEat = TRUE;
        hunmin_logger.log(" candidate key vk=%lu cursor=%d count=%d\n", vk, candCursor_, candCount_);
        return true;
    }

    bool EatsListKey(unsigned long vk) const override { return hunmin_tsf_candkey_eats_test(vk); }

    void Observe(HunminTsfSnapshot *out) override {
        if (!out)
            return;
        out->candActive = candActive_;
        out->candCount = candCount_;
        out->candCursor = candCursor_;
        out->candTop = candTop_;
        out->candFallback = candFallback_;
        out->candReverse = candReverse_;
        out->candSource = candSource_;
        out->candConverting = Converting();
        out->candRemaining = conv_ ? HunminPrecompose(hunmin_conversion_round(conv_)) : "";
        out->suggestActive = suggestActive_;
        out->suggestEngineCount = suggestEngineCount_;
        out->suggestShownCount = suggestShownCount_;
        out->suggestText = suggestText_;
        out->suggestRows = suggestRows_;
        out->suggestConfidencePct = suggestConfidencePct_;
        out->suggestDisplayRows = DisplaySuggestionLines();
        out->suggestKind = suggestKind_;
        out->suggestCause = suggestCause_;
        out->suggestMarginValid = suggestMarginValid_;
        out->suggestMarginInfinite = suggestMarginInfinite_;
        out->suggestMarginMilli = suggestMarginMilli_;
        out->suggestOid = suggestOid_;
        out->suggestRecorded = suggestRecorded_;
        out->suggestRefreshUs = lastRefreshUs_;
        out->suggestRecordUs = lastRecordUs_;
        out->suggestStaleChoose = suggestStaleChoose_;
        out->suggestStaleSelect = suggestStaleSelect_;
        out->suggestRefusedDeliveries = suggestRefused_;
        out->suggestWriteErrors = suggestWriteErrors_;
    }

    int ListCount(ITfContext *pic, bool *fallback, bool *reverse) override {
        if (fallback)
            *fallback = false;
        if (reverse)
            *reverse = false;
        std::string word = backend_->ActiveDelivery()->CandidateAnchor();
        hunmin_ctx *ctx = backend_->EngineContext();
        if (ctx && !word.empty()) {
            int n = hunmin_conversion_begin(Conversion(), word.c_str());
            if (n > 0)
                return n;
            std::string last = LastSyllableOf(word);
            if (last != word) {
                n = hunmin_suggest_count(ctx, last.c_str());
                if (n > 0) {
                    if (fallback)
                        *fallback = true;
                    return n;
                }
            }
            return 0;
        }
        if (!ctx || !pic)
            return 0;
        std::string selected;
        if (!backend_->ReadSelection(pic, &selected) || selected.empty())
            return 0;
        int n = hunmin_suggest_reverse(ctx, selected.c_str());
        if (n > 0) {
            pendingReverseSource_ = selected;
            if (reverse)
                *reverse = true;
        }
        return n;
    }

    /* --- FE24 suggestion presentation / lifecycle --- */
    bool SuggestActive() const override { return suggestActive_; }
    int SuggestShownCount() const override { return suggestShownCount_; }
    uint64_t LastRefreshUs() const override { return lastRefreshUs_; }
    uint64_t LastRecordUs() const override { return lastRecordUs_; }

    bool EatsSuggestionKey(const hunmin_key_event &ev) const override {
        if (!suggestActive_ || !backend_->Layer())
            return false;
        hunmin_key_event e = ev;
        e.candidates_open = 1;
        e.language_key = 0;
        return hunmin_buffered_preedit_classify(backend_->Layer(), &e) == HUNMIN_KEY_CANDIDATE_SELECT;
    }

    void ClickSuggestionRow(int row) override { OnRowClick(row); }

    bool ChooseSuggestion(ITfContext *pic, int row) override {
        hunmin_buffered_preedit *layer = backend_->Layer();
        if (!layer || !suggestActive_ || row < 0 || row >= suggestShownCount_ || row >= (int)suggestEngineIdx_.size())
            return false;
        InvalidateMixed();
        const int engineIdx = suggestEngineIdx_[row];
        const uint64_t rowSeq = (row < kMaxShownSuggestions) ? pendingSeqs_[row] : 0;
        hunmin_key_result out{};
        if (!hunmin_buffered_preedit_candidate_choose_at(
                layer, engineIdx, suggestListGeneration_, &out)) {
            /* Stale/out-of-range choose: engine cleared any prior pending
             * judgement at entry; do NOT select, write, settle or deliver. Hide
             * the stale presentation and leave the pending round for normal
             * boundary/refresh settlement. */
            suggestStaleChoose_++;
            hunmin_logger.log(" suggest: stale choose engineIdx=%d\n", engineIdx);
            HideSuggestionPresentation();
            return false;
        }
        /* Immediate drain once: the engine must not retain a choose-origin
         * judgement across another key. Apply only after confirmed delivery
         * and FE25 kept settlement. */
        const int chosenJudged = hunmin_buffered_preedit_take_judgement(layer);
        std::string chosenNfd = out.commit ? out.commit : "";
        std::string chosenPre = HunminPrecompose(chosenNfd.c_str());
        const uint64_t nowUs = hunmin_session_now_us(nullptr);
        uint64_t selectedSeq = 0;
        bool selectOk = false;
#ifdef HUNMIN_SUGGESTION_RECORD
        hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
        if (pendingRound_ && rowSeq && session) {
            const uint64_t sd = ElapsedMs(pendingSuggestionUs_, nowUs);
            const int sr = hunmin_suggestion_select_at_v2(session, rowSeq, sd, nowUs);
            if (sr == 0) {
                selectOk = true;
                selectedSeq = rowSeq;
            } else {
                /* Stale select (record overwritten/ingested): still deliver the
                 * chosen text, log the counter, and do not settle an unrelated
                 * sequence. */
                suggestStaleSelect_++;
                hunmin_logger.log(" suggest: record_stale_select seq=%llu rc=%d\n", (unsigned long long)rowSeq, sr);
            }
        }
#else
        (void)nowUs;
#endif
        HideSuggestionPresentation();
        const CandidateDeliveryResult result =
            backend_->ActiveDelivery()->ApplyChosenCandidate(pic, HunminUtf8ToWide(chosenPre.c_str()), selectedSeq);
#ifdef HUNMIN_SUGGESTION_RECORD
        if (result == CandidateDeliveryAcceptedNow) {
            if (selectOk && session && pendingRound_) {
                const uint64_t endUs = hunmin_session_now_us(nullptr);
                /* FE24 2026-12-27 (#514): out.commit's delivery space is not
                 * FE25 text. Settle the selected round kept with no final-word
                 * classification, as Android's tap and the common frontends do. */
                (void)hunmin_suggestion_round_boundary_at_v2_owner(session, recordOwner_, suggestOid_, NULL, endUs);
            }
            /* Settlement precedes the mode switch; the value comes from the
             * local drain, never another engine read. */
            ApplyLocalPendingJudgement(pic, chosenJudged);
            ClearPendingRecordState();
        } else if (result == CandidateDeliveryQueued) {
            pendingSelected_ = selectOk;
            pendingSelectedValid_ = selectOk;
            pendingDrain_ = true;
            pendingDrainSeq_ = selectedSeq;
            pendingChooseLanguage_ = chosenJudged;
        } else {
            if (selectOk && session && pendingRound_) {
                const uint64_t endUs = hunmin_session_now_us(nullptr);
                const uint64_t dt = ElapsedMs(pendingSuggestionUs_, endUs);
                (void)hunmin_suggestion_settle_v2(session, selectedSeq, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt,
                                                  UINT64_MAX, NULL, NULL);
            }
            /* Refused delivery: discard the local pending judgement, no switch. */
            ClearPendingRecordState();
        }
#else
        if (result == CandidateDeliveryQueued) {
            pendingDrain_ = true;
            pendingDrainSeq_ = 0;
            pendingChooseLanguage_ = chosenJudged;
        } else {
            if (result == CandidateDeliveryAcceptedNow)
                ApplyLocalPendingJudgement(pic, chosenJudged);
            ClearPendingRecordState();
        }
#endif
        if (result == CandidateDeliveryRefused)
            suggestRefused_++;
        TriggerSuggestionIngest();
        return true;
    }

    void OnCandidateDrainResult(bool accepted, uint64_t seq) override {
#ifdef HUNMIN_SUGGESTION_RECORD
        if (!pendingDrain_ || seq != pendingDrainSeq_)
            return; /* stale/already settled (focus loss/abandon) */
        pendingDrain_ = false;
        const int localLang = pendingChooseLanguage_;
        hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
        if (accepted) {
            if (session && pendingRound_ && pendingSelected_ && pendingSelectedValid_) {
                /* Queued interim acceptance settles kept only NOW at its drain
                 * boundary. */
                const uint64_t endUs = hunmin_session_now_us(nullptr);
                (void)hunmin_suggestion_round_boundary_at_v2_owner(session, recordOwner_, suggestOid_, NULL, endUs);
            }
            ApplyLocalPendingJudgement(nullptr, localLang);
        } else {
            suggestRefused_++;
            if (session && pendingRound_) {
                if (pendingSelected_ && pendingSelectedValid_) {
                    const uint64_t endUs = hunmin_session_now_us(nullptr);
                    const uint64_t dt = ElapsedMs(pendingSuggestionUs_, endUs);
                    (void)hunmin_suggestion_settle_v2(session, seq, HUNMIN_SUGGESTION_OUTCOME_UNKNOWN, dt, UINT64_MAX, NULL, NULL);
                } else {
                    /* Issue #512 validation rec 5: select failed so the queued
                     * drain has seq 0 and no chosen row was recorded selected
                     * (pendingSelected_ false). Focus loss/abandonment still
                     * settles the original pending round explicitly UNKNOWN
                     * instead of dropping tracking with it left pending. */
                    SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
                }
            }
            /* Refused/abandoned: discard the local pending judgement, no switch. */
        }
        ClearPendingRecordState();
#else
        (void)accepted;
        (void)seq;
        if (pendingDrain_ && seq == pendingDrainSeq_) {
            pendingDrain_ = false;
            const int localLang = pendingChooseLanguage_;
            if (!accepted)
                suggestRefused_++;
            else
                ApplyLocalPendingJudgement(nullptr, localLang);
            ClearPendingRecordState();
        }
#endif
        TriggerSuggestionIngest();
    }

    bool HasQueuedSelectedCandidate() const override {
        return pendingDrain_ && pendingSelected_;
    }

    void SettleQueuedSelectionBackspaceUndone() override {
#ifdef HUNMIN_SUGGESTION_RECORD
        hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
        if (session && pendingRound_ && pendingSelected_ && pendingSelectedValid_) {
            uint64_t seq = pendingDrainSeq_;
            if (seq) {
                const uint64_t endUs = hunmin_session_now_us(nullptr);
                const uint64_t dt = ElapsedMs(pendingSuggestionUs_, endUs);
                (void)hunmin_suggestion_settle_v2(session, seq, HUNMIN_SUGGESTION_OUTCOME_BACKSPACE_UNDONE,
                                                  dt, UINT64_MAX, NULL, NULL);
            }
        }
#endif
        /* Backspace removed the selection before settlement: discard local
         * judgement, no mode switch. */
        ClearPendingRecordState();
    }

    void RefreshSuggestion(ITfContext *pic, bool restoreOnly = false) override {
        InvalidateMixed();
        lastMetadataValid_ = false;
        hunmin_buffered_preedit *layer = backend_->Layer();
        lastRecordUs_ = 0;
        if (!layer || candActive_) {
            HideSuggestionPresentation();
            return;
        }
        HideSuggestionPresentation();
        const uint64_t t0 = hunmin_session_now_us(nullptr);
        const int n = hunmin_buffered_preedit_candidate_refresh(layer);
        suggestListGeneration_ =
            hunmin_buffered_preedit_candidate_list_generation(layer);
        /* #482 shown mapping: the engine's shown accessors are the single
         * source of truth for rows, ranks, confidence and records. */
        int shown = hunmin_buffered_preedit_candidate_shown_count(layer);
        if (shown > kMaxShownSuggestions) shown = kMaxShownSuggestions;

        std::vector<int> idx;
        std::vector<std::string> rows;
        for (int r = 0; r < shown; ++r) {
            const int ei = hunmin_buffered_preedit_candidate_shown_index(layer, r);
            if (ei < 0) break;
            const char *nfd = hunmin_buffered_preedit_candidate_text(layer, ei);
            rows.push_back(HunminPrecompose(nfd));
            idx.push_back(ei);
        }
        std::string kind, cause;
        if (!idx.empty()) {
            kind = hunmin_buffered_preedit_candidate_kind(layer, idx[0]);
            cause = hunmin_buffered_preedit_candidate_cause(layer, idx[0]);
        }
        const double margin = hunmin_buffered_preedit_candidate_margin(layer);
        const bool mValid = std::isfinite(margin);
        const bool mInf = std::isinf(margin) && margin > 0.0;
        const double mMilli = (mValid && !mInf) ? margin * 1000.0 : 0.0;
        std::string modelVersion;
#ifdef HUNMIN_SUGGESTION_RECORD
        char baseModel[49];
        if (hunmin_suggestion_base_model_version(
                hunmin_buffered_preedit_candidate_model_version(layer), baseModel))
            modelVersion = baseModel;
#else
        modelVersion = hunmin_buffered_preedit_candidate_model_version(layer);
#endif
        int typedKeyCount = hunmin_buffered_preedit_candidate_typed_key_count(layer);
        std::string typedNfd;
        {
            const int need = hunmin_buffered_preedit_candidate_typed_word_copy(layer, nullptr, 0);
            if (need > 0) {
                std::string buf((size_t)need, '\0');
                const int copied = hunmin_buffered_preedit_candidate_typed_word_copy(layer, &buf[0], (size_t)need);
                if (copied >= 0) {
                    buf.resize((size_t)copied);
                    typedNfd = buf;
                }
            }
        }
        const std::string typedPre = HunminPrecompose(typedNfd.c_str());
        lastRefreshUs_ = hunmin_session_now_us(nullptr) - t0;
        if (lastRefreshUs_ == 0)
            lastRefreshUs_ = 1; /* measured floor: positive model latency */
        lastSuggestionUs_ = t0;
        lastWallMs_ = hunmin_session_wall_ms();
        lastTypedPre_ = typedPre;
        lastModelVersion_ = modelVersion;
        lastTypedKeyCount_ = typedKeyCount;
        lastLatinMode_ = !backend_->HangulMode();
        const char *mixLay = backend_->HangulLayoutId();
        const char *mixLlay = backend_->LatinLayoutId();
        lastLay_ = (mixLay && *mixLay) ? mixLay : "";
        lastLlay_ = (mixLlay && *mixLlay) ? mixLlay : "";
        lastLlayOk_ = !lastLay_.empty() && !lastLlay_.empty() &&
                      (!lastLatinMode_ || lastLlay_ != lastLay_);
#ifdef HUNMIN_SUGGESTION_RECORD
        lastMetadataValid_ = !lastModelVersion_.empty() &&
                             lastModelVersion_.size() <= 48 &&
                             !lastLay_.empty() &&
                             (!lastLatinMode_ || lastLlayOk_);
#endif

        if (rows.empty()) {
            suggestListGeneration_ = 0;
            HideSuggestionPresentation();
            if (!restoreOnly) ScheduleMixed();
            return;
        }

        suggestActive_ = true;
        suggestEngineCount_ = n;
        suggestShownCount_ = (int)rows.size();
        suggestEngineIdx_ = idx;
        suggestRows_ = rows;
        {
            std::vector<int> pct(rows.size(), -1);
            for (size_t r = 0; r < rows.size(); ++r) {
                double conf = hunmin_buffered_preedit_candidate_confidence(layer, idx[r]);
                if (std::isfinite(conf)) {
                    int p = (int)std::floor(conf + 0.5);
                    if (p < 0) p = 0;
                    if (p > 100) p = 100;
                    pct[r] = p;
                }
            }
            suggestConfidencePct_ = pct;
        }
        suggestText_ = rows[0];
        suggestKind_ = kind;
        suggestCause_ = cause;
        suggestMarginValid_ = mValid;
        suggestMarginInfinite_ = mInf;
        suggestMarginMilli_ = mMilli;
        suggestOid_ = nextOid_++;
        suggestRecorded_ = false;
        suggestClickRow_ = 0;
        for (int i = 0; i < kMaxShownSuggestions; ++i)
            pendingSeqs_[i] = 0;
        if (pic) {
            SetSuggestPic(pic);
        } else {
            RevalidateSuggestPic();
        }

#ifdef HUNMIN_SUGGESTION_RECORD
        const uint64_t recStart = hunmin_session_now_us(nullptr);
        const uint64_t suggestionUs = hunmin_session_now_us(nullptr);
        const uint64_t wallMs = hunmin_session_wall_ms();
        const uint64_t listGuard = hunmin_buffered_preedit_candidate_list_guard(layer);
        const bool latinMode = !backend_->HangulMode();
        const char *layId = backend_->HangulLayoutId();
        const char *llayId = backend_->LatinLayoutId();
        const bool llayOk = llayId && *llayId && layId && *layId &&
                            (!latinMode || strcmp(llayId, layId) != 0);
        bool wroteAny = false;
        hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
        if (restoreOnly) pendingRound_ = false;
        if (!restoreOnly && session && hunmin_suggestion_frontend_enabled() && !suggestRows_.empty() && !modelVersion.empty() &&
            modelVersion.size() <= 48 && layId && *layId && (!latinMode || llayOk)) {
            pendingRound_ = true;
            pendingSuggestionUs_ = suggestionUs;
            pendingWallMs_ = wallMs;
            pendingSelected_ = false;
            pendingSelectedValid_ = false;
            pendingChooseLanguage_ = -1;
            pendingDrain_ = false;
            pendingDrainSeq_ = 0;
            for (int row = 0; row < suggestShownCount_; ++row) {
                const int ei = suggestEngineIdx_[row];
                hunmin_suggestion_input_v2 in2{};
                hunmin_suggestion_input &in = in2.v1;
                in.wt = wallMs;
                in.lat = lastRefreshUs_;
                in.mv = modelVersion.c_str();
                in.sf = "physical";
                in.fe = "tsf";
                in.lay = layId;
                if (llayOk)
                    in.llay = llayId;
                in.mode = latinMode ? "latin" : "hangul";
                const char *engineKind = hunmin_buffered_preedit_candidate_kind(layer, ei);
                const bool completion = !strcmp(engineKind, "completion");
                in.ok = completion ? "completion" : "typo";
                if (completion) {
                    in.cause = "none";
                    in.eu = "none";
                    in.ei = 255;
                    in.ep = "none";
                    in.ew = 0;
                    in.ed = 0;
                } else {
                    const char *mapped = MappedCause(hunmin_buffered_preedit_candidate_cause(layer, ei));
                    const int firstError = hunmin_buffered_preedit_candidate_first_error(layer, ei);
                    const bool endOk = !strcmp(mapped, "omission") || !strcmp(mapped, "doubling");
                    bool represented = strcmp(mapped, "unknown") != 0;
                    if (represented && firstError >= 0 && typedKeyCount > 0 && typedKeyCount <= 254 && firstError <= 254) {
                        const bool posOk = (firstError < typedKeyCount) || (firstError == typedKeyCount && endOk);
                        if (!posOk)
                            represented = false;
                    } else if (represented) {
                        represented = false;
                    }
                    in.ed = 1;
                    if (represented) {
                        in.cause = mapped;
                        in.eu = "key";
                        in.ei = (uint16_t)firstError;
                        in.ew = (uint16_t)typedKeyCount;
                        in.ep = DerivedEp((uint32_t)firstError, (uint32_t)typedKeyCount);
                    } else {
                        /* Schema-valid lossy fallback for an unrepresentable
                         * position/cause (diagnostic counter below). */
                        in.cause = "unknown";
                        in.eu = "none";
                        in.ei = 255;
                        in.ew = 0;
                        in.ep = "none";
                        suggestWriteErrors_++;
                    }
                }
                in.gm = (uint16_t)suggestion_map_guard_bits(
                    hunmin_buffered_preedit_candidate_guard(layer, ei), (unsigned)listGuard);
                const double fFreq = hunmin_buffered_preedit_candidate_feature(layer, ei, "frequency");
                const double fCtx = hunmin_buffered_preedit_candidate_feature(layer, ei, "context");
                const double fEc = hunmin_buffered_preedit_candidate_feature(layer, ei, "edit_cost");
                const double sc = hunmin_buffered_preedit_candidate_score(layer, ei);
                in.mr = 0xFFFFFFFFu;
                in.kr = 0xFFFFFFFFu;
                in.kf = 0;
                in.fm = 0;
                if (std::isfinite(fFreq)) {
                    in.fm |= 0x0001u;
                    in.fq = ClampInt32(fFreq * 1000000.0);
                }
                const char *cl = hunmin_buffered_preedit_candidate_language(layer, ei);
                const char *ck = hunmin_buffered_preedit_candidate_source_kind(layer, ei);
                const int co = hunmin_buffered_preedit_candidate_opposite(layer, ei);
                const bool koreanSource = ck && (!strcmp(ck, "lexicon") || !strcmp(ck, "ending"));
                if (koreanSource && std::isfinite(fCtx)) {
                    in.fm |= 0x0004u;
                    in.cx = ClampInt32(fCtx * 1000000.0);
                } else {
                    in.cx = 0;
                }
                if (std::isfinite(fEc)) {
                    in.fm |= 0x0008u;
                    in.ec = ClampUInt32(fEc * 1000.0);
                }
                in.sc = (int)hunmin_candidate_score_to_sc(std::isfinite(sc) ? sc : 0.0);
                in.rk = (uint8_t)row;
                in.on = (uint8_t)suggestShownCount_;
                in.sid = suggestOid_;
                in.shown = 1;
                in.suggested_word = suggestRows_[row].c_str();
                in.typed_word = typedPre.c_str();
                double conf = hunmin_buffered_preedit_candidate_confidence(layer, ei);
                int cf = std::isfinite(conf) ? (int)std::floor(conf + 0.5) : -1;
                if (cf < 0) cf = 0;
                if (cf > 100) cf = 100;
                in2.cl = (cl && *cl) ? cl : "hangul";
                in2.co = (uint8_t)(co > 0 ? 1 : 0);
                in2.ck = (ck && *ck) ? ck : "other";
                in2.cf = (uint8_t)cf;
                in2.cv = HUNMIN_CANDIDATE_CONFIDENCE_FORMULA;
                in2.mc = "none";
                hunmin_suggestion_write_result wr{};
                const int rc = hunmin_suggestion_write_at_v2_owner(
                    session, recordOwner_, &in2, suggestionUs, wallMs, &wr);
                if (rc == 0 && wr.rc == 0 && wr.seq > 0) {
                    pendingSeqs_[row] = wr.seq;
                    wroteAny = true;
                } else if (rc != 0 || wr.rc != 0) {
                    suggestWriteErrors_++;
                }
            }
            if (!wroteAny)
                ClearPendingRecordState();
        } else if (modelVersion.size() > 48) {
            suggestWriteErrors_++; /* model version cap diagnostic */
        }
        suggestRecorded_ = wroteAny;
        lastRecordUs_ = hunmin_session_now_us(nullptr) - recStart;
        if (wroteAny)
            backend_->SyncSuggestionEngine();
#else
        (void)typedKeyCount;
        (void)modelVersion;
        (void)typedPre;
        pendingRound_ = false;
#endif
        UpdateSuggestionWindow();
        if (!restoreOnly) ScheduleMixed();
    }

    void PollMixed() override {
        if (parked_ || (backend_ && !backend_->DeliveryHasFocus()))
            return;
        DrainMixedReady();
    }
    void SaveLegacyState() override {
        if (!backend_ || !backend_->EngineContext()) {
            if (legacySuggest_) {
                hunmin_suggest_state_free(legacySuggest_);
                legacySuggest_ = nullptr;
            }
            return;
        }
        if (legacySuggest_) {
            hunmin_suggest_state_free(legacySuggest_);
            legacySuggest_ = nullptr;
        }
        legacySuggest_ = hunmin_suggest_state_save(backend_->EngineContext());
    }
    void RestoreLegacyState() override {
        hunmin_ctx *ctx = backend_ ? backend_->EngineContext() : nullptr;
        if (!ctx) {
            if (!parked_ && legacySuggest_) {
                hunmin_suggest_state_free(legacySuggest_);
                legacySuggest_ = nullptr;
            }
            return;
        }
        if (legacySuggest_) {
            hunmin_suggest_state_restore(ctx, legacySuggest_);
            /* A temporary-focus park keeps its snapshot until the actual
             * focus return (ResumeFromInactive unparks first); exchanges
             * while still unfocused must not consume it. */
            if (!parked_) {
                hunmin_suggest_state_free(legacySuggest_);
                legacySuggest_ = nullptr;
            }
        } else {
            /* No snapshot means the flow has no saved legacy state (closed,
             * failed save or explicitly reset): clear any stale process-global
             * list/session rather than inheriting another document's. */
            hunmin_suggest_cancel(ctx);
        }
    }
    void ParkForInactive() override {
        if (!parked_) {
            parked_ = true;
            SaveLegacyState();
        }
        /* FE27: a cached context/view pointer belongs to the active view; drop
         * it while parked so return reconciles against the live context. */
        ClearSuggestPic();
        /* Keep deferred mixed work: PollMixed stays quiet until resume (the
         * worker may still complete into the owner-ready slot). */
        candWnd_.Hide();
    }
    void ResumeFromInactive() override {
        if (!parked_)
            return;
        if (backend_ && !backend_->DeliveryHasFocus())
            return;
        parked_ = false;
        RestoreLegacyState();
        PollMixed(); /* publish a mixed result that became ready while parked */
        ITfContext *pic = backend_ ? backend_->LastCtx() : nullptr;
        if (pic && suggestActive_)
            UpdateSuggestionWindow();
        else if (pic && candActive_)
            Update(pic);
    }

    void OnKeyDeliverySettled(ITfContext *pic, bool restoreOnly = false) override {
        InvalidateMixed();
        std::string finalWord;
        const bool have = CaptureTypedWord(&finalWord);
        /* Post-key capture: an observed empty word (e.g. Backspace delete-all)
         * is a real final word, never "unobserved". */
        const bool hasFinal = have;
        const bool hadPending = pendingRound_;
        if (pendingRound_) {
            if (pendingSelected_ && pendingDrain_) {
                /* Should not survive FlushPendingDocWrites at key entry; if it
                 * does, an abandoned selected-uncommitted becomes UNKNOWN. */
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
            } else if (hasFinal) {
                SettleRoundBoundary(finalWord);
            } else {
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
            }
        }
        ClearPendingRecordState();
        HideSuggestionPresentation();
        if (hadPending) TriggerSuggestionIngest();
        if (candActive_)
            return; /* Hanja owns the surface; FE24 suspended */
        RefreshSuggestion(pic, restoreOnly);
    }

    void OnBoundaryBeforeDelivery(const std::string &finalWordPrecomposed, bool hasFinalWord) override {
        InvalidateMixed();
        if (pendingRound_) {
            if (pendingSelected_ && pendingDrain_) {
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
            } else if (hasFinalWord) {
                SettleRoundBoundary(finalWordPrecomposed);
            } else {
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
            }
        }
        ClearPendingRecordState();
        HideSuggestionPresentation();
        TriggerSuggestionIngest();
    }

    void CloseSuggestionBeforeReclassify(const std::string &finalWordPrecomposed, bool hasFinalWord) override {
        OnBoundaryBeforeDelivery(finalWordPrecomposed, hasFinalWord);
    }

    void DismissForHanja(ITfContext *pic) override {
        (void)pic;
        std::string finalWord;
        const bool have = CaptureTypedWord(&finalWord);
        OnBoundaryBeforeDelivery(finalWord, have && !finalWord.empty());
    }

    void SettlePendingModeSwitched() override {
        InvalidateMixed();
        if (pendingRound_)
            SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_MODE_SWITCHED);
        ClearPendingRecordState();
        HideSuggestionPresentation();
        TriggerSuggestionIngest();
    }

    void SettlePendingUnknown() override {
        InvalidateMixed();
        if (pendingRound_)
            SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
        ClearPendingRecordState();
        HideSuggestionPresentation();
        TriggerSuggestionIngest();
    }

    void HideSuggestionAfterExternalSettle() override {
        InvalidateMixed();
        /* The shared hook already entered secure and settled UNKNOWN. Do not
         * re-settle or overwrite; just hide the presentation and forget our
         * tracking of that round. */
        ClearPendingRecordState();
        HideSuggestionPresentation();
    }

    void OnContextChange(const std::string &finalWordPrecomposed, bool hasFinalWord) override {
        InvalidateMixed();
        if (pendingRound_) {
            if (pendingSelected_) {
                /* Focus/document change before a queued candidate drain settles
                 * explicit UNKNOWN preserving sd. */
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
            } else if (hasFinalWord) {
                SettleRoundBoundary(finalWordPrecomposed);
            } else {
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
            }
        }
        ClearPendingRecordState();
        HideSuggestionPresentation();
        /* FE27/ReconcileRestoredContext: the cached view may be the old
         * same-document context; the next refresh/reconcile binds the live one. */
        ClearSuggestPic();
        TriggerSuggestionIngest();
    }

    void OnRowClick(int row) {
        if (!suggestActive_ || row < 0 || row >= suggestShownCount_)
            return;
        const std::string clicked = suggestRows_[row];
        backend_->FlushPending();
        if (!suggestActive_)
            return;
        /* Match the clicked row text to the current offered candidate; a stale
         * row is a no-op. */
        for (size_t i = 0; i < suggestRows_.size(); ++i) {
            if (suggestRows_[i] == clicked) {
                ChooseSuggestion(SuggestPicOrCurrent(), (int)i);
                return;
            }
        }
    }

private:
    void ApplyLocalPendingJudgement(ITfContext *pic, int language) {
        if (language < 0) return;
        ITfContext *ctx = pic ? pic : SuggestPicOrCurrent();
        (void)backend_->ApplyCandidateJudgement(ctx, language);
    }

    void ClearSuggestPic() {
        if (suggestPic_) {
            suggestPic_->Release();
            suggestPic_ = nullptr;
        }
    }
    void SetSuggestPic(ITfContext *pic) {
        if (suggestPic_ == pic)
            return;
        ClearSuggestPic();
        if (pic) {
            suggestPic_ = pic;
            suggestPic_->AddRef();
        }
    }
    /* The cached suggestion view is valid only while it is the live key
     * context; a same-document view switch or parked return replaces it. */
    void RevalidateSuggestPic() {
        ITfContext *last = backend_ ? backend_->LastCtx() : nullptr;
        if (suggestPic_ != last)
            SetSuggestPic(last);
    }
    ITfContext *SuggestPicOrCurrent() {
        RevalidateSuggestPic();
        return suggestPic_;
    }

    /* Host cancel hook: mark the outstanding job cancelled so the worker
     * skips queued compute/owner post and clears the owner reference. */
    void CancelMixedJob(uint64_t job) {
        if (!job) return;
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            mixedCancelled_.insert(job);
        }
        mixedCv_.notify_all();
    }

    void InvalidateMixed() {
        const uint64_t oldJob = mixedActiveJob_;
        mixedActiveJob_ = 0;
        ++mixedJobSeq_;
        if (oldJob) CancelMixedJob(oldJob);
        if (mixedReq_) {
            hunmin_buffered_preedit_candidate_mixed_request_cancel(mixedReq_);
            hunmin_buffered_preedit_candidate_mixed_request_release(mixedReq_);
            mixedReq_ = nullptr;
        }
        if (backend_) {
            if (hunmin_buffered_preedit *layer = backend_->Layer())
                hunmin_buffered_preedit_candidate_mixed_discard(layer);
        }
        DrainMixedReady();
    }

    void EnsureMixedWindow() {
        if (mixedHwnd_)
            return;
        static bool registered = false;
        HINSTANCE inst = GetModuleHandleW(nullptr);
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof wc;
            wc.lpfnWndProc = &HunminMixedWndProc;
            wc.hInstance = inst;
            wc.lpszClassName = L"HunminTsfMixedNotify";
            if (RegisterClassExW(&wc) ||
                GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
                registered = true;
        }
        if (!registered)
            return;
        HWND h = CreateWindowExW(0, L"HunminTsfMixedNotify", L"", 0, 0, 0, 0, 0,
                                 HWND_MESSAGE, nullptr, inst, nullptr);
        if (h) {
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)this);
            mixedHwnd_ = h;
        }
    }

    void ScheduleMixed() {
        hunmin_buffered_preedit *layer = backend_ ? backend_->Layer() : nullptr;
        if (!layer)
            return;
        hunmin_mixed_request *req = nullptr;
        if (!hunmin_buffered_preedit_candidate_mixed_request_new(layer, &req) ||
            !req) {
            hunmin_buffered_preedit_candidate_mixed_discard(layer);
            return;
        }
        EnsureMixedWindow();
        ++mixedJobSeq_;
        const uint64_t job = mixedJobSeq_;
        mixedActiveJob_ = job;
        mixedReq_ = req;
        hunmin_buffered_preedit_candidate_mixed_request_retain(req);
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            if (!mixedThreadStarted_) {
                mixedStop_.store(false);
                mixedThread_ = std::thread([this]() { MixedWorkerLoop(); });
                mixedThreadStarted_ = true;
            }
            mixedQueue_.push_back(MixedJob{job, req});
        }
        mixedCv_.notify_one();
    }

    /* TSF's host post_owner equivalent: workers hand the scheduler ref to
     * this method, which stages the owner completion and posts the hidden
     * window message; owner-thread PollMixed drains complete + release. */
    bool PostMixedOwner(uint64_t job, hunmin_mixed_request *req) {
        HWND hwnd = nullptr;
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            if (mixedStop_.load()) return false;
            if (mixedCancelled_.erase(job) > 0) return false;
            if (mixedReadyReq_ && mixedReadyReq_ != req)
                hunmin_buffered_preedit_candidate_mixed_request_release(
                    mixedReadyReq_);
            mixedReadyJob_ = job;
            mixedReadyReq_ = req;
            hwnd = mixedHwnd_;
        }
        if (hwnd)
            PostMessageW(hwnd, kHunminMixedNotifyMsg, 0, 0);
        return true;
    }

    void MixedWorkerLoop() {
        for (;;) {
            MixedJob job;
            bool skip = false;
            {
                std::unique_lock<std::mutex> lk(mixedMu_);
                mixedCv_.wait(lk, [this]() {
                    return mixedStop_.load() || !mixedQueue_.empty();
                });
                if (mixedStop_.load())
                    break;
                job = mixedQueue_.front();
                mixedQueue_.pop_front();
                if (mixedCancelled_.erase(job.job) > 0)
                    skip = true;
            }
            if (skip) {
                hunmin_buffered_preedit_candidate_mixed_request_release(job.req);
                continue;
            }
            int rc = 1;
            bool stopped_or_cancelled = false;
            while (rc == 1) {
                bool stop = mixedStop_.load();
                bool cancelled = false;
                {
                    std::lock_guard<std::mutex> lk(mixedMu_);
                    stop = stop || mixedStop_.load();
                    cancelled = mixedCancelled_.count(job.job) > 0;
                }
                if (stop || cancelled) {
                    stopped_or_cancelled = true;
                    break;
                }
                rc = hunmin_buffered_preedit_candidate_mixed_request_compute(
                    job.req, 4);
            }
            if (rc == 2 && !stopped_or_cancelled &&
                PostMixedOwner(job.job, job.req)) {
                /* scheduler ref transferred to the owner ready slot */
            } else {
                {
                    std::lock_guard<std::mutex> lk(mixedMu_);
                    mixedCancelled_.erase(job.job);
                }
                hunmin_buffered_preedit_candidate_mixed_request_release(job.req);
            }
        }
    }

    void StopMixed() {
        if (mixedActiveJob_) CancelMixedJob(mixedActiveJob_);
        mixedActiveJob_ = 0;
        ++mixedJobSeq_;
        if (mixedReq_) {
            hunmin_buffered_preedit_candidate_mixed_request_cancel(mixedReq_);
            hunmin_buffered_preedit_candidate_mixed_request_release(mixedReq_);
            mixedReq_ = nullptr;
        }
        if (backend_) {
            if (hunmin_buffered_preedit *layer = backend_->Layer())
                hunmin_buffered_preedit_candidate_mixed_discard(layer);
        }
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            mixedStop_.store(true);
        }
        mixedCv_.notify_all();
        if (mixedThreadStarted_) {
            if (mixedThread_.joinable())
                mixedThread_.join();
            mixedThreadStarted_ = false;
        }
        std::deque<MixedJob> queued;
        hunmin_mixed_request *ready = nullptr;
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            queued.swap(mixedQueue_);
            ready = mixedReadyReq_;
            mixedReadyReq_ = nullptr;
            mixedReadyJob_ = 0;
            mixedCancelled_.clear();
        }
        for (MixedJob &j : queued)
            hunmin_buffered_preedit_candidate_mixed_request_release(j.req);
        if (ready)
            hunmin_buffered_preedit_candidate_mixed_request_release(ready);
        if (mixedHwnd_) {
            DestroyWindow(mixedHwnd_);
            mixedHwnd_ = nullptr;
        }
    }

    void DropMixedOwner(hunmin_mixed_request *req) {
        if (mixedReq_ != req)
            return;
        mixedReq_ = nullptr;
        mixedActiveJob_ = 0;
        ++mixedJobSeq_;
        hunmin_buffered_preedit_candidate_mixed_request_cancel(req);
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        if (backend_) {
            if (hunmin_buffered_preedit *layer = backend_->Layer())
                hunmin_buffered_preedit_candidate_mixed_discard(layer);
        }
    }

    void DrainMixedReady() {
        uint64_t job = 0;
        hunmin_mixed_request *req = nullptr;
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            job = mixedReadyJob_;
            req = mixedReadyReq_;
            mixedReadyJob_ = 0;
            mixedReadyReq_ = nullptr;
        }
        if (!req)
            return;
        if (job != mixedJobSeq_ || req != mixedReq_) {
            /* Stale completion (newer key/boundary/teardown): drop the worker
             * reference without touching the live owner request. */
            {
                std::lock_guard<std::mutex> lk(mixedMu_);
                mixedCancelled_.erase(job);
            }
            hunmin_buffered_preedit_candidate_mixed_request_release(req);
            return;
        }
        ApplyMixedReady(req);
        {
            std::lock_guard<std::mutex> lk(mixedMu_);
            mixedCancelled_.erase(job);
        }
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
    }

    void ApplyMixedReady(hunmin_mixed_request *req) {
        hunmin_buffered_preedit *layer = backend_ ? backend_->Layer() : nullptr;
        if (!layer) {
            DropMixedOwner(req);
            return;
        }
        hunmin_mixed_stage *staged = nullptr;
        if (!hunmin_buffered_preedit_candidate_mixed_prepare_publish(
                layer, req, &staged) || !staged) {
            DropMixedOwner(req);
            return;
        }
        const int shown =
            hunmin_buffered_preedit_candidate_mixed_stage_shown_count(staged);
        const int total =
            hunmin_buffered_preedit_candidate_mixed_stage_count(staged);
        if (shown <= 0 || shown > kMaxShownSuggestions) {
            hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
            DropMixedOwner(req);
            return;
        }
        std::vector<int> idx;
        std::vector<std::string> rows;
        std::vector<int> pct;
        for (int r = 0; r < shown; ++r) {
            const int ei =
                hunmin_buffered_preedit_candidate_mixed_stage_shown_index(staged, r);
            if (ei < 0) {
                hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
                DropMixedOwner(req);
                return;
            }
            const char *nfd =
                hunmin_buffered_preedit_candidate_mixed_stage_text(staged, ei);
            rows.push_back(HunminPrecompose(nfd ? nfd : ""));
            idx.push_back(ei);
            const double conf =
                hunmin_buffered_preedit_candidate_mixed_stage_confidence(staged, ei);
            int p = std::isfinite(conf) ? (int)std::floor(conf + 0.5) : -1;
            if (p < 0) p = 0;
            if (p > 100) p = 100;
            pct.push_back(p);
        }
        const int firstEi = idx[0];
        const char *firstKind =
            hunmin_buffered_preedit_candidate_mixed_stage_kind(staged, firstEi);
        const char *firstCause =
            hunmin_buffered_preedit_candidate_mixed_stage_cause(staged, firstEi);
        std::string kind = firstKind ? firstKind : "";
        std::string cause = firstCause ? firstCause : "";

        bool precommitted = false;
        bool abortPublish = false;
#ifdef HUNMIN_SUGGESTION_RECORD
        const uint64_t eventUs = hunmin_session_now_us(nullptr);
        hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
        const bool fe25 = session && hunmin_suggestion_frontend_enabled() &&
                          !hunmin_suggestion_frontend_is_secure();
        if (fe25) {
            if (!lastMetadataValid_) {
                abortPublish = true;
            } else {
                std::vector<hunmin_suggestion_input_v2> inputs;
                const uint64_t suggestionUs =
                    pendingRound_ ? pendingSuggestionUs_ : lastSuggestionUs_;
                const uint64_t handleWallMs =
                    pendingWallMs_ ? pendingWallMs_ : lastWallMs_;
                const uint64_t inputSid =
                    pendingRound_ ? suggestOid_ : nextOid_++;
                if (pendingSelected_ || pendingDrain_ || suggestionUs == 0 ||
                    handleWallMs == 0) {
                    abortPublish = true;
                } else if (!BuildStagedInputs(staged, rows, shown, suggestionUs,
                                              handleWallMs, eventUs, inputSid,
                                              inputs)) {
                    abortPublish = true;
                } else if (pendingRound_) {
                    hunmin_suggestion_round_handle h;
                    memset(&h, 0, sizeof h);
                    h.sid = suggestOid_;
                    h.suggestion_us = pendingSuggestionUs_;
                    h.wall_ms = handleWallMs;
                    h.nseq = 0;
                    for (int i = 0; i < kMaxShownSuggestions; ++i)
                        if (pendingSeqs_[i])
                            h.seq[h.nseq++] = pendingSeqs_[i];
                    if (h.nseq < 1 ||
                        hunmin_suggestion_replace_shown_round_at_v2(
                            session, &h, inputs.data(), shown, eventUs) != 0) {
                        abortPublish = true;
                    } else {
                        pendingRound_ = true;
                        pendingSuggestionUs_ = h.suggestion_us;
                        pendingWallMs_ = h.wall_ms;
                        pendingSelected_ = false;
                        pendingSelectedValid_ = false;
                        pendingChooseLanguage_ = -1;
                        pendingDrain_ = false;
                        pendingDrainSeq_ = 0;
                        for (int i = 0; i < kMaxShownSuggestions; ++i)
                            pendingSeqs_[i] = 0;
                        for (int i = 0; i < h.nseq && i < kMaxShownSuggestions; ++i)
                            pendingSeqs_[i] = h.seq[i];
                        precommitted = true;
                    }
                } else {
                    hunmin_suggestion_round_handle h;
                    memset(&h, 0, sizeof h);
                    if (hunmin_suggestion_write_round_at_v2_owner(
                            session, recordOwner_, inputs.data(), shown,
                            suggestionUs, handleWallMs, &h) != 0 || h.nseq < 1) {
                        abortPublish = true;
                    } else {
                        suggestOid_ = h.sid;
                        pendingRound_ = true;
                        pendingSuggestionUs_ = h.suggestion_us;
                        pendingWallMs_ = h.wall_ms;
                        pendingSelected_ = false;
                        pendingSelectedValid_ = false;
                        pendingChooseLanguage_ = -1;
                        pendingDrain_ = false;
                        pendingDrainSeq_ = 0;
                        for (int i = 0; i < kMaxShownSuggestions; ++i)
                            pendingSeqs_[i] = 0;
                        for (int i = 0; i < h.nseq && i < kMaxShownSuggestions; ++i)
                            pendingSeqs_[i] = h.seq[i];
                        precommitted = true;
                    }
                }
            }
        }
#else
        (void)precommitted;
#endif
        if (abortPublish) {
            hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
            DropMixedOwner(req);
            return;
        }
        const uint64_t epoch =
            hunmin_buffered_preedit_candidate_mixed_commit_publish(layer, staged);
        if (epoch == 0) {
            hunmin_buffered_preedit_candidate_mixed_stage_discard(staged);
#ifdef HUNMIN_SUGGESTION_RECORD
            if (precommitted) {
                SettleAllExplicit(HUNMIN_SUGGESTION_OUTCOME_UNKNOWN);
                ClearPendingRecordState();
            }
#endif
            DropMixedOwner(req);
            return;
        }
        suggestActive_ = true;
        suggestEngineCount_ = total;
        suggestShownCount_ = shown;
        suggestEngineIdx_ = std::move(idx);
        suggestRows_ = std::move(rows);
        suggestConfidencePct_ = std::move(pct);
        suggestText_ = suggestRows_[0];
        suggestKind_ = kind;
        suggestCause_ = cause;
        const double margin =
            hunmin_buffered_preedit_candidate_margin(layer);
        const bool mValid = std::isfinite(margin);
        const bool mInf = std::isinf(margin) && margin > 0.0;
        suggestMarginValid_ = mValid;
        suggestMarginInfinite_ = mInf;
        suggestMarginMilli_ = (mValid && !mInf) ? margin * 1000.0 : 0.0;
        suggestListGeneration_ = epoch;
        suggestRecorded_ = precommitted;
        suggestClickRow_ = 0;
        RevalidateSuggestPic();
#ifdef HUNMIN_SUGGESTION_RECORD
        if (precommitted)
            backend_->SyncSuggestionEngine();
#endif
        mixedReq_ = nullptr;
        mixedActiveJob_ = 0;
        ++mixedJobSeq_;
        hunmin_buffered_preedit_candidate_mixed_request_release(req);
        UpdateSuggestionWindow();
    }

#ifdef HUNMIN_SUGGESTION_RECORD
    bool BuildStagedInputs(const hunmin_mixed_stage *staged,
                           const std::vector<std::string> &rows, int shown,
                           uint64_t suggestionUs, uint64_t wallMs,
                           uint64_t eventUs, uint64_t sid,
                           std::vector<hunmin_suggestion_input_v2> &out) const {
        if (!lastMetadataValid_ || lastModelVersion_.empty() ||
            lastModelVersion_.size() > 48 || lastLay_.empty() ||
            (lastLatinMode_ && !lastLlayOk_) || wallMs == 0)
            return false;
        const uint64_t lat = eventUs >= suggestionUs ? eventUs - suggestionUs : 0;
        const unsigned listGuard =
            hunmin_buffered_preedit_candidate_mixed_stage_list_guard(staged);
        out.assign((size_t)shown, hunmin_suggestion_input_v2{});
        for (int r = 0; r < shown; ++r) {
            const int ei =
                hunmin_buffered_preedit_candidate_mixed_stage_shown_index(staged, r);
            if (ei < 0)
                return false;
            hunmin_suggestion_input_v2 &in2 = out[(size_t)r];
            hunmin_suggestion_input &in = in2.v1;
            in.wt = wallMs;
            in.t = suggestionUs / 1000ull;
            in.lat = lat;
            in.mv = lastModelVersion_.c_str();
            in.sf = "physical";
            in.fe = "tsf";
            in.lay = lastLay_.c_str();
            in.llay = lastLlayOk_ ? lastLlay_.c_str() : nullptr;
            in.mode = lastLatinMode_ ? "latin" : "hangul";
            const char *engineKind =
                hunmin_buffered_preedit_candidate_mixed_stage_kind(staged, ei);
            const bool completion =
                engineKind && !strcmp(engineKind, "completion");
            in.ok = completion ? "completion" : "typo";
            if (completion) {
                in.cause = "none";
                in.eu = "none";
                in.ei = 255;
                in.ep = "none";
                in.ew = 0;
                in.ed = 0;
            } else {
                const char *engineCause =
                    hunmin_buffered_preedit_candidate_mixed_stage_cause(staged, ei);
                const char *mapped = MappedCause(engineCause);
                const int firstError =
                    hunmin_buffered_preedit_candidate_mixed_stage_first_error(staged, ei);
                const int typedKeyCount = lastTypedKeyCount_;
                const bool endOk =
                    !strcmp(mapped, "omission") || !strcmp(mapped, "doubling");
                bool represented = strcmp(mapped, "unknown") != 0;
                if (represented && firstError >= 0 && typedKeyCount > 0 &&
                    typedKeyCount <= 254 && firstError <= 254) {
                    const bool posOk = (firstError < typedKeyCount) ||
                                       (firstError == typedKeyCount && endOk);
                    if (!posOk)
                        represented = false;
                } else if (represented) {
                    represented = false;
                }
                in.ed = 1;
                if (represented) {
                    in.cause = mapped;
                    in.eu = "key";
                    in.ei = (uint16_t)firstError;
                    in.ew = (uint16_t)typedKeyCount;
                    in.ep = DerivedEp((uint32_t)firstError, (uint32_t)typedKeyCount);
                } else {
                    in.cause = "unknown";
                    in.eu = "none";
                    in.ei = 255;
                    in.ew = 0;
                    in.ep = "none";
                }
            }
            const unsigned guard =
                hunmin_buffered_preedit_candidate_mixed_stage_guard(staged, ei);
            in.gm = (uint16_t)suggestion_map_guard_bits(guard, listGuard);
            const double fFreq = hunmin_buffered_preedit_candidate_mixed_stage_feature(
                staged, ei, "frequency");
            const double fCtx = hunmin_buffered_preedit_candidate_mixed_stage_feature(
                staged, ei, "context");
            const double fEc = hunmin_buffered_preedit_candidate_mixed_stage_feature(
                staged, ei, "edit_cost");
            const double sc =
                hunmin_buffered_preedit_candidate_mixed_stage_score(staged, ei);
            in.mr = 0xFFFFFFFFu;
            in.kr = 0xFFFFFFFFu;
            in.kf = 0;
            in.fm = 0;
            if (std::isfinite(fFreq)) {
                in.fm |= 0x0001u;
                in.fq = ClampInt32(fFreq * 1000000.0);
            }
            const char *cl =
                hunmin_buffered_preedit_candidate_mixed_stage_language(staged, ei);
            const char *ck =
                hunmin_buffered_preedit_candidate_mixed_stage_source_kind(staged, ei);
            const int co =
                hunmin_buffered_preedit_candidate_mixed_stage_opposite(staged, ei);
            const bool koreanSource =
                ck && (!strcmp(ck, "lexicon") || !strcmp(ck, "ending"));
            if (koreanSource && std::isfinite(fCtx)) {
                in.fm |= 0x0004u;
                in.cx = ClampInt32(fCtx * 1000000.0);
            } else {
                in.cx = 0;
            }
            if (std::isfinite(fEc)) {
                in.fm |= 0x0008u;
                in.ec = ClampUInt32(fEc * 1000.0);
            }
            in.sc = (int)hunmin_candidate_score_to_sc(std::isfinite(sc) ? sc : 0.0);
            in.rk = (uint8_t)r;
            in.on = (uint8_t)shown;
            in.sid = sid;
            in.shown = 1;
            in.suggested_word = rows[(size_t)r].c_str();
            in.typed_word = lastTypedPre_.c_str();
            const double conf =
                hunmin_buffered_preedit_candidate_mixed_stage_confidence(staged, ei);
            int cf = std::isfinite(conf) ? (int)std::floor(conf + 0.5) : -1;
            if (cf < 0) cf = 0;
            if (cf > 100) cf = 100;
            in2.cl = (cl && *cl) ? cl : "hangul";
            in2.co = (uint8_t)(co > 0 ? 1 : 0);
            in2.ck = (ck && *ck) ? ck : "other";
            in2.cf = (uint8_t)cf;
            in2.cv = HUNMIN_CANDIDATE_CONFIDENCE_FORMULA;
            in2.mc = "none";
        }
        return true;
    }
#endif

    void ClearPendingRecordState() {
        pendingRound_ = false;
        pendingSelected_ = false;
        pendingSelectedValid_ = false;
        pendingChooseLanguage_ = -1;
        pendingDrain_ = false;
        pendingDrainSeq_ = 0;
        pendingSuggestionUs_ = 0;
        pendingWallMs_ = 0;
        for (int i = 0; i < kMaxShownSuggestions; ++i)
            pendingSeqs_[i] = 0;
    }

    void HideSuggestionPresentation() {
        suggestActive_ = false;
        suggestEngineCount_ = 0;
        suggestShownCount_ = 0;
        suggestEngineIdx_.clear();
        suggestRows_.clear();
        suggestConfidencePct_.clear();
        suggestText_.clear();
        suggestKind_.clear();
        suggestCause_.clear();
        suggestMarginValid_ = false;
        suggestMarginInfinite_ = false;
        suggestMarginMilli_ = 0.0;
        suggestRecorded_ = false;
        if (!candActive_)
            candWnd_.Hide();
    }

    bool CaptureTypedWord(std::string *out) {
        out->clear();
        hunmin_buffered_preedit *layer = backend_->Layer();
        if (!layer)
            return false;
        const int need = hunmin_buffered_preedit_candidate_typed_word_copy(layer, nullptr, 0);
        if (need <= 0)
            return true;
        std::string buf((size_t)need, '\0');
        const int copied = hunmin_buffered_preedit_candidate_typed_word_copy(layer, &buf[0], (size_t)need);
        if (copied < 0)
            return false;
        buf.resize((size_t)copied);
        *out = HunminPrecompose(buf.c_str());
        return true;
    }

    void SettleRoundBoundary(const std::string &finalWordPrecomposed) {
#ifdef HUNMIN_SUGGESTION_RECORD
        if (pendingRound_) {
            hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
            if (session)
                (void)hunmin_suggestion_round_boundary_at_v2_owner(
                    session, recordOwner_, suggestOid_, finalWordPrecomposed.c_str(),
                    hunmin_session_now_us(nullptr));
        }
#else
        (void)finalWordPrecomposed;
#endif
    }

    void SettleAllExplicit(int outcome) {
#ifdef HUNMIN_SUGGESTION_RECORD
        if (pendingRound_) {
            hunmin_suggestion_session *session = hunmin_suggestion_frontend_session();
            if (session) {
                const uint64_t endUs = hunmin_session_now_us(nullptr);
                const uint64_t dt = ElapsedMs(pendingSuggestionUs_, endUs);
                for (int i = 0; i < kMaxShownSuggestions; ++i) {
                    if (!pendingSeqs_[i])
                        continue;
                    const int rc = hunmin_suggestion_settle_v2(session, pendingSeqs_[i], outcome, dt, UINT64_MAX, NULL, NULL);
                    (void)rc; /* stale (already not-chosen/settled) is benign */
                }
            }
        }
#else
        (void)outcome;
#endif
    }

    void UpdateSuggestionWindow() {
        if (!suggestActive_ || candActive_) {
            if (!candActive_)
                candWnd_.Hide();
            return;
        }
        ITfContext *pic = SuggestPicOrCurrent();
        if (!pic || !backend_->Layer()) {
            candWnd_.Hide();
            return;
        }
        RECT rc;
        bool haveCaret = false;
        GUITHREADINFO gti;
        if (!backend_->CaretRect(pic, &rc, &haveCaret, &gti)) {
            candWnd_.Hide();
            return;
        }
        HWND fontHost = haveCaret ? (gti.hwndFocus ? gti.hwndFocus : gti.hwndCaret) : nullptr;
        std::vector<std::wstring> lines = DisplaySuggestionLines();
        HunminCandidates *self = this;
        candWnd_.Show(rc, fontHost, lines, [self](int row) { self->ClickSuggestionRow(row); });
    }

    std::vector<std::wstring> DisplaySuggestionLines() const {
        std::vector<std::wstring> lines;
        if (!suggestActive_)
            return lines;
        for (int i = 0; i < suggestShownCount_; ++i) {
            std::wstring line = std::wstring(i == suggestClickRow_ ? L">> " : L"   ") +
                                std::to_wstring(i + 1) + L". " + HunminUtf8ToWide(suggestRows_[i].c_str());
            if (i < (int)suggestConfidencePct_.size() && suggestConfidencePct_[i] >= 0)
                line += L" " + std::to_wstring(suggestConfidencePct_[i]) + L"%";
            lines.push_back(line);
        }
        return lines;
    }

    /* --- Hanja private implementation (unchanged) --- */
    void CountToState(int n, bool fallback, bool reverse) {
        candFallback_ = fallback;
        candReverse_ = reverse;
        if (reverse) {
            candSource_ = pendingReverseSource_;
        } else if (fallback) {
            candSource_ = LastSyllableOf(backend_->ActiveDelivery()->CandidateAnchor());
        } else {
            candSource_ = backend_->ActiveDelivery()->CandidateAnchor();
        }
        candCount_ = n;
        candActive_ = candCount_ > 0;
        candCursor_ = 0;
        candTop_ = 0;
    }

    void PageFollowCursor() { candTop_ = (candCursor_ / kMaxCandidatePageSize) * kMaxCandidatePageSize; }

    void PageStep(int dir) {
        int lastTop = candCount_ > 0 ? ((candCount_ - 1) / kMaxCandidatePageSize) * kMaxCandidatePageSize : 0;
        int top = candTop_ + dir * kMaxCandidatePageSize;
        if (top < 0)
            top = 0;
        if (top > lastTop)
            top = lastTop;
        candTop_ = top;
        if (candCursor_ < candTop_)
            candCursor_ = candTop_;
        else if (candCursor_ >= candTop_ + kMaxCandidatePageSize)
            candCursor_ = candTop_ + kMaxCandidatePageSize - 1 < candCount_ ? candTop_ + kMaxCandidatePageSize - 1 : candCount_ - 1;
    }

    void Commit(ITfContext *pic, int idx) {
        hunmin_ctx *ctx = backend_->EngineContext();
        if (idx < 0 || idx >= candCount_ || !ctx)
            return;
        std::string hanja(hunmin_suggest_text(ctx, idx));
        if (hanja.empty())
            return;
        if (candReverse_) {
            std::wstring reading = HunminUtf8ToWide(hanja.c_str());
            bool replaced = backend_->ReplaceSelection(pic, reading);
            hunmin_logger.log(" reverse hanja idx=%d reading=%s replaced=%d\n", idx, hanja.c_str(), replaced ? 1 : 0);
            Close();
            return;
        }
        if (candFallback_) {
            std::string word = backend_->ActiveDelivery()->CandidateAnchor();
            std::string last = LastSyllableOf(word);
            std::string replacement = word.substr(0, word.size() - last.size()) + hanja;
            backend_->ActiveDelivery()->CandidateCommit(pic, HunminUtf8ToWide(replacement.c_str()));
            Close();
            return;
        }
        const int consumed = hunmin_suggest_consumed(ctx, idx);
        const int n = hunmin_conversion_select(Conversion(), hanja.c_str(), consumed);
        if (n < 0)
            return;
        if (n == 0) {
            Deliver(pic);
            return;
        }
        candSource_ = HunminPrecompose(hunmin_conversion_round(conv_));
        candCount_ = n;
        candCursor_ = 0;
        candTop_ = 0;
        if (!backend_->ActiveDelivery()->OwnsDocumentText()) {
            backend_->SetConversionDisplay(HunminPrecompose(hunmin_conversion_display(conv_)));
            backend_->ConversionDisplayChanged(pic);
        }
        Update(pic);
    }

    void Deliver(ITfContext *pic) {
        const std::string shown(HunminPrecompose(hunmin_conversion_display(conv_)));
        backend_->SetConversionDisplay("");
        backend_->ActiveDelivery()->CandidateCommit(pic, HunminUtf8ToWide(shown.c_str()));
        Close();
    }

    void Finish(ITfContext *pic) {
        if (!conv_ || !hunmin_conversion_active(conv_))
            return;
        hunmin_conversion_finish(conv_);
        Deliver(pic);
    }

    void Cancel(ITfContext *pic) {
        if (conv_ && convCtx_ == backend_->EngineContext())
            hunmin_conversion_cancel(conv_);
        backend_->SetConversionDisplay("");
        backend_->ConversionDisplayChanged(pic);
        Close();
    }

    hunmin_conversion *Conversion() {
        hunmin_ctx *ctx = backend_->EngineContext();
        if (conv_ && convCtx_ != ctx) {
            hunmin_conversion_free(conv_);
            conv_ = nullptr;
        }
        if (!conv_) {
            conv_ = hunmin_conversion_new(ctx);
            convCtx_ = ctx;
        }
        return conv_;
    }

    bool Converting() const { return conv_ && hunmin_conversion_active(conv_); }

    void Update(ITfContext *pic) {
        if (!candActive_ || !pic || !backend_->Layer()) {
            if (!suggestActive_)
                candWnd_.Hide();
            return;
        }
        RECT rc;
        bool haveCaret = false;
        GUITHREADINFO gti;
        if (!backend_->CaretRect(pic, &rc, &haveCaret, &gti)) {
            hunmin_logger.log("cand: no metrics -> window hidden (active=%d haveCaret=%d)\n", candActive_ ? 1 : 0, haveCaret ? 1 : 0);
            candWnd_.Hide();
            return;
        }
        HWND fontHost = haveCaret ? (gti.hwndFocus ? gti.hwndFocus : gti.hwndCaret) : nullptr;
        std::vector<std::wstring> lines;
        int end = candCount_ < candTop_ + kMaxCandidatePageSize ? candCount_ : candTop_ + kMaxCandidatePageSize;
        hunmin_ctx *ctx = backend_->EngineContext();
        for (int i = candTop_; i < end; ++i) {
            std::wstring text(HunminUtf8ToWide(hunmin_suggest_text(ctx, i)));
            wchar_t label = (wchar_t)(((i - candTop_) == 9) ? '0' : ('1' + (i - candTop_)));
            std::wstring line = std::wstring(i == candCursor_ ? L">> " : L"   ") + label + L". " + text;
            lines.push_back(line);
        }
        candWnd_.Show(rc, fontHost, lines);
    }

    CandBackend *backend_;
};

static LRESULT CALLBACK HunminMixedWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == kHunminMixedNotifyMsg) {
        auto *self = reinterpret_cast<HunminCandidates *>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self)
            self->PollMixed();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

Candidates *hunmin_tsf_hanja_candidates_new(CandBackend &backend) { return new HunminCandidates(backend); }
