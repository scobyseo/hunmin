/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier D1 for the IBus frontend (issue #288): the key path with no IBus in it.
 *
 * These cases drive hunmin_state directly and record what it asks a host to
 * show. That is the point of the split: every rule asserted here is the
 * frontend's behaviour before any D-Bus, panel or daemon exists, so a red here
 * names the state object and a red at D2 names the mapping to IBus.
 *
 * What is deliberately NOT here (and not implied by a green run):
 *  - the IBus key translation itself (D2 asserts it through the real engine),
 *  - the lookup table's page size (a host ceiling; D2 sees the published
 *    table and issue #292's candidate-window gate measures the drawing),
 *  - caps/옛한글 compositions (a layout feature, measured at tier A).
 */
#include <gtest/gtest.h>

#include <hunmin.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

extern "C" {
#include "hunmin_state.h"
#include "candidate_frontend.h"
}

namespace {

/* What a host would have been shown. One record per state object. */
struct Recording {
    std::string committed;  /* accumulated since the last Clear() */
    std::string preedit;
    int cursor = -1;
    int list_events = 0;
    bool list_open = false;
    std::vector<std::pair<int, unsigned int>> deleted; /* FE22 */
    int commit_calls = 0; /* one per host commit callback */

    void Clear() {
        committed.clear();
    }
};

void on_commit(void *user, const char *text) {
    auto *r = static_cast<Recording *>(user);
    r->committed += text;
    ++r->commit_calls;
}

void on_preedit(void *user, const char *text, int cursor) {
    auto *r = static_cast<Recording *>(user);
    r->preedit = text ? text : "";
    r->cursor = cursor;
}

void on_candidates(void *user, int open) {
    auto *r = static_cast<Recording *>(user);
    r->list_open = open != 0;
    ++r->list_events;
}

void on_delete_surrounding(void *user, int offset, unsigned int nchars) {
    static_cast<Recording *>(user)->deleted.emplace_back(offset, nchars);
}

class IbusStateTest : public ::testing::Test {
protected:
    void SetUp() override {
        const char *dirs[2] = {HUNMIN_CANDIDATE_FIXTURE, HUNMIN_REPO_DATA};
        state_ = hunmin_state_new(dirs, 2);
        ASSERT_NE(state_, nullptr);
        sink_.user = &rec_;
        sink_.commit = on_commit;
        sink_.preedit = on_preedit;
        sink_.candidates = on_candidates;
        sink_.delete_surrounding = on_delete_surrounding;
        hunmin_state_set_sink(state_, &sink_);
    }

    void TearDown() override { hunmin_state_free(state_); }

    /* One US-QWERTY character as the adapter would hand it over: lowercase
     * base, shift as a separate bit. */
    int Key(char base, int shift = 0, unsigned mods = 0) {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_TEXT;
        ev.base = static_cast<unsigned char>(base);
        ev.shift = shift ? 1u : 0u;
        ev.mods = mods;
        ev.candidates_open = hunmin_state_candidates_open(state_);
        return hunmin_state_key(state_, &ev);
    }

    int Named(hunmin_key_id id) {
        hunmin_key_event ev{};
        ev.id = id;
        ev.candidates_open = hunmin_state_candidates_open(state_);
        return hunmin_state_key(state_, &ev);
    }

    int Language(unsigned mods = 0, int shift = 0) {
        hunmin_key_event ev{};
        ev.id = HUNMIN_KEY_TEXT;
        ev.language_key = 1;
        ev.mods = mods;
        ev.shift = shift ? 1u : 0u;
        return hunmin_state_key(state_, &ev);
    }

    void Type(const char *keys) {
        for (const char *p = keys; *p; ++p) Key(*p);
    }

    hunmin_state *state_ = nullptr;
    hunmin_state_sink sink_{};
    Recording rec_;
};

/* The buffered layer's contract: the word is delivered where it ends, not per
 * syllable, and the preedit shows it while it is still composing. */
TEST_F(IbusStateTest, ComposesAndDeliversTheWordAtTheBoundary) {
    Type("dkssud");
    EXPECT_EQ(rec_.preedit, "안녕") << "the whole word is the preedit";
    EXPECT_EQ(rec_.cursor, 2) << "the cursor counts characters, not bytes";
    EXPECT_TRUE(rec_.committed.empty()) << "nothing is delivered before the boundary";

    /* Space is a key the client owns: the layer declines it, and the word it
     * was holding becomes the boundary that delivers it. */
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0) << "a declined key belongs to the client";
    EXPECT_EQ(rec_.committed, "안녕");
    EXPECT_EQ(rec_.preedit, "");
    EXPECT_EQ(rec_.cursor, 0);
}

TEST_F(IbusStateTest, DeclinedBackspaceAfterBoundaryDoesNotRedeliverWord) {
    /* #515: space commits the buffered word once; a following declined
     * clean-empty BackSpace is pass-through and must not call commit again. */
    Type("dkssud");
    ASSERT_EQ(rec_.preedit, "안녕");
    rec_.Clear();
    const int commitsBefore = rec_.commit_calls;
    EXPECT_EQ(Key(' '), 0) << "space is a boundary owned by the client";
    EXPECT_EQ(rec_.committed, "안녕");
    EXPECT_EQ(rec_.commit_calls, commitsBefore + 1);
    EXPECT_EQ(rec_.preedit, "");

    rec_.Clear();
    EXPECT_EQ(Key('\b'), 0) << "clean-empty BackSpace is declined";
    EXPECT_TRUE(rec_.committed.empty()) << "a declined BackSpace must not re-deliver the word";
    EXPECT_EQ(rec_.commit_calls, commitsBefore + 1)
        << "a declined BackSpace must not emit a second commit";
    rec_.Clear();
    EXPECT_EQ(Key('\b'), 0) << "second declined BackSpace behaves the same";
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_EQ(rec_.commit_calls, commitsBefore + 1)
        << "repeated BackSpace must not repeat the word";
    EXPECT_EQ(rec_.preedit, "");
}

TEST_F(IbusStateTest, BackspaceEditsTheComposition) {
    Type("rk");
    ASSERT_EQ(rec_.preedit, "가");
    rec_.Clear();
    EXPECT_EQ(Key('\b'), 1) << "backspace over a pending syllable is the engine's";
    EXPECT_EQ(rec_.preedit, "ㄱ");
    EXPECT_TRUE(rec_.committed.empty());
}

TEST_F(IbusStateTest, BackspaceOnAnEmptyCompositionIsDeclined) {
    EXPECT_EQ(Key('\b'), 0);
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_EQ(rec_.preedit, "");
}

/* FE13 for this frontend: the platform hands us the Han/Eng trigger, so the
 * key is the engine's and the switch is the layer's. The composing word is not
 * silently dropped -- it is delivered before the language changes. */
TEST_F(IbusStateTest, LanguageKeyDeliversTheWordAndSwitches) {
    Type("rk");
    ASSERT_EQ(rec_.preedit, "가");
    rec_.Clear();
    EXPECT_EQ(Language(), 1) << "the state owns the trigger on this frontend";
    EXPECT_EQ(rec_.committed, "가") << "the boundary the switch performs delivers it";
    EXPECT_EQ(rec_.preedit, "");
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
    EXPECT_EQ(std::string(hunmin_state_layout_id(state_)), "us-qwerty");

    rec_.Clear();
    EXPECT_EQ(Key('r'), 1);
    /* The Latin half delivers characters, but the LAYER still holds the word
     * until a boundary: same delivery model on both languages, which is what
     * DESIGN-FRONTEND §5 promises (the concatenation is the contract). */
    EXPECT_EQ(rec_.preedit, "r");
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "r");

    rec_.Clear();
    EXPECT_EQ(Language(), 1);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL);
    EXPECT_EQ(std::string(hunmin_state_layout_id(state_)), "dubeolsik");
}

