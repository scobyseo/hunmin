/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef FCITX5_HUNMIN_CONFIG_H_
#define FCITX5_HUNMIN_CONFIG_H_

#include <fcitx-config/configuration.h>
#include <fcitx-config/option.h>
#include <fcitx-utils/i18n.h>
#include <hunmin.h>

namespace fcitx {

/* Layout picker annotation.
 *
 * EnumAnnotation makes configtool build an EnumOptionWidget (a QComboBox)
 * instead of a text field. The list is populated from the core at runtime. */
struct LayoutAnnotation : public EnumAnnotation {
    void setLayouts(std::vector<std::pair<std::string, std::string>> layouts) { layouts_ = std::move(layouts); }
    void setReason(std::string reason) { reason_ = std::move(reason); }
    void setHelp(std::string help) { help_ = std::move(help); }
    void dumpDescription(RawConfig &config) const {
        EnumAnnotation::dumpDescription(config);
        for (size_t i = 0; i < layouts_.size(); i++) {
            config.setValueByPath("Enum/" + std::to_string(i), layouts_[i].first);
            config.setValueByPath("EnumI18n/" + std::to_string(i), layouts_[i].second);
        }
        if (!reason_.empty()) {
            config.setValueByPath("Description", reason_);
            config.setValueByPath("ToolTip", help_.empty() ? reason_ : help_);
        } else if (!help_.empty()) {
            config.setValueByPath("ToolTip", help_);
        }
    }

private:
    std::vector<std::pair<std::string, std::string>> layouts_;
    std::string reason_;
    std::string help_;
};

/* Preedit/commit unit picker (issue #128): one of the two policies the shared
 * layer implements, chosen per user instead of being fixed in the code.
 *
 *  word      commit the whole word at the boundary; the finished syllables stay
 *            visible as preedit until then (issue #74's shape)
 *  syllable  commit each syllable as the engine finalises it; the preedit is
 *            only the syllable in flight
 *
 * The TEXT is identical either way (docs/DESIGN-FRONTEND.md Part A §1), which is
 * what makes this a safe preference rather than a behaviour fork. */
struct CommitBehaviorAnnotation : public EnumAnnotation {
    void setReason(std::string reason) { reason_ = std::move(reason); }
    void setHelp(std::string help) { help_ = std::move(help); }
    void dumpDescription(RawConfig &config) const {
        EnumAnnotation::dumpDescription(config);
        config.setValueByPath("Enum/0", "word");
        config.setValueByPath("EnumI18n/0", _("단어 단위"));
        config.setValueByPath("Enum/1", "syllable");
        config.setValueByPath("EnumI18n/1", _("음절 단위"));
        if (!reason_.empty()) {
            config.setValueByPath("Description", reason_);
            config.setValueByPath("ToolTip", help_.empty() ? reason_ : help_);
        } else if (!help_.empty()) {
            config.setValueByPath("ToolTip", help_);
        }
    }

private:
    std::string reason_;
    std::string help_;
};

/* The automatic-switch row: `docs/SPEC-MODES.md` §ReqMode13's surface B, issue
 * #176. The row must not spell either half of what it shows itself:
 *
 *   the VALUE  `hunmin_buffered_preedit_{get,set}_option(layer, "autoswitch", …)`
 *   the KEY    `hunmin_buffered_preedit_special_chord(layer, HUNMIN_SPECIAL_AUTOSWITCH)`
 *
 * so the adapter hands this annotation the chord number the engine reports and
 * whether the data the feature needs is installed. A changed assignment or a
 * missing package changes the row without an edit here; a literal typed into
 * the addon is exactly what would let the three frontends advertise three
 * different keys.
 *
 * "Disabled with a reason" is TEXT on this frontend, and that is a measured
 * limit rather than a taste: fcitx5's config protocol has no disabled state to
 * dump — `OptionBase` carries no enable flag (only the compile-time
 * `HiddenOption`/`ConditionalHidden`), and `libFcitx5Config` knows `Description`,
 * `Type` and `DefaultValue` only. So the row explains itself in its description
 * and its tooltip instead of greying a control out.
 */
struct AutoswitchAnnotation {
    /* HUNMIN_MOD_* as hunmin_buffered_preedit_special_chord() answers it. */
    void setChord(unsigned mods) { mods_ = mods; }
    /* hunmin_ctx_autoswitch_data_present(): the pair issue #169 ruled the row
     * draws from — value 0 WITH a clear value means "off by choice", value 0
     * with this false means "off because the data is missing". */
    void setDataPresent(bool present) {
        status_ = present ? HUNMIN_AUTOSWITCH_DATA_READY : HUNMIN_AUTOSWITCH_DATA_MODES_MISSING;
    }
    /* #482 combined status (hunmin_ctx_autoswitch_data_status): the row names
     * the specific missing/broken component instead of one generic message. */
    void setStatus(int status) { status_ = status; }
    /* #498/FE26: under syllable commit the engine masks autoswitch to 0 with
     * the policy reason; the row reports that disabled/effective state. */
    void setCommitSyllable(bool syllable) { syllable_ = syllable; }

