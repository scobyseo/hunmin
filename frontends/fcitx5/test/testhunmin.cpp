/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Tier D1: headless fcitx5 Instance + TestFrontend — key routing,
 * commit strings, caps handling (docs/TESTING.md).
 */
#include "testdir.h"
#include "harness_compat.h"
#include "testfrontend_public.h"
#include "../src/config.h"
#include "../src/languagekey.h"
#include <cstdlib>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/key.h>
#include <fcitx-config/rawconfig.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/macros.h>
#include <fcitx-utils/testing.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>

using namespace fcitx;

static Instance *g_instance;

static void press(ICUUID uuid, const Key &key, bool expectAccepted = true) {
    auto *tf = g_instance->addonManager().addon("testfrontend");
    FCITX_ASSERT(tf);
    bool accepted = tf->call<ITestFrontend::sendKeyEvent>(uuid, key, false);
    FCITX_ASSERT(accepted == expectAccepted) << "key " << key.toString() << " accepted=" << accepted;
}

void scheduleEvent(Instance *instance) {
    hunmin_test::dispatcher(instance).schedule([instance]() {
        auto *hunmin = instance->addonManager().addon("hunmin", true);
        FCITX_ASSERT(hunmin);

        auto defaultGroup = instance->inputMethodManager().currentGroup();
        defaultGroup.inputMethodList().clear();
        defaultGroup.inputMethodList().push_back(InputMethodGroupItem("keyboard-us"));
        // Per-item Layout is what a real user's profile carries, and it must
        // override the addon-wide default (sin3-p2). Pins it to sin3-p2-yet so
        // the caps option below is actually consumed -- see
        // docs/DESIGN-FRONTEND.md Part B A3/§4; hunminadapter.cpp reads it via
        // InputMethodGroup::layoutFor().
        defaultGroup.inputMethodList().push_back(InputMethodGroupItem("hunmin").setLayout("sin3-p2-yet"));
        defaultGroup.setDefaultInputMethod("");
        instance->inputMethodManager().setGroup(defaultGroup);

        auto *testfrontend = instance->addonManager().addon("testfrontend");
        auto uuid = testfrontend->call<ITestFrontend::createInputContext>("testapp");
        auto *ic = instance->inputContextManager().findByUUID(uuid);
        FCITX_ASSERT(testfrontend->call<ITestFrontend::sendKeyEvent>(uuid, Key("Control+space"), false));
        FCITX_ASSERT(instance->inputMethod(ic) == "hunmin");

        // 가: k (cho ㄱ) f (ㅏ) compose; space flushes the syllable
        testfrontend->call<ITestFrontend::pushCommitExpectation>("가");
        press(uuid, Key("k"));
        press(uuid, Key("f"));
        press(uuid, Key("space"), false);

        // 초성체 pair on a fresh buffer: c leaves ㄱ composing, Q -> ㄳ,
        // space flushes
        testfrontend->call<ITestFrontend::pushCommitExpectation>("ㄳ");
        press(uuid, Key("c"));
        press(uuid, Key("Q"));
        press(uuid, Key("space"), false);

        // symbol tier (sin3-p2): j opens, k swallowed as tier select,
        // 1 produces ㅇµ -- which, under the shared layer's buffered commit
        // (issue #128 / #74), is held as preedit until the word boundary.
        // The text is unchanged; only the point it reaches the client moved,
        // and that is explicitly not part of the contract
        // (docs/DESIGN-FRONTEND.md Part A §1). Space is the boundary and passes.
        testfrontend->call<ITestFrontend::pushCommitExpectation>("ㅇµ");
        press(uuid, Key("j"));
        press(uuid, Key("k"));
        press(uuid, Key("1"));
        press(uuid, Key("space"), false);

        // Empty buffer: space and backspace pass through to the client. The engine
        // declines both with nothing composing, and an unaccepted key is not
        // consumed (DESIGN-FRONTEND.md Part B §5 rule 3) -- that is how the client
        // gets them. F9 needs no exception: it is intercepted above, on
        // candidates, before it ever reaches the engine.
        press(uuid, Key("space"), false);
        press(uuid, Key("BackSpace"), false);

        // CapsLock: the adapter lowercases the shifted letter and hands the
        // engine caps=1. On sin3-p2-yet that BLOCKS the symbol tier (j k stays
        // choseong jamo), without it the tier opens (j k 1 -> ㅇµ). Replayed
        // from tests/golden/p2-2-4-3-caps.jsonl (cases caps-tier-blocked /
        // caps-tier-open), which is the authority for these expectations.
        testfrontend->call<ITestFrontend::pushCommitExpectation>("ᅁᅠ1");
        press(uuid, Key(FcitxKey_J, KeyState::CapsLock));
        press(uuid, Key(FcitxKey_K, KeyState::CapsLock));
        press(uuid, Key(FcitxKey_1, KeyState::CapsLock));
        press(uuid, Key("space"), false); // the boundary the buffered commit waits for

        testfrontend->call<ITestFrontend::pushCommitExpectation>("ㅇµ");
        press(uuid, Key("j"));
        press(uuid, Key("k"));
        press(uuid, Key("1"));
        press(uuid, Key("space"), false);

        // --- the input unit is the USER's choice (config CommitBehavior, issue
        // #128): both policies exist in the shared layer and are selectable,
        // instead of one being baked into the adapter. Set through the addon's
        // own config surface, which is the path a settings UI takes.
        //
        // The committed TEXT is identical under both policies; what differs is
        // when it reaches the client -- so these two blocks type the same keys
        // and assert different delivery points for the same string.
        {
            RawConfig raw;
            raw.setValueByPath("HangulLayout", "sin3-p2");
            raw.setValueByPath("LatinLayout", "us-qwerty");
            raw.setValueByPath("CommitBehavior", "syllable");
            hunmin->setConfig(raw); // drops the in-flight composition
        }
        // syllable: the third key finalises 가 and delivers it immediately
        testfrontend->call<ITestFrontend::pushCommitExpectation>("가");
        press(uuid, Key("k"));
        press(uuid, Key("f"));
        press(uuid, Key("k"));
        // ...and the boundary then delivers the ㅅ-less second syllable
        testfrontend->call<ITestFrontend::pushCommitExpectation>("ㄱ");
        press(uuid, Key("space"), false);

        {
            RawConfig raw;
            raw.setValueByPath("HangulLayout", "sin3-p2");
            raw.setValueByPath("LatinLayout", "us-qwerty");
            raw.setValueByPath("CommitBehavior", "word");
            hunmin->setConfig(raw);
        }
        // word: nothing lands until the boundary, then the whole word in one
        // insert -- the same two syllables, one commit
        testfrontend->call<ITestFrontend::pushCommitExpectation>("가ㄱ");
        press(uuid, Key("k"));
        press(uuid, Key("f"));
        press(uuid, Key("k"));
        press(uuid, Key("space"), false);

        // --- the automatic-switch ROW (issue #176, docs/SPEC-MODES.md §ReqMode13)
        //
        // Surface B is visibility + discoverability of ONE engine-owned value, so
        // what is asserted here is the issue's checklist: the row names the key
        // the ENGINE reports, the value the dialog writes is the one the engine
        // holds, a rebuilt layer re-applies it instead of falling back to the
        // engine's OFF default, and the row explains itself when the data is
        // missing.
        //
        // The block runs on dubeolsik, and that is a measurement rather than a
        // preference: ReqMode8 keeps the mode when BOTH readings are valid, and on
        // sin3-p2 (this test's per-item layout above) `hello` composes 내쭈 -- a
        // valid syllable run -- so no judgement fires. On dubeolsik it composes
        // ㅗ디ㅣㅣㅐ, which is not, and the English reading is `hello`: the vector
        // wordset-test pins as "switch". The per-item Layout= is cleared so the
        // addon falls back to the config, which is the surface this block drives.
        {
            auto group = instance->inputMethodManager().currentGroup();
            group.inputMethodList()[1].setLayout("");
            instance->inputMethodManager().setGroup(group);
            RawConfig raw;
            raw.setValueByPath("HangulLayout", "dubeolsik");
            hunmin->setConfig(raw);
        }

        // The description is what fcitx5's configtool draws, so reading it back
        // out of dumpDescription() is reading the row itself, not a proxy.
        {
            RawConfig desc;
            hunmin->getConfig()->dumpDescription(desc);
            auto dumped = [&desc](const char *path) {
                const std::string *v = desc.valueByPath(path);
                return v ? *v : std::string();
            };
            const std::string row = dumped("HunminConfig/AutoSwitch/Description");
            const std::string tip = dumped("HunminConfig/AutoSwitch/ToolTip");
            // Table A (2026-10-31) is AUTOSWITCH = Ctrl. The adapter asks the
            // engine for that number (hunmin_buffered_preedit_special_chord) and
            // the platform supplies only its own key's name, so this pins the
            // whole string the dialog draws.
            FCITX_ASSERT(row.find("Ctrl") != std::string::npos) << "row: " << row;
            FCITX_ASSERT(row.find("한/영") != std::string::npos) << "row: " << row;
            // Discoverability is the tooltip's job: the row has to teach that the
            // same state is reachable by key (ReqMode13's own wording).
            FCITX_ASSERT(tip.find("한/영") != std::string::npos) << "tip: " << tip;
            // The word list is installed in this tree, so the row must not call
            // itself unavailable.
            FCITX_ASSERT(row.find("사전 없음") == std::string::npos) << "row: " << row;
        }

        // The data-missing half cannot be produced through the addon here -- the
        // context resolved its data at construction and caches the answer -- so
        // the row's unavailable text is pinned directly. It is the string the
        // dialog draws, and "the row explains itself" is that string existing
        // (issue #176's third checklist item).
        {
            HunminConfig bare;
            RawConfig desc;
            bare.dumpDescription(desc);
            const std::string *off = desc.valueByPath("HunminConfig/AutoSwitch/DefaultValue");
            // OFF is B3's ruling of 2026-10-11, and the item's default has to be
            // that value rather than a checked box nobody turned on.
            FCITX_ASSERT(off && *off == "False") << "default: " << (off ? *off : std::string("(absent)"));

            bare.autoswitch.annotation().setDataPresent(false);
            RawConfig missing;
            bare.dumpDescription(missing);
            const std::string *row = missing.valueByPath("HunminConfig/AutoSwitch/Description");
            const std::string *tip = missing.valueByPath("HunminConfig/AutoSwitch/ToolTip");
            FCITX_ASSERT(row && row->find("사전 없음") != std::string::npos) << "row: " << (row ? *row : std::string("(absent)"));
            FCITX_ASSERT(tip && tip->find("설치") != std::string::npos) << "tip: " << (tip ? *tip : std::string("(absent)"));
        }

        // The dialog's tick -> the engine. setConfig() is the path the settings UI
        // takes, and what it stores is the engine's answer: ON is accepted because
        // the word list is installed here.
        {
            RawConfig raw;
            raw.setValueByPath("AutoSwitch", "True");
            hunmin->setConfig(raw); // partial load: the other three keys stay
            const auto *cfg = static_cast<const HunminConfig *>(hunmin->getConfig());
            FCITX_ASSERT(cfg->autoswitch.value()) << "stored OFF after writing ON";
        }

        // ...and the value really reached the LAYER, which is the half a config
        // round trip alone cannot show. `hello` is an English word and its Hangul
        // reading is not a syllable run, so ReqMode8 delivers the English reading and
        // the mode follows it (docs/SPEC-MODES.md §ReqMode8/ReqMode10, issue #164).
        testfrontend->call<ITestFrontend::pushCommitExpectation>("hello");
        press(uuid, Key("h"));
        press(uuid, Key("e"));
        press(uuid, Key("l"));
        press(uuid, Key("l"));
        press(uuid, Key("o"));
        press(uuid, Key("space"), false);
        // The next key is typed in the Latin half -- the switch happened.
        testfrontend->call<ITestFrontend::pushCommitExpectation>("a");
        press(uuid, Key("a"));
        press(uuid, Key("space"), false);

        // A rebuilt layer starts from the engine's default OFF, so the stored
        // value has to be re-applied (the fourth checklist item). Two config
        // applies force the rebuild and leave AutoSwitch alone.
        {
            RawConfig raw;
            raw.setValueByPath("CommitBehavior", "syllable");
            hunmin->setConfig(raw);
            RawConfig back;
            back.setValueByPath("CommitBehavior", "word");
            hunmin->setConfig(back);
        }
        // The same word again is the discriminator: with the value still in force
        // it is judged and delivered as `hello`, and with it lost the fresh layer
        // would deliver its Hangul reading instead.
        testfrontend->call<ITestFrontend::pushCommitExpectation>("hello");
        press(uuid, Key("h"));
        press(uuid, Key("e"));
        press(uuid, Key("l"));
        press(uuid, Key("l"));
        press(uuid, Key("o"));
        press(uuid, Key("space"), false);

        // The compound's base is the CONFIGURED key (docs/SPEC-MODES.md §MODES-key-assignment,
        // ruled 2026-12-13, issue #375). This platform's store is fcitx's own
        // trigger list, so the rule is: a bare entry is the language key, an
        // entry that already carries a modifier is a shortcut and is skipped,
        // and an empty list answers the fixed key -- the fallback that keeps an
        // install which configures nothing behaving exactly as before.
        {
            const Key bare = Key(FcitxKey_Zenkaku_Hankaku);
            const Key shortcut = Key(FcitxKey_space, KeyState::Ctrl);
            const KeyList onlyShortcut{shortcut};
            const KeyList shipped{shortcut, bare, Key(FcitxKey_Hangul)};
            /* Every bare entry is a base: taking only the first picked
             * Zenkaku_Hankaku out of the shipped list and stopped Ctrl+Hangul
             * (measured 2026-12-16 on 5.1.19). */
            const KeyList bases = configuredLanguageKeys(shipped);
            FCITX_ASSERT(bases.size() == 2) << "the shortcut is not a base, both bare entries are";
            FCITX_ASSERT(bases.front().sym() == bare.sym());
            FCITX_ASSERT(configuredLanguageKeys(onlyShortcut).size() == 1 &&
                         configuredLanguageKeys(onlyShortcut).front().sym() == FcitxKey_Hangul)
                << "no bare entry falls back to the fixed key";
            FCITX_ASSERT(configuredLanguageKeys(KeyList{}).front().sym() == FcitxKey_Hangul)
                << "an empty list falls back to the fixed key";
            /* The row names one: this IME's own key wins over the JIS default. */
            FCITX_ASSERT(configuredLanguageKey(shipped).sym() == FcitxKey_Hangul)
                << "the row names the Korean key, not the JIS one";
            // ReqMode13: the row names the key, so moving the switch cannot leave
            // the row advertising 한/영.
            FCITX_ASSERT(languageKeyName(Key(FcitxKey_Hangul)) == "한/영");
            FCITX_ASSERT(languageKeyName(bare) == bare.toString());
            FCITX_ASSERT(languageKeyName(Key(FcitxKey_Alt_R)) == "오른쪽 Alt")
                << "a side-specific modifier is named by its side, not by its keysym";
        }

        // ...and the row draws that name instead of the literal (issue #375).
        {
            HunminConfig named;
            named.autoswitch.annotation().setBaseName(languageKeyName(Key(FcitxKey_Alt_R)));
            RawConfig desc;
            named.dumpDescription(desc);
            const std::string *row = desc.valueByPath("HunminConfig/AutoSwitch/Description");
            FCITX_ASSERT(row && row->find(languageKeyName(Key(FcitxKey_Alt_R))) != std::string::npos)
                << "row: " << (row ? *row : std::string("(absent)"));
            // The FEATURE's name is "자동 한/영 전환", so the pre-ruling spelling is
            // the parenthesised key half, and that is what must be gone.
            FCITX_ASSERT(row && row->find(" + 한/영)") == std::string::npos)
                << "row still names the fixed key: " << (row ? *row : std::string("(absent)"));
        }

        // Route 2 (PreInputMethod watcher): Ctrl+Hangul is claimed by the
        // watcher while hunmin is the active IM, and the engine's special
        // host services the AUTOSWITCH chord. The event is accepted (does not
        // reach the IM phase), and the stored value flips.
        {
            RawConfig raw;
            raw.setValueByPath("AutoSwitch", "True");
            hunmin->setConfig(raw);
            const auto *cfg = static_cast<const HunminConfig *>(hunmin->getConfig());
            FCITX_ASSERT(cfg->autoswitch.value()) << "autoswitch ON before watcher";
            press(uuid, Key(FcitxKey_Hangul, KeyState::Ctrl));
            // The watcher accepted the chord; the engine flipped the layer.
            FCITX_ASSERT(!cfg->autoswitch.value()) << "autoswitch still ON after Ctrl+Hangul";

            // The chord-flipped value must survive a config reload.
            hunmin->reloadConfig();
            FCITX_ASSERT(!cfg->autoswitch.value()) << "autoswitch reverted after reload";

            // #375: a stored modifier override replaces the Ctrl literal in the
            // watcher. With AutoSwitchMod = alt, Alt+Hangul toggles and Ctrl+
            // Hangul no longer does.
            {
                RawConfig raw;
                raw.setValueByPath("AutoSwitchMod", "alt");
                hunmin->setConfig(raw);
                press(uuid, Key(FcitxKey_Hangul, KeyState::Ctrl), false);
                FCITX_ASSERT(!cfg->autoswitch.value()) << "Ctrl+Hangul must not toggle after the override";
                press(uuid, Key(FcitxKey_Hangul, KeyState::Alt));
                FCITX_ASSERT(cfg->autoswitch.value()) << "Alt+Hangul toggles after the override";
                RawConfig reset;
                reset.setValueByPath("AutoSwitchMod", "");
                hunmin->setConfig(reset);
            }

            // #488 parity: the shared modifier spelling parser accepts VoiceMod
            // and it does not move the AutoSwitch chord; the unsupported VOICE
            // function stays refused.
            {
                HunminConfig rows;
                RawConfig desc;
                rows.dumpDescription(desc);
                const std::string *am = desc.valueByPath("HunminConfig/AutoSwitchMod/DefaultValue");
                const std::string *vm = desc.valueByPath("HunminConfig/VoiceMod/DefaultValue");
                FCITX_ASSERT(am && *am == "") << "AutoSwitchMod default: " << (am ? *am : "(absent)");
                FCITX_ASSERT(vm && *vm == "") << "VoiceMod default: " << (vm ? *vm : "(absent)");
                const std::string *hk = desc.valueByPath("HunminConfig/HanjaKey/DefaultValue");
                FCITX_ASSERT(hk && *hk == "Hangul_Hanja")
                    << "HanjaKey default (2026-10-31 ruling): " << (hk ? *hk : "(absent)");
                const std::string *cm = desc.valueByPath("HunminConfig/CandidateListMax/DefaultValue");
                FCITX_ASSERT(cm && *cm == "0") << "CandidateListMax default absent sentinel: "
                                               << (cm ? *cm : "(absent)");
                const std::string *cs = desc.valueByPath("HunminConfig/CandidateSelectKeys/DefaultValue");
                FCITX_ASSERT(cs && *cs == "F1,F2,,,,,,") << "select keys default";
                const bool before = cfg->autoswitch.value();
                RawConfig raw;
                raw.setValueByPath("VoiceMod", "shift");
                hunmin->setConfig(raw);
                press(uuid, Key(FcitxKey_Hangul, KeyState::Ctrl));
                FCITX_ASSERT(cfg->autoswitch.value() != before)
                    << "VoiceMod must not move the AutoSwitch chord";
                RawConfig reset;
                reset.setValueByPath("VoiceMod", "");
                hunmin->setConfig(reset);
            }

            /* #308 CandidateSelectKeys config option: default, round trip and
             * invalid-value fail-closed handled by the shared codec. */
            {
                HunminConfig rows;
                FCITX_ASSERT(rows.CandidateSelectKeys.value() == "F1,F2,,,,,,")
                    << "CandidateSelectKeys default: "
                    << rows.CandidateSelectKeys.value();
                RawConfig raw;
                raw.setValueByPath("CandidateSelectKeys", "U+0031,U+0020,,,,,,");
                hunmin->setConfig(raw);
                FCITX_ASSERT(cfg->CandidateSelectKeys.value() == "U+0031,U+0020,,,,,,")
                    << "round trip: " << cfg->CandidateSelectKeys.value();
                RawConfig reset;
                reset.setValueByPath("CandidateSelectKeys", "F1,F2,,,,,,");
                hunmin->setConfig(reset);
                FCITX_ASSERT(cfg->CandidateSelectKeys.value() == "F1,F2,,,,,,");
            }

            /* #498/FE26 guard tests: preserve stored preferences while
             * unavailable, reject invalid selection keys via shared codec,
             * resolve stale layouts, and allow CandidateEnabled off -> on. */
            {
                const auto *cfg = static_cast<const HunminConfig *>(hunmin->getConfig());
                RawConfig raw;
                raw.setValueByPath("VoiceMod", "shift");
                raw.setValueByPath("CandidateMax", "4");
                raw.setValueByPath("CandidateSelectKeys", "U+0031,U+0020,,,,,,");
                hunmin->setConfig(raw);
                FCITX_ASSERT(cfg->voiceMod.value() == "shift")
                    << "unavailable VOICE preference must be preserved, not cleared";
                FCITX_ASSERT(cfg->CandidateMax.value() == 4);
                RawConfig desc;
                cfg->dumpDescription(desc);
                const std::string *vk = desc.valueByPath("HunminConfig/VoiceMod/Description");
                FCITX_ASSERT(vk && vk->find("no voice recorder") != std::string::npos)
                    << "VOICE row must carry its unsupported reason";

                /* Invalid selection-key list is rejected and the previous value
                 * is kept, with the rejection reason in Description. */
                RawConfig badSk;
                badSk.setValueByPath("CandidateSelectKeys", "F1,F1,,,,,,");
                hunmin->setConfig(badSk);
                FCITX_ASSERT(cfg->CandidateSelectKeys.value() == "U+0031,U+0020,,,,,,")
                    << "invalid selection keys must restore previous: "
                    << cfg->CandidateSelectKeys.value();
                RawConfig skDesc;
                cfg->dumpDescription(skDesc);
                const std::string *skReason =
                    skDesc.valueByPath("HunminConfig/CandidateSelectKeys/Description");
                FCITX_ASSERT(skReason && skReason->find("Invalid candidate selection-key") != std::string::npos)
                    << "selection-key rejection reason missing: " << (skReason ? *skReason : "");
                const std::string *skHelp =
                    skDesc.valueByPath("HunminConfig/CandidateSelectKeys/ToolTip");
                FCITX_ASSERT(skHelp && skHelp->find("F1") != std::string::npos)
                    << "selection-key help missing";

                /* Conflict against HanjaKey F2 is reported with the owner and
                 * rejected, preserving the previous Hanja key. */
                RawConfig f2;
                f2.setValueByPath("CandidateSelectKeys", "F1,F2,,,,,,");
                f2.setValueByPath("HanjaKey", "F2");
                hunmin->setConfig(f2);
                FCITX_ASSERT(cfg->HanjaKey.value() == "Hangul_Hanja")
                    << "conflicting HanjaKey write restored: " << cfg->HanjaKey.value();
                FCITX_ASSERT(cfg->CandidateSelectKeys.value() == "F1,F2,,,,,,");

                /* New invalid/wrong-mode layout writes are refused and restore
                 * the previous valid value; stale-stored resolution applies
                 * only to reload/stored preferences (#498 MUST-FIX). */
                RawConfig dubeol;
                dubeol.setValueByPath("HangulLayout", "dubeolsik");
                hunmin->setConfig(dubeol);
                FCITX_ASSERT(cfg->hangulLayout.value() == "dubeolsik");
                RawConfig badLayout;
                badLayout.setValueByPath("HangulLayout", "no-such-layout");
                hunmin->setConfig(badLayout);
                FCITX_ASSERT(cfg->hangulLayout.value() == "dubeolsik")
                    << "invalid write must restore previous layout: "
                    << cfg->hangulLayout.value();
                RawConfig layoutDesc;
                cfg->dumpDescription(layoutDesc);
                const std::string *lReason =
                    layoutDesc.valueByPath("HunminConfig/HangulLayout/Description");
                FCITX_ASSERT(lReason && lReason->find("Rejected invalid layout") != std::string::npos)
                    << "invalid layout write reason wrong: " << (lReason ? *lReason : "");
                RawConfig wrongMode;
                wrongMode.setValueByPath("HangulLayout", "us-qwerty");
                hunmin->setConfig(wrongMode);
                FCITX_ASSERT(cfg->hangulLayout.value() == "dubeolsik")
                    << "wrong-mode write must restore previous layout: "
                    << cfg->hangulLayout.value();
                RawConfig wrongDesc;
                cfg->dumpDescription(wrongDesc);
                const std::string *wReason =
                    wrongDesc.valueByPath("HunminConfig/HangulLayout/Description");
                FCITX_ASSERT(wReason && wReason->find("layout-wrong-mode") != std::string::npos)
                    << "wrong-mode reason wrong: " << (wReason ? *wReason : "");
                RawConfig backHangul;
                backHangul.setValueByPath("HangulLayout", "sin3-p2");
                hunmin->setConfig(backHangul);
                FCITX_ASSERT(cfg->hangulLayout.value() == "sin3-p2");

                /* Syllable commit: auto modifier preserved while unavailable and
                 * CandidateEnabled off -> on remains possible. */
                RawConfig syl;
                syl.setValueByPath("CommitBehavior", "syllable");
                syl.setValueByPath("AutoSwitchMod", "alt");
                syl.setValueByPath("CandidateEnabled", "False");
                hunmin->setConfig(syl);
                FCITX_ASSERT(cfg->autoSwitchMod.value() == "alt")
                    << "unavailable auto-switch modifier must be preserved";
                RawConfig descSyl;
                cfg->dumpDescription(descSyl);
                const std::string *amReason =
                    descSyl.valueByPath("HunminConfig/AutoSwitchMod/Description");
                FCITX_ASSERT(amReason && amReason->find("unavailable") != std::string::npos)
                    << "AUTOSWITCH modifier reason missing: " << (amReason ? *amReason : "");
                RawConfig on;
                on.setValueByPath("CommitBehavior", "word");
                on.setValueByPath("CandidateEnabled", "True");
                hunmin->setConfig(on);
                FCITX_ASSERT(cfg->CandidateEnabled.value())
                    << "CandidateEnabled must be togglable back on";
                FCITX_ASSERT(cfg->CandidateMax.value() == 4)
                    << "candidate row preserved across disable/enable";
                /* reset to defaults for subsequent cases */
                RawConfig cleanup;
                cleanup.setValueByPath("VoiceMod", "");
                cleanup.setValueByPath("CandidateMax", "2");
                cleanup.setValueByPath("CandidateSelectKeys", "F1,F2,,,,,,");
                cleanup.setValueByPath("AutoSwitchMod", "");
                cleanup.setValueByPath("HangulLayout", "sin3-p2");
                hunmin->setConfig(cleanup);
            }
        }

        /* FE23 temporary focus/app switch: each InputContext keeps its own
         * composition/snapshot/candidate state; another context's typing is
         * isolated, and return continues with BackSpace/candidate choice. */
        {
            RawConfig raw;
            raw.setValueByPath("HangulLayout", "dubeolsik");
            raw.setValueByPath("HanjaKey", "F9");
            hunmin->setConfig(raw);

            auto aUuid = testfrontend->call<ITestFrontend::createInputContext>("fe23d1a");
            auto *aic = instance->inputContextManager().findByUUID(aUuid);
            FCITX_ASSERT(aic);
            FCITX_ASSERT(testfrontend->call<ITestFrontend::sendKeyEvent>(aUuid, Key("Control+space"), false));
            FCITX_ASSERT(instance->inputMethod(aic) == "hunmin");
            press(aUuid, Key("r"));
            press(aUuid, Key("k")); /* 가 composing */
            FCITX_ASSERT(aic->inputPanel().preedit().toString() == "\uac00");
            aic->focusOut();

            auto bUuid = testfrontend->call<ITestFrontend::createInputContext>("fe23d1b");
            auto *bic = instance->inputContextManager().findByUUID(bUuid);
            FCITX_ASSERT(bic);
            FCITX_ASSERT(testfrontend->call<ITestFrontend::sendKeyEvent>(bUuid, Key("Control+space"), false));
            FCITX_ASSERT(instance->inputMethod(bic) == "hunmin");
            FCITX_ASSERT(bic->inputPanel().preedit().toString().empty())
                << "new editor gets fresh state";
            press(bUuid, Key("r"));
            press(bUuid, Key("k")); /* B also composes 가, isolated */
            FCITX_ASSERT(bic->inputPanel().preedit().toString() == "\uac00");
            FCITX_ASSERT(aic->inputPanel().preedit().toString().empty())
                << "unfocused editor's published preedit cleared, not committed";
            bic->focusOut();

            /* Return to A: BackSpace pops the preserved snapshot to ㄱ, then k
             * continues back to 가 and space commits once. */
            press(aUuid, Key("BackSpace"));
            FCITX_ASSERT(aic->inputPanel().preedit().toString() == "\u3131");
            press(aUuid, Key("k"));
            FCITX_ASSERT(aic->inputPanel().preedit().toString() == "\uac00");
            testfrontend->call<ITestFrontend::pushCommitExpectation>("\uac00");
            press(aUuid, Key("space"), false);
            aic->focusOut();

            /* Candidate state survives a switch away and return. */
            auto cUuid = testfrontend->call<ITestFrontend::createInputContext>("fe23d1c");
            auto *cic = instance->inputContextManager().findByUUID(cUuid);
            FCITX_ASSERT(cic);
            FCITX_ASSERT(testfrontend->call<ITestFrontend::sendKeyEvent>(cUuid, Key("Control+space"), false));
            FCITX_ASSERT(instance->inputMethod(cic) == "hunmin");
            press(cUuid, Key("r"));
            press(cUuid, Key("k"));
            press(cUuid, Key(FcitxKey_F9));
            auto list = cic->inputPanel().candidateList();
            FCITX_ASSERT(list && list->size() > 1);
            cic->focusOut();

            auto dUuid = testfrontend->call<ITestFrontend::createInputContext>("fe23d1d");
            auto *dic = instance->inputContextManager().findByUUID(dUuid);
            FCITX_ASSERT(dic);
            FCITX_ASSERT(testfrontend->call<ITestFrontend::sendKeyEvent>(dUuid, Key("Control+space"), false));
            FCITX_ASSERT(cic->inputPanel().candidateList() == nullptr)
                << "candidate window hidden while unfocused";
            FCITX_ASSERT(cic->inputPanel().preedit().toString().empty());
            dic->focusOut();

            press(cUuid, Key(FcitxKey_Down)); /* returns focus and moves preserved list */
            auto list2 = cic->inputPanel().candidateList();
            FCITX_ASSERT(list2 && list2->size() > 1);
            FCITX_ASSERT(list2->cursorIndex() == 1) << "preserved candidate cursor moved to 1";
            const std::string chosen = list2->candidate(1).text().toString();
            testfrontend->call<ITestFrontend::pushCommitExpectation>(chosen);
            press(cUuid, Key(FcitxKey_Return));
        }

        instance->deactivate();
    });

    hunmin_test::dispatcher(instance).schedule([instance]() { instance->exit(); });
}

int main() {
    setenv("HUNMIN_DATA_PATH", TESTING_SOURCE_DIR "/libhunmin/data", 1);
    hunmin_test::setupTestingEnvironmentPath(TESTING_BINARY_DIR, {TEST_ADDON_DIR}, {TEST_DATA_DIR});
    char arg0[] = "testhunmin";
    char arg1[] = "--disable=all";
    char arg2[] = "--enable=testim,testfrontend,hunmin";
    char *argv[] = {arg0, arg1, arg2};
    fcitx::Log::setLogRule("default=5,hunmin=5");
    Instance instance(FCITX_ARRAY_SIZE(argv), argv);
    instance.addonManager().registerDefaultLoader(nullptr);
    g_instance = &instance;
    scheduleEvent(&instance);
    instance.exec();
    return 0;
}
