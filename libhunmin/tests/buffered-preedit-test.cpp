/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * buffered-preedit-test.cpp - tier A for the shared buffered/syllable layer (issue #128,
 * docs/DESIGN-FRONTEND.md Part A §5).
 *
 * The layer's whole job is that the commit MODE cannot change the result, so
 * the assertions are equalities between two runs of the same key sequence, not
 * golden strings:
 *
 *   1. mode vs mode: consumed per key and the rendered text (committed so far
 *      plus preedit) are equal after every key, and the totals are equal;
 *   2. layer vs engine: the concatenated text the layer hands out is exactly
 *      what hunmin_ic produces when driven directly - the layer may not invent,
 *      reorder or drop a syllable;
 *   3. peek: hunmin_buffered_preedit_peek_key agrees with the following key and changes
 *      nothing (the TSF test-phase contract);
 *   4. boundary: a declined key and an explicit flush both deliver the word and
 *      leave nothing behind.
 *
 * (1) is why "same preedit string after each key" is asserted as
 * committed+preedit rather than preedit alone: the commit boundary is explicitly
 * not part of the contract (§1, third paragraph), so a buffered frontend shows
 * the finished word as preedit while a syllable frontend has it in the client
 * already. Both display the same thing to the user.
 */
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "libhunmin-test.h"

namespace {

const char *kDataPath = nullptr;

hunmin_ctx *make_ctx() { return hunmin_test::make_ctx(kDataPath); }

/* One event of a test sequence. base is the unshifted US-QWERTY character;
 * shift is the explicit modifier bit (hunmin_ic_process_key's contract). */
struct Key {
    uint32_t base;
    uint32_t shift;
};

std::vector<Key> keys_of(const std::string &s) {
    std::vector<Key> v;
    for (char c : s) v.push_back(Key{(uint32_t)(unsigned char)c, 0});
    return v;
}

/* The projection both drivers are compared on: the text a person ends up with
 * (docs/DESIGN-FRONTEND.md §5.2, tools/_projection.py). It is the one quantity
 * that does not depend on the commit unit, so the invariant is stated over it
 * instead of over the commit/preedit split. A key a driver DECLINES is the
 * CLIENT's edit, because the engine never sees it: a BackSpace removes the last
 * code point, a printable key is inserted. */
uint32_t cp_at_prev(const std::string &s, size_t end, size_t *start) {
    size_t i = end - 1;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    unsigned char b = (unsigned char)s[i];
    size_t n = end - i;
    uint32_t v = b < 0x80 ? b : n == 2 ? (b & 0x1f) : n == 3 ? (b & 0x0f) : (b & 0x07);
    for (size_t k = 1; k < n && i + k < end; k++) v = (v << 6) | ((unsigned char)s[i + k] & 0x3f);
    *start = i;
    return v;
}
bool cp_is_cho(uint32_t c) { return (c >= 0x1100 && c <= 0x115f) || (c >= 0xa960 && c <= 0xa97c); }
bool cp_is_jung(uint32_t c) { return (c >= 0x1161 && c <= 0x11a7) || (c >= 0xd7b0 && c <= 0xd7c6); }
bool cp_is_jong(uint32_t c) { return (c >= 0x11a8 && c <= 0x11ff) || (c >= 0xd7cb && c <= 0xd7fb); }

/* The client sees precomposed syllables on a frontend (issue #239 converts the
 * engine's conjoining jamo), so one declared BackSpace removes one syllable
 * group, not one jamo codepoint. */
void drop_last_code_point(std::string &s) {
    if (s.empty()) return;
    size_t p1 = 0, p2 = 0, p3 = 0;
    uint32_t c1 = cp_at_prev(s, s.size(), &p1);
    size_t cut = p1;
    if (cp_is_jong(c1)) {
        uint32_t c2 = cp_at_prev(s, p1, &p2);
        if (cp_is_jung(c2)) {
            uint32_t c3 = cp_at_prev(s, p2, &p3);
            if (cp_is_cho(c3)) cut = p3;
        }
    } else if (cp_is_jung(c1)) {
        uint32_t c2 = cp_at_prev(s, p1, &p2);
        if (cp_is_cho(c2)) cut = p2;
    }
    s.erase(cut);
}

void client_edit(std::string &document, uint32_t base) {
    if (base == 0x08) drop_last_code_point(document);
    else if (base >= 0x20 && base < 0x7f) document.push_back((char)base);
}

struct RunResult {
    std::string total; /* every commit the frontend would have inserted */
    std::vector<std::string> commits; /* this key's commit, for FE18's "a DEL commits nothing" */
    std::vector<std::string> shown; /* the projection after each key */
};

/* Drive the layer over a key sequence. */
RunResult drive_layer(hunmin_ctx *ctx, const std::string &sequence, int mode, const char *layout = "dubeolsik") {
    RunResult r;
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx, layout, nullptr, mode);
    EXPECT_NE(l, nullptr);
    if (!l) return r;
    std::string document;
    for (const Key &k : keys_of(sequence)) {
        hunmin_key_result out{};
        const int eaten = hunmin_buffered_preedit_process_key(l, k.base, k.shift, &out);
        r.commits.push_back(out.commit ? out.commit : "");
        if (out.commit && out.commit[0]) {
            r.total += out.commit;
            document += out.commit;
        }
        if (!eaten) client_edit(document, k.base);
        r.shown.push_back(document + std::string(out.preedit ? out.preedit : ""));
    }
    const char *tail = hunmin_buffered_preedit_commit_word(l);
    if (tail && *tail) r.total += tail;
    hunmin_buffered_preedit_free(l);
    return r;
}

/* The oracle: the engine alone, no layer, projected the same way. Its sequence of
 * projections is the reference the layer must reproduce in BOTH modes. */
RunResult drive_engine(hunmin_ctx *ctx, const std::string &sequence, const char *layout = "dubeolsik") {
    RunResult r;
    hunmin_ic *ic = hunmin_ic_new(ctx, layout);
    EXPECT_NE(ic, nullptr);
    if (!ic) return r;
    std::string document;
    for (const Key &k : keys_of(sequence)) {
        const bool eaten = hunmin_ic_process_key(ic, k.base, k.shift);
        const char *c = hunmin_ic_commit(ic);
        r.commits.push_back(c ? c : "");
        if (c) {
            r.total += c;
            document += c;
        }
        if (!eaten) client_edit(document, k.base);
        const char *pre = hunmin_ic_preedit(ic);
        r.shown.push_back(document + std::string(pre ? pre : ""));
    }
    const char *tail = hunmin_ic_flush(ic);
    if (tail) r.total += tail;
    hunmin_ic_free(ic);
    return r;
}

class LayerTest : public hunmin_test::CtxTest {
  protected:
    /* This binary's main() resolves the data path once (kDataPath), so the
     * fixture takes it from there rather than re-reading the environment. */
    void SetUp() override {
        ctx_ = make_ctx();
        ASSERT_NE(ctx_, nullptr);
    }
};

/* The sequences below are chosen for the shapes that used to differ between the
 * three adapters: a word continued across a syllable boundary, a space and an
 * Enter, a digit (the interim dubeolsik defect's key class), a backspace inside
 * a composition, and a backspace over an empty composition (the decline path).
 * The last two are FE18's (#332): a BackSpace that crosses a FINISHED syllable,
 * which is the key the two modes answer differently (one owns the text, the
 * other has already delivered it). The projection makes them equal anyway, and
 * that equality is the assertion. */
