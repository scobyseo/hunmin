/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier D2: what the adapter presents to the UI.
 *
 * D1 asserts commits (what reaches the client buffer). D2 asserts the other
 * half of the contract: the InputPanel preedit the addon publishes, read
 * back through the same accessors a UI addon would use. No pixels, no fcitx5
 * UI fake — 5.1.19 ships none that can be asserted against
 * (docs/TESTING.md D2; see the correction note there).
 *
 * Both preedit branches of HunminState::updateUI() are covered:
 *   - contexts WITHOUT CapabilityFlag::Preedit  -> inputPanel().preedit()
 *   - contexts WITH    CapabilityFlag::Preedit  -> inputPanel().clientPreedit()
 * testfrontend's IC carries no capability flags, so it exercises the first;
 * the second is forced here via setCapabilityFlags().
 */
#include "testdir.h"
#include "../src/config.h"
#ifdef HUNMIN_SUGGESTION_RECORD
#include <dlfcn.h>
extern "C" {
#include "../../common/suggestion/suggestion.h"
#include "../../common/suggestion/suggestion_ring.h"
#include "../../common/session/hunmin_session.h"
}
#include <unistd.h>
#endif
#include "harness_compat.h"
#include "testfrontend_public.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/testing.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <filesystem>
#include <system_error>

using namespace fcitx;

static Instance *g_instance;
#ifdef HUNMIN_SUGGESTION_RECORD
static int (*g_hook_alive)(void) = nullptr;
#endif

// Press a key without asserting acceptance — preedit tests care about the
// panel, and pass-through keys (space) legitimately return false.
#ifdef HUNMIN_SUGGESTION_RECORD
static bool latest_ring_record(hunmin_suggestion_record *out) {
    const char *state = getenv("XDG_STATE_HOME");
    if (!state) return false;
    const std::string hdir = std::string(state) + "/hunmin";
    uint8_t key[32], kid[8], slot[SUGGESTION_RING_SLOT_BYTES];
    if (suggestion_key_load(hdir.c_str(), key) != 0) return false;
    suggestion_key_id(key, kid);
    suggestion_ring_file rf;
    if (suggestion_ring_file_open(hdir.c_str(), 0, &rf) != 0) return false;
    bool got = false;
    uint64_t best = 0;
    for (int i = 0; i < SUGGESTION_RING_SLOTS; i++) {
        if (suggestion_ring_file_read_at(&rf, 256ull + (uint64_t)i * 1024ull,
                                         slot, sizeof slot) != 0)
            break;
        hunmin_suggestion_record_v2 rec;
        if (suggestion_ring_slot_decode_any(slot, i, kid, &rec) == 1 &&
            rec.v1.seq >= best) {
            best = rec.v1.seq;
            *out = rec.v1;
            got = true;
        }
    }
    suggestion_ring_file_close(&rf);
    return got;
}

static std::string latest_ring_lay() {
    hunmin_suggestion_record rec{};
    return latest_ring_record(&rec) ? std::string(rec.lay) : "";
}
#endif

static void tap(ICUUID uuid, const Key &key) {
    auto *tf = g_instance->addonManager().addon("testfrontend");
    FCITX_ASSERT(tf);
    tf->call<ITestFrontend::sendKeyEvent>(uuid, key, false);
}

// The server-side preedit: what the adapter sets when the context does NOT
// advertise CapabilityFlag::Preedit.
static const Text &panelOf(InputContext *ic) {
    FCITX_ASSERT(!ic->capabilityFlags().test(CapabilityFlag::Preedit));
    return ic->inputPanel().preedit();
}

// Same accessor, without the precondition -- used to prove the *other*
// branch is not also being written.
static const std::string &otherPanelOf(InputContext *ic) {
    static std::string s;
    s = ic->inputPanel().preedit().toString();
    return s;
}

static const Text &clientPanelOf(InputContext *ic) {
    FCITX_ASSERT(ic->capabilityFlags().test(CapabilityFlag::Preedit));
    return ic->inputPanel().clientPreedit();
}

/* Return the valueByPath prefix under which the layout picker option's description
 * lives, walking the dump to find it.
 *
 * Finding the prefix by walking rather than hardcoding one is the point: a
 * wrong prefix makes every count below zero, and zero rows still satisfies a
 * "<= 12" style check, so the test would pass while asserting nothing. */
static void walkDump(const fcitx::RawConfig &c, const std::string &path, std::string *hangulPrefix, std::string *latinPrefix) {
    for (auto name : c.subItems()) {
        auto sub = c.get(name);
        if (!sub) {
            continue;
        }
        const std::string here = path.empty() ? name : path + "/" + std::string(name);
        if (name == "HangulLayout" && hangulPrefix->empty()) {
            *hangulPrefix = here;
        }
        if (name == "LatinLayout" && latinPrefix->empty()) {
            *latinPrefix = here;
        }
        walkDump(*sub, here, hangulPrefix, latinPrefix);
    }
}

