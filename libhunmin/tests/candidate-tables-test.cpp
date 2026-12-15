/* SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier A: the Hanja candidate API (P3).
 *
 * These assertions are drawn from the data files themselves, not from what the
 * code happens to produce: the expected first candidate for 수 is 水 because
 * libhunmin/data/hanja/hanja.json lists it first, and 가화만사성's Hanja and
 * gloss are the ones in krdict.json. A converter regression that reordered or
 * dropped an entry therefore fails here rather than being papered over.
 *
 * The empty-string and NULL contracts matter as much as the values: a frontend
 * renders the list unconditionally, so an out-of-range index must not crash it.
 *
 * GoogleTest form (issue #109, option 1b): one original section = one TEST_F
 * case, and the executable is still ONE ctest entry (engine-candidates), because
 * registration shape -- not the framework -- is what the 30 s inner-loop
 * budget is sensitive to (docs/TEST-FRAMEWORK-OPTIONS.md §2).
 */
#include "libhunmin-test.h"

#include <gtest/gtest.h>

#include <cstring>

namespace {

/* v2 detail is "ko | en" built from the libhangul comment and the Unihan
 * kDefinition; all three fields are asserted so a converter regression that
 * drops a gloss fails here (docs/HANJA-GLOSS-DESIGN.md). */
void expect(hunmin_ctx *ctx, int i, const char *kind, const char *text, const char *detail) {
    const char *k = hunmin_suggest_kind(ctx, i);
    const char *t = hunmin_suggest_text(ctx, i);
    const char *d = hunmin_suggest_detail(ctx, i);
    EXPECT_STREQ(k, kind) << "[" << i << "] kind";
    EXPECT_STREQ(t, text) << "[" << i << "] text";
    if (detail) EXPECT_STREQ(d, detail) << "[" << i << "] detail";
}

/* The index of the first "hanja" candidate of a list, or -1. */
int first_hanja_index(hunmin_ctx *ctx, int n) {
    for (int i = 0; i < n; i++)
        if (!strcmp(hunmin_suggest_kind(ctx, i), "hanja")) return i;
    return -1;
}

class SuggestTest : public hunmin_test::CtxTest {};

/* --- a single syllable: word senses first (they carry a meaning), then the
 * syllable's Hanja candidates in upstream frequency order --- */
TEST_F(SuggestTest, SyllableHanjaInUpstreamFrequencyOrder) {
    int n = hunmin_suggest_count(ctx_, "수");
    ASSERT_GT(n, 0) << "수 has candidates";

    /* 水 must be the first *hanja* candidate: hanja.json lists it first. */
    int first_hanja = first_hanja_index(ctx_, n);
    ASSERT_GE(first_hanja, 0) << "수 has a hanja candidate";
    expect(ctx_, first_hanja, "hanja", "水", "물 수, 고를 수 | water, liquid, lotion, juice");
    expect(ctx_, first_hanja + 1, "hanja", "手", "손 수, 잡을 수, 칠 수 | hand");
    expect(ctx_, first_hanja + 2, "hanja", "數",
           "헤아릴 수, 수죄할 수, 몇 수, 이치 수, 자주 수 | "
           "number; several; count; fate");
}

/* 한 leads with 韓 in hanja.json (verified: 韓 漢 寒 限 閑 恨). */
TEST_F(SuggestTest, HanLeadsWithHan) {
    int n = hunmin_suggest_count(ctx_, "한");
    ASSERT_GT(n, 0) << "한 has candidates";
    int first_hanja = first_hanja_index(ctx_, n);
    ASSERT_GE(first_hanja, 0) << "한 has a hanja candidate";
    expect(ctx_, first_hanja, "hanja", "韓", "나라 이름 한, 한나라 한 | fence; surname; Korea");
}

/* --- a word with a gloss: exactly what krdict.json says --- */
TEST_F(SuggestTest, WordGlossMatchesKrdict) {
    int n = hunmin_suggest_count(ctx_, "가화만사성");
    ASSERT_GE(n, 1) << "가화만사성 has a candidate";
    expect(ctx_, 0, "word", "家和萬事成", "가정이 화목하면 모든 일이 잘 이루어짐.");
}

/* 금시초문 is in both tables -- krdict carries 今始初聞 with its gloss and
 * idioms carries 今時初聞 with the other reading. Four syllables means the
 * idiom table is consulted first, so it wins and the krdict entry follows.
 * Both Hanja forms are real, which is why the data keeps them apart. */
TEST_F(SuggestTest, IdiomWinsOverTheKrdictEntry) {
    int n = hunmin_suggest_count(ctx_, "금시초문");
    ASSERT_GE(n, 2) << "금시초문 resolves in both tables";
    expect(ctx_, 0, "idiom", "今時初聞", "금시초문");
    expect(ctx_, 1, "word", "今始初聞", "어떤 이야기를 지금 처음으로 들음.");
}

/* --- a four-character idiom, keyed by its Hangul reading --- */
TEST_F(SuggestTest, IdiomKeyedByHangulReading) {
    int n = hunmin_suggest_count(ctx_, "일석이조");
    ASSERT_GE(n, 1) << "일석이조 has a candidate";
    expect(ctx_, 0, "idiom", "一石二鳥", "일석이조");
    /* The same idiom also sits in krdict with its own gloss; the idiom table is
     * queried first, so the idiom entry must win rather than being shadowed. */
    EXPECT_STREQ(hunmin_suggest_kind(ctx_, 0), "idiom") << "idiom outranks the krdict entry for the same word";
    /* the same idiom under its Hanja is not how the table is keyed: a lookup
     * by Hanja must not silently resolve */
    EXPECT_EQ(hunmin_suggest_count(ctx_, "一石二鳥"), 0) << "idioms are keyed by Hangul, not Hanja";
}

/* --- ordering and the idiom gate ---
 *
 * Idioms are queried before words, so a four-character idiom with its own
 * reading is not shadowed by the krdict entry for the same word (금시초문
 * is in both, and the idiom wins).
 *
 * The syllable >= 4 gate on the idiom table cannot be exercised against
 * this data: all 2,318 readings are exactly four syllables, so no lookup
 * would reach the idiom table with a shorter key even if the gate were
 * removed. It is kept as a guard for a future table, not as tested
 * behaviour, and a mutation that deletes it survives the suite -- recorded
 * here so that is a known gap rather than a surprise.
 */
TEST_F(SuggestTest, OneSyllableLookupKeepsItsWordEntries) {
    /* krdict is not length-gated: it holds 527 one-character entries and they
     * are real words -- 壽 "a long life" and 手 "a game of go" for 수. A gate at
     * two syllables would hide them. Glossed senses lead the list. */
    int n = hunmin_suggest_count(ctx_, "수");
    ASSERT_GT(n, 0) << "수 has candidates";
    bool has_word = false;
    for (int i = 0; i < n; i++)
        if (!strcmp(hunmin_suggest_kind(ctx_, i), "word")) has_word = true;
    EXPECT_TRUE(has_word) << "수 keeps its one-syllable word entries (壽, 手)";
    EXPECT_STREQ(hunmin_suggest_kind(ctx_, 0), "word") << "glossed word senses lead a one-syllable lookup";
}

/* --- misses and the never-NULL contract --- */
TEST_F(SuggestTest, MissesAndTheNeverNullContract) {
    EXPECT_EQ(hunmin_suggest_count(ctx_, "없는말xyz"), 0) << "unknown input yields 0";
    EXPECT_EQ(hunmin_suggest_count(ctx_, ""), 0) << "empty input yields 0";
    EXPECT_EQ(hunmin_suggest_count(ctx_, nullptr), 0) << "NULL input yields 0";
    EXPECT_EQ(hunmin_suggest_count(nullptr, "수"), 0) << "NULL ctx yields 0";
    EXPECT_EQ(hunmin_suggest_text(ctx_, -1)[0], 0) << "negative index -> empty";
    EXPECT_EQ(hunmin_suggest_text(ctx_, 9999)[0], 0) << "past-the-end -> empty";
    EXPECT_EQ(hunmin_suggest_detail(ctx_, 9999)[0], 0) << "past-the-end detail -> empty";
    EXPECT_EQ(hunmin_suggest_kind(ctx_, 9999)[0], 0) << "past-the-end kind -> empty";
}

/* --- the list is replaced, not appended to, by the next lookup --- */
TEST_F(SuggestTest, ListIsReplacedNotAppended) {
    int a = hunmin_suggest_count(ctx_, "수");
    EXPECT_NE(hunmin_suggest_count(ctx_, "한"), 0) << "한 still resolves";
    EXPECT_EQ(hunmin_suggest_count(ctx_, "수"), a) << "repeat lookup is stable";
    EXPECT_NE(hunmin_suggest_text(ctx_, 0)[0], 0) << "count() re-populated the list";
}

/* --- prefix conversion (FE21, #301) ---
 *
 * The expected spans are byte lengths of the strings in this file, and the
 * expected longest match is read from the data: 대한민국 is a krdict key,
 * 대한 is a word, and 대 has hanja -- so a 4-syllable buffer has three lengths
 * to step through. */

TEST_F(SuggestTest, PrefixOffersHangulFirstAndTheLongestSpan) {
    const char *w = "대한민국의"; /* 15 bytes */
    int n = hunmin_suggest_prefix(ctx_, w);
    ASSERT_GT(n, 0) << "the longest match is 대한민국";
    EXPECT_STREQ(hunmin_suggest_kind(ctx_, 0), "hangul") << "candidate 0 is the buffer as typed";
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), w);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 0), (int)strlen(w)) << "keeping it covers the whole buffer";
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), (int)strlen("대한민국")) << "the next candidate covers the longest match";
    EXPECT_LT(hunmin_suggest_consumed(ctx_, 1), (int)strlen(w));
}