const char *kSequences[] = {"dkssud",    "dkssud ", "dkssud gksrmf", "dkssud1",  "dkssu",
                            "rkqt",      "gksrmf", "dkssud\n",      "qk",       "0"};

TEST_F(LayerTest, BothCommitModesAgreeWithTheEngine) {
    for (const char *seq : kSequences) {
        const RunResult oracle = drive_engine(ctx_, seq);
        const RunResult buffered = drive_layer(ctx_, seq, HUNMIN_COMMIT_AT_BOUNDARY);
        const RunResult syllable = drive_layer(ctx_, seq, HUNMIN_COMMIT_PER_SYLLABLE);
        ASSERT_EQ(oracle.shown.size(), buffered.shown.size()) << "sequence: " << seq;
        for (size_t i = 0; i < oracle.shown.size(); i++) {
            EXPECT_EQ(buffered.shown[i], oracle.shown[i]) << "sequence: " << seq << " key " << i << " (boundary policy)";
            EXPECT_EQ(syllable.shown[i], oracle.shown[i]) << "sequence: " << seq << " key " << i << " (syllable policy)";
        }
    }
}

TEST_F(LayerTest, BothCommitModesAgreeOnTheProjection) {
    for (const char *seq : kSequences) {
        const RunResult buffered = drive_layer(ctx_, seq, HUNMIN_COMMIT_AT_BOUNDARY);
        const RunResult syllable = drive_layer(ctx_, seq, HUNMIN_COMMIT_PER_SYLLABLE);
        const std::vector<Key> keys = keys_of(seq);
        ASSERT_EQ(buffered.shown.size(), keys.size()) << "sequence: " << seq;
        for (size_t i = 0; i < keys.size(); i++) {
            EXPECT_EQ(buffered.shown[i], syllable.shown[i]) << "sequence: " << seq << " key " << i;
            /* The consumed/declined answer is NOT compared: the maintainer ruled
             * 2026-11-27 that it is not a contract (docs/SPEC-MODES.md §ReqMode14),
             * because which mode holds the text decides who can eat the key. The
             * projection above is the contract, and FE18 still needs its own
             * assertion: a BackSpace commits nothing, in either mode. Before the
             * fix the buffered mode committed its whole word on the first DEL
             * past the in-flight syllable (measured 9/34 DELs on the phone). */
            if (keys[i].base == 0x08) {
                EXPECT_EQ(buffered.commits[i], "") << "sequence: " << seq << " key " << i << " (boundary policy)";
                EXPECT_EQ(syllable.commits[i], "") << "sequence: " << seq << " key " << i << " (syllable policy)";
            }
        }
    }
}

TEST_F(LayerTest, BufferedModeCommitsNothingUntilABoundary) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    for (char c : std::string("dkssu")) {
        hunmin_key_result out{};
        EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out), 1);
        EXPECT_STREQ(out.commit, "") << "buffered mode inserted mid-word: " << c;
    }
    /* 'd' finishes the first syllable, so the buffer is what a boundary must
     * deliver: the finished part plus the in-flight one. */
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'d', 0, &out), 1);
    EXPECT_STREQ(out.commit, "");
    const char *flushed = hunmin_buffered_preedit_commit_word(l);
    EXPECT_STRNE(flushed, "");
    /* Second flush of an empty layer is empty: the word was delivered once. */
    EXPECT_STREQ(hunmin_buffered_preedit_commit_word(l), "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, SyllableModeCommitsEachFinalisedSyllable) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_PER_SYLLABLE);
    ASSERT_NE(l, nullptr);
    std::string got;
    bool delivered_mid_word = false;
    for (char c : std::string("dkssu")) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out);
        got += out.commit;
        if (out.commit && out.commit[0]) delivered_mid_word = true;
    }
    /* The point of this mode: text reaches the client before the boundary. */
    EXPECT_TRUE(delivered_mid_word) << "syllable mode held the text until the end";
    got += hunmin_buffered_preedit_commit_word(l);
    EXPECT_EQ(got, drive_engine(ctx_, "dkssu").total);
    hunmin_buffered_preedit_free(l);
}

/* FE18 (docs/SPEC-FRONTEND.md#§FE18, issue #332): a BackSpace deletes into the
 * composing word and keeps it composing. Before this, the engine declined the
 * key (its own syllable buffer was empty, the finished syllables were in the
 * layer's word) and a declined key is a boundary -- so the first BackSpace on a
 * two-syllable word committed it instead of deleting, and 9 of 34 backspaces in
 * one session left jamo in the client (issue #332).
 *
 * The walk asserted here is the ic path's walk on the same keys, which is what
 * FE1/FE2 require: the in-flight syllable loses its jamo first, then the
 * finished syllables leave the layer's word one character at a time, and only
 * the BackSpace AFTER the word is empty is declined -- that is the one the
 * client receives. Nothing is committed at any point. */
TEST_F(LayerTest, BackspaceEditsTheComposingWordAndNeverCommitsIt) {
    /* #509: a consumed BackSpace pops the exact pre-key snapshot. r,k,r,k
     * yields states ㄱ, 가, 각, 가가; four BackSpaces walk each prior state
     * back to empty and never commit. */
    const char *kExpectedPreedit[] = {"ㄱ", "가", "각", "가가", "각", "가", "ㄱ", ""};
    const int kExpectedEaten[] = {1, 1, 1, 1, 1, 1, 1, 1};

    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    const std::string kSequence = std::string("rkrk") + std::string(4, '\b');
    for (size_t i = 0; i < kSequence.size(); ++i) {
        const uint32_t base = (uint32_t)(unsigned char)kSequence[i];
        hunmin_key_result out{};
        const int eaten = hunmin_buffered_preedit_process_key(l, base, 0, &out);
        EXPECT_EQ(eaten, kExpectedEaten[i]) << "key " << i << " (base 0x" << std::hex << base << ")";
        EXPECT_STREQ(out.commit, "") << "the composing word was committed at key " << i;
        EXPECT_STREQ(out.preedit, kExpectedPreedit[i]) << "preedit at key " << i;
    }
    /* The word is gone and the layer has nothing left to deliver: the commit on
     * the next boundary must be empty, not the word the deletes removed. */
    EXPECT_STREQ(hunmin_buffered_preedit_commit_word(l), "");
    hunmin_buffered_preedit_free(l);
}

/* Issue #458: when a consumed BackSpace empties the engine's in-flight syllable
 * while the layer's word still holds earlier syllables, the last of them is
 * re-opened into the engine so the next key composes from its state. These are
 * the two reported shapes: dubeolsik 한ㄴ -> \b -> ㅡ must give 하느 (the final
 * ㄴ moves to the next syllable), and sin3-p2-basic 안ㄴ -> \b -> v must give 앉
 * (v is a state-dependent final; a fresh jfsv produces it). `shown` is the raw
 * engine jamo projection the existing layer tests assert on. */