    bool skipDescription() const { return false; }
    bool skipSave() const { return false; }
    void dumpDescription(RawConfig &config) const {
        const std::string name = _("자동 한/영 전환");
        if (status_ != HUNMIN_AUTOSWITCH_DATA_READY) {
            std::string suffix;
            std::string tip;
            switch (status_) {
            case HUNMIN_AUTOSWITCH_DATA_MODES_BROKEN:
                suffix = _(" (사용할 수 없음: 사전 손상)");
                tip = _("자동 전환에 쓰는 사전(modes/en-US.json)을 읽을 수 없습니다. 데이터를 다시 설치한 뒤 열어 주세요.");
                break;
            case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_MISSING:
                suffix = _(" (사용할 수 없음: 후보 데이터 없음)");
                tip = _("자동 전환에 쓰는 후보 데이터(candidate/lexicon.bin 등)가 설치되어 있지 않아 켤 수 없습니다. 데이터를 설치한 뒤 다시 열어 주세요.");
                break;
            case HUNMIN_AUTOSWITCH_DATA_RECOGNITION_BROKEN:
                suffix = _(" (사용할 수 없음: 후보 데이터 손상)");
                tip = _("자동 전환에 쓰는 후보 데이터를 읽을 수 없습니다. 데이터를 다시 설치한 뒤 열어 주세요.");
                break;
            case HUNMIN_AUTOSWITCH_DATA_ERROR:
                suffix = _(" (사용할 수 없음: 데이터 오류)");
                tip = _("자동 전환 데이터를 확인할 수 없습니다. 데이터를 설치한 뒤 다시 열어 주세요.");
                break;
            case HUNMIN_AUTOSWITCH_DATA_MODES_MISSING:
            default:
                suffix = _(" (사용할 수 없음: 사전 없음)");
                tip = _("자동 전환에 쓰는 사전(modes/en-US.json)이 설치되어 있지 않아 켤 수 없습니다. 데이터를 설치한 뒤 다시 열어 주세요.");
                break;
            }
            config.setValueByPath("Description", name + suffix);
            config.setValueByPath("ToolTip", tip);
            return;
        }
        if (syllable_) {
            config.setValueByPath("Description", name + _(" (사용할 수 없음: 음절 커밋 단위에서는 자동 전환이 꺼집니다)"));
            config.setValueByPath("ToolTip", _("음절 단위에서는 자동 한/영 전환이 적용되지 않습니다. 단어 단위로 바꾸면 사용할 수 있습니다."));
            return;
        }
        const std::string chord = chordText(mods_);
        config.setValueByPath("Description", chord.empty() ? name : name + " (" + chord + " + " + baseName_ + ")");
        config.setValueByPath("ToolTip", _("한/영 키를 누르면 지금 언어가 바뀝니다. 이 기능은 그 위에서, 같은 키 조합으로도 켜고 끌 수 있습니다."));
    }