/* ReqMode8's judgement is the shared layer's; this frontend only performs the
 * switch it reports. Both halves are asserted so neither can pass vacuously. */
TEST_F(IbusStateTest, AutoswitchDeliversTheWordInTheJudgedLanguage) {
    hunmin_state_set_autoswitch(state_, 1);
    int held = -1;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    ASSERT_EQ(held, 1) << "the English data ships with the tree; the gate must not refuse ON";

    rec_.Clear();
    Type("hello");
    EXPECT_EQ(rec_.preedit, "hello") << "ReqMode8's judged display while composing";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL);

    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "hello") << "the judged reading, delivered once";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN)
        << "the mode half of the judgement ran";
}

/* Issue #342: a host that cannot export the personal key log still needs to
 * know whether the mode it sees at focus_in came from a boundary judgement
 * or was carried across the focus cycle. The diagnostic getter is consume-
 * once so one boundary attributes to one app entry, and it changes no input
 * behaviour -- this test asserts only the bookkeeping. */
TEST_F(IbusStateTest, JudgedBoundaryIsReportedOnceWithoutChangingTheMode) {
    int language = -1;
    EXPECT_FALSE(hunmin_state_take_judged_boundary(state_, &language))
        << "no boundary has run yet";

    hunmin_state_set_autoswitch(state_, 1);
    Type("hello");
    EXPECT_EQ(Key(' '), 0);

    ASSERT_TRUE(hunmin_state_take_judged_boundary(state_, &language));
    EXPECT_EQ(language, HUNMIN_LANGUAGE_LATIN);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN)
        << "reading the diagnostic must not undo the judgement";
    EXPECT_FALSE(hunmin_state_take_judged_boundary(state_, &language))
        << "one boundary is attributed to one reader";
}