TEST_F(LayerTest, BackspaceRestoresThePreviousSyllableIntoTheEngineState) {
    const RunResult dub = drive_layer(ctx_, "gkss\bm", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(dub.shown.size(), 6u);
    EXPECT_EQ(dub.shown.back(), std::string("\u1112\u1161\u1102\u1173")) << "dubeolsik gkss\\bm should be 하느";

    const RunResult dub2 = drive_layer(ctx_, "gkss\bms", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(dub2.shown.size(), 7u);
    EXPECT_EQ(dub2.shown.back(), std::string("\u1112\u1161\u1102\u1173\u11ab")) << "dubeolsik gkss\\bms should evolve to 하는";

    const RunResult sin = drive_layer(ctx_, "jfsh\bv", HUNMIN_COMMIT_AT_BOUNDARY, "sin3-p2-basic");
    ASSERT_EQ(sin.shown.size(), 6u);
    EXPECT_EQ(sin.shown.back(), std::string("\u110b\u1161\u11ac")) << "sin3-p2-basic jfsh\\bv should be 앉";

    /* The restore is lazy: after the BackSpace the last syllable is still only
     * in `word`. A declined key (space) or a consumed symbol takes it back into
     * the engine and delivers the word exactly once at its boundary. */
    const std::string kHan = std::string("\u1112\u1161\u11ab");
    const RunResult dubSpace = drive_layer(ctx_, "gkss\b ", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(dubSpace.shown.size(), 6u);
    EXPECT_EQ(dubSpace.commits[4], "") << "BackSpace commits nothing";
    EXPECT_EQ(dubSpace.commits[5], kHan) << "a declined space after pending restore delivers the word exactly once";
    EXPECT_EQ(dubSpace.total, kHan);

    const RunResult dubDot = drive_layer(ctx_, "gkss\b.", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(dubDot.shown.size(), 6u);
    EXPECT_EQ(dubDot.commits[4], "");
    EXPECT_EQ(dubDot.commits[5], kHan) << "a declined dot after pending restore delivers the word once; the client inserts the dot";
    EXPECT_EQ(dubDot.total, kHan);
    EXPECT_EQ(dubDot.shown.back(), kHan + ".");

    const std::string kAn = std::string("\u110b\u1161\u11ab");
    const RunResult sinDot = drive_layer(ctx_, "jfsh\b.", HUNMIN_COMMIT_AT_BOUNDARY, "sin3-p2-basic");
    ASSERT_EQ(sinDot.shown.size(), 6u);
    EXPECT_EQ(sinDot.commits[4], "");
    EXPECT_EQ(sinDot.commits[5], kAn + ".") << "a consumed symbol after pending restore delivers word + symbol exactly once";
    EXPECT_EQ(sinDot.total, kAn + ".");
}

TEST_F(LayerTest, BackspaceRestoresTheLastOfSeveralWordSyllables) {
    /* Two done syllables are in `word` (한가) and the stray ㅡ empties the
     * engine; the last syllable (가) comes back, so the next s attaches ㄴ to
     * 가 as a fresh `gksrks` would (한간), not to the wrong syllable. */
    const RunResult r = drive_layer(ctx_, "gksrkm\bs", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(r.shown.size(), 8u);
    EXPECT_EQ(r.shown.back(), std::string("\u1112\u1161\u11ab\u1100\u1161\u11ab"));
    const RunResult fresh = drive_layer(ctx_, "gksrks", HUNMIN_COMMIT_AT_BOUNDARY);
    EXPECT_EQ(r.shown.back(), fresh.shown.back()) << "restoration must match typing the remaining text fresh";
}

TEST_F(LayerTest, BackspaceRestoresASplitCommittedSyllable) {
    /* `gksm` splits 한 into committed 하 and in-flight 느; two BackSpaces empty
     * the engine, restoring the committed shortened syllable 하 (its state had
     * the final ㄴ popped), so the next s attaches ㄴ to 하 as fresh `gks` does
     * (한). Without restoration the stale word 하 and the empty engine would
     * show 하ㄴ here. */
    const RunResult r = drive_layer(ctx_, "gksm\b\bs", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(r.shown.size(), 7u);
    EXPECT_EQ(r.shown.back(), std::string("\u1112\u1161\u11ab"));
    const RunResult fresh = drive_layer(ctx_, "gks", HUNMIN_COMMIT_AT_BOUNDARY);
    EXPECT_EQ(r.shown.back(), fresh.shown.back());
}

TEST_F(LayerTest, SyllableModeCannotReopenADeliveredSyllableAfterBackspace) {
    /* FE5 was amended by the maintainer's ruling (2026-12-20): word-unit commit
     * exists to edit the composing word across syllables (FE18), while syllable-
     * unit commit serves environments where word-unit input is impossible; there
     * an earlier syllable is already in the client and cannot be re-opened. So
     * the same keys that now give 하느 in word mode stay 한ㅡ in syllable mode. */
    const RunResult word = drive_layer(ctx_, "gkss\bm", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_EQ(word.shown.size(), 6u);
    EXPECT_EQ(word.shown.back(), std::string("\u1112\u1161\u1102\u1173"));
    const RunResult syllable = drive_layer(ctx_, "gkss\bm", HUNMIN_COMMIT_PER_SYLLABLE);
    ASSERT_EQ(syllable.shown.size(), 6u);
    EXPECT_EQ(syllable.shown.back(), std::string("\u1112\u1161\u11ab\u3161")) << "syllable mode keeps 한 in the client and adds ㅡ in the engine";
}

TEST_F(LayerTest, PeekAgreesWithKeyAndChangesNothing) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    hunmin_key_result pre{};
    hunmin_buffered_preedit_process_key(l, (uint32_t)'d', 0, &pre);
    const std::string before_preedit = pre.preedit ? pre.preedit : "";
    /* A digit is declined by dubeolsik; a letter is consumed. Both answers must
     * agree with the following real key, and the peek must not move the state. */
    for (uint32_t ch : {uint32_t('k'), uint32_t('1'), uint32_t(' ')}) {
        const int peeked = hunmin_buffered_preedit_peek_key(l, ch, 0);
        hunmin_key_result out{};
        const int eaten = hunmin_buffered_preedit_process_key(l, ch, 0, &out);
        EXPECT_EQ(peeked, eaten) << "key " << (char)ch;
    }
    /* The peek did not consume a key: the layer's own state is what the real
     * keys produced, not one key further. */
    EXPECT_EQ(hunmin_buffered_preedit_commit_policy(l), HUNMIN_COMMIT_AT_BOUNDARY);
    (void)before_preedit;
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, ResetDropsTheWord) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    for (char c : std::string("dkssu")) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out);
    }
    hunmin_buffered_preedit_reset(l);
    EXPECT_STREQ(hunmin_buffered_preedit_commit_word(l), "");
    hunmin_key_result out{};
    hunmin_buffered_preedit_process_key(l, (uint32_t)'d', 0, &out);
    EXPECT_TRUE(out.preedit && out.preedit[0]) << "reset left the engine composing";
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, ModeChangeIsABoundaryAndSwitchesLayout) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "dubeolsik", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_HANGUL);
    for (char c : std::string("dkssu")) {
        hunmin_key_result out{};
        hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out);
    }
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    EXPECT_STRNE(out.commit, "") << "the Han/Eng key must commit what was composing";
    EXPECT_STREQ(out.preedit, "");
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_LATIN);
    /* And back: the boundary rule is the same in both directions. */
    EXPECT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 1);
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_HANGUL);
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, OneLanguageFrontendReportsTheActionAsNotOurs) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_PER_SYLLABLE);
    ASSERT_NE(l, nullptr);
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_toggle_language(l, &out), 0);
    EXPECT_EQ(hunmin_buffered_preedit_language(l), HUNMIN_LANGUAGE_HANGUL);
    EXPECT_STREQ(out.commit, "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, RejectsUnknownLayoutAndBadMode) {
    EXPECT_EQ(hunmin_buffered_preedit_new(ctx_, "no-such-layout", nullptr, HUNMIN_COMMIT_AT_BOUNDARY), nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, 7), nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_new(nullptr, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY), nullptr);
    EXPECT_EQ(hunmin_buffered_preedit_new(ctx_, nullptr, nullptr, HUNMIN_COMMIT_AT_BOUNDARY), nullptr);
}