void scheduleEvent(Instance *instance) {
    hunmin_test::dispatcher(instance).schedule([instance]() {
        FCITX_ASSERT(instance->addonManager().addon("hunmin", true));
#ifdef HUNMIN_SUGGESTION_RECORD
        FCITX_ASSERT(g_hook_alive && g_hook_alive())
            << "suggestion hook session must be live while the addon is loaded";
#endif

        auto group = instance->inputMethodManager().currentGroup();
        group.inputMethodList().clear();
        group.inputMethodList().push_back(InputMethodGroupItem("keyboard-us"));
        group.inputMethodList().push_back(InputMethodGroupItem("hunmin").setLayout("sin3-p2"));
        group.setDefaultInputMethod("");
        instance->inputMethodManager().setGroup(group);

        auto *tf = instance->addonManager().addon("testfrontend");
        /* #498/FE26: the 2026-10-31 ruling makes Hangul_Hanja the fcitx5
         * default; these legacy cases exercise F9 as the documented test
         * scaffold, so select it explicitly here. The default value is pinned
         * in testhunmin.cpp's config-row test. */
        if (auto *hunmin = instance->addonManager().addon("hunmin")) {
            RawConfig f9;
            f9.setValueByPath("HanjaKey", "F9");
            hunmin->setConfig(f9);
        }
        auto uuid = tf->call<ITestFrontend::createInputContext>("d2app");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(uuid, Key("Control+space"), false));
        FCITX_ASSERT(instance->inputMethod(ic) == "hunmin");

        // NB: InputPanel::empty() also covers auxUp/auxDown, and fcitx5 fills
        // auxUp with the IM label ("한") from the label() in
        // inputmethod/hunmin.conf. So emptiness is asserted on the preedit
        // accessors, not on empty().

        // --- composing: each keystroke republishes the whole composition.
        // The panel shows the layer's display string, not the key that
        // produced it (issue #128: the adapter renders what the shared layer
        // hands it). Expectations are hunmin-sim --trace for sin3-p2 on
        // "k f k space", so tier A stays the authority (docs/TESTING.md).
        tap(uuid, Key("k"));
        FCITX_ASSERT(panelOf(ic).toString() == "\u3131");
        tap(uuid, Key("f"));
        FCITX_ASSERT(panelOf(ic).toString() == "\uac00");
        // The third key starts a new syllable. In AT_BOUNDARY commit mode --
        // fcitx5's policy since #74/#128, the same one TSF and Android use --
        // the finished syllable is still part of the word, so the display is
        // the word so far plus the syllable in flight. The text the client
        // receives at the boundary is unchanged; only the point it lands moved,
        // and the commit boundary is explicitly not part of the contract
        // (docs/DESIGN-FRONTEND.md Part A §1).
        tap(uuid, Key("k"));
        FCITX_ASSERT(panelOf(ic).toString() == "\uac00\u3131");

        // --- space flushes: the whole word goes out and the panel is cleared
        tf->call<ITestFrontend::pushCommitExpectation>("\uac00\u3131");
        tap(uuid, Key("space"));
        FCITX_ASSERT(panelOf(ic).toString().empty());

        // --- a rejected key must also clear the panel rather than leave a
        // stale composition visible after the client consumed it
        tap(uuid, Key("k"));
        FCITX_ASSERT(panelOf(ic).toString() == "\u3131");
        tap(uuid, Key("BackSpace"));
        FCITX_ASSERT(panelOf(ic).toString().empty());

        // --- the client-preedit branch: same content, different accessor
        ic->setCapabilityFlags(CapabilityFlags(CapabilityFlag::Preedit));
        tap(uuid, Key("k"));
        tap(uuid, Key("f"));
        FCITX_ASSERT(clientPanelOf(ic).toString() == "\uac00");
        FCITX_ASSERT(otherPanelOf(ic).empty()) << "must not populate both";
        tf->call<ITestFrontend::pushCommitExpectation>("\uac00");
        tap(uuid, Key("space"));
        FCITX_ASSERT(clientPanelOf(ic).toString().empty());

        // --- cursor is at the end of the preedit, which is what a UI needs
        // to place the caret
        ic->setCapabilityFlags(CapabilityFlags());
        tap(uuid, Key("k"));
        tap(uuid, Key("f"));
        const Text &t = panelOf(ic);
        FCITX_ASSERT(t.toString() == "\uac00");
        // cursor() is a byte offset; textLength() is the byte length.
        FCITX_ASSERT(t.cursor() == static_cast<int>(t.textLength())) << "cursor " << t.cursor() << " vs textLength " << t.textLength();
        tf->call<ITestFrontend::pushCommitExpectation>("가");
        tap(uuid, Key("space"));
        FCITX_ASSERT(panelOf(ic).toString().empty());

        // --- F9 opens the Hanja window for the current preedit (P3).
        // The whole reason the adapter consumes keys the engine declined: F9
        // is outside printable ASCII, so hunmin_ic_process() never sees it
        // (DESIGN-FRONTEND.md Part B A11).
        //
        // 푸 is chosen because it is in hanja/ and in neither krdict nor
        // idioms, so every candidate is a bare syllable: one Hanja each.
        // Since hanja/2 the comment carries the Unihan English gloss even when
        // the Korean gloss is empty (the adapter falls back to the kind label
        // only when *both* are empty), so U+4B0C's comment is its English
        // definition rather than "hanja".
        tap(uuid, Key("p"));
        tap(uuid, Key("o"));
        FCITX_ASSERT(panelOf(ic).toString() == "\ud478");

        bool accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        FCITX_ASSERT(accepted) << "F9 with a candidate preedit must be consumed";

        auto list = ic->inputPanel().candidateList();
        FCITX_ASSERT(list) << "F9 produced no candidate list";
        FCITX_ASSERT(list->size() > 0) << "candidate list is empty for the syllable";
        /* The gloss assertion follows the branch the build took (issue #322):
         * 5.1.9+ carries it per candidate (CandidateWord::setComment, which
         * classicui draws beside each row); below 5.1.9 the adapter publishes
         * the CURSOR'S gloss through auxDown instead -- same highlighted-gloss
         * UX as IBus FE16 option A (issue #319). The expected string is the
         * same on both branches: U+4B0C's Unihan definition, from hanja.json. */
        const std::string pushedGloss = "the wind blows, blown by the wind";
        // FE21: candidate 0 is the round's buffer as Hangul; the match comes
        // next. 푸 has exactly one candidate in hanja.json, U+4B0C, and no
        // frequency data -- asserted from the file rather than remembered.
        FCITX_ASSERT(list->size() == 2) << list->size();
        FCITX_ASSERT(list->candidate(0).text().toString() == "\ud478")
            << "candidate 0 is the round's buffer, not '" << list->candidate(0).text().toString() << "'";
        FCITX_ASSERT(list->candidate(1).text().toString() == "\u4b0c") << list->candidate(1).text().toString();
#ifdef HUNMIN_FCITX_CANDIDATE_COMMENT
        FCITX_ASSERT(list->candidate(1).comment().toString() == pushedGloss)
            << "gloss is '" << list->candidate(1).comment().toString() << "'";
        // The comment branch must NOT also write auxDown: one gloss, one home.
        FCITX_ASSERT(ic->inputPanel().auxDown().empty()) << "comment branch wrote auxDown too";
#else
        // auxDown carries the CURSOR'S gloss; candidate 0 is the Hangul entry,
        // so step onto the match before reading the slot.
        tap(uuid, Key("Down"));
        FCITX_ASSERT(ic->inputPanel().auxDown().toString() == pushedGloss)
            << "auxDown gloss is '" << ic->inputPanel().auxDown().toString() << "'";
#endif

        // Choosing a candidate commits the Hanja in place of the preedit it
        // came from. DisplayOnlyCandidateWord would silently drop it.
        // 푸's only candidate is U+4B0C, per hanja.json.
        tf->call<ITestFrontend::pushCommitExpectation>("\u4b0c");
        list->candidate(1).select(ic);
        FCITX_ASSERT(!ic->inputPanel().candidateList()) << "choosing did not close the window";
#ifndef HUNMIN_FCITX_CANDIDATE_COMMENT
        FCITX_ASSERT(ic->inputPanel().auxDown().empty()) << "choosing left a stale gloss in auxDown";
#endif
        FCITX_ASSERT(panelOf(ic).toString().empty()) << "choosing left the source Hangul in the preedit";

        // Re-open and close with F9 instead, which must not disturb anything.
        tap(uuid, Key("p"));
        tap(uuid, Key("o"));
        FCITX_ASSERT(panelOf(ic).toString() == "\ud478");
        accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        // First F9 re-opens, second closes: neither disturbs the preedit.
        FCITX_ASSERT(accepted);
        FCITX_ASSERT(ic->inputPanel().candidateList()) << "the second F9 did not re-open the window";
        accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        FCITX_ASSERT(accepted);
        FCITX_ASSERT(!ic->inputPanel().candidateList()) << "F9 did not close the candidate window";
        FCITX_ASSERT(panelOf(ic).toString() == "\ud478") << "closing the window disturbed the preedit";

        // ... and the pass-through case: a lone initial has no entry, so F9 is
        // not ours to consume and must reach the client.
        // 푸 is two jamo, so backspace peels them off one at a time.
        tap(uuid, Key("BackSpace"));
        FCITX_ASSERT(panelOf(ic).toString() == "\u314d");
        tap(uuid, Key("BackSpace"));
        FCITX_ASSERT(panelOf(ic).toString().empty());
        tap(uuid, Key("k"));
        FCITX_ASSERT(panelOf(ic).toString() == "\u3131");
        accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        FCITX_ASSERT(!accepted) << "F9 with no candidates must reach the client";

        // ... and with no composition at all. Distinct from the case above:
        // there the preedit holds a syllable that simply has no entry, here
        // it is empty, and neither may swallow F9.
        accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        FCITX_ASSERT(!accepted) << "F9 with an empty preedit must reach the client";
        FCITX_ASSERT(!ic->inputPanel().candidateList()) << "a pass-through F9 must not open a window";

#ifndef HUNMIN_FCITX_CANDIDATE_COMMENT
        /* --- auxDown branch only: the gloss TRACKS THE CURSOR. 푸 above has
         * one candidate, so Down cannot move; 가 has many Hanja, so it can.
         * The expectations are relational, not a second copy of hanja.json:
         * the slot holds a non-empty gloss at the cursor's start, a DIFFERENT
         * non-empty gloss after Down (the adapter falls back to the kind
         * label when both glosses are empty, so no candidate's slot is
         * empty), and the first gloss again after Up. Closing clears it. */
        tap(uuid, Key("BackSpace")); // peel the lone ㄱ left by the pass-through case
        tap(uuid, Key("k"));
        tap(uuid, Key("f"));
        FCITX_ASSERT(panelOf(ic).toString() == "\uac00");
        accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        FCITX_ASSERT(accepted);
        list = ic->inputPanel().candidateList();
        FCITX_ASSERT(list && list->size() > 1) << "가 must suggestion more than one candidate for the cursor test";
        const std::string gloss0 = ic->inputPanel().auxDown().toString();
        FCITX_ASSERT(!gloss0.empty()) << "auxDown is empty with the cursor on candidate 0";
        tap(uuid, Key("Down"));
        const std::string gloss1 = ic->inputPanel().auxDown().toString();
        FCITX_ASSERT(!gloss1.empty()) << "auxDown went empty after Down";
        FCITX_ASSERT(gloss1 != gloss0) << "auxDown did not follow the cursor: still '" << gloss0 << "'";
        tap(uuid, Key("Up"));
        FCITX_ASSERT(ic->inputPanel().auxDown().toString() == gloss0) << "Up did not restore candidate 0's gloss";
        accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, Key(FcitxKey_F9), false);
        FCITX_ASSERT(accepted);
        FCITX_ASSERT(!ic->inputPanel().candidateList());
        FCITX_ASSERT(ic->inputPanel().auxDown().empty()) << "closing the window left a stale gloss in auxDown";
        tap(uuid, Key("BackSpace"));
        tap(uuid, Key("BackSpace"));
        FCITX_ASSERT(panelOf(ic).toString().empty());
#endif

        /* Known gap: openCandidates() also early-returns on an *empty*
         * preedit, before it ever calls hunmin_suggest_count(). Dropping that
         * guard still lets the empty string resolve to zero candidates, so
         * both paths pass this test and the mutation survives. The guard is
         * kept because relying on the lookup to reject "" is an accident of
         * the API rather than a stated contract -- but it is not verified
         * behaviour, and this is where to look if that ever changes. */

        tap(uuid, Key("BackSpace"));
        FCITX_ASSERT(panelOf(ic).toString().empty());

        // --- the layout picker suggestions every layout, as a combobox.
        //
        // This asserts on the description dump configtool actually receives
        // (Option::dumpDescription -> Enum/n rows), not on the fact that the
        // annotation type was chosen. An EnumAnnotation whose list was never
        // filled still renders as a combobox -- an empty one -- so asserting
        // the widget type proves nothing; asserting the rows do.
        {
            auto *hunmin = instance->addonManager().addon("hunmin");
            FCITX_ASSERT(hunmin);
            auto *engine = dynamic_cast<InputMethodEngine *>(hunmin);
            FCITX_ASSERT(engine);
            fcitx::RawConfig desc;
            engine->getConfig()->dumpDescription(desc);

            // The dump is nested -- each config under its typeName(), each option under
            // its own path -- and the two are joined with '$' while the
            // separator inside a path is '/' (configuration.cpp:33-51,
            // rawconfig.cpp:66-73). Walking to find the prefix beats asserting
            // against a guessed one: a wrong prefix yields zero rows, and zero
            // rows still satisfies every count below, so the test would pass
            // while asserting nothing.
            std::string hangulBase, latinBase;
            walkDump(desc, "", &hangulBase, &latinBase);
            FCITX_ASSERT(!hangulBase.empty() || !latinBase.empty()) << "no HangulLayout or LatinLayout option in the description dump";

            // The VALUE, not just the key. `valueByPath` returns a pointer for
            // any existing key, so asserting presence passed with IsEnum set to
            // "False" -- measured, by planting exactly that. configtool branches
            // on the value (optionwidget.cpp:546), so only "True" gives the
            // combobox.
            const std::string *isEnum = desc.valueByPath(hangulBase.empty() ? latinBase + "/IsEnum" : hangulBase + "/IsEnum");
            FCITX_ASSERT(isEnum && *isEnum == "True") << "Layout IsEnum is " << (isEnum ? *isEnum : std::string("(absent)"))
                                                      << ", so configtool renders a text field and the user has to "
                                                         "type the id";

            // Every layout the addon suggestions must be one the data ships, and
            // every layout the data ships that this build can open must be
            // suggested. Both counts are taken from the data directory on disk
            // rather than a hardcoded 12, so adding a layout file cannot leave
            // this passing on a stale number.
            //
            // Checked against the data rather than through the core API: this
            // binary dlopen()s the addon and does not link libhunmin (see the
            // target_link_libraries line -- I10 is about exactly this), so
            // hunmin_ctx_* is not available here. Reading the files is also the
            // stronger check: it catches a row whose id is real but whose file
            // is gone.
            int shipped = 0;
            {
                std::error_code ec;
                for (auto it = std::filesystem::directory_iterator(std::string(TESTING_SOURCE_DIR) + "/libhunmin/data/layouts", ec);
                     !ec && it != std::filesystem::directory_iterator(); ++it) {
                    // meta.json is FE14's provenance record, not a layout.
                    if (it->path().extension() == ".json" &&
                        it->path().filename() != "meta.json") {
                        shipped++;
                    }
                }
                FCITX_ASSERT(!ec) << "cannot read the layouts directory: " << ec;
            }
            FCITX_ASSERT(shipped > 0) << "no layout files found";

            int rows = 0;
            for (const std::string *b : {hangulBase.empty() ? nullptr : &hangulBase, latinBase.empty() ? nullptr : &latinBase}) {
                if (!b)
                    continue;
                for (int i = 0;; i++) {
                    if (!desc.valueByPath(*b + "/Enum/" + std::to_string(i))) {
                        break;
                    }
                    rows++;
                }
            }
            // Equality, not ">=": the picker must suggestion exactly the layouts the
            // data ships. A row the core cannot open is a row that fails at
            // keystroke time, and a missing one is a layout the user cannot
            // pick.
            FCITX_ASSERT(rows == shipped) << "picker suggestions " << rows << " layouts, data ships " << shipped;

            // Known gap, recorded rather than papered over: dropping
            // refreshLayoutList() from reloadConfig() survives this test.
            // reloadConfig() is an addon virtual that only fcitx5 itself calls,
            // over D-Bus, when the config is reloaded -- a testfrontend instance
            // never does that, so the refresh-on-reload behaviour is not covered
            // here. It is not observable from this tier at all; D3 with a real
            // configtool would be the place, and D3 does not run one. If a
            // layout is ever added while fcitx5 is running, that is the gap
            // that would let the picker go stale.
            //
            // And every id suggested has a file behind it -- a stale row would
            // otherwise survive the count.
            for (const std::string *b : {hangulBase.empty() ? nullptr : &hangulBase, latinBase.empty() ? nullptr : &latinBase}) {
                if (!b)
                    continue;
                for (int i = 0;; i++) {
                    const std::string *id = desc.valueByPath(*b + "/Enum/" + std::to_string(i));
                    if (!id)
                        break;
                    const std::string file = std::string(TESTING_SOURCE_DIR) + "/libhunmin/data/layouts/" + *id + ".json";
                    std::error_code ec;
                    FCITX_ASSERT(std::filesystem::exists(file, ec)) << "picker suggestions '" << *id << "', which has no data file";
                }
            }
        }

        // --- Keyboard selection in the open candidate window (2026-10-11).
        //
        // Last in the flow, in its own input context: creating one switches the
        // active IM, which flushes whatever the context above left composing,
        // and nothing before this point may depend on that.
        //
        // The window is vertical and walked with the arrow keys, so a Hanja can
        // be picked without the mouse. fcitx5 does none of this itself -- a
        // CursorMovableCandidateList only exposes prevCandidate()/nextCandidate()
        // and calling them is the input method's job -- and before this block an
        // arrow key fell through to the printable-ASCII branch and reached the
        // engine as a character.
        //
        // kfs composes 간 in sin3-p2, the group's layout. The engine returns 67
        // candidates for it -- krdict word senses lead, then the syllable's Hanja
        // -- in the order 刊 肝 間 間 干 ..., read out of the engine rather than
        // out of hanja.json, whose own order differs.
        auto kbUuid = tf->call<ITestFrontend::createInputContext>("kbapp");
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key("Control+space"), false));
        auto *kic = instance->inputContextManager().findByUUID(kbUuid);
        FCITX_ASSERT(kic) << "no input context for the keyboard test";
        FCITX_ASSERT(instance->inputMethod(kic) == "hunmin");
        tap(kbUuid, Key("k"));
        tap(kbUuid, Key("f"));
        tap(kbUuid, Key("s"));
        FCITX_ASSERT(panelOf(kic).toString() == "\uac04");
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key(FcitxKey_F9), false)) << "F9 on 간 must open the window";
        auto hanList = kic->inputPanel().candidateList();
        FCITX_ASSERT(hanList) << "no window for 간";
        FCITX_ASSERT(hanList->layoutHint() == CandidateLayoutHint::Vertical)
            << "the candidate window must be vertical, not " << static_cast<int>(hanList->layoutHint());
        // FE21: candidate 0 is the round's buffer as Hangul, so the first
        // dictionary match is index 1.
        FCITX_ASSERT(hanList->candidate(0).text().toString() == "\uac04")
            << "candidate 0 is the round's buffer, not '" << hanList->candidate(0).text().toString() << "'";
        FCITX_ASSERT(hanList->candidate(1).text().toString() == "\u520a")
            << "first match is '" << hanList->candidate(1).text().toString() << "', expected 刊";

        /* THE PAGE SIZE MUST NOT EXCEED FCITX5'S LABEL CEILING (issue #45).
         *
         * Before the cap, this same window asked fcitx5 to draw all 67
         * candidates at once and fcitx5 ABORTED: classicui reads one label per
         * candidate on the page
         * (fcitx5-5.1.19 src/ui/classic/inputwindow.cpp:392-405) and
         * CommonCandidateList::label() throws past the label vector, which
         * fillLabels() pads only to `regularLabelSize = 10`
         * (src/lib/fcitx/candidatelist.cpp:28-41, 556-565). Nothing catches
         * it. Measured threshold: 10 candidates survive, 11 abort, 67 abort,
         * and 67 candidates at the default page size of 5 do not.
         *
         * WHY THIS TIER AND NOT A NEW ONE: testfrontend loads no UI addon, so
         * this process never calls label() and would NOT crash even without the
         * cap -- it goes green either way. What it CAN assert is the tree fact
         * that keeps the crash out of the tier that can crash: the page size.
         * Dropping the cap makes this line red (67 > 10) even though the
         * process survives. The end-to-end abort is settled by
         * tools/repro-f9-candidates.sh, which is a full fcitx5 with classicui
         * under Xvfb -- no ctest tier is that. See
         * wiki/raw/measurements/2026-10-13-f9-candidate-window-abort.md.
         */
        {
            auto *common = dynamic_cast<CommonCandidateList *>(hanList.get());
            FCITX_ASSERT(common) << "the F9 window must be a CommonCandidateList, not " << (hanList ? "something else" : "null");
            FCITX_ASSERT(common->pageSize() <= 10) << "page size is " << common->pageSize() << ", above fcitx5's "
                                                   << "label ceiling of 10; classicui will call label(10) and "
                                                   << "fcitx5 will abort";
            // Exact, so the cap cannot silently shrink a list that already
            // fits: the page is the whole list when it fits, the ceiling when
            // it does not. 간's 68 -> 10, and 푸's 2 -> 2.
            FCITX_ASSERT(common->pageSize() == std::min(common->totalSize(), 10))
                << "page size " << common->pageSize() << " for a list of " << common->totalSize();
        }

        // Down moves the cursor, and the key is ours -- an arrow key that
        // reached the engine would type a character. Candidate 0 is the
        // buffer (간), 1 is 刊, so 肝 is two steps down.
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key(FcitxKey_Down), false)) << "Down must be consumed by the candidate window";
        FCITX_ASSERT(hanList->cursorIndex() == 1) << "Down did not move the cursor (index " << hanList->cursorIndex() << ", size=" << hanList->size()
                                                  << ")";
        FCITX_ASSERT(hanList->candidate(hanList->cursorIndex()).text().toString() == "\u520a") << "cursor is not on 刊";
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key(FcitxKey_Down), false)) << "the second Down must be consumed too";
        FCITX_ASSERT(hanList->cursorIndex() == 2) << "the second Down did not move the cursor";
        FCITX_ASSERT(hanList->candidate(hanList->cursorIndex()).text().toString() == "\u809d") << "cursor is not on 肝";

        // Return commits the candidate under the cursor and closes the window,
        // and the source Hangul must not survive it.
        tf->call<ITestFrontend::pushCommitExpectation>("\u809d");
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key(FcitxKey_Return), false)) << "Return must be consumed by the candidate window";
        FCITX_ASSERT(!kic->inputPanel().candidateList()) << "choosing with Return did not close the window";
        FCITX_ASSERT(panelOf(kic).toString().empty()) << "choosing with Return left the source Hangul in the preedit";

        // Escape closes without committing anything, and leaves the composition
        // exactly as it was -- which is what a cancel means.
        tap(kbUuid, Key("k"));
        tap(kbUuid, Key("f"));
        tap(kbUuid, Key("s"));
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key(FcitxKey_F9), false));
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(kbUuid, Key(FcitxKey_Escape), false)) << "Escape must close the candidate window";
        FCITX_ASSERT(!kic->inputPanel().candidateList()) << "Escape did not close the window";
        FCITX_ASSERT(panelOf(kic).toString() == "\uac04") << "Escape must leave the composition alone";

        // deactivate() here flushes what is still composing, so 간 lands as a
        // commit. Stated rather than absorbed: it is the IME handing the text
        // back on focus loss, which is the correct behaviour. Reactivate for
        // the hint contexts below without leaving an expectation pending.
        tf->call<ITestFrontend::pushCommitExpectation>("\uac04");
        instance->deactivate();
        instance->activate();

        // --- FE21 partial conversion (issue #303): a selection converts
        // exactly its span, the remainder keeps composing, the window
        // re-opens on it, and the Hanja key undoes every round.
        //
        // 대한민국의 -> 大韓民國 (consumed 12 bytes) leaves 의 composing, and
        // 의 has candidates of its own, so the re-open round is observable.
        // The keys come from tools/jamo-keytable.py, not from a hand map.
        auto convUuid = tf->call<ITestFrontend::createInputContext>("convapp");
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key("Control+space"), false));
        auto *cic = instance->inputContextManager().findByUUID(convUuid);
        FCITX_ASSERT(cic) << "no input context for the conversion test";
        FCITX_ASSERT(instance->inputMethod(cic) == "hunmin");
        for (const char *k : {"u", "e", "m", "f", "s", "i", "d", "s", "k", "b", "c", "j", "i", "d"}) {
            tap(convUuid, Key(k));
        }
        FCITX_ASSERT(panelOf(cic).toString() == "\ub300\ud55c\ubbfc\uad6d\uc758")
            << "setup did not compose: '" << panelOf(cic).toString() << "'";
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_F9), false));
        auto convList = cic->inputPanel().candidateList();
        FCITX_ASSERT(convList) << "F9 on 대한민국의 must open the window";
        FCITX_ASSERT(convList->size() >= 2) << "no prefix candidate for 대한민국의";
        FCITX_ASSERT(convList->candidate(0).text().toString() == "\ub300\ud55c\ubbfc\uad6d\uc758")
            << "candidate 0 is '" << convList->candidate(0).text().toString() << "'";
        FCITX_ASSERT(convList->candidate(1).text().toString() == "\u5927\u97d3\u6c11\u570b")
            << "longest match is '" << convList->candidate(1).text().toString() << "'";

        // Left/Right step the match length, shorter/longer (TRACK-partial-match-hanja-2).
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_Left), false));
        convList = cic->inputPanel().candidateList();
        FCITX_ASSERT(convList && convList->candidate(1).text().toString() != "\u5927\u97d3\u6c11\u570b")
            << "Left did not step to a shorter match";
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_Right), false));
        convList = cic->inputPanel().candidateList();
        FCITX_ASSERT(convList && convList->candidate(1).text().toString() == "\u5927\u97d3\u6c11\u570b")
            << "Right did not step back to the longest match";

        // Choose the match: the converted span lands, the remainder keeps
        // composing, and the window re-opens on it.
        convList->candidate(1).select(cic);
        FCITX_ASSERT(panelOf(cic).toString() == "\u5927\u97d3\u6c11\u570b\uc758")
            << "the remainder must keep composing, got '" << panelOf(cic).toString() << "'";
        convList = cic->inputPanel().candidateList();
        FCITX_ASSERT(convList) << "the window did not re-open on the remainder";
        FCITX_ASSERT(convList->candidate(0).text().toString() == "\uc758")
            << "the re-opened round is '" << convList->candidate(0).text().toString() << "'";

        // The Hanja key during a conversion cancels it in one gesture: every
        // round chosen is undone and the original Hangul buffer is back.
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_F9), false));
        FCITX_ASSERT(!cic->inputPanel().candidateList()) << "cancel left the window open";
        FCITX_ASSERT(panelOf(cic).toString() == "\ub300\ud55c\ubbfc\uad6d\uc758")
            << "cancel did not restore the buffer, got '" << panelOf(cic).toString() << "'";

        // Choose again and end with Escape: what is shown is kept, delivered
        // as one commit rather than round by round.
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_F9), false));
        convList = cic->inputPanel().candidateList();
        FCITX_ASSERT(convList) << "the second F9 did not re-open";
        convList->candidate(1).select(cic);
        FCITX_ASSERT(panelOf(cic).toString() == "\u5927\u97d3\u6c11\u570b\uc758");
        tf->call<ITestFrontend::pushCommitExpectation>("\u5927\u97d3\u6c11\u570b\uc758");
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_Escape), false));
        FCITX_ASSERT(!cic->inputPanel().candidateList()) << "Escape left the window open";
        FCITX_ASSERT(panelOf(cic).toString().empty()) << "Escape left the composition behind";

        // A remainder with no candidates ends the conversion: the shown text
        // (converted prefix + Hangul remainder) is committed and the window
        // closes. 일반적으로 -> 一般的 leaves 으로, which has no table entry.
        for (const char *k : {"j", "d", "w", ";", "f", "s", "l", "r", "c", "j", "g", "y", "v"}) {
            tap(convUuid, Key(k));
        }
        FCITX_ASSERT(panelOf(cic).toString() == "\uc77c\ubc18\uc801\uc73c\ub85c")
            << "setup did not compose: '" << panelOf(cic).toString() << "'";
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(convUuid, Key(FcitxKey_F9), false));
        convList = cic->inputPanel().candidateList();
        FCITX_ASSERT(convList && convList->size() >= 2);
        FCITX_ASSERT(convList->candidate(1).text().toString() == "\u4e00\u822c\u7684")
            << "longest match is '" << convList->candidate(1).text().toString() << "'";
        tf->call<ITestFrontend::pushCommitExpectation>("\u4e00\u822c\u7684\uc73c\ub85c");
        convList->candidate(1).select(cic);
        FCITX_ASSERT(!cic->inputPanel().candidateList())
            << "the window stayed open with no candidates for the remainder";
        FCITX_ASSERT(panelOf(cic).toString().empty()) << "the finished conversion left a preedit";
        // --- FE22 reverse Hanja selection: with no composition, F9 suggestions the
        // Hangul readings of the surrounding selection only where the client
        // advertises SurroundingText, and choosing one replaces the selection.
        // 水 -> 수; without the capability the same F9 stays the client's key.
        {
            auto revUuid = tf->call<ITestFrontend::createInputContext>("revapp");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(revUuid, Key("Control+space"), false));
            auto *ric = instance->inputContextManager().findByUUID(revUuid);
            FCITX_ASSERT(ric) << "no input context for the reverse selection test";
            FCITX_ASSERT(instance->inputMethod(ric) == "hunmin");

            // ab水cd: select only 水 (character offsets 2..3).
            const std::string surrounding = std::string("ab\xe6\xb0\xb4") + "cd";
            ric->setCapabilityFlags(CapabilityFlags(CapabilityFlag::SurroundingText));
            ric->surroundingText().setText(surrounding, 3, 2);
            FCITX_ASSERT(ric->surroundingText().selectedText() == "\xe6\xb0\xb4");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(revUuid, Key(FcitxKey_F9), false))
                << "F9 on a selected Hanja must open the reading list";
            auto revList = ric->inputPanel().candidateList();
            FCITX_ASSERT(revList) << "selected Hanja produced no candidate list";
            FCITX_ASSERT(revList->size() == 1) << revList->size();
            FCITX_ASSERT(revList->candidate(0).text().toString() == "\xec\x88\x98")
                << revList->candidate(0).text().toString();
            tf->call<ITestFrontend::pushCommitExpectation>("\xec\x88\x98");
            revList->candidate(0).select(ric);
            FCITX_ASSERT(!ric->inputPanel().candidateList()) << "choosing did not close the reading list";
            FCITX_ASSERT(ric->surroundingText().selectedText().empty())
                << "the selected Hanja was not deleted from the client cache";
            FCITX_ASSERT(ric->surroundingText().text() == "abcd")
                << "surrounding text after delete is '" << ric->surroundingText().text() << "'";

            // Without SurroundingText the same selection is unreadable: F9
            // reaches the client and opens nothing.
            ric->setCapabilityFlags(CapabilityFlags());
            ric->surroundingText().setText(surrounding, 3, 2);
            FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(revUuid, Key(FcitxKey_F9), false))
                << "F9 without the SurroundingText capability must pass through";
            FCITX_ASSERT(!ric->inputPanel().candidateList());
        }

        // --- editor hints (issue #343): a sensitive field gets raw keys.
        // New context, after the explicit deactivate/activate above consumed
        // the candidate flow's commit expectation. The composition is built
        // first, then the client reports Sensitive -- the half of fcitx5's
        // PasswordOrSensitive composite that fcitx5 still delivers to the IM
        // (setting Password after focus deactivates the IM outright on 5.1.19;
        // measured here and recorded in docs/DESIGN-LINUX-INPUT-HINTS.md).
        // Both halves of the contract are asserted: the word in flight is
        // dropped SILENTLY (no commit expectation) and the next key is the
        // client's.
        auto hintUuid = tf->call<ITestFrontend::createInputContext>("hintedapp");
        FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(hintUuid, Key("Control+space"), false));
        auto *hic = instance->inputContextManager().findByUUID(hintUuid);
        FCITX_ASSERT(hic) << "no input context for the hint test";
        FCITX_ASSERT(instance->inputMethod(hic) == "hunmin");
        tap(hintUuid, Key("k"));
        FCITX_ASSERT(panelOf(hic).toString() == "\u3131") << "setup did not compose";
        hic->setCapabilityFlags(CapabilityFlags(CapabilityFlag::Sensitive));
        FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(hintUuid, Key("f"), false))
            << "a sensitive field must receive the key itself";