TEST_F(IbusStateTest, AutoswitchOffKeepsTheHangulReading) {
    rec_.Clear();
    Type("hello");
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_NE(rec_.committed, "hello") << "OFF is the identity path";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL);
}

TEST_F(IbusStateTest, CandidateListOpensForTheComposingWord) {
    Type("rk");
    ASSERT_EQ(rec_.preedit, "가");
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 1);
    ASSERT_GT(hunmin_state_candidate_count(state_), 1);
    /* FE21: row 0 is the round's buffer as Hangul; the match follows. */
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "가")
        << "candidate 0 is the round's buffer";
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 1)), "可")
        << "upstream frequency order, first match";
    EXPECT_EQ(rec_.list_events, 1);
    EXPECT_TRUE(rec_.list_open);
    EXPECT_EQ(hunmin_state_candidate_cursor(state_), 0);

    /* Down walks the list; the cursor is what Return will commit. */
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    EXPECT_EQ(hunmin_state_candidate_cursor(state_), 1);
    const std::string second = hunmin_state_candidate_text(state_, 1);
    ASSERT_FALSE(second.empty());

    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    EXPECT_EQ(rec_.committed, second) << "Return commits the highlighted candidate";
    EXPECT_EQ(rec_.preedit, "") << "the composition the candidate came from is dropped";
    EXPECT_FALSE(rec_.list_open);
    EXPECT_EQ(hunmin_state_candidate_count(state_), 0);
}

/* FE21 partial conversion (#303): a selection converts exactly its span, the
 * remainder keeps composing, the window re-opens on it, the Hanja key cancels
 * every round, Escape keeps what is shown, and a boundary finishes the session
 * with one commit. dubeolsik keys checked against hunmin-sim. */
TEST_F(IbusStateTest, PartialSelectionReopensOnTheRemainderAndTheHanjaKeyCancels) {
    const char *kDaehan = "eogksalsrnrdml"; /* 대한민국의 (dubeolsik, engine-measured) */
    Type(kDaehan);
    ASSERT_EQ(rec_.preedit, "대한민국의");
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    ASSERT_GT(hunmin_state_candidate_count(state_), 1);
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "대한민국의");
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 1)), "大韓民國");

    /* Left/Right step the match; Up/Down stay the cursor (TRACK-partial-match-hanja-2). */
    EXPECT_EQ(Named(HUNMIN_KEY_LEFT), 1);
    EXPECT_NE(std::string(hunmin_state_candidate_text(state_, 1)), "大韓民國");
    EXPECT_EQ(Named(HUNMIN_KEY_RIGHT), 1);
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 1)), "大韓民國");
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    EXPECT_EQ(hunmin_state_candidate_cursor(state_), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_UP), 1);
    EXPECT_EQ(hunmin_state_candidate_cursor(state_), 0);

    /* One round: 大韓民國 converts, 의 keeps composing, the list re-opens. */
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    EXPECT_TRUE(rec_.list_open) << "the window did not re-open on the remainder";
    EXPECT_EQ(rec_.preedit, "大韓民國의");
    EXPECT_EQ(std::string(hunmin_state_preedit(state_)), "大韓民國의")
        << "the preedit getter must report the conversion display";
    ASSERT_GT(hunmin_state_candidate_count(state_), 0);
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "의");
    EXPECT_TRUE(rec_.committed.empty()) << "nothing is delivered mid-session";

    /* The Hanja key cancels every round; the layer still holds the buffer. */
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_FALSE(rec_.list_open);
    EXPECT_EQ(rec_.preedit, "대한민국의");
    EXPECT_TRUE(rec_.committed.empty());

    /* Escape ends the conversion keeping what is shown: one commit. */
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    ASSERT_TRUE(rec_.list_open);
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ESCAPE), 1);
    EXPECT_FALSE(rec_.list_open);
    EXPECT_EQ(rec_.committed, "大韓民國의");
    EXPECT_EQ(rec_.preedit, "");

    /* Consuming the buffer: row 0 of the remainder round keeps 의 as typed. */
    Type(kDaehan);
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    ASSERT_TRUE(rec_.list_open);
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    EXPECT_EQ(rec_.committed, "大韓民國의");
    EXPECT_EQ(rec_.preedit, "");
    EXPECT_FALSE(rec_.list_open);

    /* A boundary (space) finishes the session with what is shown. */
    Type(kDaehan);
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    ASSERT_TRUE(rec_.list_open);
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "大韓民國의");
    EXPECT_EQ(rec_.preedit, "");
}

TEST_F(IbusStateTest, CandidateKeyWithoutCandidatesIsDeclined) {
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 0)
        << "F9 with nothing composing reaches the client";
    EXPECT_EQ(rec_.list_events, 0);
}

/* FE22: with no composition and a host-provided selection, the Hanja key
 * offers the reverse readings and choosing one deletes that selection before
 * committing the chosen Hangul text. 水 -> 수; 樂 offers all four readings. */