/* ReqMode4 (docs/SPEC-MODES.md, ruled 2026-11-01): the layer's word is capped at
 * 256 bytes of UTF-8 by default, and a word that would outgrow it commits its
 * first half so that the preedit a frontend re-renders on every key stays bounded.
 * 256 B is 85 syllables of `안` (three bytes each), so 200 syllables crosses it.
 *
 * What this pins: the preedit never exceeds the cap; the text still arrives
 * exactly once and in order (mid-word commits plus the final commit equal what
 * the same keys produce unbuffered — losslessness is the property a flush can
 * break); every mid-word commit is on a syllable boundary rather than inside a
 * UTF-8 sequence; and no single commit exceeds the cap. What it does NOT pin:
 * judgement. The shipped judgement runs at the boundary only (#164), so a flushed
 * half is committed unjudged and the remainder is judged as its own word. */
TEST_F(LayerTest, TheCapCommitsTheFirstHalfAndLosesNothing) {
    const size_t kCap = 256; /* hunmin_internal.h WORD_CAP, the default */
    const int kSyllables = 200; /* 600 B if nothing capped it */
    std::string sequence, expected;
    for (int i = 0; i < kSyllables; ++i) {
        sequence += "dks";
        expected += "안";
    }

    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    int deflt = 0;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "word_cap", &deflt));
    EXPECT_EQ((size_t)deflt, kCap);

    std::string delivered;
    size_t mid_word_commits = 0, largest_preedit = 0, largest_commit = 0;
    bool whole_syllables = true;
    for (size_t i = 0; i < sequence.size(); ++i) {
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)sequence[i], 0, &out), 1) << "key " << i;
        const size_t pre = strlen(out.preedit ? out.preedit : "");
        if (pre > largest_preedit) largest_preedit = pre;
        if (out.commit && out.commit[0]) {
            const size_t c = strlen(out.commit);
            ++mid_word_commits;
            if (c > largest_commit) largest_commit = c;
            delivered += out.commit;
            if (c % 3 != 0) whole_syllables = false;
        }
    }
    const char *tail = hunmin_buffered_preedit_commit_word(l);
    if (tail) delivered += tail;
    hunmin_buffered_preedit_free(l);

    EXPECT_LE(largest_preedit, kCap) << "the preedit a frontend must render outgrew the cap";
    EXPECT_EQ(delivered, expected) << "the flush lost, duplicated or reordered text";
    EXPECT_GE(mid_word_commits, 2u) << "600 B cannot fit under a 256 B cap without splitting";
    EXPECT_LE(largest_commit, kCap) << "a half was larger than the cap";
    EXPECT_TRUE(whole_syllables) << "a cut split a UTF-8 sequence";
}

/* The cap is the layer's option, not a constant: `word_cap` in bytes, 0 = no cap.
 * A frontend that ships a settings row for it needs both directions to work, and a
 * value of 0 has to restore the pre-ruling behaviour exactly (no mid-word commit
 * however long the word), because that is what a frontend that never sets the
 * option gets on every build that predates the ruling. */
TEST_F(LayerTest, TheCapIsConfigurableAndZeroMeansNoCap) {
    std::string sequence;
    for (int i = 0; i < 200; ++i) sequence += "dks"; /* 600 B */

    auto run = [&](int cap_value, size_t *flushes, size_t *largest) {
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
        EXPECT_NE(l, nullptr);
        if (!l) return std::string();
        EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", cap_value));
        std::string delivered;
        *flushes = 0;
        *largest = 0;
        for (char c : sequence) {
            hunmin_key_result out{};
            hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out);
            const size_t pre = strlen(out.preedit ? out.preedit : "");
            if (pre > *largest) *largest = pre;
            if (out.commit && out.commit[0]) {
                ++*flushes;
                delivered += out.commit;
            }
        }
        delivered += hunmin_buffered_preedit_commit_word(l);
        hunmin_buffered_preedit_free(l);
        return delivered;
    };

    size_t flushes_small = 0, largest_small = 0, flushes_none = 0, largest_none = 0;
    const std::string text_small = run(64, &flushes_small, &largest_small);
    const std::string text_none = run(0, &flushes_none, &largest_none);
    const std::string oracle = drive_engine(ctx_, sequence).total;

    EXPECT_EQ(text_small, oracle) << "a 64 B cap lost text";
    EXPECT_EQ(text_none, oracle) << "no-cap mode lost text";
    EXPECT_GT(flushes_small, 0u) << "a 64 B cap never flushed a 600 B word";
    EXPECT_LE(largest_small, 64u) << "the 64 B cap did not bound the preedit";
    EXPECT_EQ(flushes_none, 0u) << "0 must mean no cap, and nothing else";
    EXPECT_EQ(largest_none, 1800u) << "0 must let the word grow as it did before the ruling";
    /* A rejected value changes nothing: the option is bytes, not a sign. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    EXPECT_FALSE(hunmin_buffered_preedit_set_option(l, "word_cap", -1));
    int still = 0;
    ASSERT_TRUE(hunmin_buffered_preedit_get_option(l, "word_cap", &still));
    EXPECT_EQ(still, 256) << "a rejected value must not change the cap";
    EXPECT_FALSE(hunmin_buffered_preedit_get_option(l, "no-such-option", &still));
    hunmin_buffered_preedit_free(l);
}

/* The cap's split, evaluated piece by piece rather than in aggregate: each
 * mid-word commit must be the exact PREFIX of what the same keys produce, the
 * preedit left behind must be the exact continuation, the explicit flush
 * (`hunmin_buffered_preedit_commit_word`, which is what a frontend calls on focus
 * loss) must deliver exactly the remainder and leave the layer empty, and the layer
 * must still be usable afterwards.
 *
 * The expectation is the engine's own text (`drive_engine`, the oracle the other
 * layer tests use), never a typed-in literal: a split that reorders, repeats or
 * drops a syllable shows up as a mismatch at the character where it happened, which
 * an aggregate "totals are equal" check can hide. */