TEST_F(SuggestTest, StepWalksShorterAndBackToTheSameList) {
    ASSERT_GT(hunmin_suggest_prefix(ctx_, "대한민국의"), 0);
    const int longest = hunmin_suggest_consumed(ctx_, 1);
    ASSERT_EQ(longest, (int)strlen("대한민국"));

    int n = hunmin_suggest_step(ctx_, -1);
    ASSERT_GT(n, 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), (int)strlen("대한"));
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), "대한민국의") << "the Hangul entry still covers the buffer";

    n = hunmin_suggest_step(ctx_, -1);
    ASSERT_GT(n, 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), (int)strlen("대"));

    EXPECT_EQ(hunmin_suggest_step(ctx_, -1), n) << "no shorter match: the list is unchanged";

    ASSERT_GT(hunmin_suggest_step(ctx_, 1), 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), (int)strlen("대한"));
    ASSERT_GT(hunmin_suggest_step(ctx_, 1), 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), longest);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), (int)strlen("대한민국"));
}

TEST_F(SuggestTest, PrefixFallsBackToOneSyllable) {
    /* 본근 has no multi-syllable key; the one-syllable fallback is 본. */
    ASSERT_GT(hunmin_suggest_prefix(ctx_, "본근"), 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 0), (int)strlen("본근"));
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 1), (int)strlen("본"));
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 1), "本") << "hanja.json lists 本 first for 본";
}