#ifdef HUNMIN_SUGGESTION_RECORD
        {
            /* FE25: typing in the secure field creates no key/ring/state. */
            const char *state = getenv("XDG_STATE_HOME");
            FCITX_ASSERT(state) << "suggestion test state dir missing";
            std::string hdir = std::string(state) + "/hunmin";
            FCITX_ASSERT(access((hdir + "/suggestion-key").c_str(), F_OK) != 0)
                << "secure field created a suggestion key";
            FCITX_ASSERT(access((hdir + "/suggestion-ring").c_str(), F_OK) != 0)
                << "secure field created a suggestion ring";
            FCITX_ASSERT(access((hdir + "/suggestion-state-a").c_str(), F_OK) != 0)
                << "secure field created a suggestion state";
            FCITX_ASSERT(access((hdir + "/suggestion-state-b").c_str(), F_OK) != 0)
                << "secure field created a suggestion state";
        }
#endif
        FCITX_ASSERT(panelOf(hic).toString().empty()) << "the composing word reached the sensitive field";
        FCITX_ASSERT(!hic->inputPanel().candidateList()) << "the old candidate window survived the purge";

        // Clearing the hint restores the ordinary path; no commit was ever
        // expected from the purge above.
        hic->setCapabilityFlags(CapabilityFlags());
        tap(hintUuid, Key("k"));
        FCITX_ASSERT(panelOf(hic).toString() == "\u3131");
        tap(hintUuid, Key("BackSpace"));
        FCITX_ASSERT(panelOf(hic).toString().empty());

        // Password's own bit, set before focus as a real client does. Whether
        // fcitx5 answers this by deactivating the IM or by delivering the key
        // to our bypass, the observable contract is the same: no composition,
        // no commit, the key belongs to the field.
        auto pwUuid = tf->call<ITestFrontend::createInputContext>("passwordapp");
        auto *pic = instance->inputContextManager().findByUUID(pwUuid);
        FCITX_ASSERT(pic) << "no input context for the password test";
        pic->setCapabilityFlags(CapabilityFlags(CapabilityFlag::PasswordOrSensitive));
        tf->call<ITestFrontend::sendKeyEvent>(pwUuid, Key("Control+space"), false);
        FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(pwUuid, Key("k"), false))
            << "a password field must receive the key itself";
        FCITX_ASSERT(otherPanelOf(pic).empty()) << "a password field composed text";

        // --- #515: a declined clean-empty BackSpace after a space boundary
        // must not call commitString again. TestFrontend asserts on every
        // commitString and its expectation queue is empty after the space, so
        // a stale re-delivery aborts here.
        {
            auto bsUuid = tf->call<ITestFrontend::createInputContext>("bs515app");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(bsUuid, Key("Control+space"), false));
            auto *bsIc = instance->inputContextManager().findByUUID(bsUuid);
            FCITX_ASSERT(bsIc);
            FCITX_ASSERT(instance->inputMethod(bsIc) == "hunmin");
            tap(bsUuid, Key("k"));
            tap(bsUuid, Key("f"));
            FCITX_ASSERT(panelOf(bsIc).toString() == "\uac00");
            tf->call<ITestFrontend::pushCommitExpectation>("\uac00");
            tap(bsUuid, Key("space"));
            FCITX_ASSERT(panelOf(bsIc).toString().empty());
            FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(bsUuid, Key("BackSpace"), false))
                << "declined clean-empty BackSpace belongs to the client";
            FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(bsUuid, Key("BackSpace"), false))
                << "repeated declined BackSpace belongs to the client";
            FCITX_ASSERT(panelOf(bsIc).toString().empty());
        }

        // --- FE24 candidate model on the one existing candidate surface (#462).
        {
            auto *hunmin = instance->addonManager().addon("hunmin");
            FCITX_ASSERT(hunmin);
            auto cgroup = instance->inputMethodManager().currentGroup();
            cgroup.inputMethodList().clear();
            cgroup.inputMethodList().push_back(InputMethodGroupItem("keyboard-us"));
            cgroup.inputMethodList().push_back(InputMethodGroupItem("hunmin").setLayout("sin3-p2-basic"));
            cgroup.setDefaultInputMethod("");
            instance->inputMethodManager().setGroup(cgroup);
            auto setCfg = [&](bool enabled, int maxRows) {
                RawConfig raw;
                /* Deliberately differs from the profile's sin3-p2-basic: the
                 * layer and FE25 `lay` must follow the per-item profile layout,
                 * not this global fallback. */
                raw.setValueByPath("HangulLayout", "sin3-p2");
                raw.setValueByPath("LatinLayout", "us-qwerty");
                raw.setValueByPath("CommitBehavior", "word");
                raw.setValueByPath("CandidateEnabled", enabled ? "True" : "False");
                raw.setValueByPath("CandidateMax", std::to_string(maxRows).c_str());
                raw.setValueByPath("CandidateMinMarginMilli", "0");
                raw.setValueByPath("SuggestionRecord", "True");
                raw.setValueByPath("SuggestionReset", "False");
                hunmin->setConfig(raw);
            };
            setCfg(true, 2);
            auto candUuid = tf->call<ITestFrontend::createInputContext>("candapp");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key("Control+space"), false));
            auto *cic = instance->inputContextManager().findByUUID(candUuid);
            FCITX_ASSERT(cic);
            FCITX_ASSERT(instance->inputMethod(cic) == "hunmin");
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            auto clist = cic->inputPanel().candidateList();
            FCITX_ASSERT(clist) << "FE24 candidate list did not open";
            FCITX_ASSERT(clist->size() == 2) << "CandidateMax=2 list size " << clist->size();