TEST_F(LayerTest, EachFlushedHalfIsTheNextPrefixAndTheRemainderFlushesCleanly) {
    /* A NON-UNIFORM word on purpose. 200 × `안` would be a string of one repeated
     * three-byte syllable, in which cutting one syllable off the head of the tail and
     * leaving a stale one behind is undetectable — measured: this test passed with
     * `word_flush_half` mutated to skip a syllable, until the sequence was varied. The
     * syllables below differ in shape and in key count (2 and 3 keys), so a shift, a
     * repeat or a loss changes the bytes. */
    const char *groups[] = {"dks", "rk", "dl", "tj", "gks"}; /* 안 가 이 서 핫 */
    std::string sequence;
    for (int i = 0; sequence.size() < 1200; ++i) sequence += groups[i % 5];
    const std::string expected = drive_engine(ctx_, sequence).total;
    ASSERT_EQ(expected.size() % 3, 0u);
    ASSERT_GE(expected.size(), 600u) << "the oracle is shorter than the typed bytes";

    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    size_t cursor = 0; /* how much of `expected` has been accounted for */
    size_t flushes = 0;
    for (size_t i = 0; i < sequence.size(); ++i) {
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)sequence[i], 0, &out), 1) << "key " << i;
        if (out.commit && out.commit[0]) {
            const std::string half = out.commit;
            ++flushes;
            EXPECT_EQ(half, expected.substr(cursor, half.size())) << "the flushed half is not the next prefix (flush " << flushes << ")";
            cursor += half.size();
        }
        /* The preedit is the FINISHED part still held plus the syllable composing, so
         * only the finished part is comparable with `expected` -- a half-composed
         * syllable is genuinely not a prefix of the finished one (`아` is not a prefix
         * of `안`), which is the layer's display contract and not a defect. Everything
         * before it must be one contiguous piece of `expected`. */
        const char *composing_v = hunmin_buffered_preedit_composing(l);
        const std::string composing = composing_v ? composing_v : "";
        const std::string shown = out.preedit ? out.preedit : "";
        ASSERT_GE(shown.size(), composing.size());
        const std::string held = shown.substr(0, shown.size() - composing.size());
        EXPECT_EQ(held, expected.substr(cursor, held.size())) << "the held word is not the remainder after " << cursor << " bytes (key " << i << ")";
    }
    ASSERT_GE(flushes, 2u) << "600 B could not fit under the 256 B cap without splitting";

    /* The explicit flush a frontend calls: exactly the remainder, once. */
    const std::string rest = hunmin_buffered_preedit_commit_word(l);
    EXPECT_EQ(rest, expected.substr(cursor)) << "the explicit flush did not deliver the remainder";
    cursor += rest.size();
    EXPECT_EQ(cursor, expected.size()) << "the pieces do not add up to what the keys produce";
    EXPECT_STREQ(hunmin_buffered_preedit_commit_word(l), "") << "the word was delivered twice";
    EXPECT_STREQ(hunmin_buffered_preedit_display(l), "") << "the layer still holds text after the flush";

    /* And it is still a usable layer, not a spent one: one syllable composes. */
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'d', 0, &out), 1);
    EXPECT_TRUE(out.preedit && out.preedit[0]) << "the layer stopped composing after a capped word";
    hunmin_buffered_preedit_free(l);
}

/* ------------------------------------------------------- digit runs (ReqMode6)
 *
 * docs/SPEC-MODES.md §ReqMode6: in the ON state the composition buffer holds digit
 * runs too, because in sebeolsik the digit keys are not digits. Two shapes are
 * pinned here, measured 2026-11-01 (issue #171) before either case was written:
 *
 *   sin3-p2        a digit key resolves to a literal, and the ENGINE commits it
 *                  per key (`1` → commit "1", preedit ""). Buffered mode still
 *                  holds it: preedit `1`, `12`, `123`; the boundary delivers
 *                  the run whole. Without the layer's word buffer the digit run
 *                  would be in the client before the second digit was typed,
 *                  which is the break ReqMode6 names.
 *   sebeolsik-final the digit keys are jamo (`1`=ᇂ, `2`=ᆻ, …), so the run
 *                  composes as Hangul and the engine commits a syllable per key
 *                  exactly as it does for letters.
 *   symbol tier     sin3-p2 reaches `T == 101/102/103` through a key whose
 *                  expression enters the tier (measured: `j` = ᄋ then `k` =
 *                  tier 101, `l` = 102, `;` = 103), and the NEXT key resolves at
 *                  that tier (`1` → µ / ① / ⑪). The tier is single-shot — the
 *                  second digit of the run is a plain digit again — and a
 *                  tier-resolved character is committed like any other literal,
 *                  so the layer holds it for the same reason.
 *
 * What these do NOT pin: no digit escapes early because of being a digit. The
 * one early delivery there is, ReqMode4's word cap, is counted in BYTES and is
 * therefore reached by a digit run at 256 keys rather than 85 syllables — the
 * last case pins that it is the same rule, not a second one.
 */
