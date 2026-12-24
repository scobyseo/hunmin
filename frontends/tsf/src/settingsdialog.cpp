/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * The interim plain-Win32 settings dialog (issue #71). Plain Win32, no
 * frameworks, no .rc resource: the dialog template is built in memory so
 * the whole surface stays code and the MSVC-only tier keeps building
 * without an RC step.
 *
 * Rows (issue #71 requirement list):
 *   - hangul layout list + latin layout list, split by
 *     hunmin_ctx_layout_mode ("hangul"/"latin"), display name from
 *     hunmin_ctx_layout_name(ctx, i, "ko"), engine support from
 *     hunmin_ctx_layout_supported;
 *   - the mode-toggle key list row, editing the HangulEngKeys
 *     "v1:<vk>:<mods>;..." grammar (keybinding.h);
 *   - the automatic Han/Eng switch (issue #175, ReqMode13 surface B): a checkbox
 *     whose label, key name and enablement all come from the ENGINE
 *     (hunmin_tsf_autoswitch_row), so the dialog spells neither the value nor
 *     the key, and says why it is disabled when the dictionary is absent.
 */
#include "settingsdialog.h"

#include "config.h"
#include "keybinding.h"
#include "log.h"
#include "settings.h"
#include "settingsrows.h"
#include "configchannel.h"
#include "../../common/config/hunmin_config.h"
#include "../../common/candidate/candidate_select_keys.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <ctffunc.h>
#include <dwmapi.h>
#include <imm.h>
#include <msctf.h>
#include <string>
#include <vector>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "UxTheme.lib")

/* Control ids (the in-memory template declares the same ids). */
#define IDC_HANGUL_LIST 1001
#define IDC_LATIN_LIST 1002
#define IDC_TOGGLE_EDIT 1003
#define IDC_FEATURE_ROW 1004
#define IDC_HANJA_EDIT 1005
#define IDC_TOGGLE_CAPTURE 1006
#define IDC_HANJA_CAPTURE 1007
#define IDC_COMMIT_LIST 1008
#define IDC_SPECIAL_AUTO 1009
#define IDC_SPECIAL_VOICE 1010
#define IDC_HINT_HANJA 2002
#define IDC_HINT_TOGGLE 2001
/* #498/FE26 extended rows (WinUI parity, dynamically created in a second
 * column so the in-memory template stays unchanged). */
#define IDC_CAND_SHOWN 3001
#define IDC_CAND_LIST 3002
#define IDC_CAND_EXACT 3003
#define IDC_CAND_MARGIN 3004
#define IDC_CAND_DIST0 3005
#define IDC_CAND_SUPPRESS 3006
#define IDC_CAND_RADIUS 3007
#define IDC_SELECT_KEYS 3008
#define IDC_SUGGESTION 3009
#define IDC_SUGGESTION_RESET 3010
#define IDC_RESET_DEFAULTS 3011
#define IDC_SELECT_RANK_BASE 3100
#define IDC_SELECT_CAPTURE_BASE 3110
#define IDC_SELECT_LABEL_BASE 3120
#define IDC_ROW_STATUS 3130
static std::string canonicalTokenForVk(unsigned vk, unsigned mods);
static int captureButtonForTarget(int target);

/* UTF-8 (the data files' encoding) to wide, for a Win32 control. */
static std::wstring utf8ToWide(const char *s) {
    int wlen = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (wlen <= 1)
        return std::wstring();
    std::wstring out((size_t)wlen - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], wlen);
    return out;
}

/* Wide control text to the store's byte string: the grammar ("v1:...") is
 * pure ASCII, so CP_ACP round-trips everything the dialog can produce. */
static std::string wideToStore(const std::wstring &w) {
    if (w.empty())
        return std::string();
    int alen = WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out;
    if (alen > 0) {
        out.resize((size_t)alen);
        WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), &out[0], alen, nullptr, nullptr);
    }
    return out;
}

/* ---- the modal dialog, template built in memory ---- */

struct SettingsState {
    hunmin_ctx *ctx = nullptr;
    HunminTsfConfig cfg = {};
    /* #498/FE26: the loaded base snapshot; Apply writes only changed fields
     * under the serialized mutex (merge, never clobbers concurrent edits). */
    HunminTsfConfig baseCfg = {};
    std::vector<HunminTsfLayoutRow> hangulRows;
    std::vector<HunminTsfLayoutRow> latinRows;
    int hangulSel = -1; /* row index preselected; vector index == combo index */
    int latinSel = -1;
    /* The automatic-switch row (issue #175), derived from the engine before the
     * dialog opens; the checkbox shows its label/state and Apply writes it. */
    HunminTsfAutoswitchRow featureRow = {};
    /* The ids, in display order: the OK handler needs the id the user
     * picked, and CBS without sort keeps the added order. */
    bool applied = false;
    /* Key-capture mode (WinUI 3 parity): 0 = idle, else the id of the edit
     * the next recorded chord fills (IDC_TOGGLE_EDIT / IDC_HANJA_EDIT).
     * The dialog's own WM_KEYDOWN/WM_SYSKEYDOWN owns the keys while set. */
    int captureTarget = 0;
    /* Windows 11 look-and-feel state (measured HRESULTs land in the log). */
    bool dark = false;
    HFONT font = nullptr; /* the Segoe UI Variable upgrade, owned */
    HBRUSH editBrush = nullptr; /* dark edit-field background */
    HBRUSH darkBgBrush = nullptr; /* dark text/label paint support */
    HRESULT hrCorner = E_FAIL;
    HRESULT hrDark = E_FAIL;
    HRESULT hrExtend = E_FAIL;
    HRESULT hrBackdrop = E_FAIL;
};

/* In-memory dialog templates are a WORD stream: DWORD alignment == even
 * WORD index. Writers below; each item's fields exactly as the DLGTEMPLATE
 * / DLGITEMTEMPLATE structures in the Windows SDK lay out. */
static void w32(std::vector<WORD> &t, DWORD v) {
    t.push_back((WORD)(v & 0xFFFF));
    t.push_back((WORD)(v >> 16));
}
static void wstr(std::vector<WORD> &t, const wchar_t *s) {
    while (*s)
        t.push_back((WORD)*s++);
    t.push_back(0);
}
static void walign(std::vector<WORD> &t) {
    if (t.size() & 1)
        t.push_back(0);
}

/* 0xFFFF-escaped predefined class atoms (winuser.h CreateDialogIndirect
 * note): Button 0x80, Edit 0x81, Static 0x82, ComboBox 0x85. */
#define ATOM_BUTTON 0x80
#define ATOM_EDIT 0x81
#define ATOM_STATIC 0x82
#define ATOM_COMBOBOX 0x85

static void addItem(std::vector<WORD> &t, DWORD style, DWORD exStyle, WORD x, WORD y, WORD cx, WORD cy, WORD id, WORD atom, const wchar_t *title) {
    walign(t);
    w32(t, style);
    w32(t, exStyle);
    t.push_back(x);
    t.push_back(y);
    t.push_back(cx);
    t.push_back(cy);
    t.push_back(id);
    t.push_back(0xFFFF);
    t.push_back(atom);
    wstr(t, title);
    t.push_back(0); /* cdData: no creation data */
}

/* The dialog: 216x164 dialog units. Korean strings use L'\uXXXX' escapes
 * because MSVC reads this TU under the ANSI codepage (949). */
#define TITLE_HANGUL L"\uD55C\uAE00 \uC790\uD310" /* hangul layout */
#define TITLE_LATIN L"\uC601\uBB38 \uC790\uD310" /* latin layout */
#define TITLE_TOGGLE L"\uD55C/\uC605 \uC804\uD658 \uD0A4 \uBAA9\uB85D" /* toggle key list */
#define HINT_TOGGLE L"\uC608: v1:165:0;v1:32:1" /* e.g. */
#define TITLE_HANJA L"\uD55C\uC790 \uD0A4" /* 한자 키 — the candidate-window key label */
#define HINT_HANJA L"\uC608: v1:25:0" /* e.g.: v1:25:0 (25 = the Hanja key, the default) */
#define TITLE_COMMIT L"\uCEE4\uBC0B \uB2E8\uC704" /* 커밋 단위 — when text reaches the document */
#define COMMIT_WORD_ROW L"\uB2E8\uC5B4 \uB2E8\uC704 (\uD55C \uBC88\uC5D0)" /* 단어 단위 (한 번에) */
#define COMMIT_SYL_ROW L"\uC74C\uC808 \uB2E8\uC704" /* 음절 단위 */
#define TITLE_SPECIAL L"\uD2B9\uC218 \uAE30\uB2A5 \uC218\uC815\uC790 (\uD55C/\uC601 \uD0A4\uC640 \uD568\uAED8)" /* 특수 기능 수정자 (한/영 키와 함께) */
/* The special-function modifier choices (#375). Index 0 stores nothing, so the
 * engine's shipped default stays in force; the rest are hunmin.h HUNMIN_MOD_*
 * bits. The dialog never spells a default chord. */