#ifdef HUNMIN_SUGGESTION_RECORD
            FCITX_ASSERT(latest_ring_lay() == "sin3-p2-basic")
                << "FE25 lay followed the global fallback: " << latest_ring_lay();
#endif
            FCITX_ASSERT(clist->candidate(0).text().toString() == "\uac00\ub098")
                << "shown mapping hides exact typed 가; row0 is " << clist->candidate(0).text().toString();
#ifdef HUNMIN_FCITX_CANDIDATE_COMMENT
            {
                const std::string comment =
                    clist->candidate(0).comment().toString();
                FCITX_ASSERT(!comment.empty())
                    << "two shown rows should carry relative confidence";
                FCITX_ASSERT(comment.back() == '%') << "comment " << comment;
            }
#endif
            FCITX_ASSERT(clist->layoutHint() == CandidateLayoutHint::Vertical);
#ifndef HUNMIN_FCITX_CANDIDATE_COMMENT
            FCITX_ASSERT(cic->inputPanel().auxDown().empty()) << "FE24 left a Hanja gloss in auxDown";
#endif
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_Down), false));
            FCITX_ASSERT(clist->cursorIndex() == 1) << "Down cursor " << clist->cursorIndex();
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_Up), false));
            FCITX_ASSERT(clist->cursorIndex() == 0);
            FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_Left), false))
                << "FE24 Left must decline to the client";
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            FCITX_ASSERT(panelOf(cic).toString() == "\uac00");
            tap(candUuid, Key("BackSpace"));
            tap(candUuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(cic).toString().empty());
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_Escape), false));
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            FCITX_ASSERT(panelOf(cic).toString() == "\uac00");
            tap(candUuid, Key("BackSpace"));
            tap(candUuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(cic).toString().empty());
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            FCITX_ASSERT(cic->inputPanel().candidateList());
#ifdef HUNMIN_SUGGESTION_RECORD
            {
                const char *stateDir = getenv("XDG_STATE_HOME");
                FCITX_ASSERT(stateDir);
                std::string hdir = std::string(stateDir) + "/hunmin";
                FCITX_ASSERT(access((hdir + "/suggestion-key").c_str(), F_OK) == 0)
                    << "FE24 suggestion did not create the suggestion key";
                FCITX_ASSERT(access((hdir + "/suggestion-ring").c_str(), F_OK) == 0)
                    << "FE24 suggestion did not create the suggestion ring";
            }