    /* The base half of the compound (docs/SPEC-MODES.md §MODES-key-assignment, ruled 2026-12-13,
     * issue #375): the key the person configured as 한/영, named by the
     * platform, because only the platform knows what its own key is called.
     * Empty normalises to the fixed key's name, so a build that never sets it
     * draws the pre-ruling text. The chord half stays the engine's. */
    void setBaseName(std::string name) { baseName_ = name.empty() ? std::string("한/영") : std::move(name); }

private:
    /* The modifier is the engine's; the base key is this platform's and arrives
     * through setBaseName() (docs/DESIGN-FRONTEND.md Part A §3). */
    static std::string chordText(unsigned mods) {
        std::string text;
        auto add = [&text](const char *part) {
            if (!text.empty()) {
                text += "+";
            }
            text += part;
        };
        if (mods & HUNMIN_MOD_CTRL) add("Ctrl");
        if (mods & HUNMIN_MOD_ALT) add("Alt");
        if (mods & HUNMIN_MOD_GUI) add("Super");
        return text;
    }

    unsigned mods_ = HUNMIN_MOD_CTRL;
    int status_ = HUNMIN_AUTOSWITCH_DATA_READY;
    bool syllable_ = false;
    std::string baseName_ = "한/영";
};

/* #498/FE26: fcitx-configtool has no disabled widget state (OptionBase carries
 * no enable flag), so an unavailable row stays visible with the reason in its
 * description/tooltip and the adapter rejects/clamps the write to read-back. */
struct GuardAnnotation {
    void setReason(std::string reason) { reason_ = std::move(reason); }
    void setHelp(std::string help) { help_ = std::move(help); }
    bool skipDescription() const { return false; }
    bool skipSave() const { return false; }
    void dumpDescription(RawConfig &config) const {
        if (!reason_.empty()) {
            config.setValueByPath("Description", reason_);
            config.setValueByPath("ToolTip", help_.empty() ? reason_ : help_);
        } else if (!help_.empty()) {
            config.setValueByPath("ToolTip", help_);
        }
    }

private:
    std::string reason_;
    std::string help_;
};

struct SuggestionOptionAnnotation {
    void setReason(std::string reason) { reason_ = std::move(reason); }
    bool skipDescription() const { return false; }
    bool skipSave() const { return false; }
    void dumpDescription(RawConfig &config) const {
#ifndef HUNMIN_SUGGESTION_RECORD
        config.setValueByPath("Description",
                              _("제안 기록 (사용할 수 없음: 기본 빌드에 기록 기능이 없습니다)"));
        config.setValueByPath("ToolTip",
                              _("HUNMIN_SUGGESTION_RECORD=ON 빌드에서만 기록 옵션을 사용할 수 있습니다."));
#else
        if (!reason_.empty()) {
            config.setValueByPath("Description", reason_);
            config.setValueByPath("ToolTip", reason_);
        }
#endif
    }

private:
    std::string reason_;
};

/* The stored special-function modifier override (#375, SPEC-MODES §MODES-key-assignment amended
 * 2026-12-06): a modifier held with the configured 한/영 key carries the engine's
 * function. Empty = nothing stored, so the engine default stays in force; the
 * named modifier replaces it on every fresh layer through the engine's table
 * (special_bind), so the dialog and the key hook read the same value. */
struct SpecialModAnnotation : public EnumAnnotation {
    void setUnavailableReason(std::string reason) { reason_ = std::move(reason); }
    void setReason(std::string reason) { setUnavailableReason(std::move(reason)); }
    void setHelp(std::string help) { help_ = std::move(help); }
    void dumpDescription(RawConfig &config) const {
        EnumAnnotation::dumpDescription(config);
        config.setValueByPath("Enum/0", "");
        config.setValueByPath("EnumI18n/0", _("엔진 기본"));
        config.setValueByPath("Enum/1", "ctrl");
        config.setValueByPath("EnumI18n/1", "Ctrl");
        config.setValueByPath("Enum/2", "alt");
        config.setValueByPath("EnumI18n/2", "Alt");
        config.setValueByPath("Enum/3", "shift");
        config.setValueByPath("EnumI18n/3", "Shift");
        config.setValueByPath("Enum/4", "ctrl+alt");
        config.setValueByPath("EnumI18n/4", "Ctrl+Alt");
        config.setValueByPath("Enum/5", "super");
        config.setValueByPath("EnumI18n/5", "Super");
        if (!reason_.empty()) {
            config.setValueByPath("Description", reason_);
            config.setValueByPath("ToolTip", help_.empty() ? reason_ : help_);
        } else if (!help_.empty()) {
            config.setValueByPath("ToolTip", help_);
        }
    }

private:
    std::string reason_;
    std::string help_;
};

FCITX_CONFIGURATION(HunminConfig,
                    /* Hangul layout picker: layouts with mode="hangul" (두벌식, 세벌식, etc.) */
                    OptionWithAnnotation<std::string, LayoutAnnotation> hangulLayout{this, "HangulLayout", _("한글 배열"), "sin3-p2"};
                    /* Latin layout picker: layouts with mode="latin" (QWERTY, DVORAK, COLEMAK) */
                    OptionWithAnnotation<std::string, LayoutAnnotation> latinLayout{this, "LatinLayout", _("영어 배열"), "us-qwerty"};
                    /* #498: configurable Hanja/candidate key (2026-10-31 ruling):
                     * default Hangul_Hanja; F9 is only a test scaffold. */
                    OptionWithAnnotation<std::string, GuardAnnotation> HanjaKey{this, "HanjaKey", _("한자 키"), "Hangul_Hanja"};
                    OptionWithAnnotation<std::string, CommitBehaviorAnnotation> commitBehavior{this, "CommitBehavior", _("커밋 단위"), "word"};
                    /* ReqMode13's one on/off state (issue #176). The engine holds
                     * the value and the key; this item is the addon's store and
                     * the dialog's face for them, and the adapter writes it
                     * through `hunmin_buffered_preedit_set_option(…, "autoswitch", …)`
                     * so the engine's B3 data gate is the thing that decides
                     * whether ON can be held at all. OFF is the ruling of
                     * 2026-10-11 (B3) and therefore the default here too. */
                    OptionWithAnnotation<bool, AutoswitchAnnotation> autoswitch{this, "AutoSwitch", _("자동 한/영 전환"), false};
                    OptionWithAnnotation<std::string, SpecialModAnnotation> autoSwitchMod{this, "AutoSwitchMod", _("자동 전환 수정자"), ""};
                    OptionWithAnnotation<std::string, SpecialModAnnotation> voiceMod{this, "VoiceMod", _("음성 입력 수정자"), ""};
                    OptionWithAnnotation<bool, GuardAnnotation> CandidateEnabled{this, "CandidateEnabled", _("후보 제안"), true};
                    OptionWithAnnotation<int, GuardAnnotation> CandidateMax{this, "CandidateMax", _("후보 최대 개수"), 2};
                    OptionWithAnnotation<int, GuardAnnotation> CandidateListMax{this, "CandidateListMax", _("후보 목록 상한 (0=자동)"), 0};
                    OptionWithAnnotation<bool, GuardAnnotation> CandidateShowExact{this, "CandidateShowExact", _("입력한 원문 후보 표시"), false};
                    OptionWithAnnotation<int, GuardAnnotation> CandidateMinMarginMilli{this, "CandidateMinMarginMilli", _("후보 최소 마진"), 0};
                    OptionWithAnnotation<bool, GuardAnnotation> CandidateGuardDist0{this, "CandidateGuardDist0", _("거리 0 가드"), true};
                    OptionWithAnnotation<bool, GuardAnnotation> CandidateGuardSuppressValid{this, "CandidateGuardSuppressValid", _("유효 후보 억제 가드"), false};
                    OptionWithAnnotation<bool, GuardAnnotation> CandidateEditRadius{this, "CandidateEditRadius", _("편집 반경 1"), true};
                    /* #308: canonical eight-slot candidate selection-key list
                     * (default F1,F2,,,,,,); validated by the shared codec and
                     * applied to the layer's per-rank options. */
                    OptionWithAnnotation<std::string, GuardAnnotation> CandidateSelectKeys{this, "CandidateSelectKeys", _("후보 선택 키"), "F1,F2,,,,,,"};
                    OptionWithAnnotation<bool, SuggestionOptionAnnotation> SuggestionRecord{this, "SuggestionRecord", _("제안 기록"), false};
                    OptionWithAnnotation<bool, SuggestionOptionAnnotation> SuggestionReset{this, "SuggestionReset", _("제안 기록 초기화"), false};
                    /* #498/FE26: one-shot reset of all value rows to store defaults. */
                    Option<bool> ResetDefaults{this, "ResetDefaults", _("기본값으로 되돌리기"), false};);

} // namespace fcitx

#endif // FCITX5_HUNMIN_CONFIG_H_