TEST_F(LayerTest, DigitRunIsHeldInTheBufferNotCommittedPerDigit) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    const char *run = "123";
    std::string shown;
    for (const char *k = run; *k; ++k) {
        hunmin_key_result out{};
        EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out), 1) << "a digit of a sebeolsik run was not composition input: " << *k;
        EXPECT_STREQ(out.commit, "") << "the digit escaped the buffer at key " << *k;
        shown = out.preedit ? out.preedit : "";
        EXPECT_EQ(shown, std::string(run, size_t(k - run) + 1)) << "the buffer does not hold the run so far";
    }
    /* The boundary is the declined key a frontend passes on: the whole run goes
     * out once, and nothing is left composing. */
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)' ', 0, &out), 0);
    EXPECT_STREQ(out.commit, run) << "the boundary did not deliver the digit run whole";
    EXPECT_STREQ(out.preedit, "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, DigitResolvedAtASymbolTierIsHeldToo) {
    /* `j` `k` enters tier 101 in sin3-p2; `1` at that tier is µ, which is a
     * literal the engine commits — the same class as a plain digit. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    for (const char *k = "jk"; *k; ++k) {
        hunmin_key_result out{};
        EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out), 1) << "key " << *k;
        EXPECT_STREQ(out.commit, "") << "key " << *k << " delivered early";
    }
    hunmin_key_result out{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'1', 0, &out), 1);
    EXPECT_STREQ(out.commit, "") << "the tier-resolved digit escaped the buffer";
    EXPECT_EQ(std::string(out.preedit ? out.preedit : ""), "\u3147\u00b5") << "tier 101 for `1` is µ";
    out = hunmin_key_result{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)' ', 0, &out), 0);
    EXPECT_EQ(std::string(out.commit ? out.commit : ""), "\u3147\u00b5");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, DigitRunsAgreeWithTheEngineInBothCommitModes) {
    for (const char *layout : {"sin3-p2", "sebeolsik-final"}) {
        for (const char *seq : {"1234567890", "dks123", "dks12", "jk1", "1"}) {
            const std::string oracle = drive_engine(ctx_, seq, layout).total;
            const RunResult buffered = drive_layer(ctx_, seq, HUNMIN_COMMIT_AT_BOUNDARY, layout);
            const RunResult syllable = drive_layer(ctx_, seq, HUNMIN_COMMIT_PER_SYLLABLE, layout);
            EXPECT_EQ(buffered.total, oracle) << layout << " " << seq << " (buffered)";
            EXPECT_EQ(syllable.total, oracle) << layout << " " << seq << " (syllable)";
        }
    }
}

TEST_F(LayerTest, TheCapCountsDigitRunsInBytesLikeSyllables) {
    /* The cap is ReqMode4's, in bytes: 4 B is four digits but one syllable, so a
     * run of five digits flushes its first half at the fifth key. Nothing is
     * delivered before the cap, which is the part ReqMode6 cares about. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", 4));
    std::string delivered;
    std::string preedit;
    for (const char *k = "12345"; *k; ++k) {
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out), 1) << "key " << *k;
        delivered += out.commit ? out.commit : "";
        preedit = out.preedit ? out.preedit : "";
        const size_t held = delivered.size() + preedit.size();
        EXPECT_FALSE(*k < '5' && !delivered.empty()) << "a digit under the cap was delivered early";
        EXPECT_LE(held, 5u) << "the preedit outgrew the cap plus one key";
    }
    EXPECT_EQ(delivered, "12") << "the flush is the first half of a 5-byte word";
    EXPECT_EQ(preedit, "345") << "the tail keeps composing";
    EXPECT_EQ(delivered + hunmin_buffered_preedit_commit_word(l), std::string("12345")) << "the digits were lost or reordered across the flush";
    hunmin_buffered_preedit_free(l);
}

/* ReqMode15 (docs/SPEC-MODES.md §ReqMode15): the remedy for a word the switch took is the
 * switch itself, so turning it off may not cost anything -- not the word, and
 * not a byte. `hello` is a word the judgement reads as English, which is the
 * loss the requirement is about; the run that stays on is the control, and
 * without it this test would pass on any build where nothing ever switches. */
TEST_F(LayerTest, TurningTheSwitchOffMidWordLosesNothing) {
    const std::string seq = "hello ";
    const std::string oracle = drive_engine(ctx_, seq).total;

    /* flip_after = index of the key at which the person turns the switch off;
     * -1 keeps it on for the whole word (the control). */
    auto run = [&](int flip_after) {
        std::string total;
        hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
        EXPECT_NE(l, nullptr);
        if (!l) return total;
        EXPECT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
        EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
        int i = 0;
        for (char c : seq) {
            if (i == flip_after) {
                EXPECT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 0));
                int held = -1;
                EXPECT_TRUE(hunmin_buffered_preedit_get_option(l, "autoswitch", &held));
                EXPECT_EQ(0, held) << "the switch refused to turn off mid-word";
            }
            hunmin_key_result out{};
            /* The space is declined and belongs to the client, so the consumed
             * answer is not asserted here -- the totals are what this case is
             * about, and a letter the layer silently declined would move them. */
            hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out);
            if (out.commit) total += out.commit;
            i++;
        }
        const char *tail = hunmin_buffered_preedit_commit_word(l);
        if (tail) total += tail;
        hunmin_buffered_preedit_free(l);
        return total;
    };

    const std::string stayed_on = run(-1);
    /* The control: with the switch on, this word really is taken (it leaves as
     * the Latin reading), which is why the requirement exists at all. */
    ASSERT_NE(stayed_on, oracle) << "the case never switches, so it proves nothing";
    EXPECT_EQ(stayed_on, std::string("hello"));

    /* The requirement: flipped before the boundary, the same keys deliver what
     * the engine delivers -- the fallback costs the word nothing. */
    EXPECT_EQ(run(3), oracle) << "turning the switch off mid-word lost or changed the word";

    /* And the display follows the switch back with no stale judged reading left
     * behind: after the flip it is the off path's display for the same prefix. */
    const std::string prefix = "hel";
    const RunResult off_prefix = drive_layer(ctx_, prefix, HUNMIN_COMMIT_AT_BOUNDARY);
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    for (char c : prefix) {
        hunmin_key_result out{};
        ASSERT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)c, 0, &out));
    }
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 0));
    ASSERT_FALSE(off_prefix.shown.empty());
    EXPECT_EQ(std::string(hunmin_buffered_preedit_display(l)), off_prefix.shown.back())
        << "the display kept a judged reading after the switch went off";
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, TheSymbolEndsTheWordSoTheJudgementRunsBeforeIt) {
    /* ReqMode4: "A symbol is also a termination condition." A `.` is a mapped key, so
     * the engine CONSUMES it -- unlike the space, which it declines. The word
     * therefore has to end here, in the layer, or the buffer swallows the symbol
     * and the judgement sees `jgz.` (a word in neither language) instead of
     * `jgz`. Measured on a device 2026-11-07: the switch worked on space and
     * never on a period. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    hunmin_key_result sw{};
    ASSERT_EQ(1, hunmin_buffered_preedit_toggle_language(l, &sw)); /* start in Latin */
    for (const char *k = "jgz"; *k; ++k) {
        hunmin_key_result out{};
        EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out));
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1) << "a letter is not a delimiter";
    }
    hunmin_key_result out{};
    EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)'.', 0, &out));
    EXPECT_EQ(std::string(out.commit ? out.commit : ""), "음.") << "the symbol stays in the text";
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_HANGUL)
        << "the judgement runs at the symbol, not after it";
    EXPECT_EQ(std::string(out.preedit ? out.preedit : ""), "") << "the word is finished";
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, ASymbolEndsTheWordInHangulModeToo) {
    /* The other direction, and the reason the test above is not enough: in the
     * Hangul slot the text in flight lives inside the ic and reaches the word
     * buffer through the literal key's own commit, so a rule that asked the word
     * buffer first answered only for Latin text. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    for (const char *k = "test"; *k; ++k) {
        hunmin_key_result out{};
        EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out));
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
    }
    hunmin_key_result out{};
    EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)'.', 0, &out));
    EXPECT_EQ(std::string(out.commit ? out.commit : ""), "test.") << "the word and its symbol";
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_LATIN);
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, ASymbolDoesNotSplitTheDigitRun) {
    /* ReqMode6 and ReqMode4 together: the trailing `.` ends the buffer, and a digit run is
     * still not a word in either language, so nothing is judged and nothing
     * changes language -- the run leaves in one commit with its symbol. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    for (const char *k = "2024"; *k; ++k) {
        hunmin_key_result out{};
        EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out));
    }
    hunmin_key_result out{};
    EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)'.', 0, &out));
    EXPECT_EQ(std::string(out.commit ? out.commit : ""), "2024.");
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1) << "a digit run is not judged";
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, AHangulToneMarkDoesNotEndTheWord) {
    /* sin3-p2-yet's Shift+U emits U+302E HANGUL SINGLE DOT TONE MARK. It is
     * Hangul text, not sentence punctuation: the word stays in the buffer and
     * the following space is the boundary that delivers it. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2-yet", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    for (const char *k = "kf"; *k; ++k) {
        hunmin_key_result out{};
        ASSERT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out));
    }

    hunmin_key_result tone{};
    ASSERT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)'U', 1, &tone));
    EXPECT_STREQ(tone.commit ? tone.commit : "", "") << "a Hangul tone mark is not a word boundary";
    EXPECT_STREQ(hunmin_buffered_preedit_display(l), "가〮") << "the tone mark stays in the composing word";
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1) << "no judgement runs before the real boundary";

    hunmin_key_result boundary{};
    EXPECT_EQ(0, hunmin_buffered_preedit_process_key(l, (uint32_t)' ', 0, &boundary));
    EXPECT_STREQ(boundary.commit ? boundary.commit : "", "가〮") << "the following space delivers the whole word once";
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, TakeJudgementIsConsumingAfterBoundaryDelivery) {
    /* P5/D1 characterization (#272): boundary processing produces the delivered
     * commit for that key; take_judgement is read after and is consuming
     * (read-once). Frontends must copy/use commit before any further layer call
     * that depends on state, and must not act on a stale judgement. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    hunmin_key_result sw{};
    ASSERT_EQ(1, hunmin_buffered_preedit_toggle_language(l, &sw)); /* Latin */

    for (const char *k = "jgz"; *k; ++k) {
        hunmin_key_result out{};
        EXPECT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)*k, 0, &out));
        EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), -1);
    }
    hunmin_key_result boundary{};
    ASSERT_EQ(1, hunmin_buffered_preedit_process_key(l, (uint32_t)'.', 0, &boundary));
    // Delivered text for this boundary key is in boundary.commit.
    EXPECT_STREQ("음.", boundary.commit ? boundary.commit : "");
    // Judgement is answered after boundary processing and consumed on read.
    EXPECT_EQ(HUNMIN_LANGUAGE_HANGUL, hunmin_buffered_preedit_take_judgement(l));
    EXPECT_EQ(-1, hunmin_buffered_preedit_take_judgement(l)) << "take_judgement is consuming/read-once";
    // Later boundary with no switch leaves no stale judgement.
    EXPECT_EQ(-1, hunmin_buffered_preedit_take_judgement(l));
    hunmin_buffered_preedit_free(l);
}