#endif
            tf->call<ITestFrontend::pushCommitExpectation>("\uac00\ub098 ");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_Return), false));
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            FCITX_ASSERT(panelOf(cic).toString().empty());

            /* #308 default F1 selects displayed rank 0 while the list is open;
             * F2 selects displayed rank 1. */
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            FCITX_ASSERT(cic->inputPanel().candidateList());
            tf->call<ITestFrontend::pushCommitExpectation>("\uac00\ub098 ");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_F1), false))
                << "default F1 selection key declined";
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            FCITX_ASSERT(panelOf(cic).toString().empty());
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            FCITX_ASSERT(cic->inputPanel().candidateList());
            tf->call<ITestFrontend::pushCommitExpectation>("\uac00\ub2e4 ");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_F2), false))
                << "default F2 selection key declined";
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            FCITX_ASSERT(panelOf(cic).toString().empty());

            /* Hanja/FE24 coexist: F9 replaces the one list; F9 again closes it
             * and FE24 resumes; an open failure is consumed and unsuspends. */
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            FCITX_ASSERT(cic->inputPanel().candidateList());
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_F9), false));
            auto hlist = cic->inputPanel().candidateList();
            FCITX_ASSERT(hlist && hlist->size() >= 2);
            FCITX_ASSERT(hlist->candidate(0).text().toString() == "\uac00");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_F9), false));
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            tap(candUuid, Key("f"));
            FCITX_ASSERT(cic->inputPanel().candidateList());
            tap(candUuid, Key("BackSpace"));
            tap(candUuid, Key("BackSpace"));
            tap(candUuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(cic).toString().empty());
            tap(candUuid, Key("k"));
            tap(candUuid, Key("k"));
            FCITX_ASSERT(cic->inputPanel().candidateList());
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(candUuid, Key(FcitxKey_F9), false))
                << "failed Hanja open is the close gesture";
            FCITX_ASSERT(!cic->inputPanel().candidateList());
            tap(candUuid, Key("f"));
            FCITX_ASSERT(cic->inputPanel().candidateList()) << "FE24 stayed suspended";

            /* FE25 2026-12-26 (#509): Backspace restores the pre-key candidate
             * state and renders the restored list without a new FE25 round
             * (the old round settled). CandidateEnabled=false opens no window. */
            tap(candUuid, Key("BackSpace"));
            FCITX_ASSERT(cic->inputPanel().candidateList())
                << "restored candidate list should be shown as a view";
            setCfg(false, 2);
            tap(candUuid, Key("k"));
            tap(candUuid, Key("f"));
            FCITX_ASSERT(!cic->inputPanel().candidateList()) << "disabled candidate window appeared";
            tap(candUuid, Key("BackSpace"));
            tap(candUuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(cic).toString().empty());