TEST_F(IbusStateTest, ReverseHanjaSelectionOffersReadingsAndReplacesSelection) {
    hunmin_state_set_selection(state_, "\xE6\xB0\xB4", -1, 1);
    rec_.deleted.clear();
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    ASSERT_EQ(hunmin_state_candidate_count(state_), 1);
    EXPECT_STREQ(hunmin_state_candidate_text(state_, 0), "\xEC\x88\x98");
    EXPECT_TRUE(rec_.list_open);

    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    EXPECT_EQ(rec_.committed, "\xEC\x88\x98");
    ASSERT_EQ(rec_.deleted.size(), 1u);
    EXPECT_EQ(rec_.deleted[0].first, -1);
    EXPECT_EQ(rec_.deleted[0].second, 1u);
    EXPECT_FALSE(rec_.list_open);

    /* Ambiguous Hanja lists every reading in table order; without a deletable
     * selection the key is declined. */
    hunmin_state_set_selection(state_, "\xE6\xA8\x82", -1, 1);
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_EQ(hunmin_state_candidate_count(state_), 4);
    EXPECT_STREQ(hunmin_state_candidate_text(state_, 0), "\xEB\x82\x99");
    EXPECT_EQ(Named(HUNMIN_KEY_ESCAPE), 1);

    sink_.delete_surrounding = nullptr;
    hunmin_state_set_sink(state_, &sink_);
    hunmin_state_set_selection(state_, "\xE6\xB0\xB4", -1, 1);
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 0)
        << "a host that cannot replace a selection gets no reverse list";
}

TEST_F(IbusStateTest, EscapeClosesTheListWithoutCommitting) {
    Type("rk");
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ESCAPE), 1);
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_FALSE(rec_.list_open);
    EXPECT_EQ(rec_.preedit, "가") << "cancelling the window keeps the composition";
}

/* FE23 temporary focus/app switch: focus_out parks the composition and
 * snapshot stack; focus_in republishes them; BackSpace/typing continues.
 * Nothing is committed on focus_out. */
TEST_F(IbusStateTest, FocusOutRetainsCompositionAndBackspaceSnapshotForReturn) {
    Type("rk");
    ASSERT_EQ(rec_.preedit, "가");
    rec_.Clear();
    hunmin_state_focus_out(state_);
    EXPECT_TRUE(rec_.committed.empty()) << "temporary focus_out must not commit";
    EXPECT_EQ(rec_.preedit, "") << "published preedit is cleared while unfocused";

    hunmin_state_focus_in(state_);
    EXPECT_EQ(rec_.preedit, "가") << "preserved composition is republished on return";
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_EQ(Key('\b'), 1) << "BackSpace pops the preserved snapshot";
    EXPECT_EQ(rec_.preedit, "ㄱ");
    EXPECT_EQ(Key('k'), 1);
    EXPECT_EQ(rec_.preedit, "가");
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "가") << "boundary delivers the continued word once";
    EXPECT_EQ(rec_.preedit, "");
}

/* FE23: candidate/selection state survives temporary focus loss; input in
 * another engine/state stays isolated and does not touch this state's layer. */
TEST_F(IbusStateTest, FocusOutRetainsCandidateStateAndOtherEngineIsIsolated) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    Type("kf");
    ASSERT_EQ(rec_.preedit, "가");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    const int count_before = hunmin_state_candidate_count(state_);
    ASSERT_GT(count_before, 0);

    rec_.Clear();
    hunmin_state_focus_out(state_);
    EXPECT_TRUE(rec_.committed.empty()) << "temporary focus_out must not commit";
    EXPECT_EQ(rec_.preedit, "");
    EXPECT_FALSE(rec_.list_open);
    EXPECT_EQ(hunmin_state_candidate_count(state_), count_before)
        << "candidate view/state is retained internally";

    /* A second engine/context accepts input in isolation. */
    const char *dirs[2] = {HUNMIN_CANDIDATE_FIXTURE, HUNMIN_REPO_DATA};
    hunmin_state *other = hunmin_state_new(dirs, 2);
    ASSERT_NE(other, nullptr);
    Recording rec_other;
    hunmin_state_sink sink_other = sink_;
    sink_other.user = &rec_other;
    hunmin_state_set_sink(other, &sink_other);
    hunmin_key_event ev{};
    ev.id = HUNMIN_KEY_TEXT;
    ev.base = 'r';
    ASSERT_EQ(hunmin_state_key(other, &ev), 1);
    EXPECT_EQ(rec_other.preedit, "ㄱ");
    EXPECT_TRUE(rec_other.committed.empty());
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_EQ(hunmin_state_candidate_count(state_), count_before);
    EXPECT_EQ(rec_.preedit, "") << "other engine input did not publish into this one";
    hunmin_state_free(other);

    hunmin_state_focus_in(state_);
    EXPECT_EQ(rec_.preedit, "가");
    EXPECT_TRUE(rec_.list_open);
    EXPECT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(hunmin_state_candidate_count(state_), count_before);
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_F1), 1) << "preserved candidate selection continues on return";
    EXPECT_EQ(rec_.committed, "가나 ");
}