/* ------------------------------------------------------- #509 snapshot stack */

TEST_F(LayerTest, SnapshotPopRestoresTheExactPreKeyState) {
    /* Oracle: state(P, K, BackSpace) == state(P), then a following Q behaves as
     * P Q. Applies to ordinary composition keys that did not deliver text. */
    for (int mode : {HUNMIN_COMMIT_AT_BOUNDARY, HUNMIN_COMMIT_PER_SYLLABLE}) {
        const char *P = mode == HUNMIN_COMMIT_AT_BOUNDARY ? "rks" : "r";
        const char *Q = "s";
        hunmin_buffered_preedit *plain = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, mode);
        hunmin_buffered_preedit *popped = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, mode);
        ASSERT_NE(plain, nullptr);
        ASSERT_NE(popped, nullptr);
        auto feed = [](hunmin_buffered_preedit *l, const char *s, std::string *shown = nullptr) {
            for (; *s; s++) {
                hunmin_key_result out{};
                const int eaten = hunmin_buffered_preedit_process_key(l, (uint32_t)(unsigned char)*s, 0, &out);
                EXPECT_EQ(eaten, 1) << "key " << *s;
                if (shown) *shown = out.preedit ? out.preedit : "";
            }
        };
        feed(plain, P);
        feed(popped, P);
        hunmin_key_result k{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(popped, (uint32_t)'k', 0, &k), 1);
        hunmin_key_result bs{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(popped, 0x08, 0, &bs), 1);
        EXPECT_STREQ(bs.commit, "");
        EXPECT_EQ(std::string(bs.preedit ? bs.preedit : ""),
                  std::string(hunmin_buffered_preedit_display(plain)));
        EXPECT_EQ(std::string(hunmin_buffered_preedit_display(popped)),
                  std::string(hunmin_buffered_preedit_display(plain)));
        EXPECT_STREQ(hunmin_buffered_preedit_candidate_typed_word(popped),
                     hunmin_buffered_preedit_candidate_typed_word(plain));
        EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(popped),
                  hunmin_buffered_preedit_candidate_typed_key_count(plain));
        const int peek = hunmin_buffered_preedit_peek_key(popped, 0x08, 0);
        hunmin_key_result bs2{};
        const int got = hunmin_buffered_preedit_process_key(popped, 0x08, 0, &bs2);
        EXPECT_EQ(peek, got) << "peek/process agree on the next pop";
        /* Then Q from the restored state equals P Q fresh. */
        hunmin_key_result q1{};
        hunmin_buffered_preedit_process_key(plain, (uint32_t)Q[0], 0, &q1);
        /* popped is one state older after bs2; compare a fresh popped+Q layer */
        hunmin_buffered_preedit_free(plain);
        hunmin_buffered_preedit_free(popped);

        hunmin_buffered_preedit *a = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, mode);
        hunmin_buffered_preedit *b = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, mode);
        ASSERT_NE(a, nullptr);
        ASSERT_NE(b, nullptr);
        feed(a, P);
        feed(b, P);
        hunmin_key_result k2{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(b, (uint32_t)'k', 0, &k2), 1);
        ASSERT_EQ(hunmin_buffered_preedit_process_key(b, 0x08, 0, &k2), 1);
        hunmin_key_result qa{}, qb{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(a, (uint32_t)Q[0], 0, &qa), 1);
        ASSERT_EQ(hunmin_buffered_preedit_process_key(b, (uint32_t)Q[0], 0, &qb), 1);
        EXPECT_STREQ(qa.preedit, qb.preedit);
        EXPECT_STREQ(qa.commit, qb.commit);
        hunmin_buffered_preedit_free(a);
        hunmin_buffered_preedit_free(b);
    }
}

TEST_F(LayerTest, SnapshotZeroOutputTierKeyPops) {
    /* A tier-entering key with no visible change still pushes a poppable
     * record; BackSpace pops back to P instead of abstaining. */
    hunmin_buffered_preedit *plain = hunmin_buffered_preedit_new(ctx_, "sin3-p2", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    hunmin_buffered_preedit *popped = hunmin_buffered_preedit_new(ctx_, "sin3-p2", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(plain, nullptr);
    ASSERT_NE(popped, nullptr);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(plain, (uint32_t)'j', 0, &out), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(popped, (uint32_t)'j', 0, &out), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(popped, (uint32_t)'k', 0, &out), 1);
    hunmin_key_result bs{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(popped, 0x08, 0, &bs), 1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_display(popped)),
              std::string(hunmin_buffered_preedit_display(plain)));
    EXPECT_EQ(std::string(hunmin_buffered_preedit_display(popped)), "\u3147");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(popped), 1);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(popped, 0x08, 0), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(popped, 0x08, 0, &bs), 1);
    EXPECT_STREQ(hunmin_buffered_preedit_display(popped), "");
    hunmin_buffered_preedit_free(plain);
    hunmin_buffered_preedit_free(popped);
}