static const unsigned kSpecialChoiceMods[6] = {0u, HUNMIN_MOD_CTRL, HUNMIN_MOD_ALT, HUNMIN_MOD_SHIFT,
                                               HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT, HUNMIN_MOD_GUI};
static const wchar_t *const kSpecialChoiceLabels[6] = {L"\uAE30\uBCF8\uAC12", L"Ctrl", L"Alt", L"Shift", L"Ctrl+Alt", L"Win"};
/* The capture button's two labels (WinUI 3의 key-capture flow, interim
 * dialog parity): idle = click me; capturing = the next key records.
 * Escapes, not literals: MSVC reads this TU under the ANSI codepage (949). */
#define CAPTURE_PROMPT_IDLE L"\uD0A4 \uC785\uB825" /* 키 입력 */
#define CAPTURE_PROMPT_ACTIVE L"\uD0A4\uB974 \uB204\uB974\uC138\uC694\u2026 (ESC \uCDE8\uC18C)" /* 키를 누르세요… (ESC 취소) */

static std::vector<WORD> buildDialogTemplate() {
    std::vector<WORD> t;
    /* WS_VISIBLE is REQUIRED here, measured (2026-10-18, defect "the dialog
     * opens but shows nothing"): without it the modal dialog's window is
     * created visible=0 at WM_INITDIALOG and STAYS invisible for its whole
     * lifetime on this host — the user sees nothing. The About-dialog-boxes
     * doc claims the system "always displays a modal dialog box regardless
     * of whether the dialog box template specifies the WS_VISIBLE style"
     * (learn.microsoft.com win32 dlgbox about-dialog-boxes, owner section);
     * this host contradicts it under rundll32 with no owner, and the
     * template bit is what the docs say applies when the claim does not.
     * DS_CENTER centres the ownerless launcher window. */
    w32(t, DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE);
    w32(t, 0); /* exStyle */
    const size_t cditOff = t.size();
    t.push_back(0); /* cdit, patched below */
    t.push_back(0); /* x */
    t.push_back(0); /* y */
    t.push_back(200);
    t.push_back(210);
    t.push_back(0); /* menu: none */
    t.push_back(0); /* class: standard dialog */
    wstr(t, L"Hunmin settings");
    t.push_back(9); /* DS_SETFONT needs this size word, then the face */
    wstr(t, L"Segoe UI");
    /* Compact grid, tightened twice after the user's live run ("spacing
     * between widgets is too big"): 200x150 dlu, rows 13-14 dlu apart,
     * edit->hint 2 dlu. The 키 입력 button beside each key field enters the
     * capture mode (WinUI 3 parity: press the chord, the dialog records
     * it; ESC cancels). */
    addItem(t, WS_CHILD | WS_VISIBLE | WS_GROUP, 0, 10, 5, 86, 10, 0, ATOM_STATIC, TITLE_HANGUL);
    addItem(t, WS_CHILD | WS_VISIBLE, 0, 106, 5, 86, 10, 0, ATOM_STATIC, TITLE_LATIN);
    /* Layout combo boxes, one per slot. */
    addItem(t, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 10, 15, 86, 56, IDC_HANGUL_LIST, ATOM_COMBOBOX, L"");
    addItem(t, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 106, 15, 86, 56, IDC_LATIN_LIST, ATOM_COMBOBOX, L"");
    /* The mode-toggle key list row. */
    addItem(t, WS_CHILD | WS_VISIBLE, 0, 10, 42, 140, 10, 0, ATOM_STATIC, TITLE_TOGGLE);
    addItem(t, WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 0, 10, 52, 150, 12, IDC_TOGGLE_EDIT, ATOM_EDIT, L"");
    addItem(t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 164, 52, 30, 12, IDC_TOGGLE_CAPTURE, ATOM_BUTTON, CAPTURE_PROMPT_IDLE);
    addItem(t, WS_CHILD | WS_VISIBLE, 0, 10, 66, 178, 10, IDC_HINT_TOGGLE, ATOM_STATIC, HINT_TOGGLE);
    /* The Hanja/candidate key row (issue #67): the key that opens the
     * candidate window, default the bare physical Hanja key. */
    addItem(t, WS_CHILD | WS_VISIBLE, 0, 10, 79, 140, 10, 0, ATOM_STATIC, TITLE_HANJA);
    addItem(t, WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 0, 10, 89, 150, 12, IDC_HANJA_EDIT, ATOM_EDIT, L"");
    addItem(t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 164, 89, 30, 12, IDC_HANJA_CAPTURE, ATOM_BUTTON, CAPTURE_PROMPT_IDLE);
    addItem(t, WS_CHILD | WS_VISIBLE, 0, 10, 103, 178, 10, IDC_HINT_HANJA, ATOM_STATIC, HINT_HANJA);
    /* The commit unit (issue #128): when the finished text reaches the
     * document. Same text either way, so this is a preference, not a mode. */
    addItem(t, WS_CHILD | WS_VISIBLE, 0, 10, 116, 140, 10, 0, ATOM_STATIC, TITLE_COMMIT);
    addItem(t, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 10, 126, 86, 56, IDC_COMMIT_LIST, ATOM_COMBOBOX, L"");
    /* The automatic-switch row (issue #175, ReqMode13 surface B): a CHECKBOX that
     * reads and writes the engine's one state. The label, the key it advertises
     * and whether the control is usable all come from
     * hunmin_tsf_autoswitch_row(), so the dialog never spells "Ctrl+한/영" and
     * never decides on its own that the feature is unavailable. */
    addItem(t, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 0, 6, 140, 186, 12, IDC_FEATURE_ROW, ATOM_BUTTON, L"");
    /* The special-function modifier rows (#375): a modifier held with the
     * configured 한/영 key carries the engine's function. The stored override
     * is preselected; index 0 (기본값) leaves the engine's default in force. */
    addItem(t, WS_CHILD | WS_VISIBLE | WS_GROUP, 0, 10, 154, 186, 10, 0, ATOM_STATIC, TITLE_SPECIAL);
    addItem(t, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 10, 164, 86, 56, IDC_SPECIAL_AUTO, ATOM_COMBOBOX, L"");
    addItem(t, WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 106, 164, 86, 56, IDC_SPECIAL_VOICE, ATOM_COMBOBOX, L"");
    /* OK / Cancel. */
    addItem(t, WS_CHILD | WS_VISIBLE | WS_GROUP | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 100, 194, 44, 12, IDOK, ATOM_BUTTON, L"OK");
    addItem(t, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 148, 194, 44, 12, IDCANCEL, ATOM_BUTTON, L"Cancel");
    /* The template declared exactly the items appended above: 8 statics +
     * 5 combos + 2 edits + 2 capture buttons + 1 checkbox + 2 buttons =
     * 20. (The count is derived from the add calls above; USER32 stops
     * parsing at cdit, so a wrong number here either truncates children or
     * reads garbage as the first item — the empty-dialog defect
     * instrumentation kept the initdialog kids count as the guard.) */
    t[cditOff] = 20;
    return t;
}

static int editInt(HWND h, int id, int def);

static std::wstring getEditText(HWND h, int id) {
    HWND c = GetDlgItem(h, id);
    int len = GetWindowTextLengthW(c);
    std::wstring s((size_t)len + 1, L'\0');
    GetWindowTextW(c, &s[0], len + 1);
    s.resize((size_t)len);
    return s;
}