/* Explicit flush delivers and reset drops the composition; reset() alone is
 * the layer's silent drop. */
TEST_F(IbusStateTest, FlushDeliversTheCompositionThenResetDropsNothing) {
    Type("rk");
    rec_.Clear();
    hunmin_state_flush(state_);
    EXPECT_EQ(rec_.committed, "가");
    EXPECT_EQ(rec_.preedit, "");
    rec_.Clear();
    hunmin_state_reset(state_);
    EXPECT_TRUE(rec_.committed.empty());
}

/* A policy change rebuilds the layer; the word must survive the rebuild. */
TEST_F(IbusStateTest, CommitPolicyChangeDeliversTheWordFirst) {
    Type("rk");
    ASSERT_EQ(rec_.preedit, "가");
    rec_.Clear();
    ASSERT_TRUE(hunmin_state_set_commit_policy(state_, HUNMIN_COMMIT_PER_SYLLABLE));
    EXPECT_EQ(rec_.committed, "가");
    EXPECT_EQ(rec_.preedit, "");
    /* Per-syllable delivery: the syllable is delivered when the engine
     * finalises it, which the next key is what causes. */
    rec_.Clear();
    Type("rkrk");
    EXPECT_EQ(rec_.committed, "가") << "per-syllable policy delivers as it finalises";
}

/* --- issue #316: the behaviours fcitx5's D1 pins, asserted here too ------- */

/* ReqMode13 special-function chords on this frontend (#488): Ctrl+language
 * services AUTOSWITCH through the engine host, VOICE is refused and passes
 * the key, and a bare language key still toggles the mode. */
TEST_F(IbusStateTest, SpecialCtrlChordTogglesAutoswitchAndBareKeyTogglesLanguage) {
    Type("rk");
    ASSERT_EQ(rec_.preedit, "가");
    rec_.Clear();
    EXPECT_EQ(Language(HUNMIN_MOD_CTRL), 1);
    EXPECT_EQ(rec_.committed, "가") << "the special chord is a boundary";
    EXPECT_EQ(rec_.preedit, "");
    int held = 0;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 1) << "the engine flipped the autoswitch state";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL)
        << "a special chord does not also switch the language";

    rec_.Clear();
    EXPECT_EQ(Language(), 1);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN)
        << "the bare language key still toggles";
    EXPECT_TRUE(rec_.committed.empty());

    EXPECT_EQ(Language(HUNMIN_MOD_CTRL), 1);
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 0) << "the second chord toggles autoswitch back";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);

    rec_.Clear();
    EXPECT_EQ(Language(HUNMIN_MOD_ALT), 0)
        << "VOICE is refused: the key passes instead of toggling or switching";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 0);
    EXPECT_TRUE(rec_.committed.empty());
}

TEST_F(IbusStateTest, SpecialModOverridesApplyLiveAndRestoreTheDefault) {
    ASSERT_EQ(hunmin_state_set_special_mods(state_, HUNMIN_MOD_ALT, 0), 1);
    EXPECT_EQ(Language(HUNMIN_MOD_ALT), 1);
    int held = 0;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 1);

    /* Ctrl is no longer bound to any function: it is the unbound-chord toggle. */
    EXPECT_EQ(Language(HUNMIN_MOD_CTRL), 1);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 1);

    /* Override cleared: the layer returns to the engine's Ctrl default. */
    ASSERT_EQ(hunmin_state_set_special_mods(state_, 0, 0), 1);
    EXPECT_EQ(Language(HUNMIN_MOD_CTRL), 1);
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 0);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
}

TEST_F(IbusStateTest, SpecialAnalogueOfExplicitShiftModifierServicesAutoswitch) {
    ASSERT_EQ(hunmin_state_set_special_mods(state_, HUNMIN_MOD_SHIFT, 0), 1);
    EXPECT_EQ(Language(0, 1), 1);
    int held = 0;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 1);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL);
}

/* Mode persistence across the explicit flush/reset cycle. The layer reset does
 * not touch hangul_mode, so a reset does not silently return the user to
 * Hangul and the next word is typed in the same language. */
TEST_F(IbusStateTest, ModeSurvivesTheFocusFlushAndReset) {
    ASSERT_EQ(Language(), 1);
    ASSERT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
    Type("r");
    ASSERT_EQ(rec_.preedit, "r");
    rec_.Clear();
    hunmin_state_flush(state_);
    EXPECT_EQ(rec_.committed, "r");
    hunmin_state_reset(state_);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN)
        << "the focus cycle must not reset the mode to Hangul";
    rec_.Clear();
    EXPECT_EQ(Key('k'), 1);
    EXPECT_EQ(rec_.preedit, "k") << "the next word is still typed in Latin";
    /* And back: the trigger is a toggle, not a one-way door. */
    rec_.Clear();
    EXPECT_EQ(Language(), 1);
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_HANGUL);
    EXPECT_EQ(std::string(hunmin_state_layout_id(state_)), "dubeolsik");
}