#ifdef HUNMIN_SUGGESTION_RECORD
            /* One-shot SuggestionReset runs in-process: clears live helper state and
             * deletes key/ring, then saves the row back to false. */
            {
                const char *stateDir = getenv("XDG_STATE_HOME");
                FCITX_ASSERT(stateDir);
                std::string hdir = std::string(stateDir) + "/hunmin";
                FCITX_ASSERT(access((hdir + "/suggestion-key").c_str(), F_OK) == 0);
                FCITX_ASSERT(access((hdir + "/suggestion-ring").c_str(), F_OK) == 0);
                /* The production shared glue bound/synced the engine sink and
                 * ingested a settled round into a personal-state snapshot. */
                FCITX_ASSERT(access((hdir + "/suggestion-state-a").c_str(), F_OK) == 0 ||
                             access((hdir + "/suggestion-state-b").c_str(), F_OK) == 0);
                RawConfig raw;
                raw.setValueByPath("HangulLayout", "sin3-p2-basic");
                raw.setValueByPath("LatinLayout", "us-qwerty");
                raw.setValueByPath("CommitBehavior", "word");
                raw.setValueByPath("CandidateEnabled", "True");
                raw.setValueByPath("CandidateMax", "2");
                raw.setValueByPath("CandidateMinMarginMilli", "0");
                raw.setValueByPath("SuggestionRecord", "True");
                raw.setValueByPath("SuggestionReset", "True");
                hunmin->setConfig(raw);
                FCITX_ASSERT(access((hdir + "/suggestion-key").c_str(), F_OK) != 0)
                    << "SuggestionReset did not delete the suggestion key";
                FCITX_ASSERT(access((hdir + "/suggestion-ring").c_str(), F_OK) != 0)
                    << "SuggestionReset did not delete the suggestion ring";
                FCITX_ASSERT(access((hdir + "/suggestion-state-a").c_str(), F_OK) != 0 &&
                             access((hdir + "/suggestion-state-b").c_str(), F_OK) != 0)
                    << "SuggestionReset did not delete suggestion state snapshots";
            }