TEST_F(SuggestTest, CancelEmptiesTheSession) {
    ASSERT_GT(hunmin_suggest_prefix(ctx_, "대한민국의"), 0);
    EXPECT_EQ(hunmin_suggest_cancel(ctx_), 0);
    EXPECT_EQ(hunmin_suggest_text(ctx_, 0)[0], 0) << "the list is empty";
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 0), 0);
    EXPECT_EQ(hunmin_suggest_step(ctx_, -1), 0) << "no session to step";
}

TEST_F(SuggestTest, PrefixMissesAndTheNeverNullContract) {
    EXPECT_EQ(hunmin_suggest_prefix(ctx_, "없는말xyz"), 0) << "no prefix has candidates";
    EXPECT_EQ(hunmin_suggest_prefix(ctx_, ""), 0);
    EXPECT_EQ(hunmin_suggest_prefix(ctx_, nullptr), 0);
    EXPECT_EQ(hunmin_suggest_prefix(nullptr, "대한민국"), 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, -1), 0);
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 9999), 0);
    EXPECT_EQ(hunmin_suggest_step(ctx_, -1), 0) << "no session after a miss";
}

/* --- the frontend-neutral conversion session (FE21, #303) ---
 *
 * The split, the accumulated prefixes, the re-open and the finish/cancel
 * decisions live here so the four frontends cannot drift. */