static void applyAndClose(HWND h, SettingsState *s) {
    /* Layout selections: the vector index == the combo item index (the
     * combo was filled in vector order without sort). */
    int sel = (int)SendMessageW(GetDlgItem(h, IDC_HANGUL_LIST), CB_GETCURSEL, 0, 0);
    if (sel >= 0 && (size_t)sel < s->hangulRows.size())
        strncpy_s(s->cfg.hangulLayout, HUNMIN_TSF_LAYOUT_ID_CAP, s->hangulRows[(size_t)sel].id, _TRUNCATE);
    sel = (int)SendMessageW(GetDlgItem(h, IDC_LATIN_LIST), CB_GETCURSEL, 0, 0);
    if (sel >= 0 && (size_t)sel < s->latinRows.size())
        strncpy_s(s->cfg.latinLayout, HUNMIN_TSF_LAYOUT_ID_CAP, s->latinRows[(size_t)sel].id, _TRUNCATE);
    /* Commit unit (issue #128): index 0 is the buffered word, 1 the syllable. */
    sel = (int)SendMessageW(GetDlgItem(h, IDC_COMMIT_LIST), CB_GETCURSEL, 0, 0);
    strncpy_s(s->cfg.commitUnit, HUNMIN_TSF_COMMIT_UNIT_CAP, sel == 1 ? "syllable" : "word", _TRUNCATE);
    /* Toggle-key list, wide control text -> the store grammar. Fixed-cap
     * never truncates: a too-long list is exactly the store save's failure
     * path, surfaced below. */
    std::string keys = wideToStore(getEditText(h, IDC_TOGGLE_EDIT));
    if (keys.size() >= HUNMIN_TSF_TOGGLE_KEYS_CAP) {
        MessageBoxW(h, L"Toggle key list too long.", L"Hunmin settings", MB_OK | MB_ICONWARNING);
        return; /* stay on the dialog: the user fixes the value */
    }
    strncpy_s(s->cfg.toggleKeys, HUNMIN_TSF_TOGGLE_KEYS_CAP, keys.c_str(), _TRUNCATE);
    /* The candidate-window key (issue #67): ONE combo, same grammar. An
     * empty edit means "reset to the default" — the store save then writes
     * the default explicitly, so the resolved value always round-trips. */
    std::string hanjaKey = wideToStore(getEditText(h, IDC_HANJA_EDIT));
    if (hanjaKey.empty()) {
        HunminTsfConfig def;
        hunmin_tsf_config_load(nullptr, &def);
        hanjaKey = def.hanjaKey;
    }
    if (hanjaKey.size() >= HUNMIN_TSF_HANJA_KEY_CAP) {
        MessageBoxW(h, L"Hanja key binding too long.", L"Hunmin settings", MB_OK | MB_ICONWARNING);
        return; /* stay on the dialog: the user fixes the value */
    }
    strncpy_s(s->cfg.hanjaKey, HUNMIN_TSF_HANJA_KEY_CAP, hanjaKey.c_str(), _TRUNCATE);
    /* The automatic switch (issue #175): the checkbox writes the STORE's copy of
     * a state the engine owns; the adapter hands it to the layer on the next
     * Apply (hunmin_buffered_preedit_set_option), and the engine refuses it where
     * its data is absent either way. The control is disabled in that case, so a
     * refused ON is never recorded from here. */
    s->cfg.autoswitch = SendMessageW(GetDlgItem(h, IDC_FEATURE_ROW), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
    /* The special-function modifier overrides (#375): a non-default row is
     * stored as its "v1:<fn>:<mods>" entry; index 0 stores nothing, so the
     * engine's default stays in force. */
    {
        const int fns[2] = {HUNMIN_SPECIAL_AUTOSWITCH, HUNMIN_SPECIAL_VOICE};
        const int comboIds[2] = {IDC_SPECIAL_AUTO, IDC_SPECIAL_VOICE};
        std::string mods;
        for (int k = 0; k < 2; ++k) {
            const int sel = (int)SendMessageW(GetDlgItem(h, comboIds[k]), CB_GETCURSEL, 0, 0);
            if (sel <= 0 || sel >= 6)
                continue;
            char entry[32];
            snprintf(entry, sizeof entry, "%sv1:%d:%u", mods.empty() ? "" : ";", fns[k], kSpecialChoiceMods[sel]);
            mods += entry;
        }
        if (mods.size() >= HUNMIN_TSF_SPECIAL_MODS_CAP) {
            MessageBoxW(h, L"Special modifier list too long.", L"Hunmin settings", MB_OK | MB_ICONWARNING);
            return;
        }
        strncpy_s(s->cfg.specialMods, HUNMIN_TSF_SPECIAL_MODS_CAP, mods.c_str(), _TRUNCATE);
    }
    /* #498/FE26 extended rows. Dependency normalization: syllable commit
     * disables the automatic switch and its modifier. */
    if (GetDlgItem(h, IDC_CAND_SHOWN)) {
        s->cfg.candidateShownMax = editInt(h, IDC_CAND_SHOWN, s->cfg.candidateShownMax);
        if (s->cfg.candidateShownMax < 1) s->cfg.candidateShownMax = 1;
        if (s->cfg.candidateShownMax > 8) s->cfg.candidateShownMax = 8;
        s->cfg.candidateListMax = editInt(h, IDC_CAND_LIST, s->cfg.candidateListMax);
        if (s->cfg.candidateListMax < 0) s->cfg.candidateListMax = 0;
        if (s->cfg.candidateListMax > 16) s->cfg.candidateListMax = 16;
        s->cfg.candidateShowExact = SendMessageW(GetDlgItem(h, IDC_CAND_EXACT), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
        s->cfg.candidateMinMarginMilli = editInt(h, IDC_CAND_MARGIN, s->cfg.candidateMinMarginMilli);
        if (s->cfg.candidateMinMarginMilli < 0) s->cfg.candidateMinMarginMilli = 0;
        s->cfg.candidateGuardDist0 = SendMessageW(GetDlgItem(h, IDC_CAND_DIST0), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
        s->cfg.candidateGuardSuppressValid = SendMessageW(GetDlgItem(h, IDC_CAND_SUPPRESS), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
        s->cfg.candidateEditRadius = SendMessageW(GetDlgItem(h, IDC_CAND_RADIUS), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
        /* Per-rank selection-key rows -> shared codec validation. */
        hunmin_candidate_select_keys keys;
        memset(&keys, 0, sizeof keys);
        bool any_sk = false;
        for (int r = 0; r < 8; ++r) {
            std::string tok = wideToStore(getEditText(h, IDC_SELECT_RANK_BASE + r));
            if (tok.empty()) continue;
            any_sk = true;
            std::string one = tok;
            for (int k = 0; k < r; ++k) one += ",";
            /* parse a single token using the shared codec on a slot list */
            char full[HUNMIN_CANDIDATE_SELECT_KEYS_CAP] = {0};
            std::string slot = tok;
            hunmin_candidate_select_keys single;
            /* Build an 8-slot string with the token at rank r by reusing the
             * codec's parser on a constructed list. */
            std::string list;
            for (int k = 0; k < 8; ++k) {
                if (k) list += ",";
                if (k == r) list += tok;
            }
            if (!hunmin_candidate_select_keys_parse(list.c_str(), &single)) {
                MessageBoxW(h, L"Candidate selection key token is invalid or duplicated.",
                            L"Hunmin settings", MB_OK | MB_ICONWARNING);
                return;
            }
            keys.key[r] = single.key[r];
            keys.shift[r] = single.shift[r];
            (void)full; (void)one; (void)slot;
        }
        if (any_sk) {
            if (!hunmin_candidate_select_keys_format(&keys, s->cfg.candidateSelectKeys,
                                                     sizeof s->cfg.candidateSelectKeys)) {
                MessageBoxW(h, L"Candidate selection key list is invalid or duplicated.",
                            L"Hunmin settings", MB_OK | MB_ICONWARNING);
                return;
            }
            const char *owner = "";
            if (hunmin_tsf_selection_key_conflict(&s->cfg, s->cfg.candidateSelectKeys,
                                                  &owner) >= 0) {
                std::wstring msg = L"Candidate selection key conflicts with ";
                msg += utf8ToWide(owner);
                MessageBoxW(h, msg.c_str(), L"Hunmin settings", MB_OK | MB_ICONWARNING);
                return;
            }
        } else {
            strncpy_s(s->cfg.candidateSelectKeys, sizeof s->cfg.candidateSelectKeys,
                      HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT, _TRUNCATE);
        }
#ifdef HUNMIN_SUGGESTION_RECORD
        if (GetDlgItem(h, IDC_SUGGESTION))
            s->cfg.suggestionRecord =
                SendMessageW(GetDlgItem(h, IDC_SUGGESTION), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
#endif
    }
    if (strcmp(s->cfg.commitUnit, "syllable") == 0) {
        s->cfg.autoswitch = 0;
        /* Preserve stored AutoSwitchMod preference; the adapter renders it
         * unavailable with reason instead of clearing user data. */
    }
    if (hunmin_tsf_config_save_merge(HKEY_CURRENT_USER, &s->baseCfg, &s->cfg)) {
        s->applied = true;
        hunmin_logger.log("settings: saved hangul=%s latin=%s keys=%s hanja=%s autoswitch=%d\n", s->cfg.hangulLayout, s->cfg.latinLayout,
                          s->cfg.toggleKeys, s->cfg.hanjaKey, s->cfg.autoswitch);
        EndDialog(h, 1);
    } else {
        hunmin_logger.log("settings: save FAILED\n");
        /* The user's explicit Apply must never silently do nothing. */
        MessageBoxW(h, L"Failed to write the settings store.", L"Hunmin settings", MB_OK | MB_ICONWARNING);
    }
}

static void preselectCombo(HWND combo, const std::vector<HunminTsfLayoutRow> &rows, const char *storeId) {
    for (size_t i = 0; i < rows.size(); ++i) {
        if (strcmp(rows[i].id, storeId) == 0) {
            SendMessageW(combo, CB_SETCURSEL, (WPARAM)i, 0);
            return;
        }
    }
}

/* ---- Windows 11 look-and-feel (maintainer instruction) ----
 * Every DWM call's HRESULT is logged: on an older host a failure is the
 * measured, graceful degradation, not a silent lie (the maintainers'
 * honesty rule and the standalone dialog still works without any of it).
 * No frameworks: plain dwmapi + uxtheme calls (the headers are at the top). */

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 3
#endif
#ifndef DWMSBT_MICA
#define DWMSBT_MICA 2
#endif

static bool systemAppsDark(void) {
    /* HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize:
     * AppsUseLightTheme 1/absent = light, 0 = dark (the dialog follows the
     * system APP theme, like the Settings app's own dark rendering). */
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return false; /* absent key: treat as light (older hosts) */
    DWORD v = 1, type = 0, size = sizeof(v);
    RegQueryValueExW(k, L"AppsUseLightTheme", nullptr, &type, (BYTE *)&v, &size);
    RegCloseKey(k);
    return v == 0;
}

static bool fontFaceExists(const wchar_t *face) {
    struct Ctx {
        const wchar_t *face;
        bool found;
    } ctx = {face, false};
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(
        dc, &lf,
        [](const LOGFONTW *plf, const TEXTMETRICW *, DWORD, LPARAM lp) -> int {
            auto *c = (Ctx *)lp;
            if (_wcsicmp(plf->lfFaceName, c->face) == 0) {
                c->found = true;
                return 0;
            }
            return 1;
        },
        (LPARAM)&ctx, 0);
    ReleaseDC(nullptr, dc);
    return ctx.found;
}

static void setChildFont(HWND h, HFONT f) {
    for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        SendMessageW(c, WM_SETFONT, (WPARAM)f, MAKELPARAM(TRUE, 0));
}

static void applyWindows11Look(HWND h, SettingsState *s) {
    s->dark = systemAppsDark();
    /* Theme constants for the control theming (attributes measured against
     * the 10.0.26100 SDK's dwmapi.h; the value written is what lands). */
    DWORD attr = 0;
    HRESULT hr = E_FAIL;
    /* dark mode: attribute 20 first, 19 the pre-22H2 constant */
    attr = s->dark ? 1 : 0;
    hr = DwmSetWindowAttribute(h, DWMWA_USE_IMMERSIVE_DARK_MODE, &attr, sizeof(attr));
    s->hrDark = hr;
    if (FAILED(hr))
        s->hrDark = DwmSetWindowAttribute(h, 19, &attr, sizeof(attr));
    /* rounded corners */
    attr = DWMWCP_ROUND;
    s->hrCorner = DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE, &attr, sizeof(attr));
    /* The Mica backdrop is GONE. Measured 2026-10-18 (defect "the dialog is
     * empty"): with DwmExtendFrameIntoClientArea(-1) + DWMSBT_MICA the
     * client is the DWM-composed surface and the dialog's own controls
     * render ghost-white over it in light mode — the dialog reads as
     * empty to the user (the PrintWindow capture proved contrasting text
     * does not survive the backdrop). The interim dialog exists as a
     * fallback surface; readability beats the Windows-11 look, which stays
     * the ruled settings-ui exe's job. What remains of the look: rounded
     * corners and, in dark mode, the dark title bar + dark child themes.
     * WM_ERASEBKGND (below) now paints a solid mode brush instead of
     * letting the backdrop show through. */
    if (s->dark) {
        const int ids[] = {IDC_HANGUL_LIST, IDC_LATIN_LIST, IDC_TOGGLE_EDIT, IDC_HANJA_EDIT, IDC_FEATURE_ROW};
        for (int id : ids) {
            HWND c = GetDlgItem(h, id);
            if (c)
                SetWindowTheme(c, L"DarkMode_Explorer", nullptr);
        }
        s->editBrush = CreateSolidBrush(RGB(32, 32, 32));
        s->darkBgBrush = CreateSolidBrush(RGB(43, 43, 43)); /* no-Mica fallback fill */
    }
    /* Font: the template's Segoe UI is the fallback base; upgrade to the
     * Windows 11 Segoe UI Variable Display when it is installed. */
    HFONT base = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    LOGFONTW lf = {};
    if (base)
        GetObjectW(base, sizeof(lf), &lf);
    const wchar_t *want = fontFaceExists(L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : L"Segoe UI";
    wchar_t have[LF_FACESIZE] = {0};
    wcscpy_s(have, lf.lfFaceName);
    if (_wcsicmp(have, want) != 0) {
        wcscpy_s(lf.lfFaceName, want);
        HFONT nf = CreateFontIndirectW(&lf);
        if (nf) {
            setChildFont(h, nf);
            s->font = nf; /* deleted on WM_DESTROY (dialog-owned) */
        }
    }
    hunmin_logger.log("settings w11: dark=%d corner=0x%lX darkAttr=0x%lX font=%ls\n", (int)s->dark, (unsigned long)s->hrCorner,
                      (unsigned long)s->hrDark, want);
}

/* ---- the key-capture hook (the maintainer instruction: set combinations
 * by pressing keys). The WM_KEYDOWN route was measured dead in this modal
 * dialog on this host — the build shows this hemmed untouchable — so the
 * recorder is a thread WH_KEYBOARD hook, which sees the TRUE physical VKs
 * before any IME processing (the physical 한/Hanja keys arrive as their
 * real VK here, not VK_PROCESSKEY). Keydown commits, chordless ESC
 * cancels, modifier-only keys stay armed; the hook swallows every
 * keyboard event while armed, so the IME cannot compose through the
 * capture. ---- */
static HHOOK g_captureHook = nullptr;
static HWND g_captureDlg = nullptr;

static bool captureIsModifier(WPARAM vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_MENU ||
           vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_NUMLOCK;
}

/* Record the chord into the armed row and stand down. */
static void recordCapturedChord(HWND h, SettingsState *s, WPARAM vk) {
    unsigned mods = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        mods |= HUNMIN_TSF_KEYMOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        mods |= HUNMIN_TSF_KEYMOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000)
        mods |= HUNMIN_TSF_KEYMOD_ALT;
    char combo[24];
    snprintf(combo, sizeof combo, "v1:%lu:%u", (unsigned long)vk, mods);
    HWND edit = GetDlgItem(h, s->captureTarget);
    if (edit && s->captureTarget >= IDC_SELECT_RANK_BASE &&
        s->captureTarget < IDC_SELECT_RANK_BASE + 8) {
        const std::string tok = canonicalTokenForVk((unsigned)vk, mods);
        if (!tok.empty()) {
            std::wstring w(tok.begin(), tok.end());
            SetWindowTextW(edit, w.c_str());
        }
    } else if (edit) {
        if (s->captureTarget == IDC_TOGGLE_EDIT) {
            /* The toggle row is a LIST: the chord APPENDS, unless the
             * exact entry is already there (grammar
             * "v1:<vk>:<mods>;..."). */
            std::string keys = wideToStore(getEditText(h, IDC_TOGGLE_EDIT));
            if (keys.find(combo) == std::string::npos) {
                if (!keys.empty())
                    keys += ";";
                keys += combo;
            }
            std::wstring w(keys.begin(), keys.end());
            SetWindowTextW(edit, w.c_str());
        } else {
            /* The Hanja row is ONE binding: the chord REPLACES. */
            std::wstring w(combo, combo + strlen(combo));
            SetWindowTextW(edit, w.c_str());
        }
        hunmin_logger.log("settings: captured %s into %d\n", combo, s->captureTarget);
    }
    if (g_captureHook) {
        UnhookWindowsHookEx(g_captureHook);
        g_captureHook = nullptr;
    }
    if (const int bid = captureButtonForTarget(s->captureTarget))
        SetWindowTextW(GetDlgItem(h, bid), CAPTURE_PROMPT_IDLE);
    s->captureTarget = 0;
}

/* Cancel: the button label restores, the edit keeps whatever it had. */
static void recordCapturedAbort(HWND h, SettingsState *s) {
    hunmin_logger.log("settings: capture cancelled\n");
    if (g_captureHook) {
        UnhookWindowsHookEx(g_captureHook);
        g_captureHook = nullptr;
    }
    if (const int bid = captureButtonForTarget(s->captureTarget))
        SetWindowTextW(GetDlgItem(h, bid), CAPTURE_PROMPT_IDLE);
    s->captureTarget = 0;
}

static LRESULT CALLBACK captureKeyHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_captureDlg) {
        auto *s = (SettingsState *)GetWindowLongPtrW(g_captureDlg, GWLP_USERDATA);
        if (s && s->captureTarget != 0) {
            WPARAM vk = wp;
            bool up = (lp & (1u << 31)) != 0;
            bool chord = (GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000);
            if (!up && vk == VK_ESCAPE && !chord) {
                recordCapturedAbort(g_captureDlg, s);
                return 1;
            }
            if (!up && !captureIsModifier(vk)) {
                recordCapturedChord(g_captureDlg, s, vk);
                return 1;
            }
            /* keyups and modifier keydowns: swallowed, capture stays armed */
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

/* Arm: install the hook and paint the prompt onto the targeted button. */
static void RecordCapturedChordArm(HWND h, SettingsState *s) {
    if (s->captureTarget == 0)
        return;
    g_captureDlg = h;
    if (!g_captureHook)
        g_captureHook = SetWindowsHookExW(WH_KEYBOARD, captureKeyHook, nullptr, GetCurrentThreadId());
    if (const int bid = captureButtonForTarget(s->captureTarget))
        SetWindowTextW(GetDlgItem(h, bid), CAPTURE_PROMPT_ACTIVE);
    hunmin_logger.log("settings: hook capture armed target=%d hook=%p\n", s->captureTarget, (void *)g_captureHook);
}

static HWND makeChild(HWND h, const wchar_t *cls, const wchar_t *text, DWORD style,
                      int x, int y, int w, int ht, int id) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, ht, h,
                           (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
}

static int editInt(HWND h, int id, int def) {
    std::wstring w = getEditText(h, id);
    if (w.empty()) return def;
    return _wtoi(w.c_str());
}

static void setEditInt(HWND h, int id, int v) {
    wchar_t buf[32];
    _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%d", v);
    SetWindowTextW(GetDlgItem(h, id), buf);
}

/* Canonical token for a captured key chord (shared codec grammar). */
static std::string canonicalTokenForVk(unsigned vk, unsigned mods) {
    if (mods & ~HUNMIN_TSF_KEYMOD_SHIFT) return std::string();
    const bool shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) != 0;
    char buf[24] = {0};
    if (vk >= 0x70 && vk <= 0x7B) {
        snprintf(buf, sizeof buf, "%sF%u", shift ? "Shift+" : "", (unsigned)(vk - 0x70 + 1));
        return buf;
    }
    int base = 0;
    if (vk >= 'A' && vk <= 'Z') base = (int)(vk + ('a' - 'A'));
    else if ((vk >= 'a' && vk <= 'z') || (vk >= '0' && vk <= '9') || vk == 0x20) base = (int)vk;
    else {
        switch (vk) {
        case 0xBA: base = ';'; break;
        case 0xBB: base = '='; break;
        case 0xBC: base = ','; break;
        case 0xBD: base = '-'; break;
        case 0xBE: base = '.'; break;
        case 0xBF: base = '/'; break;
        case 0xC0: base = '`'; break;
        case 0xDB: base = '['; break;
        case 0xDC: base = '\\'; break;
        case 0xDD: base = ']'; break;
        case 0xDE: base = '\''; break;
        default: break;
        }
    }
    if (!base) return std::string();
    snprintf(buf, sizeof buf, "%sU+%04X", shift ? "Shift+" : "", base);
    return buf;
}

static int captureButtonForTarget(int target) {
    if (target == IDC_TOGGLE_EDIT) return IDC_TOGGLE_CAPTURE;
    if (target == IDC_HANJA_EDIT) return IDC_HANJA_CAPTURE;
    if (target >= IDC_SELECT_RANK_BASE && target < IDC_SELECT_RANK_BASE + 8)
        return IDC_SELECT_CAPTURE_BASE + (target - IDC_SELECT_RANK_BASE);
    return 0;
}

static std::string rowStatusText(HWND h, SettingsState *s) {
    std::string out;
    const char *ids[32];
    const int n = hunmin_tsf_hoststate_row_ids(ids, 32);
    const char *freshNames[] = {"live", "absent", "stale", "pending", "disagreement"};
    char line[320];
    for (int i = 0; i < n; ++i) {
        const int idx = hunmin_config_index(ids[i]);
        const hunmin_cfg_option *o = hunmin_config_by_index(idx);
        if (!o) continue;
        int iv = 0;
        const char *sv = "";
        std::string sval;
        if (idx == HUNMIN_CFG_OPT_HANGUL_LAYOUT) sv = s->cfg.hangulLayout;
        else if (idx == HUNMIN_CFG_OPT_LATIN_LAYOUT) sv = s->cfg.latinLayout;
        else if (idx == HUNMIN_CFG_OPT_COMMIT_UNIT) sv = s->cfg.commitUnit;
        else if (idx == HUNMIN_CFG_OPT_AUTOSWITCH) iv = s->cfg.autoswitch;
        else if (idx == HUNMIN_CFG_OPT_LANGUAGE_KEYS) sv = s->cfg.toggleKeys;
        else if (idx == HUNMIN_CFG_OPT_HANJA_KEY) sv = s->cfg.hanjaKey;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX) iv = s->cfg.candidateShownMax;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_MAX) {
            iv = hunmin_config_candidate_list_max_effective(s->cfg.candidateListMax > 0,
                s->cfg.candidateListMax, s->cfg.candidateShownMax);
        }
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT) iv = s->cfg.candidateShowExact;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI) iv = s->cfg.candidateMinMarginMilli;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0) iv = s->cfg.candidateGuardDist0;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID) iv = s->cfg.candidateGuardSuppressValid;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS) iv = s->cfg.candidateEditRadius;
        else if (idx == HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS) sv = s->cfg.candidateSelectKeys;
        else if (idx == HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED) iv = s->cfg.suggestionRecord;
        HunminTsfRowState rs;
        hunmin_tsf_settings_row_state(HKEY_CURRENT_USER, s->ctx, &s->cfg, idx, iv, sv, &rs);
        const char *fresh = (rs.freshness >= 0 && rs.freshness <= 4) ? freshNames[rs.freshness] : "?";
        if (o->type == HUNMIN_CFG_TYPE_INT || o->type == HUNMIN_CFG_TYPE_BOOL)
            snprintf(line, sizeof line, "%s: eff=%d status=%d reason=%s source=%d [%s]\n",
                     ids[i], rs.effective_int, rs.status, rs.reason_code, rs.source, fresh);
        else
            snprintf(line, sizeof line, "%s: eff=%s status=%d reason=%s source=%d [%s]\n",
                     ids[i], rs.effective[0] ? rs.effective : "(default)", rs.status,
                     rs.reason_code, rs.source, fresh);
        out += line;
    }
    (void)h;
    return out;
}