#endif
        }

        /* M1: secure transition reset cancels an active Hanja conversion and
         * publishes no stale conversion display. */
        {
            auto *hunmin = instance->addonManager().addon("hunmin");
            FCITX_ASSERT(hunmin);
            RawConfig raw;
            raw.setValueByPath("HangulLayout", "sin3-p2-basic");
            raw.setValueByPath("LatinLayout", "us-qwerty");
            raw.setValueByPath("CommitBehavior", "word");
            raw.setValueByPath("CandidateEnabled", "True");
            raw.setValueByPath("CandidateMax", "2");
            raw.setValueByPath("CandidateMinMarginMilli", "0");
            raw.setValueByPath("SuggestionRecord", "False");
            raw.setValueByPath("SuggestionReset", "False");
            hunmin->setConfig(raw);
            auto hrUuid = tf->call<ITestFrontend::createInputContext>("hanjaresetapp");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(hrUuid, Key("Control+space"), false));
            auto *hrIc = instance->inputContextManager().findByUUID(hrUuid);
            FCITX_ASSERT(hrIc);
            FCITX_ASSERT(instance->inputMethod(hrIc) == "hunmin");
            tap(hrUuid, Key("k"));
            tap(hrUuid, Key("f"));
            FCITX_ASSERT(panelOf(hrIc).toString() == "\uac00");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(hrUuid, Key(FcitxKey_F9), false));
            FCITX_ASSERT(hrIc->inputPanel().candidateList()) << "Hanja window did not open";
            hrIc->setCapabilityFlags(CapabilityFlags(CapabilityFlag::Sensitive));
            FCITX_ASSERT(!tf->call<ITestFrontend::sendKeyEvent>(hrUuid, Key("x"), false));
            FCITX_ASSERT(!hrIc->inputPanel().candidateList());
            FCITX_ASSERT(panelOf(hrIc).toString().empty())
                << "reset left the active conversion display published";
            hrIc->setCapabilityFlags(CapabilityFlags());
            tap(hrUuid, Key("k"));
            tap(hrUuid, Key("f"));
            FCITX_ASSERT(panelOf(hrIc).toString() == "\uac00")
                << "stale conversion surfaced after reset";
            tap(hrUuid, Key("BackSpace"));
            tap(hrUuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(hrIc).toString().empty());
        }

        /* M2: a failed layer rebuild leaves no dangling shared-view layer
         * pointer; reset/config apply after it are safe. */
        {
            auto *hunmin = instance->addonManager().addon("hunmin");
            FCITX_ASSERT(hunmin);
            auto m2Uuid = tf->call<ITestFrontend::createInputContext>("m2rebuildapp");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(m2Uuid, Key("Control+space"), false));
            auto *m2Ic = instance->inputContextManager().findByUUID(m2Uuid);
            FCITX_ASSERT(m2Ic);
            FCITX_ASSERT(instance->inputMethod(m2Ic) == "hunmin");
            tap(m2Uuid, Key("k"));
            FCITX_ASSERT(panelOf(m2Ic).toString() == "\u3131");
            RawConfig bad;
            bad.setValueByPath("HangulLayout", "no-such-layout");
            bad.setValueByPath("LatinLayout", "us-qwerty");
            bad.setValueByPath("CommitBehavior", "word");
            bad.setValueByPath("CandidateEnabled", "True");
            bad.setValueByPath("CandidateMax", "2");
            bad.setValueByPath("CandidateMinMarginMilli", "0");
            bad.setValueByPath("SuggestionRecord", "False");
            bad.setValueByPath("SuggestionReset", "False");
            hunmin->setConfig(bad);
            tap(m2Uuid, Key("k")); /* ensureIc frees the old layer; rebuild fails */
            RawConfig good;
            good.setValueByPath("HangulLayout", "sin3-p2-basic");
            good.setValueByPath("LatinLayout", "us-qwerty");
            good.setValueByPath("CommitBehavior", "word");
            good.setValueByPath("CandidateEnabled", "True");
            good.setValueByPath("CandidateMax", "2");
            good.setValueByPath("CandidateMinMarginMilli", "0");
            good.setValueByPath("SuggestionRecord", "False");
            good.setValueByPath("SuggestionReset", "True");
            hunmin->setConfig(good);
            const auto *cfg = static_cast<const HunminConfig *>(hunmin->getConfig());
            FCITX_ASSERT(!cfg->SuggestionReset.value())
                << "one-shot SuggestionReset was not saved back to false";
            tap(m2Uuid, Key("BackSpace"));
            tap(m2Uuid, Key("k"));
            FCITX_ASSERT(panelOf(m2Ic).toString() == "\u3131");
            tap(m2Uuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(m2Ic).toString().empty());
        }

        /* FE23 temporary focus/app switch: preserve each InputContext's
         * composition, BackSpace snapshot stack and candidate flow; another
         * context stays isolated; return continues with BackSpace/candidate. */
        {
            auto aUuid = tf->call<ITestFrontend::createInputContext>("fe23d2a");
            auto *aic = instance->inputContextManager().findByUUID(aUuid);
            FCITX_ASSERT(aic);
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(aUuid, Key("Control+space"), false));
            FCITX_ASSERT(instance->inputMethod(aic) == "hunmin");
            tap(aUuid, Key("k"));
            tap(aUuid, Key("f"));
            FCITX_ASSERT(panelOf(aic).toString() == "\uac00");
            aic->focusOut();

            auto bUuid = tf->call<ITestFrontend::createInputContext>("fe23d2b");
            auto *bic = instance->inputContextManager().findByUUID(bUuid);
            FCITX_ASSERT(bic);
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(bUuid, Key("Control+space"), false));
            FCITX_ASSERT(instance->inputMethod(bic) == "hunmin");
            FCITX_ASSERT(panelOf(bic).toString().empty()) << "fresh context starts empty";
            tap(bUuid, Key("k"));
            tap(bUuid, Key("f"));
            FCITX_ASSERT(panelOf(bic).toString() == "\uac00");
            FCITX_ASSERT(panelOf(aic).toString().empty())
                << "unfocused context's preedit cleared, never committed";
            bic->focusOut();

            /* Return to A: snapshot BackSpace from 가 to ㄱ, then f back to 가. */
            tap(aUuid, Key("BackSpace"));
            FCITX_ASSERT(panelOf(aic).toString() == "\u3131")
                << "BackSpace popped the preserved snapshot";
            tap(aUuid, Key("f"));
            FCITX_ASSERT(panelOf(aic).toString() == "\uac00");

            /* Candidate window survives focus switch and still selects. */
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(aUuid, Key(FcitxKey_F9), false));
            FCITX_ASSERT(aic->inputPanel().candidateList() && aic->inputPanel().candidateList()->size() > 1);
            aic->focusOut();
            auto cUuid = tf->call<ITestFrontend::createInputContext>("fe23d2c");
            auto *cic = instance->inputContextManager().findByUUID(cUuid);
            FCITX_ASSERT(cic);
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(cUuid, Key("Control+space"), false));
            FCITX_ASSERT(instance->inputMethod(cic) == "hunmin");
            tap(cUuid, Key("k"));
            FCITX_ASSERT(aic->inputPanel().candidateList() == nullptr)
                << "candidate window hidden while the other context is active";
            FCITX_ASSERT(panelOf(aic).toString().empty());
            cic->focusOut();

            tap(aUuid, Key(FcitxKey_Down)); /* refocuses A and moves preserved list */
            auto list = aic->inputPanel().candidateList();
            FCITX_ASSERT(list && list->size() > 1);
            FCITX_ASSERT(list->cursorIndex() == 1) << "preserved candidate cursor moved to 1";
            const std::string chosen = list->candidate(1).text().toString();
            tf->call<ITestFrontend::pushCommitExpectation>(chosen);
            tap(aUuid, Key(FcitxKey_Return));
        }