TEST_F(SuggestTest, ConversionSessionSplitsAndFinishes) {
    hunmin_conversion *conv = hunmin_conversion_new(ctx_);
    ASSERT_NE(conv, nullptr);

    /* begin opens the round and returns the prefix list size. */
    ASSERT_GT(hunmin_conversion_begin(conv, "대한민국의"), 0);
    EXPECT_EQ(hunmin_conversion_active(conv), 0) << "no selection yet";
    EXPECT_STREQ(hunmin_conversion_round(conv), "대한민국의");
    EXPECT_STREQ(hunmin_conversion_display(conv), "") << "nothing selected, nothing to show";

    /* Select the longest match (大韓民國, 12 bytes): 의 stays composing and the
     * list becomes the remainder's round. */
    std::string match(hunmin_suggest_text(ctx_, 1));
    ASSERT_STREQ(match.c_str(), "大韓民國");
    ASSERT_GT(hunmin_conversion_select(conv, match.c_str(), hunmin_suggest_consumed(ctx_, 1)), 0);
    EXPECT_EQ(hunmin_conversion_active(conv), 1);
    EXPECT_STREQ(hunmin_conversion_round(conv), "의");
    EXPECT_STREQ(hunmin_conversion_display(conv), "大韓民國의");
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), "의") << "the engine list is the remainder's round";

    /* Finish keeps what is shown and empties the suggest list. */
    const char *shown = hunmin_conversion_finish(conv);
    ASSERT_NE(shown, nullptr);
    EXPECT_STREQ(shown, "大韓民國의");
    EXPECT_EQ(hunmin_conversion_active(conv), 0);
    EXPECT_STREQ(hunmin_conversion_round(conv), "");
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), "") << "finish cancels the engine list";
    EXPECT_EQ(hunmin_conversion_finish(conv), nullptr) << "no round chosen: nothing to deliver";
    hunmin_conversion_free(conv);
}

TEST_F(SuggestTest, ConversionSelectConsumesTheBuffer) {
    hunmin_conversion *conv = hunmin_conversion_new(ctx_);
    ASSERT_NE(conv, nullptr);

    /* Row 0 is the whole buffer as Hangul: it consumes the buffer and ends. */
    ASSERT_GT(hunmin_conversion_begin(conv, "대한민국의"), 0);
    std::string all(hunmin_suggest_text(ctx_, 0));
    ASSERT_STREQ(all.c_str(), "대한민국의");
    EXPECT_EQ(hunmin_conversion_select(conv, all.c_str(), hunmin_suggest_consumed(ctx_, 0)), 0);
    EXPECT_EQ(hunmin_conversion_active(conv), 0);
    EXPECT_STREQ(hunmin_conversion_display(conv), "대한민국의");

    /* A remainder with no candidates ends the session with prefix + remainder. */
    ASSERT_GT(hunmin_conversion_begin(conv, "일반적으로"), 0);
    std::string general(hunmin_suggest_text(ctx_, 1));
    ASSERT_STREQ(general.c_str(), "一般的");
    EXPECT_EQ(hunmin_conversion_select(conv, general.c_str(), hunmin_suggest_consumed(ctx_, 1)), 0);
    EXPECT_STREQ(hunmin_conversion_display(conv), "一般的으로");

    /* Cancel undoes an active round and empties the list. */
    ASSERT_GT(hunmin_conversion_begin(conv, "대한민국의"), 0);
    std::string match(hunmin_suggest_text(ctx_, 1));
    ASSERT_GT(hunmin_conversion_select(conv, match.c_str(), hunmin_suggest_consumed(ctx_, 1)), 0);
    EXPECT_EQ(hunmin_conversion_active(conv), 1);
    hunmin_conversion_cancel(conv);
    EXPECT_EQ(hunmin_conversion_active(conv), 0);
    EXPECT_STREQ(hunmin_conversion_display(conv), "");
    EXPECT_STREQ(hunmin_conversion_round(conv), "");
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), "") << "cancel empties the list";

    /* A miss leaves an idle session; the never-null contract holds. */
    EXPECT_EQ(hunmin_conversion_begin(conv, "없는말xyz"), 0);
    EXPECT_STREQ(hunmin_conversion_round(conv), "");
    EXPECT_STREQ(hunmin_conversion_display(conv), "");
    EXPECT_EQ(hunmin_conversion_select(conv, "可", 3), -1) << "no round open";
    EXPECT_EQ(hunmin_conversion_begin(nullptr, "대한민국"), 0);
    EXPECT_EQ(hunmin_conversion_select(nullptr, "可", 3), -1);
    EXPECT_EQ(hunmin_conversion_active(nullptr), 0);
    EXPECT_STREQ(hunmin_conversion_display(nullptr), "");
    EXPECT_STREQ(hunmin_conversion_round(nullptr), "");
    EXPECT_EQ(hunmin_conversion_finish(nullptr), nullptr);
    hunmin_conversion_cancel(nullptr);
    hunmin_conversion_free(nullptr);
    EXPECT_EQ(hunmin_conversion_new(nullptr), nullptr);
    hunmin_conversion_free(conv);
}