/* The autoswitch VALUE belongs to the person, not to the layer: a rebuilt
 * layer starts at the engine default OFF, so the requested value has to be
 * re-applied. fcitx5 pins this through two config applies (engine-d1-fcitx5);
 * the IBus counterpart is the policy change that frees and rebuilds the layer,
 * and the discriminator is the same judged word. */
TEST_F(IbusStateTest, AutoswitchValueSurvivesLayerRebuild) {
    ASSERT_EQ(hunmin_state_set_autoswitch(state_, 1), 1);
    ASSERT_TRUE(hunmin_state_set_commit_policy(state_, HUNMIN_COMMIT_PER_SYLLABLE));
    ASSERT_TRUE(hunmin_state_set_commit_policy(state_, HUNMIN_COMMIT_AT_BOUNDARY));
    int held = -1;
    ASSERT_TRUE(hunmin_state_get_autoswitch(state_, &held));
    EXPECT_EQ(held, 1) << "the rebuilt layer fell back to the engine default OFF";
    rec_.Clear();
    Type("hello");
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "hello") << "the judgement still runs after the rebuild";
    EXPECT_EQ(hunmin_state_language(state_), HUNMIN_LANGUAGE_LATIN);
}

/* The symbol tier and the word boundary, the case fcitx5's D1 types as
 * `j k 1 space` on sin3-p2: the tier opens, the symbol composes, and the
 * buffered word is delivered where it ends -- not per syllable. The corpus
 * (engine-d1-ibus-judgement, r4-symbol-*) asserts the judgement half of the
 * same rule; this is the delivery half, on the layout the tier belongs to. */
TEST_F(IbusStateTest, SymbolTierComposesAndDeliversAtTheBoundary) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2", nullptr));
    Type("jk1");
    EXPECT_EQ(rec_.preedit, "ㅇµ") << "j opens the tier, k selects, 1 composes";
    EXPECT_TRUE(rec_.committed.empty());
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0) << "the boundary key belongs to the client";
    EXPECT_EQ(rec_.committed, "ㅇµ");
    EXPECT_EQ(rec_.preedit, "");
}

/* Word end at punctuation: a period is not a layout key, so it ends the word
 * and reaches the client -- the same boundary rule as space, on the key a
 * sentence actually ends with. */
TEST_F(IbusStateTest, PunctuationEndsTheWord) {
    Type("dkssud");
    ASSERT_EQ(rec_.preedit, "안녕");
    rec_.Clear();
    EXPECT_EQ(Key('.'), 0);
    EXPECT_EQ(rec_.committed, "안녕");
    EXPECT_EQ(rec_.preedit, "");
}


/* FE24 candidate model presented through the one candidate surface (the
 * shared view the lookup table reads), with the fixture physical layout. */
TEST_F(IbusStateTest, Fe24CandidatesPresentedAndSelectedThroughState) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_TRUE(rec_.list_open);
    // Synthetic fixture kf serves exact 가 (hidden by show_exact=0) then the
    // shown completions 가나 and 가다.
    ASSERT_EQ(hunmin_state_candidate_count(state_), 2);
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "가나");
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 1)), "가다");
    // Provisional #308 trial: two shown rows carry relative confidence; one
    // shown row carries no percentage.
    const std::string detail0 = hunmin_state_candidate_detail(state_, 0);
    ASSERT_FALSE(detail0.empty()) << "two shown rows should show confidence";
    EXPECT_EQ('%', detail0.back());
    const std::string detail1 = hunmin_state_candidate_detail(state_, 1);
    ASSERT_FALSE(detail1.empty()) << "two shown rows should show confidence";
    EXPECT_EQ('%', detail1.back());
    EXPECT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    const int chosen = hunmin_state_candidate_cursor(state_);
    const std::string want = hunmin_state_candidate_text(state_, chosen);
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    EXPECT_EQ(rec_.committed, want + " ");
    EXPECT_EQ(rec_.preedit, "");
    EXPECT_FALSE(rec_.list_open);
    EXPECT_FALSE(hunmin_state_candidates_open(state_));

    // Single shown: relative-shown-softmax-v2 gives 100%.
    hunmin_state_reset(state_);
    Type("kk");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    ASSERT_EQ(hunmin_state_candidate_count(state_), 1);
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "까");
    EXPECT_EQ(std::string(hunmin_state_candidate_detail(state_, 0)), "100%")
        << "single shown row is 100% under relative-shown-softmax-v2";
}