static std::string specialModPreview(const char *mods, int fn) {
    if (!mods || !*mods) return "";
    const char *p = mods;
    while (*p) {
        const char *end = strchr(p, ';');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        char entry[64];
        if (len < sizeof entry) {
            memcpy(entry, p, len);
            entry[len] = '\0';
            unsigned f = 0, m = 0;
            if (sscanf(entry, "v1:%u:%u", &f, &m) == 2 && (int)f == fn) {
                if (m == HUNMIN_MOD_CTRL) return "ctrl";
                if (m == HUNMIN_MOD_ALT) return "alt";
                if (m == HUNMIN_MOD_SHIFT) return "shift";
                if (m == (HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT)) return "ctrl+alt";
                if (m == HUNMIN_MOD_GUI) return "super";
                return "";
            }
        }
        if (!end) break;
        p = end + 1;
    }
    return "";
}

/* Apply the shared evaluator/HostState dependency states to the dialog's
 * controls: disable unsupported/unavailable rows and show the reason in the
 * per-row status box (never present a stored preference as active). */
static void refreshDialogDependencies(HWND h, SettingsState *s) {
    if (!s) return;
    auto evalCtlMap = [&](int optId, int ctlId, int iv, const char *sv,
                          const wchar_t *baseLabel) {
        HWND c = GetDlgItem(h, ctlId);
        if (!c) return;
        HunminTsfRowState rs;
        hunmin_tsf_settings_row_state(HKEY_CURRENT_USER, s->ctx, &s->cfg, optId, iv, sv, &rs);
        const bool enabled = rs.status == HUNMIN_CFG_STATUS_OK ||
                             rs.status == HUNMIN_CFG_STATUS_MASKED ||
                             rs.status == HUNMIN_CFG_STATUS_CLAMPED;
        EnableWindow(c, enabled ? TRUE : FALSE);
        if (baseLabel && ctlId >= IDC_SELECT_LABEL_BASE && ctlId < IDC_SELECT_LABEL_BASE + 8) {
            wchar_t text[160];
            if (enabled)
                _snwprintf_s(text, _countof(text), _TRUNCATE, L"%ls", baseLabel);
            else
                _snwprintf_s(text, _countof(text), _TRUNCATE, L"%ls (disabled: %hs)",
                             baseLabel, rs.reason_code[0] ? rs.reason_code : "unavailable");
            SetWindowTextW(c, text);
        }
    };
    /* Dependency-gated rows. */
    evalCtlMap(HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, IDC_SPECIAL_VOICE, 0,
               specialModPreview(s->cfg.specialMods, HUNMIN_SPECIAL_VOICE).c_str(), nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, IDC_SPECIAL_AUTO, 0,
               specialModPreview(s->cfg.specialMods, HUNMIN_SPECIAL_AUTOSWITCH).c_str(), nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, IDC_CAND_SHOWN,
               editInt(h, IDC_CAND_SHOWN, s->cfg.candidateShownMax), "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_MAX, IDC_CAND_LIST,
               editInt(h, IDC_CAND_LIST, s->cfg.candidateListMax), "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, IDC_CAND_EXACT,
               SendMessageW(GetDlgItem(h, IDC_CAND_EXACT), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0,
               "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI, IDC_CAND_MARGIN,
               editInt(h, IDC_CAND_MARGIN, s->cfg.candidateMinMarginMilli), "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, IDC_CAND_DIST0,
               SendMessageW(GetDlgItem(h, IDC_CAND_DIST0), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0,
               "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID, IDC_CAND_SUPPRESS,
               SendMessageW(GetDlgItem(h, IDC_CAND_SUPPRESS), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0,
               "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS, IDC_CAND_RADIUS,
               SendMessageW(GetDlgItem(h, IDC_CAND_RADIUS), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0,
               "", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_AUTOSWITCH, IDC_FEATURE_ROW, s->cfg.autoswitch, "", nullptr);
#ifdef HUNMIN_SUGGESTION_RECORD
    evalCtlMap(HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, IDC_SUGGESTION,
               SendMessageW(GetDlgItem(h, IDC_SUGGESTION), BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0,
               "", nullptr);
#endif
    /* Selection-key ranks: evaluate availability and shown-rank gate. */
    HunminTsfRowState sk;
    std::string joined = s->cfg.candidateSelectKeys;
    hunmin_tsf_settings_row_state(HKEY_CURRENT_USER, s->ctx, &s->cfg,
                                  HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, 0, joined.c_str(), &sk);
    const bool skEnabled = sk.status == HUNMIN_CFG_STATUS_OK ||
                           sk.status == HUNMIN_CFG_STATUS_MASKED ||
                           sk.status == HUNMIN_CFG_STATUS_CLAMPED;
    const int shown = editInt(h, IDC_CAND_SHOWN, s->cfg.candidateShownMax);
    for (int r = 0; r < 8; ++r) {
        const int eid = IDC_SELECT_RANK_BASE + r;
        const int bid = IDC_SELECT_CAPTURE_BASE + r;
        const int lid = IDC_SELECT_LABEL_BASE + r;
        HWND e = GetDlgItem(h, eid);
        HWND b = GetDlgItem(h, bid);
        HWND l = GetDlgItem(h, lid);
        const bool rankOk = skEnabled && r < shown;
        if (e) EnableWindow(e, rankOk ? TRUE : FALSE);
        if (b) EnableWindow(b, rankOk ? TRUE : FALSE);
        if (l) {
            wchar_t text[160];
            const char *why = !skEnabled ? (sk.reason_code[0] ? sk.reason_code : "unavailable")
                                         : (r >= shown ? "rank-outside-shown-max" : "");
            if (*why)
                _snwprintf_s(text, _countof(text), _TRUNCATE, L"Rank %d (disabled: %hs)", r, why);
            else
                _snwprintf_s(text, _countof(text), _TRUNCATE, L"Rank %d", r);
            SetWindowTextW(l, text);
        }
    }
    /* Static rows: evaluate/disable only if unavailable or refused; status box
     * always reports their HostState/evaluator state. */
    evalCtlMap(HUNMIN_CFG_OPT_HANGUL_LAYOUT, IDC_HANGUL_LIST, 0, s->cfg.hangulLayout, nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_LATIN_LAYOUT, IDC_LATIN_LIST, 0, s->cfg.latinLayout, nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_COMMIT_UNIT, IDC_COMMIT_LIST, 0,
               strcmp(s->cfg.commitUnit, "syllable") == 0 ? "syllable" : "word", nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_HANJA_KEY, IDC_HANJA_EDIT, 0, s->cfg.hanjaKey, nullptr);
    evalCtlMap(HUNMIN_CFG_OPT_LANGUAGE_KEYS, IDC_TOGGLE_EDIT, 0, s->cfg.toggleKeys, nullptr);
    if (HWND st = GetDlgItem(h, IDC_ROW_STATUS)) {
        std::wstring ws = utf8ToWide(rowStatusText(h, s).c_str());
        SetWindowTextW(st, ws.c_str());
    }
}

static void buildExtendedControls(HWND h, SettingsState *s) {
    RECT rc = {};
    GetWindowRect(h, &rc);
    SetWindowPos(h, nullptr, 0, 0, (rc.right - rc.left) + 560, (rc.bottom - rc.top) + 190,
                 SWP_NOMOVE | SWP_NOZORDER);
    const int lx = 330, cx = 500;
    int y = 14;
    auto label = [&](const wchar_t *t) {
        makeChild(h, L"STATIC", t, 0, lx, y, 260, 14, 0);
    };
    label(L"Candidate shown max (1..8)");
    makeChild(h, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, cx, y, 60, 18, IDC_CAND_SHOWN);
    setEditInt(h, IDC_CAND_SHOWN, s->cfg.candidateShownMax);
    y += 24;
    label(L"Candidate list max (0=auto, 1..16)");
    makeChild(h, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, cx, y, 60, 18, IDC_CAND_LIST);
    setEditInt(h, IDC_CAND_LIST, s->cfg.candidateListMax);
    y += 24;
    makeChild(h, L"BUTTON", L"Show exact typed entry", BS_AUTOCHECKBOX | WS_TABSTOP, lx, y, 240, 18, IDC_CAND_EXACT);
    SendMessageW(GetDlgItem(h, IDC_CAND_EXACT), BM_SETCHECK, s->cfg.candidateShowExact ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 24;
    label(L"Candidate min margin (ms)");
    makeChild(h, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, cx, y, 100, 18, IDC_CAND_MARGIN);
    setEditInt(h, IDC_CAND_MARGIN, s->cfg.candidateMinMarginMilli);
    y += 24;
    makeChild(h, L"BUTTON", L"Guard dist0", BS_AUTOCHECKBOX | WS_TABSTOP, lx, y, 240, 18, IDC_CAND_DIST0);
    SendMessageW(GetDlgItem(h, IDC_CAND_DIST0), BM_SETCHECK, s->cfg.candidateGuardDist0 ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 22;
    makeChild(h, L"BUTTON", L"Guard suppress valid", BS_AUTOCHECKBOX | WS_TABSTOP, lx, y, 240, 18, IDC_CAND_SUPPRESS);
    SendMessageW(GetDlgItem(h, IDC_CAND_SUPPRESS), BM_SETCHECK, s->cfg.candidateGuardSuppressValid ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 22;
    makeChild(h, L"BUTTON", L"Edit radius 1", BS_AUTOCHECKBOX | WS_TABSTOP, lx, y, 240, 18, IDC_CAND_RADIUS);
    SendMessageW(GetDlgItem(h, IDC_CAND_RADIUS), BM_SETCHECK, s->cfg.candidateEditRadius ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 24;
    /* #308/FE26 per-rank selection-key capture rows 0..7 (shared codec grammar). */
    label(L"Candidate selection keys (per shown rank)");
    y += 16;
    hunmin_candidate_select_keys parsed;
    const bool valid = hunmin_candidate_select_keys_parse(s->cfg.candidateSelectKeys, &parsed);
    for (int r = 0; r < 8; ++r) {
        int ry = y + r * 22;
        makeChild(h, L"STATIC", L"Rank", 0, lx, ry + 2, 130, 16, IDC_SELECT_LABEL_BASE + r);
        std::wstring tok;
        if (valid && parsed.key[r] != 0) {
            hunmin_candidate_select_keys one;
            memset(&one, 0, sizeof one);
            one.key[0] = parsed.key[r];
            one.shift[0] = parsed.shift[r];
            char fbuf[HUNMIN_CANDIDATE_SELECT_KEYS_CAP] = {0};
            if (hunmin_candidate_select_keys_format(&one, fbuf, sizeof fbuf)) {
                /* format expects 8 comma-separated slots; take first token only */
                const char *comma = strchr(fbuf, ',');
                if (comma) *((char *)comma) = '\0';
                tok = utf8ToWide(fbuf);
            }
        }
        makeChild(h, L"EDIT", tok.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                  lx + 140, ry, 120, 18, IDC_SELECT_RANK_BASE + r);
        makeChild(h, L"BUTTON", L"Input", BS_PUSHBUTTON | WS_TABSTOP,
                  lx + 266, ry, 54, 18, IDC_SELECT_CAPTURE_BASE + r);
    }
    y += 8 * 22 + 6;
#ifdef HUNMIN_SUGGESTION_RECORD
    makeChild(h, L"BUTTON", L"Record suggestions (opt-in)", BS_AUTOCHECKBOX | WS_TABSTOP, lx, y, 240, 18, IDC_SUGGESTION);
    SendMessageW(GetDlgItem(h, IDC_SUGGESTION), BM_SETCHECK, s->cfg.suggestionRecord ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 26;
    makeChild(h, L"BUTTON", L"Reset suggestion record", BS_PUSHBUTTON | WS_TABSTOP, lx, y, 140, 22, IDC_SUGGESTION_RESET);
#else
    makeChild(h, L"STATIC", L"Suggestion record rows omitted: this build has HUNMIN_SUGGESTION_RECORD=OFF", 0, lx, y, 420, 16, 0);
    y += 26;
#endif
    makeChild(h, L"BUTTON", L"Restore defaults", BS_PUSHBUTTON | WS_TABSTOP, lx, y, 120, 22, IDC_RESET_DEFAULTS);
    /* Per-row read-back/status area (HostState or evaluator fallback). */
    makeChild(h, L"STATIC", L"Per-row effective/status/reason/source", 0, 10, 330, 420, 14, 0);
    makeChild(h, L"EDIT", L"",
              WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
              10, 348, 820, 150, IDC_ROW_STATUS);
    refreshDialogDependencies(h, s);
}

static INT_PTR CALLBACK settingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto *s = (SettingsState *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_INITDIALOG && s == nullptr) {
        s = (SettingsState *)lp;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)s);
        for (const HunminTsfLayoutRow &r : s->hangulRows) {
            std::wstring d = utf8ToWide(r.name);
            d += L" (" + utf8ToWide(r.id) + L")";
            SendMessageW(GetDlgItem(h, IDC_HANGUL_LIST), CB_ADDSTRING, 0, (LPARAM)d.c_str());
        }
        for (const HunminTsfLayoutRow &r : s->latinRows) {
            std::wstring d = utf8ToWide(r.name);
            d += L" (" + utf8ToWide(r.id) + L")";
            SendMessageW(GetDlgItem(h, IDC_LATIN_LIST), CB_ADDSTRING, 0, (LPARAM)d.c_str());
        }
        preselectCombo(GetDlgItem(h, IDC_HANGUL_LIST), s->hangulRows, s->cfg.hangulLayout);
        preselectCombo(GetDlgItem(h, IDC_LATIN_LIST), s->latinRows, s->cfg.latinLayout);
        /* Commit unit (issue #128): two literal rows, index == the store value. */
        SendMessageW(GetDlgItem(h, IDC_COMMIT_LIST), CB_ADDSTRING, 0, (LPARAM)COMMIT_WORD_ROW);
        SendMessageW(GetDlgItem(h, IDC_COMMIT_LIST), CB_ADDSTRING, 0, (LPARAM)COMMIT_SYL_ROW);
        SendMessageW(GetDlgItem(h, IDC_COMMIT_LIST), CB_SETCURSEL, (WPARAM)(strcmp(s->cfg.commitUnit, "syllable") == 0 ? 1 : 0), 0);
        /* Toggle keys into the edit. */
        std::wstring w = utf8ToWide(s->cfg.toggleKeys);
        SetWindowTextW(GetDlgItem(h, IDC_TOGGLE_EDIT), w.c_str());
        /* The candidate-window key into its edit (issue #67). */
        std::wstring hk = utf8ToWide(s->cfg.hanjaKey);
        SetWindowTextW(GetDlgItem(h, IDC_HANJA_EDIT), hk.c_str());
        /* The special-function modifier combos (#375): the stored override
         * selects its row, nothing stored selects index 0 (engine default). */
        {
            HunminKeyCombo parsed[8];
            const int n = hunmin_tsf_keybindings_parse(s->cfg.specialMods, parsed, 8);
            const int fns[2] = {HUNMIN_SPECIAL_AUTOSWITCH, HUNMIN_SPECIAL_VOICE};
            const int comboIds[2] = {IDC_SPECIAL_AUTO, IDC_SPECIAL_VOICE};
            for (int k = 0; k < 2; ++k) {
                HWND combo = GetDlgItem(h, comboIds[k]);
                for (int i = 0; i < 6; ++i)
                    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)kSpecialChoiceLabels[i]);
                unsigned stored = 0;
                int found = 0;
                for (int i = 0; i < n; ++i)
                    if ((int)parsed[i].vk == fns[k]) {
                        stored = parsed[i].mods;
                        found = 1;
                    }
                int sel = 0;
                if (found) {
                    for (int i = 1; i < 6; ++i)
                        if (kSpecialChoiceMods[i] == stored)
                            sel = i;
                }
                SendMessageW(combo, CB_SETCURSEL, (WPARAM)sel, 0);
            }
        }
        /* The automatic-switch row (issue #175): the engine's label (which names
         * the key it honours), the engine's value, and -- when B3's data gate
         * says the dictionary is not installed -- a DISABLED control whose label
         * says why. "off by choice" and "off, data missing" must be tellable
         * apart (ReqMode13). */
        {
            HWND box = GetDlgItem(h, IDC_FEATURE_ROW);
            SetWindowTextW(box, utf8ToWide(s->featureRow.label).c_str());
            SendMessageW(box, BM_SETCHECK, (WPARAM)(s->featureRow.value ? BST_CHECKED : BST_UNCHECKED), 0);
            EnableWindow(box, s->featureRow.available ? TRUE : FALSE);
        }
        buildExtendedControls(h, s);
        /* Windows 11 look: corners, dark title bar in dark mode, Variable
         * font. Logged HRESULTs are the measurement (see the manual
         * checklist). */
        applyWindows11Look(h, s);
        /* Force the window into view (defect measured twice on 2026-10-18:
         * the template's WS_VISIBLE reaches the window (initdialog logs
         * visible=0 the ancestor artefact) yet the ownerless rundll32
         * dialog never appeared ON SCREEN — PrintWindow proved the controls
         * were all there. Owned top-level + DS_CENTER is not enough under
         * this host, so: explicit ShowWindow, topmost, centred on the work
         * area, and foreground. */
        ShowWindow(h, SW_SHOWNORMAL);
        {
            RECT wa = {}, rc = {};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
            GetWindowRect(h, &rc);
            int winW = rc.right - rc.left, ht = rc.bottom - rc.top;
            SetWindowPos(h, HWND_TOPMOST, wa.left + ((wa.right - wa.left) - winW) / 2, wa.top + ((wa.bottom - wa.top) - ht) / 2, 0, 0, SWP_NOSIZE);
            SetForegroundWindow(h);
            GetWindowRect(h, &rc);
            hunmin_logger.log("settings: initdialog rect=(%ld,%ld)-(%ld,%ld) visible=%d\n", (long)rc.left, (long)rc.top, (long)rc.right,
                              (long)rc.bottom, (int)IsWindowVisible(h));
        }
        return TRUE;
    }
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            applyAndClose(h, s);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(h, 0);
            return TRUE;
        }
        /* 키 입력 buttons: BN_CLICKED arms the capture mode by installing
         * the thread WH_KEYBOARD hook (see captureKeyHook above): the
         * WM_KEYDOWN route was measured dead in this dialog (armed,
         * focused, no keydown ever arrived), so the hook is the recorder
         * and the dialog proc only paints the mode. Focus stays put. */
        if (LOWORD(wp) == IDC_TOGGLE_CAPTURE && HIWORD(wp) == BN_CLICKED) {
            s->captureTarget = IDC_TOGGLE_EDIT;
            RecordCapturedChordArm(h, s);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_HANJA_CAPTURE && HIWORD(wp) == BN_CLICKED) {
            s->captureTarget = IDC_HANJA_EDIT;
            RecordCapturedChordArm(h, s);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_SUGGESTION_RESET && HIWORD(wp) == BN_CLICKED) {
            ++s->cfg.suggestionResetNonce;
            return TRUE;
        }
        if (LOWORD(wp) >= IDC_SELECT_CAPTURE_BASE &&
            LOWORD(wp) < IDC_SELECT_CAPTURE_BASE + 8 && HIWORD(wp) == BN_CLICKED) {
            s->captureTarget = IDC_SELECT_RANK_BASE + (LOWORD(wp) - IDC_SELECT_CAPTURE_BASE);
            RecordCapturedChordArm(h, s);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_CAND_SHOWN && HIWORD(wp) == EN_CHANGE) {
            refreshDialogDependencies(h, s);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_COMMIT_LIST && HIWORD(wp) == CBN_SELCHANGE) {
            const int sel = (int)SendMessageW(GetDlgItem(h, IDC_COMMIT_LIST), CB_GETCURSEL, 0, 0);
            snprintf(s->cfg.commitUnit, sizeof s->cfg.commitUnit, "%s", sel == 1 ? "syllable" : "word");
            refreshDialogDependencies(h, s);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_RESET_DEFAULTS && HIWORD(wp) == BN_CLICKED) {
            HunminTsfConfig def;
            hunmin_tsf_config_load(nullptr, &def);
            s->cfg.candidateShownMax = def.candidateShownMax;
            s->cfg.candidateListMax = def.candidateListMax;
            s->cfg.candidateShowExact = def.candidateShowExact;
            s->cfg.candidateMinMarginMilli = def.candidateMinMarginMilli;
            s->cfg.candidateGuardDist0 = def.candidateGuardDist0;
            s->cfg.candidateGuardSuppressValid = def.candidateGuardSuppressValid;
            s->cfg.candidateEditRadius = def.candidateEditRadius;
            strncpy_s(s->cfg.candidateSelectKeys, sizeof s->cfg.candidateSelectKeys,
                      HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, _TRUNCATE);
            s->cfg.suggestionRecord = 0;
            setEditInt(h, IDC_CAND_SHOWN, s->cfg.candidateShownMax);
            setEditInt(h, IDC_CAND_LIST, s->cfg.candidateListMax);
            SendMessageW(GetDlgItem(h, IDC_CAND_EXACT), BM_SETCHECK, BST_UNCHECKED, 0);
            setEditInt(h, IDC_CAND_MARGIN, s->cfg.candidateMinMarginMilli);
            SendMessageW(GetDlgItem(h, IDC_CAND_DIST0), BM_SETCHECK, BST_CHECKED, 0);
            SendMessageW(GetDlgItem(h, IDC_CAND_SUPPRESS), BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(GetDlgItem(h, IDC_CAND_RADIUS), BM_SETCHECK, BST_CHECKED, 0);
            {
                hunmin_candidate_select_keys parsed;
                hunmin_candidate_select_keys_parse(HUNMIN_CANDIDATE_SELECT_KEYS_DEFAULT, &parsed);
                for (int r = 0; r < 8; ++r) {
                    char tok[32] = {0};
                    if (parsed.key[r]) {
                        hunmin_candidate_select_keys one;
                        memset(&one, 0, sizeof one);
                        one.key[0] = parsed.key[r];
                        one.shift[0] = parsed.shift[r];
                        char fbuf[HUNMIN_CANDIDATE_SELECT_KEYS_CAP] = {0};
                        if (hunmin_candidate_select_keys_format(&one, fbuf, sizeof fbuf)) {
                            char *comma = strchr(fbuf, ',');
                            if (comma) *comma = 0;
                            snprintf(tok, sizeof tok, "%s", fbuf);
                        }
                    }
                    SetWindowTextW(GetDlgItem(h, IDC_SELECT_RANK_BASE + r), utf8ToWide(tok).c_str());
                }
            }
#ifdef HUNMIN_SUGGESTION_RECORD
            if (GetDlgItem(h, IDC_SUGGESTION))
                SendMessageW(GetDlgItem(h, IDC_SUGGESTION), BM_SETCHECK, BST_UNCHECKED, 0);
#endif
            refreshDialogDependencies(h, s);
            return TRUE;
        }
        break;
    case WM_GETDLGCODE:
        /* While capturing the dialog wants every key (arrows and Tab
         * included); the navigation behaviour stays untouched otherwise. */
        if (s && s->captureTarget != 0)
            return DLGC_WANTALLKEYS;
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        /* In dark mode the labels paint white over the Mica surface (no
         * background fill); light mode keeps the stock behavior. */
        if (s && s->dark) {
            HDC dc = (HDC)wp;
            SetTextColor(dc, RGB(255, 255, 255));
            SetBkMode(dc, TRANSPARENT);
            return (INT_PTR)GetStockObject(NULL_BRUSH);
        }
        break;
    case WM_CTLCOLOREDIT:
        if (s && s->dark && s->editBrush) {
            HDC dc = (HDC)wp;
            SetTextColor(dc, RGB(240, 240, 240));
            SetBkColor(dc, RGB(32, 32, 32));
            return (INT_PTR)s->editBrush;
        }
        break;
    case WM_ERASEBKGND:
        /* Solid fill in dark mode; light mode keeps the default white —
         * no backdrop shows through any more (Mica removed, see
         * applyWindows11Look). */
        if (s && s->dark) {
            RECT rc = {};
            GetClientRect(h, &rc);
            FillRect((HDC)wp, &rc, s->darkBgBrush);
            return 1;
        }
        break;
    case WM_DESTROY:
        if (g_captureHook) {
            UnhookWindowsHookEx(g_captureHook);
            g_captureHook = nullptr;
        }
        if (s && s->font)
            DeleteObject(s->font);
        if (s && s->editBrush)
            DeleteObject(s->editBrush);
        if (s && s->darkBgBrush)
            DeleteObject(s->darkBgBrush);
        return FALSE;
    case WM_CLOSE:
        EndDialog(h, 0);
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

/* One shared "edit the store" run: rows are filled from the engine data,
 * the current store preselects, Apply saves HKCU; returns TRUE when
 * applied. parent may be nullptr (the standalone rundll32 path has no
 * natural owner). */
bool hunmin_tsf_settings_dialog_run(HWND parent) {
    SettingsState s;
    s.ctx = hunmin_ctx_from_module();
    HunminTsfLayoutRow buf[HUNMIN_TSF_SETTINGS_MAX_ROWS];
    int n = hunmin_tsf_rows_for_mode(s.ctx, true, buf, HUNMIN_TSF_SETTINGS_MAX_ROWS);
    s.hangulRows.assign(buf, buf + n);
    n = hunmin_tsf_rows_for_mode(s.ctx, false, buf, HUNMIN_TSF_SETTINGS_MAX_ROWS);
    s.latinRows.assign(buf, buf + n);
    hunmin_tsf_config_load(HKEY_CURRENT_USER, &s.cfg);
    s.baseCfg = s.cfg;
    /* The automatic-switch row (issue #175): resolved against the SAME layout
     * pair the adapter will build its layer from, so the engine's answer here
     * is the one the TIP will hold after Apply. Nothing about the feature is
     * decided in the dialog. */
    {
        std::string hangulId, latinId;
        hunmin_tsf_resolve_layout_slot(s.ctx, s.cfg.hangulLayout, "sin3-p2", true, &hangulId);
        hunmin_tsf_resolve_layout_slot(s.ctx, s.cfg.latinLayout, "us-qwerty", false, &latinId);
        hunmin_tsf_autoswitch_row(s.ctx, hangulId.c_str(), latinId.c_str(), s.cfg.toggleKeys, s.cfg.autoswitch, s.cfg.specialMods, &s.featureRow);
    }
    hunmin_logger.log("settings: open rows hangul=%zu latin=%zu autoswitch=%d available=%d key=%s\n", s.hangulRows.size(), s.latinRows.size(),
                      s.featureRow.value, s.featureRow.available, s.featureRow.key);
    std::vector<WORD> t = buildDialogTemplate();
    /* Template ground truth in the log: this stream is what USER32 parses,
     * and the empty-dialog defect report (2026-10-18) showed a created-but-
     * childless window — the dump here says whether the live bytes differ
     * from the layout the docs specify (style/exstyle DWORDs, cdit, x/y/cx/
     * cy, menu/class WORDs, title, DS_SETFONT size+face, then DWORD-aligned
     * DLGITEMTEMPLATEs). */
    {
        std::string hex;
        char piece[16];
        const size_t dump = t.size() < 30 ? t.size() : 30;
        for (size_t i = 0; i < dump; ++i) {
            snprintf(piece, sizeof piece, "%04X ", t[i]);
            hex += piece;
        }
        hunmin_logger.log("settings: template words=%zu head=%s\n", t.size(), hex.c_str());
    }
    /* The instance handle: from this TU's own address, not a module-name
     * lookup — the tier-F1 binary links this code and is not the TIP
     * module (tsf.cpp's GetModuleHandleW(L"hunmin-tsf.dll") trick does not
     * carry there). With a template pointer the instance is not deref'd,
     * but resolve it honestly anyway. */
    HMODULE hSelf = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(const void *)&hunmin_tsf_settings_dialog_run, &hSelf);
    INT_PTR got = DialogBoxIndirectParamW((HINSTANCE)hSelf, (LPCDLGTEMPLATEW)t.data(), parent, settingsProc, (LPARAM)&s);
    if (got == -1)
        hunmin_logger.log("settings: DialogBoxIndirectParamW FAILED err=%lu\n", GetLastError());
    hunmin_logger.log("settings: dialog closed got=%ld applied=%d\n", (long)got, (int)s.applied);
    return s.applied;
}