/* --- reverse Hanja selection (FE22, #389) ---
 *
 * The expected readings are the shipped tables' own: 水 has one reading (수);
 * 樂 has four (낙/락/악/요, hanja.json order); 手 is ambiguous only through
 * krdict's `-수`/`수` affix pair, which must collapse to the one Hangul text
 * 수; 根本 is a multi-character word (krdict 근본). */

TEST_F(SuggestTest, ReverseOneReadingHanja) {
    int n = hunmin_suggest_reverse(ctx_, "水");
    ASSERT_EQ(n, 1) << "水 has one reading";
    expect(ctx_, 0, "hanja", "수", "물 수, 고를 수 | water, liquid, lotion, juice");
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 0), (int)strlen("水"));
}

TEST_F(SuggestTest, ReverseAmbiguousHanjaListsEveryReadingInTableOrder) {
    int n = hunmin_suggest_reverse(ctx_, "樂");
    ASSERT_EQ(n, 4) << "樂 has four readings in hanja.json";
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), "낙");
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 1), "락");
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 2), "악");
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 3), "요");
    EXPECT_STREQ(hunmin_suggest_kind(ctx_, 0), "hanja");
}

TEST_F(SuggestTest, ReverseAffixMarkerCollapsesToTheReading) {
    int n = hunmin_suggest_reverse(ctx_, "手");
    ASSERT_EQ(n, 1) << "krdict -수/수 collapse to one reading";
    EXPECT_STREQ(hunmin_suggest_text(ctx_, 0), "수");
    EXPECT_STREQ(hunmin_suggest_kind(ctx_, 0), "hanja") << "the hanja reading's gloss wins";
}

TEST_F(SuggestTest, ReverseWordComesFromKrdict) {
    int n = hunmin_suggest_reverse(ctx_, "根本");
    ASSERT_EQ(n, 1) << "根本 has one krdict reading";
    expect(ctx_, 0, "word", "근본", "어떤 것의 본질이나 바탕.");
    EXPECT_EQ(hunmin_suggest_consumed(ctx_, 0), (int)strlen("根本"));
}

TEST_F(SuggestTest, ReverseUnknownAndNullContract) {
    EXPECT_EQ(hunmin_suggest_reverse(ctx_, "없는한자"), 0) << "unknown string yields 0";
    EXPECT_EQ(hunmin_suggest_reverse(ctx_, ""), 0);
    EXPECT_EQ(hunmin_suggest_reverse(ctx_, nullptr), 0);
    EXPECT_EQ(hunmin_suggest_reverse(nullptr, "水"), 0);
    EXPECT_EQ(hunmin_suggest_reverse(ctx_, "水"), 1) << "list replaced after misses";
    EXPECT_EQ(hunmin_suggest_text(ctx_, 1)[0], 0) << "past-the-end is empty after reverse";
}

} // namespace