TEST_F(IbusStateTest, Fe24SelectionKeysDefaultF1F2AndConfiguredDigitSpace) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);

    /* #308 default F1/F2 select displayed ranks 0/1 while open. */
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_F1), 1) << "default F1 selects displayed rank 0";
    EXPECT_EQ(rec_.committed, "가나 ");
    EXPECT_FALSE(hunmin_state_candidates_open(state_));

    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_F2), 1) << "default F2 selects displayed rank 1";
    EXPECT_EQ(rec_.committed, "가다 ");
    EXPECT_FALSE(hunmin_state_candidates_open(state_));

    /* Configured digit/Space bindings select their displayed rank only while
     * current/open; a removed digit option is rejected. */
    EXPECT_EQ(hunmin_state_set_candidate_select_keys(state_, "U+0031,U+0020,,,,,,"), 1);
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "U+0031,U+0020,,,,,,");
    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Key('1'), 1) << "configured digit 1 selects rank 0";
    EXPECT_EQ(rec_.committed, "가나 ");
    EXPECT_FALSE(hunmin_state_candidates_open(state_));

    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Key(' '), 1) << "configured Space selects rank 1";
    EXPECT_EQ(rec_.committed, "가다 ");
    EXPECT_FALSE(hunmin_state_candidates_open(state_));

    /* Invalid stored list fails closed to default F1/F2. */
    EXPECT_EQ(hunmin_state_set_candidate_select_keys(state_, "F1,F1,,,,,,"), 0);
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "F1,F2,,,,,,");
    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    /* Under sin3-p2-basic '1' is a literal composing key, so the layer handles
     * it (returns 1) by feeding the word, not by selecting candidate rank 0. */
    EXPECT_EQ(Key('1'), 1) << "fallback digit is fed as a literal";
    EXPECT_EQ(rec_.preedit, "가1") << "literal digit stays in the composing word";
    EXPECT_EQ(rec_.committed, "") << "fallback digit does not select rank 0";
    EXPECT_TRUE(hunmin_state_candidates_open(state_))
        << "fed digit leaves the candidate list open";
    /* The refreshed key log is kf1: deleting the extra literal digit is the
     * one-edit correction 가 (the former kf prefix completions 가나/가다 no
     * longer match the typed key sequence). */
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "가");
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 1)), "각");
    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0) << "fallback does not bind Space to rank 1";
    EXPECT_EQ(rec_.committed, "가") << "Space ends the composing word";
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
    hunmin_state_reset(state_);
    Type("kf");
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_F1), 1);
    EXPECT_EQ(rec_.committed, "가나 ");
    hunmin_state_reset(state_);
    Type("kf");
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_F2), 1);
    EXPECT_EQ(rec_.committed, "가다 ");
}

TEST_F(IbusStateTest, Fe24SelectionKeysInvalidBeforeLayerFallsBackToDefault) {
    /* The fallback default is also what a later fresh layer receives: an
     * invalid stored list set before ensure_layer must not apply stale
     * digit/Space bindings. */
    EXPECT_EQ(hunmin_state_set_candidate_select_keys(state_, "U+0031,U+0020,,,,,,"), 1);
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "U+0031,U+0020,,,,,,");
    EXPECT_EQ(hunmin_state_set_candidate_select_keys(state_, "F1,F1,,,,,,"), 0);
    EXPECT_STREQ(hunmin_state_candidate_select_keys(state_), "F1,F2,,,,,,");
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Key('1'), 1) << "fresh-layer fallback feeds the literal digit";
    EXPECT_EQ(rec_.preedit, "가1") << "fresh-layer literal digit stays composing";
    EXPECT_EQ(rec_.committed, "");
    EXPECT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "가");
    hunmin_state_reset(state_);
    Type("kf");
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_F2), 1);
    EXPECT_EQ(rec_.committed, "가다 ");
}

TEST_F(IbusStateTest, Fe24EscapeKeepsTextAndLeftRightDeclines) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(Named(HUNMIN_KEY_LEFT), 0) << "FE24 Left declines to client";
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_EQ(rec_.preedit, "가");
    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(Named(HUNMIN_KEY_RIGHT), 0);
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
    hunmin_state_reset(state_);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    EXPECT_EQ(Named(HUNMIN_KEY_ESCAPE), 1);
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_EQ(rec_.preedit, "가");
}

TEST_F(IbusStateTest, Fe24HanjaCoexistAndOpenFailureUnsuspends) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_TRUE(rec_.list_open);
    EXPECT_EQ(std::string(hunmin_state_candidate_text(state_, 0)), "가");
    EXPECT_EQ(Named(HUNMIN_KEY_ESCAPE), 1);
    EXPECT_FALSE(rec_.list_open);
    /* No Hanja entry for 가ㄴ, but FE24 has a prefix candidate: the Hanja key
     * is the close gesture and unsuspends FE24 for the next key. */
    hunmin_state_reset(state_);
    Type("kk");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 1);
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    Key('f');
    EXPECT_TRUE(hunmin_state_candidates_open(state_));
}