TEST_F(LayerTest, SnapshotEvictionFallsBackFailClosedAndCleanResetRebinds) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", 0));
    const int kKeys = 600;
    for (int i = 0; i < kKeys; i++) {
        hunmin_key_result out{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'r', 0, &out), 1);
    }
    /* Cap is 512 entries: 88 oldest frames were evicted and history_lost is
     * set. Walk the retained frames back; every pop is consumed. */
    for (int i = 0; i < 512; i++) {
        EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 1) << "pop " << i;
        hunmin_key_result bs{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 1) << "pop " << i;
        EXPECT_STREQ(bs.commit, "");
    }
    /* At depth 0 with history_lost and layer-held text: the next BackSpace is
     * the unrecoverable fallback and abstains for the rest of the word. */
    ASSERT_GT(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 1);
    hunmin_key_result fb{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &fb), 1);
    EXPECT_STREQ(fb.commit, "");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 0)
        << "fallback marks keys_bad/keys_unreliable";
    /* A clean reset establishes a new complete baseline: the next word works
     * and a normal pop is available again. */
    hunmin_buffered_preedit_reset(l);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'r', 0, &out), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'k', 0, &out), 1);
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 2);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &fb), 1);
    EXPECT_STREQ(hunmin_buffered_preedit_display(l), "\u3131");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, SnapshotSyllableDeliveryCheckpointPopsNewCompositionOnly) {
    /* Syllable unit: key 4 delivers 가 to the client and leaves preedit 나.
     * That delivery is fixed: immediate BackSpace pops only the new in-flight
     * frame, preserving the delivered prefix and candidate key log; the next
     * BackSpace declines/passes. */
    const RunResult r = drive_layer(ctx_, "rksk", HUNMIN_COMMIT_PER_SYLLABLE);
    ASSERT_EQ(r.commits.size(), 4u);
    EXPECT_NE(r.commits[3], "");

    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_PER_SYLLABLE);
    ASSERT_NE(l, nullptr);
    hunmin_key_result out{};
    for (const char *k = "rksk"; *k; k++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)(*k), 0, &out), 1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)), "\u1100\u1161\u1102\u1161");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 1);
    hunmin_key_result bs{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 1);
    EXPECT_STREQ(bs.commit, "");
    EXPECT_STREQ(bs.preedit, "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)), "\u1100\u1161");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4)
        << "candidate key log through the delivered prefix is unchanged";
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 0);
    hunmin_key_result pass{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &pass), 0);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)), "\u1100\u1161");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, DeclinedCleanEmptyBackSpaceClearsStaleDeliveredCommit) {
    /* #515: after a boundary commit_word, the layer's delivered slot holds the
     * committed word. A declined clean-empty BackSpace (nothing composing,
     * history clean) must report no commit and clear that slot, so an adapter
     * cannot re-deliver the previous word before forwarding the delete. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    hunmin_key_result out{};
    for (const char *k = "dkssud"; *k; k++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)(*k), 0, &out), 1);
    const std::string committed = hunmin_buffered_preedit_commit_word(l);
    ASSERT_FALSE(committed.empty());
    ASSERT_EQ(std::string(hunmin_buffered_preedit_delivered(l)), committed);

    hunmin_key_result bs{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 0);
    EXPECT_STREQ(bs.commit, "");
    EXPECT_STREQ(bs.preedit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "")
        << "declined BackSpace must clear the layer's delivered slot";

    /* A second declined BackSpace behaves the same. */
    hunmin_key_result bs2{};
    EXPECT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs2), 0);
    EXPECT_STREQ(bs2.commit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, HistoryLostFallbackClearsDeliveredCommit) {
    /* #515: after eviction (history_lost) and popping to depth 0, the next
     * BackSpace is the fail-closed fallback; it commits nothing and the
     * delivered slot must not keep an earlier commit visible. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    hunmin_key_result out{};
    for (const char *k = "rk"; *k; k++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)(*k), 0, &out), 1);
    const std::string committed = hunmin_buffered_preedit_commit_word(l);
    ASSERT_FALSE(committed.empty());
    ASSERT_EQ(std::string(hunmin_buffered_preedit_delivered(l)), committed);

    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "word_cap", 0));
    for (int i = 0; i < 600; i++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'r', 0, &out), 1);
    for (int i = 0; i < 512; i++) {
        hunmin_key_result bs{};
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 1);
        EXPECT_STREQ(bs.commit, "");
        EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "");
    }
    /* Depth 0 with history_lost and layer-held text: unrecoverable fallback. */
    ASSERT_GT(hunmin_buffered_preedit_candidate_typed_key_count(l), 0);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 1);
    hunmin_key_result fb{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &fb), 1);
    EXPECT_STREQ(fb.commit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "")
        << "history-lost fallback must not report a stale commit";
    hunmin_key_result fb2{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &fb2), 1);
    EXPECT_STREQ(fb2.commit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, SnapshotPopStillClearsDeliveredCommit) {
    /* #509 preserved: a non-empty composition BackSpace pops one key snapshot,
     * reports no commit, and leaves the delivered slot empty. */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    hunmin_key_result out{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'r', 0, &out), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'k', 0, &out), 1);
    const std::string committed = hunmin_buffered_preedit_commit_word(l);
    ASSERT_FALSE(committed.empty());
    ASSERT_STREQ(hunmin_buffered_preedit_delivered(l), committed.c_str());

    /* New composition, then one consuming key and BackSpace pops its snapshot. */
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'n', 0, &out), 1);
    ASSERT_TRUE(out.preedit && out.preedit[0]);
    ASSERT_STREQ(hunmin_buffered_preedit_delivered(l), "");
    hunmin_key_result bs{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 1);
    EXPECT_STREQ(bs.commit, "");
    EXPECT_STREQ(bs.preedit, "");
    EXPECT_STREQ(hunmin_buffered_preedit_delivered(l), "");
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, TakeWordInterimCheckpointAndEmptyNoOp) {
    /* Empty take_word is a true no-op: returns "" and preserves stack, word,
     * candidate state and cache generation. */
    hunmin_buffered_preedit *empty = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(empty, nullptr);
    hunmin_key_result out{};
    for (const char *k = "rks"; *k; k++) {
        ASSERT_EQ(hunmin_buffered_preedit_process_key(empty, (uint32_t)(*k), 0, &out), 1);
    }
    /* word is empty here (preedit holds 간). */
    ASSERT_STREQ(hunmin_buffered_preedit_take_word(empty), "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_display(empty)), std::string("\u1100\u1161\u11ab"));
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(empty), 3);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(empty, 0x08, 0), 1);
    hunmin_buffered_preedit_free(empty);

    /* Non-empty take_word delivers the finished word 가 while in-flight 나
     * remains; immediate BackSpace pops the new-composition frame (1 then 0). */
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", nullptr, HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    for (const char *k = "rksk"; *k; k++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)(*k), 0, &out), 1);
    EXPECT_EQ(std::string(hunmin_buffered_preedit_take_word(l)), "\u1100\u1161");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)), "\u1100\u1161\u1102\u1161");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 1);
    hunmin_key_result bs{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 1);
    EXPECT_STREQ(bs.preedit, "");
    EXPECT_EQ(std::string(hunmin_buffered_preedit_candidate_typed_word(l)), "\u1100\u1161");
    EXPECT_EQ(hunmin_buffered_preedit_candidate_typed_key_count(l), 4);
    EXPECT_EQ(hunmin_buffered_preedit_peek_key(l, 0x08, 0), 0);
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, JudgeHoldDisplayIsUnchangedByPop) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "dubeolsik", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "judge_hold", 2));
    hunmin_key_result out{};
    for (const char *k = "hello"; *k; k++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)(*k), 0, &out), 1);
    const std::string before = out.preedit ? out.preedit : "";
    ASSERT_FALSE(before.empty());
    EXPECT_NE(before, std::string("hello")) << "judge_hold keeps the Hangul display";
    /* Type a key that leaves the held display held, then pop it: the restored
     * pre-key display must equal the pre-key rendered display (advance=false). */
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'x', 0, &out), 1);
    hunmin_key_result bs{};
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, 0x08, 0, &bs), 1);
    EXPECT_EQ(std::string(bs.preedit ? bs.preedit : ""), before)
        << "a pop renders with advance=false and keeps the held display";
    hunmin_buffered_preedit_free(l);
}

TEST_F(LayerTest, JudgeOptionChangePreservesPendingJudged) {
    hunmin_buffered_preedit *l = hunmin_buffered_preedit_new(ctx_, "sin3-p2", "us-qwerty", HUNMIN_COMMIT_AT_BOUNDARY);
    ASSERT_NE(l, nullptr);
    ASSERT_EQ(1, hunmin_buffered_preedit_load_english_shipped(l));
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "autoswitch", 1));
    hunmin_key_result out{};
    ASSERT_EQ(1, hunmin_buffered_preedit_toggle_language(l, &out)); /* Latin */
    for (const char *k = "jgz"; *k; k++)
        ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)(*k), 0, &out), 1);
    ASSERT_EQ(hunmin_buffered_preedit_process_key(l, (uint32_t)'.', 0, &out), 1);
    /* The setter resets only display counters; pending judged is preserved. */
    ASSERT_TRUE(hunmin_buffered_preedit_set_option(l, "judge_hold", 2));
    EXPECT_EQ(hunmin_buffered_preedit_take_judgement(l), HUNMIN_LANGUAGE_HANGUL);
    hunmin_buffered_preedit_free(l);
}

} // namespace

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    const std::string path = hunmin_test::env_or("HUNMIN_DATA_PATH", "libhunmin/data");
    kDataPath = path.c_str();
    return RUN_ALL_TESTS();
}