#ifdef HUNMIN_SUGGESTION_RECORD
        /* FE23/FE25 implicit teardown: destroying an InputContext with an open
         * FE25 suggestion round settles it unknown through the shared candidate
         * frontend free, and commits nothing to any client. */
        {
            auto *hunmin = instance->addonManager().addon("hunmin");
            FCITX_ASSERT(hunmin);
            RawConfig raw;
            raw.setValueByPath("HangulLayout", "sin3-p2-basic");
            raw.setValueByPath("LatinLayout", "us-qwerty");
            raw.setValueByPath("CommitBehavior", "word");
            raw.setValueByPath("CandidateEnabled", "True");
            raw.setValueByPath("CandidateMax", "2");
            raw.setValueByPath("CandidateMinMarginMilli", "0");
            raw.setValueByPath("SuggestionRecord", "True");
            raw.setValueByPath("SuggestionReset", "False");
            hunmin->setConfig(raw);
            auto teardownUuid = tf->call<ITestFrontend::createInputContext>("teardownapp");
            FCITX_ASSERT(tf->call<ITestFrontend::sendKeyEvent>(teardownUuid, Key("Control+space"), false));
            auto *teardownIc = instance->inputContextManager().findByUUID(teardownUuid);
            FCITX_ASSERT(teardownIc);
            FCITX_ASSERT(instance->inputMethod(teardownIc) == "hunmin");
            tap(teardownUuid, Key("k"));
            tap(teardownUuid, Key("f"));
            FCITX_ASSERT(teardownIc->inputPanel().candidateList())
                << "FE24 candidate list did not open";
            hunmin_suggestion_record pending{};
            FCITX_ASSERT(latest_ring_record(&pending))
                << "open FE25 round was not written to the suggestion ring";
            FCITX_ASSERT(std::string(pending.oc) == "pending")
                << "open round outcome: " << pending.oc;
            const uint64_t seq = pending.seq;
            /* No commit expectation is queued: testfrontend fails the run if
             * teardown commits the composing word. */
            tf->call<ITestFrontend::destroyInputContext>(teardownUuid);
            hunmin_suggestion_record settled{};
            FCITX_ASSERT(latest_ring_record(&settled));
            FCITX_ASSERT(settled.seq == seq) << "teardown wrote a different round";
            FCITX_ASSERT(std::string(settled.oc) == "unknown")
                << "teardown did not settle the open round unknown: " << settled.oc;
        }
#endif

        instance->deactivate();
    });

    hunmin_test::dispatcher(instance).schedule([instance]() { instance->exit(); });
}

int main() {
#ifdef HUNMIN_SUGGESTION_RECORD
    char suggestionBase[] = "/tmp/hunmin-fcitx-suggestion-XXXXXX";
    if (mkdtemp(suggestionBase)) {
        setenv("XDG_STATE_HOME", suggestionBase, 1);
        setenv("HUNMIN_SUGGESTION_ENABLED", "1", 1);
    }
#endif
    /* Fixture first: libhunmin/data now carries the committed candidate
     * artifact, which would otherwise shadow the synthetic fixture. */
    setenv("HUNMIN_DATA_PATH", TESTING_SOURCE_DIR "/libhunmin/tests/fixtures/candidate:" TESTING_SOURCE_DIR "/libhunmin/data", 1);
    hunmin_test::setupTestingEnvironmentPath(TESTING_BINARY_DIR, {TEST_ADDON_DIR}, {TEST_DATA_DIR});
    char arg0[] = "testhunminui";
    char arg1[] = "--disable=all";
    char arg2[] = "--enable=testim,testfrontend,hunmin";
    char *argv[] = {arg0, arg1, arg2};
    fcitx::Log::setLogRule("default=5,hunmin=5");
#ifdef HUNMIN_SUGGESTION_RECORD
    /* Look up the ADDON's own hook copy (the test binary links no hook) so the
     * destructor's process-shutdown call is observable after unload. */
    void *hook_load = dlopen(TEST_ADDON_DIR "/libhunmin.so", RTLD_NOW | RTLD_LOCAL);
    if (!hook_load) {
        fprintf(stderr, "FAIL: cannot dlopen addon: %s\n", dlerror());
        return 1;
    }
    g_hook_alive = reinterpret_cast<int (*)(void)>(
        reinterpret_cast<void *>(dlsym(hook_load, "hunmin_fcitx_suggestion_hook_alive")));
    if (!g_hook_alive) {
        fprintf(stderr, "FAIL: addon hook diagnostic symbol missing\n");
        dlclose(hook_load);
        return 1;
    }
#endif
    {
        Instance instance(FCITX_ARRAY_SIZE(argv), argv);
        instance.addonManager().registerDefaultLoader(nullptr);
        g_instance = &instance;
        scheduleEvent(&instance);
        instance.exec();
    }
#ifdef HUNMIN_SUGGESTION_RECORD
    if (g_hook_alive()) {
        fprintf(stderr, "FAIL: HunminAdapter destructor did not shut down the suggestion hook\n");
        dlclose(hook_load);
        return 1;
    }
    dlclose(hook_load);
    unsetenv("HUNMIN_SUGGESTION_ENABLED");
    unsetenv("XDG_STATE_HOME");
    std::string hdir = std::string(suggestionBase) + "/hunmin";
    for (const char *name : {
             "suggestion-key", "suggestion-ring", "suggestion.lock",
             "suggestion-state-a", "suggestion-state-b",
             "suggestion-state-a.tmp", "suggestion-state-b.tmp"}) {
        std::string p = hdir + "/" + name;
        remove(p.c_str());
    }
    rmdir(hdir.c_str());
    rmdir(suggestionBase);
#endif
    return 0;
}