TEST_F(IbusStateTest, Fe24FlushSettlesAndClosesWindow) {
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    Type("kf");
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    rec_.Clear();
    hunmin_state_flush(state_);
    EXPECT_EQ(rec_.committed, "가");
    EXPECT_EQ(rec_.preedit, "");
    EXPECT_FALSE(rec_.list_open);
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
}

/* M1: reset cancels an active Hanja conversion without publishing or
 * committing its stale display, and a later word is unaffected. */
TEST_F(IbusStateTest, ResetCancelsActiveHanjaConversion) {
    Type("eogksalsrnrdml"); /* 대한민국의 */
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    ASSERT_EQ(Named(HUNMIN_KEY_DOWN), 1);
    ASSERT_EQ(Named(HUNMIN_KEY_ENTER), 1);
    ASSERT_TRUE(rec_.list_open);
    ASSERT_EQ(rec_.preedit, "大韓民國의");
    rec_.Clear();
    hunmin_state_reset(state_);
    EXPECT_EQ(rec_.preedit, "") << "reset left the conversion display published";
    EXPECT_TRUE(rec_.committed.empty());
    EXPECT_FALSE(rec_.list_open);
    EXPECT_EQ(hunmin_state_candidate_count(state_), 0);
    Type("rk");
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "가") << "stale conversion surfaced after reset";
}

/* M2: a failed layer rebuild must unbind the shared view before freeing the
 * old layer; reset/config/focus then cannot dereference freed memory. */
TEST_F(IbusStateTest, FailedLayerRebuildUnbindsCandidateLayer) {
    Type("kf");
    ASSERT_FALSE(hunmin_state_set_layouts(state_, "no-such-layout", "us-qwerty"));
    hunmin_state_reset(state_);
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    EXPECT_EQ(hunmin_state_candidates_open(state_), 0);
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "dubeolsik", "us-qwerty"));
    Type("rk");
    rec_.Clear();
    EXPECT_EQ(Key(' '), 0);
    EXPECT_EQ(rec_.committed, "가");
}

/* Recommendation: process reset clears adapter-owned FE22 reverse metadata
 * even though no conversion session is active for a reverse Hanja list. */
TEST_F(IbusStateTest, ProcessResetClearsReverseHanjaMetadata) {
    /* Record-ON builds reach suggestion_reset_directory: isolate the state dir
     * and enabled switch so the reset can never touch the user's real files. */
    char base[] = "/tmp/hunmin-ibus-state-reset-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(base)) << "cannot create scratch state dir";
    const char *old_xdg = getenv("XDG_STATE_HOME");
    const char *old_enabled = getenv("HUNMIN_SUGGESTION_ENABLED");
    const std::string saved_xdg = old_xdg ? old_xdg : "";
    const std::string saved_enabled = old_enabled ? old_enabled : "";
    setenv("XDG_STATE_HOME", base, 1);
    setenv("HUNMIN_SUGGESTION_ENABLED", "0", 1);

    hunmin_state_set_selection(state_, "\xE6\xB0\xB4", -1, 1);
    ASSERT_EQ(hunmin_state_toggle_candidates(state_), 1);
    ASSERT_TRUE(hunmin_state_candidates_open(state_));
    ASSERT_EQ(hunmin_state_candidate_count(state_), 1);
    (void)hunmin_candidate_process_reset();
    EXPECT_FALSE(hunmin_state_candidates_open(state_));
    EXPECT_EQ(hunmin_state_toggle_candidates(state_), 0)
        << "process reset left the reverse selection readable";

    if (old_xdg) setenv("XDG_STATE_HOME", saved_xdg.c_str(), 1);
    else unsetenv("XDG_STATE_HOME");
    if (old_enabled) setenv("HUNMIN_SUGGESTION_ENABLED", saved_enabled.c_str(), 1);
    else unsetenv("HUNMIN_SUGGESTION_ENABLED");
    const std::string dir = std::string(base) + "/hunmin";
    for (const char *f : {"suggestion.lock", "suggestion-key", "suggestion-ring",
                          "suggestion-state-a", "suggestion-state-b"})
        remove((dir + "/" + f).c_str());
    rmdir(dir.c_str());
    rmdir(base);
}

/* Recommendation: CandidateEnabled=false skips the off-key-path warm probe
 * and prepare entirely; enabling warms the configured layout pair. */
TEST_F(IbusStateTest, CandidateDisabledSkipsWarmProbe) {
    hunmin_state_set_candidate_options(state_, 0, 2, 0, 0);
    ASSERT_TRUE(hunmin_state_set_layouts(state_, "sin3-p2-basic", "us-qwerty"));
    EXPECT_FALSE(hunmin_state_prepare_candidates(state_));
    hunmin_state_set_candidate_options(state_, 1, 2, 0, 0);
    EXPECT_TRUE(hunmin_state_prepare_candidates(state_));
}

}  // namespace